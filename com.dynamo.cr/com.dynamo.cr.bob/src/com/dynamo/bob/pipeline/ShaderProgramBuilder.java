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

import java.io.IOException;
import java.io.BufferedInputStream;
import java.io.BufferedOutputStream;
import java.io.FileInputStream;
import java.io.FileOutputStream;

import java.nio.charset.StandardCharsets;

import java.util.ArrayList;
import java.util.Arrays;
import java.util.HashMap;
import java.util.List;
import java.util.Set;
import java.util.regex.Pattern;

import com.dynamo.bob.*;
import com.dynamo.bob.fs.DefaultFileSystem;
import com.google.protobuf.ByteString;

import com.dynamo.bob.fs.IResource;
import com.dynamo.bob.pipeline.ShaderUtil.Common;
import com.dynamo.bob.util.MurmurHash;

import com.dynamo.bob.pipeline.shader.ShaderCompilePipeline;
import com.dynamo.bob.pipeline.shader.ShaderCompilePipelineLegacy;
import com.dynamo.bob.pipeline.shader.SPIRVReflector;

import com.dynamo.graphics.proto.Graphics.PlatformProfile.OS;
import com.dynamo.graphics.proto.Graphics.ShaderDesc;

@BuilderParams(name = "ShaderProgram", inExts = {".shbundle", ".shbundlec"}, outExt = ".spc",
        // See configurePreBuildProjectOptions in Project.java
        paramsForSignature = {
            "platform", "architectures", ShaderCompilers.SHADER_ADAPTERS_OPTION,
            "output-spirv", "output-wgsl", "output-hlsl", "output-msl", "output-glsl",
            "output-glsles100", "output-glsles300", "output-glsl120", "output-glsl330",
            "output-glsl430", "exclude-gles-sm100"
        })
public class ShaderProgramBuilder extends Builder {

    // The shader author defines DM_USE_INSTANCE_TRANSFORM_BUFFER to opt in to fetching
    // world matrices by visible instance ID. Bob and the editor define
    // DM_GPU_SUPPORT_INSTANCE_TRANSFORM_BUFFER only when compiling that variant.
    // See "GPU model culling" in engine/docs/RENDERER_FRAME.md for a GLSL example and fallback rules.
    private static final Pattern VISIBLE_INSTANCE_DEFINE = Pattern.compile(
            "(?m)^\\h*#\\h*define\\h+DM_USE_INSTANCE_TRANSFORM_BUFFER(?:\\h|$)");
    private static final String VISIBLE_INSTANCE_VARIANT_DEFINE = "DM_GPU_SUPPORT_INSTANCE_TRANSFORM_BUFFER=1";
    private static final int VISIBLE_INSTANCE_DESCRIPTOR_SET = 3;

    static public class ShaderBuildResult {
        public ShaderDesc.Shader.Builder shaderBuilder;
        public String[]                  buildWarnings;

        public ShaderBuildResult(ShaderDesc.Shader.Builder fromBuilder) {
            this.shaderBuilder = fromBuilder;
        }

        public ShaderBuildResult(String[] buildWarnings) {
            this.buildWarnings = buildWarnings;
        }
    }

    static public class ShaderDescBuildResult {
        public ShaderDesc shaderDesc;
        public String[]   buildWarnings;
    }

    private record VisibleInstanceProgram(ShaderDesc shaderDesc, long attributeNameHash) {
    }

    static public class ShaderCompileResult {
        public ArrayList<ShaderBuildResult> shaderBuildResults;
        public ArrayList<SPIRVReflector>    reflectors = new ArrayList<>();
        public byte[]                       hlslRootSignature;
        public String vertexProgram;
        public String fragmentProgram;
        public String computeProgram;
        private VisibleInstanceProgram visibleInstanceProgram;

        public void setShaderSourcePaths(ArrayList<ShaderCompilePipeline.ShaderModuleDesc> shaderModules) {
            for (ShaderCompilePipeline.ShaderModuleDesc shaderModule : shaderModules) {
                if (shaderModule.resourcePath == null || shaderModule.resourcePath.isEmpty()) {
                    continue;
                }
                switch (shaderModule.type) {
                    case SHADER_TYPE_VERTEX -> vertexProgram = shaderModule.resourcePath;
                    case SHADER_TYPE_FRAGMENT -> fragmentProgram = shaderModule.resourcePath;
                    case SHADER_TYPE_COMPUTE -> computeProgram = shaderModule.resourcePath;
                }
            }
        }
    }

    ArrayList<ShaderCompilePipeline.ShaderModuleDesc> modulesDescs = new ArrayList<>();
    ArrayList<ShaderPreprocessor> modulePreprocessors = new ArrayList<>();

    IShaderCompiler.CompileOptions compileOptions = new IShaderCompiler.CompileOptions();

    @Override
    public Task create(IResource input) throws IOException, CompileExceptionError {
        Task.TaskBuilder taskBuilder = Task.newBuilder(this)
                    .setName(params.name())
                    .addInput(input);

        ShaderProgramBuilderBundle.ModuleBundle modules = ShaderProgramBuilderBundle.ModuleBundle.load(input);
        for (String path : modules.getModules()) {
            IResource moduleInput = this.project.getResource(path);
            taskBuilder.addInput(moduleInput);
            // Parse source for includes and add the include-nodes as inputs/dependencies to the shader
            String source = new String(moduleInput.getContent(), StandardCharsets.UTF_8);

            // SPIR-v tools cannot handle carriage return
            source = source.replace("\r", "");

            ShaderPreprocessor shaderPreprocessor = new ShaderPreprocessor(this.project, input.getPath(), source, null);
            String[] includes = shaderPreprocessor.getIncludes();

            for (String includePath : includes) {
                taskBuilder.addInput(this.project.getResource(includePath));
            }

            ShaderCompilePipeline.ShaderModuleDesc moduleDesc = new ShaderCompilePipeline.ShaderModuleDesc();
            moduleDesc.type = parseShaderTypeFromPath(moduleInput.getPath());
            moduleDesc.resourcePath = path;

            modulesDescs.add(moduleDesc);
            modulePreprocessors.add(shaderPreprocessor);
        }

        compileOptions = modules.getCompileOptions();
        taskBuilder.addOutput(input.changeExt(params.outExt()));

        return taskBuilder.build();
    }

    private void addUniqueShaderLanguage(ShaderDesc.Language language) {
        if (!compileOptions.forceIncludeShaderLanguages.contains(language)) {
            compileOptions.forceIncludeShaderLanguages.add(language);
        }
    }

    static Shaderc.ShaderPrecision shaderPrecisionFromString(String value) throws CompileExceptionError {
        if (value.equals("highp"))
            return Shaderc.ShaderPrecision.SHADER_PRECISION_HIGHP;
        else if (value.equals("mediump"))
            return Shaderc.ShaderPrecision.SHADER_PRECISION_MEDIUMP;
        throw new CompileExceptionError("Unknown shader precision: " + value);
    }

