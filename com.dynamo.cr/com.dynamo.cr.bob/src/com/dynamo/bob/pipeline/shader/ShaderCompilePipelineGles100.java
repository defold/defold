// Copyright 2020-2026 The Defold Foundation
// Copyright 2014-2020 King
// Copyright 2009-2014 Ragnar Svensson, Christian Murray
// Licensed under the Defold License version 1.0 (the "License"); you may not use
// this file except in compliance with the License.
//
// You may obtain a copy of the License, together with FAQs at
// https://www.defold.com/license
//
// Unless required by applicable law or agreed to in writing, software distributed
// under the License is distributed on an "AS IS" BASIS, WITHOUT WARRANTIES OR
// CONDITIONS OF ANY KIND, either express or implied. See the License for the
// specific language governing permissions and limitations under the License.

package com.dynamo.bob.pipeline.shader;

import com.dynamo.bob.CompileExceptionError;
import com.dynamo.bob.pipeline.ShaderUtil;
import com.dynamo.bob.pipeline.Shaderc;
import com.dynamo.bob.pipeline.shader.ShaderCompilePipeline.ShaderModule;
import com.dynamo.bob.util.Exec;
import com.dynamo.bob.util.Exec.Result;
import com.dynamo.graphics.proto.Graphics.ShaderDesc;
import org.apache.commons.io.FileUtils;

import java.io.File;
import java.io.IOException;
import java.nio.ByteBuffer;
import java.nio.ByteOrder;
import java.nio.IntBuffer;
import java.nio.charset.StandardCharsets;
import java.util.EnumMap;
import java.util.HashMap;
import java.util.List;
import java.util.Map;

// Both input pipelines validate OpenGL ES 2.0 / WebGL 1 output. Only shaders
// generated from SPIR-V can retry with a different set of optimization passes.
final class ShaderCompilePipelineGles100 {
    private static final ShaderDesc.Language LANGUAGE = ShaderDesc.Language.LANGUAGE_GLES_SM100;
    private static String validationLimits;

    private final ShaderCompilePipeline pipeline;
    private final String glslangExe;
    private final File config;
    private Map<ShaderDesc.ShaderType, byte[]> gles100Sources;

    ShaderCompilePipelineGles100(ShaderCompilePipeline pipeline, String glslangExe) throws IOException, CompileExceptionError {
        this.pipeline = pipeline;
        this.glslangExe = glslangExe;
        this.config = pipeline.createTempFile(pipeline.pipelineName, ".conf");
        FileUtils.writeStringToFile(config, getValidationLimits(glslangExe), StandardCharsets.UTF_8);
    }

    static void requireGraphicsStage(ShaderModule module) throws CompileExceptionError {
        if (module.desc.type == ShaderDesc.ShaderType.SHADER_TYPE_COMPUTE) {
            throw compileError(module, "Compute shaders require GLSL ES 3.10 or later.");
        }
    }

    static CompileExceptionError compileError(ShaderModule module, String reason) {
        String stage = switch (module.desc.type) {
            case SHADER_TYPE_VERTEX -> "vertex";
            case SHADER_TYPE_FRAGMENT -> "fragment";
            case SHADER_TYPE_COMPUTE -> "compute";
        };
        String path = module.desc.resourcePath;
        String resource = path == null || path.isBlank() ? "" : " '" + path + "'";
        return new CompileExceptionError("Failed to compile " + stage + " shader" + resource
                + "\nfor OpenGL ES 2.0 / WebGL 1.0 (GLSL ES 1.00).\n\n"
                + reason.strip()
                + "\n\nTo disable support for these graphics APIs, enable\n"
                + "Shader > Exclude GLES 2.0 in game.project. This sets shader.exclude_gles_sm100 to 1.");
    }

    Shaderc.ShaderCompileResult crossCompile(ShaderDesc.ShaderType stage) throws IOException, CompileExceptionError {
        if (gles100Sources == null) {
            gles100Sources = compileStages();
        }
        byte[] source = gles100Sources.get(stage);
        if (source == null) {
            throw new CompileExceptionError("No module found for " + stage);
        }
        // Callers can replace the source when converting texture arrays.
        Shaderc.ShaderCompileResult result = new Shaderc.ShaderCompileResult();
        result.data = source.clone();
        result.lastError = "";
        return result;
    }

