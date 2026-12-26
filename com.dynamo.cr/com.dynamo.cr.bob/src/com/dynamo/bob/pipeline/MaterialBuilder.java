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
import java.util.Collection;
import java.util.EnumSet;
import java.util.HashMap;
import java.util.List;
import java.util.Set;
import java.util.TreeSet;

import com.dynamo.bob.fs.GltfMaterialResource;
import com.dynamo.bob.fs.IResource;
import com.dynamo.bob.fs.ResourceUtil;
import com.dynamo.bob.logging.Logger;

import com.dynamo.bob.pipeline.ShaderUtil.VariantTextureArrayFallback;
import com.dynamo.bob.util.MurmurHash;
import com.dynamo.bob.Task;
import com.dynamo.graphics.proto.Graphics;
import com.dynamo.graphics.proto.Graphics.ShaderDesc;
import com.dynamo.graphics.proto.Graphics.VertexAttribute;
import com.dynamo.render.proto.Material.MaterialDesc;
import com.dynamo.bob.BuilderParams;
import com.dynamo.bob.CompileExceptionError;
import com.dynamo.bob.ProtoBuilder;
import com.dynamo.bob.ProtoParams;

// For tests
import com.google.protobuf.TextFormat;

@ProtoParams(srcClass = MaterialDesc.class, messageClass = MaterialDesc.class)
@BuilderParams(name = "Material", inExts = {".material"}, outExt = ".materialc")
public class MaterialBuilder extends ProtoBuilder<MaterialDesc.Builder> {

    private static final Logger logger = Logger.getLogger(MaterialBuilder.class.getName());

    // The engine binds these model samplers itself, so materials don't have to declare them.
    private static final Set<String> ENGINE_BOUND_SAMPLERS = Set.of("pose_matrix_cache", "morph_targets");

    // Samplers that the font renderer binds by name.
    private static final String GLYPH_SAMPLER = "texture_sampler";
    private static final String FONT_EFFECTS_SAMPLER = "font_effects";

    // This is the uniform name we are looking for in the reflection:
    private static final String PBR_MATERIAL_NAME = "PbrMaterial";
    private static final String[] PBR_COMMON_MEMBERS = {
        "pbrAlphaCutoffAndDoubleSidedAndIsUnlit",
        "pbrCommonTextures",
        "pbrEmissiveFactorAndStrength",
        "pbrNormalScaleAndOcclusionStrength",
    };

    public static enum PbrParameterType {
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