    @Override
    public void build(Task task) throws IOException, CompileExceptionError {
        String resourceOutputPath = task.getOutputs().get(0).getPath();

        String platform = this.project.getPlatformStrings()[0];
        Platform platformKey = Platform.get(platform);
        if (platformKey == null) {
            throw new CompileExceptionError("Unknown platform for shader program '" + resourceOutputPath + "'': " + platform);
        }

        for (int i = 0; i < this.modulesDescs.size(); i++) {
            this.modulesDescs.get(i).source = this.modulePreprocessors.get(i).getCompiledSource();
        }

        compileOptions.excludeGlesSm100 = compileOptions.excludeGlesSm100 || getExcludeGlesSm100Flag();
        compileOptions.shaderAdapters = this.project.option(ShaderCompilers.SHADER_ADAPTERS_OPTION, null);
        compileOptions.glslEsDefaultFloatPrecision = shaderPrecisionFromString(this.project.getProjectProperties().getStringValue("shader", "glsl_es_default_precision_float", "mediump"));
        compileOptions.glslEsDefaultIntPrecision = shaderPrecisionFromString(this.project.getProjectProperties().getStringValue("shader", "glsl_es_default_precision_int", "highp"));

        if (getOutputHlslFlag()) {
            addUniqueShaderLanguage(ShaderDesc.Language.LANGUAGE_HLSL_60);
        }
        if (getOutputSpirvFlag()) {
            addUniqueShaderLanguage(ShaderDesc.Language.LANGUAGE_SPIRV);
        }
        if (getOutputWGSLFlag()) {
            addUniqueShaderLanguage(ShaderDesc.Language.LANGUAGE_WGSL);
        }
        if (getOutputMSLFlag()) {
            addUniqueShaderLanguage(ShaderDesc.Language.LANGUAGE_MSL_22);
        }
        if (getOutputGLSLFlag()) {
            ArrayList<ShaderDesc.Language> glslLanguages = ShaderCompilers.GetSupportedOpenGLVersionsForPlatform(this.project.getPlatform());
            for (ShaderDesc.Language glslLanguage : glslLanguages) {
                if (glslLanguage == ShaderDesc.Language.LANGUAGE_GLES_SM100
                        && (compileOptions.excludeGlesSm100
                                || modulesDescs.get(0).type == ShaderDesc.ShaderType.SHADER_TYPE_COMPUTE)) {
                    continue;
                }
                addUniqueShaderLanguage(glslLanguage);
            }
        }
        if (getOutputGLSLESFlag(100)) {
            addUniqueShaderLanguage(ShaderDesc.Language.LANGUAGE_GLES_SM100);
        }
        if (getOutputGLSLESFlag(300)) {
            addUniqueShaderLanguage(ShaderDesc.Language.LANGUAGE_GLES_SM300);
        }
        if (getOutputGLSLFlag(120)) {
            addUniqueShaderLanguage(ShaderDesc.Language.LANGUAGE_GLSL_SM120);
        }
        if (getOutputGLSLFlag(330)) {
            addUniqueShaderLanguage(ShaderDesc.Language.LANGUAGE_GLSL_SM330);
        }
        if (getOutputGLSLFlag(430)) {
            addUniqueShaderLanguage(ShaderDesc.Language.LANGUAGE_GLSL_SM430);
        }

        IShaderCompiler shaderCompiler = project.getShaderCompiler(platformKey);
        ShaderCompileResult shaderCompilerResult = shaderCompiler.compile(this.modulesDescs, resourceOutputPath, compileOptions);
        ShaderDescBuildResult shaderDescBuildResult = buildResultsToShaderDescBuildResults(shaderCompilerResult);

        handleShaderDescBuildResult(shaderDescBuildResult, resourceOutputPath);

        task.output(0).setContent(shaderDescBuildResult.shaderDesc.toByteArray());
    }

    private boolean getOutputShaderFlag(String projectOption) {
        // See configurePreBuildProjectOptions in Project.java
        return this.project.option(projectOption, "false").equals("true");
    }

    private boolean getOutputSpirvFlag() { return getOutputShaderFlag("output-spirv"); }

    private boolean getOutputHlslFlag() { return getOutputShaderFlag("output-hlsl"); }

    private boolean getOutputWGSLFlag() { return getOutputShaderFlag("output-wgsl"); }

    private boolean getOutputMSLFlag() { return getOutputShaderFlag("output-msl"); }

    private boolean getOutputGLSLFlag() { return getOutputShaderFlag("output-glsl"); }

    private boolean getOutputGLSLESFlag(int version) { return getOutputShaderFlag("output-glsles" + version); }

    private boolean getOutputGLSLFlag(int version) { return getOutputShaderFlag("output-glsl" + version); }

    private boolean getExcludeGlesSm100Flag() { return getOutputShaderFlag("exclude-gles-sm100"); }

    static public ShaderDescBuildResult buildResultsToShaderDescBuildResults(ShaderCompileResult shaderCompileresult) throws CompileExceptionError {
        ShaderDescBuildResult shaderDescBuildResult = new ShaderDescBuildResult();
        ShaderDesc.Builder shaderDescBuilder = ShaderDesc.newBuilder();

        for (ShaderBuildResult shaderBuildResult : shaderCompileresult.shaderBuildResults) {
            if (shaderBuildResult != null) {
                if (shaderBuildResult.buildWarnings != null) {
                    shaderDescBuildResult.buildWarnings = shaderBuildResult.buildWarnings;
                    return shaderDescBuildResult;
                }

                shaderDescBuilder.addShaders(shaderBuildResult.shaderBuilder);
            }
        }

        shaderDescBuilder.setReflection(makeShaderReflectionBuilder(shaderCompileresult.reflectors));
        if (shaderCompileresult.hlslRootSignature != null) {
            shaderDescBuilder.setHlslRootSignature(ByteString.copyFrom(shaderCompileresult.hlslRootSignature));
        }
        if (shaderCompileresult.vertexProgram != null) {
            shaderDescBuilder.setVertexProgram(shaderCompileresult.vertexProgram);
        }
        if (shaderCompileresult.fragmentProgram != null) {
            shaderDescBuilder.setFragmentProgram(shaderCompileresult.fragmentProgram);
        }
        if (shaderCompileresult.computeProgram != null) {
            shaderDescBuilder.setComputeProgram(shaderCompileresult.computeProgram);
        }

        // The renderer switches programs without rebuilding the material. Check the
        // bindings after merging the stages, since both can use the same resources.
        VisibleInstanceProgram variant = shaderCompileresult.visibleInstanceProgram;
        if (variant != null
                && hasCompatibleBindings(shaderDescBuilder.getReflection(), variant.shaderDesc().getReflection())) {
            shaderDescBuilder.setVisibleInstanceProgram(variant.shaderDesc().toByteString());
            shaderDescBuilder.setVisibleInstanceAttribute(variant.attributeNameHash());
        }
        shaderDescBuildResult.shaderDesc = shaderDescBuilder.build();

        return shaderDescBuildResult;
    }

    static private void handleShaderDescBuildResult(ShaderDescBuildResult result, String resourceOutputPath) throws CompileExceptionError {
        if (result.buildWarnings != null) {
            for (String warningStr : result.buildWarnings) {
                System.err.println(warningStr);
            }
            throw new CompileExceptionError("Errors when producing output " + resourceOutputPath);
        }
    }

