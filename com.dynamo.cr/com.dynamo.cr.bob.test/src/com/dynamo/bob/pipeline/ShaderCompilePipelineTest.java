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
import com.dynamo.bob.pipeline.shader.ShaderCompilePipelineLegacy;
import com.dynamo.bob.util.Exec;
import com.dynamo.graphics.proto.Graphics.ShaderDesc;
import org.junit.Rule;
import org.junit.Test;
import org.junit.rules.TemporaryFolder;

import java.io.IOException;
import java.io.InputStream;
import java.nio.ByteBuffer;
import java.nio.ByteOrder;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.nio.file.Path;
import java.util.ArrayList;
import java.util.HashSet;
import java.util.Set;

import static com.dynamo.bob.pipeline.ShaderProgramBuilder.resourceTypeToShaderDataType;
import static org.junit.Assert.assertArrayEquals;
import static org.junit.Assert.assertEquals;
import static org.junit.Assert.assertFalse;
import static org.junit.Assert.assertNotNull;
import static org.junit.Assert.assertNull;
import static org.junit.Assert.assertTrue;
import static org.junit.Assert.fail;

public class ShaderCompilePipelineTest {

    @Rule
    public TemporaryFolder temporary = new TemporaryFolder();

    ArrayList<ShaderDesc.Language> allLanguages = new ArrayList<>();

    public ShaderCompilePipelineTest() {
        allLanguages.add(ShaderDesc.Language.LANGUAGE_GLES_SM100);
        allLanguages.add(ShaderDesc.Language.LANGUAGE_GLES_SM300);
        allLanguages.add(ShaderDesc.Language.LANGUAGE_GLSL_SM120);
        allLanguages.add(ShaderDesc.Language.LANGUAGE_GLSL_SM330);
        allLanguages.add(ShaderDesc.Language.LANGUAGE_GLSL_SM430);
        allLanguages.add(ShaderDesc.Language.LANGUAGE_SPIRV);
    }

    private void assertNoMatrixPhi(byte[] spirv) {
        ByteBuffer words = ByteBuffer.wrap(spirv).order(ByteOrder.LITTLE_ENDIAN);
        Set<Integer> matrixTypes = new HashSet<>();
        for (int offset = 20; offset < words.limit();) {
            int instruction = words.getInt(offset);
            int opcode = instruction & 0xffff;
            if (opcode == 24) { // OpTypeMatrix
                matrixTypes.add(words.getInt(offset + 4));
            } else if (opcode == 245) { // OpPhi
                assertFalse("Matrix-valued OpPhi fails on Adreno 530", matrixTypes.contains(words.getInt(offset + 4)));
            }
            offset += (instruction >>> 16) * 4;
        }
    }

    // Guards built-in skinning against matrix-valued OpPhi instructions rejected by Adreno 530.
    @Test
    public void testSkinningWithoutMatrixPhi() throws Exception {
        String skinning;
        try (InputStream stream = getClass().getResourceAsStream("/builtins/materials/skinning.glsl")) {
            assertNotNull(stream);
            skinning = new String(stream.readAllBytes(), StandardCharsets.UTF_8);
        }
        for (boolean instanced : new boolean[] { false, true }) {
            for (boolean editor : new boolean[] { false, true }) {
                ShaderCompilePipeline.ShaderModuleDesc module = new ShaderCompilePipeline.ShaderModuleDesc();
                module.type = ShaderDesc.ShaderType.SHADER_TYPE_VERTEX;
                module.source = "#version 140\n"
                    + "in vec4 position;\nin vec3 normal;\nin vec4 bone_indices;\nin vec4 bone_weights;\n"
                    + (instanced ? "in vec4 animation_data;\n" : "uniform uniforms { vec4 animation_data; };\n")
                    + skinning
                    + "\nvoid main() {\n"
                    + "    vec4 p = get_skinned_position(position);\n"
                    + "    vec3 n = get_skinned_normal(normal);\n"
                    + "    vec4 t = get_skin_matrix() * vec4(normal, 0.0);\n"
                    + "    gl_Position = p + vec4(n + t.xyz, 0.0);\n}\n";
                ShaderCompilePipeline.Options options = new ShaderCompilePipeline.Options();
                if (editor) {
                    options.defines.add("EDITOR");
                }
                ShaderCompilePipeline pipeline = new ShaderCompilePipeline("testSkinningWithoutMatrixPhi");
                try {
                    ShaderCompilePipeline.createShaderPipeline(pipeline, module, options);
                    for (ShaderDesc.Language language : allLanguages) {
                        Shaderc.ShaderCompileResult result = pipeline.crossCompile(module.type, language, null, false);
                        if (language == ShaderDesc.Language.LANGUAGE_SPIRV) {
                            assertNoMatrixPhi(result.data);
                        }
                    }
                } finally {
                    ShaderCompilePipeline.destroyShaderPipeline(pipeline);
                }
            }
        }
    }

    private String compileAndValidateGles100Fragment(ShaderCompilePipeline pipeline) throws Exception {
        byte[] vertex = pipeline.crossCompile(ShaderDesc.ShaderType.SHADER_TYPE_VERTEX, ShaderDesc.Language.LANGUAGE_GLES_SM100).data;
        byte[] fragment = pipeline.crossCompile(ShaderDesc.ShaderType.SHADER_TYPE_FRAGMENT, ShaderDesc.Language.LANGUAGE_GLES_SM100).data;
        assertValidGles100Program(vertex, fragment);
        return new String(fragment, StandardCharsets.UTF_8);
    }

