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

package com.dynamo.bob.pipeline;

import com.dynamo.bob.Bob;
import com.dynamo.bob.CompileExceptionError;
import com.dynamo.bob.Platform;
import com.dynamo.bob.pipeline.shader.SPIRVReflector;
import com.dynamo.bob.pipeline.shader.ShaderCompilePipeline;
import com.dynamo.bob.util.Exec;
import com.dynamo.graphics.proto.Graphics.ShaderDesc;
import org.junit.Rule;
import org.junit.Test;
import org.junit.rules.TemporaryFolder;

import java.io.IOException;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.nio.file.Path;
import java.util.ArrayList;
import java.util.List;

import static com.dynamo.bob.pipeline.ShaderCompilePipelineTest.getShaderResource;
import static com.dynamo.bob.pipeline.ShaderCompilePipelineTest.toShaderDescs;
import static org.junit.Assert.assertArrayEquals;
import static org.junit.Assert.assertEquals;
import static org.junit.Assert.assertFalse;
import static org.junit.Assert.assertNotNull;
import static org.junit.Assert.assertNull;
import static org.junit.Assert.assertTrue;

public class ShaderCompilePipelineGles100Test {

    private static final String POSITION_VERTEX = """
            #version 140
            in vec4 position;
            void main() { gl_Position = position; }
            """;
    private static final String COLOR_FRAGMENT = """
            #version 140
            out vec4 color;
            void main() { color = vec4(1.0); }
            """;
    private static final String LEGACY_VERTEX = """
            attribute vec4 position;
            void main() { gl_Position = position; }
            """;

    @Rule
    public TemporaryFolder temporary = new TemporaryFolder();

    private String compileProgram(String vs, String fs) throws Exception {
        ShaderCompilePipeline pipeline = new ShaderCompilePipeline("gles100");
        try {
            ShaderCompilePipeline.createShaderPipeline(pipeline, toShaderDescs(vs, fs),
                    new ShaderCompilePipeline.Options());
            return compileAndValidateGles100Fragment(pipeline);
        } finally {
            ShaderCompilePipeline.destroyShaderPipeline(pipeline);
        }
    }

    private static ShaderDesc compileWebProgram(String vs, String fs) throws Exception {
        IShaderCompiler compiler = ShaderCompilers.GetCommonShaderCompiler(Platform.WasmWeb);
        var result = compiler.compile(toShaderDescs(vs, fs), "test.spc", new IShaderCompiler.CompileOptions());
        return ShaderProgramBuilder.buildResultsToShaderDescBuildResults(result).shaderDesc;
    }

    private static String shaderSource(ShaderDesc program, ShaderDesc.Language language, ShaderDesc.ShaderType stage) {
        for (ShaderDesc.Shader shader : program.getShadersList()) {
            if (shader.getLanguage() == language && shader.getShaderType() == stage) {
                return shader.getSource().toStringUtf8();
            }
        }
        throw new AssertionError("Missing " + language + " " + stage);
    }

    private String assertRejectedProgram(String vs, String fs, String reason) throws Exception {
        String message = assertGles100Error(vs, fs, reason);
        assertTrue(message, message.contains("generated shader line "));
        return message;
    }

    private static void assertRejectedAndroidFragment(String fs, String reason) throws Exception {
        var compiler = ShaderCompilers.GetCommonShaderCompiler(Platform.Arm64Android);
        var options = new IShaderCompiler.CompileOptions();
        options.shaderAdapters = ShaderCompilers.SHADER_ADAPTER_OPENGLES;
        try {
            compiler.compile(toShaderDescs(LEGACY_VERTEX, fs), "test.spc", options);
            throw new AssertionError("Expected ES 2.0 to reject the fragment shader with " + reason);
        } catch (CompileExceptionError e) {
            assertTrue(e.getMessage(), e.getMessage().contains(reason));
        }
    }

    private void assertLinkError(String vs, String fs, String reason) throws Exception {
        String message = assertGles100Error(vs, fs, reason);
        assertTrue(message, message.contains("Failed to link"));
        assertTrue(message, message.contains("/test/lighting.vp"));
        assertTrue(message, message.contains("/test/lighting.fp"));
    }

    private String assertGles100Error(String vs, String fs, String reason) throws Exception {
        var modules = toShaderDescs(vs, fs);
        modules.get(0).resourcePath = "/test/lighting.vp";
        modules.get(1).resourcePath = "/test/lighting.fp";
        IShaderCompiler.CompileOptions options = new IShaderCompiler.CompileOptions();
        options.maxPageCount = 2;
        IShaderCompiler compiler = ShaderCompilers.GetCommonShaderCompiler(Platform.WasmWeb);
        try {
            compiler.compile(modules, "lighting.spc", options);
        } catch (CompileExceptionError e) {
            String message = e.getMessage();
            assertTrue(message, message.contains("for OpenGL ES 2.0 / WebGL 1.0 (GLSL ES 1.00)."));
            assertTrue(message, message.contains(reason));
            assertTrue(message, message.contains(
                    "To disable support for these graphics APIs, enable\nShader > Exclude GLES 2.0 in game.project."));
            assertTrue(message, message.contains("shader.exclude_gles_sm100"));
            return message;
        }
        throw new AssertionError("Expected Bob to reject the GLSL ES 1.00 program with " + reason);
    }

    private String compileAndValidateGles100Fragment(ShaderCompilePipeline pipeline) throws Exception {
        byte[] vertex = pipeline.crossCompile(
                ShaderDesc.ShaderType.SHADER_TYPE_VERTEX, ShaderDesc.Language.LANGUAGE_GLES_SM100).data;
        byte[] fragment = pipeline.crossCompile(
                ShaderDesc.ShaderType.SHADER_TYPE_FRAGMENT, ShaderDesc.Language.LANGUAGE_GLES_SM100).data;
        assertValidGles100Program(vertex, fragment);
        return new String(fragment, StandardCharsets.UTF_8);
    }

    private void assertValidGles100Program(byte[] vertexSource, byte[] fragmentSource) throws Exception {
        // glslang accepts unrestricted loops and indexing by default. Enable the
        // GLSL ES 1.00 Appendix A checks that WebGL 1 applies to the generated code.
        String glslang = Bob.getHostExeOnce("glslang", null);
        Exec.Result defaults = Exec.execResult(glslang, "-c");
        assertEquals(0, defaults.ret);
        String limits = new String(defaults.stdOutErr, StandardCharsets.UTF_8);
        for (String option : List.of("nonInductiveForLoops", "whileLoops", "doWhileLoops", "generalUniformIndexing",
                "generalAttributeMatrixVectorIndexing", "generalVaryingIndexing", "generalSamplerIndexing",
                "generalVariableIndexing", "generalConstantMatrixVectorIndexing")) {
            limits = limits.replace(option + " 1", option + " 0");
            assertTrue(limits.contains(option + " 0"));
        }

        Path config = temporary.newFile("gles100.conf").toPath();
        Path vertex = temporary.newFile("lighting.vert").toPath();
        Path fragment = temporary.newFile("lighting.frag").toPath();
        Files.writeString(config, limits);
        Files.write(vertex, vertexSource);
        // glslang lacks EXT_draw_buffers and disallows loop indices on gl_FragData.
        // Apply its ES 1.00 array indexing checks to the generated subscripts.
        String fragmentText = new String(fragmentSource, StandardCharsets.UTF_8);
        String drawBuffers = "#extension GL_EXT_draw_buffers : require";
        if (fragmentText.contains(drawBuffers)) {
            fragmentText = fragmentText.replace(drawBuffers, "mediump vec4 testOutputs[gl_MaxDrawBuffers];")
                    .replaceAll("\\bgl_FragData\\b", "testOutputs");
        }
        Files.writeString(fragment, fragmentText);
        Exec.Result result = Exec.execResult(glslang, "-l", config.toString(), vertex.toString(), fragment.toString());
        assertEquals(new String(result.stdOutErr, StandardCharsets.UTF_8), 0, result.ret);
    }

    // Both WebGL prefixes are reserved in emitted code, including macro expansions and modern shader inputs.
    @Test
    public void testGles100RejectsWebGLReservedNames() throws Exception {
        String fragment = assertRejectedProgram(LEGACY_VERTEX, """
                #define TINT _webgl_tint
                uniform vec4 TINT;
                void main() { gl_FragColor = TINT; }
                """, "_webgl_tint");
        assertTrue(fragment, fragment.contains("reserved by WebGL"));
        String vertex = assertRejectedProgram(POSITION_VERTEX.replace("position", "webgl_position"),
                COLOR_FRAGMENT, "webgl_position");
        assertTrue(vertex, vertex.contains("reserved by WebGL"));
    }

    // WebGL checks identifiers after preprocessing, so inactive declarations and macro names are valid.
    @Test
    public void testGles100AllowsUnexpandedWebGLNames() throws Exception {
        compileWebProgram(LEGACY_VERTEX, """
                #define webgl_value vec4(1.0)
                void main() {
                    #if 0
                    vec4 webgl_unused;
                    #endif
                    vec4 my_webgl_value = webgl_value;
                    gl_FragColor = my_webgl_value;
                }
                """);
    }

    // Native GLES 2.0 does not reserve WebGL identifiers and must retain the user's original uniforms.
    @Test
    public void testGles100AllowsWebGLNamesOnAndroid() throws Exception {
        IShaderCompiler compiler = ShaderCompilers.GetCommonShaderCompiler(Platform.Arm64Android);
        IShaderCompiler.CompileOptions options = new IShaderCompiler.CompileOptions();
        options.shaderAdapters = ShaderCompilers.SHADER_ADAPTER_OPENGLES;
        var result = compiler.compile(toShaderDescs(LEGACY_VERTEX, """
                uniform vec4 webgl_tint;
                void main() { gl_FragColor = webgl_tint; }
                """), "test.spc", options);
        ShaderDesc program = ShaderProgramBuilder.buildResultsToShaderDescBuildResults(result).shaderDesc;
        String source = shaderSource(program, ShaderDesc.Language.LANGUAGE_GLES_SM100,
                ShaderDesc.ShaderType.SHADER_TYPE_FRAGMENT);
        assertTrue(source, source.contains("uniform vec4 webgl_tint;"));
    }

    // WebGL 1 permits uniforms and earlier globals in initializers in either stage, without a shipped extension.
    @Test
    public void testGles100WebGLGlobalInitializers() throws Exception {
        ShaderDesc program = compileWebProgram("""
                attribute vec4 position;
                uniform vec4 shift;
                vec4 offset = shift * shift.w;
                void main() { gl_Position = position + offset; }
                """, """
                uniform vec4 tint;
                #if defined(GL_ES) && __VERSION__ == 100
                vec4 premult = tint * tint.w;
                vec4 color = clamp(premult, 0.0, 1.0);
                #else
                #define color clamp(tint * tint.w, 0.0, 1.0)
                #endif
                void main() { gl_FragColor = color; }
                """);
        for (var shader : program.getShadersList()) {
            assertFalse(shader.getSource().toStringUtf8().contains("GL_EXT_shader_non_constant_global_initializers"));
        }
        String fragment = shaderSource(program, ShaderDesc.Language.LANGUAGE_GLES_SM100,
                ShaderDesc.ShaderType.SHADER_TYPE_FRAGMENT);
        assertTrue(fragment, fragment.contains("vec4 premult = tint * tint.w;"));
    }

    // The WebGL exception does not allow stage inputs, built-ins, texture fetches or writes to other globals.
    @Test
    public void testGles100RejectsInvalidWebGLGlobalInitializers() throws Exception {
        for (String expression : List.of("value", "gl_FragCoord", "texture2D(tex, vec2(0.0))",
                "++previous", "(previous = vec4(1.0))")) {
            assertRejectedProgram(LEGACY_VERTEX, """
                    uniform sampler2D tex;
                    varying vec4 value;
                    vec4 previous = vec4(0.0);
                    vec4 color = %s;
                    void main() { gl_FragColor = color; }
                    """.formatted(expression), "global initializer");
        }
    }

    // ANGLE rejects derivative calls on uniforms even when nested in a WebGL global initializer.
    @Test
    public void testGles100RejectsWebGLDerivativeInitializers() throws Exception {
        for (String expression : List.of("dFdx(tint)", "dFdy(tint)", "fwidth(tint)",
                "vec4(clamp(fwidth(tint.x), 0.0, 1.0))")) {
            String message = assertRejectedProgram(LEGACY_VERTEX, """
                    #if defined(GL_ES) && __VERSION__ == 100
                    #extension GL_OES_standard_derivatives : require
                    #endif
                    uniform vec4 tint;
                    vec4 color = %s;
                    void main() { gl_FragColor = color; }
                    """.formatted(expression), "global initializer");
            assertTrue(message, message.contains("derivative"));
        }
    }

    // Explicitly enabling glslang's initializer extension suppresses the diagnostic that normally triggers validation.
    @Test
    public void testGles100RejectsDerivativeWithInitializerExtension() throws Exception {
        assertRejectedProgram(LEGACY_VERTEX, """
                #if defined(GL_ES) && __VERSION__ == 100
                #extension GL_OES_standard_derivatives : require
                #extension GL_EXT_shader_non_constant_global_initializers : enable
                #endif
                uniform vec4 tint;
                vec4 color = fwidth(tint);
                void main() { gl_FragColor = color; }
                """, "derivative");
    }

