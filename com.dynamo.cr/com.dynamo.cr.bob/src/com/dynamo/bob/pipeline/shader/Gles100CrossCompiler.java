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
import com.dynamo.bob.pipeline.Shaderc;
import com.dynamo.bob.pipeline.shader.ShaderCompilePipeline.ShaderModule;
import com.dynamo.graphics.proto.Graphics.ShaderDesc;
import org.apache.commons.io.FileUtils;

import java.io.File;
import java.io.IOException;
import java.nio.charset.StandardCharsets;
import java.util.List;
import java.util.Map;
import java.util.regex.Pattern;

// Both input pipelines validate OpenGL ES 2.0 / WebGL 1 output. Only shaders
// generated from SPIR-V can retry with a different set of optimization passes.
final class Gles100CrossCompiler {
    private static final Pattern REQUIRED_EXTENSION = Pattern.compile(
            "^\\h*#\\h*extension\\h+(\\w+)\\h*:\\h*require\\b", Pattern.MULTILINE);
    private static final Pattern LEGACY_PREFIX_UPDATE = Pattern.compile(
            "(\\bfor\\s*\\([^;{}]*;[^;{}]*;\\s*)(\\+\\+|--)(\\s*[a-zA-Z_]\\w*)(?=\\s*\\))");

    private final ShaderCompilePipeline.Options options;
    private final Gles100Validator validator;

    Gles100CrossCompiler(ShaderCompilePipeline.Options options, Gles100Validator validator) {
        this.options = options;
        this.validator = validator;
    }

    static void requireGraphicsStage(ShaderModule module) throws CompileExceptionError {
        if (module.desc.type == ShaderDesc.ShaderType.SHADER_TYPE_COMPUTE) {
            throw compileError(module, "Compute shaders require GLSL ES 3.10 or later.");
        }
    }

    // glslang requires postfix updates for ES 1.00. Rewrite only a complete
    // update clause, where the loop discards the increment or decrement's value.
    static String normalizeLegacyLoopUpdates(String source) {
        return LEGACY_PREFIX_UPDATE.matcher(source).replaceAll("$1$3$2");
    }

    private static String shaderName(ShaderModule module) {
        String stage = switch (module.desc.type) {
            case SHADER_TYPE_VERTEX -> "vertex";
            case SHADER_TYPE_FRAGMENT -> "fragment";
            case SHADER_TYPE_COMPUTE -> "compute";
        };
        String path = module.desc.getDiagnosticPath();
        String resource = path == null || path.isBlank() ? "" : " '" + path + "'";
        return stage + " shader" + resource;
    }

    static CompileExceptionError compileError(ShaderModule module, String reason) {
        return shaderError("Failed to compile " + shaderName(module), reason);
    }

    private static CompileExceptionError shaderError(String message, String reason) {
        return new CompileExceptionError(message
                + "\nfor OpenGL ES 2.0 / WebGL 1.0 (GLSL ES 1.00).\n\n"
                + reason.strip()
                + "\n\nTo disable support for these graphics APIs, enable\n"
                + "Shader > Exclude GLES 2.0 in game.project. This sets shader.exclude_gles_sm100 to 1.");
    }

    // Expose helper arguments, return values and struct fields before analyzing
    // conditions. Both copies must use the same inlined blocks and result IDs.
    private static final List<String> GLES100_PREPARE_PASSES = List.of(
            "--wrap-opkill",                       // Isolate discard instructions that would prevent inlining.
            "--eliminate-dead-branches",           // Discard unreachable paths before merging returns.
            "--merge-return",                      // Give functions a single return point for inlining.
            "--inline-entry-points-exhaustive",    // Keep uniform array indices tied to the loop variable (#12866).
            "--eliminate-dead-functions",          // Remove functions made redundant by inlining.
            "--eliminate-dead-code-aggressive",    // Drop unused computations and bindings.

            "--private-to-local",                  // Move private variables used by one function into that function.
            "--scalar-replacement=0",              // Split eligible local aggregates without a size limit.
            "--convert-local-access-chains"        // Turn constant-index local accesses into extracts and inserts.
    );

    // Analyze a copy without deleting branches or renumbering their blocks.
    private static final List<String> GLES100_CONDITION_PASSES = List.of(
            "--ssa-rewrite",                       // Track the value of each local across assignments and branches.
            "--ccp"                                // Propagate constants through conditional control flow.
    );

