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

import com.dynamo.bob.util.MurmurHash;
import com.dynamo.proto.DdfMath;
import com.dynamo.graphics.proto.Graphics;
import com.dynamo.graphics.proto.Graphics.ShaderDesc;
import com.dynamo.render.proto.Material.CompiledMaterial;
import com.dynamo.render.proto.Material.MaterialDesc;
import com.google.protobuf.ByteString;
import org.junit.Rule;
import org.junit.Test;
import org.junit.rules.TemporaryFolder;

import java.nio.file.Files;
import java.nio.file.NoSuchFileException;
import java.nio.file.Path;

import static org.junit.Assert.*;

public class MaterialRenderStateTest {
    @Rule
    public TemporaryFolder temporaryFolder = new TemporaryFolder();

    // The standalone compiler reads the explicit shader input and preserves its last output on a missing input.
    @Test
    public void standaloneShaderInput() throws Exception {
        Path root = temporaryFolder.getRoot().toPath();
        Path source = temporaryFolder.newFolder("materials").toPath().resolve("test.material");
        Path shader = temporaryFolder.newFolder("compiled-shaders").toPath().resolve("input.spc");
        Path output = temporaryFolder.newFolder("output").toPath().resolve("test.materialc");
        Files.writeString(source, "name: \"test\" vertex_program: \"/v.vp\" fragment_program: \"/f.fp\"");
        Files.write(shader, ShaderDesc.newBuilder().setReflection(reflection()).build().toByteArray());
        String[] args = {source.toString(), shader.toString(), output.toString(), "logical.spc", root.toString()};

        MaterialBuilder.main(args);
        byte[] bytes = Files.readAllBytes(output);
        CompiledMaterial compiled = CompiledMaterial.parseFrom(bytes);
        assertEquals("/materials/logical.spc", compiled.getProgram());
        assertNull(MaterialDesc.getDescriptor().findFieldByName("program"));
        assertNull(MaterialDesc.getDescriptor().findFieldByName("render_state"));
        assertNull(CompiledMaterial.getDescriptor().findFieldByName("vertex_program"));
        assertNull(CompiledMaterial.getDescriptor().findFieldByName("vertex_constants"));
        assertEquals(1, compiled.getRenderState().getConstantsCount());

        Files.delete(shader);
        try {
            MaterialBuilder.main(args);
            fail("Expected the missing shader input to fail compilation");
        } catch (NoSuchFileException expected) {
            assertEquals(shader.toString(), expected.getFile());
        }
        assertArrayEquals(bytes, Files.readAllBytes(output));
    }

    private static ShaderDesc.ResourceType type(ShaderDesc.ShaderDataType type) {
        ShaderDesc.ResourceType.Builder builder = ShaderDesc.ResourceType.newBuilder();
        builder.setShaderType(type);
        return builder.build();
    }

    private static ShaderDesc.ShaderReflection reflection() {
        ShaderDesc.ResourceMember.Builder tint = ShaderDesc.ResourceMember.newBuilder();
        tint.setName("tint");
        tint.setNameHash(MurmurHash.hash64("tint"));
        tint.setType(type(ShaderDesc.ShaderDataType.SHADER_TYPE_VEC4));

        ShaderDesc.ResourceTypeInfo.Builder data = ShaderDesc.ResourceTypeInfo.newBuilder();
        data.setName("data");
        data.setNameHash(MurmurHash.hash64("data"));
        data.addMembers(tint);

        ShaderDesc.ResourceType.Builder bufferType = ShaderDesc.ResourceType.newBuilder();
        bufferType.setUseTypeIndex(true);
        bufferType.setTypeIndex(0);

        ShaderDesc.ResourceBinding.Builder uniformBuffer = ShaderDesc.ResourceBinding.newBuilder();
        uniformBuffer.setName("data");
        uniformBuffer.setNameHash(MurmurHash.hash64("data"));
        uniformBuffer.setType(bufferType);

        ShaderDesc.ResourceBinding.Builder instanceData = ShaderDesc.ResourceBinding.newBuilder();
        instanceData.setName("instance_data");
        instanceData.setNameHash(MurmurHash.hash64("instance_data"));
        instanceData.setStageFlags(1);
        instanceData.setType(type(ShaderDesc.ShaderDataType.SHADER_TYPE_VEC4));

        ShaderDesc.ResourceBinding.Builder texture = ShaderDesc.ResourceBinding.newBuilder();
        texture.setName("tex0");
        texture.setNameHash(MurmurHash.hash64("tex0"));
        texture.setType(type(ShaderDesc.ShaderDataType.SHADER_TYPE_SAMPLER2D));

        ShaderDesc.ShaderReflection.Builder builder = ShaderDesc.ShaderReflection.newBuilder();
        builder.addTypes(data);
        builder.addUniformBuffers(uniformBuffer);
        builder.addInputs(instanceData);
        builder.addTextures(texture);
        return builder.build();
    }

