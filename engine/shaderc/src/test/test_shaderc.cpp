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

#include "shaderc.h"
#include "shaderc_dxc.h"

#include "shaderc_private.h"

#include <dlib/dstrings.h>
#include <dlib/log.h>
#include <dlib/time.h>
#include <string.h>

#define JC_TEST_IMPLEMENTATION
#include <jc_test/jc_test.h>
#if defined(_WIN32)
#include <d3d12.h>
#include <d3d12shader.h>
#include <d3dcompiler.h>
#include <io.h>
#endif

#ifndef DM_SHADERC_TEST_DATA_DIR
#define DM_SHADERC_TEST_DATA_DIR "./build/src/test/data"
#endif

// DXC is not MSAN-instrumented, so its heap writes remain poisoned to MSAN.
#if defined(DM_SHADERC_SKIP_DXC_TESTS)
#define SKIP_DXC_TEST_IF_MSAN() SKIP()
#else
#define SKIP_DXC_TEST_IF_MSAN() do {} while (0)
#endif

static void* ReadFile(const char* path, uint32_t* file_size)
{
    FILE* file = fopen(path, "rb");
    char resolved_path[512];
    resolved_path[0] = 0;
    if (!file)
    {
        const char* filename = strrchr(path, '/');
        if (filename)
        {
            dmSnPrintf(resolved_path, sizeof(resolved_path), "%s/%s", DM_SHADERC_TEST_DATA_DIR, filename + 1);
            file = fopen(resolved_path, "rb");
        }
    }
    if (!file)
    {
        printf("Failed to load %s\n", path);
        return 0;
    }

    fseek(file, 0, SEEK_END);
    size_t size = (size_t)ftell(file);
    fseek(file, 0, SEEK_SET);

    void* mem = malloc(size);

    size_t nread = fread(mem, 1, size, file);
    fclose(file);

    if (nread != size)
    {
        printf("Failed to read %u bytes from %s\n", (uint32_t)size, path);
        free(mem);
        return 0;
    }

    if (file_size)
    {
        *file_size = size;
    }

    return mem;
}

#if defined(_WIN32)
// Parallel compiler launches must not inherit handles to another shader's temporary files.
TEST(Shaderc, HLSLTempFilesAreNotInheritable)
{
    const bool write_modes[] = { true, false };
    for (uint32_t i = 0; i < DM_ARRAY_SIZE(write_modes); ++i)
    {
        FILE* file = dmShaderc::OpenHLSLTempFile("NUL", write_modes[i]);
        ASSERT_NE((FILE*)0, file);
        DWORD flags = 0;
        BOOL ok = GetHandleInformation((HANDLE)_get_osfhandle(_fileno(file)), &flags);
        fclose(file);
        ASSERT_TRUE(ok);
        ASSERT_EQ(0u, flags & HANDLE_FLAG_INHERIT);
    }
}

// External compiler arguments must reach the executable literally, and its stderr must survive cleanup.
TEST(Shaderc, HLSLExternalCompilerDiagnostic)
{
    char executable[MAX_PATH];
    DWORD length = GetModuleFileNameA(0, executable, sizeof(executable));
    ASSERT_GT(length, 0u);
    ASSERT_LT(length, sizeof(executable));

    uint32_t data_size;
    void* data = ReadFile("./build/src/test/data/reflection.spv", &data_size);
    ASSERT_NE((void*) 0, data);
    dmShaderc::HShaderContext context = dmShaderc::NewShaderContext(dmShaderc::SHADER_STAGE_FRAGMENT, data, data_size);
    dmShaderc::HShaderCompiler compiler = dmShaderc::NewShaderCompiler(context, dmShaderc::SHADER_LANGUAGE_HLSL);
    dmShaderc::ShaderCompilerOptions options;
    options.m_Version = 60;
    options.m_ExternalCompilerPath = executable;
    options.m_ExternalCompilerArgs = "--test-external-compiler \"%CD%\" {profile}";

    dmShaderc::ShaderCompileResult* result = dmShaderc::Compile(context, compiler, options);
    dmShaderc::DeleteShaderCompiler(compiler);
    dmShaderc::DeleteShaderContext(context);
    free(data);
    ASSERT_NE((void*) 0, result);
    ASSERT_EQ(0u, result->m_Data.Size());
    ASSERT_STREQ("compiler error: %CD% ps_6_0", result->m_LastError);
    dmShaderc::FreeShaderCompileResult(result);
}

static ID3DBlob* CreateTestRootSignatureBlobWin32(UINT register_space)
{
    D3D12_DESCRIPTOR_RANGE1 range = {};
    range.RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_CBV;
    range.NumDescriptors = 1;
    range.BaseShaderRegister = 0;
    range.RegisterSpace = register_space;
    range.OffsetInDescriptorsFromTableStart = D3D12_DESCRIPTOR_RANGE_OFFSET_APPEND;
    range.Flags = D3D12_DESCRIPTOR_RANGE_FLAG_DATA_STATIC;

    D3D12_ROOT_PARAMETER1 parameter = {};
    parameter.ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
    parameter.ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
    parameter.DescriptorTable.NumDescriptorRanges = 1;
    parameter.DescriptorTable.pDescriptorRanges = &range;

    D3D12_VERSIONED_ROOT_SIGNATURE_DESC rs_desc = {};
    rs_desc.Version = D3D_ROOT_SIGNATURE_VERSION_1_1;
    rs_desc.Desc_1_1.NumParameters = 1;
    rs_desc.Desc_1_1.pParameters = &parameter;
    rs_desc.Desc_1_1.NumStaticSamplers = 0;
    rs_desc.Desc_1_1.pStaticSamplers = 0;
    rs_desc.Desc_1_1.Flags = D3D12_ROOT_SIGNATURE_FLAG_NONE;

    ID3DBlob* signature_blob = 0;
    ID3DBlob* error_blob = 0;
    HRESULT hr = D3D12SerializeVersionedRootSignature(&rs_desc, &signature_blob, &error_blob);
    if (FAILED(hr))
    {
        if (error_blob)
        {
            dmLogError("CreateTestRootSignatureBlobWin32 failed: %s", (const char*)error_blob->GetBufferPointer());
            error_blob->Release();
        }
        return 0;
    }

    if (error_blob)
    {
        error_blob->Release();
    }

    return signature_blob;
}
#endif

TEST(Shaderc, TestSimpleShader)
{
    uint32_t data_size;
    void* data = ReadFile("./build/src/test/data/simple.spv", &data_size);
    ASSERT_NE((void*) 0, data);

    dmShaderc::HShaderContext shader_ctx = dmShaderc::NewShaderContext(dmShaderc::SHADER_STAGE_VERTEX, data, data_size);
    dmShaderc::DeleteShaderContext(shader_ctx);
    free(data);
}

TEST(Shaderc, TestShaderReflection)
{
    uint32_t data_size;
    void* data = ReadFile("./build/src/test/data/reflection.spv", &data_size);
    ASSERT_NE((void*) 0, data);

    dmShaderc::HShaderContext shader_ctx = dmShaderc::NewShaderContext(dmShaderc::SHADER_STAGE_FRAGMENT, data, data_size);
    const dmShaderc::ShaderReflection* reflection = dmShaderc::GetReflection(shader_ctx);

    ASSERT_EQ(3, reflection->m_UniformBuffers.Size());

    ASSERT_EQ(dmHashString64("ubo_global_one"), reflection->m_UniformBuffers[0].m_NameHash);
    ASSERT_EQ(0,                                reflection->m_UniformBuffers[0].m_InstanceNameHash);

    ASSERT_EQ(dmHashString64("ubo_global_two"), reflection->m_UniformBuffers[1].m_NameHash);
    ASSERT_EQ(0,                                reflection->m_UniformBuffers[1].m_InstanceNameHash);

    ASSERT_EQ(dmHashString64("ubo_inst"),       reflection->m_UniformBuffers[2].m_NameHash);
    ASSERT_EQ(dmHashString64("inst_variable"),  reflection->m_UniformBuffers[2].m_InstanceNameHash);

    dmShaderc::DeleteShaderContext(shader_ctx);
    free(data);
}

static const dmShaderc::ShaderResource* GetShaderResourceByNameHash(const dmArray<dmShaderc::ShaderResource>& resource_list, dmhash_t name_hash)
{
    for (uint32_t i = 0; i < resource_list.Size(); ++i)
    {
        if (resource_list[i].m_NameHash == name_hash)
        {
            return &resource_list[i];
        }
    }
    return 0;
}

static inline const char* FindFirstOccurrence(const dmArray<uint8_t>& data, const char* text)
{
    uint32_t text_size = (uint32_t) strlen(text);
    if (text_size > data.Size())
    {
        return 0;
    }

    for (uint32_t i = 0; i <= data.Size() - text_size; ++i)
    {
        if (memcmp(data.Begin() + i, text, text_size) == 0)
        {
            return (const char*) data.Begin() + i;
        }
    }
    return 0;
}

// Verifies opting into HLSL source bypasses binary compilation and root-signature generation.
TEST(Shaderc, HLSLSourceOutput)
{
    uint32_t data_size;
    void* data = ReadFile("./build/src/test/data/simple.spv", &data_size);
    ASSERT_NE((void*) 0, data);
    dmShaderc::HShaderContext context = dmShaderc::NewShaderContext(dmShaderc::SHADER_STAGE_FRAGMENT, data, data_size);
    dmShaderc::HShaderCompiler compiler = dmShaderc::NewShaderCompiler(context, dmShaderc::SHADER_LANGUAGE_HLSL);
    dmShaderc::ShaderCompilerOptions options;
    options.m_HLSLOutputMode = dmShaderc::HLSL_OUTPUT_MODE_SOURCE;
    options.m_Version = 60;
    dmShaderc::ShaderCompileResult* result = dmShaderc::Compile(context, compiler, options);
    ASSERT_STREQ("", result->m_LastError);
    ASSERT_NE((const char*) 0, FindFirstOccurrence(result->m_Data, "SV_Target"));
    ASSERT_FALSE(dmShaderc::HasDXBCHeader(result->m_Data.Begin(), result->m_Data.Size()));
    ASSERT_EQ(0u, result->m_HLSLRootSignature.Size());

    dmShaderc::FreeShaderCompileResult(result);
    dmShaderc::DeleteShaderCompiler(compiler);
    dmShaderc::DeleteShaderContext(context);
    free(data);
}

