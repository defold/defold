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

package com.dynamo.bob.pipeline.shader;

import java.io.File;
import java.io.IOException;
import java.nio.ByteBuffer;
import java.nio.ByteOrder;
import java.nio.IntBuffer;
import java.nio.charset.StandardCharsets;
import java.util.ArrayList;
import java.util.EnumMap;
import java.util.HashMap;
import java.util.HashSet;
import java.util.List;
import java.util.Map;
import java.util.TreeSet;

import com.dynamo.bob.Bob;
import com.dynamo.bob.Platform;
import com.dynamo.bob.pipeline.ShaderUtil;
import com.dynamo.bob.CompileExceptionError;
import com.dynamo.bob.pipeline.ShadercJni;
import com.dynamo.bob.util.Exec;
import com.dynamo.bob.util.Exec.Result;
import com.dynamo.bob.util.MurmurHash;

import com.dynamo.graphics.proto.Graphics.PlatformProfile.OS;
import com.dynamo.graphics.proto.Graphics.ShaderDesc;

import org.apache.commons.io.FileUtils;
import com.dynamo.bob.pipeline.Shaderc;

public class ShaderCompilePipeline {

    public static class Options {
        // Editor previews bind individual uniforms instead of uniform buffers.
        public boolean glslEmitUboAsPlainUniforms;
        public boolean splitTextureSamplers;
        public int maxPageCount;
        public boolean remapVertexFragmentIOForHLSL;
        // Select HLSL source when a downstream compiler handles the binary stage.
        // This option does not affect GLSL, MSL, WGSL or SPIR-V output.
        public Shaderc.HLSLOutputMode hLSLOutputMode = Shaderc.HLSLOutputMode.HLSL_OUTPUT_MODE_BINARY;
        public ArrayList<String> defines = new ArrayList<>();
        public String externalToolPath;
        public String externalToolArgs;
        public Platform targetPlatform;
        public Shaderc.ShaderPrecision glslEsDefaultFloatPrecision = Shaderc.ShaderPrecision.SHADER_PRECISION_MEDIUMP;
        public Shaderc.ShaderPrecision glslEsDefaultIntPrecision   = Shaderc.ShaderPrecision.SHADER_PRECISION_HIGHP;
    }

    public static class ShaderModuleDesc {
        public String source;
        public String resourcePath;
        public ShaderDesc.ShaderType type;
    }

    protected static class ShaderModule {
        ShaderModuleDesc desc;
        public File spirvFile;
        // Keep both inputs for an ES 2.0 retry before stage bindings are remapped.
        private File preRemapSpirv;
        private File unoptimizedSpirv;
        protected SPIRVReflector spirvReflector = null;
        protected long spirvContext = 0;
        protected ShaderUtil.Common.GLSLShaderInfo shaderInfo;

        public ShaderModule(ShaderModuleDesc desc) {
            this.desc = desc;
        }
    }

    protected String pipelineName;
    protected ArrayList<ShaderModule> shaderModules = new ArrayList<>();
    protected ArrayList<File> tempFiles = new ArrayList<>();
    protected Options options                       = null;

    private Map<ShaderDesc.ShaderType, byte[]> gles100Sources;

    private static String tintExe = null;
    private static String glslangExe = null;
    private static String spirvOptExe = null;
    private static String spirvCrossExe = null;

    public ShaderCompilePipeline(String pipelineName) throws IOException {
        this.pipelineName = pipelineName;
        tintExe = Bob.getHostExeOnce("tint", tintExe);
        glslangExe = Bob.getHostExeOnce("glslang", glslangExe);
        spirvOptExe = Bob.getHostExeOnce("spirv-opt", spirvOptExe);
    }

    protected void reset() {
        gles100Sources = null;
        for (File tempFile : tempFiles) {
            FileUtils.deleteQuietly(tempFile);
        }
        tempFiles.clear();
        shaderModules.clear();
    }

    protected File createTempFile(String prefix, String suffix) throws IOException {
        File file = File.createTempFile(prefix, suffix);
        tempFiles.add(file);
        return file;
    }

    private static String ShaderTypeToSpirvStage(ShaderDesc.ShaderType shaderType) {
        return switch (shaderType) {
            case SHADER_TYPE_VERTEX -> "vert";
            case SHADER_TYPE_FRAGMENT -> "frag";
            case SHADER_TYPE_COMPUTE -> "comp";
        };
    }

    protected static Integer ShaderLanguageToVersion(ShaderDesc.Language shaderLanguage) {
        return switch (shaderLanguage) {
            case LANGUAGE_GLSL_SM120 -> 120;
            case LANGUAGE_GLES_SM100 -> 100;
            case LANGUAGE_GLES_SM300 -> 300;
            case LANGUAGE_GLSL_SM330 -> 330;
            case LANGUAGE_GLSL_SM430 -> 430;
            case LANGUAGE_HLSL_60    -> 60;
            case LANGUAGE_MSL_22     -> 22;
            default -> 0;
        };
    }

    protected static int ToShadercShaderStageValue(ShaderDesc.ShaderType type) {
        return switch (type) {
            case SHADER_TYPE_VERTEX -> Shaderc.ShaderStage.SHADER_STAGE_VERTEX.getValue();
            case SHADER_TYPE_FRAGMENT -> Shaderc.ShaderStage.SHADER_STAGE_FRAGMENT.getValue();
            case SHADER_TYPE_COMPUTE -> Shaderc.ShaderStage.SHADER_STAGE_COMPUTE.getValue();
        };
    }

    protected static boolean ShaderLanguageIsGLSL(ShaderDesc.Language shaderLanguage) {
        return shaderLanguage == ShaderDesc.Language.LANGUAGE_GLSL_SM120 ||
               shaderLanguage == ShaderDesc.Language.LANGUAGE_GLES_SM100 ||
               shaderLanguage == ShaderDesc.Language.LANGUAGE_GLES_SM300 ||
               shaderLanguage == ShaderDesc.Language.LANGUAGE_GLSL_SM330 ||
               shaderLanguage == ShaderDesc.Language.LANGUAGE_GLSL_SM430;
    }

    protected static boolean CanBeCrossCompiled(ShaderDesc.Language shaderLanguage) {
        return ShaderLanguageIsGLSL(shaderLanguage) ||
               shaderLanguage == ShaderDesc.Language.LANGUAGE_WGSL ||
               shaderLanguage == ShaderDesc.Language.LANGUAGE_HLSL_60 ||
               shaderLanguage == ShaderDesc.Language.LANGUAGE_MSL_22;
    }

