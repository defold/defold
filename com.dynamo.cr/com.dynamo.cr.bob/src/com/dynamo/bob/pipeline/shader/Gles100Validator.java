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
import com.dynamo.bob.util.Exec;
import com.dynamo.bob.util.Exec.Result;
import com.dynamo.graphics.proto.Graphics.ShaderDesc;
import com.dynamo.graphics.proto.Graphics.ShaderDesc.ShaderType;
import org.apache.commons.io.FileUtils;

import java.io.File;
import java.io.IOException;
import java.nio.charset.StandardCharsets;
import java.util.ArrayList;
import java.util.EnumMap;
import java.util.HashSet;
import java.util.List;
import java.util.Map;
import java.util.Set;
import java.util.regex.Pattern;

// Validate the generated ES 1.00 sources exactly as a program, including any
// texture page conversion. Only the validation copies emulate draw buffers.
final class Gles100Validator {
    private static final ShaderType VERTEX = ShaderType.SHADER_TYPE_VERTEX;
    private static final ShaderType FRAGMENT = ShaderType.SHADER_TYPE_FRAGMENT;
    private static final Pattern DRAW_BUFFERS_DIRECTIVE = Pattern.compile(
            "^\\h*#\\h*extension\\h+(GL_EXT_draw_buffers|all)\\h*:\\h*(require|enable|disable)\\b", Pattern.MULTILINE);
    private static final Pattern DRAW_BUFFERS_GUARD = Pattern.compile(
            "^\\h*#\\h*(?:if|ifdef|ifndef|elif)\\b.*\\bGL_EXT_draw_buffers\\b", Pattern.MULTILINE);
    private static final Pattern FRAG_COLOR = Pattern.compile("\\bgl_FragColor\\b");
    private static final Pattern FRAG_DATA = Pattern.compile("\\bgl_FragData\\b");

    record Validation(Map<ShaderType, String> failures, String linkError) {}
    private record Stage(String error, Set<String> varyings, String preamble) {
        static Stage failed(String error) {
            return new Stage(error, Set.of(), null);
        }
    }

    private record ValidationLimits(String singleOutput, String drawBuffers) {}
    private static ValidationLimits validationLimits;

    private final String glslangExe;
    private final ValidationLimits limits;
    private final File config;
    private final File vertex;
    private final File fragment;
    private String activeLimits;