TEST(Shaderc, ModifyBindings)
{
    uint32_t data_size;
    void* data = ReadFile("./build/src/test/data/bindings.spv", &data_size);
    ASSERT_NE((void*) 0, data);

    dmShaderc::HShaderContext shader_ctx = dmShaderc::NewShaderContext(dmShaderc::SHADER_STAGE_VERTEX, data, data_size);
    const dmShaderc::ShaderReflection* reflection = dmShaderc::GetReflection(shader_ctx);

    const dmShaderc::ShaderResource* position  = GetShaderResourceByNameHash(reflection->m_Inputs, dmHashString64("position"));
    const dmShaderc::ShaderResource* normal    = GetShaderResourceByNameHash(reflection->m_Inputs, dmHashString64("normal"));
    const dmShaderc::ShaderResource* tex_coord = GetShaderResourceByNameHash(reflection->m_Inputs, dmHashString64("tex_coord"));

    dmShaderc::HShaderCompiler compiler = dmShaderc::NewShaderCompiler(shader_ctx, dmShaderc::SHADER_LANGUAGE_GLSL);

#if 0
    dmShaderc::DebugPrintReflection(reflection);
#endif

    ASSERT_NE((void*) 0, position);
    ASSERT_EQ(0, position->m_Location);

    ASSERT_NE((void*) 0, normal);
    ASSERT_EQ(1, normal->m_Location);

    ASSERT_NE((void*) 0, tex_coord);
    ASSERT_EQ(2, tex_coord->m_Location);

    dmShaderc::SetResourceLocation(shader_ctx, compiler, dmHashString64("position"), 3);
    dmShaderc::SetResourceLocation(shader_ctx, compiler, dmHashString64("normal"), 4);
    dmShaderc::SetResourceLocation(shader_ctx, compiler, dmHashString64("tex_coord"), 5);

    dmShaderc::SetResourceBinding(shader_ctx, compiler, dmHashString64("matrices"), 3);
    dmShaderc::SetResourceBinding(shader_ctx, compiler, dmHashString64("extra"), 4);

    dmShaderc::ShaderCompilerOptions options;
    options.m_Version = 460;

    dmShaderc::ShaderCompileResult* dst = dmShaderc::Compile(shader_ctx, compiler, options);
    ASSERT_NE((void*) 0, dst->m_Data.Begin());

    ASSERT_NE((const char*) 0, FindFirstOccurrence(dst->m_Data, "layout(location = 3) in vec4 position;"));
    ASSERT_NE((const char*) 0, FindFirstOccurrence(dst->m_Data, "layout(location = 4) in vec3 normal;"));
    ASSERT_NE((const char*) 0, FindFirstOccurrence(dst->m_Data, "layout(location = 5) in vec2 tex_coord;"));

    ASSERT_NE((const char*) 0, FindFirstOccurrence(dst->m_Data, "layout(binding = 3, std140) uniform matrices"));
    ASSERT_NE((const char*) 0, FindFirstOccurrence(dst->m_Data, "layout(binding = 4, std140) uniform extra"));

    dmShaderc::FreeShaderCompileResult(dst);
    dmShaderc::DeleteShaderCompiler(compiler);
    dmShaderc::DeleteShaderContext(shader_ctx);
    free(data);
}

// GLSL cross-compilation preserves the material sampler name for samplerless integer textures.
TEST(Shaderc, SamplerlessIntegerTextureRetainsMaterialNameInGLSL)
{
    uint32_t data_size;
    void* data = ReadFile("./build/src/test/data/samplerless_uint.spv", &data_size);
    ASSERT_NE((void*)0, data);
    dmShaderc::HShaderContext shader_ctx = dmShaderc::NewShaderContext(dmShaderc::SHADER_STAGE_FRAGMENT, data, data_size);
    dmShaderc::HShaderCompiler compiler = dmShaderc::NewShaderCompiler(shader_ctx, dmShaderc::SHADER_LANGUAGE_GLSL);
    dmShaderc::ShaderCompilerOptions options;
    options.m_Version = 330;
    dmShaderc::ShaderCompileResult* dst = dmShaderc::Compile(shader_ctx, compiler, options);
    ASSERT_NE((void*)0, dst->m_Data.Begin());
    ASSERT_NE((const char*)0, FindFirstOccurrence(dst->m_Data, "usampler2D band_texture"));
    ASSERT_EQ((const char*)0, FindFirstOccurrence(dst->m_Data, "SPIRV_Cross_DummySampler"));
    dmShaderc::FreeShaderCompileResult(dst);
    dmShaderc::DeleteShaderCompiler(compiler);
    dmShaderc::DeleteShaderContext(shader_ctx);
    free(data);
}

// Samplerless textures must keep native declarations when compiling HLSL and MSL.
TEST(Shaderc, SamplerlessIntegerTextureRetainsNativeResources)
{
    uint32_t data_size;
    void* data = ReadFile("./build/src/test/data/samplerless_uint.spv", &data_size);
    ASSERT_NE((void*)0, data);
    dmShaderc::HShaderContext shader_ctx = dmShaderc::NewShaderContext(dmShaderc::SHADER_STAGE_FRAGMENT, data, data_size);
    const dmShaderc::ShaderLanguage languages[] = { dmShaderc::SHADER_LANGUAGE_HLSL, dmShaderc::SHADER_LANGUAGE_MSL };
    const char* declarations[] = { "Texture2D<uint4> band_texture", "texture2d<uint> band_texture" };

    for (uint32_t i = 0; i < 2; ++i)
    {
        dmShaderc::ShaderCompilerSPVC* compiler = dmShaderc::NewShaderCompilerSPVC(shader_ctx, languages[i]);
        dmShaderc::ShaderCompilerOptions options;
        options.m_Version = languages[i] == dmShaderc::SHADER_LANGUAGE_HLSL ? 60 : 22;
        dmShaderc::ShaderCompileResult* dst = dmShaderc::CompileSPVC(shader_ctx, compiler, options);
        ASSERT_STREQ("", dst->m_LastError);
        ASSERT_NE((const char*)0, FindFirstOccurrence(dst->m_Data, declarations[i]));
        ASSERT_EQ((const char*)0, FindFirstOccurrence(dst->m_Data, "SPIRV_Cross_DummySampler"));
        dmShaderc::FreeShaderCompileResult(dst);
        dmShaderc::DeleteShaderCompilerSPVC(compiler);
    }

    dmShaderc::DeleteShaderContext(shader_ctx);
    free(data);
}

// Pixel output metadata preserves sparse target slots and numeric types, excluding depth.
TEST(Shaderc, HLSLPixelOutputMetadata)
{
    SKIP_DXC_TEST_IF_MSAN();
    const char* source =
        "struct Out { float4 color:SV_Target0; int2 signedValue:SV_Target2; uint3 unsignedValue:SV_Target5; float depth:SV_Depth; };"
        "Out main() { Out o; o.color=1; o.signedValue=int2(-1,2); o.unsignedValue=uint3(3,4,5); o.depth=0.5; return o; }";
    IDxcBlob* code = 0;
    IDxcBlobUtf8* errors = 0;
    ID3D12ShaderReflection* reflection = 0;
    ASSERT_EQ(S_OK, dmShaderc::CompileDXC(source, strlen(source), "main", "ps_6_0", &code, &errors, &reflection));
    dmArray<dmShaderc::HLSLShaderOutput> outputs;
    ASSERT_EQ(S_OK, dmShaderc::GetHLSLShaderOutputs(reflection, outputs));
    ASSERT_EQ(3u, outputs.Size());
    const uint32_t locations[] = {0, 2, 5};
    const uint32_t components[] = {4, 2, 3};
    const dmShaderc::BaseType types[] = {dmShaderc::BASE_TYPE_FP32, dmShaderc::BASE_TYPE_INT32, dmShaderc::BASE_TYPE_UINT32};
    for (uint32_t i = 0; i < outputs.Size(); ++i)
    {
        ASSERT_EQ(locations[i], outputs[i].m_Location);
        ASSERT_EQ(components[i], outputs[i].m_ComponentCount);
        ASSERT_EQ(types[i], outputs[i].m_Type);
    }
    reflection->Release();
    code->Release();
    if (errors)
    {
        errors->Release();
    }
}

// HLSL binary compilation must succeed and preserve the samplerless texture binding.
TEST(Shaderc, SamplerlessIntegerTextureCompilesToHLSLBinary)
{
    SKIP_DXC_TEST_IF_MSAN();
    uint32_t data_size;
    void* data = ReadFile("./build/src/test/data/samplerless_uint.spv", &data_size);
    ASSERT_NE((void*)0, data);
    dmShaderc::HShaderContext shader_ctx = dmShaderc::NewShaderContext(dmShaderc::SHADER_STAGE_FRAGMENT, data, data_size);
    dmShaderc::HShaderCompiler compiler = dmShaderc::NewShaderCompiler(shader_ctx, dmShaderc::SHADER_LANGUAGE_HLSL);
    dmShaderc::ShaderCompilerOptions options;
    options.m_Version = 60;
    dmShaderc::ShaderCompileResult* dst = dmShaderc::Compile(shader_ctx, compiler, options);
    ASSERT_NE((void*)0, dst);
    ASSERT_STREQ("", dst->m_LastError);
    ASSERT_GT(dst->m_Data.Size(), 0u);
    ASSERT_EQ(1u, dst->m_HLSLResourceMappings.Size());
    ASSERT_EQ(dmHashString64("band_texture"), dst->m_HLSLResourceMappings[0].m_NameHash);
    ASSERT_EQ(D3D_SRV_DIMENSION_TEXTURE2D, dst->m_HLSLResourceMappings[0].m_SrvDimension);
    ASSERT_EQ(D3D_RETURN_TYPE_UINT, dst->m_HLSLResourceMappings[0].m_SrvReturnType);
    ASSERT_EQ(0u, dst->m_HLSLResourceMappings[0].m_ShaderResourceSet);
    ASSERT_EQ(0u, dst->m_HLSLResourceMappings[0].m_ShaderResourceBinding);
    ASSERT_EQ(1u, dst->m_HLSLShaderOutputs.Size());
    ASSERT_EQ(0u, dst->m_HLSLShaderOutputs[0].m_Location);
    ASSERT_EQ(dmShaderc::BASE_TYPE_FP32, dst->m_HLSLShaderOutputs[0].m_Type);
    ASSERT_EQ(4u, dst->m_HLSLShaderOutputs[0].m_ComponentCount);
    ASSERT_GT(dst->m_HLSLRootSignature.Size(), 0u);
    dmShaderc::FreeShaderCompileResult(dst);
    dmShaderc::DeleteShaderCompiler(compiler);
    dmShaderc::DeleteShaderContext(shader_ctx);
    free(data);
}

TEST(Shaderc, UniformBlocksAreDefault)
{
    uint32_t data_size;
    void* data = ReadFile("./build/src/test/data/bindings.spv", &data_size);
    ASSERT_NE((void*) 0, data);

    dmShaderc::HShaderContext shader_ctx = dmShaderc::NewShaderContext(dmShaderc::SHADER_STAGE_VERTEX, data, data_size);
    dmShaderc::ShaderCompilerOptions options;
    ASSERT_FALSE(options.m_GlslEmitUboAsPlainUniforms);

    dmShaderc::HShaderCompiler compiler = dmShaderc::NewShaderCompiler(shader_ctx, dmShaderc::SHADER_LANGUAGE_GLSL);
    dmShaderc::ShaderCompileResult* dst = dmShaderc::Compile(shader_ctx, compiler, options);
    ASSERT_NE((void*) 0, dst->m_Data.Begin());
    ASSERT_NE((const char*) 0, FindFirstOccurrence(dst->m_Data, "layout(std140) uniform matrices"));
    ASSERT_NE((const char*) 0, FindFirstOccurrence(dst->m_Data, "layout(std140) uniform extra"));

    dmShaderc::FreeShaderCompileResult(dst);
    dmShaderc::DeleteShaderCompiler(compiler);
    dmShaderc::DeleteShaderContext(shader_ctx);
    free(data);
}

