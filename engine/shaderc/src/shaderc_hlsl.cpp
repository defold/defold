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

#include <stdlib.h>
#include <string.h>
#include <stdarg.h>

#include "shaderc_rootsig.h"
#if !defined(_WIN32)
#include <unistd.h>
#endif
#include "shaderc_dxc.h"

#include <dmsdk/dlib/array.h>
#include <dmsdk/dlib/log.h>
#include <dmsdk/dlib/dstrings.h>
#include <dmsdk/dlib/sys.h>

#include "shaderc_private.h"

#include <stdio.h>

#define RELEASE_IF_EXISTS(b) \
    if (b) \
    { \
        (b)->Release(); \
    }

// #define DM_SHADERC_TRACE
#if defined(DM_SHADERC_TRACE)
#define DM_TRACE_LINE() printf("%s:%d\n", __FUNCTION__, __LINE__)
#define DM_TRACE_MSG(_MESSAGE) printf("%s:%d: %s\n", __FUNCTION__, __LINE__, (_MESSAGE))
#else
#define DM_TRACE_LINE()
#define DM_TRACE_MSG(_MESSAGE)
#endif

namespace dmShaderc
{
    static bool IsNullOrEmpty(const char* str)
    {
        return str == 0 || str[0] == '\0';
    }

    FILE* OpenHLSLTempFile(const char* path, bool write)
    {
#if defined(_WIN32)
        // A compiler launched by another thread can inherit the handle and keep the file locked.
        return fopen(path, write ? "wbN" : "rbN");
#else
        return fopen(path, write ? "wb" : "rb");
#endif
    }

    static bool WriteBytesToFile(const char* path, const void* data, uint32_t data_size)
    {
        FILE* file = OpenHLSLTempFile(path, true);
        if (!file)
        {
            return false;
        }

        size_t written = fwrite(data, 1, data_size, file);
        fclose(file);
        return written == data_size;
    }

    static bool GetFileSize(const char* path, uint32_t* out_file_size);

    static bool ReadBytesFromFile(const char* path, dmArray<uint8_t>& out)
    {
        uint32_t file_size = 0;
        if (!GetFileSize(path, &file_size))
        {
            return false;
        }

        FILE* file = OpenHLSLTempFile(path, false);
        if (!file)
        {
            return false;
        }

        out.SetCapacity(file_size);
        out.SetSize(file_size);

        size_t read_size = fread(out.Begin(), 1, file_size, file);
        fclose(file);
        return read_size == file_size;
    }

    static bool GetFileSize(const char* path, uint32_t* out_file_size)
    {
        dmSys::StatInfo stat_info;
        if (dmSys::Stat(path, &stat_info) != dmSys::RESULT_OK || !dmSys::StatIsFile(&stat_info) || stat_info.m_Size > UINT32_MAX)
        {
            return false;
        }

        *out_file_size = (uint32_t)stat_info.m_Size;
        return true;
    }

    static bool CreateTempFilePath(const char* prefix, char* out_path, uint32_t out_path_size)
    {
        if (out_path_size == 0)
        {
            return false;
        }

#if defined(_WIN32)
        char tmp_name[L_tmpnam];
        if (tmpnam_s(tmp_name, sizeof(tmp_name)) != 0)
        {
            return false;
        }

        if (prefix && prefix[0] != '\0')
        {
            int written = dmSnPrintf(out_path, out_path_size, "%s_%s", tmp_name, prefix);
            return written > 0 && (uint32_t)written < out_path_size;
        }

        return dmStrlCpy(out_path, tmp_name, out_path_size) < out_path_size;
#else
        const char* directory = getenv("TMPDIR");
        if (!directory)
        {
            directory = "/tmp";
        }
        int written = dmSnPrintf(out_path, out_path_size, "%s/%sXXXXXX", directory, prefix ? prefix : "dmh");
        if (written < 0 || (uint32_t)written >= out_path_size)
        {
            return false;
        }
        int fd = mkstemp(out_path);
        if (fd < 0)
        {
            return false;
        }
        close(fd);
        return true;
#endif
    }

    // Replaces every occurrence of token in the null-terminated buffer while keeping
    // the final result within text_size, returning false if the replacement would overflow.
    static bool ReplaceAllInPlace(char* text, uint32_t text_size, const char* token, const char* value)
    {
        if (!text || !token || !value || text_size == 0)
        {
            return false;
        }

        size_t token_len = strlen(token);
        if (token_len == 0)
        {
            return true;
        }

        char* out = (char*)malloc(text_size);
        if (!out)
        {
            return false;
        }

        const char* read_ptr = text;
        uint32_t out_pos = 0;

        while (1)
        {
            const char* match = strstr(read_ptr, token);
            if (!match)
            {
                break;
            }

            uint32_t prefix_len = (uint32_t)(match - read_ptr);
            uint32_t value_len = (uint32_t)strlen(value);

            if (out_pos + prefix_len + value_len + 1 > text_size)
            {
                free(out);
                return false;
            }

            memcpy(out + out_pos, read_ptr, prefix_len);
            out_pos += prefix_len;
            memcpy(out + out_pos, value, value_len);
            out_pos += value_len;

            read_ptr = match + token_len;
        }

        uint32_t tail_len = (uint32_t)strlen(read_ptr);
        if (out_pos + tail_len + 1 > text_size)
        {
            free(out);
            return false;
        }

        memcpy(out + out_pos, read_ptr, tail_len);
        out_pos += tail_len;
        out[out_pos] = '\0';

        dmStrlCpy(text, out, text_size);
        free(out);
        return true;
    }

    static const char* GetStageShortName(ShaderStage stage);

    static bool BuildExternalCompilerCommand(const ShaderCompilerOptions* options, const char* input_path, const char* output_path, const char* profile, ShaderStage stage, int version, char* out_command, uint32_t out_command_size)
    {
        char args[32768];
        if (dmStrlCpy(args, options->m_ExternalCompilerArgs, sizeof(args)) >= sizeof(args))
        {
            dmLogError("External HLSL compiler args are too long");
            return false;
        }

        int version_major = version / 10;
        int version_minor = version % 10;
        char version_str[16] = { 0 };
        char version_major_str[16] = { 0 };
        char version_minor_str[16] = { 0 };

        dmSnPrintf(version_str, sizeof(version_str), "%d", version);
        dmSnPrintf(version_major_str, sizeof(version_major_str), "%d", version_major);
        dmSnPrintf(version_minor_str, sizeof(version_minor_str), "%d", version_minor);

        if (!ReplaceAllInPlace(args, sizeof(args), "{input}", input_path) ||
            !ReplaceAllInPlace(args, sizeof(args), "{output}", output_path) ||
            !ReplaceAllInPlace(args, sizeof(args), "{entry}", options->m_EntryPoint ? options->m_EntryPoint : "main") ||
            !ReplaceAllInPlace(args, sizeof(args), "{profile}", profile) ||
            !ReplaceAllInPlace(args, sizeof(args), "{stage}", GetStageShortName(stage)) ||
            !ReplaceAllInPlace(args, sizeof(args), "{version}", version_str) ||
            !ReplaceAllInPlace(args, sizeof(args), "{version_major}", version_major_str) ||
            !ReplaceAllInPlace(args, sizeof(args), "{version_minor}", version_minor_str))
        {
            dmLogError("External HLSL compiler args overflow while replacing tokens");
            return false;
        }

        int written = dmSnPrintf(out_command, out_command_size, "\"%s\" %s", options->m_ExternalCompilerPath, args);
        return written > 0 && (uint32_t)written < out_command_size;
    }

    static void BuildShaderProfile(ShaderStage stage, int version, char profile[32])
    {
        int version_major = version / 10;
        int version_minor = version % 10;

        switch (stage)
        {
            case SHADER_STAGE_VERTEX:
                dmSnPrintf(profile, 32, "vs_%d_%d", version_major, version_minor);
                break;
            case SHADER_STAGE_FRAGMENT:
                dmSnPrintf(profile, 32, "ps_%d_%d", version_major, version_minor);
                break;
            case SHADER_STAGE_COMPUTE:
                dmSnPrintf(profile, 32, "cs_%d_%d", version_major, version_minor);
                break;
        }
    }

    static const char* GetStageShortName(ShaderStage stage)
    {
        switch (stage)
        {
            case SHADER_STAGE_VERTEX:
                return "vs";
            case SHADER_STAGE_FRAGMENT:
                return "ps";
            case SHADER_STAGE_COMPUTE:
                return "cs";
            default:
                return "";
        }
    }

    static const dmhash_t HASH_SPIRV_CROSS_NUM_WORKGROUPS = dmHashString64("SPIRV_Cross_NumWorkgroups");

    static bool ExtractBaseSamplerName(const char* combined_name, char* base_texture_name_buffer, uint32_t base_texture_name_buffer_len)
    {
        DM_TRACE_LINE();
        const char* suffix = "_sampler";
        size_t len = strlen(combined_name);
        size_t suffix_len = strlen(suffix);

        // Must start with '_' and end with "_sampler"
        if (len <= suffix_len + 1 || combined_name[0] != '_')
        {
            return false;
        }

        if (strcmp(combined_name + len - suffix_len, suffix) != 0)
        {
            return false;
        }

        size_t base_len = len - suffix_len - 1;

        if (base_texture_name_buffer_len < base_len + 1)
        {
            return false;
        }

        memcpy(base_texture_name_buffer, combined_name + 1, base_len);
        base_texture_name_buffer[base_len] = '\0';

        return true;
    }

    static const char* FindCombinedSampler(dmArray<CombinedSampler>& combined_samplers, const char* name, D3D_SHADER_INPUT_TYPE input_type)
    {
        DM_TRACE_LINE();
        const char* to_test = name;

        // Strip all leading '_'
        while (to_test[0] == '_')
        {
            to_test++;
        }

        char* end_ptr = 0;
        unsigned long id = strtoul(to_test, &end_ptr, 10);
        if (end_ptr == to_test)
        {
            return 0;
        }

        for (int i = 0; i < combined_samplers.Size(); ++i)
        {
            if (id == combined_samplers[i].m_CombinedId)
            {
                if (input_type == D3D_SIT_SAMPLER)
                {
                    return combined_samplers[i].m_SamplerName;
                }
                else if (input_type == D3D_SIT_TEXTURE)
                {
                    return combined_samplers[i].m_ImageName;
                }
            }
        }
        return 0;
    }

    static bool IsHLSLStorageBuffer(D3D_SHADER_INPUT_TYPE input_type)
    {
        switch (input_type)
        {
            case D3D_SIT_STRUCTURED:
            case D3D_SIT_BYTEADDRESS:
            case D3D_SIT_UAV_RWTYPED:
            case D3D_SIT_UAV_RWSTRUCTURED:
            case D3D_SIT_UAV_RWBYTEADDRESS:
            case D3D_SIT_UAV_APPEND_STRUCTURED:
            case D3D_SIT_UAV_CONSUME_STRUCTURED:
            case D3D_SIT_UAV_RWSTRUCTURED_WITH_COUNTER:
                return true;
            default:
                return false;
        }
    }

    static const ShaderResource* FindStorageBufferByBinding(HShaderContext context, uint32_t set, uint32_t binding)
    {
        const ShaderReflection* reflection = GetReflection(context);
        for (uint32_t i = 0; i < reflection->m_StorageBuffers.Size(); ++i)
        {
            const ShaderResource& resource = reflection->m_StorageBuffers[i];
            if (resource.m_Set == set && resource.m_Binding == binding)
            {
                return &resource;
            }
        }
        return 0;
    }

