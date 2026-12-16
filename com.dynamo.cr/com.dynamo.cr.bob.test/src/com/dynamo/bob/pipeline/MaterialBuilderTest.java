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

import com.dynamo.bob.ClassLoaderResourceScanner;
import com.dynamo.bob.CompileExceptionError;
import com.dynamo.bob.Progress;
import com.dynamo.bob.fs.DefaultFileSystem;
import com.dynamo.bob.fs.FileSystemMountPoint;
import com.dynamo.bob.fs.ResourceUtil;
import com.dynamo.bob.util.MurmurHash;
import com.dynamo.graphics.proto.Graphics;
import com.dynamo.render.proto.Material.MaterialDesc;
import org.junit.Before;
import org.junit.Test;

import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.nio.file.Path;
import java.util.ArrayList;
import java.util.EnumSet;
import java.util.List;
import java.util.Set;

import static org.junit.Assert.assertEquals;
import static org.junit.Assert.assertFalse;
import static org.junit.Assert.assertNotNull;
import static org.junit.Assert.assertNull;
import static org.junit.Assert.assertTrue;

public class MaterialBuilderTest extends AbstractProtoBuilderTest {

    @Before
    public void setup() {
        addTestFiles();
    }

    private void configureGles100Project() throws Exception {
        var project = getProject();
        project.setOption("platform", "wasm-web");
        project.setOption("exclude-gles-sm100", "false");
        project.mount(new ClassLoaderResourceScanner());
    }

    private List<String> getGles100Materials() throws Exception {
        var project = getProject();
        Path root = Path.of("../../engine/gamesys/src/gamesys/test").toRealPath();
        var fixtures = new DefaultFileSystem();
        fixtures.setRootDirectory(root.toString());
        getFileSystem().addMountPoint(new FileSystemMountPoint(getFileSystem(), fixtures));

        List<String> paths = new ArrayList<>();
        project.findResourcePaths("builtins", paths);
        for (String folder : Files.readAllLines(root.resolve("test_data_folders.txt"))) {
            if (!folder.isBlank() && !folder.startsWith("#")) {
                project.findResourcePaths(folder, paths);
            }
        }

        // The light buffer and vector fonts require newer backends. Keep the
        // remaining materials in those same folders under GLES 2.0 coverage.
        Set<String> unsupportedFragments = Set.of(
                "/builtins/fonts/font-vector.fp",
                "/builtins/materials/gltf.fp", "/builtins/materials/model_lit.fp",
                "/material/light_buffer.fp", "/material/light_buffer_small.fp");
        List<String> materials = new ArrayList<>();
        for (String path : paths) {
            if (!path.endsWith(".material")) {
                continue;
            }
            var material = MaterialDesc.newBuilder();
            ProtoUtil.merge(project.getResource(path), material);
            if (!unsupportedFragments.contains(material.getFragmentProgram())) {
                materials.add(path);
            }
        }
        return materials;
    }

    // Checks that every supported built-in and gamesys test material emits both GLES 2.0 shader stages.
    @Test
    public void testGles100Materials() throws Exception {
        configureGles100Project();
        List<String> materials = getGles100Materials();
        assertTrue(materials.contains("builtins/fonts/font-df.material"));
        assertTrue(materials.contains("material/material_constant_array_v140.material"));
        assertGles100Stages(materials);
    }

    // Compile the actual glTF shader pair that reproduced #12866 without assuming runtime lighting support.
    @Test
    public void testGles100GltfCompilation() throws Exception {
        configureGles100Project();
        assertGles100Stages(List.of("builtins/materials/gltf.material"));
    }

    // Keep compile-time coverage of both model_lit stages separate from the WebGL 1 runtime support list.
    @Test
    public void testGles100ModelLitCompilation() throws Exception {
        configureGles100Project();
        assertGles100Stages(List.of("builtins/materials/model_lit.material"));
    }

