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

import java.io.*;
import java.nio.file.Files;
import java.nio.file.Path;
import java.nio.file.Paths;
import java.util.ArrayList;
import java.util.EnumSet;
import java.util.HashMap;
import java.util.List;

import com.dynamo.bob.fs.IResource;
import com.dynamo.bob.fs.ResourceUtil;

import com.dynamo.bob.pipeline.ShaderUtil.VariantTextureArrayFallback;
import com.dynamo.bob.util.MurmurHash;
import com.dynamo.bob.Task;
import com.dynamo.graphics.proto.Graphics;
import com.dynamo.graphics.proto.Graphics.ShaderDesc;
import com.dynamo.graphics.proto.Graphics.VertexAttribute;
import com.dynamo.render.proto.Material.CompiledMaterial;
import com.dynamo.render.proto.Material.MaterialDesc;
import com.dynamo.render.proto.Material.MaterialRenderState;
import com.dynamo.bob.BuilderParams;
import com.dynamo.bob.CompileExceptionError;
import com.dynamo.bob.ProtoBuilder;
import com.dynamo.bob.ProtoParams;

// For tests
import com.google.protobuf.TextFormat;

@ProtoParams(srcClass = MaterialDesc.class, messageClass = CompiledMaterial.class)
@BuilderParams(name = "Material", inExts = {".material"}, outExt = ".materialc")
public class MaterialBuilder extends ProtoBuilder<MaterialDesc.Builder> {


    // This is the uniform name we are looking for in the reflection:
    private static final String PBR_MATERIAL_NAME = "PbrMaterial";
    private static final String[] PBR_COMMON_MEMBERS = {
        "pbrAlphaCutoffAndDoubleSidedAndIsUnlit",
        "pbrCommonTextures",
        "pbrEmissiveFactorAndStrength",
        "pbrNormalScaleAndOcclusionStrength",
    };

    public static enum PbrParameterType
    {
        PBR_PARAMETER_TYPE_METALLIC_ROUGHNESS("PbrMetallicRoughness", "baseColorFactor", "metallicAndRoughnessFactor", "metallicRoughnessTextures"),
        PBR_PARAMETER_TYPE_SPECULAR_GLOSSINESS("PbrSpecularGlossiness", "diffuseFactor", "specularAndSpecularGlossinessFactor", "specularGlossinessTextures"),
        PBR_PARAMETER_TYPE_CLEARCOAT("PbrClearCoat", "clearCoatAndClearCoatRoughnessFactor", "clearCoatTextures"),
        PBR_PARAMETER_TYPE_TRANSMISSION("PbrTransmission", "transmissionFactor", "transmissionTextures"),
        PBR_PARAMETER_TYPE_IOR("PbrIor", "ior"),
        PBR_PARAMETER_TYPE_SPECULAR("PbrSpecular", "specularColorAndSpecularFactor", "specularTextures"),
        PBR_PARAMETER_TYPE_VOLUME("PbrVolume", "thicknessFactorAndAttenuationColor", "attenuationDistance", "volumeTextures"),
        PBR_PARAMETER_TYPE_SHEEN("PbrSheen", "sheenColorAndRoughnessFactor", "sheenTextures"),
        PBR_PARAMETER_TYPE_EMISSIVE_STRENGTH("PbrEmissiveStrength", "emissiveStrength"),
        PBR_PARAMETER_TYPE_IRIDESCENCE("PbrIridescence", "iridescenceFactorAndIorAndThicknessMinMax", "iridescenceTextures");

        private final String structName;
        private final String memberName;
        private final String[] members;

        PbrParameterType(String structName, String... members) {
            this.structName = structName;
            this.memberName = "p" + structName.substring(1);
            this.members = members;
        }
    }

    private static final HashMap<String, PbrParameterType> pbrStructNameToParameterType = new HashMap<>();
    static {
        for (PbrParameterType type : PbrParameterType.values()) {
            pbrStructNameToParameterType.put(type.structName, type);
        }
    }

