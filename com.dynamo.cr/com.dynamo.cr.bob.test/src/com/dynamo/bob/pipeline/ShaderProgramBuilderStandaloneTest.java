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

import com.dynamo.bob.Platform;
import com.dynamo.bob.Project;
import com.dynamo.bob.fs.DefaultFileSystem;
import com.dynamo.graphics.proto.Graphics.ShaderDesc;
import org.junit.Rule;
import org.junit.Test;
import org.junit.rules.TemporaryFolder;

import java.nio.file.Files;
import java.nio.file.Path;
import java.util.ArrayList;
import java.util.Arrays;

import static org.junit.Assert.assertArrayEquals;
import static org.junit.Assert.assertEquals;
import static org.junit.Assert.assertFalse;
import static org.junit.Assert.assertTrue;
import static org.junit.Assert.fail;

public class ShaderProgramBuilderStandaloneTest {
    @Rule
    public TemporaryFolder temporary = new TemporaryFolder();

    private String[] createProgram(String name, String color) throws Exception {
        Path root = temporary.newFolder(name).toPath();
        Path vertex = root.resolve("shader.vp");
        Path fragment = root.resolve("shader.fp");
        Files.writeString(vertex, "#version 450\nlayout(location=0) in vec4 position;\n"
                + "void main() { gl_Position = position; }\n");
        Files.writeString(fragment, "#version 450\n#include \"/color.glsl\"\n"
                + "layout(location=0) out vec4 color;\nvoid main() { color = shader_color(); }\n");
        Files.writeString(root.resolve("color.glsl"), "vec4 shader_color() { return vec4(" + color + "); }\n");
        return new String[] {vertex.toString(), fragment.toString(), root.resolve("shader.spc").toString(),
                             Platform.getHostPlatform().getPair(), root.toString()};
    }

    private String[] batch(String[] ... programs) {
        ArrayList<String> args = new ArrayList<>();
        args.add("--batch");
        for (String[] program : programs) {
            args.addAll(Arrays.asList(program));
        }
        return args.toArray(new String[0]);
    }

    private void compile(String[] args) throws Exception {
        try (Project project = new Project(new DefaultFileSystem(), temporary.getRoot().getPath(), "build")) {
            ShaderProgramBuilder.compileStandalonePrograms(project, args);
        }
    }

    // Shared initialization must preserve standalone output and isolate each program's includes and modules.
    @Test
    public void testBatchMatchesStandaloneWithDifferentContentRoots() throws Exception {
        String[] red = createProgram("red content", "1.0, 0.0, 0.0, 1.0");
        String[] green = createProgram("green content", "0.0, 1.0, 0.0, 1.0");
        compile(red);
        compile(green);
        byte[] expectedRed = Files.readAllBytes(Path.of(red[2]));
        byte[] expectedGreen = Files.readAllBytes(Path.of(green[2]));
        assertFalse(Arrays.equals(expectedRed, expectedGreen));
        Files.delete(Path.of(red[2]));
        Files.delete(Path.of(green[2]));

        compile(batch(red, green));
        assertArrayEquals(expectedRed, Files.readAllBytes(Path.of(red[2])));
        assertArrayEquals(expectedGreen, Files.readAllBytes(Path.of(green[2])));
    }

    // An explicit language must exclude platform defaults, including Metal on the iOS simulator.
    @Test
    public void testBatchWithOneShaderLanguage() throws Exception {
        String[] program = createProgram("integer texture", "1.0, 0.0, 0.0, 1.0");
        Files.writeString(Path.of(program[1]), """
                #version 450
                uniform usampler2D bands;
                layout(location=0) out vec4 color;
                void main() {
                    color = vec4(texelFetch(bands, ivec2(0), 0));
                }
                """);
        for (String platform : new String[] {program[3], Platform.Arm64IosSim.getPair()}) {
            compile(new String[] {"--language", "GLSL_SM330", "--batch", program[0], program[1], program[2], platform, program[4]});
            ShaderDesc desc = ShaderDesc.parseFrom(Files.readAllBytes(Path.of(program[2])));
            assertEquals(2, desc.getShadersCount());
            for (ShaderDesc.Shader shader : desc.getShadersList()) {
                assertEquals(ShaderDesc.Language.LANGUAGE_GLSL_SM330, shader.getLanguage());
            }
        }
    }