    private void assertGles100Stages(List<String> materials) throws Exception {
        var project = getProject();
        project.setInputs(materials);
        for (var result : project.build(Progress.discarding(), "build")) {
            assertTrue(result.toString(), result.isOk());
        }
        for (String path : materials) {
            var material = MaterialDesc.parseFrom(project.getResource(path).changeExt(".materialc").getContent());
            var program = Graphics.ShaderDesc.parseFrom(project.getResource(material.getProgram()).output().getContent());
            var stages = EnumSet.noneOf(Graphics.ShaderDesc.ShaderType.class);
            for (var shader : program.getShadersList()) {
                if (shader.getLanguage() == Graphics.ShaderDesc.Language.LANGUAGE_GLES_SM100) {
                    assertFalse(path, shader.getSource().isEmpty());
                    stages.add(shader.getShaderType());
                }
            }
            assertEquals(path, EnumSet.of(Graphics.ShaderDesc.ShaderType.SHADER_TYPE_VERTEX,
                    Graphics.ShaderDesc.ShaderType.SHADER_TYPE_FRAGMENT), stages);
        }
    }

    // Integer texture shaders must fail with an actionable compatibility error until the user opts out of GLES2.
    @Test
    public void testVectorShaderRequiresExplicitGles100Exclusion() throws Exception {
        getProject().setOption("platform", "wasm-web");
        addFile("/custom.vp", """
                #version 330
                in vec4 position;
                void main()
                {
                    gl_Position = position;
                }
                """);
        addFile("/custom.fp", """
                #version 330
                uniform usampler2D band_texture;
                out vec4 color;
                void main()
                {
                    color = vec4(texelFetch(band_texture, ivec2(0), 0));
                }
                """);
        String material = "name: \"vector\"\nvertex_program: \"/custom.vp\"\nfragment_program: \"/custom.fp\"\n";
        for (boolean exclude : new boolean[] {false, true, false}) {
            getProject().setOption("exclude-gles-sm100", Boolean.toString(exclude));
            try {
                Graphics.ShaderDesc shader = getMessage(build("/custom.material", material), Graphics.ShaderDesc.class);
                assertTrue("GLES2 incompatibility must require an explicit setting", exclude);
                assertNotNull(shader);
                assertFalse(shader.getShadersList().stream().anyMatch(
                    variant -> variant.getLanguage() == Graphics.ShaderDesc.Language.LANGUAGE_GLES_SM100));
            } catch (CompileExceptionError error) {
                assertFalse(error.getMessage(), exclude);
                assertTrue(error.getMessage(), error.getMessage().contains("Failed to compile fragment shader '/custom.fp'"));
                assertTrue(error.getMessage(), error.getMessage().contains("shader.exclude_gles_sm100"));
                assertTrue(error.getMessage(), error.getMessage().contains("OpenGL ES 2.0 / WebGL 1.0 (GLSL ES 1.00)"));
                assertTrue(error.getMessage(), error.getMessage().contains("Shader > Exclude GLES 2.0 in game.project."));
            }
        }
    }

    private void addAttribute(StringBuilder src, String name, int elementCount, Graphics.VertexAttribute.SemanticType semanticType) {
        String nameEscaped = "\"" + name + "\"";
        src.append("attributes {");
        src.append("    name: ").append(nameEscaped);
        src.append("    element_count: ").append(elementCount);
        if (semanticType != Graphics.VertexAttribute.SemanticType.SEMANTIC_TYPE_NONE) {
            src.append("    semantic_type: ").append(semanticType);
        }
        src.append("    double_values {");
        src.append("        v: 1.0".repeat(Math.max(0, elementCount)));
        src.append("    }");
        src.append("}");
    }

    private void addAttribute(StringBuilder src, int elementCount) {
        addAttribute(src, "ele_count_" + elementCount, elementCount, Graphics.VertexAttribute.SemanticType.SEMANTIC_TYPE_NONE);
    }

    private void assertAttribute(Graphics.VertexAttribute attribute, String name, Graphics.VertexAttribute.VectorType vectorType) {
        assertEquals(name, attribute.getName());
        assertEquals(vectorType, attribute.getVectorType());
    }