TEST(Shaderc, PlainUniformsAreOptIn)
{
    uint32_t data_size;
    void* data = ReadFile("./build/src/test/data/bindings.spv", &data_size);
    ASSERT_NE((void*) 0, data);

    dmShaderc::HShaderContext shader_ctx = dmShaderc::NewShaderContext(dmShaderc::SHADER_STAGE_VERTEX, data, data_size);
    dmShaderc::ShaderCompilerOptions options;
    options.m_GlslEmitUboAsPlainUniforms = true;
    dmShaderc::HShaderCompiler compiler = dmShaderc::NewShaderCompiler(shader_ctx, dmShaderc::SHADER_LANGUAGE_GLSL);
    dmShaderc::ShaderCompileResult* dst = dmShaderc::Compile(shader_ctx, compiler, options);
    ASSERT_NE((void*) 0, dst->m_Data.Begin());
    ASSERT_EQ((const char*) 0, FindFirstOccurrence(dst->m_Data, "layout(std140) uniform"));
    ASSERT_NE((const char*) 0, FindFirstOccurrence(dst->m_Data, "struct matrices"));
    ASSERT_NE((const char*) 0, FindFirstOccurrence(dst->m_Data, "uniform matrices"));

    dmShaderc::FreeShaderCompileResult(dst);
    dmShaderc::DeleteShaderCompiler(compiler);
    dmShaderc::DeleteShaderContext(shader_ctx);
    free(data);
}

TEST(Shaderc, TestCompilerSPIRV)
{
    uint32_t data_size;
    void* data = ReadFile("./build/src/test/data/simple.spv", &data_size);
    ASSERT_NE((void*) 0, data);

    dmShaderc::HShaderContext shader_ctx = dmShaderc::NewShaderContext(dmShaderc::SHADER_STAGE_FRAGMENT, data, data_size);
    dmShaderc::HShaderCompiler compiler = dmShaderc::NewShaderCompiler(shader_ctx, dmShaderc::SHADER_LANGUAGE_SPIRV);

    dmShaderc::ShaderCompilerOptions options;
    dmShaderc::ShaderCompileResult* dst = dmShaderc::Compile(shader_ctx, compiler, options);
    ASSERT_NE((void*) 0, dst->m_Data.Begin());

    ASSERT_EQ(data_size, dst->m_Data.Size());
    ASSERT_EQ(0, memcmp(data, dst->m_Data.Begin(), data_size));

    dmShaderc::FreeShaderCompileResult(dst);
    dmShaderc::DeleteShaderCompiler(compiler);
    dmShaderc::DeleteShaderContext(shader_ctx);
    free(data);
}

TEST(Shaderc, ModifyBindingsSPIRV)
{
    uint32_t data_size;
    void* data = ReadFile("./build/src/test/data/bindings.spv", &data_size);
    ASSERT_NE((void*) 0, data);

    dmShaderc::HShaderContext shader_ctx = dmShaderc::NewShaderContext(dmShaderc::SHADER_STAGE_VERTEX, data, data_size);
    const dmShaderc::ShaderReflection* reflection = dmShaderc::GetReflection(shader_ctx);

    dmShaderc::HShaderCompiler compiler = dmShaderc::NewShaderCompiler(shader_ctx, dmShaderc::SHADER_LANGUAGE_SPIRV);

    dmShaderc::SetResourceLocation(shader_ctx, compiler, dmHashString64("position"),  3);
    dmShaderc::SetResourceLocation(shader_ctx, compiler, dmHashString64("normal"),    4);
    dmShaderc::SetResourceLocation(shader_ctx, compiler, dmHashString64("tex_coord"), 5);

    dmShaderc::ShaderCompilerOptions options = {};

    dmShaderc::ShaderCompileResult* dst = dmShaderc::Compile(shader_ctx, compiler, options);
    ASSERT_NE((void*) 0, dst->m_Data.Begin());

    {
        dmShaderc::HShaderContext spirv_shader_ctx = dmShaderc::NewShaderContext(dmShaderc::SHADER_STAGE_VERTEX, dst->m_Data.Begin(), dst->m_Data.Size());
        const dmShaderc::ShaderReflection* spirv_reflection = dmShaderc::GetReflection(spirv_shader_ctx);
        ASSERT_NE((void*) 0, reflection);

        const dmShaderc::ShaderResource* position  = GetShaderResourceByNameHash(spirv_reflection->m_Inputs, dmHashString64("position"));
        const dmShaderc::ShaderResource* normal    = GetShaderResourceByNameHash(spirv_reflection->m_Inputs, dmHashString64("normal"));
        const dmShaderc::ShaderResource* tex_coord = GetShaderResourceByNameHash(spirv_reflection->m_Inputs, dmHashString64("tex_coord"));

        ASSERT_EQ(3, position->m_Location);
        ASSERT_EQ(4, normal->m_Location);
        ASSERT_EQ(5, tex_coord->m_Location);

        dmShaderc::DeleteShaderContext(spirv_shader_ctx);
    }

    dmShaderc::FreeShaderCompileResult(dst);
    dmShaderc::DeleteShaderCompiler(compiler);
    dmShaderc::DeleteShaderContext(shader_ctx);
    free(data);
}

static const dmShaderc::ResourceTypeInfo* GetType(const dmShaderc::ShaderReflection* reflection, dmhash_t name_hash)
{
    for (uint32_t i = 0; i < reflection->m_Types.Size(); ++i)
    {
        if (reflection->m_Types[i].m_NameHash == name_hash)
        {
            return &reflection->m_Types[i];
        }
    }
    return 0;
}

static const dmShaderc::ShaderResource* GetShaderResource(const dmArray<dmShaderc::ShaderResource>& resources, dmhash_t name_hash)
{
    for (uint32_t i = 0; i < resources.Size(); ++i)
    {
        if (resources[i].m_NameHash == name_hash)
        {
            return &resources[i];
        }
    }
    return 0;
}

static void AssertResourceMember(const dmShaderc::ResourceMember* member, const char* name, uint32_t offset, dmShaderc::BaseType base_type, uint32_t vector_size)
{
    ASSERT_EQ(dmHashString64(name), member->m_NameHash);
    ASSERT_EQ(offset,               member->m_Offset);
    ASSERT_EQ(base_type,            member->m_Type.m_BaseType);
    ASSERT_EQ(vector_size,          member->m_Type.m_VectorSize);
}

static void AssertTexture(const dmShaderc::ShaderReflection* reflection, const char* name, dmShaderc::BaseType base_type, dmShaderc::DimensionType dimension, bool is_arrayed)
{
    const dmShaderc::ShaderResource* tex = GetShaderResource(reflection->m_Textures, dmHashString64(name));
    ASSERT_NE((void*) 0, tex);
    ASSERT_EQ(base_type, tex->m_Type.m_BaseType);
    ASSERT_EQ(dimension, tex->m_Type.m_DimensionType);
    ASSERT_EQ(is_arrayed, tex->m_Type.m_ImageIsArrayed);
}

TEST(Shaderc, Types)
{
    uint32_t data_size;
    void* data = ReadFile("./build/src/test/data/types.spv", &data_size);
    ASSERT_NE((void*) 0, data);

    dmShaderc::HShaderContext shader_ctx = dmShaderc::NewShaderContext(dmShaderc::SHADER_STAGE_FRAGMENT, data, data_size);
    const dmShaderc::ShaderReflection* reflection = dmShaderc::GetReflection(shader_ctx);

#if 0
    dmShaderc::DebugPrintReflection(reflection);
#endif

    const dmShaderc::ResourceTypeInfo* data_types = GetType(reflection, dmHashString64("data_types"));
    ASSERT_NE((void*) 0, data_types);
    ASSERT_EQ(dmHashString64("data_types"), data_types->m_NameHash);
    ASSERT_EQ(12, data_types->m_Members.Size());

    AssertResourceMember(&data_types->m_Members[0], "type_int", 0, dmShaderc::BASE_TYPE_INT32, 1);
    AssertResourceMember(&data_types->m_Members[1], "type_uint", 4, dmShaderc::BASE_TYPE_UINT32, 1);
    AssertResourceMember(&data_types->m_Members[2], "type_float", 8, dmShaderc::BASE_TYPE_FP32, 1);
    AssertResourceMember(&data_types->m_Members[3], "type_vec2", 16, dmShaderc::BASE_TYPE_FP32, 2);
    AssertResourceMember(&data_types->m_Members[4], "type_vec3", 32, dmShaderc::BASE_TYPE_FP32, 3);
    AssertResourceMember(&data_types->m_Members[5], "type_vec4", 48, dmShaderc::BASE_TYPE_FP32, 4);
    AssertResourceMember(&data_types->m_Members[6], "type_mat2", 64, dmShaderc::BASE_TYPE_FP32, 2);
    AssertResourceMember(&data_types->m_Members[7], "type_mat3", 96, dmShaderc::BASE_TYPE_FP32, 3);
    AssertResourceMember(&data_types->m_Members[8], "type_mat4", 144, dmShaderc::BASE_TYPE_FP32, 4);
    AssertResourceMember(&data_types->m_Members[9], "type_uvec2", 208, dmShaderc::BASE_TYPE_UINT32, 2);
    AssertResourceMember(&data_types->m_Members[10], "type_uvec3", 224, dmShaderc::BASE_TYPE_UINT32, 3);
    AssertResourceMember(&data_types->m_Members[11], "type_uvec4", 240, dmShaderc::BASE_TYPE_UINT32, 4);

    ASSERT_EQ(1, reflection->m_UniformBuffers.Size());
    ASSERT_EQ(dmShaderc::SHADER_RESOURCE_ACCESS_READ, reflection->m_UniformBuffers[0].m_AccessFlags);
    ASSERT_EQ(1, reflection->m_Outputs.Size());
    ASSERT_EQ(dmShaderc::SHADER_RESOURCE_ACCESS_WRITE, reflection->m_Outputs[0].m_AccessFlags);

    ASSERT_EQ(12, reflection->m_Textures.Size());
    AssertTexture(reflection, "type_sampler2D", dmShaderc::BASE_TYPE_SAMPLED_IMAGE, dmShaderc::DIMENSION_TYPE_2D, false);
    AssertTexture(reflection, "type_sampler3D", dmShaderc::BASE_TYPE_SAMPLED_IMAGE, dmShaderc::DIMENSION_TYPE_3D, false);
    AssertTexture(reflection, "type_samplerCube", dmShaderc::BASE_TYPE_SAMPLED_IMAGE, dmShaderc::DIMENSION_TYPE_CUBE, false);
    AssertTexture(reflection, "type_sampler2DArray", dmShaderc::BASE_TYPE_SAMPLED_IMAGE, dmShaderc::DIMENSION_TYPE_2D, true);
    AssertTexture(reflection, "type_texture2D", dmShaderc::BASE_TYPE_IMAGE, dmShaderc::DIMENSION_TYPE_2D, false);
    AssertTexture(reflection, "type_texture3D", dmShaderc::BASE_TYPE_IMAGE, dmShaderc::DIMENSION_TYPE_3D, false);
    AssertTexture(reflection, "type_textureCube", dmShaderc::BASE_TYPE_IMAGE, dmShaderc::DIMENSION_TYPE_CUBE, false);
    AssertTexture(reflection, "type_texture2DArray", dmShaderc::BASE_TYPE_IMAGE, dmShaderc::DIMENSION_TYPE_2D, true);
    AssertTexture(reflection, "type_utexture2D", dmShaderc::BASE_TYPE_IMAGE, dmShaderc::DIMENSION_TYPE_2D, false);
    AssertTexture(reflection, "type_uimage2D", dmShaderc::BASE_TYPE_IMAGE, dmShaderc::DIMENSION_TYPE_2D, false);
    AssertTexture(reflection, "type_image2D", dmShaderc::BASE_TYPE_IMAGE, dmShaderc::DIMENSION_TYPE_2D, false);
    AssertTexture(reflection, "type_sampler", dmShaderc::BASE_TYPE_SAMPLER, (dmShaderc::DimensionType) 0, false);

    ASSERT_EQ(dmShaderc::SHADER_RESOURCE_ACCESS_READ,
              GetShaderResource(reflection->m_Textures, dmHashString64("type_sampler2D"))->m_AccessFlags);
    ASSERT_EQ(dmShaderc::SHADER_RESOURCE_ACCESS_READ | dmShaderc::SHADER_RESOURCE_ACCESS_WRITE,
              GetShaderResource(reflection->m_Textures, dmHashString64("type_image2D"))->m_AccessFlags);

    dmShaderc::DeleteShaderContext(shader_ctx);
    free(data);
}