    private static MaterialDesc.Builder material() {
        DdfMath.Vector4.Builder tintValue = DdfMath.Vector4.newBuilder();
        tintValue.setX(0.25f);
        tintValue.setY(0.5f);
        tintValue.setZ(1);
        tintValue.setW(-2);

        MaterialDesc.Constant.Builder tint = MaterialDesc.Constant.newBuilder();
        tint.setName("tint");
        tint.setType(MaterialDesc.ConstantType.CONSTANT_TYPE_USER_COLOR);
        tint.addValue(tintValue);

        MaterialDesc.Sampler.Builder sampler = MaterialDesc.Sampler.newBuilder();
        sampler.setName("tex0");
        sampler.setWrapU(MaterialDesc.WrapMode.WRAP_MODE_REPEAT);
        sampler.setWrapV(MaterialDesc.WrapMode.WRAP_MODE_MIRRORED_REPEAT);
        sampler.setWrapW(MaterialDesc.WrapMode.WRAP_MODE_CLAMP_TO_EDGE);
        sampler.setFilterMin(MaterialDesc.FilterModeMin.FILTER_MODE_MIN_LINEAR_MIPMAP_LINEAR);
        sampler.setFilterMag(MaterialDesc.FilterModeMag.FILTER_MODE_MAG_NEAREST);
        sampler.setMaxAnisotropy(4);

        Graphics.VertexAttribute.Builder attribute = Graphics.VertexAttribute.newBuilder();
        attribute.setName("instance_data");
        attribute.setNameHash(MurmurHash.hash64("instance_data"));
        attribute.setSemanticType(Graphics.VertexAttribute.SemanticType.SEMANTIC_TYPE_NONE);
        attribute.setDataType(Graphics.VertexAttribute.DataType.TYPE_UNSIGNED_BYTE);
        attribute.setVectorType(Graphics.VertexAttribute.VectorType.VECTOR_TYPE_VEC4);
        attribute.setStepFunction(Graphics.VertexStepFunction.VERTEX_STEP_FUNCTION_INSTANCE);
        attribute.setCoordinateSpace(Graphics.CoordinateSpace.COORDINATE_SPACE_LOCAL);
        attribute.setNormalize(true);

        MaterialDesc.Builder builder = MaterialDesc.newBuilder();
        builder.setName("a");
        builder.setVertexProgram("");
        builder.setFragmentProgram("");
        builder.setVertexSpace(MaterialDesc.VertexSpace.VERTEX_SPACE_LOCAL);
        builder.addFragmentConstants(tint);
        builder.addSamplers(sampler);
        builder.addAttributes(attribute);
        return builder;
    }

    private static CompiledMaterial compile(MaterialDesc material, ShaderDesc.ShaderReflection reflection) throws Exception {
        MaterialDesc.PbrParameters pbr = MaterialDesc.PbrParameters.newBuilder().setHasParameters(true).setHasIridescence(true).build();
        return MaterialBuilder.buildCompiledMaterial(material, "/test.spc", reflection, false, pbr);
    }

    // Matches the engine's fixed vector without requiring a graphics backend or a shader compiler executable.
    @Test
    public void canonicalEncodingMatchesEngine() throws Exception {
        CompiledMaterial compiled = compile(material().build(), reflection());
        assertTrue(compiled.hasRenderState());
        assertTrue(compiled.getRenderState().hasRenderHash());
        assertEquals(0x7ebe2bcd9f493fdaL, compiled.getRenderState().getRenderHash());
        assertEquals(1, compiled.getRenderState().getConstantsCount());
        assertEquals(1, compiled.getRenderState().getValuesCount());
        assertEquals(1, compiled.getRenderState().getSamplersCount());
        assertEquals(1, compiled.getRenderState().getAttributesCount());
        assertEquals(compiled.getRenderState().getRenderHash(), compile(material().build(), reflection()).getRenderState().getRenderHash());
    }