    // Verifies built-in SDF materials preserve linear atlas filtering and nearest effect lookup,
    // guarding against project defaults overriding the SDF font map's linear filtering.
    @Test
    public void testBuiltinDistanceFieldFontFiltering() throws Exception {
        getProject().mount(new ClassLoaderResourceScanner());
        getProject().getProjectProperties().putStringValue("graphics", "default_texture_min_filter", "nearest");
        getProject().getProjectProperties().putStringValue("graphics", "default_texture_mag_filter", "nearest");

        for (String name : new String[]{"font-df.material", "label-df.material"}) {
            String path = "/builtins/fonts/" + name;
            String source = new String(getProject().getResource(path).getContent(), StandardCharsets.UTF_8);
            MaterialDesc material = getMessage(build("/" + name, source), MaterialDesc.class);
            assertEquals(name, 2, material.getSamplersCount());

            MaterialDesc.Sampler atlas = material.getSamplers(0);
            assertEquals(name, "texture_sampler", atlas.getName());
            assertEquals(name, MaterialDesc.FilterModeMin.FILTER_MODE_MIN_LINEAR, atlas.getFilterMin());
            assertEquals(name, MaterialDesc.FilterModeMag.FILTER_MODE_MAG_LINEAR, atlas.getFilterMag());

            MaterialDesc.Sampler effects = material.getSamplers(1);
            assertEquals(name, "font_effects", effects.getName());
            assertEquals(name, MaterialDesc.FilterModeMin.FILTER_MODE_MIN_NEAREST, effects.getFilterMin());
            assertEquals(name, MaterialDesc.FilterModeMag.FILTER_MODE_MAG_NEAREST, effects.getFilterMag());
        }
    }

    private static void assertVertexAndFragmentShaders(Graphics.ShaderDesc shaderDesc) {
        var vertexLanguages = EnumSet.noneOf(Graphics.ShaderDesc.Language.class);
        var fragmentLanguages = EnumSet.noneOf(Graphics.ShaderDesc.Language.class);
        for (var shader : shaderDesc.getShadersList()) {
            switch (shader.getShaderType()) {
                case SHADER_TYPE_VERTEX -> assertTrue(vertexLanguages.add(shader.getLanguage()));
                case SHADER_TYPE_FRAGMENT -> assertTrue(fragmentLanguages.add(shader.getLanguage()));
                default -> throw new AssertionError(shader.getShaderType());
            }
        }
        assertFalse(vertexLanguages.isEmpty());
        assertEquals(vertexLanguages, fragmentLanguages);
    }

    @Test
    public void testCombinedShader() throws Exception {
        String srcShaderStr = """
                void main() {}
                """;
        Graphics.ShaderDesc shaderDesc = addAndBuildShaderDescs(
                new String[]{"/test_combined.vp", "/test_combined.fp"},
                new String[]{srcShaderStr, srcShaderStr},
                "/test_combined.shbundle");
        assertVertexAndFragmentShaders(shaderDesc);

        String src = """
                name: "test_combined"
                vertex_program: "/test_combined.vp"
                fragment_program: "/test_combined.fp"
                """;

        MaterialDesc material = getMessage(build("/test_migrate_vx_attributes.material", src), MaterialDesc.class);
        // We don't use them in runtime, so they should be empty
        assertEquals("", material.getVertexProgram());
        assertEquals("", material.getFragmentProgram());

        assertNotNull(material);
        assertTrue(material.hasProgram());

        String program = material.getProgram();
        String expectedProgram = MaterialBuilder.getShaderName("/test_combined.vp", "/test_combined.fp", 0, ".spc");
        assertEquals(ResourceUtil.minifyPath(expectedProgram), program);
    }

    // A sampler name alone must not disable a graphics API.
    @Test
    public void testVectorCurveSamplerPreservesGles100Compatibility() throws Exception {
        getProject().setOption("platform", "wasm-web");

        String vertexShader = """
                void main()
                {
                    gl_Position = vec4(0.0);
                }
                """;
        String fragmentShader = """
                uniform sampler2D %s;
                void main() {
                    gl_FragColor = texture2D(%s, vec2(0.5));
                }
                """;

        addFile("/vector.vp", vertexShader);
        addFile("/vector-native.fp", String.format(fragmentShader, "curve_texture", "curve_texture"));
        List<com.google.protobuf.Message> nativeOutputs = build("/vector-native.material", """
                name: "vector-native"
                vertex_program: "/vector.vp"
                fragment_program: "/vector-native.fp"
                samplers {
                  name: "curve_texture"
                  wrap_u: WRAP_MODE_CLAMP_TO_EDGE
                  wrap_v: WRAP_MODE_CLAMP_TO_EDGE
                  filter_min: FILTER_MODE_MIN_NEAREST
                  filter_mag: FILTER_MODE_MAG_NEAREST
                }
                """);
        Graphics.ShaderDesc nativeShader = getMessage(nativeOutputs, Graphics.ShaderDesc.class);
        assertNotNull(nativeShader);
        assertTrue(nativeShader.getShadersList().stream().anyMatch(
                shader -> shader.getLanguage() == Graphics.ShaderDesc.Language.LANGUAGE_GLES_SM100));

        addFile("/bitmap.fp", String.format(fragmentShader, "texture_sampler", "texture_sampler"));
        List<com.google.protobuf.Message> bitmapOutputs = build("/bitmap.material", """
                name: "bitmap"
                vertex_program: "/vector.vp"
                fragment_program: "/bitmap.fp"
                samplers {
                  name: "texture_sampler"
                  wrap_u: WRAP_MODE_CLAMP_TO_EDGE
                  wrap_v: WRAP_MODE_CLAMP_TO_EDGE
                  filter_min: FILTER_MODE_MIN_NEAREST
                  filter_mag: FILTER_MODE_MAG_NEAREST
                }
                """);
        Graphics.ShaderDesc bitmapShader = getMessage(bitmapOutputs, Graphics.ShaderDesc.class);
        assertNotNull(bitmapShader);
        assertTrue(bitmapShader.getShadersList().stream().anyMatch(
                shader -> shader.getLanguage() == Graphics.ShaderDesc.Language.LANGUAGE_GLES_SM100));
    }