TEST(Shaderc, SSBO)
{
    uint32_t data_size;
    void* data = ReadFile("./build/src/test/data/ssbo.spv", &data_size);
    ASSERT_NE((void*) 0, data);

    dmShaderc::HShaderContext shader_ctx = dmShaderc::NewShaderContext(dmShaderc::SHADER_STAGE_FRAGMENT, data, data_size);
    const dmShaderc::ShaderReflection* reflection = dmShaderc::GetReflection(shader_ctx);

#if 0
    dmShaderc::DebugPrintReflection(reflection);
#endif

    ASSERT_EQ(1, reflection->m_StorageBuffers.Size());
    ASSERT_EQ(dmShaderc::SHADER_RESOURCE_ACCESS_READ | dmShaderc::SHADER_RESOURCE_ACCESS_WRITE,
              reflection->m_StorageBuffers[0].m_AccessFlags);

    const dmShaderc::ResourceTypeInfo* type_ssbo = GetType(reflection, dmHashString64("Test"));
    ASSERT_NE((void*) 0, type_ssbo);
    ASSERT_EQ(2, type_ssbo->m_Members.Size());

    const dmShaderc::ResourceMember* member = &type_ssbo->m_Members[0];
    ASSERT_EQ(dmHashString64("my_data_one"), member->m_NameHash);
    ASSERT_EQ(1, member->m_Type.m_TypeIndex);
    ASSERT_EQ(1, member->m_Type.m_UseTypeIndex);

    member = &type_ssbo->m_Members[1];
    ASSERT_EQ(dmHashString64("my_data_two"), member->m_NameHash);
    ASSERT_EQ(1, member->m_Type.m_TypeIndex);
    ASSERT_EQ(1, member->m_Type.m_UseTypeIndex);

    const dmShaderc::ResourceTypeInfo* type_data = GetType(reflection, dmHashString64("Data"));
    ASSERT_NE((void*) 0, type_data);

    member = &type_data->m_Members[0];
    ASSERT_EQ(dmHashString64("member1"), member->m_NameHash);
    ASSERT_EQ(0, member->m_Type.m_TypeIndex);
    ASSERT_EQ(0, member->m_Type.m_UseTypeIndex);
    ASSERT_EQ(4, member->m_Type.m_VectorSize);
    ASSERT_EQ(dmShaderc::BASE_TYPE_FP32, member->m_Type.m_BaseType);

    dmShaderc::DeleteShaderContext(shader_ctx);
    free(data);
}

TEST(Shaderc, SSBOReadOnlyReflection)
{
    uint32_t data_size;
    void* data = ReadFile("./build/src/test/data/ssbo_readonly.spv", &data_size);
    ASSERT_NE((void*) 0, data);

    dmShaderc::HShaderContext shader_ctx = dmShaderc::NewShaderContext(dmShaderc::SHADER_STAGE_FRAGMENT, data, data_size);
    const dmShaderc::ShaderReflection* reflection = dmShaderc::GetReflection(shader_ctx);

    ASSERT_EQ(1, reflection->m_StorageBuffers.Size());
    ASSERT_EQ(dmShaderc::SHADER_RESOURCE_ACCESS_READ, reflection->m_StorageBuffers[0].m_AccessFlags);

    dmShaderc::DeleteShaderContext(shader_ctx);
    free(data);
}

TEST(Shaderc, LegacyPipeline)
{
    uint32_t data_size;
    void* data = ReadFile("./build/src/test/data/legacy_pipeline.spv", &data_size);
    ASSERT_NE((void*) 0, data);

    dmShaderc::HShaderContext shader_ctx = dmShaderc::NewShaderContext(dmShaderc::SHADER_STAGE_FRAGMENT, data, data_size);
    const dmShaderc::ShaderReflection* reflection = dmShaderc::GetReflection(shader_ctx);

#if 0
    dmShaderc::DebugPrintReflection(reflection);
#endif

    ASSERT_EQ(1, reflection->m_UniformBuffers.Size());
    ASSERT_EQ(2, reflection->m_Types.Size());

    const dmShaderc::ResourceTypeInfo* type_uniforms = GetType(reflection, dmHashString64("uniforms"));
    ASSERT_NE((void*) 0, type_uniforms);
    ASSERT_EQ(3, type_uniforms->m_Members.Size());
    ASSERT_EQ(dmHashString64("u_test"), type_uniforms->m_Members[0].m_NameHash);
    ASSERT_EQ(1, type_uniforms->m_Members[0].m_Type.m_UseTypeIndex);
    ASSERT_EQ(1, type_uniforms->m_Members[0].m_Type.m_TypeIndex);

    ASSERT_EQ(dmHashString64("u_test2"), type_uniforms->m_Members[1].m_NameHash);
    ASSERT_EQ(1, type_uniforms->m_Members[1].m_Type.m_UseTypeIndex);
    ASSERT_EQ(1, type_uniforms->m_Members[1].m_Type.m_TypeIndex);

    ASSERT_EQ(dmHashString64("u_lights"), type_uniforms->m_Members[2].m_NameHash);
    ASSERT_EQ(1, type_uniforms->m_Members[2].m_Type.m_UseTypeIndex);
    ASSERT_EQ(1, type_uniforms->m_Members[2].m_Type.m_TypeIndex);

    const dmShaderc::ResourceTypeInfo* type_light = GetType(reflection, dmHashString64("Light"));
    ASSERT_NE((void*) 0, type_light);
    ASSERT_EQ(3, type_light->m_Members.Size());
    ASSERT_EQ(dmHashString64("type"), type_light->m_Members[0].m_NameHash);
    ASSERT_EQ(dmShaderc::BASE_TYPE_INT32, type_light->m_Members[0].m_Type.m_BaseType);
    ASSERT_EQ(0, type_light->m_Members[0].m_Type.m_UseTypeIndex);
    ASSERT_EQ(1, type_light->m_Members[0].m_Type.m_VectorSize);

    ASSERT_EQ(dmHashString64("position"), type_light->m_Members[1].m_NameHash);
    ASSERT_EQ(dmShaderc::BASE_TYPE_FP32, type_light->m_Members[1].m_Type.m_BaseType);
    ASSERT_EQ(0, type_light->m_Members[1].m_Type.m_UseTypeIndex);
    ASSERT_EQ(3, type_light->m_Members[1].m_Type.m_VectorSize);

    ASSERT_EQ(dmHashString64("color"), type_light->m_Members[2].m_NameHash);
    ASSERT_EQ(dmShaderc::BASE_TYPE_FP32, type_light->m_Members[2].m_Type.m_BaseType);
    ASSERT_EQ(0, type_light->m_Members[2].m_Type.m_UseTypeIndex);
    ASSERT_EQ(4, type_light->m_Members[2].m_Type.m_VectorSize);

    dmShaderc::DeleteShaderContext(shader_ctx);
    free(data);
}

TEST(Shaderc, Structs)
{
    uint32_t data_size;
    void* data = ReadFile("./build/src/test/data/structs.spv", &data_size);
    ASSERT_NE((void*) 0, data);

    dmShaderc::HShaderContext shader_ctx = dmShaderc::NewShaderContext(dmShaderc::SHADER_STAGE_FRAGMENT, data, data_size);
    const dmShaderc::ShaderReflection* reflection = dmShaderc::GetReflection(shader_ctx);

#if 0
    dmShaderc::DebugPrintReflection(reflection);
#endif

    ASSERT_EQ(1, reflection->m_UniformBuffers.Size());
    ASSERT_EQ(3, reflection->m_Types.Size());

    const dmShaderc::ResourceTypeInfo* fs_uniforms = GetType(reflection, dmHashString64("fs_uniforms"));
    ASSERT_NE((void*) 0, fs_uniforms);
    ASSERT_EQ(7, fs_uniforms->m_Members.Size());

    ASSERT_EQ(dmHashString64("base_type_vec4"), fs_uniforms->m_Members[0].m_NameHash);
    ASSERT_EQ(dmHashString64("base_type_vec3"), fs_uniforms->m_Members[1].m_NameHash);
    ASSERT_EQ(dmHashString64("base_type_vec2"), fs_uniforms->m_Members[2].m_NameHash);
    ASSERT_EQ(dmHashString64("base_type_float"), fs_uniforms->m_Members[3].m_NameHash);
    ASSERT_EQ(dmHashString64("base_type_int"), fs_uniforms->m_Members[4].m_NameHash);
    ASSERT_EQ(dmHashString64("base_type_bool"), fs_uniforms->m_Members[5].m_NameHash);
    ASSERT_EQ(dmHashString64("base"), fs_uniforms->m_Members[6].m_NameHash);
    ASSERT_EQ(4, fs_uniforms->m_Members[0].m_Type.m_VectorSize);
    ASSERT_EQ(1, fs_uniforms->m_Members[0].m_Type.m_ColumnCount);
    ASSERT_EQ(3, fs_uniforms->m_Members[1].m_Type.m_VectorSize);
    ASSERT_EQ(1, fs_uniforms->m_Members[1].m_Type.m_ColumnCount);
    ASSERT_EQ(2, fs_uniforms->m_Members[2].m_Type.m_VectorSize);
    ASSERT_EQ(1, fs_uniforms->m_Members[2].m_Type.m_ColumnCount);
    ASSERT_TRUE(fs_uniforms->m_Members[6].m_Type.m_UseTypeIndex);

    const dmShaderc::ResourceTypeInfo* base_struct = GetType(reflection, dmHashString64("base_struct"));
    ASSERT_NE((void*) 0, base_struct);
    ASSERT_EQ(2, base_struct->m_Members.Size());
    ASSERT_EQ(dmHashString64("member"), base_struct->m_Members[0].m_NameHash);
    ASSERT_EQ(dmHashString64("nested"), base_struct->m_Members[1].m_NameHash);
    ASSERT_TRUE(base_struct->m_Members[1].m_Type.m_UseTypeIndex);

    const dmShaderc::ResourceTypeInfo* nested_struct = GetType(reflection, dmHashString64("nested_struct"));
    ASSERT_NE((void*) 0, nested_struct);
    ASSERT_EQ(1, nested_struct->m_Members.Size());
    ASSERT_EQ(dmHashString64("nested_member"), nested_struct->m_Members[0].m_NameHash);

    dmShaderc::DeleteShaderContext(shader_ctx);
    free(data);
}