    // Web builds request GLES100 through both platform defaults and the standalone language list.
    @Test
    public void testStandaloneExcludesOnlyGles100() throws Exception {
        String[] program = createProgram("exclude gles100", "1.0, 0.0, 0.0, 1.0");
        program[3] = Platform.WasmWeb.getPair();
        Path output = Path.of(program[2]);
        compile(program);
        var expected = new ArrayList<>(ShaderDesc.parseFrom(Files.readAllBytes(output)).getShadersList());
        assertTrue(expected.removeIf(shader -> shader.getLanguage() == ShaderDesc.Language.LANGUAGE_GLES_SM100));

        compile(new String[] {"--exclude-gles-sm100", program[0], program[1], program[2], program[3], program[4]});
        assertEquals(expected, ShaderDesc.parseFrom(Files.readAllBytes(output)).getShadersList());
    }

    // GPU tests use gl_InstanceIndex, so the exclusion must take effect before compiling a batch.
    @Test
    public void testBatchExcludesGles100ForInstanceIndex() throws Exception {
        String[] program = createProgram("instance index", "1.0, 0.0, 0.0, 1.0");
        Files.writeString(Path.of(program[0]), """
                #version 430
                in vec4 position;
                void main() { gl_Position = position + vec4(float(gl_InstanceIndex & 1)); }
                """);
        compile(new String[] {"--exclude-gles-sm100", "--batch",
                              program[0], program[1], program[2], program[3], program[4]});
        ShaderDesc desc = ShaderDesc.parseFrom(Files.readAllBytes(Path.of(program[2])));
        assertTrue(desc.getShadersCount() > 0);
        for (ShaderDesc.Shader shader : desc.getShadersList()) {
            assertFalse(shader.getLanguage() == ShaderDesc.Language.LANGUAGE_GLES_SM100);
        }
    }

    // The original four-argument interface must still compile a single shader stage.
    @Test
    public void testSingleStageStandalone() throws Exception {
        String[] program = createProgram("single stage", "1.0, 0.0, 0.0, 1.0");
        compile(new String[] {program[1], program[2], program[3], program[4]});
        ShaderDesc desc = ShaderDesc.parseFrom(Files.readAllBytes(Path.of(program[2])));
        assertTrue(desc.getShadersCount() > 0);
        for (ShaderDesc.Shader shader : desc.getShadersList()) {
            assertEquals(ShaderDesc.ShaderType.SHADER_TYPE_FRAGMENT, shader.getShaderType());
        }
    }

    // Embedded compute shaders need an ESSL 3.10 variant on Android, even without storage buffers.
    @Test
    public void testAndroidComputeShader() throws Exception {
        Path root = temporary.newFolder("compute").toPath();
        Path source = root.resolve("shader.cp");
        Path output = root.resolve("shader.spc");
        Files.writeString(source, "#version 430\nlayout(local_size_x = 1) in;\nvoid main() {}\n");
        compile(new String[] {source.toString(), output.toString(), Platform.Arm64Android.getPair(), root.toString()});

        ShaderDesc desc = ShaderDesc.parseFrom(Files.readAllBytes(output));
        for (ShaderDesc.Shader shader : desc.getShadersList()) {
            if (shader.getLanguage() == ShaderDesc.Language.LANGUAGE_GLES_SM300) {
                assertEquals(ShaderDesc.ShaderType.SHADER_TYPE_COMPUTE, shader.getShaderType());
                assertTrue(shader.getSource().toStringUtf8().startsWith("#version 310 es"));
                return;
            }
        }
        fail("Missing GLES compute shader");
    }