    @Test
    public void testMigrateVertexAttributes() throws Exception {
        addFile("/test_migrate_vx_attributes.material", "");

        String srcShaderStr = """
                void main() {}
                """;
        Graphics.ShaderDesc shaderDesc = addAndBuildShaderDescs(new String[]{"/test_migrate_vx_attributes.vp", "/test_migrate_vx_attributes.fp"}, new String[]{srcShaderStr,srcShaderStr}, "/test_migrate_vx_attributes.shbundle");
        assertVertexAndFragmentShaders(shaderDesc);

        StringBuilder src = new StringBuilder();
        src.append("name: \"test_material\"\n");
        src.append("vertex_program: \"/test_migrate_vx_attributes.vp\"\n");
        src.append("fragment_program: \"/test_migrate_vx_attributes.fp\"\n");

        addAttribute(src, 1);
        addAttribute(src, 2);
        addAttribute(src, 3);
        addAttribute(src, 4);
        addAttribute(src, 9);
        addAttribute(src, 16);

        addAttribute(src, "ele_count_4_normal", 4, Graphics.VertexAttribute.SemanticType.SEMANTIC_TYPE_NORMAL_MATRIX);
        addAttribute(src, "ele_count_4_world", 4, Graphics.VertexAttribute.SemanticType.SEMANTIC_TYPE_WORLD_MATRIX);

        MaterialDesc material = getMessage(build("/test_migrate_vx_attributes.material", src.toString()), MaterialDesc.class);
        assertEquals(8, material.getAttributesCount());

        assertAttribute(material.getAttributes(0), "ele_count_1", Graphics.VertexAttribute.VectorType.VECTOR_TYPE_SCALAR);
        assertAttribute(material.getAttributes(1), "ele_count_2", Graphics.VertexAttribute.VectorType.VECTOR_TYPE_VEC2);
        assertAttribute(material.getAttributes(2), "ele_count_3", Graphics.VertexAttribute.VectorType.VECTOR_TYPE_VEC3);
        assertAttribute(material.getAttributes(3), "ele_count_4", Graphics.VertexAttribute.VectorType.VECTOR_TYPE_VEC4);
        assertAttribute(material.getAttributes(4), "ele_count_9", Graphics.VertexAttribute.VectorType.VECTOR_TYPE_MAT3);
        assertAttribute(material.getAttributes(5), "ele_count_16", Graphics.VertexAttribute.VectorType.VECTOR_TYPE_MAT4);

        assertAttribute(material.getAttributes(6), "ele_count_4_normal", Graphics.VertexAttribute.VectorType.VECTOR_TYPE_MAT2);
        assertAttribute(material.getAttributes(7), "ele_count_4_world", Graphics.VertexAttribute.VectorType.VECTOR_TYPE_MAT2);
    }