    private static byte[] RemapTextureSamplers(ArrayList<Shaderc.ShaderResource> textures, String source) {
        // Textures are remapped via spirv-cross according to:
        //   SPIRV_Cross_Combined<TEXTURE_NAME><SAMPLER_NAME>
        //
        // Due to WGSL, before we pass the source into crosscompilation, we 'expand' samplers into texture + sampler:
        //   uniform sampler2D my_texture;
        // which becomes:
        //   uniform texture2D my_texture;
        //   uniform sampler   my_texture_separated;
        //
        // So these two rules together then becomes:
        //   uniform sampler2D my_texture; ==> SPIRV_Cross_Combinedsampler_2dsampler_2d_separated
        //
        // Even without the separation of texture/sampler, we will still need to rename the texture in the source
        // due to how spirv-cross works.
        for (Shaderc.ShaderResource texture : textures) {
            String spirvCrossSamplerName = String.format("SPIRV_Cross_Combined%s%s_separated", texture.name, texture.name);
            source = source.replaceAll(spirvCrossSamplerName, texture.name);
        }
        return source.getBytes(StandardCharsets.UTF_8);
    }

    protected String intermediateResourceToProjectPath(String message, String projectPath) {
        if (projectPath == null) {
            return message;
        }
        for (File file : tempFiles) {
            message = message.replace(file.getAbsolutePath(), projectPath);
        }
        return message;
    }

    private void checkResult(String resourcePath, Result result) throws CompileExceptionError {
        if (result.ret != 0) {
            String[] tokenizedResult = intermediateResourceToProjectPath(new String(result.stdOutErr), resourcePath).split(":", 2);
            String message = tokenizedResult[0];
            if(tokenizedResult.length != 1) {
                message = tokenizedResult[1];
            }
            throw new CompileExceptionError(message);
        }
    }

    protected void generateWGSL(String resourcePath, ShaderDesc.ShaderType shaderType, String pathFileInSpv, String pathFileOutWGSL) throws IOException, CompileExceptionError {
        Result result = Exec.execResult(tintExe,
            "--format", "wgsl",
            "--allow-non-uniform-derivatives", "true",
            "-o", pathFileOutWGSL,
            pathFileInSpv);
        checkResult(resourcePath, result);

        if (shaderType == ShaderDesc.ShaderType.SHADER_TYPE_VERTEX) {
            File outputFile = new File(pathFileOutWGSL);
            String source = FileUtils.readFileToString(outputFile, StandardCharsets.UTF_8);
            try {
                source = WgslShader.addFlippedVertexEntryPoint(source);
            } catch (IllegalArgumentException e) {
                throw new CompileExceptionError(e.getMessage() + " for " + resourcePath);
            }
            FileUtils.writeStringToFile(outputFile, source, StandardCharsets.UTF_8);
        }
    }

    private void generateSPIRv(String resourcePath, ShaderDesc.ShaderType shaderType, String pathFileInGLSL, String pathFileOutSpv) throws IOException, CompileExceptionError {
        ArrayList<String> args = new ArrayList<>();
        args.add(glslangExe);
        args.add("-w");
        args.add("--entry-point");
        args.add("main");
        args.add("--auto-map-bindings");
        args.add("--auto-map-locations");
        // Preserve buffer members for reflection; optimize separately with spirv-opt.
        args.add("-Od");
        args.add("--resource-set-binding");
        args.add("frag");
        args.add("1");
        args.add("-S");
        args.add(ShaderTypeToSpirvStage(shaderType));
        args.add("-o");
        args.add(pathFileOutSpv);
        args.add("-V");
        for (String define : this.options.defines) {
            args.add("-D" + define);
        }
        args.add(pathFileInGLSL);

        Result result = Exec.execResult(args.toArray(new String[0]));
        checkResult(resourcePath, result);
    }

    // GLSL ES 1.00 Appendix A only allows the index update in a for-loop increment.
    // --ssa-rewrite can move accumulator assignments there, and --merge-blocks can
    // fold a whole loop body into the continue block. Keep inlining so uniform
    // arrays are indexed directly by the loop variable (#12866).
    private static final List<String> GLES100_LOOP_PASSES = List.of(
            "--wrap-opkill", "--eliminate-dead-branches", "--merge-return",
            "--inline-entry-points-exhaustive", "--eliminate-dead-functions",
            "--eliminate-dead-code-aggressive", "--private-to-local", "--scalar-replacement=0",
            "--convert-local-access-chains", "--eliminate-local-single-block",
            "--eliminate-local-single-store", "--eliminate-dead-code-aggressive",
            "--combine-access-chains", "--simplify-instructions",
            // Local propagation can expose more dead branches and unused resources.
            "--eliminate-dead-branches", "--eliminate-dead-code-aggressive");

    private File optimizeSpirv(String resourcePath, File input, List<String> passes) throws IOException, CompileExceptionError {
        File output = createTempFile(pipelineName, ".optimized.spv");
        ArrayList<String> args = new ArrayList<>();
        args.add(spirvOptExe);
        args.addAll(passes);
        args.add(input.getAbsolutePath());
        args.add("-o");
        args.add(output.getAbsolutePath());
        checkResult(resourcePath, Exec.execResult(args.toArray(new String[0])));
        return output;
    }

    private static boolean containsLoop(byte[] spirv) throws CompileExceptionError {
        IntBuffer words = ByteBuffer.wrap(spirv).order(ByteOrder.LITTLE_ENDIAN).asIntBuffer();
        // Skip the five-word header and inspect instruction opcodes, never operands.
        for (int offset = 5; offset < words.limit();) {
            int instruction = words.get(offset);
            int wordCount = instruction >>> 16;
            if (wordCount == 0 || wordCount > words.limit() - offset) {
                throw new CompileExceptionError("Invalid SPIR-V instruction length at word " + offset);
            }
            if ((instruction & 0xffff) == 246) { // OpLoopMerge
                return true;
            }
            offset += wordCount;
        }
        return false;
    }

    private static void loadSpirv(ShaderModule module, File file, byte[] spirv) {
        module.spirvFile = file;
        module.spirvContext = ShadercJni.NewShaderContext(ToShadercShaderStageValue(module.desc.type), spirv);
        module.spirvReflector = new SPIRVReflector(module.spirvContext, module.desc.type);
    }

