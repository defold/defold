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
import com.dynamo.bob.util.Exec;
import com.dynamo.bob.util.Exec.Result;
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
import java.util.regex.Matcher;
import java.util.regex.Pattern;

// Validate the generated ES 1.00 sources exactly as a program, including any
// texture page conversion. Keep validation workarounds out of the packaged text.
final class Gles100Validator {
    private static final ShaderType VERTEX = ShaderType.SHADER_TYPE_VERTEX;
    private static final ShaderType FRAGMENT = ShaderType.SHADER_TYPE_FRAGMENT;
    private static final String DRAW_BUFFERS = "GL_EXT_draw_buffers";
    private static final String FRAGMENT_HIGH_PRECISION = "GL_FRAGMENT_PRECISION_HIGH";
    private static final String INITIALIZER_EXTENSION = "GL_EXT_shader_non_constant_global_initializers";
    private static final Pattern EXTENSION_DIRECTIVE = Pattern.compile(
            "^\\h*#\\h*extension\\h+(\\w+)\\h*:\\h*(require|enable|warn|disable)\\b", Pattern.MULTILINE);
    private static final Pattern ERROR_DIRECTIVE = Pattern.compile("^\\h*#\\h*error\\b.*", Pattern.MULTILINE);
    private static final Pattern GUARD = Pattern.compile(
            "^\\h*#\\h*(?:if|ifdef|ifndef|elif|define)\\b.*", Pattern.MULTILINE);
    private static final Pattern OPTIONAL_CAPABILITY = Pattern.compile(
            "\\b(?:GL_EXT_draw_buffers|GL_OES_standard_derivatives|GL_EXT_shader_texture_lod|GL_EXT_frag_depth|"
                    + FRAGMENT_HIGH_PRECISION + ")\\b");
    private static final Pattern FRAG_COLOR = Pattern.compile("\\bgl_FragColor\\b");
    private static final Pattern FRAG_DATA = Pattern.compile("\\bgl_FragData(?=[\\s)]*\\[)");
    private static final Pattern EXTENSION_OR_OUTPUT = Pattern.compile(
            EXTENSION_DIRECTIVE.pattern() + "|" + FRAG_DATA.pattern(), Pattern.MULTILINE);
    private static final Pattern INVARIANT_SYMBOL = Pattern.compile("'(\\w+)' \\( invariant\\b");
    private static final Pattern INVARIANT_FRONT_FACING = Pattern.compile("\\binvariant\\s+gl_FrontFacing\\b");
    private static final Pattern TREE_NODE = Pattern.compile("^\\d+:(\\d+|\\?)( +)(\\S.*)", Pattern.MULTILINE);
    private static final Pattern CODE_LINE = Pattern.compile("^\\h*[^\\s#]", Pattern.MULTILINE);
    private static final Pattern WEBGL_RESERVED_NAME = Pattern.compile("\\b_?webgl_\\w*");
    private static final Pattern FOR_LOOP = Pattern.compile("\\bfor\\b");
    private static final Pattern LEGACY_PREFIX_UPDATE = Pattern.compile(
            "(\\bfor\\s*\\([^;{}]*;[^;{}]*;[\\s(]*)(\\+\\+|--)([\\s(]*[a-zA-Z_]\\w*)([\\s)]*\\))");

    record Validation(Map<ShaderType, String> failures, String linkError) {}

    private record Stage(String error, Set<String> varyings, Set<String> invariants, String preamble) {
        static Stage failed(String error) {
            return new Stage(error, Set.of(), Set.of(), null);
        }
    }

    private record ValidationLimits(String withoutDrawBuffers, String withDrawBuffers) {}

    // A WebGL shader may use gl_FragData both before and after a directive.
    // The validation preamble applies to both stages, so reserve names in both.
    private record OutputArrays(String single, String multiple) {
        static OutputArrays create(String glsl, String vertexSource) {
            String name = "dm_FragData";
            while (glsl.contains(name) || (vertexSource != null && vertexSource.contains(name))) {
                name += "0";
            }
            return new OutputArrays(name, name + "Multi");
        }

