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

import com.dynamo.bob.CompileExceptionError;
import com.dynamo.bob.Platform;
import com.dynamo.bob.pipeline.shader.SPIRVReflector;
import com.dynamo.bob.pipeline.shader.ShaderCompilePipeline;
import com.dynamo.graphics.proto.Graphics;

import java.io.IOException;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.HashMap;

import static com.dynamo.bob.pipeline.ShaderProgramBuilder.buildResultsToShaderDescBuildResults;

public class ShaderProgramBuilderEditor {
    static public ShaderUtil.Common.GLSLCompileResult buildGLSLVariantTextureArray(String resourcePath, String source, Graphics.ShaderDesc.ShaderType shaderType, Graphics.ShaderDesc.Language shaderLanguage, int maxPageCount, Shaderc.ShaderPrecision floatPrecision, Shaderc.ShaderPrecision intPrecision) throws IOException, CompileExceptionError {
        ShaderCompilePipeline.ShaderModuleDesc module = new ShaderCompilePipeline.ShaderModuleDesc();
        module.source = source;
        module.type = shaderType;

        ArrayList<ShaderCompilePipeline.ShaderModuleDesc> shaderDescs = new ArrayList<>();
        shaderDescs.add(module);

        ShaderCompilePipeline.Options options = new ShaderCompilePipeline.Options();
        options.defines.add("EDITOR");
        options.glslEmitUboAsPlainUniforms = true;
        options.glslEsDefaultFloatPrecision = floatPrecision;
        options.glslEsDefaultIntPrecision = intPrecision;

        ShaderCompilePipeline pipeline = ShaderProgramBuilder.newShaderPipeline(resourcePath, shaderDescs, options);
        try {
            Shaderc.ShaderCompileResult result = pipeline.crossCompile(shaderType, shaderLanguage, null, false);

            String compiledSource = new String(result.data);
            // SM330 supports array textures, but editor previews still upload atlas pages as
            // separate 2D textures. Keep the fallback until texture allocation, layer uploads,
            // and sampler binding are migrated together to real array textures.
            ShaderUtil.Common.GLSLCompileResult variantCompileResult = ShaderUtil.VariantTextureArrayFallback.transform(compiledSource, maxPageCount, shaderLanguage);
            SPIRVReflector reflector = pipeline.getReflectionData(shaderType);

            // If the variant transformation didn't do anything, we pass the original source but without array samplers
            if (variantCompileResult != null) {
                variantCompileResult.reflector = reflector;
                return variantCompileResult;
            } else {
                return new ShaderUtil.Common.GLSLCompileResult(compiledSource, reflector);
            }
        } finally {
            ShaderCompilePipeline.destroyShaderPipeline(pipeline);
        }
    }

    static private boolean isCompatibleLanguage(Graphics.ShaderDesc.ShaderType shaderType, Graphics.ShaderDesc.Language shaderLanguage) {
        if (shaderType == Graphics.ShaderDesc.ShaderType.SHADER_TYPE_COMPUTE) {
            return switch (shaderLanguage) {
                case LANGUAGE_SPIRV, LANGUAGE_GLSL_SM430, LANGUAGE_PSSL, LANGUAGE_WGSL, LANGUAGE_HLSL_60, LANGUAGE_MSL_22 -> true;
                default -> false;
            };
        } else {
            return true;
        }
    }