    static private ShaderDesc.ShaderDataType TextureToShaderDataType(Shaderc.ResourceType type) throws CompileExceptionError {
        if (type.baseType == Shaderc.BaseType.BASE_TYPE_SAMPLED_IMAGE) {
            switch (type.dimensionType) {
                case DIMENSION_TYPE_2D -> {
                    if (type.imageIsArrayed) {
                        return ShaderDesc.ShaderDataType.SHADER_TYPE_SAMPLER2D_ARRAY;
                    } else {
                        return ShaderDesc.ShaderDataType.SHADER_TYPE_SAMPLER2D;
                    }
                }
                case DIMENSION_TYPE_3D -> {
                    if (type.imageIsArrayed) {
                        return ShaderDesc.ShaderDataType.SHADER_TYPE_SAMPLER3D_ARRAY;
                    } else {
                        return ShaderDesc.ShaderDataType.SHADER_TYPE_SAMPLER3D;
                    }
                }
                case DIMENSION_TYPE_CUBE -> {
                    return ShaderDesc.ShaderDataType.SHADER_TYPE_SAMPLER_CUBE;
                }
            }
        } else if (type.baseType == Shaderc.BaseType.BASE_TYPE_SAMPLER) {
            return ShaderDesc.ShaderDataType.SHADER_TYPE_SAMPLER;
        } else if (type.baseType == Shaderc.BaseType.BASE_TYPE_IMAGE) {
            if (type.dimensionType == Shaderc.DimensionType.DIMENSION_TYPE_2D) {
                if (type.imageIsStorage) {
                    if (type.imageStorageType == Shaderc.ImageStorageType.IMAGE_STORAGE_TYPE_RGBA32F) {
                        return ShaderDesc.ShaderDataType.SHADER_TYPE_IMAGE2D;
                    } else if (type.imageStorageType == Shaderc.ImageStorageType.IMAGE_STORAGE_TYPE_RGBA8UI) {
                        return ShaderDesc.ShaderDataType.SHADER_TYPE_UIMAGE2D;
                    }
                } else if (type.imageIsArrayed) {
                    return ShaderDesc.ShaderDataType.SHADER_TYPE_TEXTURE2D_ARRAY;
                } else if (type.imageBaseType == Shaderc.BaseType.BASE_TYPE_UINT32) {
                    return ShaderDesc.ShaderDataType.SHADER_TYPE_UTEXTURE2D;
                } else if (type.imageBaseType == Shaderc.BaseType.BASE_TYPE_FP32) {
                    return ShaderDesc.ShaderDataType.SHADER_TYPE_TEXTURE2D;
                }
            } else if (type.dimensionType == Shaderc.DimensionType.DIMENSION_TYPE_3D) {
                if (type.imageIsStorage) {
                    if (type.imageStorageType == Shaderc.ImageStorageType.IMAGE_STORAGE_TYPE_RGBA32F) {
                        return ShaderDesc.ShaderDataType.SHADER_TYPE_IMAGE3D;
                    } else if (type.imageStorageType == Shaderc.ImageStorageType.IMAGE_STORAGE_TYPE_RGBA8UI) {
                        return ShaderDesc.ShaderDataType.SHADER_TYPE_UIMAGE3D;
                    }
                } else if (type.imageIsArrayed) {
                    return ShaderDesc.ShaderDataType.SHADER_TYPE_TEXTURE3D_ARRAY;
                } else if (type.imageBaseType == Shaderc.BaseType.BASE_TYPE_UINT32) {
                    return ShaderDesc.ShaderDataType.SHADER_TYPE_UTEXTURE3D;
                } else if (type.imageBaseType == Shaderc.BaseType.BASE_TYPE_FP32) {
                    return ShaderDesc.ShaderDataType.SHADER_TYPE_TEXTURE3D;
                }
            } else if (type.dimensionType == Shaderc.DimensionType.DIMENSION_TYPE_CUBE) {
                return ShaderDesc.ShaderDataType.SHADER_TYPE_TEXTURE_CUBE;
            }
        }
        throw new CompileExceptionError("Unsupported shader type " + type);
    }

    static private ShaderDesc.ShaderDataType DataTypeToShaderDataType(Shaderc.ResourceType type) throws CompileExceptionError {
        if (type.baseType == Shaderc.BaseType.BASE_TYPE_FP32) {
            if (type.vectorSize == 1) {
                return ShaderDesc.ShaderDataType.SHADER_TYPE_FLOAT;
            } else if (type.vectorSize == 2) {
                if (type.columnCount == 2) {
                    return ShaderDesc.ShaderDataType.SHADER_TYPE_MAT2;
                } else if (type.columnCount == 1) {
                    return ShaderDesc.ShaderDataType.SHADER_TYPE_VEC2;
                }
            } else if (type.vectorSize == 3) {
                if (type.columnCount == 3) {
                    return ShaderDesc.ShaderDataType.SHADER_TYPE_MAT3;
                } else if (type.columnCount == 1) {
                    return ShaderDesc.ShaderDataType.SHADER_TYPE_VEC3;
                }
            } else if (type.vectorSize == 4) {
                if (type.columnCount == 4) {
                    return ShaderDesc.ShaderDataType.SHADER_TYPE_MAT4;
                } else if (type.columnCount == 1) {
                    return ShaderDesc.ShaderDataType.SHADER_TYPE_VEC4;
                }
            }
        } else if (type.baseType == Shaderc.BaseType.BASE_TYPE_INT32) {
            if (type.columnCount == 1) {
                return ShaderDesc.ShaderDataType.SHADER_TYPE_INT;
            }
        } else if (type.baseType == Shaderc.BaseType.BASE_TYPE_UINT32) {
            if (type.columnCount == 1) {
                switch (type.vectorSize) {
                    case 1: return ShaderDesc.ShaderDataType.SHADER_TYPE_UINT;
                    case 2: return ShaderDesc.ShaderDataType.SHADER_TYPE_UVEC2;
                    case 3: return ShaderDesc.ShaderDataType.SHADER_TYPE_UVEC3;
                    case 4: return ShaderDesc.ShaderDataType.SHADER_TYPE_UVEC4;
                }
            }
        }

        String errorMsg = "";
        errorMsg += "BaseType: " + type.baseType + "\n";
        errorMsg += "Columncount: " + type.columnCount + "\n";
        errorMsg += "DimensionType: " + type.dimensionType + "\n";
        errorMsg += "ArraySize: " + type.arraySize + "\n";
        throw new CompileExceptionError("Unsupported shader type:\n" + errorMsg);
    }

    public static ShaderDesc.ShaderDataType resourceTypeToShaderDataType(Shaderc.ResourceType type) throws CompileExceptionError {
        if (type.baseType == Shaderc.BaseType.BASE_TYPE_SAMPLED_IMAGE
                || type.baseType == Shaderc.BaseType.BASE_TYPE_SAMPLER
                || type.baseType == Shaderc.BaseType.BASE_TYPE_IMAGE) {
            return TextureToShaderDataType(type);
        } else {
            return DataTypeToShaderDataType(type);
        }
    }

    static public ShaderDesc.ResourceType.Builder getResourceTypeBuilder(Shaderc.ResourceType type, int typeMemberOffset) throws CompileExceptionError {
        ShaderDesc.ResourceType.Builder resourceTypeBuilder = ShaderDesc.ResourceType.newBuilder();
        resourceTypeBuilder.setUseTypeIndex(type.useTypeIndex);

        if (type.useTypeIndex) {
            resourceTypeBuilder.setTypeIndex(type.typeIndex + typeMemberOffset);
        } else {
            ShaderDesc.ShaderDataType shaderType = resourceTypeToShaderDataType(type);
            resourceTypeBuilder.setShaderType(shaderType);
        }
        return resourceTypeBuilder;
    }

