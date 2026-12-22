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
import com.dynamo.bob.ClassLoaderResourceScanner;
import com.dynamo.bob.CompileExceptionError;
import com.dynamo.bob.Platform;
import com.dynamo.bob.Project;
import com.dynamo.bob.pipeline.shader.ShaderCompilePipeline;
import com.dynamo.bob.util.Exec;
import com.dynamo.bob.util.MurmurHash;
import com.dynamo.graphics.proto.Graphics.ShaderDesc;
import org.junit.Before;
import org.junit.Test;

import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.nio.file.Path;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.HashMap;
import java.util.HashSet;
import java.util.List;
import java.util.Map;
import java.util.Objects;
import java.util.Set;

import static org.junit.Assert.assertEquals;
import static org.junit.Assert.assertFalse;
import static org.junit.Assert.assertNotNull;
import static org.junit.Assert.assertTrue;

public class ShaderProgramBuilderTest extends AbstractProtoBuilderTest {

    // Guards HLSL source selection from changing the text/binary formats of other targets.
    @Test
    public void testCommonShaderCompilerHLSLSourceDoesNotAffectOtherTargets() throws Exception {
        ShaderCompilePipeline.Options options = new ShaderCompilePipeline.Options();
        options.hLSLOutputMode = Shaderc.HLSLOutputMode.HLSL_OUTPUT_MODE_SOURCE;
        IShaderCompiler compiler = ShaderCompilers.GetCommonShaderCompiler(Platform.X86_64Win32, options);
        ShaderDesc glsl = compileShaderWithCompiler(compiler, "opengl", "common-glsl-output");
        assertTrue(glsl.getShaders(0).getSource().toStringUtf8().contains("void main"));
        ShaderDesc spirv = compileShaderWithCompiler(compiler, "vulkan", "common-spirv-output");
        assertEquals(0x07230203, spirv.getShaders(0).getSource().asReadOnlyByteBuffer().order(java.nio.ByteOrder.LITTLE_ENDIAN).getInt());
    }

    // Verifies common HLSL source output skips binary finalization while binary output retains it.
    @Test
    public void testCommonShaderCompilerHLSLOutputModes() throws Exception {
        String[] sources = { fp, "#version 450\nlayout(location=0) out vec4 color; void main(){color=vec4(1);}" };
        for (String source : sources) {
            for (Shaderc.HLSLOutputMode mode : Shaderc.HLSLOutputMode.values()) {
                ShaderCompilePipeline.Options options = new ShaderCompilePipeline.Options();
                options.hLSLOutputMode = mode;
                IShaderCompiler compiler = ShaderCompilers.GetCommonShaderCompiler(Platform.X86_64Win32, options);
                ShaderDesc shader = compileShaderWithCompiler(compiler, "dx12", "common-hlsl-output-mode", source);
                checkOnlyExpectedLanguages(shader, ShaderDesc.Language.LANGUAGE_HLSL_60);
                byte[] data = shader.getShaders(0).getSource().toByteArray();
                if (mode == Shaderc.HLSLOutputMode.HLSL_OUTPUT_MODE_SOURCE) {
                    String text = new String(data, StandardCharsets.UTF_8);
                    assertTrue(text.contains("SV_Target"));
                    assertFalse(text.contains("RootSignature"));
                    assertTrue(shader.getHlslRootSignature().isEmpty());
                } else {
                    assertEquals("DXBC", new String(data, 0, 4, StandardCharsets.US_ASCII));
                    assertFalse(shader.getHlslRootSignature().isEmpty());
                }
            }
        }
    }

    private ShaderDesc compileHLSLSourcePair(String fragmentSource) throws Exception {
        ShaderCompilePipeline.Options options = new ShaderCompilePipeline.Options();
        options.hLSLOutputMode = Shaderc.HLSLOutputMode.HLSL_OUTPUT_MODE_SOURCE;
        IShaderCompiler compiler = ShaderCompilers.GetCommonShaderCompiler(Platform.X86_64Win32, options);
        IShaderCompiler.CompileOptions compileOptions = new IShaderCompiler.CompileOptions();
        compileOptions.shaderAdapters = "dx12";
        ArrayList<ShaderCompilePipeline.ShaderModuleDesc> modules = new ArrayList<>();
        ShaderCompilePipeline.ShaderModuleDesc vertex = new ShaderCompilePipeline.ShaderModuleDesc();
        vertex.type = ShaderDesc.ShaderType.SHADER_TYPE_VERTEX;
        vertex.resourcePath = "/source-pair.vp";
        vertex.source = vp;
        modules.add(vertex);
        ShaderCompilePipeline.ShaderModuleDesc fragment = new ShaderCompilePipeline.ShaderModuleDesc();
        fragment.type = ShaderDesc.ShaderType.SHADER_TYPE_FRAGMENT;
        fragment.resourcePath = "/source-pair.fp";
        fragment.source = fragmentSource;
        modules.add(fragment);
        return ShaderProgramBuilder.buildResultsToShaderDescBuildResults(
                compiler.compile(modules, "/source-pair.spc", compileOptions)).shaderDesc;
    }

    // Source output must normalize both stage interfaces when the fragment shader reads gl_FragCoord.
    @Test
    public void testHLSLSourcePairWithFragCoord() throws Exception {
        ShaderDesc shader = compileHLSLSourcePair(
                "varying vec4 fragColor;\nvoid main() { gl_FragColor = fragColor + gl_FragCoord; }\n");
        assertEquals(2, shader.getShadersCount());
        assertTrue(shader.getHlslRootSignature().isEmpty());
        for (ShaderDesc.Shader stage : shader.getShadersList()) {
            String source = stage.getSource().toStringUtf8();
            int position = source.indexOf(": SV_Position");
            int varying = source.indexOf("fragColor : TEXCOORD0");
            assertTrue(source, position >= 0 && varying >= 0 && position < varying);
            assertFalse(source.contains("RootSignature"));
        }
    }

    // Without gl_FragCoord, moving vertex SV_Position would shift varyings away from fragment inputs.
    @Test
    public void testHLSLSourcePairWithoutFragCoord() throws Exception {
        ShaderDesc shader = compileHLSLSourcePair(fp);
        assertEquals(2, shader.getShadersCount());
        assertTrue(shader.getHlslRootSignature().isEmpty());
        for (ShaderDesc.Shader stage : shader.getShadersList()) {
            String source = stage.getSource().toStringUtf8();
            int varying = source.indexOf("fragColor : TEXCOORD0");
            assertTrue(source, varying >= 0);
            if (stage.getShaderType() == ShaderDesc.ShaderType.SHADER_TYPE_VERTEX) {
                assertTrue(source, source.indexOf(": SV_Position") > varying);
            } else {
                assertFalse(source.contains(": SV_Position"));
            }
            assertFalse(source.contains("RootSignature"));
        }
    }

    // Source output must bypass DXC while preserving compute workgroup reflection through JNI.
    @Test
    public void testSM6HLSLSourceOutput() throws Exception {
        ShaderCompilePipeline.ShaderModuleDesc module = new ShaderCompilePipeline.ShaderModuleDesc();
        module.type = ShaderDesc.ShaderType.SHADER_TYPE_COMPUTE;
        module.resourcePath = "source-output.cp";
        module.source = "#version 450\nlayout(local_size_x=1) in;\n"
                + "layout(rgba32f, binding=0) uniform writeonly image2D output_image;\n"
                + "void main() { imageStore(output_image, ivec2(gl_GlobalInvocationID.xy), vec4(gl_NumWorkGroups, 1)); }\n";
        ArrayList<ShaderCompilePipeline.ShaderModuleDesc> modules = new ArrayList<>();
        modules.add(module);
        ShaderCompilePipeline.Options options = new ShaderCompilePipeline.Options();
        options.hLSLOutputMode = Shaderc.HLSLOutputMode.HLSL_OUTPUT_MODE_SOURCE;
        ShaderCompilePipeline pipeline = ShaderProgramBuilder.newShaderPipeline("source-output", modules, options);
        try {
            Shaderc.ShaderCompileResult result = pipeline.crossCompile(module.type, ShaderDesc.Language.LANGUAGE_HLSL_60);
            String source = new String(result.data, StandardCharsets.UTF_8);
            assertTrue(source.contains("numthreads"));
            assertTrue(source.contains("SPIRV_Cross_NumWorkgroups"));
            assertFalse(source.startsWith("DXBC"));
            assertFalse(source.contains("RootSignature"));
            assertEquals(0, result.hLSLRootSignature.length);
            assertTrue(pipeline.getReflectionData(module.type).getUBOs().stream()
                        .anyMatch(resource -> resource.name.equals("SPIRV_Cross_NumWorkgroups")
                    && resource.binding == result.hLSLNumWorkGroupsId));
        } finally {
            ShaderCompilePipeline.destroyShaderPipeline(pipeline);
        }
    }

    // SM6 shader output must contain DXIL bytecode and a root signature.
    @Test
    public void testSM6ShaderLanguageAndBytecode() throws Exception {
        ShaderDesc shader = compileShaderForPlatform(Platform.X86_64Win32, "dx12", "sm6-language");
        checkOnlyExpectedLanguages(shader, ShaderDesc.Language.LANGUAGE_HLSL_60);
        assertTrue(shader.getHlslRootSignature().size() > 0);
        for (ShaderDesc.Shader stage : shader.getShadersList()) {
            java.nio.ByteBuffer data = stage.getSource().asReadOnlyByteBuffer().order(java.nio.ByteOrder.LITTLE_ENDIAN);
            boolean dxil = false;
            for (int part = 0; part < data.getInt(28); ++part) {
                int offset = data.getInt(32 + part * 4);
                if (data.getInt(offset) == 0x4c495844) { // DXIL
                    assertEquals(6, (data.getShort(offset + 8) >> 4) & 15);
                    dxil = true;
                }
            }
            assertTrue("Expected SM6 DXIL", dxil);
        }
    }

    // Pixel output metadata survives DXC, JNI and protobuf serialization, including sparse MRT slots.
    @Test
    public void testSM6PixelOutputMetadata() throws Exception {
        String source = "#version 450\n"
                + "layout(location=0) out vec4 color;\n"
                + "layout(location=2) out ivec2 signedValue;\n"
                + "layout(location=5) out uvec3 unsignedValue;\n"
                + "void main() { color=vec4(1); signedValue=ivec2(-1,2); unsignedValue=uvec3(3,4,5); gl_FragDepth=0.5; }\n";
        ShaderDesc shader = compileShaderWithCompiler(getProject().getShaderCompiler(Platform.X86_64Win32),
                "dx12", "sm6-output-metadata", source);
        shader = ShaderDesc.parseFrom(shader.toByteArray());
        ShaderDesc.Shader stage = shader.getShaders(0);
        assertEquals(3, stage.getHlslShaderOutputsCount());
        int[] locations = {0, 2, 5};
        int[] components = {4, 2, 3};
        ShaderDesc.HLSLShaderOutput.ComponentType[] types = {
            ShaderDesc.HLSLShaderOutput.ComponentType.COMPONENT_TYPE_FLOAT32,
            ShaderDesc.HLSLShaderOutput.ComponentType.COMPONENT_TYPE_SINT32,
            ShaderDesc.HLSLShaderOutput.ComponentType.COMPONENT_TYPE_UINT32
        };
        for (int i = 0; i < locations.length; ++i) {
            ShaderDesc.HLSLShaderOutput output = stage.getHlslShaderOutputs(i);
            assertEquals(locations[i], output.getLocation());
            assertEquals(components[i], output.getComponentCount());
            assertEquals(types[i], output.getComponentType());
        }
    }

    // DX12 fallbacks need the SRV type from the compiled shader even when GLSL reflection
    // groups integer or multisampled textures under the same general sampler type.
    @Test
    public void testSM6TextureViewMetadata() throws Exception {
        String source = """
                #version 450
                #extension GL_EXT_samplerless_texture_functions : require
                layout(binding=0) uniform usampler2D band;
                layout(binding=1) uniform utexture2DArray layers;
                layout(binding=2) uniform sampler2DMS depth;
                layout(location=0) out vec4 color;
                void main() {
                    color = vec4(texelFetch(band, ivec2(0), 0)) +
                            vec4(texelFetch(layers, ivec3(0), 0)) + texelFetch(depth, ivec2(0), 0);
                }
                """;
        ShaderDesc shader = compileShaderWithCompiler(getProject().getShaderCompiler(Platform.X86_64Win32),
                "dx12", "sm6-texture-view-metadata", source);
        Map<Long, ShaderDesc.HLSLResourceMapping> mappings = new HashMap<>();
        for (ShaderDesc.HLSLResourceMapping mapping : ShaderDesc.parseFrom(shader.toByteArray()).getShaders(0).getHlslResourceMappingList()) {
            mappings.put(mapping.getNameHash(), mapping);
        }
        ShaderDesc.HLSLResourceMapping band = mappings.get(MurmurHash.hash64("band"));
        ShaderDesc.HLSLResourceMapping layers = mappings.get(MurmurHash.hash64("layers"));
        ShaderDesc.HLSLResourceMapping depth = mappings.get(MurmurHash.hash64("depth"));
        assertEquals(4, band.getSrvDimension());   // D3D_SRV_DIMENSION_TEXTURE2D
        assertEquals(5, layers.getSrvDimension()); // D3D_SRV_DIMENSION_TEXTURE2DARRAY
        assertEquals(6, depth.getSrvDimension());  // D3D_SRV_DIMENSION_TEXTURE2DMS
        assertEquals(4, band.getSrvReturnType());  // D3D_RETURN_TYPE_UINT
        assertEquals(4, layers.getSrvReturnType());
        assertEquals(5, depth.getSrvReturnType()); // D3D_RETURN_TYPE_FLOAT
    }

    // Xbox's shared language selection uses SM6; the bolt-on supplies its final platform compiler.
    @Test
    public void testSM6XboxLanguageSelection() throws Exception {
        ShaderDesc shader = compileShaderWithCompiler(
                ShaderCompilers.GetCommonShaderCompiler(Platform.X86_64XBone), "dx12", "sm6-xbox");
        checkOnlyExpectedLanguages(shader, ShaderDesc.Language.LANGUAGE_HLSL_60);
        assertFalse(shader.getHlslRootSignature().isEmpty());
    }

    @Before
    public void setup() {
        addTestFiles();
    }

    // Legacy graphics targets cannot compile the storage buffers used by GPU culling.
    @Test
    public void testStandaloneComputeStorageBuffer() throws Exception {
        Path root = Files.createTempDirectory("bob-compute-shader");
        Path input = root.resolve("storage.cp");
        Path output = root.resolve("storage.spc");
        try {
            Files.writeString(input, """
                    #version 430

                    layout(local_size_x = 128) in;
                    layout(std430, binding = 0) writeonly buffer Results
                    {
                        uint values[];
                    };

                    void main()
                    {
                        values[gl_GlobalInvocationID.x] = 1u;
                    }
                    """, StandardCharsets.UTF_8);
            ShaderProgramBuilder.main(new String[] {
                input.toString(), output.toString(), Platform.getHostPlatform().getPair(), root.toString()
            });
            ShaderDesc desc = ShaderDesc.parseFrom(Files.readAllBytes(output));
            assertTrue(desc.getShadersCount() > 0);
            for (ShaderDesc.Shader shader : desc.getShadersList()) {
                assertEquals(ShaderDesc.ShaderType.SHADER_TYPE_COMPUTE, shader.getShaderType());
                assertFalse(shader.getLanguage() == ShaderDesc.Language.LANGUAGE_GLSL_SM120);
                assertFalse(shader.getLanguage() == ShaderDesc.Language.LANGUAGE_GLES_SM100);
            }
            assertEquals(1, desc.getReflection().getStorageBuffersCount());
        } finally {
            Files.deleteIfExists(output);
            Files.deleteIfExists(input);
            Files.deleteIfExists(root);
        }
    }