    // A folded constant and a derivative inside main remain valid when a uniform initializer needs validation.
    @Test
    public void testGles100KeepsConstantAndLocalDerivatives() throws Exception {
        String fragment = compileLegacyFragment("""
                #if defined(GL_ES) && __VERSION__ == 100
                #extension GL_OES_standard_derivatives : require
                #endif
                uniform vec4 tint;
                vec4 offset = dFdx(vec4(1.0));
                vec4 color = tint * tint.w;
                void main() { gl_FragColor = fwidth(color) + offset; }
                """);
        assertTrue(fragment, fragment.contains("dFdx(vec4(1.0))"));
        assertTrue(fragment, fragment.contains("fwidth(color)"));
    }

    // Native ES 2.0 still requires constant initializers even when WebGL accepts the same shader.
    @Test
    public void testGles100NativeGlobalInitializers() throws Exception {
        assertRejectedAndroidFragment("""
                uniform vec4 tint;
                vec4 color = tint * tint.w;
                void main() { gl_FragColor = color; }
                """, "non-constant global initializer");
    }

    // Both stages compile separately, but WebGL 1 rejects different precisions on the same uniform.
    @Test
    public void testGles100LinksUniformPrecision() throws Exception {
        assertLinkError("""
                attribute vec4 position;
                uniform highp vec4 tint;
                void main() { gl_Position = position * tint; }
                """, """
                uniform mediump vec4 tint;
                void main() { gl_FragColor = tint; }
                """, "tint");
    }

    // glslang accepts an active fragment input without a matching vertex output, unlike WebGL 1.
    @Test
    public void testGles100RejectsMissingVarying() throws Exception {
        assertLinkError(LEGACY_VERTEX, """
                varying vec4 missing;
                void main() { gl_FragColor = missing; }
                """, "missing");
    }

    // ES 1.00 counts a read in an uncalled helper as static use, even when glslang drops the function.
    @Test
    public void testGles100LinksUncalledHelperVarying() throws Exception {
        assertLinkError(LEGACY_VERTEX, """
                varying vec4 missing;
                vec4 shade() { return missing; }
                void main() { gl_FragColor = vec4(1.0); }
                """, "missing");
    }

    // The array bound is not a vertex output even though its name occurs in a varying declaration.
    @Test
    public void testGles100RejectsArrayBoundAsVarying() throws Exception {
        assertLinkError("""
                attribute vec4 position;
                const int count = 2;
                varying vec4 uvs[count];
                void main() { gl_Position = position; uvs[0] = position; }
                """, """
                varying vec4 count;
                void main() { gl_FragColor = count; }
                """, "count");
    }

    // WebGL 1 requires the same invariance in both stages, including separate invariant declarations.
    @Test
    public void testGles100LinksInvariantVaryings() throws Exception {
        String vertex = """
                attribute vec4 position;
                varying vec4 tint;
                invariant tint;
                void main() { gl_Position = position; tint = position; }
                """;
        String fragment = """
                varying vec4 tint;
                void main() { gl_FragColor = tint; }
                """;
        assertLinkError(vertex, fragment, "invariant");
        assertLinkError(vertex.replace("invariant tint;", ""), "invariant " + fragment, "invariant");
        compileWebProgram(vertex, "invariant " + fragment);
    }

    // An invariant gl_FragCoord read requires invariant gl_Position even though their names differ.
    @Test
    public void testGles100LinksInvariantFragmentCoordinates() throws Exception {
        String fragment = """
                invariant gl_FragCoord;
                void main() { gl_FragColor = gl_FragCoord; }
                """;
        assertLinkError(LEGACY_VERTEX, fragment, "gl_FragCoord");
        compileWebProgram("invariant gl_Position;\n" + LEGACY_VERTEX, fragment);
    }

    // Invariant point coordinates depend on gl_PointSize, independently of gl_Position.
    @Test
    public void testGles100LinksInvariantPointCoordinates() throws Exception {
        String vertex = """
                invariant gl_Position;
                attribute vec4 position;
                void main() { gl_Position = position; gl_PointSize = 1.0; }
                """;
        String fragment = """
                invariant gl_PointCoord;
                void main() { gl_FragColor = vec4(gl_PointCoord, 0.0, 1.0); }
                """;
        assertLinkError(vertex, fragment, "gl_PointSize");
        compileWebProgram("invariant gl_PointSize;\n" + vertex, fragment);
    }

    // Vertex outputs may be invariant when the fragment shader reads unqualified built-ins.
    @Test
    public void testGles100AllowsVertexOnlyInvariance() throws Exception {
        compileWebProgram("""
                invariant gl_Position;
                invariant gl_PointSize;
                attribute vec4 position;
                void main() { gl_Position = position; gl_PointSize = 1.0; }
                """, """
                void main() { gl_FragColor = gl_FragCoord + vec4(gl_PointCoord, 0.0, 0.0); }
                """);
    }

    // ANGLE forbids invariant gl_FrontFacing even when unused, but ignores inactive declarations.
    @Test
    public void testGles100RejectsInvariantFrontFacing() throws Exception {
        assertRejectedProgram(LEGACY_VERTEX, """
                invariant gl_FrontFacing;
                void main() { gl_FragColor = vec4(1.0); }
                """, "gl_FrontFacing");
        compileWebProgram(LEGACY_VERTEX, """
                uniform vec4 tint;
                #if 0
                invariant gl_FrontFacing;
                #endif
                void main() { gl_FragColor = gl_FrontFacing ? tint : vec4(0.0); }
                """);
    }

    // Unused fragment varyings do not need a matching vertex output. Built-ins are supplied by GL.
    @Test
    public void testGles100IgnoresUnusedFragmentVarying() throws Exception {
        compileWebProgram(LEGACY_VERTEX, """
                varying vec4 unused;
                void main() { gl_FragColor = gl_FragCoord; }
                """);
    }

    // The linker accepts a matching declaration even if the vertex stage leaves its value undefined.
    @Test
    public void testGles100KeepsDeclaredVarying() throws Exception {
        compileWebProgram("""
                #define COLOR tint
                attribute vec4 position;
                varying vec4 COLOR;
                void main() { gl_Position = position; }
                """, """
                varying vec4 tint;
                void main() { gl_FragColor = tint; }
                """);
    }

    // A standalone fragment has no vertex stage to link or compare inputs against.
    @Test
    public void testGles100StandaloneFragment() throws Exception {
        ShaderCompilePipeline pipeline = new ShaderCompilePipeline("fragmentOnly");
        try {
            var fragment = toShaderDescs(POSITION_VERTEX, """
                    #version 140
                    in vec4 tint;
                    out vec4 color;
                    void main() { color = tint; }
                    """).get(1);
            ShaderCompilePipeline.createShaderPipeline(pipeline, fragment, new ShaderCompilePipeline.Options());
            byte[] result = pipeline.crossCompile(fragment.type, ShaderDesc.Language.LANGUAGE_GLES_SM100).data;
            assertTrue(new String(result, StandardCharsets.UTF_8).contains("tint"));
        } finally {
            ShaderCompilePipeline.destroyShaderPipeline(pipeline);
        }
    }

    // Check the final retried sources, where two different blocks can have the same instance name.
    @Test
    public void testGles100LinksRetriedShaderPair() throws Exception {
        assertLinkError("""
                #version 140
                in vec4 position;
                uniform V { vec4 shift; } sharedName;
                void main() { gl_Position = position + sharedName.shift; }
                """, """
                #version 140
                uniform Filter { vec4 taps[8]; vec4 info; } sharedName;
                out vec4 color;
                void main() {
                    vec4 total = gl_FragCoord;
                    for (int i = 0; i < 8; ++i) {
                        if (i >= int(sharedName.info.w)) break;
                        total += sharedName.taps[i];
                    }
                    color = total;
                }
                """, "sharedName");
    }

    // Forcing ES 1.00 must reject compute shaders in both the legacy and SPIR-V pipelines.
    @Test
    public void testGles100RejectsComputeShaders() throws Exception {
        IShaderCompiler compiler = ShaderCompilers.GetCommonShaderCompiler(Platform.WasmWeb);
        IShaderCompiler.CompileOptions options = new IShaderCompiler.CompileOptions();
        options.forceIncludeShaderLanguages.add(ShaderDesc.Language.LANGUAGE_GLES_SM100);
        for (String version : List.of("", "#version 430\n")) {
            var module = new ShaderCompilePipeline.ShaderModuleDesc();
            module.type = ShaderDesc.ShaderType.SHADER_TYPE_COMPUTE;
            module.resourcePath = "/test.cp";
            module.source = version + "layout(local_size_x = 1) in;\nvoid main() {}\n";
            try {
                compiler.compile(new ArrayList<>(List.of(module)), "test.spc", options);
                throw new AssertionError("Expected Bob to reject a compute shader for GLSL ES 1.00");
            } catch (CompileExceptionError e) {
                assertTrue(e.getMessage(), e.getMessage().contains("Failed to compile compute shader '/test.cp'"));
                assertTrue(e.getMessage(), e.getMessage().contains("Compute shaders require GLSL ES 3.10 or later."));
            }
        }
    }

    // Checks that ES 1.00 keeps derived fragment array indices in terms of the loop index (#12866).
    @Test
    public void testGles100DerivedUniformIndex() throws Exception {
        compileProgram(POSITION_VERTEX, """
                #version 140
                uniform Palette { vec4 palette[8]; };
                out vec4 color;
                void main() {
                    color = vec4(1.0);
                    for (int i = 0; i < 4; ++i) {
                        if (gl_FragCoord.x > float(i)) color *= palette[2*i] * palette[2*i+1];
                    }
                }
                """);
    }

    // Checks that a derived varying index does not become an invalid temporary in the fragment shader.
    @Test
    public void testGles100DerivedVaryingIndex() throws Exception {
        compileProgram("""
                #version 140
                in vec4 position;
                out vec4 palette[8];
                void main() {
                    gl_Position = position;
                    for (int i = 0; i < 8; ++i) palette[i] = position * float(i);
                }
                """, """
                #version 140
                in vec4 palette[8];
                out vec4 color;
                void main() {
                    color = vec4(1.0);
                    for (int i = 0; i < 4; ++i) {
                        if (gl_FragCoord.x > float(i)) color *= palette[2*i] * palette[2*i+1];
                    }
                }
                """);
    }

    // Checks that WebGL 1 can index a vertex attribute directly with expressions derived from the loop index.
    @Test
    public void testGles100DerivedAttributeIndex() throws Exception {
        compileProgram("""
                #version 140
                in vec4 position;
                in vec4 weights;
                void main() {
                    gl_Position = position;
                    for (int i = 0; i < 2; ++i) {
                        if (position.x > float(i)) gl_Position *= weights[2*i] * weights[2*i+1];
                    }
                }
                """, COLOR_FRAGMENT);
    }

    // Checks that vertex locals use constant index expressions even when vertex uniforms can use dynamic indices.
    @Test
    public void testGles100DerivedLocalIndex() throws Exception {
        compileProgram("""
                #version 140
                in vec4 position;
                void main() {
                    vec4 values[4];
                    values[0] = position.yzwx;
                    values[1] = position;
                    values[2] = position.wzyx;
                    values[3] = position.yxwz;
                    gl_Position = position;
                    for (int i = 0; i < 2; ++i) {
                        if (position.x > float(i)) gl_Position *= values[2*i] * values[2*i+1];
                    }
                }
                """, COLOR_FRAGMENT);
    }

    // ES 1.00 reserves flat even when all vertex attributes are floating point.
    @Test
    public void testGles100RejectsFlatVarying() throws Exception {
        assertRejectedProgram("""
                #version 140
                in vec4 position;
                flat out ivec4 var_ids;
                void main() { var_ids = ivec4(position); gl_Position = position; }
                """, """
                #version 140
                flat in ivec4 var_ids;
                out vec4 color;
                void main() { color = vec4(var_ids); }
                """, "'flat'");
    }

    // SPIRV-Cross can turn signed integer attributes into floats that pass GLSL ES 1.00 validation (#14071).
    @Test
    public void testGles100RejectsIntegerVertexAttributes() throws Exception {
        for (String type : List.of("int", "ivec2", "ivec3", "ivec4", "uint", "uvec2", "uvec3", "uvec4")) {
            String value = type.endsWith("int") ? "ids" : "ids.x";
            String message = assertGles100Error("""
                    #version 140
                    in vec4 position;
                    in %s ids;
                    void main() { gl_Position = position + vec4(float(%s)); }
                    """.formatted(type, value), COLOR_FRAGMENT, "Vertex attribute 'ids' has type '" + type + "'");
            assertTrue(message, message.contains("vertex shader '/test/lighting.vp'"));
        }
    }

    // Ignore optimized-out attributes and keep integer uniforms and floating-point matrix attributes legal.
    @Test
    public void testGles100AllowsUnusedIntegerVertexAttribute() throws Exception {
        compileProgram("""
                #version 140
                in vec4 position;
                in mat4 transform;
                in ivec4 unused_ids;
                uniform Params { int count; };
                void main() { gl_Position = transform * position * float(count); }
                """, COLOR_FRAGMENT);
    }