    private Map<ShaderDesc.ShaderType, byte[]> compileGles100Loops() throws IOException, CompileExceptionError {
        // Prefer -O: it can remove disabled operations even when they use active
        // samplers or no samplers at all. Retry only stages that fail ES 1.00 checks.
        Map<ShaderDesc.ShaderType, byte[]> sources = new EnumMap<>(ShaderDesc.ShaderType.class);
        Map<ShaderDesc.ShaderType, Result> failures = new EnumMap<>(ShaderDesc.ShaderType.class);
        File config = null;
        for (ShaderModule module : shaderModules) {
            if (module.desc.type == ShaderDesc.ShaderType.SHADER_TYPE_COMPUTE ||
                    !containsLoop(FileUtils.readFileToByteArray(module.preRemapSpirv))) {
                continue;
            }
            if (config == null) {
                config = createGles100Config(module.desc.resourcePath);
            }
            Shaderc.ShaderCompileResult regular = crossCompileStage(module.desc.type, ShaderDesc.Language.LANGUAGE_GLES_SM100, null, false);
            Result validation = validateGles100(config, module, regular.data);
            if (validation.ret == 0) {
                sources.put(module.desc.type, regular.data);
            } else {
                failures.put(module.desc.type, validation);
            }
        }
        if (failures.isEmpty()) {
            return sources;
        }

        // Reconcile both stages together without modifying the shared reflection.
        // Stages that didn't fail reuse the regular optimizer output.
        ShaderCompilePipeline variant = new ShaderCompilePipeline(pipelineName);
        variant.options = options;
        try {
            for (ShaderModule original : shaderModules) {
                ShaderModule module = new ShaderModule(original.desc);
                variant.shaderModules.add(module);
                Result failure = failures.get(original.desc.type);
                File file = failure == null ? original.preRemapSpirv
                        : optimizeSpirv(original.desc.resourcePath, original.unoptimizedSpirv, GLES100_LOOP_PASSES);
                loadSpirv(module, file, FileUtils.readFileToByteArray(file));
                // Check the stage before merging can hide a disabled fragment sampler.
                if (failure != null && hasUnreflectedSampler(module, original)) {
                    checkResult(original.desc.resourcePath, failure);
                }
                module.shaderInfo = original.shaderInfo;
            }
            variant.postProcessGraphicsStages(true);
            for (ShaderModule module : variant.shaderModules) {
                ShaderDesc.ShaderType stage = module.desc.type;
                Shaderc.ShaderCompileResult retry = variant.crossCompileStage(stage, ShaderDesc.Language.LANGUAGE_GLES_SM100, null, false);
                if (failures.containsKey(stage) || sources.containsKey(stage)) {
                    checkResult(module.desc.resourcePath, validateGles100(config, module, retry.data));
                }
                sources.put(stage, retry.data);
            }
            return sources;
        } finally {
            destroyShaderPipeline(variant);
        }
    }

    // Merging removes shared bindings from the fragment reflector, but not from
    // the SPIR-V module. ES 2.0 needs the names used by this stage's source.
    private static ArrayList<Shaderc.ShaderResource> getStageTextures(ShaderModule module) {
        if (module.desc.type == ShaderDesc.ShaderType.SHADER_TYPE_FRAGMENT) {
            return new SPIRVReflector(module.spirvContext, module.desc.type).getTextures();
        }
        return module.spirvReflector.getTextures();
    }

    private static boolean hasUnreflectedSampler(ShaderModule variant, ShaderModule original) {
        List<Shaderc.ShaderResource> textures = getStageTextures(original);
        for (Shaderc.ShaderResource texture : variant.spirvReflector.getTextures()) {
            if (textures.stream().noneMatch(t -> t.nameHash == texture.nameHash)) {
                return true;
            }
        }
        return false;
    }

    private File createGles100Config(String resourcePath) throws IOException, CompileExceptionError {
        Result defaults = Exec.execResult(glslangExe, "-c");
        checkResult(resourcePath, defaults);
        String limits = new String(defaults.stdOutErr, StandardCharsets.UTF_8)
                .replace("nonInductiveForLoops 1", "nonInductiveForLoops 0")
                .replace("generalUniformIndexing 1", "generalUniformIndexing 0");
        if (!limits.contains("nonInductiveForLoops 0") || !limits.contains("generalUniformIndexing 0")) {
            throw new CompileExceptionError("Unable to enable GLSL ES 1.00 loop and indexing checks for " + resourcePath);
        }
        File config = createTempFile(pipelineName, ".conf");
        FileUtils.writeStringToFile(config, limits, StandardCharsets.UTF_8);
        return config;
    }

    private Result validateGles100(File config, ShaderModule module, byte[] source) throws IOException, CompileExceptionError {
        File shader = createTempFile(pipelineName, "." + ShaderTypeToSpirvStage(module.desc.type));
        // The build and editor paths convert arrays after cross-compilation.
        // Validate the same page samplers while leaving their variant metadata intact.
        String glsl = new String(source, StandardCharsets.UTF_8);
        if (glsl.contains("sampler2DArray")) {
            ShaderUtil.Common.GLSLCompileResult lowered = ShaderUtil.VariantTextureArrayFallback.transform(
                    glsl, options.maxPageCount, ShaderDesc.Language.LANGUAGE_GLES_SM100);
            if (lowered != null) {
                glsl = lowered.source;
            }
        }
        FileUtils.writeStringToFile(shader, glsl, StandardCharsets.UTF_8);
        return Exec.execResult(glslangExe, "-l", config.getAbsolutePath(), shader.getAbsolutePath());
    }

    private ShaderModule getShaderModule(ShaderDesc.ShaderType shaderStage) {
        for (ShaderModule module : shaderModules) {
            if (module.desc.type == shaderStage) {
                return module;
            }
        }
        return null;
    }

    protected static final class CrossCompileOptions {
        final ShaderDesc.ShaderType shaderType;
        final ShaderDesc.Language shaderLanguage;
        final int version;
        String rootSignatureOverride;
        boolean hLSLMoveSVPositionToFront;

        CrossCompileOptions(ShaderDesc.ShaderType shaderType, ShaderDesc.Language shaderLanguage, int version) {
            this.shaderType = shaderType;
            this.shaderLanguage = shaderLanguage;
            this.version = version;
        }
    }