    static void FillResourceEntryArray(HShaderContext context, ID3D12ShaderReflection* hlsl_reflection, D3D12_SHADER_DESC* shaderDesc, dmArray<CombinedSampler>& combined_samplers, dmArray<HLSLResourceMapping>& resource_entries)
    {
        DM_TRACE_LINE();
        char base_texture_name_buffer[1024];

        for (uint32_t i = 0; i < shaderDesc->BoundResources; ++i)
        {
            D3D12_SHADER_INPUT_BIND_DESC bindDesc;
            hlsl_reflection->GetResourceBindingDesc(i, &bindDesc);

            dmhash_t resource_name_hash = dmHashString64(bindDesc.Name);
            memset(&resource_entries[i], 0, sizeof(HLSLResourceMapping));
            // The compile result outlives the DXC reflection object.
            resource_entries[i].m_Name = strdup(bindDesc.Name);
            resource_entries[i].m_NameHash = resource_name_hash;
            resource_entries[i].m_RootParameterIndex = i;
            if (bindDesc.Type == D3D_SIT_TEXTURE)
            {
                resource_entries[i].m_SrvDimension = (uint8_t) bindDesc.Dimension;
                resource_entries[i].m_SrvReturnType = (uint8_t) bindDesc.ReturnType;
            }

            // 1. try to find the resource by name hash
            const ShaderResource* resource = FindShaderResourceUniform(context, resource_name_hash);

            // 2. For samplers and textures, we try to look into the list of "combined" texture samplers.
            //    The combined texture samplers is basically an unwrap of a Sampler2D object into a sampler and a texture object.
            //    We use this information to get the original unwrapped name + resource from the reflection.
            if (!resource)
            {
                if (bindDesc.Type == D3D_SIT_SAMPLER || bindDesc.Type == D3D_SIT_TEXTURE)
                {
                    const char* combined_sampler_name = FindCombinedSampler(combined_samplers, bindDesc.Name, bindDesc.Type);
                    if (combined_sampler_name)
                    {
                        resource = FindShaderResourceUniform(context, dmHashString64(combined_sampler_name));
                    }
                }

                // 2.1 Separated samplers may not be found in the combined samplers array, nor in the general reflection data
                //     So we need to extract the generated base name and check for that instead.
                if (!resource && bindDesc.Type == D3D_SIT_SAMPLER)
                {
                    if (ExtractBaseSamplerName(bindDesc.Name, base_texture_name_buffer, sizeof(base_texture_name_buffer)))
                    {
                        resource = FindShaderResourceUniform(context, dmHashString64(base_texture_name_buffer));
                    }
                }
            }

            // Unnamed GLSL storage-block instances are emitted by SPIRV-Cross with generated
            // HLSL identifiers (for example `_15`). Register space and binding remain stable,
            // so use those as the authoritative fallback instead of the generated name.
            if (!resource && IsHLSLStorageBuffer(bindDesc.Type))
            {
                resource = FindStorageBufferByBinding(context, bindDesc.Space, bindDesc.BindPoint);
            }

            if (resource)
            {
                resource_entries[i].m_ShaderResourceSet = resource->m_Set;
                resource_entries[i].m_ShaderResourceBinding = resource->m_Binding;
            }
            // 3. For compute shaders, we need to deal with this resource separately, since the gl_NumWorkgroups built-in doesn't
            //    exist in HLSL. It will be converted into a cbuffer in hlsl, so we need to keep track of that separately.
            else if (resource_name_hash == HASH_SPIRV_CROSS_NUM_WORKGROUPS)
            {
                resource_entries[i].m_ShaderResourceSet = HLSL_NUM_WORKGROUPS_SET; // note: we set the explicit set decoration in shaderc_spvc.cpp
                resource_entries[i].m_ShaderResourceBinding = bindDesc.BindPoint;
            }
        }
    }

    static void PrintRootSignatureFromReflection(ID3D12ShaderReflection* reflection, D3D12_SHADER_DESC* shaderDesc)
    {
        DM_TRACE_LINE();
        dmLogInfo("Shader has %u bound resources:", shaderDesc->BoundResources);

        for (uint32_t i = 0; i < shaderDesc->BoundResources; ++i)
        {
            D3D12_SHADER_INPUT_BIND_DESC bindDesc;
            reflection->GetResourceBindingDesc(i, &bindDesc);

            const char* typeStr = "";
            switch (bindDesc.Type)
            {
                case D3D_SIT_CBUFFER:
                    typeStr = "CBV";
                    break;
                case D3D_SIT_TBUFFER:
                    typeStr = "TBUFFER";
                    break;
                case D3D_SIT_TEXTURE:
                    typeStr = "SRV (Texture)";
                    break;
                case D3D_SIT_SAMPLER:
                    typeStr = "Sampler";
                    break;
                case D3D_SIT_STRUCTURED:
                    typeStr = "SRV (StructuredBuffer)";
                    break;
                case D3D_SIT_BYTEADDRESS:
                    typeStr = "SRV (ByteAddressBuffer)";
                    break;
                case D3D_SIT_UAV_RWTYPED:
                    typeStr = "UAV";
                    break;
                case D3D_SIT_UAV_RWSTRUCTURED:
                    typeStr = "UAV (RWStructuredBuffer)";
                    break;
                case D3D_SIT_UAV_RWBYTEADDRESS:
                    typeStr = "UAV (RWByteAddressBuffer)";
                    break;
                default:
                    typeStr = "UNDEFINED";
                    break;
            }

            dmLogInfo("  [%u] Name: %-30s Type: %-25s BindPoint: %u  BindCount: %u",
                      i,
                      bindDesc.Name,
                      typeStr,
                      bindDesc.BindPoint,
                      bindDesc.BindCount);
        }

        dmLogInfo("Suggested Root Signature:");
        for (uint32_t i = 0; i < shaderDesc->BoundResources; ++i)
        {
            D3D12_SHADER_INPUT_BIND_DESC bindDesc;
            reflection->GetResourceBindingDesc(i, &bindDesc);

            switch (bindDesc.Type)
            {
                case D3D_SIT_CBUFFER:
                    dmLogInfo("  RootParameter[%u] = CBV(slot = %u)", i, bindDesc.BindPoint);
                    break;
                case D3D_SIT_TEXTURE:
                case D3D_SIT_STRUCTURED:
                case D3D_SIT_BYTEADDRESS:
                    dmLogInfo("  RootParameter[%u] = SRV(slot = %u)", i, bindDesc.BindPoint);
                    break;
                case D3D_SIT_SAMPLER:
                    dmLogInfo("  StaticSampler[%u] = Sampler(slot = %u)", i, bindDesc.BindPoint);
                    break;
                case D3D_SIT_UAV_RWTYPED:
                case D3D_SIT_UAV_RWSTRUCTURED:
                case D3D_SIT_UAV_RWBYTEADDRESS:
                case D3D_SIT_UAV_APPEND_STRUCTURED:
                case D3D_SIT_UAV_CONSUME_STRUCTURED:
                case D3D_SIT_UAV_RWSTRUCTURED_WITH_COUNTER:
                    dmLogInfo("  RootParameter[%u] = UAV(slot = %u)", i, bindDesc.BindPoint);
                    break;
                default:
                    dmLogInfo("  RootParameter[%u] = UnknownType(slot = %u)", i, bindDesc.BindPoint);
                    break;
            }
        }
    }

    static const char* GetRootSignatureVisibility(ShaderStage stage)
    {
        switch (stage)
        {
            case SHADER_STAGE_VERTEX:
                return "SHADER_VISIBILITY_VERTEX";
            case SHADER_STAGE_FRAGMENT:
                return "SHADER_VISIBILITY_PIXEL";
            case SHADER_STAGE_COMPUTE:
                return "SHADER_VISIBILITY_ALL";
            default:
                return "SHADER_VISIBILITY_ALL";
        }
    }

    static const char* GetRootSignatureFlags(ShaderStage stage)
    {
        switch (stage)
        {
            case SHADER_STAGE_VERTEX:
            case SHADER_STAGE_FRAGMENT:
                return "ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT|DENY_HULL_SHADER_ROOT_ACCESS|DENY_DOMAIN_SHADER_ROOT_ACCESS|DENY_GEOMETRY_SHADER_ROOT_ACCESS";
            case SHADER_STAGE_COMPUTE:
                return "DENY_VERTEX_SHADER_ROOT_ACCESS|DENY_HULL_SHADER_ROOT_ACCESS|DENY_DOMAIN_SHADER_ROOT_ACCESS|DENY_GEOMETRY_SHADER_ROOT_ACCESS|DENY_PIXEL_SHADER_ROOT_ACCESS";
            default:
                return "";
        }
    }

    static bool AppendRootSignatureText(char* buffer, uint32_t buffer_size, uint32_t* inout_pos, const char* fmt, ...)
    {
        if (*inout_pos >= buffer_size)
        {
            return false;
        }

        va_list args;
        va_start(args, fmt);
        int written = vsnprintf(buffer + *inout_pos, buffer_size - *inout_pos, fmt, args);
        va_end(args);
        if (written <= 0)
        {
            return false;
        }

        uint32_t next_pos = *inout_pos + (uint32_t)written;
        if (next_pos >= buffer_size)
        {
            return false;
        }

        *inout_pos = next_pos;
        return true;
    }

    static bool CopySerializedRootSignature(const void* blob_data, uint32_t blob_size, dmArray<uint8_t>& out_root_signature)
    {
        if (!blob_data || blob_size == 0)
        {
            return false;
        }

        out_root_signature.SetCapacity(blob_size);
        out_root_signature.SetSize(blob_size);
        memcpy(out_root_signature.Begin(), blob_data, blob_size);
        return true;
    }
    static const char* RootVisibilityToString(RS_SHADER_VISIBILITY visibility)
    {
        switch (visibility)
        {
            case RS_SHADER_VISIBILITY_ALL:
                return "SHADER_VISIBILITY_ALL";
            case RS_SHADER_VISIBILITY_VERTEX:
                return "SHADER_VISIBILITY_VERTEX";
            case RS_SHADER_VISIBILITY_HULL:
                return "SHADER_VISIBILITY_HULL";
            case RS_SHADER_VISIBILITY_DOMAIN:
                return "SHADER_VISIBILITY_DOMAIN";
            case RS_SHADER_VISIBILITY_GEOMETRY:
                return "SHADER_VISIBILITY_GEOMETRY";
            case RS_SHADER_VISIBILITY_PIXEL:
                return "SHADER_VISIBILITY_PIXEL";
            case RS_SHADER_VISIBILITY_AMPLIFICATION:
                return "SHADER_VISIBILITY_AMPLIFICATION";
            case RS_SHADER_VISIBILITY_MESH:
                return "SHADER_VISIBILITY_MESH";
            default:
                return "SHADER_VISIBILITY_ALL";
        }
    }

    static const char* DescriptorRangeToString(const RS_DESCRIPTOR_RANGE& range, char* tmp, uint32_t tmp_len)
    {
        switch (range.m_RangeType)
        {
            case RS_DESCRIPTOR_RANGE_TYPE_CBV:
                dmSnPrintf(tmp, tmp_len, "CBV(b%u,space=%u,numDescriptors=%u,offset=%u)", (uint32_t)range.m_BaseShaderRegister, (uint32_t)range.m_RegisterSpace, range.m_NumDescriptors, range.m_OffsetInDescriptorsFromTableStart);
                return tmp;
            case RS_DESCRIPTOR_RANGE_TYPE_SRV:
                dmSnPrintf(tmp, tmp_len, "SRV(t%u,space=%u,numDescriptors=%u,offset=%u)", (uint32_t)range.m_BaseShaderRegister, (uint32_t)range.m_RegisterSpace, range.m_NumDescriptors, range.m_OffsetInDescriptorsFromTableStart);
                return tmp;
            case RS_DESCRIPTOR_RANGE_TYPE_UAV:
                dmSnPrintf(tmp, tmp_len, "UAV(u%u,space=%u,numDescriptors=%u,offset=%u)", (uint32_t)range.m_BaseShaderRegister, (uint32_t)range.m_RegisterSpace, range.m_NumDescriptors, range.m_OffsetInDescriptorsFromTableStart);
                return tmp;
            case RS_DESCRIPTOR_RANGE_TYPE_SAMPLER:
                dmSnPrintf(tmp, tmp_len, "Sampler(s%u,space=%u,numDescriptors=%u,offset=%u)", (uint32_t)range.m_BaseShaderRegister, (uint32_t)range.m_RegisterSpace, range.m_NumDescriptors, range.m_OffsetInDescriptorsFromTableStart);
                return tmp;
            default:
                dmSnPrintf(tmp, tmp_len, "SRV(t%u,space=%u,numDescriptors=%u,offset=%u)", (uint32_t)range.m_BaseShaderRegister, (uint32_t)range.m_RegisterSpace, range.m_NumDescriptors, range.m_OffsetInDescriptorsFromTableStart);
                return tmp;
        }
    }

    bool RootSignatureBlobToText(const void* blob_data, uint32_t blob_size, dmArray<char>& out_text)
    {
        if (!blob_data || blob_size == 0)
        {
            return false;
        }

        dmArray<uint8_t> serialized_root_signature;
        if (!CopySerializedRootSignature(blob_data, blob_size, serialized_root_signature))
        {
            return false;
        }

        RootSignatureLayout deserializer;
        HRESULT hr = ReadRootSignature(serialized_root_signature.Begin(), serialized_root_signature.Size(), &deserializer);
        if (FAILED(hr))
        {
            return false;
        }

        const RS_ROOT_SIGNATURE_DESC* desc = &deserializer.m_Desc;

        return RootSignatureDescToText(desc, out_text);
    }