    @Test
    public void testVariantArrayTextures() throws Exception {
        String vsShaderLegacy = """
                void main() {}
                """;
        String fsShaderLegacy =
                """
                varying mediump vec2 var_texcoord0;
                varying lowp vec4 var_color;
                varying lowp float var_page_index;
                uniform lowp sampler2DArray texture_sampler;
                void main() {
                    lowp vec4 tex = texture2DArray(texture_sampler, vec3(var_texcoord0.xy, var_page_index));
                    gl_FragColor = tex * var_color;
                }
                """;

        addFile("/test_vp.vp", vsShaderLegacy);
        addFile("/test_fp.fp", fsShaderLegacy);

        String materialSrc =
                """
                name: "test_material"
                vertex_program: "/test_vp.vp"
                fragment_program: "/test_fp.fp"
                max_page_count: 4
                samplers {
                  name: "texture_sampler"
                  wrap_u: WRAP_MODE_CLAMP_TO_EDGE
                  wrap_v: WRAP_MODE_CLAMP_TO_EDGE
                  filter_min: FILTER_MODE_MIN_DEFAULT
                  filter_mag: FILTER_MODE_MAG_DEFAULT
                }
                """;

        getProject().getProjectProperties().putBooleanValue("shader", "output_glsl120", true);

        addFile("/test.material", "");
        MaterialDesc material = getMessage(build("/test.material", materialSrc), MaterialDesc.class);

        assertEquals("texture_sampler", material.getSamplers(0).getName());

        for (int i = 0; i < material.getMaxPageCount(); i++) {
            long sliceHash = MurmurHash.hash64(ShaderUtil.VariantTextureArrayFallback.samplerNameToSliceSamplerName("texture_sampler", i));
            assertEquals(sliceHash, material.getSamplers(0).getNameIndirections(i));
        }

        getProject().getProjectProperties().putBooleanValue("shader", "output_glsl120", false);
    }

    @Test
    public void testMigrateTextures() throws Exception {
        String srcShaderStr = """
                void main() {}
                """;
        Graphics.ShaderDesc shaderDesc = addAndBuildShaderDescs(new String[]{"/test_vp.vp", "/test_fp.fp"}, new String[]{srcShaderStr,srcShaderStr}, "/test.shbundle");
        assertVertexAndFragmentShaders(shaderDesc);

        String src = "name: \"test_material\"\n" +
                "vertex_program: \"/test_vp.vp\"\n" +
                "fragment_program: \"/test_fp.fp\"\n" +

                // these should be migrated
                "textures: \"tex0\"\n" +
                "textures: \"tex1\"\n" +
                "textures: \"tex2\"\n" +

                // these should not be migrated
                "textures: \"tex0_sampler\"\n" +
                "textures: \"tex_already_exist_in_samplers\"\n" +
                "samplers: {\n" +
                "    name: \"tex0_sampler\"\n" +
                "    wrap_u: WRAP_MODE_CLAMP_TO_EDGE\n" +
                "    wrap_v: WRAP_MODE_CLAMP_TO_EDGE\n" +
                "    filter_min: FILTER_MODE_MIN_LINEAR\n" +
                "    filter_mag: FILTER_MODE_MAG_LINEAR\n" +
                "}\n" +
                "samplers: {\n" +
                "    name: \"tex_already_exist_in_samplers\"\n" +
                "    wrap_u: WRAP_MODE_CLAMP_TO_EDGE\n" +
                "    wrap_v: WRAP_MODE_CLAMP_TO_EDGE\n" +
                "    filter_min: FILTER_MODE_MIN_LINEAR\n" +
                "    filter_mag: FILTER_MODE_MAG_LINEAR\n" +
                "}\n";

        addFile("/test.material", "");
        MaterialDesc material = getMessage(build("/test.material", src), MaterialDesc.class);
        assertEquals(0, material.getTexturesCount());
        assertEquals(5, material.getSamplersCount());

        List<MaterialDesc.Sampler> samplers = material.getSamplersList();
        assertEquals("tex0_sampler",                  samplers.get(0).getName());
        assertEquals("tex_already_exist_in_samplers", samplers.get(1).getName());
        assertEquals("tex0",                          samplers.get(2).getName());
        assertEquals("tex1",                          samplers.get(3).getName());
        assertEquals("tex2",                          samplers.get(4).getName());
    }

    private String makeMaterial(int[] tintRgb) {
        String materialFormat =
                """
                name: "sprite"
                tags: "tile"
                vertex_program: "/test_vp.vp"
                fragment_program: "/test_fp.fp"
                fragment_constants {
                  name: "tint"
                  type: CONSTANT_TYPE_USER
                  value {
                    x: %d.0
                    y: %d.0
                    z: %d.0
                    w: 1.0
                  }
                }
                """;
        return String.format(materialFormat, tintRgb[0], tintRgb[1], tintRgb[2]);
    }