    static public ShaderDesc.ResourceBinding.Builder SPIRVResourceToResourceBindingBuilder(Shaderc.ShaderResource res, int typeMemberOffset) throws CompileExceptionError {
        ShaderDesc.ResourceBinding.Builder resourceBindingBuilder = ShaderDesc.ResourceBinding.newBuilder();
        ShaderDesc.ResourceType.Builder typeBuilder = getResourceTypeBuilder(res.type, typeMemberOffset);
        resourceBindingBuilder.setType(typeBuilder);
        resourceBindingBuilder.setName(res.name);
        resourceBindingBuilder.setNameHash(res.nameHash);
        resourceBindingBuilder.setId(res.id);
        resourceBindingBuilder.setSet(res.set);
        resourceBindingBuilder.setBinding(res.binding);
        resourceBindingBuilder.setStageFlags(res.stageFlags);
        resourceBindingBuilder.setResourceAccessFlags(Byte.toUnsignedInt(res.accessFlags));

        if (res.blockSize != 0) {
            resourceBindingBuilder.setBlockSize(res.blockSize);
        }

        if (res.instanceName != null) {
            resourceBindingBuilder.setInstanceName(res.instanceName);
            resourceBindingBuilder.setInstanceNameHash(res.instanceNameHash);
        }

        if (res.type != null) {
            resourceBindingBuilder.setElementCount(Math.max(1, res.type.arraySize));
        }

        return resourceBindingBuilder;
    }

    static private int findTextureIndex(ShaderDesc.ShaderReflection.Builder builder, String name, int begin, int end) {
        for (int i = begin; i < end; i++) {
            ShaderDesc.ResourceBinding texture = builder.getTextures(i);
            if (texture.getType().getShaderType() != ShaderDesc.ShaderDataType.SHADER_TYPE_SAMPLER && texture.getName().equals(name)) {
                return i;
            }
        }
        return -1;
    }

    // A split sampler pairs with the texture in its own stage. A texture used by both stages can be kept only in the
    // vertex reflection while its sampler remains in the fragment reflection, so fall back to the whole merged list.
    static private void resolveSamplerTextureIndices(ShaderDesc.ShaderReflection.Builder builder, ArrayList<Integer> stageTextureStarts) {
        final String samplerSuffix = "_separated";
        for (int stage = 0; stage + 1 < stageTextureStarts.size(); stage++) {
            int stageBegin = stageTextureStarts.get(stage);
            int stageEnd = stageTextureStarts.get(stage + 1);
            for (int i = stageBegin; i < stageEnd; i++) {
                String samplerName = builder.getTextures(i).getName();
                if (!samplerName.endsWith(samplerSuffix)) {
                    continue;
                }
                String textureName = samplerName.substring(0, samplerName.length() - samplerSuffix.length());
                int textureIndex = findTextureIndex(builder, textureName, stageBegin, stageEnd);
                if (textureIndex < 0) {
                    textureIndex = findTextureIndex(builder, textureName, 0, builder.getTexturesCount());
                }
                if (textureIndex >= 0) {
                    builder.getTexturesBuilder(i).setSamplerTextureIndex(textureIndex);
                }
            }
        }
    }

    static private ShaderDesc.ShaderReflection.Builder makeShaderReflectionBuilder(ArrayList<SPIRVReflector> reflectors) throws CompileExceptionError {
        ShaderDesc.ShaderReflection.Builder builder = ShaderDesc.ShaderReflection.newBuilder();
        ArrayList<Integer> stageTextureStarts = new ArrayList<>();

        for (SPIRVReflector reflector : reflectors) {
            stageTextureStarts.add(builder.getTexturesCount());
            fillShaderReflectionBuilder(builder, reflector);
        }
        stageTextureStarts.add(builder.getTexturesCount());
        resolveSamplerTextureIndices(builder, stageTextureStarts);
        return builder;
    }

    static private void fillShaderReflectionBuilder(ShaderDesc.ShaderReflection.Builder builder, SPIRVReflector reflector) throws CompileExceptionError {
        ArrayList<Shaderc.ShaderResource> inputs = reflector.getInputs();
        ArrayList<Shaderc.ShaderResource> outputs = reflector.getOutputs();
        ArrayList<Shaderc.ShaderResource> ubos = reflector.getUBOs();
        ArrayList<Shaderc.ShaderResource> ssbos = reflector.getSsbos();
        ArrayList<Shaderc.ShaderResource> textures = reflector.getTextures();
        ArrayList<Shaderc.ResourceTypeInfo> types = reflector.getTypes();

        int typeMemberOffset = builder.getTypesCount();

        for (Shaderc.ShaderResource input : inputs) {
            ShaderDesc.ResourceBinding.Builder resourceBindingBuilder = SPIRVResourceToResourceBindingBuilder(input, typeMemberOffset);
            resourceBindingBuilder.setBinding(input.location);
            builder.addInputs(resourceBindingBuilder);
        }

        for (Shaderc.ShaderResource output : outputs) {
            ShaderDesc.ResourceBinding.Builder resourceBindingBuilder = SPIRVResourceToResourceBindingBuilder(output, typeMemberOffset);
            resourceBindingBuilder.setBinding(output.location);
            builder.addOutputs(resourceBindingBuilder);
        }

        for (Shaderc.ShaderResource ubo : ubos) {
            ShaderDesc.ResourceBinding.Builder resourceBindingBuilder = SPIRVResourceToResourceBindingBuilder(ubo, typeMemberOffset);
            builder.addUniformBuffers(resourceBindingBuilder);
        }

        for (Shaderc.ShaderResource ssbo : ssbos) {
            ShaderDesc.ResourceBinding.Builder resourceBindingBuilder = SPIRVResourceToResourceBindingBuilder(ssbo, typeMemberOffset);
            builder.addStorageBuffers(resourceBindingBuilder);
        }

        for (Shaderc.ShaderResource texture : textures) {
            ShaderDesc.ResourceBinding.Builder resourceBindingBuilder = SPIRVResourceToResourceBindingBuilder(texture, typeMemberOffset);
            builder.addTextures(resourceBindingBuilder);
        }

        for (Shaderc.ResourceTypeInfo type : types) {
            ShaderDesc.ResourceTypeInfo.Builder resourceTypeInfoBuilder = ShaderDesc.ResourceTypeInfo.newBuilder();

            resourceTypeInfoBuilder.setName(type.name);
            resourceTypeInfoBuilder.setNameHash(MurmurHash.hash64(type.name));

            for (Shaderc.ResourceMember member : type.members) {
                ShaderDesc.ResourceMember.Builder typeMemberBuilder = ShaderDesc.ResourceMember.newBuilder();

                ShaderDesc.ResourceType.Builder typeBuilder = getResourceTypeBuilder(member.type, typeMemberOffset);
                typeMemberBuilder.setType(typeBuilder);
                typeMemberBuilder.setName(member.name);
                typeMemberBuilder.setNameHash(MurmurHash.hash64(member.name));
                typeMemberBuilder.setElementCount(member.type.arraySize);
                typeMemberBuilder.setOffset(member.offset);

                resourceTypeInfoBuilder.addMembers(typeMemberBuilder);
            }

            builder.addTypes(resourceTypeInfoBuilder);
        }
    }