    // Diagnose the original attribute before the flat varying in #14071, but preserve WebGL 2 output.
    @Test
    public void testIntegerVertexAttributesWithGles100Excluded() throws Exception {
        String vs = """
                #version 140
                in vec4 position;
                in ivec4 ids4;
                in ivec2 ids2;
                in uvec2 uids2;
                in int id1;
                flat out ivec4 var_ids;
                void main() {
                    var_ids = ids4 + ivec4(ids2, int(uids2.x), id1);
                    gl_Position = position;
                }
                """;
        String fs = """
                #version 140
                flat in ivec4 var_ids;
                out vec4 color;
                void main() { color = vec4(var_ids) * 0.1; }
                """;
        assertGles100Error(vs, fs, "Vertex attribute '");
        var compiler = ShaderCompilers.GetCommonShaderCompiler(Platform.WasmWeb);
        var options = new IShaderCompiler.CompileOptions();
        options.excludeGlesSm100 = true;
        var result = compiler.compile(toShaderDescs(vs, fs), "test.spc", options);
        ShaderDesc program = ShaderProgramBuilder.buildResultsToShaderDescBuildResults(result).shaderDesc;
        String vertex = shaderSource(program, ShaderDesc.Language.LANGUAGE_GLES_SM300,
                ShaderDesc.ShaderType.SHADER_TYPE_VERTEX);
        assertTrue(vertex, vertex.contains("in ivec4 ids4;"));
        assertTrue(vertex, vertex.contains("in uvec2 uids2;"));
    }

    // A scalar uint becomes a valid but narrower lowp int, which GLSL validation alone cannot catch (#14072).
    @Test
    public void testGles100RejectsUnsignedScalarUniform() throws Exception {
        String message = assertGles100Error(POSITION_VERTEX, """
                #version 140
                uniform Params { bool enabled; uint mode; };
                out vec4 color;
                void main() { color = enabled ? vec4(float(mode)) : vec4(0.0); }
                """, "uint");
        assertTrue(message, message.contains("fragment shader '/test/lighting.fp'"));
        assertTrue(message, message.contains("mode"));
    }

    // Report the original vector type and member before SPIRV-Cross turns the lookup into a scalar swizzle.
    @Test
    public void testGles100RejectsUnsignedVectorUniforms() throws Exception {
        for (String type : List.of("uvec2", "uvec3", "uvec4")) {
            String message = assertGles100Error(POSITION_VERTEX, """
                    #version 140
                    uniform Params { %s size; };
                    out vec4 color;
                    void main() { color = vec4(float(size.x + size.y)); }
                    """.formatted(type), type);
            assertTrue(message, message.contains("size"));
        }
    }

    // Nested arrays and macro-expanded types in vertex uniforms need the same check as fragment uniforms.
    @Test
    public void testGles100RejectsNestedUnsignedVertexUniform() throws Exception {
        String message = assertGles100Error("""
                #version 140
                #define FLAG_TYPE uint
                in vec4 position;
                struct Item { FLAG_TYPE flags[2]; };
                uniform Data { Item items[2]; } data;
                void main() { gl_Position = position * float(data.items[0].flags[1]); }
                """, COLOR_FRAGMENT, "uint");
        assertTrue(message, message.contains("vertex shader '/test/lighting.vp'"));
        assertTrue(message, message.contains("flags"));
    }

    // glslang stores block booleans as uint in SPIR-V. A local uint constant must not make them invalid.
    @Test
    public void testGles100AllowsBooleanAndSignedUniforms() throws Exception {
        String fragment = compileProgram(POSITION_VERTEX, """
                #version 140
                uniform Params { bool enabled; int count; };
                const uint scale = 2u;
                out vec4 color;
                void main() { color = enabled ? vec4(float(count) * float(scale)) : vec4(0.0); }
                """);
        assertTrue(fragment, fragment.contains("enabled"));
        assertTrue(fragment, fragment.contains("count"));
    }

    // A discarded unsigned block can share a field name with a live Boolean in a different block.
    @Test
    public void testGles100IgnoresOptimizedOutUnsignedBlock() throws Exception {
        String fragment = compileProgram(POSITION_VERTEX, """
                #version 140
                uniform Unused { uint value; } dead;
                uniform Active { bool value; } live;
                out vec4 color;
                void main() {
                    color = live.value ? vec4(1.0) : vec4(0.0);
                    if (false) color = vec4(float(dead.value));
                }
                """);
        assertTrue(fragment, fragment.contains("live.value"));
        assertFalse(fragment, fragment.contains("dead"));
    }

    // Excluding GLES 2.0 must still package the unsigned uniforms from #14072 unchanged for WebGL 2.
    @Test
    public void testUnsignedUniformsWithGles100Excluded() throws Exception {
        var compiler = ShaderCompilers.GetCommonShaderCompiler(Platform.WasmWeb);
        var options = new IShaderCompiler.CompileOptions();
        options.excludeGlesSm100 = true;
        var result = compiler.compile(toShaderDescs(POSITION_VERTEX, """
                #version 140
                uniform Params { vec4 tint; uint mode; uvec2 size; };
                out vec4 color;
                void main() { color = tint * float(mode + size.x + size.y); }
                """), "test.spc", options);
        ShaderDesc program = ShaderProgramBuilder.buildResultsToShaderDescBuildResults(result).shaderDesc;
        String fragment = shaderSource(program, ShaderDesc.Language.LANGUAGE_GLES_SM300,
                ShaderDesc.ShaderType.SHADER_TYPE_FRAGMENT);
        assertTrue(fragment, fragment.contains("uint mode;"));
        assertTrue(fragment, fragment.contains("uvec2 size;"));
    }

    // SPIRV-Cross gives vertex lookups an explicit LOD of zero. Route it to the selected page (#14073).
    @Test
    public void testGles100VertexTextureArray() throws Exception {
        var compiler = ShaderCompilers.GetCommonShaderCompiler(Platform.WasmWeb);
        var options = new IShaderCompiler.CompileOptions();
        options.maxPageCount = 2;
        var result = compiler.compile(toShaderDescs("""
                #version 140
                in vec4 position;
                in vec2 texcoord0;
                out mediump vec4 var_color;
                uniform sampler2DArray vtex;
                void main() {
                    var_color = texture(vtex, vec3(texcoord0, 1.0));
                    gl_Position = position;
                }
                """, """
                #version 140
                in mediump vec4 var_color;
                out vec4 color;
                void main() { color = var_color; }
                """), "vertexPages.spc", options);
        ShaderDesc program = ShaderProgramBuilder.buildResultsToShaderDescBuildResults(result).shaderDesc;
        var vertex = ShaderDesc.ShaderType.SHADER_TYPE_VERTEX;
        String source = shaderSource(program, ShaderDesc.Language.LANGUAGE_GLES_SM100, vertex);
        assertTrue(program.getShadersList().stream().anyMatch(shader -> shader.getShaderType() == vertex
                && shader.getLanguage() == ShaderDesc.Language.LANGUAGE_GLES_SM100 && shader.getVariantTextureArray()));
        assertTrue(source, source.matches("(?s).*texture2DArray_vtex\\(\\s*vec3\\(texcoord0, 1.0\\), 0.0\\).*"));
        assertTrue(source, source.contains("texture2DLod(vtex_0, dm_texture_array_args.st, dm_texture_lod)"));
        assertTrue(source, source.contains("texture2DLod(vtex_1, dm_texture_array_args.st, dm_texture_lod)"));
        assertFalse(source, source.contains("texture2DLod(vtex,"));
        String es300 = shaderSource(program, ShaderDesc.Language.LANGUAGE_GLES_SM300, vertex);
        assertTrue(es300, es300.contains("sampler2DArray vtex;"));
    }

    // Preserve the LOD expression and leave ordinary samplers and fragment lookups alone.
    @Test
    public void testGles100VertexTextureArrayExplicitLod() throws Exception {
        var options = new ShaderCompilePipeline.Options();
        options.maxPageCount = 2;
        options.splitTextureSamplers = true;
        var pipeline = new ShaderCompilePipeline("vertexLod");
        try {
            ShaderCompilePipeline.createShaderPipeline(pipeline, toShaderDescs("""
                    #version 140
                    in vec4 position;
                    uniform sampler2DArray pages;
                    uniform sampler2D other;
                    void main() {
                        gl_Position = textureLod(pages, position.xyz, max(position.w, 0.0))
                                + textureLod(other, position.xy, 1.0);
                    }
                    """, """
                    #version 140
                    uniform sampler2DArray pages;
                    out vec4 color;
                    void main() { color = texture(pages, gl_FragCoord.xyz); }
                    """), options);
            var language = ShaderDesc.Language.LANGUAGE_GLES_SM100;
            var vertex = pipeline.crossCompileTextureArrayVariant(ShaderDesc.ShaderType.SHADER_TYPE_VERTEX, language);
            assertArrayEquals(new String[] {"pages"}, vertex.arraySamplers);
            assertTrue(vertex.source, vertex.source.matches(
                    "(?s).*texture2DArray_pages\\(\\s*position.xyz, max\\(position.w, 0.0\\)\\).*"));
            assertTrue(vertex.source, vertex.source.contains("texture2DLod(other, position.xy, 1.0)"));
            var fragment = pipeline.crossCompileTextureArrayVariant(ShaderDesc.ShaderType.SHADER_TYPE_FRAGMENT, language);
            assertTrue(fragment.source, fragment.source.contains("texture2D(pages_0,"));
            assertFalse(fragment.source, fragment.source.contains("texture2DLod("));
            assertValidGles100Program(vertex.source.getBytes(StandardCharsets.UTF_8),
                    fragment.source.getBytes(StandardCharsets.UTF_8));
        } finally {
            ShaderCompilePipeline.destroyShaderPipeline(pipeline);
        }
    }

    // With no pages the generated helper would always sample black, even though the shader compiles.
    @Test
    public void testGles100VertexTextureArrayRequiresPages() throws Exception {
        try {
            compileWebProgram("""
                    #version 140
                    in vec4 position;
                    uniform sampler2DArray vtex;
                    void main() { gl_Position = position + texture(vtex, position.xyz); }
                    """, COLOR_FRAGMENT);
            throw new AssertionError("Expected Bob to reject a vertex texture array with no pages.");
        } catch (CompileExceptionError e) {
            assertTrue(e.getMessage(), e.getMessage().contains("max_page_count"));
            assertTrue(e.getMessage(), e.getMessage().contains("vtex"));
        }
    }

    // Check generated page sampler names against existing uniforms even without a loop (#14074).
    @Test
    public void testGles100RejectsPageSamplerCollision() throws Exception {
        assertRejectedProgram(POSITION_VERTEX, """
                #version 140
                uniform sampler2DArray tex;
                uniform sampler2D tex_1;
                out vec4 color;
                void main() { color = texture(tex, gl_FragCoord.xyz) + texture(tex_1, gl_FragCoord.xy); }
                """, "'tex_1' : redefinition");
    }

    // Legacy shaders bypass SPIRV-Cross. The ES 1.00 output still needs to reject integer min().
    @Test
    public void testGles100ValidatesLegacyShader() throws Exception {
        assertRejectedProgram(LEGACY_VERTEX, """
                void main() { gl_FragColor = vec4(float(min(int(gl_FragCoord.x), 2))); }
                """, "'min' : no matching overloaded function");
    }

    // Checks that Bob rejects a dynamic vertex index into a struct member, which fails WebGL 1 validation.
    @Test
    public void testGles100RejectsDynamicVertexStructIndex() throws Exception {
        String message = assertRejectedProgram("""
                #version 140
                in vec4 position;
                in vec4 indices;
                uniform Pose { mat4 bones[16]; } pose;
                void main() {
                    gl_Position = vec4(0.0);
                    for (int i = 0; i < 4; ++i) {
                        gl_Position += pose.bones[int(indices[i])] * position;
                    }
                }
                """, COLOR_FRAGMENT, "Non-constant-index-expression");
        assertTrue(message, message.startsWith("Failed to compile vertex shader '/test/lighting.vp'"));
    }

    // Report the failing fragment even when validation runs during the vertex request and the shader has no loops.
    @Test
    public void testGles100RejectsDynamicIndexWithoutLoop() throws Exception {
        String message = assertRejectedProgram(POSITION_VERTEX, """
                #version 140
                uniform Palette { vec4 colors[4]; };
                out vec4 color;
                void main() { color = colors[int(gl_FragCoord.x)]; }
                """, "Non-constant-index-expression");
        assertTrue(message, message.startsWith("Failed to compile fragment shader '/test/lighting.fp'"));
        assertFalse(message, message.contains("/test/lighting.fp:"));
    }

    // Checks that a dynamic vector subscript cannot pass through a WebGL 1 loop.
    @Test
    public void testGles100RejectsDynamicConstantVectorIndex() throws Exception {
        assertRejectedProgram(POSITION_VERTEX, """
                #version 140
                out vec4 color;
                void main() {
                    color = vec4(1.0);
                    for (int i = 0; i < 4; ++i) {
                        if (gl_FragCoord.x > float(i)) color *= vec4(1.0, 2.0, 3.0, 4.0)[int(gl_FragCoord.y)];
                    }
                }
                """, "Non-constant-index-expression");
    }

    private void assertUnsupportedLoop(String loop) throws Exception {
        assertRejectedProgram(POSITION_VERTEX, """
                #version 140
                out vec4 color;
                void main() {
                    color = gl_FragCoord;
                    %s
                }
                """.formatted(loop), "while loops not available");
    }

    // Checks that an ES 1.00 retry cannot ship a while loop to WebGL 1.
    @Test
    public void testGles100RejectsWhile() throws Exception {
        assertUnsupportedLoop("while (color.r < 2.0) color.r += 0.1;");
    }

    // Checks that an ES 1.00 retry cannot ship a do-while loop to WebGL 1.
    @Test
    public void testGles100RejectsDoWhile() throws Exception {
        assertUnsupportedLoop("int i = 0; do { color += vec4(float(i)); i++; } while (i < 4);");
    }