    bool RootSignatureDescToText(const RS_ROOT_SIGNATURE_DESC* desc, dmArray<char>& out_text)
    {
        const uint32_t MAX_ROOTSIG_TEXT = 16384;
        out_text.SetCapacity(MAX_ROOTSIG_TEXT);
        out_text.SetSize(MAX_ROOTSIG_TEXT);
        memset(out_text.Begin(), 0, MAX_ROOTSIG_TEXT);

        uint32_t pos = 0;
        bool ok = AppendRootSignatureText(out_text.Begin(), MAX_ROOTSIG_TEXT, &pos, "[RootSignature(\"");

        for (uint32_t i = 0; ok && i < desc->m_NumParameters; ++i)
        {
            const RS_ROOT_PARAMETER& param = desc->m_Parameters[i];
            if (i > 0)
            {
                ok = AppendRootSignatureText(out_text.Begin(), MAX_ROOTSIG_TEXT, &pos, ",");
            }

            const char* visibility = RootVisibilityToString(param.m_ShaderVisibility);
            if (!ok)
            {
                break;
            }

            switch (param.m_ParameterType)
            {
                case RS_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS:
                    ok = AppendRootSignatureText(out_text.Begin(), MAX_ROOTSIG_TEXT, &pos, "RootConstants(num32BitConstants=%u,b%u,space=%u,visibility=%s)", param.m_Constants.m_Num32BitValues, param.m_Constants.m_ShaderRegister, param.m_Constants.m_RegisterSpace, visibility);
                    break;
                case RS_ROOT_PARAMETER_TYPE_CBV:
                    ok = AppendRootSignatureText(out_text.Begin(), MAX_ROOTSIG_TEXT, &pos, "CBV(b%u,space=%u,visibility=%s)", (uint32_t)param.m_Descriptor.m_ShaderRegister, (uint32_t)param.m_Descriptor.m_RegisterSpace, visibility);
                    break;
                case RS_ROOT_PARAMETER_TYPE_SRV:
                    ok = AppendRootSignatureText(out_text.Begin(), MAX_ROOTSIG_TEXT, &pos, "SRV(t%u,space=%u,visibility=%s)", (uint32_t)param.m_Descriptor.m_ShaderRegister, (uint32_t)param.m_Descriptor.m_RegisterSpace, visibility);
                    break;
                case RS_ROOT_PARAMETER_TYPE_UAV:
                    ok = AppendRootSignatureText(out_text.Begin(), MAX_ROOTSIG_TEXT, &pos, "UAV(u%u,space=%u,visibility=%s)", (uint32_t)param.m_Descriptor.m_ShaderRegister, (uint32_t)param.m_Descriptor.m_RegisterSpace, visibility);
                    break;
                case RS_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE:
                {
                    ok = AppendRootSignatureText(out_text.Begin(), MAX_ROOTSIG_TEXT, &pos, "DescriptorTable(");
                    for (uint32_t r = 0; ok && r < param.m_DescriptorTable.m_NumDescriptorRanges; ++r)
                    {
                        if (r > 0)
                        {
                            ok = AppendRootSignatureText(out_text.Begin(), MAX_ROOTSIG_TEXT, &pos, ",");
                        }

                        if (!ok)
                        {
                            break;
                        }

                        char range_tmp[128];
                        const char* range_text = DescriptorRangeToString(param.m_DescriptorTable.m_DescriptorRanges[r], range_tmp, sizeof(range_tmp));
                        ok = AppendRootSignatureText(out_text.Begin(), MAX_ROOTSIG_TEXT, &pos, "%s", range_text);
                    }
                    if (ok)
                    {
                        ok = AppendRootSignatureText(out_text.Begin(), MAX_ROOTSIG_TEXT, &pos, ",visibility=%s)", visibility);
                    }
                    break;
                }
                default:
                    ok = false;
                    break;
            }
        }

        for (uint32_t i = 0; ok && i < desc->m_NumStaticSamplers; ++i)
        {
            const RS_STATIC_SAMPLER_DESC& sampler = desc->m_StaticSamplers[i];
            const char* addresses[] = { "", "TEXTURE_ADDRESS_WRAP", "TEXTURE_ADDRESS_MIRROR", "TEXTURE_ADDRESS_CLAMP", "TEXTURE_ADDRESS_BORDER", "TEXTURE_ADDRESS_MIRROR_ONCE" };
            const char* comparisons[] = { "", "COMPARISON_NEVER", "COMPARISON_LESS", "COMPARISON_EQUAL", "COMPARISON_LESS_EQUAL", "COMPARISON_GREATER", "COMPARISON_NOT_EQUAL", "COMPARISON_GREATER_EQUAL", "COMPARISON_ALWAYS" };
            const char* borders[] = { "STATIC_BORDER_COLOR_TRANSPARENT_BLACK", "STATIC_BORDER_COLOR_OPAQUE_BLACK", "STATIC_BORDER_COLOR_OPAQUE_WHITE" };
            const char* reductions[] = { "", "COMPARISON_", "MINIMUM_", "MAXIMUM_" };
            const char* filters[] = { "MIN_MAG_MIP_POINT", "MIN_MAG_POINT_MIP_LINEAR", "MIN_POINT_MAG_LINEAR_MIP_POINT", "MIN_POINT_MAG_MIP_LINEAR", "MIN_LINEAR_MAG_MIP_POINT", "MIN_LINEAR_MAG_POINT_MIP_LINEAR", "MIN_MAG_LINEAR_MIP_POINT", "MIN_MAG_MIP_LINEAR", "ANISOTROPIC" };
            const uint32_t filter_values[] = { 0, 1, 4, 5, 16, 17, 20, 21, 85 };
            uint32_t filter = 0;
            while (filter < 9 && filter_values[filter] != (sampler.m_Filter & 127))
            {
                ++filter;
            }
            if (filter == 9 || sampler.m_Filter > 511 || sampler.m_AddressU < 1 || sampler.m_AddressU > 5 ||
                sampler.m_AddressV < 1 || sampler.m_AddressV > 5 || sampler.m_AddressW < 1 || sampler.m_AddressW > 5 ||
                sampler.m_ComparisonFunc < 1 || sampler.m_ComparisonFunc > 8 || sampler.m_BorderColor > 2)
            {
                ok = false;
                break;
            }
            if (i || desc->m_NumParameters)
            {
                ok = AppendRootSignatureText(out_text.Begin(), MAX_ROOTSIG_TEXT, &pos, ",");
            }
            if (ok)
            {
                ok = AppendRootSignatureText(out_text.Begin(), MAX_ROOTSIG_TEXT, &pos, "StaticSampler(s%u,space=%u,filter=FILTER_%s%s,addressU=%s,addressV=%s,addressW=%s,mipLODBias=%.17g,maxAnisotropy=%u,comparisonFunc=%s,borderColor=%s,minLOD=%.17g,maxLOD=%.17g,visibility=%s)", sampler.m_ShaderRegister, sampler.m_RegisterSpace, reductions[sampler.m_Filter >> 7], filters[filter], addresses[sampler.m_AddressU], addresses[sampler.m_AddressV], addresses[sampler.m_AddressW], sampler.m_MipLODBias, sampler.m_MaxAnisotropy, comparisons[sampler.m_ComparisonFunc], borders[sampler.m_BorderColor], sampler.m_MinLOD, sampler.m_MaxLOD, RootVisibilityToString(sampler.m_ShaderVisibility));
            }
        }

        if (ok && desc->m_Flags != RS_ROOT_SIGNATURE_FLAG_NONE)
        {
            struct FlagEntry
            {
                RS_ROOT_SIGNATURE_FLAGS m_Flag;
                const char*             m_Name;
            };

            static const FlagEntry kFlagEntries[] = {
                { RS_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT, "ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT" },
                { RS_ROOT_SIGNATURE_FLAG_DENY_VERTEX_SHADER_ROOT_ACCESS, "DENY_VERTEX_SHADER_ROOT_ACCESS" },
                { RS_ROOT_SIGNATURE_FLAG_DENY_HULL_SHADER_ROOT_ACCESS, "DENY_HULL_SHADER_ROOT_ACCESS" },
                { RS_ROOT_SIGNATURE_FLAG_DENY_DOMAIN_SHADER_ROOT_ACCESS, "DENY_DOMAIN_SHADER_ROOT_ACCESS" },
                { RS_ROOT_SIGNATURE_FLAG_DENY_GEOMETRY_SHADER_ROOT_ACCESS, "DENY_GEOMETRY_SHADER_ROOT_ACCESS" },
                { RS_ROOT_SIGNATURE_FLAG_DENY_PIXEL_SHADER_ROOT_ACCESS, "DENY_PIXEL_SHADER_ROOT_ACCESS" },
                { RS_ROOT_SIGNATURE_FLAG_ALLOW_STREAM_OUTPUT, "ALLOW_STREAM_OUTPUT" },
                { RS_ROOT_SIGNATURE_FLAG_LOCAL_ROOT_SIGNATURE, "LOCAL_ROOT_SIGNATURE" },
                { RS_ROOT_SIGNATURE_FLAG_DENY_AMPLIFICATION_SHADER_ROOT_ACCESS, "DENY_AMPLIFICATION_SHADER_ROOT_ACCESS" },
                { RS_ROOT_SIGNATURE_FLAG_DENY_MESH_SHADER_ROOT_ACCESS, "DENY_MESH_SHADER_ROOT_ACCESS" },
                { RS_ROOT_SIGNATURE_FLAG_CBV_SRV_UAV_HEAP_DIRECTLY_INDEXED, "CBV_SRV_UAV_HEAP_DIRECTLY_INDEXED" },
                { RS_ROOT_SIGNATURE_FLAG_SAMPLER_HEAP_DIRECTLY_INDEXED, "SAMPLER_HEAP_DIRECTLY_INDEXED" },
            };

            RS_ROOT_SIGNATURE_FLAGS known_flags = RS_ROOT_SIGNATURE_FLAG_NONE;
            for (uint32_t i = 0; i < (uint32_t)DM_ARRAY_SIZE(kFlagEntries); ++i)
            {
                known_flags = (RS_ROOT_SIGNATURE_FLAGS)(known_flags | kFlagEntries[i].m_Flag);
            }

            if (desc->m_Flags & ~known_flags)
            {
                out_text.SetSize(0);
                return false;
            }
            RS_ROOT_SIGNATURE_FLAGS flags_to_write = (RS_ROOT_SIGNATURE_FLAGS)(desc->m_Flags & known_flags);
            if (flags_to_write != RS_ROOT_SIGNATURE_FLAG_NONE)
            {
                if (desc->m_NumParameters > 0 || desc->m_NumStaticSamplers > 0)
                {
                    ok = AppendRootSignatureText(out_text.Begin(), MAX_ROOTSIG_TEXT, &pos, ",");
                }

                if (ok)
                {
                    ok = AppendRootSignatureText(out_text.Begin(), MAX_ROOTSIG_TEXT, &pos, "RootFlags(");
                }
            }

            bool wrote_flag = false;
            for (uint32_t i = 0; ok && i < (uint32_t)DM_ARRAY_SIZE(kFlagEntries); ++i)
            {
                if ((flags_to_write & kFlagEntries[i].m_Flag) == 0)
                {
                    continue;
                }

                if (wrote_flag)
                {
                    ok = AppendRootSignatureText(out_text.Begin(), MAX_ROOTSIG_TEXT, &pos, "|");
                }

                if (ok)
                {
                    ok = AppendRootSignatureText(out_text.Begin(), MAX_ROOTSIG_TEXT, &pos, "%s", kFlagEntries[i].m_Name);
                }

                wrote_flag = true;
            }

            if (ok && flags_to_write != RS_ROOT_SIGNATURE_FLAG_NONE)
            {
                ok = AppendRootSignatureText(out_text.Begin(), MAX_ROOTSIG_TEXT, &pos, ")");
            }
        }

        if (ok)
        {
            ok = AppendRootSignatureText(out_text.Begin(), MAX_ROOTSIG_TEXT, &pos, "\")]");
        }

        if (ok)
        {
            out_text.SetSize(pos + 1);
        }
        else
        {
            out_text.SetSize(0);
        }

        return ok;
    }