    // Type indices and SPIR-V IDs are local to each program. Compare the actual
    // layouts because the companion reuses the parent material's uniform locations.
    private static boolean sameType(ShaderDesc.ShaderReflection parent, ShaderDesc.ResourceType a,
            ShaderDesc.ShaderReflection variant, ShaderDesc.ResourceType b) {
        if (!a.getUseTypeIndex() || !b.getUseTypeIndex()) {
            return a.equals(b);
        }

        ShaderDesc.ResourceTypeInfo parentType = parent.getTypes(a.getTypeIndex());
        ShaderDesc.ResourceTypeInfo variantType = variant.getTypes(b.getTypeIndex());
        if (parentType.getMembersCount() != variantType.getMembersCount()) {
            return false;
        }

        for (int i = 0; i < parentType.getMembersCount(); ++i) {
            ShaderDesc.ResourceMember member = parentType.getMembers(i);
            ShaderDesc.ResourceMember other = variantType.getMembers(i);
            if (member.getNameHash() != other.getNameHash() || member.getOffset() != other.getOffset()
                    || member.getElementCount() != other.getElementCount()
                    || !sameType(parent, member.getType(), variant, other.getType())) {
                return false;
            }
        }
        return true;
    }

    private static boolean sameBindings(ShaderDesc.ShaderReflection parent,
            List<ShaderDesc.ResourceBinding> original,
            ShaderDesc.ShaderReflection variant, List<ShaderDesc.ResourceBinding> bindings) {
        if (original.size() != bindings.size()) {
            return false;
        }

        for (int i = 0; i < original.size(); ++i) {
            ShaderDesc.ResourceBinding binding = original.get(i);
            ShaderDesc.ResourceBinding other = bindings.get(i);
            if (!sameType(parent, binding.getType(), variant, other.getType())) {
                return false;
            }

            // Compare all remaining binding metadata with the program-local IDs removed.
            ShaderDesc.ResourceBinding expected = binding.toBuilder().clearId().build();
            ShaderDesc.ResourceBinding actual = other.toBuilder().clearId().setType(binding.getType()).build();
            if (!expected.equals(actual)) {
                return false;
            }
        }
        return true;
    }

    private static boolean hasCompatibleBindings(ShaderDesc.ShaderReflection parent,
            ShaderDesc.ShaderReflection variant) {
        // The vertex stage's two instance buffers were checked before cross-compilation.
        // All material buffers must keep their original bindings and order.
        ArrayList<ShaderDesc.ResourceBinding> storage = new ArrayList<>();
        for (ShaderDesc.ResourceBinding buffer : variant.getStorageBuffersList()) {
            if (buffer.getSet() != VISIBLE_INSTANCE_DESCRIPTOR_SET
                    || buffer.getStageFlags() != Shaderc.ShaderStage.SHADER_STAGE_VERTEX.getValue()) {
                storage.add(buffer);
            }
        }
        return sameBindings(parent, parent.getUniformBuffersList(), variant, variant.getUniformBuffersList())
                && sameBindings(parent, parent.getTexturesList(), variant, variant.getTexturesList())
                && sameBindings(parent, parent.getStorageBuffersList(), variant, storage);
    }

    // ShaderDesc omits matrix order and strides. Check those SPIR-V layout
    // decorations before the companion shares the parent's material bindings.
    private static boolean sameMemoryLayout(List<Shaderc.ResourceTypeInfo> parentTypes, Shaderc.ResourceType a,
            List<Shaderc.ResourceTypeInfo> variantTypes, Shaderc.ResourceType b) {
        if (a.useTypeIndex != b.useTypeIndex) {
            return false;
        }
        if (!a.useTypeIndex) {
            return true;
        }

        if (a.typeIndex >= parentTypes.size() || b.typeIndex >= variantTypes.size()) {
            return false;
        }
        Shaderc.ResourceMember[] members = parentTypes.get(a.typeIndex).members;
        Shaderc.ResourceMember[] otherMembers = variantTypes.get(b.typeIndex).members;
        if (members.length != otherMembers.length) {
            return false;
        }
        for (int i = 0; i < members.length; ++i) {
            Shaderc.ResourceMember member = members[i];
            Shaderc.ResourceMember other = otherMembers[i];
            if (member.offset != other.offset || member.arrayStride != other.arrayStride
                    || member.matrixStride != other.matrixStride
                    || member.rowMajor != other.rowMajor
                    || !sameMemoryLayout(parentTypes, member.type, variantTypes, other.type)) {
                return false;
            }
        }
        return true;
    }

    private static boolean sameMemoryLayouts(SPIRVReflector parent, List<Shaderc.ShaderResource> original,
            SPIRVReflector variant, List<Shaderc.ShaderResource> bindings,
            boolean ignoreInstanceBuffers) {
        List<Shaderc.ResourceTypeInfo> parentTypes = parent.getTypes();
        List<Shaderc.ResourceTypeInfo> variantTypes = variant.getTypes();
        int expectedCount = original.size() + (ignoreInstanceBuffers ? 2 : 0);
        if (bindings.size() != expectedCount) {
            return false;
        }
        for (Shaderc.ShaderResource binding : original) {
            Shaderc.ShaderResource match = null;
            for (Shaderc.ShaderResource other : bindings) {
                if (binding.nameHash == other.nameHash
                        && binding.set == other.set && binding.binding == other.binding) {
                    match = other;
                    break;
                }
            }
            if (match == null || binding.blockSize != match.blockSize
                    || !sameMemoryLayout(parentTypes, binding.type, variantTypes, match.type)) {
                return false;
            }
        }
        return true;
    }

    private static boolean hasCompatibleMemoryLayouts(ShaderCompilePipeline parent, ShaderCompilePipeline variant,
            Set<ShaderDesc.ShaderType> shaderTypes) {
        for (ShaderDesc.ShaderType type : shaderTypes) {
            SPIRVReflector original = parent.getReflectionData(type);
            SPIRVReflector companion = variant.getReflectionData(type);
            if (!sameMemoryLayouts(original, original.getUBOs(), companion, companion.getUBOs(), false)
                    || !sameMemoryLayouts(original, original.getSsbos(), companion, companion.getSsbos(),
                            type == ShaderDesc.ShaderType.SHADER_TYPE_VERTEX)) {
                return false;
            }
        }
        return true;
    }

    // Removing the matrix may renumber locations. The mesh still supplies the
    // same vertex attributes, matched by name in the graphics backend.
    private static boolean hasCompatibleVertexInputs(SPIRVReflector parent, SPIRVReflector variant,
            long matrixNameHash) throws CompileExceptionError {
        HashMap<Long, Shaderc.ShaderResource> expected = new HashMap<>();
        for (Shaderc.ShaderResource input : parent.getInputs()) {
            if (input.nameHash != matrixNameHash) {
                expected.put(input.nameHash, input);
            }
        }
        for (Shaderc.ShaderResource input : variant.getInputs()) {
            Shaderc.ShaderResource original = expected.remove(input.nameHash);
            if (original == null || !SPIRVReflector.AreResourceTypesEqual(parent, variant, original, input)) {
                return false;
            }
        }
        return expected.isEmpty();
    }