    // The shared render library emits the existing graphics layout type with packed draw-local defaults.
    @Test
    public void attributeStateUsesGraphicsLayout() throws Exception {
        MaterialDesc.Builder input = material();
        Graphics.VertexAttribute.Builder attribute = input.getAttributesBuilder(0);
        attribute.setBinaryValues(ByteString.copyFrom(new byte[]{1, 2, 3, 4}));
        CompiledMaterial compiled = compile(input.build(), reflection());
        Graphics.VertexAttribute layout = compiled.getRenderState().getAttributes(0);
        assertEquals("instance_data", layout.getName());
        assertEquals(input.getAttributes(0).getNameHash(), layout.getNameHash());
        assertEquals(input.getAttributes(0).getDataType(), layout.getDataType());
        assertEquals(input.getAttributes(0).getVectorType(), layout.getVectorType());
        assertEquals(input.getAttributes(0).getStepFunction(), layout.getStepFunction());
        assertEquals(4, layout.getElementCount());
        assertEquals(attribute.getBinaryValues(), layout.getBinaryValues());
        assertFalse(layout.hasDoubleValues());
        assertFalse(layout.hasLongValues());
    }

    // Names, tags, paths, textures and instance defaults are not persistent shared draw settings.
    @Test
    public void metadataAndInstanceValuesAreExcluded() throws Exception {
        CompiledMaterial original = compile(material().build(), reflection());
        MaterialDesc.Builder changed = material();
        changed.setName("b");
        changed.addTags("shadow");
        MaterialDesc.Sampler.Builder sampler = changed.getSamplersBuilder(0);
        sampler.setTexture("/another.texturec");
        Graphics.VertexAttribute.Builder attribute = changed.getAttributesBuilder(0);
        attribute.setBinaryValues(ByteString.copyFrom(new byte[]{1, 2, 3, 4}));
        assertEquals(original.getRenderState().getRenderHash(), compile(changed.build(), reflection()).getRenderState().getRenderHash());
        MaterialDesc.Constant.Builder constant = changed.getFragmentConstantsBuilder(0);
        DdfMath.Vector4.Builder value = constant.getValueBuilder(0);
        value.setX(0.75f);
        assertNotEquals(original.getRenderState().getRenderHash(), compile(changed.build(), reflection()).getRenderState().getRenderHash());
    }

    // Optimized-out sampler declarations and their aliases must not change effective material compatibility.
    @Test
    public void unusedSamplersDoNotAffectRenderHash() throws Exception {
        CompiledMaterial original = compile(material().build(), reflection());
        MaterialDesc.Builder input = material();
        MaterialDesc.Sampler.Builder unusedSampler = input.getSamplers(0).toBuilder();
        unusedSampler.setName("unused");
        input.addSamplers(unusedSampler);
        CompiledMaterial compiled = compile(input.build(), reflection());
        assertEquals(1, compiled.getRenderState().getSamplersCount());
        assertEquals(original.getRenderState().getRenderHash(), compiled.getRenderState().getRenderHash());
        unusedSampler = input.getSamplersBuilder(1);
        unusedSampler.setWrapU(MaterialDesc.WrapMode.WRAP_MODE_CLAMP_TO_EDGE);
        unusedSampler.setMaxAnisotropy(16);
        assertEquals(original.getRenderState().getRenderHash(), compile(input.build(), reflection()).getRenderState().getRenderHash());
        MaterialDesc.Sampler.Builder sampler = input.getSamplersBuilder(0);
        sampler.setWrapU(MaterialDesc.WrapMode.WRAP_MODE_CLAMP_TO_EDGE);
        assertNotEquals(original.getRenderState().getRenderHash(), compile(input.build(), reflection()).getRenderState().getRenderHash());

        ShaderDesc.ShaderReflection.Builder reflection = reflection().toBuilder();
        reflection.clearTextures();
        ShaderDesc.ShaderReflection noTextures = reflection.build();
        compiled = compile(input.build(), noTextures);
        assertEquals(0, compiled.getRenderState().getSamplersCount());
        input.clearSamplers();
        assertEquals(compiled.getRenderState().getRenderHash(), compile(input.build(), noTextures).getRenderState().getRenderHash());
    }