    static void GenerateRootSignatureFromReflection(ID3D12ShaderReflection* reflection, const D3D12_SHADER_DESC* shader_desc, ShaderStage stage, dmArray<char>& buffer)
    {
        DM_TRACE_LINE();
        const uint32_t BUFFER_SIZE = 1024 * 64;
        const char* visibility = GetRootSignatureVisibility(stage);
        const char* root_signature_flags = GetRootSignatureFlags(stage);
        const bool has_root_signature_flags = root_signature_flags[0] != '\0';

        buffer.SetCapacity(BUFFER_SIZE);
        buffer.SetSize(BUFFER_SIZE);

        char* out = buffer.Begin();
        memset(out, 0, BUFFER_SIZE);
        uint32_t pos = 0;
        bool ok = AppendRootSignatureText(out, BUFFER_SIZE, &pos, "[RootSignature(\"");

        uint32_t parameter_count = 0;
        for (uint32_t i = 0; ok && i < shader_desc->BoundResources; ++i)
        {
            D3D12_SHADER_INPUT_BIND_DESC bind_desc;
            reflection->GetResourceBindingDesc(i, &bind_desc);

            const char* parameter_format;
            switch (bind_desc.Type)
            {
                case D3D_SIT_CBUFFER:
                    parameter_format = "CBV(b%u,space=%u,visibility=%s)";
                    break;
                case D3D_SIT_TBUFFER:
                case D3D_SIT_TEXTURE:
                case D3D_SIT_STRUCTURED:
                case D3D_SIT_BYTEADDRESS:
                    parameter_format = "DescriptorTable(SRV(t%u,space=%u,numDescriptors=%u),visibility=%s)";
                    break;
                case D3D_SIT_SAMPLER:
                    parameter_format = "DescriptorTable(Sampler(s%u,space=%u,numDescriptors=%u),visibility=%s)";
                    break;
                case D3D_SIT_UAV_RWTYPED:
                case D3D_SIT_UAV_RWSTRUCTURED:
                case D3D_SIT_UAV_RWBYTEADDRESS:
                case D3D_SIT_UAV_APPEND_STRUCTURED:
                case D3D_SIT_UAV_CONSUME_STRUCTURED:
                case D3D_SIT_UAV_RWSTRUCTURED_WITH_COUNTER:
                    parameter_format = "DescriptorTable(UAV(u%u,space=%u,numDescriptors=%u),visibility=%s)";
                    break;
                default:
                    continue;
            }

            if (parameter_count > 0)
            {
                ok = AppendRootSignatureText(out, BUFFER_SIZE, &pos, ",");
            }
            if (ok)
            {
                if (bind_desc.Type == D3D_SIT_CBUFFER)
                {
                    ok = AppendRootSignatureText(out, BUFFER_SIZE, &pos, parameter_format, bind_desc.BindPoint, bind_desc.Space, visibility);
                }
                else
                {
                    ok = AppendRootSignatureText(out, BUFFER_SIZE, &pos, parameter_format, bind_desc.BindPoint, bind_desc.Space, bind_desc.BindCount, visibility);
                }
                ++parameter_count;
            }
        }

        // Scope the root signature to the shader stages in the pipeline to reduce command processor work.
        if (ok && has_root_signature_flags)
        {
            if (parameter_count > 0)
            {
                ok = AppendRootSignatureText(out, BUFFER_SIZE, &pos, ",");
            }
            if (ok)
            {
                ok = AppendRootSignatureText(out, BUFFER_SIZE, &pos, "RootFlags(%s)", root_signature_flags);
            }
        }

        if (ok)
        {
            ok = AppendRootSignatureText(out, BUFFER_SIZE, &pos, "\")]");
        }

        if (!ok)
        {
            char fallback[512];
            if (has_root_signature_flags)
            {
                dmSnPrintf(fallback, sizeof(fallback), "[RootSignature(\"RootFlags(%s)\")]", root_signature_flags);
            }
            else
            {
                dmStrlCpy(fallback, "[RootSignature(\"\")]", sizeof(fallback));
            }
            uint32_t fallback_len = (uint32_t)strlen(fallback) + 1;
            dmLogError("%s: Root signature text exceeded output buffer. Falling back to minimal root signature text.", __FUNCTION__);
            buffer.SetCapacity(fallback_len);
            buffer.SetSize(fallback_len);
            memcpy(buffer.Begin(), fallback, fallback_len);
            return;
        }

        buffer.SetSize(pos + 1);
    }

    static RS_SHADER_VISIBILITY GetRootVisibility(ShaderStage stage)
    {
        switch (stage)
        {
            case SHADER_STAGE_VERTEX:
                return RS_SHADER_VISIBILITY_VERTEX;
            case SHADER_STAGE_FRAGMENT:
                return RS_SHADER_VISIBILITY_PIXEL;
            case SHADER_STAGE_COMPUTE:
                return RS_SHADER_VISIBILITY_ALL;
            default:
                return RS_SHADER_VISIBILITY_ALL;
        }
    }

    static RS_ROOT_SIGNATURE_FLAGS GetRootFlags(ShaderStage stage)
    {
        switch (stage)
        {
            case SHADER_STAGE_VERTEX:
            case SHADER_STAGE_FRAGMENT:
                return (RS_ROOT_SIGNATURE_FLAGS)(RS_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT |
                                                 RS_ROOT_SIGNATURE_FLAG_DENY_HULL_SHADER_ROOT_ACCESS |
                                                 RS_ROOT_SIGNATURE_FLAG_DENY_DOMAIN_SHADER_ROOT_ACCESS |
                                                 RS_ROOT_SIGNATURE_FLAG_DENY_GEOMETRY_SHADER_ROOT_ACCESS);
            case SHADER_STAGE_COMPUTE:
                return (RS_ROOT_SIGNATURE_FLAGS)(RS_ROOT_SIGNATURE_FLAG_DENY_VERTEX_SHADER_ROOT_ACCESS |
                                                 RS_ROOT_SIGNATURE_FLAG_DENY_HULL_SHADER_ROOT_ACCESS |
                                                 RS_ROOT_SIGNATURE_FLAG_DENY_DOMAIN_SHADER_ROOT_ACCESS |
                                                 RS_ROOT_SIGNATURE_FLAG_DENY_GEOMETRY_SHADER_ROOT_ACCESS |
                                                 RS_ROOT_SIGNATURE_FLAG_DENY_PIXEL_SHADER_ROOT_ACCESS);
            default:
                return RS_ROOT_SIGNATURE_FLAG_NONE;
        }
    }

    static bool IsHLSLShaderResourceView(D3D_SHADER_INPUT_TYPE type)
    {
        return type == D3D_SIT_TBUFFER || type == D3D_SIT_TEXTURE ||
        type == D3D_SIT_STRUCTURED || type == D3D_SIT_BYTEADDRESS;
    }

    static bool IsHLSLUnorderedAccessView(D3D_SHADER_INPUT_TYPE type)
    {
        return type == D3D_SIT_UAV_RWTYPED || type == D3D_SIT_UAV_RWSTRUCTURED ||
        type == D3D_SIT_UAV_RWBYTEADDRESS || type == D3D_SIT_UAV_APPEND_STRUCTURED ||
        type == D3D_SIT_UAV_CONSUME_STRUCTURED || type == D3D_SIT_UAV_RWSTRUCTURED_WITH_COUNTER;
    }

    static bool IsSupportedRootSignatureResourceType(D3D_SHADER_INPUT_TYPE type)
    {
        return type == D3D_SIT_CBUFFER || type == D3D_SIT_SAMPLER ||
        IsHLSLShaderResourceView(type) || IsHLSLUnorderedAccessView(type);
    }

    static bool SerializeRootSignatureFromReflection(ID3D12ShaderReflection* reflection, const D3D12_SHADER_DESC* shader_desc, ShaderStage stage, dmArray<uint8_t>& out_root_signature)
    {
        uint32_t parameter_count = 0;
        for (uint32_t i = 0; i < shader_desc->BoundResources; ++i)
        {
            D3D12_SHADER_INPUT_BIND_DESC bind_desc;
            reflection->GetResourceBindingDesc(i, &bind_desc);
            if (IsSupportedRootSignatureResourceType(bind_desc.Type))
            {
                ++parameter_count;
            }
        }

        dmArray<RS_ROOT_PARAMETER> root_params;
        dmArray<RS_DESCRIPTOR_RANGE> ranges;
        root_params.SetCapacity(parameter_count);
        root_params.SetSize(parameter_count);
        ranges.SetCapacity(parameter_count);
        ranges.SetSize(parameter_count);
        memset(root_params.Begin(), 0, sizeof(RS_ROOT_PARAMETER) * parameter_count);
        memset(ranges.Begin(), 0, sizeof(RS_DESCRIPTOR_RANGE) * parameter_count);

        const RS_SHADER_VISIBILITY visibility = GetRootVisibility(stage);
        uint32_t parameter_index = 0;
        for (uint32_t i = 0; i < shader_desc->BoundResources; ++i)
        {
            D3D12_SHADER_INPUT_BIND_DESC bind_desc;
            reflection->GetResourceBindingDesc(i, &bind_desc);
            if (!IsSupportedRootSignatureResourceType(bind_desc.Type))
            {
                continue;
            }

            RS_ROOT_PARAMETER& param = root_params[parameter_index];
            param.m_ShaderVisibility = visibility;

            switch (bind_desc.Type)
            {
                case D3D_SIT_CBUFFER:
                    param.m_ParameterType = RS_ROOT_PARAMETER_TYPE_CBV;
                    param.m_Descriptor.m_ShaderRegister = bind_desc.BindPoint;
                    param.m_Descriptor.m_RegisterSpace = bind_desc.Space;
                    break;
                case D3D_SIT_TBUFFER:
                case D3D_SIT_TEXTURE:
                case D3D_SIT_STRUCTURED:
                case D3D_SIT_BYTEADDRESS:
                    ranges[parameter_index].m_RangeType = RS_DESCRIPTOR_RANGE_TYPE_SRV;
                    ranges[parameter_index].m_NumDescriptors = bind_desc.BindCount;
                    ranges[parameter_index].m_BaseShaderRegister = bind_desc.BindPoint;
                    ranges[parameter_index].m_RegisterSpace = bind_desc.Space;
                    ranges[parameter_index].m_OffsetInDescriptorsFromTableStart = RS_DESCRIPTOR_RANGE_OFFSET_APPEND;
                    param.m_ParameterType = RS_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
                    param.m_DescriptorTable.m_NumDescriptorRanges = 1;
                    param.m_DescriptorTable.m_DescriptorRanges = &ranges[parameter_index];
                    break;
                case D3D_SIT_SAMPLER:
                    ranges[parameter_index].m_RangeType = RS_DESCRIPTOR_RANGE_TYPE_SAMPLER;
                    ranges[parameter_index].m_NumDescriptors = bind_desc.BindCount;
                    ranges[parameter_index].m_BaseShaderRegister = bind_desc.BindPoint;
                    ranges[parameter_index].m_RegisterSpace = bind_desc.Space;
                    ranges[parameter_index].m_OffsetInDescriptorsFromTableStart = RS_DESCRIPTOR_RANGE_OFFSET_APPEND;
                    param.m_ParameterType = RS_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
                    param.m_DescriptorTable.m_NumDescriptorRanges = 1;
                    param.m_DescriptorTable.m_DescriptorRanges = &ranges[parameter_index];
                    break;
                case D3D_SIT_UAV_RWTYPED:
                case D3D_SIT_UAV_RWSTRUCTURED:
                case D3D_SIT_UAV_RWBYTEADDRESS:
                case D3D_SIT_UAV_APPEND_STRUCTURED:
                case D3D_SIT_UAV_CONSUME_STRUCTURED:
                case D3D_SIT_UAV_RWSTRUCTURED_WITH_COUNTER:
                    ranges[parameter_index].m_RangeType = RS_DESCRIPTOR_RANGE_TYPE_UAV;
                    ranges[parameter_index].m_NumDescriptors = bind_desc.BindCount;
                    ranges[parameter_index].m_BaseShaderRegister = bind_desc.BindPoint;
                    ranges[parameter_index].m_RegisterSpace = bind_desc.Space;
                    ranges[parameter_index].m_OffsetInDescriptorsFromTableStart = RS_DESCRIPTOR_RANGE_OFFSET_APPEND;
                    param.m_ParameterType = RS_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
                    param.m_DescriptorTable.m_NumDescriptorRanges = 1;
                    param.m_DescriptorTable.m_DescriptorRanges = &ranges[parameter_index];
                    break;
                default:
                    break;
            }

            ++parameter_index;
        }

        RS_ROOT_SIGNATURE_DESC desc = {};
        desc.m_NumParameters = parameter_count;
        desc.m_Parameters = parameter_count > 0 ? root_params.Begin() : 0;
        desc.m_NumStaticSamplers = 0;
        desc.m_StaticSamplers = 0;
        desc.m_Flags = GetRootFlags(stage);

        IDxcBlob* signature_blob = 0;
        IDxcBlob* error_blob = 0;
        HRESULT hr = WriteRootSignature(&desc, &signature_blob, &error_blob);
        if (FAILED(hr))
        {
            if (error_blob)
            {
                dmLogError("Failed to serialize generated HLSL root signature: %s", (const char*)error_blob->GetBufferPointer());
                RELEASE_IF_EXISTS(error_blob);
            }
            return false;
        }
        RELEASE_IF_EXISTS(error_blob);

        uint32_t signature_size = (uint32_t)signature_blob->GetBufferSize();
        out_root_signature.SetCapacity(signature_size);
        out_root_signature.SetSize(signature_size);
        memcpy(out_root_signature.Begin(), signature_blob->GetBufferPointer(), signature_size);
        RELEASE_IF_EXISTS(signature_blob);
        return true;
    }