    // glslang's ES 1.00 loop checks require postfix updates. Only the standalone update discards its value.
    @Test
    public void testGles100LegacyPrefixLoopUpdates() throws Exception {
        ShaderDesc program = compileWebProgram("""
                attribute vec4 position;
                uniform vec4 offsets[4];
                void main() {
                    gl_Position = position;
                    for (int i = 0; i < 4; ++i) gl_Position += offsets[i];
                }
                """, """
                uniform vec4 taps[4];
                void main() {
                    vec4 color = vec4(0.0);
                    int count = 0;
                    for (int k = 3; k >= 0; -- k) {
                        color += taps[k] * float(++count);
                    }
                    gl_FragColor = color * float(--count);
                }
                """);
        String vertex = shaderSource(program, ShaderDesc.Language.LANGUAGE_GLES_SM100,
                ShaderDesc.ShaderType.SHADER_TYPE_VERTEX);
        String fragment = shaderSource(program, ShaderDesc.Language.LANGUAGE_GLES_SM100,
                ShaderDesc.ShaderType.SHADER_TYPE_FRAGMENT);
        assertTrue(vertex, vertex.contains("i++"));
        assertTrue(fragment, fragment.contains("k--"));
        assertTrue(fragment, fragment.contains("float(++count)"));
        assertTrue(fragment, fragment.contains("float(--count)"));

        String vertex300 = shaderSource(program, ShaderDesc.Language.LANGUAGE_GLES_SM300,
                ShaderDesc.ShaderType.SHADER_TYPE_VERTEX);
        String fragment300 = shaderSource(program, ShaderDesc.Language.LANGUAGE_GLES_SM300,
                ShaderDesc.ShaderType.SHADER_TYPE_FRAGMENT);
        assertTrue(vertex300, vertex300.contains("++i"));
        assertTrue(fragment300, fragment300.contains("-- k"));
    }

    // WebGL 1 accepts prefix updates inside macros. A use of the same macro in the body needs the new value.
    @Test
    public void testGles100LegacyLoopUpdateMacro() throws Exception {
        String fragment = compileLegacyFragment("""
                #define NEXT(i) (++i)
                uniform vec4 cols[4];
                void main() {
                    int count = 0;
                    vec4 total = vec4(0.0);
                    for (int i = 0; i < 4; NEXT(i)) {
                        total += cols[i] * float(NEXT(count));
                    }
                    gl_FragColor = total;
                }
                """);
        assertTrue(fragment, fragment.contains("#define NEXT(i) (++i)"));
        assertTrue(fragment, fragment.contains("float(NEXT(count))"));
    }

    // Editor sources retain comments, which can separate a prefix update from its operand or the loop header.
    @Test
    public void testGles100LegacyCommentedLoopUpdates() throws Exception {
        String fragment = compileLegacyFragment("""
                uniform vec4 taps[4];
                void main() {
                    gl_FragColor = vec4(0.0);
                    for (int i = 0; i < 4; /* step */ ++i) gl_FragColor += taps[i];
                    for (int i = 3; i >= 0; -- // reverse
                            i) gl_FragColor += taps[i];
                }
                """);
        assertTrue(fragment, fragment.contains("/* step */ ++i"));
        assertTrue(fragment, fragment.contains("-- // reverse"));
    }

    // A guard inside a for header can hide the update from the source rewrite without defining a macro.
    @Test
    public void testGles100LegacyConditionalLoopUpdate() throws Exception {
        String fragment = compileLegacyFragment("""
                uniform vec4 taps[4];
                void main() {
                    gl_FragColor = vec4(0.0);
                    for (int i = 0; i < 4;
                    #ifdef GL_ES
                        ++i
                    #else
                        i++
                    #endif
                    ) gl_FragColor += taps[i];
                }
                """);
        assertTrue(fragment, fragment.contains("#ifdef GL_ES"));
        assertTrue(fragment, fragment.contains("++i"));
    }

    // A macro argument can become a prefix update even when the operator is followed by a closing parenthesis.
    @Test
    public void testGles100LegacyLoopOperatorArgument() throws Exception {
        String fragment = compileLegacyFragment("""
                #define STEP(op) op i
                uniform vec4 taps[4];
                void main() {
                    gl_FragColor = vec4(0.0);
                    for (int i = 0; i < 4; STEP(++)) gl_FragColor += taps[i];
                }
                """);
        assertTrue(fragment, fragment.contains("STEP(++)"));
    }

    // Parentheses around a complete prefix update or its operand do not change the loop's meaning.
    @Test
    public void testGles100LegacyParenthesizedLoopUpdates() throws Exception {
        compileWebProgram("""
                #define PREV(i) (--(i))
                attribute vec4 position;
                void main() {
                    gl_Position = vec4(0.0);
                    for (int i = 3; i >= 0; PREV(i)) gl_Position += position;
                }
                """, """
                void main() {
                    vec4 total = vec4(0.0);
                    for (int i = 0; i < 4; (++i)) total += vec4(0.1);
                    gl_FragColor = total;
                }
                """);
    }

    // A macro must not turn a compound update into a legal ES 1.00 increment.
    @Test
    public void testGles100RejectsLegacyCompoundLoopMacro() throws Exception {
        assertRejectedProgram(LEGACY_VERTEX, """
                #define NEXT(i) (++i), total += 1.0
                void main() {
                    float total = 0.0;
                    for (int i = 0; i < 4; NEXT(i)) {}
                    gl_FragColor = vec4(total);
                }
                """, "inductive-loop");
    }

    // A prefix increment in a comma expression must still fail the ES 1.00 loop checks.
    @Test
    public void testGles100RejectsLegacyCompoundLoopUpdate() throws Exception {
        assertRejectedProgram(LEGACY_VERTEX, """
                void main() {
                    float total = 0.0;
                    for (int i = 0; i < 4; ++i, total += 1.0) {}
                    gl_FragColor = vec4(total);
                }
                """, "inductive-loop");
    }

    private static String compileLegacyFragment(String source) throws Exception {
        ShaderDesc program = compileWebProgram(LEGACY_VERTEX, source);
        return shaderSource(program, ShaderDesc.Language.LANGUAGE_GLES_SM100,
                ShaderDesc.ShaderType.SHADER_TYPE_FRAGMENT);
    }

    // Whitespace around the colon must not reject a valid legacy extension or change its packaged spelling.
    @Test
    public void testGles100LegacyDrawBuffersWhitespace() throws Exception {
        for (String separator : List.of(": ", ":", " : ", "\t:\t")) {
            String directive = "#extension GL_EXT_draw_buffers" + separator + "require";
            String fragment = compileLegacyFragment("""
                    #if defined(GL_ES) && __VERSION__ < 300
                    %s
                    #endif
                    void main() {
                        gl_FragData[0] = vec4(0.0);
                        gl_FragData[1] = vec4(1.0);
                    }
                    """.formatted(directive));
            assertTrue(fragment, fragment.contains(directive));
            assertTrue(fragment, fragment.contains("gl_FragData[1]"));
            assertFalse(fragment, fragment.contains("dm_FragData"));
        }
    }

    // Enabling draw buffers permits the same constant-bound loop indices as requiring them.
    @Test
    public void testGles100LegacyDrawBuffersEnable() throws Exception {
        String fragment = compileLegacyFragment("""
                #if defined(GL_ES) && __VERSION__ < 300
                #extension GL_EXT_draw_buffers : enable
                #endif
                void main() {
                    for (int i = 0; i < 2; i++) gl_FragData[i] = vec4(float(i));
                }
                """);
        assertTrue(fragment, fragment.contains("#extension GL_EXT_draw_buffers : enable"));
        assertTrue(fragment, fragment.contains("gl_FragData[i]"));
    }

    // The warn behavior permits the same outputs as enable when the extension is available.
    @Test
    public void testGles100KeepsDrawBuffersWarn() throws Exception {
        for (String extension : List.of("GL_EXT_draw_buffers", "all")) {
            String directive = "#extension " + extension + " : warn";
            String fragment = compileLegacyFragment("""
                    #ifdef GL_EXT_draw_buffers
                    %s
                    #endif
                    uniform vec4 colors[2];
                    void main() {
                        #ifdef GL_EXT_draw_buffers
                        gl_FragData[0] = colors[0];
                        gl_FragData[1] = colors[1];
                        #else
                        gl_FragColor = colors[0];
                        #endif
                    }
                    """.formatted(directive));
            assertTrue(fragment, fragment.contains(directive));
            assertTrue(fragment, fragment.contains("gl_FragData[1]"));
            assertTrue(fragment, fragment.contains("gl_FragColor = colors[0]"));
        }
    }

    // The validation array must not collide with a vertex uniform when linking a draw-buffer pair.
    @Test
    public void testGles100DrawBuffersAvoidsVertexNameCollision() throws Exception {
        compileWebProgram("""
                attribute vec4 position;
                uniform vec4 dm_FragData;
                void main() { gl_Position = position * dm_FragData; }
                """, """
                #if defined(GL_ES) && __VERSION__ < 300
                #extension all : warn
                #endif
                void main() {
                    gl_FragData[0] = vec4(1.0);
                    gl_FragData[1] = vec4(0.0);
                }
                """);
    }

    private static String lateExtension(String extension, String behavior) {
        return """
                uniform vec4 tint;
                #if defined(GL_ES) && __VERSION__ == 100
                #extension %s : %s
                #endif
                void main() { gl_FragColor = tint; }
                """.formatted(extension, behavior);
    }

    // Removing draw-buffer directives must not hide a disable following a declaration.
    @Test
    public void testGles100RejectsLateExtensionDisable() throws Exception {
        for (String extension : List.of("GL_EXT_draw_buffers", "GL_OES_standard_derivatives", "all")) {
            String message = assertRejectedProgram(LEGACY_VERTEX, lateExtension(extension, "disable"), "disable");
            assertTrue(message, message.contains(extension));
        }
    }

    // A late disable in the vertex stage also has to be caught in a precision fallback.
    @Test
    public void testGles100RejectsLateVertexExtensionDisable() throws Exception {
        String message = assertRejectedProgram("""
                attribute vec4 position;
                #if defined(GL_ES) && __VERSION__ == 100 && !defined(GL_FRAGMENT_PRECISION_HIGH)
                #extension GL_EXT_draw_buffers : disable
                #endif
                void main() { gl_Position = position; }
                """, "void main() { gl_FragColor = vec4(1.0); }", "disable");
        assertTrue(message, message.contains("without GL_FRAGMENT_PRECISION_HIGH"));
    }

    // Only active non-preprocessor tokens count when checking where a disable is allowed.
    @Test
    public void testGles100IgnoresInactiveExtensionDisable() throws Exception {
        String fragment = compileLegacyFragment("""
                #if defined(GL_ES) && __VERSION__ == 100
                #extension GL_EXT_draw_buffers : disable
                #endif
                uniform vec4 tint;
                #if 0
                #extension all : disable
                #endif
                void main() { gl_FragColor = tint; }
                """);
        assertTrue(fragment, fragment.contains("#extension GL_EXT_draw_buffers : disable"));
    }

    // The WebGL 1 placement restriction applies only to disable.
    @Test
    public void testGles100AllowsLateWebGLExtensions() throws Exception {
        for (String behavior : List.of("enable", "warn", "require")) {
            compileLegacyFragment(lateExtension("GL_EXT_draw_buffers", behavior));
        }
    }

    private static String drawBufferHelper(String directive, int firstOutput) {
        return """
                uniform vec4 tint;
                #if defined(GL_ES) && __VERSION__ == 100
                void store(vec4 c) { gl_FragData[%d] = c; }
                #extension %s
                void main() { store(tint); gl_FragData[1] = tint; }
                #else
                void main() { gl_FragColor = tint; }
                #endif
                """.formatted(firstOutput, directive);
    }

    // A later directive cannot enable output one in a helper defined before it.
    @Test
    public void testGles100RejectsDrawBufferUseBeforeDirective() throws Exception {
        for (String directive : List.of("GL_EXT_draw_buffers : enable", "GL_EXT_draw_buffers : require",
                "GL_EXT_draw_buffers : warn", "all : warn")) {
            assertRejectedProgram(LEGACY_VERTEX, drawBufferHelper(directive, 1), "array index out of range");
        }
    }

    // The helper may write output zero before a late directive and main may write output one afterward.
    @Test
    public void testGles100AllowsDrawBufferUseAfterDirective() throws Exception {
        String fragment = compileLegacyFragment(drawBufferHelper("GL_EXT_draw_buffers : enable", 0));
        assertTrue(fragment, fragment.contains("gl_FragData[0] = c"));
        assertTrue(fragment, fragment.contains("gl_FragData[1] = tint"));
        assertFalse(fragment, fragment.contains("dm_FragData"));
    }

    // A repeated directive must not invalidate an access covered by an earlier enable.
    @Test
    public void testGles100KeepsEarlierDrawBufferEnable() throws Exception {
        compileLegacyFragment("""
                #if defined(GL_ES) && __VERSION__ == 100
                #extension GL_EXT_draw_buffers : require
                #endif
                """ + drawBufferHelper("GL_EXT_draw_buffers : warn", 1));
    }

    // Native ES 2.0 requires every extension directive to precede declarations.
    @Test
    public void testGles100RejectsLateNativeExtensions() throws Exception {
        for (String behavior : List.of("enable", "warn", "require", "disable")) {
            assertRejectedAndroidFragment(lateExtension("GL_EXT_draw_buffers", behavior), "must precede");
        }
        assertRejectedAndroidFragment(lateExtension("GL_OES_standard_derivatives", "enable"), "must precede");
    }