    // Called from editor for producing a ShaderDesc with a list of finalized shaders,
    // fully transformed from source to context shaders based on a list of languages
    static public ShaderProgramBuilder.ShaderDescBuildResult makeShaderDescWithVariants(
            String resourceOutputPath, ShaderCompilePipeline.ShaderModuleDesc[] shaderDescs,
            Graphics.ShaderDesc.Language[] shaderLanguages, int maxPageCount, Shaderc.ShaderPrecision floatPrecision, Shaderc.ShaderPrecision intPrecision) throws IOException, CompileExceptionError {

        if (Arrays.asList(shaderLanguages).contains(Graphics.ShaderDesc.Language.LANGUAGE_HLSL_60)) {
            // DX12 needs stage IO remapping and a merged root signature, including
            // recompilation with that signature. Share Bob's runtime compiler path.
            IShaderCompiler.CompileOptions compileOptions = new IShaderCompiler.CompileOptions();
            compileOptions.shaderAdapters = "";
            compileOptions.maxPageCount = maxPageCount;
            compileOptions.glslEsDefaultFloatPrecision = floatPrecision;
            compileOptions.glslEsDefaultIntPrecision = intPrecision;
            for (Graphics.ShaderDesc.Language language : shaderLanguages) {
                if (isCompatibleLanguage(shaderDescs[0].type, language)) {
                    compileOptions.forceIncludeShaderLanguages.add(language);
                }
            }
            try {
                return buildResultsToShaderDescBuildResults(
                    ShaderCompilers.GetCommonShaderCompiler(Platform.X86_64Win32).compile(
                        new ArrayList<>(Arrays.asList(shaderDescs)), resourceOutputPath, compileOptions));
            } catch (CompileExceptionError e) {
                ShaderProgramBuilder.ShaderDescBuildResult result = new ShaderProgramBuilder.ShaderDescBuildResult();
                result.buildWarnings = new String[] { e.getMessage() };
                return result;
            }
        }

        ShaderCompilePipeline.Options options = new ShaderCompilePipeline.Options();
        options.glslEsDefaultFloatPrecision = floatPrecision;
        options.glslEsDefaultIntPrecision = intPrecision;

        ShaderCompilePipeline pipeline;
        ArrayList<ShaderCompilePipeline.ShaderModuleDesc> shaderModuleDescsArrayList = new ArrayList<>(Arrays.asList(shaderDescs));

        try {
            pipeline = ShaderProgramBuilder.newShaderPipeline(resourceOutputPath, shaderModuleDescsArrayList, options);
        } catch (Exception e) {
            ShaderProgramBuilder.ShaderDescBuildResult res = new ShaderProgramBuilder.ShaderDescBuildResult();
            res.buildWarnings = new String[] { e.getMessage()};
            return res;
        }

        try {
            HashMap<Graphics.ShaderDesc.ShaderType, Boolean> shaderTypeKeys = new HashMap<>();
            ArrayList<ShaderProgramBuilder.ShaderBuildResult> shaderBuildResults = new ArrayList<>();

            for (Graphics.ShaderDesc.Language shaderLanguage : shaderLanguages) {
                for (ShaderCompilePipeline.ShaderModuleDesc shaderModule : shaderModuleDescsArrayList) {
                    // Some languages might not be compatible with the shader type, e.g webgl and compute shaders
                    if (!isCompatibleLanguage(shaderModule.type, shaderLanguage)) {
                        continue;
                    }

                    if (!shaderTypeKeys.containsKey(shaderModule.type)) {
                        shaderTypeKeys.put(shaderModule.type, true);
                    }

                    Shaderc.ShaderCompileResult result = new Shaderc.ShaderCompileResult();
                    byte[] source;
                    try {
                        result = pipeline.crossCompile(shaderModule.type, shaderLanguage, null, false);
                        source = result.data;
                    } catch (CompileExceptionError e) {
                        shaderBuildResults.add(new ShaderProgramBuilder.ShaderBuildResult(new String[]{e.getMessage()}));
                        continue;
                    }

                    boolean variantTextureArray = false;

                    if (ShaderUtil.VariantTextureArrayFallback.isRequired(shaderLanguage)) {
                        ShaderUtil.Common.GLSLCompileResult variantCompileResult = ShaderUtil.VariantTextureArrayFallback.transform(new String(source), maxPageCount, shaderLanguage);
                        if (variantCompileResult != null && variantCompileResult.arraySamplers.length > 0) {
                            source = variantCompileResult.source.getBytes();
                            variantTextureArray = true;
                        }
                    }

                    result.data = source;

                    Graphics.ShaderDesc.Shader.Builder builder = ShaderProgramBuilder.makeShaderBuilder(result, shaderLanguage, shaderModule.type);

                    // Note: We are not doing builder.setVariantTextureArray(variantTextureArray); because calling that function
                    //       will mark the field as being set, regardless of the value. We only want to mark the field if we need to.
                    if (variantTextureArray) {
                        builder.setVariantTextureArray(true);
                    }
                    shaderBuildResults.add(new ShaderProgramBuilder.ShaderBuildResult(builder));
                }
            }

            ShaderProgramBuilder.ShaderCompileResult compileResult = new ShaderProgramBuilder.ShaderCompileResult();
            compileResult.setShaderSourcePaths(shaderModuleDescsArrayList);

            for(Graphics.ShaderDesc.ShaderType type : shaderTypeKeys.keySet()) {
                SPIRVReflector reflector = pipeline.getReflectionData(type);
                if (reflector != null) {
                    compileResult.reflectors.add(reflector);
                }
            }

            compileResult.shaderBuildResults = shaderBuildResults;
            ShaderProgramBuilder.buildVisibleInstanceProgram(resourceOutputPath, shaderModuleDescsArrayList, options,
                pipeline, Arrays.asList(shaderLanguages), shaderTypeKeys.keySet(), compileResult);
            return buildResultsToShaderDescBuildResults(compileResult);
        } finally {
            ShaderCompilePipeline.destroyShaderPipeline(pipeline);
        }
    }
}