    @Test
    public void testSharedShaderProgram() throws Exception {
        String vsShaderLegacy = """
                void main() {}
                """;
        String fsShaderLegacy =
                """
                uniform vec4 tint;
                void main() {
                    gl_FragColor = tint;
                }
                """;

        addFile("/test_vp.vp", vsShaderLegacy);
        addFile("/test_fp.fp", fsShaderLegacy);

        String materialRedStr = makeMaterial(new int[]{1, 0, 0});
        String materialGreenStr = makeMaterial(new int[]{0, 1, 0});
        String materialBlueStr = makeMaterial(new int[]{0, 0, 1});

        addFile("/red.material", "");
        addFile("/green.material", "");
        addFile("/blue.material", "");

        MaterialDesc materialRed = getMessage(build("/red.material", materialRedStr), MaterialDesc.class);
        MaterialDesc materialGreen = getMessage(build("/green.material", materialGreenStr), MaterialDesc.class);
        MaterialDesc materialBlue = getMessage(build("/blue.material", materialBlueStr), MaterialDesc.class);

        assertTrue(materialRed.hasProgram());
        assertEquals(materialRed.getProgram(), materialGreen.getProgram());
        assertEquals(materialGreen.getProgram(), materialBlue.getProgram());
    }

    // All supported PBR channels must retain their feature flags and qualify for fixed-layout uploads.
    @Test
    public void testPbrParameters() throws Exception {
        String vsShaderStr = """
                #version 140
                in highp vec4 position;
                void main()
                {
                    gl_Position = position;
                }
                """;

        String fsShaderStr = """
                #version 140
                struct PbrMetallicRoughness
                {
                	vec4 baseColorFactor;
                	vec4 metallicAndRoughnessFactor;
                	vec4 metallicRoughnessTextures;
                };
                struct PbrSpecularGlossiness
                {
                    vec4 diffuseFactor;
                    vec4 specularAndSpecularGlossinessFactor;
                    vec4 specularGlossinessTextures;
                };
                struct PbrClearCoat
                {
                    vec4 clearCoatAndClearCoatRoughnessFactor;
                    vec4 clearCoatTextures;
                };
                struct PbrTransmission
                {
                	vec4 transmissionFactor;
                	vec4 transmissionTextures;
                };
                struct PbrIor
                {
                	vec4 ior;
                };
                struct PbrSpecular
                {
                	vec4 specularColorAndSpecularFactor;
                	vec4 specularTextures;
                };
                struct PbrVolume
                {
                	vec4 thicknessFactorAndAttenuationColor;
                	vec4 attenuationDistance;
                	vec4 volumeTextures;
                };
                struct PbrSheen
                {
                	vec4 sheenColorAndRoughnessFactor;
                	vec4 sheenTextures;
                };
                struct PbrEmissiveStrength
                {
                	vec4 emissiveStrength;
                };
                struct PbrIridescence
                {
                	vec4 iridescenceFactorAndIorAndThicknessMinMax;
                	vec4 iridescenceTextures;
                };
                uniform PbrMaterial
                {
                    vec4 pbrAlphaCutoffAndDoubleSidedAndIsUnlit;
                    vec4 pbrCommonTextures;
                    vec4 pbrEmissiveFactorAndStrength;
                    vec4 pbrNormalScaleAndOcclusionStrength;
                    PbrMetallicRoughness pbrMetallicRoughness;
                    PbrSpecularGlossiness pbrSpecularGlossiness;
                    PbrClearCoat pbrClearCoat;
                    PbrTransmission pbrTransmission;
                    PbrIor pbrIor;
                    PbrSpecular pbrSpecular;
                    PbrVolume pbrVolume;
                    PbrSheen pbrSheen;
                    PbrEmissiveStrength pbrEmissiveStrength;
                    PbrIridescence pbrIridescence;
                };
                out vec4 color_out;
                void main()
                {
                    color_out = pbrMetallicRoughness.baseColorFactor + pbrSpecularGlossiness.diffuseFactor;
                }
                """;

        Graphics.ShaderDesc shaderDesc = addAndBuildShaderDescs(
                new String[]{"/test_pbr_parameters.vp", "/test_pbr_parameters.fp"},
                new String[]{vsShaderStr, fsShaderStr},
                "/test_pbr_parameters_bundle.shbundle");
        assertVertexAndFragmentShaders(shaderDesc);

        String src = """
                name: "test_pbr_parameters"
                vertex_program: "/test_pbr_parameters.vp"
                fragment_program: "/test_pbr_parameters.fp"
                """;

        MaterialDesc material = getMessage(build("/test_pbr_parameters_material.material", src), MaterialDesc.class);
        assertNotNull(material);
        assertTrue(material.hasProgram());

        MaterialDesc.PbrParameters pbrParameters = material.getPbrParameters();
        assertTrue(pbrParameters.getHasParameters());
        assertTrue(pbrParameters.getHasFixedLayout());
        assertTrue(pbrParameters.getHasMetallicRoughness());
        assertTrue(pbrParameters.getHasSpecularGlossiness());
        assertTrue(pbrParameters.getHasClearcoat());
        assertTrue(pbrParameters.getHasTransmission());
        assertTrue(pbrParameters.getHasIor());
        assertTrue(pbrParameters.getHasSpecular());
        assertTrue(pbrParameters.getHasVolume());
        assertTrue(pbrParameters.getHasSheen());
        assertTrue(pbrParameters.getHasEmissiveStrength());
        assertTrue(pbrParameters.getHasIridescence());
    }