    // Switching off draw buffers after warn restores the one-output restriction.
    @Test
    public void testGles100DisablesDrawBuffersAfterWarn() throws Exception {
        assertRejectedProgram(LEGACY_VERTEX, """
                #if defined(GL_ES) && __VERSION__ < 300
                #extension GL_EXT_draw_buffers : warn
                #extension GL_EXT_draw_buffers : disable
                #endif
                void main() { gl_FragData[1] = vec4(1.0); }
                """, "array index out of range");
    }

    // A guard around the extension must leave the unconditional first output available to glslang.
    @Test
    public void testGles100LegacyConditionalDrawBuffers() throws Exception {
        String fragment = compileLegacyFragment("""
                #ifdef GL_EXT_draw_buffers
                #extension GL_EXT_draw_buffers : require
                #endif
                void main() {
                    gl_FragData[0] = vec4(0.0);
                    #ifdef GL_EXT_draw_buffers
                    gl_FragData[1] = vec4(1.0);
                    #endif
                }
                """);
        assertTrue(fragment, fragment.contains("#ifdef GL_EXT_draw_buffers"));
        assertTrue(fragment, fragment.contains("gl_FragData[1]"));
    }

    // Repeated extension directives must not redeclare the temporary validation array.
    @Test
    public void testGles100LegacyRepeatedDrawBuffers() throws Exception {
        String fragment = compileLegacyFragment("""
                #if defined(GL_ES) && __VERSION__ < 300
                #extension GL_EXT_draw_buffers : require
                #extension GL_EXT_draw_buffers : require
                #endif
                void main() {
                    gl_FragData[0] = vec4(0.0);
                    gl_FragData[1] = vec4(1.0);
                }
                """);
        assertEquals(2, fragment.lines()
                .filter(line -> line.equals("#extension GL_EXT_draw_buffers : require"))
                .count());
    }

    // Validate the extension-enabled path even though glslang does not define GL_EXT_draw_buffers itself.
    @Test
    public void testGles100RejectsGuardedDynamicDrawBufferIndex() throws Exception {
        assertRejectedProgram(LEGACY_VERTEX, """
                #ifdef GL_EXT_draw_buffers
                #extension GL_EXT_draw_buffers : require
                #endif
                void main() {
                    #ifdef GL_EXT_draw_buffers
                    gl_FragData[int(gl_FragCoord.x)] = vec4(1.0);
                    #else
                    gl_FragColor = vec4(1.0);
                    #endif
                }
                """, "Non-constant-index-expression");
    }

    // Both extension modes must also validate the single-output branch used without draw buffers.
    @Test
    public void testGles100RejectsInvalidDrawBufferFallback() throws Exception {
        for (String behavior : List.of("enable", "require")) {
            String message = assertRejectedProgram(LEGACY_VERTEX, """
                    #ifdef GL_EXT_draw_buffers
                    #extension GL_EXT_draw_buffers : %s
                    #endif
                    uniform vec4 colors[4];
                    void main() {
                        #if defined(GL_EXT_draw_buffers)
                        gl_FragData[0] = colors[0];
                        gl_FragData[1] = colors[1];
                        #else
                        gl_FragColor = colors[int(gl_FragCoord.x)];
                        #endif
                    }
                    """.formatted(behavior), "Non-constant-index-expression");
            assertTrue(message, message.contains("without GL_EXT_draw_buffers"));
        }
    }

    // glslang always defines GL_FRAGMENT_PRECISION_HIGH, hiding illegal loop indexing on mediump devices.
    @Test
    public void testGles100ValidatesFragmentPrecisionFallback() throws Exception {
        String message = assertRejectedProgram(LEGACY_VERTEX, """
                uniform vec4 taps[4];
                void main() {
                    gl_FragColor = vec4(0.0);
                    for (int i = 0; i < 4; i++) {
                        #ifdef GL_FRAGMENT_PRECISION_HIGH
                        gl_FragColor += taps[i];
                        #else
                        int j = i;
                        gl_FragColor += taps[j];
                        #endif
                    }
                }
                """, "Non-constant-index-expression");
        assertTrue(message, message.contains("without GL_FRAGMENT_PRECISION_HIGH"));
    }

    // A vertex guard can remove a varying still read by the fragment shader on mediump devices.
    @Test
    public void testGles100LinksFragmentPrecisionFallback() throws Exception {
        assertLinkError("""
                attribute vec4 position;
                #ifdef GL_FRAGMENT_PRECISION_HIGH
                varying vec4 tint;
                #endif
                void main() {
                    gl_Position = position;
                    #ifdef GL_FRAGMENT_PRECISION_HIGH
                    tint = position;
                    #endif
                }
                """, """
                varying vec4 tint;
                void main() { gl_FragColor = tint; }
                """, "without GL_FRAGMENT_PRECISION_HIGH");
    }

    // Both stages must see the same precision support and keep the original guards in the packaged shader.
    @Test
    public void testGles100KeepsMatchingPrecisionFallback() throws Exception {
        String precision = """
                #if defined(GL_FRAGMENT_PRECISION_HIGH)
                uniform highp vec4 tint;
                #else
                uniform mediump vec4 tint;
                #endif
                """;
        ShaderDesc program = compileWebProgram(precision + """
                attribute vec4 position;
                void main() { gl_Position = position * tint; }
                """, precision + """
                void main() { gl_FragColor = tint; }
                """);
        String fragment = shaderSource(program, ShaderDesc.Language.LANGUAGE_GLES_SM100,
                ShaderDesc.ShaderType.SHADER_TYPE_FRAGMENT);
        assertTrue(fragment, fragment.contains("#if defined(GL_FRAGMENT_PRECISION_HIGH)"));
        assertTrue(fragment, fragment.contains("uniform mediump vec4 tint;"));
    }

    // glslang predefines these two extensions, hiding illegal indexing in their WebGL 1 fallbacks.
    @Test
    public void testGles100ValidatesOptionalExtensionFallbacks() throws Exception {
        for (String extension : List.of("GL_OES_standard_derivatives", "GL_EXT_shader_texture_lod")) {
            String operation = extension.equals("GL_OES_standard_derivatives")
                    ? "vec4(dFdx(gl_FragCoord.x))" : "texture2DLodEXT(col, gl_FragCoord.xy, 1.0)";
            String message = assertRejectedProgram(LEGACY_VERTEX, """
                    #if defined(GL_ES) && __VERSION__ < 300 && defined(%1$s)
                    #extension %1$s : enable
                    #endif
                    uniform vec4 taps[4];
                    uniform sampler2D col;
                    void main() {
                        #if defined(GL_ES) && __VERSION__ < 300 && defined(%1$s)
                        gl_FragColor = %2$s;
                        #else
                        gl_FragColor = taps[int(gl_FragCoord.x)];
                        #endif
                    }
                    """.formatted(extension, operation), "Non-constant-index-expression");
            assertTrue(message, message.contains("without " + extension));
        }
    }

    // A device without fragment depth may take a fallback that glslang normally skips.
    @Test
    public void testGles100ValidatesFragmentDepthFallback() throws Exception {
        String message = assertRejectedProgram(LEGACY_VERTEX, """
                #if defined(GL_ES) && __VERSION__ < 300 && defined(GL_EXT_frag_depth)
                #extension GL_EXT_frag_depth : enable
                #endif
                uniform vec4 taps[4];
                void main() {
                    #if defined(GL_ES) && __VERSION__ < 300 && defined(GL_EXT_frag_depth)
                    gl_FragDepthEXT = gl_FragCoord.z;
                    gl_FragColor = taps[0];
                    #else
                    gl_FragColor = taps[int(gl_FragCoord.x)];
                    #endif
                }
                """, "Non-constant-index-expression");
        assertTrue(message, message.contains("without GL_EXT_frag_depth"));
    }

    // "all : warn" enables only supported extensions. Missing ones must stay disabled in the fallback.
    @Test
    public void testGles100WarnKeepsUnavailableExtensionsDisabled() throws Exception {
        for (String extension : List.of(
                "GL_OES_standard_derivatives", "GL_EXT_shader_texture_lod", "GL_EXT_frag_depth")) {
            String operation = switch (extension) {
                case "GL_OES_standard_derivatives" -> "gl_FragColor = vec4(dFdx(gl_FragCoord.x));";
                case "GL_EXT_shader_texture_lod" -> "gl_FragColor = texture2DLodEXT(col, gl_FragCoord.xy, 1.0);";
                default -> "gl_FragDepthEXT = gl_FragCoord.z;";
            };
            String message = assertRejectedProgram(LEGACY_VERTEX, """
                    #if defined(GL_ES) && __VERSION__ < 300
                    #extension all : warn
                    #endif
                    uniform sampler2D col;
                    void main() {
                        gl_FragColor = vec4(1.0);
                        #if defined(GL_ES) && __VERSION__ < 300 && !defined(%s)
                        %s
                        #endif
                    }
                    """.formatted(extension, operation), "required extension not requested");
            assertTrue(message, message.contains("without " + extension));
        }
    }

    // Disabling missing fragment depth must leave other supported features enabled by "all : warn".
    @Test
    public void testGles100WarnKeepsAvailableExtensionsEnabled() throws Exception {
        String fragment = compileLegacyFragment("""
                #if defined(GL_ES) && __VERSION__ < 300
                #extension all : warn
                #endif
                void main() {
                    #if defined(GL_ES) && __VERSION__ < 300 && !defined(GL_EXT_frag_depth) && defined(GL_OES_standard_derivatives)
                    gl_FragColor = vec4(dFdx(gl_FragCoord.x));
                    #else
                    gl_FragColor = vec4(1.0);
                    #endif
                }
                """);
        assertTrue(fragment, fragment.contains("#extension all : warn"));
        assertFalse(fragment, fragment.contains(": disable"));
    }

    // The invalid path needs derivatives present and texture LOD absent, so testing only all-on and all-off misses it.
    @Test
    public void testGles100ValidatesMixedExtensionAvailability() throws Exception {
        String message = assertRejectedProgram(LEGACY_VERTEX, """
                void main() {
                    gl_FragColor = vec4(0.0);
                    #if defined(GL_OES_standard_derivatives) && !defined(GL_EXT_shader_texture_lod)
                    while (gl_FragColor.x < 1.0) gl_FragColor.x += 0.1;
                    #endif
                }
                """, "while");
        assertTrue(message, message.contains("without GL_EXT_shader_texture_lod"));
    }

    // A fallback can compile separately yet fail to link because its varying has no vertex output.
    @Test
    public void testGles100LinksOptionalExtensionFallback() throws Exception {
        assertLinkError(LEGACY_VERTEX, """
                varying vec4 fallbackColor;
                void main() {
                    #ifdef GL_OES_standard_derivatives
                    gl_FragColor = vec4(1.0);
                    #else
                    gl_FragColor = fallbackColor;
                    #endif
                }
                """, "fallbackColor");
    }

    // A valid fallback stays intact in the packaged shader and only requires derivatives on the guarded path.
    @Test
    public void testGles100KeepsGuardedDerivative() throws Exception {
        String fragment = compileLegacyFragment("""
                #if defined(GL_ES) && __VERSION__ < 300 && defined(GL_OES_standard_derivatives)
                #extension GL_OES_standard_derivatives : require
                #endif
                void main() {
                    #if defined(GL_ES) && __VERSION__ < 300 && defined(GL_OES_standard_derivatives)
                    gl_FragColor = vec4(dFdx(gl_FragCoord.x));
                    #else
                    gl_FragColor = vec4(1.0);
                    #endif
                }
                """);
        assertTrue(fragment, fragment.contains("#extension GL_OES_standard_derivatives : require"));
        assertTrue(fragment, fragment.contains("gl_FragColor = vec4(1.0)"));
    }

    // The vertex and fragment shaders must be checked together under the same extension configuration.
    @Test
    public void testGles100LinksMatchingGuardedVaryings() throws Exception {
        compileWebProgram("""
                attribute vec4 position;
                #ifndef GL_EXT_shader_texture_lod
                varying vec4 fallbackColor;
                #endif
                void main() {
                    gl_Position = position;
                    #ifndef GL_EXT_shader_texture_lod
                    fallbackColor = position;
                    #endif
                }
                """, """
                #ifndef GL_EXT_shader_texture_lod
                varying vec4 fallbackColor;
                #endif
                void main() {
                    #ifdef GL_EXT_shader_texture_lod
                    gl_FragColor = vec4(1.0);
                    #else
                    gl_FragColor = fallbackColor;
                    #endif
                }
                """);
    }

    // The two output styles are legal in mutually exclusive branches and must stay in the shipped shader.
    @Test
    public void testGles100KeepsValidDrawBufferFallback() throws Exception {
        String fragment = compileLegacyFragment("""
                #ifdef GL_EXT_draw_buffers
                #extension GL_EXT_draw_buffers : require
                #endif
                void main() {
                    #ifndef GL_EXT_draw_buffers
                    gl_FragColor = vec4(1.0);
                    #else
                    gl_FragData[0] = vec4(1.0);
                    gl_FragData[1] = vec4(0.0);
                    #endif
                }
                """);
        assertTrue(fragment, fragment.contains("gl_FragColor = vec4(1.0)"));
        assertTrue(fragment, fragment.contains("gl_FragData[1]"));
    }

    // Replacing gl_FragData with an ordinary array must not hide a conflict with gl_FragColor.
    @Test
    public void testGles100RejectsMixedFragmentOutputs() throws Exception {
        assertRejectedProgram(LEGACY_VERTEX, """
                #if defined(GL_ES) && __VERSION__ < 300
                #extension GL_EXT_draw_buffers : require
                #endif
                #define COLOR gl_FragColor
                void main() {
                    COLOR = vec4(1.0);
                    gl_FragData[1] = vec4(0.0);
                }
                """, "Cannot use both gl_FragColor and gl_FragData");
    }