        String preamble() {
            return "mediump vec4 " + single + "[1], " + multiple + "[gl_MaxDrawBuffers];";
        }

        boolean isRead(String node) {
            return node.startsWith("'" + single + "'") || node.startsWith("'" + multiple + "'");
        }
    }

    private static ValidationLimits validationLimits;

    private final String glslangExe;
    private final ValidationLimits limits;
    private final File config;
    private final File vertex;
    private final File fragment;
    private final boolean webGL;
    private String activeLimits;

    Gles100Validator(String glslangExe, File config, File vertex, File fragment, boolean webGL)
            throws IOException, CompileExceptionError {
        this.glslangExe = glslangExe;
        this.config = config;
        this.vertex = vertex;
        this.fragment = fragment;
        this.webGL = webGL;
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
    private static synchronized ValidationLimits getValidationLimits(String glslangExe)
            throws IOException, CompileExceptionError {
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
        // gl_MaxDrawBuffers is one only when the context lacks draw-buffer support.
        String withoutDrawBuffers = limits.replaceFirst("(?m)^MaxDrawBuffers\\h+\\d+", "MaxDrawBuffers 1");
        validationLimits = new ValidationLimits(withoutDrawBuffers, limits);
        return validationLimits;
    }

    Validation validate(String vs, String fs) throws IOException {
        // Both stages see the same capabilities. Check only those referenced
        // by this program, including mixed availability.
        List<String> guarded = new ArrayList<>();
        collectCapabilities(vs, guarded);
        collectCapabilities(fs, guarded);
        for (int mask = 0; mask < (1 << guarded.size()); ++mask) {
            List<String> unavailable = new ArrayList<>();
            for (int i = 0; i < guarded.size(); ++i) {
                if ((mask & (1 << i)) != 0) unavailable.add(guarded.get(i));
            }
            Validation result = validateProgram(maskGuards(vs, unavailable), maskGuards(fs, unavailable), unavailable);
            if (!result.failures.isEmpty() || result.linkError != null) return result;
        }
        return new Validation(Map.of(), null);
    }

    private static void collectCapabilities(String source, List<String> guarded) {
        if (source == null) return;
        // An array bound can depend on draw-buffer support without an explicit #ifdef.
        if (source.contains("gl_MaxDrawBuffers") && !guarded.contains(DRAW_BUFFERS)) guarded.add(DRAW_BUFFERS);
        if (!OPTIONAL_CAPABILITY.matcher(source).find()) return;
        var lines = GUARD.matcher(source);
        while (lines.find()) {
            var macros = OPTIONAL_CAPABILITY.matcher(lines.group());
            while (macros.find()) {
                if (!guarded.contains(macros.group())) guarded.add(macros.group());
            }
        }
    }

    // glslang predefines these macros and forbids undefining GL_ names.
    // Substitute an undefined identifier in guards only, keeping directives
    // intact for preprocessing and leaving the packaged source untouched.
    private static String maskGuards(String source, List<String> unavailable) {
        if (source == null || unavailable.isEmpty()) return source;
        String unused = "dm_UnavailableCapability";
        while (source.contains(unused)) unused += "0";
        String undefined = unused;
        return GUARD.matcher(source).replaceAll(line -> Matcher.quoteReplacement(
                OPTIONAL_CAPABILITY.matcher(line.group()).replaceAll(
                        name -> unavailable.contains(name.group()) ? undefined : name.group())));
    }

    // glslang requires postfix updates for ES 1.00. The value is discarded
    // only if the match reaches the closing parenthesis of the for header.
    static String normalizeLegacyLoopUpdates(String source) {
        return LEGACY_PREFIX_UPDATE.matcher(source).replaceAll(match -> {
            String header = match.group();
            if (header.chars().filter(c -> c == '(').count() != header.chars().filter(c -> c == ')').count()) {
                return Matcher.quoteReplacement(header);
            }
            return "$1$3$2$4";
        });
    }

    // Keep individual stage diagnostics so only stages that fail compilation
    // are retried. Link the same files after both stages pass their checks.
    private Validation validateProgram(String vs, String fs, List<String> unavailable) throws IOException {
        Map<ShaderType, String> failures = new EnumMap<>(ShaderType.class);
        // Precision support affects guards but must never generate an #extension directive.
        List<String> missingExtensions = unavailable.stream()
                .filter(name -> !name.equals(FRAGMENT_HIGH_PRECISION)).toList();
        // Both stages and the linker must see the same gl_MaxDrawBuffers.
        // The fragment directive controls only the number of writable outputs.
        String requiredLimits = missingExtensions.contains(DRAW_BUFFERS)
                ? limits.withoutDrawBuffers() : limits.withDrawBuffers();
        if (!requiredLimits.equals(activeLimits)) {
            FileUtils.writeStringToFile(config, requiredLimits, StandardCharsets.UTF_8);
            activeLimits = requiredLimits;
        }
        Stage vert = vs == null ? null : validateStage(vertex, vs, missingExtensions, null);
        Stage frag = fs == null ? null : validateStage(fragment, fs, missingExtensions, vs);
        // An explicit extension requirement excludes this device configuration.
        if ((vs != null && vert == null) || (fs != null && frag == null)) {
            return new Validation(failures, null);
        }
        String context = unavailable.isEmpty()
                ? "" : "Invalid shader without " + String.join(", ", unavailable) + ":\n";
        if (vert != null && vert.error != null) failures.put(VERTEX, context + vert.error);
        if (frag != null && frag.error != null) failures.put(FRAGMENT, context + frag.error);
        if (failures.isEmpty() && vert != null && frag != null) {
            String error = link(vert, frag);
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

    // On #error glslang discards all output, including active extension directives.
    // Probe only for requirements. Never compile or package the probe's output.
    private boolean requiresUnavailableExtension(File shader, String glsl, List<String> unavailable)
            throws IOException {
        if (unavailable.isEmpty() || !glsl.contains("require")) return false;
        String probe = ERROR_DIRECTIVE.matcher(glsl).replaceAll("");
        if (probe.equals(glsl)) return false;
        Result result = preprocess(shader, probe, !unavailable.contains(DRAW_BUFFERS));
        if (result.ret != 0) return false;
        String expanded = new String(result.stdOutErr, StandardCharsets.UTF_8);
        return EXTENSION_DIRECTIVE.matcher(expanded).results()
                .anyMatch(d -> unavailable.contains(d.group(1)) && d.group(2).equals("require"));
    }

    // WebGL reserves these prefixes in shader code, but permits macro names
    // and inactive declarations that disappear during preprocessing.
    private static String reservedWebGLNameError(String expanded) {
        int line = 0;
        for (String text : expanded.lines().toList()) {
            ++line;
            if (text.stripLeading().startsWith("#")) continue;
            var name = WEBGL_RESERVED_NAME.matcher(text);
            if (name.find()) {
                return "ERROR: generated shader line " + line
                        + ": Identifier '" + name.group() + "' is reserved by WebGL.";
            }
        }
        return null;
    }

    // A missing required extension excludes this configuration from validation.
    // Other stage errors still have to be reported with the original shader path.
    private Stage validateStage(File shader, String glsl, List<String> unavailable, String vertexSource)
            throws IOException {
        boolean checkNames = webGL && glsl.contains("webgl_");
        boolean checkFrontFacing = shader == fragment && glsl.contains("invariant") && glsl.contains("gl_FrontFacing");
        boolean checkOutputs = shader == fragment && glsl.contains("gl_FragData");
        boolean checkLoopUpdates = (glsl.contains("++") || glsl.contains("--")) && FOR_LOOP.matcher(glsl).find();
        // Native ES restricts all directives. WebGL only restricts disable,
        // but "all : warn" can enable draw buffers without naming them.
        boolean checkExtensions = glsl.contains(DRAW_BUFFERS)
                || ((!webGL || !unavailable.isEmpty() || glsl.contains("warn") || glsl.contains("disable"))
                        && EXTENSION_DIRECTIVE.matcher(glsl).find());
        if (!checkNames && !checkFrontFacing && !checkOutputs && !checkLoopUpdates && !checkExtensions) {
            return compileStage(shader, glsl, null);
        }

        // Only active declarations, directives and loop updates count.
        Result result = preprocess(shader, glsl, !unavailable.contains(DRAW_BUFFERS));
        if (result.ret != 0) {
            if (requiresUnavailableExtension(shader, glsl, unavailable)) return null;
            return Stage.failed(validationError(result));
        }
        String expanded = new String(result.stdOutErr, StandardCharsets.UTF_8);
        var data = FRAG_DATA.matcher(expanded);
        OutputArrays outputs = checkOutputs && data.find() ? OutputArrays.create(expanded, vertexSource) : null;
        Source source = applyExtensionDirectives(expanded, unavailable, outputs);
        if (source == null) return null;
        if (source.error != null) return Stage.failed(source.error);
        if (outputs != null) {
            var color = FRAG_COLOR.matcher(expanded);
            if (color.find()) {
                long line = expanded.substring(0, Math.max(color.end(), data.end())).lines().count();
                return Stage.failed("ERROR: generated shader line " + line
                        + ": Cannot use both gl_FragColor and gl_FragData.");
            }
        }
        if (checkNames) {
            String error = reservedWebGLNameError(expanded);
            if (error != null) return Stage.failed(error);
        }
        // Unlike the coordinate inputs, gl_FrontFacing cannot be declared
        // invariant. An unused declaration disappears from glslang's tree.
        if (checkFrontFacing) {
            var declaration = INVARIANT_FRONT_FACING.matcher(expanded);
            if (declaration.find()) {
                long line = expanded.substring(0, declaration.end()).lines().count();
                return Stage.failed("ERROR: generated shader line " + line + ": gl_FrontFacing cannot be invariant.");
            }
        }

        // Comments and directives can hide standalone updates until preprocessing.
        // Other uses of the same operator or macro may need its value.
        String code = checkLoopUpdates ? normalizeLegacyLoopUpdates(source.glsl) : source.glsl;
        return compileStage(shader, code, outputs);
    }

    private record Source(String glsl, String error) {}

    // glslang does not implement GL_EXT_draw_buffers. Track it separately while
    // removing directives for extensions that are absent on this device.
    private Source applyExtensionDirectives(String expanded, List<String> unavailable, OutputArrays outputs) {
        boolean multipleOutputs = false;
        String error = null;
        var code = CODE_LINE.matcher(expanded);
        int firstToken = code.find() ? code.start() : expanded.length();
        var tokens = (outputs == null ? EXTENSION_DIRECTIVE : EXTENSION_OR_OUTPUT).matcher(expanded);
        StringBuilder adjusted = new StringBuilder();
        while (tokens.find()) {
            String name = tokens.group(1);
            if (name == null) {
                // glslang rejects loop indices on the built-in array. Redirect each
                // subscript to an ordinary array sized for the directive in effect here.
                tokens.appendReplacement(adjusted, multipleOutputs ? outputs.multiple : outputs.single);
                continue;
            }
            String behavior = tokens.group(2);
            if (unavailable.contains(name) && behavior.equals("require")) return null;
            // Check before stripping the directive. A later requirement may
            // still exclude this configuration, so defer reporting the error.
            if (error == null && tokens.start() > firstToken && (!webGL || behavior.equals("disable"))) {
                long line = expanded.substring(0, tokens.end()).lines().count();
                error = "ERROR: generated shader line " + line + ": #extension " + name
                        + " : " + behavior + " must precede all non-preprocessor tokens.";
            }
            if (name.equals(DRAW_BUFFERS) || name.equals("all")) {
                multipleOutputs = !unavailable.contains(DRAW_BUFFERS) && !behavior.equals("disable");
            }
            if (name.equals(DRAW_BUFFERS) || unavailable.contains(name)) {
                tokens.appendReplacement(adjusted, "");
            } else if (name.equals("all") && behavior.equals("warn") && !unavailable.isEmpty()) {
                // Undo "all : warn" for unavailable extensions and restore diagnostic line numbers.
                tokens.appendReplacement(adjusted, "$0");
                for (String extension : unavailable) {
                    if (!extension.equals(DRAW_BUFFERS)) {
                        adjusted.append("\n#extension ").append(extension).append(" : disable");
                    }
                }
                adjusted.append("\n#line ").append(expanded.substring(0, tokens.end()).lines().count() + 1);
            }
        }
        return new Source(tokens.appendTail(adjusted).toString(), error);
    }

    private Stage compileStage(File shader, String glsl, OutputArrays outputs) throws IOException {
        FileUtils.writeStringToFile(shader, glsl, StandardCharsets.UTF_8);
        String preamble = outputs == null ? null : outputs.preamble();
        List<String> args = linkArguments(preamble);
        args.add("-q");
        args.add("--reflect-intermediate-io");
        // A declared vertex output is enough, even if unwritten. Fragment
        // inputs count only when read, including reads in uncalled functions.
        args.add(shader == vertex ? "--reflect-all-io-variables" : "--keep-uncalled");
        // Only glslang's syntax tree includes the resolved invariant qualifier.
        boolean checkInvariance = glsl.contains("invariant");
        // A shader can enable the extension itself and suppress glslang's
        // non-constant initializer diagnostic. Inspect its tree on the first pass.
        boolean checkInitializers = webGL && glsl.contains(INITIALIZER_EXTENSION);
        boolean printTree = checkInvariance || checkInitializers;
        if (printTree) args.add("-i");
        args.add(shader.getAbsolutePath());
        Result result = Exec.execResult(args.toArray(new String[0]));
        // ES 1.00 requires constant initializers. WebGL permits a subset of
        // glslang's extension, so inspect the resolved expressions on demand.
        String reflection = new String(result.stdOutErr, StandardCharsets.UTF_8);
        if (webGL && reflection.contains("non-constant global initializer")) {
            checkInitializers = true;
            if (!printTree) args.add("-i");
            result = compileWebGLInitializers(shader, glsl, args);
            reflection = new String(result.stdOutErr, StandardCharsets.UTF_8);
        }
        if (result.ret != 0) return Stage.failed(validationError(result));
        if (checkInitializers) {
            String error = webGLInitializerError(reflection, outputs);
            if (error != null) return Stage.failed(error);
        }

        Set<String> varyings = reflectedVaryings(reflection, shader == vertex);
        Set<String> invariants = checkInvariance ? reflectedInvariants(reflection) : Set.of();
        return new Stage(null, varyings, invariants, preamble);
    }

    private Result compileWebGLInitializers(File shader, String glsl, List<String> args) throws IOException {
        // Draw-buffer directives have already been handled. Expand any remaining
        // guards so the extension follows #version and any #extension all : disable.
        Result expanded = preprocess(shader, glsl, false);
        if (expanded.ret != 0) return expanded;
        String source = new String(expanded.stdOutErr, StandardCharsets.UTF_8);
        var code = CODE_LINE.matcher(source);
        if (code.find()) {
            long line = source.substring(0, code.start()).lines().count() + 1;
            source = code.replaceFirst("#extension " + INITIALIZER_EXTENSION + " : enable\n"
                    + "#line " + line + "\n$0");
        }
        FileUtils.writeStringToFile(shader, source, StandardCharsets.UTF_8);
        return Exec.execResult(args.toArray(new String[0]));
    }

    // glslang indents each tree level by two spaces. Global declarations are
    // top-level Sequences of assignments. Inspect only their operands, skipping
    // function bodies and linker objects. glslang rejects user calls itself.
    private static String webGLInitializerError(String tree, OutputArrays outputs) {
        var nodes = TREE_NODE.matcher(tree);
        boolean declaration = false;
        while (nodes.find()) {
            int depth = nodes.group(2).length() / 2;
            String node = nodes.group(3);
            if (depth <= 1) {
                declaration = node.equals("Sequence");
                continue;
            }
            if (!declaration || depth <= 2) continue;

            // glslang prints dFdx and dFdy as dPdx and dPdy. A derivative
            // folded to a constant no longer has a call node.
            if (node.startsWith("dPdx (") || node.startsWith("dPdy (") || node.startsWith("fwidth (")) {
                return "ERROR: generated shader line " + nodes.group(1)
                        + ": WebGL global initializers cannot use non-constant derivatives. "
                        + "Move the derivative call into a function.";
            }
            boolean invalidRead = node.startsWith("'") && (node.startsWith("'gl_")
                    || (outputs != null && outputs.isRead(node))
                    || !(node.contains("( uniform ") || node.contains("( global ") || node.contains("( const ")));
            boolean textureLookup = node.startsWith("texture") && !node.contains(": ");
            if (invalidRead || textureLookup || node.contains("first child")
                    || node.contains("-Increment") || node.contains("-Decrement")) {
                return "ERROR: generated shader line " + nodes.group(1)
                        + ": WebGL global initializers cannot access stage inputs, built-ins or textures, "
                        + "or modify other variables.";
            }
        }
        return null;
    }

    private static Set<String> reflectedInvariants(String reflection) {
        Set<String> invariants = new HashSet<>();
        var symbols = INVARIANT_SYMBOL.matcher(reflection);
        while (symbols.find()) invariants.add(symbols.group(1));
        return invariants;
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
    // missing vertex outputs and mismatched invariant qualifiers.
    private static Set<String> reflectedVaryings(String reflection, boolean vertex) {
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

    private String link(Stage vert, Stage frag) throws IOException {
        List<String> args = linkArguments(frag.preamble);
        args.add(vertex.getAbsolutePath());
        args.add(fragment.getAbsolutePath());
        Result result = Exec.execResult(args.toArray(new String[0]));
        if (result.ret != 0) return validationError(result);

        // Built-in fragment coordinates derive from differently named vertex
        // outputs. Only the fragment input imposes an invariance requirement.
        if (frag.invariants.contains("gl_FragCoord") && !vert.invariants.contains("gl_Position")) {
            return "Invariant gl_FragCoord requires invariant gl_Position in the vertex shader.";
        }
        if (frag.invariants.contains("gl_PointCoord") && !vert.invariants.contains("gl_PointSize")) {
            return "Invariant gl_PointCoord requires invariant gl_PointSize in the vertex shader.";
        }
        for (String input : frag.varyings) {
            if (!vert.varyings.contains(input)) {
                return "Fragment varying '" + input + "' has no matching vertex output.";
            }
            if (vert.invariants.contains(input) != frag.invariants.contains(input)) {
                return "Varying '" + input + "' must have the same invariant qualifier in both stages.";
            }
        }
        return null;
    }

    private String validationError(Result result) {
        // glslang also prints the syntax tree and reflection on failure.
        String message = new String(result.stdOutErr, StandardCharsets.UTF_8);
        int tree = message.indexOf("Shader version:");
        if (tree >= 0) message = message.substring(0, tree);
        int reflection = message.indexOf("Uniform reflection:");
        if (reflection >= 0) message = message.substring(0, reflection);
        return message.replace(vertex.getAbsolutePath() + ":", "generated shader line ")
                .replace(fragment.getAbsolutePath() + ":", "generated shader line ");
    }
}