    // GLSL ES 1.00 Appendix A only allows the index update in a for-loop increment.
    // --ssa-rewrite can move accumulator assignments there, and --merge-blocks can
    // fold a whole loop body into the continue block. Keep inlining so uniform
    // arrays are indexed directly by the loop variable (#12866).
    private static final List<String> GLES100_LOOP_PASSES = List.of(
            "--wrap-opkill", "--eliminate-dead-branches", "--merge-return",
            "--inline-entry-points-exhaustive", "--eliminate-dead-functions",
            "--eliminate-dead-code-aggressive", "--private-to-local", "--scalar-replacement=0",
            "--convert-local-access-chains", "--eliminate-local-single-block",
            "--eliminate-local-single-store", "--eliminate-dead-code-aggressive",
            "--combine-access-chains", "--simplify-instructions",
            // Local propagation can expose more dead branches and unused resources.
            "--eliminate-dead-branches", "--eliminate-dead-code-aggressive");

    private record Branch(int block, int onTrue, int onFalse) {}

    // Both modules come from our SPIR-V tools. Match the block and both successors
    // so we only copy a decision for the same branch, never an SSA loop variable.
    private static final class SpirvBranches {
        private static final int OP_CONSTANT_TRUE = 41;
        private static final int OP_CONSTANT_FALSE = 42;
        private static final int OP_LABEL = 248;
        private static final int OP_BRANCH_CONDITIONAL = 250;

        final IntBuffer words;
        final Map<Integer, Boolean> booleanConstants = new HashMap<>();
        final Map<Branch, Integer> conditionOffsets = new HashMap<>();

        SpirvBranches(byte[] spirv) throws IOException {
            words = ByteBuffer.wrap(spirv).order(ByteOrder.LITTLE_ENDIAN).asIntBuffer();
            int block = 0;
            // Skip the five-word header. Each instruction starts with word count and opcode.
            for (int i = 5; i < words.limit();) {
                int count = words.get(i) >>> 16;
                int opcode = words.get(i) & 0xffff;
                if (count == 0 || count > words.limit() - i) {
                    throw new IOException("Invalid SPIR-V instruction length at word " + i);
                }
                switch (opcode) {
                    case OP_CONSTANT_TRUE, OP_CONSTANT_FALSE -> booleanConstants.put(words.get(i + 2), opcode == OP_CONSTANT_TRUE);
                    case OP_LABEL -> block = words.get(i + 1);
                    case OP_BRANCH_CONDITIONAL -> conditionOffsets.put(new Branch(block, words.get(i + 2), words.get(i + 3)), i + 1);
                }
                i += count;
            }
        }
    }

    // The local passes cannot prove that a flag assigned false on multiple paths
    // stays false. Use SSA for analysis only, so dead operations cannot restore
    // extension requirements and loop accumulators stay in the loop body.
    private static File foldConstantBranches(ShaderCompilePipeline variant, ShaderModule module) throws IOException, CompileExceptionError {
        byte[] spirv = FileUtils.readFileToByteArray(module.unoptimizedSpirv);
        SpirvBranches original = new SpirvBranches(spirv);
        if (original.booleanConstants.isEmpty() || original.conditionOffsets.isEmpty()) {
            return module.unoptimizedSpirv;
        }

        File analysis = variant.optimizeSpirv(module.desc.resourcePath, module.unoptimizedSpirv, List.of("--ssa-rewrite", "--ccp"));
        SpirvBranches folded = new SpirvBranches(FileUtils.readFileToByteArray(analysis));
        boolean changed = false;
        for (var entry : original.conditionOffsets.entrySet()) {
            Integer offset = folded.conditionOffsets.get(entry.getKey());
            if (offset == null) {
                continue;
            }
            int condition = folded.words.get(offset);
            // Only reuse a constant if its ID and value exist in both modules.
            Boolean constant = original.booleanConstants.get(condition);
            int originalOffset = entry.getValue();
            if (constant != null && constant.equals(folded.booleanConstants.get(condition)) && condition != original.words.get(originalOffset)) {
                original.words.put(originalOffset, condition);
                changed = true;
            }
        }
        if (!changed) {
            return module.unoptimizedSpirv;
        }
        File output = variant.createTempFile(variant.pipelineName, ".branches.spv");
        FileUtils.writeByteArrayToFile(output, spirv);
        return output;
    }