    private static final String INSTANCE_FRAGMENT_SHADER = """
            #version 140
            out vec4 color;

            void main()
            {
                color = vec4(1.0);
            }
            """;

    private void assertVisibleInstanceVariant(String source, boolean compatible) throws Exception {
        ShaderCompilePipeline.ShaderModuleDesc vertex = new ShaderCompilePipeline.ShaderModuleDesc();
        vertex.type = ShaderDesc.ShaderType.SHADER_TYPE_VERTEX;
        vertex.source = source;
        vertex.resourcePath = "/layout.vp";
        ShaderCompilePipeline.ShaderModuleDesc fragment = new ShaderCompilePipeline.ShaderModuleDesc();
        fragment.type = ShaderDesc.ShaderType.SHADER_TYPE_FRAGMENT;
        fragment.resourcePath = "/layout.fp";
        fragment.source = """
                #version 430
                out vec4 color;

                void main()
                {
                    color = vec4(1.0);
                }
                """;
        ShaderCompilePipeline.ShaderModuleDesc[] modules = { vertex, fragment };
        ShaderDesc.Language[] languages = { ShaderDesc.Language.LANGUAGE_MSL_22 };
        IShaderCompiler compiler = ShaderCompilers.GetCommonShaderCompiler(Platform.Arm64MacOS);

        ShaderProgramBuilder.ShaderCompileResult compiled = compiler.compile(
                new ArrayList<>(Arrays.asList(modules)), "/layout.spc", new IShaderCompiler.CompileOptions());
        ShaderDesc bob = ShaderProgramBuilder.buildResultsToShaderDescBuildResults(compiled).shaderDesc;
        ShaderDesc editor = ShaderProgramBuilderEditor.makeShaderDescWithVariants(
                "/layout.spc", modules, languages, 0,
                Shaderc.ShaderPrecision.SHADER_PRECISION_MEDIUMP,
                Shaderc.ShaderPrecision.SHADER_PRECISION_HIGHP).shaderDesc;
        assertEquals(compatible, bob.hasVisibleInstanceProgram());
        assertEquals(compatible, editor.hasVisibleInstanceProgram());
        assertEquals(compatible, bob.hasVisibleInstanceAttribute());
        assertEquals(compatible, editor.hasVisibleInstanceAttribute());
        assertEquals(bob.getVisibleInstanceAttribute(), editor.getVisibleInstanceAttribute());
    }

    // Both build entry points must reject variants that move material constants.
    @Test
    public void testVisibleInstanceEditorAndBobLayouts() throws Exception {
        getProject().mount(new ClassLoaderResourceScanner());
        String helper = new String(
                getProject().getResource("/builtins/materials/instance_transforms.glsl").getContent(),
                StandardCharsets.UTF_8);
        for (boolean compatible : new boolean[] { true, false }) {
            String source = """
                    #version 430
                    #define DM_USE_INSTANCE_TRANSFORM_BUFFER
                    %s
                    in vec4 position;
                    uniform Constants
                    {
                    #if defined(DM_GPU_SUPPORT_INSTANCE_TRANSFORM_BUFFER) && %d
                        vec4 local_scale;
                        vec4 local_offset;
                    #else
                        vec4 local_offset;
                        vec4 local_scale;
                    #endif
                    };

                    void main()
                    {
                        gl_Position = dm_instance_world() * (position * local_scale + local_offset);
                    }
                    """.formatted(helper, compatible ? 0 : 1);
            assertVisibleInstanceVariant(source, compatible);
        }
    }

    // Both builders must reject a companion whose matrix order differs even
    // though its serialized material reflection has the same member offsets.
    @Test
    public void testVisibleInstanceMatrixOrder() throws Exception {
        getProject().mount(new ClassLoaderResourceScanner());
        String helper = new String(
                getProject().getResource("/builtins/materials/instance_transforms.glsl").getContent(),
                StandardCharsets.UTF_8);
        String source = """
                #version 430
                #define DM_USE_INSTANCE_TRANSFORM_BUFFER
                %s
                in vec4 position;
                #if defined(DM_GPU_SUPPORT_INSTANCE_TRANSFORM_BUFFER)
                layout(row_major)
                #endif
                uniform Constants
                {
                    mat4 view_proj;
                };

                void main()
                {
                    gl_Position = view_proj * dm_instance_world() * position;
                }
                """.formatted(helper);
        assertVisibleInstanceVariant(source, false);
    }

    // Equal member offsets can still hide a different matrix stride when a
    // following member has an explicit offset in a storage block.
    @Test
    public void testVisibleInstanceMatrixStride() throws Exception {
        getProject().mount(new ClassLoaderResourceScanner());
        String helper = new String(
                getProject().getResource("/builtins/materials/instance_transforms.glsl").getContent(),
                StandardCharsets.UTF_8);
        String source = """
                #version 430
                #define DM_USE_INSTANCE_TRANSFORM_BUFFER
                %s
                in vec4 position;
                #if defined(DM_GPU_SUPPORT_INSTANCE_TRANSFORM_BUFFER)
                layout(std140, set = 1, binding = 0)
                #else
                layout(std430, set = 1, binding = 0)
                #endif
                readonly buffer Constants
                {
                    mat2 local_matrix;
                    layout(offset = 64) vec4 tint;
                };

                void main()
                {
                    gl_Position = dm_instance_world() * vec4(local_matrix * position.xy, position.zw) + tint;
                }
                """.formatted(helper);
        assertVisibleInstanceVariant(source, false);
    }

    // Both builders must keep the original shader when the variant needs a
    // different mesh stream or cannot consume the renderer's two packed arrays.
    @Test
    public void testVisibleInstanceVertexLayout() throws Exception {
        getProject().mount(new ClassLoaderResourceScanner());
        String helper = new String(
                getProject().getResource("/builtins/materials/instance_transforms.glsl").getContent(),
                StandardCharsets.UTF_8);
        String vertex = """
                #version 430
                #define DM_USE_INSTANCE_TRANSFORM_BUFFER
                %s
                in vec4 position;

                void main()
                {
                    gl_Position = dm_instance_world() * position;
                }
                """.formatted(helper);
        String extraInput = """
                #version 430
                #define DM_USE_INSTANCE_TRANSFORM_BUFFER
                %s
                in vec4 position;
                #ifdef DM_GPU_SUPPORT_INSTANCE_TRANSFORM_BUFFER
                in vec4 extra_color;
                #endif

                void main()
                {
                    gl_Position = dm_instance_world() * position;
                #ifdef DM_GPU_SUPPORT_INSTANCE_TRANSFORM_BUFFER
                    gl_Position *= extra_color;
                #endif
                }
                """.formatted(helper);
        assertVisibleInstanceVariant(extraInput, false);
        assertVisibleInstanceVariant(vertex.replace("uint _dm_instance_ids[]", "uvec4 _dm_instance_ids[]")
                    .replace("_dm_instance_ids[gl_InstanceIndex]", "_dm_instance_ids[gl_InstanceIndex].x"), false);
        assertVisibleInstanceVariant(vertex.replace("std430", "std140"), false);
        assertVisibleInstanceVariant(vertex.replace("std430", "std430, row_major"), false);
        assertVisibleInstanceVariant(vertex.replace("readonly buffer", "buffer"), false);
    }

    // Explicitly opted-in shaders retain their uniform bindings and custom matrix
    // names; layouts with another matrix keep the matrix-compaction fallback.
    @Test
    public void testVisibleInstanceProgram() throws Exception {
        getProject().mount(new ClassLoaderResourceScanner());
        getProject().setOption("platform", "arm64-macos");
        String vertex = """
                #version 430
                #define DM_USE_INSTANCE_TRANSFORM_BUFFER
                #define DM_INSTANCE_WORLD_ATTRIBUTE custom_world
                #include "/builtins/materials/instance_transforms.glsl"
                in vec4 position;
                uniform Matrices
                {
                    mat4 view_proj;
                };
                out vec4 tint;

                vec4 helper()
                {
                    return dm_instance_world()[3];
                }

                void main()
                {
                    tint = vec4(1.0);
                    if (position.x < 0.0)
                    {
                        tint.x = 0.5;
                    }
                    gl_Position = view_proj * (dm_instance_world() * position + helper() * 0.01);
                }
                """;
        String fragment = """
                #version 140
                in vec4 tint;
                out vec4 color;

                void main()
                {
                    color = tint;
                }
                """;
        ShaderDesc desc = addAndBuildShaderDescs(
                new String[] {"/visible.vp", "/visible.fp"}, new String[] {vertex, fragment}, "/visible.shbundle");
        assertTrue(desc.hasVisibleInstanceProgram());
        assertEquals(MurmurHash.hash64("custom_world"), desc.getVisibleInstanceAttribute());
        ShaderDesc variant = ShaderDesc.parseFrom(desc.getVisibleInstanceProgram());
        assertEquals(desc.getReflection().getUniformBuffersCount(), variant.getReflection().getUniformBuffersCount());
        for (int i = 0; i < desc.getReflection().getUniformBuffersCount(); ++i) {
            ShaderDesc.ResourceBinding original = desc.getReflection().getUniformBuffers(i);
            ShaderDesc.ResourceBinding companion = variant.getReflection().getUniformBuffers(i);
            assertEquals(
                    original.toBuilder().setType(ShaderDesc.ResourceType.getDefaultInstance()).clearId().build(),
                    companion.toBuilder().setType(ShaderDesc.ResourceType.getDefaultInstance()).clearId().build());
            assertEquals(
                    desc.getReflection().getTypes(original.getType().getTypeIndex()),
                    variant.getReflection().getTypes(companion.getType().getTypeIndex()));
        }
        assertEquals(2, variant.getReflection().getStorageBuffersCount());
        assertEquals(0, desc.getReflection().getStorageBuffersCount());
        assertFalse(variant.hasVisibleInstanceProgram());
        for (ShaderDesc.ResourceBinding input : variant.getReflection().getInputsList()) {
            assertFalse(input.getName().equals("custom_world"));
        }
        for (ShaderDesc.Shader shader : variant.getShadersList()) {
            assertEquals(ShaderDesc.Language.LANGUAGE_MSL_22, shader.getLanguage());
        }
        String twoMatrices = vertex
                    .replace("in vec4 position;", "in vec4 position;\nin mat4 custom_normal;")
                    .replace("tint = vec4(1.0)", "tint = custom_normal * vec4(1.0)");
        ShaderDesc fallback = addAndBuildShaderDescs(
                new String[] {"/normal.vp", "/normal.fp"}, new String[] {twoMatrices, fragment}, "/normal.shbundle");
        assertFalse(fallback.hasVisibleInstanceProgram());
    }

    // Ordinary instanced shaders retain their matrix input unless
    // DM_USE_INSTANCE_TRANSFORM_BUFFER explicitly opts them in.
    @Test
    public void testVisibleInstanceRequiresShaderDefine() throws Exception {
        getProject().setOption("platform", "arm64-macos");
        String vertex = """
                #version 140
                in vec4 position;
                in mat4 world;

                void main()
                {
                    gl_Position = world * position;
                }
                """;
        ShaderDesc desc = addAndBuildShaderDescs(
                new String[] {"/ordinary.vp", "/ordinary.fp"},
                new String[] {vertex, INSTANCE_FRAGMENT_SHADER}, "/ordinary.shbundle");
        assertFalse(desc.hasVisibleInstanceProgram());
        assertEquals(0, desc.getReflection().getStorageBuffersCount());
        assertTrue(desc.getReflection().getInputsList().stream().anyMatch(input -> input.getName().equals("world")));

        String declared = vertex.replace("#version 140\n", "#version 140\n#define DM_USE_INSTANCE_TRANSFORM_BUFFER\n");
        ShaderDesc unchanged = addAndBuildShaderDescs(
                new String[] {"/unchanged.vp", "/unchanged.fp"},
                new String[] {declared, INSTANCE_FRAGMENT_SHADER}, "/unchanged.shbundle");
        assertFalse(unchanged.hasVisibleInstanceProgram());
        assertTrue(unchanged.getReflection().getInputsList().stream()
                .anyMatch(input -> input.getName().equals("world")));
    }

    // The opt-in define works with a renamed helper or inline code; no
    // particular include path is required to generate the visible-ID variant.
    @Test
    public void testVisibleInstanceDefineWithoutBuiltinInclude() throws Exception {
        getProject().mount(new ClassLoaderResourceScanner());
        getProject().setOption("platform", "arm64-macos");
        String helper = "#define DM_USE_INSTANCE_TRANSFORM_BUFFER\n" + new String(
                getProject().getResource("/builtins/materials/instance_transforms.glsl").getContent(),
                StandardCharsets.UTF_8);
        addFile("/custom_instance_transforms.glsl", helper);
        String vertex = """
                #version 430
                #include "/custom_instance_transforms.glsl"
                in vec4 position;

                void main()
                {
                    gl_Position = dm_instance_world() * position;
                }
                """;
        ShaderDesc included = addAndBuildShaderDescs(
                new String[] {"/custom.vp", "/custom.fp"},
                new String[] {vertex, INSTANCE_FRAGMENT_SHADER}, "/custom.shbundle");
        assertTrue(included.hasVisibleInstanceProgram());
        assertEquals(MurmurHash.hash64("mtx_world"), included.getVisibleInstanceAttribute());

        String inline = vertex.replace("#include \"/custom_instance_transforms.glsl\"", helper);
        ShaderDesc inlined = addAndBuildShaderDescs(
                new String[] {"/inline.vp", "/inline.fp"},
                new String[] {inline, INSTANCE_FRAGMENT_SHADER}, "/inline.shbundle");
        assertTrue(inlined.hasVisibleInstanceProgram());
        assertEquals(included.getVisibleInstanceAttribute(), inlined.getVisibleInstanceAttribute());
        ShaderDesc variant = ShaderDesc.parseFrom(inlined.getVisibleInstanceProgram());
        assertEquals(2, variant.getReflection().getStorageBuffersCount());
    }

    // Including the helper is insufficient: absent, commented, inactive and
    // undefined opt-in macros must retain conventional matrix instancing.
    @Test
    public void testVisibleInstanceDefineMustBeActive() throws Exception {
        getProject().mount(new ClassLoaderResourceScanner());
        getProject().setOption("platform", "arm64-macos");
        String vertex = """
                #version 430
                #include "/builtins/materials/instance_transforms.glsl"
                in vec4 position;

                void main()
                {
                    gl_Position = dm_instance_world() * position;
                }
                """;
        String[] directives = {
            "",
            "// #define DM_USE_INSTANCE_TRANSFORM_BUFFER\n",
            "#if 0\n#define DM_USE_INSTANCE_TRANSFORM_BUFFER\n#endif\n",
            "#define DM_USE_INSTANCE_TRANSFORM_BUFFER\n#undef DM_USE_INSTANCE_TRANSFORM_BUFFER\n",
            "#define DM_USE_INSTANCE_TRANSFORM_BUFFER_OTHER\n"
        };
        for (int i = 0; i < directives.length; ++i) {
            String name = "/inactive_" + i;
            String source = vertex.replace("#version 430\n", "#version 430\n" + directives[i]);
            ShaderDesc desc = addAndBuildShaderDescs(
                    new String[] {name + ".vp", name + ".fp"},
                    new String[] {source, INSTANCE_FRAGMENT_SHADER}, name + ".shbundle");
            assertFalse(desc.hasVisibleInstanceProgram());
            assertEquals(0, desc.getReflection().getStorageBuffersCount());
            assertTrue(desc.getReflection().getInputsList().stream()
                    .anyMatch(input -> input.getName().equals("mtx_world")));
        }
    }