    // Engine-owned skinning and morph samplers use fixed draw settings, not authored material sampler state.
    @Test
    public void internalSamplersDoNotAffectRenderHash() throws Exception {
        ShaderDesc.ShaderReflection.Builder reflection = reflection().toBuilder();
        MaterialDesc.Builder input = material();
        String[] internalSamplers = {"pose_matrix_cache", "morph_targets"};
        for (String name : internalSamplers) {
            ShaderDesc.ResourceBinding.Builder texture = ShaderDesc.ResourceBinding.newBuilder();
            texture.setName(name);
            texture.setNameHash(MurmurHash.hash64(name));
            texture.setType(type(ShaderDesc.ShaderDataType.SHADER_TYPE_SAMPLER2D));
            reflection.addTextures(texture);

            MaterialDesc.Sampler.Builder sampler = input.getSamplers(0).toBuilder();
            sampler.setName(name);
            input.addSamplers(sampler);
        }
        CompiledMaterial original = compile(material().build(), reflection.build());
        CompiledMaterial compiled = compile(input.build(), reflection.build());
        assertEquals(1, compiled.getRenderState().getSamplersCount());
        assertEquals(original.getRenderState().getRenderHash(), compiled.getRenderState().getRenderHash());
        for (int i = 1; i < input.getSamplersCount(); ++i) {
            MaterialDesc.Sampler.Builder sampler = input.getSamplersBuilder(i);
            sampler.setWrapU(MaterialDesc.WrapMode.WRAP_MODE_CLAMP_TO_EDGE);
            sampler.setFilterMin(MaterialDesc.FilterModeMin.FILTER_MODE_MIN_NEAREST);
            sampler.setMaxAnisotropy(16);
            assertEquals(original.getRenderState().getRenderHash(), compile(input.build(), reflection.build()).getRenderState().getRenderHash());
        }
        MaterialDesc.Sampler.Builder sampler = input.getSamplersBuilder(0);
        sampler.setMaxAnisotropy(16);
        assertNotEquals(original.getRenderState().getRenderHash(), compile(input.build(), reflection.build()).getRenderState().getRenderHash());
    }

    // Native and fallback variants, including surplus editor aliases, describe the same logical sampler state.
    @Test
    public void samplerAliasesDoNotAffectRenderHash() throws Exception {
        ShaderDesc.ShaderDataType[] samplerTypes = {
            ShaderDesc.ShaderDataType.SHADER_TYPE_SAMPLER2D,
            ShaderDesc.ShaderDataType.SHADER_TYPE_SAMPLER2D_ARRAY,
            ShaderDesc.ShaderDataType.SHADER_TYPE_TEXTURE2D_ARRAY
        };
        for (ShaderDesc.ShaderDataType samplerType : samplerTypes) {
            ShaderDesc.ShaderReflection.Builder reflection = reflection().toBuilder();
            ShaderDesc.ResourceBinding.Builder texture = reflection.getTexturesBuilder(0);
            texture.setType(type(samplerType));
            MaterialDesc.Builder input = material();
            input.setMaxPageCount(2);
            MaterialDesc.PbrParameters pbr = MaterialDesc.PbrParameters.getDefaultInstance();
            CompiledMaterial original = MaterialBuilder.buildCompiledMaterial(input.build(), "/native.spc", reflection.build(), false, pbr);
            CompiledMaterial compiled = MaterialBuilder.buildCompiledMaterial(input.build(), "/fallback.spc", reflection.build(), true, pbr);
            assertEquals(original.getRenderState(), compiled.getRenderState());
            int expectedAliases = samplerType == ShaderDesc.ShaderDataType.SHADER_TYPE_SAMPLER2D ? 0 : 2;
            assertEquals(expectedAliases, compiled.getSamplerBindings(0).getNameIndirectionsCount());
            MaterialDesc.Sampler.Builder sampler = input.getSamplersBuilder(0);
            sampler.setMaxAnisotropy(8);
            assertNotEquals(compiled.getRenderState().getRenderHash(), MaterialBuilder.buildCompiledMaterial(input.build(), "/fallback.spc", reflection.build(), true, pbr).getRenderState().getRenderHash());
        }
    }