    protected Shaderc.ShaderCompileResult generateCrossCompiledShader(CrossCompileOptions compileOptions) throws CompileExceptionError {
        ShaderDesc.ShaderType shaderType = compileOptions.shaderType;
        ShaderDesc.Language shaderLanguage = compileOptions.shaderLanguage;
        int versionOut = compileOptions.version;

        long compiler = 0;

        ShaderModule module = getShaderModule(shaderType);
        assert module != null;

        if (shaderLanguage == ShaderDesc.Language.LANGUAGE_HLSL_60) {
            compiler = ShadercJni.NewShaderCompiler(module.spirvContext, Shaderc.ShaderLanguage.SHADER_LANGUAGE_HLSL.getValue());
        } else if (shaderLanguage == ShaderDesc.Language.LANGUAGE_MSL_22) {
            compiler = ShadercJni.NewShaderCompiler(module.spirvContext, Shaderc.ShaderLanguage.SHADER_LANGUAGE_MSL.getValue());
        } else {
            compiler = ShadercJni.NewShaderCompiler(module.spirvContext, Shaderc.ShaderLanguage.SHADER_LANGUAGE_GLSL.getValue());
        }

        Shaderc.ShaderCompilerOptions opts = new Shaderc.ShaderCompilerOptions();
        if (shaderLanguage == ShaderDesc.Language.LANGUAGE_GLSL_SM430 ||
            shaderLanguage == ShaderDesc.Language.LANGUAGE_GLSL_SM330 ||
            shaderLanguage == ShaderDesc.Language.LANGUAGE_GLES_SM300) {
            // GL/ES has one SSBO binding namespace. Rank unique descriptor pairs
            // across all stages, matching GetStorageBufferBindingIndex in the
            // runtime. Leave reflection and non-GL shader decorations intact.
            TreeSet<Long> storageBindings = new TreeSet<>();
            for (ShaderModule stage : shaderModules) {
                for (Shaderc.ShaderResource resource : stage.spirvReflector.getSsbos()) {
                    storageBindings.add(((long) resource.set << 32) | Integer.toUnsignedLong(resource.binding));
                }
            }
            for (ShaderModule stage : shaderModules) {
                // Shared resources are removed from the fragment reflection
                // during reconciliation, but still occur in its SPIR-V module.
                for (Shaderc.ShaderResource resource : stage.spirvReflector.getSsbos()) {
                    long key = ((long) resource.set << 32) | Integer.toUnsignedLong(resource.binding);
                    int binding = storageBindings.headSet(key).size();
                    if (binding > 255) {
                        ShadercJni.DeleteShaderCompiler(compiler);
                        throw new CompileExceptionError("Too many shader storage buffer bindings for GLSL");
                    }
                    ShadercJni.SetResourceBinding(module.spirvContext, compiler, resource.nameHash, binding);
                }
            }
            if (!storageBindings.isEmpty())
                versionOut = Math.max(versionOut, shaderLanguage == ShaderDesc.Language.LANGUAGE_GLES_SM300 ? 310 : 430);
        }
        opts.version                       = versionOut;
        opts.entryPoint                    = "main";
        opts.removeUnusedVariables         = 1;
        opts.no420PackExtension            = 1;
        opts.glslEsDefaultFloatPrecision   = this.options.glslEsDefaultFloatPrecision;
        opts.glslEsDefaultIntPrecision     = this.options.glslEsDefaultIntPrecision;
        if (this.options.targetPlatform != null) {
            if (this.options.targetPlatform.matchesOS(OS.OS_ID_IOS)) {
                opts.targetPlatform = Shaderc.ShaderCompilerPlatform.SHADER_COMPILER_PLATFORM_IOS;
            } else if (this.options.targetPlatform.isMacOS()) {
                opts.targetPlatform = Shaderc.ShaderCompilerPlatform.SHADER_COMPILER_PLATFORM_MACOS;
            } else if (this.options.targetPlatform == Platform.X86_64XBone) {
                opts.targetPlatform = Shaderc.ShaderCompilerPlatform.SHADER_COMPILER_PLATFORM_XBONE;
            }
        }

        if (shaderLanguage == ShaderDesc.Language.LANGUAGE_HLSL_60 &&
            shaderType != ShaderDesc.ShaderType.SHADER_TYPE_COMPUTE) {
            // Keep graphics-stage interface variables intact for HLSL so VS->PS linkage stays stable.
            opts.removeUnusedVariables = 0;
        }

        if (this.options.glslEmitUboAsPlainUniforms || shaderLanguage == ShaderDesc.Language.LANGUAGE_GLES_SM100 || shaderLanguage == ShaderDesc.Language.LANGUAGE_GLSL_SM120) {
            opts.glslEmitUboAsPlainUniforms = 1;
        }

        if (shaderLanguage == ShaderDesc.Language.LANGUAGE_GLES_SM100 || shaderLanguage == ShaderDesc.Language.LANGUAGE_GLES_SM300) {
            opts.glslEs = 1;
        }

        // Java owns external tool selection and arguments so NDA-sensitive flags stay out of C++.
        opts.externalCompilerPath = this.options.externalToolPath;
        opts.externalCompilerArgs = this.options.externalToolArgs;
        opts.rootSignatureOverride = compileOptions.rootSignatureOverride;
        opts.hLSLMoveSVPositionToFront = (byte) (compileOptions.hLSLMoveSVPositionToFront ? 1 : 0);
        opts.hLSLOutputMode = this.options.hLSLOutputMode;

        Shaderc.ShaderCompileResult result = ShadercJni.Compile(module.spirvContext, compiler, opts);
        ShadercJni.DeleteShaderCompiler(compiler);
        return result;
    }

    protected void addShaderModule(ShaderModuleDesc desc) {
        shaderModules.add(new ShaderModule(desc));
    }

    protected void prepare() throws IOException, CompileExceptionError {
        if (this.shaderModules.size() == 0) {
            return;
        }

        // Generate SPIR-V for each module
        for (ShaderModule module : this.shaderModules) {
            String baseName = this.pipelineName + "." + ShaderTypeToSpirvStage(module.desc.type);

            File fileInGLSL = createTempFile(baseName, ".glsl");

            String glsl = module.desc.source;
            if (this.options.splitTextureSamplers) {
                // We need to expand all combined samplers into texture + sampler due for certain targets (webgpu + dx12)
                glsl = ShaderUtil.ES2ToES3Converter.transformTextureUniforms(module.desc.source).output;
            }
            FileUtils.writeByteArrayToFile(fileInGLSL, glsl.getBytes());

            File fileOutSpv = createTempFile(baseName, ".spv");
            generateSPIRv(module.desc.resourcePath, module.desc.type, fileInGLSL.getAbsolutePath(), fileOutSpv.getAbsolutePath());

            module.preRemapSpirv = optimizeSpirv(module.desc.resourcePath, fileOutSpv, List.of("-O"));
            byte[] spirv = FileUtils.readFileToByteArray(module.preRemapSpirv);
            module.unoptimizedSpirv = fileOutSpv;
            loadSpirv(module, module.preRemapSpirv, spirv);
            module.shaderInfo = ShaderUtil.Common.getShaderInfo(module.desc.source);
        }

        postProcessGraphicsStages(true);
    }