    private Map<ShaderDesc.ShaderType, byte[]> compileStages() throws IOException, CompileExceptionError {
        // Prefer -O: it can remove disabled operations even when they use active
        // samplers or no samplers at all. Retry only stages that fail ES 1.00 checks.
        Map<ShaderDesc.ShaderType, byte[]> sources = new EnumMap<>(ShaderDesc.ShaderType.class);
        Map<ShaderDesc.ShaderType, String> failures = new EnumMap<>(ShaderDesc.ShaderType.class);
        for (ShaderModule module : pipeline.shaderModules) {
            Shaderc.ShaderCompileResult regular = pipeline.crossCompileStage(module.desc.type, LANGUAGE, null, false);
            String error = getValidationError(module, regular.data);
            if (error == null) {
                sources.put(module.desc.type, regular.data);
            } else {
                failures.put(module.desc.type, error);
            }
        }
        if (failures.isEmpty()) {
            return sources;
        }

        // Reconcile both stages together without modifying the shared reflection.
        // Stages that didn't fail reuse the regular optimizer output.
        ShaderCompilePipeline variant = new ShaderCompilePipeline(pipeline.pipelineName);
        variant.options = pipeline.options;
        try {
            for (ShaderModule original : pipeline.shaderModules) {
                ShaderModule module = new ShaderModule(original.desc);
                variant.shaderModules.add(module);
                String failure = failures.get(original.desc.type);
                File file = failure == null ? original.preRemapSpirv
                        : variant.optimizeSpirv(original.desc.resourcePath, foldConstantBranches(variant, original), GLES100_LOOP_PASSES);
                ShaderCompilePipeline.loadSpirv(module, file);
                // Check before merging, which can hide a binding that is active
                // in the other stage but was optimized out of this one.
                if (failure != null) {
                    SPIRVReflector reflected = getStageReflection(original);
                    String inputKind = original.desc.type == ShaderDesc.ShaderType.SHADER_TYPE_VERTEX
                            ? "vertex attribute" : "fragment input";
                    checkBindings(original, failure, inputKind, reflected.getInputs(), module.spirvReflector.getInputs());
                    checkBindings(original, failure, "sampler", reflected.getTextures(), module.spirvReflector.getTextures());
                    checkBindings(original, failure, "uniform block", reflected.getUBOs(), module.spirvReflector.getUBOs());
                }
                module.shaderInfo = original.shaderInfo;
            }
            variant.postProcessGraphicsStages(true);
            for (ShaderModule module : variant.shaderModules) {
                ShaderDesc.ShaderType stage = module.desc.type;
                Shaderc.ShaderCompileResult retry = variant.crossCompileStage(stage, LANGUAGE, null, false);
                validate(module, retry.data);
                sources.put(stage, retry.data);
            }
            return sources;
        } finally {
            ShaderCompilePipeline.destroyShaderPipeline(variant);
        }
    }

    // Merging removes shared bindings from the fragment reflector, but not from
    // the SPIR-V module. ES 2.0 needs the names used by this stage's source.
    static SPIRVReflector getStageReflection(ShaderModule module) {
        if (module.desc.type == ShaderDesc.ShaderType.SHADER_TYPE_FRAGMENT) {
            return new SPIRVReflector(module.spirvContext, module.desc.type);
        }
        return module.spirvReflector;
    }