    private static final String PBR_COMMON_FIELDS = """
            vec4 pbrAlphaCutoffAndDoubleSidedAndIsUnlit;
            vec4 pbrCommonTextures;
            vec4 pbrEmissiveFactorAndStrength;
            vec4 pbrNormalScaleAndOcclusionStrength;
            """;

    private Graphics.ShaderDesc.ShaderReflection buildPbrReflection(String name, String definitions, String commonFields, String channels) throws Exception {
        String vertex = """
                #version 140
                in vec4 position;
                void main()
                {
                    gl_Position = position;
                }
                """;
        String fragment = """
                #version 140
                %s
                uniform PbrMaterial
                {
                %s%s
                };
                out vec4 color;
                void main()
                {
                    color = pbrAlphaCutoffAndDoubleSidedAndIsUnlit;
                }
                """.formatted(definitions, commonFields, channels);
        return addAndBuildShaderDescs(new String[] {"/" + name + ".vp", "/" + name + ".fp"},
                new String[] {vertex, fragment}, "/" + name + ".shbundle").getReflection();
    }

    // A block containing only the fixed common fields still needs material data even when all channels are disabled.
    @Test
    public void testPbrCommonParametersOnly() throws Exception {
        MaterialDesc.PbrParameters parameters = MaterialBuilder.makePbrParametersProtoMessage(
                buildPbrReflection("pbr_common_only", "", PBR_COMMON_FIELDS, ""));
        assertNotNull(parameters);
        assertTrue(parameters.getHasParameters());
        assertTrue(parameters.getHasFixedLayout());
        assertFalse(parameters.getHasMetallicRoughness());
        assertFalse(parameters.getHasClearcoat());
        assertNull(MaterialBuilder.makePbrParametersProtoMessage(null));
    }