TEST(Shaderc, TestHLSLSimple)
{
    SKIP_DXC_TEST_IF_MSAN();
    uint32_t data_size;
    void* data = ReadFile("./build/src/test/data/reflection.spv", &data_size);
    ASSERT_NE((void*) 0, data);

    dmShaderc::HShaderContext shader_ctx = dmShaderc::NewShaderContext(dmShaderc::SHADER_STAGE_FRAGMENT, data, data_size);

    dmShaderc::HShaderCompiler compiler = dmShaderc::NewShaderCompiler(shader_ctx, dmShaderc::SHADER_LANGUAGE_HLSL);

    dmShaderc::ShaderCompilerOptions options;
    options.m_Version    = 60;
    options.m_EntryPoint = "main";

    dmShaderc::ShaderCompileResult* dst = dmShaderc::Compile(shader_ctx, compiler, options);
    ASSERT_NE((void*) 0, dst->m_Data.Begin());

    dmShaderc::FreeShaderCompileResult(dst);

    dmShaderc::DeleteShaderCompiler(compiler);
    dmShaderc::DeleteShaderContext(shader_ctx);
    free(data);
}

// Verifies SPIRV-Cross errors survive the HLSL path instead of being replaced by binary compiler errors.
TEST(Shaderc, HLSLPreservesCrossCompilationError)
{
    uint32_t data_size;
    void* data = ReadFile("./build/src/test/data/hlsl_unsupported_pack_double.spv", &data_size);
    ASSERT_NE((void*) 0, data);
    dmShaderc::HShaderContext context = dmShaderc::NewShaderContext(dmShaderc::SHADER_STAGE_FRAGMENT, data, data_size);
    dmShaderc::HShaderCompiler compiler = dmShaderc::NewShaderCompiler(context, dmShaderc::SHADER_LANGUAGE_HLSL);
    dmShaderc::ShaderCompilerOptions options;
    options.m_Version = 60;
    options.m_EntryPoint = "main";

    dmShaderc::ShaderCompileResult* result = dmShaderc::Compile(context, compiler, options);
    ASSERT_NE((void*) 0, result);
    ASSERT_NE((void*) 0, strstr(result->m_LastError, "packDouble2x32/unpackDouble2x32 not supported in HLSL"));
    ASSERT_EQ(0u, result->m_Data.Size());

    dmShaderc::FreeShaderCompileResult(result);
    dmShaderc::DeleteShaderCompiler(compiler);
    dmShaderc::DeleteShaderContext(context);
    free(data);
}

// Verifies DXC compiles dynamic texture-sampling loops without the FXC loop-unrolling workaround.
TEST(Shaderc, HLSLCompilesDynamicSampleLoops)
{
    SKIP_DXC_TEST_IF_MSAN();
    uint32_t data_size;
    void* data = ReadFile("./build/src/test/data/hlsl_dynamic_sample_loops.spv", &data_size);
    ASSERT_NE((void*) 0, data);
    dmShaderc::HShaderContext context = dmShaderc::NewShaderContext(dmShaderc::SHADER_STAGE_FRAGMENT, data, data_size);
    dmShaderc::HShaderCompiler compiler = dmShaderc::NewShaderCompiler(context, dmShaderc::SHADER_LANGUAGE_HLSL);
    dmShaderc::ShaderCompilerOptions options;
    options.m_Version = 60;

    dmShaderc::ShaderCompileResult* result = dmShaderc::Compile(context, compiler, options);
    ASSERT_NE((void*) 0, result);
    ASSERT_STREQ("", result->m_LastError);
    ASSERT_TRUE(dmShaderc::HasDXBCHeader(result->m_Data.Begin(), result->m_Data.Size()));
    ASSERT_GT(result->m_HLSLRootSignature.Size(), 0u);

    dmShaderc::FreeShaderCompileResult(result);
    dmShaderc::DeleteShaderCompiler(compiler);
    dmShaderc::DeleteShaderContext(context);
    free(data);
}

// Verifies binary compilation returns its diagnostic through the public API instead of null.
TEST(Shaderc, HLSLPreservesBinaryCompilationError)
{
    SKIP_DXC_TEST_IF_MSAN();
    uint32_t data_size;
    void* data = ReadFile("./build/src/test/data/reflection.spv", &data_size);
    ASSERT_NE((void*) 0, data);
    dmShaderc::HShaderContext context = dmShaderc::NewShaderContext(dmShaderc::SHADER_STAGE_FRAGMENT, data, data_size);
    dmShaderc::HShaderCompiler compiler = dmShaderc::NewShaderCompiler(context, dmShaderc::SHADER_LANGUAGE_HLSL);
    dmShaderc::ShaderCompilerOptions options;
    options.m_Version = 60;
    options.m_EntryPoint = "missing_shader_entry_point";

    dmShaderc::ShaderCompileResult* result = dmShaderc::Compile(context, compiler, options);
    ASSERT_NE((void*) 0, result);
    dmShaderc::DeleteShaderCompiler(compiler);
    dmShaderc::DeleteShaderContext(context);
    free(data);

    ASSERT_NE((void*) 0, strstr(result->m_LastError, "missing entry point definition"));
    ASSERT_EQ(0u, result->m_Data.Size());
    ASSERT_EQ(0u, result->m_HLSLRootSignature.Size());
    dmShaderc::FreeShaderCompileResult(result);
}

// Verifies full compiler diagnostics remain readable after blob cleanup, even beyond the log message limit.
TEST(Shaderc, HLSLPreservesLongCompilerDiagnostic)
{
    SKIP_DXC_TEST_IF_MSAN();
    char source[8192];
    uint32_t offset = dmSnPrintf(source, sizeof(source), "float4 main() : SV_Target {\n");
    for (uint32_t i = 0; i < 64; ++i)
    {
        offset += dmSnPrintf(source + offset, sizeof(source) - offset, "float value_%u = float4(1, 2, 3, 4);\n", i);
    }
    offset += dmSnPrintf(source + offset, sizeof(source) - offset, "return diagnostic_end_marker;\n}\n");

    dmShaderc::ShaderContext context = {};
    context.m_Stage = dmShaderc::SHADER_STAGE_FRAGMENT;
    dmShaderc::ShaderCompileResult raw_hlsl = {};
    raw_hlsl.m_Data.SetCapacity(offset);
    raw_hlsl.m_Data.SetSize(offset);
    memcpy(raw_hlsl.m_Data.Begin(), source, raw_hlsl.m_Data.Size());
    dmShaderc::ShaderCompilerOptions options;
    options.m_Version = 60;
    options.m_EntryPoint = "main";

    dmShaderc::ShaderCompileResult* result = dmShaderc::CompileRawHLSLToBinary(&context, 0, &options, &raw_hlsl);
    ASSERT_NE((void*) 0, result);
    ASSERT_GT(strlen(result->m_LastError), 4096u);
    ASSERT_NE((void*) 0, strstr(result->m_LastError, "diagnostic_end_marker"));
    ASSERT_EQ(0u, result->m_Data.Size());
    dmShaderc::FreeShaderCompileResult(result);
}

// Verifies unsupported shader models return an actionable error without invoking DXC or returning null.
TEST(Shaderc, HLSLRejectsUnsupportedShaderModel)
{
    const char source[] = "float4 main() : SV_Target { return 0; }";
    dmShaderc::ShaderContext context = {};
    context.m_Stage = dmShaderc::SHADER_STAGE_FRAGMENT;
    dmShaderc::ShaderCompileResult raw_hlsl = {};
    raw_hlsl.m_Data.SetCapacity(sizeof(source) - 1);
    raw_hlsl.m_Data.SetSize(sizeof(source) - 1);
    memcpy(raw_hlsl.m_Data.Begin(), source, raw_hlsl.m_Data.Size());
    dmShaderc::ShaderCompilerOptions options;
    options.m_Version = 51;

    dmShaderc::ShaderCompileResult* result = dmShaderc::CompileRawHLSLToBinary(&context, 0, &options, &raw_hlsl);
    ASSERT_NE((void*) 0, result);
    ASSERT_NE((void*) 0, strstr(result->m_LastError, "requires shader model 6.0 or newer"));
    ASSERT_EQ(0u, result->m_Data.Size());
    ASSERT_EQ(0u, result->m_HLSLRootSignature.Size());
    dmShaderc::FreeShaderCompileResult(result);
}

// Verifies storage-buffer bytecode and SRV/UAV root parameters preserve register spaces
// and bindings, guarding against omitted buffers and malformed root signatures.
TEST(Shaderc, HLSLStorageBufferRootSignature)
{
#if defined(_WIN32)
    uint32_t data_size;
    void* data = ReadFile("./build/src/test/data/storage_buffers.spv", &data_size);
    ASSERT_NE((void*) 0, data);

    dmShaderc::HShaderContext context = dmShaderc::NewShaderContext(dmShaderc::SHADER_STAGE_COMPUTE, data, data_size);
    dmShaderc::HShaderCompiler compiler = dmShaderc::NewShaderCompiler(context, dmShaderc::SHADER_LANGUAGE_HLSL);
    dmShaderc::ShaderCompilerOptions options;
    options.m_Version = 60;
    dmShaderc::ShaderCompileResult* result = dmShaderc::Compile(context, compiler, options);
    ASSERT_NE((void*) 0, result);
    ASSERT_GT(result->m_Data.Size(), 4u);
    ASSERT_EQ(0, memcmp(result->m_Data.Begin(), "DXBC", 4));
    ASSERT_GT(result->m_HLSLRootSignature.Size(), 0u);

    ID3D12RootSignatureDeserializer* deserializer = 0;
    ASSERT_EQ(S_OK, D3D12CreateRootSignatureDeserializer(result->m_HLSLRootSignature.Begin(),
        result->m_HLSLRootSignature.Size(), IID_PPV_ARGS(&deserializer)));
    const D3D12_ROOT_SIGNATURE_DESC* desc = deserializer->GetRootSignatureDesc();
    ASSERT_EQ(2u, desc->NumParameters);
    bool has_srv = false;
    bool has_uav = false;
    for (uint32_t i = 0; i < desc->NumParameters; ++i)
    {
        const D3D12_ROOT_PARAMETER& parameter = desc->pParameters[i];
        ASSERT_EQ(D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE, parameter.ParameterType);
        ASSERT_EQ(D3D12_SHADER_VISIBILITY_ALL, parameter.ShaderVisibility);
        ASSERT_EQ(1u, parameter.DescriptorTable.NumDescriptorRanges);
        const D3D12_DESCRIPTOR_RANGE& range = parameter.DescriptorTable.pDescriptorRanges[0];
        ASSERT_EQ(1u, range.NumDescriptors);
        ASSERT_EQ(1u, range.RegisterSpace);
        if (range.RangeType == D3D12_DESCRIPTOR_RANGE_TYPE_SRV)
        {
            ASSERT_EQ(2u, range.BaseShaderRegister);
            has_srv = true;
        }
        else if (range.RangeType == D3D12_DESCRIPTOR_RANGE_TYPE_UAV)
        {
            ASSERT_EQ(3u, range.BaseShaderRegister);
            has_uav = true;
        }
    }
    ASSERT_TRUE(has_srv);
    ASSERT_TRUE(has_uav);

    deserializer->Release();
    dmShaderc::FreeShaderCompileResult(result);
    dmShaderc::DeleteShaderCompiler(compiler);
    dmShaderc::DeleteShaderContext(context);
    free(data);
#endif
}