    static bool InjectRootSignatureIntoSource(const char* source, const char* root_signature, dmArray<char>& injected_buffer)
    {
        DM_TRACE_LINE();
        const char* insert_pos = NULL;
        const char* markers[] = {
            "SPIRV_Cross_Output main(", // VS/FS
            "void main("                // Compute
        };

        for (int i = 0; i < DM_ARRAY_SIZE(markers) && !insert_pos; ++i)
        {
            insert_pos = strstr(source, markers[i]);
        }

        if (!insert_pos)
        {
            return false;
        }

        size_t prefix_len = insert_pos - source;
        size_t root_sig_len = strlen(root_signature);
        size_t source_len = strlen(source);

        // estimate: prefix + root + newline + suffix
        size_t total_len = prefix_len + root_sig_len + 1 + (source_len - prefix_len);

        injected_buffer.SetCapacity(total_len);

        char* result = (char*)injected_buffer.Begin();

        // Write prefix
        memcpy(result, source, prefix_len);

        // Insert root signature
        int offset = (int)prefix_len;
        offset += dmSnPrintf(result + offset, total_len - offset, "%s\n", root_signature);

        // Copy the rest of the source
        size_t rest_len = source_len - prefix_len;
        memcpy(result + offset, source + prefix_len, rest_len);
        offset += rest_len;

        injected_buffer.SetCapacity(offset);
        injected_buffer.SetSize(offset);

        return true;
    }

    static bool StripExistingRootSignatureAttributes(const char* source, dmArray<char>& stripped_source, bool* out_stripped_any)
    {
        const char* needle = "[RootSignature(";
        const uint32_t source_len = (uint32_t)strlen(source);

        stripped_source.SetCapacity(source_len + 1);
        stripped_source.SetSize(source_len + 1);

        char* out = stripped_source.Begin();
        uint32_t out_pos = 0;
        const char* cursor = source;
        bool stripped_any = false;

        while (true)
        {
            const char* attr_begin = strstr(cursor, needle);
            if (!attr_begin)
            {
                break;
            }

            const char* attr_end = strstr(attr_begin, ")]");
            if (!attr_end)
            {
                // Malformed attribute; keep source unchanged from this point.
                break;
            }

            uint32_t prefix_len = (uint32_t)(attr_begin - cursor);
            if (out_pos + prefix_len + 1 > source_len + 1)
            {
                return false;
            }

            memcpy(out + out_pos, cursor, prefix_len);
            out_pos += prefix_len;

            cursor = attr_end + 2;
            if (*cursor == '\r')
            {
                ++cursor;
            }
            if (*cursor == '\n')
            {
                ++cursor;
            }

            stripped_any = true;
        }

        uint32_t tail_len = (uint32_t)strlen(cursor);
        if (out_pos + tail_len + 1 > source_len + 1)
        {
            return false;
        }

        memcpy(out + out_pos, cursor, tail_len);
        out_pos += tail_len;
        out[out_pos] = '\0';
        stripped_source.SetSize(out_pos + 1);

        if (out_stripped_any)
        {
            *out_stripped_any = stripped_any;
        }
        return true;
    }