    // SPIR-V modules are compiled one stage at a time. Reconcile and validate the
    // graphics-stage interface before any backend consumes those modules.
    protected void postProcessGraphicsStages(boolean mergeStageResources) throws IOException, CompileExceptionError {
        ShaderModule vertexModule = null;
        ShaderModule fragmentModule = null;

        for (ShaderModule module : this.shaderModules) {
            if (module.desc.type == ShaderDesc.ShaderType.SHADER_TYPE_VERTEX) {
                vertexModule = module;
            } else if (module.desc.type == ShaderDesc.ShaderType.SHADER_TYPE_FRAGMENT) {
                fragmentModule = module;
            }
        }

        if (vertexModule != null && fragmentModule != null) {
            validateStorageBufferAccessModes(vertexModule, fragmentModule);
            HashMap<Long, Integer> mergedResources = new HashMap<>();
            long compilerVs = 0;
            long compilerFs = 0;
            if (this.options != null && this.options.remapVertexFragmentIOForHLSL) {
                RemapCompilers remapCompilers = remapOutputsAndInputsForHLSL(vertexModule, fragmentModule);
                compilerVs = remapCompilers.vertexCompiler;
                compilerFs = remapCompilers.fragmentCompiler;
            } else {
                compilerFs = remapFragmentInputsToVertexOutputs(vertexModule, fragmentModule);
            }
            if (mergeStageResources) {
                compilerFs = mergeResources(vertexModule, fragmentModule, compilerFs, mergedResources);
            }

            // If we remapped the input/outputs or the resources, we need to re-generate the spir-v
            if (compilerVs != 0 || compilerFs != 0) {
                if (compilerVs != 0) {
                    recompileSpirvModule(vertexModule, compilerVs);
                }
                if (compilerFs != 0) {
                    recompileSpirvModule(fragmentModule, compilerFs);
                }

                // Stage and access flags are reflection metadata, not SPIR-V decorations. Re-apply after context regeneration.
                int mergedStageFlags = Shaderc.ShaderStage.SHADER_STAGE_VERTEX.getValue() | Shaderc.ShaderStage.SHADER_STAGE_FRAGMENT.getValue();
                for (Map.Entry<Long, Integer> mergedResource : mergedResources.entrySet()) {
                    ShadercJni.SetResourceStageFlags(vertexModule.spirvContext, mergedResource.getKey(), mergedStageFlags);
                    ShadercJni.SetResourceAccessFlags(vertexModule.spirvContext, mergedResource.getKey(), mergedResource.getValue());
                }
                if (!mergedResources.isEmpty()) {
                    vertexModule.spirvReflector = new SPIRVReflector(vertexModule.spirvContext, vertexModule.desc.type);
                }
                for (Long mergedResource : mergedResources.keySet()) {
                    fragmentModule.spirvReflector.removeResourceByNameHash(mergedResource);
                }
            }

            validateGraphicsStageInterfaces(vertexModule, fragmentModule);
        }
    }

    private static class RemapCompilers {
        long vertexCompiler = 0;
        long fragmentCompiler = 0;
    }

    private static boolean isBuiltInStageIO(Shaderc.ShaderResource resource) {
        return resource == null || resource.name == null || resource.name.startsWith("gl_");
    }

    private static long ensureSpirvCompiler(long existingCompiler, long spirvContext) {
        if (existingCompiler != 0) {
            return existingCompiler;
        }
        return ShadercJni.NewShaderCompiler(spirvContext, Shaderc.ShaderLanguage.SHADER_LANGUAGE_SPIRV.getValue());
    }

    private static int getStageIOLocationSpan(Shaderc.ShaderResource resource) {
        if (resource == null || resource.type == null) {
            return 1;
        }
        int columnCount = Math.max(1, resource.type.columnCount);
        int arraySize = Math.max(1, resource.type.arraySize);
        return columnCount * arraySize;
    }

    // SPIR-V modules are compiled one stage at a time, so matching vertex outputs and
    // fragment inputs can receive different automatically assigned locations. Preserve
    // the vertex stage and restore the fragment-stage remapping used by all backends
    // before the HLSL-specific remapper was introduced.
    private long remapFragmentInputsToVertexOutputs(ShaderModule vertexModule, ShaderModule fragmentModule) {
        long compiler = 0;
        for (Shaderc.ShaderResource output : vertexModule.spirvReflector.getOutputs()) {
            for (Shaderc.ShaderResource input : fragmentModule.spirvReflector.getInputs()) {
                if (output.name.equals(input.name) && output.location != input.location) {
                    compiler = ensureSpirvCompiler(compiler, fragmentModule.spirvContext);
                    ShadercJni.SetResourceLocation(fragmentModule.spirvContext, compiler, input.nameHash, output.location);
                }
            }
        }
        return compiler;
    }

    private void validateGraphicsStageInterfaces(ShaderModule vertexModule, ShaderModule fragmentModule) throws CompileExceptionError {
        HashMap<String, Shaderc.ShaderResource> outputByName = new HashMap<>();
        for (Shaderc.ShaderResource output : vertexModule.spirvReflector.getOutputs()) {
            if (!isBuiltInStageIO(output)) {
                outputByName.put(output.name, output);
            }
        }

        for (Shaderc.ShaderResource input : fragmentModule.spirvReflector.getInputs()) {
            if (isBuiltInStageIO(input)) {
                continue;
            }

            Shaderc.ShaderResource output = outputByName.get(input.name);
            // Preserve support for legacy shaders with fragment-only varyings.
            // Cross-stage validation applies to interface entries shared by name.
            if (output == null) {
                continue;
            }

            int outputLocation = Byte.toUnsignedInt(output.location);
            int inputLocation = Byte.toUnsignedInt(input.location);
            if (outputLocation != inputLocation) {
                throw new CompileExceptionError(String.format(
                        "Shader stage location mismatch for '%s': vertex output location %d in '%s', fragment input location %d in '%s'",
                        input.name, outputLocation, vertexModule.desc.resourcePath, inputLocation, fragmentModule.desc.resourcePath));
            }

            if (!SPIRVReflector.AreResourceTypesEqual(vertexModule.spirvReflector, fragmentModule.spirvReflector, output, input)) {
                throw new CompileExceptionError(String.format(
                        "Shader stage type mismatch for '%s' at location %d between '%s' and '%s'",
                        input.name, inputLocation, vertexModule.desc.resourcePath, fragmentModule.desc.resourcePath));
            }
        }
    }

