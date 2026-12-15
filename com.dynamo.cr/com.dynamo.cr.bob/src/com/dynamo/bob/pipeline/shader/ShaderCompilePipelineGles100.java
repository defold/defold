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
import java.util.BitSet;
import java.util.EnumMap;
import java.util.List;
import java.util.Map;

// OpenGL ES 2.0 / WebGL 1 output for modern SPIR-V shaders. The legacy GLSL
// input pipeline is independent and does not use this fallback.
final class ShaderCompilePipelineGles100 {
    private static final ShaderDesc.Language LANGUAGE = ShaderDesc.Language.LANGUAGE_GLES_SM100;

    private final ShaderCompilePipeline pipeline;
    private final String glslangExe;
    private final Map<ShaderDesc.ShaderType, byte[]> gles100Sources;

    ShaderCompilePipelineGles100(ShaderCompilePipeline pipeline, String glslangExe) throws IOException, CompileExceptionError {
        this.pipeline = pipeline;
        this.glslangExe = glslangExe;
        this.gles100Sources = compileGles100Loops();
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
        byte[] source = gles100Sources.get(stage);
        if (source == null) {
            return pipeline.crossCompileStage(stage, LANGUAGE, null, false);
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

    private static boolean needsGles100Validation(byte[] spirv) throws CompileExceptionError {
        IntBuffer words = ByteBuffer.wrap(spirv).order(ByteOrder.LITTLE_ENDIAN).asIntBuffer();
        BitSet constants = new BitSet();
        // SPIR-V declares constants before functions. Track their result ids
        // so an ordinary uniform member lookup does not trigger validation.
        for (int offset = 5; offset < words.limit();) {
            int instruction = words.get(offset);
            int wordCount = instruction >>> 16;
            if (wordCount == 0 || wordCount > words.limit() - offset) {
                throw new CompileExceptionError("Invalid SPIR-V instruction length at word " + offset);
            }
            switch (instruction & 0xffff) {
                case 246: // OpLoopMerge
                case 77:  // OpVectorExtractDynamic
                case 78:  // OpVectorInsertDynamic
                    return true;
                case 43:  // OpConstant
                case 46:  // OpConstantNull
                    constants.set(words.get(offset + 2));
                    break;
                case 65:  // OpAccessChain
                case 66:  // OpInBoundsAccessChain
                case 67:  // OpPtrAccessChain
                case 70:  // OpInBoundsPtrAccessChain
                    // The index ids follow the result type, result id and base.
                    for (int i = offset + 4; i < offset + wordCount; ++i) {
                        if (!constants.get(words.get(i))) {
                            return true;
                        }
                    }
                    break;
            }
            offset += wordCount;
        }
        return false;
    }

    private Map<ShaderDesc.ShaderType, byte[]> compileGles100Loops() throws IOException, CompileExceptionError {
        // Prefer -O: it can remove disabled operations even when they use active
        // samplers or no samplers at all. Retry only stages that fail ES 1.00 checks.
        Map<ShaderDesc.ShaderType, byte[]> sources = new EnumMap<>(ShaderDesc.ShaderType.class);
        Map<ShaderDesc.ShaderType, String> failures = new EnumMap<>(ShaderDesc.ShaderType.class);
        File config = null;
        for (ShaderModule module : pipeline.shaderModules) {
            if (module.desc.type == ShaderDesc.ShaderType.SHADER_TYPE_COMPUTE ||
                    !needsGles100Validation(FileUtils.readFileToByteArray(module.preRemapSpirv))) {
                continue;
            }
            if (config == null) {
                config = createGles100Config(module.desc.resourcePath);
            }
            Shaderc.ShaderCompileResult regular = pipeline.crossCompileStage(module.desc.type, LANGUAGE, null, false);
            String error = getValidationError(config, module, regular.data);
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
                        : variant.optimizeSpirv(original.desc.resourcePath, original.unoptimizedSpirv, GLES100_LOOP_PASSES);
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
                if (failures.containsKey(stage) || sources.containsKey(stage)) {
                    String error = getValidationError(config, module, retry.data);
                    if (error != null) {
                        throw compileError(module, error);
                    }
                }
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

    private File createGles100Config(String resourcePath) throws IOException, CompileExceptionError {
        Result defaults = Exec.execResult(glslangExe, "-c");
        pipeline.checkResult(resourcePath, defaults);
        String limits = new String(defaults.stdOutErr, StandardCharsets.UTF_8);
        // ANGLE treats a uniform struct member like a variable in both stages.
        // glslang still permits dynamic indexing of a top-level vertex uniform array.
        for (String option : List.of("nonInductiveForLoops", "whileLoops", "doWhileLoops", "generalUniformIndexing",
                "generalAttributeMatrixVectorIndexing", "generalVaryingIndexing", "generalSamplerIndexing",
                "generalVariableIndexing", "generalConstantMatrixVectorIndexing")) {
            limits = disableLimitOption(limits, option);
        }
        File config = pipeline.createTempFile(pipeline.pipelineName, ".conf");
        FileUtils.writeStringToFile(config, limits, StandardCharsets.UTF_8);
        return config;
    }

    private String getValidationError(File config, ShaderModule module, byte[] source) throws IOException, CompileExceptionError {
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