    // A nonzero output needs an active shader directive even when the device supports the extension.
    @Test
    public void testGles100RejectsUnavailableDrawBuffers() throws Exception {
        String enable = "#extension GL_EXT_draw_buffers : enable\n";
        for (String directives : List.of("", "#if 0\n" + enable + "#endif\n",
                enable + "#extension GL_EXT_draw_buffers : disable\n", enable + "#extension all : disable\n")) {
            assertRejectedProgram(LEGACY_VERTEX, directives + """
                    void main() {
                        gl_FragData[0] = vec4(0.0);
                        gl_FragData[1] = vec4(1.0);
                    }
                    """, "array index out of range");
        }
    }

    // Both stages see the context limit even if only the fragment shader enables draw buffers.
    @Test
    public void testGles100DrawBufferLimitInVertex() throws Exception {
        compileWebProgram("""
                attribute vec4 position;
                varying vec4 tint;
                #if defined(GL_ES) && __VERSION__ == 100 && defined(GL_EXT_draw_buffers)
                uniform vec4 colors[gl_MaxDrawBuffers];
                #else
                uniform vec4 colors[2];
                #endif
                void main() { gl_Position = position; tint = colors[1]; }
                """, """
                #if defined(GL_ES) && __VERSION__ == 100
                #extension GL_EXT_draw_buffers : require
                #endif
                varying vec4 tint;
                void main() { gl_FragColor = tint; }
                """);
    }

    // Disabling multiple outputs leaves the context limit available to ordinary arrays.
    @Test
    public void testGles100DrawBufferLimitWithDirectiveDisabled() throws Exception {
        String fragment = compileLegacyFragment("""
                #if defined(GL_ES) && __VERSION__ == 100
                #extension GL_EXT_draw_buffers : disable
                #endif
                uniform vec4 colors[gl_MaxDrawBuffers];
                void main() {
                    #ifdef GL_EXT_draw_buffers
                    gl_FragData[0] = colors[1];
                    #else
                    gl_FragData[0] = colors[0];
                    #endif
                }
                """);
        assertTrue(fragment, fragment.contains("colors[gl_MaxDrawBuffers]"));
    }

    // A context with several draw buffers still needs a shader directive to write the last one.
    @Test
    public void testGles100RejectsDrawBufferLimitWithoutDirective() throws Exception {
        assertRejectedProgram(LEGACY_VERTEX, """
                void main() { gl_FragData[gl_MaxDrawBuffers - 1] = vec4(1.0); }
                """, "array index out of range");
    }

    // Reading gl_MaxDrawBuffers alone requires validation with a limit of one on unsupported devices.
    @Test
    public void testGles100ChecksDrawBufferLimitWithoutSupport() throws Exception {
        String message = assertRejectedProgram(LEGACY_VERTEX, """
                uniform vec4 colors[gl_MaxDrawBuffers];
                void main() { gl_FragColor = colors[1]; }
                """, "array index out of range");
        assertTrue(message, message.contains("without GL_EXT_draw_buffers"));
    }

    // The enabled branch must not raise the output limit for devices using the fallback.
    @Test
    public void testGles100RejectsSecondOutputInDrawBufferFallback() throws Exception {
        String message = assertRejectedProgram(LEGACY_VERTEX, """
                #extension GL_EXT_draw_buffers : enable
                void main() {
                    #ifdef GL_EXT_draw_buffers
                    gl_FragData[0] = vec4(1.0);
                    #else
                    gl_FragData[1] = vec4(1.0);
                    #endif
                }
                """, "array index out of range");
        assertTrue(message, message.contains("without GL_EXT_draw_buffers"));
    }

    // Testing the extension elsewhere does not create a fallback when the shader explicitly requires it.
    @Test
    public void testGles100KeepsRequiredDrawBuffers() throws Exception {
        String fragment = compileLegacyFragment("""
                #if defined(GL_ES) && __VERSION__ < 300
                #extension GL_EXT_draw_buffers : require
                #endif
                void main() {
                    gl_FragData[0] = vec4(1.0);
                    #ifdef GL_EXT_draw_buffers
                    gl_FragData[0].a = 0.5;
                    #endif
                    gl_FragData[1] = vec4(0.0);
                }
                """);
        assertTrue(fragment, fragment.contains("gl_FragData[1]"));
    }

    // An active requirement excludes unsupported devices even when a following #error stops preprocessing.
    @Test
    public void testGles100KeepsRequiredExtensionWithErrorGuard() throws Exception {
        for (String extension : List.of("GL_EXT_draw_buffers", "GL_OES_standard_derivatives",
                "GL_EXT_shader_texture_lod", "GL_EXT_frag_depth")) {
            String fragment = compileLegacyFragment("""
                    #if defined(GL_ES) && __VERSION__ < 300
                    #extension %1$s : require
                    #ifndef %1$s
                    #error Unsupported extension
                    #endif
                    #endif
                    void main() { gl_FragColor = vec4(1.0); }
                    """.formatted(extension));
            assertTrue(fragment, fragment.contains("#extension " + extension + " : require"));
            assertTrue(fragment, fragment.contains("#error Unsupported extension"));
        }
    }

    // A requirement in an inactive branch cannot hide an error on devices using the fallback.
    @Test
    public void testGles100ReportsErrorWithInactiveRequirement() throws Exception {
        String message = assertRejectedProgram(LEGACY_VERTEX, """
                #if defined(GL_ES) && __VERSION__ < 300
                #ifdef GL_OES_standard_derivatives
                #extension GL_OES_standard_derivatives : require
                #else
                #error Broken fallback
                #endif
                #endif
                void main() { gl_FragColor = vec4(1.0); }
                """, "Broken fallback");
        assertTrue(message, message.contains("without GL_OES_standard_derivatives"));
    }

    // An available required extension does not excuse a missing fallback for a different optional extension.
    @Test
    public void testGles100ReportsErrorWithUnrelatedRequirement() throws Exception {
        String message = assertRejectedProgram(LEGACY_VERTEX, """
                #if defined(GL_ES) && __VERSION__ < 300
                #extension GL_EXT_frag_depth : require
                #ifndef GL_OES_standard_derivatives
                #error Missing derivatives
                #endif
                #endif
                void main() { gl_FragColor = vec4(1.0); }
                """, "Missing derivatives");
        assertTrue(message, message.contains("without GL_OES_standard_derivatives"));
    }

    // gl_FragData at a constant expression evaluating to zero is legal without an extension.
    @Test
    public void testGles100KeepsFirstDrawBufferWithoutExtension() throws Exception {
        String fragment = compileLegacyFragment("""
                void main() {
                    const int first = 1 - 1;
                    gl_FragData[first] = vec4(1.0);
                }
                """);
        assertTrue(fragment, fragment.contains("gl_FragData[first]"));
    }

    // The same loop can write two outputs with draw buffers and just the first output without them.
    @Test
    public void testGles100LoopIndexedDrawBufferFallback() throws Exception {
        String fragment = compileLegacyFragment("""
                #if defined(GL_ES) && __VERSION__ == 100 && defined(GL_EXT_draw_buffers)
                #extension GL_EXT_draw_buffers : enable
                #define OUTPUTS 2
                #else
                #define OUTPUTS 1
                #endif
                void main() {
                    for (int i = 0; i < OUTPUTS; i++) gl_FragData[i] = vec4(float(i));
                }
                """);
        assertTrue(fragment, fragment.contains("#define OUTPUTS 1"));
        assertTrue(fragment, fragment.contains("gl_FragData[i]"));
        assertFalse(fragment, fragment.contains("dm_FragData"));
    }

    // A one-iteration loop may index the first output even with no extension guards or macros.
    @Test
    public void testGles100LoopIndexedSingleOutput() throws Exception {
        String fragment = compileLegacyFragment("""
                invariant gl_FragData;
                void main() {
                    for (int i = 0; i < 1; i++) (gl_FragData)[i] = vec4(float(i));
                }
                """);
        assertTrue(fragment, fragment.contains("(gl_FragData)[i]"));
    }

    // Redirecting gl_FragData to a temporary array must not make it legal in a global initializer.
    @Test
    public void testGles100RejectsDrawBufferInitializer() throws Exception {
        assertRejectedProgram(LEGACY_VERTEX, """
                uniform vec4 tint;
                #if defined(GL_ES) && __VERSION__ == 100
                vec4 color = gl_FragData[0];
                #else
                #define color tint
                #endif
                void main() { gl_FragData[0] = color; }
                """, "global initializer");
    }

    // The single-output validation array must still reject non-constant runtime indices.
    @Test
    public void testGles100RejectsDynamicSingleOutput() throws Exception {
        assertRejectedProgram(LEGACY_VERTEX, """
                void main() { gl_FragData[int(gl_FragCoord.x)] = vec4(1.0); }
                """, "Non-constant-index-expression");
    }

    // Checks that ES 1.00 loop validation preserves the extension required by multiple render targets.
    @Test
    public void testGles100LoopWithMultipleRenderTargets() throws Exception {
        String fragment = compileProgram(POSITION_VERTEX, """
                #version 140
                out vec4 color;
                out vec4 reflection;
                void main() {
                    color = vec4(1.0);
                    reflection = vec4(2.0);
                    for (int i = 0; i < 8; ++i) {
                        if (gl_FragCoord.x > float(i)) color *= gl_FragCoord;
                    }
                }
                """);
        assertTrue(fragment, fragment.contains("#extension GL_EXT_draw_buffers : require"));
        assertTrue(fragment, fragment.contains("gl_FragData[1]"));
    }

    // Checks that a constant-bound loop can select draw buffers without changing the shipped WebGL shader.
    @Test
    public void testGles100LoopIndexedDrawBuffers() throws Exception {
        String fragment = compileProgram(POSITION_VERTEX, """
                #version 140
                out vec4 color[2];
                void main() {
                    for (int i = 0; i < 2; ++i) {
                        if (gl_FragCoord.x > float(i)) color[i] = vec4(float(i));
                        else color[i] = vec4(0.0);
                    }
                }
                """);
        assertTrue(fragment, fragment.contains("#extension GL_EXT_draw_buffers : require"));
        assertTrue(fragment, fragment.contains("gl_FragData["));
    }

    // Checks that validating draw buffers as an array still rejects arbitrary runtime indices.
    @Test
    public void testGles100RejectsDynamicDrawBufferIndex() throws Exception {
        assertRejectedProgram(POSITION_VERTEX, """
                #version 140
                out vec4 color[2];
                void main() { color[int(gl_FragCoord.x)] = vec4(1.0); }
                """, "Non-constant-index-expression");
    }

    // Both stages should compile once per program. Caller edits and pipeline reuse must not leak cached bytes.
    @Test
    public void testGles100StageCacheLifetime() throws Exception {
        class CountingPipeline extends ShaderCompilePipeline {
            int compilations;

            CountingPipeline() throws IOException {
                super("cachedStages");
            }

            @Override
            protected Shaderc.ShaderCompileResult generateCrossCompiledShader(CrossCompileOptions options)
                    throws CompileExceptionError {
                ++compilations;
                return super.generateCrossCompiledShader(options);
            }
        }

        CountingPipeline pipeline = new CountingPipeline();
        ShaderDesc.Language target = ShaderDesc.Language.LANGUAGE_GLES_SM100;
        ShaderDesc.ShaderType fragment = ShaderDesc.ShaderType.SHADER_TYPE_FRAGMENT;
        byte[] expected;
        try {
            ShaderCompilePipeline.createShaderPipeline(pipeline, toShaderDescs(POSITION_VERTEX, COLOR_FRAGMENT),
                    new ShaderCompilePipeline.Options());
            byte[] source = pipeline.crossCompile(fragment, target).data;
            assertEquals(2, pipeline.compilations);
            expected = source.clone();
            source[0] = 0;
            pipeline.crossCompile(ShaderDesc.ShaderType.SHADER_TYPE_VERTEX, target);
            assertArrayEquals(expected, pipeline.crossCompile(fragment, target).data);
            assertEquals(2, pipeline.compilations);
        } finally {
            ShaderCompilePipeline.destroyShaderPipeline(pipeline);
        }

        try {
            String next = COLOR_FRAGMENT.replace("vec4(1.0)", "vec4(0.0)");
            ShaderCompilePipeline.createShaderPipeline(pipeline, toShaderDescs(POSITION_VERTEX, next),
                    new ShaderCompilePipeline.Options());
            assertFalse(java.util.Arrays.equals(expected, pipeline.crossCompile(fragment, target).data));
            assertEquals(4, pipeline.compilations);
        } finally {
            ShaderCompilePipeline.destroyShaderPipeline(pipeline);
        }
    }

