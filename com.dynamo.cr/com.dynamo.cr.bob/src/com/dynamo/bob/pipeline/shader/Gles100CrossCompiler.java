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
import java.nio.charset.StandardCharsets;
import java.util.ArrayList;
import java.util.EnumMap;
import java.util.List;
import java.util.Map;
import java.util.regex.Pattern;

// Both input pipelines validate OpenGL ES 2.0 / WebGL 1 output. Only shaders
// generated from SPIR-V can retry with a different set of optimization passes.
final class Gles100CrossCompiler {
    private static final ShaderDesc.Language LANGUAGE = ShaderDesc.Language.LANGUAGE_GLES_SM100;
    private static final Pattern REQUIRED_EXTENSION = Pattern.compile(
            "^\\h*#\\h*extension\\h+(\\w+)\\h*:\\h*require\\b", Pattern.MULTILINE);
    private static final Pattern DRAW_BUFFERS_DIRECTIVE = Pattern.compile(
            "^\\h*#\\h*extension\\h+(GL_EXT_draw_buffers|all)\\h*:\\h*(require|enable|disable)\\b", Pattern.MULTILINE);
    private static final Pattern DRAW_BUFFERS_GUARD = Pattern.compile(
            "^\\h*#\\h*(?:if|ifdef|ifndef|elif)\\b.*\\bGL_EXT_draw_buffers\\b", Pattern.MULTILINE);
    private static final Pattern FRAG_COLOR = Pattern.compile("\\bgl_FragColor\\b");
    private static final Pattern FRAG_DATA = Pattern.compile("\\bgl_FragData\\b");
    private static final Pattern LEGACY_PREFIX_UPDATE = Pattern.compile(
            "(\\bfor\\s*\\([^;{}]*;[^;{}]*;\\s*)(\\+\\+|--)(\\s*[a-zA-Z_]\\w*)(?=\\s*\\))");
    private record ValidationLimits(String singleOutput, String drawBuffers) {}
    private static ValidationLimits validationLimits;

    private final ShaderCompilePipeline.Options options;
    private final String glslangExe;
    private final ValidationLimits limits;
    private final File config;
    private final File shader;
    private String activeLimits;