    // Validate the actual memory layout, including custom helpers. For example,
    // a uint[] in std140 has a 16-byte stride, but the renderer writes 4-byte IDs.
    private static boolean hasInstanceBuffers(SPIRVReflector vertex) {
        boolean transforms = false;
        boolean ids = false;
        for (Shaderc.ShaderResource buffer : vertex.getSsbos()) {
            if (buffer.set != VISIBLE_INSTANCE_DESCRIPTOR_SET) {
                continue;
            }
            if (!buffer.type.useTypeIndex || buffer.type.arraySize != 1
                    || buffer.accessFlags != Shaderc.ShaderResourceAccess.SHADER_RESOURCE_ACCESS_READ.getValue()) {
                return false;
            }
            Shaderc.ResourceMember[] members = vertex.getTypes().get(buffer.type.typeIndex).members;
            if (members.length != 1) {
                return false;
            }
            Shaderc.ResourceMember member = members[0];
            Shaderc.ResourceType type = member.type;
            if (member.offset != 0 || type.useTypeIndex || type.arraySize != 0) {
                return false;
            }
            if (buffer.binding == 0) {
                if (transforms || type.baseType != Shaderc.BaseType.BASE_TYPE_FP32 || type.vectorSize != 4
                        || type.columnCount != 4 || member.rowMajor || member.arrayStride != 64) {
                    return false;
                }
                transforms = true;
            } else if (buffer.binding == 1) {
                if (ids || type.baseType != Shaderc.BaseType.BASE_TYPE_UINT32 || type.vectorSize != 1
                        || type.columnCount != 1 || member.arrayStride != 4) {
                    return false;
                }
                ids = true;
            } else {
                return false;
            }
        }
        return transforms && ids;
    }

    private static Shaderc.ShaderResource getVisibleInstanceAttribute(
            List<ShaderCompilePipeline.ShaderModuleDesc> modules,
            ShaderCompilePipeline pipeline) {
        // Scan the expanded source to skip a second compile for ordinary shaders.
        // A match can be inside an inactive #if, so we also check the variant's inputs.
        boolean declared = false;
        for (ShaderCompilePipeline.ShaderModuleDesc module : modules) {
            if (module.type == ShaderDesc.ShaderType.SHADER_TYPE_VERTEX) {
                declared = VISIBLE_INSTANCE_DEFINE.matcher(Common.stripComments(module.source)).find();
                break;
            }
        }
        if (!declared) {
            return null;
        }

        // Reflection gives us the input type and name. Only the material knows
        // which input is the instanced world matrix. Require a single mat4 and
        // save its name hash for the renderer to check against each material.
        Shaderc.ShaderResource matrixInput = null;
        for (Shaderc.ShaderResource input : pipeline.getReflectionData(ShaderDesc.ShaderType.SHADER_TYPE_VERTEX)
                .getInputs()) {
            if (input.type.columnCount > 1) {
                if (matrixInput != null || input.type.columnCount != 4
                        || input.type.vectorSize != 4 || input.type.baseType != Shaderc.BaseType.BASE_TYPE_FP32) {
                    return null;
                }
                matrixInput = input;
            }
        }
        if (matrixInput == null) {
            return null;
        }
        for (ShaderCompilePipeline.ShaderModuleDesc module : modules) {
            SPIRVReflector reflector = pipeline.getReflectionData(module.type);
            ArrayList<Shaderc.ShaderResource> resources = new ArrayList<>(reflector.getUBOs());
            resources.addAll(reflector.getSsbos());
            resources.addAll(reflector.getTextures());
            for (Shaderc.ShaderResource resource : resources) {
                // The renderer binds transforms and IDs in set 3. Keep the original
                // program if the material already owns that descriptor set.
                if (resource.set == VISIBLE_INSTANCE_DESCRIPTOR_SET) {
                    return null;
                }
            }
        }
        return matrixInput;
    }

    // Bob and the editor keep the original program for draws where the culling
    // pass writes visible matrices to the instance vertex buffer. On supported
    // targets, DM_USE_INSTANCE_TRANSFORM_BUFFER requests a second build with
    // DM_GPU_SUPPORT_INSTANCE_TRANSFORM_BUFFER. That vertex shader fetches each
    // matrix by ID, so the culling pass writes just one uint per visible instance.
    static void buildVisibleInstanceProgram(String resourcePath,
            ArrayList<ShaderCompilePipeline.ShaderModuleDesc> modules,
            ShaderCompilePipeline.Options options, ShaderCompilePipeline pipeline,
            Iterable<ShaderDesc.Language> targets, Set<ShaderDesc.ShaderType> shaderTypes,
            ShaderCompileResult result) throws IOException, CompileExceptionError {
        if (!shaderTypes.contains(ShaderDesc.ShaderType.SHADER_TYPE_VERTEX)) {
            return;
        }

        ArrayList<ShaderDesc.Language> languages = new ArrayList<>();
        for (ShaderDesc.Language language : targets) {
            // HLSL needs a separate merged root signature. DX12 uses matrix compaction.
            if (language == ShaderDesc.Language.LANGUAGE_MSL_22 || language == ShaderDesc.Language.LANGUAGE_SPIRV
                    || language == ShaderDesc.Language.LANGUAGE_WGSL) {
                languages.add(language);
            }
        }
        if (languages.isEmpty()) {
            return;
        }

        Shaderc.ShaderResource matrixInput = getVisibleInstanceAttribute(modules, pipeline);
        if (matrixInput == null) {
            return;
        }

        // The parent targets are already compiled. Restore the local options when the variant is complete.
        int defineIndex = options.defines.size();
        options.defines.add(VISIBLE_INSTANCE_VARIANT_DEFINE);
        ShaderCompilePipeline variant = null;
        try {
            variant = newShaderPipeline(resourcePath + ".visible-instance", modules, options);
            SPIRVReflector parentVertex = pipeline.getReflectionData(ShaderDesc.ShaderType.SHADER_TYPE_VERTEX);
            SPIRVReflector variantVertex = variant.getReflectionData(ShaderDesc.ShaderType.SHADER_TYPE_VERTEX);
            if (!hasCompatibleVertexInputs(parentVertex, variantVertex, matrixInput.nameHash)
                    || !hasInstanceBuffers(variantVertex)
                    || !hasCompatibleMemoryLayouts(pipeline, variant, shaderTypes)) {
                return;
            }

            ShaderCompileResult variantResult = new ShaderCompileResult();
            variantResult.shaderBuildResults = new ArrayList<>();
            for (ShaderDesc.Language language : languages) {
                for (ShaderCompilePipeline.ShaderModuleDesc module : modules) {
                    Shaderc.ShaderCompileResult compiled = variant.crossCompile(module.type, language);
                    ShaderDesc.Shader.Builder shader = makeShaderBuilder(compiled, language, module.type);
                    variantResult.shaderBuildResults.add(new ShaderBuildResult(shader));
                }
            }
            // Keep sampler units and reflection ordering aligned with the parent program.
            for (ShaderDesc.ShaderType type : shaderTypes) {
                variantResult.reflectors.add(variant.getReflectionData(type));
            }
            ShaderDesc variantDesc = buildResultsToShaderDescBuildResults(variantResult).shaderDesc;
            if (variantDesc != null) {
                result.visibleInstanceProgram = new VisibleInstanceProgram(variantDesc, matrixInput.nameHash);
            }
        } finally {
            options.defines.remove(defineIndex);
            if (variant != null) {
                ShaderCompilePipeline.destroyShaderPipeline(variant);
            }
        }
    }