    private void assertValidGles100Program(byte[] vertexSource, byte[] fragmentSource) throws Exception {
        // glslang accepts unrestricted loops and indexing by default. Enable the
        // GLSL ES 1.00 Appendix A checks that WebGL 1 applies to the generated code.
        String glslang = Bob.getHostExeOnce("glslang", null);
        Exec.Result defaults = Exec.execResult(glslang, "-c");
        assertEquals(0, defaults.ret);
        String limits = new String(defaults.stdOutErr, StandardCharsets.UTF_8)
                .replace("nonInductiveForLoops 1", "nonInductiveForLoops 0")
                .replace("generalUniformIndexing 1", "generalUniformIndexing 0");
        assertTrue(limits.contains("nonInductiveForLoops 0"));
        assertTrue(limits.contains("generalUniformIndexing 0"));

        Path config = temporary.newFile("gles100.conf").toPath();
        Path vertex = temporary.newFile("lighting.vert").toPath();
        Path fragment = temporary.newFile("lighting.frag").toPath();
        Files.writeString(config, limits);
        Files.write(vertex, vertexSource);
        Files.write(fragment, fragmentSource);
        Exec.Result result = Exec.execResult(glslang, "-l", config.toString(), vertex.toString(), fragment.toString());
        assertEquals(new String(result.stdOutErr, StandardCharsets.UTF_8), 0, result.ret);
    }

