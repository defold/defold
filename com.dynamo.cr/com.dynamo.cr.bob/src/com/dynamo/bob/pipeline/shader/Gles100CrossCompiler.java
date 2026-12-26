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
import com.dynamo.bob.pipeline.shader.ShaderCompilePipeline.GlslSource;
import com.dynamo.bob.pipeline.shader.ShaderCompilePipeline.ShaderModule;
import com.dynamo.graphics.proto.Graphics.ShaderDesc;
import org.apache.commons.io.FileUtils;

import java.io.File;
import java.io.IOException;
import java.nio.charset.StandardCharsets;
import java.util.EnumMap;
import java.util.HashSet;
import java.util.List;
import java.util.Map;
import java.util.Set;
import java.util.regex.Pattern;

// Both input pipelines validate OpenGL ES 2.0 / WebGL 1 output. Only shaders
// generated from SPIR-V can retry with a different set of optimization passes.
final class Gles100CrossCompiler {
    private static final Pattern REQUIRED_EXTENSION = Pattern.compile(
            "^\\h*#\\h*extension\\h+(\\w+)\\h*:\\h*require\\b", Pattern.MULTILINE);
    // glslang -q reports GLSL types as hexadecimal OpenGL enums.
    private static final Pattern UNIFORM_TYPE = Pattern.compile("([\\w.\\[\\]]+): offset \\d+, type (\\w+),");
    private static final Pattern ARRAY_INDEX = Pattern.compile("\\[\\d+\\]");
    private static final Map<String, String> UNSIGNED_TYPES = Map.of(
            "1405", "uint", "8dc6", "uvec2", "8dc7", "uvec3", "8dc8", "uvec4");

    private final ShaderCompilePipeline.Options options;
    private final Gles100Validator validator;

    Gles100CrossCompiler(ShaderCompilePipeline.Options options, Gles100Validator validator) {
        this.options = options;
        this.validator = validator;
    }

    static void validateModule(ShaderCompilePipeline pipeline, ShaderModule module)
            throws IOException, CompileExceptionError {
        if (module.desc.type == ShaderDesc.ShaderType.SHADER_TYPE_COMPUTE) {
            throw compileError(module, "Compute shaders require GLSL ES 3.10 or later.");
        }
        // Legacy shaders use their original GLSL directly and skip SPIRV-Cross.
        if (module.glslFile == null) return;

        SPIRVReflector reflection = getStageReflection(module);
        if (module.desc.type == ShaderDesc.ShaderType.SHADER_TYPE_VERTEX) {
            validateVertexAttributes(module, reflection);
        }

        // SPIRV-Cross can silently narrow uint to lowp int and lose the width of
        // uvecN. SPIR-V also stores block booleans as uint, so confirm candidate
        // members against the original GLSL types before reporting an error.
        List<Shaderc.ResourceTypeInfo> types = reflection.getTypes();
        Set<String> candidates = new HashSet<>();
        for (Shaderc.ShaderResource block : reflection.getUBOs()) {
            // glslang qualifies members of instanced blocks with the block type.
            String prefix = block.instanceName == null || block.instanceName.isEmpty() ? "" : block.name + ".";
            collectUnsignedMembers(types, block.type, prefix, candidates);
        }
        if (candidates.isEmpty()) return;

        for (String line : pipeline.reflectGlslUniforms(module).lines().toList()) {
            if (line.equals("Uniform block reflection:")) break;
            var uniform = UNIFORM_TYPE.matcher(line);
            if (!uniform.lookingAt()) continue;
            String name = ARRAY_INDEX.matcher(uniform.group(1)).replaceAll("");
            String type = UNSIGNED_TYPES.get(uniform.group(2));
            if (type != null && candidates.contains(name)) {
                throw compileError(module, "Uniform '" + name + "' has type '" + type
                        + "', which is not supported in GLSL ES 1.00.");
            }
        }
    }

    // ES 1.00 requires floating-point attributes. SPIRV-Cross can turn signed
    // inputs into floats, hiding the original integer type from GLSL validation.
    private static void validateVertexAttributes(ShaderModule module, SPIRVReflector reflection)
            throws CompileExceptionError {
        for (Shaderc.ShaderResource input : reflection.getInputs()) {
            int width = input.type.vectorSize;
            String type = switch (input.type.baseType) {
                case BASE_TYPE_INT32 -> width == 1 ? "int" : "ivec" + width;
                case BASE_TYPE_UINT32 -> width == 1 ? "uint" : "uvec" + width;
                default -> null;
            };
            if (type != null) {
                throw compileError(module, "Vertex attribute '" + input.name + "' has type '" + type
                        + "', which is not supported in GLSL ES 1.00.");
            }
        }
    }