    private static void checkBindings(ShaderModule original, String failure, String kind,
                                      List<Shaderc.ShaderResource> reflected, List<Shaderc.ShaderResource> retry) throws CompileExceptionError {
        for (Shaderc.ShaderResource binding : retry) {
            if (reflected.stream().noneMatch(r -> r.nameHash == binding.nameHash)) {
                throw compileError(original, "The GLSL ES 1.00 fallback requires " + kind + " '" + binding.name
                        + "', which is missing from this stage's reflection.\n" + failure);
            }
        }
    }

    private static String disableLimitOption(String limits, String option) throws CompileExceptionError {
        limits = limits.replace(option + " 1", option + " 0");
        if (!limits.contains(option + " 0")) {
            throw new CompileExceptionError("Unable to disable glslang option " + option + " for GLSL ES 1.00");
        }
        return limits;
    }

    // The bundled glslang defaults are the same for every program. Query them once
    // and keep the temporary config file local to each pipeline.
    private static synchronized String getValidationLimits(String glslangExe) throws IOException, CompileExceptionError {
        if (validationLimits != null) {
            return validationLimits;
        }
        Result defaults = Exec.execResult(glslangExe, "-c");
        String limits = new String(defaults.stdOutErr, StandardCharsets.UTF_8);
        if (defaults.ret != 0) {
            throw new CompileExceptionError("Unable to read glslang limits for GLSL ES 1.00.\n" + limits);
        }
        // ANGLE treats a uniform struct member like a variable in both stages.
        // glslang still permits dynamic indexing of a top-level vertex uniform array.
        for (String option : List.of("nonInductiveForLoops", "whileLoops", "doWhileLoops", "generalUniformIndexing",
                "generalAttributeMatrixVectorIndexing", "generalVaryingIndexing", "generalSamplerIndexing",
                "generalVariableIndexing", "generalConstantMatrixVectorIndexing")) {
            limits = disableLimitOption(limits, option);
        }
        validationLimits = limits;
        return validationLimits;
    }

    void validate(ShaderModule module, byte[] source) throws IOException, CompileExceptionError {
        String error = getValidationError(module, source);
        if (error != null) {
            throw compileError(module, error);
        }
    }

    private String getValidationError(ShaderModule module, byte[] source) throws IOException {
        File shader = pipeline.createTempFile(pipeline.pipelineName, "." + ShaderCompilePipeline.ShaderTypeToSpirvStage(module.desc.type));
        String glsl = new String(source, StandardCharsets.UTF_8);
        // glslang lacks EXT_draw_buffers and rejects loop indices on gl_FragData.
        // An ordinary array applies the ES 1.00 constant-index rules to the same
        // subscripts, including rejection of arbitrary runtime indices.
        String drawBuffers = "#extension GL_EXT_draw_buffers : require";
        if (glsl.contains(drawBuffers)) {
            String outputs = "dm_FragData";
            while (glsl.contains(outputs)) {
                outputs += "0";
            }
            glsl = glsl.replace(drawBuffers, "mediump vec4 " + outputs + "[gl_MaxDrawBuffers];")
                    .replaceAll("\\bgl_FragData\\b", outputs);
        }
        // The build and editor paths convert arrays after cross-compilation.
        // Validate the same page samplers while leaving their variant metadata intact.
        if (glsl.contains("sampler2DArray")) {
            ShaderUtil.Common.GLSLCompileResult lowered = ShaderUtil.VariantTextureArrayFallback.transform(
                    glsl, pipeline.options.maxPageCount, LANGUAGE);
            if (lowered != null) {
                glsl = lowered.source;
            }
        }
        FileUtils.writeStringToFile(shader, glsl, StandardCharsets.UTF_8);
        Result result = Exec.execResult(glslangExe, "--quiet", "-l", config.getAbsolutePath(), shader.getAbsolutePath());
        if (result.ret == 0) {
            return null;
        }
        // glslang's line numbers refer to the generated ES 1.00 source, not the project file.
        return new String(result.stdOutErr, StandardCharsets.UTF_8).replace(shader.getAbsolutePath() + ":", "generated shader line ");
    }
}
