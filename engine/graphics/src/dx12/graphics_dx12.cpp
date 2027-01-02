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

#include <string.h>
#include <assert.h>
#include <stdlib.h>
#include <stdint.h>

#if defined(DM_PLATFORM_XBOX)
    #include "graphics_dx12_xbox.h"
#else
    #include <d3d12.h>
    #include <d3dx12.h> // Optional, for helpers
    #include <dxgi1_6.h>
    #include <d3d12shader.h>
    #include <D3DCompiler.h>
#endif

#include <dmsdk/dlib/vmath.h>

#include <dlib/array.h>
#include <dlib/dstrings.h>
#include <dlib/log.h>
#include <dlib/math.h>
#include <dlib/profile.h>

#include <platform/window.hpp>

#include "../graphics_private.h"
#include "../graphics_native.h"
#include "../graphics_adapter.h"

#include "graphics_dx12_private.h"
#include "graphics_dx12_storage_buffer.h"

DM_PROPERTY_EXTERN(rmtp_DrawCalls);
DM_PROPERTY_EXTERN(rmtp_DispatchCalls);

namespace dmGraphics
{
    static const D3D12_RESOURCE_STATES DM_DX12_RESOURCE_STATE_BUFFER_READ = D3D12_RESOURCE_STATE_VERTEX_AND_CONSTANT_BUFFER | D3D12_RESOURCE_STATE_INDEX_BUFFER;

    // Per-frame persistently-mapped upload ring size. Bump this if the ring starts falling
    // back to one-shot upload heaps (visible in RenderDoc as `Buffer Upload Resource Heap`).
    static const uint32_t DX12_UPLOAD_RING_INITIAL_SIZE  = 8 * 1024 * 1024;
    static const dmhash_t HASH_SPIRV_Cross_NumWorkgroups = dmHashString64("SPIRV_Cross_NumWorkgroups");

    static GraphicsAdapterFunctionTable DX12RegisterFunctionTable();
    bool                                DX12IsSupported();
    static HContext                     DX12GetContext();
    static bool                         DX12Initialize(HContext);

    static GraphicsAdapter g_dx12_adapter(ADAPTER_FAMILY_DIRECTX);
    DX12Context* g_DX12Context = 0x0;

    DM_REGISTER_GRAPHICS_ADAPTER(GraphicsAdapterDX12, &g_dx12_adapter, DX12IsSupported, DX12RegisterFunctionTable, DX12GetContext, ADAPTER_FAMILY_PRIORITY_DIRECTX);

    static void DX12DeleteTexture(HContext context, HTexture texture);
    static void DX12DeleteProgram(HContext context, HProgram program);
    static bool EndRenderPass(DX12Context* context);
    static void ResetRenderTargetScissor(DX12Context* context, DX12RenderTarget* rt);
    static void BeginRenderPass(DX12Context* context, HRenderTarget render_target);

    // Resolve SRV/UAV/sampler tables independently of reflection ordering.
    static void BuildRootParameters(DX12ShaderProgram* program, const uint8_t* data, uint32_t size)
    {
        program->m_RootParameters.SetSize(0);
        ID3D12VersionedRootSignatureDeserializer* deserializer = 0;

        if (FAILED(D3D12CreateVersionedRootSignatureDeserializer(data, size, DM_IID_PPV_ARGS(&deserializer)))) 
        {
            return;
        }

        const D3D12_VERSIONED_ROOT_SIGNATURE_DESC* desc = 0;
        if (SUCCEEDED(deserializer->GetRootSignatureDescAtVersion(D3D_ROOT_SIGNATURE_VERSION_1_0, &desc)))
        {
            program->m_RootParameters.EnsureSize(desc->Desc_1_0.NumParameters);
            for (uint32_t i = 0; i < desc->Desc_1_0.NumParameters; ++i)
            {
                const D3D12_ROOT_PARAMETER& parameter = desc->Desc_1_0.pParameters[i];
                DX12RootParameter& root = program->m_RootParameters[i];
                root.m_Type = ROOT_CBV;
                root.m_SingleDescriptor = false;
                if (parameter.ParameterType == D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE && parameter.DescriptorTable.NumDescriptorRanges)
                {
                    const D3D12_DESCRIPTOR_RANGE& range = parameter.DescriptorTable.pDescriptorRanges[0];
                    root.m_Type = range.RangeType == D3D12_DESCRIPTOR_RANGE_TYPE_SAMPLER ? ROOT_SAMPLER : range.RangeType == D3D12_DESCRIPTOR_RANGE_TYPE_UAV ? ROOT_TEXTURE_UAV : ROOT_TEXTURE_SRV;
                    root.m_SingleDescriptor = parameter.DescriptorTable.NumDescriptorRanges == 1 && range.NumDescriptors == 1 &&
                                              (range.OffsetInDescriptorsFromTableStart == 0 || range.OffsetInDescriptorsFromTableStart == D3D12_DESCRIPTOR_RANGE_OFFSET_APPEND);
                }
            }
        }
        deserializer->Release();
    }

    static DXGI_FORMAT GetDXGIFormatFromTextureFormat(TextureFormat format)
    {
        switch (format)
        {
            case TEXTURE_FORMAT_LUMINANCE:               return DXGI_FORMAT_R8_UNORM;
            case TEXTURE_FORMAT_LUMINANCE_ALPHA:         return DXGI_FORMAT_R8G8_UNORM;
            case TEXTURE_FORMAT_RGB:                     return DXGI_FORMAT_R8G8B8A8_UNORM; // No native RGB8
            case TEXTURE_FORMAT_RGBA:                    return DXGI_FORMAT_R8G8B8A8_UNORM;
            case TEXTURE_FORMAT_RGB_16BPP:               return DXGI_FORMAT_B5G6R5_UNORM;
            case TEXTURE_FORMAT_RGBA_16BPP:              return DXGI_FORMAT_B5G5R5A1_UNORM;
            case TEXTURE_FORMAT_DEPTH:                   return DXGI_FORMAT_D32_FLOAT;
            case TEXTURE_FORMAT_STENCIL:                 return DXGI_FORMAT_D24_UNORM_S8_UINT;

            // Compressed formats
            case TEXTURE_FORMAT_RGB_PVRTC_2BPPV1:        return DXGI_FORMAT_UNKNOWN; // Not supported in DX
            case TEXTURE_FORMAT_RGB_PVRTC_4BPPV1:        return DXGI_FORMAT_UNKNOWN;
            case TEXTURE_FORMAT_RGBA_PVRTC_2BPPV1:       return DXGI_FORMAT_UNKNOWN;
            case TEXTURE_FORMAT_RGBA_PVRTC_4BPPV1:       return DXGI_FORMAT_UNKNOWN;
            case TEXTURE_FORMAT_RGB_ETC1:                return DXGI_FORMAT_UNKNOWN;
            case TEXTURE_FORMAT_R_ETC2:                  return DXGI_FORMAT_UNKNOWN;
            case TEXTURE_FORMAT_RG_ETC2:                 return DXGI_FORMAT_UNKNOWN;
            case TEXTURE_FORMAT_RGBA_ETC2:               return DXGI_FORMAT_UNKNOWN;
            case TEXTURE_FORMAT_RGBA_ASTC_4X4:           return DXGI_FORMAT_UNKNOWN;

            case TEXTURE_FORMAT_RGB_BC1:                 return DXGI_FORMAT_BC1_UNORM;
            case TEXTURE_FORMAT_RGBA_BC3:                return DXGI_FORMAT_BC3_UNORM;
            case TEXTURE_FORMAT_R_BC4:                   return DXGI_FORMAT_BC4_UNORM; // Or BC4_SNORM
            case TEXTURE_FORMAT_RG_BC5:                  return DXGI_FORMAT_BC5_UNORM; // Or BC5_SNORM
            case TEXTURE_FORMAT_RGBA_BC7:                return DXGI_FORMAT_BC7_UNORM;

            // Floating-point formats
            case TEXTURE_FORMAT_RGB16F:                  return DXGI_FORMAT_R16G16B16A16_FLOAT; // No native RGB16F
            case TEXTURE_FORMAT_RGB32F:                  return DXGI_FORMAT_R32G32B32_FLOAT;
            case TEXTURE_FORMAT_RGBA16F:                 return DXGI_FORMAT_R16G16B16A16_FLOAT;
            case TEXTURE_FORMAT_RGBA32F:                 return DXGI_FORMAT_R32G32B32A32_FLOAT;
            case TEXTURE_FORMAT_R16F:                    return DXGI_FORMAT_R16_FLOAT;
            case TEXTURE_FORMAT_RG16F:                   return DXGI_FORMAT_R16G16_FLOAT;
            case TEXTURE_FORMAT_R32F:                    return DXGI_FORMAT_R32_FLOAT;
            case TEXTURE_FORMAT_RG32F:                   return DXGI_FORMAT_R32G32_FLOAT;

            // Integer formats
            case TEXTURE_FORMAT_RGBA32UI:                return DXGI_FORMAT_R32G32B32A32_UINT;
            case TEXTURE_FORMAT_BGRA8U:                  return DXGI_FORMAT_B8G8R8A8_UNORM;
            case TEXTURE_FORMAT_R32UI:                   return DXGI_FORMAT_R32_UINT;
        }

        return DXGI_FORMAT_UNKNOWN;
    }

    static DXGI_FORMAT GetDXGIDepthStencilResourceFormat(DXGI_FORMAT format)
    {
        switch (format)
        {
            case DXGI_FORMAT_D32_FLOAT:
                return DXGI_FORMAT_R32_TYPELESS;
            case DXGI_FORMAT_D24_UNORM_S8_UINT:
                return DXGI_FORMAT_R24G8_TYPELESS;
            default: return format;
        }
    }

    static DXGI_FORMAT GetDXGIShaderResourceViewFormat(DXGI_FORMAT format)
    {
        switch (format)
        {
            case DXGI_FORMAT_R32_TYPELESS:
            case DXGI_FORMAT_D32_FLOAT:
                return DXGI_FORMAT_R32_FLOAT;
            case DXGI_FORMAT_R24G8_TYPELESS:
            case DXGI_FORMAT_D24_UNORM_S8_UINT:
                return DXGI_FORMAT_R24_UNORM_X8_TYPELESS;
            default:
                return format;
        }
    }

    static TextureFormat GetTextureStorageFormat(TextureFormat format, bool color_attachment)
    {
        switch (format)
        {
            case TEXTURE_FORMAT_RGB:
            {
                return TEXTURE_FORMAT_RGBA;
            }
            case TEXTURE_FORMAT_RGB16F:
            {
                return TEXTURE_FORMAT_RGBA16F;
            }
            case TEXTURE_FORMAT_LUMINANCE:
            case TEXTURE_FORMAT_LUMINANCE_ALPHA:
            {
                return color_attachment ? TEXTURE_FORMAT_RGBA : format;
            }
            case TEXTURE_FORMAT_R16F:
            case TEXTURE_FORMAT_RG16F:
            {
                return color_attachment ? TEXTURE_FORMAT_RGBA16F : format;
            }
            case TEXTURE_FORMAT_R32F:
            case TEXTURE_FORMAT_RG32F:
            case TEXTURE_FORMAT_RGB32F:
            {
                return color_attachment ? TEXTURE_FORMAT_RGBA32F : format;
            }
            default:
            {
                return format;
            }
        }
    }

    static DXGI_FORMAT GetDXGIRenderTargetFormatFromTextureFormat(TextureFormat format)
    {
        return GetDXGIFormatFromTextureFormat(GetTextureStorageFormat(format, true));
    }

    void SetupSupportedTextureFormats(DX12Context* context)
    {
        context->m_BaseContext.m_TextureFormatSupport = 0;
        const TextureFormat formats[] = {
            TEXTURE_FORMAT_LUMINANCE,
            TEXTURE_FORMAT_LUMINANCE_ALPHA,
            TEXTURE_FORMAT_RGB,
            TEXTURE_FORMAT_RGBA,
            TEXTURE_FORMAT_RGB_16BPP,
            TEXTURE_FORMAT_RGBA_16BPP,
            TEXTURE_FORMAT_RGB16F,
            TEXTURE_FORMAT_RGB32F,
            TEXTURE_FORMAT_RGBA16F,
            TEXTURE_FORMAT_RGBA32F,
            TEXTURE_FORMAT_R16F,
            TEXTURE_FORMAT_RG16F,
            TEXTURE_FORMAT_R32F,
            TEXTURE_FORMAT_RG32F,
            TEXTURE_FORMAT_RGBA32UI,
            TEXTURE_FORMAT_R32UI,
            TEXTURE_FORMAT_BGRA8U,
            TEXTURE_FORMAT_RGB_BC1,
            TEXTURE_FORMAT_RGBA_BC3,
            TEXTURE_FORMAT_R_BC4,
            TEXTURE_FORMAT_RG_BC5,
            TEXTURE_FORMAT_RGBA_BC7
        };

        for (uint32_t i = 0; i < DM_ARRAY_SIZE(formats); ++i)
        {
            D3D12_FEATURE_DATA_FORMAT_SUPPORT query = {};
            query.Format = GetDXGIFormatFromTextureFormat(formats[i]);

            // Integer textures support shader loads without filtered sampling.
            const bool is_integer = formats[i] == TEXTURE_FORMAT_R32UI || formats[i] == TEXTURE_FORMAT_RGBA32UI;
            const UINT shader_access = is_integer ? D3D12_FORMAT_SUPPORT1_SHADER_LOAD : D3D12_FORMAT_SUPPORT1_SHADER_SAMPLE;
            const UINT required = D3D12_FORMAT_SUPPORT1_TEXTURE2D | shader_access;

            if (SUCCEEDED(context->m_Device->CheckFeatureSupport(D3D12_FEATURE_FORMAT_SUPPORT, &query, sizeof(query))) &&
                (query.Support1 & required) == required)
            {
                context->m_BaseContext.m_TextureFormatSupport |= 1ULL << formats[i];
            }
        }
    }

    static DXGI_FORMAT GetDXGIFormatFromShaderOutput(const ShaderDesc::HLSLShaderOutput& output)
    {
        switch (output.m_ComponentType)
        {
            case ShaderDesc::HLSLShaderOutput::COMPONENT_TYPE_FLOAT32:
                switch (output.m_ComponentCount)
                {
                    case 1:
                        return DXGI_FORMAT_R32_FLOAT;
                    case 2:
                        return DXGI_FORMAT_R32G32_FLOAT;
                    case 3:
                    case 4:
                        return DXGI_FORMAT_R32G32B32A32_FLOAT;
                    default:
                        break;
                }
                break;

            case ShaderDesc::HLSLShaderOutput::COMPONENT_TYPE_UINT32:
                switch (output.m_ComponentCount)
                {
                    case 1:
                        return DXGI_FORMAT_R32_UINT;
                    case 2:
                        return DXGI_FORMAT_R32G32_UINT;
                    case 3:
                    case 4:
                        return DXGI_FORMAT_R32G32B32A32_UINT;
                    default:
                        break;
                }
                break;

            case ShaderDesc::HLSLShaderOutput::COMPONENT_TYPE_SINT32:
                switch (output.m_ComponentCount)
                {
                    case 1:
                        return DXGI_FORMAT_R32_SINT;
                    case 2:
                        return DXGI_FORMAT_R32G32_SINT;
                    case 3:
                    case 4:
                        return DXGI_FORMAT_R32G32B32A32_SINT;
                    default:
                        break;
                }
                break;

            default:
                break;
        }

        return DXGI_FORMAT_R8G8B8A8_UNORM;
    }

    // Cache the compiler's output signature when loading the program. No shader
    // compiler or bytecode reflection is needed while creating pipelines.
    static void SetPixelShaderOutputFormats(DX12ShaderProgram* program, const ShaderDesc::Shader* shader)
    {
        for (uint32_t i = 0; i < shader->m_HlslShaderOutputs.m_Count; ++i)
        {
            const ShaderDesc::HLSLShaderOutput& output = shader->m_HlslShaderOutputs[i];
            const uint32_t slot = output.m_Location;
            if (slot >= DM_ARRAY_SIZE(program->m_PixelShaderOutputFormats))
            {
                continue;
            }
            program->m_PixelShaderOutputFormats[slot] = GetDXGIFormatFromShaderOutput(output);
            program->m_PixelShaderOutputCount = dmMath::Max(program->m_PixelShaderOutputCount, slot + 1);
        }
    }

    static bool MultiSamplingCountSupported(ID3D12Device* device, DXGI_FORMAT format, uint32_t requested_count)
    {
        if (format == DXGI_FORMAT_UNKNOWN)
        {
            return true; // No attachment of this kind.
        }

        D3D12_FEATURE_DATA_MULTISAMPLE_QUALITY_LEVELS query = {};
        query.Format           = format;
        query.SampleCount      = requested_count;
        query.Flags            = D3D12_MULTISAMPLE_QUALITY_LEVELS_FLAG_NONE;
        query.NumQualityLevels = 0;

        HRESULT hr = device->CheckFeatureSupport(D3D12_FEATURE_MULTISAMPLE_QUALITY_LEVELS, &query, sizeof(query));
        return SUCCEEDED(hr) && query.NumQualityLevels > 0;
    }

    static bool FormatSupportsBlend(ID3D12Device* device, DXGI_FORMAT format)
    {
        D3D12_FEATURE_DATA_FORMAT_SUPPORT query = {};
        query.Format = format;
        HRESULT hr = device->CheckFeatureSupport(D3D12_FEATURE_FORMAT_SUPPORT, &query, sizeof(query));
        return SUCCEEDED(hr) && (query.Support1 & D3D12_FORMAT_SUPPORT1_BLENDABLE) != 0;
    }

    static uint8_t GetRenderTargetWriteMask(DXGI_FORMAT format, uint8_t write_color_mask)
    {
        switch (format)
        {
            case DXGI_FORMAT_R8_UNORM:
            case DXGI_FORMAT_R8_SNORM:
            case DXGI_FORMAT_R8_UINT:
            case DXGI_FORMAT_R8_SINT:
            case DXGI_FORMAT_R16_UNORM:
            case DXGI_FORMAT_R16_SNORM:
            case DXGI_FORMAT_R16_FLOAT:
            case DXGI_FORMAT_R16_UINT:
            case DXGI_FORMAT_R16_SINT:
            case DXGI_FORMAT_R32_FLOAT:
            case DXGI_FORMAT_R32_UINT:
            case DXGI_FORMAT_R32_SINT:
                return write_color_mask & D3D12_COLOR_WRITE_ENABLE_RED;

            case DXGI_FORMAT_R8G8_UNORM:
            case DXGI_FORMAT_R8G8_SNORM:
            case DXGI_FORMAT_R8G8_UINT:
            case DXGI_FORMAT_R8G8_SINT:
            case DXGI_FORMAT_R16G16_UNORM:
            case DXGI_FORMAT_R16G16_SNORM:
            case DXGI_FORMAT_R16G16_FLOAT:
            case DXGI_FORMAT_R16G16_UINT:
            case DXGI_FORMAT_R16G16_SINT:
            case DXGI_FORMAT_R32G32_FLOAT:
            case DXGI_FORMAT_R32G32_UINT:
            case DXGI_FORMAT_R32G32_SINT:
                return write_color_mask & (D3D12_COLOR_WRITE_ENABLE_RED | D3D12_COLOR_WRITE_ENABLE_GREEN);

            case DXGI_FORMAT_R32G32B32_FLOAT:
            case DXGI_FORMAT_R32G32B32_UINT:
            case DXGI_FORMAT_R32G32B32_SINT:
            case DXGI_FORMAT_B5G6R5_UNORM:
                return write_color_mask & (D3D12_COLOR_WRITE_ENABLE_RED | D3D12_COLOR_WRITE_ENABLE_GREEN | D3D12_COLOR_WRITE_ENABLE_BLUE);

            default:
                return write_color_mask;
        }
    }

    static bool MultiSamplingCountSupported(ID3D12Device* device, DXGI_FORMAT color_format, DXGI_FORMAT depth_format, uint32_t requested_count)
    {
        return MultiSamplingCountSupported(device, color_format, requested_count) &&
            MultiSamplingCountSupported(device, depth_format, requested_count);
    }

    static uint32_t GetClosestMultiSamplingCount(ID3D12Device* device, DXGI_FORMAT color_format, DXGI_FORMAT depth_format, uint32_t requested_count)
    {
        if (MultiSamplingCountSupported(device, color_format, depth_format, requested_count))
            return requested_count;

        // Same sample counts as vulkan
        static const uint32_t sample_counts[] = { 64, 32, 16, 8, 4, 2, 1 };

        for (uint32_t i=0; i < DM_ARRAY_SIZE(sample_counts); i++)
        {
            if (sample_counts[i] > requested_count)
                continue;

            if (MultiSamplingCountSupported(device, color_format, depth_format, sample_counts[i]))
            {
                return sample_counts[i];
            }
        }

        return 1;
    }

    static void InitializeFrameDepthStencil(DX12Context* context, uint32_t frame_index, DXGI_FORMAT depth_format, const TextureCreationParams& params)
    {
        DX12FrameResource& frame = context->m_FrameResources[frame_index];
        if (!frame.m_TextureDepthStencil)
        {
            frame.m_TextureDepthStencil = NewTexture((HContext) context, params);
        }

        DX12Texture* texture = GetAssetFromContainer<DX12Texture>(context->m_BaseContext.m_AssetHandleContainer, frame.m_TextureDepthStencil);
        texture->m_Base.m_Width  = context->m_BackBufferWidth;
        texture->m_Base.m_Height = context->m_BackBufferHeight;

        // Create the depth/stencil attachment(s)
        D3D12_RESOURCE_DESC depth_desc = {};
        depth_desc.Dimension           = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
        depth_desc.Width               = context->m_BackBufferWidth;
        depth_desc.Height              = context->m_BackBufferHeight;
        depth_desc.DepthOrArraySize    = 1;
        depth_desc.MipLevels           = 1;
        depth_desc.Format              = depth_format;
        depth_desc.SampleDesc.Count    = context->m_MSAASampleCount;
        depth_desc.SampleDesc.Quality  = 0;
        depth_desc.Layout              = D3D12_TEXTURE_LAYOUT_UNKNOWN;
        depth_desc.Flags               = D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL;

        D3D12_CLEAR_VALUE depth_clear    = {};
        depth_clear.Format               = depth_format;
        depth_clear.DepthStencil.Depth   = 1.0f;
        depth_clear.DepthStencil.Stencil = 0;

        CD3DX12_HEAP_PROPERTIES heap_properties(D3D12_HEAP_TYPE_DEFAULT);
        HRESULT hr = context->m_Device->CreateCommittedResource(
            &heap_properties,
            D3D12_HEAP_FLAG_NONE,
            &depth_desc,
            D3D12_RESOURCE_STATE_DEPTH_WRITE,
            &depth_clear,
            DM_IID_PPV_ARGS(&texture->m_Resource)
            );
        CHECK_HR_ERROR(hr);
        InitializeTextureResourceStates(context->m_Device, texture, D3D12_RESOURCE_STATE_DEPTH_WRITE);

        // Create depth stencil view
        CD3DX12_CPU_DESCRIPTOR_HANDLE dsv_handle(context->m_DsvDescriptorHeap->GetCPUDescriptorHandleForHeapStart(), frame_index, context->m_DsvDescriptorSize);

        D3D12_DEPTH_STENCIL_VIEW_DESC dsv_desc = {};
        dsv_desc.Format                        = depth_format;
        dsv_desc.ViewDimension                 = (context->m_MSAASampleCount > 1) ? D3D12_DSV_DIMENSION_TEXTURE2DMS : D3D12_DSV_DIMENSION_TEXTURE2D;
        dsv_desc.Flags                         = D3D12_DSV_FLAG_NONE;

        context->m_Device->CreateDepthStencilView(texture->m_Resource, &dsv_desc, dsv_handle);
    }