    private static void migrateTexturesToSamplers(MaterialDesc.Builder materialBuilder) {
        List<MaterialDesc.Sampler> samplers = materialBuilder.getSamplersList();

        for (String texture : materialBuilder.getTexturesList()) {
            // Cannot migrate textures that are already in samplers
            if (samplers.stream().anyMatch(sampler -> sampler.getName().equals(texture))) {
                continue;
            }

            MaterialDesc.Sampler.Builder samplerBuilder = MaterialDesc.Sampler.newBuilder();
            samplerBuilder.setName(texture);
            samplerBuilder.setWrapU(MaterialDesc.WrapMode.WRAP_MODE_CLAMP_TO_EDGE);
            samplerBuilder.setWrapV(MaterialDesc.WrapMode.WRAP_MODE_CLAMP_TO_EDGE);
            samplerBuilder.setFilterMin(MaterialDesc.FilterModeMin.FILTER_MODE_MIN_LINEAR);
            samplerBuilder.setFilterMag(MaterialDesc.FilterModeMag.FILTER_MODE_MAG_LINEAR);
            materialBuilder.addSamplers(samplerBuilder);
        }

        materialBuilder.clearTextures();
    }

    private static void buildVertexAttributes(MaterialDesc.Builder materialBuilder) throws CompileExceptionError {
        for (int i=0; i < materialBuilder.getAttributesCount(); i++) {
            VertexAttribute materialAttribute = materialBuilder.getAttributes(i);
            materialBuilder.setAttributes(i, GraphicsUtil.buildVertexAttribute(materialAttribute, materialAttribute));
        }
    }

    public static String getShaderName(String vertexProgram, String fragmentProgram, int maxPageCount, String ext) {
        long shaderProgramHash = MurmurHash.hash64(vertexProgram + fragmentProgram + maxPageCount);
        return String.format("shader_%d%s", shaderProgramHash, ext);
    }

    private static String getShaderName(MaterialDesc.Builder fromBuilder, String ext) {
        return getShaderName(fromBuilder.getVertexProgram(), fromBuilder.getFragmentProgram(), fromBuilder.getMaxPageCount(), ext);
    }

    private IResource getShaderProgram(MaterialDesc.Builder fromBuilder) {
        String shaderPath = getShaderName(fromBuilder, ShaderProgramBuilderBundle.EXT);
        return this.project.getResource(shaderPath);
    }

    @Override
    public Task create(IResource input) throws IOException, CompileExceptionError {
        MaterialDesc.Builder materialBuilder = getSrcBuilder(input);

        // The material should depend on the finally built shader resource file
        // that is a combination of one or more shader modules
        IResource shaderResource = getShaderProgram(materialBuilder);
        IResource shaderResourceOut = shaderResource.disableMinifyPath().changeExt(ShaderProgramBuilderBundle.EXT_OUT);

        IShaderCompiler.CompileOptions compileOptions = new IShaderCompiler.CompileOptions();
        compileOptions.maxPageCount = materialBuilder.getMaxPageCount();
        ShaderProgramBuilderBundle.ModuleBundle modules = ShaderProgramBuilderBundle.createBundle();
        modules.addModule(materialBuilder.getVertexProgram());
        modules.addModule(materialBuilder.getFragmentProgram());
        modules.setCompileOptions(compileOptions);

        shaderResourceOut.setContent(modules.toByteArray());

        Task.TaskBuilder materialTaskBuilder = Task.newBuilder(this)
                .setName(params.name())
                .addInput(input)
                .addOutput(input.changeExt(params.outExt()));

        createSubTask(shaderResourceOut, materialTaskBuilder);

        return materialTaskBuilder.build();
    }

    public static boolean hasTextureArrayFallback(ShaderDesc shader) {
        return shader.getShadersList().stream().anyMatch(ShaderDesc.Shader::getVariantTextureArray);
    }