    private void validateStorageBufferAccessModes(ShaderModule vertexModule, ShaderModule fragmentModule) throws CompileExceptionError {
        for (Shaderc.ShaderResource vertexSsbo : vertexModule.spirvReflector.getSsbos()) {
            for (Shaderc.ShaderResource fragmentSsbo : fragmentModule.spirvReflector.getSsbos()) {
                boolean sameBinding = vertexSsbo.set == fragmentSsbo.set && vertexSsbo.binding == fragmentSsbo.binding;
                boolean sameResource = vertexSsbo.name.equals(fragmentSsbo.name) &&
                        SPIRVReflector.AreResourceTypesEqual(vertexModule.spirvReflector, fragmentModule.spirvReflector, vertexSsbo, fragmentSsbo);
                if (!sameBinding && !sameResource) {
                    continue;
                }

                int vertexAccess = Byte.toUnsignedInt(vertexSsbo.accessFlags);
                int fragmentAccess = Byte.toUnsignedInt(fragmentSsbo.accessFlags);
                if (vertexAccess != fragmentAccess) {
                    throw new CompileExceptionError(String.format(
                            "Storage buffer access mismatch for '%s': vertex access flags 0x%x in '%s', fragment access flags 0x%x in '%s'",
                            vertexSsbo.name, vertexAccess, vertexModule.desc.resourcePath,
                            fragmentAccess, fragmentModule.desc.resourcePath));
                }
            }
        }
    }

    private void recompileSpirvModule(ShaderModule module, long compiler) throws IOException, CompileExceptionError {
        Shaderc.ShaderCompilerOptions opts = new Shaderc.ShaderCompilerOptions();
        opts.entryPoint = "main";

        Shaderc.ShaderCompileResult remappedSpv = ShadercJni.Compile(module.spirvContext, compiler, opts);
        ShadercJni.DeleteShaderCompiler(compiler);

        if (remappedSpv == null) {
            throw new CompileExceptionError("Failed to regenerate remapped SPIR-V for shader module: compiler returned null");
        }
        if (remappedSpv.lastError != null && !remappedSpv.lastError.isEmpty()) {
            throw new CompileExceptionError("Failed to regenerate remapped SPIR-V for shader module: " + remappedSpv.lastError);
        }

        long remappedSpvContext = ShadercJni.NewShaderContext(ToShadercShaderStageValue(module.desc.type), remappedSpv.data);
        ShadercJni.DeleteShaderContext(module.spirvContext);

        String baseName = this.pipelineName + "." + ShaderTypeToSpirvStage(module.desc.type);
        File remappedSpvFile = createTempFile(baseName, ".remapped.spv");
        FileUtils.writeByteArrayToFile(remappedSpvFile, remappedSpv.data);

        module.spirvContext = remappedSpvContext;
        module.spirvReflector = new SPIRVReflector(remappedSpvContext, module.desc.type);
        module.spirvFile = remappedSpvFile;
    }

    private long mergeResources(ShaderModule vertexModule, ShaderModule fragmentModule, long compiler, HashMap<Long, Integer> mergedResources) throws CompileExceptionError {
        // Check the resources to see if we can merge resources from one stage to another
        int mergedStageFlags = Shaderc.ShaderStage.SHADER_STAGE_VERTEX.getValue() | Shaderc.ShaderStage.SHADER_STAGE_FRAGMENT.getValue();

        for (Shaderc.ShaderResource vsUbo : vertexModule.spirvReflector.getUBOs()) {
            for (Shaderc.ShaderResource fsUbo : fragmentModule.spirvReflector.getUBOs()) {

                if (SPIRVReflector.CanMergeResources(vertexModule.spirvReflector, fragmentModule.spirvReflector, vsUbo, fsUbo)) {
                    if (compiler == 0) {
                        compiler = ShadercJni.NewShaderCompiler(fragmentModule.spirvContext, Shaderc.ShaderLanguage.SHADER_LANGUAGE_SPIRV.getValue());
                    }
                    ShadercJni.SetResourceBinding(fragmentModule.spirvContext, compiler, vsUbo.nameHash, vsUbo.binding);
                    ShadercJni.SetResourceSet(fragmentModule.spirvContext, compiler, vsUbo.nameHash, vsUbo.set);
                    ShadercJni.SetResourceStageFlags(vertexModule.spirvContext, vsUbo.nameHash, mergedStageFlags);

                    mergedResources.put(vsUbo.nameHash, Byte.toUnsignedInt(vsUbo.accessFlags) | Byte.toUnsignedInt(fsUbo.accessFlags));
                }
            }
        }

        for (Shaderc.ShaderResource vsTexture : vertexModule.spirvReflector.getTextures()) {
            for (Shaderc.ShaderResource fsTexture : fragmentModule.spirvReflector.getTextures()) {

                if (SPIRVReflector.CanMergeResources(vertexModule.spirvReflector, fragmentModule.spirvReflector, vsTexture, fsTexture)) {
                    if (compiler == 0) {
                        compiler = ShadercJni.NewShaderCompiler(fragmentModule.spirvContext, Shaderc.ShaderLanguage.SHADER_LANGUAGE_SPIRV.getValue());
                    }
                    ShadercJni.SetResourceBinding(fragmentModule.spirvContext, compiler, vsTexture.nameHash, vsTexture.binding);
                    ShadercJni.SetResourceSet(fragmentModule.spirvContext, compiler, vsTexture.nameHash, vsTexture.set);
                    ShadercJni.SetResourceStageFlags(vertexModule.spirvContext, vsTexture.nameHash, mergedStageFlags);

                    mergedResources.put(vsTexture.nameHash, Byte.toUnsignedInt(vsTexture.accessFlags) | Byte.toUnsignedInt(fsTexture.accessFlags));
                }
            }
        }

        for (Shaderc.ShaderResource vsSsbo : vertexModule.spirvReflector.getSsbos()) {
            for (Shaderc.ShaderResource fsSsbo : fragmentModule.spirvReflector.getSsbos()) {

                if (SPIRVReflector.CanMergeResources(vertexModule.spirvReflector, fragmentModule.spirvReflector, vsSsbo, fsSsbo)) {
                    if (compiler == 0) {
                        compiler = ShadercJni.NewShaderCompiler(fragmentModule.spirvContext, Shaderc.ShaderLanguage.SHADER_LANGUAGE_SPIRV.getValue());
                    }
                    ShadercJni.SetResourceBinding(fragmentModule.spirvContext, compiler, vsSsbo.nameHash, vsSsbo.binding);
                    ShadercJni.SetResourceSet(fragmentModule.spirvContext, compiler, vsSsbo.nameHash, vsSsbo.set);
                    ShadercJni.SetResourceStageFlags(vertexModule.spirvContext, vsSsbo.nameHash, mergedStageFlags);

                    mergedResources.put(vsSsbo.nameHash, Byte.toUnsignedInt(vsSsbo.accessFlags) | Byte.toUnsignedInt(fsSsbo.accessFlags));
                }
            }
        }

        return compiler;
    }