    // Opted-in Vulkan and WebGPU shaders use their native shader formats; Vulkan
    // companions must remain valid for the supported Vulkan 1.0 target.
    @Test
    public void testVisibleInstanceBackends() throws Exception {
        getProject().mount(new ClassLoaderResourceScanner());
        getProject().setOption("platform", "arm64-macos");
        String vertex = """
                #version 430
                #define DM_USE_INSTANCE_TRANSFORM_BUFFER
                #include "/builtins/materials/instance_transforms.glsl"
                in vec4 position;
                uniform Matrices
                {
                    mat4 view_proj;
                };

                void main()
                {
                    gl_Position = view_proj * dm_instance_world() * position;
                }
                """;
        IShaderCompiler.CompileOptions options = new IShaderCompiler.CompileOptions();
        options.forceIncludeShaderLanguages.add(ShaderDesc.Language.LANGUAGE_SPIRV);
        options.forceIncludeShaderLanguages.add(ShaderDesc.Language.LANGUAGE_WGSL);
        ShaderProgramBuilderBundle.ModuleBundle modules = createShaderModules(
                new String[] {"/visible_backends.vp", "/visible_backends.fp"}, options);
        ShaderDesc desc = addAndBuildShaderDescs(
                modules, new String[] {vertex, INSTANCE_FRAGMENT_SHADER}, "/visible_backends.shbundle");
        assertTrue(desc.hasVisibleInstanceProgram());
        ShaderDesc companion = ShaderDesc.parseFrom(desc.getVisibleInstanceProgram());
        checkOnlyExpectedLanguages(companion,
                ShaderDesc.Language.LANGUAGE_MSL_22, ShaderDesc.Language.LANGUAGE_SPIRV,
                ShaderDesc.Language.LANGUAGE_WGSL);
        assertEquals(6, companion.getShadersCount());
        assertEquals(2, companion.getReflection().getStorageBuffersCount());
        for (ShaderDesc.Shader shader : companion.getShadersList()) {
            if (shader.getLanguage() == ShaderDesc.Language.LANGUAGE_SPIRV) {
                Path input = Files.createTempFile("visible-instance", ".spv");
                Path output = Files.createTempFile("visible-instance-validated", ".spv");
                try {
                    Files.write(input, shader.getSource().toByteArray());
                    Exec.Result validation = Exec.execResult(Bob.getExe(Platform.getHostPlatform(), "spirv-opt"),
                            "--target-env=vulkan1.0", "--validate-after-all", "--compact-ids",
                            input.toString(), "-o", output.toString());
                    assertEquals(new String(validation.stdOutErr, StandardCharsets.UTF_8), 0, validation.ret);
                } finally {
                    Files.deleteIfExists(input);
                    Files.deleteIfExists(output);
                }
            }
        }
    }

    // Explicit visible-ID shaders preserve shared uniforms and texture bindings,
    // and cannot take descriptor set 3 when the material already uses it.
    @Test
    public void testVisibleInstanceResourceBindings() throws Exception {
        getProject().mount(new ClassLoaderResourceScanner());
        getProject().setOption("platform", "arm64-macos");
        String vertex = """
                #version 450
                #define DM_USE_INSTANCE_TRANSFORM_BUFFER
                #include "/builtins/materials/instance_transforms.glsl"
                layout(location = 0) in vec4 position;
                layout(set = 2, binding = 7) uniform Common
                {
                    mat4 view_proj;
                    vec4 tint;
                };
                layout(set = 0, binding = 4) uniform sampler2D vertex_image;
                layout(location = 0) out vec2 uv;
                void main()
                {
                    uv = position.xy;
                    gl_Position = view_proj * dm_instance_world() * position + texture(vertex_image, uv);
                }
                """;
        String fragment = """
                #version 450
                layout(location = 0) in vec2 uv;
                layout(location = 0) out vec4 color;
                layout(set = 1, binding = 3) uniform sampler2D image;
                layout(set = 2, binding = 7) uniform Common
                {
                    mat4 view_proj;
                    vec4 tint;
                };

                void main()
                {
                    color = texture(image, uv) * tint;
                }
                """;
        ShaderDesc desc = addAndBuildShaderDescs(
            new String[] {"/bindings.vp", "/bindings.fp"}, new String[] {vertex, fragment}, "/bindings.shbundle");
        assertTrue(desc.hasVisibleInstanceProgram());
        ShaderDesc variant = ShaderDesc.parseFrom(desc.getVisibleInstanceProgram());
        assertEquals(desc.getReflection().getUniformBuffersCount(), variant.getReflection().getUniformBuffersCount());
        for (int i = 0; i < desc.getReflection().getUniformBuffersCount(); ++i) {
            ShaderDesc.ResourceBinding original = desc.getReflection().getUniformBuffers(i);
            ShaderDesc.ResourceBinding companion = variant.getReflection().getUniformBuffers(i);
            assertEquals(
                original.toBuilder().setType(ShaderDesc.ResourceType.getDefaultInstance()).clearId().build(),
                companion.toBuilder().setType(ShaderDesc.ResourceType.getDefaultInstance()).clearId().build());
            assertEquals(
                desc.getReflection().getTypes(original.getType().getTypeIndex()),
                variant.getReflection().getTypes(companion.getType().getTypeIndex()));
        }
        assertEquals(desc.getReflection().getTexturesCount(), variant.getReflection().getTexturesCount());
        for (int i = 0; i < desc.getReflection().getTexturesCount(); ++i) {
            assertEquals(
                desc.getReflection().getTextures(i).toBuilder().clearId().build(),
                variant.getReflection().getTextures(i).toBuilder().clearId().build());
        }
        ShaderDesc fallback = addAndBuildShaderDescs(
            new String[] {"/reserved.vp", "/reserved.fp"},
            new String[] {vertex.replace("set = 2", "set = 3"), fragment.replace("set = 2", "set = 3")},
            "/reserved.shbundle");
        assertFalse(fallback.hasVisibleInstanceProgram());
    }

    public static final String vp =
            "attribute vec4 position; \n"
            + "varying vec4 fragColor; \n"
            + "uniform vec4 color; \n"
            + "void main(){ \n"
            + "fragColor = color;\n"
            + "gl_Position = position; \n"
            + "}\n";

    public static final String fp =
            "varying vec4 fragColor; \n"
            + "void main(){ \n"
            + "gl_FragColor = fragColor; \n"
            + "}\n";

    private static ShaderDesc.Language getPlatformGLSLLanguage() {
        return ShaderDesc.Language.LANGUAGE_GLSL_SM330;
    }

    private static ShaderDesc.Language getDefaultPlatformShaderLanguage() {
        Platform platform = Platform.getHostPlatform();
        if (platform == Platform.Arm64MacOS || platform == Platform.X86_64MacOS) {
            return ShaderDesc.Language.LANGUAGE_MSL_22;
        }
        if (platform == Platform.X86_64Win32) {
            return ShaderDesc.Language.LANGUAGE_HLSL_60;
        }
        return getPlatformGLSLLanguage();
    }

    private static int getPlatformGLSLVersion() {
        return 330;
    }

    private void checkExpectedLanguages(ShaderDesc shader, ShaderDesc.Language[] expectedLanguages) {
        for (ShaderDesc.Shader shaderDesc : shader.getShadersList()) {
            assertNotNull(shaderDesc.getSource());
        }

        for (ShaderDesc.Language expectedLanguage : expectedLanguages) {
            boolean found = false;
            for (ShaderDesc.Shader shaderDesc : shader.getShadersList()) {
                if (shaderDesc.getLanguage() == expectedLanguage) {
                    found = true;
                    break;
                }
            }
            assertTrue(found);
        }
    }

    private void checkOnlyExpectedLanguages(ShaderDesc shader, ShaderDesc.Language... expectedLanguages) {
        Set<ShaderDesc.Language> expected = new HashSet<>(Arrays.asList(expectedLanguages));

        Set<ShaderDesc.Language> actual = new HashSet<>();
        for (ShaderDesc.Shader shaderDesc : shader.getShadersList()) {
            assertNotNull(shaderDesc.getSource());
            actual.add(shaderDesc.getLanguage());
        }
        assertEquals(expected, actual);
    }

    private ShaderDesc buildShaderForPlatform(String platform, String architectures, String outputResource) throws Exception {
        getProject().setOption("platform", platform);
        if (architectures != null) {
            getProject().setOption("architectures", architectures);
        }
        return addAndBuildShaderDesc("/" + outputResource + ".fp", fp, "/" + outputResource + ".shbundle");
    }

    private Map<String, Object> platformSettings(Object... contextEntries) {
        Map<String, Object> context = new HashMap<>();
        for (int i = 0; i < contextEntries.length; i += 2) {
            context.put((String) contextEntries[i], contextEntries[i + 1]);
        }
        Map<String, Object> settings = new HashMap<>();
        settings.put("context", context);
        return settings;
    }

    private ShaderDesc compileShaderForPlatform(Platform platform, String shaderAdapters, String outputResource) throws Exception {
        return compileShaderWithCompiler(getProject().getShaderCompiler(platform), shaderAdapters, outputResource);
    }

    // Verifies all built-in font variants compile for WebGPU with per-vertex gradient branches
    // and retain the metadata texture in both stages, including legacy vertex color evaluation.
    @Test
    public void testBuiltinFontEffectsWebGPU() throws Exception {
        getProject().mount(new ClassLoaderResourceScanner());
        String[][] shaderPairs = {
            {"font.vp", "font.fp"},
            {"font.vp", "font-singlelayer.fp"},
            {"font-fnt.vp", "font-fnt.fp"},
            {"font-df.vp", "font-df.fp"},
            {"font-df.vp", "font-df-singlelayer.fp"},
            {"font-df.vp", "font-df-ms.fp"},
            {"font-df.vp", "font-df-ms-singlelayer.fp"}
        };
        IShaderCompiler.CompileOptions options = new IShaderCompiler.CompileOptions();
        options.shaderAdapters = "webgpu";
        IShaderCompiler compiler = getProject().getShaderCompiler(Platform.getHostPlatform());
        for (String[] pair : shaderPairs) {
            ArrayList<ShaderCompilePipeline.ShaderModuleDesc> modules = new ArrayList<>();
            for (int stage = 0; stage < pair.length; ++stage) {
                String path = "/builtins/fonts/" + pair[stage];
                String source = new String(getProject().getResource(path).getContent(), StandardCharsets.UTF_8);
                ShaderCompilePipeline.ShaderModuleDesc module = new ShaderCompilePipeline.ShaderModuleDesc();
                module.type = stage == 0 ? ShaderDesc.ShaderType.SHADER_TYPE_VERTEX : ShaderDesc.ShaderType.SHADER_TYPE_FRAGMENT;
                module.resourcePath = path;
                module.source = new ShaderPreprocessor(getProject(), path, source, null).getCompiledSource();
                modules.add(module);
            }
            ShaderDesc shader = ShaderProgramBuilder.buildResultsToShaderDescBuildResults(
                    compiler.compile(modules, "/font_effects_" + pair[1] + ".spc", options)).shaderDesc;
            checkOnlyExpectedLanguages(shader, ShaderDesc.Language.LANGUAGE_WGSL);
            assertEquals(pair[1], 2, shader.getShadersCount());
            ShaderDesc.ResourceBinding effects = shader.getReflection().getTexturesList().stream()
                        .filter(binding -> binding.getName().equals("font_effects"))
                        .findFirst().orElse(null);
            assertNotNull(pair[1], effects);
            int bothStages = Shaderc.ShaderStage.SHADER_STAGE_VERTEX.getValue() | Shaderc.ShaderStage.SHADER_STAGE_FRAGMENT.getValue();
            assertEquals(pair[1], bothStages, effects.getStageFlags());
        }
    }

    private static ShaderCompilePipeline.ShaderModuleDesc makeShaderModule(ShaderDesc.ShaderType type, String resourcePath, String source) {
        ShaderCompilePipeline.ShaderModuleDesc module = new ShaderCompilePipeline.ShaderModuleDesc();
        module.type = type;
        module.resourcePath = resourcePath;
        module.source = source;
        return module;
    }

    private static ArrayList<ShaderCompilePipeline.ShaderModuleDesc> makeStageOrderModules(String vsSource, String fsSource, boolean vertexFirst) {
        ShaderCompilePipeline.ShaderModuleDesc vs = makeShaderModule(ShaderDesc.ShaderType.SHADER_TYPE_VERTEX, "/stage_order.vp", vsSource);
        ShaderCompilePipeline.ShaderModuleDesc fs = makeShaderModule(ShaderDesc.ShaderType.SHADER_TYPE_FRAGMENT, "/stage_order.fp", fsSource);
        return vertexFirst ? new ArrayList<>(Arrays.asList(vs, fs)) : new ArrayList<>(Arrays.asList(fs, vs));
    }

    private static List<String> getReflectedTextureNames(ShaderDesc.ShaderReflection reflection) {
        List<String> names = new ArrayList<>();
        for (ShaderDesc.ResourceBinding binding : reflection.getTexturesList()) {
            names.add(binding.getName());
        }
        return names;
    }

    // Verifies that Bob and editor builds merge the program reflection in a fixed stage order, vertex before fragment,
    // whatever order the modules are passed in. Guards against collecting the stages from a HashMap,
    // which made the .spc reflection order differ between runs of the same project.
    @Test
    public void testMergedReflectionStageOrder() throws Exception {
        String vs_src =
                "#version 140\n"
                + "in vec4 position;\n"
                + "uniform sampler2D vertex_texture;\n"
                + "void main()\n"
                + "{\n"
                + "    gl_Position = position + textureLod(vertex_texture, vec2(0.0), 0.0);\n"
                + "}\n";
        String fs_src =
                "#version 140\n"
                + "out vec4 color_out;\n"
                + "uniform sampler2D fragment_texture;\n"
                + "void main()\n"
                + "{\n"
                + "    color_out = texture(fragment_texture, vec2(0.0));\n"
                + "}\n";
        List<String> expectedTextures = Arrays.asList("vertex_texture", "fragment_texture");

        IShaderCompiler compiler = getProject().getShaderCompiler(Platform.getHostPlatform());
        IShaderCompiler.CompileOptions compileOptions = new IShaderCompiler.CompileOptions();
        compileOptions.shaderAdapters = "vulkan";

        ShaderDesc.ShaderReflection firstReflection = null;
        for (boolean vertexFirst : new boolean[] { true, false }) {
            ArrayList<ShaderCompilePipeline.ShaderModuleDesc> modules = makeStageOrderModules(vs_src, fs_src, vertexFirst);
            ShaderDesc.ShaderReflection reflection = ShaderProgramBuilder.buildResultsToShaderDescBuildResults(
                    compiler.compile(modules, "/stage_order.spc", compileOptions)).shaderDesc.getReflection();
            assertEquals(expectedTextures, getReflectedTextureNames(reflection));
            if (firstReflection == null) {
                firstReflection = reflection;
            }
            assertEquals(firstReflection, reflection);

            ShaderCompilePipeline.ShaderModuleDesc[] editorModules = makeStageOrderModules(vs_src, fs_src, vertexFirst)
                        .toArray(new ShaderCompilePipeline.ShaderModuleDesc[0]);
            ShaderProgramBuilder.ShaderDescBuildResult editorResult = ShaderProgramBuilderEditor.makeShaderDescWithVariants(
                    "/stage_order.spc", editorModules, new ShaderDesc.Language[] { ShaderDesc.Language.LANGUAGE_GLSL_SM330 }, 0,
                    Shaderc.ShaderPrecision.SHADER_PRECISION_MEDIUMP, Shaderc.ShaderPrecision.SHADER_PRECISION_HIGHP);
            assertNotNull(Arrays.toString(editorResult.buildWarnings), editorResult.shaderDesc);
            assertEquals(expectedTextures, getReflectedTextureNames(editorResult.shaderDesc.getReflection()));
        }
    }