    private static ShaderDesc.ShaderType parseShaderTypeFromPath(String path) throws CompileExceptionError {
        if (path.endsWith(".fp")) {
            return ShaderDesc.ShaderType.SHADER_TYPE_FRAGMENT;
        } else if (path.endsWith(".vp")) {
            return ShaderDesc.ShaderType.SHADER_TYPE_VERTEX;
        } else if (path.endsWith(".cp")) {
            return ShaderDesc.ShaderType.SHADER_TYPE_COMPUTE;
        }
        throw new CompileExceptionError("Unknown shader type for path" + path);
    }

    static public ShaderCompilePipeline newShaderPipeline(String resourcePath, ArrayList<ShaderCompilePipeline.ShaderModuleDesc> shaderDescs, ShaderCompilePipeline.Options options) throws IOException, CompileExceptionError {
        ArrayList<ShaderCompilePipeline.ShaderModuleDesc> oldShaders = new ArrayList<>();
        ArrayList<ShaderCompilePipeline.ShaderModuleDesc> newShaders = new ArrayList<>();

        for (ShaderCompilePipeline.ShaderModuleDesc shaderDesc : shaderDescs) {
            Common.GLSLShaderInfo shaderInfo = Common.getShaderInfo(shaderDesc.source);
            if (shaderInfo == null) {
                oldShaders.add(shaderDesc);
            } else {
                newShaders.add(shaderDesc);
            }
        }

        if (newShaders.size() > 0 && oldShaders.size() > 0) {
            System.out.println("Warning: Mixing old shaders with new shaders is slow. Consider migrating old shaders to using the new shader pipeline.");

            System.out.print("  Old shaders:");
            for (ShaderCompilePipeline.ShaderModuleDesc old : oldShaders) {
                System.out.print(" " + old.getDiagnosticPath());
            }
            System.out.println();

            System.out.print("  New shaders:");
            for (ShaderCompilePipeline.ShaderModuleDesc shader : newShaders) {
                System.out.print(" " + shader.getDiagnosticPath());
            }
            System.out.println();

            ArrayList<ShaderCompilePipeline.ShaderModuleDesc> newDescs = new ArrayList<>(newShaders);
            for (ShaderCompilePipeline.ShaderModuleDesc old : oldShaders) {
                ShaderUtil.ES2ToES3Converter.Result transformResult = ShaderUtil.ES2ToES3Converter.transform(old.source, old.type, "", 140, true, options.splitTextureSamplers, options.glslEsDefaultFloatPrecision, options.glslEsDefaultIntPrecision);
                ShaderCompilePipeline.ShaderModuleDesc transformedDesc = new ShaderCompilePipeline.ShaderModuleDesc();
                transformedDesc.type = old.type;
                transformedDesc.source = transformResult.output;
                transformedDesc.resourcePath = old.resourcePath;
                transformedDesc.diagnosticPath = old.diagnosticPath;
                newDescs.add(transformedDesc);
            }
            shaderDescs = newDescs;
        }

        if (newShaders.size() > 0) {
            return ShaderCompilePipeline.createShaderPipeline(new ShaderCompilePipeline(resourcePath), shaderDescs, options);
        } else {
            return ShaderCompilePipeline.createShaderPipeline(new ShaderCompilePipelineLegacy(resourcePath), shaderDescs, options);
        }
    }

    static ShaderBuildResult buildTextureArrayVariant(
            ShaderCompilePipeline pipeline, ShaderDesc.ShaderType type, ShaderDesc.Language language)
            throws IOException, CompileExceptionError {
        Common.GLSLCompileResult glsl = pipeline.crossCompileTextureArrayVariant(type, language);
        ShaderDesc.Shader.Builder builder = ShaderDesc.Shader.newBuilder()
                .setLanguage(language)
                .setShaderType(type)
                .setSource(ByteString.copyFromUtf8(glsl.source));
        // Leave the optional field unset for shaders without paged textures.
        if (glsl.arraySamplers.length > 0) builder.setVariantTextureArray(true);
        return new ShaderBuildResult(builder);
    }

    static public ShaderDesc.Shader.Builder makeShaderBuilder(Shaderc.ShaderCompileResult result, ShaderDesc.Language language, ShaderDesc.ShaderType type) {
        ShaderDesc.Shader.Builder builder = ShaderDesc.Shader.newBuilder();
        builder.setLanguage(language);
        builder.setShaderType(type);
        builder.setSource(ByteString.copyFrom(result.data));

        if (result.hLSLResourceMappings != null) {
            for (Shaderc.HLSLResourceMapping mapping : result.hLSLResourceMappings) {
                ShaderDesc.HLSLResourceMapping.Builder hlslResourceMappingBuilder = ShaderDesc.HLSLResourceMapping.newBuilder();
                hlslResourceMappingBuilder.setNameHash(mapping.nameHash);
                hlslResourceMappingBuilder.setRootParameterIndex(mapping.rootParameterIndex);
                hlslResourceMappingBuilder.setBinding(mapping.shaderResourceBinding);
                hlslResourceMappingBuilder.setSet(mapping.shaderResourceSet);
                if (mapping.srvDimension != 0) {
                    hlslResourceMappingBuilder.setSrvDimension(mapping.srvDimension);
                    hlslResourceMappingBuilder.setSrvReturnType(mapping.srvReturnType);
                }
                builder.addHlslResourceMapping(hlslResourceMappingBuilder);
            }
        }

        if (result.hLSLShaderOutputs != null) {
            for (Shaderc.HLSLShaderOutput output : result.hLSLShaderOutputs) {
                ShaderDesc.HLSLShaderOutput.ComponentType componentType = switch (output.type) {
                    case BASE_TYPE_UINT32 -> ShaderDesc.HLSLShaderOutput.ComponentType.COMPONENT_TYPE_UINT32;
                    case BASE_TYPE_INT32 -> ShaderDesc.HLSLShaderOutput.ComponentType.COMPONENT_TYPE_SINT32;
                    case BASE_TYPE_FP32 -> ShaderDesc.HLSLShaderOutput.ComponentType.COMPONENT_TYPE_FLOAT32;
                    default -> throw new IllegalArgumentException("Unsupported HLSL output type: " + output.type);
                };
                builder.addHlslShaderOutputs(ShaderDesc.HLSLShaderOutput.newBuilder()
                            .setLocation(output.location)
                            .setComponentType(componentType)
                            .setComponentCount(output.componentCount));
            }
        }

        if (result.mSLResourceMappings != null) {
            for (Shaderc.MSLResourceMapping mapping : result.mSLResourceMappings) {
                ShaderDesc.MSLResourceMapping.Builder mslResourceMappingBuilder = ShaderDesc.MSLResourceMapping.newBuilder();
                mslResourceMappingBuilder.setNameHash(mapping.nameHash);
                mslResourceMappingBuilder.setBinding(mapping.shaderResourceBinding);
                mslResourceMappingBuilder.setSet(mapping.shaderResourceSet);
                mslResourceMappingBuilder.setMslIndex(mapping.metalResourceIndex);
                builder.addMslResourceMapping(mslResourceMappingBuilder);
            }
        }

        if (result.workGroupSizeX != 0 || result.workGroupSizeY != 0 || result.workGroupSizeZ != 0) {

            ShaderDesc.WorkGroupSize.Builder workGroupSizeBuilder = ShaderDesc.WorkGroupSize.newBuilder();
            workGroupSizeBuilder.setX(result.workGroupSizeX);
            workGroupSizeBuilder.setY(result.workGroupSizeY);
            workGroupSizeBuilder.setZ(result.workGroupSizeZ);
            builder.setWorkGroupSize(workGroupSizeBuilder);
        }

        return builder;
    }