    private static void addPbrParameter(MaterialDesc.PbrParameters.Builder pbrParametersBuilder, PbrParameterType type) {
        switch(type) {
            case PBR_PARAMETER_TYPE_METALLIC_ROUGHNESS -> pbrParametersBuilder.setHasMetallicRoughness(true);
            case PBR_PARAMETER_TYPE_SPECULAR_GLOSSINESS -> pbrParametersBuilder.setHasSpecularGlossiness(true);
            case PBR_PARAMETER_TYPE_CLEARCOAT -> pbrParametersBuilder.setHasClearcoat(true);
            case PBR_PARAMETER_TYPE_TRANSMISSION -> pbrParametersBuilder.setHasTransmission(true);
            case PBR_PARAMETER_TYPE_IOR -> pbrParametersBuilder.setHasIor(true);
            case PBR_PARAMETER_TYPE_SPECULAR -> pbrParametersBuilder.setHasSpecular(true);
            case PBR_PARAMETER_TYPE_VOLUME -> pbrParametersBuilder.setHasVolume(true);
            case PBR_PARAMETER_TYPE_SHEEN -> pbrParametersBuilder.setHasSheen(true);
            case PBR_PARAMETER_TYPE_EMISSIVE_STRENGTH -> pbrParametersBuilder.setHasEmissiveStrength(true);
            case PBR_PARAMETER_TYPE_IRIDESCENCE -> pbrParametersBuilder.setHasIridescence(true);
        }
    }

    private static boolean isPbrVec4(ShaderDesc.ResourceMember member, String name, int offset) {
        return member.getName().equals(name) && !member.getType().getUseTypeIndex() &&
                member.getType().getShaderType() == ShaderDesc.ShaderDataType.SHADER_TYPE_VEC4 &&
                member.getElementCount() <= 1 && member.getOffset() == offset;
    }

    private static ShaderDesc.ResourceTypeInfo getPbrStruct(ShaderDesc.ShaderReflection reflection, ShaderDesc.ResourceType type) {
        if (!type.getUseTypeIndex() || type.getTypeIndex() < 0 || type.getTypeIndex() >= reflection.getTypesCount()) {
            return null;
        }
        return reflection.getTypes(type.getTypeIndex());
    }

    // Whole-struct uploads are only safe for this layout. Other custom layouts retain named constants.
    private static boolean hasFixedPbrLayout(ShaderDesc.ShaderReflection reflection, ShaderDesc.ResourceBinding resource,
            ShaderDesc.ResourceTypeInfo material) {
        int commonSize = PBR_COMMON_MEMBERS.length * 16;
        if (material.getMembersCount() < PBR_COMMON_MEMBERS.length || resource.getBlockSize() < commonSize || resource.getElementCount() > 1) {
            return false;
        }
        for (int i = 0; i < PBR_COMMON_MEMBERS.length; ++i) {
            if (!isPbrVec4(material.getMembers(i), PBR_COMMON_MEMBERS[i], i * 16)) {
                return false;
            }
        }

        EnumSet<PbrParameterType> seen = EnumSet.noneOf(PbrParameterType.class);
        ArrayList<int[]> ranges = new ArrayList<>();
        for (int i = PBR_COMMON_MEMBERS.length; i < material.getMembersCount(); ++i) {
            ShaderDesc.ResourceMember member = material.getMembers(i);
            ShaderDesc.ResourceTypeInfo struct = getPbrStruct(reflection, member.getType());
            PbrParameterType parameter = struct == null ? null : pbrStructNameToParameterType.get(struct.getName());
            if (parameter == null || !seen.add(parameter) || !member.getName().equals(parameter.memberName) || member.getElementCount() > 1) {
                return false;
            }
            if (struct.getMembersCount() != parameter.members.length) {
                return false;
            }
            for (int j = 0; j < parameter.members.length; ++j) {
                if (!isPbrVec4(struct.getMembers(j), parameter.members[j], j * 16)) {
                    return false;
                }
            }

            int offset = member.getOffset();
            int size = parameter.members.length * 16;
            if (offset < commonSize || offset % 16 != 0 || offset > resource.getBlockSize() - size) {
                return false;
            }
            for (int[] range : ranges) {
                if (offset < range[1] && offset + size > range[0]) {
                    return false;
                }
            }
            ranges.add(new int[] { offset, offset + size });
        }
        return true;
    }