    private ShaderDesc compileShaderWithCompiler(IShaderCompiler shaderCompiler, String shaderAdapters, String outputResource) throws Exception {
        return compileShaderWithCompiler(shaderCompiler, shaderAdapters, outputResource, fp);
    }

    private ShaderDesc compileShaderWithCompiler(IShaderCompiler shaderCompiler, String shaderAdapters, String outputResource, String source) throws Exception {
        IShaderCompiler.CompileOptions compileOptions = new IShaderCompiler.CompileOptions();
        compileOptions.shaderAdapters = shaderAdapters;

        ArrayList<ShaderCompilePipeline.ShaderModuleDesc> shaderModules = new ArrayList<>();
        ShaderCompilePipeline.ShaderModuleDesc shaderModule = new ShaderCompilePipeline.ShaderModuleDesc();
        shaderModule.type = ShaderDesc.ShaderType.SHADER_TYPE_FRAGMENT;
        shaderModule.source = source;
        shaderModule.resourcePath = "/" + outputResource + ".fp";
        shaderModules.add(shaderModule);

        ShaderProgramBuilder.ShaderCompileResult compileResult = shaderCompiler.compile(shaderModules, "/" + outputResource + ".spc", compileOptions);
        return ShaderProgramBuilder.buildResultsToShaderDescBuildResults(compileResult).shaderDesc;
    }

    private void doTest(ShaderDesc.Language[] expectedLanguages, String outputResource) throws Exception {
        // Test GL vp
        ShaderDesc shader = addAndBuildShaderDesc("/test_shader.vp", vp, outputResource);
        checkExpectedLanguages(shader, expectedLanguages);

        // Test GL fp
        shader = addAndBuildShaderDesc("/test_shader.fp", fp, outputResource);
        checkExpectedLanguages(shader, expectedLanguages);
    }

    private void doTestEs3(ShaderDesc.Language[] expectedLanguagesES3, String outputResource) throws Exception {
        String vpEs3 = "#version 310 es \n"
                + "in vec4 position; \n"
                + "out vec4 fragColor; \n"
                + "uniform NonOpaqueBlock { vec4 color; }; \n"
                + "void main(){ \n"
                + "   fragColor   = color;\n"
                + "   gl_Position = position; \n"
                + "}\n";
        ShaderDesc shader = addAndBuildShaderDesc("/test_shader.vp", vpEs3, outputResource);
        checkExpectedLanguages(shader, expectedLanguagesES3);

        String fpEs3 = "#version 310 es \n"
                + "precision mediump float; \n"
                + "in vec4 fragColor; \n"
                + "out vec4 FragColorOut; \n"
                + "void main(){ \n"
                + "   FragColorOut = fragColor; \n"
                + "}\n";
        shader = addAndBuildShaderDesc("/test_shader.fp", fpEs3, outputResource);
        checkExpectedLanguages(shader, expectedLanguagesES3);
    }

    /**
     * Verifies that Bob stores the original project-relative vertex, fragment,
     * and compute source paths in ShaderDesc. Runtime diagnostics need these
     * fields to identify the source shader instead of reporting only the .spc.
     */
    @Test
    public void testShaderSourcePathsAreStoredInShaderDesc() throws Exception {
        ShaderDesc graphicsShader = addAndBuildShaderDescs(
                new String[] {"/materials/source_paths.vp", "/materials/source_paths.fp"},
                new String[] {vp, fp},
                "/materials/source_paths.shbundle");

        assertEquals("/materials/source_paths.vp", graphicsShader.getVertexProgram());
        assertEquals("/materials/source_paths.fp", graphicsShader.getFragmentProgram());
        assertFalse(graphicsShader.hasComputeProgram());

        String computeSource =
                "layout (local_size_x = 1, local_size_y = 1, local_size_z = 1) in;\n"
                + "void main() {}";
        ShaderDesc computeShader = addAndBuildShaderDesc(
                "/materials/source_paths.cp", computeSource, "/materials/source_paths_compute.shbundle");

        assertEquals("/materials/source_paths.cp", computeShader.getComputeProgram());
        assertFalse(computeShader.hasVertexProgram());
        assertFalse(computeShader.hasFragmentProgram());
    }

    /**
     * Verifies that converting a mixed legacy/new shader pipeline retains both
     * original source paths. The legacy transformation creates replacement
     * module descriptors and must not discard the diagnostic identity metadata.
     */
    @Test
    public void testMixedLegacyShaderSourcePathsArePreserved() throws Exception {
        String newVertexShader =
                "#version 140\n"
                + "in vec4 position;\n"
                + "out vec4 fragColor;\n"
                + "void main() {\n"
                + "    fragColor = vec4(1.0);\n"
                + "    gl_Position = position;\n"
                + "}\n";

        ShaderDesc shader = addAndBuildShaderDescs(
                new String[] {"/materials/mixed_pipeline.vp", "/materials/mixed_pipeline.fp"},
                new String[] {newVertexShader, fp},
                "/materials/mixed_pipeline.shbundle");

        assertEquals("/materials/mixed_pipeline.vp", shader.getVertexProgram());
        assertEquals("/materials/mixed_pipeline.fp", shader.getFragmentProgram());
    }

    /**
     * Verifies that ShaderDesc data created before source-path metadata was
     * introduced still deserializes normally. The new optional fields must keep
     * existing .spc resources backward compatible.
     */
    @Test
    public void testShaderDescWithoutSourcePathsStillLoads() throws Exception {
        ShaderDesc original = ShaderDesc.newBuilder()
            .addShaders(ShaderDesc.Shader.newBuilder()
                .setShaderType(ShaderDesc.ShaderType.SHADER_TYPE_FRAGMENT)
                .setLanguage(ShaderDesc.Language.LANGUAGE_GLSL_SM330)
                .setSource(com.google.protobuf.ByteString.copyFromUtf8(fp)))
            .build();

        ShaderDesc loaded = ShaderDesc.parseFrom(original.toByteArray());
        assertEquals(1, loaded.getShadersCount());
        assertFalse(loaded.hasVertexProgram());
        assertFalse(loaded.hasFragmentProgram());
        assertFalse(loaded.hasComputeProgram());
    }

    private static void debugPrintResourceList(String label, List<ShaderDesc.ResourceBinding> lst) {
        System.out.println(label);

        for (ShaderDesc.ResourceBinding r : lst) {
            System.out.println("Resource");
            System.out.println("  name: " + r.getName());
            System.out.println("  hash: " + r.getNameHash());
            System.out.println("  set: " + r.getSet());
            System.out.println("  binding: " + r.getBinding());

            ShaderDesc.ResourceType resourceType = r.getType();
            if (resourceType.hasShaderType()) {
                System.out.println("   type: " + resourceType.getShaderType());
            } else {
                System.out.println("   type: " + resourceType.getTypeIndex());
            }
        }
    }

    private static void debugPrintShaderReflection(String label, ShaderDesc.ShaderReflection r) {
        // Remove for debugging:
        boolean debugPrintReflectionEnabled = false;
        if (!debugPrintReflectionEnabled) {
            return;
        }

        System.out.println("debugPrintShaderReflection: " + label);

        debugPrintResourceList("UBOs", r.getUniformBuffersList());
        debugPrintResourceList("SSBOs", r.getStorageBuffersList());
        debugPrintResourceList("Textures", r.getTexturesList());

        for (ShaderDesc.ResourceTypeInfo t : r.getTypesList()) {
            System.out.println("Type");
            System.out.println(" name: " + t.getName());
            System.out.println(" hash: " + t.getNameHash());

            for (ShaderDesc.ResourceMember m : t.getMembersList()) {
                System.out.println(" Members:");
                System.out.println("   name: " + m.getName());
                System.out.println("   hash: " + m.getNameHash());
                System.out.println("   count: " + m.getElementCount());

                ShaderDesc.ResourceType resourceType = m.getType();
                if (resourceType.hasShaderType()) {
                    System.out.println("   type: " + resourceType.getShaderType());
                } else {
                    System.out.println("   type: " + resourceType.getTypeIndex());
                }
            }
        }
    }

    private static void validateResourceBindingWithKnownType(ShaderDesc.ResourceBinding binding, String expectedName, ShaderDesc.ShaderDataType expectedDataType) {
        assertEquals(expectedName, binding.getName());
        ShaderDesc.ShaderDataType bindingType = binding.getType().getShaderType();
        assertEquals(expectedDataType, bindingType);
    }

    @Test
    public void testShaderReflection() throws Exception {
        getProject().getProjectProperties().putBooleanValue("shader", "output_spirv", true);

        {
            String fs_src =
                    "struct Light \n"
                    + "{ \n"
                    + "    int type; \n"
                    + "    vec3 position; \n"
                    + "    vec4 color; \n"
                    + "}; \n"
                    + "uniform Light u_lights[4];\n"
                    + "void main() \n"
                    + "{ \n"
                    + "    gl_FragColor = u_lights[0].color + u_lights[3].color; \n"
                    + "} \n";

            ShaderDesc shaderDesc = addAndBuildShaderDesc("/reflection_0.fp", fs_src, "/reflection_0.shbundle");

            assertTrue(shaderDesc.getShadersCount() > 0);
            ShaderDesc.Shader shader = getShaderByLanguage(shaderDesc, ShaderDesc.Language.LANGUAGE_SPIRV);
            assertNotNull(shader);

            ShaderDesc.ShaderReflection r = shaderDesc.getReflection();
            assertEquals(1, r.getUniformBuffersCount());

            debugPrintShaderReflection("Reflection Test 0", r);

            // Note: When we don't specify a version and the uniforms are not packed in constant buffers,
            //       we wrap them around generated uniform buffers, which requires us to dig out the type information like this:
            ShaderDesc.ResourceBinding binding_test = r.getUniformBuffers(0);
            ShaderDesc.ResourceTypeInfo binding_type = r.getTypes(binding_test.getType().getTypeIndex());
            ShaderDesc.ResourceMember binding_type_member = binding_type.getMembers(0);
            assertEquals("u_lights", binding_type_member.getName());

            ShaderDesc.ResourceTypeInfo lights_binding_type = r.getTypes(binding_type_member.getType().getTypeIndex());

            assertEquals("Light", lights_binding_type.getName());
            assertEquals(3, lights_binding_type.getMembersCount());

            ShaderDesc.ResourceMember light_member_type = lights_binding_type.getMembers(0);
            ShaderDesc.ResourceMember light_member_pos = lights_binding_type.getMembers(1);
            ShaderDesc.ResourceMember light_member_color = lights_binding_type.getMembers(2);

            assertEquals("type", light_member_type.getName());
            assertEquals(ShaderDesc.ShaderDataType.SHADER_TYPE_INT, light_member_type.getType().getShaderType());
            assertEquals("position", light_member_pos.getName());
            assertEquals(ShaderDesc.ShaderDataType.SHADER_TYPE_VEC3, light_member_pos.getType().getShaderType());
            assertEquals("color", light_member_color.getName());
            assertEquals(ShaderDesc.ShaderDataType.SHADER_TYPE_VEC4, light_member_color.getType().getShaderType());
        }

        {
            String fs_src =
                    "#version 430 \n"
                    + "struct Data \n"
                    + "{ \n"
                    + "    vec4 member1; \n"
                    + "}; \n"
                    + "readonly buffer Test \n"
                    + "{ \n"
                    + "    Data my_data_one; \n"
                    + "    Data my_data_two[]; \n"
                    + "}; \n"
                    + "out vec4 color_out; \n"
                    + "void main() \n"
                    + "{ \n"
                    + "    color_out = my_data_one.member1 + my_data_two[0].member1; \n"
                    + "} \n";

            ShaderDesc shaderDesc = addAndBuildShaderDesc("/reflection_1.fp", fs_src, "/reflection_1.shbundle");

            assertTrue(shaderDesc.getShadersCount() > 0);
            ShaderDesc.Shader shader = getShaderByLanguage(shaderDesc, ShaderDesc.Language.LANGUAGE_SPIRV);
            assertNotNull(shader);

            ShaderDesc.ShaderReflection r = shaderDesc.getReflection();
            debugPrintShaderReflection("Reflection Test 1", r);

            assertEquals(1, r.getStorageBuffersCount());
            ShaderDesc.ResourceBinding binding_test = r.getStorageBuffers(0);
            assertEquals("Test", binding_test.getName());
            assertEquals(Shaderc.ShaderResourceAccess.SHADER_RESOURCE_ACCESS_READ.getValue(), binding_test.getResourceAccessFlags());

            ShaderDesc.ResourceTypeInfo binding_type = r.getTypes(binding_test.getType().getTypeIndex());
            assertEquals("Test", binding_type.getName());
        }

        {
            String fs_src =
                    "#version 430 \n"
                    + "struct Data \n"
                    + "{ \n"
                    + "    vec4 member1; \n"
                    + "}; \n"
                    + "buffer Test \n"
                    + "{ \n"
                    + "    Data my_data_one; \n"
                    + "    Data my_data_two[]; \n"
                    + "}; \n"
                    + "out vec4 color_out; \n"
                    + "void main() \n"
                    + "{ \n"
                    + "    my_data_one.member1 = vec4(1.0); \n"
                    + "    color_out = my_data_one.member1 + my_data_two[0].member1; \n"
                    + "} \n";

            ShaderDesc shaderDesc = addAndBuildShaderDesc("/reflection_writable_ssbo.fp", fs_src, "/reflection_writable_ssbo.shbundle");

            ShaderDesc.ShaderReflection r = shaderDesc.getReflection();
            assertEquals(1, r.getStorageBuffersCount());
            assertEquals(Shaderc.ShaderResourceAccess.SHADER_RESOURCE_ACCESS_READ.getValue()
                    | Shaderc.ShaderResourceAccess.SHADER_RESOURCE_ACCESS_WRITE.getValue(),
                    r.getStorageBuffers(0).getResourceAccessFlags());
        }

        {
            String fs_src =
                    "#version 430 \n"
                    + "writeonly buffer Test \n"
                    + "{ \n"
                    + "    vec4 value; \n"
                    + "}; \n"
                    + "out vec4 color_out; \n"
                    + "void main() \n"
                    + "{ \n"
                    + "    value = vec4(1.0); \n"
                    + "    color_out = vec4(1.0); \n"
                    + "} \n";

            ShaderDesc shaderDesc = addAndBuildShaderDesc("/reflection_writeonly_ssbo.fp", fs_src, "/reflection_writeonly_ssbo.shbundle");

            ShaderDesc.ShaderReflection r = shaderDesc.getReflection();
            assertEquals(1, r.getStorageBuffersCount());
            assertEquals(Shaderc.ShaderResourceAccess.SHADER_RESOURCE_ACCESS_WRITE.getValue(),
                    r.getStorageBuffers(0).getResourceAccessFlags());
        }

        // Shared shader for split/non-split sampler tests:
        String fs_sampler_type_src =
                "#version 430\n"
                + "uniform sampler2D sampler_2d;\n"
                + "uniform sampler2DArray sampler_2d_array;\n"
                + "uniform samplerCube sampler_cube;\n"
                +// TODO:
                 //"uniform samplerBuffer sampler_buffer;\n" +
                "uniform texture2D texture_2d;\n"
                + "uniform utexture2D utexture_2d;\n"
                + "uniform layout(rgba8ui) uimage2D uimage_2d;\n"
                + "uniform layout(rgba32f) image2D image_2d;\n"
                + "uniform sampler sampler_name;\n"
                + "out vec4 color_out;\n"
                + "void main()\n"
                + "{\n"
                + "   color_out  = vec4(0.0);\n"
                + "   color_out += texture(sampler_2d, vec2(0.0));\n"
                + "   color_out += texture(sampler_2d_array, vec3(0.0));\n"
                + "   color_out += texture(sampler_cube, vec3(0.0));\n"
                +// TODO:
                 //"   color_out += texelFetch(sampler_buffer, 0);\n" +
                "   color_out += texture(sampler2D(texture_2d, sampler_name), vec2(0.0));\n"
                + "   color_out += texture(usampler2D(utexture_2d, sampler_name), vec2(0));\n"
                + "   color_out += imageLoad(uimage_2d, ivec2(0));\n"
                + "   color_out += imageLoad(image_2d, ivec2(0));\n"
                + "}\n";


        // Test non-split samplers
        {
            ShaderDesc shaderDesc = addAndBuildShaderDesc("/reflection_2.fp", fs_sampler_type_src, "/reflection_2.shbundle");

            assertTrue(shaderDesc.getShadersCount() > 0);
            ShaderDesc.Shader shader = getShaderByLanguage(shaderDesc, ShaderDesc.Language.LANGUAGE_SPIRV);
            assertNotNull(shader);

            ShaderDesc.ShaderReflection r = shaderDesc.getReflection();
            debugPrintShaderReflection("Reflection Test 2", r);

            // 8 texture units (no split samplers)
            assertEquals(8, r.getTexturesCount());
            validateResourceBindingWithKnownType(r.getTextures(0), "sampler_2d", ShaderDesc.ShaderDataType.SHADER_TYPE_SAMPLER2D);
            validateResourceBindingWithKnownType(r.getTextures(1), "sampler_2d_array", ShaderDesc.ShaderDataType.SHADER_TYPE_SAMPLER2D_ARRAY);
            validateResourceBindingWithKnownType(r.getTextures(2), "sampler_cube", ShaderDesc.ShaderDataType.SHADER_TYPE_SAMPLER_CUBE);

            //TODO:
            //validateResourceBindingWithKnownType(shader.getTextures(2), "sampler_buffer",   ShaderDesc.ShaderDataType.SHADER_TYPE_SAMPLER_);
            validateResourceBindingWithKnownType(r.getTextures(3), "texture_2d", ShaderDesc.ShaderDataType.SHADER_TYPE_TEXTURE2D);
            validateResourceBindingWithKnownType(r.getTextures(4), "utexture_2d", ShaderDesc.ShaderDataType.SHADER_TYPE_UTEXTURE2D);
            validateResourceBindingWithKnownType(r.getTextures(5), "uimage_2d", ShaderDesc.ShaderDataType.SHADER_TYPE_UIMAGE2D);
            validateResourceBindingWithKnownType(r.getTextures(6), "image_2d", ShaderDesc.ShaderDataType.SHADER_TYPE_IMAGE2D);
            validateResourceBindingWithKnownType(r.getTextures(7), "sampler_name", ShaderDesc.ShaderDataType.SHADER_TYPE_SAMPLER);

            // The non-constructed sampler shouldn't have any reference to a texture
            assertFalse(r.getTextures(7).hasSamplerTextureIndex());
        }

        // Note that we rely on using "output_wgsl" here to make sure the samplers are split,
        // but since we only build shaders for the host platform no actual WGSL shaders will be built!
        IShaderCompiler.CompileOptions compileOptions = new IShaderCompiler.CompileOptions();
        compileOptions.forceSplitSamplers = true;

        ShaderProgramBuilderBundle.ModuleBundle modules = createShaderModules(new String[] {"/reflection_3.fp"}, compileOptions);
        ShaderDesc shaderDesc = addAndBuildShaderDescs(modules, new String[] {fs_sampler_type_src}, "/reflection_3.shbundle");

        assertTrue(shaderDesc.getShadersCount() > 0);
        assertNotNull(getShaderByLanguage(shaderDesc, ShaderDesc.Language.LANGUAGE_SPIRV));

        ShaderDesc.ShaderReflection r = shaderDesc.getReflection();
        debugPrintShaderReflection("Reflection Test 3 - Split texture/samplers", r);

        // 8 texture units + 3 samplers
        assertEquals(11, r.getTexturesCount());
        validateResourceBindingWithKnownType(r.getTextures(0), "sampler_2d", ShaderDesc.ShaderDataType.SHADER_TYPE_TEXTURE2D);
        validateResourceBindingWithKnownType(r.getTextures(1), "sampler_2d_separated", ShaderDesc.ShaderDataType.SHADER_TYPE_SAMPLER);
        validateResourceBindingWithKnownType(r.getTextures(2), "sampler_2d_array", ShaderDesc.ShaderDataType.SHADER_TYPE_TEXTURE2D_ARRAY);
        validateResourceBindingWithKnownType(r.getTextures(3), "sampler_2d_array_separated", ShaderDesc.ShaderDataType.SHADER_TYPE_SAMPLER);
        validateResourceBindingWithKnownType(r.getTextures(4), "sampler_cube", ShaderDesc.ShaderDataType.SHADER_TYPE_TEXTURE_CUBE);
        validateResourceBindingWithKnownType(r.getTextures(5), "sampler_cube_separated", ShaderDesc.ShaderDataType.SHADER_TYPE_SAMPLER);

        // Test that the constructed samplers have a valid connection to it's texture unit
        assertTrue(r.getTextures(1).hasSamplerTextureIndex());
        assertEquals(0, r.getTextures(1).getSamplerTextureIndex());
        assertTrue(r.getTextures(3).hasSamplerTextureIndex());
        assertEquals(2, r.getTextures(3).getSamplerTextureIndex());
        assertTrue(r.getTextures(5).hasSamplerTextureIndex());
        assertEquals(4, r.getTextures(5).getSamplerTextureIndex());

        //TODO:
        //validateResourceBindingWithKnownType(shader.getTextures(2), "sampler_buffer",   ShaderDesc.ShaderDataType.SHADER_TYPE_SAMPLER_);
        validateResourceBindingWithKnownType(r.getTextures(6), "texture_2d", ShaderDesc.ShaderDataType.SHADER_TYPE_TEXTURE2D);
        validateResourceBindingWithKnownType(r.getTextures(7), "utexture_2d", ShaderDesc.ShaderDataType.SHADER_TYPE_UTEXTURE2D);
        validateResourceBindingWithKnownType(r.getTextures(8), "uimage_2d", ShaderDesc.ShaderDataType.SHADER_TYPE_UIMAGE2D);
        validateResourceBindingWithKnownType(r.getTextures(9), "image_2d", ShaderDesc.ShaderDataType.SHADER_TYPE_IMAGE2D);
        validateResourceBindingWithKnownType(r.getTextures(10), "sampler_name", ShaderDesc.ShaderDataType.SHADER_TYPE_SAMPLER);

        // The non-constructed sampler shouldn't have any reference to a texture
        assertFalse(r.getTextures(10).hasSamplerTextureIndex());
    }