// Verifies SRV/UAV storage-buffer mappings follow an overridden root-signature order,
// guarding against missing buffer type matching and reflection-order root indices.
TEST(Shaderc, HLSLStorageBufferRootParameterIndicesWithOverride)
{
#if defined(_WIN32)
    uint32_t data_size;
    void* data = ReadFile("./build/src/test/data/storage_buffers.spv", &data_size);
    ASSERT_NE((void*) 0, data);

    dmShaderc::HShaderContext context = dmShaderc::NewShaderContext(dmShaderc::SHADER_STAGE_COMPUTE, data, data_size);
    dmShaderc::HShaderCompiler compiler = dmShaderc::NewShaderCompiler(context, dmShaderc::SHADER_LANGUAGE_HLSL);
    dmShaderc::ShaderCompilerOptions options;
    options.m_Version = 60;
    options.m_RootSignatureOverride = "[RootSignature(\"DescriptorTable(UAV(u3,space=1)),DescriptorTable(SRV(t2,space=1))\")]";
    dmShaderc::ShaderCompileResult* result = dmShaderc::Compile(context, compiler, options);
    ASSERT_NE((void*) 0, result);
    ASSERT_STREQ("", result->m_LastError);
    ASSERT_EQ(2u, result->m_HLSLResourceMappings.Size());
    bool has_srv = false;
    bool has_uav = false;
    for (uint32_t i = 0; i < result->m_HLSLResourceMappings.Size(); ++i)
    {
        const dmShaderc::HLSLResourceMapping& mapping = result->m_HLSLResourceMappings[i];
        ASSERT_EQ(1u, mapping.m_ShaderResourceSet);
        if (mapping.m_ShaderResourceBinding == 2)
        {
            ASSERT_EQ(1u, mapping.m_RootParameterIndex);
            has_srv = true;
        }
        else if (mapping.m_ShaderResourceBinding == 3)
        {
            ASSERT_EQ(0u, mapping.m_RootParameterIndex);
            has_uav = true;
        }
    }
    ASSERT_TRUE(has_srv);
    ASSERT_TRUE(has_uav);

    dmShaderc::FreeShaderCompileResult(result);
    dmShaderc::DeleteShaderCompiler(compiler);
    dmShaderc::DeleteShaderContext(context);
    free(data);
#endif
}

// Verifies HLSL result names survive later compilations and compiler teardown,
// guarding against borrowing names from the released DXC reflection object.
TEST(Shaderc, HLSLResourceMappingNamesOutliveReflection)
{
#if defined(_WIN32)
    uint32_t data_size;
    void* data = ReadFile("./build/src/test/data/storage_buffers.spv", &data_size);
    ASSERT_NE((void*) 0, data);

    const uint32_t result_count = 8;
    dmShaderc::ShaderCompileResult* results[result_count];
    for (uint32_t i = 0; i < result_count; ++i)
    {
        dmShaderc::HShaderContext context = dmShaderc::NewShaderContext(dmShaderc::SHADER_STAGE_COMPUTE, data, data_size);
        dmShaderc::HShaderCompiler compiler = dmShaderc::NewShaderCompiler(context, dmShaderc::SHADER_LANGUAGE_HLSL);
        dmShaderc::ShaderCompilerOptions options;
        options.m_Version = 60;
        results[i] = dmShaderc::Compile(context, compiler, options);
        ASSERT_NE((void*) 0, results[i]);
        ASSERT_STREQ("", results[i]->m_LastError);
        ASSERT_EQ(2u, results[i]->m_HLSLResourceMappings.Size());
        dmShaderc::DeleteShaderCompiler(compiler);
        dmShaderc::DeleteShaderContext(context);
    }
    free(data);

    for (uint32_t i = 0; i < result_count; ++i)
    {
        for (uint32_t j = 0; j < results[i]->m_HLSLResourceMappings.Size(); ++j)
        {
            const dmShaderc::HLSLResourceMapping& mapping = results[i]->m_HLSLResourceMappings[j];
            ASSERT_NE((const char*) 0, mapping.m_Name);
            ASSERT_EQ(mapping.m_NameHash, dmHashString64(mapping.m_Name));
        }
        dmShaderc::FreeShaderCompileResult(results[i]);
    }
#endif
}

static bool BufferContains(const uint8_t* data, uint32_t data_size, const char* text)
{
    const uint32_t text_size = (uint32_t) strlen(text);
    if (text_size > data_size)
        return false;
    for (uint32_t i = 0; i <= data_size - text_size; ++i)
        if (memcmp(data + i, text, text_size) == 0)
            return true;
    return false;
}

static void TestHLSLStorageBufferType(const char* path, const char* expected_type, const char* expected_register)
{
    uint32_t data_size;
    void* data = ReadFile(path, &data_size);
    ASSERT_NE((void*) 0, data);

    dmShaderc::HShaderContext shader_ctx = dmShaderc::NewShaderContext(dmShaderc::SHADER_STAGE_FRAGMENT, data, data_size);
    dmShaderc::ShaderCompilerSPVC* compiler = dmShaderc::NewShaderCompilerSPVC(shader_ctx, dmShaderc::SHADER_LANGUAGE_HLSL);

    dmShaderc::ShaderCompilerOptions options;
    options.m_Version    = 60;
    options.m_EntryPoint = "main";

    dmShaderc::ShaderCompileResult* result = dmShaderc::CompileSPVC(shader_ctx, compiler, options);
    ASSERT_NE((void*) 0, result);
    ASSERT_NE((void*) 0, result->m_Data.Begin());
    ASSERT_TRUE(BufferContains(result->m_Data.Begin(), result->m_Data.Size(), expected_type));
    ASSERT_TRUE(BufferContains(result->m_Data.Begin(), result->m_Data.Size(), expected_register));

    dmShaderc::FreeShaderCompileResult(result);
    dmShaderc::DeleteShaderCompilerSPVC(compiler);
    dmShaderc::DeleteShaderContext(shader_ctx);
    free(data);
}

TEST(Shaderc, TestHLSLStorageBuffersUseByteAddressResources)
{
    TestHLSLStorageBufferType("./build/src/test/data/ssbo.spv", "RWByteAddressBuffer", "register(u0, space0)");
    TestHLSLStorageBufferType("./build/src/test/data/ssbo_readonly.spv", "ByteAddressBuffer", "register(t3, space2)");
}

// Verifies readonly storage buffers retain their set, binding and root parameter index.
TEST(Shaderc, TestHLSLStorageBufferResourceMapping)
{
    SKIP_DXC_TEST_IF_MSAN();
    uint32_t data_size;
    void* data = ReadFile("./build/src/test/data/ssbo_readonly.spv", &data_size);
    ASSERT_NE((void*) 0, data);

    dmShaderc::HShaderContext shader_ctx = dmShaderc::NewShaderContext(dmShaderc::SHADER_STAGE_FRAGMENT, data, data_size);
    dmShaderc::HShaderCompiler compiler = dmShaderc::NewShaderCompiler(shader_ctx, dmShaderc::SHADER_LANGUAGE_HLSL);

    dmShaderc::ShaderCompilerOptions options;
    options.m_Version    = 60;
    options.m_EntryPoint = "main";

    dmShaderc::ShaderCompileResult* result = dmShaderc::Compile(shader_ctx, compiler, options);
    ASSERT_NE((void*) 0, result);
    ASSERT_STREQ("", result->m_LastError);
    ASSERT_EQ(1, result->m_HLSLResourceMappings.Size());
    ASSERT_EQ(2, result->m_HLSLResourceMappings[0].m_ShaderResourceSet);
    ASSERT_EQ(3, result->m_HLSLResourceMappings[0].m_ShaderResourceBinding);
    ASSERT_EQ(0u, result->m_HLSLResourceMappings[0].m_RootParameterIndex);
    ASSERT_GT(result->m_HLSLRootSignature.Size(), 0u);

    dmShaderc::FreeShaderCompileResult(result);
    dmShaderc::DeleteShaderCompiler(compiler);
    dmShaderc::DeleteShaderContext(shader_ctx);
    free(data);
}

TEST(Shaderc, TestMetal)
{
    uint32_t data_size;
    void* data = ReadFile("./build/src/test/data/reflection.spv", &data_size);
    ASSERT_NE((void*) 0, data);

    dmShaderc::HShaderContext shader_ctx = dmShaderc::NewShaderContext(dmShaderc::SHADER_STAGE_FRAGMENT, data, data_size);

    dmShaderc::HShaderCompiler compiler = dmShaderc::NewShaderCompiler(shader_ctx, dmShaderc::SHADER_LANGUAGE_MSL);

    dmShaderc::ShaderCompilerOptions options;
    options.m_Version    = 22;
    options.m_EntryPoint = "main";

    dmShaderc::ShaderCompileResult* dst = dmShaderc::Compile(shader_ctx, compiler, options);
    ASSERT_NE((void*) 0, dst->m_Data.Begin());

    const dmShaderc::ShaderReflection* reflection = dmShaderc::GetReflection(shader_ctx);

    dmShaderc::DebugPrintReflection(reflection);

    dmShaderc::FreeShaderCompileResult(dst);

    dmShaderc::DeleteShaderCompiler(compiler);
    dmShaderc::DeleteShaderContext(shader_ctx);
    free(data);
}

TEST(Shaderc, TestMetalCompute)
{
    uint32_t data_size;
    void* data = ReadFile("./build/src/test/data/compute_workgroups.spv", &data_size);
    ASSERT_NE((void*) 0, data);

    dmShaderc::HShaderContext shader_ctx = dmShaderc::NewShaderContext(dmShaderc::SHADER_STAGE_COMPUTE, data, data_size);

    dmShaderc::HShaderCompiler compiler = dmShaderc::NewShaderCompiler(shader_ctx, dmShaderc::SHADER_LANGUAGE_MSL);

    dmShaderc::ShaderCompilerOptions options;
    options.m_Version    = 22;
    options.m_EntryPoint = "main";

    dmShaderc::ShaderCompileResult* dst = dmShaderc::Compile(shader_ctx, compiler, options);
    ASSERT_NE((void*) 0, dst->m_Data.Begin());

    ASSERT_EQ(2, dst->m_WorkGroupSizeX);
    ASSERT_EQ(4, dst->m_WorkGroupSizeY);
    ASSERT_EQ(8, dst->m_WorkGroupSizeZ);

    dmShaderc::FreeShaderCompileResult(dst);

    dmShaderc::DeleteShaderCompiler(compiler);
    dmShaderc::DeleteShaderContext(shader_ctx);
    free(data);
}