    Gles100Validator(String glslangExe, File config, File vertex, File fragment) throws IOException, CompileExceptionError {
        this.glslangExe = glslangExe;
        this.config = config;
        this.vertex = vertex;
        this.fragment = fragment;
        this.limits = getValidationLimits(glslangExe);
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

    Validation validate(Map<ShaderType, byte[]> sources, int maxPageCount) throws IOException {
        String vs = validationSource(sources.get(VERTEX), maxPageCount);
        String fs = validationSource(sources.get(FRAGMENT), maxPageCount);
        if (hasDrawBufferGuard(vs) || hasDrawBufferGuard(fs)) {
            Validation fallback = validateProgram(vs, fs, false);
            if (!fallback.failures.isEmpty() || fallback.linkError != null) {
                return fallback;
            }
        }
        return validateProgram(vs, fs, true);
    }

    private static boolean hasDrawBufferGuard(String source) {
        return source != null && source.contains("GL_EXT_draw_buffers") && DRAW_BUFFERS_GUARD.matcher(source).find();
    }

    private static String validationSource(byte[] source, int maxPageCount) {
        if (source == null) return null;
        String glsl = new String(source, StandardCharsets.UTF_8);
        if (glsl.contains("sampler2DArray")) {
            ShaderUtil.Common.GLSLCompileResult lowered = ShaderUtil.VariantTextureArrayFallback.transform(
                    glsl, maxPageCount, ShaderDesc.Language.LANGUAGE_GLES_SM100);
            if (lowered != null) return lowered.source;
        }
        return glsl;
    }

    // Keep individual stage diagnostics so only stages that fail compilation
    // are retried. Link the same files after both stages pass their checks.
    private Validation validateProgram(String vs, String fs, boolean drawBuffersSupported) throws IOException {
        Map<ShaderType, String> failures = new EnumMap<>(ShaderType.class);
        Stage vert = vs == null ? null : validateStage(vertex, vs, drawBuffersSupported);
        Stage frag = fs == null ? null : validateStage(fragment, fs, drawBuffersSupported);
        // An explicit extension requirement excludes this device configuration.
        if ((vs != null && vert == null) || (fs != null && frag == null)) {
            return new Validation(failures, null);
        }
        String context = drawBuffersSupported ? "" : "Invalid shader without GL_EXT_draw_buffers:\n";
        if (vert != null && vert.error != null) failures.put(VERTEX, context + vert.error);
        if (frag != null && frag.error != null) failures.put(FRAGMENT, context + frag.error);
        if (failures.isEmpty() && vert != null && frag != null) {
            String error = link(vert, frag, vs, drawBuffersSupported);
            if (error != null) return new Validation(failures, context + error);
        }
        return new Validation(failures, null);
    }

    private Result preprocess(File shader, String glsl, boolean drawBuffersSupported) throws IOException {
        FileUtils.writeStringToFile(shader, glsl, StandardCharsets.UTF_8);
        List<String> args = new ArrayList<>(List.of(glslangExe, "--quiet", "-w", "-E"));
        if (drawBuffersSupported) args.add("-DGL_EXT_draw_buffers=1");
        args.add(shader.getAbsolutePath());
        return Exec.execResult(args.toArray(new String[0]));
    }

    private Stage validateStage(File shader, String glsl, boolean drawBuffersSupported) throws IOException {
        // Only active directives and outputs count. Expand macros before emulating
        // the extension, since glslang cannot detect mixed outputs after renaming.
        boolean drawBuffers = false;
        if (glsl.contains("GL_EXT_draw_buffers")) {
            Result result = preprocess(shader, glsl, drawBuffersSupported);
            if (result.ret != 0) {
                return Stage.failed(validationError(result));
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

        String preamble = null;
        if (shader == fragment && drawBuffers) {
            var color = FRAG_COLOR.matcher(glsl);
            var data = FRAG_DATA.matcher(glsl);
            if (color.find() && data.find()) {
                long line = glsl.substring(0, Math.max(color.end(), data.end())).lines().count();
                return Stage.failed("ERROR: generated shader line " + line + ": Cannot use both gl_FragColor and gl_FragData.");
            }
            // glslang rejects loop indices on the built-in array. Validate the
            // same subscripts on an ordinary array without shifting line numbers.
            String outputs = "dm_FragData";
            while (glsl.contains(outputs)) {
                outputs += "0";
            }
            preamble = "mediump vec4 " + outputs + "[gl_MaxDrawBuffers];";
            glsl = data.replaceAll(outputs);
        }
        String requiredLimits = drawBuffers ? limits.drawBuffers() : limits.singleOutput();
        if (!requiredLimits.equals(activeLimits)) {
            FileUtils.writeStringToFile(config, requiredLimits, StandardCharsets.UTF_8);
            activeLimits = requiredLimits;
        }
        FileUtils.writeStringToFile(shader, glsl, StandardCharsets.UTF_8);
        List<String> args = linkArguments(preamble);
        args.add("-q");
        args.add("--reflect-intermediate-io");
        args.add(shader.getAbsolutePath());
        Result result = Exec.execResult(args.toArray(new String[0]));
        if (result.ret != 0) return Stage.failed(validationError(result));
        String reflection = new String(result.stdOutErr, StandardCharsets.UTF_8);
        return new Stage(null, activeVaryings(reflection, shader == vertex), preamble);
    }

    private List<String> linkArguments(String preamble) {
        List<String> args = new ArrayList<>(List.of(glslangExe, "--quiet", "-l", config.getAbsolutePath()));
        if (preamble != null) {
            args.add("--preamble-text");
            args.add(preamble);
        }
        return args;
    }

    // glslang checks types and uniform precision at link time but permits
    // missing vertex outputs. Its per-stage reflection lists active varyings.
    private static Set<String> activeVaryings(String reflection, boolean vertex) {
        String section = vertex ? "Pipeline output reflection:" : "Pipeline input reflection:";
        Set<String> names = new HashSet<>();
        boolean found = false;
        for (String line : reflection.lines().toList()) {
            if (!found) {
                found = line.equals(section);
                continue;
            }
            int end = line.indexOf(':');
            if (end < 0) break;
            if (!line.startsWith("gl_")) names.add(line.substring(0, end));
        }
        return names;
    }

    private String link(Stage vert, Stage frag, String vs, boolean drawBuffersSupported) throws IOException {
        List<String> args = linkArguments(frag.preamble);
        args.add(vertex.getAbsolutePath());
        args.add(fragment.getAbsolutePath());
        Result result = Exec.execResult(args.toArray(new String[0]));
        if (result.ret != 0) return validationError(result);

        String declarations = null;
        for (String input : frag.varyings) {
            if (vert.varyings.contains(input)) continue;
            // A declared but unwritten output is absent from glslang reflection.
            // Check the active declarations, including macro-generated names.
            if (declarations == null) {
                Result expanded = preprocess(vertex, vs, drawBuffersSupported);
                if (expanded.ret != 0) return validationError(expanded);
                declarations = new String(expanded.stdOutErr, StandardCharsets.UTF_8);
            }
            if (!Pattern.compile("\\bvarying\\b[^;]*\\b" + Pattern.quote(input) + "\\b").matcher(declarations).find()) {
                return "Fragment varying '" + input + "' has no matching vertex output.";
            }
        }
        return null;
    }

    private String validationError(Result result) {
        // Reflection follows the diagnostics on stdout, even when compilation fails.
        String message = new String(result.stdOutErr, StandardCharsets.UTF_8);
        int reflection = message.indexOf("Uniform reflection:");
        if (reflection >= 0) message = message.substring(0, reflection);
        return message.replace(vertex.getAbsolutePath() + ":", "generated shader line ")
                .replace(fragment.getAbsolutePath() + ":", "generated shader line ");
    }
}