    // Checks that ES 1.00 keeps a valid light loop with an early break and an inlined array lookup (#12866).
    @Test
    public void testGles100LightLoop() throws Exception {
        String fs = """
                #version 140
                uniform LightBuffer { vec4 lights[8]; vec4 info; };
                out vec4 color;
                vec4 sample_light(int i) { return lights[i]; }
                void main() {
                    vec4 total = vec4(0.0);
                    for (int i = 0; i < 8; ++i) {
                        if (i >= int(info.w)) break;
                        total += sample_light(i);
                    }
                    color = total;
                }
                """;

        ShaderCompilePipeline pipeline = new ShaderCompilePipeline("lightLoop");
        try {
            ShaderCompilePipeline.createShaderPipeline(pipeline, toShaderDescs(POSITION_VERTEX, fs),
                    new ShaderCompilePipeline.Options());
            ShaderDesc.ShaderType fragment = ShaderDesc.ShaderType.SHADER_TYPE_FRAGMENT;
            byte[] spirv = pipeline.crossCompile(fragment, ShaderDesc.Language.LANGUAGE_SPIRV).data;
            byte[] es300 = pipeline.crossCompile(fragment, ShaderDesc.Language.LANGUAGE_GLES_SM300).data;
            compileAndValidateGles100Fragment(pipeline);
            assertArrayEquals(spirv, pipeline.crossCompile(fragment, ShaderDesc.Language.LANGUAGE_SPIRV).data);
            assertArrayEquals(es300, pipeline.crossCompile(fragment, ShaderDesc.Language.LANGUAGE_GLES_SM300).data);
        } finally {
            ShaderCompilePipeline.destroyShaderPipeline(pipeline);
        }
    }

    // Checks that retrying the vertex stage preserves the shared sampler name in the fragment shader.
    @Test
    public void testGles100SplitSamplerWithVertexFallback() throws Exception {
        // The regular optimizer moves the accumulation into the loop increment, forcing an ES 1.00 retry.
        assertSplitSamplerNames("""
                #version 140
                in vec4 position;
                uniform Filter { vec4 taps[8]; vec4 info; };
                uniform sampler2D baseMap;
                void main() {
                    vec4 total = texture(baseMap, position.xy);
                    for (int i = 0; i < 8; ++i) {
                        if (i >= int(info.w)) break;
                        total += taps[i];
                    }
                    gl_Position = position * total;
                }
                """);
    }

    // Checks that removing a disabled vertex lookup keeps the fragment-only sampler available.
    @Test
    public void testGles100SplitSamplerWithDisabledVertexLookup() throws Exception {
        assertSplitSamplerNames("""
                #version 140
                in vec4 position;
                uniform Filter { vec4 taps[8]; vec4 info; };
                uniform sampler2D baseMap;
                uniform sampler2D optionalMap;
                void main() {
                    bool useMap = false;
                    if (info.x > 0.5) useMap = false;
                    gl_Position = position * texture(baseMap, position.xy);
                    for (int i = 0; i < 8; ++i) {
                        if (i >= int(info.w)) break;
                        if (taps[i].x > info.w) gl_Position *= taps[i];
                    }
                    if (useMap) gl_Position *= texture(optionalMap, position.xy);
                }
                """);
    }

    private void assertSplitSamplerNames(String vs) throws Exception {
        String fs = """
                #version 140
                uniform sampler2D baseMap;
                uniform sampler2D optionalMap;
                out vec4 color;
                void main() {
                    color = texture(baseMap, gl_FragCoord.xy) + texture(optionalMap, gl_FragCoord.xy);
                }
                """;

        ShaderCompilePipeline.Options options = new ShaderCompilePipeline.Options();
        options.splitTextureSamplers = true;
        ShaderCompilePipeline pipeline = new ShaderCompilePipeline("splitSamplers");
        try {
            ShaderCompilePipeline.createShaderPipeline(pipeline, toShaderDescs(vs, fs), options);
            String fragment = compileAndValidateGles100Fragment(pipeline);
            SPIRVReflector vertexReflection = pipeline.getReflectionData(ShaderDesc.ShaderType.SHADER_TYPE_VERTEX);
            SPIRVReflector fragmentReflection = pipeline.getReflectionData(ShaderDesc.ShaderType.SHADER_TYPE_FRAGMENT);
            int bothStages = Shaderc.ShaderStage.SHADER_STAGE_VERTEX.getValue()
                    | Shaderc.ShaderStage.SHADER_STAGE_FRAGMENT.getValue();
            Shaderc.ShaderResource shared = getShaderResource(vertexReflection, "baseMap");
            assertNotNull(shared);
            assertEquals(bothStages, shared.stageFlags);
            assertNull(getShaderResource(fragmentReflection, "baseMap"));
            assertNull(getShaderResource(vertexReflection, "optionalMap"));
            assertNotNull(getShaderResource(fragmentReflection, "optionalMap"));
            assertTrue(fragment, fragment.contains("sampler2D baseMap;"));
            assertTrue(fragment, fragment.contains("sampler2D optionalMap;"));
            assertFalse(fragment, fragment.contains("SPIRV_Cross_Combined"));
        } finally {
            ShaderCompilePipeline.destroyShaderPipeline(pipeline);
        }
    }

    private static String disabledSamplerFragment(String flag, String loopBody) {
        return """
                #version 140
                uniform LightBuffer { vec4 lights[8]; vec4 info; };
                uniform sampler2D optionalMap;
                out vec4 color;
                void main() {
                    %s
                    vec4 total = info;
                    for (int i = 0; i < 8; ++i) {
                        if (i >= int(info.w)) break;
                        %s
                    }
                    color = total;
                    if (useMap) color *= texelFetch(optionalMap, ivec2(0), 0);
                }
                """.formatted(flag, loopBody);
    }

    private void assertDisabledSamplerRemoved(String flag, String loopBody) throws Exception {
        String fs = disabledSamplerFragment(flag, loopBody);

        ShaderCompilePipeline pipeline = new ShaderCompilePipeline("disabledSampler");
        try {
            ShaderCompilePipeline.createShaderPipeline(pipeline, toShaderDescs(POSITION_VERTEX, fs),
                    new ShaderCompilePipeline.Options());
            String fragment = compileAndValidateGles100Fragment(pipeline);
            assertFalse(fragment.contains("optionalMap"));
            assertNull(getShaderResource(
                    pipeline.getReflectionData(ShaderDesc.ShaderType.SHADER_TYPE_FRAGMENT), "optionalMap"));
        } finally {
            ShaderCompilePipeline.destroyShaderPipeline(pipeline);
        }
    }

    // Checks that ES 1.00 drops a disabled texture fetch without moving the sum into the loop increment.
    @Test
    public void testGles100LoopRemovesDisabledSampler() throws Exception {
        assertDisabledSamplerRemoved("bool useMap = false;", "total += lights[i];");
    }

    // Checks that a sampler disabled on multiple paths stays absent from both ES 1.00 and shared reflection.
    @Test
    public void testGles100LoopSamplerFallback() throws Exception {
        assertDisabledSamplerRemoved("bool useMap = false; if (info.x > 0.5) useMap = false;",
                "if (lights[i].x > info.w) discard;");
    }

    // Checks that an active vertex sampler cannot hide a disabled ES 1.00 fragment fetch during merging.
    @Test
    public void testGles100SharedSamplerWithFragmentFallback() throws Exception {
        String vs = """
                #version 140
                in vec4 position;
                uniform sampler2D optionalMap;
                void main() { gl_Position = position * texture(optionalMap, position.xy); }
                """;
        String fs = disabledSamplerFragment("bool useMap = false; if (info.x > 0.5) useMap = false;",
                "if (lights[i].x > info.w) discard;");
        ShaderCompilePipeline pipeline = new ShaderCompilePipeline("vertexSampler");
        try {
            ShaderCompilePipeline.createShaderPipeline(pipeline, toShaderDescs(vs, fs),
                    new ShaderCompilePipeline.Options());
            String fragment = compileAndValidateGles100Fragment(pipeline);
            assertFalse(fragment.contains("optionalMap"));
            Shaderc.ShaderResource texture = getShaderResource(
                    pipeline.getReflectionData(ShaderDesc.ShaderType.SHADER_TYPE_VERTEX), "optionalMap");
            assertEquals(Shaderc.ShaderStage.SHADER_STAGE_VERTEX.getValue(), texture.stageFlags);
        } finally {
            ShaderCompilePipeline.destroyShaderPipeline(pipeline);
        }
    }

    // Checks that ES 1.00 validation sees the two page samplers produced by Bob's texture array conversion.
    @Test
    public void testGles100LoopWithTextureArrayFallback() throws Exception {
        String fs = """
                #version 140
                uniform sampler2DArray atlas;
                uniform sampler2D optionalMap;
                out vec4 color;
                void main() {
                    bool useMap = false;
                    if (gl_FragCoord.x > 0.5) useMap = false;
                    color = texture(atlas, gl_FragCoord.xyz);
                    for (int i = 0; i < 4; ++i) {
                        if (gl_FragCoord.x > float(i)) color = texture(atlas, vec3(gl_FragCoord.xy, float(i)));
                    }
                    if (useMap) color *= texelFetch(optionalMap, ivec2(0), 0);
                }
                """;
        IShaderCompiler.CompileOptions options = new IShaderCompiler.CompileOptions();
        options.maxPageCount = 2;
        IShaderCompiler compiler = ShaderCompilers.GetCommonShaderCompiler(Platform.WasmWeb);
        ShaderProgramBuilder.ShaderCompileResult result = compiler.compile(
                toShaderDescs(POSITION_VERTEX, fs), "arrayLoop.spc", options);
        ShaderDesc program = ShaderProgramBuilder.buildResultsToShaderDescBuildResults(result).shaderDesc;
        ShaderDesc.Shader vertex = null;
        ShaderDesc.Shader fragment = null;
        for (ShaderDesc.Shader shader : program.getShadersList()) {
            if (shader.getLanguage() == ShaderDesc.Language.LANGUAGE_GLES_SM100) {
                if (shader.getShaderType() == ShaderDesc.ShaderType.SHADER_TYPE_VERTEX) vertex = shader;
                if (shader.getShaderType() == ShaderDesc.ShaderType.SHADER_TYPE_FRAGMENT) fragment = shader;
            }
        }
        assertNotNull(vertex);
        assertNotNull(fragment);
        assertFalse(vertex.hasVariantTextureArray());
        assertTrue(fragment.getVariantTextureArray());
        assertTrue(fragment.getSource().toStringUtf8().contains("sampler2D atlas_1;"));
        assertValidGles100Program(vertex.getSource().toByteArray(), fragment.getSource().toByteArray());
    }

    // The raw compiler API and the paged variant must share a cache without exposing its mutable data.
    @Test
    public void testGles100TextureArrayCache() throws Exception {
        String fs = """
                #version 140
                uniform sampler2DArray atlas;
                out vec4 color;
                void main() { color = texture(atlas, gl_FragCoord.xyz); }
                """;
        var options = new ShaderCompilePipeline.Options();
        options.maxPageCount = 2;
        var type = ShaderDesc.ShaderType.SHADER_TYPE_FRAGMENT;
        var language = ShaderDesc.Language.LANGUAGE_GLES_SM100;
        ShaderCompilePipeline pipeline = new ShaderCompilePipeline("arrayCache");
        try {
            ShaderCompilePipeline.createShaderPipeline(pipeline, toShaderDescs(POSITION_VERTEX, fs), options);
            var variant = pipeline.crossCompileTextureArrayVariant(type, language);
            assertArrayEquals(new String[] {"atlas"}, variant.arraySamplers);
            assertTrue(variant.source.contains("sampler2D atlas_1;"));
            variant.arraySamplers[0] = "changed";
            byte[] raw = pipeline.crossCompile(type, language).data;
            assertTrue(new String(raw, StandardCharsets.UTF_8).contains("sampler2DArray atlas;"));
            assertArrayEquals(new String[] {"atlas"},
                    pipeline.crossCompileTextureArrayVariant(type, language).arraySamplers);
        } finally {
            ShaderCompilePipeline.destroyShaderPipeline(pipeline);
        }
    }

    private void assertDisabledOperationRemoved(String operation) throws Exception {
        String fs = """
                #version 140
                uniform sampler2D col;
                out vec4 color;
                void main() {
                    bool enabled = false;
                    if (gl_FragCoord.x > 0.5) enabled = false;
                    color = vec4(1.0);
                    for (int i = 0; i < 4; ++i) {
                        if (gl_FragCoord.x > float(i)) color = texture(col, gl_FragCoord.xy * float(i));
                    }
                    if (enabled) color *= %s;
                }
                """.formatted(operation);
        String fragment = compileProgram(POSITION_VERTEX, fs);
        assertTrue(fragment, fragment.contains("texture2D(col,"));
    }

    // Checks that a disabled integer modulo cannot reach WebGL 1 even when sampler reflection is unchanged.
    @Test
    public void testGles100DisabledModulo() throws Exception {
        assertDisabledOperationRemoved("float(int(gl_FragCoord.x) % 4)");
    }

    // Checks that a disabled texelFetch on a live sampler cannot prevent ES 1.00 compilation.
    @Test
    public void testGles100DisabledFetchOnActiveSampler() throws Exception {
        assertDisabledOperationRemoved("texelFetch(col, ivec2(0), 0)");
    }

    private String compileLoopWithOptionalOperation(String flag, String operation) throws Exception {
        return compileLoopWithOptionalOperation("", flag, operation);
    }

    private String compileLoopWithOptionalOperation(String declarations, String flag, String operation)
            throws Exception {
        return compileProgram(POSITION_VERTEX, loopWithOptionalOperation(declarations, flag, operation));
    }

    private static String loopWithOptionalOperation(String declarations, String flag, String operation) {
        // The accumulator forces the ES 1.00 retry. Keep col active even when the operation is dead.
        return """
                #version 140
                uniform Filter { vec4 taps[8]; vec4 info; };
                uniform sampler2D col;
                out vec4 color;
                %s
                void main() {
                    %s
                    vec4 total = texture(col, gl_FragCoord.xy);
                    for (int i = 0; i < 8; ++i) {
                        if (i >= int(info.w)) break;
                        total += taps[i];
                    }
                    color = total;
                    %s
                }
                """.formatted(declarations, flag, operation);
    }