    // Verifies that split samplers in a vertex and fragment program reference their own texture in the merged reflection.
    // Guards against fragment sampler indices that ignored the vertex textures before them, which paired tex0 with pose_matrix_cache.
    @Test
    public void testSplitSamplerIndicesAcrossStages() throws Exception {
        String vs_src =
                "#version 140\n"
                + "in vec4 position;\n"
                + "out vec2 var_texcoord0;\n"
                + "uniform sampler2D pose_matrix_cache;\n"
                + "uniform sampler2D effects;\n"
                + "void main()\n"
                + "{\n"
                + "    var_texcoord0 = position.xy;\n"
                + "    gl_Position = position + textureLod(pose_matrix_cache, vec2(0.0), 0.0) + textureLod(effects, vec2(0.0), 0.0);\n"
                + "}\n";
        String fs_src =
                "#version 140\n"
                + "in vec2 var_texcoord0;\n"
                + "out vec4 color_out;\n"
                + "uniform sampler2D effects;\n"
                + "uniform sampler2D tex0;\n"
                + "void main()\n"
                + "{\n"
                + "    color_out = texture(tex0, var_texcoord0) + texture(effects, var_texcoord0);\n"
                + "}\n";

        IShaderCompiler.CompileOptions compileOptions = new IShaderCompiler.CompileOptions();
        compileOptions.forceSplitSamplers = true;
        ShaderProgramBuilderBundle.ModuleBundle modules = createShaderModules(
                new String[] {"/split_sampler_stages.vp", "/split_sampler_stages.fp"}, compileOptions);
        ShaderDesc shaderDesc = addAndBuildShaderDescs(modules, new String[] {vs_src, fs_src}, "/split_sampler_stages.shbundle");

        ShaderDesc.ShaderReflection r = shaderDesc.getReflection();
        debugPrintShaderReflection("Split samplers across stages", r);
        assertSplitSamplersReferenceOwnTextures(r, "pose_matrix_cache_separated", "effects_separated", "tex0_separated");
    }

    // Verifies that a fragment sampler is resolved when Bob merged its texture into the vertex stage, which uses texelFetch and has no sampler.
    // Guards against resolving sampler indices per stage, which left shared_image_separated without an index, so adapters read index 0 (other).
    @Test
    public void testSplitSamplerOfTextureMergedIntoOtherStage() throws Exception {
        String vs_src =
                "#version 140\n"
                + "#extension GL_EXT_samplerless_texture_functions : require\n"
                + "in vec4 position;\n"
                + "out vec2 var_texcoord0;\n"
                + "uniform sampler2D other;\n"
                + "uniform sampler2D shared_image;\n"
                + "void main()\n"
                + "{\n"
                + "    var_texcoord0 = position.xy;\n"
                + "    gl_Position = position + textureLod(other, vec2(0.0), 0.0) + texelFetch(shared_image, ivec2(0), 0);\n"
                + "}\n";
        String fs_src =
                "#version 140\n"
                + "in vec2 var_texcoord0;\n"
                + "out vec4 color_out;\n"
                + "uniform sampler2D shared_image;\n"
                + "void main()\n"
                + "{\n"
                + "    color_out = texture(shared_image, var_texcoord0);\n"
                + "}\n";

        IShaderCompiler.CompileOptions compileOptions = new IShaderCompiler.CompileOptions();
        compileOptions.forceSplitSamplers = true;
        ShaderProgramBuilderBundle.ModuleBundle modules = createShaderModules(
                new String[] {"/split_sampler_merged.vp", "/split_sampler_merged.fp"}, compileOptions);
        ShaderDesc shaderDesc = addAndBuildShaderDescs(modules, new String[] {vs_src, fs_src}, "/split_sampler_merged.shbundle");

        ShaderDesc.ShaderReflection r = shaderDesc.getReflection();
        debugPrintShaderReflection("Split sampler of a merged texture", r);
        assertSplitSamplersReferenceOwnTextures(r, "other_separated", "shared_image_separated");
    }

    // Verifies that in legacy shaders, where Bob doesn't merge a texture used by both stages, each split sampler references its own stage's texture.
    // Guards against resolving samplers by name over the merged list only, which paired the fragment tex_separated with the vertex tex.
    @Test
    public void testSplitSamplerIndicesInUnmergedLegacyStages() throws Exception {
        String vs_src =
                "attribute vec4 position;\n"
                + "varying vec2 var_texcoord0;\n"
                + "uniform sampler2D tex;\n"
                + "void main()\n"
                + "{\n"
                + "    var_texcoord0 = position.xy;\n"
                + "    gl_Position = position + texture2D(tex, vec2(0.0));\n"
                + "}\n";
        String fs_src =
                "varying vec2 var_texcoord0;\n"
                + "uniform sampler2D tex;\n"
                + "void main()\n"
                + "{\n"
                + "    gl_FragColor = texture2D(tex, var_texcoord0);\n"
                + "}\n";

        IShaderCompiler.CompileOptions compileOptions = new IShaderCompiler.CompileOptions();
        compileOptions.forceSplitSamplers = true;
        ShaderProgramBuilderBundle.ModuleBundle modules = createShaderModules(
                new String[] {"/split_sampler_legacy.vp", "/split_sampler_legacy.fp"}, compileOptions);
        ShaderDesc shaderDesc = addAndBuildShaderDescs(modules, new String[] {vs_src, fs_src}, "/split_sampler_legacy.shbundle");

        ShaderDesc.ShaderReflection r = shaderDesc.getReflection();
        debugPrintShaderReflection("Split samplers in unmerged legacy stages", r);

        int samplerCount = 0;
        for (ShaderDesc.ResourceBinding binding : r.getTexturesList()) {
            if (!binding.getName().equals("tex_separated")) {
                continue;
            }
            assertTrue(binding.hasSamplerTextureIndex());
            ShaderDesc.ResourceBinding texture = r.getTextures(binding.getSamplerTextureIndex());
            assertEquals("tex", texture.getName());
            assertEquals("stage flags of the texture paired with tex_separated", binding.getStageFlags(), texture.getStageFlags());
            samplerCount++;
        }
        assertEquals(2, samplerCount);
    }

    private static void assertSplitSamplersReferenceOwnTextures(ShaderDesc.ShaderReflection r, String... expectedSamplers) {
        Set<String> resolvedSamplers = new HashSet<>();
        for (ShaderDesc.ResourceBinding binding : r.getTexturesList()) {
            if (!binding.hasSamplerTextureIndex()) {
                continue;
            }
            int textureIndex = binding.getSamplerTextureIndex();
            assertTrue(binding.getName(), textureIndex < r.getTexturesCount());
            ShaderDesc.ResourceBinding texture = r.getTextures(textureIndex);
            assertEquals(texture.getName() + "_separated", binding.getName());
            resolvedSamplers.add(binding.getName());
        }

        assertEquals(new HashSet<>(Arrays.asList(expectedSamplers)), resolvedSamplers);
    }

    @Test
    public void testShaderPrograms() throws Exception {
        ShaderDesc.Language[] expectedLanguages = new ShaderDesc.Language[] { getDefaultPlatformShaderLanguage() };

        doTest(expectedLanguages, "/test_shader.shbundle");
        doTestEs3(expectedLanguages, "/test_shader_es3.shbundle");

        expectedLanguages = new ShaderDesc.Language[] { getPlatformGLSLLanguage(), ShaderDesc.Language.LANGUAGE_SPIRV };

        getProject().getProjectProperties().putBooleanValue("shader", "output_glsl", true);
        getProject().getProjectProperties().putBooleanValue("shader", "output_spirv", true);
        doTest(expectedLanguages, "/test_shader_secondary.shbundle");
        doTestEs3(expectedLanguages, "/test_shader_secondary_es3.shbundle");
    }