    static bool CompileShaderDXC(const void* source, uint32_t source_size, const char* entry_point, const char* profile, IDxcBlob** out_shader_blob, IDxcBlobUtf8** out_error_blob, ID3D12ShaderReflection** out_reflection, const char* error_prefix)
    {
        HRESULT hr = CompileDXC(source, source_size, entry_point, profile, out_shader_blob, out_error_blob, out_reflection);
        if (FAILED(hr))
        {
            if (*out_error_blob && (*out_error_blob)->GetStringLength())
            {
                dmLogDebug("%s:\n%s", error_prefix, (*out_error_blob)->GetStringPointer());
            }
            else
            {
                dmLogError("%s (HRESULT 0x%08X)", error_prefix, (unsigned int)hr);
            }
            return false;
        }
        // Successful compilation can still return warnings. Do not mistake these
        // for the diagnostic of a later reflection or root-signature failure.
        if (out_error_blob && *out_error_blob)
        {
            (*out_error_blob)->Release();
            *out_error_blob = NULL;
        }
        return true;
    }

#if defined(_WIN32)
    // Launch executables without cmd.exe parsing the arguments or opening the capture file.
    // Only the standard streams for this invocation may be inherited by the compiler.
    static bool RunExternalCompilerWin32(char* command, const char* stdout_path, int* command_result)
    {
        STARTUPINFOEXA startup = {};
        PROCESS_INFORMATION process = {};
        SECURITY_ATTRIBUTES security = { sizeof(security), 0, TRUE };
        HANDLE handles[2] = { INVALID_HANDLE_VALUE, INVALID_HANDLE_VALUE };
        DWORD exit_code = 0;
        bool success = false;

        SIZE_T size = 0;
        InitializeProcThreadAttributeList(0, 1, 0, &size);
        dmArray<uint8_t> storage;
        storage.SetCapacity((uint32_t)size);
        startup.lpAttributeList = (LPPROC_THREAD_ATTRIBUTE_LIST)storage.Begin();
        if (!InitializeProcThreadAttributeList(startup.lpAttributeList, 1, 0, &size))
        {
            dmLogError("Failed to initialize external HLSL compiler attributes (Windows error %lu)", GetLastError());
            return false;
        }

        handles[0] = CreateFileA("NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, &security, OPEN_EXISTING, 0, 0);
        if (handles[0] == INVALID_HANDLE_VALUE)
        {
            dmLogError("Failed to open external HLSL compiler stdin (Windows error %lu)", GetLastError());
            goto cleanup;
        }

        handles[1] = CreateFileA(stdout_path, GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_DELETE, &security, CREATE_ALWAYS, FILE_ATTRIBUTE_TEMPORARY, 0);
        if (handles[1] == INVALID_HANDLE_VALUE)
        {
            dmLogError("Failed to open external HLSL compiler log '%s' (Windows error %lu)", stdout_path, GetLastError());
            goto cleanup;
        }

        startup.StartupInfo.cb = sizeof(startup);
        startup.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
        startup.StartupInfo.hStdInput = handles[0];
        startup.StartupInfo.hStdOutput = handles[1];
        startup.StartupInfo.hStdError = handles[1];
        if (!UpdateProcThreadAttribute(startup.lpAttributeList, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, handles, sizeof(handles), 0, 0) ||
            !CreateProcessA(0, command, 0, 0, TRUE, EXTENDED_STARTUPINFO_PRESENT | CREATE_NO_WINDOW, 0, 0, &startup.StartupInfo, &process))
        {
            dmLogError("Failed to launch external HLSL compiler (Windows error %lu). Command: %s", GetLastError(), command);
            goto cleanup;
        }

        CloseHandle(process.hThread);
        if (WaitForSingleObject(process.hProcess, INFINITE) != WAIT_OBJECT_0 || !GetExitCodeProcess(process.hProcess, &exit_code))
        {
            dmLogError("Failed to get external HLSL compiler exit code (Windows error %lu)", GetLastError());
        }
        else
        {
            *command_result = (int)exit_code;
            success = true;
        }

        CloseHandle(process.hProcess);

    cleanup:
        DeleteProcThreadAttributeList(startup.lpAttributeList);
        for (uint32_t i = 0; i < DM_ARRAY_SIZE(handles); ++i)
        {
            if (handles[i] != INVALID_HANDLE_VALUE)
            {
                CloseHandle(handles[i]);
            }
        }

        return success;
    }

#endif

    static bool CompileShaderToolPath(const ShaderCompilerOptions* options, const dmArray<char>& source, const char* profile, ShaderStage stage, int version, dmArray<uint8_t>& out_blob, dmArray<uint8_t>& diagnostic)
    {
        if (IsNullOrEmpty(options->m_ExternalCompilerPath) || IsNullOrEmpty(options->m_ExternalCompilerArgs))
        {
            dmLogError("External HLSL compile skipped: missing external compiler path/args");
            return false;
        }

        const uint32_t TEMP_PATH_BUFFER_SIZE = 1024;
        const uint32_t COMMAND_BUFFER_SIZE = 65536;
        char input_path[TEMP_PATH_BUFFER_SIZE] = { 0 };
        char output_path[TEMP_PATH_BUFFER_SIZE] = { 0 };
        char stdout_path[TEMP_PATH_BUFFER_SIZE] = { 0 };
        char command[COMMAND_BUFFER_SIZE] = { 0 };
        bool success = false;
        int command_result = 0;
#if defined(_WIN32)
        const char* extension = strrchr(options->m_ExternalCompilerPath, '.');
#endif
        uint32_t output_file_size = 0;

        if (!CreateTempFilePath("dmh", input_path, sizeof(input_path)) ||
            !CreateTempFilePath("dmo", output_path, sizeof(output_path)) ||
            !CreateTempFilePath("dml", stdout_path, sizeof(stdout_path)))
        {
            dmLogError("Failed to allocate temporary files for external HLSL compiler");
            goto cleanup;
        }

        if (!WriteBytesToFile(input_path, source.Begin(), source.Size()))
        {
            dmLogError("Failed to write temporary HLSL source file for external compiler: %s", input_path);
            goto cleanup;
        }

        if (!BuildExternalCompilerCommand(options, input_path, output_path, profile, stage, version, command, sizeof(command)))
        {
            dmLogError("Failed to build external HLSL compiler command");
            goto cleanup;
        }

        dmLogDebug("External HLSL tool command: %s", command);
#if defined(_WIN32)
        if (extension && dmStrCaseCmp(extension, ".exe") == 0)
        {
            if (!RunExternalCompilerWin32(command, stdout_path, &command_result))
            {
                goto cleanup;
            }
        }
        else
#endif
        {
            // Keep the command interpreter for compiler scripts with quoted paths.
            char command_with_redirect[COMMAND_BUFFER_SIZE];
            int written = dmSnPrintf(command_with_redirect, sizeof(command_with_redirect), "call %s > \"%s\" 2>&1", command, stdout_path);
            if (written <= 0 || written >= (int)sizeof(command_with_redirect))
            {
                dmLogError("Failed to build external HLSL compiler command with stdout/stderr capture");
                goto cleanup;
            }

            command_result = system(command_with_redirect);
        }

        if (command_result != 0)
        {
            dmLogError("External HLSL compiler failed with code %d. Command: %s", command_result, command);
            if (!ReadBytesFromFile(stdout_path, diagnostic) || diagnostic.Size() == UINT32_MAX)
            {
                dmLogError("Failed to read external HLSL compiler log '%s'.", stdout_path);
                diagnostic.SetSize(0);
            }
            else if (!diagnostic.Empty())
            {
                diagnostic.OffsetCapacity(1);
                diagnostic.Push(0);
            }

            goto cleanup;
        }

        if (!GetFileSize(output_path, &output_file_size))
        {
            dmLogError("External HLSL output file does not exist or size could not be read: %s", output_path);
            goto cleanup;
        }

        if (!ReadBytesFromFile(output_path, out_blob))
        {
            dmLogError("Failed to read external HLSL compiler output: %s", output_path);
            goto cleanup;
        }
        if (out_blob.Size() == 0)
        {
            dmLogError("External HLSL compiler output was empty. Verify that args write to {output}.");
            goto cleanup;
        }

        success = true;

    cleanup:
        if (input_path[0] != '\0')
        {
            dmSys::Unlink(input_path);
        }
        if (output_path[0] != '\0')
        {
            dmSys::Unlink(output_path);
        }
        if (stdout_path[0] != '\0')
        {
            dmSys::Unlink(stdout_path);
        }

        return success;
    }

    static bool CreateReflectionData(const void* source, uint32_t source_size, const char* entry_point, const char* reflection_profile, IDxcBlob** out_shader_blob, IDxcBlobUtf8** out_error_blob, ID3D12ShaderReflection** out_reflection, D3D12_SHADER_DESC* out_shader_desc)
    {
        if (!CompileShaderDXC(source, source_size, entry_point, reflection_profile, out_shader_blob, out_error_blob, out_reflection, "Shader compile error"))
        {
            return false;
        }

        HRESULT hr = (*out_reflection)->GetDesc(out_shader_desc);
        if (FAILED(hr))
        {
            dmLogError("Failed to get shader description.");
            return false;
        }

        return true;
    }

    static bool CreateRootSignature(const ShaderCompilerOptions* options, const char* source, const char* entry_point, const char* reflection_profile, ShaderStage stage, ID3D12ShaderReflection* reflection, const D3D12_SHADER_DESC* shader_desc, dmArray<char>& inout_binary_source, dmArray<uint8_t>& out_root_signature, IDxcBlob** inout_shader_blob, IDxcBlobUtf8** inout_error_blob)
    {
        dmArray<char> root_signature_text;
        if (!IsNullOrEmpty(options->m_RootSignatureOverride))
        {
            uint32_t override_len = (uint32_t)strlen(options->m_RootSignatureOverride);
            root_signature_text.SetCapacity(override_len + 1);
            root_signature_text.SetSize(override_len + 1);
            memcpy(root_signature_text.Begin(), options->m_RootSignatureOverride, override_len + 1);
            dmLogDebug("Using HLSL root signature override (bytes=%u)", override_len);
        }
        else
        {
            GenerateRootSignatureFromReflection(reflection, shader_desc, stage, root_signature_text);
        }

        dmArray<char> sanitized_source;
        bool stripped_existing_root_signatures = false;
        if (!StripExistingRootSignatureAttributes(source, sanitized_source, &stripped_existing_root_signatures))
        {
            dmLogError("Failed to sanitize existing RootSignature attributes before HLSL injection");
            return false;
        }
        if (stripped_existing_root_signatures)
        {
            dmLogDebug("Removed existing RootSignature attributes before injecting generated root signature");
        }

        const char* source_for_injection = stripped_existing_root_signatures ? sanitized_source.Begin() : source;
        dmArray<char> injected_source;
        if (!InjectRootSignatureIntoSource(source_for_injection, root_signature_text.Begin(), injected_source))
        {
            dmLogError("Failed to inject generated root signature into HLSL source");
            return false;
        }

        inout_binary_source.SetCapacity(injected_source.Size());
        inout_binary_source.SetSize(injected_source.Size());
        memcpy(inout_binary_source.Begin(), injected_source.Begin(), injected_source.Size());

        RELEASE_IF_EXISTS(*inout_shader_blob);
        *inout_shader_blob = NULL;
        RELEASE_IF_EXISTS(*inout_error_blob);
        *inout_error_blob = NULL;

        // Root signature extraction stays in-process so Java/C++ can keep using the same merge path.
        if (!CompileShaderDXC(injected_source.Begin(), injected_source.Size(), entry_point, reflection_profile, inout_shader_blob, inout_error_blob, NULL, "Failed to compile HLSL source with injected root signature"))
        {
            return false;
        }

        if (IsNullOrEmpty(options->m_RootSignatureOverride))
        {
            if (!SerializeRootSignatureFromReflection(reflection, shader_desc, stage, out_root_signature))
            {
                return false;
            }
            return true;
        }

        IDxcBlob* root_signature_blob = NULL;
        HRESULT hr = GetDXCRootSignature(*inout_shader_blob, &root_signature_blob);
        if (FAILED(hr))
        {
            dmLogError("Failed to extract hlsl root signature");
            return false;
        }

        if (!CopySerializedRootSignature(root_signature_blob->GetBufferPointer(), (uint32_t)root_signature_blob->GetBufferSize(), out_root_signature))
        {
            dmLogError("Failed to normalize hlsl root signature");
            RELEASE_IF_EXISTS(root_signature_blob);
            return false;
        }
        RELEASE_IF_EXISTS(root_signature_blob);
        return true;
    }

    static bool DeserializeRootSignature(const dmArray<uint8_t>& data,
                                         RootSignatureLayout& deserializer,
                                         const RS_ROOT_SIGNATURE_DESC** desc)
    {
        HRESULT hr = ReadRootSignature(data.Begin(), data.Size(), &deserializer);
        if (FAILED(hr))
        {
            return false;
        }
        *desc = &deserializer.m_Desc;
        return true;
    }

    // Match reflected registers and spaces to their root parameters. An explicit
    // root-signature override can order bindings differently from DXC reflection.
    static bool AssignRootParameterIndices(ID3D12ShaderReflection* reflection, ShaderStage stage, ShaderCompileResult* result)
    {
        if (result->m_HLSLRootSignature.Empty())
        {
            return true;
        }

        RootSignatureLayout deserializer;
        const RS_ROOT_SIGNATURE_DESC* desc = 0;
        if (!DeserializeRootSignature(result->m_HLSLRootSignature, deserializer, &desc))
        {
            return false;
        }

        for (uint32_t i = 0; i < result->m_HLSLResourceMappings.Size(); ++i)
        {
            D3D12_SHADER_INPUT_BIND_DESC binding;
            if (FAILED(reflection->GetResourceBindingDesc(i, &binding)))
            {
                return false;
            }

            uint32_t root_index = 0;
            for (; root_index < desc->m_NumParameters; ++root_index)
            {
                const RS_ROOT_PARAMETER& param = desc->m_Parameters[root_index];
                if (param.m_ShaderVisibility != RS_SHADER_VISIBILITY_ALL && param.m_ShaderVisibility != GetRootVisibility(stage))
                {
                    continue;
                }
                if (binding.Type == D3D_SIT_CBUFFER && param.m_ParameterType == RS_ROOT_PARAMETER_TYPE_CBV &&
                    param.m_Descriptor.m_ShaderRegister == binding.BindPoint && param.m_Descriptor.m_RegisterSpace == binding.Space)
                {
                    break;
                }

                if (param.m_ParameterType != RS_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE || param.m_DescriptorTable.m_NumDescriptorRanges != 1)
                {
                    continue;
                }
                const RS_DESCRIPTOR_RANGE& range = param.m_DescriptorTable.m_DescriptorRanges[0];
                const bool matching_type =
                (IsHLSLShaderResourceView(binding.Type) && range.m_RangeType == RS_DESCRIPTOR_RANGE_TYPE_SRV) ||
                (binding.Type == D3D_SIT_SAMPLER && range.m_RangeType == RS_DESCRIPTOR_RANGE_TYPE_SAMPLER) ||
                (IsHLSLUnorderedAccessView(binding.Type) && range.m_RangeType == RS_DESCRIPTOR_RANGE_TYPE_UAV) ||
                (binding.Type == D3D_SIT_CBUFFER && range.m_RangeType == RS_DESCRIPTOR_RANGE_TYPE_CBV);
                if (matching_type && range.m_BaseShaderRegister == binding.BindPoint && range.m_RegisterSpace == binding.Space)
                {
                    break;
                }
            }
            if (root_index == desc->m_NumParameters)
            {
                dmLogError("No root parameter for HLSL resource '%s'", binding.Name);
                return false;
            }
            result->m_HLSLResourceMappings[i].m_RootParameterIndex = root_index;
        }
        return true;
    }

    static ShaderCompileResult* CreateHLSLCompileErrorResult(const char* error)
    {
        size_t error_size = strlen(error) + 1;
        ShaderCompileResult* result = (ShaderCompileResult*) malloc(sizeof(ShaderCompileResult) + error_size);
        if (!result)
        {
            return 0;
        }

        memset(result, 0, sizeof(ShaderCompileResult));
        // Keep the diagnostic in the result allocation so FreeShaderCompileResult
        // releases it, independently of the compiler blobs and shader context.
        char* owned_error = (char*) (result + 1);
        memcpy(owned_error, error, error_size);
        result->m_LastError = owned_error;
        result->m_HLSLNumWorkGroupsId = 0xFF;
        return result;
    }

    ShaderCompileResult* CompileRawHLSLToBinary(HShaderContext context, HShaderCompiler compiler, const ShaderCompilerOptions* options, ShaderCompileResult* raw_hlsl)
    {
        DM_TRACE_LINE();
        IDxcBlob* shader_blob = NULL;
        IDxcBlobUtf8* error_blob = NULL;
        ID3D12ShaderReflection* reflection = NULL;
        char* src_data = 0;
        bool success = false;
        ShaderCompileResult* result = 0;
        const char* failure_reason = "Failed to compile or reflect HLSL shader";

        dmArray<uint8_t> external_diagnostic;
        dmArray<uint8_t> output_blob;
        dmArray<uint8_t> root_signature_data;
        dmArray<char> binary_source;
        dmArray<char> prepared_hlsl_source;
        dmArray<CombinedSampler> combined_samplers;

        const int version = options->m_Version;
        if (version < 60)
        {
            failure_reason = "HLSL binary compilation requires shader model 6.0 or newer";
            dmLogError("%s", failure_reason);
            return CreateHLSLCompileErrorResult(failure_reason);
        }

        const bool use_external_compiler = !IsNullOrEmpty(options->m_ExternalCompilerPath) && !IsNullOrEmpty(options->m_ExternalCompilerArgs);
        const char* entry_point = options->m_EntryPoint ? options->m_EntryPoint : "main";

        char profile[32];
        BuildShaderProfile(context->m_Stage, version, profile);

        prepared_hlsl_source.SetCapacity(raw_hlsl->m_Data.Size() + 1);
        prepared_hlsl_source.SetSize(raw_hlsl->m_Data.Size() + 1);
        if (raw_hlsl->m_Data.Size() > 0)
        {
            memcpy(prepared_hlsl_source.Begin(), raw_hlsl->m_Data.Begin(), raw_hlsl->m_Data.Size());
        }
        prepared_hlsl_source.Begin()[raw_hlsl->m_Data.Size()] = '\0';

        const uint32_t prepared_hlsl_source_size = prepared_hlsl_source.Size() > 0 ? prepared_hlsl_source.Size() - 1 : 0;
        D3D12_SHADER_DESC shaderDesc;
        // Step 1: Reflection pass with DXC to build deterministic resource mappings.
        if (!CreateReflectionData(prepared_hlsl_source.Begin(), prepared_hlsl_source_size, entry_point, profile, &shader_blob, &error_blob, &reflection, &shaderDesc))
        {
            // Let shader authors resolve diagnostics in their source instead of
            // rewriting generated loops and retrying compilation. Such rewrites
            // can hide problems with implicit texture derivatives.
            goto cleanup;
        }

#if 0 // DEBUG
        PrintRootSignatureFromReflection(reflection, &shaderDesc);
#endif

        // Explicitly null-terminate the incoming string before source text processing.
        src_data = (char*)malloc(prepared_hlsl_source_size + 1);
        if (!src_data)
        {
            failure_reason = "Out of memory while preparing HLSL source";
            dmLogError("%s", failure_reason);
            goto cleanup;
        }

        memcpy((void*)src_data, prepared_hlsl_source.Begin(), prepared_hlsl_source_size);
        src_data[prepared_hlsl_source_size] = '\0';

        binary_source.SetCapacity(prepared_hlsl_source_size);
        binary_source.SetSize(prepared_hlsl_source_size);
        memcpy(binary_source.Begin(), prepared_hlsl_source.Begin(), prepared_hlsl_source_size);

        // Step 2: Create root signature and inject it into the source for SM6.
        if (!CreateRootSignature(options, src_data, entry_point, profile, context->m_Stage, reflection, &shaderDesc, binary_source, root_signature_data, &shader_blob, &error_blob))
        {
            failure_reason = "Failed to create HLSL root signature";
            goto cleanup;
        }

        // Step 3: Compile final shader blob using the platform toolchain or DXC.
        if (use_external_compiler)
        {
            if (!CompileShaderToolPath(options, binary_source, profile, context->m_Stage, version, output_blob, external_diagnostic))
            {
                failure_reason = external_diagnostic.Empty() ? "External HLSL compiler failed" : (const char*)external_diagnostic.Begin();
                goto cleanup;
            }
        }
        else
        {
            uint32_t shader_size = shader_blob->GetBufferSize();
            output_blob.SetCapacity(shader_size);
            output_blob.SetSize(shader_size);
            memcpy(output_blob.Begin(), shader_blob->GetBufferPointer(), shader_size);
        }

        result = (ShaderCompileResult*)malloc(sizeof(ShaderCompileResult));
        if (!result)
        {
            failure_reason = "Out of memory while allocating shader compile result";
            dmLogError("%s", failure_reason);
            goto cleanup;
        }

        memset(result, 0, sizeof(ShaderCompileResult));

        result->m_Data.SetCapacity(output_blob.Size());
        result->m_Data.SetSize(output_blob.Size());
        if (output_blob.Size() > 0)
        {
            memcpy(result->m_Data.Begin(), output_blob.Begin(), output_blob.Size());
        }

        result->m_HLSLRootSignature.SetCapacity(root_signature_data.Size());
        result->m_HLSLRootSignature.SetSize(root_signature_data.Size());
        if (root_signature_data.Size() > 0)
        {
            memcpy(result->m_HLSLRootSignature.Begin(), root_signature_data.Begin(), root_signature_data.Size());
        }

        result->m_LastError = "";
        result->m_HLSLNumWorkGroupsId = raw_hlsl->m_HLSLNumWorkGroupsId;
        result->m_HLSLResourceMappings.SetCapacity(shaderDesc.BoundResources);
        result->m_HLSLResourceMappings.SetSize(shaderDesc.BoundResources);

        GetCombinedSamplerMapSPIRV(context, (ShaderCompilerSPVC*)compiler, combined_samplers);

        FillResourceEntryArray(context, reflection, &shaderDesc, combined_samplers, result->m_HLSLResourceMappings);
        if (!AssignRootParameterIndices(reflection, context->m_Stage, result))
        {
            failure_reason = "Failed to assign HLSL root parameter indices";
            goto cleanup;
        }

        if (context->m_Stage == SHADER_STAGE_FRAGMENT && FAILED(GetHLSLShaderOutputs(reflection, result->m_HLSLShaderOutputs)))
        {
            failure_reason = "Failed to reflect HLSL pixel shader outputs";
            dmLogError("%s", failure_reason);
            goto cleanup;
        }

        success = true;

    cleanup:
        if (!success)
        {
            if (result)
            {
                FreeShaderCompileResult(result);
            }
            const char* diagnostic = error_blob ? error_blob->GetStringPointer() : 0;
            result = CreateHLSLCompileErrorResult(IsNullOrEmpty(diagnostic) ? failure_reason : diagnostic);
            dmLogError("%s", IsNullOrEmpty(diagnostic) ? failure_reason : diagnostic);
        }
        RELEASE_IF_EXISTS(error_blob);
        RELEASE_IF_EXISTS(shader_blob);
        RELEASE_IF_EXISTS(reflection);
        if (src_data)
        {
            free(src_data);
        }

        return result;
    }

    // Add required flags without changing parameter order or resource bindings.
    // Used when both stages already have the same serialized root signature.
    static HRESULT EnsureRootSignatureFlags(const void* blob_ptr, size_t blob_size, RS_ROOT_SIGNATURE_FLAGS flags_to_or, IDxcBlob** out_blob)
    {
        DM_TRACE_LINE();
        if (!blob_ptr || blob_size == 0 || !out_blob)
        {
            DM_TRACE_LINE();
            return E_INVALIDARG;
        }

        *out_blob = NULL;

        dmArray<uint8_t> serialized_root_signature;
        if (!CopySerializedRootSignature(blob_ptr, (uint32_t)blob_size, serialized_root_signature))
        {
            DM_TRACE_LINE();
            return E_INVALIDARG;
        }

        RootSignatureLayout deserializer;
        HRESULT hr = ReadRootSignature(serialized_root_signature.Begin(), serialized_root_signature.Size(), &deserializer);
        if (FAILED(hr))
        {
            DM_TRACE_LINE();
            dmLogError("Failed to deserialize HLSL root signature while applying flags (HRESULT 0x%08X, bytes=%u)", (uint32_t)hr, serialized_root_signature.Size());
            return hr;
        }

        const RS_ROOT_SIGNATURE_DESC* desc = &deserializer.m_Desc;

        RS_ROOT_SIGNATURE_DESC patched_desc = *desc;
        patched_desc.m_Flags = (RS_ROOT_SIGNATURE_FLAGS)(desc->m_Flags | flags_to_or);

        IDxcBlob* error_blob = NULL;
        hr = WriteRootSignature(&patched_desc, out_blob, &error_blob);
        if (FAILED(hr) && error_blob)
        {
            DM_TRACE_LINE();
            dmLogError("%s", (const char*)error_blob->GetBufferPointer());
        }
        RELEASE_IF_EXISTS(error_blob);

        return hr;
    }

    static bool RootDescriptorRangeEqual(const RS_DESCRIPTOR_RANGE& a, const RS_DESCRIPTOR_RANGE& b)
    {
        return a.m_RangeType == b.m_RangeType &&
        a.m_NumDescriptors == b.m_NumDescriptors &&
        a.m_BaseShaderRegister == b.m_BaseShaderRegister &&
        a.m_RegisterSpace == b.m_RegisterSpace &&
        a.m_OffsetInDescriptorsFromTableStart == b.m_OffsetInDescriptorsFromTableStart;
    }

    static bool RootParameterBindingsEqual(const RS_ROOT_PARAMETER& a, const RS_ROOT_PARAMETER& b)
    {
        if (a.m_ParameterType != b.m_ParameterType)
        {
            return false;
        }

        switch (a.m_ParameterType)
        {
            case RS_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE:
                if (a.m_DescriptorTable.m_NumDescriptorRanges != b.m_DescriptorTable.m_NumDescriptorRanges)
                {
                    return false;
                }
                for (uint32_t i = 0; i < a.m_DescriptorTable.m_NumDescriptorRanges; ++i)
                {
                    if (!RootDescriptorRangeEqual(a.m_DescriptorTable.m_DescriptorRanges[i], b.m_DescriptorTable.m_DescriptorRanges[i]))
                    {
                        return false;
                    }
                }
                return true;
            case RS_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS:
                return a.m_Constants.m_ShaderRegister == b.m_Constants.m_ShaderRegister &&
                a.m_Constants.m_RegisterSpace == b.m_Constants.m_RegisterSpace &&
                a.m_Constants.m_Num32BitValues == b.m_Constants.m_Num32BitValues;
            case RS_ROOT_PARAMETER_TYPE_CBV:
            case RS_ROOT_PARAMETER_TYPE_SRV:
            case RS_ROOT_PARAMETER_TYPE_UAV:
                return a.m_Descriptor.m_ShaderRegister == b.m_Descriptor.m_ShaderRegister &&
                a.m_Descriptor.m_RegisterSpace == b.m_Descriptor.m_RegisterSpace;
            default:
                return false;
        }
    }

    // Resolve each stage's original root parameter to its position in the merged
    // layout. Shared parameters must refer to the same Defold resource; collect
    // all new indices before updating the stages so a failed match leaves them intact.
    static bool RemapRootParameterIndices(ShaderCompileResult* shaders, uint32_t shader_count, const dmArray<uint8_t>& merged_signature)
    {
        RootSignatureLayout merged_deserializer;
        const RS_ROOT_SIGNATURE_DESC* merged_desc = 0;
        if (!DeserializeRootSignature(merged_signature, merged_deserializer, &merged_desc))
        {
            return false;
        }

        uint32_t mapping_count = 0;
        for (uint32_t i = 0; i < shader_count; ++i)
        {
            mapping_count += shaders[i].m_HLSLResourceMappings.Size();
        }
        dmArray<uint32_t> indices;
        indices.SetCapacity(mapping_count);
        dmArray<const HLSLResourceMapping*> owners;
        owners.SetCapacity(merged_desc->m_NumParameters);
        owners.SetSize(merged_desc->m_NumParameters);
        if (!owners.Empty())
        {
            memset(owners.Begin(), 0, owners.Size() * sizeof(owners[0]));
        }

        for (uint32_t i = 0; i < shader_count; ++i)
        {
            if (shaders[i].m_HLSLResourceMappings.Empty())
            {
                continue;
            }
            RootSignatureLayout source_deserializer;
            const RS_ROOT_SIGNATURE_DESC* source_desc = 0;
            if (!DeserializeRootSignature(shaders[i].m_HLSLRootSignature, source_deserializer, &source_desc))
            {
                return false;
            }
            for (uint32_t j = 0; j < shaders[i].m_HLSLResourceMappings.Size(); ++j)
            {
                const HLSLResourceMapping& mapping = shaders[i].m_HLSLResourceMappings[j];
                if (mapping.m_RootParameterIndex >= source_desc->m_NumParameters)
                {
                    return false;
                }
                const RS_ROOT_PARAMETER& source = source_desc->m_Parameters[mapping.m_RootParameterIndex];
                uint32_t root_index = 0;
                for (; root_index < merged_desc->m_NumParameters; ++root_index)
                {
                    const RS_ROOT_PARAMETER& target = merged_desc->m_Parameters[root_index];
                    if (RootParameterBindingsEqual(source, target) &&
                        (target.m_ShaderVisibility == source.m_ShaderVisibility || target.m_ShaderVisibility == RS_SHADER_VISIBILITY_ALL))
                    {
                        break;
                    }
                }
                if (root_index == merged_desc->m_NumParameters)
                {
                    return false;
                }
                const HLSLResourceMapping* owner = owners[root_index];
                if (owner && (owner->m_ShaderResourceSet != mapping.m_ShaderResourceSet || owner->m_ShaderResourceBinding != mapping.m_ShaderResourceBinding))
                {
                    dmLogError("Shared HLSL root parameter %u maps to different shader resources", root_index);
                    return false;
                }
                owners[root_index] = &mapping;
                indices.Push(root_index);
            }
        }

        uint32_t index = 0;
        for (uint32_t i = 0; i < shader_count; ++i)
        {
            for (uint32_t j = 0; j < shaders[i].m_HLSLResourceMappings.Size(); ++j)
            {
                shaders[i].m_HLSLResourceMappings[j].m_RootParameterIndex = indices[index++];
            }
        }
        return true;
    }

    static RS_SHADER_VISIBILITY MergeRootParameterVisibility(RS_SHADER_VISIBILITY a, RS_SHADER_VISIBILITY b)
    {
        return a == b ? a : RS_SHADER_VISIBILITY_ALL;
    }

    static void AddRootParameterDeduplicated(RS_ROOT_PARAMETER* root_params, UINT* root_param_count, const RS_ROOT_PARAMETER& param)
    {
        for (UINT i = 0; i < *root_param_count; ++i)
        {
            if (RootParameterBindingsEqual(root_params[i], param))
            {
                root_params[i].m_ShaderVisibility = MergeRootParameterVisibility(root_params[i].m_ShaderVisibility, param.m_ShaderVisibility);
                return;
            }
        }

        root_params[*root_param_count] = param;
        *root_param_count += 1;
    }

    static bool StaticSamplerDescEqualIgnoringVisibility(const RS_STATIC_SAMPLER_DESC& a, const RS_STATIC_SAMPLER_DESC& b)
    {
        return a.m_Filter == b.m_Filter &&
        a.m_AddressU == b.m_AddressU &&
        a.m_AddressV == b.m_AddressV &&
        a.m_AddressW == b.m_AddressW &&
        a.m_MipLODBias == b.m_MipLODBias &&
        a.m_MaxAnisotropy == b.m_MaxAnisotropy &&
        a.m_ComparisonFunc == b.m_ComparisonFunc &&
        a.m_BorderColor == b.m_BorderColor &&
        a.m_MinLOD == b.m_MinLOD &&
        a.m_MaxLOD == b.m_MaxLOD &&
        a.m_ShaderRegister == b.m_ShaderRegister &&
        a.m_RegisterSpace == b.m_RegisterSpace;
    }

    static void AddStaticSamplerDeduplicated(RS_STATIC_SAMPLER_DESC* static_samplers, UINT* static_sampler_count, const RS_STATIC_SAMPLER_DESC& sampler)
    {
        for (UINT i = 0; i < *static_sampler_count; ++i)
        {
            if (StaticSamplerDescEqualIgnoringVisibility(static_samplers[i], sampler))
            {
                static_samplers[i].m_ShaderVisibility = MergeRootParameterVisibility(static_samplers[i].m_ShaderVisibility, sampler.m_ShaderVisibility);
                return;
            }
        }

        static_samplers[*static_sampler_count] = sampler;
        *static_sampler_count += 1;
    }

    // Combine two stage layouts, deduplicating identical bindings and samplers
    // and widening their visibility when shared. The decoded layouts own the
    // descriptor ranges borrowed by the temporary arrays until serialization ends.
    static HRESULT ConcatenateRootSignatures(const void* blob_a_ptr, size_t blob_a_size, const void* blob_b_ptr, size_t blob_b_size, IDxcBlob** out_merged_blob)
    {
        DM_TRACE_LINE();
        if (!blob_a_ptr || !blob_b_ptr || !out_merged_blob)
        {
            DM_TRACE_LINE();
            return E_INVALIDARG;
        }

        dmArray<uint8_t> root_signature_a;
        dmArray<uint8_t> root_signature_b;
        if (!CopySerializedRootSignature(blob_a_ptr, (uint32_t)blob_a_size, root_signature_a) ||
            !CopySerializedRootSignature(blob_b_ptr, (uint32_t)blob_b_size, root_signature_b))
        {
            DM_TRACE_LINE();
            return E_INVALIDARG;
        }

        RootSignatureLayout deserializer_a;
        RootSignatureLayout deserializer_b;

        DM_TRACE_LINE();
        HRESULT hr = ReadRootSignature(root_signature_a.Begin(), root_signature_a.Size(), &deserializer_a);
        if (FAILED(hr))
        {
            DM_TRACE_LINE();
            dmLogError("Failed to deserialize first HLSL root signature while merging (HRESULT 0x%08X, bytes=%u, prefix=%02X %02X %02X %02X %02X %02X %02X %02X)", (uint32_t)hr, root_signature_a.Size(), root_signature_a.Size() > 0 ? root_signature_a[0] : 0, root_signature_a.Size() > 1 ? root_signature_a[1] : 0, root_signature_a.Size() > 2 ? root_signature_a[2] : 0, root_signature_a.Size() > 3 ? root_signature_a[3] : 0, root_signature_a.Size() > 4 ? root_signature_a[4] : 0, root_signature_a.Size() > 5 ? root_signature_a[5] : 0, root_signature_a.Size() > 6 ? root_signature_a[6] : 0, root_signature_a.Size() > 7 ? root_signature_a[7] : 0);
            return hr;
        }

        DM_TRACE_LINE();
        hr = ReadRootSignature(root_signature_b.Begin(), root_signature_b.Size(), &deserializer_b);
        if (FAILED(hr))
        {
            DM_TRACE_LINE();
            dmLogError("Failed to deserialize second HLSL root signature while merging (HRESULT 0x%08X, bytes=%u, prefix=%02X %02X %02X %02X %02X %02X %02X %02X)", (uint32_t)hr, root_signature_b.Size(), root_signature_b.Size() > 0 ? root_signature_b[0] : 0, root_signature_b.Size() > 1 ? root_signature_b[1] : 0, root_signature_b.Size() > 2 ? root_signature_b[2] : 0, root_signature_b.Size() > 3 ? root_signature_b[3] : 0, root_signature_b.Size() > 4 ? root_signature_b[4] : 0, root_signature_b.Size() > 5 ? root_signature_b[5] : 0, root_signature_b.Size() > 6 ? root_signature_b[6] : 0, root_signature_b.Size() > 7 ? root_signature_b[7] : 0);

            return hr;
        }

        DM_TRACE_LINE();
        const RS_ROOT_SIGNATURE_DESC* desc_a = &deserializer_a.m_Desc;
        const RS_ROOT_SIGNATURE_DESC* desc_b = &deserializer_b.m_Desc;

        // Allocate combined arrays
        UINT total_params = desc_a->m_NumParameters + desc_b->m_NumParameters;
        UINT total_samplers = desc_a->m_NumStaticSamplers + desc_b->m_NumStaticSamplers;

        RS_ROOT_PARAMETER* root_params = (RS_ROOT_PARAMETER*)calloc(total_params, sizeof(RS_ROOT_PARAMETER));
        RS_STATIC_SAMPLER_DESC* static_samplers = NULL;

        if (total_samplers > 0)
        {
            static_samplers = (RS_STATIC_SAMPLER_DESC*)calloc(total_samplers, sizeof(RS_STATIC_SAMPLER_DESC));
        }

        UINT unique_params = 0;
        for (UINT i = 0; i < desc_a->m_NumParameters; ++i)
        {
            AddRootParameterDeduplicated(root_params, &unique_params, desc_a->m_Parameters[i]);
        }
        for (UINT i = 0; i < desc_b->m_NumParameters; ++i)
        {
            AddRootParameterDeduplicated(root_params, &unique_params, desc_b->m_Parameters[i]);
        }

        UINT unique_samplers = 0;
        if (static_samplers)
        {
            for (UINT i = 0; i < desc_a->m_NumStaticSamplers; ++i)
            {
                AddStaticSamplerDeduplicated(static_samplers, &unique_samplers, desc_a->m_StaticSamplers[i]);
            }
            for (UINT i = 0; i < desc_b->m_NumStaticSamplers; ++i)
            {
                AddStaticSamplerDeduplicated(static_samplers, &unique_samplers, desc_b->m_StaticSamplers[i]);
            }
        }

        RS_ROOT_SIGNATURE_DESC merged_desc;
        merged_desc.m_NumParameters = unique_params;
        merged_desc.m_Parameters = root_params;
        merged_desc.m_NumStaticSamplers = unique_samplers;
        merged_desc.m_StaticSamplers = static_samplers;
        const RS_ROOT_SIGNATURE_FLAGS graphics_root_flags =
        (RS_ROOT_SIGNATURE_FLAGS)(RS_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT |
                                  RS_ROOT_SIGNATURE_FLAG_DENY_HULL_SHADER_ROOT_ACCESS |
                                  RS_ROOT_SIGNATURE_FLAG_DENY_DOMAIN_SHADER_ROOT_ACCESS |
                                  RS_ROOT_SIGNATURE_FLAG_DENY_GEOMETRY_SHADER_ROOT_ACCESS);
        merged_desc.m_Flags = (RS_ROOT_SIGNATURE_FLAGS)(graphics_root_flags | ((desc_a->m_Flags | desc_b->m_Flags) & ~0x3eu));

        DM_TRACE_LINE();
        IDxcBlob* error_blob = NULL;
        hr = WriteRootSignature(&merged_desc, out_merged_blob, &error_blob);
        if (FAILED(hr))
        {
            DM_TRACE_LINE();
            dmLogError("Failed to serialize merged HLSL root signature (HRESULT 0x%08X, params %u/%u -> %u, static samplers %u/%u -> %u)", (uint32_t)hr, desc_a->m_NumParameters, desc_b->m_NumParameters, unique_params, desc_a->m_NumStaticSamplers, desc_b->m_NumStaticSamplers, unique_samplers);
            if (error_blob)
            {
                dmLogError("%s", (const char*)error_blob->GetBufferPointer());
            }
        }

        RELEASE_IF_EXISTS(error_blob);

        // Cleanup
        free(root_params);
        if (static_samplers)
        {
            free(static_samplers);
        }

        DM_TRACE_LINE();
        return hr;
    }

    static bool PatchShaderBlobRootSignature(dmArray<uint8_t>& inout_shader_blob, const dmArray<uint8_t>& merged_root_signature, char out_error[256])
    {
        if (inout_shader_blob.Size() == 0)
        {
            dmSnPrintf(out_error, 256, "Shader blob was empty");
            return false;
        }

        if (merged_root_signature.Size() == 0)
        {
            dmSnPrintf(out_error, 256, "Merged root signature was empty");
            return false;
        }

        IDxcBlob* patched_blob = 0;
        HRESULT hr = SetDXCRootSignature(
        inout_shader_blob.Begin(),
        inout_shader_blob.Size(),
        merged_root_signature.Begin(),
        merged_root_signature.Size(),
        &patched_blob);

        if (FAILED(hr))
        {
            dmSnPrintf(out_error, 256, "DXC root signature attachment failed (HRESULT 0x%08X)", (unsigned int)hr);
            return false;
        }

        uint32_t patched_size = patched_blob->GetBufferSize();
        inout_shader_blob.SetCapacity(patched_size);
        inout_shader_blob.SetSize(patched_size);
        memcpy(inout_shader_blob.Begin(), patched_blob->GetBufferPointer(), patched_size);
        RELEASE_IF_EXISTS(patched_blob);
        return true;
    }

    HLSLRootSignature* HLSLMergeRootSignatures(ShaderCompileResult* shaders, uint32_t shaders_size)
    {
        DM_TRACE_LINE();

        HRESULT hr = S_OK;
        const char* _errstring = 0;
        static char merge_error[512];

        HLSLRootSignature* result = new HLSLRootSignature;
        IDxcBlob* merged_signature_blob = 0;

        // Validate inputs and gather pointers to root signature blobs
        if (shaders_size == 0)
        {
            static const char* _err = "No shaders provided for root signature merge";
            _errstring = _err;
            goto cleanup;
        }

        if (shaders_size == 1)
        {
            // Just forward the existing root signature blob
            uint32_t merged_size = shaders[0].m_HLSLRootSignature.Size();
            if (merged_size == 0)
            {
                static const char* _err = "Shader has no HLSL root signature to merge";
                _errstring = _err;
                goto cleanup;
            }

            result->m_HLSLRootSignature.SetCapacity(merged_size);
            result->m_HLSLRootSignature.SetSize(merged_size);
            memcpy(result->m_HLSLRootSignature.Begin(), shaders[0].m_HLSLRootSignature.Begin(), merged_size);
        }
        else if (shaders_size == 2)
        {
            const void* a_ptr = shaders[0].m_HLSLRootSignature.Begin();
            size_t a_sz = shaders[0].m_HLSLRootSignature.Size();
            const void* b_ptr = shaders[1].m_HLSLRootSignature.Begin();
            size_t b_sz = shaders[1].m_HLSLRootSignature.Size();

            if (a_sz == 0 || b_sz == 0)
            {
                static const char* _err = "One or both shaders are missing HLSL root signatures";
                _errstring = _err;
                goto cleanup;
            }

            if (a_sz == b_sz && memcmp(a_ptr, b_ptr, a_sz) == 0)
            {
                // Keep the fast path for equal signatures, but still enforce IA root flag.
                const RS_ROOT_SIGNATURE_FLAGS graphics_root_flags =
                (RS_ROOT_SIGNATURE_FLAGS)(RS_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT |
                                          RS_ROOT_SIGNATURE_FLAG_DENY_HULL_SHADER_ROOT_ACCESS |
                                          RS_ROOT_SIGNATURE_FLAG_DENY_DOMAIN_SHADER_ROOT_ACCESS |
                                          RS_ROOT_SIGNATURE_FLAG_DENY_GEOMETRY_SHADER_ROOT_ACCESS);
                hr = EnsureRootSignatureFlags(a_ptr, a_sz, graphics_root_flags, &merged_signature_blob);
                if (FAILED(hr))
                {
                    dmSnPrintf(merge_error, sizeof(merge_error), "Failed to apply required root signature flags (HRESULT 0x%08X, bytes=%u)", (uint32_t)hr, (uint32_t)a_sz);
                    _errstring = merge_error;
                    goto cleanup;
                }
            }
            else
            {
                hr = ConcatenateRootSignatures(a_ptr, a_sz, b_ptr, b_sz, &merged_signature_blob);
                if (FAILED(hr))
                {
                    dmSnPrintf(merge_error, sizeof(merge_error), "Failed to merge root signatures (HRESULT 0x%08X, bytes=%u/%u)", (uint32_t)hr, (uint32_t)a_sz, (uint32_t)b_sz);
                    _errstring = merge_error;
                    goto cleanup;
                }
            }
        }
        else
        {
            assert(false && "Currently unsupported"); // Implement a more generic merging function
        }

        if (merged_signature_blob)
        {
            uint32_t merged_size = merged_signature_blob->GetBufferSize();
            result->m_HLSLRootSignature.SetCapacity(merged_size);
            result->m_HLSLRootSignature.SetSize(merged_size);
            memcpy(result->m_HLSLRootSignature.Begin(), merged_signature_blob->GetBufferPointer(), merged_size);
        }

        // Remap before replacing the per-stage signatures: resource order is not root order
        // after shared bindings are deduplicated or an overridden signature is used.
        if (!RemapRootParameterIndices(shaders, shaders_size, result->m_HLSLRootSignature))
        {
            _errstring = "Failed to map HLSL resources to the merged root signature";
            goto cleanup;
        }

        // Ensure each compiled shader blob emplaces the same merged root signature.
        // Xbox precompiled shader validation compares runtime root signature to each emplaced shader signature.
        for (uint32_t i = 0; i < shaders_size; ++i)
        {
            uint32_t merged_size = result->m_HLSLRootSignature.Size();
            shaders[i].m_HLSLRootSignature.SetCapacity(merged_size);
            shaders[i].m_HLSLRootSignature.SetSize(merged_size);
            memcpy(shaders[i].m_HLSLRootSignature.Begin(), result->m_HLSLRootSignature.Begin(), merged_size);

            if (shaders[i].m_Data.Size() > 0)
            {
                char patch_error[256];
                if (!PatchShaderBlobRootSignature(shaders[i].m_Data, result->m_HLSLRootSignature, patch_error))
                {
                    dmLogError("%s: Failed to patch shader blob %u with merged root signature: %s", __FUNCTION__, i, patch_error);
                    static const char* _err = "Failed to patch shader blob with merged HLSL root signature";
                    _errstring = _err;
                    goto cleanup;
                }
            }
        }

    cleanup:
        RELEASE_IF_EXISTS(merged_signature_blob);

        result->m_LastError = "";
        if (_errstring)
        {
            dmLogError("%s: %s", __FUNCTION__, _errstring);
            result->m_LastError = _errstring;
        }
        return result;
    }

} // namespace dmShaderc

#undef RELEASE_IF_EXISTS