    // Bob and the editor share alias generation: only active arrays with a fallback variant get aliases.
    @Test
    public void fallbackAliasesFollowShaderVariantsAndReflection() throws Exception {
        MaterialDesc.Builder input = material();
        input.setMaxPageCount(2);
        MaterialDesc.Sampler.Builder arraySampler = input.getSamplers(0).toBuilder();
        arraySampler.setName("array");
        input.addSamplers(arraySampler);
        MaterialDesc.Sampler.Builder unusedSampler = input.getSamplers(0).toBuilder();
        unusedSampler.setName("unused");
        input.addSamplers(unusedSampler);
        ShaderDesc.ShaderReflection.Builder reflection = reflection().toBuilder();
        ShaderDesc.ResourceBinding.Builder texture = ShaderDesc.ResourceBinding.newBuilder();
        texture.setName("array");
        texture.setNameHash(MurmurHash.hash64("array"));
        texture.setType(type(ShaderDesc.ShaderDataType.SHADER_TYPE_SAMPLER2D_ARRAY));
        reflection.addTextures(texture);

        ShaderDesc.Shader.Builder fragmentShader = ShaderDesc.Shader.newBuilder();
        fragmentShader.setSource(ByteString.EMPTY);
        fragmentShader.setShaderType(ShaderDesc.ShaderType.SHADER_TYPE_FRAGMENT);
        fragmentShader.setLanguage(ShaderDesc.Language.LANGUAGE_GLES_SM100);
        fragmentShader.setVariantTextureArray(true);

        ShaderDesc.Builder shader = ShaderDesc.newBuilder();
        shader.setReflection(reflection);
        shader.addShaders(fragmentShader);

        MaterialDesc.PbrParameters pbr = MaterialDesc.PbrParameters.getDefaultInstance();
        CompiledMaterial fallback = MaterialBuilder.buildCompiledMaterial(input.build(), "/test.spc", reflection.build(), MaterialBuilder.hasTextureArrayFallback(shader.build()), pbr);
        assertEquals(2, fallback.getSamplerBindingsCount());
        assertEquals(0, fallback.getSamplerBindings(0).getNameIndirectionsCount());
        assertEquals(java.util.List.of(MurmurHash.hash64("array_0"), MurmurHash.hash64("array_1")),
                fallback.getSamplerBindings(1).getNameIndirectionsList());
        shader.getShadersBuilder(0).setVariantTextureArray(false);
        CompiledMaterial nativeArray = MaterialBuilder.buildCompiledMaterial(input.build(), "/test.spc", reflection.build(), MaterialBuilder.hasTextureArrayFallback(shader.build()), pbr);
        assertEquals(0, nativeArray.getSamplerBindings(1).getNameIndirectionsCount());
        assertEquals(fallback.getRenderState(), nativeArray.getRenderState());
        assertEquals(fallback.getRenderState().getRenderHash(), nativeArray.getRenderState().getRenderHash());
    }

    // Omitted constants and explicitly authored zero defaults normalize to the same reflected value array.
    @Test
    public void defaultsAndStageMerging() throws Exception {
        MaterialDesc.Builder input = material();
        input.clearFragmentConstants();
        CompiledMaterial original = compile(input.build(), reflection());
        MaterialDesc.Constant.Builder fragmentConstant = MaterialDesc.Constant.newBuilder();
        fragmentConstant.setName("tint");
        fragmentConstant.setType(MaterialDesc.ConstantType.CONSTANT_TYPE_USER);
        input.addFragmentConstants(fragmentConstant);
        assertEquals(original.getRenderState().getRenderHash(), compile(input.build(), reflection()).getRenderState().getRenderHash());
        DdfMath.Vector4.Builder value = DdfMath.Vector4.newBuilder();
        value.setX(1);
        fragmentConstant = input.getFragmentConstantsBuilder(0);
        fragmentConstant.addValue(value);
        MaterialDesc.Constant.Builder vertexConstant = MaterialDesc.Constant.newBuilder();
        vertexConstant.setName("tint");
        vertexConstant.setType(MaterialDesc.ConstantType.CONSTANT_TYPE_USER);
        vertexConstant.addValue(DdfMath.Vector4.getDefaultInstance());
        input.addVertexConstants(vertexConstant);
        assertEquals(original.getRenderState().getRenderHash(), compile(input.build(), reflection()).getRenderState().getRenderHash());
    }
}