    /**
     * Remap VS outputs and FS inputs to a deterministic, contiguous location space.
     *
     * This is used to keep stage linkage stable across backends that rely on explicit
     * location matching (for example DX12/HLSL semantics). Built-in stage IO is excluded.
     *
     * Mapping strategy:
     * 1. Match VS outputs to FS inputs by resource name and assign shared entries first
     *    in VS output order, starting at location 0.
     * 2. Assign any remaining VS-only outputs to the next free locations.
     * 3. Assign any remaining FS-only inputs to the next free locations.
     *
     * A remap compiler is only created for a stage if at least one location needs to
     * change for that stage.
     */
    private RemapCompilers remapOutputsAndInputsForHLSL(ShaderModule vertexModule, ShaderModule fragmentModule) {
        RemapCompilers compilers = new RemapCompilers();

        ArrayList<Shaderc.ShaderResource> outputs = vertexModule.spirvReflector.getOutputs();
        ArrayList<Shaderc.ShaderResource> inputs = fragmentModule.spirvReflector.getInputs();

        HashMap<String, Shaderc.ShaderResource> inputByName = new HashMap<>();
        for (Shaderc.ShaderResource input : inputs) {
            if (isBuiltInStageIO(input)) {
                continue;
            }
            inputByName.put(input.name, input);
        }

        HashSet<Long> matchedOutputHashes = new HashSet<>();
        HashSet<Long> matchedInputHashes = new HashSet<>();
        int nextLocation = 0;

        // First map shared VS outputs / FS inputs to contiguous locations in a stable order.
        for (Shaderc.ShaderResource output : outputs) {
            if (isBuiltInStageIO(output)) {
                continue;
            }
            Shaderc.ShaderResource input = inputByName.get(output.name);
            if (input == null) {
                continue;
            }

            if (output.location != nextLocation) {
                compilers.vertexCompiler = ensureSpirvCompiler(compilers.vertexCompiler, vertexModule.spirvContext);
                ShadercJni.SetResourceLocation(vertexModule.spirvContext, compilers.vertexCompiler, output.nameHash, nextLocation);
            }
            if (input.location != nextLocation) {
                compilers.fragmentCompiler = ensureSpirvCompiler(compilers.fragmentCompiler, fragmentModule.spirvContext);
                ShadercJni.SetResourceLocation(fragmentModule.spirvContext, compilers.fragmentCompiler, input.nameHash, nextLocation);
            }

            matchedOutputHashes.add(output.nameHash);
            matchedInputHashes.add(input.nameHash);
            nextLocation += Math.max(getStageIOLocationSpan(output), getStageIOLocationSpan(input));
        }

        // Keep unmatched outputs and inputs deterministic by assigning remaining contiguous slots.
        for (Shaderc.ShaderResource output : outputs) {
            if (isBuiltInStageIO(output) || matchedOutputHashes.contains(output.nameHash)) {
                continue;
            }
            if (output.location != nextLocation) {
                compilers.vertexCompiler = ensureSpirvCompiler(compilers.vertexCompiler, vertexModule.spirvContext);
                ShadercJni.SetResourceLocation(vertexModule.spirvContext, compilers.vertexCompiler, output.nameHash, nextLocation);
            }
            nextLocation += getStageIOLocationSpan(output);
        }

        for (Shaderc.ShaderResource input : inputs) {
            if (isBuiltInStageIO(input) || matchedInputHashes.contains(input.nameHash)) {
                continue;
            }
            if (input.location != nextLocation) {
                compilers.fragmentCompiler = ensureSpirvCompiler(compilers.fragmentCompiler, fragmentModule.spirvContext);
                ShadercJni.SetResourceLocation(fragmentModule.spirvContext, compilers.fragmentCompiler, input.nameHash, nextLocation);
            }
            nextLocation += getStageIOLocationSpan(input);
        }

        return compilers;
    }

    // This is only needed for compute shaders
    private static void injectHLSLNumWorkGroupsIdIntoReflection(ShaderModule module, int workGroupId) {
        Shaderc.ResourceType type = new Shaderc.ResourceType();
        type.useTypeIndex = true;

        // This is what the generated cbuffer looks like:
        // cbuffer SPIRV_Cross_NumWorkgroups : register(b3)
        // {
        //     uint3 SPIRV_Cross_NumWorkgroups_1_count : packoffset(c0);
        // };

        Shaderc.ShaderResource hLSLNumWorkGroupsId = new Shaderc.ShaderResource();
        hLSLNumWorkGroupsId.name             = "SPIRV_Cross_NumWorkgroups";
        hLSLNumWorkGroupsId.nameHash         = MurmurHash.hash64(hLSLNumWorkGroupsId.name);
        hLSLNumWorkGroupsId.instanceName     = null;
        hLSLNumWorkGroupsId.blockSize        = 12; // uint3 == 3 x uint32
        hLSLNumWorkGroupsId.binding          = (byte) workGroupId;
        hLSLNumWorkGroupsId.set              = 0;
        hLSLNumWorkGroupsId.stageFlags       = (byte) Shaderc.ShaderStage.SHADER_STAGE_COMPUTE.getValue();
        hLSLNumWorkGroupsId.type             = type;

        module.spirvReflector.addUBO(hLSLNumWorkGroupsId);
    }

    //////////////////////////
    // PUBLIC API
    //////////////////////////
    // Private shader compiler plugins are built outside this repository and still
    // use this API. Preserve its signature and defaults when adding DX12 options.
    public Shaderc.ShaderCompileResult crossCompile(ShaderDesc.ShaderType shaderType, ShaderDesc.Language shaderLanguage) throws IOException, CompileExceptionError {
        return crossCompile(shaderType, shaderLanguage, null, false);
    }