TEST(Shaderc, GlslEsPrecisionOptions)
{
    uint32_t data_size;
    void* data = ReadFile("./build/src/test/data/reflection.spv", &data_size);
    ASSERT_NE((void*) 0, data);

    dmShaderc::HShaderContext shader_ctx = dmShaderc::NewShaderContext(dmShaderc::SHADER_STAGE_FRAGMENT, data, data_size);
    dmShaderc::HShaderCompiler compiler = dmShaderc::NewShaderCompiler(shader_ctx, dmShaderc::SHADER_LANGUAGE_GLSL);

    dmShaderc::ShaderCompilerOptions options;
    options.m_Version                     = 100;
    options.m_GlslEs                      = 1;
    options.m_EntryPoint                  = "main";

    // Case 1: highp float, mediump int
    options.m_GlslEsDefaultFloatPrecision = dmShaderc::SHADER_PRECISION_HIGHP;
    options.m_GlslEsDefaultIntPrecision   = dmShaderc::SHADER_PRECISION_MEDIUMP;

    dmShaderc::ShaderCompileResult* dst = dmShaderc::Compile(shader_ctx, compiler, options);
    ASSERT_NE((void*) 0, dst);
    ASSERT_NE((void*) 0, dst->m_Data.Begin());

    const char* float_highp_block =
        "#ifdef GL_FRAGMENT_PRECISION_HIGH\n"
        "    precision highp float;\n"
        "#else\n"
        "    precision mediump float;\n"
        "#endif";

    ASSERT_NE((const char*) 0, FindFirstOccurrence(dst->m_Data, float_highp_block));
    ASSERT_NE((const char*) 0, FindFirstOccurrence(dst->m_Data, "precision mediump int;"));

    dmShaderc::FreeShaderCompileResult(dst);

    // Case 2: mediump float, highp int
    options.m_GlslEsDefaultFloatPrecision = dmShaderc::SHADER_PRECISION_MEDIUMP;
    options.m_GlslEsDefaultIntPrecision   = dmShaderc::SHADER_PRECISION_HIGHP;

    dst = dmShaderc::Compile(shader_ctx, compiler, options);
    ASSERT_NE((void*) 0, dst);
    ASSERT_NE((void*) 0, dst->m_Data.Begin());

    const char* int_highp_block =
        "#ifdef GL_FRAGMENT_PRECISION_HIGH\n"
        "    precision highp int;\n"
        "#else\n"
        "    precision mediump int;\n"
        "#endif";

    ASSERT_NE((const char*) 0, FindFirstOccurrence(dst->m_Data, "precision mediump float;"));
    ASSERT_NE((const char*) 0, FindFirstOccurrence(dst->m_Data, int_highp_block));

    dmShaderc::FreeShaderCompileResult(dst);

    // Case 3: mediump float, mediump int
    options.m_GlslEsDefaultFloatPrecision = dmShaderc::SHADER_PRECISION_MEDIUMP;
    options.m_GlslEsDefaultIntPrecision   = dmShaderc::SHADER_PRECISION_MEDIUMP;

    dst = dmShaderc::Compile(shader_ctx, compiler, options);
    ASSERT_NE((void*) 0, dst);
    ASSERT_NE((void*) 0, dst->m_Data.Begin());

    ASSERT_NE((const char*) 0, FindFirstOccurrence(dst->m_Data, "precision mediump float;"));
    ASSERT_NE((const char*) 0, FindFirstOccurrence(dst->m_Data, "precision mediump int;"));
    ASSERT_EQ((const char*) 0, FindFirstOccurrence(dst->m_Data, "precision highp float;"));
    ASSERT_EQ((const char*) 0, FindFirstOccurrence(dst->m_Data, "precision highp int;"));

    dmShaderc::FreeShaderCompileResult(dst);
    dmShaderc::DeleteShaderCompiler(compiler);
    dmShaderc::DeleteShaderContext(shader_ctx);
    free(data);
}

TEST(Shaderc, HLSLWritableImageRootBindings)
{
#if !defined(_WIN32)
    SKIP();
    return;
#else
    uint32_t size;
    void* data = ReadFile("./build/src/test/data/compute.spv", &size);
    ASSERT_NE((void*) 0, data);
    dmShaderc::HShaderContext context = dmShaderc::NewShaderContext(dmShaderc::SHADER_STAGE_COMPUTE, data, size);
    dmShaderc::HShaderCompiler compiler = dmShaderc::NewShaderCompiler(context, dmShaderc::SHADER_LANGUAGE_HLSL);
    dmShaderc::ShaderCompilerOptions options;
    options.m_Version = 60;
    dmShaderc::ShaderCompileResult* result = dmShaderc::Compile(context, compiler, options);
    ASSERT_NE((void*) 0, result);
    ASSERT_GT(result->m_Data.Size(), 0u);
    ID3D12RootSignatureDeserializer* signature = 0;
    ASSERT_EQ(S_OK, D3D12CreateRootSignatureDeserializer(result->m_HLSLRootSignature.Begin(), result->m_HLSLRootSignature.Size(), IID_PPV_ARGS(&signature)));
    const D3D12_ROOT_SIGNATURE_DESC* desc = signature->GetRootSignatureDesc();
    ASSERT_EQ(result->m_HLSLResourceMappings.Size(), desc->NumParameters);
    bool image_found = false;
    for (uint32_t i = 0; i < result->m_HLSLResourceMappings.Size(); ++i)
    {
        uint32_t index = result->m_HLSLResourceMappings[i].m_RootParameterIndex;
        ASSERT_LT(index, desc->NumParameters);
        const D3D12_ROOT_PARAMETER& parameter = desc->pParameters[index];
        if (parameter.ParameterType == D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE)
        {
            ASSERT_EQ(1u, parameter.DescriptorTable.NumDescriptorRanges);
            image_found |= parameter.DescriptorTable.pDescriptorRanges[0].RangeType == D3D12_DESCRIPTOR_RANGE_TYPE_UAV;
        }
    }
    ASSERT_TRUE(image_found);
    signature->Release();
    dmShaderc::FreeShaderCompileResult(result);
    dmShaderc::DeleteShaderCompiler(compiler);
    dmShaderc::DeleteShaderContext(context);
    free(data);
#endif
}

TEST(Shaderc, HLSLRootParameterIndicesWithOverride)
{
#if !defined(_WIN32)
    SKIP();
#else
    uint32_t data_size;
    void* data = ReadFile("./build/src/test/data/reflection.spv", &data_size);
    ASSERT_NE((void*) 0, data);
    dmShaderc::HShaderContext context = dmShaderc::NewShaderContext(dmShaderc::SHADER_STAGE_FRAGMENT, data, data_size);
    dmShaderc::HShaderCompiler compiler = dmShaderc::NewShaderCompiler(context, dmShaderc::SHADER_LANGUAGE_HLSL);
    dmShaderc::ShaderCompilerOptions options;
    options.m_Version = 60;
    options.m_EntryPoint = "main";

    dmShaderc::ShaderCompileResult* original = dmShaderc::Compile(context, compiler, options);
    ASSERT_NE((void*) 0, original);
    ASSERT_GT(original->m_HLSLResourceMappings.Size(), 1u);
    ID3D12RootSignatureDeserializer* deserializer = 0;
    ASSERT_EQ(S_OK, D3D12CreateRootSignatureDeserializer(original->m_HLSLRootSignature.Begin(),
        original->m_HLSLRootSignature.Size(), IID_PPV_ARGS(&deserializer)));
    D3D12_ROOT_SIGNATURE_DESC desc = *deserializer->GetRootSignatureDesc();
    ASSERT_EQ(original->m_HLSLResourceMappings.Size(), desc.NumParameters);

    // Reverse the actual root signature while leaving shader reflection order intact.
    dmArray<D3D12_ROOT_PARAMETER> parameters;
    parameters.SetCapacity(desc.NumParameters);
    parameters.SetSize(desc.NumParameters);
    for (uint32_t i = 0; i < desc.NumParameters; ++i)
        parameters[i] = desc.pParameters[desc.NumParameters - i - 1];
    desc.pParameters = parameters.Begin();
    ID3DBlob* signature = 0;
    ASSERT_EQ(S_OK, D3D12SerializeRootSignature(&desc, D3D_ROOT_SIGNATURE_VERSION_1, &signature, 0));
    dmArray<char> override_text;
    ASSERT_TRUE(dmShaderc::RootSignatureBlobToText(signature->GetBufferPointer(), (uint32_t) signature->GetBufferSize(), override_text));
    options.m_RootSignatureOverride = override_text.Begin();

    dmShaderc::ShaderCompileResult* reordered = dmShaderc::Compile(context, compiler, options);
    ASSERT_NE((void*) 0, reordered);
    ASSERT_EQ(original->m_HLSLResourceMappings.Size(), reordered->m_HLSLResourceMappings.Size());
    for (uint32_t i = 0; i < original->m_HLSLResourceMappings.Size(); ++i)
    {
        ASSERT_EQ(original->m_HLSLResourceMappings[i].m_NameHash, reordered->m_HLSLResourceMappings[i].m_NameHash);
        ASSERT_EQ(desc.NumParameters - i - 1, reordered->m_HLSLResourceMappings[i].m_RootParameterIndex);
    }

    dmShaderc::FreeShaderCompileResult(reordered);
    dmShaderc::FreeShaderCompileResult(original);
    dmShaderc::DeleteShaderCompiler(compiler);
    dmShaderc::DeleteShaderContext(context);
    signature->Release();
    deserializer->Release();
    free(data);
#endif
}