    // GLSL ES 1.00 Appendix A only allows the index update in a for-loop increment.
    // Omit --ssa-rewrite here because it can move accumulator assignments there.
    // Omit --merge-blocks because it can fold the loop body into the continue block.
    private static final List<String> GLES100_LOOP_PASSES = List.of(
            "--eliminate-dead-branches",           // Drop branches disabled by the analysis before simplifying locals.
            "--eliminate-local-single-block",      // Reuse local values within each basic block.
            "--eliminate-local-single-store",      // Replace reads of a local assigned only once with its value.
            "--eliminate-dead-code-aggressive",    // Remove locals left unused by those replacements.

            "--combine-access-chains",             // Combine nested indexing into one access where possible.
            "--simplify-instructions",             // Fold expressions exposed by the local passes.
            "--eliminate-dead-branches",           // Remove branches whose conditions have become constant.
            "--eliminate-dead-code-aggressive"     // Remove resources used only by the discarded branches.
    );

    private static File optimizeForRetry(ShaderCompilePipeline variant, ShaderModule module) throws IOException, CompileExceptionError {
        String path = module.desc.getDiagnosticPath();
        File prepared = variant.optimizeSpirv(path, module.unoptimizedSpirv, GLES100_PREPARE_PASSES);
        Gles100SpirvConditions conditions = new Gles100SpirvConditions(FileUtils.readFileToByteArray(prepared));
        if (conditions.hasConditions()) {
            File analysis = variant.optimizeSpirv(path, prepared, GLES100_CONDITION_PASSES);
            if (conditions.fold(new Gles100SpirvConditions(FileUtils.readFileToByteArray(analysis)))) {
                FileUtils.writeByteArrayToFile(prepared, conditions.toByteArray());
            }
        }
        return variant.optimizeSpirv(path, prepared, GLES100_LOOP_PASSES);
    }

    private Map<ShaderDesc.ShaderType, String> validate(List<ShaderModule> modules, Map<ShaderDesc.ShaderType, byte[]> sources)
            throws IOException, CompileExceptionError {
        Gles100Validator.Validation result = validator.validate(sources, options.maxPageCount);
        if (result.linkError() != null) {
            throw shaderError("Failed to link " + shaderName(modules.get(0)) + " and " + shaderName(modules.get(1)), result.linkError());
        }
        return result.failures();
    }

    Map<ShaderDesc.ShaderType, byte[]> compile(List<ShaderModule> modules, Map<ShaderDesc.ShaderType, byte[]> sources)
            throws IOException, CompileExceptionError {
        Map<ShaderDesc.ShaderType, String> failures = validate(modules, sources);
        // Legacy GLSL has no SPIR-V input for a retry.
        for (ShaderModule module : modules) {
            String error = failures.get(module.desc.type);
            if (error != null && module.unoptimizedSpirv == null) throw compileError(module, error);
        }
        if (failures.isEmpty()) {
            return sources;
        }

        // Reconcile both stages together without modifying the shared reflection.
        // Stages that didn't fail reuse the regular optimizer output.
        ShaderCompilePipeline variant = new ShaderCompilePipeline("gles100");
        variant.options = options;
        try {
            for (ShaderModule original : modules) {
                ShaderModule module = new ShaderModule(original.desc);
                variant.shaderModules.add(module);
                String failure = failures.get(original.desc.type);
                File file = failure == null ? original.preRemapSpirv : optimizeForRetry(variant, original);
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
            Map<ShaderDesc.ShaderType, byte[]> retry = variant.crossCompileGles100Stages();
            Map<ShaderDesc.ShaderType, String> retryFailures = validate(variant.shaderModules, retry);
            for (ShaderModule module : variant.shaderModules) {
                ShaderDesc.ShaderType stage = module.desc.type;
                String error = retryFailures.get(stage);
                if (error != null) {
                    throw compileError(module, error);
                }
                if (failures.containsKey(stage)) {
                    checkRequiredExtensions(module, failures.get(stage), sources.get(stage), retry.get(stage));
                }
            }
            return retry;
        } finally {
            ShaderCompilePipeline.destroyShaderPipeline(variant);
        }
    }

    // Both sources come from SPIRV-Cross. The retry can restore dead operations
    // whose extension requirements glslang accepts but a WebGL 1 device may lack.
    private static List<String> requiredExtensions(byte[] source) {
        return REQUIRED_EXTENSION.matcher(new String(source, StandardCharsets.UTF_8))
                .results().map(match -> match.group(1)).toList();
    }

    private static void checkRequiredExtensions(ShaderModule module, String failure, byte[] original, byte[] retry)
            throws CompileExceptionError {
        List<String> allowed = requiredExtensions(original);
        for (String extension : requiredExtensions(retry)) {
            if (!allowed.contains(extension)) {
                throw compileError(module, "The GLSL ES 1.00 fallback requires extension '" + extension
                        + "', which the original shader did not require.\n" + failure);
            }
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
}