    // Checks that ES 1.00 keeps a valid light loop with an early break and an inlined array lookup (#12866).
    @Test
    public void testGles100LightLoop() throws Exception {
        String vs = """
                #version 140
                in vec4 position;
                void main() { gl_Position = position; }
                """;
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
            ShaderCompilePipeline.createShaderPipeline(pipeline, toShaderDescs(vs, fs), new ShaderCompilePipeline.Options());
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

    // Checks that an ES 1.00 vertex fallback keeps the fragment sampler names used by split-sampler builds.
    @Test
    public void testGles100SplitSamplerWithVertexFallback() throws Exception {
        String vs = """
                #version 140
                in vec4 position;
                uniform LightBuffer { vec4 lights[8]; vec4 info; };
                uniform sampler2D optionalMap;
                void main() {
                    bool useMap = false;
                    if (info.x > 0.5) useMap = false;
                    gl_Position = position;
                    for (int i = 0; i < 8; ++i) {
                        if (i >= int(info.w)) break;
                        if (lights[i].x > info.w) gl_Position *= lights[i];
                    }
                    if (useMap) gl_Position *= texture(optionalMap, position.xy);
                }
                """;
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
            assertNotNull(getShaderResource(pipeline.getReflectionData(ShaderDesc.ShaderType.SHADER_TYPE_FRAGMENT), "optionalMap"));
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
        String vs = """
                #version 140
                in vec4 position;
                void main() { gl_Position = position; }
                """;
        String fs = disabledSamplerFragment(flag, loopBody);

        ShaderCompilePipeline pipeline = new ShaderCompilePipeline("disabledSampler");
        try {
            ShaderCompilePipeline.createShaderPipeline(pipeline, toShaderDescs(vs, fs), new ShaderCompilePipeline.Options());
            String fragment = compileAndValidateGles100Fragment(pipeline);
            assertFalse(fragment.contains("optionalMap"));
            assertNull(getShaderResource(pipeline.getReflectionData(ShaderDesc.ShaderType.SHADER_TYPE_FRAGMENT), "optionalMap"));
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
        assertDisabledSamplerRemoved("bool useMap = false; if (info.x > 0.5) useMap = false;", "if (lights[i].x > info.w) discard;");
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
        String fs = disabledSamplerFragment("bool useMap = false; if (info.x > 0.5) useMap = false;", "if (lights[i].x > info.w) discard;");
        ShaderCompilePipeline pipeline = new ShaderCompilePipeline("vertexSampler");
        try {
            ShaderCompilePipeline.createShaderPipeline(pipeline, toShaderDescs(vs, fs), new ShaderCompilePipeline.Options());
            String fragment = compileAndValidateGles100Fragment(pipeline);
            assertFalse(fragment.contains("optionalMap"));
            Shaderc.ShaderResource texture = getShaderResource(pipeline.getReflectionData(ShaderDesc.ShaderType.SHADER_TYPE_VERTEX), "optionalMap");
            assertEquals(Shaderc.ShaderStage.SHADER_STAGE_VERTEX.getValue(), texture.stageFlags);
        } finally {
            ShaderCompilePipeline.destroyShaderPipeline(pipeline);
        }
    }

    // Checks that ES 1.00 validation sees the two page samplers produced by Bob's texture array conversion.
    @Test
    public void testGles100LoopWithTextureArrayFallback() throws Exception {
        String vs = """
                #version 140
                in vec4 position;
                void main() { gl_Position = position; }
                """;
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
        ShaderProgramBuilder.ShaderCompileResult result = compiler.compile(toShaderDescs(vs, fs), "arrayLoop.spc", options);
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
        assertTrue(fragment.getVariantTextureArray());
        assertTrue(fragment.getSource().toStringUtf8().contains("sampler2D atlas_1;"));
        assertValidGles100Program(vertex.getSource().toByteArray(), fragment.getSource().toByteArray());
    }

    private void assertDisabledOperationRemoved(String operation) throws Exception {
        String vs = """
                #version 140
                in vec4 position;
                void main() { gl_Position = position; }
                """;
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
        ShaderCompilePipeline pipeline = new ShaderCompilePipeline("disabledOperation");
        try {
            ShaderCompilePipeline.createShaderPipeline(pipeline, toShaderDescs(vs, fs), new ShaderCompilePipeline.Options());
            String fragment = compileAndValidateGles100Fragment(pipeline);
            assertTrue(fragment, fragment.contains("texture2D(col,"));
        } finally {
            ShaderCompilePipeline.destroyShaderPipeline(pipeline);
        }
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

    // Checks that Bob rejects a fallback with an invalid ES 1.00 loop increment before it reaches WebGL.
    @Test
    public void testGles100RejectsInvalidLoopFallback() throws Exception {
        try {
            assertDisabledSamplerRemoved("bool useMap = false; if (info.x > 0.5) useMap = false;", "total += lights[i];");
            fail("Expected the ES 1.00 compiler to reject the fallback loop increment");
        } catch (CompileExceptionError e) {
            assertTrue(e.getMessage(), e.getMessage().contains("loop-index"));
        }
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
            ShaderCompilePipeline.createShaderPipeline(pipeline, toShaderDescs(vs, fs), new ShaderCompilePipeline.Options());
            compileAndValidateGles100Fragment(pipeline);
            SPIRVReflector vsReflection = pipeline.getReflectionData(ShaderDesc.ShaderType.SHADER_TYPE_VERTEX);
            SPIRVReflector fsReflection = pipeline.getReflectionData(ShaderDesc.ShaderType.SHADER_TYPE_FRAGMENT);
            int bothStages = Shaderc.ShaderStage.SHADER_STAGE_VERTEX.getValue() | Shaderc.ShaderStage.SHADER_STAGE_FRAGMENT.getValue();
            Shaderc.ShaderResource weights = getShaderResource(vsReflection, "weights");
            assertNotNull(weights);
            assertEquals(bothStages, weights.stageFlags);
            assertNull(getShaderResource(fsReflection, "weights"));
        } finally {
            ShaderCompilePipeline.destroyShaderPipeline(pipeline);
        }
    }

    @Test
    public void testSimple() throws Exception {

        String vsShader =
                """
                #version 140
                in vec4 position;
                uniform uniforms
                {
                    mat4 view;
                    mat4 proj;
                };
                void main() {
                    gl_Position = proj * view * position;
                }
                """;

        ShaderCompilePipeline.ShaderModuleDesc vsDesc = new ShaderCompilePipeline.ShaderModuleDesc();
        vsDesc.type = ShaderDesc.ShaderType.SHADER_TYPE_VERTEX;
        vsDesc.source = vsShader;

        ShaderCompilePipeline pipelineVertex = new ShaderCompilePipeline("testSimpleVertex");
        ShaderCompilePipeline.createShaderPipeline(pipelineVertex, vsDesc, new ShaderCompilePipeline.Options());

        SPIRVReflector reflector                  = pipelineVertex.getReflectionData(ShaderDesc.ShaderType.SHADER_TYPE_VERTEX);
        ArrayList<Shaderc.ShaderResource> inputs  = reflector.getInputs();
        ArrayList<Shaderc.ShaderResource> ubos    = reflector.getUBOs();
        ArrayList<Shaderc.ResourceTypeInfo> types = reflector.getTypes();

        assertEquals("position", inputs.get(0).name);
        assertEquals("uniforms", ubos.get(0).name);
        assertEquals("uniforms", types.get(0).name);

        assertEquals("view", types.get(0).members[0].name);
        assertEquals(ShaderDesc.ShaderDataType.SHADER_TYPE_MAT4, resourceTypeToShaderDataType(types.get(0).members[0].type));

        assertEquals("proj", types.get(0).members[1].name);
        assertEquals(ShaderDesc.ShaderDataType.SHADER_TYPE_MAT4, resourceTypeToShaderDataType(types.get(0).members[1].type));

        for (ShaderDesc.Language l : allLanguages) {
            pipelineVertex.crossCompile(ShaderDesc.ShaderType.SHADER_TYPE_VERTEX, l, null, false);
        }

        ShaderCompilePipeline.destroyShaderPipeline(pipelineVertex);

        String fsShader =
                """
                #version 140
                out vec4 color;
                uniform fs_uniforms
                {
                    vec4 tint;
                    float value;
                    vec4 value_array[4];
                    mat4 value_mat;
                };
                void main() {
                    color = vec4(1.0) + tint + value_array[2];
                }
                """;
        ShaderCompilePipeline.ShaderModuleDesc fsDesc = new ShaderCompilePipeline.ShaderModuleDesc();
        fsDesc.source = fsShader;
        fsDesc.type = ShaderDesc.ShaderType.SHADER_TYPE_FRAGMENT;

        ShaderCompilePipeline pipelineFragment = new ShaderCompilePipeline("testSimpleFragment");
        ShaderCompilePipeline.createShaderPipeline(pipelineFragment, fsDesc, new ShaderCompilePipeline.Options());

        reflector = pipelineFragment.getReflectionData(ShaderDesc.ShaderType.SHADER_TYPE_FRAGMENT);
        ubos      = reflector.getUBOs();
        types     = reflector.getTypes();

        assertEquals("fs_uniforms", ubos.get(0).name);
        assertEquals("fs_uniforms", types.get(0).name);

        assertEquals("tint", types.get(0).members[0].name);
        assertEquals(ShaderDesc.ShaderDataType.SHADER_TYPE_VEC4, resourceTypeToShaderDataType(types.get(0).members[0].type));

        assertEquals("value", types.get(0).members[1].name);
        assertEquals(ShaderDesc.ShaderDataType.SHADER_TYPE_FLOAT, resourceTypeToShaderDataType(types.get(0).members[1].type));

        assertEquals("value_array", types.get(0).members[2].name);
        assertEquals(ShaderDesc.ShaderDataType.SHADER_TYPE_VEC4, resourceTypeToShaderDataType(types.get(0).members[2].type));
        assertEquals(4, types.get(0).members[2].type.arraySize);

        assertEquals("value_mat", types.get(0).members[3].name);
        assertEquals(ShaderDesc.ShaderDataType.SHADER_TYPE_MAT4, resourceTypeToShaderDataType(types.get(0).members[3].type));

        for (ShaderDesc.Language l : allLanguages) {
            pipelineFragment.crossCompile(ShaderDesc.ShaderType.SHADER_TYPE_FRAGMENT, l, null, false);
        }

        ShaderCompilePipeline.destroyShaderPipeline(pipelineFragment);
    }

    private ArrayList<ShaderCompilePipeline.ShaderModuleDesc> toShaderDescs(String vsShader, String fsShader) {
        ShaderCompilePipeline.ShaderModuleDesc vsDesc = new ShaderCompilePipeline.ShaderModuleDesc();
        vsDesc.source = vsShader;
        vsDesc.type = ShaderDesc.ShaderType.SHADER_TYPE_VERTEX;

        ShaderCompilePipeline.ShaderModuleDesc fsDesc = new ShaderCompilePipeline.ShaderModuleDesc();
        fsDesc.source = fsShader;
        fsDesc.type = ShaderDesc.ShaderType.SHADER_TYPE_FRAGMENT;

        ArrayList<ShaderCompilePipeline.ShaderModuleDesc> shaderModuleDescs = new ArrayList<>();
        shaderModuleDescs.add(vsDesc);
        shaderModuleDescs.add(fsDesc);
        return shaderModuleDescs;
    }

    @Test
    public void testRemapResourceBindings() throws Exception {
        String vsShader =
                """
                #version 140
                in highp vec4 position;
                in mediump vec2 texcoord0;
                out mediump vec2 var_texcoord0;
                uniform vs_uniforms { highp mat4 view_proj; };
                uniform shared_uniforms { vec4 tint; };
                uniform sampler2D shared_texture;
                void main()
                {
                    vec4 shared_color = texture(shared_texture, vec2(0.0));
                    gl_Position = view_proj * vec4(position.xyz + tint.x + shared_color.x, 1.0);
                    var_texcoord0 = texcoord0;
                }
                """;

        String fsShader =
                """
                #version 140
                in mediump vec2 var_texcoord0;
                out vec4 out_fragColor;
                uniform shared_uniforms { vec4 tint; };
                uniform sampler2D shared_texture;
                void main()
                {
                    out_fragColor = tint + texture(shared_texture, var_texcoord0.st);
                }
                """;

        ArrayList<ShaderCompilePipeline.ShaderModuleDesc> shaderModuleDescs = toShaderDescs(vsShader, fsShader);

        ShaderCompilePipeline pipeline = new ShaderCompilePipeline("testRemapping");
        ShaderCompilePipeline.createShaderPipeline(pipeline, shaderModuleDescs, new ShaderCompilePipeline.Options());

        SPIRVReflector reflectorVs = pipeline.getReflectionData(ShaderDesc.ShaderType.SHADER_TYPE_VERTEX);
        SPIRVReflector reflectorFs = pipeline.getReflectionData(ShaderDesc.ShaderType.SHADER_TYPE_FRAGMENT);

        // "shared_uniforms" have the same name and type, and can thus be merged. This means that
        // the resource will NOT be available from the reflection data in the fragment shader.
        Shaderc.ShaderResource sharedUBOvs = getShaderResource(reflectorVs, "shared_uniforms");
        assertNotNull(sharedUBOvs);
        Shaderc.ShaderResource sharedUBOfs = getShaderResource(reflectorFs, "shared_uniforms");
        assertNull(sharedUBOfs);

        // Shared resources have "visibility" in both modules, meaning that the shader stage flags
        // have both fragment and vertex stage flags.
        int combinedShaderStages = Shaderc.ShaderStage.SHADER_STAGE_VERTEX.getValue() + Shaderc.ShaderStage.SHADER_STAGE_FRAGMENT.getValue();
        assertEquals(combinedShaderStages,sharedUBOvs.stageFlags);

        Shaderc.ShaderResource sharedTextureVs = getShaderResource(reflectorVs, "shared_texture");
        assertNotNull(sharedTextureVs);
        Shaderc.ShaderResource sharedTextureFs = getShaderResource(reflectorFs, "shared_texture");
        assertNull(sharedTextureFs);

        assertEquals(combinedShaderStages, sharedTextureVs.stageFlags);

        ShaderCompilePipeline.destroyShaderPipeline(pipeline);
    }

    @Test
    public void testRejectsCrossStageStorageBufferAccessMismatch() throws Exception {
        String vsShader =
                """
                #version 430
                readonly buffer Shared
                {
                    vec4 value;
                };
                void main()
                {
                    gl_Position = value;
                }
                """;

        String fsShader =
                """
                #version 430
                buffer Shared
                {
                    vec4 value;
                };
                out vec4 color;
                void main()
                {
                    value = vec4(1.0);
                    color = value;
                }
                """;

        ShaderCompilePipeline pipeline = new ShaderCompilePipeline("testStorageBufferAccessMismatch");
        try {
            ShaderCompilePipeline.createShaderPipeline(pipeline, toShaderDescs(vsShader, fsShader), new ShaderCompilePipeline.Options());
            fail("Expected cross-stage storage-buffer access validation to fail");
        } catch (CompileExceptionError e) {
            assertTrue(e.getMessage().contains("Storage buffer access mismatch for 'Shared'"));
        } finally {
            ShaderCompilePipeline.destroyShaderPipeline(pipeline);
        }
    }

    @Test
    public void testStorageBufferBindingsAcrossSetsAndStages() throws Exception {
        String vsShader = """
                #version 430
                layout(set=0, binding=0, std430) readonly buffer VertexData { vec4 vertexValue; };
                layout(set=2, binding=7, std430) readonly buffer Shared { vec4 sharedValue; };
                void main() { gl_Position = vertexValue + sharedValue; }
                """;
        String fsShader = """
                #version 430
                layout(set=1, binding=0, std430) readonly buffer FragmentData { vec4 fragmentValue; };
                layout(set=2, binding=7, std430) readonly buffer Shared { vec4 sharedValue; };
                out vec4 color;
                void main() { color = fragmentValue + sharedValue; }
                """;
        ShaderCompilePipeline pipeline = new ShaderCompilePipeline("testStorageBufferBindings");
        try {
            ShaderCompilePipeline.createShaderPipeline(pipeline, toShaderDescs(vsShader, fsShader), new ShaderCompilePipeline.Options());
            Shaderc.ShaderResource vertex = getShaderResource(pipeline.getReflectionData(ShaderDesc.ShaderType.SHADER_TYPE_VERTEX), "VertexData");
            Shaderc.ShaderResource fragment = getShaderResource(pipeline.getReflectionData(ShaderDesc.ShaderType.SHADER_TYPE_FRAGMENT), "FragmentData");
            assertEquals(0, vertex.set);
            assertEquals(1, fragment.set);
            assertEquals(0, vertex.binding);
            assertEquals(0, fragment.binding);
            for (ShaderDesc.Language language : new ShaderDesc.Language[] {
                    ShaderDesc.Language.LANGUAGE_GLSL_SM430, ShaderDesc.Language.LANGUAGE_GLES_SM300 }) {
                String vs = new String(pipeline.crossCompile(ShaderDesc.ShaderType.SHADER_TYPE_VERTEX, language, null, false).data);
                String fs = new String(pipeline.crossCompile(ShaderDesc.ShaderType.SHADER_TYPE_FRAGMENT, language, null, false).data);
                assertTrue(vs, vs.matches("(?s).*layout\\(binding = 0, std430\\) readonly buffer VertexData.*"));
                assertTrue(fs, fs.matches("(?s).*layout\\(binding = 1, std430\\) readonly buffer FragmentData.*"));
                assertTrue(vs, vs.matches("(?s).*layout\\(binding = 2, std430\\) readonly buffer Shared.*"));
                assertTrue(fs, fs.matches("(?s).*layout\\(binding = 2, std430\\) readonly buffer Shared.*"));
                if (language == ShaderDesc.Language.LANGUAGE_GLES_SM300) {
                    assertTrue(vs, vs.startsWith("#version 310 es"));
                    assertTrue(fs, fs.startsWith("#version 310 es"));
                }
            }
            // GL remapping must not change the descriptor decorations used by Vulkan/Metal.
            assertEquals(0, fragment.binding);
            assertEquals(1, fragment.set);
        } finally {
            ShaderCompilePipeline.destroyShaderPipeline(pipeline);
        }
    }

    @Test
    public void testAreTypesEqual() throws IOException, CompileExceptionError {
        String vsShader =
                """
                #version 430
                in highp vec4 position;
                struct nested
                {
                    float nested;
                };
                uniform equal
                {
                    float value;
                    nested value_nested;
                };
                uniform not_equal
                {
                    vec4 tint;
                    vec4 tint_not_in_fs;
                };
                struct not_equal_nested
                {
                    float nested;
                    float not_in_fs;
                };
                uniform not_equal_two
                {
                    not_equal_nested value_nested_two;
                };
                void main()
                {
                    gl_Position = vec4(position.xyz + tint.xyz + tint_not_in_fs.xyz, 1.0 + value + value_nested_two.nested);
                }
                """;

        String fsShader =
                """
                #version 430
                out vec4 out_fragColor;

                struct nested
                {
                    float nested;
                };
                uniform equal
                {
                    float value;
                    nested value_nested;
                };
                uniform not_equal
                {
                    vec4 tint;
                };
                struct not_equal_nested
                {
                    float nested;
                };
                uniform not_equal_two
                {
                    not_equal_nested value_nested_two;
                };
                void main()
                {
                    out_fragColor = tint;
                    out_fragColor.a = value + value_nested_two.nested;
                }
                """;

        ArrayList<ShaderCompilePipeline.ShaderModuleDesc> shaderModuleDescs = toShaderDescs(vsShader, fsShader);

        ShaderCompilePipeline pipeline = new ShaderCompilePipeline("testCompareTypes");
        try {
            ShaderCompilePipeline.createShaderPipeline(pipeline, shaderModuleDescs, new ShaderCompilePipeline.Options());

            SPIRVReflector reflectorVs = pipeline.getReflectionData(ShaderDesc.ShaderType.SHADER_TYPE_VERTEX);
            SPIRVReflector reflectorFs = pipeline.getReflectionData(ShaderDesc.ShaderType.SHADER_TYPE_FRAGMENT);

            assertTrue(SPIRVReflector.AreResourceTypesEqual(reflectorVs, reflectorFs, "equal"));
            assertFalse(SPIRVReflector.AreResourceTypesEqual(reflectorVs, reflectorFs, "not_equal"));
            assertFalse(SPIRVReflector.AreResourceTypesEqual(reflectorVs, reflectorFs, "not_equal_two"));

            // The "equal" ubos should be merged, which means that it will only be part of the VS reflection and not the FS
            Shaderc.ShaderResource equalUboA = getShaderResource(reflectorVs, "equal");
            Shaderc.ShaderResource equalUboB = getShaderResource(reflectorFs, "equal");
            assert equalUboA != null;
            assert equalUboB == null;

            int combinedShaderStages = Shaderc.ShaderStage.SHADER_STAGE_VERTEX.getValue() + Shaderc.ShaderStage.SHADER_STAGE_FRAGMENT.getValue();
            assertEquals(combinedShaderStages, equalUboA.stageFlags);
        } finally {
            ShaderCompilePipeline.destroyShaderPipeline(pipeline);
        }
    }

    private Shaderc.ShaderResource getShaderResource(SPIRVReflector reflector, String name) {
        for (Shaderc.ShaderResource input : reflector.getInputs()) {
            if (input.name.equals(name))
                return input;
        }
        for (Shaderc.ShaderResource output : reflector.getOutputs()) {
            if (output.name.equals(name))
                return output;
        }
        for (Shaderc.ShaderResource ubo : reflector.getUBOs()) {
            if (ubo.name.equals(name))
                return ubo;
        }
        for (Shaderc.ShaderResource tex : reflector.getTextures()) {
            if (tex.name.equals(name))
                return tex;
        }
        for (Shaderc.ShaderResource ssbo : reflector.getSsbos()) {
            if (ssbo.name.equals(name))
                return ssbo;
        }
        return null;
    }

    private void assertRemapInputOutputs(ShaderCompilePipeline.Options options) throws Exception {
        String vsShader =
                 """
                #version 140
                in vec3 position;
                in vec2 texcoord0;
                in vec4 color;
                out vec2 var_texcoord0;
                out vec4 var_color;
                out vec3 var_position;
                void main()
                {
                    var_position = position;
                    var_texcoord0 = texcoord0;
                    var_color = vec4(color.rgb * color.a, color.a);
                    gl_Position = vec4(position.xyz, 1.0);
                }
                """;

        String fsShader =
                """
                #version 140
                in vec2 var_texcoord0;
                in vec3 var_position;
                in vec4 var_color;
                out vec4 colorOut;
                void main()
                {
                    colorOut = vec4(var_texcoord0.st, 0, 0) + vec4(var_position, 0) + var_color;
                }
                """;

        ArrayList<ShaderCompilePipeline.ShaderModuleDesc> shaderModuleDescs = toShaderDescs(vsShader, fsShader);

        ShaderCompilePipeline pipeline = new ShaderCompilePipeline("testRemapping");
        ShaderCompilePipeline.createShaderPipeline(pipeline, shaderModuleDescs, options);

        SPIRVReflector reflectorVs = pipeline.getReflectionData(ShaderDesc.ShaderType.SHADER_TYPE_VERTEX);
        SPIRVReflector reflectorFs = pipeline.getReflectionData(ShaderDesc.ShaderType.SHADER_TYPE_FRAGMENT);

        for (Shaderc.ShaderResource output : reflectorVs.getOutputs()) {
            Shaderc.ShaderResource other = null;

            for (Shaderc.ShaderResource input : reflectorFs.getInputs()) {
                if (output.name.equals(input.name)) {
                    other = input;
                    break;
                }
            }

            assertNotNull(other);
            assertEquals(output.location, other.location);
        }

        ShaderCompilePipeline.destroyShaderPipeline(pipeline);
    }

    @Test
    public void testRemapInputOutputs() throws Exception {
        assertRemapInputOutputs(new ShaderCompilePipeline.Options());
    }

    @Test
    public void testRemapInputOutputsForHLSL() throws Exception {
        ShaderCompilePipeline.Options options = new ShaderCompilePipeline.Options();
        options.remapVertexFragmentIOForHLSL = true;
        assertRemapInputOutputs(options);
    }

    @Test
    public void testLegacyRemapsStageLocationsAfterUnusedVaryingRemoval() throws Exception {
        // The unused first fragment varying is optimized away after glslang
        // assigns locations, leaving the two live fragment inputs at locations
        // 1 and 2 while the corresponding vertex outputs occupy locations 0 and 1.
        String vsShader =
                """
                precision mediump float;
                precision highp int;
                uniform mediump mat4 view_proj;
                attribute mediump vec4 position;
                attribute mediump vec2 texcoord0;
                attribute lowp vec4 color;
                varying mediump vec2 var_texcoord0;
                varying lowp vec4 var_color;
                void main()
                {
                    var_texcoord0 = texcoord0;
                    var_color = color;
                    gl_Position = view_proj * vec4(position.xyz, 1.0);
                }
                """;

        String fsShader =
                """
                precision mediump float;
                #ifdef GL_FRAGMENT_PRECISION_HIGH
                    precision highp int;
                #else
                    precision mediump int;
                #endif
                varying mediump vec4 unused_varying;
                varying mediump vec2 var_texcoord0;
                varying lowp vec4 var_color;
                uniform lowp sampler2D texture_sampler;
                void main()
                {
                    gl_FragColor = texture2D(texture_sampler, var_texcoord0.xy) * var_color;
                }
                """;

        ArrayList<ShaderCompilePipeline.ShaderModuleDesc> shaderModuleDescs = toShaderDescs(vsShader, fsShader);
        shaderModuleDescs.get(0).resourcePath = "/test/location_remap.vp";
        shaderModuleDescs.get(1).resourcePath = "/test/location_remap.fp";

        ShaderCompilePipeline pipeline = ShaderProgramBuilder.newShaderPipeline(
                "/test/location_remap",
                shaderModuleDescs,
                new ShaderCompilePipeline.Options());
        try {
            assertTrue(pipeline instanceof ShaderCompilePipelineLegacy);

            SPIRVReflector reflectorVs = pipeline.getReflectionData(ShaderDesc.ShaderType.SHADER_TYPE_VERTEX);
            SPIRVReflector reflectorFs = pipeline.getReflectionData(ShaderDesc.ShaderType.SHADER_TYPE_FRAGMENT);
            assertEquals(0, Byte.toUnsignedInt(getShaderResource(reflectorVs, "var_texcoord0").location));
            assertEquals(0, Byte.toUnsignedInt(getShaderResource(reflectorFs, "var_texcoord0").location));
            assertEquals(1, Byte.toUnsignedInt(getShaderResource(reflectorVs, "var_color").location));
            assertEquals(1, Byte.toUnsignedInt(getShaderResource(reflectorFs, "var_color").location));

            // Verify that crossCompile returns the remapped module, not the original
            // per-stage bytes emitted by glslang.
            Shaderc.ShaderCompileResult fragmentSpirv = pipeline.crossCompile(
                    ShaderDesc.ShaderType.SHADER_TYPE_FRAGMENT,
                    ShaderDesc.Language.LANGUAGE_SPIRV, null, false);
            long fragmentContext = ShadercJni.NewShaderContext(
                    Shaderc.ShaderStage.SHADER_STAGE_FRAGMENT.getValue(),
                    fragmentSpirv.data);
            try {
                SPIRVReflector serializedReflector = new SPIRVReflector(fragmentContext, ShaderDesc.ShaderType.SHADER_TYPE_FRAGMENT);
                assertEquals(0, Byte.toUnsignedInt(getShaderResource(serializedReflector, "var_texcoord0").location));
                assertEquals(1, Byte.toUnsignedInt(getShaderResource(serializedReflector, "var_color").location));
            } finally {
                ShadercJni.DeleteShaderContext(fragmentContext);
            }
        } finally {
            ShaderCompilePipeline.destroyShaderPipeline(pipeline);
        }
    }

    @Test
    public void testLegacyRejectsCrossStageVaryingTypeMismatch() throws Exception {
        String vsShader =
                """
                attribute vec4 position;
                varying vec2 var_texcoord0;
                void main()
                {
                    var_texcoord0 = position.xy;
                    gl_Position = position;
                }
                """;
        String fsShader =
                """
                varying vec3 var_texcoord0;
                void main()
                {
                    gl_FragColor = vec4(var_texcoord0, 1.0);
                }
                """;

        ShaderCompilePipelineLegacy pipeline = new ShaderCompilePipelineLegacy("testLegacyStageValidation");
        try {
            try {
                ShaderCompilePipeline.createShaderPipeline(pipeline, toShaderDescs(vsShader, fsShader), new ShaderCompilePipeline.Options());
                fail("Expected cross-stage varying validation to fail");
            } catch (CompileExceptionError e) {
                assertTrue(e.getMessage().contains("Shader stage type mismatch for 'var_texcoord0'"));
            }
        } finally {
            ShaderCompilePipeline.destroyShaderPipeline(pipeline);
        }
    }

    @Test
    public void testFailingCrossCompilation() throws IOException, CompileExceptionError {
        String fsShader =
                """
                #version 140
                uniform sampler2D sampler_2d;
                out vec4 color;
                void main()
                {
                    ivec2 sampler_size = textureSize(sampler_2d, 0);
                    color = vec4( float(sampler_size.x), float(sampler_size.y), 0, 1);
                }
                """;

        ShaderCompilePipeline.ShaderModuleDesc fsDesc = new ShaderCompilePipeline.ShaderModuleDesc();
        fsDesc.source = fsShader;
        fsDesc.type = ShaderDesc.ShaderType.SHADER_TYPE_FRAGMENT;

        ShaderCompilePipeline pipelineFragment = new ShaderCompilePipeline("testFragment");
        ShaderCompilePipeline.createShaderPipeline(pipelineFragment, fsDesc, new ShaderCompilePipeline.Options());

        boolean didException = false;
        try {
            pipelineFragment.crossCompile(fsDesc.type, ShaderDesc.Language.LANGUAGE_GLES_SM100, null, false);
        } catch (CompileExceptionError e) {
            didException = true;
        }
        assertTrue(didException);
        ShaderCompilePipeline.destroyShaderPipeline(pipelineFragment);
    }

    // Reject native compiler errors even when JNI returns a non-null, empty shader byte array.
    @Test
    public void testLegacyCrossCompilationPropagatesCompilerError() throws Exception {
        Shaderc.ShaderCompileResult failureResult = new Shaderc.ShaderCompileResult();
        failureResult.data = new byte[0];
        failureResult.lastError = "Native shader compiler diagnostic";

        ShaderCompilePipelineLegacy pipeline = new ShaderCompilePipelineLegacy("testLegacyCompilerError") {
            @Override
            protected void prepare() {}

            @Override
            protected Shaderc.ShaderCompileResult generateCrossCompiledShader(CrossCompileOptions compileOptions) {
                return failureResult;
            }
        };
        ShaderCompilePipeline.ShaderModuleDesc fsDesc = new ShaderCompilePipeline.ShaderModuleDesc();
        fsDesc.type = ShaderDesc.ShaderType.SHADER_TYPE_FRAGMENT;

        try {
            ShaderCompilePipeline.createShaderPipeline(pipeline, fsDesc, new ShaderCompilePipeline.Options());
            for (ShaderDesc.Language language : new ShaderDesc.Language[] {
                    ShaderDesc.Language.LANGUAGE_HLSL_60,
                    ShaderDesc.Language.LANGUAGE_MSL_22}) {
                try {
                    pipeline.crossCompile(fsDesc.type, language, null, false);
                    fail("Expected native compiler error for " + language);
                } catch (CompileExceptionError e) {
                    assertTrue(e.getMessage().contains(failureResult.lastError));
                }
            }
        } finally {
            ShaderCompilePipeline.destroyShaderPipeline(pipeline);
        }
    }

    @Test
    public void testExtraDefines() throws Exception {
        String fsShader =
               """
               #version 140
               out vec4 color;
               void main() {
               #ifdef TEST_DEFINE
                    color = vec4(1.0);
               #else
                    color = vec4(0.25);
               #endif
               }
               """;

        ShaderCompilePipeline.ShaderModuleDesc fsDesc = new ShaderCompilePipeline.ShaderModuleDesc();
        fsDesc.source = fsShader;
        fsDesc.type = ShaderDesc.ShaderType.SHADER_TYPE_FRAGMENT;

        ShaderCompilePipeline.Options options = new ShaderCompilePipeline.Options();
        options.defines.add("TEST_DEFINE");

        ShaderCompilePipeline pipelineFragment = new ShaderCompilePipeline("testFragment");
        ShaderCompilePipeline.createShaderPipeline(pipelineFragment, fsDesc, options);

        Shaderc.ShaderCompileResult compileResult = pipelineFragment.crossCompile(ShaderDesc.ShaderType.SHADER_TYPE_FRAGMENT, ShaderDesc.Language.LANGUAGE_GLSL_SM330, null, false);
        String compiledStr = new String(compileResult.data);

        assertTrue(compiledStr.contains("color = vec4(1.0);"));
        ShaderCompilePipeline.destroyShaderPipeline(pipelineFragment);

        String fsShaderLegacy =
                """
                void main() {
                #ifdef TEST_DEFINE
                     gl_FragColor = vec4(1.0);
                #else
                     gl_FragColor = vec4(0.25);
                #endif
                }
                """;

        ShaderCompilePipeline.ShaderModuleDesc fsDescLegacy = new ShaderCompilePipeline.ShaderModuleDesc();
        fsDescLegacy.source = fsShaderLegacy;
        fsDescLegacy.type = ShaderDesc.ShaderType.SHADER_TYPE_FRAGMENT;
        ShaderCompilePipelineLegacy pipelineFragmentLegacy = new ShaderCompilePipelineLegacy("testFragment");
        ShaderCompilePipeline.createShaderPipeline(pipelineFragmentLegacy, fsDescLegacy, new ShaderCompilePipeline.Options());

        compileResult = pipelineFragmentLegacy.crossCompile(ShaderDesc.ShaderType.SHADER_TYPE_FRAGMENT, ShaderDesc.Language.LANGUAGE_GLSL_SM330, null, false);
        compiledStr = new String(compileResult.data);

        assertTrue(compiledStr.contains("_DMENGINE_GENERATED_gl_FragColor_0 = vec4(1.0);"));
        ShaderCompilePipeline.destroyShaderPipeline(pipelineFragmentLegacy);
    }

    @Test
    public void testWGSLFlippedEntryPointNameCollision() throws Exception {
        String vsShader =
                """
                #version 140
                in vec4 main_flipped;
                void main() {
                    gl_Position = main_flipped;
                }
                """;

        ShaderCompilePipeline.ShaderModuleDesc vsDesc = new ShaderCompilePipeline.ShaderModuleDesc();
        vsDesc.type = ShaderDesc.ShaderType.SHADER_TYPE_VERTEX;
        vsDesc.source = vsShader;

        ShaderCompilePipeline pipelineVertex = new ShaderCompilePipeline("testWGSLFlippedEntryPointNameCollision");
        ShaderCompilePipeline.createShaderPipeline(pipelineVertex, vsDesc, new ShaderCompilePipeline.Options());
        Shaderc.ShaderCompileResult compileResult = pipelineVertex.crossCompile(
                ShaderDesc.ShaderType.SHADER_TYPE_VERTEX,
                ShaderDesc.Language.LANGUAGE_WGSL, null, false);
        String compiledStr = new String(compileResult.data);

        assertTrue(compiledStr.contains("// defold-webgpu-flipped-entry-point: _defold_webgpu_main_flipped"));
        assertTrue(compiledStr.contains("fn _defold_webgpu_main_flipped("));
        assertFalse(compiledStr.contains("fn main_flipped("));
        ShaderCompilePipeline.destroyShaderPipeline(pipelineVertex);
    }

    @Test
    public void testUnusedResources() throws Exception {
        String fsShader =
                """
                #version 140
                in vec4 in_used;
                in vec4 in_unused_1;
                in vec4 in_unused_2;
                in vec4 in_unused_3;
                out vec4 color;
                out vec4 color2;
                uniform fs_uniforms
                {
                    vec4 tint;
                };
                uniform fs_unused
                {
                    vec4 tint_unused;
                };
                void main() {
                    color = vec4(1.0) + tint + in_used;
                }
                """;

        ShaderCompilePipeline.ShaderModuleDesc fsDesc = new ShaderCompilePipeline.ShaderModuleDesc();
        fsDesc.source = fsShader;
        fsDesc.type = ShaderDesc.ShaderType.SHADER_TYPE_FRAGMENT;

        ShaderCompilePipeline pipelineFragment = new ShaderCompilePipeline("testFragment");
        ShaderCompilePipeline.createShaderPipeline(pipelineFragment, fsDesc, new ShaderCompilePipeline.Options());

        SPIRVReflector reflector                    = pipelineFragment.getReflectionData(ShaderDesc.ShaderType.SHADER_TYPE_FRAGMENT);
        ArrayList<Shaderc.ShaderResource> inputs    = reflector.getInputs();
        ArrayList<Shaderc.ShaderResource> outputs   = reflector.getOutputs();
        ArrayList<Shaderc.ShaderResource> ubos      = reflector.getUBOs();

        assertEquals(1, inputs.size());
        // Outputs are not optimized away, even if they are not written to by the shader
        assertEquals(2, outputs.size());
        assertEquals(1, ubos.size());
        assertEquals("fs_uniforms", ubos.get(0).name);

        ShaderCompilePipeline.destroyShaderPipeline(pipelineFragment);

        // Do the same test, but with the legacy pipeline
        String fsShaderLegacy =
                """
                varying vec4 in_used;
                varying vec4 in_unused_1;
                varying vec4 in_unused_2;
                varying vec4 in_unused_3;
                uniform vec4 tint;
                uniform vec4 uniform_unused;
                void main() {
                    gl_FragColor = vec4(1.0) + tint + in_used;
                }
                """;

        ShaderCompilePipeline.ShaderModuleDesc fsDescLegacy = new ShaderCompilePipeline.ShaderModuleDesc();
        fsDescLegacy.source = fsShaderLegacy;
        fsDescLegacy.type = ShaderDesc.ShaderType.SHADER_TYPE_FRAGMENT;

        ShaderCompilePipelineLegacy pipelineFragmentLegacy = new ShaderCompilePipelineLegacy("testFragment");
        ShaderCompilePipeline.createShaderPipeline(pipelineFragmentLegacy, fsDescLegacy, new ShaderCompilePipeline.Options());

        reflector = pipelineFragmentLegacy.getReflectionData(ShaderDesc.ShaderType.SHADER_TYPE_FRAGMENT);
        inputs    = reflector.getInputs();
        outputs   = reflector.getOutputs();
        ubos      = reflector.getUBOs();

        ArrayList<Shaderc.ResourceTypeInfo> types = reflector.getTypes();

        assertEquals(1, inputs.size());
        assertEquals(1, outputs.size());
        assertEquals(1, ubos.size());
        assertEquals("_DMENGINE_GENERATED_UB_FS_0", ubos.get(0).name);
        assertEquals("tint", types.get(0).members[0].name);

        ShaderCompilePipeline.destroyShaderPipeline(pipelineFragmentLegacy);
    }

    @Test
    public void testLegacyPipelineGlesSm100HighpPrecisionWorkaround() throws Exception {
        String fsShaderLegacy =
                """
                varying vec4 frag_color;
                void main() {
                    gl_FragColor = frag_color;
                }
                """;

        ShaderCompilePipeline.ShaderModuleDesc fsDescLegacy = new ShaderCompilePipeline.ShaderModuleDesc();
        fsDescLegacy.source = fsShaderLegacy;
        fsDescLegacy.type = ShaderDesc.ShaderType.SHADER_TYPE_FRAGMENT;

        ShaderCompilePipeline.Options options = new ShaderCompilePipeline.Options();
        options.glslEsDefaultFloatPrecision = Shaderc.ShaderPrecision.SHADER_PRECISION_HIGHP;
        options.glslEsDefaultIntPrecision = Shaderc.ShaderPrecision.SHADER_PRECISION_HIGHP;

        ShaderCompilePipelineLegacy pipelineFragmentLegacy = new ShaderCompilePipelineLegacy("testLegacyPrecisionWorkaround");
        ShaderCompilePipeline.createShaderPipeline(pipelineFragmentLegacy, fsDescLegacy, options);

        Shaderc.ShaderCompileResult compileResult = pipelineFragmentLegacy.crossCompile(
                ShaderDesc.ShaderType.SHADER_TYPE_FRAGMENT,
                ShaderDesc.Language.LANGUAGE_GLES_SM100, null, false);
        String src = new String(compileResult.data);

        String expectedFloatHighpPrecision =
                "#ifdef GL_FRAGMENT_PRECISION_HIGH\n" +
                "    precision highp float;\n" +
                "#else\n" +
                "    precision mediump float;\n" +
                "#endif";
        String expectedIntHighpPrecision =
                "#ifdef GL_FRAGMENT_PRECISION_HIGH\n" +
                "    precision highp int;\n" +
                "#else\n" +
                "    precision mediump int;\n" +
                "#endif";

        assertTrue(src.contains(expectedFloatHighpPrecision));
        assertTrue(src.contains(expectedIntHighpPrecision));

        ShaderCompilePipeline.destroyShaderPipeline(pipelineFragmentLegacy);
    }
}