TEST(Shaderc, HLSLMergeRootSignatures)
{
#if !defined(_WIN32)
    // Skip on non-Windows platforms
    SKIP();
    return;
#else
    ID3DBlob* vs_rs_blob = CreateTestRootSignatureBlobWin32(0);
    ID3DBlob* fs_rs_blob = CreateTestRootSignatureBlobWin32(1);
    ASSERT_NE((void*)0, vs_rs_blob);
    ASSERT_NE((void*)0, fs_rs_blob);

    dmShaderc::ShaderCompileResult arr[2] = {};
    uint32_t vs_rs_size = (uint32_t)vs_rs_blob->GetBufferSize();
    uint32_t fs_rs_size = (uint32_t)fs_rs_blob->GetBufferSize();
    arr[0].m_HLSLRootSignature.SetCapacity(vs_rs_size);
    arr[0].m_HLSLRootSignature.SetSize(vs_rs_size);
    memcpy(arr[0].m_HLSLRootSignature.Begin(), vs_rs_blob->GetBufferPointer(), vs_rs_size);
    arr[1].m_HLSLRootSignature.SetCapacity(fs_rs_size);
    arr[1].m_HLSLRootSignature.SetSize(fs_rs_size);
    memcpy(arr[1].m_HLSLRootSignature.Begin(), fs_rs_blob->GetBufferPointer(), fs_rs_size);

    for (uint32_t i = 0; i < 2; ++i)
    {
        arr[i].m_HLSLResourceMappings.SetCapacity(1);
        arr[i].m_HLSLResourceMappings.SetSize(1);
        memset(arr[i].m_HLSLResourceMappings.Begin(), 0, sizeof(dmShaderc::HLSLResourceMapping));
        arr[i].m_HLSLResourceMappings[0].m_ShaderResourceSet = i;
    }

    dmShaderc::HLSLRootSignature* merged = dmShaderc::HLSLMergeRootSignatures(arr, 2);
    ASSERT_NE((void*)0, merged);
    ASSERT_EQ('\0', merged->m_LastError[0]);
    ASSERT_GT(merged->m_HLSLRootSignature.Size(), 0u);
    ASSERT_EQ(0u, arr[0].m_HLSLResourceMappings[0].m_RootParameterIndex);
    ASSERT_EQ(1u, arr[1].m_HLSLResourceMappings[0].m_RootParameterIndex);

    // Both stages now carry the merged signature. A repeated merge must use the
    // recorded root indices, not the position in each stage's reflection array.
    dmShaderc::HLSLRootSignature* merged_again = dmShaderc::HLSLMergeRootSignatures(arr, 2);
    ASSERT_EQ('\0', merged_again->m_LastError[0]);
    ASSERT_EQ(0u, arr[0].m_HLSLResourceMappings[0].m_RootParameterIndex);
    ASSERT_EQ(1u, arr[1].m_HLSLResourceMappings[0].m_RootParameterIndex);
    delete merged_again;

    // Validate the merged blob deserializes
    ID3D12RootSignatureDeserializer* deser = 0;
    HRESULT hr = D3D12CreateRootSignatureDeserializer(
        merged->m_HLSLRootSignature.Begin(),
        merged->m_HLSLRootSignature.Size(),
        IID_PPV_ARGS(&deser));
    ASSERT_EQ(S_OK, hr);
    const D3D12_ROOT_SIGNATURE_DESC* desc = deser->GetRootSignatureDesc();
    ASSERT_NE((void*)0, desc);
    ASSERT_GT(desc->NumParameters, 0u);
    ASSERT_NE(0u, desc->Flags & D3D12_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT);
    deser->Release();
    vs_rs_blob->Release();
    fs_rs_blob->Release();
    delete merged;
#endif
}

TEST(Shaderc, HLSLMergeRootSignaturesStageVisibleSamplerOverlap)
{
#if !defined(_WIN32)
    SKIP();
    return;
#else
    D3D12_DESCRIPTOR_RANGE vs_range = {};
    vs_range.RangeType                         = D3D12_DESCRIPTOR_RANGE_TYPE_SAMPLER;
    vs_range.NumDescriptors                    = 1;
    vs_range.BaseShaderRegister                = 0;
    vs_range.RegisterSpace                     = 0;
    vs_range.OffsetInDescriptorsFromTableStart = D3D12_DESCRIPTOR_RANGE_OFFSET_APPEND;

    D3D12_ROOT_PARAMETER vs_param = {};
    vs_param.ParameterType                       = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
    vs_param.DescriptorTable.NumDescriptorRanges = 1;
    vs_param.DescriptorTable.pDescriptorRanges   = &vs_range;
    vs_param.ShaderVisibility                    = D3D12_SHADER_VISIBILITY_VERTEX;

    D3D12_ROOT_SIGNATURE_DESC vs_desc = {};
    vs_desc.NumParameters = 1;
    vs_desc.pParameters   = &vs_param;
    vs_desc.Flags         = D3D12_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT;

    D3D12_DESCRIPTOR_RANGE fs_range = vs_range;

    D3D12_ROOT_PARAMETER fs_param = vs_param;
    fs_param.DescriptorTable.pDescriptorRanges = &fs_range;
    fs_param.ShaderVisibility                  = D3D12_SHADER_VISIBILITY_PIXEL;

    D3D12_ROOT_SIGNATURE_DESC fs_desc = {};
    fs_desc.NumParameters = 1;
    fs_desc.pParameters   = &fs_param;
    fs_desc.Flags         = D3D12_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT;

    ID3DBlob* vs_blob = 0;
    ID3DBlob* fs_blob = 0;
    ID3DBlob* error_blob = 0;
    ASSERT_EQ(S_OK, D3D12SerializeRootSignature(&vs_desc, D3D_ROOT_SIGNATURE_VERSION_1, &vs_blob, &error_blob));
    if (error_blob)
        error_blob->Release();
    error_blob = 0;

    ASSERT_EQ(S_OK, D3D12SerializeRootSignature(&fs_desc, D3D_ROOT_SIGNATURE_VERSION_1, &fs_blob, &error_blob));
    if (error_blob)
        error_blob->Release();

    dmShaderc::ShaderCompileResult arr[2];
    arr[0].m_HLSLRootSignature.SetCapacity((uint32_t) vs_blob->GetBufferSize());
    arr[0].m_HLSLRootSignature.SetSize((uint32_t) vs_blob->GetBufferSize());
    memcpy(arr[0].m_HLSLRootSignature.Begin(), vs_blob->GetBufferPointer(), vs_blob->GetBufferSize());

    arr[1].m_HLSLRootSignature.SetCapacity((uint32_t) fs_blob->GetBufferSize());
    arr[1].m_HLSLRootSignature.SetSize((uint32_t) fs_blob->GetBufferSize());
    memcpy(arr[1].m_HLSLRootSignature.Begin(), fs_blob->GetBufferPointer(), fs_blob->GetBufferSize());

    for (uint32_t i = 0; i < 2; ++i)
    {
        arr[i].m_HLSLResourceMappings.SetCapacity(1);
        arr[i].m_HLSLResourceMappings.SetSize(1);
        memset(arr[i].m_HLSLResourceMappings.Begin(), 0, sizeof(dmShaderc::HLSLResourceMapping));
        arr[i].m_HLSLResourceMappings[0].m_ShaderResourceBinding = 3;
    }

    dmShaderc::HLSLRootSignature* merged = dmShaderc::HLSLMergeRootSignatures(arr, 2);
    ASSERT_NE((void*)0, merged);
    ASSERT_EQ(0, strcmp("", merged->m_LastError));
    ASSERT_GT(merged->m_HLSLRootSignature.Size(), 0u);

    ID3D12RootSignatureDeserializer* deser = 0;
    HRESULT hr = D3D12CreateRootSignatureDeserializer(
        merged->m_HLSLRootSignature.Begin(),
        merged->m_HLSLRootSignature.Size(),
        IID_PPV_ARGS(&deser));
    ASSERT_EQ(S_OK, hr);
    const D3D12_ROOT_SIGNATURE_DESC* merged_desc = deser->GetRootSignatureDesc();
    ASSERT_EQ(1u, merged_desc->NumParameters);
    ASSERT_EQ(D3D12_SHADER_VISIBILITY_ALL, merged_desc->pParameters[0].ShaderVisibility);
    ASSERT_EQ(0u, arr[0].m_HLSLResourceMappings[0].m_RootParameterIndex);
    ASSERT_EQ(0u, arr[1].m_HLSLResourceMappings[0].m_RootParameterIndex);

    // Equal HLSL registers must not silently alias different Defold resources.
    arr[1].m_HLSLResourceMappings[0].m_ShaderResourceBinding = 4;
    dmShaderc::HLSLRootSignature* conflicting = dmShaderc::HLSLMergeRootSignatures(arr, 2);
    ASSERT_NE('\0', conflicting->m_LastError[0]);
    delete conflicting;

    arr[1].m_HLSLResourceMappings[0].m_ShaderResourceBinding = 3;
    arr[1].m_HLSLResourceMappings[0].m_RootParameterIndex = 1;
    dmShaderc::HLSLRootSignature* invalid = dmShaderc::HLSLMergeRootSignatures(arr, 2);
    ASSERT_NE('\0', invalid->m_LastError[0]);
    delete invalid;

    deser->Release();
    vs_blob->Release();
    fs_blob->Release();
    delete merged;
#endif
}

static int TestStandalone(const char* filename, const char* languageStr, const char* stageStr)
{
    uint32_t data_size;
    void* data = ReadFile(filename, &data_size);

    dmShaderc::ShaderStage stage = dmShaderc::SHADER_STAGE_VERTEX;

    if (strcmp(stageStr, "frag") == 0)
    {
        stage = dmShaderc::SHADER_STAGE_FRAGMENT;
    }
    else if (strcmp(stageStr, "comp") == 0)
    {
        stage = dmShaderc::SHADER_STAGE_COMPUTE;
    }

    dmShaderc::HShaderContext shader_ctx = dmShaderc::NewShaderContext(stage, data, data_size);
    const dmShaderc::ShaderReflection* reflection = dmShaderc::GetReflection(shader_ctx);

    dmShaderc::DebugPrintReflection(reflection);

    if (languageStr)
    {
        if (strcmp(languageStr, "es100") == 0)
        {
            dmShaderc::HShaderCompiler compiler = dmShaderc::NewShaderCompiler(shader_ctx, dmShaderc::SHADER_LANGUAGE_GLSL);
            dmShaderc::ShaderCompilerOptions options;
            options.m_Version                    = 100;
            options.m_No420PackExtension         = 1;
            options.m_GlslEmitUboAsPlainUniforms = 1;
            options.m_GlslEs                     = 1;
            options.m_EntryPoint                 = "main";

            dmShaderc::ShaderCompileResult* dst = dmShaderc::Compile(shader_ctx, compiler, options);
            dmLogInfo("%s", (const char*) dst->m_Data.Begin());

            dmShaderc::FreeShaderCompileResult(dst);
            dmShaderc::DeleteShaderCompiler(compiler);
        }
        else if (strcmp(languageStr, "hlsl") == 0)
        {
            dmShaderc::HShaderCompiler compiler = dmShaderc::NewShaderCompiler(shader_ctx, dmShaderc::SHADER_LANGUAGE_HLSL);
            dmShaderc::ShaderCompilerOptions options;
            options.m_Version                    = 60;
            options.m_No420PackExtension         = 0;
            options.m_GlslEmitUboAsPlainUniforms = 0;
            options.m_GlslEs                     = 0;
            options.m_EntryPoint                 = "main";

            dmShaderc::ShaderCompileResult* dst = dmShaderc::Compile(shader_ctx, compiler, options);
            dmLogInfo("%s", (const char*) dst->m_Data.Begin());

            dmShaderc::FreeShaderCompileResult(dst);
            dmShaderc::DeleteShaderCompiler(compiler);
        }
    }

    dmShaderc::DeleteShaderContext(shader_ctx);
    free(data);

    return 0;
}

int main(int argc, char **argv)
{
#if defined(_WIN32)
    if (argc > 1 && strcmp(argv[1], "--test-external-compiler") == 0)
    {
        if (argc == 4)
        {
            fprintf(stderr, "compiler error: %s %s", argv[2], argv[3]);
        }

        return 1;
    }

#endif
    if (argc > 1 && (strstr(argv[1], ".spv") != 0))
    {
        if (argc > 2)
        {
            if (argc > 3)
            {
                return TestStandalone(argv[1], argv[2], argv[3]);
            }
            return TestStandalone(argv[1], argv[2], "vert");
        }
        return TestStandalone(argv[1], NULL, "vert");
    }

    jc_test_init(&argc, argv);
    return jc_test_run_all();
}