    public Shaderc.ShaderCompileResult crossCompile(ShaderDesc.ShaderType shaderType, ShaderDesc.Language shaderLanguage, String rootSignatureOverride, boolean hLSLMoveSVPositionToFront) throws IOException, CompileExceptionError {
        assert(rootSignatureOverride == null || shaderLanguage == ShaderDesc.Language.LANGUAGE_HLSL_60);
        assert(!hLSLMoveSVPositionToFront || shaderLanguage == ShaderDesc.Language.LANGUAGE_HLSL_60);
        if (shaderLanguage == ShaderDesc.Language.LANGUAGE_GLES_SM100) {
            if (gles100Sources == null) {
                gles100Sources = compileGles100Loops();
            }
            byte[] source = gles100Sources.get(shaderType);
            if (source != null) {
                // Callers can replace the source when converting texture arrays.
                Shaderc.ShaderCompileResult result = new Shaderc.ShaderCompileResult();
                result.data = source.clone();
                result.lastError = "";
                return result;
            }
        }
        return crossCompileStage(shaderType, shaderLanguage, rootSignatureOverride, hLSLMoveSVPositionToFront);
    }

    private Shaderc.ShaderCompileResult crossCompileStage(ShaderDesc.ShaderType shaderType, ShaderDesc.Language shaderLanguage, String rootSignatureOverride, boolean hLSLMoveSVPositionToFront) throws IOException, CompileExceptionError {
        int version = ShaderLanguageToVersion(shaderLanguage);
        ShaderModule module = getShaderModule(shaderType);
        assert module != null;

        if (shaderLanguage == ShaderDesc.Language.LANGUAGE_SPIRV) {
            // We have already produced SPIR-v for the input module, no need to crosscompile

            Shaderc.ShaderCompileResult result = new Shaderc.ShaderCompileResult();
            result.data = FileUtils.readFileToByteArray(module.spirvFile);
            return result;
        } else if (shaderLanguage == ShaderDesc.Language.LANGUAGE_WGSL) {
            // TODO: Move this into the crosscompile function, since we are actually crosscompiling.
            String shaderTypeStr = ShaderTypeToSpirvStage(shaderType);
            String versionStr    = "v" + version;

            File fileCrossCompiled = createTempFile(this.pipelineName, "." + versionStr + "." + shaderTypeStr);

            generateWGSL(module.desc.resourcePath, shaderType, module.spirvFile.getAbsolutePath(), fileCrossCompiled.getAbsolutePath());

            Shaderc.ShaderCompileResult result = new Shaderc.ShaderCompileResult();
            result.data = FileUtils.readFileToByteArray(fileCrossCompiled);
            return result;
        } else if (CanBeCrossCompiled(shaderLanguage)) {
            CrossCompileOptions compileOptions = new CrossCompileOptions(shaderType, shaderLanguage, version);
            compileOptions.rootSignatureOverride = rootSignatureOverride;
            compileOptions.hLSLMoveSVPositionToFront = hLSLMoveSVPositionToFront;
            Shaderc.ShaderCompileResult result = generateCrossCompiledShader(compileOptions);
            if (result == null) {
                throw new CompileExceptionError("Cross-compilation of shader type: " + shaderType + ", to language: " + shaderLanguage + " failed, reason: shader compiler returned null result");
            }

            if (!result.lastError.isEmpty()) {
                String excludeKey = shaderLanguage == ShaderDesc.Language.LANGUAGE_GLES_SM100 ? "exclude_gles_sm100" : null;
                String exclusionMessage = excludeKey != null ? "\nThis shader requires features unavailable in OpenGL ES 2.0 / WebGL 1.0. To disable support for these graphics APIs, enable 'shader." + excludeKey + "' in game.project (Shader > Exclude GLES 2.0)." : "";
                throw new CompileExceptionError("Cross-compilation of shader type: " + shaderType + ", to language: " + shaderLanguage + " failed, reason: " + result.lastError + exclusionMessage);
            }

            // JG: spirv-cross renames samplers for GLSL based shaders, so we have to run a second pass to force renaming them back.
            //     There doesn't seem to be a simpler way to do this in spirv-cross from what I can understand.
            if (ShaderLanguageIsGLSL(shaderLanguage)) {
                ArrayList<Shaderc.ShaderResource> textures = shaderLanguage == ShaderDesc.Language.LANGUAGE_GLES_SM100 && options.splitTextureSamplers
                        ? getStageTextures(module) : module.spirvReflector.getTextures();
                result.data = RemapTextureSamplers(textures, new String(result.data));
            }

            // If we are cross-compiling a compute shader to HLSL, we need to inject an extra resource into the reflection,
            // because there is no gl_NumWorkGroups equivalent in HLSL
            if (shaderType == ShaderDesc.ShaderType.SHADER_TYPE_COMPUTE && result.hLSLNumWorkGroupsId >= 0) {
                injectHLSLNumWorkGroupsIdIntoReflection(module, result.hLSLNumWorkGroupsId);
            }

            return result;
        }

        throw new CompileExceptionError("Cannot crosscompile to shader language: " + shaderLanguage);
    }

    public Shaderc.HLSLRootSignature createRootSignature(ShaderDesc.Language shaderLanguage, List<Shaderc.ShaderCompileResult> shaders) {
        assert(shaderLanguage == ShaderDesc.Language.LANGUAGE_HLSL_60);
        Shaderc.ShaderCompileResult[] shaders_array = shaders.toArray(new Shaderc.ShaderCompileResult[0]);
        Shaderc.HLSLRootSignature result = ShadercJni.HLSLMergeRootSignatures(shaders_array);
        return result;
    }

    public SPIRVReflector getReflectionData(ShaderDesc.ShaderType shaderStage) {
        ShaderModule module = getShaderModule(shaderStage);
        assert module != null;
        return module.spirvReflector;
    }

    public static ShaderCompilePipeline createShaderPipeline(ShaderCompilePipeline pipeline, ShaderModuleDesc desc, Options options) throws IOException, CompileExceptionError {
        ArrayList<ShaderModuleDesc> descs = new ArrayList<>();
        descs.add(desc);
        return createShaderPipeline(pipeline, descs, options);
    }

    public static ShaderCompilePipeline createShaderPipeline(ShaderCompilePipeline pipeline, ArrayList<ShaderModuleDesc> descs, Options options) throws IOException, CompileExceptionError {
        pipeline.options = options;
        pipeline.reset();
        for (ShaderModuleDesc desc : descs) {
            pipeline.addShaderModule(desc);
        }
        pipeline.prepare();
        return pipeline;
    }

    public static void destroyShaderPipeline(ShaderCompilePipeline pipeline) {
        for (ShaderModule module : pipeline.shaderModules) {
            if (module.spirvContext != 0) {
                ShadercJni.DeleteShaderContext(module.spirvContext);
                module.spirvContext = 0;
            }
        }
        pipeline.reset();
    }
}