    // The automatic standalone target list must not request ES 1.00 for a compute shader.
    @Test
    public void testStandaloneComputeSkipsGles100() throws Exception {
        Path root = temporary.newFolder("compute").toPath();
        Path input = root.resolve("shader.cp");
        Path output = root.resolve("shader.spc");
        Files.writeString(input, "layout(local_size_x = 1) in;\nvoid main() {}\n");
        compile(new String[] {input.toString(), output.toString(),
                              Platform.getHostPlatform().getPair(), root.toString()});
        ShaderDesc desc = ShaderDesc.parseFrom(Files.readAllBytes(output));
        assertTrue(desc.getShadersCount() > 0);
        for (ShaderDesc.Shader shader : desc.getShadersList()) {
            assertEquals(ShaderDesc.ShaderType.SHADER_TYPE_COMPUTE, shader.getShaderType());
            assertFalse(shader.getLanguage() == ShaderDesc.Language.LANGUAGE_GLES_SM100);
        }
    }

    private void assertBatchGles100ErrorNamesFragment(String fragment) throws Exception {
        String[] first = createProgram("first", "1.0, 0.0, 0.0, 1.0");
        String[] invalid = createProgram("second", "0.0, 1.0, 0.0, 1.0");
        Files.writeString(Path.of(invalid[1]), fragment);
        try {
            compile(batch(first, invalid));
            fail("Expected the second program to fail ES 1.00 validation");
        } catch (com.dynamo.bob.CompileExceptionError e) {
            assertTrue(e.getMessage(),
                    e.getMessage().contains("Failed to compile fragment shader '" + invalid[1] + "'"));
            assertTrue(e.getMessage(), e.getMessage().contains("GLSL ES 1.00"));
        }
    }

    // ES 1.00 diagnostics must distinguish identically named shaders in different batch inputs.
    @Test
    public void testBatchGles100ErrorNamesFailingInput() throws Exception {
        assertBatchGles100ErrorNamesFragment("""
                #version 450
                uniform Palette { vec4 colors[4]; };
                out vec4 color;
                void main() { color = colors[int(gl_FragCoord.x)]; }
                """);
    }

    // Converting an unversioned fragment paired with a versioned vertex must keep the original filename.
    @Test
    public void testBatchGles100ErrorNamesConvertedInput() throws Exception {
        assertBatchGles100ErrorNamesFragment("""
                uniform vec4 colors[4];
                void main() { gl_FragColor = colors[int(gl_FragCoord.x)]; }
                """);
    }

    // Diagnostic paths must not make successful standalone programs depend on the checkout directory.
    @Test
    public void testStandaloneOutputIgnoresAbsoluteInputPaths() throws Exception {
        String[] first = createProgram("first root", "1.0, 0.0, 0.0, 1.0");
        String[] second = createProgram("second root", "1.0, 0.0, 0.0, 1.0");
        compile(batch(first, second));
        byte[] source = Files.readAllBytes(Path.of(first[2]));
        assertArrayEquals(source, Files.readAllBytes(Path.of(second[2])));
        ShaderDesc program = ShaderDesc.parseFrom(source);
        assertFalse(program.hasVertexProgram());
        assertFalse(program.hasFragmentProgram());
    }

    // A shader compilation error must propagate before any later program is written.
    @Test
    public void testBatchStopsOnCompileFailure() throws Exception {
        String[] first = createProgram("first", "1.0, 0.0, 0.0, 1.0");
        String[] invalid = createProgram("invalid", "1.0, 0.0, 0.0, 1.0");
        String[] later = createProgram("later", "0.0, 1.0, 0.0, 1.0");
        Files.writeString(Path.of(invalid[1]), "#version 450\nthis is not a shader\n");
        try {
            compile(batch(first, invalid, later));
            fail("Expected the invalid shader to fail the batch");
        } catch (com.dynamo.bob.CompileExceptionError expected) {
            assertTrue(Files.exists(Path.of(first[2])));
            assertFalse(Files.exists(Path.of(later[2])));
        }
    }

    // An incomplete batch must fail before compiling even its valid leading program.
    @Test
    public void testRejectsIncompleteBatchBeforeCompiling() throws Exception {
        String[] program = createProgram("incomplete batch", "1.0, 0.0, 0.0, 1.0");
        String[] args = batch(program, new String[] {"missing arguments"});
        try {
            compile(args);
            fail("Expected an incomplete batch to be rejected");
        } catch (IllegalArgumentException expected) {
            assertFalse(Files.exists(Path.of(program[2])));
        }
    }
}