    public static MaterialDesc.PbrParameters makePbrParametersProtoMessage(Graphics.ShaderDesc.ShaderReflection shaderReflection) {
        if (shaderReflection == null) {
            return null;
        }
        MaterialDesc.PbrParameters.Builder parameters = MaterialDesc.PbrParameters.newBuilder();
        boolean hasFixedLayout = true;
        for (ShaderDesc.ResourceBinding resource : shaderReflection.getUniformBuffersList()) {
            ShaderDesc.ResourceTypeInfo material = getPbrStruct(shaderReflection, resource.getType());
            if (material == null || !material.getName().equals(PBR_MATERIAL_NAME)) {
                continue;
            }
            hasFixedLayout &= hasFixedPbrLayout(shaderReflection, resource, material);
            parameters.setHasParameters(true);
            for (ShaderDesc.ResourceMember member : material.getMembersList()) {
                ShaderDesc.ResourceTypeInfo struct = getPbrStruct(shaderReflection, member.getType());
                PbrParameterType parameter = struct == null ? null : pbrStructNameToParameterType.get(struct.getName());
                if (parameter != null) {
                    addPbrParameter(parameters, parameter);
                }
            }
        }
        return parameters.getHasParameters() ? parameters.setHasFixedLayout(hasFixedLayout).build() : null;
    }

    // Bob and the editor pass the authored material and the resolved program path through the same compiler.
    public static CompiledMaterial compileMaterial(MaterialDesc source, String program, ShaderDesc.ShaderReflection reflection,
                                                    boolean textureArrayFallback) throws CompileExceptionError {
        MaterialDesc.Builder material = source.toBuilder();
        migrateTexturesToSamplers(material);
        buildVertexAttributes(material);
        MaterialDesc.PbrParameters pbr = makePbrParametersProtoMessage(reflection);
        return buildCompiledMaterial(material.build(), program, reflection, textureArrayFallback,
                pbr == null ? MaterialDesc.PbrParameters.getDefaultInstance() : pbr);
    }