    static void InitializeFrameBuffers(HContext _context, DXGI_FORMAT color_format, DXGI_FORMAT depth_format)
    {
        DX12Context* context = (DX12Context*) _context;

        uint32_t window_width = context->m_BackBufferWidth;
        uint32_t window_height = context->m_BackBufferHeight;

        TextureCreationParams texture_create_params;
        texture_create_params.m_Width          = window_width;
        texture_create_params.m_Height         = window_height;
        texture_create_params.m_OriginalWidth  = window_width;
        texture_create_params.m_OriginalHeight = window_height;

        // get a handle to the first descriptor in the descriptor heap. a handle is basically a pointer,
        // but we cannot literally use it like a c++ pointer.
        CD3DX12_CPU_DESCRIPTOR_HANDLE rtv_handle(context->m_RtvDescriptorHeap->GetCPUDescriptorHandleForHeapStart());

        for (int i = 0; i < MAX_FRAMEBUFFERS; i++)
        {
            if (!context->m_FrameResources[i].m_TextureColor)
                context->m_FrameResources[i].m_TextureColor = NewTexture(_context, texture_create_params);

            DX12Texture* texture_color = GetAssetFromContainer<DX12Texture>(context->m_BaseContext.m_AssetHandleContainer, context->m_FrameResources[i].m_TextureColor);

            texture_color->m_Base.m_Width  = window_width;
            texture_color->m_Base.m_Height = window_height;
            HRESULT hr = S_OK;

// TODO: clean up this somehow
#if !defined(DM_PLATFORM_XBOX)
            // first we get the n'th buffer in the swap chain and store it in the n'th
            // position of our ID3D12Resource array
            hr = context->m_SwapChain->GetBuffer(i, DM_IID_PPV_ARGS(&texture_color->m_Resource));
            CHECK_HR_ERROR(hr);
#else
            texture_color->m_Resource = context->m_FrameResources[i].m_RenderTarget.m_Resource;
            texture_color->m_Resource->AddRef();
#endif
            InitializeTextureResourceStates(context->m_Device, texture_color, D3D12_RESOURCE_STATE_PRESENT);

            // we "create" a render target view which binds the swap chain buffer (ID3D12Resource[n]) to the rtv handle
            context->m_Device->CreateRenderTargetView(texture_color->m_Resource, NULL, rtv_handle);
            rtv_handle.Offset(1, context->m_RtvDescriptorSize);


            // If the project is using multisampling, we need to create a secondary RT that we render into.
            // This will later be resolved into the swap chain RT before presenting (via EndRenderPass).
            if (context->m_MSAASampleCount > 1)
            {
                D3D12_RESOURCE_DESC msaa_desc = {};
                msaa_desc.Dimension           = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
                msaa_desc.Width               = window_width;
                msaa_desc.Height              = window_height;
                msaa_desc.DepthOrArraySize    = 1;
                msaa_desc.MipLevels           = 1;
                msaa_desc.Format              = color_format;
                msaa_desc.SampleDesc.Count    = context->m_MSAASampleCount;
                msaa_desc.SampleDesc.Quality  = 0;
                msaa_desc.Layout              = D3D12_TEXTURE_LAYOUT_UNKNOWN;
                msaa_desc.Flags               = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;

                D3D12_CLEAR_VALUE clear_value = {};
                clear_value.Format            = color_format;
                clear_value.Color[0]          = 0.0f;
                clear_value.Color[1]          = 0.0f;
                clear_value.Color[2]          = 0.0f;
                clear_value.Color[3]          = 1.0f;

                hr = context->m_Device->CreateCommittedResource(
                    &CD3DX12_HEAP_PROPERTIES(D3D12_HEAP_TYPE_DEFAULT),
                    D3D12_HEAP_FLAG_NONE,
                    &msaa_desc,
                    D3D12_RESOURCE_STATE_RENDER_TARGET,
                    &clear_value,
                    DM_IID_PPV_ARGS(&context->m_FrameResources[i].m_MsaaRenderTarget)
                );
                CHECK_HR_ERROR(hr);

                context->m_Device->CreateRenderTargetView(context->m_FrameResources[i].m_MsaaRenderTarget, NULL, rtv_handle);
                rtv_handle.Offset(1, context->m_RtvDescriptorSize);
            }

            if (depth_format != DXGI_FORMAT_UNKNOWN)
            {
                InitializeFrameDepthStencil(context, i, depth_format, texture_create_params);
            }

            // Resize preserves allocator/fence/descriptor pages for each frame slot.
            if (context->m_FrameResources[i].m_CommandAllocator)
                continue;
            // Create the rest of the per-frame resources
            hr = context->m_Device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, DM_IID_PPV_ARGS(&context->m_FrameResources[i].m_CommandAllocator));
            CHECK_HR_ERROR(hr);

            // Create the frame fence that will be signaled when we can render to this frame
            hr = context->m_Device->CreateFence(0, D3D12_FENCE_FLAG_NONE, DM_IID_PPV_ARGS(&context->m_FrameResources[i].m_Fence));
            CHECK_HR_ERROR(hr);

            context->m_FrameResources[i].m_FenceValue = RENDER_CONTEXT_STATE_FREE;
            context->m_FrameResources[i].m_ScratchBuffer.Initialize(context, i);
            context->m_FrameResources[i].m_UploadRing.Initialize(context, DX12_UPLOAD_RING_INITIAL_SIZE);
        }
    }

    static void ReleasePendingReadback(DX12Context* context)
    {
        if (context->m_PendingReadback)
        {
            context->m_PendingReadback->Release();
            context->m_PendingReadback = 0;
        }

        if (context->m_PendingReadbackAllocator)
        {
            context->m_PendingReadbackAllocator->Release();
            context->m_PendingReadbackAllocator = 0;
        }
    }

    bool WaitForDX12Idle(DX12Context* context)
    {
        DX12FrameResource& frame = context->m_FrameResources[context->m_CurrentFrameIndex];
        if (!context->m_CommandQueue || !frame.m_Fence)
        {
            return false;
        }

        // Consume the value reserved at BeginFrame and leave a new one for Flip.
        const uint64_t value = frame.m_FenceValue + (context->m_FrameBegun ? 0 : 1);
        HRESULT hr = context->m_CommandQueue->Signal(frame.m_Fence, value);
        if (FAILED(hr))
        {
            OUTPUT_HRESULT(hr);
            return false;
        }

        ++frame.m_FenceValue;

        if (!WaitForDX12Fence(frame.m_Fence, value))
        {
            return false;
        }

        ReleasePendingReadback(context);
        return true;
    }

    static bool FlushDX12Commands(DX12Context* context, bool resume_pass)
    {
        const bool recording = context->m_FrameBegun;
        if (recording)
        {
            resume_pass = resume_pass || EndRenderPass(context);
            HRESULT hr = context->m_CommandList->Close();
            if (FAILED(hr))
            {
                OUTPUT_HRESULT(hr);
                return false;
            }

            ID3D12CommandList* lists[] = { context->m_CommandList };
            context->m_CommandQueue->ExecuteCommandLists(1, lists);
        }

        const bool idle = WaitForDX12Idle(context);
        if (idle)
        {
            // Resource replacement after this flush must not hit descriptors for old native views.
            for (uint32_t i = 0; i < MAX_FRAMEBUFFERS; ++i)
            {
                context->m_FrameResources[i].m_ScratchBuffer.Reset(context);
            }
        }

        if (recording)
        {
            DX12FrameResource& frame = context->m_FrameResources[context->m_CurrentFrameIndex];
            // A list can resume recording immediately. Its allocator can only be recycled after the wait.
            HRESULT hr = idle ? frame.m_CommandAllocator->Reset() : S_OK;
            if (SUCCEEDED(hr))
            {
                hr = context->m_CommandList->Reset(frame.m_CommandAllocator, NULL);
            }

            if (FAILED(hr))
            {
                OUTPUT_HRESULT(hr);
                return false;
            }

            memset(&context->m_DrawState, 0, sizeof(context->m_DrawState));
            frame.m_ScratchBuffer.m_BoundPool = ~0u;
            context->m_ViewportChanged = 1;
            if (resume_pass)
            {
                BeginRenderPass(context, context->m_CurrentRenderTarget);
            }
        }

        return idle;
    }

    void ResizeSwapChain(DX12Context* context, uint32_t width, uint32_t height)
    {
#if !defined(DM_PLATFORM_XBOX)
        if (!context->m_SwapChain || !width || !height ||
            (width == context->m_BackBufferWidth && height == context->m_BackBufferHeight))
            return;

        if (!FlushDX12Commands(context, false))
        {
            return;
        }

        if (context->m_FrameBegun)
        {
            // Flush restored the old targets; discard that empty recording before releasing them.
            context->m_CommandList->Close();
            // BeginFrame reserved a fence value for this slot. Resize may select a different
            // slot for Flip, so complete the old reservation now that its GPU work is idle.
            DX12FrameResource& previous = context->m_FrameResources[context->m_CurrentFrameIndex];
            HRESULT hr = previous.m_Fence->Signal(previous.m_FenceValue);
            CHECK_HR_ERROR(hr);
        }

        for (uint32_t i = 0; i < MAX_FRAMEBUFFERS; ++i)
        {
            DX12FrameResource& frame = context->m_FrameResources[i];
            DX12Texture* color = GetAssetFromContainer<DX12Texture>(context->m_BaseContext.m_AssetHandleContainer, frame.m_TextureColor);
            DX12Texture* depth = GetAssetFromContainer<DX12Texture>(context->m_BaseContext.m_AssetHandleContainer, frame.m_TextureDepthStencil);
            if (color && color->m_Resource)
            {
                color->m_Resource->Release();
                color->m_Resource = 0;
            }
            if (depth && depth->m_Resource)
            {
                depth->m_Resource->Release();
                depth->m_Resource = 0;
            }
            if (frame.m_RenderTarget.m_Resource)
            {
                frame.m_RenderTarget.m_Resource->Release();
                frame.m_RenderTarget.m_Resource = 0;
            }
            if (frame.m_MsaaRenderTarget)
            {
                frame.m_MsaaRenderTarget->Release();
                frame.m_MsaaRenderTarget = 0;
            }
            FlushResourcesToDestroy(frame);
        }

        HRESULT hr = context->m_SwapChain->ResizeBuffers(MAX_FRAMEBUFFERS, width, height, DX12GetBackBufferFormat(),
            context->m_AllowTearing ? DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING : 0);
        if (FAILED(hr))
        {
            // Reacquire the original buffers so a failed resize leaves a usable frame.
            OUTPUT_HRESULT(hr);
        }
        else
        {
            context->m_BackBufferWidth = width;
            context->m_BackBufferHeight = height;
        }

        DX12RenderTarget* main_rt = GetAssetFromContainer<DX12RenderTarget>(context->m_BaseContext.m_AssetHandleContainer, context->m_MainRenderTarget);
        InitializeFrameBuffers((HContext) context, DX12GetBackBufferFormat(), main_rt->m_DsvFormat);
        context->m_CurrentFrameIndex = context->m_SwapChain->GetCurrentBackBufferIndex();
        RenderTarget* main = &main_rt->m_Base;
        main->m_TextureColor[0] = context->m_FrameResources[context->m_CurrentFrameIndex].m_TextureColor;
        main->m_TextureDepthStencil = context->m_FrameResources[context->m_CurrentFrameIndex].m_TextureDepthStencil;
        main->m_IsBound = 0;
        ResetRenderTargetScissor(context, main_rt);

        if (context->m_FrameBegun)
        {
            // Resume with the dimensions of the buffers acquired after ResizeBuffers.
            context->m_BaseContext.m_AcquiredBackbufferWidth = context->m_BackBufferWidth;
            context->m_BaseContext.m_AcquiredBackbufferHeight = context->m_BackBufferHeight;
            DX12FrameResource& frame = context->m_FrameResources[context->m_CurrentFrameIndex];
            ++frame.m_FenceValue;
            frame.m_CommandAllocator->Reset();
            context->m_CommandList->Reset(frame.m_CommandAllocator, NULL);
            memset(&context->m_DrawState, 0, sizeof(context->m_DrawState));
            frame.m_ScratchBuffer.m_BoundPool = ~0u;
            RenderTarget* current = GetAssetFromContainer<RenderTarget>(context->m_BaseContext.m_AssetHandleContainer, context->m_CurrentRenderTarget);
            if (current)
                current->m_IsBound = 0;
            BeginRenderPass(context, context->m_CurrentRenderTarget);
        }
        context->m_ViewportChanged = 1;
#endif
    }

    static void CreateDescriptorHeaps(DX12Context* context)
    {
        // this heap is a render target view heap; MSAA uses an extra RTV per framebuffer.
        D3D12_DESCRIPTOR_HEAP_DESC rt_view_heap_desc = {};
        rt_view_heap_desc.NumDescriptors             = MAX_FRAMEBUFFERS * (context->m_MSAASampleCount > 1 ? 2 : 1);
        rt_view_heap_desc.Type                       = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
        rt_view_heap_desc.Flags                      = D3D12_DESCRIPTOR_HEAP_FLAG_NONE;

        HRESULT hr = context->m_Device->CreateDescriptorHeap(&rt_view_heap_desc, DM_IID_PPV_ARGS(&context->m_RtvDescriptorHeap));
        CHECK_HR_ERROR(hr);

        context->m_RtvDescriptorSize = context->m_Device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);

        if (context->m_BaseContext.m_DisableDepthStencil)
        {
            return;
        }

        // Depth/stencil heap
        D3D12_DESCRIPTOR_HEAP_DESC dsv_heap_desc = {};
        dsv_heap_desc.NumDescriptors             = MAX_FRAMEBUFFERS;
        dsv_heap_desc.Type                       = D3D12_DESCRIPTOR_HEAP_TYPE_DSV;
        dsv_heap_desc.Flags                      = D3D12_DESCRIPTOR_HEAP_FLAG_NONE;

        hr = context->m_Device->CreateDescriptorHeap(&dsv_heap_desc, DM_IID_PPV_ARGS(&context->m_DsvDescriptorHeap));
        CHECK_HR_ERROR(hr);

        context->m_DsvDescriptorSize = context->m_Device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_DSV);
    }

    // Resolve the capability before the renderer chooses GPU batches. Once an
    // indirect draw is queued the CPU has no packed instance data to fall back to.
    void SetupIndirectDraw(DX12Context* context)
    {
        D3D12_INDIRECT_ARGUMENT_DESC argument = {};
        argument.Type = D3D12_INDIRECT_ARGUMENT_TYPE_DRAW_INDEXED;
        D3D12_COMMAND_SIGNATURE_DESC signature = {};
        signature.ByteStride = sizeof(D3D12_DRAW_INDEXED_ARGUMENTS);
        signature.NumArgumentDescs = 1;
        signature.pArgumentDescs = &argument;
        HRESULT hr = context->m_Device->CreateCommandSignature(&signature, NULL, DM_IID_PPV_ARGS(&context->m_DrawIndexedSignature));
        if (FAILED(hr))
        {
            dmLogWarning("Failed to create the DX12 indexed draw signature: HRESULT 0x%08x. Using direct draws.", (unsigned int)hr);
            return;
        }

        SetContextFeatureSupported(&context->m_BaseContext, CONTEXT_FEATURE_INDIRECT_DRAW);
    }

    static bool DX12Initialize(HContext _context)
    {
        DX12Context* context = (DX12Context*)_context;

        assert(context->m_Device != 0); // Needs m_Device to be created first
        // setup swap chain etc
        if (!DX12NativeInitialize(context))
        {
            return false;
        }

        DXGI_FORMAT color_format = DXGI_FORMAT_R8G8B8A8_UNORM;
        DXGI_FORMAT depth_format = context->m_BaseContext.m_DisableDepthStencil ? DXGI_FORMAT_UNKNOWN : DXGI_FORMAT_D24_UNORM_S8_UINT;

        context->m_MSAASampleCount = GetClosestMultiSamplingCount(context->m_Device, color_format, depth_format, dmPlatform::GetWindowStateParam(context->m_BaseContext.m_Window, WINDOW_STATE_SAMPLE_COUNT));

        SetupSupportedTextureFormats(context);
        SetupIndirectDraw(context);

        CreateDescriptorHeaps(context);

        context->m_BackBufferWidth = dmPlatform::GetWindowWidth(context->m_BaseContext.m_Window);
        context->m_BackBufferHeight = dmPlatform::GetWindowHeight(context->m_BaseContext.m_Window);
        InitializeFrameBuffers(_context, color_format, depth_format);

        {
            DX12RenderTarget* main_rt = GetAssetFromContainer<DX12RenderTarget>(context->m_BaseContext.m_AssetHandleContainer, context->m_MainRenderTarget);
            assert(main_rt);
            main_rt->m_DsvFormat = depth_format;

            // An empty scissor is valid draw state. Set the default here and on resize, never when resuming a pass.
            const D3D12_RECT bounds = { 0, 0, (LONG) context->m_BackBufferWidth, (LONG) context->m_BackBufferHeight };
            main_rt->m_Scissor = bounds;
        }

        context->m_FenceEvent = CreateEventEx(nullptr, nullptr, 0, EVENT_MODIFY_STATE | SYNCHRONIZE);
        if (!context->m_FenceEvent)
        {
            dmLogFatal("Unable to create fence event");
            return false;
        }

        // command buffer / command list
        // TODO: We should create one of these for every thread we have that are recording commands
        HRESULT hr = context->m_Device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, context->m_FrameResources[0].m_CommandAllocator, NULL, DM_IID_PPV_ARGS(&context->m_CommandList));
        CHECK_HR_ERROR(hr);

        context->m_CommandList->Close();

        context->m_PipelineState = GetDefaultPipelineState();

        CreateTextureSampler(context, TEXTURE_FILTER_LINEAR, TEXTURE_FILTER_LINEAR, TEXTURE_WRAP_REPEAT, TEXTURE_WRAP_REPEAT, TEXTURE_WRAP_REPEAT, 1, 1.0f);
        context->m_FallbackSamplerIndex = CreateTextureSampler(context, TEXTURE_FILTER_NEAREST, TEXTURE_FILTER_NEAREST,
            TEXTURE_WRAP_CLAMP_TO_EDGE, TEXTURE_WRAP_CLAMP_TO_EDGE, TEXTURE_WRAP_CLAMP_TO_EDGE, 1, 1.0f);

        // Populate the shared GraphicsContextLimits.
        // D3D12 doesn't expose all of these as a single struct â€” many of the
        // values below are documented Feature Level 11_0+ / Resource Binding
        // Tier guarantees rather than driver-queried numbers.
        {
            GraphicsContextLimits& limits = context->m_BaseContext.m_Limits;

            // Query device options once â€” used for binding tier and resource tier below.
            D3D12_FEATURE_DATA_D3D12_OPTIONS options = {};
            context->m_Device->CheckFeatureSupport(D3D12_FEATURE_D3D12_OPTIONS, &options, sizeof(options));

            limits.m_MaxTextureSize2D               = D3D12_REQ_TEXTURE2D_U_OR_V_DIMENSION;     // 16384 on FL 11_0+
            limits.m_MaxTextureSize3D               = D3D12_REQ_TEXTURE3D_U_V_OR_W_DIMENSION;   // 2048
            limits.m_MaxTextureSizeCube             = D3D12_REQ_TEXTURECUBE_DIMENSION;          // 16384
            limits.m_MaxTextureArrayLayers          = D3D12_REQ_TEXTURE2D_ARRAY_AXIS_DIMENSION; // 2048
            limits.m_MaxFramebufferWidth            = D3D12_REQ_TEXTURE2D_U_OR_V_DIMENSION;
            limits.m_MaxFramebufferHeight           = D3D12_REQ_TEXTURE2D_U_OR_V_DIMENSION;
            limits.m_MaxColorAttachments            = MAX_BUFFER_COLOR_ATTACHMENTS;
            limits.m_MaxSamplersPerStage            = dmMath::Min(16u, (uint32_t) DM_MAX_TEXTURE_UNITS);
            limits.m_MaxTexturesPerStage            = DM_MAX_TEXTURE_UNITS;
            limits.m_MaxVertexAttributes            = D3D12_VS_INPUT_REGISTER_COUNT;
            limits.m_MaxVertexBuffers               = MAX_VERTEX_BUFFERS;
            limits.m_MaxComputeWorkgroupSizeX       = D3D12_CS_THREAD_GROUP_MAX_X;
            limits.m_MaxComputeWorkgroupSizeY       = D3D12_CS_THREAD_GROUP_MAX_Y;
            limits.m_MaxComputeWorkgroupSizeZ       = D3D12_CS_THREAD_GROUP_MAX_Z;
            limits.m_MaxComputeWorkgroupInvocations = D3D12_CS_THREAD_GROUP_MAX_THREADS_PER_GROUP;
            limits.m_MaxComputeSharedMemorySize     = D3D12_CS_TGSM_REGISTER_COUNT * sizeof(uint32_t); // 32 KiB
            // Eight writable UAV slots are guaranteed at the minimum D3D12 feature level.
            // Read-only storage buffers use SRVs, but the public limit must cover both access modes.
            limits.m_MaxStorageBuffersPerStage      = 8;

            // CBV bind range is always 64 KiB (hardware-fixed).
            limits.m_MaxUniformBufferRange = (uint64_t) D3D12_REQ_CONSTANT_BUFFER_ELEMENT_COUNT * 16; // 64 KiB

            // Storage buffer range scales with D3D12_RESOURCE_HEAP_TIER.
            // Tier 1 supports 128 MiB; Tier 2+ supports resources up to 2 GiB.
            limits.m_MaxStorageBufferRange = options.ResourceHeapTier >= D3D12_RESOURCE_HEAP_TIER_2
                ? 1ull << 31 : 128ull * 1024 * 1024;
        }

        // Adapter API version â€” report the highest D3D feature level as major.minor.
        {
            static const D3D_FEATURE_LEVEL levels_to_check[] = {
#if defined(D3D_FEATURE_LEVEL_12_2)
                D3D_FEATURE_LEVEL_12_2,
#endif
                D3D_FEATURE_LEVEL_12_1,
                D3D_FEATURE_LEVEL_12_0,
                D3D_FEATURE_LEVEL_11_1,
                D3D_FEATURE_LEVEL_11_0,
            };

            D3D12_FEATURE_DATA_FEATURE_LEVELS feature_levels = {};
            feature_levels.NumFeatureLevels = sizeof(levels_to_check) / sizeof(levels_to_check[0]);
            feature_levels.pFeatureLevelsRequested = levels_to_check;

            D3D_FEATURE_LEVEL max_level = D3D_FEATURE_LEVEL_11_0;
            if (SUCCEEDED(context->m_Device->CheckFeatureSupport(D3D12_FEATURE_FEATURE_LEVELS, &feature_levels, sizeof(feature_levels))))
            {
                max_level = feature_levels.MaxSupportedFeatureLevel;
            }

            context->m_BaseContext.m_AdapterVersionMajor = (uint16_t) ((max_level >> 12) & 0xF);
            context->m_BaseContext.m_AdapterVersionMinor = (uint16_t) ((max_level >>  8) & 0xF);
        }

        if (context->m_BaseContext.m_PrintDeviceInfo)
        {
            dmLogInfo("Device: DirectX 12");
        }

        return true;
    }

    void SyncronizeFrame(DX12Context* context)
    {
        DX12FrameResource& current_frame_resource = context->m_FrameResources[context->m_CurrentFrameIndex];

        // if the current fence value is still less than "fenceValue", then we know the GPU has not finished executing
        // the command queue since it has not reached the "commandQueue->Signal(fence, fenceValue)" command

        HRESULT hr = S_OK;

        if (current_frame_resource.m_Fence->GetCompletedValue() < current_frame_resource.m_FenceValue)
        {
            // we have the fence create an event which is signaled once the fence's current value is "fenceValue"
            hr = current_frame_resource.m_Fence->SetEventOnCompletion(current_frame_resource.m_FenceValue, context->m_FenceEvent);
            CHECK_HR_ERROR(hr);

            // We will wait until the fence has triggered the event that it's current value has reached "fenceValue". once it's value
            // has reached "fenceValue", we know the command queue has finished executing
            WaitForSingleObject(context->m_FenceEvent, INFINITE);
        }

        // increment fenceValue for next frame
        current_frame_resource.m_FenceValue++;
        assert(dmPlatform::GetWindowStateParam(context->m_BaseContext.m_Window, WINDOW_STATE_OPENED));
    }

    static HContext DX12NewContext(const ContextParams& params)
    {
        if (!g_DX12Context)
        {
            DX12Context* context = DX12NativeCreate(params);
            if (!context)
            {
                return 0;
            }

            context->m_BaseContext.m_DisableDepthStencil = params.m_DisableDepthStencil;
            assert(dmPlatform::GetWindowStateParam(context->m_BaseContext.m_Window, WINDOW_STATE_OPENED));

            if (!DX12Initialize((HContext) context))
            {
                DeleteContext((HContext) context);
                return 0;
            }

            return (HContext) context;
        }
        return 0x0;
    }

    static HContext DX12GetContext()
    {
        return (HContext) g_DX12Context;
    }

    static void DX12DeleteContext(HContext _context)
    {
        assert(_context);
        if (_context)
        {
            DX12NativeDestroy((DX12Context*) _context);
            g_DX12Context = 0x0;
        }
    }

    static void CreateRootSignature(DX12Context* context, CD3DX12_ROOT_SIGNATURE_DESC* desc, DX12ShaderProgram* program)
    {
        ID3DBlob* signature;
        ID3DBlob* error;
        HRESULT hr = D3D12SerializeRootSignature(desc, D3D_ROOT_SIGNATURE_VERSION_1, &signature, &error);
        CHECK_HR_ERROR(hr);

        hr = context->m_Device->CreateRootSignature(0, signature->GetBufferPointer(), signature->GetBufferSize(), DM_IID_PPV_ARGS(&program->m_RootSignature));
        CHECK_HR_ERROR(hr);
    }

    void SetupMainRenderTarget(DX12Context* context, DXGI_SAMPLE_DESC sample_desc)
    {
        // Initialize the dummy rendertarget for the main framebuffer
        // The m_Framebuffer construct will be rotated sequentially
        // with the framebuffer objects created per swap chain.
        DX12RenderTarget* rt = GetAssetFromContainer<DX12RenderTarget>(context->m_BaseContext.m_AssetHandleContainer, context->m_MainRenderTarget);
        assert(rt == 0x0);

        rt = new DX12RenderTarget();
        RenderTarget* brt             = &rt->m_Base;
        brt->m_Id                     = DM_RENDERTARGET_BACKBUFFER_ID;
        brt->m_ColorAttachmentCount   = 1;
        rt->m_Format                  = DX12GetBackBufferFormat();
        rt->m_SampleDesc              = sample_desc;

        context->m_MainRenderTarget    = StoreAssetInContainer(context->m_BaseContext.m_AssetHandleContainer, rt, ASSET_TYPE_RENDER_TARGET);
        context->m_CurrentRenderTarget = context->m_MainRenderTarget;
    }

    // ------------------------------------------------------------------------------------
    // DX12UploadRing
    //
    // Per-frame linear allocator backed by a single persistently-mapped UPLOAD heap.
    // Used for staging CPU->GPU copies (vertex/index/texture uploads) so we don't call
    // CreateCommittedResource on every SetBufferData/SetTextureData in the frame.
    // Reset at BeginFrame (safe because the frame's fence has been waited on).
    // ------------------------------------------------------------------------------------

    void DX12UploadRing::Initialize(DX12Context* context, uint32_t initial_size)
    {
        m_Resource      = 0;
        m_MappedDataPtr = 0;
        m_Capacity      = 0;
        m_Cursor        = 0;

        if (initial_size == 0)
            return;

        HRESULT hr = context->m_Device->CreateCommittedResource(
            &CD3DX12_HEAP_PROPERTIES(D3D12_HEAP_TYPE_UPLOAD),
            D3D12_HEAP_FLAG_NONE,
            &CD3DX12_RESOURCE_DESC::Buffer(initial_size),
            D3D12_RESOURCE_STATE_GENERIC_READ,
            NULL,
            DM_IID_PPV_ARGS(&m_Resource));
        CHECK_HR_ERROR(hr);

        m_Resource->SetName(L"DX12 Upload Ring");

        hr = m_Resource->Map(0, NULL, (void**)&m_MappedDataPtr);
        CHECK_HR_ERROR(hr);

        m_Capacity = initial_size;
        m_Cursor   = 0;
    }

    void DX12UploadRing::Destroy()
    {
        if (m_Resource)
        {
            m_Resource->Unmap(0, NULL);
            m_Resource->Release();
            m_Resource = 0;
        }
        m_MappedDataPtr = 0;
        m_Capacity      = 0;
        m_Cursor        = 0;
    }

    void DX12UploadRing::Reset()
    {
        m_Cursor = 0;
    }

    bool DX12UploadRing::Allocate(uint32_t size, uint32_t alignment, uint8_t** out_cpu, D3D12_GPU_VIRTUAL_ADDRESS* out_gpu, uint32_t* out_offset, ID3D12Resource** out_resource)
    {
        if (m_Resource == 0 || size == 0)
            return false;

        uint32_t aligned_cursor = (alignment > 1) ? DM_ALIGN(m_Cursor, alignment) : m_Cursor;
        if (aligned_cursor + size > m_Capacity)
            return false;

        *out_cpu      = m_MappedDataPtr + aligned_cursor;
        *out_gpu      = m_Resource->GetGPUVirtualAddress() + aligned_cursor;
        *out_offset   = aligned_cursor;
        *out_resource = m_Resource;

        m_Cursor = aligned_cursor + size;
        return true;
    }

    static void SetRootDescriptorTable(DX12Context* context, bool graphics, uint32_t index, D3D12_GPU_DESCRIPTOR_HANDLE handle)
    {
        assert(index < 64);
        D3D12_GPU_DESCRIPTOR_HANDLE* tables = graphics ? context->m_DrawState.m_GraphicsTables : context->m_DrawState.m_ComputeTables;
        if (tables[index].ptr == handle.ptr)
            return;
        if (graphics)
            context->m_CommandList->SetGraphicsRootDescriptorTable(index, handle);
        else
            context->m_CommandList->SetComputeRootDescriptorTable(index, handle);
        tables[index] = handle;
    }

    void DX12ScratchBuffer::Initialize(DX12Context* context, uint32_t frame_index)
    {
        m_CurrentPool = 0;
        m_BoundPool = ~0u;
    }

    void DX12ScratchBuffer::Destroy()
    {
        for (uint32_t i = 0; i < m_DescriptorPools.Size(); ++i)
        {
            m_DescriptorPools[i].m_ResourceHeap->Release();
            m_DescriptorPools[i].m_SamplerHeap->Release();
        }
        m_DescriptorPools.SetSize(0);
        m_CurrentPool = 0;
    }

    bool DX12ScratchBuffer::Prepare(DX12Context* context, uint32_t resource_count, uint32_t sampler_count)
    {
        if (resource_count > D3D12_MAX_SHADER_VISIBLE_DESCRIPTOR_HEAP_SIZE_TIER_1 ||
            sampler_count > D3D12_MAX_SHADER_VISIBLE_SAMPLER_HEAP_SIZE)
        {
            dmLogError("DX12 draw requires too many descriptors (%u resources, %u samplers)", resource_count, sampler_count);
            return false;
        }
        while (m_CurrentPool < m_DescriptorPools.Size())
        {
            const DX12DescriptorPool& pool = m_DescriptorPools[m_CurrentPool];
            if (resource_count <= pool.m_ResourceCapacity - pool.m_ResourceCursor &&
                sampler_count <= pool.m_SamplerCapacity - pool.m_SamplerCursor)
                break;
            ++m_CurrentPool;
        }
        if (m_CurrentPool == m_DescriptorPools.Size())
        {
            DX12DescriptorPool pool = {};
            pool.m_ResourceCapacity = dmMath::Max(DESCRIPTORS_PER_POOL, resource_count);
            pool.m_SamplerCapacity = dmMath::Max(DESCRIPTORS_PER_POOL, sampler_count);
            D3D12_DESCRIPTOR_HEAP_DESC desc = {};
            desc.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
            desc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;
            desc.NumDescriptors = pool.m_ResourceCapacity;
            HRESULT hr = context->m_Device->CreateDescriptorHeap(&desc, DM_IID_PPV_ARGS(&pool.m_ResourceHeap));
            if (FAILED(hr))
            {
                OUTPUT_HRESULT(hr);
                return false;
            }
            desc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_SAMPLER;
            desc.NumDescriptors = pool.m_SamplerCapacity;
            hr = context->m_Device->CreateDescriptorHeap(&desc, DM_IID_PPV_ARGS(&pool.m_SamplerHeap));
            if (FAILED(hr))
            {
                pool.m_ResourceHeap->Release();
                OUTPUT_HRESULT(hr);
                return false;
            }
            if (m_DescriptorPools.Full())
                m_DescriptorPools.OffsetCapacity(4);
            m_DescriptorPools.Push(pool);
        }
        DX12DescriptorPool& pool = m_DescriptorPools[m_CurrentPool];
        ID3D12DescriptorHeap* heaps[] = { pool.m_ResourceHeap, pool.m_SamplerHeap };
        if (m_BoundPool != m_CurrentPool)
        {
            context->m_CommandList->SetDescriptorHeaps(DM_ARRAY_SIZE(heaps), heaps);
            memset(context->m_DrawState.m_GraphicsTables, 0, sizeof(context->m_DrawState.m_GraphicsTables));
            memset(context->m_DrawState.m_ComputeTables, 0, sizeof(context->m_DrawState.m_ComputeTables));
            m_BoundPool = m_CurrentPool;
        }
        return true;
    }

    void* DX12ScratchBuffer::AllocateConstantBuffer(DX12Context* context, DX12PipelineType pipeline_type, uint32_t buffer_index, uint32_t non_aligned_byte_size)
    {
        if (non_aligned_byte_size > D3D12_REQ_CONSTANT_BUFFER_ELEMENT_COUNT * 16)
        {
            dmLogError("DX12 constant buffer exceeds 64 KiB");
            return 0;
        }
        const uint32_t aligned_byte_size = DM_ALIGN(dmMath::Max(1u, non_aligned_byte_size), D3D12_CONSTANT_BUFFER_DATA_PLACEMENT_ALIGNMENT);
        DX12FrameResource& frame = context->m_FrameResources[context->m_CurrentFrameIndex];
        uint8_t* cpu_ptr = 0;
        D3D12_GPU_VIRTUAL_ADDRESS gpu_addr = 0;
        uint32_t upload_offset = 0;
        ID3D12Resource* upload_resource = 0;
        if (!frame.m_UploadRing.Allocate(aligned_byte_size, D3D12_CONSTANT_BUFFER_DATA_PLACEMENT_ALIGNMENT, &cpu_ptr, &gpu_addr, &upload_offset, &upload_resource))
        {
            HRESULT hr = context->m_Device->CreateCommittedResource(
                &CD3DX12_HEAP_PROPERTIES(D3D12_HEAP_TYPE_UPLOAD), D3D12_HEAP_FLAG_NONE,
                &CD3DX12_RESOURCE_DESC::Buffer(aligned_byte_size), D3D12_RESOURCE_STATE_GENERIC_READ,
                NULL, DM_IID_PPV_ARGS(&upload_resource));
            if (FAILED(hr))
            {
                OUTPUT_HRESULT(hr);
                return 0;
            }
            hr = upload_resource->Map(0, NULL, (void**)&cpu_ptr);
            if (FAILED(hr))
            {
                upload_resource->Release();
                OUTPUT_HRESULT(hr);
                return 0;
            }
            gpu_addr = upload_resource->GetGPUVirtualAddress();
            if (frame.m_ResourcesToDestroy.Full())
                frame.m_ResourcesToDestroy.OffsetCapacity(8);
            frame.m_ResourcesToDestroy.Push(upload_resource);
        }
        if (pipeline_type == PIPELINE_TYPE_GRAPHICS)
            context->m_CommandList->SetGraphicsRootConstantBufferView(buffer_index, gpu_addr);
        else
            context->m_CommandList->SetComputeRootConstantBufferView(buffer_index, gpu_addr);
        return cpu_ptr;
    }

    void DX12ScratchBuffer::AllocateSampler(DX12Context* context, DX12PipelineType pipeline_type, const DX12TextureSampler& sampler, uint32_t sampler_index)
    {
        DX12DescriptorPool& pool = m_DescriptorPools[m_CurrentPool];
        for (uint32_t i = 0; i < pool.m_SamplerCount; ++i)
        {
            const DX12SamplerDescriptor& entry = pool.m_Samplers[(pool.m_NextSampler + DX12DescriptorPool::CACHE_SIZE - 1 - i) % DX12DescriptorPool::CACHE_SIZE];
            if (memcmp(&entry.m_Desc, &sampler.m_Desc, sizeof(sampler.m_Desc)) == 0)
            {
                if (pipeline_type == PIPELINE_TYPE_GRAPHICS)
                    SetRootDescriptorTable(context, true, sampler_index, entry.m_Handle);
                else
                    SetRootDescriptorTable(context, false, sampler_index, entry.m_Handle);
                return;
            }
        }
        assert(pool.m_SamplerCursor < pool.m_SamplerCapacity);
        const uint32_t size = context->m_Device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_SAMPLER);
        CD3DX12_CPU_DESCRIPTOR_HANDLE cpu(pool.m_SamplerHeap->GetCPUDescriptorHandleForHeapStart(), pool.m_SamplerCursor, size);
        CD3DX12_GPU_DESCRIPTOR_HANDLE handle_sampler(pool.m_SamplerHeap->GetGPUDescriptorHandleForHeapStart(), pool.m_SamplerCursor++, size);
        context->m_Device->CreateSampler(&sampler.m_Desc, cpu);
        DX12SamplerDescriptor& entry = pool.m_Samplers[pool.m_NextSampler];
        entry.m_Desc = sampler.m_Desc;
        entry.m_Handle = handle_sampler;
        pool.m_NextSampler = (pool.m_NextSampler + 1) % DX12DescriptorPool::CACHE_SIZE;
        pool.m_SamplerCount = dmMath::Min(pool.m_SamplerCount + 1, DX12DescriptorPool::CACHE_SIZE);
        if (pipeline_type == PIPELINE_TYPE_GRAPHICS)
        {
            SetRootDescriptorTable(context, true, sampler_index, handle_sampler);
        }
        else
        {
            SetRootDescriptorTable(context, false, sampler_index, handle_sampler);
        }
    }

    void DX12ScratchBuffer::AllocateTexture2D(DX12Context* context, DX12PipelineType pipeline_type, DX12Texture* texture, uint32_t texture_index)
    {
        D3D12_SHADER_RESOURCE_VIEW_DESC view_desc = {};
        view_desc.Format                          = GetDXGIShaderResourceViewFormat(texture->m_ResourceDesc.Format);
        view_desc.ViewDimension                   = D3D12_SRV_DIMENSION_TEXTURE2D;
        view_desc.Shader4ComponentMapping         = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
        view_desc.Texture2D.MipLevels             = texture->m_Base.m_MipMapCount;

        if (texture->m_Base.m_Type == TEXTURE_TYPE_2D_ARRAY)
        {
            view_desc.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2DARRAY;
            view_desc.Texture2DArray.MostDetailedMip = 0;
            view_desc.Texture2DArray.MipLevels       = texture->m_Base.m_MipMapCount;
            view_desc.Texture2DArray.FirstArraySlice = 0;  // Start from the first slice
            view_desc.Texture2DArray.ArraySize       = texture->m_Base.m_PageCount;  // Number of slices
            view_desc.Texture2DArray.PlaneSlice      = 0;  // This is generally 0 for 2D arrays (1D textures have planes)
        }
        else if (texture->m_ResourceDesc.Dimension == D3D12_RESOURCE_DIMENSION_TEXTURE3D)
        {
            view_desc.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE3D;
            view_desc.Texture3D.MipLevels = texture->m_ResourceDesc.MipLevels;
        }
        else if (texture->m_ResourceDesc.SampleDesc.Count > 1)
        {
            view_desc.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2DMS;
        }
        else if (texture->m_Base.m_Type == TEXTURE_TYPE_CUBE_MAP)
        {
            view_desc.ViewDimension                   = D3D12_SRV_DIMENSION_TEXTURECUBE;
            view_desc.TextureCube.MipLevels           = texture->m_Base.m_MipMapCount;
            view_desc.TextureCube.MostDetailedMip     = 0;
            view_desc.TextureCube.ResourceMinLODClamp = 0.0f;
        }

        AllocateTextureView(context, pipeline_type, texture->m_Resource, view_desc, texture_index);
    }

    void DX12ScratchBuffer::AllocateTextureView(DX12Context* context, DX12PipelineType pipeline_type, ID3D12Resource* resource,
                                                const D3D12_SHADER_RESOURCE_VIEW_DESC& view_desc, uint32_t texture_index)
    {
        DX12DescriptorPool& pool = m_DescriptorPools[m_CurrentPool];
        for (uint32_t i = 0; i < pool.m_TextureCount; ++i)
        {
            const DX12TextureDescriptor& entry = pool.m_Textures[(pool.m_NextTexture + DX12DescriptorPool::CACHE_SIZE - 1 - i) % DX12DescriptorPool::CACHE_SIZE];
            if (entry.m_Resource == resource && memcmp(&entry.m_Desc, &view_desc, sizeof(view_desc)) == 0)
            {
                SetRootDescriptorTable(context, pipeline_type == PIPELINE_TYPE_GRAPHICS, texture_index, entry.m_Handle);
                return;
            }
        }
        assert(pool.m_ResourceCursor < pool.m_ResourceCapacity);
        uint32_t desc_size   = context->m_Device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
        uint32_t desc_offset = desc_size * pool.m_ResourceCursor;

        CD3DX12_CPU_DESCRIPTOR_HANDLE  view_desc_handle(
            pool.m_ResourceHeap->GetCPUDescriptorHandleForHeapStart(),
            pool.m_ResourceCursor,
            desc_size);

        context->m_Device->CreateShaderResourceView(resource, &view_desc, view_desc_handle);
        pool.m_ResourceCursor++;

        CD3DX12_GPU_DESCRIPTOR_HANDLE handle_texture(pool.m_ResourceHeap->GetGPUDescriptorHandleForHeapStart(), desc_offset);
        DX12TextureDescriptor& entry = pool.m_Textures[pool.m_NextTexture];
        entry.m_Resource = resource;
        entry.m_Desc = view_desc;
        entry.m_Handle = handle_texture;
        pool.m_NextTexture = (pool.m_NextTexture + 1) % DX12DescriptorPool::CACHE_SIZE;
        pool.m_TextureCount = dmMath::Min(pool.m_TextureCount + 1, DX12DescriptorPool::CACHE_SIZE);

        SetRootDescriptorTable(context, pipeline_type == PIPELINE_TYPE_GRAPHICS, texture_index, handle_texture);
    }

    bool DX12ScratchBuffer::AllocateImage(DX12Context* context, DX12PipelineType pipeline_type, DX12Texture* texture, uint32_t index)
    {
        if (!(texture->m_ResourceDesc.Flags & D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS))
        {
            dmLogError("DX12 writable image was created without storage usage");
            return false;
        }
        D3D12_UNORDERED_ACCESS_VIEW_DESC view = {};
        view.Format = texture->m_ResourceDesc.Format;
        view.ViewDimension = D3D12_UAV_DIMENSION_TEXTURE2D;
        if (texture->m_ResourceDesc.Dimension == D3D12_RESOURCE_DIMENSION_TEXTURE3D)
        {
            view.ViewDimension = D3D12_UAV_DIMENSION_TEXTURE3D;
            view.Texture3D.WSize = texture->m_ResourceDesc.DepthOrArraySize;
        }
        else if (texture->m_ResourceDesc.DepthOrArraySize > 1)
        {
            view.ViewDimension = D3D12_UAV_DIMENSION_TEXTURE2DARRAY;
            view.Texture2DArray.ArraySize = texture->m_ResourceDesc.DepthOrArraySize;
        }
        DX12DescriptorPool& pool = m_DescriptorPools[m_CurrentPool];
        const UINT stride = context->m_Device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
        CD3DX12_CPU_DESCRIPTOR_HANDLE cpu(pool.m_ResourceHeap->GetCPUDescriptorHandleForHeapStart(), pool.m_ResourceCursor, stride);
        CD3DX12_GPU_DESCRIPTOR_HANDLE gpu(pool.m_ResourceHeap->GetGPUDescriptorHandleForHeapStart(), pool.m_ResourceCursor++, stride);
        context->m_Device->CreateUnorderedAccessView(texture->m_Resource, NULL, &view, cpu);
        if (pipeline_type == PIPELINE_TYPE_GRAPHICS)
            SetRootDescriptorTable(context, true, index, gpu);
        else
            SetRootDescriptorTable(context, false, index, gpu);
        // Only mip zero is exposed by this UAV; array layers have a mip-count stride.
        const UINT layers = view.ViewDimension == D3D12_UAV_DIMENSION_TEXTURE3D ? 1 : texture->m_ResourceDesc.DepthOrArraySize;
        for (UINT i = 0; i < layers; ++i)
            TransitionTexture(context->m_CommandList, texture, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, i * texture->m_ResourceDesc.MipLevels, 1);
        return true;
    }

    void DX12ScratchBuffer::AllocateStorageBuffer(DX12Context* context, DX12PipelineType pipeline_type, DX12StorageBuffer* buffer, bool read_only, uint32_t buffer_index)
    {
        DX12DescriptorPool& descriptor_pool = m_DescriptorPools[m_CurrentPool];
        assert(descriptor_pool.m_ResourceCursor < descriptor_pool.m_ResourceCapacity);

        const uint32_t descriptor_size = context->m_Device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
        const uint32_t descriptor_index = descriptor_pool.m_ResourceCursor++;
        CD3DX12_CPU_DESCRIPTOR_HANDLE cpu_handle(
            descriptor_pool.m_ResourceHeap->GetCPUDescriptorHandleForHeapStart(),
            descriptor_index,
            descriptor_size);

        if (read_only)
        {
            D3D12_SHADER_RESOURCE_VIEW_DESC view_desc = {};
            view_desc.Format                          = DXGI_FORMAT_R32_TYPELESS;
            view_desc.ViewDimension                   = D3D12_SRV_DIMENSION_BUFFER;
            view_desc.Shader4ComponentMapping         = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
            view_desc.Buffer.FirstElement             = 0;
            view_desc.Buffer.NumElements              = buffer->m_BaseStorageBuffer.m_Size / sizeof(uint32_t);
            view_desc.Buffer.StructureByteStride      = 0;
            view_desc.Buffer.Flags                    = D3D12_BUFFER_SRV_FLAG_RAW;
            context->m_Device->CreateShaderResourceView(buffer->m_DeviceBuffer.m_Resource, &view_desc, cpu_handle);
        }
        else
        {
            D3D12_UNORDERED_ACCESS_VIEW_DESC view_desc = {};
            view_desc.Format                           = DXGI_FORMAT_R32_TYPELESS;
            view_desc.ViewDimension                    = D3D12_UAV_DIMENSION_BUFFER;
            view_desc.Buffer.FirstElement              = 0;
            view_desc.Buffer.NumElements               = buffer->m_BaseStorageBuffer.m_Size / sizeof(uint32_t);
            view_desc.Buffer.StructureByteStride       = 0;
            view_desc.Buffer.CounterOffsetInBytes      = 0;
            view_desc.Buffer.Flags                     = D3D12_BUFFER_UAV_FLAG_RAW;
            context->m_Device->CreateUnorderedAccessView(buffer->m_DeviceBuffer.m_Resource, 0, &view_desc, cpu_handle);
        }

        CD3DX12_GPU_DESCRIPTOR_HANDLE gpu_handle(
            descriptor_pool.m_ResourceHeap->GetGPUDescriptorHandleForHeapStart(),
            descriptor_index,
            descriptor_size);

        if (pipeline_type == PIPELINE_TYPE_GRAPHICS)
        {
            SetRootDescriptorTable(context, true, buffer_index, gpu_handle);
        }
        else
        {
            SetRootDescriptorTable(context, false, buffer_index, gpu_handle);
        }
    }

    void DX12ScratchBuffer::Reset(DX12Context* context)
    {
        m_CurrentPool = 0;
        m_BoundPool = ~0u;
        for (uint32_t i = 0; i < m_DescriptorPools.Size(); ++i)
        {
            m_DescriptorPools[i].m_ResourceCursor = 0;
            m_DescriptorPools[i].m_SamplerCursor = 0;
            m_DescriptorPools[i].m_SamplerCount = 0;
            m_DescriptorPools[i].m_TextureCount = 0;
            m_DescriptorPools[i].m_NextSampler = 0;
            m_DescriptorPools[i].m_NextTexture = 0;
        }
    }

    static void DX12Finalize()
    {
    }

    static void DX12CloseWindow(HContext _context)
    {
        DX12Context* context = (DX12Context*) _context;

        if (dmPlatform::GetWindowStateParam(context->m_BaseContext.m_Window, WINDOW_STATE_OPENED))
        {
        }
    }

    static void DX12RunApplicationLoop(void* user_data, WindowStepMethod step_method, WindowIsRunning is_running)
    {
    }

    static HWindow DX12GetWindow(HContext _context)
    {
        DX12Context* context = (DX12Context*) _context;
        return context->m_BaseContext.m_Window;
    }

    static uint32_t DX12GetDisplayDpi(HContext context)
    {
#if !defined(DM_PLATFORM_XBOX)
        typedef UINT (WINAPI *GetDpiForWindowFn)(HWND);
        GetDpiForWindowFn get_dpi = (GetDpiForWindowFn) GetProcAddress(GetModuleHandleA("user32.dll"), "GetDpiForWindow");
        HWND window = GetNativeWindowsHWND();
        if (get_dpi && window)
            return get_dpi(window);
        HDC dc = GetDC(window);
        uint32_t dpi = dc ? GetDeviceCaps(dc, LOGPIXELSX) : 96;
        if (dc)
            ReleaseDC(window, dc);
        return dpi;
#else
        return 0;
#endif
    }

    static void DX12SetWindowSize(HContext _context, uint32_t width, uint32_t height)
    {
        assert(_context);
        DX12Context* context = (DX12Context*) _context;
        if (dmPlatform::GetWindowStateParam(context->m_BaseContext.m_Window, WINDOW_STATE_OPENED))
        {
            context->m_BaseContext.m_Width = width;
            context->m_BaseContext.m_Height = height;
            dmPlatform::SetWindowSize(context->m_BaseContext.m_Window, width, height);
            ResizeSwapChain(context, dmPlatform::GetWindowWidth(context->m_BaseContext.m_Window), dmPlatform::GetWindowHeight(context->m_BaseContext.m_Window));
        }
    }

    static void DX12ResizeWindow(HContext _context, uint32_t width, uint32_t height)
    {
        assert(_context);
        DX12Context* context = (DX12Context*) _context;
        if (dmPlatform::GetWindowStateParam(context->m_BaseContext.m_Window, WINDOW_STATE_OPENED))
        {
            dmPlatform::SetWindowSize(context->m_BaseContext.m_Window, width, height);
            ResizeSwapChain(context, dmPlatform::GetWindowWidth(context->m_BaseContext.m_Window), dmPlatform::GetWindowHeight(context->m_BaseContext.m_Window));
        }
    }

    static void DX12Clear(HContext _context, uint32_t flags, uint8_t red, uint8_t green, uint8_t blue, uint8_t alpha, float depth, uint32_t stencil)
    {
        DX12Context* context = (DX12Context*) _context;

        BeginRenderPass(context, context->m_CurrentRenderTarget);
        RenderTarget* current_rt = GetAssetFromContainer<RenderTarget>(context->m_BaseContext.m_AssetHandleContainer, context->m_CurrentRenderTarget);

        const float r = ((float)red) / 255.0f;
        const float g = ((float)green) / 255.0f;
        const float b = ((float)blue) / 255.0f;
        const float a = ((float)alpha) / 255.0f;
        const float clearColor[] = { r, g, b, a };

        // Must clear whenever this RT has a depth/stencil attachment, not only the swapchain.
        // Otherwise offscreen targets keep undefined depth (often read as 0) and every depth test fails.
        bool has_depth_stencil_texture = current_rt->m_TextureDepthStencil != 0;
        bool clear_depth_stencil       = flags & (BUFFER_TYPE_DEPTH_BIT | BUFFER_TYPE_STENCIL_BIT);

        const BufferType color_flags[] = { BUFFER_TYPE_COLOR0_BIT, BUFFER_TYPE_COLOR1_BIT, BUFFER_TYPE_COLOR2_BIT, BUFFER_TYPE_COLOR3_BIT };
        CD3DX12_CPU_DESCRIPTOR_HANDLE color_handle = context->m_RtvHandle;
        const UINT stride = context->m_Device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
        for (uint32_t i = 0; i < MAX_BUFFER_COLOR_ATTACHMENTS; ++i)
        {
            if (!current_rt->m_TextureColor[i])
            {
                continue;
            }

            if (flags & color_flags[i])
            {
                context->m_CommandList->ClearRenderTargetView(color_handle, clearColor, 0, NULL);
            }

            color_handle.Offset(1, stride);
        }

        // Clear depth / stencil
        if (has_depth_stencil_texture && clear_depth_stencil)
        {
            D3D12_CLEAR_FLAGS clear_depth_stencil_flags = (D3D12_CLEAR_FLAGS) 0;

            if (flags & BUFFER_TYPE_DEPTH_BIT)
            {
                clear_depth_stencil_flags |= D3D12_CLEAR_FLAG_DEPTH;
            }

            if ((flags & BUFFER_TYPE_STENCIL_BIT) &&
                ((DX12RenderTarget*) current_rt)->m_DsvFormat == DXGI_FORMAT_D24_UNORM_S8_UINT)
            {
                clear_depth_stencil_flags |= D3D12_CLEAR_FLAG_STENCIL;
            }

            // A depth-only target has no stencil plane to clear.
            if (clear_depth_stencil_flags)
            context->m_CommandList->ClearDepthStencilView(
                context->m_DsvHandle,
                clear_depth_stencil_flags,
                depth,
                (UINT8) stencil,
                0,
                NULL);
        }
    }

    static bool EndRenderPass(DX12Context* context)
    {
        RenderTarget* current_rt = GetAssetFromContainer<RenderTarget>(context->m_BaseContext.m_AssetHandleContainer, context->m_CurrentRenderTarget);

        if (!current_rt || !current_rt->m_IsBound)
            return false;

        if (current_rt->m_Id == DM_RENDERTARGET_BACKBUFFER_ID)
        {
            // NOTE: We rotate the swap chain textures into the RT at the beginning of the frame
            DX12Texture* texture_color         = GetAssetFromContainer<DX12Texture>(context->m_BaseContext.m_AssetHandleContainer, current_rt->m_TextureColor[0]);
            ID3D12Resource* color              = texture_color->m_Resource;

            if (context->m_MSAASampleCount > 1)
            {
                ID3D12Resource* msaaRT = context->m_FrameResources[context->m_CurrentFrameIndex].m_MsaaRenderTarget;

                // Transition targets into dest and source (TODO: We should track the state of the resources, or actually _all_ resources)
                if (texture_color->m_ResourceStates[0] != D3D12_RESOURCE_STATE_RESOLVE_DEST)
                {
                    context->m_CommandList->ResourceBarrier(1, &CD3DX12_RESOURCE_BARRIER::Transition(color, texture_color->m_ResourceStates[0], D3D12_RESOURCE_STATE_RESOLVE_DEST));
                    texture_color->m_ResourceStates[0] = D3D12_RESOURCE_STATE_RESOLVE_DEST;
                }
                context->m_CommandList->ResourceBarrier(1, &CD3DX12_RESOURCE_BARRIER::Transition(msaaRT, D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_RESOLVE_SOURCE));

                // Resolve from MSAA to swapchain
                context->m_CommandList->ResolveSubresource(
                    color, 0,
                    msaaRT, 0,
                    DXGI_FORMAT_R8G8B8A8_UNORM
                );

                // Transition resources back to previous state (to be used for next frame)
                context->m_CommandList->ResourceBarrier(1, &CD3DX12_RESOURCE_BARRIER::Transition(color, D3D12_RESOURCE_STATE_RESOLVE_DEST, D3D12_RESOURCE_STATE_PRESENT));
                texture_color->m_ResourceStates[0] = D3D12_RESOURCE_STATE_PRESENT;
                context->m_CommandList->ResourceBarrier(1, &CD3DX12_RESOURCE_BARRIER::Transition(msaaRT, D3D12_RESOURCE_STATE_RESOLVE_SOURCE, D3D12_RESOURCE_STATE_RENDER_TARGET));
            }
            else
            {
                // No MSAA: just transition swapchain RT to PRESENT
                if (texture_color->m_ResourceStates[0] != D3D12_RESOURCE_STATE_PRESENT)
                {
                    context->m_CommandList->ResourceBarrier(1, &CD3DX12_RESOURCE_BARRIER::Transition(color, texture_color->m_ResourceStates[0], D3D12_RESOURCE_STATE_PRESENT));
                    texture_color->m_ResourceStates[0] = D3D12_RESOURCE_STATE_PRESENT;
                }
            }

            DX12Texture* texture_depth_stencil = GetAssetFromContainer<DX12Texture>(context->m_BaseContext.m_AssetHandleContainer, current_rt->m_TextureDepthStencil);

            if (texture_depth_stencil && texture_depth_stencil->m_Resource)
                TransitionTexture(context->m_CommandList, texture_depth_stencil, D3D12_RESOURCE_STATE_COMMON);
        }
        else
        {
            DX12RenderTarget* rt = (DX12RenderTarget*) current_rt;
            uint32_t color_index = 0;
            for (uint32_t i = 0; i < MAX_BUFFER_COLOR_ATTACHMENTS; ++i)
            {
                if (!current_rt->m_TextureColor[i])
                    continue;
                ID3D12Resource* msaa = rt->m_MultisampleColor[color_index++];
                if (!msaa)
                    continue;
                DX12Texture* color = GetAssetFromContainer<DX12Texture>(context->m_BaseContext.m_AssetHandleContainer, current_rt->m_TextureColor[i]);
                TransitionTexture(context->m_CommandList, color, D3D12_RESOURCE_STATE_RESOLVE_DEST);
                context->m_CommandList->ResourceBarrier(1, &CD3DX12_RESOURCE_BARRIER::Transition(msaa, D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_RESOLVE_SOURCE));
                context->m_CommandList->ResolveSubresource(color->m_Resource, 0, msaa, 0, color->m_ResourceDesc.Format);
                context->m_CommandList->ResourceBarrier(1, &CD3DX12_RESOURCE_BARRIER::Transition(msaa, D3D12_RESOURCE_STATE_RESOLVE_SOURCE, D3D12_RESOURCE_STATE_RENDER_TARGET));
            }
            if (current_rt->m_TextureDepthStencil)
            {
                DX12Texture* depth = GetAssetFromContainer<DX12Texture>(context->m_BaseContext.m_AssetHandleContainer, current_rt->m_TextureDepthStencil);
                TransitionTexture(context->m_CommandList, depth, D3D12_RESOURCE_STATE_COMMON);
            }
        }

        current_rt->m_IsBound = 0;
        return true;
    }

    static D3D12_RECT GetRenderTargetBounds(DX12Context* context, DX12RenderTarget* rt)
    {
        RenderTarget* brt = &rt->m_Base;
        uint32_t width = context->m_CurrentViewport.m_W;
        uint32_t height = context->m_CurrentViewport.m_H;

        HTexture size_texture = brt->m_TextureColor[0] ? brt->m_TextureColor[0] : brt->m_TextureDepthStencil;
        if (size_texture)
        {
            Texture* texture = GetAssetFromContainer<Texture>(context->m_BaseContext.m_AssetHandleContainer, size_texture);
            if (texture)
            {
                width = texture->m_Width;
                height = texture->m_Height;
            }
        }

        D3D12_RECT bounds = { 0, 0, (LONG) width, (LONG) height };
        return bounds;
    }

    static void ResetRenderTargetScissor(DX12Context* context, DX12RenderTarget* rt)
    {
        rt->m_Scissor = GetRenderTargetBounds(context, rt);
    }

    static void BeginRenderPass(DX12Context* context, HRenderTarget render_target)
    {
        RenderTarget* current_rt     = GetAssetFromContainer<RenderTarget>(context->m_BaseContext.m_AssetHandleContainer, context->m_CurrentRenderTarget);
        DX12RenderTarget* rt         = GetAssetFromContainer<DX12RenderTarget>(context->m_BaseContext.m_AssetHandleContainer, render_target);
        RenderTarget* brt            = &rt->m_Base;

        if (current_rt && current_rt->m_Id == brt->m_Id && current_rt->m_IsBound)
            return;

        if (current_rt && current_rt->m_IsBound)
            EndRenderPass(context);

        ID3D12DescriptorHeap* rtv_heap = NULL;
        uint32_t num_attachments = 0;

        D3D12_CPU_DESCRIPTOR_HANDLE null_cpu_descriptor_handle = {};
        CD3DX12_CPU_DESCRIPTOR_HANDLE rtv_handle(null_cpu_descriptor_handle);

        if (brt->m_Id == DM_RENDERTARGET_BACKBUFFER_ID)
        {
            num_attachments = 1;
            rtv_heap = context->m_RtvDescriptorHeap;

            if (context->m_MSAASampleCount > 1)
            {
                // MSAA: bind the MSAA RT for current frame
                uint32_t rtv_index = context->m_CurrentFrameIndex * 2 + 1;

                ID3D12Resource* msaaRT = context->m_FrameResources[context->m_CurrentFrameIndex].m_MsaaRenderTarget;
                rtv_handle = CD3DX12_CPU_DESCRIPTOR_HANDLE(
                    context->m_RtvDescriptorHeap->GetCPUDescriptorHandleForHeapStart(),
                    rtv_index,
                    context->m_RtvDescriptorSize
                );
            }
            else
            {
                DX12Texture* texture_color = GetAssetFromContainer<DX12Texture>(context->m_BaseContext.m_AssetHandleContainer, brt->m_TextureColor[0]);

                // No MSAA: use the regular swapchain RT
                rtv_handle = CD3DX12_CPU_DESCRIPTOR_HANDLE(
                    context->m_RtvDescriptorHeap->GetCPUDescriptorHandleForHeapStart(),
                    context->m_CurrentFrameIndex,
                    context->m_RtvDescriptorSize
                );

                TransitionTexture(context->m_CommandList, texture_color, D3D12_RESOURCE_STATE_RENDER_TARGET);
            }
        }
        else
        {
            rtv_heap = rt->m_ColorAttachmentDescriptorHeap;
            if (rtv_heap)
            {
                rtv_handle = CD3DX12_CPU_DESCRIPTOR_HANDLE(
                    rtv_heap->GetCPUDescriptorHandleForHeapStart(),
                    brt->m_TextureType == TEXTURE_TYPE_CUBE_MAP ? brt->m_CubeMapFace * brt->m_ColorAttachmentCount : 0,
                    context->m_Device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV));
            }

            for (int i = 0; i < MAX_BUFFER_COLOR_ATTACHMENTS; ++i)
            {
                if (brt->m_TextureColor[i])
                {
                    DX12Texture* attachment = GetAssetFromContainer<DX12Texture>(context->m_BaseContext.m_AssetHandleContainer, brt->m_TextureColor[i]);

                    if (rt->m_SampleDesc.Count == 1)
                        TransitionTexture(context->m_CommandList, attachment, D3D12_RESOURCE_STATE_RENDER_TARGET);
                    num_attachments++;
                }
            }
        }

        // Setup DSV if available
        D3D12_CPU_DESCRIPTOR_HANDLE* dsv_handle_ptr = NULL;
        CD3DX12_CPU_DESCRIPTOR_HANDLE dsv_handle(null_cpu_descriptor_handle);

        if (brt->m_Id == DM_RENDERTARGET_BACKBUFFER_ID && brt->m_TextureDepthStencil)
        {
            dsv_handle = CD3DX12_CPU_DESCRIPTOR_HANDLE(
                context->m_DsvDescriptorHeap->GetCPUDescriptorHandleForHeapStart(),
                context->m_CurrentFrameIndex,
                context->m_DsvDescriptorSize
            );
            dsv_handle_ptr = &dsv_handle;

            // Transition backbuffer depth to DEPTH_WRITE if not already (tracked state; first frame it's already DEPTH_WRITE from creation)
            DX12Texture* texture_depth_stencil = GetAssetFromContainer<DX12Texture>(context->m_BaseContext.m_AssetHandleContainer, brt->m_TextureDepthStencil);
            if (texture_depth_stencil && texture_depth_stencil->m_Resource)
            {
                TransitionTexture(context->m_CommandList, texture_depth_stencil, D3D12_RESOURCE_STATE_DEPTH_WRITE);
            }
        }
        else if (rt->m_DepthStencilDescriptorHeap)
        {
            dsv_handle     = CD3DX12_CPU_DESCRIPTOR_HANDLE(
                rt->m_DepthStencilDescriptorHeap->GetCPUDescriptorHandleForHeapStart(),
                brt->m_TextureType == TEXTURE_TYPE_CUBE_MAP ? brt->m_CubeMapFace : 0,
                context->m_Device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_DSV));
            dsv_handle_ptr = &dsv_handle;

            DX12Texture* texture_depth_stencil = GetAssetFromContainer<DX12Texture>(context->m_BaseContext.m_AssetHandleContainer, brt->m_TextureDepthStencil);

            if (texture_depth_stencil && texture_depth_stencil->m_Resource)
                TransitionTexture(context->m_CommandList, texture_depth_stencil, D3D12_RESOURCE_STATE_DEPTH_WRITE);
        }

        if (num_attachments)
            context->m_RtvHandle = rtv_handle;
        if (dsv_handle_ptr)
            context->m_DsvHandle = dsv_handle;

        // Bind render target(s) and optional depth-stencil
        D3D12_CPU_DESCRIPTOR_HANDLE* rtv_handle_ptr = num_attachments > 0 ? &context->m_RtvHandle : NULL;
        context->m_CommandList->OMSetRenderTargets(num_attachments, rtv_handle_ptr, TRUE, dsv_handle_ptr);

        brt->m_IsBound = 1;
        context->m_CurrentRenderTarget = render_target;
        context->m_BaseContext.m_BoundRenderTarget = render_target == context->m_MainRenderTarget ? DM_RENDER_TARGET_BACKBUFFER : render_target;
    }

    template <typename T>
    static void DestroyResourceDeferred(DX12FrameResource& current_frame_resource, T* resource)
    {
        if (resource == 0x0 || resource->m_Resource == 0x0)
        {
            return;
        }

        if (current_frame_resource.m_ResourcesToDestroy.Full())
        {
            current_frame_resource.m_ResourcesToDestroy.OffsetCapacity(8);
        }

        current_frame_resource.m_ResourcesToDestroy.Push(resource->m_Resource);
        resource->m_Destroyed = 1;
        resource->m_Resource = 0;
    }

    static void DestroyTextureResourceDeferred(DX12Context* context, DX12Texture* tex)
    {
        if (!tex || !tex->m_Resource)
            return;
        DX12FrameResource& fr = context->m_FrameResources[context->m_CurrentFrameIndex];
        if (fr.m_ResourcesToDestroy.Full())
            fr.m_ResourcesToDestroy.OffsetCapacity(8);
        fr.m_ResourcesToDestroy.Push(tex->m_Resource);
        tex->m_Resource = 0;
    }

    void FlushResourcesToDestroy(DX12FrameResource& current_frame_resource)
    {
        for (uint32_t i = 0; i < current_frame_resource.m_RootSignaturesToDestroy.Size(); ++i)
            current_frame_resource.m_RootSignaturesToDestroy[i]->Release();
        current_frame_resource.m_RootSignaturesToDestroy.SetSize(0);
        if (current_frame_resource.m_ResourcesToDestroy.Size() > 0)
        {
            for (uint32_t i = 0; i < current_frame_resource.m_ResourcesToDestroy.Size(); ++i)
            {
                current_frame_resource.m_ResourcesToDestroy[i]->Release();
            }
            current_frame_resource.m_ResourcesToDestroy.SetSize(0);
        }
    }

    static void ReleasePipelineCacheEntry(DX12Context* ctx, const uint64_t* key, DX12Pipeline* pipeline)
    {
        (void)ctx;
        (void)key;
        if (pipeline && *pipeline)
        {
            (*pipeline)->Release();
            *pipeline = 0;
        }
    }

    void DX12DestroyContextResources(DX12Context* context)
    {
        for (uint32_t i = 0; i < context->m_PendingBufferUploads.Size(); ++i)
            context->m_PendingBufferUploads[i].m_Resource->Release();
        context->m_PendingBufferUploads.SetSize(0);
        // Finish any recorded frame before releasing resources referenced by its commands.
        if (context->m_FrameBegun)
        {
            EndRenderPass(context);
            context->m_CommandList->Close();
            ID3D12CommandList* lists[] = { context->m_CommandList };
            context->m_CommandQueue->ExecuteCommandLists(1, lists);
            context->m_FrameBegun = 0;
        }

        if (!WaitForDX12Idle(context) && context->m_PendingReadback)
        {
            // A failed signal gives us no fence value to poll. Only device loss makes release safe.
            if (SUCCEEDED(context->m_Device->GetDeviceRemovedReason()))
            {
                dmLogFatal("Cannot confirm completion of a pending DX12 readback at shutdown.");
                abort();
            }

            ReleasePendingReadback(context);
        }

        if (context->m_DrawIndexedSignature)
        {
            context->m_DrawIndexedSignature->Release();
        }
        // Release all cached pipeline state objects
        context->m_PipelineCache.Iterate(ReleasePipelineCacheEntry, context);

        for (uint8_t i = 0; i < MAX_FRAMEBUFFERS; i++)
        {
            DX12FrameResource& fr = context->m_FrameResources[i];
            FlushResourcesToDestroy(fr);

            // Release frame buffer texture resources (swap chain and depth)
            DX12Texture* tex_color = GetAssetFromContainer<DX12Texture>(context->m_BaseContext.m_AssetHandleContainer, fr.m_TextureColor);
            if (tex_color && tex_color->m_Resource)
            {
                tex_color->m_Resource->Release();
                tex_color->m_Resource = 0;
                tex_color->m_ResourceStates.SetCapacity(0);
            }
            DX12Texture* tex_depth = GetAssetFromContainer<DX12Texture>(context->m_BaseContext.m_AssetHandleContainer, fr.m_TextureDepthStencil);
            if (tex_depth && tex_depth->m_Resource)
            {
                tex_depth->m_Resource->Release();
                tex_depth->m_Resource = 0;
                tex_depth->m_ResourceStates.SetCapacity(0);
            }

            if (fr.m_RenderTarget.m_Resource)
            {
                fr.m_RenderTarget.m_Resource->Release();
                fr.m_RenderTarget.m_Resource = 0;
            }
            if (tex_color)
            {
                context->m_BaseContext.m_AssetHandleContainer.Release(GetOpaqueHandle(fr.m_TextureColor));
                delete tex_color;
            }
            if (tex_depth)
            {
                context->m_BaseContext.m_AssetHandleContainer.Release(GetOpaqueHandle(fr.m_TextureDepthStencil));
                delete tex_depth;
            }
            if (fr.m_MsaaRenderTarget)
            {
                fr.m_MsaaRenderTarget->Release();
                fr.m_MsaaRenderTarget = 0;
            }
            if (fr.m_CommandAllocator)
            {
                fr.m_CommandAllocator->Release();
                fr.m_CommandAllocator = 0;
            }
            if (fr.m_Fence)
            {
                fr.m_Fence->Release();
                fr.m_Fence = 0;
            }

            fr.m_ScratchBuffer.Destroy();

            fr.m_UploadRing.Destroy();
        }

        if (context->m_MainRenderTarget)
        {
            DX12RenderTarget* main = GetAssetFromContainer<DX12RenderTarget>(context->m_BaseContext.m_AssetHandleContainer, context->m_MainRenderTarget);
            context->m_BaseContext.m_AssetHandleContainer.Release(GetOpaqueHandle(context->m_MainRenderTarget));
            delete main;
            context->m_MainRenderTarget = 0;
        }
        if (context->m_CommandList)
        {
            context->m_CommandList->Release();
            context->m_CommandList = 0;
        }
        if (context->m_FenceEvent)
        {
            CloseHandle(context->m_FenceEvent);
            context->m_FenceEvent = 0;
        }
        if (context->m_RtvDescriptorHeap)
        {
            context->m_RtvDescriptorHeap->Release();
            context->m_RtvDescriptorHeap = 0;
        }
        if (context->m_DsvDescriptorHeap)
        {
            context->m_DsvDescriptorHeap->Release();
            context->m_DsvDescriptorHeap = 0;
        }
#if !defined(DM_PLATFORM_XBOX)
        if (context->m_SwapChain)
        {
            context->m_SwapChain->Release();
            context->m_SwapChain = 0;
        }
        if (context->m_CommandQueue)
        {
            context->m_CommandQueue->Release();
            context->m_CommandQueue = 0;
        }
#endif
        if (context->m_Device)
        {
            context->m_Device->Release();
            context->m_Device = 0;
        }
    }

    static void DX12BeginFrame(HContext _context)
    {
        DX12Context* context = (DX12Context*) _context;
        ResizeSwapChain(context, dmPlatform::GetWindowWidth(context->m_BaseContext.m_Window), dmPlatform::GetWindowHeight(context->m_BaseContext.m_Window));
        DX12NativeBeginFrame(context);

        DX12FrameResource& current_frame_resource = context->m_FrameResources[context->m_CurrentFrameIndex];

        HRESULT hr = current_frame_resource.m_CommandAllocator->Reset();
        CHECK_HR_ERROR(hr);

        RenderTarget* rt = GetAssetFromContainer<RenderTarget>(context->m_BaseContext.m_AssetHandleContainer, context->m_MainRenderTarget);
        rt->m_TextureColor[0] = current_frame_resource.m_TextureColor;
        rt->m_TextureDepthStencil = current_frame_resource.m_TextureDepthStencil;

        FlushResourcesToDestroy(current_frame_resource);

        // Enter "record" mode
        hr = context->m_CommandList->Reset(current_frame_resource.m_CommandAllocator, NULL); // Second argument is a pipeline object (TODO)
        memset(&context->m_DrawState, 0, sizeof(context->m_DrawState));
        CHECK_HR_ERROR(hr);

        current_frame_resource.m_ScratchBuffer.Reset(context);
        // Safe to reset: SyncronizeFrame above waited on this slot's fence, so no in-flight
        // copies still reference ring memory.
        current_frame_resource.m_UploadRing.Reset();

        _context->m_AcquiredBackbufferWidth = context->m_BackBufferWidth;
        _context->m_AcquiredBackbufferHeight = context->m_BackBufferHeight;
        context->m_FrameBegun = 1;
        FlushPendingBufferUploads(context);
        context->m_ViewportChanged = 1;

        BeginRenderPass(context, context->m_MainRenderTarget);
    }

    static void DX12Flip(HContext _context)
    {
        DX12Context* context = (DX12Context*) _context;
        EndRenderPass(context);

        DX12FrameResource& current_frame_resource = context->m_FrameResources[context->m_CurrentFrameIndex];

        // Close the command list for recording
        HRESULT hr = context->m_CommandList->Close();

        // create an array of command lists (only one command list here)
        ID3D12CommandList* execute_cmd_lists[] = { context->m_CommandList };

        // execute the array of command lists
        context->m_CommandQueue->ExecuteCommandLists(DM_ARRAY_SIZE(execute_cmd_lists), execute_cmd_lists);

        hr = context->m_CommandQueue->Signal(current_frame_resource.m_Fence, current_frame_resource.m_FenceValue);
        CHECK_HR_ERROR(hr);

        DX12NativeEndFrame(context); // present

        context->m_FrameBegun = 0;
    }

    static inline bool IsRenderTargetBound(DX12Context* context, HRenderTarget rt)
    {
        RenderTarget* current_rt = GetAssetFromContainer<RenderTarget>(context->m_BaseContext.m_AssetHandleContainer, rt);
        return current_rt ? current_rt->m_IsBound : 0;
    }

    static inline uint32_t GetPitchFromMipMap(uint32_t pitch, uint8_t mipmap)
    {
        for (uint32_t i = 0; i < mipmap; ++i)
        {
            pitch /= 2;
        }
        return pitch;
    }

    struct TextureUploadLayer
    {
        D3D12_PLACED_SUBRESOURCE_FOOTPRINT m_Footprint;
        UINT                               m_Subresource;
        D3D12_RESOURCE_STATES              m_PreviousState;
    };

    // Match native narrow textures by filling missing color channels with zero and alpha with one.
    template <uint32_t ChannelCount, typename T>
    static void RepackTextureRowToRGBA(uint32_t width, const uint8_t* src, uint8_t* dst, T alpha)
    {
        T texel[4] = { 0, 0, 0, alpha };
        for (uint32_t x = 0; x < width; ++x)
        {
            memcpy(texel, src, ChannelCount * sizeof(T));
            memcpy(dst, texel, sizeof(texel));
            src += ChannelCount * sizeof(T);
            dst += sizeof(texel);
        }
    }

    // Dispatch once per row so each texel copy has a fixed byte count.
    template <typename T>
    static void RepackTextureRowToRGBA(uint32_t width, uint32_t src_texel_size, const uint8_t* src, uint8_t* dst, T alpha)
    {
        if (src_texel_size == sizeof(T))
        {
            RepackTextureRowToRGBA<1>(width, src, dst, alpha);
        }
        else if (src_texel_size == 2 * sizeof(T))
        {
            RepackTextureRowToRGBA<2>(width, src, dst, alpha);
        }
        else
        {
            assert(src_texel_size == 3 * sizeof(T));
            RepackTextureRowToRGBA<3>(width, src, dst, alpha);
        }
    }

    // Fills the upload heap from a tightly packed source holding exactly the requested layers.
    static void CopyTextureDataMipmapLevel(const TextureParams& params, TextureFormat storage_format,
                                           const dmArray<TextureUploadLayer>& layers, uint8_t* upload_data)
    {
        // The source is packed at the requested update extent (the sub-rectangle for a sub-update),
        // not at the full subresource, so deriving its pitch from the footprint would overread it.
        uint32_t src_row_pitch;
        uint32_t src_rows;
        uint32_t src_texel_size = 0;
        TextureFormatCompressedBlockSize block_size;
        const bool compressed = GetTextureFormatCompressedBlockSize(params.m_Format, &block_size);
        if (compressed)
        {
            src_row_pitch = ((params.m_Width  + block_size.m_Width  - 1) / block_size.m_Width) * block_size.m_ByteSize;
            src_rows      =  (params.m_Height + block_size.m_Height - 1) / block_size.m_Height;
        }
        else
        {
            src_texel_size = GetTextureFormatBitsPerPixel(params.m_Format) / 8;
            src_row_pitch = params.m_Width * src_texel_size;
            src_rows      = params.m_Height;
        }

        const uint8_t* pixels = (const uint8_t*) params.m_Data;
        uint64_t src_offset = 0;
        for (uint32_t i = 0; i < layers.Size(); ++i)
        {
            const D3D12_PLACED_SUBRESOURCE_FOOTPRINT& layout = layers[i].m_Footprint;
            const uint64_t dst_row_pitch = layout.Footprint.RowPitch;   // 256-byte aligned (padded), full width
            const uint32_t depth = dmMath::Min((uint32_t) layout.Footprint.Depth, dmMath::Max(1u, (uint32_t) params.m_Depth));
            const uint32_t dst_rows = compressed ?
                                      (layout.Footprint.Height + block_size.m_Height - 1) / block_size.m_Height : layout.Footprint.Height;

            uint8_t* dst = upload_data + layout.Offset;

            for (uint32_t z = 0; z < depth; ++z)
            {
                for (uint32_t row = 0; row < src_rows; ++row)
                {
                    const uint8_t* src_row = pixels + src_offset + (uint64_t) (z * src_rows + row) * src_row_pitch;
                    uint8_t* dst_row = dst + (uint64_t) (z * dst_rows + row) * dst_row_pitch;

                    if (storage_format == params.m_Format)
                    {
                        memcpy(dst_row, src_row, src_row_pitch);
                    }
                    else if (storage_format == TEXTURE_FORMAT_RGBA)
                    {
                        RepackTextureRowToRGBA(params.m_Width, src_texel_size, src_row, dst_row, (uint8_t) 255);
                    }
                    else if (storage_format == TEXTURE_FORMAT_RGBA16F)
                    {
                        RepackTextureRowToRGBA(params.m_Width, src_texel_size, src_row, dst_row, (uint16_t) 0x3c00); // Half-float 1.0
                    }
                    else
                    {
                        assert(storage_format == TEXTURE_FORMAT_RGBA32F);
                        RepackTextureRowToRGBA(params.m_Width, src_texel_size, src_row, dst_row, 1.0f);
                    }
                }
            }

            src_offset += (uint64_t) src_rows * src_row_pitch * depth;
        }
    }

    static HRESULT CreateCommandList(ID3D12Device* device, DX12OneTimeCommandList* cmd_list)
    {
        HRESULT hr = device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, DM_IID_PPV_ARGS(&cmd_list->m_CommandAllocator));
        if (FAILED(hr))
        {
            return hr;
        }

        return device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, cmd_list->m_CommandAllocator, NULL, DM_IID_PPV_ARGS(&cmd_list->m_CommandList));
    }

    static inline void CreateOneTimeCommandList(ID3D12Device* device, DX12OneTimeCommandList* cmd_list)
    {
        HRESULT hr = CreateCommandList(device, cmd_list);
        CHECK_HR_ERROR(hr);

        hr = device->CreateFence(0, D3D12_FENCE_FLAG_NONE, DM_IID_PPV_ARGS(&cmd_list->m_Fence));
        CHECK_HR_ERROR(hr);
    }

    static inline void DestroyOneTimeCommandList(DX12OneTimeCommandList* cmd_list)
    {
        if (cmd_list->m_Fence)
        {
            cmd_list->m_Fence->Release();
            cmd_list->m_Fence = 0;
        }
        if (cmd_list->m_CommandList)
        {
            cmd_list->m_CommandList->Release();
            cmd_list->m_CommandList = 0;
        }
        if (cmd_list->m_CommandAllocator)
        {
            cmd_list->m_CommandAllocator->Release();
            cmd_list->m_CommandAllocator = 0;
        }
    }

    static inline void ResetOneTimeCommandList(DX12OneTimeCommandList* cmd_list)
    {
        if (cmd_list->m_Fence)
            cmd_list->m_Fence->Release();
        cmd_list->m_CommandAllocator->Reset();
        cmd_list->m_CommandList->Reset(cmd_list->m_CommandAllocator, 0);
        cmd_list->m_Fence = 0;
    }

    static inline void SynchronizeOneTimeCommandList(ID3D12Device* device, ID3D12CommandQueue* queue, DX12OneTimeCommandList* cmd_list)
    {
        assert(cmd_list->m_Fence != 0);

        UINT64 fence_value = FENCE_VALUE_SYNCRONIZE_UPLOAD;
        HANDLE fence_event = CreateEventEx(nullptr, nullptr, 0, EVENT_MODIFY_STATE | SYNCHRONIZE);

        queue->Signal(cmd_list->m_Fence, fence_value);
        if (cmd_list->m_Fence->GetCompletedValue() != fence_value)
        {
            cmd_list->m_Fence->SetEventOnCompletion(fence_value, fence_event);
            WaitForSingleObject(fence_event, INFINITE);
        }
        CloseHandle(fence_event);
    }

    static bool TextureBufferUploadHelper(DX12Context* context, DX12Texture* texture, TextureFormat storage_format, const TextureParams& params)
    {
        const uint32_t target_mip = params.m_MipMap;
        if (target_mip >= texture->m_ResourceDesc.MipLevels)
        {
            dmLogError("DX12 texture update has an invalid mip");
            return false;
        }
        const bool is_volume = texture->m_ResourceDesc.Dimension == D3D12_RESOURCE_DIMENSION_TEXTURE3D;
        uint32_t layer_base;
        uint32_t total_layers;
        uint32_t layer_count;
        uint32_t depth;
        uint32_t mip_depth;
        if (is_volume)
        {
            layer_base = 0;
            total_layers = 1;
            layer_count = 1;
            depth = dmMath::Max(1u, (uint32_t) params.m_Depth);
            mip_depth = dmMath::Max(1u, (uint32_t) texture->m_ResourceDesc.DepthOrArraySize >> target_mip);
        }
        else
        {
            total_layers = texture->m_ResourceDesc.DepthOrArraySize;
            depth = 1;
            mip_depth = 1;
            if (params.m_SubUpdate)
            {
                layer_base = params.m_Slice;
                layer_count = dmMath::Max(1u, (uint32_t) params.m_LayerCount);
            }
            else
            {
                layer_base = 0;
                layer_count = total_layers;
            }
        }

        if (params.m_Z >= mip_depth || depth > mip_depth - params.m_Z)
        {
            dmLogError("DX12 texture update is outside the mip depth");
            return false;
        }
        if (target_mip >= texture->m_ResourceDesc.MipLevels || layer_base >= total_layers || layer_count > total_layers - layer_base)
        {
            dmLogError("DX12 texture update has an invalid mip or slice range");
            return false;
        }
        const uint32_t width = dmMath::Max(1u, (uint32_t) texture->m_ResourceDesc.Width >> target_mip);
        const uint32_t height = dmMath::Max(1u, texture->m_ResourceDesc.Height >> target_mip);
        if (!params.m_Width || !params.m_Height || params.m_X > width || params.m_Width > width - params.m_X ||
            params.m_Y > height || params.m_Height > height - params.m_Y)
        {
            dmLogError("DX12 texture update is outside the mip extent");
            return false;
        }

        // A full mip uses the entire footprint, including padding to whole compression blocks.
        const bool full_mip = params.m_Width == width && params.m_Height == height && depth == mip_depth;
        D3D12_BOX box = {};
        box.right = params.m_Width;
        box.bottom = params.m_Height;
        box.back = depth;

        TextureFormatCompressedBlockSize block;
        if (!full_mip && GetTextureFormatCompressedBlockSize(params.m_Format, &block))
        {
            if (params.m_X % block.m_Width || params.m_Y % block.m_Height ||
                (box.right % block.m_Width && params.m_X + box.right != width) ||
                (box.bottom % block.m_Height && params.m_Y + box.bottom != height))
            {
                dmLogError("Invalid compressed texture update at (%u, %u) of size %ux%u. Expected whole %ux%u blocks except at the mip edges.",
                           params.m_X, params.m_Y, box.right, box.bottom, block.m_Width, block.m_Height);
                return false;
            }

            // An edge block can contain fewer visible texels but is still copied as a whole block.
            box.right = DM_ALIGN(box.right, block.m_Width);
            box.bottom = DM_ALIGN(box.bottom, block.m_Height);
        }

        // RGB and RGB16F uploads historically clear their expanded texels when no data is supplied.
        if (!params.m_Data && params.m_Format != TEXTURE_FORMAT_RGB && params.m_Format != TEXTURE_FORMAT_RGB16F)
        {
            return true;
        }

        dmArray<TextureUploadLayer> layers;
        layers.SetCapacity(layer_count);
        layers.SetSize(layer_count);
        uint64_t total_upload_size = 0;
        for (uint32_t i = 0; i < layer_count; ++i)
        {
            TextureUploadLayer& layer = layers[i];
            layer.m_Subresource = D3D12CalcSubresource(target_mip, layer_base + i, 0, texture->m_ResourceDesc.MipLevels, total_layers);
            layer.m_PreviousState = texture->m_ResourceStates[layer.m_Subresource];
            UINT64 size = 0;
            context->m_Device->GetCopyableFootprints(&texture->m_ResourceDesc, layer.m_Subresource, 1, 0, &layer.m_Footprint, NULL, NULL, &size);
            layer.m_Footprint.Offset = DM_ALIGN(total_upload_size, D3D12_TEXTURE_DATA_PLACEMENT_ALIGNMENT);
            total_upload_size = layer.m_Footprint.Offset + size;
        }

        // Create upload heap
        D3D12_RESOURCE_DESC upload_desc = {};
        upload_desc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
        upload_desc.Alignment = D3D12_DEFAULT_RESOURCE_PLACEMENT_ALIGNMENT;
        upload_desc.Width = total_upload_size;
        upload_desc.Height = 1;
        upload_desc.DepthOrArraySize = 1;
        upload_desc.MipLevels = 1;
        upload_desc.Format = DXGI_FORMAT_UNKNOWN;
        upload_desc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
        upload_desc.SampleDesc.Count = 1;

        ID3D12Resource* upload_heap;
        HRESULT hr = context->m_Device->CreateCommittedResource(
            &CD3DX12_HEAP_PROPERTIES(D3D12_HEAP_TYPE_UPLOAD),
            D3D12_HEAP_FLAG_NONE,
            &upload_desc,
            D3D12_RESOURCE_STATE_GENERIC_READ,
            NULL,
            DM_IID_PPV_ARGS(&upload_heap));
        if (FAILED(hr))
        {
            OUTPUT_HRESULT(hr);
            return false;
        }

        uint8_t* upload_data = NULL;
        hr = upload_heap->Map(0, NULL, (void**)&upload_data);
        if (FAILED(hr))
        {
            upload_heap->Release();
            OUTPUT_HRESULT(hr);
            return false;
        }

        if (params.m_Data)
        {
            CopyTextureDataMipmapLevel(params, storage_format, layers, upload_data);
        }
        else
        {
            memset(upload_data, 0, total_upload_size);
        }

        ID3D12GraphicsCommandList* cmd_list = context->m_CommandList;
        DX12OneTimeCommandList one_time_cmd_list = {};
        if (!context->m_FrameBegun)
        {
            CreateOneTimeCommandList(context->m_Device, &one_time_cmd_list);
            cmd_list = one_time_cmd_list.m_CommandList;
        }

        // Copy per array slice
        for (uint32_t i = 0; i < layer_count; ++i)
        {
            const uint32_t subresource_index = layers[i].m_Subresource;
            TransitionTexture(cmd_list, texture, D3D12_RESOURCE_STATE_COPY_DEST, subresource_index, 1);

            D3D12_TEXTURE_COPY_LOCATION copy_dst = {};
            copy_dst.pResource                   = texture->m_Resource;
            copy_dst.Type                        = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
            copy_dst.SubresourceIndex            = subresource_index;

            D3D12_TEXTURE_COPY_LOCATION copy_src = {};
            copy_src.pResource                   = upload_heap;
            copy_src.Type                        = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
            copy_src.PlacedFootprint             = layers[i].m_Footprint;

            cmd_list->CopyTextureRegion(&copy_dst, params.m_X, params.m_Y, params.m_Z, &copy_src, full_mip ? NULL : &box);

            // A bound attachment can be cleared or drawn to again without restarting the render pass.
            D3D12_RESOURCE_STATES post_upload_state = D3D12_RESOURCE_STATE_GENERIC_READ;
            if (layers[i].m_PreviousState == D3D12_RESOURCE_STATE_RENDER_TARGET)
            {
                post_upload_state = D3D12_RESOURCE_STATE_RENDER_TARGET;
            }
            TransitionTexture(cmd_list, texture, post_upload_state, subresource_index, 1);
        }

        // Submit command list if needed
        if (context->m_FrameBegun)
        {
            upload_heap->Unmap(0, 0);
            DX12FrameResource& frame_resources = context->m_FrameResources[context->m_CurrentFrameIndex];
            if (frame_resources.m_ResourcesToDestroy.Full())
                frame_resources.m_ResourcesToDestroy.OffsetCapacity(8);
            frame_resources.m_ResourcesToDestroy.Push(upload_heap);
        }
        else
        {
            hr = cmd_list->Close();
            if (SUCCEEDED(hr))
            {
                ID3D12CommandList* execute_cmd_lists[] = { cmd_list };
                context->m_CommandQueue->ExecuteCommandLists(DM_ARRAY_SIZE(execute_cmd_lists), execute_cmd_lists);
                SynchronizeOneTimeCommandList(context->m_Device, context->m_CommandQueue, &one_time_cmd_list);
            }
            else
            {
                OUTPUT_HRESULT(hr);
                // The queue never executed the recorded transitions.
                for (uint32_t i = 0; i < layer_count; ++i)
                {
                    texture->m_ResourceStates[layers[i].m_Subresource] = layers[i].m_PreviousState;
                }
            }
            DestroyOneTimeCommandList(&one_time_cmd_list);
            upload_heap->Unmap(0, 0);
            upload_heap->Release();
        }
        return SUCCEEDED(hr);
    }

    static HRESULT CreateDeviceBuffer(DX12Context* context, DX12DeviceBuffer* device_buffer, uint32_t size, D3D12_RESOURCE_FLAGS resource_flags)
    {
        assert(device_buffer->m_Resource == 0x0);

        // create default heap
        // default heap is memory on the GPU. Only the GPU has access to this memory
        // To get data into this heap, we will have to upload the data using
        // an upload heap
        HRESULT hr = context->m_Device->CreateCommittedResource(
            &CD3DX12_HEAP_PROPERTIES(D3D12_HEAP_TYPE_DEFAULT), // a default heap
            D3D12_HEAP_FLAG_NONE,                              // no flags
            &CD3DX12_RESOURCE_DESC::Buffer(size, resource_flags),              // resource description for a buffer
            D3D12_RESOURCE_STATE_COMMON,                       // transition to COPY_DEST before the first upload
            NULL,                                              // optimized clear value must be null for this type of resource. used for render targets and depth/stencil buffers
            DM_IID_PPV_ARGS(&device_buffer->m_Resource));
        if (FAILED(hr))
        {
            return hr;
        }

        device_buffer->m_Resource->SetName(L"Vertex Buffer Resource Heap");
        device_buffer->m_Destroyed = 0;
        device_buffer->m_MappedDataPtr = 0;
        device_buffer->m_Capacity      = size;
        device_buffer->m_ResourceState = D3D12_RESOURCE_STATE_COMMON;
        return hr;
    }

    static void DeviceBufferUploadRangeHelper(DX12Context* context, DX12DeviceBuffer* device_buffer,
        uint32_t offset, uint32_t data_size, uint32_t buffer_size, const void* data,
        D3D12_RESOURCE_STATES state_before_copy, D3D12_RESOURCE_STATES state_after_copy, bool defer_preframe = false)
    {
        if (data_size == 0)
        {
            return;
        }

        if (offset > buffer_size)
        {
            // TODO: Should we warn in the logs?
            return;
        }

        if (data_size > (buffer_size - offset))
        {
            data_size = buffer_size - offset;

            // TODO: Should we warn in the logs?
        }

        ID3D12Resource* upload_heap    = 0;
        if (defer_preframe && !context->m_FrameBegun)
        {
            // GUI preparation runs before BeginFrame. Copy transient caller data now,
            // then use the next frame's fenced upload ring instead of a synchronous submission.
            const uint32_t data_offset = context->m_PendingBufferData.Size();
            if (data_offset + data_size > context->m_PendingBufferData.Capacity())
                context->m_PendingBufferData.SetCapacity(DM_ALIGN(data_offset + data_size, 8192));
            context->m_PendingBufferData.SetSize(data_offset + data_size);
            if (data)
                memcpy(context->m_PendingBufferData.Begin() + data_offset, data, data_size);
            else
                memset(context->m_PendingBufferData.Begin() + data_offset, 0, data_size);
            DX12PendingBufferUpload upload;
            upload.m_Resource = device_buffer->m_Resource;
            upload.m_Offset = offset;
            upload.m_DataSize = data_size;
            upload.m_BufferSize = buffer_size;
            upload.m_DataOffset = data_offset;
            upload.m_StateBefore = state_before_copy;
            upload.m_StateAfter = state_after_copy;
            upload.m_Resource->AddRef();
            if (context->m_PendingBufferUploads.Full())
                context->m_PendingBufferUploads.OffsetCapacity(8);
            context->m_PendingBufferUploads.Push(upload);
            device_buffer->m_ResourceState = state_after_copy;
            return;
        }
        uint32_t        upload_offset  = 0;
        uint8_t*        mapped_data    = 0;
        bool            using_ring     = false;

        // In-frame path: sub-alloc from the persistently-mapped per-frame upload ring.
        // This avoids a CreateCommittedResource + deferred Release on every call.
        if (context->m_FrameBegun)
        {
            DX12FrameResource& fr = context->m_FrameResources[context->m_CurrentFrameIndex];
            D3D12_GPU_VIRTUAL_ADDRESS gpu_addr = 0;
            if (fr.m_UploadRing.Allocate(data_size, 16, &mapped_data, &gpu_addr, &upload_offset, &upload_heap))
            {
                using_ring = true;
            }
        }

        // Fallback (pre-frame or oversized allocation): one-shot committed upload heap.
        if (!using_ring)
        {
            HRESULT hr = context->m_Device->CreateCommittedResource(
                &CD3DX12_HEAP_PROPERTIES(D3D12_HEAP_TYPE_UPLOAD),
                D3D12_HEAP_FLAG_NONE,
                &CD3DX12_RESOURCE_DESC::Buffer(data_size),
                D3D12_RESOURCE_STATE_GENERIC_READ,
                NULL,
                DM_IID_PPV_ARGS(&upload_heap));
            CHECK_HR_ERROR(hr);

            upload_heap->SetName(L"Buffer Upload Resource Heap");

            hr = upload_heap->Map(0, 0, (void**)&mapped_data);
            CHECK_HR_ERROR(hr);
            upload_offset = 0;
        }

        if (data)
        {
            memcpy(mapped_data, data, data_size);
        }
        else
        {
            // New buffer. want to alloc size, but have no data yet
            memset(mapped_data, 0, data_size);
        }

        if (!using_ring)
        {
            upload_heap->Unmap(0, 0);
        }

        ID3D12GraphicsCommandList* cmd_list = context->m_CommandList;

        DX12OneTimeCommandList one_time_cmd_list = {};
        if (!context->m_FrameBegun)
        {
            CreateOneTimeCommandList(context->m_Device, &one_time_cmd_list);
            cmd_list = one_time_cmd_list.m_CommandList;
        }

        if (state_before_copy != D3D12_RESOURCE_STATE_COPY_DEST)
        {
            cmd_list->ResourceBarrier(1, &CD3DX12_RESOURCE_BARRIER::Transition(device_buffer->m_Resource, state_before_copy, D3D12_RESOURCE_STATE_COPY_DEST));
        }
        cmd_list->CopyBufferRegion(device_buffer->m_Resource, offset, upload_heap, upload_offset, data_size);
        if (state_after_copy != D3D12_RESOURCE_STATE_COPY_DEST)
        {
            cmd_list->ResourceBarrier(1, &CD3DX12_RESOURCE_BARRIER::Transition(device_buffer->m_Resource, D3D12_RESOURCE_STATE_COPY_DEST, state_after_copy));
        }

        device_buffer->m_ResourceState = state_after_copy;

        if (context->m_FrameBegun)
        {
            if (!using_ring)
            {
                DX12FrameResource& fr = context->m_FrameResources[context->m_CurrentFrameIndex];
                if (fr.m_ResourcesToDestroy.Full())
                    fr.m_ResourcesToDestroy.OffsetCapacity(8);
                fr.m_ResourcesToDestroy.Push(upload_heap);
            }
        }
        else
        {
            cmd_list->Close();
            ID3D12CommandList* execute_cmd_lists[] = { cmd_list };
            context->m_CommandQueue->ExecuteCommandLists(DM_ARRAY_SIZE(execute_cmd_lists), execute_cmd_lists);

            SynchronizeOneTimeCommandList(context->m_Device, context->m_CommandQueue, &one_time_cmd_list);
            DestroyOneTimeCommandList(&one_time_cmd_list);
            upload_heap->Release();
        }
    }

    static void DeviceBufferUploadHelper(DX12Context* context, DX12DeviceBuffer* device_buffer, const void* data, uint32_t data_size)
    {
        if (data_size == 0)
        {
            return;
        }

        D3D12_RESOURCE_STATES state_before_copy = device_buffer->m_ResourceState;

        // Only (re)allocate the default heap when we must. Reuse the existing GPU resource
        // whenever the new upload fits, which avoids a CreateCommittedResource call and the
        // deferred release on every SetBufferData when sizes are stable across frames.
        if (device_buffer->m_Destroyed || device_buffer->m_Resource == 0x0)
        {
            HRESULT hr = CreateDeviceBuffer(context, device_buffer, data_size, D3D12_RESOURCE_FLAG_NONE);
            CHECK_HR_ERROR(hr);
            state_before_copy = D3D12_RESOURCE_STATE_COMMON;
        }
        else if (device_buffer->m_Capacity < data_size)
        {
            DestroyResourceDeferred(context->m_FrameResources[context->m_CurrentFrameIndex], device_buffer);
            HRESULT hr = CreateDeviceBuffer(context, device_buffer, data_size, D3D12_RESOURCE_FLAG_NONE);
            CHECK_HR_ERROR(hr);
            state_before_copy = D3D12_RESOURCE_STATE_COMMON;
        }

        // Null data reserves storage; callers such as particles populate it with sub-updates.
        // Its contents are undefined, so uploading zeros only wastes CPU and GPU bandwidth.
        if (data)
            DeviceBufferUploadRangeHelper(context, device_buffer, 0, data_size, device_buffer->m_Capacity, data, state_before_copy, DM_DX12_RESOURCE_STATE_BUFFER_READ, true);
        device_buffer->m_DataSize = data_size;
        device_buffer->m_Base.m_Size = data_size;
    }

    static void DeviceBufferUploadSubDataHelper(DX12Context* context, DX12DeviceBuffer* device_buffer, uint32_t offset, uint32_t data_size, const void* data)
    {
        if (data_size == 0)
        {
            return;
        }

        DeviceBufferUploadRangeHelper(context, device_buffer, offset, data_size, device_buffer->m_Base.m_Size, data, device_buffer->m_ResourceState, DM_DX12_RESOURCE_STATE_BUFFER_READ, true);
    }

    void FlushPendingBufferUploads(DX12Context* context)
    {
        assert(context->m_FrameBegun);
        DX12FrameResource& frame = context->m_FrameResources[context->m_CurrentFrameIndex];
        for (uint32_t i = 0; i < context->m_PendingBufferUploads.Size(); ++i)
        {
            const DX12PendingBufferUpload& upload = context->m_PendingBufferUploads[i];
            DX12DeviceBuffer buffer = {};
            buffer.m_Resource = upload.m_Resource;
            DeviceBufferUploadRangeHelper(context, &buffer, upload.m_Offset, upload.m_DataSize, upload.m_BufferSize,
                context->m_PendingBufferData.Begin() + upload.m_DataOffset, upload.m_StateBefore, upload.m_StateAfter);
            // Keep the destination alive even if its buffer was deleted before BeginFrame.
            if (frame.m_ResourcesToDestroy.Full())
                frame.m_ResourcesToDestroy.OffsetCapacity(8);
            frame.m_ResourcesToDestroy.Push(upload.m_Resource);
        }
        context->m_PendingBufferUploads.SetSize(0);
        context->m_PendingBufferData.SetSize(0);
    }

    static void CreateConstantBuffer(DX12Context* context, DX12DeviceBuffer* buffer, uint32_t size)
    {
        uint32_t aligned_size = DM_ALIGN(size, 256);

        HRESULT hr = context->m_Device->CreateCommittedResource(
            &CD3DX12_HEAP_PROPERTIES(D3D12_HEAP_TYPE_UPLOAD),
            D3D12_HEAP_FLAG_NONE,
            &CD3DX12_RESOURCE_DESC::Buffer(aligned_size),
            D3D12_RESOURCE_STATE_GENERIC_READ,
            NULL,
            DM_IID_PPV_ARGS(&buffer->m_Resource));
        CHECK_HR_ERROR(hr);

        buffer->m_Resource->Map(0, NULL, (void**)&buffer->m_MappedDataPtr);
        buffer->m_DataSize = aligned_size;
        buffer->m_Capacity = aligned_size;
        buffer->m_Base.m_Size = aligned_size;
    }

    static HUniformBuffer DX12NewUniformBuffer(HContext _context, UniformBufferLayout layout, uint32_t size)
    {
        DX12Context* context = (DX12Context*) _context;
        DX12UniformBuffer* ubo = new DX12UniformBuffer();
        ubo->m_BaseUniformBuffer.m_Layout       = layout;
        ubo->m_BaseUniformBuffer.m_Size         = size;
        ubo->m_BaseUniformBuffer.m_BoundSet     = UNUSED_BINDING_OR_SET;
        ubo->m_BaseUniformBuffer.m_BoundBinding = UNUSED_BINDING_OR_SET;

        CreateConstantBuffer(context, &ubo->m_DeviceBuffer, size);

        return (HUniformBuffer) ubo;
    }

    static void DX12SetUniformBuffer(HContext _context, HUniformBuffer uniform_buffer, uint32_t offset, uint32_t size, const void* data)
    {
        DX12UniformBuffer* ubo = (DX12UniformBuffer*)uniform_buffer;
        assert(offset + size <= ubo->m_BaseUniformBuffer.m_Size);
        memcpy(ubo->m_DeviceBuffer.m_MappedDataPtr + offset, data, size);
    }

    static void DX12DisableUniformBuffer(HContext _context, HUniformBuffer uniform_buffer)
    {
        DX12Context* context = (DX12Context*)_context;
        DX12UniformBuffer* ubo = (DX12UniformBuffer*) uniform_buffer;

        for (uint32_t set = 0; set < MAX_SET_COUNT; ++set)
        {
            for (uint32_t binding = 0; binding < MAX_BINDINGS_PER_SET_COUNT; ++binding)
            {
                if (context->m_CurrentUniformBuffers[set][binding] == ubo)
                {
                    context->m_CurrentUniformBuffers[set][binding] = 0;
                }
            }
        }

        ubo->m_BaseUniformBuffer.m_BoundSet     = UNUSED_BINDING_OR_SET;
        ubo->m_BaseUniformBuffer.m_BoundBinding = UNUSED_BINDING_OR_SET;
    }

    static void DX12EnableUniformBuffer(HContext _context, HUniformBuffer uniform_buffer, uint32_t binding, uint32_t set)
    {
        DX12Context* context = (DX12Context*) _context;
        DX12UniformBuffer* ubo = (DX12UniformBuffer*) uniform_buffer;

        if (ubo)
        {
            ubo->m_BaseUniformBuffer.m_BoundBinding = binding;
            ubo->m_BaseUniformBuffer.m_BoundSet     = set;
        }

        context->m_CurrentUniformBuffers[set][binding] = ubo;
    }

    static HUniformBuffer DX12GetBoundUniformBuffer(HContext _context, uint32_t set, uint32_t binding)
    {
        DX12Context* context = (DX12Context*) _context;
        return (HUniformBuffer) context->m_CurrentUniformBuffers[set][binding];
    }

    static void DX12DeleteUniformBuffer(HContext _context, HUniformBuffer uniform_buffer)
    {
        DX12Context* context = (DX12Context*) _context;
        DX12UniformBuffer* ubo = (DX12UniformBuffer*) uniform_buffer;

        DX12DisableUniformBuffer(_context, uniform_buffer);
        DestroyResourceDeferred(context->m_FrameResources[context->m_CurrentFrameIndex], &ubo->m_DeviceBuffer);

        delete ubo;
    }

    static void DX12UploadStorageBuffer(DX12Context* context, DX12StorageBuffer* buffer, uint32_t offset, uint32_t size, const void* data)
    {
        DeviceBufferUploadRangeHelper(context,
                                      &buffer->m_DeviceBuffer,
                                      offset,
                                      size,
                                      buffer->m_DeviceBuffer.m_Capacity,
                                      data,
                                      buffer->m_DeviceBuffer.m_ResourceState,
                                      D3D12_RESOURCE_STATE_COMMON);
    }

    static HStorageBuffer DX12NewStorageBuffer(HContext _context, uint32_t size, const void* data, BufferUsage buffer_usage)
    {
        DX12Context* context = (DX12Context*) _context;
        DX12StorageBuffer* buffer = new DX12StorageBuffer();
        memset(buffer, 0, sizeof(DX12StorageBuffer));

        buffer->m_BaseStorageBuffer.m_Size  = size;
        buffer->m_BaseStorageBuffer.m_Usage = buffer_usage;
        HRESULT hr = CreateDeviceBuffer(context, &buffer->m_DeviceBuffer, size, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS);
        if (FAILED(hr))
        {
            dmLogOnceError("DX12 failed to allocate a %u-byte storage buffer (HRESULT 0x%08x).", size, (unsigned int)hr);
            delete buffer;
            return 0;
        }
        buffer->m_DeviceBuffer.m_Base.m_Size = size;
        buffer->m_DeviceBuffer.m_DataSize    = size;
        DX12UploadStorageBuffer(context, buffer, 0, size, data);

        return (HStorageBuffer) buffer;
    }

    static void DX12DisableStorageBuffer(HContext _context, HStorageBuffer storage_buffer)
    {
        DX12Context* context = (DX12Context*) _context;
        DX12StorageBuffer* buffer = (DX12StorageBuffer*) storage_buffer;

        for (uint32_t set = 0; set < MAX_SET_COUNT; ++set)
        {
            for (uint32_t binding = 0; binding < MAX_BINDINGS_PER_SET_COUNT; ++binding)
            {
                if (context->m_CurrentStorageBuffers[set][binding] == buffer)
                {
                    context->m_CurrentStorageBuffers[set][binding] = 0;
                }
            }
        }
    }

    static void DX12DeleteStorageBuffer(HContext _context, HStorageBuffer storage_buffer)
    {
        DX12Context* context = (DX12Context*) _context;
        DX12StorageBuffer* buffer = (DX12StorageBuffer*) storage_buffer;

        DX12DisableStorageBuffer(_context, storage_buffer);
        DestroyResourceDeferred(context->m_FrameResources[context->m_CurrentFrameIndex], &buffer->m_DeviceBuffer);
        delete buffer;
    }

    static void DX12SetStorageBufferData(HContext _context, HStorageBuffer storage_buffer, uint32_t size, const void* data, BufferUsage buffer_usage)
    {
        DX12Context* context = (DX12Context*) _context;
        DX12StorageBuffer* buffer = (DX12StorageBuffer*) storage_buffer;

        if (buffer->m_DeviceBuffer.m_Resource == 0 || buffer->m_DeviceBuffer.m_Capacity < size)
        {
            DX12DeviceBuffer replacement = {};
            HRESULT hr = CreateDeviceBuffer(context, &replacement, size, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS);
            if (FAILED(hr))
            {
                dmLogOnceError("DX12 failed to resize a %u-byte storage buffer (HRESULT 0x%08x).", size, (unsigned int)hr);
                return;
            }
            DestroyResourceDeferred(context->m_FrameResources[context->m_CurrentFrameIndex], &buffer->m_DeviceBuffer);
            buffer->m_DeviceBuffer = replacement;
        }

        buffer->m_BaseStorageBuffer.m_Size  = size;
        buffer->m_BaseStorageBuffer.m_Usage = buffer_usage;
        buffer->m_DeviceBuffer.m_Base.m_Size = size;
        buffer->m_DeviceBuffer.m_DataSize    = size;
        DX12UploadStorageBuffer(context, buffer, 0, size, data);
    }

    static void DX12SetStorageBufferSubData(HContext _context, HStorageBuffer storage_buffer, uint32_t offset, uint32_t size, const void* data)
    {
        DX12StorageBuffer* buffer = (DX12StorageBuffer*) storage_buffer;
        assert(offset + size <= buffer->m_BaseStorageBuffer.m_Size);
        DX12UploadStorageBuffer((DX12Context*) _context, buffer, offset, size, data);
    }

    static uint32_t DX12GetStorageBufferSize(HContext, HStorageBuffer storage_buffer)
    {
        return ((DX12StorageBuffer*) storage_buffer)->m_BaseStorageBuffer.m_Size;
    }

    static HVertexBuffer DX12GetStorageBufferVertexView(HContext, HStorageBuffer storage_buffer)
    {
        // Bind the same device allocation as a vertex stream. All views share its resource state.
        return (HVertexBuffer)(&((DX12StorageBuffer*)storage_buffer)->m_DeviceBuffer);
    }

    static HStorageBuffer DX12GetBoundStorageBuffer(HContext _context, uint32_t set, uint32_t binding)
    {
        DX12Context* context = (DX12Context*)_context;
        return (HStorageBuffer)context->m_CurrentStorageBuffers[set][binding];
    }

    static void DX12EnableStorageBuffer(HContext _context, HStorageBuffer storage_buffer, uint32_t binding, uint32_t set)
    {
        assert(set < MAX_SET_COUNT && binding < MAX_BINDINGS_PER_SET_COUNT);
        DX12Context* context = (DX12Context*) _context;
        context->m_CurrentStorageBuffers[set][binding] = (DX12StorageBuffer*) storage_buffer;
    }

    static HVertexBuffer DX12NewVertexBuffer(HContext _context, uint32_t size, const void* data, BufferUsage buffer_usage)
    {
        DX12Context* context        = (DX12Context*) _context;
        DX12VertexBuffer* vx_buffer = new DX12VertexBuffer();
        memset(vx_buffer, 0, sizeof(DX12VertexBuffer));

        if (size > 0)
        {
            DeviceBufferUploadHelper(context, &vx_buffer->m_DeviceBuffer, data, size);
        }

        return (HVertexBuffer) vx_buffer;
    }

    static void DX12DeleteVertexBuffer(HVertexBuffer buffer)
    {
        DX12VertexBuffer* buffer_ptr = (DX12VertexBuffer*) buffer;
        DestroyResourceDeferred(g_DX12Context->m_FrameResources[g_DX12Context->m_CurrentFrameIndex], &buffer_ptr->m_DeviceBuffer);
    }

    static void DX12SetVertexBufferData(HVertexBuffer _buffer, uint32_t size, const void* data, BufferUsage buffer_usage)
    {
        DM_PROFILE(__FUNCTION__);

        if (size == 0)
        {
            return;
        }

        DX12VertexBuffer* vx_buffer = (DX12VertexBuffer*) _buffer;
        // DeviceBufferUploadHelper keeps the existing GPU resource when it fits and only grows
        // on demand, so we deliberately avoid pre-destroying the buffer here.
        DeviceBufferUploadHelper(g_DX12Context, &vx_buffer->m_DeviceBuffer, data, size);
    }

    static void DX12SetVertexBufferSubData(HVertexBuffer buffer, uint32_t offset, uint32_t size, const void* data)
    {
        DM_PROFILE(__FUNCTION__);
        assert(buffer != 0);

        DX12VertexBuffer* vx_buffer = (DX12VertexBuffer*) buffer;
        DeviceBufferUploadSubDataHelper(g_DX12Context, &vx_buffer->m_DeviceBuffer, offset, size, data);
    }

    static uint32_t DX12GetMaxElementsVertices(HContext context)
    {
        const uint32_t num_bits = D3D12_REQ_DRAW_VERTEX_COUNT_2_TO_EXP; // D3D12_REQ_DRAW_VERTEX_COUNT_2_TO_EXP=32
        const uint64_t v = (1ULL << num_bits) - 1ULL; // The max value for a given number of bits. 32 bits -> 0xFFFFFFFF
        return num_bits == 32 ? 0xFFFFFFFFu : (uint32_t)v;
    }

    static HIndexBuffer DX12NewIndexBuffer(HContext _context, uint32_t size, const void* data, BufferUsage buffer_usage)
    {
        DX12Context* context       = (DX12Context*) _context;
        DX12IndexBuffer* ix_buffer = new DX12IndexBuffer();
        memset(ix_buffer, 0, sizeof(DX12IndexBuffer));

        if (size > 0)
        {
            DeviceBufferUploadHelper(context, &ix_buffer->m_DeviceBuffer, data, size);
        }

        return (HIndexBuffer) ix_buffer;
    }

    static void DX12DeleteIndexBuffer(HIndexBuffer buffer)
    {
        DX12IndexBuffer* buffer_ptr = (DX12IndexBuffer*) buffer;
        DestroyResourceDeferred(g_DX12Context->m_FrameResources[g_DX12Context->m_CurrentFrameIndex], &buffer_ptr->m_DeviceBuffer);
    }

    static void DX12SetIndexBufferData(HIndexBuffer buffer, uint32_t size, const void* data, BufferUsage buffer_usage)
    {
        DM_PROFILE(__FUNCTION__);

        if (size == 0)
        {
            return;
        }

        DX12IndexBuffer* ix_buffer = (DX12IndexBuffer*) buffer;
        // See DX12SetVertexBufferData: DeviceBufferUploadHelper reuses the existing GPU resource
        // whenever it fits, so we don't pre-destroy here anymore.
        DeviceBufferUploadHelper(g_DX12Context, &ix_buffer->m_DeviceBuffer, data, size);
    }

    static void DX12SetIndexBufferSubData(HIndexBuffer buffer, uint32_t offset, uint32_t size, const void* data)
    {
        DM_PROFILE(__FUNCTION__);
        assert(buffer != 0);
        DX12IndexBuffer* ix_buffer = (DX12IndexBuffer*) buffer;
        DeviceBufferUploadSubDataHelper(g_DX12Context, &ix_buffer->m_DeviceBuffer, offset, size, data);
    }

    static bool DX12IsIndexBufferFormatSupported(HContext context, IndexBufferFormat format)
    {
        return true;
    }

    static uint32_t DX12GetMaxElementsIndices(HContext context)
    {
        const uint32_t num_bits = D3D12_REQ_DRAWINDEXED_INDEX_COUNT_2_TO_EXP; // D3D12_REQ_DRAWINDEXED_INDEX_COUNT_2_TO_EXP=32
        const uint64_t v = (1ULL << num_bits) - 1ULL; // The max value for a given number of bits. 32 bits -> 0xFFFFFFFF
        return num_bits == 32 ? 0xFFFFFFFFu : (uint32_t)v;
    }

    static HVertexDeclaration DX12NewVertexDeclaration(HContext context, HVertexStreamDeclaration stream_declaration)
    {
        VertexDeclaration* vd = new VertexDeclaration;
        memset(vd, 0, sizeof(VertexDeclaration));

        uint32_t stream_count = stream_declaration->m_Streams.Size();
        vd->m_Streams = new VertexDeclaration::Stream[stream_count];
        vd->m_Stride = 0;

        for (uint32_t i=0; i<stream_count; i++)
        {
            vd->m_Streams[i].m_NameHash  = stream_declaration->m_Streams[i].m_NameHash;
            vd->m_Streams[i].m_Location  = -1;
            vd->m_Streams[i].m_Size      = stream_declaration->m_Streams[i].m_Size;
            vd->m_Streams[i].m_Type      = stream_declaration->m_Streams[i].m_Type;
            vd->m_Streams[i].m_Normalize = stream_declaration->m_Streams[i].m_Normalize;
            vd->m_Streams[i].m_Offset    = vd->m_Stride;
            vd->m_Streams[i].m_Reserved0 = 0;
            memset(vd->m_Streams[i].m_Reserved1, 0, sizeof(vd->m_Streams[i].m_Reserved1));

            vd->m_Stride += stream_declaration->m_Streams[i].m_Size * GetTypeSize(stream_declaration->m_Streams[i].m_Type);
        }
        vd->m_StreamCount = stream_count;
        vd->m_StepFunction = stream_declaration->m_StepFunction;

        return vd;
    }

    static HVertexDeclaration DX12NewVertexDeclarationStride(HContext context, HVertexStreamDeclaration stream_declaration, uint32_t stride)
    {
        HVertexDeclaration vd = DX12NewVertexDeclaration(context, stream_declaration);
        vd->m_Stride = stride;
        return vd;
    }

    static void DX12EnableVertexBuffer(HContext _context, HVertexBuffer vertex_buffer, uint32_t binding_index)
    {
        DX12Context* context                          = (DX12Context*) _context;
        context->m_CurrentVertexBuffer[binding_index] = (DX12VertexBuffer*) vertex_buffer;
    }

    static void DX12DisableVertexBuffer(HContext _context, HVertexBuffer vertex_buffer)
    {
        DX12Context* context = (DX12Context*) _context;
        for (int i = 0; i < MAX_VERTEX_BUFFERS; ++i)
        {
            if (context->m_CurrentVertexBuffer[i] == (DX12VertexBuffer*) vertex_buffer)
            {
                context->m_CurrentVertexBuffer[i]       = 0;
                context->m_CurrentVertexBufferOffset[i] = 0;
            }
        }
    }

    static void DX12EnableVertexDeclaration(HContext _context, HVertexDeclaration vertex_declaration, uint32_t binding_index, uint32_t base_offset, HProgram program)
    {
        DX12Context* context            = (DX12Context*) _context;
        DX12ShaderProgram* program_ptr  = (DX12ShaderProgram*) program;

        VertexDeclaration* resolved = &context->m_MainVertexDeclaration[binding_index];
        ResolveVertexDeclaration(vertex_declaration, program_ptr->m_BaseProgram.m_ShaderMeta.m_Inputs,
                                 context->m_MainVertexDeclarationStreams[binding_index], resolved);
        context->m_EnabledVertexDeclarations[binding_index] = vertex_declaration;
        context->m_CurrentVertexDeclaration[binding_index]  = resolved;
        context->m_CurrentVertexBufferOffset[binding_index]  = base_offset;
    }

    static void DX12DisableVertexDeclaration(HContext _context, HVertexDeclaration vertex_declaration)
    {
        DX12Context* context = (DX12Context*) _context;
        for (int i = 0; i < MAX_VERTEX_BUFFERS; ++i)
        {
            if (context->m_EnabledVertexDeclarations[i] == vertex_declaration)
            {
                context->m_EnabledVertexDeclarations[i] = 0;
                context->m_CurrentVertexDeclaration[i]  = 0;
                context->m_CurrentVertexBufferOffset[i] = 0;
            }
        }
    }

    static inline D3D_PRIMITIVE_TOPOLOGY GetPrimitiveTopology(PrimitiveType prim_type)
    {
        switch (prim_type)
        {
            case PRIMITIVE_LINES:          return D3D_PRIMITIVE_TOPOLOGY_LINELIST;
            case PRIMITIVE_TRIANGLES:      return D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST;
            case PRIMITIVE_TRIANGLE_STRIP: return D3D_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP;
            default: break;
        }
        return D3D_PRIMITIVE_TOPOLOGY_UNDEFINED;
    }

    static inline DXGI_FORMAT GetDXGIFormat(Type type, uint16_t size, bool normalized)
    {
        /*
        // undefined formats:
        // DXGI_FORMAT_R8G8B8_SNORM
        // DXGI_FORMAT_R8G8B8_SINT
        // DXGI_FORMAT_R8G8B8_UNORM
        // DXGI_FORMAT_R8G8B8_UINT
        // DXGI_FORMAT_R16G16B16_SNORM
        // DXGI_FORMAT_R16G16B16_SINT
        // DXGI_FORMAT_R16G16B16_UNORM
        // DXGI_FORMAT_R16G16B16_UINT
        */
        if (type == TYPE_FLOAT)
        {
            switch (size)
            {
                case 1: return DXGI_FORMAT_R32_FLOAT;
                case 2: return DXGI_FORMAT_R32G32_FLOAT;
                case 3: return DXGI_FORMAT_R32G32B32_FLOAT;
                case 4: return DXGI_FORMAT_R32G32B32A32_FLOAT;
                case 9: return DXGI_FORMAT_R32G32B32_FLOAT;
                case 16: return DXGI_FORMAT_R32G32B32A32_FLOAT;
                default: break;
            }
        }
        else if (type == TYPE_INT)
        {
            switch (size)
            {
                case 1: return DXGI_FORMAT_R32_SINT;
                case 2: return DXGI_FORMAT_R32G32_SINT;
                case 3: return DXGI_FORMAT_R32G32B32_SINT;
                case 4: return DXGI_FORMAT_R32G32B32A32_SINT;
                case 9: return DXGI_FORMAT_R32G32B32_SINT;
                case 16: return DXGI_FORMAT_R32G32B32A32_SINT;
                default: break;
            }
        }
        else if (type == TYPE_UNSIGNED_INT)
        {
            switch (size)
            {
                case 1: return DXGI_FORMAT_R32_UINT;
                case 2: return DXGI_FORMAT_R32G32_UINT;
                case 3: return DXGI_FORMAT_R32G32B32_UINT;
                case 4: return DXGI_FORMAT_R32G32B32A32_UINT;
                case 9: return DXGI_FORMAT_R32G32B32_UINT;
                case 16: return DXGI_FORMAT_R32G32B32A32_UINT;
                default: break;
            }
        }
        else if (type == TYPE_BYTE)
        {
            switch (size)
            {
                case 1: return normalized ? DXGI_FORMAT_R8_SNORM : DXGI_FORMAT_R8_SINT;
                case 2: return normalized ? DXGI_FORMAT_R8G8_SNORM : DXGI_FORMAT_R8G8_SINT;
                case 4: return normalized ? DXGI_FORMAT_R8G8B8A8_SNORM : DXGI_FORMAT_R8G8B8A8_SINT;
                case 16: return normalized ? DXGI_FORMAT_R8G8B8A8_SNORM : DXGI_FORMAT_R8G8B8A8_SINT;
                default: break;
            }
        }
        else if (type == TYPE_UNSIGNED_BYTE)
        {
            switch (size)
            {
                case 1: return normalized ? DXGI_FORMAT_R8_UNORM : DXGI_FORMAT_R8_UINT;
                case 2: return normalized ? DXGI_FORMAT_R8G8_UNORM : DXGI_FORMAT_R8G8_UINT;
                case 4: return normalized ? DXGI_FORMAT_R8G8B8A8_UNORM : DXGI_FORMAT_R8G8B8A8_UINT;
                case 16: return normalized ? DXGI_FORMAT_R8G8B8A8_UNORM : DXGI_FORMAT_R8G8B8A8_UINT;
                default: break;
            }
        }
        else if (type == TYPE_SHORT)
        {
            switch (size)
            {
                case 1: return normalized ? DXGI_FORMAT_R16_SNORM : DXGI_FORMAT_R16_SINT;
                case 2: return normalized ? DXGI_FORMAT_R16G16_SNORM : DXGI_FORMAT_R16G16_SINT;
                case 4: return normalized ? DXGI_FORMAT_R16G16B16A16_SNORM : DXGI_FORMAT_R16G16B16A16_SINT;
                case 16: return normalized ? DXGI_FORMAT_R16G16B16A16_SNORM : DXGI_FORMAT_R16G16B16A16_SINT;
                default: break;
            }
        }
        else if (type == TYPE_UNSIGNED_SHORT)
        {
            switch (size)
            {
                case 1: return normalized ? DXGI_FORMAT_R16_UNORM : DXGI_FORMAT_R16_UINT;
                case 2: return normalized ? DXGI_FORMAT_R16G16_UNORM : DXGI_FORMAT_R16G16_UINT;
                case 4: return normalized ? DXGI_FORMAT_R16G16B16A16_UNORM : DXGI_FORMAT_R16G16B16A16_UINT;
                case 16: return normalized ? DXGI_FORMAT_R16G16B16A16_UNORM : DXGI_FORMAT_R16G16B16A16_UINT;
                default: break;
            }
        }
        else if (type == TYPE_FLOAT_MAT4 || type == TYPE_FLOAT_MAT3 || type == TYPE_FLOAT_MAT2)
        {
            return DXGI_FORMAT_R32_FLOAT;
        }
        else if (type == TYPE_FLOAT_VEC4)
        {
            return DXGI_FORMAT_R32G32B32A32_FLOAT;
        }

        dmLogError("DX12 vertex format mapping unsupported: type=%s size=%u normalized=%d", GetGraphicsTypeLiteral(type), size, normalized ? 1 : 0);
        return DXGI_FORMAT_UNKNOWN;
    }

    static const ShaderResourceBinding* GetVertexShaderInputForStream(const DX12ShaderProgram* program, const VertexDeclaration::Stream& stream)
    {
        if (!program)
            return 0;

        const dmArray<ShaderResourceBinding>& inputs = program->m_BaseProgram.m_ShaderMeta.m_Inputs;
        const ShaderResourceBinding* location_match = 0;

        for (uint32_t i = 0; i < inputs.Size(); ++i)
        {
            const ShaderResourceBinding& input = inputs[i];
            if ((input.m_StageFlags & SHADER_STAGE_FLAG_VERTEX) == 0)
                continue;

            if (stream.m_NameHash != 0 && input.m_NameHash == stream.m_NameHash)
                return &input;

            if (stream.m_Location >= 0 && input.m_Binding == (uint16_t)stream.m_Location)
                location_match = &input;
        }

        // Fallback to location only if this stream doesn't have a stable name hash.
        // This avoids stale stream/program bindings from colliding on reused locations.
        return stream.m_NameHash == 0 ? location_match : 0;
    }

    static uint32_t GetMatrixVertexInputVectorCount(const ShaderResourceBinding* input)
    {
        if (!input)
            return 0;

        const Type graphics_type = ShaderDataTypeToGraphicsType(input->m_Type.m_ShaderType);
        switch (graphics_type)
        {
            case TYPE_FLOAT_MAT2: return 2;
            case TYPE_FLOAT_MAT3: return 3;
            case TYPE_FLOAT_MAT4: return 4;
            default: return 0;
        }
    }

    static inline D3D12_CULL_MODE GetCullMode(const PipelineState& state)
    {
        if (state.m_CullFaceEnabled)
        {
            if (state.m_CullFaceType == FACE_TYPE_BACK)
                return D3D12_CULL_MODE_BACK;
            else if (state.m_CullFaceType == FACE_TYPE_FRONT)
                return D3D12_CULL_MODE_FRONT;
            // FRONT_AND_BACK triangles are discarded by the scissor in DrawSetup.
        }
        return D3D12_CULL_MODE_NONE;
    }



    static inline D3D12_BLEND GetBlendFactor(BlendFactor factor)
    {
        switch (factor)
        {
            case BLEND_FACTOR_ZERO:                 return D3D12_BLEND_ZERO;
            case BLEND_FACTOR_ONE:                  return D3D12_BLEND_ONE;
            case BLEND_FACTOR_SRC_COLOR:            return D3D12_BLEND_SRC_COLOR;
            case BLEND_FACTOR_ONE_MINUS_SRC_COLOR:  return D3D12_BLEND_INV_SRC_COLOR;
            case BLEND_FACTOR_DST_COLOR:            return D3D12_BLEND_DEST_COLOR;
            case BLEND_FACTOR_ONE_MINUS_DST_COLOR:  return D3D12_BLEND_INV_DEST_COLOR;
            case BLEND_FACTOR_SRC_ALPHA:            return D3D12_BLEND_SRC_ALPHA;
            case BLEND_FACTOR_ONE_MINUS_SRC_ALPHA:  return D3D12_BLEND_INV_SRC_ALPHA;
            case BLEND_FACTOR_DST_ALPHA:            return D3D12_BLEND_DEST_ALPHA;
            case BLEND_FACTOR_ONE_MINUS_DST_ALPHA:  return D3D12_BLEND_INV_DEST_ALPHA;
            case BLEND_FACTOR_SRC_ALPHA_SATURATE:   return D3D12_BLEND_SRC_ALPHA_SAT;

            // No idea about these.
            // case BLEND_FACTOR_CONSTANT_COLOR:           return ;
            // case BLEND_FACTOR_ONE_MINUS_CONSTANT_COLOR: return ;
            // case BLEND_FACTOR_CONSTANT_ALPHA:           return ;
            // case BLEND_FACTOR_ONE_MINUS_CONSTANT_ALPHA: return ;
            default: break;
        }
        return D3D12_BLEND_ZERO;
    }


    static inline D3D12_BLEND GetBlendAlphaFactor(BlendFactor factor)
    {
        switch (factor)
        {
            case BLEND_FACTOR_ZERO:                 return D3D12_BLEND_ZERO;
            case BLEND_FACTOR_ONE:                  return D3D12_BLEND_ONE;
            case BLEND_FACTOR_SRC_COLOR:
            case BLEND_FACTOR_SRC_ALPHA:            return D3D12_BLEND_SRC_ALPHA;
            case BLEND_FACTOR_ONE_MINUS_SRC_COLOR:
            case BLEND_FACTOR_ONE_MINUS_SRC_ALPHA:  return D3D12_BLEND_INV_SRC_ALPHA;
            case BLEND_FACTOR_DST_COLOR:
            case BLEND_FACTOR_DST_ALPHA:            return D3D12_BLEND_DEST_ALPHA;
            case BLEND_FACTOR_ONE_MINUS_DST_COLOR:
            case BLEND_FACTOR_ONE_MINUS_DST_ALPHA:  return D3D12_BLEND_INV_DEST_ALPHA;
            case BLEND_FACTOR_SRC_ALPHA_SATURATE:   return D3D12_BLEND_ONE;
            default: break;
        }
        return D3D12_BLEND_ZERO;
    }

    static inline D3D12_BLEND_OP GetBlendOp(BlendEquation equation)
    {
        switch (equation)
        {
            case BLEND_EQUATION_ADD:              return D3D12_BLEND_OP_ADD;
            case BLEND_EQUATION_SUBTRACT:         return D3D12_BLEND_OP_SUBTRACT;
            case BLEND_EQUATION_REVERSE_SUBTRACT: return D3D12_BLEND_OP_REV_SUBTRACT;
            case BLEND_EQUATION_MIN:              return D3D12_BLEND_OP_MIN;
            case BLEND_EQUATION_MAX:              return D3D12_BLEND_OP_MAX;
            default: break;
        }
        return D3D12_BLEND_OP_ADD;
    }

    static inline void WriteConstantData(uint32_t offset, uint8_t* uniform_data_ptr, uint8_t* data_ptr, uint32_t data_size)
    {
        memcpy(&uniform_data_ptr[offset], data_ptr, data_size);
    }

    static HRESULT CreateComputePipeline(DX12Context* context, DX12ShaderProgram* program, DX12Pipeline* pipeline)
    {
        assert(program && program->m_ComputeModule);

        D3D12_COMPUTE_PIPELINE_STATE_DESC pipeline_desc = {};
        pipeline_desc.pRootSignature = program->m_RootSignature;

        pipeline_desc.CS.pShaderBytecode = program->m_ComputeModule->m_Data;
        pipeline_desc.CS.BytecodeLength  = program->m_ComputeModule->m_DataSize;

        pipeline_desc.Flags = D3D12_PIPELINE_STATE_FLAG_NONE;

        return context->m_Device->CreateComputePipelineState(&pipeline_desc, DM_IID_PPV_ARGS(pipeline));
    }

    static DX12Pipeline* GetOrCreateComputePipeline(DX12Context* context, DX12ShaderProgram* program)
    {
        HashState64 pipeline_hash_state;
        dmHashInit64(&pipeline_hash_state, false);
        dmHashUpdateBuffer64(&pipeline_hash_state, &program->m_Hash, sizeof(program->m_Hash));

        dmHashUpdateBuffer64(&pipeline_hash_state, &program->m_RootSignature, sizeof(program->m_RootSignature));
        uint64_t pipeline_hash = dmHashFinal64(&pipeline_hash_state);
        DX12Pipeline* cached_pipeline = context->m_PipelineCache.Get(pipeline_hash);

        if (!cached_pipeline)
        {
            DX12Pipeline pipeline = 0;
            HRESULT hr = CreateComputePipeline(context, program, &pipeline);
            if (FAILED(hr) || !pipeline)
            {
                dmLogError("Failed to create DX12 compute pipeline (hr: 0x%08x)", (unsigned int) hr);
                return 0;
            }

            if (context->m_PipelineCache.Full())
            {
                context->m_PipelineCache.SetCapacity(32, context->m_PipelineCache.Capacity() + 4);
            }

            context->m_PipelineCache.Put(pipeline_hash, pipeline);
            cached_pipeline = context->m_PipelineCache.Get(pipeline_hash);

            dmLogDebug("Created new DX12 Compute Pipeline with hash %llu", (unsigned long long) pipeline_hash);
        }

        return cached_pipeline;
    }

    static bool DX12PrepareComputePipeline(HContext context, HProgram program)
    {
        return GetOrCreateComputePipeline((DX12Context*) context, (DX12ShaderProgram*) program) != 0;
    }

    static void CreatePipeline(DX12Context* context, DX12RenderTarget* rt, const PipelineState& pipeline_state, uint32_t num_vx_decls, DX12Pipeline* pipeline)
    {
        D3D12_SHADER_BYTECODE vs_byte_code = {};
        vs_byte_code.BytecodeLength        = context->m_CurrentProgram->m_VertexModule->m_DataSize;
        vs_byte_code.pShaderBytecode       = context->m_CurrentProgram->m_VertexModule->m_Data;

        D3D12_SHADER_BYTECODE fs_byte_code = {};
        fs_byte_code.BytecodeLength        = context->m_CurrentProgram->m_FragmentModule->m_DataSize;
        fs_byte_code.pShaderBytecode       = context->m_CurrentProgram->m_FragmentModule->m_Data;

        dmArray<D3D12_INPUT_ELEMENT_DESC> input_layout;
        input_layout.OffsetCapacity(32);
        char matrix_semantic_names[64][32];
        uint32_t matrix_semantic_name_count = 0;

        for (uint32_t i = 0; i < num_vx_decls; ++i)
        {
            if (context->m_CurrentVertexDeclaration[i])
            {
                const VertexDeclaration* declaration = context->m_CurrentVertexDeclaration[i];
                const bool slot_step_per_instance = declaration->m_StepFunction == VERTEX_STEP_FUNCTION_INSTANCE;

                for (int j = 0; j < context->m_CurrentVertexDeclaration[i]->m_StreamCount; ++j)
                {
                    VertexDeclaration::Stream& stream = context->m_CurrentVertexDeclaration[i]->m_Streams[j];
                    const ShaderResourceBinding* vertex_input = GetVertexShaderInputForStream(context->m_CurrentProgram, stream);
                    if (!vertex_input)
                    {
                        continue;
                    }

                    const uint32_t matrix_vector_count = GetMatrixVertexInputVectorCount(vertex_input);
                    const bool is_matrix_input = matrix_vector_count > 0;
                    const uint32_t location_base = vertex_input->m_Binding;

                    // SPIRV-Cross emits a `matN` vertex input as N vectors with semantic
                    // "TEXCOORD{location}_" and SemanticIndex 0..N-1 (e.g. TEXCOORD3_0..TEXCOORD3_3
                    // for a mat4 at location 3). Mirror that here so the PSO signature matches.
                    const char* semantic_name = "TEXCOORD";
                    if (is_matrix_input)
                    {
                        if (matrix_semantic_name_count < DM_ARRAY_SIZE(matrix_semantic_names))
                        {
                            dmSnPrintf(matrix_semantic_names[matrix_semantic_name_count], sizeof(matrix_semantic_names[0]), "TEXCOORD%d_", location_base);
                            semantic_name = matrix_semantic_names[matrix_semantic_name_count++];
                        }
                        else
                        {
                            dmLogError("DX12 matrix semantic name buffer exhausted, falling back to TEXCOORD");
                        }
                    }

                    const uint32_t num_vectors = is_matrix_input ? matrix_vector_count : 1;
                    const uint32_t vector_components = stream.m_Size / num_vectors;
                    const uint32_t vector_stride = vector_components * GetTypeSize(stream.m_Type);

                    D3D12_INPUT_ELEMENT_DESC desc;
                    desc.SemanticName         = semantic_name;
                    desc.Format               = GetDXGIFormat(stream.m_Type, vector_components, stream.m_Normalize);
                    desc.InputSlot            = i;
                    desc.InputSlotClass       = slot_step_per_instance ? D3D12_INPUT_CLASSIFICATION_PER_INSTANCE_DATA : D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA;
                    desc.InstanceDataStepRate = slot_step_per_instance ? 1 : 0;

                    for (uint32_t v = 0; v < num_vectors; ++v)
                    {
                        desc.SemanticIndex     = is_matrix_input ? v : location_base + v;
                        desc.AlignedByteOffset = stream.m_Offset + v * vector_stride;
                        if (input_layout.Full())
                        {
                            input_layout.OffsetCapacity(32);
                        }

                        // Later bindings override mesh attributes with instance attributes.
                        // D3D12 requires unique semantic/index pairs in the input layout.
                        uint32_t element = 0;
                        for (; element < input_layout.Size(); ++element)
                        {
                            if (input_layout[element].SemanticIndex == desc.SemanticIndex &&
                                strcmp(input_layout[element].SemanticName, desc.SemanticName) == 0)
                            {
                                input_layout[element] = desc;
                                break;
                            }
                        }

                        if (element == input_layout.Size())
                        {
                            input_layout.Push(desc);
                        }
                    }
                }
            }
        }

        D3D12_INPUT_LAYOUT_DESC input_layout_desc = {};
        input_layout_desc.NumElements             = input_layout.Size();
        input_layout_desc.pInputElementDescs      = input_layout.Begin();

        CD3DX12_RASTERIZER_DESC rasterizer_state = CD3DX12_RASTERIZER_DESC(
            D3D12_FILL_MODE_SOLID,
            GetCullMode(pipeline_state),
            pipeline_state.m_FaceWinding == FACE_WINDING_CCW, // FrontCounterClockwise
            D3D12_DEFAULT_DEPTH_BIAS,
            D3D12_DEFAULT_DEPTH_BIAS_CLAMP,
            D3D12_DEFAULT_SLOPE_SCALED_DEPTH_BIAS,
            true,                                       // DepthClipEnable
            false,                                      // MultisampleEnable
            false,                                      // AntialiasedLineEnable: TODO
            0,                                          // forcedSampleCount
            D3D12_CONSERVATIVE_RASTERIZATION_MODE_OFF); // conservativeRaster

        rasterizer_state.MultisampleEnable = rt->m_SampleDesc.Count > 1;
        if (pipeline_state.m_PolygonOffsetFillEnabled)
        {
            rasterizer_state.DepthBias = (INT) context->m_PolygonOffsetUnits;
            rasterizer_state.SlopeScaledDepthBias = context->m_PolygonOffsetFactor;
        }
        D3D12_DEPTH_STENCIL_DESC depth_stencil_desc = GetDepthStencilState(pipeline_state);
        if (rt->m_DsvFormat != DXGI_FORMAT_D24_UNORM_S8_UINT && rt->m_DsvFormat != DXGI_FORMAT_D32_FLOAT_S8X24_UINT)
            depth_stencil_desc.StencilEnable = false;

        D3D12_BLEND_DESC blend_desc = {};
        blend_desc.AlphaToCoverageEnable  = false;
        blend_desc.IndependentBlendEnable = false;
        for (uint32_t i = 0; i < D3D12_SIMULTANEOUS_RENDER_TARGET_COUNT; ++i)
        {
            blend_desc.RenderTarget[i].BlendEnable           = false;
            blend_desc.RenderTarget[i].LogicOpEnable         = false;
            blend_desc.RenderTarget[i].SrcBlend              = GetBlendFactor((BlendFactor) pipeline_state.m_BlendSrcFactor);
            blend_desc.RenderTarget[i].DestBlend             = GetBlendFactor((BlendFactor) pipeline_state.m_BlendDstFactor);
            blend_desc.RenderTarget[i].BlendOp               = GetBlendOp((BlendEquation) pipeline_state.m_BlendEquationColor);
            blend_desc.RenderTarget[i].SrcBlendAlpha         = GetBlendAlphaFactor((BlendFactor) pipeline_state.m_BlendSrcFactorAlpha);
            blend_desc.RenderTarget[i].DestBlendAlpha        = GetBlendAlphaFactor((BlendFactor) pipeline_state.m_BlendDstFactorAlpha);
            blend_desc.RenderTarget[i].BlendOpAlpha          = GetBlendOp((BlendEquation) pipeline_state.m_BlendEquationAlpha);
            blend_desc.RenderTarget[i].LogicOp               = D3D12_LOGIC_OP_NOOP;
            blend_desc.RenderTarget[i].RenderTargetWriteMask = pipeline_state.m_WriteColorMask;
        }

        D3D12_GRAPHICS_PIPELINE_STATE_DESC pipeline_desc = {};
        pipeline_desc.InputLayout           = input_layout_desc;
        pipeline_desc.pRootSignature        = context->m_CurrentProgram->m_RootSignature;
        pipeline_desc.VS                    = vs_byte_code;
        pipeline_desc.PS                    = fs_byte_code;
        pipeline_desc.PrimitiveTopologyType = pipeline_state.m_PrimtiveType == PRIMITIVE_LINES ?
            D3D12_PRIMITIVE_TOPOLOGY_TYPE_LINE : D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
        pipeline_desc.SampleDesc            = rt->m_SampleDesc; // must be the same sample description as the swapchain and depth/stencil buffer
        pipeline_desc.SampleMask            = UINT_MAX; // TODO: sample mask has to do with multi-sampling. 0xffffffff means point sampling is done
        pipeline_desc.RasterizerState       = rasterizer_state;
        pipeline_desc.DepthStencilState     = depth_stencil_desc;
        pipeline_desc.DSVFormat             = rt->m_DsvFormat;
        if (pipeline_desc.DSVFormat == DXGI_FORMAT_UNKNOWN)
        {
            pipeline_desc.DepthStencilState.DepthEnable    = false;
            pipeline_desc.DepthStencilState.DepthWriteMask = D3D12_DEPTH_WRITE_MASK_ZERO;
            pipeline_desc.DepthStencilState.DepthFunc      = D3D12_COMPARISON_FUNC_ALWAYS;
            pipeline_desc.DepthStencilState.StencilEnable  = false;
        }

        if (rt->m_Base.m_Id == DM_RENDERTARGET_BACKBUFFER_ID)
        {
            pipeline_desc.NumRenderTargets = 1;
            pipeline_desc.RTVFormats[0]    = rt->m_Format;
        }
        else
        {
            for (uint32_t i = 0; i < MAX_BUFFER_COLOR_ATTACHMENTS; ++i)
            {
                if (rt->m_Base.m_TextureColor[i])
                {
                    DX12Texture* texture_color = GetAssetFromContainer<DX12Texture>(context->m_BaseContext.m_AssetHandleContainer, rt->m_Base.m_TextureColor[i]);
                    pipeline_desc.RTVFormats[pipeline_desc.NumRenderTargets++] = texture_color->m_ResourceDesc.Format;
                }
            }
        }

        const uint32_t bound_render_target_count = pipeline_desc.NumRenderTargets;
        const DXGI_FORMAT* shader_output_formats = context->m_CurrentProgram->m_PixelShaderOutputFormats;
        const uint32_t shader_output_count = context->m_CurrentProgram->m_PixelShaderOutputCount;
        if (bound_render_target_count > 0 && shader_output_count > pipeline_desc.NumRenderTargets)
        {
            const uint32_t output_count = dmMath::Min(shader_output_count, (uint32_t) D3D12_SIMULTANEOUS_RENDER_TARGET_COUNT);
            for (uint32_t i = pipeline_desc.NumRenderTargets; i < output_count; ++i)
            {
                pipeline_desc.RTVFormats[i] = shader_output_formats[i] != DXGI_FORMAT_UNKNOWN ? shader_output_formats[i] : pipeline_desc.RTVFormats[0];
            }
            pipeline_desc.NumRenderTargets = output_count;
        }

        blend_desc.IndependentBlendEnable = pipeline_desc.NumRenderTargets > 1;
        for (uint32_t i = 0; i < pipeline_desc.NumRenderTargets; ++i)
        {
            const bool bound_render_target = i < bound_render_target_count;
            blend_desc.RenderTarget[i].BlendEnable           = bound_render_target && pipeline_state.m_BlendEnabled && FormatSupportsBlend(context->m_Device, pipeline_desc.RTVFormats[i]);
            blend_desc.RenderTarget[i].RenderTargetWriteMask = bound_render_target ? GetRenderTargetWriteMask(pipeline_desc.RTVFormats[i], pipeline_state.m_WriteColorMask) : 0;
        }
        pipeline_desc.BlendState = blend_desc;

        if (rt->m_Base.m_Id == DM_RENDERTARGET_BACKBUFFER_ID && context->m_MSAASampleCount > 1)
        {
            pipeline_desc.RasterizerState.MultisampleEnable = true;
            pipeline_desc.SampleDesc.Count                  = context->m_MSAASampleCount;
            pipeline_desc.SampleDesc.Quality                = 0;
        }
        HRESULT hr = context->m_Device->CreateGraphicsPipelineState(&pipeline_desc, DM_IID_PPV_ARGS(pipeline));
        if (FAILED(hr))
        {
            dmLogError("DX12 CreateGraphicsPipelineState failed: hr=0x%08x dsv_format=0x%x num_rtvs=%u bound_rtvs=%u shader_outputs=%u sample_count=%u sample_quality=%u",
                        (uint32_t)hr,
                        (uint32_t)pipeline_desc.DSVFormat,
                        pipeline_desc.NumRenderTargets,
                        bound_render_target_count,
                        shader_output_count,
                        pipeline_desc.SampleDesc.Count,
                        pipeline_desc.SampleDesc.Quality);
            dmLogError("  DepthStencil: depth_enable=%u depth_write_mask=%u depth_func=%u stencil_enable=%u",
                        (uint32_t)pipeline_desc.DepthStencilState.DepthEnable,
                        (uint32_t)pipeline_desc.DepthStencilState.DepthWriteMask,
                        (uint32_t)pipeline_desc.DepthStencilState.DepthFunc,
                        (uint32_t)pipeline_desc.DepthStencilState.StencilEnable);
            dmLogError("  Blend: enabled=%u src=%u dst=%u src_alpha=%u dst_alpha=%u op=%u op_alpha=%u",
                        (uint32_t)pipeline_state.m_BlendEnabled,
                        (uint32_t)blend_desc.RenderTarget[0].SrcBlend,
                        (uint32_t)blend_desc.RenderTarget[0].DestBlend,
                        (uint32_t)blend_desc.RenderTarget[0].SrcBlendAlpha,
                        (uint32_t)blend_desc.RenderTarget[0].DestBlendAlpha,
                        (uint32_t)blend_desc.RenderTarget[0].BlendOp,
                        (uint32_t)blend_desc.RenderTarget[0].BlendOpAlpha);
            dmLogError("  ShaderBytecode: vs_len=%u ps_len=%u input_elements=%u topology=%u sample_mask=0x%x",
                        (uint32_t)pipeline_desc.VS.BytecodeLength,
                        (uint32_t)pipeline_desc.PS.BytecodeLength,
                        (uint32_t)pipeline_desc.InputLayout.NumElements,
                        (uint32_t)pipeline_desc.PrimitiveTopologyType,
                        (uint32_t)pipeline_desc.SampleMask);
            for (uint32_t i = 0; i < pipeline_desc.NumRenderTargets; ++i)
            {
                dmLogError("  RTV[%u]: format=0x%x blend=%u write_mask=0x%x blendable=%u",
                            i,
                            (uint32_t)pipeline_desc.RTVFormats[i],
                            (uint32_t)blend_desc.RenderTarget[i].BlendEnable,
                            (uint32_t)blend_desc.RenderTarget[i].RenderTargetWriteMask,
                            (uint32_t)FormatSupportsBlend(context->m_Device, pipeline_desc.RTVFormats[i]));
            }
        }
        CHECK_HR_ERROR(hr);
    }

    static DX12Pipeline* GetOrCreatePipeline(DX12Context* context, DX12RenderTarget* current_rt, const PipelineState& pipeline_state, uint32_t num_vx_decls)
    {
        DX12PipelineKey key = {};
        key.m_State = pipeline_state;
        // Stencil reference is dynamic command-list state, not part of the PSO.
        key.m_State.m_StencilReference = 0;
        key.m_ProgramHash = context->m_CurrentProgram->m_Hash;
        key.m_Root = context->m_CurrentProgram->m_RootSignature;
        key.m_RenderTargetId = current_rt->m_Base.m_Id;
        key.m_DepthFormat = current_rt->m_DsvFormat;
        key.m_Samples = current_rt->m_SampleDesc;
        if (pipeline_state.m_PolygonOffsetFillEnabled)
        {
            key.m_OffsetFactor = context->m_PolygonOffsetFactor;
            key.m_OffsetUnits = context->m_PolygonOffsetUnits;
        }
        if (current_rt->m_Base.m_Id == DM_RENDERTARGET_BACKBUFFER_ID)
            key.m_ColorFormats[0] = current_rt->m_Format;
        else
        {
            for (uint32_t i = 0; i < MAX_BUFFER_COLOR_ATTACHMENTS; ++i)
            {
                if (current_rt->m_Base.m_TextureColor[i])
                {
                    DX12Texture* texture = GetAssetFromContainer<DX12Texture>(context->m_BaseContext.m_AssetHandleContainer, current_rt->m_Base.m_TextureColor[i]);
                    key.m_ColorFormats[i] = texture ? texture->m_ResourceDesc.Format : DXGI_FORMAT_UNKNOWN;
                }
            }
        }
        key.m_VertexCount = num_vx_decls;
        for (uint32_t i = 0; i < num_vx_decls; ++i)
        {
            key.m_VertexHashes[i] = context->m_CurrentVertexDeclaration[i]->m_PipelineHash;
        }
        if (context->m_LastPipeline && memcmp(&key, &context->m_LastPipelineKey, sizeof(key)) == 0)
            return &context->m_LastPipeline;
        dmhash_t pipeline_hash = dmHashBuffer64(&key, sizeof(key));
        DX12Pipeline* cached_pipeline = context->m_PipelineCache.Get(pipeline_hash);

        if (!cached_pipeline)
        {
            if (context->m_PipelineCache.Full())
            {
                context->m_PipelineCache.SetCapacity(32, context->m_PipelineCache.Capacity() + 4);
            }

            context->m_PipelineCache.Put(pipeline_hash, {});
            cached_pipeline = context->m_PipelineCache.Get(pipeline_hash);
            CreatePipeline(context, current_rt, pipeline_state, num_vx_decls, cached_pipeline);

            dmLogDebug("Created new DX12 Pipeline with hash %llu", (unsigned long long) pipeline_hash);
        }

        context->m_LastPipelineKey = key;
        context->m_LastPipeline = *cached_pipeline;
        return cached_pipeline;
    }

    // Some DX12 drivers still rasterize with an all-zero rectangle. Keep zero area with a nonzero height.
    static const D3D12_RECT EMPTY_SCISSOR = { 0, 0, 0, 1 };

    static inline void SetViewportAndScissorHelper(DX12Context* context, DX12RenderTarget* rt, int32_t x, int32_t y, int32_t width, int32_t height)
    {
        D3D12_VIEWPORT viewport;
        D3D12_RECT scissor;

        viewport.TopLeftX = (float) x;
        viewport.Width    = (float) width;
        viewport.MinDepth = 0.0f;
        viewport.MaxDepth = 1.0f;

        // D3D and Vulkan use opposite viewport Y transforms for the same clip-space
        // coordinates. Keep offscreen targets inverted here to match Vulkan output.
        if (rt->m_Base.m_Id != DM_RENDERTARGET_BACKBUFFER_ID)
        {
            viewport.TopLeftY = (float) (y + height);
            viewport.Height   = (float) -height;
        }
        else
        {
            viewport.TopLeftY = (float) y;
            viewport.Height   = (float) height;
        }

        scissor = context->m_PipelineState.m_ScissorTestEnabled ? rt->m_Scissor : GetRenderTargetBounds(context, rt);
        if (scissor.right <= scissor.left || scissor.bottom <= scissor.top)
        {
            scissor = EMPTY_SCISSOR;
        }

        context->m_CommandList->RSSetViewports(1, &viewport);
        context->m_CommandList->RSSetScissorRects(1, &scissor);
    }

    static bool ValidateStorageBufferAliases(DX12Context* context)
    {
        DX12ShaderProgram* program = context->m_CurrentProgram;
        assert(program);
        DX12StorageBufferAccess accesses[MAX_SET_COUNT * MAX_BINDINGS_PER_SET_COUNT];
        uint32_t count = 0;
        bool visited[MAX_SET_COUNT][MAX_BINDINGS_PER_SET_COUNT] = {};
        for (uint32_t i = 0; i < program->m_RootSignatureResources.Size(); ++i)
        {
            const DX12ResourceBinding& binding = program->m_RootSignatureResources[i];
            const ProgramResourceBinding& resource = program->m_BaseProgram.m_ResourceBindings[binding.m_Set][binding.m_Binding];
            if (resource.m_Res->m_BindingFamily != BINDING_FAMILY_STORAGE_BUFFER || visited[binding.m_Set][binding.m_Binding])
                continue;
            // Shared vertex/fragment bindings can have more than one root entry.
            visited[binding.m_Set][binding.m_Binding] = true;
            DX12StorageBuffer* buffer = context->m_CurrentStorageBuffers[binding.m_Set][binding.m_Binding];
            if (!buffer || !buffer->m_DeviceBuffer.m_Resource)
                continue;
            assert(count < DM_ARRAY_SIZE(accesses));
            accesses[count].m_Resource = buffer->m_DeviceBuffer.m_Resource;
            accesses[count].m_AccessFlags = resource.m_Res->m_AccessFlags;
            accesses[count].m_Set = binding.m_Set;
            accesses[count].m_Binding = binding.m_Binding;
            ++count;
        }

        uint32_t first, second;
        if (FindDX12StorageBufferAliasConflict(accesses, count, first, second))
        {
            dmLogError("Skipping DX12 draw/dispatch: storage buffer at set %u, binding %u and set %u, binding %u "
                       "is bound as both readonly (SRV) and writable (UAV). Use separate buffers or writable declarations for both bindings.",
                       accesses[first].m_Set, accesses[first].m_Binding, accesses[second].m_Set, accesses[second].m_Binding);
            return false;
        }
        return true;
    }

    static void TransitionDeviceBuffer(DX12Context* context, DX12DeviceBuffer* buffer, D3D12_RESOURCE_STATES state)
    {
        // Read usages can coexist when storage is borrowed as a vertex or argument buffer.
        if (!(state & ~D3D12_RESOURCE_STATE_GENERIC_READ) && !(buffer->m_ResourceState & ~D3D12_RESOURCE_STATE_GENERIC_READ))
        {
            state |= buffer->m_ResourceState;
        }

        if (buffer->m_ResourceState == state)
        {
            return;
        }

        context->m_CommandList->ResourceBarrier(1, &CD3DX12_RESOURCE_BARRIER::Transition(buffer->m_Resource, buffer->m_ResourceState, state));
        buffer->m_ResourceState = state;
    }

    static bool GetNullTextureView(const DX12ResourceBinding& binding, D3D12_SHADER_RESOURCE_VIEW_DESC* view)
    {
        // Older programs lack DXC reflection for SRVs. Their combined sampler type alone
        // cannot distinguish float, integer and multisampled textures.
        view->ViewDimension = (D3D12_SRV_DIMENSION) binding.m_SrvDimension;
        switch (view->ViewDimension)
        {
            case D3D12_SRV_DIMENSION_TEXTURE2D:
            {
                view->Texture2D.MipLevels = 1;
                break;
            }
            case D3D12_SRV_DIMENSION_TEXTURE2DARRAY:
            {
                view->Texture2DArray.MipLevels = 1;
                view->Texture2DArray.ArraySize = 1;
                break;
            }
            case D3D12_SRV_DIMENSION_TEXTURE2DMS:
            {
                break;
            }
            case D3D12_SRV_DIMENSION_TEXTURE2DMSARRAY:
            {
                view->Texture2DMSArray.ArraySize = 1;
                break;
            }
            case D3D12_SRV_DIMENSION_TEXTURECUBE:
            {
                view->TextureCube.MipLevels = 1;
                break;
            }
            case D3D12_SRV_DIMENSION_TEXTURECUBEARRAY:
            {
                view->TextureCubeArray.MipLevels = 1;
                view->TextureCubeArray.NumCubes = 1;
                break;
            }
            case D3D12_SRV_DIMENSION_TEXTURE3D:
            {
                view->Texture3D.MipLevels = 1;
                break;
            }
            default:
            {
                return false;
            }
        }

        view->Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
        switch (binding.m_SrvReturnType)
        {
            case D3D_RETURN_TYPE_UINT:
            {
                view->Format = DXGI_FORMAT_R8G8B8A8_UINT;
                break;
            }
            case D3D_RETURN_TYPE_SINT:
            {
                view->Format = DXGI_FORMAT_R8G8B8A8_SINT;
                break;
            }
            case D3D_RETURN_TYPE_SNORM:
            {
                view->Format = DXGI_FORMAT_R8G8B8A8_SNORM;
                break;
            }
            case D3D_RETURN_TYPE_UNORM:
            case D3D_RETURN_TYPE_FLOAT:
            {
                view->Format = DXGI_FORMAT_R8G8B8A8_UNORM;
                break;
            }
            default:
            {
                return false;
            }
        }
        return true;
    }

    static bool CommitUniforms(DX12Context* context, DX12FrameResource& frame_resources, DX12PipelineType pipeline_type)
    {
        DX12ShaderProgram* program = context->m_CurrentProgram;
        // At most one descriptor of either type per mapping; reserve both before any table is set.
        const uint32_t count = program->m_RootSignatureResources.Size();
        if (!frame_resources.m_ScratchBuffer.Prepare(context, count, count))
            return false;

        for (int i = 0; i < program->m_RootSignatureResources.Size(); ++i)
        {
            DX12ResourceBinding& root_binding = program->m_RootSignatureResources[i];
            const uint32_t root_index = root_binding.m_RootParameterIndex;
            ProgramResourceBinding& program_binding = program->m_BaseProgram.m_ResourceBindings[root_binding.m_Set][root_binding.m_Binding];

            switch (program_binding.m_Res->m_BindingFamily)
            {
                case BINDING_FAMILY_TEXTURE:
                {
                    const DX12RootParameter unknown_root = { ROOT_TEXTURE_SRV, false };
                    const DX12RootParameter& root = root_index < program->m_RootParameters.Size() ? program->m_RootParameters[root_index] : unknown_root;
                    DX12Texture* texture = GetAssetFromContainer<DX12Texture>(context->m_BaseContext.m_AssetHandleContainer, context->m_CurrentTextures[program_binding.m_TextureUnit]);
                    if (!texture && !root.m_SingleDescriptor)
                    {
                        dmLogError("Cannot bind missing DX12 texture '%s' at set %u, binding %u: the fallback requires a single-descriptor table. Skipping draw/dispatch.",
                                   program_binding.m_Res->m_Name, root_binding.m_Set, root_binding.m_Binding);
                        return false;
                    }

                    const bool is_sampler = root.m_Type == ROOT_SAMPLER || program_binding.m_Res->m_Type.m_ShaderType == ShaderDesc::SHADER_TYPE_SAMPLER;
                    if (is_sampler)
                    {
                        const uint32_t sampler_index = texture ? texture->m_TextureSamplerIndex : context->m_FallbackSamplerIndex;
                        frame_resources.m_ScratchBuffer.AllocateSampler(context, pipeline_type, context->m_TextureSamplers[sampler_index], root_index);
                        break;
                    }
                    // Null SRVs read zero. Writable images always require an explicit resource.
                    if (!texture && root.m_Type == ROOT_TEXTURE_SRV)
                    {
                        D3D12_SHADER_RESOURCE_VIEW_DESC view = {};
                        if (!GetNullTextureView(root_binding, &view))
                        {
                            dmLogError("Cannot bind missing DX12 texture '%s' at set %u, binding %u: shader has no compatible SRV metadata. Bind a texture or rebuild the shader. Skipping draw/dispatch.",
                                       program_binding.m_Res->m_Name, root_binding.m_Set, root_binding.m_Binding);
                            return false;
                        }
                        frame_resources.m_ScratchBuffer.AllocateTextureView(context, pipeline_type, 0, view, root_index);
                        break;
                    }
                    if (!texture || !texture->m_Resource)
                    {
                        dmLogError("Cannot bind DX12 texture '%s' at set %u, binding %u: no texture resource is available. Skipping draw/dispatch.",
                                   program_binding.m_Res->m_Name, root_binding.m_Set, root_binding.m_Binding);
                        return false;
                    }

                    if (root.m_Type == ROOT_TEXTURE_UAV)
                    {
                        if (!frame_resources.m_ScratchBuffer.AllocateImage(context, pipeline_type, texture, root_index))
                            return false;
                    }
                    else
                    {
                        frame_resources.m_ScratchBuffer.AllocateTexture2D(context, pipeline_type, texture, root_index);

                        const D3D12_RESOURCE_STATES read_state = (D3D12_RESOURCE_STATES)
                            (D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE | D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
                        TransitionTexture(context->m_CommandList, texture, read_state);
                    }
                } break;
                case BINDING_FAMILY_STORAGE_BUFFER:
                {
                    DX12StorageBuffer* buffer = context->m_CurrentStorageBuffers[root_binding.m_Set][root_binding.m_Binding];
                    if (!buffer || !buffer->m_DeviceBuffer.m_Resource)
                    {
                        dmLogWarning("No storage buffer is bound at set %u, binding %u.", root_binding.m_Set, root_binding.m_Binding);
                        break;
                    }

                    const bool read_only = program_binding.m_Res->m_AccessFlags == SHADER_RESOURCE_ACCESS_READ;
                    const D3D12_RESOURCE_STATES target_state = read_only
                        ? (D3D12_RESOURCE_STATES) (D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE | D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE)
                        : D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
                    if (!read_only && buffer->m_DeviceBuffer.m_ResourceState == target_state)
                    {
                        context->m_CommandList->ResourceBarrier(1, &CD3DX12_RESOURCE_BARRIER::UAV(buffer->m_DeviceBuffer.m_Resource));
                    }

                    TransitionDeviceBuffer(context, &buffer->m_DeviceBuffer, target_state);

                    frame_resources.m_ScratchBuffer.AllocateStorageBuffer(context, pipeline_type, buffer, read_only, root_index);
                } break;
                case BINDING_FAMILY_UNIFORM_BUFFER:
                {
                    DX12UniformBuffer* bound_ubo = context->m_CurrentUniformBuffers[root_binding.m_Set][root_binding.m_Binding];

                    if (bound_ubo)
                    {
                        UniformBufferLayout* program_layout = (UniformBufferLayout*) program_binding.m_BindingUserData;
                        if (!IsUniformBufferLayoutCompatible(bound_ubo->m_BaseUniformBuffer.m_Layout, bound_ubo->m_BaseUniformBuffer.m_Size, *program_layout, program_binding.m_Res->m_BindingInfo.m_BlockSize))
                        {
                            dmLogWarning("Uniform buffer with hash %d has an incompatible layout with the currently bound program at the shader binding '%s' (hash=%d)",
                                bound_ubo->m_BaseUniformBuffer.m_Layout,
                                program_binding.m_Res->m_Name,
                                *program_layout);

                            // Fallback to the scratch buffer uniform setup
                            bound_ubo = 0;
                        }
                    }

                    if (bound_ubo)
                    {
                        D3D12_GPU_VIRTUAL_ADDRESS gpu_addr = bound_ubo->m_DeviceBuffer.m_Resource->GetGPUVirtualAddress();

                        if (pipeline_type == PIPELINE_TYPE_GRAPHICS)
                        {
                            context->m_CommandList->SetGraphicsRootConstantBufferView(root_index, gpu_addr);
                        }
                        else
                        {
                            context->m_CommandList->SetComputeRootConstantBufferView(root_index, gpu_addr);
                        }
                    }
                    else
                    {
                        const uint32_t uniform_size = program_binding.m_Res->m_BindingInfo.m_BlockSize;
                        void* gpu_mapped_memory = frame_resources.m_ScratchBuffer.AllocateConstantBuffer(context, pipeline_type, root_index, uniform_size);
                        if (!gpu_mapped_memory)
                            return false;
                        memcpy(gpu_mapped_memory, &program->m_UniformData[program_binding.m_UniformBufferOffset], uniform_size);
                    }
                } break;
                case BINDING_FAMILY_GENERIC:
                default: continue;
            }
        }
        return true;
    }

    static bool DrawSetup(DX12Context* context, PrimitiveType prim_type)
    {
        assert(context->m_CurrentProgram);

        BeginRenderPass(context, context->m_CurrentRenderTarget);
        DX12FrameResource& frame_resources = context->m_FrameResources[context->m_CurrentFrameIndex];

        DX12RenderTarget* current_rt = GetAssetFromContainer<DX12RenderTarget>(context->m_BaseContext.m_AssetHandleContainer, context->m_CurrentRenderTarget);

        D3D12_VERTEX_BUFFER_VIEW vx_buffer_views[MAX_VERTEX_BUFFERS];
        uint32_t num_vx_buffers = 0;

        for (int i = 0; i < MAX_VERTEX_BUFFERS; ++i)
        {
            if (context->m_CurrentVertexBuffer[i] && context->m_CurrentVertexDeclaration[i])
            {
                DX12VertexBuffer* current_vb = context->m_CurrentVertexBuffer[i];
                assert(current_vb->m_DeviceBuffer.m_Resource);
                assert(current_vb->m_DeviceBuffer.m_Base.m_Size > 0);

                TransitionDeviceBuffer(context, &current_vb->m_DeviceBuffer, D3D12_RESOURCE_STATE_VERTEX_AND_CONSTANT_BUFFER);

                const uint32_t base_offset = context->m_CurrentVertexBufferOffset[i];
                assert(base_offset <= current_vb->m_DeviceBuffer.m_DataSize);

                vx_buffer_views[num_vx_buffers].BufferLocation = current_vb->m_DeviceBuffer.m_Resource->GetGPUVirtualAddress() + base_offset;
                vx_buffer_views[num_vx_buffers].SizeInBytes    = current_vb->m_DeviceBuffer.m_DataSize - base_offset;
                vx_buffer_views[num_vx_buffers].StrideInBytes  = context->m_CurrentVertexDeclaration[i]->m_Stride;
                num_vx_buffers++;
            }
        }

        // Update the viewport
        if (context->m_ViewportChanged)
        {
            DX12Viewport& vp = context->m_CurrentViewport;
            SetViewportAndScissorHelper(context, current_rt, vp.m_X, vp.m_Y, vp.m_W, vp.m_H);
            context->m_ViewportChanged = 0;
        }

        // D3D12 cannot cull both faces directly. An empty scissor discards triangle
        // fragments while preserving vertex shader side effects and leaving lines alone.
        if (context->m_PipelineState.m_CullFaceEnabled &&
            context->m_PipelineState.m_CullFaceType == FACE_TYPE_FRONT_AND_BACK &&
            (prim_type == PRIMITIVE_TRIANGLES || prim_type == PRIMITIVE_TRIANGLE_STRIP))
        {
            context->m_CommandList->RSSetScissorRects(1, &EMPTY_SCISSOR);
            // Restore the requested scissor on the next draw, including topology-only changes.
            context->m_ViewportChanged = 1;
        }

        PipelineState pipeline_state_draw = context->m_PipelineState;
        pipeline_state_draw.m_PrimtiveType = prim_type;

        // The offscreen viewport reverses winding. Correct the front-face
        // definition so culling and SV_IsFrontFace agree with the backbuffer.
        if (current_rt->m_Base.m_Id != DM_RENDERTARGET_BACKBUFFER_ID)
        {
            pipeline_state_draw.m_FaceWinding = pipeline_state_draw.m_FaceWinding == FACE_WINDING_CCW ? FACE_WINDING_CW : FACE_WINDING_CCW;
        }

        DX12Pipeline* pipeline = GetOrCreatePipeline(context, current_rt, pipeline_state_draw, num_vx_buffers);
        assert(pipeline && *pipeline);

        DX12DrawState& state = context->m_DrawState;
        if (state.m_GraphicsRoot != context->m_CurrentProgram->m_RootSignature)
        {
            state.m_GraphicsRoot = context->m_CurrentProgram->m_RootSignature;
            context->m_CommandList->SetGraphicsRootSignature(state.m_GraphicsRoot);
            memset(state.m_GraphicsTables, 0, sizeof(state.m_GraphicsTables));
        }
        if (state.m_Pipeline != *pipeline)
        {
            state.m_Pipeline = *pipeline;
            context->m_CommandList->SetPipelineState(state.m_Pipeline);
        }
        if (!state.m_StencilValid || state.m_StencilReference != pipeline_state_draw.m_StencilReference)
        {
            state.m_StencilReference = pipeline_state_draw.m_StencilReference;
            state.m_StencilValid = true;
            context->m_CommandList->OMSetStencilRef(state.m_StencilReference);
        }
        D3D_PRIMITIVE_TOPOLOGY topology = GetPrimitiveTopology(prim_type);
        if (state.m_Topology != topology)
        {
            state.m_Topology = topology;
            context->m_CommandList->IASetPrimitiveTopology(topology);
        }
        if (state.m_VertexCount != num_vx_buffers || memcmp(state.m_VertexViews, vx_buffer_views, sizeof(vx_buffer_views[0]) * num_vx_buffers))
        {
            state.m_VertexCount = num_vx_buffers;
            memcpy(state.m_VertexViews, vx_buffer_views, sizeof(vx_buffer_views[0]) * num_vx_buffers);
            context->m_CommandList->IASetVertexBuffers(0, num_vx_buffers, vx_buffer_views);
        }

        return CommitUniforms(context, frame_resources, PIPELINE_TYPE_GRAPHICS);
    }

    static bool DrawSetupCompute(DX12Context* context, uint32_t group_count_x, uint32_t group_count_y, uint32_t group_count_z)
    {
        DX12FrameResource& frame_resources = context->m_FrameResources[context->m_CurrentFrameIndex];

        DX12Pipeline* pipeline = GetOrCreateComputePipeline(context, context->m_CurrentProgram);
        if (!pipeline)
        {
            return false;
        }

        DX12DrawState& state = context->m_DrawState;
        if (state.m_ComputeRoot != context->m_CurrentProgram->m_RootSignature)
        {
            state.m_ComputeRoot = context->m_CurrentProgram->m_RootSignature;
            context->m_CommandList->SetComputeRootSignature(state.m_ComputeRoot);
            memset(state.m_ComputeTables, 0, sizeof(state.m_ComputeTables));
        }
        if (state.m_Pipeline != *pipeline)
        {
            state.m_Pipeline = *pipeline;
            context->m_CommandList->SetPipelineState(state.m_Pipeline);
        }

        // gl_NumWorkGroups is a cbuffer in HLSL, so we need to put the group counts in that special buffer first.
        if (context->m_CurrentProgram->m_NumWorkGroupsResourceIndex != 0xff)
        {
            uint32_t data[] = { group_count_x, group_count_y, group_count_z };
            DX12ResourceBinding& workgroup_res = context->m_CurrentProgram->m_RootSignatureResources[context->m_CurrentProgram->m_NumWorkGroupsResourceIndex];
            ProgramResourceBinding& pgm_res = context->m_CurrentProgram->m_BaseProgram.m_ResourceBindings[workgroup_res.m_Set][workgroup_res.m_Binding];
            WriteConstantData(pgm_res.m_UniformBufferOffset, context->m_CurrentProgram->m_UniformData, (uint8_t*) data, sizeof(data));
        }

        return CommitUniforms(context, frame_resources, PIPELINE_TYPE_COMPUTE);
    }

    static void SynchronizeShaderWrites(DX12Context* context)
    {
        const dmArray<DX12RootParameter>& parameters = context->m_CurrentProgram->m_RootParameters;
        for (uint32_t i = 0; i < parameters.Size(); ++i)
        {
            if (parameters[i].m_Type == ROOT_TEXTURE_UAV)
            {
                context->m_CommandList->ResourceBarrier(1, &CD3DX12_RESOURCE_BARRIER::UAV(NULL));
                return;
            }
        }
    }

    static void BindIndexBuffer(DX12Context* context, HIndexBuffer index_buffer, Type type)
    {
        DX12IndexBuffer* ix_buffer   = (DX12IndexBuffer*) index_buffer;
        D3D12_INDEX_BUFFER_VIEW view = {};
        view.BufferLocation          = ix_buffer->m_DeviceBuffer.m_Resource->GetGPUVirtualAddress();
        view.SizeInBytes             = ix_buffer->m_DeviceBuffer.m_Base.m_Size;
        view.Format                  = type == dmGraphics::TYPE_UNSIGNED_SHORT ? DXGI_FORMAT_R16_UINT : DXGI_FORMAT_R32_UINT;

        if (memcmp(&context->m_DrawState.m_IndexView, &view, sizeof(view)))
        {
            context->m_DrawState.m_IndexView = view;
            context->m_CommandList->IASetIndexBuffer(&view);
        }
    }

    static void DX12DrawElements(HContext _context, PrimitiveType prim_type, uint32_t first, uint32_t count, Type type, HIndexBuffer index_buffer, uint32_t instance_count)
    {
        DM_PROFILE(__FUNCTION__);
        DM_PROPERTY_ADD_U32(rmtp_DrawCalls, 1);

        DX12Context* context = (DX12Context*) _context;
        if (!ValidateStorageBufferAliases(context))
            return;
        if (!DrawSetup(context, prim_type))
            return;

        BindIndexBuffer(context, index_buffer, type);
        uint32_t index_offset = first / (type == TYPE_UNSIGNED_SHORT ? 2 : 4);
        context->m_CommandList->DrawIndexedInstanced(count, dmMath::Max((uint32_t) 1, instance_count), index_offset, 0, 0);
        SynchronizeShaderWrites(context);
    }

    static void DX12DrawElementsIndirect(HContext _context, PrimitiveType primitive, Type index_type, HIndexBuffer indices, HStorageBuffer arguments, uint32_t offset)
    {
        DM_PROFILE(__FUNCTION__);
        DM_PROPERTY_ADD_U32(rmtp_DrawCalls, 1);

        DX12Context* context = (DX12Context*)_context;
        if (!context->m_DrawIndexedSignature || !ValidateStorageBufferAliases(context))
        {
            return;
        }

        DX12DeviceBuffer& argument_buffer = ((DX12StorageBuffer*)arguments)->m_DeviceBuffer;
        TransitionDeviceBuffer(context, &argument_buffer, D3D12_RESOURCE_STATE_INDIRECT_ARGUMENT);

        if (!DrawSetup(context, primitive))
        {
            dmLogOnceError("DX12 skipped an indirect draw because pipeline setup failed.");
            return;
        }

        BindIndexBuffer(context, indices, index_type);
        context->m_CommandList->ExecuteIndirect(context->m_DrawIndexedSignature, 1, argument_buffer.m_Resource, offset, NULL, 0);
        SynchronizeShaderWrites(context);
    }

    struct DX12AsyncBufferReadback
    {
        DX12Context*     m_Context;
        DX12DeviceBuffer m_Buffer;
        ID3D12Fence*     m_Fence;
        uint64_t         m_FenceValue;
        uint32_t         m_Size;
    };

    static HAsyncBufferReadback DX12RequestStorageBufferReadback(HContext _context, HStorageBuffer storage_buffer, uint32_t offset, uint32_t size)
    {
        DX12Context* context = (DX12Context*)_context;
        assert(context->m_FrameBegun);
        DX12AsyncBufferReadback* request = new DX12AsyncBufferReadback();
        HRESULT                  hr = context->m_Device->CreateCommittedResource(
            &CD3DX12_HEAP_PROPERTIES(D3D12_HEAP_TYPE_READBACK),
            D3D12_HEAP_FLAG_NONE,
            &CD3DX12_RESOURCE_DESC::Buffer(size),
            D3D12_RESOURCE_STATE_COPY_DEST,
            NULL,
            DM_IID_PPV_ARGS(&request->m_Buffer.m_Resource));
        if (FAILED(hr))
        {
            delete request;
            return 0;
        }

        DX12FrameResource& frame = context->m_FrameResources[context->m_CurrentFrameIndex];
        request->m_Context = context;
        request->m_Fence = frame.m_Fence;
        request->m_Fence->AddRef();
        request->m_FenceValue = frame.m_FenceValue;
        request->m_Size = size;
        DX12DeviceBuffer& source = ((DX12StorageBuffer*)storage_buffer)->m_DeviceBuffer;
        TransitionDeviceBuffer(context, &source, D3D12_RESOURCE_STATE_COPY_SOURCE);
        context->m_CommandList->CopyBufferRegion(request->m_Buffer.m_Resource, 0, source.m_Resource, offset, size);
        return (HAsyncBufferReadback)request;
    }

    static BufferReadbackStatus DX12PollStorageBufferReadback(HAsyncBufferReadback handle, void* data)
    {
        DX12AsyncBufferReadback* request = (DX12AsyncBufferReadback*)handle;
        uint64_t completed = request->m_Fence->GetCompletedValue();
        // A removed device signals UINT64_MAX on its fences.
        if (completed == UINT64_MAX)
        {
            return BUFFER_READBACK_FAILED;
        }

        if (completed < request->m_FenceValue)
        {
            return BUFFER_READBACK_PENDING;
        }

        void*       mapped = 0;
        D3D12_RANGE read_range = { 0, request->m_Size };
        if (FAILED(request->m_Buffer.m_Resource->Map(0, &read_range, &mapped)))
        {
            return BUFFER_READBACK_FAILED;
        }

        memcpy(data, mapped, request->m_Size);
        D3D12_RANGE written_range = { 0, 0 };
        request->m_Buffer.m_Resource->Unmap(0, &written_range);
        return BUFFER_READBACK_READY;
    }

    static void DX12DeleteStorageBufferReadback(HAsyncBufferReadback handle)
    {
        DX12AsyncBufferReadback* request = (DX12AsyncBufferReadback*)handle;
        // Deletion may precede submission of the copy; release after the frame fence.
        DestroyResourceDeferred(request->m_Context->m_FrameResources[request->m_Context->m_CurrentFrameIndex], &request->m_Buffer);
        request->m_Fence->Release();
        delete request;
    }

    static void DX12Draw(HContext _context, PrimitiveType prim_type, uint32_t first, uint32_t count, uint32_t instance_count)
    {
        DM_PROFILE(__FUNCTION__);
        DM_PROPERTY_ADD_U32(rmtp_DrawCalls, 1);

        DX12Context* context = (DX12Context*) _context;
        if (!ValidateStorageBufferAliases(context))
            return;
        if (!DrawSetup(context, prim_type))
            return;

        context->m_CommandList->DrawInstanced(count, dmMath::Max((uint32_t) 1, instance_count), first, 0);
        SynchronizeShaderWrites(context);
    }

    static void DX12DispatchCompute(HContext _context, uint32_t group_count_x, uint32_t group_count_y, uint32_t group_count_z)
    {
        DM_PROFILE(__FUNCTION__);
        DM_PROPERTY_ADD_U32(rmtp_DispatchCalls, 1);

        DX12Context* context = (DX12Context*) _context;
        if (!ValidateStorageBufferAliases(context))
            return;

        // From graphics_vulkan.cpp
        if (IsRenderTargetBound(context, context->m_CurrentRenderTarget))
        {
            EndRenderPass(context);
        }

        if (!DrawSetupCompute(context, group_count_x, group_count_y, group_count_z))
            return;

        context->m_CommandList->Dispatch(group_count_x, group_count_y, group_count_z);
        SynchronizeShaderWrites(context);
    }

    static D3D12_SHADER_VISIBILITY GetShaderVisibilityFromStage(uint8_t stage_flag)
    {
        if (stage_flag & SHADER_STAGE_FLAG_VERTEX && stage_flag & SHADER_STAGE_FLAG_FRAGMENT)
        {
            return D3D12_SHADER_VISIBILITY_ALL;
        }
        else if (stage_flag & SHADER_STAGE_FLAG_VERTEX)
        {
            return D3D12_SHADER_VISIBILITY_VERTEX;
        }
        else if (stage_flag & SHADER_STAGE_FLAG_FRAGMENT)
        {
            return D3D12_SHADER_VISIBILITY_PIXEL;
        }
        else if (stage_flag & SHADER_STAGE_FLAG_COMPUTE)
        {
            return D3D12_SHADER_VISIBILITY_ALL;
        }
        return D3D12_SHADER_VISIBILITY_ALL;
    }

    static void ResolveSamplerTextureUnits(DX12ShaderProgram* program, const dmArray<ShaderResourceBinding>& texture_resources)
    {
        for (int i = 0; i < texture_resources.Size(); ++i)
        {
            const ShaderResourceBinding& shader_res = texture_resources[i];
            assert(shader_res.m_BindingFamily == BINDING_FAMILY_TEXTURE);

            ProgramResourceBinding& shader_pgm_res = program->m_BaseProgram.m_ResourceBindings[shader_res.m_Set][shader_res.m_Binding];

            if (shader_res.m_Type.m_ShaderType == ShaderDesc::SHADER_TYPE_SAMPLER)
            {
                const ShaderResourceBinding& texture_shader_res = texture_resources[shader_pgm_res.m_Res->m_BindingInfo.m_SamplerTextureIndex];
                const ProgramResourceBinding& texture_pgm_res   = program->m_BaseProgram.m_ResourceBindings[texture_shader_res.m_Set][texture_shader_res.m_Binding];
                shader_pgm_res.m_TextureUnit                    = texture_pgm_res.m_TextureUnit;
            #if 0 // Debug
                dmLogInfo("Resolving sampler at %d, %d to texture unit %d", shader_res.m_Set, shader_res.m_Binding, shader_pgm_res.m_TextureUnit);
            #endif
            }
        }
    }

    static void CreateProgramResourceBindings(DX12ShaderProgram* program, DX12ShaderModule* vertex_module, DX12ShaderModule* fragment_module, DX12ShaderModule* compute_module)
    {
        ResourceBindingDesc bindings[MAX_SET_COUNT][MAX_BINDINGS_PER_SET_COUNT] = {};

        uint32_t ubo_alignment = UNIFORM_BUFFERS_ALIGNMENT;
        uint32_t ssbo_alignment = 0; // Storage buffers are integrated separately.

        ProgramResourceBindingsInfo binding_info = {};
        FillProgramResourceBindings(&program->m_BaseProgram, bindings, ubo_alignment, ssbo_alignment, binding_info);

        // Each module must resolve samplers individually since there is no contextual information across modules (currently)
        ResolveSamplerTextureUnits(program, program->m_BaseProgram.m_ShaderMeta.m_Textures);

        program->m_BaseProgram.m_MaxSet     = binding_info.m_MaxSet;
        program->m_BaseProgram.m_MaxBinding = binding_info.m_MaxBinding;

        program->m_UniformData = new uint8_t[binding_info.m_UniformDataSize];
        memset(program->m_UniformData, 0, binding_info.m_UniformDataSize);

        program->m_UniformDataSizeAligned = binding_info.m_UniformDataSizeAligned;
        program->m_UniformBufferCount     = binding_info.m_UniformBufferCount;
        program->m_StorageBufferCount     = binding_info.m_StorageBufferCount;
        program->m_TextureSamplerCount    = binding_info.m_TextureCount + binding_info.m_SamplerCount;
        program->m_TotalResourcesCount    = binding_info.m_UniformBufferCount + binding_info.m_TextureCount + binding_info.m_SamplerCount + binding_info.m_StorageBufferCount; // num actual descriptors

        BuildUniforms(&program->m_BaseProgram, true, false);
    }

    static bool IsShaderCompiled(void* data, uint32_t data_size)
    {
        const char* header = (const char*)data;
        return data_size >= 4 &&
            ((header[0] == 'D' && header[1] == 'X' && header[2] == 'B' && header[3] == 'C') ||
             (header[0] == 'D' && header[1] == 'X' && header[2] == 'I' && header[3] == 'L'));
    }

    static HRESULT CreateShaderModuleFromBlob(DX12Context* context, const char* target, void* data, uint32_t data_size, DX12ShaderModule* shader)
    {
        HashState64 shader_hash_state;
        dmHashInit64(&shader_hash_state, false);
        dmHashUpdateBuffer64(&shader_hash_state, data, data_size);
        shader->m_Hash = dmHashFinal64(&shader_hash_state);

        shader->m_ShaderBlob = 0;
        shader->m_DataSize = data_size;
        shader->m_Data = malloc(data_size);
        memcpy(shader->m_Data, data, data_size);
        return S_OK;
    }

    HRESULT CreateShaderModule(DX12Context* context, const char* target, void* data, uint32_t data_size, DX12ShaderModule* shader)
    {
        if (IsShaderCompiled(data, data_size))
            return CreateShaderModuleFromBlob(context, target, data, data_size, shader);
        dmLogError("Shader was not compiled to DXBC");
        return E_FAIL;
    }

    static void CreateRootSignatureResourceBindings(DX12ShaderProgram* program, ShaderDesc::Shader** shaders, uint32_t shader_count)
    {
        uint32_t num_bindings = 0;

        for (int i = 0; i < shader_count; ++i)
        {
            num_bindings += shaders[i]->m_HlslResourceMapping.m_Count;
        }

        program->m_RootSignatureResources.SetCapacity(num_bindings);
        program->m_RootSignatureResources.SetSize(num_bindings);

        uint32_t offset = 0;

        for (int i = 0; i < shader_count; ++i)
        {
            for (int j = 0; j < shaders[i]->m_HlslResourceMapping.m_Count; ++j)
            {
                uint32_t index = offset + j;
                const ShaderDesc::HLSLResourceMapping& mapping = shaders[i]->m_HlslResourceMapping[j];
                DX12ResourceBinding& binding = program->m_RootSignatureResources[index];
                binding.m_RootParameterIndex = mapping.m_RootParameterIndex;
                binding.m_NameHash           = mapping.m_NameHash;
                binding.m_Binding            = mapping.m_Binding;
                binding.m_Set                = mapping.m_Set;
                binding.m_SrvDimension       = mapping.m_SrvDimension;
                binding.m_SrvReturnType      = mapping.m_SrvReturnType;

                if (binding.m_NameHash == HASH_SPIRV_Cross_NumWorkgroups)
                {
                    program->m_NumWorkGroupsResourceIndex = index;
                }
            }

            offset += shaders[i]->m_HlslResourceMapping.m_Count;
        }
    }

    static HProgram DX12NewProgram(HContext _context, ShaderDesc* ddf, char* error_buffer, uint32_t error_buffer_size)
    {
        ShaderDesc::Shader* ddf_vp = 0x0;
        ShaderDesc::Shader* ddf_fp = 0x0;
        ShaderDesc::Shader* ddf_cp = 0x0;

        if (!GetShaderProgram(_context, ddf, &ddf_vp, &ddf_fp, &ddf_cp))
        {
            return 0;
        }

        DX12Context* context = (DX12Context*) _context;
        DX12ShaderProgram* program = new DX12ShaderProgram();
        program->m_NumWorkGroupsResourceIndex = 0xff; // 0xff == unused

        CreateShaderMeta(&ddf->m_Reflection, &program->m_BaseProgram);

        HashState64 program_hash;
        dmHashInit64(&program_hash, false);

        if (ddf_cp)
        {
            program->m_ComputeModule = new DX12ShaderModule();
            memset(program->m_ComputeModule, 0, sizeof(DX12ShaderModule));

            HRESULT hr = CreateShaderModule(context, "cs_6_0", ddf_cp->m_Source.m_Data, ddf_cp->m_Source.m_Count, program->m_ComputeModule);
            if (FAILED(hr))
            {
                if (error_buffer && error_buffer_size)
                    dmSnPrintf(error_buffer, error_buffer_size, "DX12 shader/root signature creation failed: 0x%08x", (unsigned) hr);
                DestroyProgram(&program->m_BaseProgram);
                DX12DeleteProgram(_context, (HProgram) program);
                return 0;
            }

            CreateProgramResourceBindings(program, NULL, NULL, program->m_ComputeModule);

            CreateRootSignatureResourceBindings(program, &ddf_cp, 1);

            // Prefer the serialized root signature from ShaderDesc so compute behaves like graphics (VS/PS),
            // and so offline-compiled blobs can safely strip embedded root signature data.
            if (ddf->m_HlslRootSignature.m_Count > 0)
            {
                BuildRootParameters(program, ddf->m_HlslRootSignature.m_Data, ddf->m_HlslRootSignature.m_Count);
                hr = context->m_Device->CreateRootSignature(0, ddf->m_HlslRootSignature.m_Data, ddf->m_HlslRootSignature.m_Count, DM_IID_PPV_ARGS(&program->m_RootSignature));
            }
            else
            {
                // Compatibility fallback for older assets where only embedded root signature data exists in the shader blob.
                BuildRootParameters(program, (const uint8_t*) program->m_ComputeModule->m_Data, program->m_ComputeModule->m_DataSize);
                hr = context->m_Device->CreateRootSignature(0, program->m_ComputeModule->m_Data, program->m_ComputeModule->m_DataSize, DM_IID_PPV_ARGS(&program->m_RootSignature));
            }
            if (FAILED(hr))
            {
                if (error_buffer && error_buffer_size)
                    dmSnPrintf(error_buffer, error_buffer_size, "DX12 shader/root signature creation failed: 0x%08x", (unsigned) hr);
                DestroyProgram(&program->m_BaseProgram);
                DX12DeleteProgram(_context, (HProgram) program);
                return 0;
            }

            // Create the hash
            dmHashUpdateBuffer64(&program_hash, &program->m_ComputeModule->m_Hash, sizeof(program->m_ComputeModule->m_Hash));
        }
        else
        {
            program->m_VertexModule = new DX12ShaderModule;
            program->m_FragmentModule = new DX12ShaderModule;
            memset(program->m_VertexModule, 0, sizeof(DX12ShaderModule));
            memset(program->m_FragmentModule, 0, sizeof(DX12ShaderModule));

            HRESULT hr = CreateShaderModule(context, "vs_6_0", ddf_vp->m_Source.m_Data, ddf_vp->m_Source.m_Count, program->m_VertexModule);
            if (FAILED(hr))
            {
                if (error_buffer && error_buffer_size)
                    dmSnPrintf(error_buffer, error_buffer_size, "DX12 shader/root signature creation failed: 0x%08x", (unsigned) hr);
                DestroyProgram(&program->m_BaseProgram);
                DX12DeleteProgram(_context, (HProgram) program);
                return 0;
            }

            hr = CreateShaderModule(context, "ps_6_0", ddf_fp->m_Source.m_Data, ddf_fp->m_Source.m_Count, program->m_FragmentModule);
            if (FAILED(hr))
            {
                if (error_buffer && error_buffer_size)
                    dmSnPrintf(error_buffer, error_buffer_size, "DX12 shader/root signature creation failed: 0x%08x", (unsigned) hr);
                DestroyProgram(&program->m_BaseProgram);
                DX12DeleteProgram(_context, (HProgram) program);
                return 0;
            }

            SetPixelShaderOutputFormats(program, ddf_fp);
            CreateProgramResourceBindings(program, program->m_VertexModule, program->m_FragmentModule, NULL);

            ShaderDesc::Shader* shaders[] = { ddf_vp, ddf_fp };
            CreateRootSignatureResourceBindings(program, shaders, 2);

            BuildRootParameters(program, ddf->m_HlslRootSignature.m_Data, ddf->m_HlslRootSignature.m_Count);
            hr = context->m_Device->CreateRootSignature(0, ddf->m_HlslRootSignature.m_Data, ddf->m_HlslRootSignature.m_Count, DM_IID_PPV_ARGS(&program->m_RootSignature));
            if (FAILED(hr))
            {
                if (error_buffer && error_buffer_size)
                    dmSnPrintf(error_buffer, error_buffer_size, "DX12 shader/root signature creation failed: 0x%08x", (unsigned) hr);
                DestroyProgram(&program->m_BaseProgram);
                DX12DeleteProgram(_context, (HProgram) program);
                return 0;
            }

            // Create the hash
            for (uint32_t i=0; i < program->m_BaseProgram.m_ShaderMeta.m_Inputs.Size(); i++)
            {
                dmHashUpdateBuffer64(&program_hash, &program->m_BaseProgram.m_ShaderMeta.m_Inputs[i].m_Binding, sizeof(program->m_BaseProgram.m_ShaderMeta.m_Inputs[i].m_Binding));
            }

            dmHashUpdateBuffer64(&program_hash, &program->m_VertexModule->m_Hash, sizeof(program->m_VertexModule->m_Hash));
            dmHashUpdateBuffer64(&program_hash, &program->m_FragmentModule->m_Hash, sizeof(program->m_FragmentModule->m_Hash));
        }

        program->m_Hash = dmHashFinal64(&program_hash);

        return (HProgram) program;
    }

    static void DX12DeleteProgram(HContext _context, HProgram _program)
    {
        DX12Context* context = (DX12Context*) _context;
        DX12ShaderProgram* program = (DX12ShaderProgram*) _program;
        DX12ShaderModule* modules[] = { program->m_VertexModule, program->m_FragmentModule, program->m_ComputeModule };
        for (uint32_t i = 0; i < DM_ARRAY_SIZE(modules); ++i)
        {
            DX12ShaderModule* module = modules[i];
            if (!module)
                continue;
            if (module->m_ShaderBlob)
                module->m_ShaderBlob->Release();
            else
                free(module->m_Data);
            if (module->m_RootSignatureBlob)
                module->m_RootSignatureBlob->Release();
            if (module->m_RootSignature)
                module->m_RootSignature->Release();
            delete module;
        }
        if (program->m_RootSignature)
        {
            dmArray<ID3D12RootSignature*>& retired = context->m_FrameResources[context->m_CurrentFrameIndex].m_RootSignaturesToDestroy;
            if (retired.Full())
                retired.OffsetCapacity(8);
            retired.Push(program->m_RootSignature);
        }
        if (context->m_CurrentProgram == program)
            context->m_CurrentProgram = 0;
        delete[] program->m_UniformData;
        delete program;
    }

    static bool DX12IsShaderLanguageSupported(HContext context, ShaderDesc::Language language, ShaderDesc::ShaderType shader_type)
    {
        return language == ShaderDesc::LANGUAGE_HLSL_60;
    }

    static ShaderDesc::Language DX12GetProgramLanguage(HProgram program)
    {
        return ShaderDesc::LANGUAGE_HLSL_60;
    }

    static void DX12EnableProgram(HContext context, HProgram program)
    {
        ((DX12Context*) context)->m_CurrentProgram = (DX12ShaderProgram*) program;
    }

    static void DX12DisableProgram(HContext context)
    {
        ((DX12Context*) context)->m_CurrentProgram = 0;
    }

    static bool DX12ReloadProgram(HContext context, HProgram handle, ShaderDesc* ddf, char* error_buffer, uint32_t error_buffer_size)
    {
        DX12ShaderProgram* replacement = (DX12ShaderProgram*) DX12NewProgram(context, ddf, error_buffer, error_buffer_size);
        if (!replacement)
            return false;
        DX12ShaderProgram* program = (DX12ShaderProgram*) handle;
        // These structs contain owning arrays and pointers; transfer ownership without copying their allocations.
        unsigned char previous[sizeof(DX12ShaderProgram)];
        memcpy(previous, program, sizeof(previous));
        memcpy(program, replacement, sizeof(previous));
        memcpy(replacement, previous, sizeof(previous));
        // Resource arrays retain their allocations, but this pointer targets the
        // array object embedded in the program we just moved from.
        Program& base_program = program->m_BaseProgram;
        for (uint32_t set = 0; set < base_program.m_MaxSet; ++set)
        {
            for (uint32_t binding = 0; binding < base_program.m_MaxBinding; ++binding)
            {
                ProgramResourceBinding& resource = base_program.m_ResourceBindings[set][binding];
                if (resource.m_Res)
                    resource.m_TypeInfos = &base_program.m_ShaderMeta.m_TypeInfos;
            }
        }
        DestroyProgram(&replacement->m_BaseProgram);
        DX12DeleteProgram(context, (HProgram) replacement);
        ((DX12Context*) context)->m_ViewportChanged = 1;
        return true;
    }

    static uint32_t DX12GetAttributeCount(HProgram prog)
    {
        DX12ShaderProgram* program = (DX12ShaderProgram*) prog;
        uint32_t num_vx_inputs = 0;
        for (int i = 0; i < program->m_BaseProgram.m_ShaderMeta.m_Inputs.Size(); ++i)
        {
            if (program->m_BaseProgram.m_ShaderMeta.m_Inputs[i].m_StageFlags & SHADER_STAGE_FLAG_VERTEX)
            {
                num_vx_inputs++;
            }
        }
        return num_vx_inputs;
    }

    static void DX12GetAttribute(HProgram prog, uint32_t index, dmhash_t* name_hash, Type* type, uint32_t* element_count, uint32_t* num_values, int32_t* location)
    {
        DX12ShaderProgram* program = (DX12ShaderProgram*) prog;
        uint32_t input_ix = 0;
        for (int i = 0; i < program->m_BaseProgram.m_ShaderMeta.m_Inputs.Size(); ++i)
        {
            if (program->m_BaseProgram.m_ShaderMeta.m_Inputs[i].m_StageFlags & SHADER_STAGE_FLAG_VERTEX)
            {
                if (input_ix == index)
                {
                    ShaderResourceBinding& attr = program->m_BaseProgram.m_ShaderMeta.m_Inputs[i];
                    *name_hash                  = attr.m_NameHash;
                    *type                       = ShaderDataTypeToGraphicsType(attr.m_Type.m_ShaderType);
                    *num_values                 = 1;
                    *location                   = attr.m_Binding;
                    *element_count              = GetShaderTypeSize(attr.m_Type.m_ShaderType) / sizeof(float);
                }
                input_ix++;
            }
        }
    }

    static void DX12SetConstantV4(HContext _context, const dmVMath::Vector4* data, int count, HUniformLocation base_location)
    {
        DX12Context* context = (DX12Context*) _context;
        assert(context->m_CurrentProgram);
        assert(base_location != INVALID_UNIFORM_LOCATION);

        DX12ShaderProgram* program = (DX12ShaderProgram*) context->m_CurrentProgram;
        uint32_t set               = UNIFORM_LOCATION_GET_OP0(base_location);
        uint32_t binding           = UNIFORM_LOCATION_GET_OP1(base_location);
        uint32_t buffer_offset     = UNIFORM_LOCATION_GET_OP2(base_location);
        assert(!(set == UNIFORM_LOCATION_MAX && binding == UNIFORM_LOCATION_MAX));

        ProgramResourceBinding& pgm_res = program->m_BaseProgram.m_ResourceBindings[set][binding];

        uint32_t offset = pgm_res.m_UniformBufferOffset + buffer_offset;
        WriteConstantData(offset, program->m_UniformData, (uint8_t*) data, sizeof(dmVMath::Vector4) * count);
    }

    static void DX12SetConstantM4(HContext _context, const dmVMath::Vector4* data, int count, HUniformLocation base_location)
    {
        DX12Context* context = (DX12Context*) _context;
        assert(context->m_CurrentProgram);
        assert(base_location != INVALID_UNIFORM_LOCATION);

        DX12ShaderProgram* program = (DX12ShaderProgram*) context->m_CurrentProgram;
        uint32_t set            = UNIFORM_LOCATION_GET_OP0(base_location);
        uint32_t binding        = UNIFORM_LOCATION_GET_OP1(base_location);
        uint32_t buffer_offset  = UNIFORM_LOCATION_GET_OP2(base_location);
        assert(!(set == UNIFORM_LOCATION_MAX && binding == UNIFORM_LOCATION_MAX));

        ProgramResourceBinding& pgm_res = program->m_BaseProgram.m_ResourceBindings[set][binding];

        uint32_t offset = pgm_res.m_UniformBufferOffset + buffer_offset;
        WriteConstantData(offset, program->m_UniformData, (uint8_t*) data, sizeof(dmVMath::Vector4) * 4 * count);
     }

    static void DX12SetSampler(HContext _context, HUniformLocation location, int32_t unit)
    {
        DX12Context* context = (DX12Context*) _context;
        assert(context->m_CurrentProgram);
        assert(location != INVALID_UNIFORM_LOCATION);

        DX12ShaderProgram* program = (DX12ShaderProgram*) context->m_CurrentProgram;
        uint32_t set         = UNIFORM_LOCATION_GET_OP0(location);
        uint32_t binding     = UNIFORM_LOCATION_GET_OP1(location);
        assert(!(set == UNIFORM_LOCATION_MAX && binding == UNIFORM_LOCATION_MAX));

        assert(program->m_BaseProgram.m_ResourceBindings[set][binding].m_Res);
        program->m_BaseProgram.m_ResourceBindings[set][binding].m_TextureUnit = unit;
    }

    static void CreateMultisampleColor(DX12Context* context, DX12RenderTarget* rt, uint32_t attachment, const D3D12_RESOURCE_DESC& resolve_desc)
    {
        if (rt->m_MultisampleColor[attachment])
        {
            dmArray<ID3D12Resource*>& retired = context->m_FrameResources[context->m_CurrentFrameIndex].m_ResourcesToDestroy;
            if (retired.Full())
                retired.OffsetCapacity(8);
            retired.Push(rt->m_MultisampleColor[attachment]);
            rt->m_MultisampleColor[attachment] = 0;
        }
        if (rt->m_SampleDesc.Count <= 1)
            return;
        D3D12_RESOURCE_DESC desc = resolve_desc;
        desc.SampleDesc = rt->m_SampleDesc;
        D3D12_CLEAR_VALUE clear = {};
        clear.Format = desc.Format;
        HRESULT hr = context->m_Device->CreateCommittedResource(&CD3DX12_HEAP_PROPERTIES(D3D12_HEAP_TYPE_DEFAULT),
            D3D12_HEAP_FLAG_NONE, &desc, D3D12_RESOURCE_STATE_RENDER_TARGET, &clear, DM_IID_PPV_ARGS(&rt->m_MultisampleColor[attachment]));
        CHECK_HR_ERROR(hr);
    }

    static HRenderTarget DX12NewRenderTarget(HContext _context, uint32_t buffer_type_flags, const RenderTargetCreationParams params)
    {
        DX12Context* context = (DX12Context*) _context;
        DX12RenderTarget* rt     = new DX12RenderTarget();
        rt->m_Format             = DXGI_FORMAT_UNKNOWN;
        rt->m_DsvFormat          = DXGI_FORMAT_UNKNOWN;
        rt->m_SampleDesc.Count   = 1;
        rt->m_SampleDesc.Quality = 0;

        RenderTarget* brt = &rt->m_Base;
        brt->m_Id         = GetNextRenderTargetId();

        memcpy(brt->m_ColorTextureParams, params.m_ColorBufferParams, sizeof(TextureParams) * MAX_BUFFER_COLOR_ATTACHMENTS);
        brt->m_DepthBufferParams         = params.m_DepthBufferParams;
        brt->m_StencilBufferParams       = params.m_StencilBufferParams;
        brt->m_DepthStencilTextureParams = (buffer_type_flags & BUFFER_TYPE_DEPTH_BIT) ?
            params.m_DepthBufferParams :
            params.m_StencilBufferParams;
        uint32_t samples = params.m_TextureType == TEXTURE_TYPE_CUBE_MAP ? 1 : dmMath::Max(1u, (uint32_t) params.m_SampleCount);
        const BufferType sample_flags[] = { BUFFER_TYPE_COLOR0_BIT, BUFFER_TYPE_COLOR1_BIT, BUFFER_TYPE_COLOR2_BIT, BUFFER_TYPE_COLOR3_BIT };
        const DXGI_FORMAT depth_format = buffer_type_flags & BUFFER_TYPE_STENCIL_BIT ? DXGI_FORMAT_D24_UNORM_S8_UINT :
            buffer_type_flags & BUFFER_TYPE_DEPTH_BIT ? DXGI_FORMAT_D32_FLOAT : DXGI_FORMAT_UNKNOWN;
        for (uint32_t i = 0; i < MAX_BUFFER_COLOR_ATTACHMENTS; ++i)
            if (buffer_type_flags & sample_flags[i])
                samples = dmMath::Min(samples, GetClosestMultiSamplingCount(context->m_Device,
                    GetDXGIRenderTargetFormatFromTextureFormat(params.m_ColorBufferParams[i].m_Format), depth_format, samples));
        if (!(buffer_type_flags & (BUFFER_TYPE_COLOR0_BIT | BUFFER_TYPE_COLOR1_BIT | BUFFER_TYPE_COLOR2_BIT | BUFFER_TYPE_COLOR3_BIT)))
            samples = GetClosestMultiSamplingCount(context->m_Device, DXGI_FORMAT_UNKNOWN, depth_format, samples);
        brt->m_SampleCount = ConformRenderTargetSampleCount(params.m_SampleCount, samples, "DX12");
        rt->m_SampleDesc.Count = brt->m_SampleCount;
        brt->m_TextureType = params.m_TextureType;

        const BufferType color_buffer_flags[] = {
            BUFFER_TYPE_COLOR0_BIT,
            BUFFER_TYPE_COLOR1_BIT,
            BUFFER_TYPE_COLOR2_BIT,
            BUFFER_TYPE_COLOR3_BIT,
        };

        DX12Texture* color_attachments[MAX_BUFFER_COLOR_ATTACHMENTS] = {};
        DX12Texture* depth_stencil_attachment = 0;

        HRESULT hr;

        uint32_t color_attachment_count = 0;
        for (int i = 0; i < MAX_BUFFER_COLOR_ATTACHMENTS; ++i)
        {
            const BufferType buffer_type = color_buffer_flags[i];
            if (buffer_type_flags & buffer_type)
            {
                TextureParams& color_buffer_params = brt->m_ColorTextureParams[i];
                HTexture new_texture_color_handle  = NewTexture(_context, GetResolveTextureCreationParams(params.m_ColorBufferCreationParams[i]));
                DX12Texture* new_texture_color     = GetAssetFromContainer<DX12Texture>(context->m_BaseContext.m_AssetHandleContainer, new_texture_color_handle);

                color_attachments[color_attachment_count] = new_texture_color;
                brt->m_TextureColor[i] = new_texture_color_handle;

                if (color_buffer_params.m_Format == TEXTURE_FORMAT_RGB)
                {
                    color_buffer_params.m_Format = TEXTURE_FORMAT_RGBA;
                }

                DXGI_FORMAT dxgi_format = GetDXGIRenderTargetFormatFromTextureFormat(color_buffer_params.m_Format);
                if (color_attachment_count == 0)
                {
                    rt->m_Format = dxgi_format;
                }

                D3D12_RESOURCE_DESC texture_desc = {};
                texture_desc.Dimension           = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
                texture_desc.Width               = color_buffer_params.m_Width;
                texture_desc.Height              = color_buffer_params.m_Height;
                texture_desc.DepthOrArraySize    = brt->m_TextureType == TEXTURE_TYPE_CUBE_MAP ? CUBEMAP_FACE_COUNT : 1;
                texture_desc.MipLevels           = 1;
                texture_desc.Format              = dxgi_format;
                texture_desc.SampleDesc.Count    = 1; // No MSAA
                texture_desc.SampleDesc.Quality  = 0;
                texture_desc.Layout              = D3D12_TEXTURE_LAYOUT_UNKNOWN;
                texture_desc.Flags               = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;

                D3D12_CLEAR_VALUE clear_value = {};
                clear_value.Format            = dxgi_format;

                hr = context->m_Device->CreateCommittedResource(
                    &CD3DX12_HEAP_PROPERTIES(D3D12_HEAP_TYPE_DEFAULT),
                    D3D12_HEAP_FLAG_NONE,
                    &texture_desc,
                    D3D12_RESOURCE_STATE_COMMON,
                    &clear_value,
                    DM_IID_PPV_ARGS(&new_texture_color->m_Resource)
                );
                CHECK_HR_ERROR(hr);

                new_texture_color->m_ResourceDesc = texture_desc;
                InitializeTextureResourceStates(context->m_Device, new_texture_color, D3D12_RESOURCE_STATE_COMMON);
                new_texture_color->m_Base.m_Format      = color_buffer_params.m_Format;
                SetTextureResourceSize(&new_texture_color->m_Base, sizeof(DX12Texture));

                CreateMultisampleColor(context, rt, color_attachment_count, texture_desc);
                color_attachment_count++;
            }
        }

        brt->m_ColorAttachmentCount = color_attachment_count;

        uint8_t has_depth         = buffer_type_flags & dmGraphics::BUFFER_TYPE_DEPTH_BIT;
        uint8_t has_stencil       = buffer_type_flags & dmGraphics::BUFFER_TYPE_STENCIL_BIT;
        uint8_t has_depth_stencil = has_depth || has_stencil;

        // Create attachments
        if (color_attachment_count)
        {
            // this heap is a render target view heap
            D3D12_DESCRIPTOR_HEAP_DESC rt_view_heap_desc = {};
            const uint32_t face_count = brt->m_TextureType == TEXTURE_TYPE_CUBE_MAP ? CUBEMAP_FACE_COUNT : 1;
            rt_view_heap_desc.NumDescriptors             = color_attachment_count * face_count;
            rt_view_heap_desc.Type                       = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
            rt_view_heap_desc.Flags                      = D3D12_DESCRIPTOR_HEAP_FLAG_NONE;

            hr = context->m_Device->CreateDescriptorHeap(&rt_view_heap_desc, DM_IID_PPV_ARGS(&rt->m_ColorAttachmentDescriptorHeap));
            CHECK_HR_ERROR(hr);

            D3D12_CPU_DESCRIPTOR_HANDLE rtv_handle = rt->m_ColorAttachmentDescriptorHeap->GetCPUDescriptorHandleForHeapStart();
            UINT rtv_descriptor_size               = context->m_Device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);

            for (uint32_t face = 0; face < face_count; ++face)
            {
                for (int i = 0; i < color_attachment_count; ++i)
                {
                    D3D12_RENDER_TARGET_VIEW_DESC rtv_desc = {};
                    rtv_desc.Format                        = color_attachments[i]->m_Resource->GetDesc().Format;
                    rtv_desc.ViewDimension                 = rt->m_SampleDesc.Count > 1 ? D3D12_RTV_DIMENSION_TEXTURE2DMS : face_count == 1 ? D3D12_RTV_DIMENSION_TEXTURE2D : D3D12_RTV_DIMENSION_TEXTURE2DARRAY;
                    if (face_count > 1)
                    {
                        rtv_desc.Texture2DArray.MipSlice        = 0;
                        rtv_desc.Texture2DArray.FirstArraySlice = face;
                        rtv_desc.Texture2DArray.ArraySize       = 1;
                    }
                    context->m_Device->CreateRenderTargetView(rt->m_MultisampleColor[i] ? rt->m_MultisampleColor[i] : color_attachments[i]->m_Resource, &rtv_desc, rtv_handle);
                    rtv_handle.ptr += rtv_descriptor_size;
                }
            }
        }

        if (has_depth_stencil)
        {
            brt->m_DepthStencilTextureParams = (buffer_type_flags & BUFFER_TYPE_DEPTH_BIT) ?
                params.m_DepthBufferParams :
                params.m_StencilBufferParams;
            ClearTextureParamsData(brt->m_DepthStencilTextureParams);

            const TextureCreationParams& stencil_depth_create_params = has_depth ? params.m_DepthBufferCreationParams : params.m_StencilBufferCreationParams;

            HTexture texture_depth_stencil         = NewTexture(_context, stencil_depth_create_params);
            DX12Texture* texture_depth_stencil_ptr = GetAssetFromContainer<DX12Texture>(context->m_BaseContext.m_AssetHandleContainer, texture_depth_stencil);
            brt->m_TextureDepthStencil             = texture_depth_stencil;

            DXGI_FORMAT ds_format = DXGI_FORMAT_D24_UNORM_S8_UINT;

            if (has_depth && !has_stencil)
            {
                ds_format = DXGI_FORMAT_D32_FLOAT;
            }

            D3D12_RESOURCE_DESC ds_desc = {};
            ds_desc.Dimension           = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
            ds_desc.Width               = stencil_depth_create_params.m_Width;
            ds_desc.Height              = stencil_depth_create_params.m_Height;
            ds_desc.DepthOrArraySize    = brt->m_TextureType == TEXTURE_TYPE_CUBE_MAP ? CUBEMAP_FACE_COUNT : 1;
            ds_desc.MipLevels           = 1;
            ds_desc.Format              = GetDXGIDepthStencilResourceFormat(ds_format);
            ds_desc.SampleDesc          = rt->m_SampleDesc;
            ds_desc.SampleDesc.Quality  = 0;
            ds_desc.Layout              = D3D12_TEXTURE_LAYOUT_UNKNOWN;
            ds_desc.Flags               = D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL;

            D3D12_CLEAR_VALUE clear_value    = {};
            clear_value.Format               = ds_format;
            clear_value.DepthStencil.Depth   = 1.0f;
            clear_value.DepthStencil.Stencil = 0;

            hr = context->m_Device->CreateCommittedResource(
                &CD3DX12_HEAP_PROPERTIES(D3D12_HEAP_TYPE_DEFAULT),
                D3D12_HEAP_FLAG_NONE,
                &ds_desc,
                D3D12_RESOURCE_STATE_DEPTH_WRITE, // Initial state
                &clear_value,
                DM_IID_PPV_ARGS(&texture_depth_stencil_ptr->m_Resource)
            );
            CHECK_HR_ERROR(hr);
            texture_depth_stencil_ptr->m_ResourceDesc = ds_desc;
            InitializeTextureResourceStates(context->m_Device, texture_depth_stencil_ptr, D3D12_RESOURCE_STATE_DEPTH_WRITE);
            texture_depth_stencil_ptr->m_Base.m_Format      = rt->m_Base.m_DepthStencilTextureParams.m_Format;
            SetTextureResourceSize(&texture_depth_stencil_ptr->m_Base, sizeof(DX12Texture));

            // Create DSV descriptor heap
            D3D12_DESCRIPTOR_HEAP_DESC dsv_heap_desc = {};
            const uint32_t face_count = brt->m_TextureType == TEXTURE_TYPE_CUBE_MAP ? CUBEMAP_FACE_COUNT : 1;
            dsv_heap_desc.NumDescriptors             = face_count;
            dsv_heap_desc.Type                       = D3D12_DESCRIPTOR_HEAP_TYPE_DSV;
            dsv_heap_desc.Flags                      = D3D12_DESCRIPTOR_HEAP_FLAG_NONE;

            hr = context->m_Device->CreateDescriptorHeap(&dsv_heap_desc, DM_IID_PPV_ARGS(&rt->m_DepthStencilDescriptorHeap));
            CHECK_HR_ERROR(hr);

            D3D12_DEPTH_STENCIL_VIEW_DESC dsv_desc = {};
            dsv_desc.Format              = ds_format;
            dsv_desc.ViewDimension       = rt->m_SampleDesc.Count > 1 ? D3D12_DSV_DIMENSION_TEXTURE2DMS : face_count == 1 ? D3D12_DSV_DIMENSION_TEXTURE2D : D3D12_DSV_DIMENSION_TEXTURE2DARRAY;
            dsv_desc.Flags               = D3D12_DSV_FLAG_NONE;
            D3D12_CPU_DESCRIPTOR_HANDLE dsv_handle = rt->m_DepthStencilDescriptorHeap->GetCPUDescriptorHandleForHeapStart();
            const UINT dsv_descriptor_size = context->m_Device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_DSV);
            for (uint32_t face = 0; face < face_count; ++face)
            {
                if (face_count > 1)
                {
                    dsv_desc.Texture2DArray.MipSlice        = 0;
                    dsv_desc.Texture2DArray.FirstArraySlice = face;
                    dsv_desc.Texture2DArray.ArraySize       = 1;
                }
                context->m_Device->CreateDepthStencilView(texture_depth_stencil_ptr->m_Resource, &dsv_desc, dsv_handle);
                dsv_handle.ptr += dsv_descriptor_size;
            }

            brt->m_TextureDepthStencil = texture_depth_stencil;
            rt->m_DsvFormat            = ds_format;
        }

        ResetRenderTargetScissor(context, rt);

        return StoreAssetInContainer(context->m_BaseContext.m_AssetHandleContainer, rt, ASSET_TYPE_RENDER_TARGET);
    }

    static void DX12DeleteRenderTarget(HContext context, HRenderTarget render_target)
    {
        DX12Context* ctx = (DX12Context*)context;
        DX12RenderTarget* rt = GetAssetFromContainer<DX12RenderTarget>(ctx->m_BaseContext.m_AssetHandleContainer, render_target);
        if (!rt)
            return;

        RenderTarget* brt = &rt->m_Base;
        if (ctx->m_CurrentRenderTarget == render_target)
        {
            EndRenderPass(ctx);
            if (ctx->m_MainRenderTarget == render_target)
                ctx->m_MainRenderTarget = 0;
            ctx->m_CurrentRenderTarget = ctx->m_MainRenderTarget;
            ctx->m_BaseContext.m_BoundRenderTarget = 0;
            if (ctx->m_FrameBegun && ctx->m_MainRenderTarget)
            {
                ctx->m_ViewportChanged = 1;
                BeginRenderPass(ctx, ctx->m_MainRenderTarget);
            }
        }
        for (uint32_t i = 0; i < MAX_BUFFER_COLOR_ATTACHMENTS; i++)
        {
            if (rt->m_MultisampleColor[i])
            {
                dmArray<ID3D12Resource*>& retired = ctx->m_FrameResources[ctx->m_CurrentFrameIndex].m_ResourcesToDestroy;
                if (retired.Full())
                    retired.OffsetCapacity(8);
                retired.Push(rt->m_MultisampleColor[i]);
            }
            if (brt->m_TextureColor[i])
            {
                DX12DeleteTexture(context, brt->m_TextureColor[i]);
                brt->m_TextureColor[i] = 0;
            }
        }
        if (brt->m_TextureDepthStencil)
        {
            DX12DeleteTexture(context, brt->m_TextureDepthStencil);
            brt->m_TextureDepthStencil = 0;
        }

        if (rt->m_ColorAttachmentDescriptorHeap)
        {
            rt->m_ColorAttachmentDescriptorHeap->Release();
            rt->m_ColorAttachmentDescriptorHeap = 0;
        }
        if (rt->m_DepthStencilDescriptorHeap)
        {
            rt->m_DepthStencilDescriptorHeap->Release();
            rt->m_DepthStencilDescriptorHeap = 0;
        }

        ctx->m_BaseContext.m_AssetHandleContainer.Release(GetOpaqueHandle(render_target));
        delete rt;
    }

    static void DX12SetRenderTarget(HContext _context, HRenderTarget render_target, const RenderTargetBindingParams& params)
    {
        DX12Context* context = (DX12Context*) _context;
        HRenderTarget new_rt = render_target != 0x0 ? render_target : context->m_MainRenderTarget;
        DX12RenderTarget* rt = GetAssetFromContainer<DX12RenderTarget>(context->m_BaseContext.m_AssetHandleContainer, new_rt);
        if (!rt)
        {
            new_rt = context->m_MainRenderTarget;
            rt = GetAssetFromContainer<DX12RenderTarget>(context->m_BaseContext.m_AssetHandleContainer, new_rt);
        }
        if (context->m_CurrentRenderTarget == new_rt && rt->m_Base.m_IsBound && rt->m_Base.m_CubeMapFace == params.m_CubeMapFace)
            return;
        if (rt->m_Base.m_CubeMapFace != params.m_CubeMapFace)
            EndRenderPass(context);
        rt->m_Base.m_CubeMapFace = params.m_CubeMapFace;
        context->m_ViewportChanged = 1;
        BeginRenderPass(context, new_rt);
    }

    static void DX12SetRenderTargetSize(HContext _context, HRenderTarget render_target, uint32_t width, uint32_t height)
    {
        DX12Context* context = (DX12Context*) _context;
        DX12RenderTarget* rt = GetAssetFromContainer<DX12RenderTarget>(context->m_BaseContext.m_AssetHandleContainer, render_target);
        if (!rt)
            return;

        RenderTarget* brt = &rt->m_Base;
        const bool was_bound = context->m_CurrentRenderTarget == render_target && brt->m_IsBound;
        if (was_bound)
        {
            EndRenderPass(context);
        }

        if (rt->m_ColorAttachmentDescriptorHeap)
        {
            rt->m_ColorAttachmentDescriptorHeap->Release();
            rt->m_ColorAttachmentDescriptorHeap = 0;
        }
        if (rt->m_DepthStencilDescriptorHeap)
        {
            rt->m_DepthStencilDescriptorHeap->Release();
            rt->m_DepthStencilDescriptorHeap = 0;
        }

        uint32_t color_attachment_count = 0;
        rt->m_Format = DXGI_FORMAT_UNKNOWN;

        for (uint32_t i = 0; i < MAX_BUFFER_COLOR_ATTACHMENTS; ++i)
        {
            TextureParams& color_buffer_params = brt->m_ColorTextureParams[i];
            color_buffer_params.m_Width        = width;
            color_buffer_params.m_Height       = height;

            if (!brt->m_TextureColor[i])
                continue;

            DX12Texture* texture_color = GetAssetFromContainer<DX12Texture>(context->m_BaseContext.m_AssetHandleContainer, brt->m_TextureColor[i]);
            if (!texture_color)
                continue;

            if (color_buffer_params.m_Format == TEXTURE_FORMAT_RGB)
            {
                color_buffer_params.m_Format = TEXTURE_FORMAT_RGBA;
            }

            DXGI_FORMAT dxgi_format = GetDXGIRenderTargetFormatFromTextureFormat(color_buffer_params.m_Format);
            if (color_attachment_count == 0)
            {
                rt->m_Format = dxgi_format;
            }

            DestroyTextureResourceDeferred(context, texture_color);

            D3D12_RESOURCE_DESC texture_desc = {};
            texture_desc.Dimension           = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
            texture_desc.Width               = width;
            texture_desc.Height              = height;
            texture_desc.DepthOrArraySize    = brt->m_TextureType == TEXTURE_TYPE_CUBE_MAP ? CUBEMAP_FACE_COUNT : 1;
            texture_desc.MipLevels           = 1;
            texture_desc.Format              = dxgi_format;
            texture_desc.SampleDesc.Count    = 1;
            texture_desc.SampleDesc.Quality  = 0;
            texture_desc.Layout              = D3D12_TEXTURE_LAYOUT_UNKNOWN;
            texture_desc.Flags               = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;

            D3D12_CLEAR_VALUE clear_value = {};
            clear_value.Format            = dxgi_format;

            HRESULT hr = context->m_Device->CreateCommittedResource(
                &CD3DX12_HEAP_PROPERTIES(D3D12_HEAP_TYPE_DEFAULT),
                D3D12_HEAP_FLAG_NONE,
                &texture_desc,
                D3D12_RESOURCE_STATE_COMMON,
                &clear_value,
                DM_IID_PPV_ARGS(&texture_color->m_Resource)
            );
            CHECK_HR_ERROR(hr);

            InitializeTextureResourceStates(context->m_Device, texture_color, D3D12_RESOURCE_STATE_COMMON);
            texture_color->m_ResourceDesc      = texture_desc;
            texture_color->m_Base.m_Width      = width;
            texture_color->m_Base.m_Height     = height;
            texture_color->m_Base.m_Format     = color_buffer_params.m_Format;
            SetTextureResourceSize(&texture_color->m_Base, sizeof(DX12Texture));

            CreateMultisampleColor(context, rt, color_attachment_count, texture_desc);
            color_attachment_count++;
        }

        brt->m_ColorAttachmentCount = color_attachment_count;

        if (brt->m_TextureDepthStencil)
        {
            brt->m_DepthStencilTextureParams.m_Width = width;
            brt->m_DepthStencilTextureParams.m_Height = height;
            brt->m_DepthBufferParams.m_Width = width;
            brt->m_DepthBufferParams.m_Height = height;
            brt->m_StencilBufferParams.m_Width = width;
            brt->m_StencilBufferParams.m_Height = height;

            DX12Texture* texture_depth_stencil = GetAssetFromContainer<DX12Texture>(context->m_BaseContext.m_AssetHandleContainer, brt->m_TextureDepthStencil);
            if (texture_depth_stencil)
            {
                DestroyTextureResourceDeferred(context, texture_depth_stencil);

                DXGI_FORMAT ds_format = rt->m_DsvFormat != DXGI_FORMAT_UNKNOWN ? rt->m_DsvFormat : DXGI_FORMAT_D24_UNORM_S8_UINT;

                D3D12_RESOURCE_DESC ds_desc = {};
                ds_desc.Dimension           = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
                ds_desc.Width               = width;
                ds_desc.Height              = height;
                ds_desc.DepthOrArraySize    = brt->m_TextureType == TEXTURE_TYPE_CUBE_MAP ? CUBEMAP_FACE_COUNT : 1;
                ds_desc.MipLevels           = 1;
                ds_desc.Format              = GetDXGIDepthStencilResourceFormat(ds_format);
                ds_desc.SampleDesc          = rt->m_SampleDesc;
                ds_desc.SampleDesc.Quality  = 0;
                ds_desc.Layout              = D3D12_TEXTURE_LAYOUT_UNKNOWN;
                ds_desc.Flags               = D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL;

                D3D12_CLEAR_VALUE clear_value    = {};
                clear_value.Format               = ds_format;
                clear_value.DepthStencil.Depth   = 1.0f;
                clear_value.DepthStencil.Stencil = 0;

                HRESULT hr = context->m_Device->CreateCommittedResource(
                    &CD3DX12_HEAP_PROPERTIES(D3D12_HEAP_TYPE_DEFAULT),
                    D3D12_HEAP_FLAG_NONE,
                    &ds_desc,
                    D3D12_RESOURCE_STATE_DEPTH_WRITE,
                    &clear_value,
                    DM_IID_PPV_ARGS(&texture_depth_stencil->m_Resource)
                );
                CHECK_HR_ERROR(hr);

                InitializeTextureResourceStates(context->m_Device, texture_depth_stencil, D3D12_RESOURCE_STATE_DEPTH_WRITE);
                texture_depth_stencil->m_ResourceDesc      = ds_desc;
                texture_depth_stencil->m_Base.m_Width      = width;
                texture_depth_stencil->m_Base.m_Height     = height;
                texture_depth_stencil->m_Base.m_Format     = brt->m_DepthStencilTextureParams.m_Format;
                SetTextureResourceSize(&texture_depth_stencil->m_Base, sizeof(DX12Texture));
            }
        }

        if (color_attachment_count)
        {
            D3D12_DESCRIPTOR_HEAP_DESC rt_view_heap_desc = {};
            const uint32_t face_count = brt->m_TextureType == TEXTURE_TYPE_CUBE_MAP ? CUBEMAP_FACE_COUNT : 1;
            rt_view_heap_desc.NumDescriptors             = color_attachment_count * face_count;
            rt_view_heap_desc.Type                       = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
            rt_view_heap_desc.Flags                      = D3D12_DESCRIPTOR_HEAP_FLAG_NONE;

            HRESULT hr = context->m_Device->CreateDescriptorHeap(&rt_view_heap_desc, DM_IID_PPV_ARGS(&rt->m_ColorAttachmentDescriptorHeap));
            CHECK_HR_ERROR(hr);

            D3D12_CPU_DESCRIPTOR_HANDLE rtv_handle = rt->m_ColorAttachmentDescriptorHeap->GetCPUDescriptorHandleForHeapStart();
            UINT rtv_descriptor_size               = context->m_Device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);

            for (uint32_t face = 0; face < face_count; ++face)
            {
                uint32_t color_index = 0;
                for (uint32_t i = 0; i < MAX_BUFFER_COLOR_ATTACHMENTS; ++i)
                {
                    if (brt->m_TextureColor[i])
                    {
                        DX12Texture* texture_color = GetAssetFromContainer<DX12Texture>(context->m_BaseContext.m_AssetHandleContainer, brt->m_TextureColor[i]);
                        D3D12_RENDER_TARGET_VIEW_DESC rtv_desc = {};
                        rtv_desc.Format = texture_color->m_Resource->GetDesc().Format;
                        rtv_desc.ViewDimension = rt->m_SampleDesc.Count > 1 ? D3D12_RTV_DIMENSION_TEXTURE2DMS : face_count == 1 ? D3D12_RTV_DIMENSION_TEXTURE2D : D3D12_RTV_DIMENSION_TEXTURE2DARRAY;
                        if (face_count > 1)
                        {
                            rtv_desc.Texture2DArray.MipSlice = 0;
                            rtv_desc.Texture2DArray.FirstArraySlice = face;
                            rtv_desc.Texture2DArray.ArraySize = 1;
                        }
                        context->m_Device->CreateRenderTargetView(rt->m_MultisampleColor[color_index] ? rt->m_MultisampleColor[color_index] : texture_color->m_Resource, &rtv_desc, rtv_handle);
                        ++color_index;
                        rtv_handle.ptr += rtv_descriptor_size;
                    }
                }
            }
        }
        if (brt->m_TextureDepthStencil)
        {
            D3D12_DESCRIPTOR_HEAP_DESC dsv_heap_desc = {};
            const uint32_t face_count = brt->m_TextureType == TEXTURE_TYPE_CUBE_MAP ? CUBEMAP_FACE_COUNT : 1;
            dsv_heap_desc.NumDescriptors             = face_count;
            dsv_heap_desc.Type                       = D3D12_DESCRIPTOR_HEAP_TYPE_DSV;
            dsv_heap_desc.Flags                      = D3D12_DESCRIPTOR_HEAP_FLAG_NONE;

            HRESULT hr = context->m_Device->CreateDescriptorHeap(&dsv_heap_desc, DM_IID_PPV_ARGS(&rt->m_DepthStencilDescriptorHeap));
            CHECK_HR_ERROR(hr);

            D3D12_DEPTH_STENCIL_VIEW_DESC dsv_desc = {};
            dsv_desc.Format                        = rt->m_DsvFormat;
            dsv_desc.ViewDimension                 = rt->m_SampleDesc.Count > 1 ? D3D12_DSV_DIMENSION_TEXTURE2DMS : face_count == 1 ? D3D12_DSV_DIMENSION_TEXTURE2D : D3D12_DSV_DIMENSION_TEXTURE2DARRAY;
            dsv_desc.Flags                         = D3D12_DSV_FLAG_NONE;

            DX12Texture* texture_depth_stencil = GetAssetFromContainer<DX12Texture>(context->m_BaseContext.m_AssetHandleContainer, brt->m_TextureDepthStencil);
            D3D12_CPU_DESCRIPTOR_HANDLE dsv_handle = rt->m_DepthStencilDescriptorHeap->GetCPUDescriptorHandleForHeapStart();
            const UINT dsv_descriptor_size = context->m_Device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_DSV);
            for (uint32_t face = 0; face < face_count; ++face)
            {
                if (face_count > 1)
                {
                    dsv_desc.Texture2DArray.MipSlice = 0;
                    dsv_desc.Texture2DArray.FirstArraySlice = face;
                    dsv_desc.Texture2DArray.ArraySize = 1;
                }
                context->m_Device->CreateDepthStencilView(texture_depth_stencil->m_Resource, &dsv_desc, dsv_handle);
                dsv_handle.ptr += dsv_descriptor_size;
            }
        }

        rt->m_Scissor.left   = 0;
        rt->m_Scissor.top    = 0;
        rt->m_Scissor.right  = (LONG) width;
        rt->m_Scissor.bottom = (LONG) height;

        context->m_ViewportChanged = 1;
        if (was_bound)
            BeginRenderPass(context, render_target);
    }

    static uint32_t DX12GetMaxTextureSize(HContext context)
    {
        return D3D12_REQ_TEXTURE2D_U_OR_V_DIMENSION; //=16384
    }

    static HTexture DX12NewTexture(HContext _context, const TextureCreationParams& params)
    {
        DX12Context* context = (DX12Context*) _context;
        DX12Texture* tex = new DX12Texture;
        memset(tex, 0, sizeof(DX12Texture));

        tex->m_Base.m_Type        = params.m_Type;
        tex->m_Base.m_Width       = params.m_Width;
        tex->m_Base.m_Height      = params.m_Height;
        tex->m_Base.m_Depth       = dmMath::Max((uint16_t)1, params.m_Depth);
        tex->m_Base.m_MipMapCount = params.m_MipMapCount;
        tex->m_Base.m_PageCount   = params.m_Type == TEXTURE_TYPE_CUBE_MAP ? CUBEMAP_FACE_COUNT : dmMath::Max((uint16_t)1, (uint16_t) params.m_LayerCount);
        if (params.m_Type == TEXTURE_TYPE_2D_ARRAY)
        {
            // Large arrays can specify their layer count via the 16-bit depth field.
            tex->m_Base.m_PageCount = dmMath::Max(tex->m_Base.m_PageCount, tex->m_Base.m_Depth);
        }
        tex->m_Base.m_NumTextureIds   = 1;
        tex->m_Base.m_UsageHintFlags    = params.m_UsageHintBits;

        if (params.m_OriginalWidth == 0)
        {
            tex->m_Base.m_OriginalWidth  = params.m_Width;
            tex->m_Base.m_OriginalHeight = params.m_Height;
            tex->m_Base.m_OriginalDepth  = params.m_Depth;
        }
        else
        {
            tex->m_Base.m_OriginalWidth  = params.m_OriginalWidth;
            tex->m_Base.m_OriginalHeight = params.m_OriginalHeight;
            tex->m_Base.m_OriginalDepth  = params.m_OriginalDepth;
        }
        return StoreAssetInContainer(context->m_BaseContext.m_AssetHandleContainer, tex, ASSET_TYPE_TEXTURE);
    }

    static void DX12DeleteTexture(HContext context, HTexture texture)
    {
        DX12Context* ctx = (DX12Context*)context;
        DX12Texture* tex = GetAssetFromContainer<DX12Texture>(ctx->m_BaseContext.m_AssetHandleContainer, texture);
        if (!tex)
            return;

        DestroyTextureResourceDeferred(ctx, tex);
        ctx->m_BaseContext.m_AssetHandleContainer.Release(GetOpaqueHandle(texture));
        delete tex;
    }

    static HandleResult DX12GetTextureHandle(HTexture texture, void** out_handle)
    {

        return HANDLE_RESULT_OK;
    }

    static int32_t GetTextureSamplerIndex(DX12Context* context, TextureFilter minfilter, TextureFilter magfilter, TextureWrap uwrap, TextureWrap vwrap, TextureWrap wwrap, uint8_t maxLod, float max_anisotropy)
    {
        if (minfilter == TEXTURE_FILTER_DEFAULT)
            minfilter = context->m_BaseContext.m_DefaultTextureMinFilter;
        if (magfilter == TEXTURE_FILTER_DEFAULT)
            magfilter = context->m_BaseContext.m_DefaultTextureMagFilter;

        for (uint32_t i=0; i < context->m_TextureSamplers.Size(); i++)
        {
            const DX12TextureSampler& sampler = context->m_TextureSamplers[i];
            if (sampler.m_MagFilter     == magfilter &&
                sampler.m_MinFilter     == minfilter &&
                sampler.m_AddressModeU  == uwrap     &&
                sampler.m_AddressModeV  == vwrap     &&
                sampler.m_AddressModeW  == wwrap     &&
                sampler.m_MaxLod        == maxLod    &&
                sampler.m_MaxAnisotropy == max_anisotropy)
            {
                return (int32_t)i;
            }
        }

        return -1;
    }

    static inline float GetClampedMaxAnisotropy(float max_anisotropy_requested)
    {
        return dmMath::Min(max_anisotropy_requested, (float)D3D12_REQ_MAXANISOTROPY); // D3D12_REQ_MAXANISOTROPY=16
    }

    static inline D3D12_FILTER GetSamplerFilter(DX12Context* context, TextureFilter minfilter, TextureFilter magfilter)
    {
        if (minfilter == TEXTURE_FILTER_DEFAULT)
            minfilter = context->m_BaseContext.m_DefaultTextureMinFilter;
        if (magfilter == TEXTURE_FILTER_DEFAULT)
            magfilter = context->m_BaseContext.m_DefaultTextureMagFilter;
        const bool linear_min = minfilter == TEXTURE_FILTER_LINEAR || minfilter == TEXTURE_FILTER_LINEAR_MIPMAP_NEAREST || minfilter == TEXTURE_FILTER_LINEAR_MIPMAP_LINEAR;
        const bool linear_mip = minfilter == TEXTURE_FILTER_NEAREST_MIPMAP_LINEAR || minfilter == TEXTURE_FILTER_LINEAR_MIPMAP_LINEAR;
        return D3D12_ENCODE_BASIC_FILTER(linear_min ? D3D12_FILTER_TYPE_LINEAR : D3D12_FILTER_TYPE_POINT,
            magfilter == TEXTURE_FILTER_LINEAR ? D3D12_FILTER_TYPE_LINEAR : D3D12_FILTER_TYPE_POINT,
            linear_mip ? D3D12_FILTER_TYPE_LINEAR : D3D12_FILTER_TYPE_POINT, D3D12_FILTER_REDUCTION_TYPE_STANDARD);
    }

    static inline D3D12_TEXTURE_ADDRESS_MODE GetAddressMode(TextureWrap mode)
    {
        switch (mode)
        {
            case TEXTURE_WRAP_CLAMP_TO_BORDER:  return D3D12_TEXTURE_ADDRESS_MODE_BORDER;
            case TEXTURE_WRAP_CLAMP_TO_EDGE:    return D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
            case TEXTURE_WRAP_MIRRORED_REPEAT:  return D3D12_TEXTURE_ADDRESS_MODE_MIRROR;
            case TEXTURE_WRAP_REPEAT:           return D3D12_TEXTURE_ADDRESS_MODE_WRAP;
            default: break;
        }
        assert(0);
        return D3D12_TEXTURE_ADDRESS_MODE_WRAP;
    }

    int32_t CreateTextureSampler(DX12Context* context, TextureFilter minfilter, TextureFilter magfilter, TextureWrap uwrap, TextureWrap vwrap, TextureWrap wwrap, uint8_t maxLod, float max_anisotropy)
    {
        if (minfilter == TEXTURE_FILTER_DEFAULT)
            minfilter = context->m_BaseContext.m_DefaultTextureMinFilter;
        if (magfilter == TEXTURE_FILTER_DEFAULT)
            magfilter = context->m_BaseContext.m_DefaultTextureMagFilter;

        DX12TextureSampler new_sampler  = {};
        new_sampler.m_MinFilter     = minfilter;
        new_sampler.m_MagFilter     = magfilter;
        new_sampler.m_AddressModeU  = uwrap;
        new_sampler.m_AddressModeV  = vwrap;
        new_sampler.m_AddressModeW  = wwrap;
        new_sampler.m_MaxLod        = maxLod;
        new_sampler.m_MaxAnisotropy = max_anisotropy;

        uint32_t sampler_index = context->m_TextureSamplers.Size();
        if (context->m_TextureSamplers.Full())
        {
            context->m_TextureSamplers.OffsetCapacity(1);
        }

        D3D12_SAMPLER_DESC desc  = {};
        desc.Filter              = max_anisotropy > 1.0f ? D3D12_FILTER_ANISOTROPIC : GetSamplerFilter(context, minfilter, magfilter);
        desc.AddressU            = GetAddressMode(uwrap);
        desc.AddressV            = GetAddressMode(vwrap);
        desc.AddressW            = GetAddressMode(wwrap);
        desc.MinLOD              = 0;
        desc.MaxLOD              = minfilter == TEXTURE_FILTER_NEAREST || minfilter == TEXTURE_FILTER_LINEAR ? 0.0f : (float) dmMath::Max(1u, (uint32_t) maxLod) - 1.0f;
        desc.MipLODBias          = 0.0f;
        desc.MaxAnisotropy       = (UINT) GetClampedMaxAnisotropy(max_anisotropy);
        desc.ComparisonFunc      = D3D12_COMPARISON_FUNC_NEVER;

        new_sampler.m_Desc = desc;

        context->m_TextureSamplers.Push(new_sampler);
        return (int32_t) sampler_index;
    }

    static void DX12SetTextureParamsInternal(DX12Context* context, DX12Texture* texture, TextureFilter minfilter, TextureFilter magfilter, TextureWrap uwrap, TextureWrap vwrap, TextureWrap wwrap, float max_anisotropy)
    {
        const DX12TextureSampler& sampler = context->m_TextureSamplers[texture->m_TextureSamplerIndex];
        float anisotropy_clamped = GetClampedMaxAnisotropy(max_anisotropy);

        if (minfilter == TEXTURE_FILTER_DEFAULT)
            minfilter = context->m_BaseContext.m_DefaultTextureMinFilter;
        if (magfilter == TEXTURE_FILTER_DEFAULT)
            magfilter = context->m_BaseContext.m_DefaultTextureMagFilter;

        if (sampler.m_MinFilter     != minfilter              ||
            sampler.m_MagFilter     != magfilter              ||
            sampler.m_AddressModeU  != uwrap                  ||
            sampler.m_AddressModeV  != vwrap                  ||
            sampler.m_AddressModeW  != wwrap                  ||
            sampler.m_MaxLod        != texture->m_Base.m_MipMapCount ||
            sampler.m_MaxAnisotropy != anisotropy_clamped)
        {
            int32_t sampler_index = GetTextureSamplerIndex(context, minfilter, magfilter, uwrap, vwrap, wwrap, texture->m_Base.m_MipMapCount, anisotropy_clamped);
            if (sampler_index < 0)
            {
                sampler_index = CreateTextureSampler(context, minfilter, magfilter, uwrap, vwrap, wwrap, texture->m_Base.m_MipMapCount, anisotropy_clamped);
            }
            assert(sampler_index >= 0 && sampler_index <= UINT16_MAX);
            texture->m_TextureSamplerIndex = (uint16_t) sampler_index;
        }
    }

    static void DX12SetTextureParams(HContext context, HTexture texture, TextureFilter minfilter, TextureFilter magfilter, TextureWrap uwrap, TextureWrap vwrap, TextureWrap wwrap, float max_anisotropy)
    {
        DX12Texture* tex = GetAssetFromContainer<DX12Texture>(g_DX12Context->m_BaseContext.m_AssetHandleContainer, texture);
        DX12SetTextureParamsInternal(g_DX12Context, tex, minfilter, magfilter, uwrap, vwrap, wwrap, max_anisotropy);
    }

    static bool IsColorAttachment(const DX12Texture* texture)
    {
        return texture->m_Resource && (texture->m_ResourceDesc.Flags & D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET);
    }

    static bool GetTextureUploadFormats(const DX12Texture* texture, const TextureParams& params, TextureFormat& storage_format, DXGI_FORMAT& dxgi_format)
    {
        const bool attachment = IsColorAttachment(texture);
        // Only the declared attachment format gets its render-target promotion.
        storage_format = GetTextureStorageFormat(params.m_Format, attachment && params.m_Format == texture->m_Base.m_Format);
        dxgi_format = GetDXGIFormatFromTextureFormat(storage_format);
        if (dxgi_format == DXGI_FORMAT_UNKNOWN || params.m_Format == TEXTURE_FORMAT_DEPTH || params.m_Format == TEXTURE_FORMAT_STENCIL)
        {
            return false;
        }
        if (!params.m_SubUpdate && params.m_MipMap == 0)
        {
            return !attachment || (texture->m_ResourceDesc.Format == dxgi_format &&
                                   texture->m_Base.m_Width == params.m_Width && texture->m_Base.m_Height == params.m_Height);
        }
        return texture->m_Resource && params.m_MipMap < texture->m_ResourceDesc.MipLevels && texture->m_ResourceDesc.Format == dxgi_format;
    }

    static void DX12SetTexture(HContext context, HTexture texture, const TextureParams& params)
    {
        DX12Texture* tex = GetAssetFromContainer<DX12Texture>(g_DX12Context->m_BaseContext.m_AssetHandleContainer, texture);
        TextureFormat storage_format;
        DXGI_FORMAT dxgi_format;
        if (!GetTextureUploadFormats(tex, params, storage_format, dxgi_format))
        {
            dmLogError("Cannot upload %s to DX12 texture mip %u.", TextureFormatToString(params.m_Format), params.m_MipMap);
            return;
        }

        const bool volume = tex->m_Base.m_Type == TEXTURE_TYPE_3D || tex->m_Base.m_Type == TEXTURE_TYPE_IMAGE_3D;
        const bool color_attachment = IsColorAttachment(tex);
        uint16_t tex_layer_count     = dmMath::Max((uint16_t)1, dmMath::Max(tex->m_Base.m_PageCount, (uint16_t) params.m_LayerCount));
        uint16_t tex_depth           = dmMath::Max((uint16_t)1, dmMath::Max(tex->m_Base.m_Depth, (uint16_t) params.m_Depth));
        if (tex->m_Base.m_Type == TEXTURE_TYPE_2D_ARRAY)
            tex_layer_count = dmMath::Max(tex_layer_count, tex_depth);
        uint32_t depth_or_array_size = dmMath::Max((uint32_t)tex_depth, (uint32_t)tex_layer_count);

        if (params.m_SubUpdate && !volume && (params.m_Slice >= tex->m_ResourceDesc.DepthOrArraySize ||
            dmMath::Max(1u, (uint32_t) params.m_LayerCount) > tex->m_ResourceDesc.DepthOrArraySize - params.m_Slice))
        {
            dmLogError("DX12 texture sub-update has an invalid slice range.");
            return;
        }

        bool recreate_resource = tex->m_Resource == 0;
        if (!recreate_resource && !params.m_SubUpdate && params.m_MipMap == 0)
        {
            recreate_resource =
                tex->m_ResourceDesc.Format != dxgi_format ||
                tex->m_Base.m_Width != params.m_Width ||
                tex->m_Base.m_Height != params.m_Height ||
                tex->m_Base.m_Depth != tex_depth ||
                tex->m_Base.m_PageCount != tex_layer_count ||
                tex->m_ResourceDesc.DepthOrArraySize != depth_or_array_size;
            if (recreate_resource && color_attachment)
            {
                dmLogError("Cannot change the format or dimensions of a DX12 render target attachment with SetTexture. Use SetRenderTargetSize to resize it.");
                return;
            }
        }

        DX12Texture replacement = {};
        if (recreate_resource)
        {
            D3D12_RESOURCE_DESC desc = {};
            desc.Format              = dxgi_format;
            desc.Width               = params.m_Width;
            desc.Height              = params.m_Height;
            const bool storage = tex->m_Base.m_Type == TEXTURE_TYPE_IMAGE_2D || tex->m_Base.m_Type == TEXTURE_TYPE_IMAGE_3D ||
                (tex->m_Base.m_UsageHintFlags & TEXTURE_USAGE_FLAG_STORAGE);
            desc.Flags               = storage ? D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS : D3D12_RESOURCE_FLAG_NONE;
            desc.DepthOrArraySize    = depth_or_array_size;
            desc.MipLevels           = tex->m_Base.m_MipMapCount;
            desc.SampleDesc.Count    = 1;
            desc.SampleDesc.Quality  = 0;
            desc.Dimension           = volume ? D3D12_RESOURCE_DIMENSION_TEXTURE3D : D3D12_RESOURCE_DIMENSION_TEXTURE2D;
            desc.Layout              = D3D12_TEXTURE_LAYOUT_UNKNOWN;
            desc.Alignment           = 0;

            CD3DX12_HEAP_PROPERTIES heap(D3D12_HEAP_TYPE_DEFAULT);

            HRESULT hr = g_DX12Context->m_Device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc, D3D12_RESOURCE_STATE_COPY_DEST, NULL, DM_IID_PPV_ARGS(&replacement.m_Resource));
            if (FAILED(hr))
            {
                OUTPUT_HRESULT(hr);
                return;
            }

            InitializeTextureResourceStates(g_DX12Context->m_Device, &replacement, D3D12_RESOURCE_STATE_COPY_DEST);
        }

        if (!TextureBufferUploadHelper(g_DX12Context, recreate_resource ? &replacement : tex, storage_format, params))
        {
            if (replacement.m_Resource)
            {
                replacement.m_Resource->Release();
            }

            return;
        }

        if (recreate_resource)
        {
            DestroyTextureResourceDeferred(g_DX12Context, tex);
            tex->m_Resource = replacement.m_Resource;
            tex->m_ResourceDesc = replacement.m_ResourceDesc;
            tex->m_ResourceStates.Swap(replacement.m_ResourceStates);
            tex->m_Base.m_Width  = params.m_Width;
            tex->m_Base.m_Height = params.m_Height;
            tex->m_Base.m_Depth  = tex_depth;
            tex->m_Base.m_PageCount = tex_layer_count;
        }

        // The public format follows the base upload, even when RGB uses RGBA storage.
        if (!color_attachment && (recreate_resource || (!params.m_SubUpdate && params.m_MipMap == 0)))
        {
            tex->m_Base.m_Format = params.m_Format;
        }
        SetTextureResourceSize(&tex->m_Base, sizeof(DX12Texture), storage_format, 0, false);

        DX12SetTextureParamsInternal(g_DX12Context, tex, params.m_MinFilter, params.m_MagFilter, params.m_UWrap, params.m_VWrap, params.m_WWrap, 1.0f);
    }

    static bool DX12IsTextureUploadValid(HContext _context, HTexture texture, const TextureParams& params)
    {
        DX12Context* context = (DX12Context*)_context;
        DM_MUTEX_OPTIONAL_SCOPED_LOCK(context->m_BaseContext.m_AssetHandleContainerMutex);
        const DX12Texture* tex = GetAssetFromContainer<DX12Texture>(context->m_BaseContext.m_AssetHandleContainer, texture);
        TextureFormat storage_format;
        DXGI_FORMAT dxgi_format;
        return GetTextureUploadFormats(tex, params, storage_format, dxgi_format);
    }

    static void DX12EnableTexture(HContext _context, uint32_t unit, uint8_t value_index, HTexture texture)
    {
        assert(unit < DM_MAX_TEXTURE_UNITS);
        g_DX12Context->m_CurrentTextures[unit] = texture;
    }

    static void DX12DisableTexture(HContext context, uint32_t unit, HTexture texture)
    {
        assert(unit < DM_MAX_TEXTURE_UNITS);
        g_DX12Context->m_CurrentTextures[unit] = 0x0;
    }

    static Result DX12ReadbackPixels(HContext _context, const PixelReadback& read, void* buffer)
    {
        DX12Context* context = (DX12Context*) _context;
        const ReadbackParams& params = read.m_Params;
        HTexture handle = read.m_Texture;
        if (!handle)
        {
            DX12RenderTarget* rt = GetAssetFromContainer<DX12RenderTarget>(_context->m_AssetHandleContainer, context->m_MainRenderTarget);
            if (!rt || !rt->m_Base.m_TextureColor[0])
            {
                return RESULT_NOT_SUPPORTED;
            }
            handle = rt->m_Base.m_TextureColor[0];
        }
        DX12Texture* color = GetAssetFromContainer<DX12Texture>(_context->m_AssetHandleContainer, handle);
        if (!color || !color->m_Resource)
        {
            return RESULT_ERROR;
        }

        const D3D12_RESOURCE_DESC& desc = color->m_ResourceDesc;
        const bool volume = desc.Dimension == D3D12_RESOURCE_DIMENSION_TEXTURE3D;
        if (desc.SampleDesc.Count != 1 || params.m_MipMap >= desc.MipLevels ||
            (!volume && params.m_Slice + params.m_LayerCount > desc.DepthOrArraySize) ||
            (uint32_t)params.m_X + params.m_Width > dmMath::Max(1u, (uint32_t)desc.Width >> params.m_MipMap) ||
            (uint32_t)params.m_Y + params.m_Height > dmMath::Max(1u, desc.Height >> params.m_MipMap))
        {
            return RESULT_NOT_SUPPORTED;
        }

        const bool is_rgba = desc.Format == DXGI_FORMAT_R8G8B8A8_UNORM || desc.Format == DXGI_FORMAT_R8G8B8A8_UNORM_SRGB;
        const bool is_bgra = desc.Format == DXGI_FORMAT_B8G8R8A8_UNORM || desc.Format == DXGI_FORMAT_B8G8R8A8_UNORM_SRGB;
        // Legacy ReadPixels requests BGRA8 even when the logical format is luminance.
        if (read.m_Format == TEXTURE_FORMAT_BGRA8U && !is_rgba && !is_bgra)
        {
            return RESULT_NOT_SUPPORTED;
        }

        DX12FrameResource& frame = context->m_FrameResources[context->m_CurrentFrameIndex];
        if (!context->m_CommandQueue || !frame.m_Fence || (context->m_PendingReadback && !WaitForDX12Idle(context)))
        {
            return RESULT_ERROR;
        }

        const UINT first = params.m_Slice * desc.MipLevels + params.m_MipMap;
        D3D12_PLACED_SUBRESOURCE_FOOTPRINT footprint = {};
        UINT64 row_bytes;
        context->m_Device->GetCopyableFootprints(&desc, first, 1, 0, &footprint, NULL, &row_bytes, NULL);
        const TextureFormat storage_format = is_rgba ? TEXTURE_FORMAT_RGBA : is_bgra ? TEXTURE_FORMAT_BGRA8U :
                                             GetTextureStorageFormat(read.m_Format, (desc.Flags & D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET) != 0);
        // Array layers use separate placed footprints. Volume slices share a single footprint.
        const PixelReadbackLayout layout = GetReadbackLayout(read, storage_format, D3D12_TEXTURE_DATA_PITCH_ALIGNMENT,
                                                             volume ? 1 : D3D12_TEXTURE_DATA_PLACEMENT_ALIGNMENT);
        if (row_bytes != (UINT64)layout.m_PixelSize * footprint.Footprint.Width || layout.m_PixelSize * params.m_Width < read.m_RowSize)
        {
            return RESULT_NOT_SUPPORTED;
        }
        footprint.Footprint.Width = params.m_Width;
        footprint.Footprint.Height = params.m_Height;
        footprint.Footprint.Depth = params.m_Depth;
        footprint.Footprint.RowPitch = layout.m_RowPitch;
        const UINT64 readback_size = layout.m_BufferSize;
        ID3D12Resource* readback = 0;
        HRESULT hr = context->m_Device->CreateCommittedResource(
            &CD3DX12_HEAP_PROPERTIES(D3D12_HEAP_TYPE_READBACK),
            D3D12_HEAP_FLAG_NONE,
            &CD3DX12_RESOURCE_DESC::Buffer(readback_size),
            D3D12_RESOURCE_STATE_COPY_DEST,
            NULL,
            DM_IID_PPV_ARGS(&readback));
        if (FAILED(hr))
        {
            OUTPUT_HRESULT(hr);
            return RESULT_ERROR;
        }

        DX12OneTimeCommandList one_time_cmd_list = {};
        ID3D12GraphicsCommandList* cmd_list = context->m_CommandList;
        if (!context->m_FrameBegun)
        {
            hr = CreateCommandList(context->m_Device, &one_time_cmd_list);
            if (FAILED(hr))
            {
                OUTPUT_HRESULT(hr);
                DestroyOneTimeCommandList(&one_time_cmd_list);
                readback->Release();
                return RESULT_ERROR;
            }

            cmd_list = one_time_cmd_list.m_CommandList;
        }

        const bool restore_render_pass = context->m_FrameBegun && EndRenderPass(context);
        D3D12_BOX box = { params.m_X, params.m_Y, params.m_Z, (UINT)params.m_X + params.m_Width,
                          (UINT)params.m_Y + params.m_Height, (UINT)params.m_Z + params.m_Depth };
        for (uint32_t i = 0; i < params.m_LayerCount; ++i)
        {
            const UINT subresource = first + i * desc.MipLevels;
            const D3D12_RESOURCE_STATES previous_state = color->m_ResourceStates[subresource];
            TransitionTexture(cmd_list, color, D3D12_RESOURCE_STATE_COPY_SOURCE, subresource, 1);
            footprint.Offset = layout.m_SlicePitch * i;
            CD3DX12_TEXTURE_COPY_LOCATION source(color->m_Resource, subresource), destination(readback, footprint);
            cmd_list->CopyTextureRegion(&destination, 0, 0, 0, &source, &box);
            TransitionTexture(cmd_list, color, previous_state, subresource, 1);
        }

        bool completed;
        if (context->m_FrameBegun)
        {
            completed = FlushDX12Commands(context, restore_render_pass);
        }
        else
        {
            hr = cmd_list->Close();
            if (FAILED(hr))
            {
                OUTPUT_HRESULT(hr);
                DestroyOneTimeCommandList(&one_time_cmd_list);
                readback->Release();
                return RESULT_ERROR;
            }

            ID3D12CommandList* lists[] = { cmd_list };
            context->m_CommandQueue->ExecuteCommandLists(1, lists);
            completed = WaitForDX12Idle(context);
            if (!completed)
            {
                context->m_PendingReadbackAllocator = one_time_cmd_list.m_CommandAllocator;
                one_time_cmd_list.m_CommandAllocator = 0;
            }

            DestroyOneTimeCommandList(&one_time_cmd_list);
        }

        if (!completed)
        {
            // Keep the copy destination and any one-time allocator alive until the next confirmed wait.
            context->m_PendingReadback = readback;
            return RESULT_ERROR;
        }

        uint8_t* mapped_data = 0;
        D3D12_RANGE read_range = { 0, (SIZE_T) readback_size };
        hr = readback->Map(0, &read_range, (void**) &mapped_data);
        if (FAILED(hr))
        {
            OUTPUT_HRESULT(hr);
        }
        else
        {
            CopyReadback(read, layout, mapped_data, buffer);

            D3D12_RANGE written_range = { 0, 0 };
            readback->Unmap(0, &written_range);
        }

        readback->Release();
        return SUCCEEDED(hr) ? RESULT_OK : RESULT_ERROR;
    }

    static void DX12SetViewport(HContext _context, int32_t x, int32_t y, int32_t width, int32_t height)
    {
        DX12Context* context = (DX12Context*) _context;

        DX12Viewport& viewport = context->m_CurrentViewport;
        viewport.m_X = (uint16_t) x;
        viewport.m_Y = (uint16_t) y;
        viewport.m_W = (uint16_t) width;
        viewport.m_H = (uint16_t) height;
        context->m_ViewportChanged = 1;
    }

    static void DX12GetViewport(HContext context, int32_t* x, int32_t* y, uint32_t* width, uint32_t* height)
    {
        DX12Context* _context = (DX12Context*) context;

        const DX12Viewport& viewport = _context->m_CurrentViewport;
        *x = viewport.m_X, *y = viewport.m_Y, *width = viewport.m_W, *height = viewport.m_H;
    }

    static void DX12EnableState(HContext context, State state)
    {
        SetPipelineStateValue(g_DX12Context->m_PipelineState, state, 1);
        if (state == STATE_SCISSOR_TEST)
        {
            g_DX12Context->m_ViewportChanged = 1;
        }
    }

    static void DX12DisableState(HContext context, State state)
    {
        SetPipelineStateValue(g_DX12Context->m_PipelineState, state, 0);
        if (state == STATE_SCISSOR_TEST)
        {
            g_DX12Context->m_ViewportChanged = 1;
        }
    }

    static void DX12SetBlendFunc(HContext _context, BlendFactor source_factor, BlendFactor destinaton_factor)
    {
        g_DX12Context->m_PipelineState.m_BlendSrcFactor      = source_factor;
        g_DX12Context->m_PipelineState.m_BlendDstFactor      = destinaton_factor;
        g_DX12Context->m_PipelineState.m_BlendSrcFactorAlpha = source_factor;
        g_DX12Context->m_PipelineState.m_BlendDstFactorAlpha = destinaton_factor;
        g_DX12Context->m_PipelineState.m_BlendEquationColor  = BLEND_EQUATION_ADD;
        g_DX12Context->m_PipelineState.m_BlendEquationAlpha  = BLEND_EQUATION_ADD;
    }

    static void DX12SetBlendFuncSeparate(HContext _context, BlendFactor src_factor_color, BlendFactor dst_factor_color, BlendFactor src_factor_alpha, BlendFactor dst_factor_alpha)
    {
        g_DX12Context->m_PipelineState.m_BlendSrcFactor      = src_factor_color;
        g_DX12Context->m_PipelineState.m_BlendDstFactor      = dst_factor_color;
        g_DX12Context->m_PipelineState.m_BlendSrcFactorAlpha = src_factor_alpha;
        g_DX12Context->m_PipelineState.m_BlendDstFactorAlpha = dst_factor_alpha;
    }

    static void DX12SetBlendEquationSeparate(HContext _context, BlendEquation equation_color, BlendEquation equation_alpha)
    {
        g_DX12Context->m_PipelineState.m_BlendEquationColor  = equation_color;
        g_DX12Context->m_PipelineState.m_BlendEquationAlpha  = equation_alpha;
    }

    static void DX12SetColorMask(HContext context, bool red, bool green, bool blue, bool alpha)
    {
        assert(context);
        uint8_t write_mask = red   ? DM_GRAPHICS_STATE_WRITE_R : 0;
        write_mask        |= green ? DM_GRAPHICS_STATE_WRITE_G : 0;
        write_mask        |= blue  ? DM_GRAPHICS_STATE_WRITE_B : 0;
        write_mask        |= alpha ? DM_GRAPHICS_STATE_WRITE_A : 0;

        g_DX12Context->m_PipelineState.m_WriteColorMask = write_mask;
    }

    static void DX12SetDepthMask(HContext context, bool enable_mask)
    {
        g_DX12Context->m_PipelineState.m_WriteDepth = enable_mask;
    }

    static void DX12SetDepthFunc(HContext context, CompareFunc func)
    {
        g_DX12Context->m_PipelineState.m_DepthTestFunc = func;
    }

    static void DX12SetScissor(HContext _context, int32_t x, int32_t y, int32_t width, int32_t height)
    {
        DX12Context* context = (DX12Context*) _context;
        DX12RenderTarget* current_rt = GetAssetFromContainer<DX12RenderTarget>(context->m_BaseContext.m_AssetHandleContainer, context->m_CurrentRenderTarget);
        if (!current_rt)
        {
            return;
        }

        current_rt->m_Scissor.left   = x;
        current_rt->m_Scissor.top    = y;
        current_rt->m_Scissor.right  = x + width;
        current_rt->m_Scissor.bottom = y + height;
        context->m_ViewportChanged = 1;
    }

    static void DX12SetStencilMask(HContext context, uint32_t mask)
    {
        g_DX12Context->m_PipelineState.m_StencilWriteMask = mask;
    }

    static void DX12SetStencilFunc(HContext _context, CompareFunc func, uint32_t ref, uint32_t mask)
    {
        g_DX12Context->m_PipelineState.m_StencilFrontTestFunc = (uint8_t) func;
        g_DX12Context->m_PipelineState.m_StencilBackTestFunc  = (uint8_t) func;
        g_DX12Context->m_PipelineState.m_StencilReference     = (uint8_t) ref;
        g_DX12Context->m_PipelineState.m_StencilCompareMask   = (uint8_t) mask;
    }

    static void DX12SetStencilOp(HContext _context, StencilOp sfail, StencilOp dpfail, StencilOp dppass)
    {
        g_DX12Context->m_PipelineState.m_StencilFrontOpFail      = sfail;
        g_DX12Context->m_PipelineState.m_StencilFrontOpDepthFail = dpfail;
        g_DX12Context->m_PipelineState.m_StencilFrontOpPass      = dppass;
        g_DX12Context->m_PipelineState.m_StencilBackOpFail       = sfail;
        g_DX12Context->m_PipelineState.m_StencilBackOpDepthFail  = dpfail;
        g_DX12Context->m_PipelineState.m_StencilBackOpPass       = dppass;
    }

    static void DX12SetStencilFuncSeparate(HContext _context, FaceType face_type, CompareFunc func, uint32_t ref, uint32_t mask)
    {
        if (face_type != FACE_TYPE_FRONT)
        {
            g_DX12Context->m_PipelineState.m_StencilBackTestFunc  = (uint8_t) func;
        }
        if (face_type != FACE_TYPE_BACK)
        {
            g_DX12Context->m_PipelineState.m_StencilFrontTestFunc = (uint8_t) func;
        }
        g_DX12Context->m_PipelineState.m_StencilReference     = (uint8_t) ref;
        g_DX12Context->m_PipelineState.m_StencilCompareMask   = (uint8_t) mask;
    }

    static void DX12SetStencilOpSeparate(HContext _context, FaceType face_type, StencilOp sfail, StencilOp dpfail, StencilOp dppass)
    {
        if (face_type != FACE_TYPE_FRONT)
        {
            g_DX12Context->m_PipelineState.m_StencilBackOpFail       = sfail;
            g_DX12Context->m_PipelineState.m_StencilBackOpDepthFail  = dpfail;
            g_DX12Context->m_PipelineState.m_StencilBackOpPass       = dppass;
        }
        if (face_type != FACE_TYPE_BACK)
        {
            g_DX12Context->m_PipelineState.m_StencilFrontOpFail      = sfail;
            g_DX12Context->m_PipelineState.m_StencilFrontOpDepthFail = dpfail;
            g_DX12Context->m_PipelineState.m_StencilFrontOpPass      = dppass;
        }
    }

    static void DX12SetFaceWinding(HContext context, FaceWinding face_winding)
    {
        g_DX12Context->m_PipelineState.m_FaceWinding = face_winding;
    }

    static void DX12SetCullFace(HContext context, FaceType face_type)
    {
        g_DX12Context->m_PipelineState.m_CullFaceType = face_type;
        g_DX12Context->m_CullFaceChanged              = true;
    }

    static void DX12SetPolygonOffset(HContext context, float factor, float units)
    {
        ((DX12Context*) context)->m_PolygonOffsetFactor = factor;
        ((DX12Context*) context)->m_PolygonOffsetUnits = units;
    }

    static void DX12SetSwapInterval(HContext _context, uint32_t swap_interval)
    {
        DX12Context* context = (DX12Context*) _context;
        context->m_SwapInterval = swap_interval;
    }

    static PipelineState DX12GetPipelineState(HContext context)
    {
        return ((DX12Context*) context)->m_PipelineState;
    }

    static void DX12SetTextureAsync(HContext context, HTexture texture, const TextureParams& params, SetTextureAsyncCallback callback, void* user_data)
    {
        SetTexture(context, texture, params);
        if (callback)
        {
            callback(texture, user_data);
        }
    }

    static bool DX12IsExtensionSupported(HContext context, const char* extension)
    {
        return false;
    }

    static uint32_t DX12GetNumSupportedExtensions(HContext context)
    {
        return 0;
    }

    static const char* DX12GetSupportedExtension(HContext context, uint32_t index)
    {
        return "";
    }

    static void DX12InvalidateGraphicsHandles(HContext context)
    {
        // NOP
    }

    static void DX12RecreateGraphicsHandles(HContext context)
    {
        // NOP
    }

    static ContextEvent DX12PollContextEvent(HContext context)
    {
        return CONTEXT_EVENT_NONE;
    }

    static GraphicsAdapterFunctionTable DX12RegisterFunctionTable()
    {
        GraphicsAdapterFunctionTable fn_table = {};
        DM_REGISTER_GRAPHICS_FUNCTION_TABLE(fn_table, DX12);
        DM_REGISTER_GRAPHICS_FUNCTION(fn_table, DX12, SetSwapInterval);
        DM_REGISTER_INDIRECT_DRAW_FUNCTIONS(fn_table, DX12);
        return fn_table;
    }
}