    // Conditional channels and reordered whole structs must retain their own reflection offsets and feature flags.
    @Test
    public void testPbrParameterSubsets() throws Exception {
        String definitions = """
                struct PbrMetallicRoughness {
                    vec4 baseColorFactor;
                    vec4 metallicAndRoughnessFactor;
                    vec4 metallicRoughnessTextures;
                };
                struct PbrClearCoat {
                    vec4 clearCoatAndClearCoatRoughnessFactor;
                    vec4 clearCoatTextures;
                };
                """;
        for (int mask = 0; mask < 4; ++mask) {
            String defines = ((mask & 1) != 0 ? "#define PBR_METALLIC_ROUGHNESS\n" : "") +
                    ((mask & 2) != 0 ? "#define PBR_CLEARCOAT\n" : "");
            String channels = """
                    #ifdef PBR_CLEARCOAT
                    PbrClearCoat pbrClearCoat;
                    #endif
                    #ifdef PBR_METALLIC_ROUGHNESS
                    PbrMetallicRoughness pbrMetallicRoughness;
                    #endif
                    """;
            Graphics.ShaderDesc.ShaderReflection reflection = buildPbrReflection("pbr_subset_" + mask, defines + definitions, PBR_COMMON_FIELDS, channels);
            MaterialDesc.PbrParameters parameters = MaterialBuilder.makePbrParametersProtoMessage(reflection);
            assertNotNull(parameters);
            assertTrue(parameters.getHasParameters());
            assertTrue(parameters.getHasFixedLayout());
            assertEquals((mask & 1) != 0, parameters.getHasMetallicRoughness());
            assertEquals((mask & 2) != 0, parameters.getHasClearcoat());
            assertFalse(parameters.getHasSpecularGlossiness());
            if (mask == 3) {
                Graphics.ShaderDesc.ResourceBinding block = reflection.getUniformBuffers(0);
                Graphics.ShaderDesc.ResourceTypeInfo type = reflection.getTypes(block.getType().getTypeIndex());
                assertEquals("pbrClearCoat", type.getMembers(4).getName());
                assertEquals(64, type.getMembers(4).getOffset());
                assertEquals("pbrMetallicRoughness", type.getMembers(5).getName());
                assertEquals(96, type.getMembers(5).getOffset());
                assertEquals(144, block.getBlockSize());
            }
        }
    }

    // Custom channel layouts must retain named constants instead of unsafe native whole-struct copies.
    @Test
    public void testPbrCustomChannelLayoutsUseNamedConstants() throws Exception {
        String[] customMembers = {
            "vec4 baseColorFactor; vec4 metallicAndRoughnessFactor;",
            "vec4 metallicAndRoughnessFactor; vec4 baseColorFactor; vec4 metallicRoughnessTextures;",
            "vec4 baseColorFactor; vec4 metallicAndRoughnessFactor; vec3 metallicRoughnessTextures;",
            "vec4 baseColorFactor[2]; vec4 metallicAndRoughnessFactor; vec4 metallicRoughnessTextures;",
            "vec4 baseColorFactor; vec4 metallicAndRoughnessFactor; vec4 metallicRoughnessTextures; vec4 extra;",
        };
        for (int i = 0; i < customMembers.length; ++i) {
            Graphics.ShaderDesc.ShaderReflection reflection = buildPbrReflection("pbr_custom_" + i,
                    "struct PbrMetallicRoughness { " + customMembers[i] + " };", PBR_COMMON_FIELDS,
                    "PbrMetallicRoughness pbrMetallicRoughness;");
            MaterialDesc.PbrParameters parameters = MaterialBuilder.makePbrParametersProtoMessage(reflection);
            assertNotNull(parameters);
            assertTrue(parameters.getHasParameters());
            assertTrue(parameters.getHasMetallicRoughness());
            assertFalse(parameters.getHasFixedLayout());
        }
    }

    // Older common fields and custom members must remain buildable without opting into fixed-layout uploads.
    @Test
    public void testPbrCustomMaterialBlocksUseNamedConstants() throws Exception {
        String definitions = "struct PbrIor { vec4 ior; }; struct Other { vec4 value; };";
        String[][] customBlocks = {
            {"vec4 pbrAlphaCutoffAndDoubleSidedAndIsUnlit; vec4 pbrCommonTextures;", "PbrIor pbrIor;"},
            {PBR_COMMON_FIELDS.replace("vec4 pbrCommonTextures", "vec3 pbrCommonTextures"), ""},
            {PBR_COMMON_FIELDS, "Other extra;"},
            {PBR_COMMON_FIELDS, "vec4 extra;"},
            {PBR_COMMON_FIELDS, "PbrIor pbrIor; PbrIor duplicate;"},
            {PBR_COMMON_FIELDS, "PbrIor renamed;"},
            {PBR_COMMON_FIELDS, "PbrIor pbrIor[2];"},
        };
        for (int i = 0; i < customBlocks.length; ++i) {
            Graphics.ShaderDesc.ShaderReflection reflection = buildPbrReflection("pbr_custom_block_" + i,
                    definitions, customBlocks[i][0], customBlocks[i][1]);
            MaterialDesc.PbrParameters parameters = MaterialBuilder.makePbrParametersProtoMessage(reflection);
            assertNotNull(parameters);
            assertTrue(parameters.getHasParameters());
            assertFalse(parameters.getHasFixedLayout());
            assertEquals(i == 0 || i >= 4, parameters.getHasIor());
        }
    }
}