    // A constant switch can restore an unreachable derivative when the retry uses fewer optimizer passes.
    @Test
    public void testGles100RejectsDerivativeExtensionAddedByRetry() throws Exception {
        String fragment = loopWithOptionalOperation("", "int enabled = 0; if (info.x > 0.5) enabled = 0;",
                "switch (enabled) { case 0: break; default: color *= dFdx(gl_FragCoord.x); break; }");
        assertRejectedProgram(POSITION_VERTEX, fragment, "fallback requires extension 'GL_OES_standard_derivatives'");
    }

    // Changing only the y component leaves the x component false and the texture LOD operation disabled.
    @Test
    public void testGles100RejectsTextureLodExtensionAddedByRetry() throws Exception {
        String fragment = loopWithOptionalOperation("",
                "bvec2 flags = bvec2(false); if (info.x > 0.5) flags.y = info.x > 0.2;",
                "if (flags.x) color *= textureLod(col, gl_FragCoord.xy, 1.0);");
        assertRejectedProgram(POSITION_VERTEX, fragment, "fallback requires extension 'GL_EXT_shader_texture_lod'");
    }

    // A disabled derivative must not require a WebGL 1 extension after the loop retry.
    @Test
    public void testGles100RetryRemovesDisabledDerivative() throws Exception {
        String fragment = compileLoopWithOptionalOperation("bool enabled = false; if (info.x > 0.5) enabled = false;",
                "if (enabled) color *= dFdx(gl_FragCoord.x);");
        assertFalse(fragment, fragment.contains("GL_OES_standard_derivatives"));
        assertFalse(fragment, fragment.contains("dFdx"));
    }

    // A disabled textureLod on a live sampler must not add an extension during the retry.
    @Test
    public void testGles100RetryRemovesDisabledTextureLod() throws Exception {
        String fragment = compileLoopWithOptionalOperation("bool enabled = false; if (info.x > 0.5) enabled = false;",
                "if (enabled) color *= textureLod(col, gl_FragCoord.xy, 1.0);");
        assertFalse(fragment, fragment.contains("GL_EXT_shader_texture_lod"));
        assertFalse(fragment, fragment.contains("texture2DLodEXT"));
        assertTrue(fragment, fragment.contains("texture2D(col,"));
    }

    private String compileLoopWithOptionalTextureLod(String flag) throws Exception {
        return compileLoopWithOptionalOperation("""
                vec4 optional(bool enabled) {
                    if (enabled) return textureLod(col, gl_FragCoord.xy, 1.0);
                    return vec4(1.0);
                }
                """, flag, "color *= optional(enabled);");
    }

    // A helper argument must disable the same texture lookup as a flag tested directly in main.
    @Test
    public void testGles100RetryFoldsHelperArgument() throws Exception {
        String disabled = compileLoopWithOptionalTextureLod("bool enabled = false; if (info.x > 0.5) enabled = false;");
        assertFalse(disabled, disabled.contains("GL_EXT_shader_texture_lod"));
        assertFalse(disabled, disabled.contains("texture2DLodEXT"));
        assertTrue(disabled, disabled.contains("texture2D(col,"));
    }

    // Inlining must keep the lookup and extension when the helper receives a runtime flag.
    @Test
    public void testGles100RetryKeepsDynamicHelperArgument() throws Exception {
        String dynamic = compileLoopWithOptionalTextureLod("bool enabled = false; if (info.x > 0.5) enabled = true;");
        assertTrue(dynamic, dynamic.contains("GL_EXT_shader_texture_lod : require"));
        assertTrue(dynamic, dynamic.contains("texture2DLodEXT"));
    }

    // If both returns are false, an unreachable texelFetch must not fail the ES 1.00 retry.
    @Test
    public void testGles100RetryFoldsHelperReturn() throws Exception {
        String fragment = compileLoopWithOptionalOperation("""
                bool useDetail() {
                    if (info.x > 0.5) return false;
                    return false;
                }
                """, "", "if (useDetail()) color *= texelFetch(col, ivec2(0), 0);");
        assertTrue(fragment, fragment.contains("texture2D(col,"));
    }

    // A disabled flag in a struct must not add a derivative extension to the retried shader.
    @Test
    public void testGles100RetryFoldsStructFlag() throws Exception {
        String fragment = compileLoopWithOptionalOperation("struct Options { bool enabled; };",
                "Options opts; opts.enabled = false; if (info.x > 0.5) opts.enabled = false;",
                "if (opts.enabled) color *= dFdx(gl_FragCoord.x);");
        assertFalse(fragment, fragment.contains("GL_OES_standard_derivatives"));
        assertFalse(fragment, fragment.contains("dFdx"));
    }

    // The analysis creates a false constant when the original shader contains only true.
    @Test
    public void testGles100RetryFoldsNegatedFlag() throws Exception {
        String fragment = compileLoopWithOptionalOperation("bool disabled = true; if (info.x > 0.5) disabled = true;",
                "if (!disabled) color *= textureLod(col, gl_FragCoord.xy, 1.0);");
        assertFalse(fragment, fragment.contains("GL_EXT_shader_texture_lod"));
        assertTrue(fragment, fragment.contains("texture2D(col,"));
    }

    // An integer flag needs no boolean literal in the original SPIR-V, but can still disable a derivative.
    @Test
    public void testGles100RetryFoldsIntegerFlag() throws Exception {
        String fragment = compileLoopWithOptionalOperation("int enabled = 0; if (info.x > 0.5) enabled = 0;",
                "if (enabled != 0) color *= dFdx(gl_FragCoord.x);");
        assertFalse(fragment, fragment.contains("GL_OES_standard_derivatives"));
    }

    // Both branch directions can become constant. A dead texelFetch must not fail compilation.
    @Test
    public void testGles100RetryFoldsBothDirections() throws Exception {
        String fragment = compileLoopWithOptionalOperation("int mode = 0; if (info.x > 0.5) mode = 0;",
                "if (mode == 0) color *= info.y; else color *= texelFetch(col, ivec2(0), 0);\n"
                + "if (mode != 0) color *= texelFetch(col, ivec2(1), 0);");
        assertTrue(fragment, fragment.contains("info.y"));
    }

    // A constant boolean mask in mix selects a value without emitting a conditional branch.
    @Test
    public void testGles100RetryFoldsDisabledSelection() throws Exception {
        String fragment = compileLoopWithOptionalOperation("bool enabled = false; if (info.x > 0.5) enabled = false;",
                "color = mix(total, textureLod(col, gl_FragCoord.xy, 1.0), bvec4(enabled));");
        assertFalse(fragment, fragment.contains("GL_EXT_shader_texture_lod"));
    }

    // A mixed mask needs components from both inputs, even when the mask is constant.
    @Test
    public void testGles100RetryKeepsPartialSelection() throws Exception {
        String fragment = compileLoopWithOptionalOperation("bool enabled = false; if (info.x > 0.5) enabled = false;",
                "color = mix(total, textureLod(col, gl_FragCoord.xy, 1.0), bvec4(enabled, true, enabled, true));");
        assertTrue(fragment, fragment.contains("texture2DLodEXT"));
        assertTrue(fragment, fragment.contains("texture2D(col,"));
    }

    // A runtime flag can enable the operation, so the retry must preserve its extension.
    @Test
    public void testGles100RetryKeepsConditionalTextureLod() throws Exception {
        String fragment = compileLoopWithOptionalOperation("bool enabled = false; if (info.x > 0.5) enabled = true;",
                "if (enabled) color *= textureLod(col, gl_FragCoord.xy, 1.0);");
        assertTrue(fragment, fragment.contains("GL_EXT_shader_texture_lod : require"));
        assertTrue(fragment, fragment.contains("texture2DLodEXT"));
    }

    // Checks that an always-false flag stays folded even when the accumulator forces the retry.
    @Test
    public void testGles100RetryRemovesDisabledSampler() throws Exception {
        assertDisabledSamplerRemoved("bool useMap = false; if (info.x > 0.5) useMap = false;", "total += lights[i];");
    }

    // Checks that Bob rejects a multiplicative loop increment even after retrying without SSA rewriting.
    @Test
    public void testGles100RejectsInvalidLoopFallback() throws Exception {
        assertRejectedProgram(POSITION_VERTEX, """
                #version 140
                out vec4 color;
                void main() {
                    vec4 total = gl_FragCoord;
                    for (int i = 1; i < 8; i *= 2) total *= vec4(float(i));
                    color = total;
                }
                """, "loop-index");
    }

    // Both arms overwrite the initial value. Only the full optimizer removes
    // the initial read, so this still exercises the retry's reflection guard.
    private static String loopWithDisabledBinding(String declarations, String initialValue, String writeResult) {
        return """
                #version 140
                uniform LightBuffer { vec4 lights[8]; vec4 info; };
                %s
                void main() {
                    vec4 result = %s;
                    vec4 total = info;
                    for (int i = 0; i < 8; ++i) {
                        if (i >= int(info.w)) break;
                        total += lights[i];
                    }
                    if (info.x > 0.5) result = total;
                    else result = total.wzyx;
                    %s
                }
                """.formatted(declarations, initialValue, writeResult);
    }

    // Checks that the retry cannot restore a sampler missing from shared reflection.
    @Test
    public void testGles100RejectsUnreflectedSampler() throws Exception {
        String fs = loopWithDisabledBinding(
                "uniform sampler2D optionalMap; out vec4 color;",
                "texture(optionalMap, gl_FragCoord.xy)", "color = result;");
        assertRejectedProgram(POSITION_VERTEX, fs, "sampler 'optionalMap'");
    }

    // Checks that an ES 1.00 retry cannot reintroduce a disabled block that conflicts with a vertex uniform.
    @Test
    public void testGles100RejectsUnreflectedUniformBlock() throws Exception {
        String vs = """
                #version 140
                in vec4 position;
                uniform VertexParams { mat4 vp; } params;
                void main() { gl_Position = params.vp * position; }
                """;
        String fs = loopWithDisabledBinding(
                "uniform FragmentParams { vec4 dead; } params; out vec4 color;",
                "params.dead", "color = result;");
        assertRejectedProgram(vs, fs, "uniform block 'FragmentParams'");
    }

    // Checks that the retry cannot add a fragment varying with no matching vertex output.
    @Test
    public void testGles100RejectsUnreflectedFragmentInput() throws Exception {
        String fs = loopWithDisabledBinding(
                "in vec4 optional; out vec4 color;",
                "optional", "color = result;");
        assertRejectedProgram(POSITION_VERTEX, fs, "fragment input 'optional'");
    }

    // Checks that a retry cannot add a vertex attribute missing from the material's reflection.
    @Test
    public void testGles100RejectsUnreflectedVertexAttribute() throws Exception {
        String vs = loopWithDisabledBinding(
                "in vec4 position; in vec4 optional;",
                "optional", "gl_Position = position * result;");
        assertRejectedProgram(vs, COLOR_FRAGMENT, "vertex attribute 'optional'");
    }

    // Checks that the ES 1.00 fragment retry sees shared blocks removed from merged fragment reflection.
    @Test
    public void testGles100SharedBlockWithFragmentRetry() throws Exception {
        compileProgram("""
                #version 140
                in vec4 position;
                uniform LightBuffer { vec4 lights[8]; vec4 info; } light;
                void main() { gl_Position = position * light.info; }
                """, """
                #version 140
                uniform LightBuffer { vec4 lights[8]; vec4 info; } light;
                out vec4 color;
                void main() {
                    vec4 total = light.info;
                    for (int i = 0; i < 8; ++i) {
                        if (i >= int(light.info.w)) break;
                        total += light.lights[i];
                    }
                    color = total;
                }
                """);
    }

    // Checks nested vertex loops in ES 1.00 and preserves the merged uniform binding across stages (#12866).
    @Test
    public void testGles100NestedVertexLoops() throws Exception {
        String vs = """
                #version 140
                in vec4 position;
                uniform weights { vec4 taps[3]; };
                out vec4 filtered;
                void main() {
                    vec4 total = vec4(0.0);
                    for (int y = 0; y < 3; ++y) {
                        for (int x = 0; x < 3; ++x) {
                            total += taps[x] * taps[y];
                        }
                    }
                    filtered = total;
                    gl_Position = position;
                }
                """;
        String fs = """
                #version 140
                in vec4 filtered;
                uniform weights { vec4 taps[3]; };
                out vec4 color;
                void main() { color = filtered * taps[0]; }
                """;

        ShaderCompilePipeline pipeline = new ShaderCompilePipeline("nestedLoops");
        try {
            ShaderCompilePipeline.createShaderPipeline(pipeline, toShaderDescs(vs, fs),
                    new ShaderCompilePipeline.Options());
            compileAndValidateGles100Fragment(pipeline);
            SPIRVReflector vsReflection = pipeline.getReflectionData(ShaderDesc.ShaderType.SHADER_TYPE_VERTEX);
            SPIRVReflector fsReflection = pipeline.getReflectionData(ShaderDesc.ShaderType.SHADER_TYPE_FRAGMENT);
            int bothStages = Shaderc.ShaderStage.SHADER_STAGE_VERTEX.getValue()
                    | Shaderc.ShaderStage.SHADER_STAGE_FRAGMENT.getValue();
            Shaderc.ShaderResource weights = getShaderResource(vsReflection, "weights");
            assertNotNull(weights);
            assertEquals(bothStages, weights.stageFlags);
            assertNull(getShaderResource(fsReflection, "weights"));
        } finally {
            ShaderCompilePipeline.destroyShaderPipeline(pipeline);
        }
    }
}