    // Only follow blocks retained by the optimizer. Match full member paths so
    // an eliminated block cannot invalidate a Boolean with the same field name.
    private static void collectUnsignedMembers(List<Shaderc.ResourceTypeInfo> types,
            Shaderc.ResourceType type, String prefix, Set<String> candidates) {
        for (Shaderc.ResourceMember member : types.get(type.typeIndex).members) {
            if (member.type.useTypeIndex) {
                collectUnsignedMembers(types, member.type, prefix + member.name + ".", candidates);
            } else if (member.type.baseType == Shaderc.BaseType.BASE_TYPE_UINT32) {
                candidates.add(prefix + member.name);
            }
        }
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

    private static File optimizeForRetry(ShaderCompilePipeline variant, ShaderModule module)
            throws IOException, CompileExceptionError {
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

    private Map<ShaderDesc.ShaderType, String> validate(
            List<ShaderModule> modules, Map<ShaderDesc.ShaderType, GlslSource> sources)
            throws IOException, CompileExceptionError {
        GlslSource vertex = sources.get(ShaderDesc.ShaderType.SHADER_TYPE_VERTEX);
        GlslSource fragment = sources.get(ShaderDesc.ShaderType.SHADER_TYPE_FRAGMENT);
        Gles100Validator.Validation result = validator.validate(
                vertex == null ? null : vertex.glsl(),
                fragment == null ? null : fragment.glsl());
        if (result.linkError() != null) {
            throw shaderError("Failed to link " + shaderName(modules.get(0)) + " and " + shaderName(modules.get(1)),
                    result.linkError());
        }
        return result.failures();
    }

    Map<ShaderDesc.ShaderType, GlslSource> compile(
            List<ShaderModule> modules, Map<ShaderDesc.ShaderType, GlslSource> sources)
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

        // ES 1.00 links by name. Keep the successful source and check the final
        // pair together without repeating the shared pipeline's binding remap.
        Map<ShaderDesc.ShaderType, GlslSource> retry = new EnumMap<>(sources);
        ShaderCompilePipeline variant = new ShaderCompilePipeline("gles100");
        variant.options = options;
        try {
            for (ShaderModule original : modules) {
                ShaderDesc.ShaderType stage = original.desc.type;
                String failure = failures.get(stage);
                if (failure == null) continue;

                ShaderModule module = new ShaderModule(original.desc);
                variant.shaderModules.add(module);
                ShaderCompilePipeline.loadSpirv(module, optimizeForRetry(variant, original));

                SPIRVReflector reflected = getStageReflection(original);
                String inputKind = stage == ShaderDesc.ShaderType.SHADER_TYPE_VERTEX
                        ? "vertex attribute" : "fragment input";
                checkBindings(original, failure, inputKind,
                        reflected.getInputs(), module.spirvReflector.getInputs());
                checkBindings(original, failure, "sampler",
                        reflected.getTextures(), module.spirvReflector.getTextures());
                checkBindings(original, failure, "uniform block",
                        reflected.getUBOs(), module.spirvReflector.getUBOs());

                module.shaderInfo = original.shaderInfo;
                retry.put(stage, variant.crossCompileGlslStage(stage, ShaderDesc.Language.LANGUAGE_GLES_SM100));
            }

            Map<ShaderDesc.ShaderType, String> retryFailures = validate(modules, retry);
            for (ShaderModule module : modules) {
                ShaderDesc.ShaderType stage = module.desc.type;
                String error = retryFailures.get(stage);
                if (error != null) {
                    throw compileError(module, error);
                }
                if (failures.containsKey(stage)) {
                    checkRequiredExtensions(module, failures.get(stage),
                            sources.get(stage).original(), retry.get(stage).original());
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
            List<Shaderc.ShaderResource> reflected, List<Shaderc.ShaderResource> retry)
            throws CompileExceptionError {
        for (Shaderc.ShaderResource binding : retry) {
            if (reflected.stream().noneMatch(r -> r.nameHash == binding.nameHash)) {
                throw compileError(original, "The GLSL ES 1.00 fallback requires " + kind + " '" + binding.name
                        + "', which is missing from this stage's reflection.\n" + failure);
            }
        }
    }
}