    @Test
    public void testDefaultShaderLanguagesForPlatforms() throws Exception {
        Object[][] platformLanguages = new Object[][] {
            { Platform.X86_64MacOS, new ShaderDesc.Language[] { ShaderDesc.Language.LANGUAGE_MSL_22 } },
            { Platform.Arm64MacOS, new ShaderDesc.Language[] { ShaderDesc.Language.LANGUAGE_MSL_22 } },
            { Platform.X86_64Win32, new ShaderDesc.Language[] { ShaderDesc.Language.LANGUAGE_HLSL_60 } },
            { Platform.X86_64Linux, new ShaderDesc.Language[] { ShaderDesc.Language.LANGUAGE_GLSL_SM330, ShaderDesc.Language.LANGUAGE_SPIRV } },
            { Platform.Arm64Linux, new ShaderDesc.Language[] { ShaderDesc.Language.LANGUAGE_GLES_SM300, ShaderDesc.Language.LANGUAGE_GLES_SM100, ShaderDesc.Language.LANGUAGE_SPIRV } },
            { Platform.Arm64Ios, new ShaderDesc.Language[] { ShaderDesc.Language.LANGUAGE_GLES_SM300, ShaderDesc.Language.LANGUAGE_GLES_SM100 } },
            { Platform.Arm64IosSim, new ShaderDesc.Language[] { ShaderDesc.Language.LANGUAGE_MSL_22 } },
            { Platform.Armv7Android, new ShaderDesc.Language[] { ShaderDesc.Language.LANGUAGE_GLES_SM300, ShaderDesc.Language.LANGUAGE_GLES_SM100, ShaderDesc.Language.LANGUAGE_SPIRV } },
            { Platform.Arm64Android, new ShaderDesc.Language[] { ShaderDesc.Language.LANGUAGE_GLES_SM300, ShaderDesc.Language.LANGUAGE_GLES_SM100, ShaderDesc.Language.LANGUAGE_SPIRV } },
            { Platform.WasmWeb, new ShaderDesc.Language[] { ShaderDesc.Language.LANGUAGE_GLES_SM300, ShaderDesc.Language.LANGUAGE_GLES_SM100 } },
            { Platform.WasmPthreadWeb, new ShaderDesc.Language[] { ShaderDesc.Language.LANGUAGE_GLES_SM300, ShaderDesc.Language.LANGUAGE_GLES_SM100 } },
        };

        for (Object[] platformLanguage : platformLanguages) {
            Platform platform = (Platform) platformLanguage[0];
            ShaderDesc.Language[] expectedLanguages = (ShaderDesc.Language[]) platformLanguage[1];
            checkOnlyExpectedLanguages(
                    buildShaderForPlatform(platform.getPair(), platform.getPair(), "default_" + platform.getPair().replace("-", "_")),
                    expectedLanguages);
        }
    }

    // GLSL 140 vector shaders cross-compile together for the supported modern graphics backends.
    @Test
    public void testVectorFontShaderLanguages() throws Exception {
        Path fontDirectory = Path.of("../../engine/font/content/builtins/fonts");
        addFile("/builtins/fonts/font-vector-slug.glsl", Files.readAllBytes(fontDirectory.resolve("font-vector-slug.glsl")));
        addFile("/builtins/fonts/font-vector-paint.glsl", Files.readAllBytes(fontDirectory.resolve("font-vector-paint.glsl")));
        addFile("/builtins/fonts/font-effect.glsl", Files.readAllBytes(fontDirectory.resolve("font-effect.glsl")));

        ShaderDesc.Language[] languages = {
            ShaderDesc.Language.LANGUAGE_GLSL_SM330,
            ShaderDesc.Language.LANGUAGE_GLES_SM300,
            ShaderDesc.Language.LANGUAGE_SPIRV,
            ShaderDesc.Language.LANGUAGE_HLSL_60,
            ShaderDesc.Language.LANGUAGE_MSL_22,
            ShaderDesc.Language.LANGUAGE_WGSL
        };
        IShaderCompiler.CompileOptions options = new IShaderCompiler.CompileOptions();
        options.forceIncludeShaderLanguages.addAll(Arrays.asList(languages));
        options.excludeGlesSm100 = true;
        ShaderProgramBuilderBundle.ModuleBundle modules = createShaderModules(
                new String[] {"/builtins/fonts/font-vector.vp", "/builtins/fonts/font-vector.fp"}, options);
        ShaderDesc shader = addAndBuildShaderDescs(modules,
                new String[] {Files.readString(fontDirectory.resolve("font-vector.vp")),
                              Files.readString(fontDirectory.resolve("font-vector.fp"))},
                "/vector-font.shbundle");

        checkExpectedLanguages(shader, languages);
    }

    // WebGPU compilation accepts non-uniform derivatives, matching the shared shader pipeline policy.
    @Test
    public void testWGSLAllowsNonUniformDerivatives() throws Exception {
        String source = """
                #version 330
                in vec2 uv;
                out vec4 color;
                void main() {
                    color = vec4(0.0);
                    if (uv.x > 0.5) {
                        color = vec4(dFdx(uv.x));
                    }
                }
                """;
        ShaderDesc shader = compileShaderWithCompiler(getProject().getShaderCompiler(Platform.WasmWeb),
                "webgpu", "non_uniform_derivatives", source);
        checkExpectedLanguages(shader, new ShaderDesc.Language[] {ShaderDesc.Language.LANGUAGE_WGSL});
    }

    @Test
    public void testSimulatorAlwaysUsesMetal() throws Exception {
        String adapters = Project.getShaderAdaptersOption(Platform.Arm64IosSim, List.of(
                platformSettings("symbols", List.of("GraphicsAdapterOpenGL", "GraphicsAdapterVulkan"),
                                 "excludeSymbols", List.of("GraphicsAdapterMetal"))));
        assertEquals("metal", adapters);
        checkOnlyExpectedLanguages(
                compileShaderForPlatform(Platform.Arm64IosSim, "opengles,vulkan", "simulator_metal"),
                ShaderDesc.Language.LANGUAGE_MSL_22);
    }

    // Compute shaders need SPIR-V on both Linux targets and desktop GLSL only on x86-64.
    @Test
    public void testLinuxDefaultComputeShaderLanguages() throws Exception {
        String source = "layout(local_size_x = 1) in;\nvoid main() {}";
        for (Platform platform : List.of(Platform.X86_64Linux, Platform.Arm64Linux)) {
            getProject().setOption("platform", platform.getPair());
            getProject().setOption("architectures", platform.getPair());
            String path = "/compute_" + platform.getPair();
            ShaderDesc shader = addAndBuildShaderDesc(path + ".cp", source, path + ".shbundle");
            if (platform == Platform.X86_64Linux) {
                checkOnlyExpectedLanguages(shader, ShaderDesc.Language.LANGUAGE_SPIRV, ShaderDesc.Language.LANGUAGE_GLSL_SM430);
            } else {
                checkOnlyExpectedLanguages(shader, ShaderDesc.Language.LANGUAGE_SPIRV);
            }
        }
    }

    // A single-adapter Linux manifest should only compile shaders its engine can use.
    @Test
    public void testLinuxManifestShaderLanguages() throws Exception {
        for (Platform platform : List.of(Platform.X86_64Linux, Platform.Arm64Linux)) {
            boolean arm = platform == Platform.Arm64Linux;
            String vulkan = Project.getShaderAdaptersOption(platform, List.of(platformSettings(
                    "excludeSymbols", List.of(arm ? "GraphicsAdapterOpenGLES" : "GraphicsAdapterOpenGL"))));
            checkOnlyExpectedLanguages(
                    compileShaderForPlatform(platform, vulkan, "manifest_vulkan_" + platform.getPair()),
                    ShaderDesc.Language.LANGUAGE_SPIRV);

            String gl = Project.getShaderAdaptersOption(platform, List.of(platformSettings(
                    "excludeSymbols", List.of("GraphicsAdapterVulkan"))));
            checkOnlyExpectedLanguages(
                    compileShaderForPlatform(platform, gl, "manifest_gl_" + platform.getPair()),
                    arm ? new ShaderDesc.Language[] { ShaderDesc.Language.LANGUAGE_GLES_SM300, ShaderDesc.Language.LANGUAGE_GLES_SM100 }
                    : new ShaderDesc.Language[] { ShaderDesc.Language.LANGUAGE_GLSL_SM330 });
        }
    }

    // Linux symbol exclusions must match the registered adapter, including in shared platform settings.
    @Test
    public void testLinuxOpenGLSymbolExclusionsPreserveOtherAdapterShaders() throws Exception {
        for (Platform platform : List.of(Platform.X86_64Linux, Platform.Arm64Linux)) {
            boolean arm = platform == Platform.Arm64Linux;
            getProject().setOption("platform", platform.getPair());
            getProject().setOption("architectures", platform.getPair());
            getProject().getProjectProperties().putStringValue("native_extension", "app_manifest", "linux.appmanifest");
            for (String section : List.of("linux", platform.getPair())) {
                for (String symbol : List.of("GraphicsAdapterOpenGL", "GraphicsAdapterOpenGLES")) {
                    addFile("/linux.appmanifest", "platforms:\n  " + section + ":\n    context:\n"
                            + "      excludeSymbols: [" + symbol + "]\n");
                    getProject().configurePreBuildProjectOptions();
                    String adapters = getProject().option(ShaderCompilers.SHADER_ADAPTERS_OPTION, null);
                    boolean excludesFallback = symbol.equals(arm ? "GraphicsAdapterOpenGLES" : "GraphicsAdapterOpenGL");
                    assertEquals(excludesFallback ? "vulkan" : arm ? "vulkan,opengles" : "vulkan,opengl", adapters);
                    ShaderDesc shader = compileShaderForPlatform(platform, adapters,
                            "manifest_" + platform.getPair() + "_" + section + "_" + symbol);
                    if (excludesFallback) {
                        checkOnlyExpectedLanguages(shader, ShaderDesc.Language.LANGUAGE_SPIRV);
                    } else if (arm) {
                        checkOnlyExpectedLanguages(shader, ShaderDesc.Language.LANGUAGE_SPIRV,
                                ShaderDesc.Language.LANGUAGE_GLES_SM300, ShaderDesc.Language.LANGUAGE_GLES_SM100);
                    } else {
                        checkOnlyExpectedLanguages(shader, ShaderDesc.Language.LANGUAGE_SPIRV,
                                ShaderDesc.Language.LANGUAGE_GLSL_SM330);
                    }
                }
            }
        }
    }

    // The Linux symbol distinction must preserve the legacy OpenGL alias on mobile and web.
    @Test
    public void testMobileAndWebOpenGLSymbolAlias() throws Exception {
        for (Platform platform : List.of(Platform.Arm64Ios, Platform.Armv7Android, Platform.Arm64Android,
                Platform.WasmWeb, Platform.WasmPthreadWeb)) {
            assertEquals(platform == Platform.Armv7Android || platform == Platform.Arm64Android ? "vulkan" : "", Project.getShaderAdaptersOption(platform,
                    List.of(platformSettings("excludeSymbols", List.of("GraphicsAdapterOpenGL")))));
        }
    }

    // Windows defaults to DX12, but manifests can replace it or add fallback adapters.
    @Test
    public void testWindowsShaderAdapters() throws Exception {
        assertEquals("dx12", Project.getShaderAdaptersOption(Platform.X86_64Win32, List.of()));
        String adapters = Project.getShaderAdaptersOption(Platform.X86_64Win32, List.of(
                platformSettings("symbols", List.of("GraphicsAdapterOpenGL"))));
        checkOnlyExpectedLanguages(
                compileShaderForPlatform(Platform.X86_64Win32, adapters, "windows_dx12_opengl"),
                ShaderDesc.Language.LANGUAGE_HLSL_60, ShaderDesc.Language.LANGUAGE_GLSL_SM330);
        adapters = Project.getShaderAdaptersOption(Platform.X86_64Win32, List.of(
                platformSettings("libs", List.of("graphics"), "excludeLibs", List.of("graphics_dx12"))));
        assertEquals("opengl", adapters);
        checkOnlyExpectedLanguages(
                compileShaderForPlatform(Platform.X86_64Win32, adapters, "windows_opengl"),
                ShaderDesc.Language.LANGUAGE_GLSL_SM330);
    }

    // Legacy Windows Vulkan-only choices stay Vulkan-only; unrelated Linux exclusions retain the defaults.
    @Test
    public void testLegacyWindowsVulkanAndLinuxGraphicsExclusion() throws Exception {
        String adapters = Project.getShaderAdaptersOption(Platform.X86_64Win32, List.of(
                platformSettings("libs", List.of("libgraphics_vulkan.lib"),
                                 "excludeLibs", List.of("libgraphics.lib"))));
        assertEquals("vulkan", adapters);
        checkOnlyExpectedLanguages(compileShaderForPlatform(Platform.X86_64Win32, adapters, "legacy_vulkan"),
                ShaderDesc.Language.LANGUAGE_SPIRV);
        adapters = Project.getShaderAdaptersOption(Platform.X86_64Win32, List.of(
                platformSettings("libs", List.of("graphics_vulkan", "graphics_dx12"),
                                 "excludeLibs", List.of("graphics"))));
        assertEquals("dx12,vulkan", adapters);
        adapters = Project.getShaderAdaptersOption(Platform.Arm64Linux, List.of(
                platformSettings("excludeLibs", List.of("graphics"))));
        assertEquals("vulkan,opengles", adapters);
        checkOnlyExpectedLanguages(compileShaderForPlatform(Platform.Arm64Linux, adapters, "linux_defaults"),
                ShaderDesc.Language.LANGUAGE_SPIRV, ShaderDesc.Language.LANGUAGE_GLES_SM300, ShaderDesc.Language.LANGUAGE_GLES_SM100);
        for (Platform platform : List.of(Platform.Arm64Ios, Platform.WasmWeb)) {
            assertEquals("", Project.getShaderAdaptersOption(platform, List.of(
                    platformSettings("excludeLibs", List.of("graphics")))));
        }
    }

    @Test
    public void testManifestShaderLanguages() throws Exception {
        String shaderAdapters = Project.getShaderAdaptersOption(Platform.X86_64MacOS, List.of(
                platformSettings("symbols", List.of("GraphicsAdapterOpenGL"))));
        checkOnlyExpectedLanguages(
                compileShaderForPlatform(Platform.X86_64MacOS, shaderAdapters, "manifest_macos_both"),
                ShaderDesc.Language.LANGUAGE_GLSL_SM330,
                ShaderDesc.Language.LANGUAGE_MSL_22);

        shaderAdapters = Project.getShaderAdaptersOption(Platform.X86_64MacOS, List.of(
                platformSettings(
                    "symbols", List.of("GraphicsAdapterOpenGL"),
                    "excludeLibs", List.of("graphics_metal"))));
        checkOnlyExpectedLanguages(
                compileShaderForPlatform(Platform.X86_64MacOS, shaderAdapters, "manifest_macos_gl"),
                ShaderDesc.Language.LANGUAGE_GLSL_SM330);

        shaderAdapters = Project.getShaderAdaptersOption(Platform.X86_64Win32, List.of(
                platformSettings(
                    "symbols", List.of("GraphicsAdapterVulkan"),
                    "excludeSymbols", List.of("GraphicsAdapterDX12"))));
        checkOnlyExpectedLanguages(
                compileShaderForPlatform(Platform.X86_64Win32, shaderAdapters, "manifest_win32_vulkan"),
                ShaderDesc.Language.LANGUAGE_SPIRV);

        shaderAdapters = Project.getShaderAdaptersOption(Platform.WasmWeb, List.of(
                platformSettings("symbols", List.of("GraphicsAdapterWebGPU"))));
        String samplerSource =
                "#version 140\n"
                + "in vec2 var_texcoord0;\n"
                + "out vec4 color_out;\n"
                + "uniform sampler2D texture_sampler;\n"
                + "void main()\n"
                + "{\n"
                + "   color_out = texture(texture_sampler, var_texcoord0.xy);\n"
                + "}\n";
        ShaderDesc webShaderDesc = compileShaderWithCompiler(
                getProject().getShaderCompiler(Platform.WasmWeb), shaderAdapters, "manifest_webgpu_sampler", samplerSource);
        checkOnlyExpectedLanguages(
                webShaderDesc,
                ShaderDesc.Language.LANGUAGE_GLES_SM300,
                ShaderDesc.Language.LANGUAGE_GLES_SM100,
                ShaderDesc.Language.LANGUAGE_WGSL);

        // WGSL requires separate texture/sampler resources, but including that
        // variant must not rename the combined sampler used by WebGL fallback.
        for (ShaderDesc.Language language : List.of(
                ShaderDesc.Language.LANGUAGE_GLES_SM300,
                ShaderDesc.Language.LANGUAGE_GLES_SM100)) {
            String glslSource = getShaderByLanguage(webShaderDesc, language).getSource().toStringUtf8();
            assertTrue("WebGL sampler name must match shared reflection for " + language,
                    glslSource.contains("sampler2D texture_sampler"));
        }

        shaderAdapters = Project.getShaderAdaptersOption(Platform.X86_64MacOS, List.of(
                platformSettings("excludeSymbols", List.of("GraphicsAdapterMetal"))));
        assertEquals("", shaderAdapters);
        checkOnlyExpectedLanguages(
                compileShaderForPlatform(Platform.X86_64MacOS, shaderAdapters, "manifest_macos_no_adapters"));

        shaderAdapters = Project.getShaderAdaptersOption(Platform.X86_64MacOS, List.of(
                platformSettings(
                    "symbols", List.of("GraphicsAdapterMetal"),
                    "libs", List.of("graphics_metal"),
                    "engineLibs", List.of("platform"),
                    "excludeSymbols", List.of("GraphicsAdapterOpenGL", "GraphicsAdapterVulkan"),
                    "excludeLibs", List.of("graphics", "graphics_vulkan", "platform_vulkan", "MoltenVK"))));
        assertEquals("metal", shaderAdapters);
        checkOnlyExpectedLanguages(
                compileShaderForPlatform(Platform.X86_64MacOS, shaderAdapters, "manifest_macos_metal"),
                ShaderDesc.Language.LANGUAGE_MSL_22);

        shaderAdapters = Project.getShaderAdaptersOption(Platform.X86_64MacOS, List.of(
                platformSettings(
                    "libs", List.of("graphics_metal"),
                    "excludeLibs", List.of("graphics", "graphics_vulkan", "platform_vulkan", "MoltenVK"))));
        assertEquals("metal", shaderAdapters);
        checkOnlyExpectedLanguages(
                compileShaderForPlatform(Platform.X86_64MacOS, shaderAdapters, "manifest_macos_metal_lib"),
                ShaderDesc.Language.LANGUAGE_MSL_22);
    }