    private static ShaderCompilePipeline.ShaderModuleDesc GetShaderDesc(Project project, String path, String contentRoot) throws IOException, CompileExceptionError {
        ShaderDesc.ShaderType shaderType = parseShaderTypeFromPath(path);
        ShaderCompilePipeline.ShaderModuleDesc desc = new ShaderCompilePipeline.ShaderModuleDesc();
        desc.type = shaderType;
        desc.diagnosticPath = path;

        try (BufferedInputStream is = new BufferedInputStream(new FileInputStream(path))) {
            byte[] inBytes = new byte[is.available()];
            is.read(inBytes);

            String source = new String(inBytes, StandardCharsets.UTF_8);
            source = source.replace("\r", "");

            ShaderPreprocessor shaderPreprocessor = new ShaderPreprocessor(project, path, source, contentRoot);
            desc.source = shaderPreprocessor.getCompiledSource();
        }

        return desc;
    }

    private static void compileStandalone(Project project, String[] args, ShaderDesc.Language language,
            boolean excludeGlesSm100) throws IOException, CompileExceptionError {
        // Keep modules, preprocessing roots, options and compiler state local to each program.
        ArrayList<ShaderCompilePipeline.ShaderModuleDesc> modules = new ArrayList<>();

        String outputPath, platform, contentRoot;

        if (args.length == 4) {
            outputPath = args[1];
            platform = args[2];
            contentRoot = args[3];
            modules.add(GetShaderDesc(project, args[0], contentRoot));
        } else {
            outputPath = args[2];
            platform = args[3];
            contentRoot = args[4];
            modules.add(GetShaderDesc(project, args[0], contentRoot));
            modules.add(GetShaderDesc(project, args[1], contentRoot));
        }

        Platform outputPlatform = Platform.get(platform);
        if (outputPlatform == null) {
            throw new CompileExceptionError("Unable to build shader - unknown platform: " + platform);
        }
        IShaderCompiler shaderCompiler = project.getShaderCompiler(outputPlatform);
        if (shaderCompiler == null) {
            throw new CompileExceptionError("Unable to build shader - no shader compiler found.");
        }

        IShaderCompiler.CompileOptions compileOptions = new IShaderCompiler.CompileOptions();
        compileOptions.platform = platform;
        compileOptions.excludeGlesSm100 = excludeGlesSm100;
        if (language != null) {
            compileOptions.shaderAdapters = "";
            compileOptions.forceIncludeShaderLanguages.add(language);
        } else {
            // Compute shaders with storage buffers require a compute-capable target.
            if (modules.get(0).type == ShaderDesc.ShaderType.SHADER_TYPE_COMPUTE) {
                compileOptions.forceIncludeShaderLanguages.add(ShaderDesc.Language.LANGUAGE_GLSL_SM430);
                // The GLES 3 shader target emits ESSL 3.10 for embedded compute programs.
                if (outputPlatform.matchesOS(OS.OS_ID_ANDROID) || outputPlatform == Platform.Arm64Linux) {
                    compileOptions.forceIncludeShaderLanguages.add(ShaderDesc.Language.LANGUAGE_GLES_SM300);
                }
            } else {
                compileOptions.forceIncludeShaderLanguages.add(ShaderDesc.Language.LANGUAGE_GLSL_SM120);
                compileOptions.forceIncludeShaderLanguages.add(ShaderDesc.Language.LANGUAGE_GLSL_SM330);
                if (!excludeGlesSm100) {
                    compileOptions.forceIncludeShaderLanguages.add(ShaderDesc.Language.LANGUAGE_GLES_SM100);
                }
                compileOptions.forceIncludeShaderLanguages.add(ShaderDesc.Language.LANGUAGE_GLES_SM300);
            }
            if (Platform.getHostPlatform().isWindows()) {
                compileOptions.forceIncludeShaderLanguages.add(ShaderDesc.Language.LANGUAGE_HLSL_60);
            }
            compileOptions.forceIncludeShaderLanguages.add(ShaderDesc.Language.LANGUAGE_MSL_22);
            compileOptions.forceIncludeShaderLanguages.add(ShaderDesc.Language.LANGUAGE_SPIRV);
            compileOptions.forceIncludeShaderLanguages.add(ShaderDesc.Language.LANGUAGE_WGSL);

            if (platform.equals(Platform.X86_64PS4) || platform.equals(Platform.X86_64PS5)) {
                compileOptions.forceIncludeShaderLanguages.add(ShaderDesc.Language.LANGUAGE_PSSL);
            }
        }

        try (BufferedOutputStream os = new BufferedOutputStream(new FileOutputStream(outputPath))) {
            try {
                ShaderCompileResult shaderCompilerResult = shaderCompiler.compile(modules, outputPath, compileOptions);
                ShaderDescBuildResult shaderDescResult = buildResultsToShaderDescBuildResults(shaderCompilerResult);
                shaderDescResult.shaderDesc.writeTo(os);
            } catch (Exception e) {
                System.err.printf("Error: %s\n", e.getMessage());
                throw e;
            }
        }
    }

    static void compileStandalonePrograms(Project project, String[] args) throws IOException, CompileExceptionError {
        ShaderDesc.Language language = null;
        boolean excludeGlesSm100 = args.length > 0 && args[0].equals("--exclude-gles-sm100");
        if (excludeGlesSm100) {
            args = Arrays.copyOfRange(args, 1, args.length);
        } else if (args.length >= 2 && args[0].equals("--language")) {
            language = ShaderDesc.Language.valueOf("LANGUAGE_" + args[1]);
            args = Arrays.copyOfRange(args, 2, args.length);
        }
        boolean batch = args.length > 0 && args[0].equals("--batch");
        boolean validArguments = batch ? args.length > 1 && (args.length - 1) % 5 == 0
                : args.length == 4 || args.length == 5;
        if (!validArguments) {
            throw new IllegalArgumentException("Expected shader input(s), output, platform and content root; "
                    + "--batch requires one or more groups of vertex, fragment, output, platform and content root.");
        }

        project.scanJavaClasses();
        // Standalone engine builds also need to resolve includes from /builtins.
        project.mount(new ClassLoaderResourceScanner());
        if (batch) {
            for (int i = 1; i < args.length; i += 5) {
                compileStandalone(project, Arrays.copyOfRange(args, i, i + 5), language, excludeGlesSm100);
            }
        } else {
            compileStandalone(project, args, language, excludeGlesSm100);
        }
    }

    // Running standalone:
    // java -classpath $DYNAMO_HOME/share/java/bob-light.jar com.dynamo.bob.pipeline.ShaderProgramBuilder <path-in.fp|vp|cp> <path-out.fpc|vpc|cpc> <platform> <content-root>
    // For paired stages: <path-in.vp> <path-in.fp> <path-out.spc> <platform> <content-root>
    // Prefix --language GLSL_SM330 or --language HLSL_60 to build for just one shader language.
    // Prefix --exclude-gles-sm100 to omit GLES 2.0 from the default languages, including in --batch mode.
    // Prefix --batch to compile multiple five-argument pairs in one JVM.
    public static void main(String[] args) throws IOException, CompileExceptionError {
        System.setProperty("java.awt.headless", "true");
        try (Project project = new Project(new DefaultFileSystem())) {
            compileStandalonePrograms(project, args);
        }
    }
}