    Gles100CrossCompiler(ShaderCompilePipeline.Options options, String glslangExe, File config, File shader) throws IOException, CompileExceptionError {
        this.options = options;
        this.glslangExe = glslangExe;
        this.config = config;
        this.shader = shader;
        this.limits = getValidationLimits(glslangExe);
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

    static CompileExceptionError compileError(ShaderModule module, String reason) {
        String stage = switch (module.desc.type) {
            case SHADER_TYPE_VERTEX -> "vertex";
            case SHADER_TYPE_FRAGMENT -> "fragment";
            case SHADER_TYPE_COMPUTE -> "compute";
        };
        String path = module.desc.getDiagnosticPath();
        String resource = path == null || path.isBlank() ? "" : " '" + path + "'";
        return new CompileExceptionError("Failed to compile " + stage + " shader" + resource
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

    Map<ShaderDesc.ShaderType, byte[]> compile(List<ShaderModule> modules, Map<ShaderDesc.ShaderType, byte[]> sources)
            throws IOException, CompileExceptionError {
        Map<ShaderDesc.ShaderType, String> failures = new EnumMap<>(ShaderDesc.ShaderType.class);
        for (ShaderModule module : modules) {
            String error = getValidationError(module, sources.get(module.desc.type));
            if (error != null) {
                // Legacy GLSL has no SPIR-V input for a retry.
                if (module.unoptimizedSpirv == null) {
                    throw compileError(module, error);
                }
                failures.put(module.desc.type, error);
            }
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
            for (ShaderModule module : variant.shaderModules) {
                ShaderDesc.ShaderType stage = module.desc.type;
                String error = getValidationError(module, retry.get(stage));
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

    private static String disableLimitOption(String limits, String option) throws CompileExceptionError {
        limits = limits.replace(option + " 1", option + " 0");
        if (!limits.contains(option + " 0")) {
            throw new CompileExceptionError("Unable to disable glslang option " + option + " for GLSL ES 1.00");
        }
        return limits;
    }

    // The bundled glslang defaults are the same for every program. Query them once
    // and keep the temporary config file local to each pipeline.
    private static synchronized ValidationLimits getValidationLimits(String glslangExe) throws IOException, CompileExceptionError {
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
        // Without an active draw-buffers directive ES 1.00 only permits gl_FragData[0].
        String singleOutput = limits.replaceFirst("(?m)^MaxDrawBuffers\\h+\\d+", "MaxDrawBuffers 1");
        validationLimits = new ValidationLimits(singleOutput, limits);
        return validationLimits;
    }

    private String getValidationError(ShaderModule module, byte[] source) throws IOException {
        String glsl = new String(source, StandardCharsets.UTF_8);
        String stage = ShaderCompilePipeline.ShaderTypeToSpirvStage(module.desc.type);
        // The build and editor paths convert arrays after cross-compilation.
        // Validate the same page samplers while leaving their variant metadata intact.
        if (glsl.contains("sampler2DArray")) {
            ShaderUtil.Common.GLSLCompileResult lowered = ShaderUtil.VariantTextureArrayFallback.transform(
                    glsl, options.maxPageCount, LANGUAGE);
            if (lowered != null) {
                glsl = lowered.source;
            }
        }

        // Only a shader that tests extension availability has a second path to check.
        // Let glslang preprocess each path so nested guards and macros remain effective.
        if (glsl.contains("GL_EXT_draw_buffers") && DRAW_BUFFERS_GUARD.matcher(glsl).find()) {
            String error = validate(stage, glsl, false);
            if (error != null) {
                return "Invalid shader without GL_EXT_draw_buffers:\n" + error;
            }
        }
        return validate(stage, glsl, true);
    }

    private Result preprocess(String stage, String glsl, boolean drawBuffersSupported) throws IOException {
        FileUtils.writeStringToFile(shader, glsl, StandardCharsets.UTF_8);
        List<String> args = new ArrayList<>(List.of(glslangExe, "--quiet", "-w", "-E", "-S", stage));
        if (drawBuffersSupported) {
            args.add("-DGL_EXT_draw_buffers=1");
        }
        args.add(shader.getAbsolutePath());
        return Exec.execResult(args.toArray(new String[0]));
    }

    private String validate(String stage, String glsl, boolean drawBuffersSupported) throws IOException {
        // Only active directives and outputs count. Expand macros before emulating
        // the extension, since glslang cannot detect mixed outputs after renaming.
        boolean drawBuffers = false;
        if (glsl.contains("GL_EXT_draw_buffers")) {
            Result result = preprocess(stage, glsl, drawBuffersSupported);
            if (result.ret != 0) {
                return validationError(result);
            }
            glsl = new String(result.stdOutErr, StandardCharsets.UTF_8);
            var directives = DRAW_BUFFERS_DIRECTIVE.matcher(glsl);
            while (directives.find()) {
                String behavior = directives.group(2);
                // An unconditional require rules out the no-extension path.
                // An enable alone cannot make an unavailable extension work.
                if (!drawBuffersSupported && behavior.equals("require")) {
                    return null;
                }
                drawBuffers = drawBuffersSupported && !behavior.equals("disable");
            }
            // Keep "all : disable" effective for other extensions as well.
            glsl = directives.replaceAll(match -> match.group(1).equals("all") ? match.group() : "");
        }

        List<String> args = new ArrayList<>(List.of(glslangExe, "--quiet", "-l", "-S", stage));
        if (drawBuffers) {
            var color = FRAG_COLOR.matcher(glsl);
            var data = FRAG_DATA.matcher(glsl);
            if (color.find() && data.find()) {
                long line = glsl.substring(0, Math.max(color.end(), data.end())).lines().count();
                return "ERROR: generated shader line " + line + ": Cannot use both gl_FragColor and gl_FragData.";
            }
            // glslang rejects loop indices on the built-in array. Validate the
            // same subscripts on an ordinary array without shifting line numbers.
            String outputs = "dm_FragData";
            while (glsl.contains(outputs)) {
                outputs += "0";
            }
            args.add("--preamble-text");
            args.add("mediump vec4 " + outputs + "[gl_MaxDrawBuffers];");
            glsl = data.replaceAll(outputs);
        }
        String requiredLimits = drawBuffers ? limits.drawBuffers() : limits.singleOutput();
        if (!requiredLimits.equals(activeLimits)) {
            FileUtils.writeStringToFile(config, requiredLimits, StandardCharsets.UTF_8);
            activeLimits = requiredLimits;
        }
        FileUtils.writeStringToFile(shader, glsl, StandardCharsets.UTF_8);
        args.add(config.getAbsolutePath());
        args.add(shader.getAbsolutePath());
        Result result = Exec.execResult(args.toArray(new String[0]));
        return result.ret == 0 ? null : validationError(result);
    }

    private String validationError(Result result) {
        // glslang's line numbers refer to the generated ES 1.00 source, not the project file.
        return new String(result.stdOutErr, StandardCharsets.UTF_8).replace(shader.getAbsolutePath() + ":", "generated shader line ");
    }
}