    @Test
    public void testVulkanAppManifestConfiguresSpirvShaders() throws Exception {
        for (Platform platform : List.of(Platform.X86_64MacOS, Platform.Arm64MacOS)) {
            getProject().setOption("platform", platform.getPair());
            getProject().setOption("architectures", platform.getPair());
            getProject().getProjectProperties().putStringValue("native_extension", "app_manifest", "vulkan.appmanifest");
            addFile("/vulkan.appmanifest",
                    "platforms:\n"
                    + "  osx:\n"
                    + "    context:\n"
                    + "      libs: [graphics_vulkan, platform_vulkan, MoltenVK]\n"
                    + "      symbols: [GraphicsAdapterVulkan]\n"
                    + "      excludeLibs: [graphics_metal, platform]\n"
                    + "      excludeSymbols: [GraphicsAdapterMetal]\n");
            getProject().configurePreBuildProjectOptions();
            String shaderAdapters = getProject().option(ShaderCompilers.SHADER_ADAPTERS_OPTION, null);
            assertEquals("vulkan", shaderAdapters);
            checkOnlyExpectedLanguages(
                    compileShaderForPlatform(platform, shaderAdapters, "manifest_vulkan_" + platform.getArch()),
                    ShaderDesc.Language.LANGUAGE_SPIRV);
        }
    }

    @Test
    public void testMetalAppManifestConfiguresMSLShaders() throws Exception {
        getProject().setOption("platform", Platform.X86_64MacOS.getPair());
        getProject().setOption("architectures", Platform.X86_64MacOS.getPair());
        getProject().getProjectProperties().putStringValue("native_extension", "app_manifest", "metal.appmanifest");
        addFile("/metal.appmanifest",
                "platforms:\n"
                + "  x86_64-osx:\n"
                + "    context:\n"
                + "      libs: [graphics_metal]\n"
                + "      excludeLibs: [graphics, graphics_vulkan, platform_vulkan, MoltenVK]\n");

        getProject().configurePreBuildProjectOptions();

        String shaderAdapters = getProject().option(ShaderCompilers.SHADER_ADAPTERS_OPTION, null);
        assertEquals("metal", shaderAdapters);
        checkOnlyExpectedLanguages(
                compileShaderForPlatform(Platform.X86_64MacOS, shaderAdapters, "manifest_macos_metal_from_project"),
                ShaderDesc.Language.LANGUAGE_MSL_22);
    }

    // Debug SPIR-V output adds a language without replacing the default Windows DX12 shaders.
    @Test
    public void testShaderLanguageOverrides() throws Exception {
        checkOnlyExpectedLanguages(
                buildShaderForPlatform(Platform.X86_64Win32.getPair(), Platform.X86_64Win32.getPair(), "default_windows"),
                ShaderDesc.Language.LANGUAGE_HLSL_60);

        getProject().setOption("debug-output-spirv", "true");
        checkOnlyExpectedLanguages(
                buildShaderForPlatform(Platform.X86_64Win32.getPair(), Platform.X86_64Win32.getPair(), "debug_spirv_windows"),
                ShaderDesc.Language.LANGUAGE_HLSL_60,
                ShaderDesc.Language.LANGUAGE_SPIRV);
    }

    @Test
    public void testExcludeGlesSm100() throws Exception {
        getProject().getProjectProperties().putBooleanValue("shader", "exclude_gles_sm100", true);
        checkOnlyExpectedLanguages(
                buildShaderForPlatform(Platform.Armv7Android.getPair(), Platform.Armv7Android.getPair(), "exclude_gles100_android"),
                ShaderDesc.Language.LANGUAGE_GLES_SM300,
                ShaderDesc.Language.LANGUAGE_SPIRV);
    }

    // Debug GLSL output still honors the project setting that excludes GLES 2 shaders.
    @Test
    public void testExcludeGlesSm100WithDebugGlslOutput() throws Exception {
        getProject().getProjectProperties().putBooleanValue("shader", "exclude_gles_sm100", true);
        getProject().setOption("debug-output-glsl", "true");
        checkOnlyExpectedLanguages(
                buildShaderForPlatform(Platform.Armv7Android.getPair(), Platform.Armv7Android.getPair(), "exclude_gles100_debug_glsl_android"),
                ShaderDesc.Language.LANGUAGE_GLES_SM300,
                ShaderDesc.Language.LANGUAGE_SPIRV);
    }

    private void testOutput(String expected, String source) {
        if (!expected.equals(source)) {
            System.err.printf("EXPECTED:\n'%s'%n", expected);
            System.err.printf("SOURCE:\n'%s'%n", source);
        }
        assertEquals(expected, source);
    }

    @Test
    public void testIncludes() throws Exception {
        getProject().getProjectProperties().putBooleanValue("shader", "output_glsl", true);

        String shader_base =
                "#include \"%s\"\n"
                + "void main(){\n"
                + "   gl_FragColor = vec4(1.0);\n"
                + "}\n";

        String expected_base = "#version " + getPlatformGLSLVersion() + "\n"
                + "\n"
                + "\n"
                + "#ifndef GL_ES\n"
                + "#define lowp\n"
                + "#define mediump\n"
                + "#define highp\n"
                + "#endif\n"
                + "\n"
                + "\n"
                + "out vec4 _DMENGINE_GENERATED_gl_FragColor_0;\n"
                + "%s"
                + "\n"
                + "void main(){\n"
                + "   _DMENGINE_GENERATED_gl_FragColor_0 = vec4(1.0);\n"
                + "}\n";

        // Test include a valid shader from the same folder
        {
            ShaderDesc shader = addAndBuildShaderDesc("/test_glsl_same_folder.fp", String.format(shader_base, "glsl_same_folder.glsl"), "/test_glsl_same_folder.shbundle");
            testOutput(String.format(expected_base,
                    "const float same_folder = 0.0;\n"),
                    Objects.requireNonNull(getShaderByLanguage(shader, getPlatformGLSLLanguage())).getSource().toStringUtf8());
        }

        // Test include a valid shader from a subfolder
        {
            ShaderDesc shader = addAndBuildShaderDesc("/test_glsl_sub_folder_includes.fp", String.format(shader_base, "shader_includes/glsl_sub_include.glsl"), "/test_glsl_sub_folder_includes.shbundle");
            testOutput(String.format(expected_base,
                    "const float sub_include = 0.0;\n"),
                    Objects.requireNonNull(getShaderByLanguage(shader, getPlatformGLSLLanguage())).getSource().toStringUtf8());
        }

        // Test include a valid shader from a subfolder that includes other files
        {
            ShaderDesc shader = addAndBuildShaderDesc("/test_glsl_sub_folder_multiple_includes.fp", String.format(shader_base, "shader_includes/glsl_sub_include_multi.glsl"), "/test_glsl_sub_folder_multiple_includes.shbundle");
            testOutput(String.format(expected_base,
                    "const float sub_include = 0.0;\n"
                    + "\n"
                    + "const float sub_include_from_multi = 0.0;\n"),
                    Objects.requireNonNull(getShaderByLanguage(shader, getPlatformGLSLLanguage())).getSource().toStringUtf8());
        }

        // Test wrong path
        {
            boolean didFail = false;
            try {
                addAndBuildShaderDesc("/test_glsl_missing.fp", String.format(shader_base, "path-doesnt-exist.glsl"), "/test_glsl_missing.shbundle");
            } catch (CompileExceptionError e) {
                didFail = true;
            }
            assertTrue(didFail);
        }

        // Test path outside of project
        {
            boolean didFail = false;
            try {
                addAndBuildShaderDesc("/test_glsl_outside_of_project.fp", String.format(shader_base, "../path-doesnt-exist.glsl"), "/test_glsl_outside_of_project.shbundle");
            } catch (CompileExceptionError e) {
                didFail = true;
                assertTrue(e.getMessage().contains("includes file from outside of project root"));
            }
            assertTrue(didFail);
        }

        // Test self include
        {
            boolean didFail = false;
            try {
                addAndBuildShaderDesc("/test_glsl_self_include.fp", String.format(shader_base, "shader_includes/glsl_self_include.glsl"), "/test_glsl_self_include.shbundle");
            } catch (CompileExceptionError e) {
                didFail = true;
            }
            assertTrue(didFail);
        }

        // Test cyclic include
        {
            boolean didFail = false;
            try {
                addAndBuildShaderDesc("/test_glsl_cyclic_include.fp", String.format(shader_base, "shader_includes/glsl_cyclic_include.glsl"), "/test_glsl_cyclic_include.shbundle");
            } catch (CompileExceptionError e) {
                didFail = true;
            }
            assertTrue(didFail);
        }
    }

    @Test
    public void testGlslDirectives() throws Exception {
        String source;
        String expected;

        source = ShaderUtil.Common.compileGLSL(
                "",
                ShaderDesc.ShaderType.SHADER_TYPE_VERTEX,
                ShaderDesc.Language.LANGUAGE_GLSL_SM330,
                true,
                false,
                false,
                Shaderc.ShaderPrecision.SHADER_PRECISION_MEDIUMP,
                Shaderc.ShaderPrecision.SHADER_PRECISION_HIGHP);
        expected = "#version 330\n"
                + "#ifndef GL_ES\n"
                + "#define lowp\n"
                + "#define mediump\n"
                + "#define highp\n"
                + "#endif\n"
                + "\n"
                + "#line 0\n";
        testOutput(expected, source);

        source = "#extension GL_OES_standard_derivatives : enable\n"
                + "varying highp vec2 var_texcoord0;";
        source = ShaderUtil.Common.compileGLSL(
                source,
                ShaderDesc.ShaderType.SHADER_TYPE_VERTEX,
                ShaderDesc.Language.LANGUAGE_GLSL_SM330,
                true,
                false,
                false,
                Shaderc.ShaderPrecision.SHADER_PRECISION_MEDIUMP,
                Shaderc.ShaderPrecision.SHADER_PRECISION_HIGHP);
        expected = "#version 330\n"
                + "#extension GL_OES_standard_derivatives : enable\n"
                + "\n"
                + "#ifndef GL_ES\n"
                + "#define lowp\n"
                + "#define mediump\n"
                + "#define highp\n"
                + "#endif\n"
                + "\n"
                + "#line 1\n"
                + "out highp vec2 var_texcoord0;\n";
        testOutput(expected, source);

        source = "#extension GL_OES_standard_derivatives : enable\n"
                + "void main() {\n"
                + "    gl_FragColor = vec4(1.0);\n"
                + "}";
        source = ShaderUtil.Common.compileGLSL(
                source,
                ShaderDesc.ShaderType.SHADER_TYPE_FRAGMENT,
                ShaderDesc.Language.LANGUAGE_GLES_SM100,
                true,
                false,
                false,
                Shaderc.ShaderPrecision.SHADER_PRECISION_MEDIUMP,
                Shaderc.ShaderPrecision.SHADER_PRECISION_HIGHP);
        expected = "#extension GL_OES_standard_derivatives : enable\n"
                + "\n"
                + "precision mediump float;\n"
                + "#ifdef GL_FRAGMENT_PRECISION_HIGH\n"
                + "    precision highp int;\n"
                + "#else\n"
                + "    precision mediump int;\n"
                + "#endif\n"
                + "#line 1\n"
                + "void main() {\n"
                + "    gl_FragColor = vec4(1.0);\n"
                + "}\n";
        testOutput(expected, source);

        source = "#extension GL_OES_standard_derivatives : enable\n"
                + "void main() {\n"
                + "    gl_FragColor = vec4(1.0);\n"
                + "}";
        source = ShaderUtil.Common.compileGLSL(
                source,
                ShaderDesc.ShaderType.SHADER_TYPE_FRAGMENT,
                ShaderDesc.Language.LANGUAGE_GLES_SM300,
                true,
                false,
                false,
                Shaderc.ShaderPrecision.SHADER_PRECISION_MEDIUMP,
                Shaderc.ShaderPrecision.SHADER_PRECISION_HIGHP);
        expected = "#version 300 es\n"
                + "#extension GL_OES_standard_derivatives : enable\n"
                + "\n"
                + "precision mediump float;\n"
                + "precision highp int;\n"
                + "\n"
                + "out vec4 _DMENGINE_GENERATED_gl_FragColor_0;\n"
                + "#line 1\n"
                + "void main() {\n"
                + "    _DMENGINE_GENERATED_gl_FragColor_0 = vec4(1.0);\n"
                + "}\n";
        testOutput(expected, source);
    }

    @Test
    public void testGlslMisc() throws Exception {
        String source;
        String expected;

        // Test guards around a uniform when transforming with latest features (uniform blocks)
        source =
                "varying vec4 my_varying;\n"
                + "#ifndef MY_DEFINE\n"
                + "#define MY_DEFINE\n"
                + "   uniform vec4 my_uniform;\n"
                + "#endif\n"
                + "void main(){\n"
                + "   gl_FragColor = my_uniform + my_varying;\n"
                + "}\n";

        ShaderUtil.ES2ToES3Converter.Result res = ShaderUtil.ES2ToES3Converter.transform(
                source,
                ShaderDesc.ShaderType.SHADER_TYPE_FRAGMENT,
                "",
                140,
                true,
                false,
                Shaderc.ShaderPrecision.SHADER_PRECISION_MEDIUMP,
                Shaderc.ShaderPrecision.SHADER_PRECISION_HIGHP);

        expected =
                "#version 140\n"
                + "\n"
                + "out vec4 _DMENGINE_GENERATED_gl_FragColor_0;\n"
                + "in vec4 my_varying;\n"
                + "#ifndef MY_DEFINE\n"
                + "#define MY_DEFINE\n"
                + "\n"
                + "layout(set=1) uniform _DMENGINE_GENERATED_UB_FS_0 { vec4 my_uniform  ; };\n"
                + "#endif\n"
                + "void main(){\n"
                + "   _DMENGINE_GENERATED_gl_FragColor_0 = my_uniform + my_varying;\n"
                + "}\n";

        testOutput(expected, res.output);
    }