        PbrParameterType(String structName, String ... members) {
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

    private static MaterialDesc.Sampler createDefaultSampler(String name) {
        return MaterialDesc.Sampler.newBuilder()
                .setName(name)
                .setWrapU(MaterialDesc.WrapMode.WRAP_MODE_CLAMP_TO_EDGE)
                .setWrapV(MaterialDesc.WrapMode.WRAP_MODE_CLAMP_TO_EDGE)
                .setFilterMin(MaterialDesc.FilterModeMin.FILTER_MODE_MIN_LINEAR)
                .setFilterMag(MaterialDesc.FilterModeMag.FILTER_MODE_MAG_LINEAR)
                .build();
    }

    private static void migrateTexturesToSamplers(MaterialDesc.Builder materialBuilder) {
        List<MaterialDesc.Sampler> samplers = materialBuilder.getSamplersList();

        for (String texture : materialBuilder.getTexturesList()) {
            // Cannot migrate textures that are already in samplers
            if (samplers.stream().anyMatch(sampler -> sampler.getName().equals(texture))) {
                continue;
            }

            materialBuilder.addSamplers(createDefaultSampler(texture));
        }

        materialBuilder.clearTextures();
    }

    private static void buildVertexAttributes(MaterialDesc.Builder materialBuilder) throws CompileExceptionError {
        for (int i = 0; i < materialBuilder.getAttributesCount(); i++) {
            VertexAttribute materialAttribute = materialBuilder.getAttributes(i);
            materialBuilder.setAttributes(i, GraphicsUtil.buildVertexAttribute(materialAttribute, materialAttribute));
        }
    }

    private static void buildSamplers(MaterialDesc.Builder materialBuilder) throws CompileExceptionError {
        for (int i = 0; i < materialBuilder.getSamplersCount(); i++) {
            MaterialDesc.Sampler sampler = materialBuilder.getSamplers(i);
            materialBuilder.setSamplers(i, GraphicsUtil.buildSampler(sampler));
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

    private static void applyVariantTextureArray(MaterialDesc.Builder materialBuilder, ShaderDesc.Builder shaderBuilder) {
        for (ShaderDesc.Shader shader : shaderBuilder.getShadersList()) {
            if (shader.getVariantTextureArray()) {
                for (ShaderDesc.ResourceBinding resourceBinding : shaderBuilder.getReflection().getTexturesList()) {
                    if (resourceBinding.getType().getShaderType() == ShaderDesc.ShaderDataType.SHADER_TYPE_SAMPLER2D_ARRAY
                            || resourceBinding.getType().getShaderType() == ShaderDesc.ShaderDataType.SHADER_TYPE_TEXTURE2D_ARRAY) {

                        MaterialDesc.Sampler.Builder samplerBuilder = getSamplerBuilder(materialBuilder.getSamplersBuilderList(), resourceBinding.getName());

                        if (samplerBuilder != null) {
                            for (int i = 0; i < materialBuilder.getMaxPageCount(); i++) {
                                samplerBuilder.addNameIndirections(MurmurHash.hash64(VariantTextureArrayFallback.samplerNameToSliceSamplerName(resourceBinding.getName(), i)));
                            }
                        }
                    }
                }
                break;
            }
        }
    }

    private static void addPbrParameter(MaterialDesc.PbrParameters.Builder pbrParametersBuilder, PbrParameterType type) {
        switch (type) {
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
        return member.getName().equals(name) && !member.getType().getUseTypeIndex()
            && member.getType().getShaderType() == ShaderDesc.ShaderDataType.SHADER_TYPE_VEC4
            && member.getElementCount() <= 1 && member.getOffset() == offset;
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

    /**
     * Returns the textures the shaders sample that the material doesn't declare as samplers, sorted by name
     * so that the result doesn't depend on the reflection order.
     */
    static List<String> getUndeclaredSamplerNames(Collection<String> declaredSamplerNames, ShaderDesc.ShaderReflection shaderReflection) {
        Set<String> undeclared = new TreeSet<>();
        if (shaderReflection == null) {
            return new ArrayList<>(undeclared);
        }
        for (ShaderDesc.ResourceBinding texture : shaderReflection.getTexturesList()) {
            String name = texture.getName();
            if (texture.getType().getShaderType() == ShaderDesc.ShaderDataType.SHADER_TYPE_SAMPLER ||
                    ENGINE_BOUND_SAMPLERS.contains(name) || declaredSamplerNames.contains(name)) {
                continue;
            }
            undeclared.add(name);
        }
        return new ArrayList<>(undeclared);
    }

    private static String getUndeclaredSamplersMessage(String materialPath, List<String> undeclaredSamplerNames) {
        return String.format("Material %s uses samplers that it doesn't declare: %s. Add them to the material's samplers to set their filter and wrap modes.",
                materialPath, String.join(", ", undeclaredSamplerNames));
    }

    /**
     * Returns the samplers to add to a built font material: the glyph cache sampler, if the shader reads both it and
     * the font effects but the material doesn't declare it. Without a declaration the font effects sampler
     * in the builtin vertex shaders can take the texture unit the glyph cache is bound to.
     */
    public static List<MaterialDesc.Sampler> getImplicitSamplers(Collection<String> declaredSamplerNames, ShaderDesc.ShaderReflection shaderReflection) {
        if (shaderReflection == null || declaredSamplerNames.contains(GLYPH_SAMPLER)) {
            return List.of();
        }
        boolean readsGlyphs = false;
        boolean readsFontEffects = false;
        for (ShaderDesc.ResourceBinding texture : shaderReflection.getTexturesList()) {
            ShaderDesc.ShaderDataType type = texture.getType().getShaderType();
            readsFontEffects |= texture.getName().equals(FONT_EFFECTS_SAMPLER);
            readsGlyphs |= texture.getName().equals(GLYPH_SAMPLER) &&
                    (type == ShaderDesc.ShaderDataType.SHADER_TYPE_SAMPLER2D || type == ShaderDesc.ShaderDataType.SHADER_TYPE_TEXTURE2D);
        }
        return readsGlyphs && readsFontEffects ? List.of(createDefaultSampler(GLYPH_SAMPLER)) : List.of();
    }

    private static List<String> getDeclaredSamplerNames(MaterialDesc.Builder materialBuilder) {
        List<String> declaredSamplerNames = new ArrayList<>();
        for (MaterialDesc.Sampler sampler : materialBuilder.getSamplersList()) {
            declaredSamplerNames.add(sampler.getName());
        }
        return declaredSamplerNames;
    }

    private static void warnUndeclaredSamplers(IResource material, MaterialDesc.Builder materialBuilder, ShaderDesc.Builder shaderBuilder) {
        String materialPath = material.getPath().startsWith("/") ? material.getPath() : "/" + material.getPath();
        // Projects can't change the builtin materials or the ones generated from glTF files.
        if (materialPath.startsWith("/builtins/") || material instanceof GltfMaterialResource) {
            return;
        }
        List<String> undeclaredSamplerNames = getUndeclaredSamplerNames(getDeclaredSamplerNames(materialBuilder), shaderBuilder.getReflection());
        if (!undeclaredSamplerNames.isEmpty()) {
            logger.warning("%s", getUndeclaredSamplersMessage(materialPath, undeclaredSamplerNames));
        }
    }

    private static void buildPbrParameters(MaterialDesc.Builder materialBuilder, ShaderDesc.Builder shaderBuilder) {
        MaterialDesc.PbrParameters builtPbrParameters = makePbrParametersProtoMessage(shaderBuilder.getReflection());
        if (builtPbrParameters != null) {
            materialBuilder.setPbrParameters(builtPbrParameters);
        }
    }

    // Auxiliary data is constructed here for the materialBuilder.
    // It is used for both the stand-alone invocation and during project building.
    private static MaterialDesc finalizeMaterial(MaterialDesc.Builder materialBuilder, ShaderDesc.Builder shaderBuilder) throws CompileExceptionError {
        migrateTexturesToSamplers(materialBuilder);
        if (shaderBuilder != null) {
            materialBuilder.addAllSamplers(getImplicitSamplers(getDeclaredSamplerNames(materialBuilder), shaderBuilder.getReflection()));
        }
        buildVertexAttributes(materialBuilder);
        buildSamplers(materialBuilder);
        if (shaderBuilder != null) {
            applyVariantTextureArray(materialBuilder, shaderBuilder);
            buildPbrParameters(materialBuilder, shaderBuilder);
        }
        return materialBuilder.build();
    }

    @Override
    public void build(Task task) throws CompileExceptionError, IOException {
        IResource res = task.firstInput();
        IResource resShader = task.input(1);

        MaterialDesc.Builder materialBuilder = getSrcBuilder(res);

        BuilderUtil.checkResource(this.project, res, "vertex program", materialBuilder.getVertexProgram());
        BuilderUtil.checkResource(this.project, res, "fragment program", materialBuilder.getFragmentProgram());

        getShaderProgram(materialBuilder);
        IResource shaderResource = getShaderProgram(materialBuilder);

        materialBuilder.setProgram(ResourceUtil.minifyPathAndChangeExt(shaderResource.getPath(), ".spc"));
        materialBuilder.setVertexProgram("");
        materialBuilder.setFragmentProgram("");

        ShaderDesc.Builder shaderBuilder = ShaderDesc.newBuilder();
        shaderBuilder.mergeFrom(resShader.getContent());

        migrateTexturesToSamplers(materialBuilder);
        warnUndeclaredSamplers(res, materialBuilder, shaderBuilder);
        MaterialDesc materialDesc = finalizeMaterial(materialBuilder, shaderBuilder);

        task.output(0).setContent(materialDesc.toByteArray());
    }

    private static MaterialDesc.Sampler.Builder getSamplerBuilder(List<MaterialDesc.Sampler.Builder> samplerBuilders, String samplerName) {
        for (MaterialDesc.Sampler.Builder builder : samplerBuilders) {
            if (builder.getName().equals(samplerName)) {
                return builder;
            }
        }
        return null;
    }

    private static ShaderDesc.Builder getShaderBuilderFromResource(String path) {
        try {
            byte[] data = Files.readAllBytes(Paths.get(path));
            ShaderDesc.Builder shaderBuilder = ShaderDesc.newBuilder();
            shaderBuilder.mergeFrom(data);
            return shaderBuilder;
        } catch (Exception e) {
            return null;
        }
    }

    // Running standalone:
    // java -classpath $DYNAMO_HOME/share/java/bob-light.jar com.dynamo.bob.pipeline.MaterialBuilder <path-in.material> <path-in.spc> <path-out.materialc> <shader-name> <content-root>
    public static void main(String[] args) throws IOException, CompileExceptionError {

        System.setProperty("java.awt.headless", "true");

        String basedir = ".";
        String pathIn = args[0];
        // The .spc path is automatically passed in from waf, but it's currently not used since we derive the path from the material
        // String pathSpc = args[1];
        String pathOut = args[2];
        String shaderName = null;
        File fileIn = new File(pathIn);
        File fileOut = new File(pathOut);

        if (args.length >= 4) {
            shaderName = args[3];
        }

        if (args.length >= 5) {
            basedir = args[4];
        }

        try (Reader reader = new BufferedReader(new FileReader(pathIn));
        OutputStream output = new BufferedOutputStream(new FileOutputStream(pathOut))) {

            MaterialDesc.Builder materialBuilder = MaterialDesc.newBuilder();
            TextFormat.merge(reader, materialBuilder);

            if (shaderName == null) {
                shaderName = getShaderName(materialBuilder, ".spc");
            }

            // Construct the project-relative path based from the input material file
            Path basedirAbsolutePath = Paths.get(basedir).toAbsolutePath();
            Path shaderProgramProjectPath = Paths.get(fileIn.getAbsolutePath().replace(fileIn.getName(), shaderName));
            Path shaderProgramRelativePath = basedirAbsolutePath.relativize(shaderProgramProjectPath);
            Path shaderProgramBuildPath = Paths.get(fileOut.getAbsolutePath()).getParent().resolve(shaderName);
            String shaderProgramProjectStr = "/" + shaderProgramRelativePath.toString().replace("\\", "/");

            materialBuilder.setProgram(shaderProgramProjectStr);

            ShaderDesc.Builder shaderBuilder = getShaderBuilderFromResource(shaderProgramBuildPath.toString());

            MaterialDesc materialDesc = finalizeMaterial(materialBuilder, shaderBuilder);
            materialDesc.writeTo(output);
        }
    }
}