    static CompiledMaterial buildCompiledMaterial(MaterialDesc material, String program, ShaderDesc.ShaderReflection reflection,
                                                  boolean textureArrayFallback, MaterialDesc.PbrParameters pbr) throws CompileExceptionError {
        byte[] bytes = RenderJni.BuildMaterialRenderState(material.toByteArray(), reflection.toByteArray(), pbr.toByteArray());
        if (bytes == null) {
            throw new CompileExceptionError("Unable to compile material render state");
        }
        MaterialRenderState.Builder state;
        try {
            state = MaterialRenderState.newBuilder().mergeFrom(bytes);
        } catch (com.google.protobuf.InvalidProtocolBufferException e) {
            throw new IllegalStateException("Invalid native material render state", e);
        }

        HashMap<Long, VertexAttribute> attributes = new HashMap<>();
        for (VertexAttribute attribute : material.getAttributesList()) {
            attributes.put(attribute.getNameHash(), attribute);
        }
        for (VertexAttribute.Builder layout : state.getAttributesBuilderList()) {
            VertexAttribute attribute = attributes.get(layout.getNameHash());
            if (attribute != null) {
                layout.setName(attribute.getName()).setBinaryValues(attribute.getBinaryValues());
            }
        }

        CompiledMaterial.Builder compiled = CompiledMaterial.newBuilder()
                .setName(material.getName()).addAllTags(material.getTagsList())
                .setProgram(program).setMaxPageCount(material.getMaxPageCount()).setRenderState(state);
        HashMap<Long, Integer> samplerIndices = new HashMap<>();
        for (int i = 0; i < state.getSamplersCount(); ++i) {
            samplerIndices.put(state.getSamplers(i).getNameHash(), i);
        }
        HashMap<Long, ShaderDesc.ShaderDataType> textureTypes = new HashMap<>();
        for (ShaderDesc.ResourceBinding texture : reflection.getTexturesList()) {
            textureTypes.put(texture.getNameHash(), texture.getType().getShaderType());
        }
        for (MaterialDesc.Sampler sampler : material.getSamplersList()) {
            long nameHash = MurmurHash.hash64(sampler.getName());
            Integer index = samplerIndices.get(nameHash);
            if (index == null) {
                continue;
            }
            CompiledMaterial.SamplerBinding.Builder binding = compiled.addSamplerBindingsBuilder().setSamplerIndex(index);
            if (!sampler.getTexture().isEmpty()) {
                binding.setTexture(ProtoBuilders.replaceTextureName(sampler.getTexture()));
            }
            ShaderDesc.ShaderDataType type = textureTypes.get(nameHash);
            if (textureArrayFallback && (type == ShaderDesc.ShaderDataType.SHADER_TYPE_SAMPLER2D_ARRAY ||
                    type == ShaderDesc.ShaderDataType.SHADER_TYPE_TEXTURE2D_ARRAY)) {
                for (int page = 0; page < material.getMaxPageCount(); ++page) {
                    binding.addNameIndirections(MurmurHash.hash64(VariantTextureArrayFallback.samplerNameToSliceSamplerName(sampler.getName(), page)));
                }
            }
        }
        return compiled.build();
    }

    @Override
    public void build(Task task) throws CompileExceptionError, IOException {
        IResource res = task.firstInput();
        IResource resShader = task.input(1);

        MaterialDesc.Builder materialBuilder = getSrcBuilder(res);

        BuilderUtil.checkResource(this.project, res, "vertex program", materialBuilder.getVertexProgram());
        BuilderUtil.checkResource(this.project, res, "fragment program", materialBuilder.getFragmentProgram());

        IResource shaderResource = getShaderProgram(materialBuilder);
        String program = ResourceUtil.minifyPathAndChangeExt(shaderResource.getPath(), ".spc");
        ShaderDesc shader = ShaderDesc.parseFrom(resShader.getContent());
        CompiledMaterial material = compileMaterial(materialBuilder.build(), program, shader.getReflection(), hasTextureArrayFallback(shader));
        task.output(0).setContent(material.toByteArray());
    }

    // Running standalone:
    // java -classpath $DYNAMO_HOME/share/java/bob-light.jar com.dynamo.bob.pipeline.MaterialBuilder <path-in.material> <path-in.spc> <path-out.materialc> <shader-name> <content-root>
    public static void main(String[] args) throws IOException, CompileExceptionError {

        System.setProperty("java.awt.headless", "true");

        Path materialPath = Paths.get(args[0]);
        Path shaderPath = Paths.get(args[1]);
        Path outputPath = Paths.get(args[2]);
        Path contentRoot = Paths.get(args.length >= 5 ? args[4] : ".").toAbsolutePath();

        MaterialDesc.Builder materialBuilder = MaterialDesc.newBuilder();
        try (Reader reader = Files.newBufferedReader(materialPath)) {
            TextFormat.merge(reader, materialBuilder);
        }

        String shaderName = args.length >= 4 ? args[3] : getShaderName(materialBuilder, ".spc");
        Path projectPath = contentRoot.relativize(materialPath.toAbsolutePath().resolveSibling(shaderName));
        String program = "/" + projectPath.toString().replace(File.separatorChar, '/');
        ShaderDesc shader = ShaderDesc.parseFrom(Files.readAllBytes(shaderPath));
        CompiledMaterial compiled = compileMaterial(materialBuilder.build(), program, shader.getReflection(), hasTextureArrayFallback(shader));
        Files.write(outputPath, compiled.toByteArray());
    }
}