    @Test
    public void testLegacyPipelinePrecisionOptions() throws Exception {
        String source =
                "#extension GL_OES_standard_derivatives : enable\n"
                + "void main() {\n"
                + "    gl_FragColor = vec4(1.0);\n"
                + "}";

        // GLES 100 profile with non-default precisions
        String es100 = ShaderUtil.Common.compileGLSL(
                source,
                ShaderDesc.ShaderType.SHADER_TYPE_FRAGMENT,
                ShaderDesc.Language.LANGUAGE_GLES_SM100,
                true,
                false,
                false,
                Shaderc.ShaderPrecision.SHADER_PRECISION_HIGHP,
                Shaderc.ShaderPrecision.SHADER_PRECISION_MEDIUMP);

        String expectedEs100 =
                "#extension GL_OES_standard_derivatives : enable\n"
                + "\n"
                + "#ifdef GL_FRAGMENT_PRECISION_HIGH\n"
                + "    precision highp float;\n"
                + "#else\n"
                + "    precision mediump float;\n"
                + "#endif\n"
                + "precision mediump int;\n"
                + "#line 1\n"
                + "void main() {\n"
                + "    gl_FragColor = vec4(1.0);\n"
                + "}\n";

        testOutput(expectedEs100, es100);

        // GLES 300 es profile (legacy ES2 source goes through ES2ToES3Converter internally)
        String es300 = ShaderUtil.Common.compileGLSL(
                source,
                ShaderDesc.ShaderType.SHADER_TYPE_FRAGMENT,
                ShaderDesc.Language.LANGUAGE_GLES_SM300,
                true,
                false,
                false,
                Shaderc.ShaderPrecision.SHADER_PRECISION_HIGHP,
                Shaderc.ShaderPrecision.SHADER_PRECISION_MEDIUMP);

        String expectedEs300 =
                "#version 300 es\n"
                + "#extension GL_OES_standard_derivatives : enable\n"
                + "\n"
                + "precision highp float;\n"
                + "precision mediump int;\n"
                + "\n"
                + "out vec4 _DMENGINE_GENERATED_gl_FragColor_0;\n"
                + "#line 1\n"
                + "void main() {\n"
                + "    _DMENGINE_GENERATED_gl_FragColor_0 = vec4(1.0);\n"
                + "}\n";

        testOutput(expectedEs300, es300);
    }

    private static ShaderDesc.Shader getShaderByLanguage(ShaderDesc shaderDesc, ShaderDesc.Language language) {
        for (ShaderDesc.Shader shader : shaderDesc.getShadersList()) {
            if (shader.getLanguage() == language) {
                return shader;
            }
        }
        return null;
    }

    @Test
    public void testUniformBuffers() throws Exception {
        String vp =
                "attribute vec4 position; \n"
                + "varying vec4 fragColor; \n" +

                "uniform uniform_buffer {\n"
                + "   vec4 color_one;\n"
                + "   vec4 color_two;\n"
                + "} ubo;\n"
                + "uniform vec4 color; \n"
                + "void main(){ \n"
                + "   fragColor = ubo.color_one + ubo.color_two;\n"
                + "   gl_Position = position; \n"
                + "}\n";

        getProject().getProjectProperties().putBooleanValue("shader", "output_spirv", true);

        ShaderDesc shaderDesc = addAndBuildShaderDesc("/test_shader.vp", vp, "/test_shader.shbundle");

        assertTrue(shaderDesc.getShadersCount() > 0);

        ShaderDesc.Shader shader = getShaderByLanguage(shaderDesc, ShaderDesc.Language.LANGUAGE_SPIRV);
        assertNotNull(shader);

        ShaderDesc.ShaderReflection r = shaderDesc.getReflection();

        debugPrintShaderReflection("uniform_buffer_test", r);

        ShaderDesc.ResourceBinding ubo = r.getUniformBuffers(0);
        assertEquals("uniform_buffer", ubo.getName());

        ShaderDesc.ResourceTypeInfo ubo_type = r.getTypes(ubo.getType().getTypeIndex());
        assertEquals("uniform_buffer", ubo_type.getName());

        assertEquals("color_one", ubo_type.getMembers(0).getName());
        assertEquals(ShaderDesc.ShaderDataType.SHADER_TYPE_VEC4, ubo_type.getMembers(0).getType().getShaderType());

        assertEquals("color_two", ubo_type.getMembers(1).getName());
        assertEquals(ShaderDesc.ShaderDataType.SHADER_TYPE_VEC4, ubo_type.getMembers(1).getType().getShaderType());
    }

    @Test
    public void testCompute() throws Exception {
        getProject().getProjectProperties().putBooleanValue("shader", "output_glsl", true);
        String source_no_version =
                "layout (local_size_x = 1, local_size_y = 1, local_size_z = 1) in;\n"
                + "void main() {}";

        String expected =
                "#version 430\n"
                + source_no_version
                + "\n";

        getProject().getProjectProperties().putBooleanValue("shader", "output_spirv", true);

        ShaderDesc shaderDesc = addAndBuildShaderDesc("/test_compute.cp", source_no_version, "/test_compute.shbundle");

        assertTrue(shaderDesc.getShadersCount() > 0);
        assertNotNull(getShaderByLanguage(shaderDesc, ShaderDesc.Language.LANGUAGE_SPIRV));
        assertEquals(ShaderDesc.ShaderType.SHADER_TYPE_COMPUTE, shaderDesc.getShaders(0).getShaderType());

        // Compute not supported for OSX on GL contexts
        if (Platform.getHostPlatform().isWindows()) {
            ShaderDesc.Shader glslShader = getShaderByLanguage(shaderDesc, ShaderDesc.Language.LANGUAGE_GLSL_SM430);
            assertNotNull(glslShader);
            testOutput(expected, glslShader.getSource().toStringUtf8());
        }
    }

    @Test
    public void testStripComments() {
        String shader_base =
                "#version 430 //Comment0\n"
                + "#ifndef MY_DEFINE //Comment1\n"
                + "//Comment2\n"
                + "#define MY_DEFINE//Comment3\n"
                + "   uniform vec4 my_uniform;\n"
                + "#endif\n"
                + "/*\n"
                + "Comment block\n"
                + "*/\n"
                + "void main(){\n"
                + "   gl_FragColor = vec4(1.0); //Comment3\n"
                + "}\n";

        String expected_base =
                "#version 430 \n"
                + "#ifndef MY_DEFINE \n"
                + "\n"
                + "#define MY_DEFINE\n"
                + "   uniform vec4 my_uniform;\n"
                + "#endif\n"
                + "\n"
                + "\n"
                + "\n"
                + "void main(){\n"
                + "   gl_FragColor = vec4(1.0); \n"
                + "}\n";
        String result = ShaderUtil.Common.stripComments(shader_base);
        testOutput(expected_base, result);
    }

    @Test
    public void testCarriageReturn() throws Exception {
        String src =
                "#version 140 \r\n"
                + "\r\n"
                + "void main(){\r\n"
                + "   gl_FragColor = vec4(1.0); \r\n"
                + "}\r\n";

        ShaderDesc shaderDesc = addAndBuildShaderDesc("/test_shader_cr.fp", src, "/test_shader_cr.shbundle");
        assertTrue(shaderDesc.getShadersCount() > 0);
    }

    @Test
    public void testGenerateErrorsWithProjectPath() throws Exception {
        String src = """
                #version wrong-version
                void main(){
                   gl_FragColor = vec4(1.0);
                }
                """;

        boolean didFail = false;
        try {
            addAndBuildShaderDesc("/test_shader_error.fp", src, "/test_shader_error.shbundle");
        } catch (CompileExceptionError e) {
            assertTrue(e.getMessage().contains("/test_shader_error.fp:3"));
            didFail = true;
        }
        assertTrue(didFail);
    }

    @Test
    public void testShaderCompilePipelines() throws Exception {
        String shaderNewPipeline = """
                #version 140
                uniform my_uniforms
                {
                    vec4 tint;
                };

                out vec4 color;
                void main()
                {
                    color = tint;
                }
                """;

        ShaderDesc shaderDesc = addAndBuildShaderDesc("/test_new_pipeline.fp", shaderNewPipeline, "/test_new_pipeline.shbundle");

        assertTrue(shaderDesc.getShadersCount() > 0);

        ShaderDesc.ShaderReflection s = shaderDesc.getReflection();

        assertEquals("color", s.getOutputs(0).getName());
        assertEquals("my_uniforms", s.getUniformBuffers(0).getName());
        assertEquals("my_uniforms", s.getTypes(0).getName());
        assertEquals("tint", s.getTypes(0).getMembers(0).getName());

        String shaderLegacyPipeline = """
                uniform vec4 tint;
                void main()
                {
                    gl_FragColor = tint;
                }
                """;

        shaderDesc = addAndBuildShaderDesc("/test_old_pipeline.fp", shaderLegacyPipeline, "/test_old_pipeline.shbundle");
        assertTrue(shaderDesc.getShadersCount() > 0);

        s = shaderDesc.getReflection();
        assertEquals("tint", s.getTypes(0).getMembers(0).getName());
        assertEquals("_DMENGINE_GENERATED_UB_FS_0", s.getUniformBuffers(0).getName());
    }

    @Test
    public void testNativeReflectionAPI() throws Exception {
        byte[] spvSimple = getFile("simple.spv");
        assertNotNull(spvSimple);

        long ctx = ShadercJni.NewShaderContext(Shaderc.ShaderStage.SHADER_STAGE_FRAGMENT.getValue(), spvSimple);
        Shaderc.ShaderReflection reflection = ShadercJni.GetReflection(ctx);

        assertEquals("FragColor", reflection.outputs[0].name);
        assertEquals(Shaderc.ShaderResourceAccess.SHADER_RESOURCE_ACCESS_WRITE.getValue(), reflection.outputs[0].accessFlags);

        int readWrite = Shaderc.ShaderResourceAccess.SHADER_RESOURCE_ACCESS_READ.getValue()
                | Shaderc.ShaderResourceAccess.SHADER_RESOURCE_ACCESS_WRITE.getValue();
        ShadercJni.SetResourceAccessFlags(ctx, reflection.outputs[0].nameHash, readWrite);
        reflection = ShadercJni.GetReflection(ctx);
        assertEquals(readWrite, reflection.outputs[0].accessFlags);

        ShadercJni.DeleteShaderContext(ctx);
    }

    static Shaderc.ShaderResource getShaderResourceByName(Shaderc.ShaderResource[] resources, String name) {
        for (Shaderc.ShaderResource res : resources) {
            if (res.name.equals(name)) {
                return res;
            }
        }
        return null;
    }

    @Test
    public void testNativeReflectionAPIRemapBindings() throws Exception {
        byte[] spvBindings = getFile("bindings.spv");
        assertNotNull(spvBindings);

        long ctx = ShadercJni.NewShaderContext(Shaderc.ShaderStage.SHADER_STAGE_VERTEX.getValue(), spvBindings);
        Shaderc.ShaderReflection reflection = ShadercJni.GetReflection(ctx);

        Shaderc.ShaderResource res_position = getShaderResourceByName(reflection.inputs, "position");
        assertNotNull(res_position);
        Shaderc.ShaderResource res_normal = getShaderResourceByName(reflection.inputs, "normal");
        assertNotNull(res_normal);
        Shaderc.ShaderResource res_tex_coord = getShaderResourceByName(reflection.inputs, "tex_coord");
        assertNotNull(res_tex_coord);

        assertEquals(0, res_position.location);
        assertEquals(1, res_normal.location);
        assertEquals(2, res_tex_coord.location);

        long spvCompiler = ShadercJni.NewShaderCompiler(ctx, Shaderc.ShaderLanguage.SHADER_LANGUAGE_SPIRV.getValue());
        ShadercJni.SetResourceLocation(ctx, spvCompiler, MurmurHash.hash64("position"), 3);
        ShadercJni.SetResourceLocation(ctx, spvCompiler, MurmurHash.hash64("normal"), 4);
        ShadercJni.SetResourceLocation(ctx, spvCompiler, MurmurHash.hash64("tex_coord"), 5);

        Shaderc.ShaderCompilerOptions opts = new Shaderc.ShaderCompilerOptions();
        opts.entryPoint = "no-entry-point"; // JNI will crash if this is null!

        Shaderc.ShaderCompileResult spvCompiledResult = ShadercJni.Compile(ctx, spvCompiler, opts);
        long spvCompiledCtx = ShadercJni.NewShaderContext(Shaderc.ShaderStage.SHADER_STAGE_VERTEX.getValue(), spvCompiledResult.data);
        Shaderc.ShaderReflection spvCompiledReflection = ShadercJni.GetReflection(spvCompiledCtx);

        res_position = getShaderResourceByName(spvCompiledReflection.inputs, "position");
        assertNotNull(res_position);
        res_normal = getShaderResourceByName(spvCompiledReflection.inputs, "normal");
        assertNotNull(res_normal);
        res_tex_coord = getShaderResourceByName(spvCompiledReflection.inputs, "tex_coord");
        assertNotNull(res_tex_coord);

        assertEquals(3, res_position.location);
        assertEquals(4, res_normal.location);
        assertEquals(5, res_tex_coord.location);

        ShadercJni.DeleteShaderContext(ctx);
    }

    @Test
    public void testGlslEsPrecisionOptions() throws Exception {
        byte[] spvReflection = getFile("simple.spv");
        assertNotNull(spvReflection);

        long ctx = ShadercJni.NewShaderContext(Shaderc.ShaderStage.SHADER_STAGE_FRAGMENT.getValue(), spvReflection);
        long compiler = ShadercJni.NewShaderCompiler(ctx, Shaderc.ShaderLanguage.SHADER_LANGUAGE_GLSL.getValue());

        // Test mediump
        Shaderc.ShaderCompilerOptions opts = new Shaderc.ShaderCompilerOptions();
        opts.version = 100;
        opts.glslEs = 1;
        opts.entryPoint = "main";
        opts.glslEsDefaultFloatPrecision = Shaderc.ShaderPrecision.SHADER_PRECISION_MEDIUMP;
        opts.glslEsDefaultIntPrecision = Shaderc.ShaderPrecision.SHADER_PRECISION_MEDIUMP;

        Shaderc.ShaderCompileResult result = ShadercJni.Compile(ctx, compiler, opts);
        assertNotNull(result);
        assertNotNull(result.data);

        String src = new String(result.data);
        String expectedMediumpPrecision =
                "precision mediump float;\n"
                + "precision mediump int;";
        assertTrue(src.contains(expectedMediumpPrecision));

        // Test highp
        opts.glslEsDefaultFloatPrecision = Shaderc.ShaderPrecision.SHADER_PRECISION_HIGHP;
        opts.glslEsDefaultIntPrecision = Shaderc.ShaderPrecision.SHADER_PRECISION_HIGHP;

        result = ShadercJni.Compile(ctx, compiler, opts);
        assertNotNull(result);
        assertNotNull(result.data);

        src = new String(result.data);
        String expectedFloatHighpPrecision =
                "#ifdef GL_FRAGMENT_PRECISION_HIGH\n"
                + "    precision highp float;\n"
                + "#else\n"
                + "    precision mediump float;\n"
                + "#endif";
        String expectedIntHighpPrecision =
                "#ifdef GL_FRAGMENT_PRECISION_HIGH\n"
                + "    precision highp int;\n"
                + "#else\n"
                + "    precision mediump int;\n"
                + "#endif";
        assertTrue(src.contains(expectedFloatHighpPrecision));
        assertTrue(src.contains(expectedIntHighpPrecision));

        ShadercJni.DeleteShaderContext(ctx);
    }
}
