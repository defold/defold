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
#include <dmsdk/dlib/vmath.h>
#include <dlib/memprofile.h>

#include <dlib/array.h>
#include <dlib/dstrings.h>
#include <dlib/log.h>
#include <dlib/math.h>
#include <dlib/thread.h>
#include <dlib/time.h>
#include <dlib/hash.h>

#include <platform/window.hpp>

#include "../graphics_private.h"
#include "../graphics_native.h"
#include "../graphics_adapter.h"

#include "../dmsdk/graphics/graphics_webgpu.h" // Includes webgpu.h (or webgpu_wagyu.h)

#include "graphics_webgpu_private.h"

#ifdef DM_GRAPHICS_WEBGPU_WAGYU
#define DM_GRAPHICS_WEBGPU_WAGYU_USE_DEPTHSTENCIL
#endif

#if defined(__EMSCRIPTEN__)
#include <emscripten/html5.h>
#endif

#if 0
#define TRACE_CALL printf("Call %s:%d %s\n", __FILE__, __LINE__, __func__)
#else
#define TRACE_CALL
#endif

using namespace dmGraphics;
using namespace dmVMath;

static const dmhash_t STENCIL_CLEAR_PIPELINE_HASH = dmHashString64("WebGPUStencilClear");
static const uint32_t STENCIL_CLEAR_MASK = 0xff;
static const uint32_t STENCIL_CLEAR_SAMPLE_MASK = 0xffffffff;
static const uint32_t STENCIL_CLEAR_VERTEX_COUNT = 3;

// Generate a full-target triangle from vertex_index so the draw can leave
// the existing vertex buffers and bind groups in place.
static const char STENCIL_CLEAR_SHADER_SOURCE[] =
    "@vertex fn clear_vertex(@builtin(vertex_index) index: u32) -> @builtin(position) vec4<f32> {\n"
    "    let p = vec2<f32>(f32((index << 1u) & 2u), f32(index & 2u));\n"
    "    return vec4<f32>(p * 2.0 - vec2<f32>(1.0), 0.0, 1.0);\n"
    "}\n"
    "@fragment fn clear_fragment() -> @location(0) vec4<f32> { return vec4<f32>(0.0); }\n";
static const char STENCIL_CLEAR_VERTEX_ENTRY_POINT[] = "clear_vertex";
static const char STENCIL_CLEAR_FRAGMENT_ENTRY_POINT[] = "clear_fragment";

static const WGPUAddressMode g_webgpu_address_mode[] = {
    WGPUAddressMode_ClampToEdge,
    WGPUAddressMode_ClampToEdge,
    WGPUAddressMode_MirrorRepeat,
    WGPUAddressMode_Repeat
};

static const WGPUStencilOperation g_webgpu_stencil_ops[] = {
    WGPUStencilOperation_Keep,
    WGPUStencilOperation_Zero,
    WGPUStencilOperation_Replace,
    WGPUStencilOperation_IncrementClamp,
    WGPUStencilOperation_IncrementWrap,
    WGPUStencilOperation_DecrementClamp,
    WGPUStencilOperation_DecrementWrap,
    WGPUStencilOperation_Invert
};

static const WGPUCompareFunction g_webgpu_compare_funcs[] = {
    WGPUCompareFunction_Never,
    WGPUCompareFunction_Less,
    WGPUCompareFunction_LessEqual,
    WGPUCompareFunction_Greater,
    WGPUCompareFunction_GreaterEqual,
    WGPUCompareFunction_Equal,
    WGPUCompareFunction_NotEqual,
    WGPUCompareFunction_Always
};

static const WGPUBlendFactor g_webgpu_blend_factors[] = {
    WGPUBlendFactor_Zero,
    WGPUBlendFactor_One,
    WGPUBlendFactor_Src,
    WGPUBlendFactor_OneMinusSrc,
    WGPUBlendFactor_Dst,
    WGPUBlendFactor_OneMinusDst,
    WGPUBlendFactor_SrcAlpha,
    WGPUBlendFactor_OneMinusSrcAlpha,
    WGPUBlendFactor_DstAlpha,
    WGPUBlendFactor_OneMinusDstAlpha,
    WGPUBlendFactor_SrcAlphaSaturated
};

static const WGPUBlendOperation g_webgpu_blend_equations[] = {
    WGPUBlendOperation_Add,
    WGPUBlendOperation_Subtract,
    WGPUBlendOperation_ReverseSubtract,
    WGPUBlendOperation_Min,
    WGPUBlendOperation_Max
};

#if defined(DM_GRAPHICS_WEBGPU_WAGYU)
static WGPUTextureUsage g_rendertarget_usage = WGPUTextureUsage_RenderAttachment | WGPUTextureUsage_WagyuInputAttachment;
#else
static WGPUTextureUsage g_rendertarget_usage = WGPUTextureUsage_RenderAttachment;
#endif

static GraphicsAdapterFunctionTable WebGPURegisterFunctionTable();
static bool WebGPUIsSupported();
static HContext WebGPUGetContext();
static void WebGPUInvalidateBindGroups(WebGPUContext* context);
static void WebGPUDestroyTexture(WebGPUTexture* texture);
static GraphicsAdapter g_webgpu_adapter(ADAPTER_FAMILY_WEBGPU);
static const uint32_t WEBGPU_DEVICE_REQUEST_RETRY_FRAMES = 60;
// Process wide, so a lost callback of a device from a previous context never matches a later one
static uint32_t g_WebGPULastDeviceGeneration = 0;
static WebGPUContext* g_WebGPUContext = NULL;

DM_REGISTER_GRAPHICS_ADAPTER(GraphicsAdapterWebGPU, &g_webgpu_adapter, WebGPUIsSupported, WebGPURegisterFunctionTable, WebGPUGetContext, ADAPTER_FAMILY_PRIORITY_WEBGPU);

static WGPUSampler WebGPUGetOrCreateSampler(WebGPUContext* context, TextureFilter minfilter, TextureFilter magfilter, TextureWrap uwrap, TextureWrap vwrap, TextureWrap wwrap, float max_anisotropy)
{
    HashState64 sampler_hash_state;
    dmHashInit64(&sampler_hash_state, false);
    dmHashUpdateBuffer64(&sampler_hash_state, &minfilter, sizeof(minfilter));
    dmHashUpdateBuffer64(&sampler_hash_state, &magfilter, sizeof(magfilter));
    dmHashUpdateBuffer64(&sampler_hash_state, &uwrap, sizeof(uwrap));
    dmHashUpdateBuffer64(&sampler_hash_state, &vwrap, sizeof(vwrap));
    dmHashUpdateBuffer64(&sampler_hash_state, &wwrap, sizeof(wwrap));
    dmHashUpdateBuffer64(&sampler_hash_state, &max_anisotropy, sizeof(max_anisotropy));

    const uint64_t sampler_hash = dmHashFinal64(&sampler_hash_state);
    if (WGPUSampler* cached_sampler = context->m_SamplerCache.Get(sampler_hash))
        return *cached_sampler;

#if defined(DM_GRAPHICS_WEBGPU2)
    WGPUSamplerDescriptor desc = WGPU_SAMPLER_DESCRIPTOR_INIT;
#else
    WGPUSamplerDescriptor desc = {};
#endif
    desc.lodMinClamp           = 0;
    desc.lodMaxClamp           = 32;

    desc.maxAnisotropy = uint16_t(max_anisotropy);
    desc.addressModeU  = g_webgpu_address_mode[uwrap];
    desc.addressModeV  = g_webgpu_address_mode[vwrap];
    desc.addressModeW  = g_webgpu_address_mode[wwrap];

    if (magfilter == TEXTURE_FILTER_DEFAULT)
        magfilter = context->m_BaseContext.m_DefaultTextureMagFilter;
    switch (magfilter)
    {
        case TEXTURE_FILTER_NEAREST:
            desc.magFilter = WGPUFilterMode_Nearest;
            break;
        case TEXTURE_FILTER_LINEAR:
            desc.magFilter = WGPUFilterMode_Linear;
            break;
        default:
            assert(false);
    }

    if (minfilter == TEXTURE_FILTER_DEFAULT)
        minfilter = context->m_BaseContext.m_DefaultTextureMinFilter;
    switch (minfilter)
    {
        case TEXTURE_FILTER_NEAREST:
            desc.minFilter   = WGPUFilterMode_Nearest;
            desc.lodMaxClamp = 0.25f;
            break;
        case TEXTURE_FILTER_LINEAR:
            desc.minFilter   = WGPUFilterMode_Linear;
            desc.lodMaxClamp = 0.25f;
            break;
        case TEXTURE_FILTER_NEAREST_MIPMAP_NEAREST:
            desc.minFilter    = WGPUFilterMode_Nearest;
            desc.mipmapFilter = WGPUMipmapFilterMode_Nearest;
            break;
        case TEXTURE_FILTER_NEAREST_MIPMAP_LINEAR:
            desc.minFilter    = WGPUFilterMode_Nearest;
            desc.mipmapFilter = WGPUMipmapFilterMode_Linear;
            break;
        case TEXTURE_FILTER_LINEAR_MIPMAP_NEAREST:
            desc.minFilter    = WGPUFilterMode_Linear;
            desc.mipmapFilter = WGPUMipmapFilterMode_Nearest;
            break;
        case TEXTURE_FILTER_LINEAR_MIPMAP_LINEAR:
            desc.minFilter    = WGPUFilterMode_Linear;
            desc.mipmapFilter = WGPUMipmapFilterMode_Linear;
            break;
        default:
            assert(false);
    }

    WGPUSampler sampler = wgpuDeviceCreateSampler(context->m_Device, &desc);
    if (context->m_SamplerCache.Full())
        context->m_SamplerCache.SetCapacity(32, context->m_SamplerCache.Capacity() + 4);
    context->m_SamplerCache.Put(sampler_hash, sampler);
    return sampler;
}

static WebGPUTexture* WebGPUNewTextureInternal(const TextureCreationParams& params)
{
    TRACE_CALL;
    WebGPUTexture* texture = new WebGPUTexture;
    texture->m_Base.m_Type        = params.m_Type;
    texture->m_Base.m_Width       = params.m_Width;
    texture->m_Base.m_Height      = params.m_Height;
    texture->m_Base.m_Depth       = params.m_Depth;
    texture->m_Base.m_MipMapCount = params.m_MipMapCount;
#if defined(DM_GRAPHICS_WEBGPU_WAGYU)
    if (params.m_UsageHintBits & TEXTURE_USAGE_FLAG_INPUT)
        texture->m_UsageFlags |= WGPUTextureUsage_WagyuInputAttachment;
    if (params.m_UsageHintBits & TEXTURE_USAGE_FLAG_MEMORYLESS)
        texture->m_UsageFlags |= WGPUTextureUsage_WagyuTransientAttachment;
#else
    // Portable WebGPU has no subpass input attachments. Expose the resource
    // through the regular sampled-texture path instead.
    if (params.m_UsageHintBits & TEXTURE_USAGE_FLAG_INPUT)
        texture->m_UsageFlags |= WGPUTextureUsage_TextureBinding;
#endif
    if (params.m_UsageHintBits & TEXTURE_USAGE_FLAG_SAMPLE)
        texture->m_UsageFlags |= WGPUTextureUsage_TextureBinding;
    if (params.m_UsageHintBits & TEXTURE_USAGE_FLAG_STORAGE)
        texture->m_UsageFlags |= WGPUTextureUsage_StorageBinding;
    if (params.m_UsageHintBits & TEXTURE_USAGE_FLAG_COLOR)
        texture->m_UsageFlags |= WGPUTextureUsage_RenderAttachment;
    texture->m_Base.m_UsageHintFlags = params.m_UsageHintBits;
    texture->m_Base.m_PageCount      = params.m_Type == TEXTURE_TYPE_CUBE_MAP || params.m_Type == TEXTURE_TYPE_TEXTURE_CUBE
        ? GetLayerCount(TEXTURE_TYPE_CUBE_MAP)
        : params.m_LayerCount;

    if (params.m_OriginalWidth == 0)
    {
        texture->m_Base.m_OriginalWidth  = params.m_Width;
        texture->m_Base.m_OriginalHeight = params.m_Height;
        texture->m_Base.m_OriginalDepth  = params.m_Depth;
    }
    else
    {
        texture->m_Base.m_OriginalWidth  = params.m_OriginalWidth;
        texture->m_Base.m_OriginalHeight = params.m_OriginalHeight;
        texture->m_Base.m_OriginalDepth  = params.m_OriginalDepth;
    }
    return texture;
}

static void WebGPUSetTextureParamsInternal(WebGPUTexture* texture, TextureFilter minfilter, TextureFilter magfilter, TextureWrap uwrap, TextureWrap vwrap, TextureWrap wwrap, float max_anisotropy)
{
    TRACE_CALL;
    // A sampler2D reads depth through an unfilterable-float binding.
    if (texture->m_Base.m_Format == TEXTURE_FORMAT_DEPTH)
    {
        minfilter = TEXTURE_FILTER_NEAREST;
        magfilter = TEXTURE_FILTER_NEAREST;
        max_anisotropy = 1.0f;
    }

    texture->m_Sampler = WebGPUGetOrCreateSampler(g_WebGPUContext, minfilter, magfilter, uwrap, vwrap, wwrap, max_anisotropy);
}

static WGPUTextureFormat WebGPUFormatFromTextureFormat(TextureFormat format)
{
    assert(format <= TEXTURE_FORMAT_COUNT);
    switch (format)
    {
        case TEXTURE_FORMAT_LUMINANCE:
            return WGPUTextureFormat_R8Unorm;
        case TEXTURE_FORMAT_LUMINANCE_ALPHA:
            return WGPUTextureFormat_RG8Unorm;
        // RGB is expanded to RGBA on upload.
        case TEXTURE_FORMAT_RGB:
        case TEXTURE_FORMAT_RGBA:
            return WGPUTextureFormat_RGBA8Unorm;
        case TEXTURE_FORMAT_RGB_16BPP:
            return WGPUTextureFormat_Undefined;
        case TEXTURE_FORMAT_RGBA_16BPP:
            return WGPUTextureFormat_Undefined;
        case TEXTURE_FORMAT_DEPTH:
            return WGPUTextureFormat_Undefined;
        case TEXTURE_FORMAT_STENCIL:
            return WGPUTextureFormat_Undefined;
        case TEXTURE_FORMAT_RGB_PVRTC_2BPPV1:
            return WGPUTextureFormat_Undefined;
        case TEXTURE_FORMAT_RGB_PVRTC_4BPPV1:
            return WGPUTextureFormat_Undefined;
        case TEXTURE_FORMAT_RGBA_PVRTC_2BPPV1:
            return WGPUTextureFormat_Undefined;
        case TEXTURE_FORMAT_RGBA_PVRTC_4BPPV1:
            return WGPUTextureFormat_Undefined;
        case TEXTURE_FORMAT_RGB_ETC1:
            return WGPUTextureFormat_ETC2RGB8Unorm;
        case TEXTURE_FORMAT_RGBA_ETC2:
            return WGPUTextureFormat_ETC2RGBA8Unorm;
        case TEXTURE_FORMAT_RGBA_ASTC_4X4:
            return WGPUTextureFormat_ASTC4x4Unorm;
        case TEXTURE_FORMAT_RGBA_ASTC_5X4:
            return WGPUTextureFormat_ASTC5x4Unorm;
        case TEXTURE_FORMAT_RGBA_ASTC_5X5:
            return WGPUTextureFormat_ASTC5x5Unorm;
        case TEXTURE_FORMAT_RGBA_ASTC_6X5:
            return WGPUTextureFormat_ASTC6x5Unorm;
        case TEXTURE_FORMAT_RGBA_ASTC_6X6:
            return WGPUTextureFormat_ASTC6x6Unorm;
        case TEXTURE_FORMAT_RGBA_ASTC_8X5:
            return WGPUTextureFormat_ASTC8x5Unorm;
        case TEXTURE_FORMAT_RGBA_ASTC_8X6:
            return WGPUTextureFormat_ASTC8x6Unorm;
        case TEXTURE_FORMAT_RGBA_ASTC_8X8:
            return WGPUTextureFormat_ASTC8x8Unorm;
        case TEXTURE_FORMAT_RGBA_ASTC_10X5:
            return WGPUTextureFormat_ASTC10x5Unorm;
        case TEXTURE_FORMAT_RGBA_ASTC_10X6:
            return WGPUTextureFormat_ASTC10x6Unorm;
        case TEXTURE_FORMAT_RGBA_ASTC_10X8:
            return WGPUTextureFormat_ASTC10x8Unorm;
        case TEXTURE_FORMAT_RGBA_ASTC_10X10:
            return WGPUTextureFormat_ASTC10x10Unorm;
        case TEXTURE_FORMAT_RGBA_ASTC_12X10:
            return WGPUTextureFormat_ASTC12x10Unorm;
        case TEXTURE_FORMAT_RGBA_ASTC_12X12:
            return WGPUTextureFormat_ASTC12x12Unorm;
        case TEXTURE_FORMAT_RGB_BC1:
            // WebGPU has no RGB-only BC1 format. DXT1 blocks are bit-identical either way,
            // and opaque blocks decode with alpha = 1.0, so the RGBA variant is used here.
            return WGPUTextureFormat_BC1RGBAUnorm;
        case TEXTURE_FORMAT_RGBA_BC3:
            return WGPUTextureFormat_BC3RGBAUnorm;
        case TEXTURE_FORMAT_RGBA_BC7:
            return WGPUTextureFormat_BC7RGBAUnorm;
        case TEXTURE_FORMAT_R_BC4:
            return WGPUTextureFormat_BC4RUnorm;
        case TEXTURE_FORMAT_RG_BC5:
            return WGPUTextureFormat_BC5RGUnorm;
        case TEXTURE_FORMAT_RGB16F:
            return WGPUTextureFormat_Undefined;
        case TEXTURE_FORMAT_RGB32F:
            return WGPUTextureFormat_Undefined;
        case TEXTURE_FORMAT_RGBA16F:
            return WGPUTextureFormat_RGBA16Float;
        case TEXTURE_FORMAT_RGBA32F:
            return WGPUTextureFormat_RGBA32Float;
        case TEXTURE_FORMAT_R16F:
            return WGPUTextureFormat_R16Float;
        case TEXTURE_FORMAT_RG16F:
            return WGPUTextureFormat_RG16Float;
        case TEXTURE_FORMAT_R32F:
            return WGPUTextureFormat_R32Float;
        case TEXTURE_FORMAT_RG32F:
            return WGPUTextureFormat_RG32Float;
        case TEXTURE_FORMAT_RGBA32UI:
            return WGPUTextureFormat_RGBA32Uint;
        case TEXTURE_FORMAT_BGRA8U:
            return WGPUTextureFormat_BGRA8Unorm;
        case TEXTURE_FORMAT_R32UI:
            return WGPUTextureFormat_R32Uint;
        default:
            return WGPUTextureFormat_Undefined;
    };
}

static void WebGPUGetTextureStorageDimensions(TextureFormat format, uint32_t width, uint32_t height, uint32_t* out_width, uint32_t* out_height)
{
    width  = dmMath::Max(1u, width);
    height = dmMath::Max(1u, height);

    TextureFormatCompressedBlockSize block_size;
    if (GetTextureFormatCompressedBlockSize(format, &block_size))
    {
        width  = ((width + block_size.m_Width - 1) / block_size.m_Width) * block_size.m_Width;
        height = ((height + block_size.m_Height - 1) / block_size.m_Height) * block_size.m_Height;
    }

    *out_width  = width;
    *out_height = height;
}

static uint64_t WebGPUTextureStorageSize(TextureFormat format, const WGPUTextureDescriptor& desc)
{
    // Match promoted RGB formats, surface attachments and depth/stencil
    // storage. WebGPU leaves the layout of Depth24Plus implementation-defined.
    switch (desc.format)
    {
        case WGPUTextureFormat_RGBA8Unorm:
        case WGPUTextureFormat_RGBA8UnormSrgb:
        case WGPUTextureFormat_BGRA8Unorm:
        case WGPUTextureFormat_BGRA8UnormSrgb:
        {
            format = TEXTURE_FORMAT_RGBA;
            break;
        }
        case WGPUTextureFormat_Depth24Plus:
        case WGPUTextureFormat_Depth24PlusStencil8:
        case WGPUTextureFormat_Depth32Float:
        {
            format = TEXTURE_FORMAT_R32F;
            break;
        }
        case WGPUTextureFormat_Stencil8:
        {
            format = TEXTURE_FORMAT_STENCIL;
            break;
        }
        default:
        {
            break;
        }
    }

    const bool volume = desc.dimension == WGPUTextureDimension_3D;
    const uint32_t slices = desc.size.depthOrArrayLayers;
    return EstimateTextureStorageSize(format, desc.size.width, desc.size.height, volume ? slices : 1, volume ? 1 : slices, desc.mipLevelCount, desc.sampleCount);
}

static void WebGPUReleaseTextureStorage(WebGPUTexture* texture)
{
    // External surface textures and views never own a charge.
    if (texture->m_MemorySize)
    {
        g_WebGPUContext->m_BaseContext.m_Memory.Add(texture->m_MemoryType, -(int64_t) texture->m_MemorySize);
        texture->m_MemorySize = 0;
    }

    wgpuTextureRelease(texture->m_Texture);
    texture->m_Texture = NULL;
}

// Objects created on a lost device are recreated on first use after the device is restored.
static inline bool WebGPUIsStale(uint32_t device_generation)
{
    return device_generation != g_WebGPUContext->m_DeviceGeneration;
}

static void WebGPUReleaseTextureResources(WebGPUTexture* texture)
{
    if (texture->m_RenderTargetView)
    {
        wgpuTextureViewRelease(texture->m_RenderTargetView);
        texture->m_RenderTargetView = NULL;
    }

    if (texture->m_TextureView)
    {
        wgpuTextureViewRelease(texture->m_TextureView);
        texture->m_TextureView = NULL;
    }

    if (texture->m_Texture)
    {
        WebGPUReleaseTextureStorage(texture);
    }
}

static inline bool WebGPUIsTextureStale(const WebGPUTexture* texture)
{
    return texture->m_Texture && WebGPUIsStale(texture->m_DeviceGeneration);
}

static inline bool WebGPUIsTextureBindable(const WebGPUTexture* texture)
{
    return texture && texture->m_TextureView && !WebGPUIsStale(texture->m_DeviceGeneration);
}

static bool WebGPURealizeTexture(WebGPUTexture* texture, WGPUTextureFormat format, uint32_t depth, uint32_t sampleCount, WGPUTextureUsage usage, WGPUTextureAspect view_aspect = WGPUTextureAspect_All)
{
    depth = dmMath::Max(depth, (uint32_t)texture->m_Base.m_Depth);

    assert(!texture->m_Texture && !texture->m_TextureView);
    texture->m_Format = format;

    {
#if defined(DM_GRAPHICS_WEBGPU2)
        WGPUTextureDescriptor desc = WGPU_TEXTURE_DESCRIPTOR_INIT;
#else
        WGPUTextureDescriptor desc = {};
#endif
        uint32_t storage_width;
        uint32_t storage_height;
        WebGPUGetTextureStorageDimensions(texture->m_Base.m_Format, texture->m_Base.m_Width, texture->m_Base.m_Height, &storage_width, &storage_height);

        desc.usage = texture->m_UsageFlags | usage;
        if (sampleCount == 1 && !(texture->m_Base.m_UsageHintFlags & TEXTURE_USAGE_FLAG_MEMORYLESS) &&
            view_aspect == WGPUTextureAspect_All && !IsTextureFormatCompressed(texture->m_Base.m_Format))
        {
            desc.usage |= WGPUTextureUsage_CopySrc;
        }
        // Defold texture metadata keeps logical dimensions. WebGPU compressed
        // texture descriptors must be block-aligned, so realize with the
        // physical storage dimensions for these formats.
        desc.size                  = { storage_width, storage_height, dmMath::Max(1u, depth) };
        desc.sampleCount           = sampleCount;
        desc.format                = texture->m_Format;
        desc.mipLevelCount         = texture->m_Base.m_MipMapCount;
        switch (texture->m_Base.m_Type)
        {
        case TEXTURE_TYPE_3D:
        case TEXTURE_TYPE_IMAGE_3D:
        case TEXTURE_TYPE_TEXTURE_3D:
            desc.dimension = WGPUTextureDimension_3D;
            break;
        case TEXTURE_TYPE_2D:
        case TEXTURE_TYPE_IMAGE_2D:
        case TEXTURE_TYPE_2D_ARRAY:
        case TEXTURE_TYPE_TEXTURE_2D:
        case TEXTURE_TYPE_TEXTURE_2D_ARRAY:
            desc.dimension = WGPUTextureDimension_2D;
            break;
        case TEXTURE_TYPE_CUBE_MAP:
        case TEXTURE_TYPE_TEXTURE_CUBE:
            desc.dimension               = WGPUTextureDimension_2D;
            desc.size.depthOrArrayLayers = 6;
            break;
        case TEXTURE_TYPE_SAMPLER:
            dmLogError("Unable to realize texture, unsupported type (%s).", GetTextureTypeLiteral(texture->m_Base.m_Type));
            return false;
        }

        texture->m_Texture = wgpuDeviceCreateTexture(g_WebGPUContext->m_Device, &desc);
        if (!texture->m_Texture)
            return false;
        texture->m_DeviceGeneration = g_WebGPUContext->m_DeviceGeneration;

        MemoryTracker& memory = g_WebGPUContext->m_BaseContext.m_Memory;
        if (memory.m_Enabled)
        {
            texture->m_MemoryType = (desc.usage & WGPUTextureUsage_RenderAttachment) ? MEMORY_TYPE_RENDER_TARGET : MEMORY_TYPE_TEXTURE;
            texture->m_MemorySize = WebGPUTextureStorageSize(texture->m_Base.m_Format, desc);
            memory.Add(texture->m_MemoryType, texture->m_MemorySize);
        }
    }
    {
#if defined(DM_GRAPHICS_WEBGPU2)
        WGPUTextureViewDescriptor desc = WGPU_TEXTURE_VIEW_DESCRIPTOR_INIT;
#else
        WGPUTextureViewDescriptor desc = {};
#endif
        desc.format            = view_aspect == WGPUTextureAspect_DepthOnly && texture->m_Format == WGPUTextureFormat_Depth24PlusStencil8
            ? WGPUTextureFormat_Depth24Plus
            : texture->m_Format;
        desc.mipLevelCount     = texture->m_Base.m_MipMapCount;
        desc.aspect            = view_aspect;
        switch (texture->m_Base.m_Type)
        {
        case TEXTURE_TYPE_3D:
        case TEXTURE_TYPE_IMAGE_3D:
        case TEXTURE_TYPE_TEXTURE_3D:
            desc.dimension       = WGPUTextureViewDimension_3D;
            break;
        case TEXTURE_TYPE_2D_ARRAY:
        case TEXTURE_TYPE_TEXTURE_2D_ARRAY:
            desc.dimension       = WGPUTextureViewDimension_2DArray;
            desc.arrayLayerCount = depth;
            break;
        case TEXTURE_TYPE_CUBE_MAP:
        case TEXTURE_TYPE_TEXTURE_CUBE:
            desc.dimension       = WGPUTextureViewDimension_Cube;
            desc.arrayLayerCount = 6;
            break;
        case TEXTURE_TYPE_2D:
        case TEXTURE_TYPE_IMAGE_2D:
        case TEXTURE_TYPE_TEXTURE_2D:
            desc.dimension       = WGPUTextureViewDimension_2D;
            desc.arrayLayerCount = 1;
            break;
        case TEXTURE_TYPE_SAMPLER:
            dmLogError("Unable to realize texture view, unsupported type (%s).", GetTextureTypeLiteral(texture->m_Base.m_Type));
            return false;
        }
        texture->m_TextureView = wgpuTextureCreateView(texture->m_Texture, &desc);
        if (!texture->m_TextureView)
        {
            WebGPUReleaseTextureStorage(texture);
            return false;
        }
    }
    return true;
}

static WGPUTextureView WebGPUCreateCubeMapFaceView(WebGPUTexture* texture, uint32_t face)
{
#if defined(DM_GRAPHICS_WEBGPU2)
    WGPUTextureViewDescriptor desc = WGPU_TEXTURE_VIEW_DESCRIPTOR_INIT;
#else
    WGPUTextureViewDescriptor desc = {};
#endif
    desc.format          = texture->m_Format;
    desc.dimension       = WGPUTextureViewDimension_2D;
    desc.baseMipLevel    = 0;
    desc.mipLevelCount   = 1;
    desc.baseArrayLayer  = face;
    desc.arrayLayerCount = 1;
    desc.aspect          = WGPUTextureAspect_All;
    return wgpuTextureCreateView(texture->m_Texture, &desc);
}

static void WebGPUReleaseRenderTargetCubeMapViews(WebGPURenderTarget* rt)
{
    for (uint32_t face = 0; face < CUBEMAP_FACE_COUNT; ++face)
    {
        for (uint32_t color = 0; color < MAX_BUFFER_COLOR_ATTACHMENTS; ++color)
        {
            if (rt->m_CubeMapColorViews[face][color])
            {
                wgpuTextureViewRelease(rt->m_CubeMapColorViews[face][color]);
                rt->m_CubeMapColorViews[face][color] = NULL;
            }
        }
        if (rt->m_CubeMapDepthStencilViews[face])
        {
            wgpuTextureViewRelease(rt->m_CubeMapDepthStencilViews[face]);
            rt->m_CubeMapDepthStencilViews[face] = NULL;
        }
    }
}

static bool WebGPUCreateCubeMapColorAttachmentViews(WebGPURenderTarget* rt, WebGPUTexture* texture, uint32_t attachment_index)
{
    for (uint32_t face = 0; face < CUBEMAP_FACE_COUNT; ++face)
    {
        rt->m_CubeMapColorViews[face][attachment_index] = WebGPUCreateCubeMapFaceView(texture, face);
        if (!rt->m_CubeMapColorViews[face][attachment_index])
            return false;
    }
    return true;
}

static bool WebGPUCreateCubeMapDepthStencilViews(WebGPURenderTarget* rt, WebGPUTexture* texture)
{
    for (uint32_t face = 0; face < CUBEMAP_FACE_COUNT; ++face)
    {
        rt->m_CubeMapDepthStencilViews[face] = WebGPUCreateCubeMapFaceView(texture, face);
        if (!rt->m_CubeMapDepthStencilViews[face])
            return false;
    }
    return true;
}

static void WebGPUSetTextureInternal(WebGPUTexture* texture, const TextureParams& params)
{
    DM_MEMORY_SCOPE("Texture");
    switch (params.m_Format)
    {
        case TEXTURE_FORMAT_DEPTH:
        case TEXTURE_FORMAT_STENCIL:
            dmLogError("Unable to upload texture data, unsupported type (%s).", GetTextureFormatLiteral(params.m_Format));
            return;
        default:
            break;
    }

    TextureFormatCompressedBlockSize block_size;
    const bool is_compressed = IsTextureFormatCompressed(params.m_Format);
    if (is_compressed && !GetTextureFormatCompressedBlockSize(params.m_Format, &block_size))
    {
        dmLogError("Unable to upload texture data, unsupported compressed format (%s).", GetTextureFormatLiteral(params.m_Format));
        return;
    }

#if defined(DM_GRAPHICS_WEBGPU2)
    const uint32_t max_texture_dimension_2d = g_WebGPUContext->m_DeviceLimits.maxTextureDimension2D;
#else
    const uint32_t max_texture_dimension_2d = g_WebGPUContext->m_DeviceLimits.limits.maxTextureDimension2D;
#endif

    if (texture->m_Base.m_MipMapCount == 1 && params.m_MipMap > 0)
        return;

    const bool restore = WebGPUIsTextureStale(texture);
    if (restore)
    {
        // The sampler was released together with the lost device's sampler cache
        WebGPUReleaseTextureResources(texture);
        texture->m_Sampler = NULL;
    }

    const bool is_3d_texture = texture->m_Base.m_Type == TEXTURE_TYPE_3D ||
                               texture->m_Base.m_Type == TEXTURE_TYPE_IMAGE_3D ||
                               texture->m_Base.m_Type == TEXTURE_TYPE_TEXTURE_3D;
    const bool is_array_texture = texture->m_Base.m_Type == TEXTURE_TYPE_2D_ARRAY ||
                                  texture->m_Base.m_Type == TEXTURE_TYPE_TEXTURE_2D_ARRAY;
    const bool is_cube_texture = texture->m_Base.m_Type == TEXTURE_TYPE_CUBE_MAP ||
                                 texture->m_Base.m_Type == TEXTURE_TYPE_TEXTURE_CUBE;
    const uint16_t texture_depth = dmMath::Max((uint16_t)1, params.m_Depth);
    const uint16_t upload_layer_count = is_cube_texture
        ? GetLayerCount(TEXTURE_TYPE_CUBE_MAP)
        : (is_array_texture ? dmMath::Max((uint8_t)1, params.m_LayerCount) : 1);
    const uint16_t texture_layer_count = dmMath::Max(texture->m_Base.m_PageCount, upload_layer_count);
    uint32_t current_storage_width;
    uint32_t current_storage_height;
    uint32_t new_storage_width;
    uint32_t new_storage_height;
    const uint32_t new_texture_width  = params.m_MipMap == 0 ? params.m_Width  : texture->m_Base.m_Width;
    const uint32_t new_texture_height = params.m_MipMap == 0 ? params.m_Height : texture->m_Base.m_Height;

    WebGPUGetTextureStorageDimensions(texture->m_Base.m_Format, texture->m_Base.m_Width, texture->m_Base.m_Height, &current_storage_width, &current_storage_height);
    WebGPUGetTextureStorageDimensions(params.m_Format, new_texture_width, new_texture_height, &new_storage_width, &new_storage_height);

    if (new_storage_width > max_texture_dimension_2d || new_storage_height > max_texture_dimension_2d)
    {
        dmLogError("Unable to upload texture data, texture size %ux%u (%ux%u block-aligned) exceeds maximum supported texture size (%ux%u).",
            new_texture_width, new_texture_height, new_storage_width, new_storage_height, max_texture_dimension_2d, max_texture_dimension_2d);
        return;
    }

    assert(new_storage_width <= max_texture_dimension_2d);
    assert(new_storage_height <= max_texture_dimension_2d);

    // Only a full base upload can redefine storage. RGB and RGBA use the
    // same native format, but the base level determines the readback layout.
    const WGPUTextureFormat upload_format = WebGPUFormatFromTextureFormat(params.m_Format);
    const bool base_upload = !params.m_SubUpdate && params.m_MipMap == 0;
    if (base_upload)
    {
        const bool dimensions_changed = current_storage_width != new_storage_width || current_storage_height != new_storage_height ||
                                        (is_3d_texture && texture->m_Base.m_Depth != texture_depth) ||
                                        ((is_array_texture || is_cube_texture) && texture->m_Base.m_PageCount != texture_layer_count);
        if (texture->m_Texture && (texture->m_Format != upload_format || dimensions_changed))
        {
            WebGPUReleaseTextureStorage(texture);
            wgpuTextureViewRelease(texture->m_TextureView);
            texture->m_TextureView = NULL;
        }

        texture->m_Base.m_Width  = params.m_Width;
        texture->m_Base.m_Height = params.m_Height;
        texture->m_Base.m_Depth  = texture_depth;
    }

    // A lower mip may be the first upload to allocate the texture. After a device loss
    // the texture keeps its format until a full base upload.
    if (base_upload || (!texture->m_Texture && !restore))
    {
        texture->m_Base.m_Format    = params.m_Format;
        texture->m_Base.m_PageCount = texture_layer_count;
    }
    else if (texture->m_Format != upload_format)
    {
        dmLogError("Cannot upload %s into a %s texture because the storage formats differ.",
                   GetTextureFormatLiteral(params.m_Format), GetTextureFormatLiteral(texture->m_Base.m_Format));
        return;
    }

    if (!texture->m_Texture)
    {
        WebGPURealizeTexture(texture, upload_format, is_3d_texture ? texture_depth : texture_layer_count, 1, WGPUTextureUsage_CopyDst);
        assert(texture->m_Texture && texture->m_TextureView);
    }

    {
#if defined(DM_GRAPHICS_WEBGPU2)
        WGPUTexelCopyTextureInfo dest = WGPU_TEXEL_COPY_TEXTURE_INFO_INIT;
#else
        WGPUImageCopyTexture dest     = {};
#endif
        dest.mipLevel                 = params.m_MipMap;
        dest.origin                   = { params.m_X, params.m_Y, is_3d_texture ? params.m_Z : (is_cube_texture ? 0u : params.m_Slice) };
        dest.aspect                   = WGPUTextureAspect_All;

#if defined(DM_GRAPHICS_WEBGPU2)
        WGPUExtent3D extent = WGPU_EXTENT_3D_INIT;
#else
        WGPUExtent3D extent = {};
#endif
        extent.width        = params.m_Width;
        extent.height       = params.m_Height;

#if defined(DM_GRAPHICS_WEBGPU2)
        WGPUTexelCopyBufferLayout layout = WGPU_TEXEL_COPY_BUFFER_LAYOUT_INIT;
#else
        WGPUTextureDataLayout layout     = {};
#endif
        layout.offset                    = 0;
        layout.rowsPerImage              = extent.height;

        const uint32_t depth_or_layer_count = is_3d_texture ? texture_depth : upload_layer_count;
        dest.texture = texture->m_Texture;
        if (params.m_Format == TEXTURE_FORMAT_RGB)
        {
            const uint8_t repack_bpp       = 4;
            const uint32_t pixels_per_face = params.m_Width * params.m_Height;

            layout.bytesPerRow = extent.width * repack_bpp;
            if (is_cube_texture)
            {
                const size_t source_face_size   = (size_t)pixels_per_face * 3;
                const size_t source_face_stride = params.m_DataSize ? params.m_DataSize : source_face_size;
                const size_t repacked_face_size = (size_t)pixels_per_face * repack_bpp;
                const uint8_t* source_data       = (const uint8_t*)params.m_Data;

                // WebGPU has no RGB8 texture format. Reuse one face-sized conversion
                // buffer for all cube faces to avoid allocating a full RGBA cubemap.
                uint8_t* repacked_face = new uint8_t[repacked_face_size];

                extent.depthOrArrayLayers = 1;
                for (uint32_t face = 0; face < upload_layer_count; ++face)
                {
                    RepackRGBToRGBA(pixels_per_face, (uint8_t*)(source_data + face * source_face_stride), repacked_face);
                    dest.origin.z = face;
                    wgpuQueueWriteTexture(g_WebGPUContext->m_Queue, &dest, repacked_face, repacked_face_size, &layout, &extent);
                }
                delete[] repacked_face;
            }
            else
            {
                const uint32_t repack_pixels = pixels_per_face * depth_or_layer_count;
                uint8_t* repack_data         = new uint8_t[(size_t)repack_pixels * repack_bpp];
                RepackRGBToRGBA(repack_pixels, (uint8_t*)params.m_Data, repack_data);

                extent.depthOrArrayLayers = depth_or_layer_count;
                wgpuQueueWriteTexture(g_WebGPUContext->m_Queue, &dest, repack_data, (size_t)repack_pixels * repack_bpp, &layout, &extent);
                delete[] repack_data;
            }
        }
        else
        {
            layout.bytesPerRow = extent.width;
            if (is_compressed)
            {
                uint32_t copy_width  = params.m_Width;
                uint32_t copy_height = params.m_Height;
                copy_width           = ((copy_width + block_size.m_Width - 1) / block_size.m_Width) * block_size.m_Width;
                copy_height          = ((copy_height + block_size.m_Height - 1) / block_size.m_Height) * block_size.m_Height;

                const uint32_t block_columns = copy_width / block_size.m_Width;
                const uint32_t block_rows    = copy_height / block_size.m_Height;

                // WebGPU compressed texture copies operate on whole texel blocks,
                // matching the block-rounded storage dimensions used when the
                // texture was realized.
                // https://gpuweb.github.io/gpuweb/#abstract-opdef-physical-miplevel-specific-texture-extent
                extent.width        = copy_width;
                extent.height       = copy_height;
                layout.bytesPerRow  = block_columns * block_size.m_ByteSize;
                layout.rowsPerImage = block_rows;
            }
            else
            {
                layout.bytesPerRow *= ceil(GetTextureFormatBitsPerPixel(params.m_Format) / 8.0f);
                layout.rowsPerImage = extent.height;
            }
            extent.depthOrArrayLayers = depth_or_layer_count;
            const size_t image_data_size = (size_t)layout.bytesPerRow * layout.rowsPerImage;
            if (is_cube_texture)
            {
                // Match the OpenGL upload path and write each face explicitly.
                // This also avoids depending on browser support for a single
                // writeTexture call spanning every layer of a cube view.
                const size_t face_stride = params.m_DataSize ? params.m_DataSize : image_data_size;

                extent.depthOrArrayLayers = 1;
                const uint8_t* data = (const uint8_t*)params.m_Data;
                for (uint32_t face = 0; face < upload_layer_count; ++face)
                {
                    dest.origin.z = face;
                    wgpuQueueWriteTexture(g_WebGPUContext->m_Queue, &dest, data + face * face_stride, image_data_size, &layout, &extent);
                }
            }
            else
            {
                // Texture resources provide m_DataSize per layer for compatibility
                // with the OpenGL backend. WebGPU's writeTexture size covers the
                // complete layered copy, so include every uploaded layer here.
                const uint32_t data_layer_count = is_3d_texture ? 1 : upload_layer_count;
                const size_t expected_data_size = image_data_size * depth_or_layer_count;
                size_t data_size = params.m_DataSize ? params.m_DataSize : expected_data_size;
                if (data_layer_count > 1 && data_size != expected_data_size)
                    data_size *= data_layer_count;
                if (data_size)
                {
                    wgpuQueueWriteTexture(g_WebGPUContext->m_Queue, &dest, params.m_Data, data_size, &layout, &extent);
                }
            }
        }
    }

    // Keep RGB as the logical readback format, but account for the expanded
    // storage at every mip level.
    const TextureFormat storage_format = texture->m_Format == WGPUTextureFormat_RGBA8Unorm ? TEXTURE_FORMAT_RGBA : texture->m_Base.m_Format;
    SetTextureResourceSize(&texture->m_Base, sizeof(WebGPUTexture), storage_format, 0, false);
    WebGPUSetTextureParamsInternal(texture, params.m_MinFilter, params.m_MagFilter, params.m_UWrap, params.m_VWrap, params.m_WWrap, 1.0f);
}

static inline WGPUVertexFormat WebGPUDeduceVertexAttributeFormat(Type type, uint16_t size, bool normalized)
{
    if (type == TYPE_FLOAT)
    {
        switch (size)
        {
            case 1:
                return WGPUVertexFormat_Float32;
            case 2:
                return WGPUVertexFormat_Float32x2;
            case 3:
                return WGPUVertexFormat_Float32x3;
            case 4:
                return WGPUVertexFormat_Float32x4;
            case 9:
                return WGPUVertexFormat_Float32x3;
            case 16:
                return WGPUVertexFormat_Float32x4;
            default:
                break;
        }
    }
    else if (type == TYPE_INT)
    {
        switch (size)
        {
            case 1:
                return WGPUVertexFormat_Sint32;
            case 2:
                return WGPUVertexFormat_Sint32x2;
            case 3:
                return WGPUVertexFormat_Sint32x3;
            case 4:
                return WGPUVertexFormat_Sint32x4;
            case 9:
                return WGPUVertexFormat_Sint32x3;
            case 16:
                return WGPUVertexFormat_Sint32x4;
            default:
                break;
        }
    }
    else if (type == TYPE_UNSIGNED_INT)
    {
        switch (size)
        {
            case 1:
                return WGPUVertexFormat_Uint32;
            case 2:
                return WGPUVertexFormat_Uint32x2;
            case 3:
                return WGPUVertexFormat_Uint32x3;
            case 4:
                return WGPUVertexFormat_Uint32x4;
            case 9:
                return WGPUVertexFormat_Uint32x3;
            case 16:
                return WGPUVertexFormat_Uint32x4;
            default:
                break;
        }
    }
    else if (type == TYPE_BYTE)
    {
        switch (size)
        {
            case 2:
                return normalized ? WGPUVertexFormat_Snorm8x2 : WGPUVertexFormat_Sint8x2;
            case 4:
                return normalized ? WGPUVertexFormat_Snorm8x4 : WGPUVertexFormat_Sint8x4;
            default:
                break;
        }
    }
    else if (type == TYPE_UNSIGNED_BYTE)
    {
        switch (size)
        {
            case 2:
                return normalized ? WGPUVertexFormat_Unorm8x2 : WGPUVertexFormat_Uint8x2;
            case 4:
                return normalized ? WGPUVertexFormat_Unorm8x4 : WGPUVertexFormat_Uint8x4;
            default:
                break;
        }
    }
    else if (type == TYPE_SHORT)
    {
        switch (size)
        {
            case 2:
                return normalized ? WGPUVertexFormat_Snorm16x2 : WGPUVertexFormat_Sint16x2;
            case 4:
                return normalized ? WGPUVertexFormat_Snorm16x4 : WGPUVertexFormat_Sint16x4;
            default:
                break;
        }
    }
    else if (type == TYPE_UNSIGNED_SHORT)
    {
        switch (size)
        {
            case 2:
                return normalized ? WGPUVertexFormat_Unorm16x2 : WGPUVertexFormat_Uint16x2;
            case 4:
                return normalized ? WGPUVertexFormat_Unorm16x4 : WGPUVertexFormat_Uint16x4;
            default:
                break;
        }
    }
    else if (type == TYPE_FLOAT_MAT4)
    {
        return WGPUVertexFormat_Float32;
    }
    else if (type == TYPE_FLOAT_VEC4)
    {
        return WGPUVertexFormat_Float32x4;
    }
    assert(0 && "Unable to deduce type from dmGraphics::Type");
#if defined(DM_GRAPHICS_WEBGPU2)
    return WGPUVertexFormat_Force32;
#else
    return WGPUVertexFormat_Undefined;
#endif
}

static inline uint16_t WebGPUGetVertexAttributeCount(const VertexDeclaration::Stream& stream)
{
    switch (stream.m_Size)
    {
        case 9:  return 3;
        case 16: return 4;
        default: return 1;
    }
}

static WebGPUProgramLayout& WebGPUGetProgramLayout(WebGPUProgram* program)
{
    return program->m_Layouts[program->m_LayoutIndex];
}

struct WebGPUComputePipelineRequest
{
    WGPUComputePipeline m_Pipeline;
    bool                m_Done;
    bool                m_Abandoned;
};

#if defined(DM_GRAPHICS_WEBGPU2)
static void WebGPUComputePipelineReady(WGPUCreatePipelineAsyncStatus status, WGPUComputePipeline pipeline, WGPUStringView message, void* userdata, void*)
#else
static void WebGPUComputePipelineReady(WGPUCreatePipelineAsyncStatus status, WGPUComputePipeline pipeline, const char* message, void* userdata)
#endif
{
    WebGPUComputePipelineRequest* request = (WebGPUComputePipelineRequest*)userdata;
    if (!request->m_Abandoned && status == WGPUCreatePipelineAsyncStatus_Success)
    {
        request->m_Pipeline = pipeline;
    }
    else if (pipeline)
    {
        wgpuComputePipelineRelease(pipeline);
    }

    request->m_Done = true;
    if (request->m_Abandoned)
    {
        delete request;
    }
}

// Synchronous WebGPU creation can return an invalid, non-null pipeline.
// Only wait for a confirmed result when preparing the optional culling path.
static WGPUComputePipeline WebGPUCreateCheckedComputePipeline(WebGPUContext* context, const WGPUComputePipelineDescriptor* desc)
{
    WebGPUComputePipelineRequest* request = new WebGPUComputePipelineRequest();
#if defined(DM_GRAPHICS_WEBGPU2)
    WGPUCreateComputePipelineAsyncCallbackInfo callback = WGPU_CREATE_COMPUTE_PIPELINE_ASYNC_CALLBACK_INFO_INIT;
    callback.mode      = WGPUCallbackMode_AllowProcessEvents;
    callback.callback  = WebGPUComputePipelineReady;
    callback.userdata1 = request;
    wgpuDeviceCreateComputePipelineAsync(context->m_Device, desc, callback);
#else
    wgpuDeviceCreateComputePipelineAsync(context->m_Device, desc, WebGPUComputePipelineReady, request);
#endif
    // A stalled optional pipeline must not block startup. A late callback
    // owns the request and releases its pipeline without touching the context.
    const uint64_t deadline = dmTime::GetMonotonicTime() + 5000000;
    while (!request->m_Done)
    {
        if (dmTime::GetMonotonicTime() >= deadline)
        {
            request->m_Abandoned = true;
            dmLogWarning("Timed out preparing WebGPU compute pipeline.");
            return 0;
        }

#if defined(DM_GRAPHICS_WEBGPU2)
        // Yielding to JavaScript alone can leave AllowProcessEvents callbacks queued.
        wgpuInstanceProcessEvents(context->m_Instance);
#endif
        if (!request->m_Done)
        {
#if defined(__EMSCRIPTEN__)
            emscripten_sleep(1);
#else
            dmTime::Sleep(1000);
#endif
        }
    }

    WGPUComputePipeline pipeline = request->m_Pipeline;
    delete request;
    return pipeline;
}

static WGPUComputePipeline WebGPUGetOrCreateComputePipeline(WebGPUContext* context, WebGPUProgram* program, bool verify)
{
    HashState64 pipeline_hash_state;
    dmHashInit64(&pipeline_hash_state, false);
    const WebGPUProgramLayout& layout = WebGPUGetProgramLayout(program);
    dmHashUpdateBuffer64(&pipeline_hash_state, &layout.m_Hash, sizeof(layout.m_Hash));

    const uint64_t pipeline_hash = dmHashFinal64(&pipeline_hash_state);
    if (WGPUComputePipeline* cached_pipeline = context->m_ComputePipelineCache.Get(pipeline_hash))
        return *cached_pipeline;

#if defined(DM_GRAPHICS_WEBGPU2)
    WGPUComputePipelineDescriptor desc = WGPU_COMPUTE_PIPELINE_DESCRIPTOR_INIT;
#else
    WGPUComputePipelineDescriptor desc = {};
#endif

    // layout
    desc.layout = layout.m_PipelineLayout;

    // shader
#if defined(DM_GRAPHICS_WEBGPU2)
    desc.compute.entryPoint.length = 4;
    desc.compute.entryPoint.data   = "main";
#else
    desc.compute.entryPoint        = "main";
#endif
    desc.compute.module            = program->m_ComputeModule->m_Module;

    WGPUComputePipeline pipeline = verify ? WebGPUCreateCheckedComputePipeline(context, &desc) : wgpuDeviceCreateComputePipeline(context->m_Device, &desc);
    if (!pipeline)
    {
        return 0;
    }
    if (context->m_ComputePipelineCache.Full())
        context->m_ComputePipelineCache.SetCapacity(32, context->m_ComputePipelineCache.Capacity() + 4);
    context->m_ComputePipelineCache.Put(pipeline_hash, pipeline);
    return pipeline;
}

static bool WebGPUPrepareComputePipeline(HContext context, HProgram program)
{
    return WebGPUGetOrCreateComputePipeline((WebGPUContext*)context, (WebGPUProgram*)program, true) != 0;
}

static void WebGPUCacheRenderPipeline(WebGPUContext* context, uint64_t hash, WGPURenderPipeline pipeline)
{
    if (context->m_RenderPipelineCache.Full())
    {
        context->m_RenderPipelineCache.SetCapacity(32, context->m_RenderPipelineCache.Capacity() + 4);
    }

    context->m_RenderPipelineCache.Put(hash, pipeline);
}

static WGPURenderPipeline WebGPUGetOrCreateRenderPipeline(WebGPUContext* context)
{
    const bool use_flipped_vertex_entry_point = context->m_CurrentRenderPass.m_Target->m_Base.m_Id != DM_RENDERTARGET_BACKBUFFER_ID;

    HashState64 pipeline_hash_state;
    dmHashInit64(&pipeline_hash_state, false);
    const WebGPUProgramLayout& layout = WebGPUGetProgramLayout(context->m_CurrentProgram);
    dmHashUpdateBuffer64(&pipeline_hash_state, &layout.m_Hash, sizeof(layout.m_Hash));
    dmHashUpdateBuffer64(&pipeline_hash_state, &context->m_CurrentPipelineState, sizeof(context->m_CurrentPipelineState));
    dmHashUpdateBuffer64(&pipeline_hash_state, &context->m_CurrentRenderPass.m_Target, sizeof(context->m_CurrentRenderPass.m_Target));
    dmHashUpdateBuffer64(&pipeline_hash_state, &use_flipped_vertex_entry_point, sizeof(use_flipped_vertex_entry_point));
    dmHashUpdateBuffer64(&pipeline_hash_state, &context->m_CurrentRenderPass.m_Target->m_Multisample, sizeof(context->m_CurrentRenderPass.m_Target->m_Multisample));
    dmHashUpdateBuffer64(&pipeline_hash_state, &context->m_CurrentRenderPass.m_Target->m_Base.m_ColorAttachmentCount, sizeof(context->m_CurrentRenderPass.m_Target->m_Base.m_ColorAttachmentCount));
    for (uint32_t i = 0; i < context->m_CurrentRenderPass.m_Target->m_Base.m_ColorAttachmentCount; ++i)
    {
        WebGPUTexture* texture = GetAssetFromContainer<WebGPUTexture>(context->m_BaseContext.m_AssetHandleContainer, context->m_CurrentRenderPass.m_Target->m_TextureColor[i]);
        dmHashUpdateBuffer64(&pipeline_hash_state, &texture->m_Format, sizeof(texture->m_Format));
    }
    if (context->m_CurrentRenderPass.m_Target->m_TextureDepthStencil)
    {
        WebGPUTexture* texture = GetAssetFromContainer<WebGPUTexture>(context->m_BaseContext.m_AssetHandleContainer, context->m_CurrentRenderPass.m_Target->m_TextureDepthStencil);
        dmHashUpdateBuffer64(&pipeline_hash_state, &texture->m_Format, sizeof(texture->m_Format));
    }
    for (int i = 0; i < MAX_VERTEX_BUFFERS; ++i)
    {
        if (context->m_CurrentVertexBuffers[i] && context->m_CurrentVertexDeclaration[i] && context->m_CurrentVertexDeclaration[i]->m_StreamCount)
        {
            HashVertexDeclarationWithStride(&pipeline_hash_state, context->m_CurrentVertexDeclaration[i]);
        }
    }

    const uint64_t pipeline_hash = dmHashFinal64(&pipeline_hash_state);
    if (WGPURenderPipeline* cached_pipeline = context->m_RenderPipelineCache.Get(pipeline_hash))
        return *cached_pipeline;

#if defined(DM_GRAPHICS_WEBGPU2)
    WGPURenderPipelineDescriptor desc = WGPU_RENDER_PIPELINE_DESCRIPTOR_INIT;
#else
    WGPURenderPipelineDescriptor desc = {};
#endif

    // multisample
    desc.multisample.count = context->m_CurrentRenderPass.m_Target->m_Multisample;
    desc.multisample.mask  = 0xFFFFFFFF;

    // layout
    desc.layout = layout.m_PipelineLayout;

    // vertex
    const char* vertex_entry_point = use_flipped_vertex_entry_point && context->m_CurrentProgram->m_VertexModule->m_FlippedEntryPoint
        ? context->m_CurrentProgram->m_VertexModule->m_FlippedEntryPoint
        : "main";
#if defined(DM_GRAPHICS_WEBGPU2)
    desc.vertex.entryPoint.length = strlen(vertex_entry_point);
    desc.vertex.entryPoint.data   = vertex_entry_point;
#else
    desc.vertex.entryPoint        = vertex_entry_point;
#endif
    desc.vertex.module            = context->m_CurrentProgram->m_VertexModule->m_Module;

    // Build the vertex input layout dynamically based on the currently enabled
    // vertex declarations. We first count how many attributes we need, then
    // allocate a contiguous array and point each buffer layout into the correct
    // slice of that array.
    uint32_t total_attribute_count = 0;
    for (int i = 0; i < MAX_VERTEX_BUFFERS; ++i)
    {
        if (context->m_CurrentVertexBuffers[i] && context->m_CurrentVertexDeclaration[i] && context->m_CurrentVertexDeclaration[i]->m_StreamCount)
        {
            VertexDeclaration* declaration = context->m_CurrentVertexDeclaration[i];
            for (uint16_t s = 0; s < declaration->m_StreamCount; ++s)
            {
                total_attribute_count += WebGPUGetVertexAttributeCount(declaration->m_Streams[s]);
            }
        }
    }

    dmArray<WGPUVertexAttribute> vertexAttributes;
    vertexAttributes.SetCapacity(total_attribute_count);
    vertexAttributes.SetSize(total_attribute_count);

    WGPUVertexBufferLayout vertexBuffers[MAX_VERTEX_BUFFERS];
    for (int i = 0, attributes = 0; i < MAX_VERTEX_BUFFERS; ++i)
    {
        if (context->m_CurrentVertexBuffers[i] && context->m_CurrentVertexDeclaration[i] && context->m_CurrentVertexDeclaration[i]->m_StreamCount)
        {
            VertexDeclaration* declaration                     = context->m_CurrentVertexDeclaration[i];
            vertexBuffers[desc.vertex.bufferCount]             = {};
            vertexBuffers[desc.vertex.bufferCount].arrayStride = declaration->m_Stride;
            if (declaration->m_StepFunction == VERTEX_STEP_FUNCTION_VERTEX)
                vertexBuffers[desc.vertex.bufferCount].stepMode = WGPUVertexStepMode_Vertex;
            else
                vertexBuffers[desc.vertex.bufferCount].stepMode = WGPUVertexStepMode_Instance;
            vertexBuffers[desc.vertex.bufferCount].attributes = vertexAttributes.Begin() + attributes;
            for (uint16_t s = 0; s < declaration->m_StreamCount; ++s)
            {
                const VertexDeclaration::Stream& stream = declaration->m_Streams[s];
                const uint16_t attribute_count = WebGPUGetVertexAttributeCount(stream);
                const uint16_t component_count = stream.m_Size == 9 ? 3 : (stream.m_Size == 16 ? 4 : stream.m_Size);
                const uint32_t column_size = GetGraphicsTypeDataSize(stream.m_Type) * component_count;
                const WGPUVertexFormat format = WebGPUDeduceVertexAttributeFormat(stream.m_Type, stream.m_Size, stream.m_Normalize);

                for (uint16_t column = 0; column < attribute_count; ++column)
                {
                    vertexAttributes[attributes]                = {};
                    vertexAttributes[attributes].offset         = stream.m_Offset + column * column_size;
                    vertexAttributes[attributes].shaderLocation = stream.m_Location + column;
                    vertexAttributes[attributes].format         = format;
                    ++attributes;
                }
                vertexBuffers[desc.vertex.bufferCount].attributeCount += attribute_count;
            }
            ++desc.vertex.bufferCount;
        }
    }
    if (desc.vertex.bufferCount)
        desc.vertex.buffers = vertexBuffers;

    // primitives
    switch (context->m_CurrentPipelineState.m_PrimtiveType)
    {
        case PRIMITIVE_LINES:
            desc.primitive.topology = WGPUPrimitiveTopology_LineList;
            break;
        case PRIMITIVE_TRIANGLES:
            desc.primitive.topology = WGPUPrimitiveTopology_TriangleList;
            break;
        case PRIMITIVE_TRIANGLE_STRIP:
            desc.primitive.topology = WGPUPrimitiveTopology_TriangleStrip;
            break;
    }
    if (!context->m_CurrentPipelineState.m_CullFaceEnabled)
        desc.primitive.cullMode = WGPUCullMode_None;
    else if (context->m_CurrentPipelineState.m_CullFaceType == FACE_TYPE_FRONT)
        desc.primitive.cullMode = WGPUCullMode_Front;
    else if (context->m_CurrentPipelineState.m_CullFaceType == FACE_TYPE_BACK)
        desc.primitive.cullMode = WGPUCullMode_Back;
    else if (context->m_CurrentPipelineState.m_CullFaceType == FACE_TYPE_FRONT_AND_BACK)
        desc.primitive.cullMode = WGPUCullMode(WGPUCullMode_Front | WGPUCullMode_Back);
    // Offscreen rendering is flipped to preserve the engine's GL-style render
    // target texture orientation. Flipping clip-space Y reverses the triangle
    // winding, so compensate when selecting the WebGPU front face.
    bool front_face_ccw = context->m_CurrentPipelineState.m_FaceWinding == FACE_WINDING_CCW;
    if (use_flipped_vertex_entry_point)
        front_face_ccw = !front_face_ccw;
    desc.primitive.frontFace = front_face_ccw ? WGPUFrontFace_CCW : WGPUFrontFace_CW;

    // depth stencil
#if defined(DM_GRAPHICS_WEBGPU2)
    WGPUDepthStencilState depthstencil_desc = WGPU_DEPTH_STENCIL_STATE_INIT;
#else
    WGPUDepthStencilState depthstencil_desc = {};
#endif
    if (context->m_CurrentRenderPass.m_Target->m_TextureDepthStencil)
    {
        WebGPUTexture* texture              = GetAssetFromContainer<WebGPUTexture>(context->m_BaseContext.m_AssetHandleContainer, context->m_CurrentRenderPass.m_Target->m_TextureDepthStencil);
        if(texture->m_TextureView) {
            depthstencil_desc.format            = texture->m_Format;
#if defined(DM_GRAPHICS_WEBGPU2)
            depthstencil_desc.depthWriteEnabled = context->m_CurrentPipelineState.m_WriteDepth && context->m_CurrentPipelineState.m_DepthTestEnabled ? WGPUOptionalBool_True : WGPUOptionalBool_False;
#else
            depthstencil_desc.depthWriteEnabled = context->m_CurrentPipelineState.m_WriteDepth && context->m_CurrentPipelineState.m_DepthTestEnabled;
#endif
            depthstencil_desc.depthCompare      = context->m_CurrentPipelineState.m_DepthTestEnabled ? g_webgpu_compare_funcs[context->m_CurrentPipelineState.m_DepthTestFunc] : WGPUCompareFunction_Always;
            if (context->m_CurrentPipelineState.m_StencilEnabled)
            {
                depthstencil_desc.stencilFront.compare     = g_webgpu_compare_funcs[context->m_CurrentPipelineState.m_StencilFrontTestFunc];
                depthstencil_desc.stencilFront.failOp      = g_webgpu_stencil_ops[context->m_CurrentPipelineState.m_StencilFrontOpFail];
                depthstencil_desc.stencilFront.depthFailOp = g_webgpu_stencil_ops[context->m_CurrentPipelineState.m_StencilFrontOpDepthFail];
                depthstencil_desc.stencilFront.passOp      = g_webgpu_stencil_ops[context->m_CurrentPipelineState.m_StencilFrontOpPass];
                depthstencil_desc.stencilBack.compare      = g_webgpu_compare_funcs[context->m_CurrentPipelineState.m_StencilBackTestFunc];
                depthstencil_desc.stencilBack.failOp       = g_webgpu_stencil_ops[context->m_CurrentPipelineState.m_StencilBackOpFail];
                depthstencil_desc.stencilBack.depthFailOp  = g_webgpu_stencil_ops[context->m_CurrentPipelineState.m_StencilBackOpDepthFail];
                depthstencil_desc.stencilBack.passOp       = g_webgpu_stencil_ops[context->m_CurrentPipelineState.m_StencilBackOpPass];
            }
            else
            {
                depthstencil_desc.stencilFront.compare     = WGPUCompareFunction_Always;
                depthstencil_desc.stencilFront.failOp      = WGPUStencilOperation_Keep;
                depthstencil_desc.stencilFront.depthFailOp = WGPUStencilOperation_Keep;
                depthstencil_desc.stencilFront.passOp      = WGPUStencilOperation_Keep;
                depthstencil_desc.stencilBack.compare      = WGPUCompareFunction_Always;
                depthstencil_desc.stencilBack.failOp       = WGPUStencilOperation_Keep;
                depthstencil_desc.stencilBack.depthFailOp  = WGPUStencilOperation_Keep;
                depthstencil_desc.stencilBack.passOp       = WGPUStencilOperation_Keep;
            }
            depthstencil_desc.stencilReadMask  = context->m_CurrentPipelineState.m_StencilCompareMask;
            depthstencil_desc.stencilWriteMask = context->m_CurrentPipelineState.m_StencilWriteMask;
            desc.depthStencil                  = &depthstencil_desc;
        }
    }

    // fragment
    // Keep nested descriptors alive until wgpuDeviceCreateRenderPipeline() consumes them.
#if defined(DM_GRAPHICS_WEBGPU2)
    WGPUFragmentState fragment_desc = WGPU_FRAGMENT_STATE_INIT;
    WGPUBlendState    blend_state   = WGPU_BLEND_STATE_INIT;
#else
    WGPUFragmentState fragment_desc = {};
    WGPUBlendState    blend_state   = {};
#endif
    WGPUColorTargetState targets_desc[MAX_BUFFER_COLOR_ATTACHMENTS];
    if (context->m_CurrentProgram->m_FragmentModule)
    {
#if defined(DM_GRAPHICS_WEBGPU2)
        fragment_desc.entryPoint.data   = "main";
        fragment_desc.entryPoint.length = 4;
#else
        fragment_desc.entryPoint        = "main";
#endif
        fragment_desc.module            = context->m_CurrentProgram->m_FragmentModule->m_Module;

#if defined(DM_GRAPHICS_WEBGPU2)
        WGPUColorWriteMask write_mask      = WGPUColorWriteMask_None;
#else
        WGPUColorWriteMaskFlags write_mask = {};
#endif
        if (context->m_CurrentPipelineState.m_WriteColorMask & DM_GRAPHICS_STATE_WRITE_R)
            write_mask |= WGPUColorWriteMask_Red;
        if (context->m_CurrentPipelineState.m_WriteColorMask & DM_GRAPHICS_STATE_WRITE_G)
            write_mask |= WGPUColorWriteMask_Green;
        if (context->m_CurrentPipelineState.m_WriteColorMask & DM_GRAPHICS_STATE_WRITE_B)
            write_mask |= WGPUColorWriteMask_Blue;
        if (context->m_CurrentPipelineState.m_WriteColorMask & DM_GRAPHICS_STATE_WRITE_A)
            write_mask |= WGPUColorWriteMask_Alpha;

        // A WebGL context created with alpha:false has no destination alpha
        // channel. WebGPU surfaces are always RGBA, and alphaMode:"opaque"
        // only controls how the browser presents that channel. Keep the
        // backing alpha untouched on opaque HTML5 surfaces as well, both for
        // WebGL parity and for browsers that do not yet honor opaque canvas
        // compositing consistently (for example, Mozilla bug 2007510).
        // Off-screen targets must retain the color mask requested by the
        // application.
        if (context->m_OpaqueSurface && context->m_CurrentRenderPass.m_Target == context->m_MainRenderTarget)
        {
            write_mask &= ~WGPUColorWriteMask_Alpha;
        }
        blend_state.color.operation = g_webgpu_blend_equations[context->m_CurrentPipelineState.m_BlendEquationColor];
        blend_state.color.srcFactor = g_webgpu_blend_factors[context->m_CurrentPipelineState.m_BlendSrcFactor];
        blend_state.color.dstFactor = g_webgpu_blend_factors[context->m_CurrentPipelineState.m_BlendDstFactor];
        blend_state.alpha.operation = g_webgpu_blend_equations[context->m_CurrentPipelineState.m_BlendEquationAlpha];
        blend_state.alpha.srcFactor = g_webgpu_blend_factors[context->m_CurrentPipelineState.m_BlendSrcFactorAlpha];
        blend_state.alpha.dstFactor = g_webgpu_blend_factors[context->m_CurrentPipelineState.m_BlendDstFactorAlpha];
        for (int a = 0; a < context->m_CurrentRenderPass.m_Target->m_Base.m_ColorAttachmentCount; ++a)
        {
#if defined(DM_GRAPHICS_WEBGPU2)
            targets_desc[a]        = WGPU_COLOR_TARGET_STATE_INIT;
#else
            targets_desc[a]        = {};
#endif
            WebGPUTexture* texture = GetAssetFromContainer<WebGPUTexture>(g_WebGPUContext->m_BaseContext.m_AssetHandleContainer, context->m_CurrentRenderPass.m_Target->m_TextureColor[a]);
            targets_desc[a].format = texture->m_Format;
            if (context->m_CurrentPipelineState.m_BlendEnabled)
                targets_desc[a].blend = &blend_state;
            targets_desc[a].writeMask = write_mask;
        }
        fragment_desc.targetCount = context->m_CurrentRenderPass.m_Target->m_Base.m_ColorAttachmentCount;
        fragment_desc.targets     = targets_desc;
        desc.fragment             = &fragment_desc;
    }
    WGPURenderPipeline pipeline = wgpuDeviceCreateRenderPipeline(context->m_Device, &desc);
    WebGPUCacheRenderPipeline(context, pipeline_hash, pipeline);
    return pipeline;
}

#if defined(DM_GRAPHICS_DAWN)
static void WebGPUSetSwapInterval(HContext _context, uint32_t swap_interval)
{
    WebGPUContext* context = (WebGPUContext*)_context;
    WGPUPresentMode present_mode = swap_interval == 0 && context->m_ImmediatePresentModeSupported
        ? WGPUPresentMode_Immediate : WGPUPresentMode_Fifo;
    if (context->m_PresentMode != present_mode)
    {
        context->m_PresentMode = present_mode;
        // Reconfigure in BeginFrame, after the current surface texture has
        // been presented and released.
        context->m_SurfaceNeedsConfigure = 1;
    }
}
#endif

static void WebGPUConfigureMainRenderTarget(WebGPUContext* context, uint32_t width, uint32_t height);

static void WebGPUConfigure(WebGPUContext* context, uint32_t width, uint32_t height)
{
    // configure
    {
#if defined(DM_GRAPHICS_WEBGPU2)
        WGPUSurfaceConfiguration surface_conf = WGPU_SURFACE_CONFIGURATION_INIT;
#else
        WGPUSurfaceConfiguration surface_conf = {};
#endif
        surface_conf.device                   = context->m_Device;
        surface_conf.usage                    = g_rendertarget_usage;
#if defined(DM_GRAPHICS_WEBGPU2)
        // Surface copy usage is optional. Keep unsupported surfaces renderable.
        WGPUSurfaceCapabilities capabilities = WGPU_SURFACE_CAPABILITIES_INIT;
        if (wgpuSurfaceGetCapabilities(context->m_Surface, context->m_Adapter, &capabilities) == WGPUStatus_Success)
        {
            surface_conf.usage |= capabilities.usages & WGPUTextureUsage_CopySrc;
        }
        wgpuSurfaceCapabilitiesFreeMembers(capabilities);
#else
        // The legacy Emscripten API has no usage capabilities; canvas textures
        // support COPY_SRC when it is requested during configuration.
        surface_conf.usage |= WGPUTextureUsage_CopySrc;
#endif
        context->m_BaseContext.m_ContextFeatureSupport &= ~(1 << CONTEXT_FEATURE_BACKBUFFER_READBACK);
        if (surface_conf.usage & WGPUTextureUsage_CopySrc)
            SetContextFeatureSupported(&context->m_BaseContext, CONTEXT_FEATURE_BACKBUFFER_READBACK);
        surface_conf.format                   = context->m_Format;
        surface_conf.width                    = width;
        surface_conf.height                   = height;
        surface_conf.presentMode              = context->m_PresentMode;
#if defined(__EMSCRIPTEN__)
        // Match the WebGL canvas policy controlled by
        // html5.transparent_graphics_context. Explicitly selecting opaque is
        // important because framebuffer alpha must not affect page compositing
        // when transparency is disabled. WebGL uses premultiplied alpha when a
        // transparent context is requested, so use the same mode here.
        context->m_OpaqueSurface = dmPlatform::GetWindowStateParam(context->m_BaseContext.m_Window, WINDOW_STATE_ALPHA_BITS) == 0;
        surface_conf.alphaMode = context->m_OpaqueSurface
            ? WGPUCompositeAlphaMode_Opaque
            : WGPUCompositeAlphaMode_Premultiplied;
#endif
        wgpuSurfaceConfigure(context->m_Surface, &surface_conf);
        context->m_SurfaceNeedsConfigure = 0;
    }

    WebGPUConfigureMainRenderTarget(context, width, height);
}

static void WebGPUConfigureMainRenderTarget(WebGPUContext* context, uint32_t width, uint32_t height)
{
    // A presentation-mode change does not require new render attachments.
    if (context->m_MainRenderTarget && context->m_MainRenderTarget->m_Width == width && context->m_MainRenderTarget->m_Height == height)
        return;

    // rendertarget
    if (!context->m_MainRenderTarget)
    {
        context->m_MainRenderTarget                = new WebGPURenderTarget();
        context->m_MainRenderTarget->m_Multisample = dmPlatform::GetWindowStateParam(context->m_BaseContext.m_Window, WINDOW_STATE_SAMPLE_COUNT);
        if (!context->m_MainRenderTarget->m_Multisample)
            context->m_MainRenderTarget->m_Multisample = 1;
        else if (context->m_MainRenderTarget->m_Multisample != 1)
            context->m_MainRenderTarget->m_Multisample = 4; // only 1 and 4 are supported
        context->m_MainRenderTarget->m_Base.m_SampleCount = context->m_MainRenderTarget->m_Multisample;
        context->m_MainRenderTarget->m_BufferTypeFlags = BUFFER_TYPE_COLOR0_BIT;
        if (!context->m_BaseContext.m_DisableDepthStencil)
        {
            context->m_MainRenderTarget->m_BufferTypeFlags |= BUFFER_TYPE_DEPTH_BIT | BUFFER_TYPE_STENCIL_BIT;
        }

        context->m_MainRenderTarget->m_Base.m_ColorAttachmentCount       = 1;
        context->m_MainRenderTarget->m_ColorBufferTypes[0] = BUFFER_TYPE_COLOR0_BIT;
        context->m_MainRenderTarget->m_ColorBufferStoreOps[0] = ATTACHMENT_OP_STORE;
        context->m_MainRenderTarget->m_ColorBufferLoadOps[0]  = ATTACHMENT_OP_LOAD;
    }
    // The surface dimensions are physical pixels on high-DPI displays, while
    // BaseContext stores the logical dimensions used by render.get_width() and
    // render.get_height(). Keep the two coordinate spaces separate.
    context->m_MainRenderTarget->m_Width = width;
    context->m_MainRenderTarget->m_Height = height;
    // colorbuffer
    if (context->m_MainRenderTarget->m_Multisample == 1)
    {
        WebGPUTexture* textureColor = GetAssetFromContainer<WebGPUTexture>(context->m_BaseContext.m_AssetHandleContainer, context->m_MainRenderTarget->m_Base.m_TextureColor[0]);
        if (!textureColor)
        {
            textureColor                                   = new WebGPUTexture();
            context->m_MainRenderTarget->m_Base.m_TextureColor[0] = StoreAssetInContainer(context->m_BaseContext.m_AssetHandleContainer, textureColor, ASSET_TYPE_TEXTURE);
        }
        context->m_MainRenderTarget->m_TextureColor[0] = context->m_MainRenderTarget->m_Base.m_TextureColor[0];
        context->m_MainRenderTarget->m_Base.m_TextureColorResolve[0] = 0;
        textureColor->m_Base.m_Width  = (uint16_t) dmMath::Min(width, 0xFFFFu);
        textureColor->m_Base.m_Height = (uint16_t) dmMath::Min(height, 0xFFFFu);
        textureColor->m_Format = context->m_Format;
    }
    else
    {
        WebGPUTexture* textureColor = GetAssetFromContainer<WebGPUTexture>(context->m_BaseContext.m_AssetHandleContainer, context->m_MainRenderTarget->m_Base.m_TextureColor[0]);
        if (textureColor)
        {
            WebGPUDestroyTexture(textureColor);
            context->m_BaseContext.m_AssetHandleContainer.Release(context->m_MainRenderTarget->m_Base.m_TextureColor[0]);
        }
        {
            TextureCreationParams params;
            params.m_Width         = 0;
            params.m_Height        = 0;
            params.m_UsageHintBits = 0;
            textureColor           = WebGPUNewTextureInternal(params);
            context->m_MainRenderTarget->m_Base.m_TextureColor[0] = StoreAssetInContainer(context->m_BaseContext.m_AssetHandleContainer, textureColor, ASSET_TYPE_TEXTURE);
        }
        context->m_MainRenderTarget->m_TextureColor[0] = context->m_MainRenderTarget->m_Base.m_TextureColor[0];

        WebGPUTexture* textureResolve = GetAssetFromContainer<WebGPUTexture>(context->m_BaseContext.m_AssetHandleContainer, context->m_MainRenderTarget->m_TextureResolve[0]);
        if (!textureResolve)
        {
            textureResolve                                   = new WebGPUTexture();
            context->m_MainRenderTarget->m_TextureResolve[0] = StoreAssetInContainer(context->m_BaseContext.m_AssetHandleContainer, textureResolve, ASSET_TYPE_TEXTURE);
        }
        context->m_MainRenderTarget->m_Base.m_TextureColorResolve[0] = context->m_MainRenderTarget->m_TextureResolve[0];
        textureResolve->m_Base.m_Width  = 0;
        textureResolve->m_Base.m_Height = 0;
        textureResolve->m_Format = context->m_Format;
    }

    if (context->m_BaseContext.m_DisableDepthStencil)
    {
        return;
    }

    // depthstencil
    WebGPUTexture* textureDepthStencil = GetAssetFromContainer<WebGPUTexture>(context->m_BaseContext.m_AssetHandleContainer, context->m_MainRenderTarget->m_Base.m_TextureDepthStencil);
    if (textureDepthStencil)
    {
        WebGPUDestroyTexture(textureDepthStencil);
        context->m_BaseContext.m_AssetHandleContainer.Release(context->m_MainRenderTarget->m_Base.m_TextureDepthStencil);
    }
    {
        TextureCreationParams params;
        params.m_Width         = 0;
        params.m_Height        = 0;
        params.m_UsageHintBits = 0;
        textureDepthStencil    = WebGPUNewTextureInternal(params);
        context->m_MainRenderTarget->m_Base.m_TextureDepthStencil = StoreAssetInContainer(context->m_BaseContext.m_AssetHandleContainer, textureDepthStencil, ASSET_TYPE_TEXTURE);
    }
    context->m_MainRenderTarget->m_TextureDepthStencil = context->m_MainRenderTarget->m_Base.m_TextureDepthStencil;
}

#if defined(DM_GRAPHICS_WEBGPU2)
static void WebGPUUncapturedErrorCallback(WGPUDevice const*, WGPUErrorType type, WGPUStringView message, void* userdata, void*)
{
    WebGPUContext* context = (WebGPUContext*)userdata;
    context->m_HasValidationError = 1;
    dmLogError("WebGPU uncaptured error (%d): %.*s", (int)type, (int)message.length, message.data);
    if (context->m_BaseContext.m_VerifyGraphicsCalls)
        dmLogFatal("WebGPU validation failed");
}
#else
static void WebGPUUncapturedErrorCallback(WGPUErrorType type, const char* message, void* userdata)
{
    WebGPUContext* context = (WebGPUContext*)userdata;
    context->m_HasValidationError = 1;
    dmLogError("WebGPU uncaptured error (%d): %s", (int)type, message ? message : "");
    if (context->m_BaseContext.m_VerifyGraphicsCalls)
        dmLogFatal("WebGPU validation failed");
}
#endif

static void WebGPUOnDeviceLost(uint32_t device_generation, int reason, const char* message, int message_length)
{
    WebGPUContext* context = g_WebGPUContext;
    if (!context)
    {
        return;
    }

    if (device_generation == context->m_DeviceGeneration)
    {
        context->m_DeviceLost = 1;
    }
    else if (context->m_DeviceRequest && device_generation == context->m_DeviceRequest->m_DeviceGeneration)
    {
        context->m_DeviceRequest->m_DeviceLost = 1;
    }
    else
    {
        return;
    }

    dmLogWarning("WebGPU: Device lost (%d): %.*s", reason, message_length, message);
}

#if defined(DM_GRAPHICS_WEBGPU2)
static void WebGPUDeviceLostCallback(WGPUDevice const*, WGPUDeviceLostReason reason, WGPUStringView message, void* userdata, void*)
{
    // Releasing a device or failing to create it is not a loss to recover from
    if (reason == WGPUDeviceLostReason_CallbackCancelled || reason == WGPUDeviceLostReason_FailedCreation)
    {
        return;
    }

    WebGPUOnDeviceLost((uint32_t)(uintptr_t)userdata, (int)reason, message.data ? message.data : "", message.data ? (int)message.length : 0);
}

#else
static void WebGPUDeviceLostCallback(WGPUDeviceLostReason reason, const char* message, void* userdata)
{
    WebGPUOnDeviceLost((uint32_t)(uintptr_t)userdata, (int)reason, message ? message : "", message ? (int)strlen(message) : 0);
}

#endif

static void WebGPUReleaseDeviceRequest(WebGPUDeviceRequest* request)
{
    if (request->m_Device)
    {
        wgpuDeviceRelease(request->m_Device);
    }

    if (request->m_Adapter)
    {
        wgpuAdapterRelease(request->m_Adapter);
    }

    delete request;
}

#if defined(DM_GRAPHICS_WEBGPU2)
static void WebGPURequestDeviceCallback(WGPURequestDeviceStatus status, WGPUDevice device, WGPUStringView message, void* userdata, void*)
#else
static void WebGPURequestDeviceCallback(WGPURequestDeviceStatus status, WGPUDevice device, const char* message, void* userdata)
#endif
{
    TRACE_CALL;
    WebGPUDeviceRequest* request = (WebGPUDeviceRequest*)userdata;
    if (status == WGPURequestDeviceStatus_Success && device)
    {
        request->m_Device = device;
    }
    else
    {
#if defined(DM_GRAPHICS_WEBGPU2)
        dmLogError("WebGPU: Unable to create device (%d): %.*s", (int)status,
                   message.data ? (int)message.length : 7, message.data ? message.data : "unknown");
#else
        dmLogError("WebGPU: Unable to create device (%d): %s", (int)status, message ? message : "unknown");
#endif
    }

    request->m_Done = 1;
    if (!request->m_Context)
    {
        WebGPUReleaseDeviceRequest(request);
    }
}

#if defined(DM_GRAPHICS_WEBGPU2)
static void WebGPURequestAdapterCallback(WGPURequestAdapterStatus status, WGPUAdapter adapter, WGPUStringView message, void* userdata, void*)
#else
static void WebGPURequestAdapterCallback(WGPURequestAdapterStatus status, WGPUAdapter adapter, const char* message, void* userdata)
#endif
{
    TRACE_CALL;
    WebGPUDeviceRequest* request = (WebGPUDeviceRequest*)userdata;
    if (!request->m_Context)
    {
        if (adapter)
        {
            wgpuAdapterRelease(adapter);
        }

        delete request;
        return;
    }

    if (status != WGPURequestAdapterStatus_Success || !adapter)
    {
#if defined(DM_GRAPHICS_WEBGPU2)
        dmLogError("WebGPU: Unable to create adapter (%d): %.*s", (int)status,
                   message.data ? (int)message.length : 7, message.data ? message.data : "unknown");
#else
        dmLogError("WebGPU: Unable to create adapter (%d): %s", (int)status, message ? message : "unknown");
#endif
        request->m_Done = 1;
        return;
    }

    request->m_Adapter = adapter;

#if defined(DM_GRAPHICS_WEBGPU2)
    WGPURequestDeviceCallbackInfo requestDeviceCallbackInfo = WGPU_REQUEST_DEVICE_CALLBACK_INFO_INIT;
    requestDeviceCallbackInfo.mode                          = WGPUCallbackMode_AllowProcessEvents;
    requestDeviceCallbackInfo.callback                      = WebGPURequestDeviceCallback;
    requestDeviceCallbackInfo.userdata1                     = request;

    WGPUDeviceDescriptor descriptor = WGPU_DEVICE_DESCRIPTOR_INIT;
    descriptor.uncapturedErrorCallbackInfo.callback = WebGPUUncapturedErrorCallback;
    descriptor.uncapturedErrorCallbackInfo.userdata1 = request->m_Context;
#if defined(DM_GRAPHICS_DAWN)
    // Delivered from wgpuInstanceProcessEvents in WebGPUPollContextEvent
    descriptor.deviceLostCallbackInfo.mode = WGPUCallbackMode_AllowProcessEvents;
#else
    descriptor.deviceLostCallbackInfo.mode = WGPUCallbackMode_AllowSpontaneous;
#endif
    descriptor.deviceLostCallbackInfo.callback = WebGPUDeviceLostCallback;
    descriptor.deviceLostCallbackInfo.userdata1 = (void*)(uintptr_t)request->m_DeviceGeneration;
#else
    WGPUDeviceDescriptor descriptor = {};
    descriptor.deviceLostCallback = WebGPUDeviceLostCallback;
    descriptor.deviceLostUserdata = (void*)(uintptr_t)request->m_DeviceGeneration;
#endif
    WGPUFeatureName features[16];
    descriptor.requiredFeatures = features;
    if (wgpuAdapterHasFeature(adapter, WGPUFeatureName_TextureCompressionBC))
    {
        features[descriptor.requiredFeatureCount++] = WGPUFeatureName_TextureCompressionBC;
    }

    if (wgpuAdapterHasFeature(adapter, WGPUFeatureName_TextureCompressionETC2))
    {
        features[descriptor.requiredFeatureCount++] = WGPUFeatureName_TextureCompressionETC2;
    }

    if (wgpuAdapterHasFeature(adapter, WGPUFeatureName_TextureCompressionASTC))
    {
        features[descriptor.requiredFeatureCount++] = WGPUFeatureName_TextureCompressionASTC;
    }

    request->m_Float32Filterable = wgpuAdapterHasFeature(adapter, WGPUFeatureName_Float32Filterable) ? 1 : 0;
    if (request->m_Float32Filterable)
    {
        features[descriptor.requiredFeatureCount++] = WGPUFeatureName_Float32Filterable;
    }

#if defined(DM_GRAPHICS_WEBGPU_WAGYU_USE_DEPTHSTENCIL)
    WGPUWagyuDeviceDescriptor wagyuDescriptor = WGPU_WAGYU_DEVICE_DESCRIPTOR_INIT;
    wagyuDescriptor.wantsIndirectRendering = WGPUOptionalBool_True;
    descriptor.nextInChain = reinterpret_cast<WGPUChainedStruct*>(&wagyuDescriptor);
#endif
#if defined(DM_GRAPHICS_WEBGPU2)
    const WGPUFuture future = wgpuAdapterRequestDevice(adapter, &descriptor, requestDeviceCallbackInfo);
    {
        WGPUFutureWaitInfo waitInfo = { future, 0 };
        WGPUWaitStatus wait_status = wgpuInstanceWaitAny(request->m_Context->m_Instance, 1, &waitInfo, std::numeric_limits<uint64_t>::max());
        assert(waitInfo.completed && waitInfo.future.id == future.id && wait_status == WGPUWaitStatus_Success);
        assert(request->m_Done);
        (void)wait_status;
    }
#else
    wgpuAdapterRequestDevice(adapter, &descriptor, WebGPURequestDeviceCallback, request);
#endif
}

// The v2 API completes the request before returning, v1 completes it later from the browser event loop.
static void WebGPURequestDevice(WebGPUContext* context)
{
    TRACE_CALL;
    WebGPUDeviceRequest* request = new WebGPUDeviceRequest();
    request->m_Context           = context;
    request->m_DeviceGeneration  = ++g_WebGPULastDeviceGeneration;
    context->m_DeviceRequest     = request;

#if defined(DM_GRAPHICS_WEBGPU2)
    WGPURequestAdapterCallbackInfo requestAdapterCallbackInfo = WGPU_REQUEST_ADAPTER_CALLBACK_INFO_INIT;
    requestAdapterCallbackInfo.mode                           = WGPUCallbackMode_WaitAnyOnly;
    requestAdapterCallbackInfo.callback                       = WebGPURequestAdapterCallback;
    requestAdapterCallbackInfo.userdata1                      = request;
    const WGPUFuture future = wgpuInstanceRequestAdapter(context->m_Instance, NULL, requestAdapterCallbackInfo);
    {
        WGPUFutureWaitInfo waitInfo = { future, 0 };
        WGPUWaitStatus status = wgpuInstanceWaitAny(context->m_Instance, 1, &waitInfo, std::numeric_limits<uint64_t>::max());
        assert(waitInfo.completed);
        assert(waitInfo.future.id == future.id);
        assert(status == WGPUWaitStatus_Success);
        assert(request->m_Done);
        (void)status;
    }
#else
    wgpuInstanceRequestAdapter(context->m_Instance, NULL, WebGPURequestAdapterCallback, request);
#endif
}

static void WebGPUSetContextLimits(WebGPUContext* context)
{
    // Populate the shared GraphicsContextLimits from the WebGPU device limits.
    // WebGPU v1 nests fields under `.limits`, WebGPU v2 exposes them directly
    // on `WGPULimits` — DEV_LIMIT() picks the right path.
    {
    #if defined(DM_GRAPHICS_WEBGPU2)
        #define DEV_LIMIT(name) (context->m_DeviceLimits.name)
    #else
        #define DEV_LIMIT(name) (context->m_DeviceLimits.limits.name)
    #endif

        GraphicsContextLimits& limits = context->m_BaseContext.m_Limits;

        limits.m_MaxTextureSize2D                = (uint32_t) DEV_LIMIT(maxTextureDimension2D);
        limits.m_MaxTextureSize3D                = (uint32_t) DEV_LIMIT(maxTextureDimension3D);
        limits.m_MaxTextureSizeCube              = (uint32_t) DEV_LIMIT(maxTextureDimension2D); // cube faces share 2D limit
        limits.m_MaxTextureArrayLayers           = (uint32_t) DEV_LIMIT(maxTextureArrayLayers);

        // TODO(webgpu): m_MaxFramebufferWidth/Height — WebGPU has no direct
        //               framebuffer size limit; falling back to max 2D dim.
        limits.m_MaxFramebufferWidth             = (uint32_t) DEV_LIMIT(maxTextureDimension2D);
        limits.m_MaxFramebufferHeight            = (uint32_t) DEV_LIMIT(maxTextureDimension2D);
        limits.m_MaxColorAttachments             = (uint32_t) DEV_LIMIT(maxColorAttachments);

        limits.m_MaxSamplersPerStage             = (uint32_t) DEV_LIMIT(maxSamplersPerShaderStage);
        limits.m_MaxTexturesPerStage             = (uint32_t) DEV_LIMIT(maxSampledTexturesPerShaderStage);
        limits.m_MaxStorageBuffersPerStage       = (uint32_t) DEV_LIMIT(maxStorageBuffersPerShaderStage);
        limits.m_MaxVertexAttributes             = (uint32_t) DEV_LIMIT(maxVertexAttributes);
        limits.m_MaxVertexBuffers                = (uint32_t) DEV_LIMIT(maxVertexBuffers);

        limits.m_MaxComputeWorkgroupSizeX        = (uint32_t) DEV_LIMIT(maxComputeWorkgroupSizeX);
        limits.m_MaxComputeWorkgroupSizeY        = (uint32_t) DEV_LIMIT(maxComputeWorkgroupSizeY);
        limits.m_MaxComputeWorkgroupSizeZ        = (uint32_t) DEV_LIMIT(maxComputeWorkgroupSizeZ);
        limits.m_MaxComputeWorkgroupInvocations  = (uint32_t) DEV_LIMIT(maxComputeInvocationsPerWorkgroup);
        limits.m_MaxComputeSharedMemorySize      = (uint32_t) DEV_LIMIT(maxComputeWorkgroupStorageSize);

        limits.m_MaxUniformBufferRange           = (uint64_t) DEV_LIMIT(maxUniformBufferBindingSize);
        limits.m_MaxStorageBufferRange           = (uint64_t) DEV_LIMIT(maxStorageBufferBindingSize);

    #undef DEV_LIMIT
    }

    // WebGPU has no runtime-queryable API version; use 1.0 (core spec).
    context->m_BaseContext.m_AdapterVersionMajor = 1;
    context->m_BaseContext.m_AdapterVersionMinor = 0;
}

static void WebGPUSetTextureFormatSupport(WebGPUContext* context)
{
    context->m_BaseContext.m_TextureFormatSupport = 0;
    context->m_BaseContext.m_ContextFeatureSupport &= ~(1 << CONTEXT_FEATURE_BC_ARRAY_TEXTURES);
    context->m_BaseContext.m_TextureFormatSupport |= 1ULL << TEXTURE_FORMAT_RGB; // Transcoded
    context->m_BaseContext.m_TextureFormatSupport |= 1ULL << TEXTURE_FORMAT_RGBA;
    context->m_BaseContext.m_TextureFormatSupport |= 1ULL << TEXTURE_FORMAT_RGBA16F;
    context->m_BaseContext.m_TextureFormatSupport |= 1ULL << TEXTURE_FORMAT_RGBA32F;
    context->m_BaseContext.m_TextureFormatSupport |= 1ULL << TEXTURE_FORMAT_R16F;
    context->m_BaseContext.m_TextureFormatSupport |= 1ULL << TEXTURE_FORMAT_RG16F;
    context->m_BaseContext.m_TextureFormatSupport |= 1ULL << TEXTURE_FORMAT_R32F;
    context->m_BaseContext.m_TextureFormatSupport |= 1ULL << TEXTURE_FORMAT_RG32F;
    context->m_BaseContext.m_TextureFormatSupport |= 1ULL << TEXTURE_FORMAT_RGBA32UI;
    context->m_BaseContext.m_TextureFormatSupport |= 1ULL << TEXTURE_FORMAT_R32UI;
    context->m_BaseContext.m_TextureFormatSupport |= 1ULL << TEXTURE_FORMAT_RGBA_16BPP;
    context->m_BaseContext.m_TextureFormatSupport |= 1ULL << TEXTURE_FORMAT_LUMINANCE;
    context->m_BaseContext.m_TextureFormatSupport |= 1ULL << TEXTURE_FORMAT_LUMINANCE_ALPHA;
    if (wgpuAdapterHasFeature(context->m_Adapter, WGPUFeatureName_TextureCompressionASTC))
    {
        context->m_BaseContext.m_TextureFormatSupport |= 1ULL << TEXTURE_FORMAT_RGBA_ASTC_4X4;
        context->m_BaseContext.m_TextureFormatSupport |= 1ULL << TEXTURE_FORMAT_RGBA_ASTC_5X4;
        context->m_BaseContext.m_TextureFormatSupport |= 1ULL << TEXTURE_FORMAT_RGBA_ASTC_5X5;
        context->m_BaseContext.m_TextureFormatSupport |= 1ULL << TEXTURE_FORMAT_RGBA_ASTC_6X5;
        context->m_BaseContext.m_TextureFormatSupport |= 1ULL << TEXTURE_FORMAT_RGBA_ASTC_6X6;
        context->m_BaseContext.m_TextureFormatSupport |= 1ULL << TEXTURE_FORMAT_RGBA_ASTC_8X5;
        context->m_BaseContext.m_TextureFormatSupport |= 1ULL << TEXTURE_FORMAT_RGBA_ASTC_8X6;
        context->m_BaseContext.m_TextureFormatSupport |= 1ULL << TEXTURE_FORMAT_RGBA_ASTC_8X8;
        context->m_BaseContext.m_TextureFormatSupport |= 1ULL << TEXTURE_FORMAT_RGBA_ASTC_10X5;
        context->m_BaseContext.m_TextureFormatSupport |= 1ULL << TEXTURE_FORMAT_RGBA_ASTC_10X6;
        context->m_BaseContext.m_TextureFormatSupport |= 1ULL << TEXTURE_FORMAT_RGBA_ASTC_10X8;
        context->m_BaseContext.m_TextureFormatSupport |= 1ULL << TEXTURE_FORMAT_RGBA_ASTC_10X10;
        context->m_BaseContext.m_TextureFormatSupport |= 1ULL << TEXTURE_FORMAT_RGBA_ASTC_12X10;
        context->m_BaseContext.m_TextureFormatSupport |= 1ULL << TEXTURE_FORMAT_RGBA_ASTC_12X12;
    }
    if (wgpuAdapterHasFeature(context->m_Adapter, WGPUFeatureName_TextureCompressionBC))
    {
        context->m_BaseContext.m_TextureFormatSupport |= 1ULL << TEXTURE_FORMAT_RGB_BC1;
        context->m_BaseContext.m_TextureFormatSupport |= 1ULL << TEXTURE_FORMAT_RGBA_BC3;
        context->m_BaseContext.m_TextureFormatSupport |= 1ULL << TEXTURE_FORMAT_RGBA_BC7;
        context->m_BaseContext.m_TextureFormatSupport |= 1ULL << TEXTURE_FORMAT_R_BC4;
        context->m_BaseContext.m_TextureFormatSupport |= 1ULL << TEXTURE_FORMAT_RG_BC5;
        // WebGPU (unlike WebGL2) allows BC formats on array/3D targets.
        SetContextFeatureSupported(&context->m_BaseContext, CONTEXT_FEATURE_BC_ARRAY_TEXTURES);
    }
    if (wgpuAdapterHasFeature(context->m_Adapter, WGPUFeatureName_TextureCompressionETC2))
    {
        // ETC1 payloads decode identically under ETC2, so an ETC2 capable adapter can consume
        // them as-is (uploaded with the ETC2RGB8Unorm format, see WebGPUFormatFromTextureFormat).
        // The OpenGL/Vulkan/Metal adapters key ETC1 support off ETC2 capability in the same way.
        // Without this, adapters without BC support (typically mobile) have no compressed option
        // at all for RGB content and fall back to uncompressed RGB.
        // R_ETC2/RG_ETC2 are deliberately left out: they have neither a format mapping here nor
        // an entry in GetTextureFormatCompressedBlockSize().
        context->m_BaseContext.m_TextureFormatSupport |= 1ULL << TEXTURE_FORMAT_RGB_ETC1;
        context->m_BaseContext.m_TextureFormatSupport |= 1ULL << TEXTURE_FORMAT_RGBA_ETC2;
    }
}

static void WebGPUSetDevice(WebGPUContext* context, WebGPUDeviceRequest* request)
{
    context->m_Adapter           = request->m_Adapter;
    context->m_Device            = request->m_Device;
    context->m_DeviceGeneration  = request->m_DeviceGeneration;
    context->m_Float32Filterable = request->m_Float32Filterable;
    request->m_Adapter           = NULL;
    request->m_Device            = NULL;
#if !defined(DM_GRAPHICS_WEBGPU2)
    wgpuDeviceSetUncapturedErrorCallback(context->m_Device, WebGPUUncapturedErrorCallback, context);
#endif
    wgpuAdapterGetLimits(context->m_Adapter, &context->m_AdapterLimits);
    wgpuDeviceGetLimits(context->m_Device, &context->m_DeviceLimits);
    context->m_Queue = wgpuDeviceGetQueue(context->m_Device);
    WebGPUSetContextLimits(context);
    WebGPUSetTextureFormatSupport(context);
}

static bool WebGPUCreateSurface(WebGPUContext* context)
{
    bool surface_initialized = false;
#if defined(DM_GRAPHICS_DAWN) && defined(DM_PLATFORM_MACOS)
    context->m_Surface = WebGPUCreateSurfaceMacOS(context);
#else
    {
#if defined(DM_GRAPHICS_WEBGPU2)
        WGPUSurfaceDescriptor surface_desc = WGPU_SURFACE_DESCRIPTOR_INIT;
#if defined(__EMSCRIPTEN__)
        WGPUEmscriptenSurfaceSourceCanvasHTMLSelector selector = WGPU_EMSCRIPTEN_SURFACE_SOURCE_CANVAS_HTML_SELECTOR_INIT;
        selector.selector.data                                 = "#canvas";
        selector.selector.length                               = 7;
        surface_desc.nextInChain                               = (WGPUChainedStruct*)&selector;
#endif
#else
        WGPUSurfaceDescriptor surface_desc = {};
#if defined(__EMSCRIPTEN__)
        WGPUSurfaceDescriptorFromCanvasHTMLSelector selector = { { surface_desc.nextInChain, WGPUSType_SurfaceDescriptorFromCanvasHTMLSelector }, "#canvas" };
        surface_desc.nextInChain                             = (WGPUChainedStruct*)&selector;
#endif
#endif
        context->m_Surface = wgpuInstanceCreateSurface(context->m_Instance, &surface_desc);
    }
#endif

    if (!context->m_Surface)
    {
        dmLogError("WebGPU: Unable to create surface");
    }

#if defined(DM_GRAPHICS_WEBGPU2)
    else
    {
        WGPUSurfaceCapabilities capabilities = WGPU_SURFACE_CAPABILITIES_INIT;
        const WGPUStatus capabilities_status = wgpuSurfaceGetCapabilities(context->m_Surface, context->m_Adapter, &capabilities);
        if (capabilities_status == WGPUStatus_Success && capabilities.formatCount > 0 && capabilities.formats)
        {
            context->m_Format = capabilities.formats[0];
            surface_initialized = context->m_Format != WGPUTextureFormat_Undefined;
#if defined(DM_GRAPHICS_DAWN)
            for (size_t i = 0; i < capabilities.presentModeCount; ++i)
            {
                if (capabilities.presentModes[i] == WGPUPresentMode_Immediate)
                {
                    context->m_ImmediatePresentModeSupported = 1;
                }
            }

#endif
        }

        wgpuSurfaceCapabilitiesFreeMembers(capabilities);
        if (!surface_initialized)
        {
            dmLogError("WebGPU: Unable to query a supported surface format");
        }
    }
#else
    else
    {
        context->m_Format = wgpuSurfaceGetPreferredFormat(context->m_Surface, context->m_Adapter);
        surface_initialized = context->m_Format != WGPUTextureFormat_Undefined;
        if (!surface_initialized)
        {
            dmLogError("WebGPU: Unable to query a supported surface format");
        }
    }
#endif
    return surface_initialized;
}

static WGPUBuffer WebGPUCreateBuffer(WebGPUContext* context, const WGPUBufferDescriptor& desc, MemoryType type)
{
    WGPUBuffer buffer = wgpuDeviceCreateBuffer(context->m_Device, &desc);
    if (buffer)
    {
        context->m_BaseContext.m_Memory.Add(type, desc.size);
    }

    return buffer;
}

static void WebGPUReleaseBuffer(WGPUBuffer buffer, MemoryType type, uint64_t size)
{
    if (buffer)
    {
        g_WebGPUContext->m_BaseContext.m_Memory.Add(type, -(int64_t) size);
    }

    wgpuBufferRelease(buffer);
}

static void WebGPUDestroyTexture(WebGPUTexture* texture)
{
    if (texture->m_RenderTargetView)
        wgpuTextureViewRelease(texture->m_RenderTargetView);
    if (texture->m_Texture)
    {
        WebGPUReleaseTextureStorage(texture);
    }

    if (texture->m_TextureView)
        wgpuTextureViewRelease(texture->m_TextureView);
    delete texture;
}

static void WebGPUCreateDefaultTextures(WebGPUContext* context)
{
    // Create default dummy texture(s)
    TextureCreationParams default_texture_creation_params;
    default_texture_creation_params.m_Width          = 1;
    default_texture_creation_params.m_Height         = 1;
    default_texture_creation_params.m_Depth          = 1;
    default_texture_creation_params.m_UsageHintBits  = TEXTURE_USAGE_FLAG_SAMPLE;
    default_texture_creation_params.m_OriginalWidth  = default_texture_creation_params.m_Width;
    default_texture_creation_params.m_OriginalHeight = default_texture_creation_params.m_Height;

    const uint8_t default_texture_data[4 * 6] = {}; // RGBA * 6 (for cubemap)

    TextureParams default_texture_params;
    default_texture_params.m_Width  = 1;
    default_texture_params.m_Height = 1;
    default_texture_params.m_Depth  = 1;
    default_texture_params.m_Data   = default_texture_data;
    default_texture_params.m_Format = TEXTURE_FORMAT_RGBA;
    // A nearest sampler is valid for both filtering and non-filtering sampler bindings
    default_texture_params.m_MinFilter = TEXTURE_FILTER_NEAREST;
    default_texture_params.m_MagFilter = TEXTURE_FILTER_NEAREST;

    context->m_DefaultTexture2D = WebGPUNewTextureInternal(default_texture_creation_params);
    WebGPUSetTextureInternal(context->m_DefaultTexture2D, default_texture_params);

    default_texture_params.m_Format            = TEXTURE_FORMAT_RGBA32UI;
    context->m_DefaultTexture2D32UI            = WebGPUNewTextureInternal(default_texture_creation_params);
    WebGPUSetTextureInternal(context->m_DefaultTexture2D32UI, default_texture_params);

    default_texture_creation_params.m_Type      = TEXTURE_TYPE_2D_ARRAY;
    context->m_DefaultTexture2DArray            = WebGPUNewTextureInternal(default_texture_creation_params);
    default_texture_params.m_Format             = TEXTURE_FORMAT_RGBA;
    WebGPUSetTextureInternal(context->m_DefaultTexture2DArray, default_texture_params);

    // The format of the storage texture binding layouts
    default_texture_creation_params.m_Type          = TEXTURE_TYPE_IMAGE_2D;
    default_texture_creation_params.m_UsageHintBits = TEXTURE_USAGE_FLAG_STORAGE | TEXTURE_USAGE_FLAG_SAMPLE;
    context->m_DefaultStorageImage2D                = WebGPUNewTextureInternal(default_texture_creation_params);
    default_texture_params.m_Format                 = TEXTURE_FORMAT_RGBA32F;
    WebGPUSetTextureInternal(context->m_DefaultStorageImage2D, default_texture_params);
    default_texture_params.m_Format                 = TEXTURE_FORMAT_RGBA;

    default_texture_creation_params.m_Type          = TEXTURE_TYPE_CUBE_MAP;
    default_texture_creation_params.m_Depth         = 6;
    default_texture_creation_params.m_UsageHintBits = TEXTURE_USAGE_FLAG_SAMPLE;
    context->m_DefaultTextureCubeMap                = WebGPUNewTextureInternal(default_texture_creation_params);
    WebGPUSetTextureInternal(context->m_DefaultTextureCubeMap, default_texture_params);
}

static void WebGPUDestroyDefaultTextures(WebGPUContext* context)
{
    WebGPUTexture** textures[] = {
        &context->m_DefaultTexture2D,
        &context->m_DefaultTexture2DArray,
        &context->m_DefaultTextureCubeMap,
        &context->m_DefaultTexture2D32UI,
        &context->m_DefaultStorageImage2D,
    };
    for (uint32_t i = 0; i < DM_ARRAY_SIZE(textures); ++i)
    {
        if (*textures[i])
        {
            WebGPUDestroyTexture(*textures[i]);
            *textures[i] = NULL;
        }
    }
}

static void WebGPUReleaseScratchUniformBuffers(WebGPUContext* context)
{
    while (!context->m_CurrentScratchUniforms.m_Allocs.Empty())
    {
        WebGPUScratchUniformBuffer::Alloc* alloc = context->m_CurrentScratchUniforms.m_Allocs.Back();
        context->m_CurrentScratchUniforms.m_Allocs.Pop();
        if (alloc->m_Buffer)
        {
            WebGPUReleaseBuffer(alloc->m_Buffer, MEMORY_TYPE_UNIFORM_BUFFER, alloc->m_Size);
            alloc->m_Size = alloc->m_Used = 0;
            alloc->m_Buffer = NULL;
        }

        delete alloc;
    }

    context->m_CurrentScratchUniforms.m_Alloc = 0;
}

static bool InitializeWebGPUContext(WebGPUContext* context, const ContextParams& params)
{
    TRACE_CALL;
    context->m_BaseContext.m_Window = params.m_Window;
    context->m_BaseContext.m_DisableDepthStencil = params.m_DisableDepthStencil;
    assert(dmPlatform::GetWindowStateParam(context->m_BaseContext.m_Window, WINDOW_STATE_OPENED));
    context->m_BaseContext.m_Width  = params.m_Width;
    context->m_BaseContext.m_Height = params.m_Height;
    context->m_BaseContext.m_PrintDeviceInfo = params.m_PrintDeviceInfo;
    context->m_BaseContext.m_VerifyGraphicsCalls = params.m_VerifyGraphicsCalls;
    context->m_CurrentScratchUniforms.m_Allocs.SetCapacity(32);

    context->m_CurrentPipelineState = GetDefaultPipelineState();
    context->m_PresentMode = WGPUPresentMode_Fifo;

    SetContextFeatureSupported(&context->m_BaseContext, CONTEXT_FEATURE_MULTI_TARGET_RENDERING);
    SetContextFeatureSupported(&context->m_BaseContext, CONTEXT_FEATURE_TEXTURE_ARRAY);
    SetContextFeatureSupported(&context->m_BaseContext, CONTEXT_FEATURE_COMPUTE_SHADER);
    SetContextFeatureSupported(&context->m_BaseContext, CONTEXT_FEATURE_STORAGE_BUFFER);
    SetContextFeatureSupported(&context->m_BaseContext, CONTEXT_FEATURE_UNIFORM_BUFFER);
    SetContextFeatureSupported(&context->m_BaseContext, CONTEXT_FEATURE_INDIRECT_DRAW);
    SetContextFeatureSupported(&context->m_BaseContext, CONTEXT_FEATURE_INSTANCING);
    SetContextFeatureSupported(&context->m_BaseContext, CONTEXT_FEATURE_BLEND_EQUATION_MIN_MAX);

#if defined (DM_GRAPHICS_WEBGPU2)
    const uint32_t webgpu_version = 2;
#else
    const uint32_t webgpu_version = 1;
#endif

    dmLogInfo("WebGPU v%d", webgpu_version);

#if defined(DM_GRAPHICS_DAWN)
    WGPUInstanceDescriptor instance_descriptor = WGPU_INSTANCE_DESCRIPTOR_INIT;

    WGPUInstanceFeatureName features[] = { WGPUInstanceFeatureName_TimedWaitAny };
    instance_descriptor.requiredFeatures = features;
    instance_descriptor.requiredFeatureCount = 1;

    context->m_Instance = wgpuCreateInstance(&instance_descriptor);
#else
    context->m_Instance = wgpuCreateInstance(0);
#endif

    if (!context->m_Instance)
    {
        dmLogError("Failed to create instance!");
        return false;
    }

    WebGPURequestDevice(context);
#if !defined(DM_GRAPHICS_WEBGPU2) && defined(__EMSCRIPTEN__)
    while (!context->m_DeviceRequest->m_Done)
    {
        emscripten_sleep(100);
    }

#endif
    WebGPUDeviceRequest* request = context->m_DeviceRequest;
    context->m_DeviceRequest = NULL;
    if (!request->m_Done)
    {
        request->m_Context = NULL;
        return false;
    }

    // Every asynchronous initialization stage may fail independently. Do not
    // initialize backend state unless the adapter, device, queue, and complete
    // presentation path are all valid.
    if (!request->m_Device || request->m_DeviceLost)
    {
        WebGPUReleaseDeviceRequest(request);
        return false;
    }

    WebGPUSetDevice(context, request);
    delete request;
    if (!context->m_Queue || !WebGPUCreateSurface(context))
    {
        return false;
    }

#if defined(__EMSCRIPTEN__)
    dmPlatform::PollEvents(context->m_BaseContext.m_Window);
#endif
    // Emscripten applies these dimensions to the canvas, so preserve an initially invalid surface.
    uint32_t width = dmPlatform::GetWindowWidth(context->m_BaseContext.m_Window);
    uint32_t height = dmPlatform::GetWindowHeight(context->m_BaseContext.m_Window);
    if (width != 0 && height != 0)
    {
        WebGPUConfigure(context, width, height);
    }

    dmLogInfo("WebGPU: Created device");

    context->m_SamplerCache.SetCapacity(32, 64);
    context->m_BindGroupCache.SetCapacity(64);
    context->m_BindGroupPool->SetCapacity(64);
    context->m_RenderPipelineCache.SetCapacity(32, 64);
    context->m_ComputePipelineCache.SetCapacity(32, 64);
    SetSwapInterval((HContext) context, params.m_SwapInterval);

    context->m_BaseContext.m_DefaultTextureMinFilter = params.m_DefaultTextureMinFilter;
    if (context->m_BaseContext.m_DefaultTextureMinFilter == TEXTURE_FILTER_DEFAULT)
    {
        context->m_BaseContext.m_DefaultTextureMinFilter = TEXTURE_FILTER_LINEAR;
    }

    context->m_BaseContext.m_DefaultTextureMagFilter = params.m_DefaultTextureMagFilter;
    if (context->m_BaseContext.m_DefaultTextureMagFilter == TEXTURE_FILTER_DEFAULT)
    {
        context->m_BaseContext.m_DefaultTextureMagFilter = TEXTURE_FILTER_LINEAR;
    }

    WebGPUCreateDefaultTextures(context);
    return true;
}

static void WebGPUDetachStencilClearPipelineRequest(WebGPUContext* context)
{
    // The callback can outlive the context. Detach the context so completion
    // can release a late pipeline and delete the request safely.
    if (context->m_StencilClearPipelineRequest)
    {
        context->m_StencilClearPipelineRequest->m_Context = 0;
        context->m_StencilClearPipelineRequest = 0;
    }
}

static void WebGPUReleaseReadback(WebGPUAsyncBufferReadback* request)
{
    if (dmAtomicDecrement32(&request->m_References) == 1)
    {
        wgpuBufferRelease(request->m_Buffer);
        delete request;
    }
}

// A resize can discard the entire encoder. Only copies in a submitted
// encoder can be mapped, even if a later frame submits successfully.
static void WebGPUFinishPendingReadbacks(WebGPUContext* context, bool submitted)
{
    while (context->m_PendingReadbacks)
    {
        WebGPUAsyncBufferReadback* request = context->m_PendingReadbacks;
        context->m_PendingReadbacks = request->m_Next;
        request->m_Submitted = submitted;
        if (!submitted)
        {
            dmAtomicStore32(&request->m_Status, BUFFER_READBACK_FAILED);
        }
        WebGPUReleaseReadback(request);
    }
}

static void WebGPUDestroyContext(WebGPUContext* context)
{
    TRACE_CALL;
    WebGPUFinishPendingReadbacks(context, false);
    WebGPUDetachStencilClearPipelineRequest(context);
    WebGPUInvalidateBindGroups(context);
    delete context->m_BindGroupPool;
    context->m_BindGroupPool = NULL;
    WebGPUDestroyDefaultTextures(context);
    WebGPUReleaseScratchUniformBuffers(context);
    for (uint32_t i = 0; i < MAX_VERTEX_BUFFERS; ++i)
    {
        context->m_VertexDeclarationStreams[i].SetCapacity(0);
    }

    if (WebGPUDeviceRequest* request = context->m_DeviceRequest)
    {
        context->m_DeviceRequest = NULL;
        if (request->m_Done)
        {
            WebGPUReleaseDeviceRequest(request);
        }
        else
        {
            request->m_Context = NULL;
        }
    }

    if (context->m_Surface)
        wgpuSurfaceRelease(context->m_Surface);
    if (context->m_Adapter)
        wgpuAdapterRelease(context->m_Adapter);
    if (context->m_Queue)
        wgpuQueueRelease(context->m_Queue);
    if (context->m_Device)
        wgpuDeviceRelease(context->m_Device);
    if (context->m_Instance)
        wgpuInstanceRelease(context->m_Instance);
}

static HContext WebGPUNewContext(const ContextParams& params)
{
#if defined(DM_GRAPHICS_WEBGPU_WAGYU)
    // Making sure we're keeping track of the webgpu.h verssions
    DM_STATIC_ASSERT(WGPUTextureFormat_RG16Snorm == 0x12, Invalid_webgpu_header);
#endif

    TRACE_CALL;
    if (!g_WebGPUContext)
    {
        g_WebGPUContext = (WebGPUContext*)malloc(sizeof(WebGPUContext));
        memset(g_WebGPUContext, 0, sizeof(*g_WebGPUContext));
        g_WebGPUContext->m_BaseContext.m_Memory.Initialize();
        g_WebGPUContext->m_BindGroupPool = new dmObjectPool<WebGPUBindGroup>();
        if (InitializeWebGPUContext(g_WebGPUContext, params))
            return (HContext) g_WebGPUContext;
        DeleteContext((HContext) g_WebGPUContext);
    }
    return NULL;
}

static bool WebGPUIsSupported()
{
#ifdef __EMSCRIPTEN__

    TRACE_CALL;
    return MAIN_THREAD_EM_ASM_INT({
        if (typeof window !== 'undefined' && typeof document !== 'undefined') {
            return Module.hasWebGPUSupport() ? 1 : 0;
        }
        // if running outside of the browser - return true by default
        return 1;
    }) == 1;
#else
    return true;
#endif
}

static HContext WebGPUGetContext()
{
    TRACE_CALL;
    return (HContext) g_WebGPUContext;
}

static void WebGPUFinalize()
{
}

static void WebGPUDeleteContext(HContext _context)
{
    TRACE_CALL;
    WebGPUContext* context = (WebGPUContext*)_context;
    assert(g_WebGPUContext == context);
    if (context)
    {
        WebGPUDestroyContext(context);
        free(context);
        g_WebGPUContext = NULL;
    }
}

static void WebGPURunApplicationLoop(void* user_data, WindowStepMethod step_method, WindowIsRunning is_running)
{
    TRACE_CALL;
#ifdef __EMSCRIPTEN__
    while (0 != is_running(user_data))
    {
        // N.B. Beyond the first test, the above statement is essentially formal since set_main_loop will throw an exception.
        emscripten_set_main_loop_arg(step_method, user_data, 0, 1);
    }
#else
    while (0 != is_running(user_data))
    {
        step_method(user_data);
    }
#endif
}

static HWindow WebGPUGetWindow(HContext _context)
{
    TRACE_CALL;
    WebGPUContext* context = (WebGPUContext*)_context;
    return context->m_BaseContext.m_Window;
}

static uint32_t WebGPUGetDisplayDpi(HContext context)
{
    TRACE_CALL;
    assert(context);
    return 0;
}

static void WebGPUSetWindowSize(HContext _context, uint32_t width, uint32_t height)
{
    TRACE_CALL;
    assert(_context);
    WebGPUContext* context = (WebGPUContext*)_context;
    if (dmPlatform::GetWindowStateParam(context->m_BaseContext.m_Window, WINDOW_STATE_OPENED))
    {
        context->m_BaseContext.m_Width  = width;
        context->m_BaseContext.m_Height = height;
        dmPlatform::SetWindowSize(context->m_BaseContext.m_Window, width, height);
    }
}

static void WebGPUResizeWindow(HContext _context, uint32_t width, uint32_t height)
{
    TRACE_CALL;
    assert(_context);
    WebGPUContext* context = (WebGPUContext*)_context;
    if (dmPlatform::GetWindowStateParam(context->m_BaseContext.m_Window, WINDOW_STATE_OPENED))
    {
        dmPlatform::SetWindowSize(context->m_BaseContext.m_Window, width, height);
        WebGPUConfigure(context, width, height);
    }
}

static void WebGPUCreateCommandEncoder(WebGPUContext* context)
{
    if (!context->m_CommandEncoder)
    {
        context->m_CommandEncoder = wgpuDeviceCreateCommandEncoder(context->m_Device, NULL);
    }
}

static void WebGPUEndRenderPass(WebGPUContext* context);

static void WebGPUEndComputePass(WebGPUContext* context)
{
    TRACE_CALL;
    if (context->m_CurrentComputePass.m_Encoder)
    {
        wgpuComputePassEncoderEnd(context->m_CurrentComputePass.m_Encoder);
        wgpuComputePassEncoderRelease(context->m_CurrentComputePass.m_Encoder);
        memset(&context->m_CurrentComputePass, 0, sizeof(context->m_CurrentComputePass));
    }
}

static bool WebGPUIsFrameValid(WebGPUContext* context)
{
    HWindow window = context->m_BaseContext.m_Window;
    return context->m_WindowResizeGeneration == dmPlatform::GetWindowResizeGeneration(window) &&
           dmPlatform::GetWindowWidth(window) != 0 && dmPlatform::GetWindowHeight(window) != 0;
}

static bool WebGPUSubmitCommandEncoder(WebGPUContext* context)
{
    TRACE_CALL;
#if defined(__EMSCRIPTEN__)
    dmPlatform::PollEvents(context->m_BaseContext.m_Window);
#endif
    if (context->m_CommandEncoder)
    {
        WebGPUEndComputePass(context);
        WebGPUEndRenderPass(context);

        const bool submit = !context->m_FrameBegun || WebGPUIsFrameValid(context);
        if (submit)
        {
            const WGPUCommandBuffer buffer = wgpuCommandEncoderFinish(context->m_CommandEncoder, NULL);
            wgpuQueueSubmit(context->m_Queue, 1, &buffer);
            wgpuCommandBufferRelease(buffer);
            context->m_LastSubmittedRenderPass = context->m_RenderPasses;
        }

        WebGPUFinishPendingReadbacks(context, submit);
        wgpuCommandEncoderRelease(context->m_CommandEncoder);
        context->m_CommandEncoder = NULL;
        return submit;
    }

    return false;
}

static void WebGPUBeginComputePass(WebGPUContext* context)
{
    TRACE_CALL;
    if (!context->m_CurrentComputePass.m_Encoder)
    {
        WebGPUEndRenderPass(context);
        WebGPUCreateCommandEncoder(context);
#if defined(DM_GRAPHICS_WEBGPU2)
        WGPUComputePassDescriptor desc          = WGPU_COMPUTE_PASS_DESCRIPTOR_INIT;
#else
        WGPUComputePassDescriptor desc          = {};
#endif
        context->m_CurrentComputePass.m_Encoder = wgpuCommandEncoderBeginComputePass(context->m_CommandEncoder, &desc);
    }
}

static void RenderPassEnd(WebGPUContext* context)
{
    if (context->m_CurrentRenderPass.m_Encoder)
    {
        wgpuRenderPassEncoderEnd(context->m_CurrentRenderPass.m_Encoder);
        wgpuRenderPassEncoderRelease(context->m_CurrentRenderPass.m_Encoder);
    }
    context->m_CurrentRenderPass.m_Encoder = 0;
}

static void WebGPUEndRenderPass(WebGPUContext* context)
{
    if (context->m_CurrentRenderPass.m_Encoder)
    {
        TRACE_CALL;
        assert(context->m_CurrentRenderPass.m_Target);
        RenderPassEnd(context);
        memset(&context->m_CurrentRenderPass, 0, sizeof(context->m_CurrentRenderPass));
    }
}

static WGPURenderPassEncoder RenderPassBegin(WebGPUContext* context, uint32_t clear_flags, const float* clear_color, const float* clear_depth, const uint32_t* clear_stencil)
{
#if defined(DM_GRAPHICS_WEBGPU2)
    WGPURenderPassDescriptor desc = WGPU_RENDER_PASS_DESCRIPTOR_INIT;
#else
    WGPURenderPassDescriptor desc = {};
#endif

    // color
    WGPURenderPassColorAttachment colorAttachments[MAX_BUFFER_COLOR_ATTACHMENTS];
    for (int i = 0; i < context->m_CurrentRenderPass.m_Target->m_Base.m_ColorAttachmentCount; ++i)
    {
#if defined(DM_GRAPHICS_WEBGPU2)
        colorAttachments[i]            = WGPU_RENDER_PASS_COLOR_ATTACHMENT_INIT;
#else
        colorAttachments[i]            = {};
#endif
        colorAttachments[i].depthSlice = WGPU_DEPTH_SLICE_UNDEFINED;
        {
            WebGPURenderTarget* rt = context->m_CurrentRenderPass.m_Target;
            WebGPUTexture* texture = GetAssetFromContainer<WebGPUTexture>(g_WebGPUContext->m_BaseContext.m_AssetHandleContainer, rt->m_TextureColor[i]);
            colorAttachments[i].view = rt->m_Base.m_TextureType == TEXTURE_TYPE_CUBE_MAP
                ? rt->m_CubeMapColorViews[rt->m_Base.m_CubeMapFace][i]
                : texture->m_TextureView;
        }
        if (context->m_CurrentRenderPass.m_Target->m_TextureResolve[i])
        {
            WebGPUTexture* texture            = GetAssetFromContainer<WebGPUTexture>(g_WebGPUContext->m_BaseContext.m_AssetHandleContainer, context->m_CurrentRenderPass.m_Target->m_TextureResolve[i]);
            colorAttachments[i].resolveTarget = texture->m_TextureView;
        }
        const BufferType color_buffer_type = context->m_CurrentRenderPass.m_Target->m_ColorBufferTypes[i];
        // A resolve target does not make the multisampled attachment
        // disposable. Rendering can return to this target later in the frame,
        // in which case LOAD must restore the previous samples before resolving
        // again.
        // Store/discard hints apply to a logical target activation. SSBO
        // dependencies can end this native pass early, so retain attachments
        // until the next activation applies its load operation.
        colorAttachments[i].storeOp = WGPUStoreOp_Store;

        const bool explicit_clear = clear_flags != 0;
        const bool initialize_opaque_surface = i == 0 &&
            context->m_InitializeOpaqueSurface &&
            context->m_CurrentRenderPass.m_Target == context->m_MainRenderTarget;
        if (explicit_clear && (clear_flags & color_buffer_type))
        {
            colorAttachments[i].loadOp       = WGPULoadOp_Clear;
            colorAttachments[i].clearValue.r = clear_color[0];
            colorAttachments[i].clearValue.g = clear_color[1];
            colorAttachments[i].clearValue.b = clear_color[2];
            colorAttachments[i].clearValue.a = clear_color[3];
        }
        else if (initialize_opaque_surface)
        {
            // WebGL alpha:false exposes an RGB default framebuffer, so its
            // destination alpha behaves as one. Initialize the newly acquired
            // WebGPU surface accordingly before render pipelines mask alpha
            // writes. This also covers scripts that omit a color clear or only
            // clear depth/stencil at the start of the frame.
            colorAttachments[i].loadOp       = WGPULoadOp_Clear;
            colorAttachments[i].clearValue.r = 0.0;
            colorAttachments[i].clearValue.g = 0.0;
            colorAttachments[i].clearValue.b = 0.0;
            colorAttachments[i].clearValue.a = 1.0;
        }
        else if (explicit_clear)
        {
            // Clear() is an immediate operation. Preserve every attachment
            // that was not selected, independently of its pass load policy.
            colorAttachments[i].loadOp = WGPULoadOp_Load;
        }
        else if (!context->m_ApplyRenderTargetLoadOps)
        {
            // A command submission or compute pass can split one logical
            // render-target activation into multiple native render passes.
            // Preserve the attachments when that pass is resumed instead of
            // applying its initial load operation again.
            colorAttachments[i].loadOp = WGPULoadOp_Load;
        }
        else
        {
            switch (context->m_CurrentRenderPass.m_Target->m_ColorBufferLoadOps[i])
            {
            case ATTACHMENT_OP_DONT_CARE:
                // WebGPU has no discard load op. Clearing discards the prior
                // contents without relying on an invalid/undefined enum.
                colorAttachments[i].loadOp       = WGPULoadOp_Clear;
                colorAttachments[i].clearValue.r = context->m_CurrentRenderPass.m_Target->m_ColorBufferClearValue[i][0];
                colorAttachments[i].clearValue.g = context->m_CurrentRenderPass.m_Target->m_ColorBufferClearValue[i][1];
                colorAttachments[i].clearValue.b = context->m_CurrentRenderPass.m_Target->m_ColorBufferClearValue[i][2];
                colorAttachments[i].clearValue.a = context->m_CurrentRenderPass.m_Target->m_ColorBufferClearValue[i][3];
                break;
            case ATTACHMENT_OP_LOAD:
                colorAttachments[i].loadOp = WGPULoadOp_Load;
                break;
            case ATTACHMENT_OP_CLEAR:
                colorAttachments[i].loadOp       = WGPULoadOp_Clear;
                colorAttachments[i].clearValue.r = context->m_CurrentRenderPass.m_Target->m_ColorBufferClearValue[i][0];
                colorAttachments[i].clearValue.g = context->m_CurrentRenderPass.m_Target->m_ColorBufferClearValue[i][1];
                colorAttachments[i].clearValue.b = context->m_CurrentRenderPass.m_Target->m_ColorBufferClearValue[i][2];
                colorAttachments[i].clearValue.a = context->m_CurrentRenderPass.m_Target->m_ColorBufferClearValue[i][3];
                break;
            default:
                colorAttachments[i].loadOp = WGPULoadOp_Clear;
                break;
            }
        }
    }
    desc.colorAttachments     = colorAttachments;
    desc.colorAttachmentCount = context->m_CurrentRenderPass.m_Target->m_Base.m_ColorAttachmentCount;

    // depth/stencil
#if defined(DM_GRAPHICS_WEBGPU2)
    WGPURenderPassDepthStencilAttachment dsAttachment = WGPU_RENDER_PASS_DEPTH_STENCIL_ATTACHMENT_INIT;
#else
    WGPURenderPassDepthStencilAttachment dsAttachment = {};
#endif
    if (context->m_CurrentRenderPass.m_Target->m_TextureDepthStencil)
    {
        WebGPUTexture* texture = GetAssetFromContainer<WebGPUTexture>(g_WebGPUContext->m_BaseContext.m_AssetHandleContainer, context->m_CurrentRenderPass.m_Target->m_TextureDepthStencil);
        if(texture->m_TextureView) {
            WebGPURenderTarget* rt = context->m_CurrentRenderPass.m_Target;
            dsAttachment.view = rt->m_Base.m_TextureType == TEXTURE_TYPE_CUBE_MAP
                ? rt->m_CubeMapDepthStencilViews[rt->m_Base.m_CubeMapFace]
                : (texture->m_RenderTargetView ? texture->m_RenderTargetView : texture->m_TextureView);
            if (rt->m_BufferTypeFlags & BUFFER_TYPE_DEPTH_BIT)
            {
                dsAttachment.depthStoreOp = WGPUStoreOp_Store;
                if (clear_flags && (clear_flags & BUFFER_TYPE_DEPTH_BIT))
                {
                    dsAttachment.depthLoadOp = WGPULoadOp_Clear;
                    dsAttachment.depthClearValue = *clear_depth;
                }
                else
                {
                    dsAttachment.depthLoadOp = WGPULoadOp_Load;
                }
            }
            if (rt->m_BufferTypeFlags & BUFFER_TYPE_STENCIL_BIT)
            {
                dsAttachment.stencilStoreOp = WGPUStoreOp_Store;
                if (clear_flags && (clear_flags & BUFFER_TYPE_STENCIL_BIT))
                {
                    dsAttachment.stencilLoadOp = WGPULoadOp_Clear;
                    dsAttachment.stencilClearValue = *clear_stencil;
                }
                else
                {
                    dsAttachment.stencilLoadOp = WGPULoadOp_Load;
                }
            }
            desc.depthStencilAttachment = &dsAttachment;
        }
    }

    return wgpuCommandEncoderBeginRenderPass(context->m_CommandEncoder, &desc);
}

static void WebGPUBeginRenderPass(WebGPUContext* context, uint32_t clear_flags, const float* clear_color, const float* clear_depth, const uint32_t* clear_stencil)
{
    TRACE_CALL;
    WebGPUEndComputePass(context);
    if (context->m_CurrentRenderPass.m_Target != context->m_CurrentRenderTarget)
    {
        const bool first_pass = context->m_ApplyRenderTargetLoadOps;
        WebGPUEndRenderPass(context);
        WebGPUCreateCommandEncoder(context);
        ++context->m_RenderPasses;

        context->m_CurrentRenderPass.m_Target = context->m_CurrentRenderTarget;
        context->m_CurrentRenderPass.m_Encoder = RenderPassBegin(context, clear_flags, clear_color, clear_depth, clear_stencil);
        if (context->m_CurrentRenderPass.m_Target == context->m_MainRenderTarget)
            context->m_InitializeOpaqueSurface = 0;
        context->m_ApplyRenderTargetLoadOps = 0;
        context->m_ViewportChanged = 1;

        if (first_pass)
        {
            context->m_CurrentRenderPass.m_Target->m_Scissor[0] = 0;
            context->m_CurrentRenderPass.m_Target->m_Scissor[1] = 0;
            context->m_CurrentRenderPass.m_Target->m_Scissor[2] = context->m_CurrentRenderPass.m_Target->m_Width;
            context->m_CurrentRenderPass.m_Target->m_Scissor[3] = context->m_CurrentRenderPass.m_Target->m_Height;
        }
    }

    if (context->m_ViewportChanged)
    {
        WebGPURenderTarget* target = context->m_CurrentRenderPass.m_Target;
        const float x = (float)context->m_ViewportRect[0];
        float y = (float)context->m_ViewportRect[1];
        const float width = (float)context->m_ViewportRect[2];
        const float height = (float)context->m_ViewportRect[3];
        // Offscreen shaders already flip Y to preserve GL-style texture orientation.
        // Only the window viewport needs a bottom-left to top-left conversion.
        if (target->m_Base.m_Id == DM_RENDERTARGET_BACKBUFFER_ID)
        {
            y = (float)target->m_Height - y - height;
        }
        wgpuRenderPassEncoderSetViewport(context->m_CurrentRenderPass.m_Encoder, x, y, width, height, 0.0f, 1.0f);
        wgpuRenderPassEncoderSetScissorRect(context->m_CurrentRenderPass.m_Encoder, context->m_CurrentRenderPass.m_Target->m_Scissor[0], context->m_CurrentRenderPass.m_Target->m_Scissor[1], context->m_CurrentRenderPass.m_Target->m_Scissor[2], context->m_CurrentRenderPass.m_Target->m_Scissor[3]);
        context->m_ViewportChanged = 0;
    }
    if (context->m_CurrentRenderPass.m_Target->m_TextureDepthStencil)
    {
        WebGPUTexture* texture = GetAssetFromContainer<WebGPUTexture>(g_WebGPUContext->m_BaseContext.m_AssetHandleContainer, context->m_CurrentRenderPass.m_Target->m_TextureDepthStencil);
        if(texture->m_TextureView)
            wgpuRenderPassEncoderSetStencilReference(context->m_CurrentRenderPass.m_Encoder, context->m_CurrentPipelineState.m_StencilReference);
    }
}

#if defined(DM_GRAPHICS_WEBGPU2)
static void WebGPUStencilClearPipelineReady(WGPUCreatePipelineAsyncStatus status, WGPURenderPipeline pipeline, WGPUStringView message, void* userdata, void*)
#else
static void WebGPUStencilClearPipelineReady(WGPUCreatePipelineAsyncStatus status, WGPURenderPipeline pipeline, const char* message, void* userdata)
#endif
{
    WebGPUStencilClearPipelineRequest* request = (WebGPUStencilClearPipelineRequest*)userdata;
    WebGPUContext* context = request->m_Context;
    if (pipeline && (!context || status != WGPUCreatePipelineAsyncStatus_Success))
    {
        wgpuRenderPipelineRelease(pipeline);
        pipeline = 0;
    }

    if (context)
    {
        context->m_StencilClearPipelineRequest = 0;
        // A cached null keeps this format on the load-op clear path and
        // avoids resubmitting a rejected descriptor.
        WebGPUCacheRenderPipeline(context, request->m_PipelineHash, pipeline);
        if (!pipeline)
        {
#if defined(DM_GRAPHICS_WEBGPU2)
            const char* reason = message.data;
            const int length = message.data ? (int)message.length : 0;
#else
            const char* reason = message;
            const int length = message ? (int)strlen(message) : 0;
#endif
            dmLogWarning("Failed to create the WebGPU stencil clear pipeline (%d): %.*s. Using an attachment clear.",
                         (int)status, reason ? length : 7, reason ? reason : "unknown");
        }
    }

    delete request;
}

static void WebGPUCreateStencilClearPipeline(WebGPUContext* context, uint64_t pipeline_hash, WGPUTextureFormat depth_stencil_format, uint32_t sample_count)
{
#if defined(DM_GRAPHICS_WEBGPU2)
    WGPUShaderSourceWGSL wgsl = WGPU_SHADER_SOURCE_WGSL_INIT;
    wgsl.code.data = STENCIL_CLEAR_SHADER_SOURCE;
    wgsl.code.length = sizeof(STENCIL_CLEAR_SHADER_SOURCE) - 1;

    WGPUShaderModuleDescriptor shader_desc = WGPU_SHADER_MODULE_DESCRIPTOR_INIT;

    WGPURenderPipelineDescriptor pipeline_desc = WGPU_RENDER_PIPELINE_DESCRIPTOR_INIT;
    pipeline_desc.vertex.entryPoint.data = STENCIL_CLEAR_VERTEX_ENTRY_POINT;
    pipeline_desc.vertex.entryPoint.length = sizeof(STENCIL_CLEAR_VERTEX_ENTRY_POINT) - 1;

    WGPUDepthStencilState depth_stencil = WGPU_DEPTH_STENCIL_STATE_INIT;
    depth_stencil.depthWriteEnabled = WGPUOptionalBool_False;

    WGPUFragmentState fragment = WGPU_FRAGMENT_STATE_INIT;
    fragment.entryPoint.data = STENCIL_CLEAR_FRAGMENT_ENTRY_POINT;
    fragment.entryPoint.length = sizeof(STENCIL_CLEAR_FRAGMENT_ENTRY_POINT) - 1;

    WGPUColorTargetState color = WGPU_COLOR_TARGET_STATE_INIT;
#else
    WGPUShaderModuleWGSLDescriptor wgsl = {};
    wgsl.chain.sType = WGPUSType_ShaderModuleWGSLDescriptor;
    wgsl.code = STENCIL_CLEAR_SHADER_SOURCE;

    WGPUShaderModuleDescriptor shader_desc = {};

    WGPURenderPipelineDescriptor pipeline_desc = {};
    pipeline_desc.vertex.entryPoint = STENCIL_CLEAR_VERTEX_ENTRY_POINT;

    WGPUDepthStencilState depth_stencil = {};
    depth_stencil.depthWriteEnabled = false;

    WGPUFragmentState fragment = {};
    fragment.entryPoint = STENCIL_CLEAR_FRAGMENT_ENTRY_POINT;

    WGPUColorTargetState color = {};
#endif
    shader_desc.nextInChain = &wgsl.chain;
    WGPUShaderModule shader = wgpuDeviceCreateShaderModule(context->m_Device, &shader_desc);
    if (!shader)
    {
        // Cache the failure so later clears skip creation and use the attachment clear.
        WebGPUCacheRenderPipeline(context, pipeline_hash, 0);
        return;
    }

    // Force both tests to pass so REPLACE writes the stencil reference across
    // all eight bits, regardless of the current draw state.
    depth_stencil.format = depth_stencil_format;
    depth_stencil.depthCompare = WGPUCompareFunction_Always;
    depth_stencil.stencilFront.compare = WGPUCompareFunction_Always;
    depth_stencil.stencilFront.failOp = WGPUStencilOperation_Keep;
    depth_stencil.stencilFront.depthFailOp = WGPUStencilOperation_Keep;
    depth_stencil.stencilFront.passOp = WGPUStencilOperation_Replace;
    depth_stencil.stencilBack = depth_stencil.stencilFront;
    depth_stencil.stencilReadMask = STENCIL_CLEAR_MASK;
    depth_stencil.stencilWriteMask = STENCIL_CLEAR_MASK;

    // The color attachment format must match the pass even with writes disabled.
    color.format = context->m_Format;
    color.writeMask = WGPUColorWriteMask_None;
    fragment.module = shader;
    fragment.targetCount = 1;
    fragment.targets = &color;

    pipeline_desc.vertex.module = shader;
    pipeline_desc.fragment = &fragment;
    pipeline_desc.primitive.topology = WGPUPrimitiveTopology_TriangleList;
    pipeline_desc.primitive.frontFace = WGPUFrontFace_CCW;
    pipeline_desc.primitive.cullMode = WGPUCullMode_None;
    pipeline_desc.depthStencil = &depth_stencil;
    pipeline_desc.multisample.count = sample_count;
    pipeline_desc.multisample.mask = STENCIL_CLEAR_SAMPLE_MASK;

    // Synchronous creation can return an invalid pipeline handle. The async
    // result determines whether to cache a usable pipeline or use load-op clears.
    WebGPUStencilClearPipelineRequest* request = new WebGPUStencilClearPipelineRequest;
    request->m_Context = context;
    request->m_PipelineHash = pipeline_hash;
    context->m_StencilClearPipelineRequest = request;
#if defined(DM_GRAPHICS_WEBGPU2)
    WGPUCreateRenderPipelineAsyncCallbackInfo callback = WGPU_CREATE_RENDER_PIPELINE_ASYNC_CALLBACK_INFO_INIT;
    callback.mode = WGPUCallbackMode_WaitAnyOnly;
    callback.callback = WebGPUStencilClearPipelineReady;
    callback.userdata1 = request;
    request->m_Future = wgpuDeviceCreateRenderPipelineAsync(context->m_Device, &pipeline_desc, callback);
#else
    wgpuDeviceCreateRenderPipelineAsync(context->m_Device, &pipeline_desc, WebGPUStencilClearPipelineReady, request);
#endif
    wgpuShaderModuleRelease(shader);
}

static WGPURenderPipeline WebGPUGetOrCreateStencilClearPipeline(WebGPUContext* context, WGPUTextureFormat depth_stencil_format, uint32_t sample_count)
{
    // Share the draw pipeline cache. The tag identifies the clear pipeline
    // and the formats and sample count match the active pass attachments.
    const uint64_t key[] = { STENCIL_CLEAR_PIPELINE_HASH, context->m_Format, depth_stencil_format, sample_count };
    const uint64_t pipeline_hash = dmHashBufferNoReverse64(key, sizeof(key));
    if (WGPURenderPipeline* pipeline = context->m_RenderPipelineCache.Get(pipeline_hash))
    {
        return *pipeline;
    }

    if (!context->m_StencilClearPipelineRequest)
    {
        WebGPUCreateStencilClearPipeline(context, pipeline_hash, depth_stencil_format, sample_count);
    }

#if defined(DM_GRAPHICS_WEBGPU2)
    else
    {
        // Poll completion with a zero timeout so clears can use the load-op
        // path while the pipeline compiles.
        WGPUFutureWaitInfo wait = { context->m_StencilClearPipelineRequest->m_Future, 0 };
        if (wgpuInstanceWaitAny(context->m_Instance, 1, &wait, 0) == WGPUWaitStatus_Success)
        {
            if (WGPURenderPipeline* pipeline = context->m_RenderPipelineCache.Get(pipeline_hash))
            {
                return *pipeline;
            }
        }
    }
#endif
    return 0;
}

static bool WebGPUClearStencilInPass(WebGPUContext* context, uint32_t stencil)
{
    WebGPURenderPass& pass = context->m_CurrentRenderPass;
    WebGPURenderTarget* target = pass.m_Target;
    // The pipeline uses the backbuffer color format. The active pass must
    // still belong to the selected render target.
    if (!pass.m_Encoder || target != context->m_CurrentRenderTarget || target != context->m_MainRenderTarget ||
        !(target->m_BufferTypeFlags & BUFFER_TYPE_STENCIL_BIT) || !target->m_TextureDepthStencil)
    {
        return false;
    }

    // WebGPU validates texture usages across the whole pass. Retain the
    // boundary so a texture can switch between sampling and storage writes.
    if (pass.m_UsesStorageTexture)
    {
        return false;
    }

    WebGPUTexture* texture = GetAssetFromContainer<WebGPUTexture>(context->m_BaseContext.m_AssetHandleContainer, target->m_TextureDepthStencil);
    if (!texture->m_TextureView)
    {
        return false;
    }

    WGPURenderPipeline pipeline = WebGPUGetOrCreateStencilClearPipeline(context, texture->m_Format, target->m_Multisample);
    if (!pipeline)
    {
        // Creation is pending or failed. WebGPUClear starts a new pass
        // with a stencil attachment clear in either case.
        return false;
    }

    // Record the binding so the next draw can rebind its own pipeline.
    if (pass.m_Pipeline != pipeline)
    {
        wgpuRenderPassEncoderSetPipeline(pass.m_Encoder, pipeline);
        pass.m_Pipeline = pipeline;
    }

    // Match the coverage of an attachment clear by overriding the viewport
    // and scissor on the encoder. The engine's saved draw state stays intact.
    wgpuRenderPassEncoderSetViewport(pass.m_Encoder, 0.0f, 0.0f, (float)target->m_Width, (float)target->m_Height, 0.0f, 1.0f);
    wgpuRenderPassEncoderSetScissorRect(pass.m_Encoder, 0, 0, target->m_Width, target->m_Height);
    wgpuRenderPassEncoderSetStencilReference(pass.m_Encoder, stencil & STENCIL_CLEAR_MASK);
    wgpuRenderPassEncoderDraw(pass.m_Encoder, STENCIL_CLEAR_VERTEX_COUNT, 1, 0, 0);
    // WebGPUBeginRenderPass reapplies the viewport and scissor when dirty and
    // sets the draw's stencil reference each time.
    context->m_ViewportChanged = 1;
    return true;
}

static void WebGPUClear(HContext _context, uint32_t flags, uint8_t red, uint8_t green, uint8_t blue, uint8_t alpha, float depth, uint32_t stencil)
{
    TRACE_CALL;
    WebGPUContext* context = (WebGPUContext*)_context;
    if (context->m_FrameBegun && !WebGPUIsFrameValid(context))
    {
        return;
    }

    // Attachment load ops apply at pass start. A stencil-only draw inside the
    // active pass avoids closing it and reloading the color and depth attachments.
    if (flags == BUFFER_TYPE_STENCIL_BIT && WebGPUClearStencilInPass(context, stencil))
    {
        return;
    }

    WebGPUEndRenderPass(context);
    // WebGL alpha:false behaves as an RGB default framebuffer. Initialize the
    // otherwise real WebGPU surface alpha channel to opaque before suppressing
    // alpha writes in render pipelines (see the color-target setup above).
    const bool clear_opaque_surface = context->m_OpaqueSurface && context->m_CurrentRenderTarget == context->m_MainRenderTarget;
    const uint8_t effective_alpha = clear_opaque_surface ? 255 : alpha;
    const float clear_color[] = { red / 255.0f, green / 255.0f, blue / 255.0f, effective_alpha / 255.0f };
    WebGPUBeginRenderPass(context, flags, (flags & (dmGraphics::BUFFER_TYPE_COLOR0_BIT | dmGraphics::BUFFER_TYPE_COLOR1_BIT | dmGraphics::BUFFER_TYPE_COLOR2_BIT | dmGraphics::BUFFER_TYPE_COLOR3_BIT)) ? clear_color : 0,
                          (flags & dmGraphics::BUFFER_TYPE_DEPTH_BIT) ? &depth : 0,
                          (flags & dmGraphics::BUFFER_TYPE_STENCIL_BIT) ? &stencil : 0);
}

static void WebGPUPruneBindGroups(WebGPUContext* context)
{
    const uint32_t max_age = 8;
    dmArray<uint64_t> expired_keys;
    dmHashTable64<uint32_t>::Iterator iterator = context->m_BindGroupCache.GetIterator();
    while (iterator.Next())
    {
        WebGPUBindGroup* group = &context->m_BindGroupPool->Get(iterator.GetValue());
        if (context->m_BindGroupCacheFrame - group->m_LastUsedFrame > max_age)
        {
            if (expired_keys.Full())
            {
                expired_keys.SetCapacity(expired_keys.Capacity() ? expired_keys.Capacity() * 2 : 64);
            }
            expired_keys.Push(iterator.GetKey());
        }
    }

    // Erase changes entry links, so remove expired groups after traversing the table.
    for (uint32_t i = 0; i < expired_keys.Size(); ++i)
    {
        const uint64_t hash = expired_keys[i];
        const uint32_t group_index = *context->m_BindGroupCache.Get(hash);
        WebGPUBindGroup* group = &context->m_BindGroupPool->Get(group_index);
        // Inactive programs clear their borrowed entries in EnableProgram().
        // The enabled program may survive across frames without being rebound.
        if (context->m_CurrentProgram)
        {
            for (uint32_t set = 0; set < context->m_CurrentProgram->m_BaseProgram.m_MaxSet; ++set)
            {
                if (context->m_CurrentProgram->m_BindGroupIndices[set] == group_index)
                {
                    context->m_CurrentProgram->m_BindGroupIndices[set] = INVALID_BIND_GROUP_INDEX;
                }
            }
        }
        for (uint32_t set = 0; set < MAX_SET_COUNT; ++set)
        {
            if (context->m_CurrentRenderPass.m_BindGroups[set] == group->m_BindGroup)
            {
                context->m_CurrentRenderPass.m_BindGroups[set] = NULL;
            }
        }

        context->m_BindGroupCache.Erase(hash);
        wgpuBindGroupRelease(group->m_BindGroup);
        context->m_BindGroupPool->Free(group_index, false);
    }
}

static void WebGPUBeginFrame(HContext _context)
{
    TRACE_CALL;
    WebGPUContext* context = (WebGPUContext*)_context;
#if defined(__EMSCRIPTEN__)
    dmPlatform::PollEvents(context->m_BaseContext.m_Window);
#endif
    if (GetWindowWidth(_context) == 0 || GetWindowHeight(_context) == 0)
    {
        return;
    }

    ++context->m_BindGroupCacheFrame;
    WebGPUPruneBindGroups(context);
    {
        const uint32_t window_width = GetWindowWidth(_context);
        const uint32_t window_height = GetWindowHeight(_context);
        if (!context->m_MainRenderTarget || context->m_SurfaceNeedsConfigure || window_width != context->m_MainRenderTarget->m_Width || window_height != context->m_MainRenderTarget->m_Height) // (re)create
        {
            WebGPUConfigure(context, window_width, window_height);
#if defined(__EMSCRIPTEN__)
            // Configuration writes the canvas attributes before a texture is acquired.
            dmPlatform::PollEvents(context->m_BaseContext.m_Window);
            if (GetWindowWidth(_context) == 0 || GetWindowHeight(_context) == 0)
            {
                return;
            }

#endif
        }

        WebGPUTexture* textureDepthStencil = GetAssetFromContainer<WebGPUTexture>(context->m_BaseContext.m_AssetHandleContainer, context->m_MainRenderTarget->m_Base.m_TextureDepthStencil);
#if defined(DM_GRAPHICS_WEBGPU2)
        WGPUSurfaceTexture surfaceColorTexture = WGPU_SURFACE_TEXTURE_INIT;
#else
        WGPUSurfaceTexture surfaceColorTexture = {};
#endif
        context->m_WindowResizeGeneration = dmPlatform::GetWindowResizeGeneration(context->m_BaseContext.m_Window);
        wgpuSurfaceGetCurrentTexture(context->m_Surface, &surfaceColorTexture);
        context->m_FrameBegun = 1;
        // Each acquired canvas texture begins a new presentation frame. Opaque
        // HTML5 surfaces need alpha initialized before the first main-target
        // pass; alphaMode:opaque only affects presentation, not destination-
        // alpha operations performed while rendering.
        context->m_InitializeOpaqueSurface = context->m_OpaqueSurface;

        // There is no surface texture when the device was lost after this frame's context event poll
        WGPUTexture     currentColorTexture = surfaceColorTexture.texture;
        const uint32_t  currentWidth = currentColorTexture ? wgpuTextureGetWidth(currentColorTexture) : context->m_MainRenderTarget->m_Width,
                        currentHeight = currentColorTexture ? wgpuTextureGetHeight(currentColorTexture) : context->m_MainRenderTarget->m_Height;
        // The browser controls the actual canvas surface size, which can differ
        // from the requested window size after DPI scaling or a resize.
        context->m_MainRenderTarget->m_Width  = currentWidth;
        context->m_MainRenderTarget->m_Height = currentHeight;
        _context->m_AcquiredBackbufferWidth = currentWidth;
        _context->m_AcquiredBackbufferHeight = currentHeight;
        WGPUTextureView currentColorTextureView = NULL;
        if (currentColorTexture)
        {
#if defined(DM_GRAPHICS_WEBGPU2)
            WGPUTextureViewDescriptor textureViewDesc = WGPU_TEXTURE_VIEW_DESCRIPTOR_INIT;
#else
            WGPUTextureViewDescriptor textureViewDesc = {};
#endif
            textureViewDesc.aspect                    = WGPUTextureAspect_All;
            textureViewDesc.format                    = context->m_Format;
            textureViewDesc.dimension                 = WGPUTextureViewDimension_2D;
            textureViewDesc.arrayLayerCount           = 1;
            textureViewDesc.mipLevelCount             = 1;
            currentColorTextureView                   = wgpuTextureCreateView(currentColorTexture, &textureViewDesc);
        }

        if (context->m_MainRenderTarget->m_Multisample == 1) {
            WebGPUTexture* textureColor = GetAssetFromContainer<WebGPUTexture>(context->m_BaseContext.m_AssetHandleContainer, context->m_MainRenderTarget->m_Base.m_TextureColor[0]);
            textureColor->m_Texture     = currentColorTexture;
            textureColor->m_TextureView = currentColorTextureView;
            textureColor->m_DeviceGeneration = context->m_DeviceGeneration;
            textureColor->m_Base.m_Width       = (uint16_t) dmMath::Min(currentWidth, 0xFFFFu);
            textureColor->m_Base.m_Height      = (uint16_t) dmMath::Min(currentHeight, 0xFFFFu);
#if defined(DM_GRAPHICS_WEBGPU_WAGYU_USE_DEPTHSTENCIL)
            WGPUTexture currentDepthStencilTexture = textureDepthStencil ? wgpuWagyuSurfaceGetCurrentDepthStencilTexture(context->m_Surface) : NULL;
            if (currentDepthStencilTexture)
            {
                WGPUTextureFormat currentDepthStencilFormat = wgpuTextureGetFormat(currentDepthStencilTexture);
                WGPUTextureView currentDepthStencilTextureView;
                {
                    WGPUTextureViewDescriptor textureViewDesc = WGPU_TEXTURE_VIEW_DESCRIPTOR_INIT;
                    textureViewDesc.aspect                    = WGPUTextureAspect_All;
                    textureViewDesc.format                    = currentDepthStencilFormat;
                    textureViewDesc.dimension                 = WGPUTextureViewDimension_2D;
                    textureViewDesc.arrayLayerCount           = 1;
                    textureViewDesc.mipLevelCount             = 1;
                    currentDepthStencilTextureView            = wgpuTextureCreateView(currentDepthStencilTexture, &textureViewDesc);
                }
                textureDepthStencil->m_Format      = currentDepthStencilFormat;
                assert(!textureDepthStencil->m_Texture);
                textureDepthStencil->m_Texture     = currentDepthStencilTexture;
                assert(!textureDepthStencil->m_TextureView);
                textureDepthStencil->m_TextureView = currentDepthStencilTextureView;
                textureDepthStencil->m_DeviceGeneration = context->m_DeviceGeneration;
                textureDepthStencil->m_Base.m_Width       = (uint16_t) dmMath::Min(currentWidth, 0xFFFFu);
                textureDepthStencil->m_Base.m_Height      = (uint16_t) dmMath::Min(currentHeight, 0xFFFFu);
            }
#endif
        } else {
            WebGPUTexture* textureColor = GetAssetFromContainer<WebGPUTexture>(context->m_BaseContext.m_AssetHandleContainer, context->m_MainRenderTarget->m_Base.m_TextureColor[0]);
            if (textureColor->m_Base.m_Width != currentWidth || textureColor->m_Base.m_Height != currentHeight || WebGPUIsTextureStale(textureColor))
            {
                if (textureColor->m_Texture)
                {
                    WebGPUReleaseTextureStorage(textureColor);
                    assert(textureColor->m_TextureView);
                    wgpuTextureViewRelease(textureColor->m_TextureView);
                    textureColor->m_TextureView = NULL;
                }
                textureColor->m_Base.m_Width  = (uint16_t) dmMath::Min(currentWidth, 0xFFFFu);
                textureColor->m_Base.m_Height = (uint16_t) dmMath::Min(currentHeight, 0xFFFFu);
                WebGPURealizeTexture(textureColor, context->m_Format, 1, context->m_MainRenderTarget->m_Multisample, g_rendertarget_usage);
            }

            WebGPUTexture* textureResolve = GetAssetFromContainer<WebGPUTexture>(context->m_BaseContext.m_AssetHandleContainer, context->m_MainRenderTarget->m_TextureResolve[0]);
            textureResolve->m_Texture     = currentColorTexture;
            textureResolve->m_TextureView = currentColorTextureView;
            textureResolve->m_DeviceGeneration = context->m_DeviceGeneration;
            textureResolve->m_Base.m_Width       = (uint16_t) dmMath::Min(currentWidth, 0xFFFFu);
            textureResolve->m_Base.m_Height      = (uint16_t) dmMath::Min(currentHeight, 0xFFFFu);
        }

        if (textureDepthStencil && (textureDepthStencil->m_Base.m_Width != currentWidth || textureDepthStencil->m_Base.m_Height != currentHeight || WebGPUIsTextureStale(textureDepthStencil)))
        {
            if (textureDepthStencil->m_Texture)
            {
                WebGPUReleaseTextureStorage(textureDepthStencil);
                assert(textureDepthStencil->m_TextureView);
                wgpuTextureViewRelease(textureDepthStencil->m_TextureView);
                textureDepthStencil->m_TextureView = NULL;
            }

            textureDepthStencil->m_Base.m_Width  = (uint16_t) dmMath::Min(currentWidth, 0xFFFFu);
            textureDepthStencil->m_Base.m_Height = (uint16_t) dmMath::Min(currentHeight, 0xFFFFu);
            WebGPURealizeTexture(textureDepthStencil, WGPUTextureFormat_Depth24PlusStencil8, 1, context->m_MainRenderTarget->m_Multisample, WGPUTextureUsage_RenderAttachment);
        }
    }
    context->m_CurrentRenderTarget = context->m_MainRenderTarget;
    context->m_BaseContext.m_BoundRenderTarget = 0;
    context->m_ApplyRenderTargetLoadOps = 1;
}

static void WebGPUFlip(HContext _context)
{
    TRACE_CALL;
    WebGPUContext* context = (WebGPUContext*)_context;
    if (!context->m_FrameBegun)
    {
        return;
    }

    if (context->m_BaseContext.m_VerifyGraphicsCalls && context->m_HasValidationError)
    {
        dmLogFatal("WebGPU validation failed; see the preceding uncaptured error");
    }

    WebGPUSubmitCommandEncoder(context);
    bool frame_valid = WebGPUIsFrameValid(context);
    if (!frame_valid)
    {
        wgpuSurfaceUnconfigure(context->m_Surface);
        context->m_SurfaceNeedsConfigure = 1;
    }

    context->m_CurrentRenderTarget = NULL;
    {
#if !defined(__EMSCRIPTEN__)
        if (frame_valid)
        {
            wgpuSurfacePresent(context->m_Surface);
        }

#endif
        {
            WebGPUTexture* texture;
            if (context->m_MainRenderTarget->m_Multisample == 1)
                texture = GetAssetFromContainer<WebGPUTexture>(context->m_BaseContext.m_AssetHandleContainer, context->m_MainRenderTarget->m_Base.m_TextureColor[0]);
            else
                texture = GetAssetFromContainer<WebGPUTexture>(context->m_BaseContext.m_AssetHandleContainer, context->m_MainRenderTarget->m_TextureResolve[0]);
            if (texture->m_Texture)
            {
                WebGPUReleaseTextureStorage(texture);
            }
            if (texture->m_TextureView)
            {
                wgpuTextureViewRelease(texture->m_TextureView);
                texture->m_TextureView = NULL;
            }
        }
#if defined(DM_GRAPHICS_WEBGPU_WAGYU_USE_DEPTHSTENCIL)
        if(context->m_MainRenderTarget->m_Base.m_TextureDepthStencil) {
            WebGPUTexture* texture = GetAssetFromContainer<WebGPUTexture>(context->m_BaseContext.m_AssetHandleContainer, context->m_MainRenderTarget->m_Base.m_TextureDepthStencil);
            if (texture->m_Texture)
            {
                WebGPUReleaseTextureStorage(texture);
            }
            if (texture->m_TextureView)
            {
                wgpuTextureViewRelease(texture->m_TextureView);
                texture->m_TextureView = NULL;
            }
            texture->m_Base.m_Width  = 0;
            texture->m_Base.m_Height = 0;
        }
#endif
        if (context->m_CurrentScratchUniforms.m_Allocs.Size() > 0)
        {
            for (size_t a = 0; a <= context->m_CurrentScratchUniforms.m_Alloc; ++a)
            {
                context->m_CurrentScratchUniforms.m_Allocs[a]->m_Used = 0;
            }

            context->m_CurrentScratchUniforms.m_Alloc = 0;
            // The next frame reuses these offsets. Even unchanged constants
            // must reserve and upload their data before another draw uses them.
            if (context->m_CurrentProgram)
            {
                for (uint32_t set = 0; set < context->m_CurrentProgram->m_BaseProgram.m_MaxSet; ++set)
                {
                    context->m_CurrentProgram->m_BindGroupIndices[set] = INVALID_BIND_GROUP_INDEX;
                }
            }
        }
    }
    context->m_FrameBegun = 0;
#if defined(__EMSCRIPTEN__)
    dmPlatform::SwapBuffers(context->m_BaseContext.m_Window);
#endif
}

static void WebGPUWriteBuffer(WebGPUContext* context, WebGPUBuffer* buffer, size_t offset, void const* data, size_t size)
{
    TRACE_CALL;
    assert(size);
    const size_t write_alignment = 4;
    if (buffer->m_Buffer && WebGPUIsStale(buffer->m_DeviceGeneration))
    {
        // Recreated with the previous capacity; content outside this write reads as zeros
        const MemoryType type = (buffer->m_Usage & WGPUBufferUsage_Index) ? MEMORY_TYPE_INDEX_BUFFER : MEMORY_TYPE_VERTEX_BUFFER;
        WebGPUReleaseBuffer(buffer->m_Buffer, type, DM_ALIGN64(buffer->m_Base.m_Size, write_alignment));
        buffer->m_Buffer         = NULL;
        buffer->m_LastRenderPass = 0;
    }

    if (!buffer->m_Buffer) // create it
    {
#if defined(DM_GRAPHICS_WEBGPU2)
        WGPUBufferDescriptor desc = WGPU_BUFFER_DESCRIPTOR_INIT;
#else
        WGPUBufferDescriptor desc = {};
#endif
        const size_t buffer_size  = dmMath::Max((size_t)buffer->m_Base.m_Size, offset + size);
        desc.usage                = buffer->m_Usage;
        // Keep the engine-facing size exact, but leave room for padding when
        // the data ends mid-word. queue.writeBuffer() requires four-byte writes.
        desc.size                 = DM_ALIGN(buffer_size, write_alignment);
        const MemoryType type     = (desc.usage & WGPUBufferUsage_Index) ? MEMORY_TYPE_INDEX_BUFFER : MEMORY_TYPE_VERTEX_BUFFER;
        buffer->m_Buffer          = WebGPUCreateBuffer(context, desc, type);
        buffer->m_DeviceGeneration = context->m_DeviceGeneration;
        buffer->m_Base.m_Size     = (uint32_t) buffer_size;
        buffer->m_Used            = dmMath::Max(buffer->m_Used, offset + size);
    }
    else if (buffer->m_LastRenderPass && buffer->m_LastRenderPass > context->m_LastSubmittedRenderPass) // flush pipeline
    {
        //dmLogWarning("Deoptimization: Forcing pipeline flush due to buffer write");
        WebGPUSubmitCommandEncoder(context);
    }

    if (!data)
        return;

    if (offset % write_alignment)
    {
        dmLogError("WebGPU buffer write offset must be a multiple of four (offset: %zu).", offset);
        return;
    }

    const size_t aligned_size = size & ~(write_alignment - 1);
    // Padding is only safe at the logical end of the buffer. An interior
    // partial-word update would overwrite bytes outside the requested range.
    if (aligned_size != size && offset + size != buffer->m_Used)
    {
        dmLogError("WebGPU buffer sub-data writes must end on a four-byte boundary.");
        return;
    }

    if (aligned_size)
        wgpuQueueWriteBuffer(context->m_Queue, buffer->m_Buffer, offset, data, aligned_size);

    if (aligned_size != size)
    {
        uint32_t tail = 0;
        memcpy(&tail, (const uint8_t*)data + aligned_size, size - aligned_size);
        wgpuQueueWriteBuffer(context->m_Queue, buffer->m_Buffer, offset + aligned_size, &tail, sizeof(tail));
    }
}

#if defined(DM_GRAPHICS_WEBGPU2)
static WGPUBuffer WebGPUCreateDeviceBuffer(WebGPUContext* context, uint64_t size, WGPUBufferUsage usage, MemoryType type, uint32_t* device_generation)
#else
static WGPUBuffer WebGPUCreateDeviceBuffer(WebGPUContext* context, uint64_t size, WGPUBufferUsageFlags usage, MemoryType type, uint32_t* device_generation)
#endif
{
#if defined(DM_GRAPHICS_WEBGPU2)
    WGPUBufferDescriptor desc = WGPU_BUFFER_DESCRIPTOR_INIT;
#else
    WGPUBufferDescriptor desc = {};
#endif
    desc.size          = size;
    desc.usage         = usage;
    *device_generation = context->m_DeviceGeneration;
    return WebGPUCreateBuffer(context, desc, type);
}

// Uniform buffers have no resource to reload them from, so a buffer recreated on a new device is
// filled with the content last written to it. Returns true if the buffer was (re)created.
static bool WebGPUEnsureUniformBuffer(WebGPUContext* context, WebGPUUniformBuffer* ubo)
{
    if (ubo->m_Buffer && !WebGPUIsStale(ubo->m_DeviceGeneration))
    {
        return false;
    }

    if (ubo->m_Buffer)
    {
        WebGPUReleaseBuffer(ubo->m_Buffer, MEMORY_TYPE_UNIFORM_BUFFER, ubo->m_BaseUniformBuffer.m_Size);
    }

    ubo->m_Buffer = WebGPUCreateDeviceBuffer(context, ubo->m_BaseUniformBuffer.m_Size, WGPUBufferUsage_Uniform | WGPUBufferUsage_CopyDst,
                                             MEMORY_TYPE_UNIFORM_BUFFER, &ubo->m_DeviceGeneration);
    wgpuQueueWriteBuffer(context->m_Queue, ubo->m_Buffer, 0, ubo->m_Data, ubo->m_BaseUniformBuffer.m_Size);
    return true;
}

static HUniformBuffer WebGPUNewUniformBuffer(HContext _context, UniformBufferLayout layout, uint32_t size)
{
    WebGPUContext* context = (WebGPUContext*)_context;

    WebGPUUniformBuffer* ubo = new WebGPUUniformBuffer();
    ubo->m_BaseUniformBuffer.m_Layout = layout;
    ubo->m_BaseUniformBuffer.m_Size = size;
    ubo->m_BaseUniformBuffer.m_BoundSet = UNUSED_BINDING_OR_SET;
    ubo->m_BaseUniformBuffer.m_BoundBinding = UNUSED_BINDING_OR_SET;
    ubo->m_Data = (uint8_t*) calloc(size, 1);
    WebGPUEnsureUniformBuffer(context, ubo);
    return (HUniformBuffer) ubo;
}

static void WebGPUSetUniformBuffer(HContext _context, HUniformBuffer uniform_buffer, uint32_t offset, uint32_t size, const void* data)
{
    WebGPUContext* context = (WebGPUContext*)_context;
    WebGPUUniformBuffer* ubo = (WebGPUUniformBuffer*) uniform_buffer;
    assert(offset + size <= ubo->m_BaseUniformBuffer.m_Size);
    if (data)
    {
        memcpy(ubo->m_Data + offset, data, size);
    }
    else
    {
        memset(ubo->m_Data + offset, 0, size);
    }

    // A recreated buffer is filled with the whole content, this write included
    if (!WebGPUEnsureUniformBuffer(context, ubo))
    {
        wgpuQueueWriteBuffer(context->m_Queue, ubo->m_Buffer, offset, ubo->m_Data + offset, size);
    }
}

static void WebGPUDisableUniformBuffer(HContext _context, HUniformBuffer uniform_buffer)
{
    WebGPUContext* context = (WebGPUContext*)_context;
    WebGPUUniformBuffer* ubo = (WebGPUUniformBuffer*) uniform_buffer;
    for (uint32_t set = 0; set < MAX_SET_COUNT; ++set)
    {
        bool set_was_cleared = false;

        for (uint32_t binding = 0; binding < MAX_BINDINGS_PER_SET_COUNT; ++binding)
        {
            if (context->m_CurrentUniformBuffers[set][binding] == ubo)
            {
                context->m_CurrentUniformBuffers[set][binding] = 0;
                set_was_cleared = true;
            }
        }

        if (set_was_cleared && context->m_CurrentProgram && set < context->m_CurrentProgram->m_BaseProgram.m_MaxSet)
        {
            context->m_CurrentProgram->m_BindGroupIndices[set] = INVALID_BIND_GROUP_INDEX;
        }
    }

    ubo->m_BaseUniformBuffer.m_BoundSet     = UNUSED_BINDING_OR_SET;
    ubo->m_BaseUniformBuffer.m_BoundBinding = UNUSED_BINDING_OR_SET;
}

static void WebGPUEnableUniformBuffer(HContext _context, HUniformBuffer uniform_buffer, uint32_t binding, uint32_t set)
{
    WebGPUContext* context = (WebGPUContext*)_context;
    WebGPUUniformBuffer* ubo = (WebGPUUniformBuffer*) uniform_buffer;

    if (ubo)
    {
        ubo->m_BaseUniformBuffer.m_BoundBinding = binding;
        ubo->m_BaseUniformBuffer.m_BoundSet     = set;
    }

    context->m_CurrentUniformBuffers[set][binding] = ubo;

    if (context->m_CurrentProgram && set < context->m_CurrentProgram->m_BaseProgram.m_MaxSet)
    {
        context->m_CurrentProgram->m_BindGroupIndices[set] = INVALID_BIND_GROUP_INDEX;
    }
}

static HUniformBuffer WebGPUGetBoundUniformBuffer(HContext _context, uint32_t set, uint32_t binding)
{
    WebGPUContext* context = (WebGPUContext*) _context;
    return (HUniformBuffer) context->m_CurrentUniformBuffers[set][binding];
}

static void WebGPUDeleteUniformBuffer(HContext _context, HUniformBuffer uniform_buffer)
{
    WebGPUUniformBuffer* ubo = (WebGPUUniformBuffer*) uniform_buffer;

    WebGPUDisableUniformBuffer(_context, uniform_buffer);
    WebGPUInvalidateBindGroups((WebGPUContext*)_context);

    WebGPUReleaseBuffer(ubo->m_Buffer, MEMORY_TYPE_UNIFORM_BUFFER, ubo->m_BaseUniformBuffer.m_Size);
    free(ubo->m_Data);
    delete ubo;
}

// Storage buffers have no resource to reload them from, so a buffer replaced on a new device is
// filled with the content last uploaded to it. Returns true if the buffer was replaced.
static bool WebGPUEnsureStorageBuffer(WebGPUContext* context, WebGPUStorageBuffer* buffer)
{
    if (buffer->m_Buffer && !WebGPUIsStale(buffer->m_DeviceGeneration))
    {
        return false;
    }

    const bool stale = buffer->m_Buffer != NULL;
    if (stale)
    {
        WebGPUReleaseBuffer(buffer->m_Buffer, MEMORY_TYPE_STORAGE_BUFFER, buffer->m_Base.m_Size);
    }

    buffer->m_Buffer = WebGPUCreateDeviceBuffer(context, buffer->m_Base.m_Size,
                                                WGPUBufferUsage_Storage | WGPUBufferUsage_CopyDst | WGPUBufferUsage_CopySrc | WGPUBufferUsage_Vertex | WGPUBufferUsage_Indirect,
                                                MEMORY_TYPE_STORAGE_BUFFER, &buffer->m_DeviceGeneration);
    if (stale)
    {
        wgpuQueueWriteBuffer(context->m_Queue, buffer->m_Buffer, 0, buffer->m_Data, buffer->m_Base.m_Size);
    }

    return stale;
}

static HStorageBuffer WebGPUNewStorageBuffer(HContext _context, uint32_t size, const void* data, BufferUsage buffer_usage)
{
    WebGPUContext* context = (WebGPUContext*) _context;
    WebGPUStorageBuffer* buffer = new WebGPUStorageBuffer();
    buffer->m_Base.m_Size = size;
    buffer->m_Base.m_Usage = buffer_usage;
    buffer->m_Data = (uint8_t*) calloc(size, 1);
    if (data)
    {
        memcpy(buffer->m_Data, data, size);
    }

    WebGPUEnsureStorageBuffer(context, buffer);
    if (data) wgpuQueueWriteBuffer(context->m_Queue, buffer->m_Buffer, 0, data, size);
    return (HStorageBuffer) buffer;
}

static void WebGPUDisableStorageBuffer(HContext _context, HStorageBuffer storage_buffer)
{
    WebGPUContext* context = (WebGPUContext*) _context;
    WebGPUStorageBuffer* buffer = (WebGPUStorageBuffer*) storage_buffer;
    for (uint32_t set = 0; set < MAX_SET_COUNT; ++set)
    {
        bool changed = false;
        for (uint32_t binding = 0; binding < MAX_BINDINGS_PER_SET_COUNT; ++binding)
        {
            if (context->m_CurrentStorageBuffers[set][binding] == buffer)
            {
                context->m_CurrentStorageBuffers[set][binding] = 0;
                changed = true;
            }
        }
        if (changed && context->m_CurrentProgram)
        {
            context->m_CurrentProgram->m_BindGroupIndices[set] = INVALID_BIND_GROUP_INDEX;
        }
    }
}

static void WebGPUDeleteStorageBuffer(HContext _context, HStorageBuffer storage_buffer)
{
    WebGPUStorageBuffer* buffer = (WebGPUStorageBuffer*) storage_buffer;
    WebGPUDisableStorageBuffer(_context, storage_buffer);
    // Recorded commands retain their own references. Drop cache ownership of
    // the old native buffer, including groups for programs no longer selected.
    WebGPUInvalidateBindGroups((WebGPUContext*) _context);
    WebGPUReleaseBuffer(buffer->m_Buffer, MEMORY_TYPE_STORAGE_BUFFER, buffer->m_Base.m_Size);
    free(buffer->m_Data);
    delete buffer;
}

static void WebGPUSetStorageBufferData(HContext _context, HStorageBuffer storage_buffer, uint32_t size, const void* data, BufferUsage buffer_usage)
{
    WebGPUContext* context = (WebGPUContext*) _context;
    WebGPUStorageBuffer* buffer = (WebGPUStorageBuffer*) storage_buffer;
    WebGPUSubmitCommandEncoder(context);
    if (size != buffer->m_Base.m_Size)
    {
        WebGPUInvalidateBindGroups(context);
        WebGPUReleaseBuffer(buffer->m_Buffer, MEMORY_TYPE_STORAGE_BUFFER, buffer->m_Base.m_Size);
        buffer->m_Buffer = NULL;
        buffer->m_Base.m_Size = size;
        free(buffer->m_Data);
        buffer->m_Data = (uint8_t*) calloc(size, 1);
    }

    // Without data, the content of a buffer of the same size is kept
    if (data)
    {
        memcpy(buffer->m_Data, data, size);
    }

    buffer->m_Base.m_Usage = buffer_usage;
    // A replaced buffer is filled with the whole content, this write included
    if (!WebGPUEnsureStorageBuffer(context, buffer) && data)
    {
        wgpuQueueWriteBuffer(context->m_Queue, buffer->m_Buffer, 0, data, size);
    }
}

static void WebGPUSetStorageBufferSubData(HContext _context, HStorageBuffer storage_buffer, uint32_t offset, uint32_t size, const void* data)
{
    WebGPUContext* context = (WebGPUContext*) _context;
    WebGPUStorageBuffer* buffer = (WebGPUStorageBuffer*) storage_buffer;
    assert(offset + size <= buffer->m_Base.m_Size);
    memcpy(buffer->m_Data + offset, data, size);
    WebGPUSubmitCommandEncoder(context);
    if (!WebGPUEnsureStorageBuffer(context, buffer))
    {
        wgpuQueueWriteBuffer(context->m_Queue, buffer->m_Buffer, offset, data, size);
    }
}

static uint32_t WebGPUGetStorageBufferSize(HContext _context, HStorageBuffer storage_buffer)
{
    return ((WebGPUStorageBuffer*) storage_buffer)->m_Base.m_Size;
}

static HStorageBuffer WebGPUGetBoundStorageBuffer(HContext _context, uint32_t set, uint32_t binding)
{
    WebGPUContext* context = (WebGPUContext*)_context;
    return (HStorageBuffer)context->m_CurrentStorageBuffers[set][binding];
}

static void WebGPUEnableStorageBuffer(HContext _context, HStorageBuffer storage_buffer, uint32_t binding, uint32_t set)
{
    assert(set < MAX_SET_COUNT && binding < MAX_BINDINGS_PER_SET_COUNT);
    WebGPUContext* context = (WebGPUContext*) _context;
    context->m_CurrentStorageBuffers[set][binding] = (WebGPUStorageBuffer*) storage_buffer;
    if (context->m_CurrentProgram)
    {
        context->m_CurrentProgram->m_BindGroupIndices[set] = INVALID_BIND_GROUP_INDEX;
    }
}

static HVertexBuffer WebGPUNewVertexBuffer(HContext _context, uint32_t size, const void* data, BufferUsage buffer_usage)
{
    TRACE_CALL;
    WebGPUContext* context     = (WebGPUContext*)_context;
#if defined(DM_GRAPHICS_WEBGPU2)
    WGPUBufferUsage usage;
#else
    WGPUBufferUsageFlags usage;
#endif
    usage = WGPUBufferUsage(WGPUBufferUsage_Vertex | WGPUBufferUsage_CopyDst);
    if (buffer_usage & BUFFER_USAGE_TRANSFER)
        usage |= WGPUBufferUsage_CopySrc;
    WebGPUBuffer* buffer = new WebGPUBuffer(usage);
    if (size > 0)
    {
        WebGPUWriteBuffer(context, buffer, 0, data, size);
    }
    return (HVertexBuffer)buffer;
}

static void WebGPUDeleteVertexBuffer(HVertexBuffer buffer)
{
    TRACE_CALL;
    WebGPUBuffer* gpu_buffer = (WebGPUBuffer*)buffer;
    if (gpu_buffer->m_Buffer)
    {
        WebGPUReleaseBuffer(gpu_buffer->m_Buffer, MEMORY_TYPE_VERTEX_BUFFER, DM_ALIGN64(gpu_buffer->m_Base.m_Size, 4));
    }
    delete gpu_buffer;
}

static void WebGPUSetVertexBufferData(HVertexBuffer buffer, uint32_t size, const void* data, BufferUsage buffer_usage)
{
    if (size == 0)
    {
        return;
    }
    TRACE_CALL;
    WebGPUBuffer* gpu_buffer = (WebGPUBuffer*)buffer;
    if (gpu_buffer->m_Buffer && gpu_buffer->m_Base.m_Size < size)
    {
        WebGPUReleaseBuffer(gpu_buffer->m_Buffer, MEMORY_TYPE_VERTEX_BUFFER, DM_ALIGN64(gpu_buffer->m_Base.m_Size, 4));
        gpu_buffer->m_Buffer = NULL;
        gpu_buffer->m_Used = gpu_buffer->m_Base.m_Size = 0;
        gpu_buffer->m_LastRenderPass = 0;
    }
    else
    {
        gpu_buffer->m_Used = size;
    }
    WebGPUWriteBuffer(g_WebGPUContext, gpu_buffer, 0, data, size);
}

static void WebGPUSetVertexBufferSubData(HVertexBuffer buffer, uint32_t offset, uint32_t size, const void* data)
{
    TRACE_CALL;
    assert(size > 0);
    WebGPUBuffer* gpu_buffer = (WebGPUBuffer*)buffer;
    assert(gpu_buffer->m_Used >= offset + size);
    WebGPUWriteBuffer(g_WebGPUContext, gpu_buffer, offset, data, size);
}

static uint32_t WebGPUGetMaxElementsVertices(HContext context)
{
    TRACE_CALL;
    return 65536;
}

static HIndexBuffer WebGPUNewIndexBuffer(HContext _context, uint32_t size, const void* data, BufferUsage buffer_usage)
{
    TRACE_CALL;
    WebGPUContext* context     = (WebGPUContext*)_context;
#if defined(DM_GRAPHICS_WEBGPU2)
    WGPUBufferUsage usage;
#else
    WGPUBufferUsageFlags usage;
#endif
    usage = WGPUBufferUsage_Index | WGPUBufferUsage_CopyDst;
    if (buffer_usage & BUFFER_USAGE_TRANSFER)
        usage |= WGPUBufferUsage_CopySrc;
    WebGPUBuffer* buffer = new WebGPUBuffer(usage);
    if (size)
        WebGPUWriteBuffer(context, buffer, 0, data, size);
    return (HIndexBuffer)buffer;
}

static void WebGPUDeleteIndexBuffer(HIndexBuffer _buffer)
{
    TRACE_CALL;
    WebGPUBuffer* buffer = (WebGPUBuffer*)_buffer;
    if (buffer->m_Buffer)
    {
        WebGPUReleaseBuffer(buffer->m_Buffer, MEMORY_TYPE_INDEX_BUFFER, DM_ALIGN64(buffer->m_Base.m_Size, 4));
    }

    delete buffer;
}

static void WebGPUSetIndexBufferData(HIndexBuffer _buffer, uint32_t size, const void* data, BufferUsage buffer_usage)
{
    if (!size)
        return;

    TRACE_CALL;
    WebGPUBuffer* buffer = (WebGPUBuffer*)_buffer;
    if (buffer->m_Buffer && buffer->m_Base.m_Size < size)
    {
        WebGPUReleaseBuffer(buffer->m_Buffer, MEMORY_TYPE_INDEX_BUFFER, DM_ALIGN64(buffer->m_Base.m_Size, 4));
        buffer->m_Buffer = NULL;
        buffer->m_Used = buffer->m_Base.m_Size = 0;
        buffer->m_LastRenderPass = 0;
    }
    else
    {
        buffer->m_Used = size;
    }
    WebGPUWriteBuffer(g_WebGPUContext, buffer, 0, data, size);
}

static void WebGPUSetIndexBufferSubData(HIndexBuffer _buffer, uint32_t offset, uint32_t size, const void* data)
{
    TRACE_CALL;
    assert(size > 0);
    WebGPUBuffer* buffer = (WebGPUBuffer*)_buffer;
    assert(buffer->m_Used >= offset + size);
    WebGPUWriteBuffer(g_WebGPUContext, buffer, offset, data, size);
}

static bool WebGPUIsIndexBufferFormatSupported(HContext context, IndexBufferFormat format)
{
    TRACE_CALL;
    return true;
}

static uint32_t WebGPUGetMaxElementsIndices(HContext context)
{
    TRACE_CALL;
    assert(false);
    return -1;
}

static HVertexDeclaration WebGPUNewVertexDeclaration(HContext context, HVertexStreamDeclaration stream_declaration)
{
    TRACE_CALL;
    VertexDeclaration* vd = new VertexDeclaration();
    memset(vd, 0, sizeof(VertexDeclaration));

    uint32_t stream_count = stream_declaration->m_Streams.Size();
    vd->m_StreamCount = stream_count;
    vd->m_Streams = new VertexDeclaration::Stream[stream_count];
    for (uint32_t i = 0; i < stream_count; ++i)
    {
        VertexStream& stream = stream_declaration->m_Streams[i];
        if ((stream.m_Type == TYPE_BYTE || stream.m_Type == TYPE_UNSIGNED_BYTE || stream.m_Type == TYPE_SHORT || stream.m_Type == TYPE_UNSIGNED_SHORT) && !stream.m_Normalize) // stolen from vulkan
        {
            dmLogWarning("Using the type '%s' for stream '%s' with normalize: false is not supported for vertex declarations. Defaulting to normalize:true.", GetGraphicsTypeLiteral(stream.m_Type), dmHashReverseSafe64(stream.m_NameHash));
            stream.m_Normalize = 1;
        }

        vd->m_Streams[i].m_NameHash  = stream.m_NameHash;
        vd->m_Streams[i].m_Type      = stream.m_Type;
        vd->m_Streams[i].m_Size      = stream.m_Size;
        vd->m_Streams[i].m_Normalize = stream.m_Normalize;
        vd->m_Streams[i].m_Offset    = vd->m_Stride;
        vd->m_Streams[i].m_Location  = -1;
        vd->m_Streams[i].m_Reserved0 = 0;
        memset(vd->m_Streams[i].m_Reserved1, 0, sizeof(vd->m_Streams[i].m_Reserved1));
        vd->m_Stride += DM_ALIGN(stream.m_Size * GetTypeSize(stream.m_Type), 4);
    }
    vd->m_StepFunction = stream_declaration->m_StepFunction;
    return vd;
}

static HVertexDeclaration WebGPUNewVertexDeclarationStride(HContext context, HVertexStreamDeclaration stream_declaration, uint32_t stride)
{
    HVertexDeclaration vd = WebGPUNewVertexDeclaration(context, stream_declaration);
    vd->m_Stride = stride;
    return vd;
}

static void WebGPUEnableVertexBuffer(HContext _context, HVertexBuffer _buffer, uint32_t index)
{
    TRACE_CALL;
    WebGPUBuffer* buffer                   = (WebGPUBuffer*)_buffer;
    WebGPUContext* context                 = (WebGPUContext*)_context;
    context->m_CurrentVertexBuffers[index] = buffer;
}

static void WebGPUDisableVertexBuffer(HContext _context, HVertexBuffer _buffer)
{
    TRACE_CALL;
    WebGPUBuffer* buffer   = (WebGPUBuffer*)_buffer;
    WebGPUContext* context = (WebGPUContext*)_context;
    for (size_t i = 0; i < MAX_VERTEX_BUFFERS; ++i)
    {
        if (context->m_CurrentVertexBuffers[i] == buffer)
            context->m_CurrentVertexBuffers[i] = NULL;
    }
}

static void WebGPUEnableVertexDeclaration(HContext _context, HVertexDeclaration _declaration, uint32_t binding_index, uint32_t base_offset, HProgram _program)
{
    TRACE_CALL;
    WebGPUContext* context         = (WebGPUContext*)_context;
    WebGPUProgram* program         = (WebGPUProgram*)_program;
    VertexDeclaration* declaration = (VertexDeclaration*)_declaration;

    VertexDeclaration* resolved = &context->m_VertexDeclaration[binding_index];
    ResolveVertexDeclaration(declaration, program->m_BaseProgram.m_ShaderMeta.m_Inputs,
                             context->m_VertexDeclarationStreams[binding_index], resolved);
    context->m_EnabledVertexDeclarations[binding_index] = declaration;
    context->m_CurrentVertexDeclaration[binding_index]  = resolved;
    context->m_CurrentVertexBufferOffsets[binding_index] = base_offset;
}

static void WebGPUDisableVertexDeclaration(HContext _context, HVertexDeclaration declaration)
{
    TRACE_CALL;
    assert(_context);
    WebGPUContext* context = (WebGPUContext*)_context;
    for (int i = 0; i < MAX_VERTEX_BUFFERS; ++i)
    {
        if (context->m_EnabledVertexDeclarations[i] == declaration)
        {
            context->m_EnabledVertexDeclarations[i]  = 0;
            context->m_CurrentVertexDeclaration[i]   = 0;
            context->m_CurrentVertexBufferOffsets[i] = 0;
        }
    }
}

// Defold exposes a combined texture/sampler as one texture unit, while WGSL
// represents its texture view and sampler as separate bindings. Always resolve
// the sampler binding through its associated texture binding so SetSampler()
// cannot leave the two bindings pointing at different units.
static ProgramResourceBinding* WebGPUGetAssociatedTextureBinding(WebGPUProgram* program, ProgramResourceBinding* resource_binding)
{
    assert(resource_binding->m_Res);
    if (resource_binding->m_Res->m_Type.m_ShaderType != ShaderDesc::SHADER_TYPE_SAMPLER)
        return resource_binding;

    const dmArray<ShaderResourceBinding>& texture_resources = program->m_BaseProgram.m_ShaderMeta.m_Textures;
    const uint32_t texture_index = resource_binding->m_Res->m_BindingInfo.m_SamplerTextureIndex;
    assert(texture_index < texture_resources.Size());
    const ShaderResourceBinding& texture_resource = texture_resources[texture_index];
    return &program->m_BaseProgram.m_ResourceBindings[texture_resource.m_Set][texture_resource.m_Binding];
}

#if defined(DM_GRAPHICS_WEBGPU2)
static inline WGPUShaderStage GetShaderStageFlags(uint8_t flag_bits)
#else
static inline WGPUShaderStageFlags GetShaderStageFlags(uint8_t flag_bits)
#endif
{
#if defined(DM_GRAPHICS_WEBGPU2)
    WGPUShaderStage bits = 0;
#else
    WGPUShaderStageFlags bits = 0;
#endif
    if (flag_bits & SHADER_STAGE_FLAG_VERTEX)
    {
        bits |= WGPUShaderStage_Vertex;
    }
    if (flag_bits & SHADER_STAGE_FLAG_FRAGMENT)
    {
        bits |= WGPUShaderStage_Fragment;
    }
    if (flag_bits & SHADER_STAGE_FLAG_COMPUTE)
    {
        bits |= WGPUShaderStage_Compute;
    }
    return bits;
}

static void WebGPUBuildBindGroupLayoutEntries(const dmArray<ShaderResourceBinding>& resources, WGPUBindGroupLayoutEntry bindings[MAX_SET_COUNT][MAX_BINDINGS_PER_SET_COUNT])
{
    for (uint32_t i = 0; i < resources.Size(); ++i)
    {
        const ShaderResourceBinding& res = resources[i];
        WGPUBindGroupLayoutEntry& binding = bindings[res.m_Set][res.m_Binding];

        if (binding.visibility == WGPUShaderStage_None)
        {
            binding.binding = res.m_Binding;

            switch (res.m_BindingFamily)
            {
                case BINDING_FAMILY_TEXTURE:
                {
                    switch (res.m_Type.m_ShaderType)
                    {
                        case ShaderDesc::SHADER_TYPE_SAMPLER:
                        {
                            if (res.m_StageFlags & WGPUShaderStage_Compute)
                            {
                                binding.sampler.type = WGPUSamplerBindingType_NonFiltering;
                            }
                            else
                            {
                                binding.sampler.type = WGPUSamplerBindingType_Filtering;
                            }

                            break;
                        }
                        case ShaderDesc::SHADER_TYPE_TEXTURE_CUBE:
                        {
                            binding.texture.viewDimension = WGPUTextureViewDimension_Cube;
                            if (res.m_StageFlags & WGPUShaderStage_Compute)
                            {
                                binding.texture.sampleType = WGPUTextureSampleType_UnfilterableFloat;
                            }
                            else
                            {
                                binding.texture.sampleType = WGPUTextureSampleType_Float;
                            }

                            break;
                        }
                        case ShaderDesc::SHADER_TYPE_IMAGE2D:
                        case ShaderDesc::SHADER_TYPE_UIMAGE2D:
                        {
                            binding.storageTexture.access        = WGPUStorageTextureAccess_WriteOnly;
                            binding.storageTexture.format        = WGPUTextureFormat_RGBA32Float; // ###
                            binding.storageTexture.viewDimension = WGPUTextureViewDimension_2D;
                            break;
                        }
                        case ShaderDesc::SHADER_TYPE_TEXTURE2D_ARRAY:
                        {
                            binding.texture.viewDimension = WGPUTextureViewDimension_2DArray;
                            if (res.m_StageFlags & WGPUShaderStage_Compute)
                            {
                                binding.texture.sampleType = WGPUTextureSampleType_UnfilterableFloat;
                            }
                            else
                            {
                                binding.texture.sampleType = WGPUTextureSampleType_Float;
                            }

                            break;
                        }
                        case ShaderDesc::SHADER_TYPE_UTEXTURE2D:
                        {
                            binding.texture.sampleType = WGPUTextureSampleType_Uint;
                            break;
                        }
                        default:
                        {
                            if (res.m_StageFlags & WGPUShaderStage_Compute)
                            {
                                binding.texture.sampleType = WGPUTextureSampleType_UnfilterableFloat;
                            }
                            else
                            {
                                binding.texture.sampleType = WGPUTextureSampleType_Float;
                            }

                            break;
                        }
                    }

                    break;
                }
                case BINDING_FAMILY_STORAGE_BUFFER:
                {
                    binding.buffer.type = res.m_AccessFlags == SHADER_RESOURCE_ACCESS_READ
                        ? WGPUBufferBindingType_ReadOnlyStorage
                        : WGPUBufferBindingType_Storage;

                    break;
                }
                case BINDING_FAMILY_UNIFORM_BUFFER:
                {
                    binding.buffer.type          = WGPUBufferBindingType_Uniform;
                    break;
                }
                case BINDING_FAMILY_GENERIC:
                {
                    break;
                }
            }

        }

        binding.visibility |= GetShaderStageFlags(res.m_StageFlags);
    }
}

static void WebGPUBuildBindGroupLayoutEntries(const ShaderMeta& meta, WGPUBindGroupLayoutEntry bindings[MAX_SET_COUNT][MAX_BINDINGS_PER_SET_COUNT])
{
    WebGPUBuildBindGroupLayoutEntries(meta.m_UniformBuffers, bindings);
    WebGPUBuildBindGroupLayoutEntries(meta.m_StorageBuffers, bindings);
    WebGPUBuildBindGroupLayoutEntries(meta.m_Textures, bindings);
}

static void WebGPUCreateProgramLayout(WebGPUContext* context, WebGPUProgram* program, WGPUBindGroupLayoutEntry bindings[MAX_SET_COUNT][MAX_BINDINGS_PER_SET_COUNT], WebGPUProgramLayout& layout)
{
    // create bind group layout
    for (int set = 0; set < program->m_BaseProgram.m_MaxSet; ++set)
    {
#if defined(DM_GRAPHICS_WEBGPU2)
        WGPUBindGroupLayoutDescriptor desc = WGPU_BIND_GROUP_LAYOUT_DESCRIPTOR_INIT;
#else
        WGPUBindGroupLayoutDescriptor desc = {};
#endif
        WGPUBindGroupLayoutEntry entries[MAX_BINDINGS_PER_SET_COUNT];
        desc.entries = entries;
        for (int binding = 0; binding < MAX_BINDINGS_PER_SET_COUNT; ++binding)
        {
            if (bindings[set][binding].visibility != WGPUShaderStage_None)
            {
                entries[desc.entryCount++] = bindings[set][binding];
            }
        }

        layout.m_BindGroupLayouts[set] = wgpuDeviceCreateBindGroupLayout(context->m_Device, &desc);
    }

    // create pipeline layout
    {
#if defined(DM_GRAPHICS_WEBGPU2)
        WGPUPipelineLayoutDescriptor desc = WGPU_PIPELINE_LAYOUT_DESCRIPTOR_INIT;
#else
        WGPUPipelineLayoutDescriptor desc = {};
#endif
        desc.bindGroupLayouts             = layout.m_BindGroupLayouts;
        desc.bindGroupLayoutCount         = program->m_BaseProgram.m_MaxSet;
        layout.m_PipelineLayout           = wgpuDeviceCreatePipelineLayout(context->m_Device, &desc);
    }
}

#if defined(_MSC_VER)
__declspec(noinline)
#else
__attribute__((noinline))
#endif
static void WebGPUCreateProgramLayoutVariant(WebGPUContext* context, WebGPUProgram* program, const uint32_t unfilterable_bindings[MAX_SET_COUNT])
{
    WebGPUProgramLayout layout = {};
    memcpy(layout.m_UnfilterableBindings, unfilterable_bindings, sizeof(layout.m_UnfilterableBindings));
    HashState64 hash;
    dmHashInit64(&hash, false);
    dmHashUpdateBuffer64(&hash, &program->m_Hash, sizeof(program->m_Hash));
    dmHashUpdateBuffer64(&hash, unfilterable_bindings, sizeof(layout.m_UnfilterableBindings));
    layout.m_Hash = dmHashFinal64(&hash);

    WGPUBindGroupLayoutEntry bindings[MAX_SET_COUNT][MAX_BINDINGS_PER_SET_COUNT] = {};
    // Rebuilding descriptors must preserve SetSampler's texture-unit mapping
    // and the program's uniform layout and data.
    WebGPUBuildBindGroupLayoutEntries(program->m_BaseProgram.m_ShaderMeta, bindings);
    for (uint32_t set = 0; set < program->m_BaseProgram.m_MaxSet; ++set)
    {
        for (uint32_t binding = 0; binding < MAX_BINDINGS_PER_SET_COUNT; ++binding)
        {
            if (unfilterable_bindings[set] & (1u << binding))
            {
                WGPUBindGroupLayoutEntry& entry = bindings[set][binding];
                const ShaderResourceBinding& resource = *program->m_BaseProgram.m_ResourceBindings[set][binding].m_Res;
                if (resource.m_Type.m_ShaderType == ShaderDesc::SHADER_TYPE_SAMPLER)
                {
                    entry.sampler.type = WGPUSamplerBindingType_NonFiltering;
                }
                else
                {
                    entry.texture.sampleType = WGPUTextureSampleType_UnfilterableFloat;
                }
            }
        }
    }

    WebGPUCreateProgramLayout(context, program, bindings, layout);
    program->m_Layouts.OffsetCapacity(1);
    program->m_Layouts.Push(layout);
}

// Texture formats are only known after binding. Cache compatible layouts so
// depth and float32 bone data can coexist with normally filtered color textures.
static void WebGPUUpdateTextureBindingLayouts(WebGPUContext* context)
{
    WebGPUProgram* program = context->m_CurrentProgram;
    uint32_t unfilterable_bindings[MAX_SET_COUNT] = {};
    const dmArray<ShaderResourceBinding>& resources = program->m_BaseProgram.m_ShaderMeta.m_Textures;
    for (uint32_t i = 0; i < resources.Size(); ++i)
    {
        const ShaderResourceBinding& resource = resources[i];
        // Compute layouts already use non-filtering bindings.
        if (resource.m_StageFlags & SHADER_STAGE_FLAG_COMPUTE)
        {
            continue;
        }

        ProgramResourceBinding* binding = WebGPUGetAssociatedTextureBinding(program,
                                                                            &program->m_BaseProgram.m_ResourceBindings[resource.m_Set][resource.m_Binding]);
        switch (binding->m_Res->m_Type.m_ShaderType)
        {
            case ShaderDesc::SHADER_TYPE_IMAGE2D:
            case ShaderDesc::SHADER_TYPE_UIMAGE2D:
            case ShaderDesc::SHADER_TYPE_UTEXTURE2D:
            {
                // Storage images and integer textures have no sampler support.
                // Preserve their declared storage/integer binding types.
                continue;
            }
            default:
            {
                break;
            }
        }

        WebGPUTexture* texture = context->m_CurrentTextureUnits[binding->m_TextureUnit];
        if (!WebGPUIsTextureBindable(texture))
        {
            continue;
        }

        const bool float32_color = texture->m_Format == WGPUTextureFormat_R32Float ||
                                   texture->m_Format == WGPUTextureFormat_RG32Float ||
                                   texture->m_Format == WGPUTextureFormat_RGBA32Float;
        if (texture->m_Base.m_Format == TEXTURE_FORMAT_DEPTH || (float32_color && !context->m_Float32Filterable))
        {
            unfilterable_bindings[resource.m_Set] |= 1u << resource.m_Binding;
        }
    }

    if (memcmp(WebGPUGetProgramLayout(program).m_UnfilterableBindings, unfilterable_bindings, sizeof(unfilterable_bindings)) == 0)
    {
        return;
    }

    uint32_t layout_index = 0;
    for (; layout_index < program->m_Layouts.Size(); ++layout_index)
    {
        if (memcmp(program->m_Layouts[layout_index].m_UnfilterableBindings, unfilterable_bindings, sizeof(unfilterable_bindings)) == 0)
        {
            break;
        }
    }

    if (layout_index == program->m_Layouts.Size())
    {
        WebGPUCreateProgramLayoutVariant(context, program, unfilterable_bindings);
    }

    program->m_LayoutIndex = layout_index;
    for (uint32_t set = 0; set < program->m_BaseProgram.m_MaxSet; ++set)
    {
        program->m_BindGroupIndices[set] = INVALID_BIND_GROUP_INDEX;
    }
}

static void WebGPUHashBindGroupEntry(HashState64* state, const WGPUBindGroupEntry& entry)
{
    // Hash fields explicitly: descriptor padding can change when a group is selected again after Flip.
    const uint64_t key[] = {
        (uintptr_t)entry.nextInChain,
        entry.binding,
        (uintptr_t)entry.buffer,
        entry.offset,
        entry.size,
        (uintptr_t)entry.sampler,
        (uintptr_t)entry.textureView,
    };
    dmHashUpdateBuffer64(state, key, sizeof(key));
}

static void WebGPUUpdateBindGroups(WebGPUContext* context)
{
    WebGPUUpdateTextureBindingLayouts(context);
    const WebGPUProgramLayout& layout = WebGPUGetProgramLayout(context->m_CurrentProgram);
    for (int set = 0; set < context->m_CurrentProgram->m_BaseProgram.m_MaxSet; ++set)
    {
        if (!layout.m_BindGroupLayouts[set])
        {
            continue;
        }
        if (context->m_CurrentProgram->m_BindGroupIndices[set] != INVALID_BIND_GROUP_INDEX)
        {
            context->m_BindGroupPool->Get(context->m_CurrentProgram->m_BindGroupIndices[set]).m_LastUsedFrame = context->m_BindGroupCacheFrame;
            continue;
        }

        HashState64 bindgroup_hash_state;
        dmHashInit64(&bindgroup_hash_state, false);
        dmHashUpdateBuffer64(&bindgroup_hash_state, &set, sizeof(set));
        dmHashUpdateBuffer64(&bindgroup_hash_state, &layout.m_Hash, sizeof(layout.m_Hash));

#if defined(DM_GRAPHICS_WEBGPU2)
        WGPUBindGroupDescriptor desc = WGPU_BIND_GROUP_DESCRIPTOR_INIT;
#else
        WGPUBindGroupDescriptor desc = {};
#endif
        WGPUBindGroupEntry entries[MAX_BINDINGS_PER_SET_COUNT];
        bool uses_storage_texture = false;
        for (int binding = 0; binding < context->m_CurrentProgram->m_BaseProgram.m_MaxBinding; ++binding)
        {
            ProgramResourceBinding& pgm_res = context->m_CurrentProgram->m_BaseProgram.m_ResourceBindings[set][binding];
            if (pgm_res.m_Res == NULL)
                continue;
#if defined(DM_GRAPHICS_WEBGPU2)
            entries[desc.entryCount]         = WGPU_BIND_GROUP_ENTRY_INIT;
#else
            entries[desc.entryCount]         = {};
#endif
            entries[desc.entryCount].binding = pgm_res.m_Res->m_Binding;
            switch (pgm_res.m_Res->m_BindingFamily)
            {
                case BINDING_FAMILY_TEXTURE: {
                    ProgramResourceBinding* texture_binding = WebGPUGetAssociatedTextureBinding(context->m_CurrentProgram, &pgm_res);
                    WebGPUTexture* texture = context->m_CurrentTextureUnits[texture_binding->m_TextureUnit];
                    if (!WebGPUIsTextureBindable(texture))
                    {
                        switch (pgm_res.m_Res->m_Type.m_ShaderType)
                        {
                            case ShaderDesc::SHADER_TYPE_RENDER_PASS_INPUT:
                            case ShaderDesc::SHADER_TYPE_TEXTURE2D:
                            case ShaderDesc::SHADER_TYPE_SAMPLER:
                            case ShaderDesc::SHADER_TYPE_SAMPLER2D:
                                texture = context->m_DefaultTexture2D;
                                break;
                            case ShaderDesc::SHADER_TYPE_TEXTURE2D_ARRAY:
                            case ShaderDesc::SHADER_TYPE_SAMPLER2D_ARRAY:
                                texture = context->m_DefaultTexture2DArray;
                                break;
                            case ShaderDesc::SHADER_TYPE_TEXTURE_CUBE:
                            case ShaderDesc::SHADER_TYPE_SAMPLER_CUBE:
                                texture = context->m_DefaultTextureCubeMap;
                                break;
                            case ShaderDesc::SHADER_TYPE_UTEXTURE2D:
                                texture = context->m_DefaultTexture2D32UI;
                                break;
                            case ShaderDesc::SHADER_TYPE_IMAGE2D:
                            case ShaderDesc::SHADER_TYPE_UIMAGE2D:
                                texture = context->m_DefaultStorageImage2D;
                                break;
                            default:
                                assert(false);
                        }
                    }
                    if (pgm_res.m_Res->m_Type.m_ShaderType == ShaderDesc::SHADER_TYPE_SAMPLER)
                    {
                        assert(texture->m_Sampler);
                        entries[desc.entryCount].sampler = texture->m_Sampler;
                    }
                    else
                    {
                        assert(texture->m_TextureView);
                        entries[desc.entryCount].textureView = texture->m_TextureView;
                        // A sampled texture can also be bound for storage writes later.
                        uses_storage_texture |= (texture->m_UsageFlags & WGPUTextureUsage_StorageBinding) != 0;
                    }
                    break;
                }
                case BINDING_FAMILY_STORAGE_BUFFER: {
                    WebGPUStorageBuffer* buffer = context->m_CurrentStorageBuffers[set][binding];
                    assert(buffer);
                    WebGPUEnsureStorageBuffer(context, buffer);
                    entries[desc.entryCount].buffer = buffer->m_Buffer;
                    entries[desc.entryCount].offset = 0;
                    entries[desc.entryCount].size = buffer->m_Base.m_Size;
                    break;
                }
                case BINDING_FAMILY_UNIFORM_BUFFER: {
#if defined(DM_GRAPHICS_WEBGPU2)
                    const uint32_t ubo_alignment = context->m_DeviceLimits.minUniformBufferOffsetAlignment;
#else
                    const uint32_t ubo_alignment = context->m_DeviceLimits.limits.minUniformBufferOffsetAlignment;
#endif
                    WebGPUUniformBuffer* bound_ubo = context->m_CurrentUniformBuffers[set][binding];

                    if (bound_ubo)
                    {
                        UniformBufferLayout* pgm_layout = (UniformBufferLayout*) pgm_res.m_BindingUserData;
                        if (!IsUniformBufferLayoutCompatible(bound_ubo->m_BaseUniformBuffer.m_Layout, bound_ubo->m_BaseUniformBuffer.m_Size, *pgm_layout, pgm_res.m_Res->m_BindingInfo.m_BlockSize))
                        {
                            dmLogWarning("Uniform buffer with hash %d has an incompatible layout with the currently bound program at the shader binding '%s' (hash=%d)",
                                bound_ubo->m_BaseUniformBuffer.m_Layout,
                                pgm_res.m_Res->m_Name,
                                *pgm_layout);

                            // Fallback to the scratch buffer uniform setup
                            WebGPUDisableUniformBuffer((HContext) context, (HUniformBuffer) bound_ubo);
                            bound_ubo = 0;
                        }
                    }

                    if (bound_ubo)
                    {
                        WebGPUEnsureUniformBuffer(context, bound_ubo);
                        entries[desc.entryCount].buffer = bound_ubo->m_Buffer;
                        entries[desc.entryCount].offset = 0;
                        entries[desc.entryCount].size   = bound_ubo->m_BaseUniformBuffer.m_Size;
                    }
                    else
                    {
                        // TODO: We can clean this up a little bit, we do a lot of lookups for no good reason here.
                        if (context->m_CurrentScratchUniforms.m_Allocs.Size() == 0 ||
                            context->m_CurrentScratchUniforms.m_Allocs[context->m_CurrentScratchUniforms.m_Alloc]->m_Size <
                            context->m_CurrentScratchUniforms.m_Allocs[context->m_CurrentScratchUniforms.m_Alloc]->m_Used + pgm_res.m_Res->m_BindingInfo.m_BlockSize)
                        {
                            if (context->m_CurrentScratchUniforms.m_Allocs.Size() > context->m_CurrentScratchUniforms.m_Alloc + 1)
                            {
                                ++context->m_CurrentScratchUniforms.m_Alloc;
                                assert(context->m_CurrentScratchUniforms.m_Allocs[context->m_CurrentScratchUniforms.m_Alloc]->m_Size >= pgm_res.m_Res->m_BindingInfo.m_BlockSize);
                            }
                            else
                            {
                                WebGPUScratchUniformBuffer::Alloc* alloc = new WebGPUScratchUniformBuffer::Alloc();
                                {
#if defined(DM_GRAPHICS_WEBGPU2)
                                    WGPUBufferDescriptor desc = WGPU_BUFFER_DESCRIPTOR_INIT;
#else
                                    WGPUBufferDescriptor desc = {};
#endif
                                    desc.usage                = WGPUBufferUsage_Uniform | WGPUBufferUsage_CopyDst;
                                    desc.size                 = std::max(uint16_t(16 * 1024), pgm_res.m_Res->m_BindingInfo.m_BlockSize);
                                    alloc->m_Buffer           = WebGPUCreateBuffer(context, desc, MEMORY_TYPE_UNIFORM_BUFFER);
                                    alloc->m_Size             = desc.size;
                                }
                                if (context->m_CurrentScratchUniforms.m_Allocs.Full())
                                {
                                    context->m_CurrentScratchUniforms.m_Allocs.OffsetCapacity(4);
                                }
                                context->m_CurrentScratchUniforms.m_Alloc = context->m_CurrentScratchUniforms.m_Allocs.Size();
                                context->m_CurrentScratchUniforms.m_Allocs.Push(alloc);
                            }
                        }
                        entries[desc.entryCount].buffer = context->m_CurrentScratchUniforms.m_Allocs[context->m_CurrentScratchUniforms.m_Alloc]->m_Buffer;
                        entries[desc.entryCount].offset = context->m_CurrentScratchUniforms.m_Allocs[context->m_CurrentScratchUniforms.m_Alloc]->m_Used;
                        entries[desc.entryCount].size   = pgm_res.m_Res->m_BindingInfo.m_BlockSize;
                        wgpuQueueWriteBuffer(context->m_Queue, entries[desc.entryCount].buffer, entries[desc.entryCount].offset, context->m_CurrentProgram->m_UniformData + pgm_res.m_UniformBufferOffset, entries[desc.entryCount].size);
                        context->m_CurrentScratchUniforms.m_Allocs[context->m_CurrentScratchUniforms.m_Alloc]->m_Used += DM_ALIGN(pgm_res.m_Res->m_BindingInfo.m_BlockSize, ubo_alignment);
                    }
                    break;
                }
                case BINDING_FAMILY_GENERIC:
                {
                    assert(false);
                    break;
                }
            }

            WebGPUHashBindGroupEntry(&bindgroup_hash_state, entries[desc.entryCount]);
            ++desc.entryCount;
        }

        const uint64_t bindgroup_hash = dmHashFinal64(&bindgroup_hash_state);
        if (uint32_t* cached_bindgroup = context->m_BindGroupCache.Get(bindgroup_hash))
        {
            context->m_CurrentProgram->m_BindGroupIndices[set] = *cached_bindgroup;
            context->m_BindGroupPool->Get(*cached_bindgroup).m_LastUsedFrame = context->m_BindGroupCacheFrame;
        }
        else
        {
            desc.entries            = entries;
            desc.layout             = layout.m_BindGroupLayouts[set];
            if (context->m_BindGroupPool->Full())
            {
                context->m_BindGroupPool->SetCapacity(context->m_BindGroupPool->Capacity() * 2);
            }
            const uint32_t group_index = context->m_BindGroupPool->Alloc();
            WebGPUBindGroup* bindgroup = &context->m_BindGroupPool->Get(group_index);
            bindgroup->m_BindGroup = wgpuDeviceCreateBindGroup(context->m_Device, &desc);
            bindgroup->m_LastUsedFrame = context->m_BindGroupCacheFrame;
            bindgroup->m_UsesStorageTexture = uses_storage_texture;
            if (context->m_BindGroupCache.Full())
            {
                // Scale the bucket count with capacity instead of rehashing into 32 buckets.
                context->m_BindGroupCache.SetCapacity(context->m_BindGroupCache.Capacity() * 2);
            }
            context->m_BindGroupCache.Put(bindgroup_hash, group_index);
            context->m_CurrentProgram->m_BindGroupIndices[set] = group_index;
        }
    }
}

static bool WebGPUSetupComputePipeline(WebGPUContext* context)
{
    TRACE_CALL;
    // Programs without a resource recreate path stay unusable after a device loss, as with OpenGL
    if (WebGPUIsStale(context->m_CurrentProgram->m_DeviceGeneration))
    {
        return false;
    }

    WebGPUBeginComputePass(context);
    WebGPUUpdateBindGroups(context);

    // Get the pipeline for the active draw state
    WGPUComputePipeline pipeline = WebGPUGetOrCreateComputePipeline(context, context->m_CurrentProgram, false);
    if (!pipeline)
    {
        return false;
    }
    if (pipeline != context->m_CurrentComputePass.m_Pipeline)
    {
        wgpuComputePassEncoderSetPipeline(context->m_CurrentComputePass.m_Encoder, pipeline);
        context->m_CurrentComputePass.m_Pipeline = pipeline;
    }

    // Set the bind groups
    for (int set = 0; set < context->m_CurrentProgram->m_BaseProgram.m_MaxSet; ++set)
    {
        const uint32_t group_index = context->m_CurrentProgram->m_BindGroupIndices[set];
        if (group_index != INVALID_BIND_GROUP_INDEX)
        {
            wgpuComputePassEncoderSetBindGroup(context->m_CurrentComputePass.m_Encoder, set, context->m_BindGroupPool->Get(group_index).m_BindGroup, 0, 0);
        }
    }
    return true;
}

static bool WebGPUIsDrawStale(WebGPUContext* context, WebGPUBuffer* indexBuffer)
{
    if (WebGPUIsStale(context->m_CurrentProgram->m_DeviceGeneration))
    {
        return true;
    }

    if (indexBuffer && indexBuffer->m_Buffer && WebGPUIsStale(indexBuffer->m_DeviceGeneration))
    {
        return true;
    }

    for (int slot = 0; slot < MAX_VERTEX_BUFFERS; ++slot)
    {
        WebGPUBuffer* vertex_buffer = context->m_CurrentVertexBuffers[slot];
        VertexDeclaration* declaration = context->m_CurrentVertexDeclaration[slot];
        if (vertex_buffer && declaration && declaration->m_StreamCount && vertex_buffer->m_Buffer && WebGPUIsStale(vertex_buffer->m_DeviceGeneration))
        {
            return true;
        }
    }

    return false;
}

static bool WebGPUSetupRenderPipeline(WebGPUContext* context, WebGPUBuffer* indexBuffer, Type indexBufferType)
{
    TRACE_CALL;
    // Static buffers and programs without a resource recreate path skip their draws after a device loss
    if (WebGPUIsDrawStale(context, indexBuffer))
    {
        return false;
    }

    const dmArray<ShaderResourceBinding>& resources = context->m_CurrentProgram->m_BaseProgram.m_ShaderMeta.m_StorageBuffers;
    // A render pass is one WebGPU usage scope. Conflicting storage accesses,
    // including two writable draws, need separate scopes for ordered results.
    for (uint32_t i = 0; i < resources.Size(); ++i)
    {
        const ShaderResourceBinding& resource = resources[i];
        WebGPUStorageBuffer* buffer = context->m_CurrentStorageBuffers[resource.m_Set][resource.m_Binding];
        const uint8_t access = resource.m_AccessFlags ? resource.m_AccessFlags : SHADER_RESOURCE_ACCESS_READ | SHADER_RESOURCE_ACCESS_WRITE;
        bool                         vertex_read = buffer && buffer->m_VertexBuffer.m_LastRenderPass == context->m_RenderPasses;
        if (buffer && context->m_CurrentRenderPass.m_Encoder &&
            ((buffer->m_LastRenderPass == context->m_RenderPasses && ((access | buffer->m_RenderPassAccess) & SHADER_RESOURCE_ACCESS_WRITE)) ||
             (vertex_read && (access & SHADER_RESOURCE_ACCESS_WRITE))))
        {
            WebGPUEndRenderPass(context);
            break;
        }
    }
    WebGPUBeginRenderPass(context, 0, 0, 0, 0);
    for (uint32_t i = 0; i < resources.Size(); ++i)
    {
        const ShaderResourceBinding& resource = resources[i];
        WebGPUStorageBuffer* buffer = context->m_CurrentStorageBuffers[resource.m_Set][resource.m_Binding];
        if (buffer)
        {
            if (buffer->m_LastRenderPass != context->m_RenderPasses)
                buffer->m_RenderPassAccess = 0;
            buffer->m_LastRenderPass = context->m_RenderPasses;
            buffer->m_RenderPassAccess |= resource.m_AccessFlags ? resource.m_AccessFlags : SHADER_RESOURCE_ACCESS_READ | SHADER_RESOURCE_ACCESS_WRITE;
        }
    }
    WebGPUUpdateBindGroups(context);

    // Get the pipeline for the active draw state
    WGPURenderPipeline pipeline = WebGPUGetOrCreateRenderPipeline(context);
    if (pipeline != context->m_CurrentRenderPass.m_Pipeline)
    {
        wgpuRenderPassEncoderSetPipeline(context->m_CurrentRenderPass.m_Encoder, pipeline);
        context->m_CurrentRenderPass.m_Pipeline = pipeline;
    }

    // Set the indexbuffer
    if (indexBuffer && indexBuffer->m_Buffer != context->m_CurrentRenderPass.m_IndexBuffer)
    {
        assert(indexBufferType == TYPE_UNSIGNED_SHORT || indexBufferType == TYPE_UNSIGNED_INT);
        wgpuRenderPassEncoderSetIndexBuffer(context->m_CurrentRenderPass.m_Encoder, indexBuffer->m_Buffer, indexBufferType == TYPE_UNSIGNED_INT ? WGPUIndexFormat_Uint32 : WGPUIndexFormat_Uint16, 0, WGPU_WHOLE_SIZE);
        context->m_CurrentRenderPass.m_IndexBuffer = indexBuffer->m_Buffer;
        indexBuffer->m_LastRenderPass = context->m_RenderPasses;
    }

    // Set the vertexbuffer(s)
    for (int slot = 0, binding = 0; slot < MAX_VERTEX_BUFFERS; ++slot)
    {
        WebGPUBuffer* vertex_buffer = context->m_CurrentVertexBuffers[slot];
        const uint64_t buffer_offset = context->m_CurrentVertexBufferOffsets[slot];
        VertexDeclaration* declaration = context->m_CurrentVertexDeclaration[slot];
        if (!vertex_buffer || !declaration || !declaration->m_StreamCount)
            continue;

        if (vertex_buffer->m_Buffer != context->m_CurrentRenderPass.m_VertexBuffers[binding] ||
            buffer_offset != context->m_CurrentRenderPass.m_VertexBufferOffsets[binding])
        {
            assert(buffer_offset <= vertex_buffer->m_Used);
            wgpuRenderPassEncoderSetVertexBuffer(context->m_CurrentRenderPass.m_Encoder, binding, vertex_buffer->m_Buffer, buffer_offset, vertex_buffer->m_Used - buffer_offset);
            context->m_CurrentRenderPass.m_VertexBuffers[binding]       = vertex_buffer->m_Buffer;
            context->m_CurrentRenderPass.m_VertexBufferOffsets[binding] = buffer_offset;
            vertex_buffer->m_LastRenderPass = context->m_RenderPasses;
        }
        ++binding;
    }

    // Set the bind groups
    for (int set = 0; set < context->m_CurrentProgram->m_BaseProgram.m_MaxSet; ++set)
    {
        const uint32_t group_index = context->m_CurrentProgram->m_BindGroupIndices[set];
        if (group_index != INVALID_BIND_GROUP_INDEX)
        {
            const WebGPUBindGroup& group = context->m_BindGroupPool->Get(group_index);
            if (group.m_BindGroup != context->m_CurrentRenderPass.m_BindGroups[set])
            {
                wgpuRenderPassEncoderSetBindGroup(context->m_CurrentRenderPass.m_Encoder, set, group.m_BindGroup, 0, 0);
                context->m_CurrentRenderPass.m_BindGroups[set] = group.m_BindGroup;
                // Usages from previous bindings remain until the pass ends.
                context->m_CurrentRenderPass.m_UsesStorageTexture |= group.m_UsesStorageTexture;
            }
        }
    }

    return true;
}

static void WebGPUDrawElements(HContext _context, PrimitiveType prim_type, uint32_t first, uint32_t count, Type type, HIndexBuffer index_buffer, uint32_t instance_count)
{
    TRACE_CALL;
    assert(_context);
    assert(index_buffer);
    WebGPUContext* context                         = (WebGPUContext*)_context;
    if (context->m_FrameBegun && !WebGPUIsFrameValid(context))
    {
        return;
    }

    context->m_CurrentPipelineState.m_PrimtiveType = prim_type;
    if (!WebGPUSetupRenderPipeline(context, (WebGPUBuffer*)index_buffer, type))
    {
        return;
    }

    wgpuRenderPassEncoderDrawIndexed(context->m_CurrentRenderPass.m_Encoder, count, dmMath::Max(1u, instance_count), first / (type == TYPE_UNSIGNED_SHORT ? 2 : 4), 0, 0);
}

static HVertexBuffer WebGPUGetStorageBufferVertexView(HContext context, HStorageBuffer storage_buffer)
{
    WebGPUStorageBuffer* buffer = (WebGPUStorageBuffer*)storage_buffer;
    WebGPUEnsureStorageBuffer((WebGPUContext*)context, buffer);
    buffer->m_VertexBuffer.m_Buffer = buffer->m_Buffer;
    buffer->m_VertexBuffer.m_Used = buffer->m_Base.m_Size;
    buffer->m_VertexBuffer.m_DeviceGeneration = buffer->m_DeviceGeneration;
    return (HVertexBuffer)&buffer->m_VertexBuffer;
}

static void WebGPUDrawElementsIndirect(HContext _context, PrimitiveType primitive, Type index_type, HIndexBuffer indices, HStorageBuffer arguments, uint32_t offset)
{
    WebGPUContext*       context = (WebGPUContext*)_context;
    WebGPUStorageBuffer* buffer = (WebGPUStorageBuffer*)arguments;
    if (context->m_FrameBegun && !WebGPUIsFrameValid(context))
    {
        return;
    }

    if (context->m_CurrentRenderPass.m_Encoder && buffer->m_LastRenderPass == context->m_RenderPasses &&
        (buffer->m_RenderPassAccess & SHADER_RESOURCE_ACCESS_WRITE))
    {
        WebGPUEndRenderPass(context);
    }

    context->m_CurrentPipelineState.m_PrimtiveType = primitive;
    if (!WebGPUSetupRenderPipeline(context, (WebGPUBuffer*)indices, index_type))
    {
        return;
    }

    WebGPUEnsureStorageBuffer(context, buffer);
    buffer->m_LastRenderPass = context->m_RenderPasses;
    buffer->m_RenderPassAccess = SHADER_RESOURCE_ACCESS_READ;
    wgpuRenderPassEncoderDrawIndexedIndirect(context->m_CurrentRenderPass.m_Encoder, buffer->m_Buffer, offset);
}

static void WebGPUDraw(HContext _context, PrimitiveType prim_type, uint32_t first, uint32_t count, uint32_t instance_count)
{
    TRACE_CALL;
    assert(_context);
    WebGPUContext* context                         = (WebGPUContext*)_context;
    if (context->m_FrameBegun && !WebGPUIsFrameValid(context))
    {
        return;
    }

    context->m_CurrentPipelineState.m_PrimtiveType = prim_type;
    if (!WebGPUSetupRenderPipeline(context, NULL, TYPE_BYTE))
    {
        return;
    }

    wgpuRenderPassEncoderDraw(context->m_CurrentRenderPass.m_Encoder, count, dmMath::Max(1u, instance_count), first, 0);
}

static void WebGPUDispatchCompute(HContext _context, uint32_t group_count_x, uint32_t group_count_y, uint32_t group_count_z)
{
    TRACE_CALL;
    WebGPUContext* context = (WebGPUContext*)_context;
    if (!WebGPUSetupComputePipeline(context))
    {
        return;
    }

    wgpuComputePassEncoderDispatchWorkgroups(context->m_CurrentComputePass.m_Encoder, group_count_x, group_count_y, group_count_z);
}

static bool WebGPUCreateShaderModuleFromDDF(WebGPUContext* context, WebGPUShaderModule* shader, ShaderDesc::Shader* ddf)
{
    TRACE_CALL;
    {
        static const char* FLIPPED_ENTRY_POINT_MARKER = "// defold-webgpu-flipped-entry-point: ";
        char* tmpMemoryBuffer = (char*) malloc(ddf->m_Source.m_Count + 1);
        memcpy(tmpMemoryBuffer, ddf->m_Source.m_Data, ddf->m_Source.m_Count);
        tmpMemoryBuffer[ddf->m_Source.m_Count] = '\0';

        const char* flipped_entry_point = strstr(tmpMemoryBuffer, FLIPPED_ENTRY_POINT_MARKER);
        if (flipped_entry_point)
        {
            flipped_entry_point += strlen(FLIPPED_ENTRY_POINT_MARKER);
            const char* entry_point_end = flipped_entry_point;
            while ((*entry_point_end >= 'a' && *entry_point_end <= 'z') ||
                   (*entry_point_end >= 'A' && *entry_point_end <= 'Z') ||
                   (*entry_point_end >= '0' && *entry_point_end <= '9') ||
                    *entry_point_end == '_')
            {
                ++entry_point_end;
            }
            const size_t entry_point_length = entry_point_end - flipped_entry_point;
            if (entry_point_length)
            {
                shader->m_FlippedEntryPoint = (char*) malloc(entry_point_length + 1);
                memcpy(shader->m_FlippedEntryPoint, flipped_entry_point, entry_point_length);
                shader->m_FlippedEntryPoint[entry_point_length] = '\0';
            }
        }

#if defined(DM_GRAPHICS_WEBGPU2)
        WGPUShaderModuleDescriptor shader_desc = WGPU_SHADER_MODULE_DESCRIPTOR_INIT;
        WGPUShaderSourceWGSL wgsl = WGPU_SHADER_SOURCE_WGSL_INIT;
        wgsl.code.data            = tmpMemoryBuffer;
        wgsl.code.length          = strlen(tmpMemoryBuffer);
#else
        WGPUShaderModuleDescriptor shader_desc = {};
        WGPUShaderModuleWGSLDescriptor wgsl    = { { shader_desc.nextInChain, WGPUSType_ShaderModuleWGSLDescriptor }, (const char*) tmpMemoryBuffer };
#endif
        shader_desc.nextInChain                = (WGPUChainedStruct*)&wgsl;
        shader->m_Module                       = wgpuDeviceCreateShaderModule(context->m_Device, &shader_desc);

        free(tmpMemoryBuffer);
    }
    {
        HashState64 shader_hash_state;
        dmHashInit64(&shader_hash_state, false);
        dmHashUpdateBuffer64(&shader_hash_state, ddf->m_Source.m_Data, (uint32_t)ddf->m_Source.m_Count);
        shader->m_Hash = dmHashFinal64(&shader_hash_state);
    }
    // JG: This will never return false?
    return true;
}

static void WebGPUDestroyShader(WebGPUShaderModule* shader)
{
    TRACE_CALL;
    wgpuShaderModuleRelease(shader->m_Module);
    shader->m_Module = NULL;
    free(shader->m_FlippedEntryPoint);
    shader->m_FlippedEntryPoint = NULL;
}

static void WebGPUInitializeProgramResources(WebGPUContext* context, WebGPUProgram* program, ProgramResourceBindingsInfo& info)
{
    TRACE_CALL;
    ShaderMeta& meta = program->m_BaseProgram.m_ShaderMeta;
    program->m_BaseProgram.m_UniformBufferLayouts.SetSize(0);
    program->m_BaseProgram.m_UniformBufferLayouts.SetCapacity(meta.m_UniformBuffers.Capacity());

#if defined(DM_GRAPHICS_WEBGPU2)
    const uint32_t ubo_alignment = context->m_DeviceLimits.minUniformBufferOffsetAlignment;
#else
    const uint32_t ubo_alignment = context->m_DeviceLimits.limits.minUniformBufferOffsetAlignment;
#endif
    uint32_t initialized_bindings[MAX_SET_COUNT] = {};
    dmArray<ShaderResourceBinding>* resources[] = { &meta.m_UniformBuffers, &meta.m_StorageBuffers, &meta.m_Textures };
    for (uint32_t list = 0; list < DM_ARRAY_SIZE(resources); ++list)
    {
        for (uint32_t i = 0; i < resources[list]->Size(); ++i)
        {
            ShaderResourceBinding& res = (*resources[list])[i];
            assert(res.m_Set < MAX_SET_COUNT);
            assert(res.m_Binding < MAX_BINDINGS_PER_SET_COUNT);
            const uint32_t binding_bit = 1u << res.m_Binding;
            if (initialized_bindings[res.m_Set] & binding_bit)
            {
                continue;
            }

            initialized_bindings[res.m_Set] |= binding_bit;

            ProgramResourceBinding& binding = program->m_BaseProgram.m_ResourceBindings[res.m_Set][res.m_Binding];
            binding.m_Res = &res;
            binding.m_TypeInfos = &meta.m_TypeInfos;
            switch (res.m_BindingFamily)
            {
                case BINDING_FAMILY_TEXTURE:
                {
                    if (res.m_Type.m_ShaderType == ShaderDesc::SHADER_TYPE_SAMPLER)
                    {
                        // Resolve the sampler to its associated texture unit
                        // after all texture resources have been assigned.
                        info.m_SamplerCount++;
                    }
                    else
                    {
                        binding.m_TextureUnit = info.m_TextureCount++;
                    }

                    break;
                }
                case BINDING_FAMILY_STORAGE_BUFFER:
                {
                    binding.m_StorageBufferUnit = info.m_StorageBufferCount++;
                    break;
                }
                case BINDING_FAMILY_UNIFORM_BUFFER:
                {
                    assert(res.m_Type.m_UseTypeIndex);
                    binding.m_UniformBufferOffset = info.m_UniformDataSize;
                    binding.m_BindingUserData = AddUniformBufferLayout(&program->m_BaseProgram, &res, meta.m_TypeInfos.Begin(), meta.m_TypeInfos.Size());
                    info.m_UniformBufferCount++;
                    info.m_UniformDataSize += res.m_BindingInfo.m_BlockSize;
                    info.m_UniformDataSizeAligned += DM_ALIGN(res.m_BindingInfo.m_BlockSize, ubo_alignment);
                    break;
                }
                case BINDING_FAMILY_GENERIC:
                {
                    break;
                }
            }

            info.m_MaxSet = dmMath::Max(info.m_MaxSet, (uint32_t)(res.m_Set + 1));
            info.m_MaxBinding = dmMath::Max(info.m_MaxBinding, (uint32_t)(res.m_Binding + 1));
        }
    }
}

static void WebGPUUpdateProgramLayouts(WebGPUContext* context, WebGPUProgram* program)
{
    TRACE_CALL;

    ProgramResourceBindingsInfo binding_info = {};
    WGPUBindGroupLayoutEntry bindings[MAX_SET_COUNT][MAX_BINDINGS_PER_SET_COUNT] = {};
    WebGPUInitializeProgramResources(context, program, binding_info);
    WebGPUBuildBindGroupLayoutEntries(program->m_BaseProgram.m_ShaderMeta, bindings);

    program->m_UniformData = new uint8_t[binding_info.m_UniformDataSize];
    memset(program->m_UniformData, 0, binding_info.m_UniformDataSize);
    program->m_UniformDataSizeAligned = binding_info.m_UniformDataSizeAligned;
    program->m_UniformBufferCount     = binding_info.m_UniformBufferCount;
    program->m_StorageBufferCount     = binding_info.m_StorageBufferCount;
    program->m_TextureSamplerCount    = binding_info.m_TextureCount;
    program->m_TotalResourcesCount    = binding_info.m_UniformBufferCount + binding_info.m_TextureCount + binding_info.m_SamplerCount + binding_info.m_StorageBufferCount; // num actual descriptors
    program->m_BaseProgram.m_MaxSet     = binding_info.m_MaxSet;
    program->m_BaseProgram.m_MaxBinding = binding_info.m_MaxBinding;

    WebGPUProgramLayout layout = {};
    layout.m_Hash = program->m_Hash;
    WebGPUCreateProgramLayout(context, program, bindings, layout);
    program->m_Layouts.SetCapacity(1);
    program->m_Layouts.Push(layout);
    program->m_LayoutIndex = 0;
    program->m_DeviceGeneration = context->m_DeviceGeneration;

    BuildUniforms(&program->m_BaseProgram, true, false);
}

static void WebGPUCreateComputeProgram(WebGPUContext* context, WebGPUProgram* program, WebGPUShaderModule* compute_module)
{
    program->m_ComputeModule = compute_module;
    program->m_Hash          = compute_module->m_Hash;
    WebGPUUpdateProgramLayouts(context, program);
}

static void WebGPUCreateGraphicsProgram(WebGPUContext* context, WebGPUProgram* program, WebGPUShaderModule* vertex_module, WebGPUShaderModule* fragment_module)
{
    TRACE_CALL;
    program->m_VertexModule   = vertex_module;
    program->m_FragmentModule = fragment_module;
    {
        HashState64 program_hash;
        dmHashInit64(&program_hash, false);

        for (uint32_t i=0; i < program->m_BaseProgram.m_ShaderMeta.m_Inputs.Size(); i++)
        {
            if (program->m_BaseProgram.m_ShaderMeta.m_Inputs[i].m_StageFlags & SHADER_STAGE_FLAG_VERTEX)
            {
                dmHashUpdateBuffer64(&program_hash, &program->m_BaseProgram.m_ShaderMeta.m_Inputs[i].m_Binding, sizeof(program->m_BaseProgram.m_ShaderMeta.m_Inputs[i].m_Binding));
            }
        }

        dmHashUpdateBuffer64(&program_hash, &vertex_module->m_Hash, sizeof(vertex_module->m_Hash));
        dmHashUpdateBuffer64(&program_hash, &fragment_module->m_Hash, sizeof(fragment_module->m_Hash));
        program->m_Hash = dmHashFinal64(&program_hash);
    }
    WebGPUUpdateProgramLayouts(context, program);
}

static HProgram WebGPUNewProgram(HContext _context, ShaderDesc* ddf, char* error_buffer, uint32_t error_buffer_size)
{
    TRACE_CALL;

    ShaderDesc::Shader* ddf_vp = 0x0;
    ShaderDesc::Shader* ddf_fp = 0x0;
    ShaderDesc::Shader* ddf_cp = 0x0;

    if (!GetShaderProgram(_context, ddf, &ddf_vp, &ddf_fp, &ddf_cp))
    {
        return 0;
    }

    WebGPUProgram* program = new WebGPUProgram;
    WebGPUContext* context = (WebGPUContext*) _context;

    CreateShaderMeta(&ddf->m_Reflection, &program->m_BaseProgram);

    if (ddf_cp)
    {
        WebGPUShaderModule* compute_module = new WebGPUShaderModule;
        memset(compute_module, 0, sizeof(WebGPUShaderModule));

        WebGPUCreateShaderModuleFromDDF(context, compute_module, ddf_cp);
        WebGPUCreateComputeProgram(context, program, compute_module);
    }
    else
    {
        WebGPUShaderModule* vertex_module = new WebGPUShaderModule;
        memset(vertex_module, 0, sizeof(WebGPUShaderModule));

        WebGPUShaderModule* fragment_module = new WebGPUShaderModule;
        memset(fragment_module, 0, sizeof(WebGPUShaderModule));

        WebGPUCreateShaderModuleFromDDF(context, vertex_module, ddf_vp);
        WebGPUCreateShaderModuleFromDDF(context, fragment_module, ddf_fp);
        WebGPUCreateGraphicsProgram(context, program, vertex_module, fragment_module);
    }

    return (HProgram) program;
}

static void WebGPUDestroyProgram(WebGPUContext* context, WebGPUProgram* program)
{
    TRACE_CALL;
    WebGPUInvalidateBindGroups(context);
    if(program->m_VertexModule) {
        WebGPUDestroyShader(program->m_VertexModule);
        delete program->m_VertexModule;
        program->m_VertexModule = NULL;
    }
    if(program->m_FragmentModule) {
        WebGPUDestroyShader(program->m_FragmentModule);
        delete program->m_FragmentModule;
        program->m_FragmentModule = NULL;
    }
    if(program->m_ComputeModule) {
        WebGPUDestroyShader(program->m_ComputeModule);
        delete program->m_ComputeModule;
        program->m_ComputeModule = NULL;
    }
    if (program->m_UniformData)
    {
        delete[] program->m_UniformData;
        program->m_UniformData = NULL;
    }

    for (uint32_t layout_index = 0; layout_index < program->m_Layouts.Size(); ++layout_index)
    {
        WebGPUProgramLayout& layout = program->m_Layouts[layout_index];
        for (uint32_t set = 0; set < MAX_SET_COUNT; ++set)
        {
            if (layout.m_BindGroupLayouts[set])
            {
                wgpuBindGroupLayoutRelease(layout.m_BindGroupLayouts[set]);
            }
        }

        if (layout.m_PipelineLayout)
        {
            wgpuPipelineLayoutRelease(layout.m_PipelineLayout);
        }
    }

    program->m_Layouts.SetSize(0);
    program->m_LayoutIndex = 0;
    for (uint32_t set = 0; set < MAX_SET_COUNT; ++set)
    {
        // Bind groups are owned and released by the context's pool/cache. Programs only
        // keep borrowed indices to the currently selected cached groups.
        program->m_BindGroupIndices[set] = INVALID_BIND_GROUP_INDEX;
    }
}

static void WebGPUDeleteProgram(HContext _context, HProgram _program)
{
    TRACE_CALL;
    WebGPUContext* context = (WebGPUContext*)_context;
    WebGPUProgram* program = (WebGPUProgram*)_program;
    WebGPUDestroyProgram(context, program);
    if (context->m_CurrentProgram == program)
    {
        context->m_CurrentProgram = NULL;
    }
    delete program;
}

static ShaderDesc::Language WebGPUGetProgramLanguage(HProgram program)
{
    TRACE_CALL;
    (void)program;
    return ShaderDesc::LANGUAGE_WGSL;
}

static bool WebGPUIsShaderLanguageSupported(HContext context, ShaderDesc::Language language, ShaderDesc::ShaderType shader_type)
{
    TRACE_CALL;
    return language == ShaderDesc::LANGUAGE_WGSL;
}

static void WebGPUEnableProgram(HContext _context, HProgram program)
{
    TRACE_CALL;
    WebGPUContext* context     = (WebGPUContext*)_context;
    WebGPUProgram* gpu_program = (WebGPUProgram*)program;

    for (uint32_t set = 0; set < gpu_program->m_BaseProgram.m_MaxSet; ++set)
    {
        gpu_program->m_BindGroupIndices[set] = INVALID_BIND_GROUP_INDEX;
    }

    context->m_CurrentProgram = gpu_program;
}

static void WebGPUDisableProgram(HContext _context)
{
    TRACE_CALL;
    WebGPUContext* context    = (WebGPUContext*)_context;
    context->m_CurrentProgram = NULL;
}

static bool WebGPUReloadProgram(HContext _context, HProgram _program, ShaderDesc* ddf, char* error_buffer, uint32_t error_buffer_size)
{
    TRACE_CALL;

    ShaderDesc::Shader* ddf_vp = 0x0;
    ShaderDesc::Shader* ddf_fp = 0x0;
    ShaderDesc::Shader* ddf_cp = 0x0;

    if (!GetShaderProgram(_context, ddf, &ddf_vp, &ddf_fp, &ddf_cp))
    {
        return 0;
    }

    WebGPUContext* context = (WebGPUContext*)_context;
    WebGPUProgram* program = (WebGPUProgram*)_program;
    WebGPUDestroyProgram(context, program);

    if (ddf_cp)
    {
        WebGPUShaderModule* compute_module = new WebGPUShaderModule;
        memset(compute_module, 0, sizeof(WebGPUShaderModule));

        if (!WebGPUCreateShaderModuleFromDDF(context, compute_module, ddf_cp))
        {
            delete compute_module;
            return false;
        }

        CreateShaderMeta(&ddf->m_Reflection, &program->m_BaseProgram);
        WebGPUCreateComputeProgram(context, program, compute_module);
    }
    else
    {
        WebGPUShaderModule* vertex_module = new WebGPUShaderModule;
        memset(vertex_module, 0, sizeof(WebGPUShaderModule));
        if (!WebGPUCreateShaderModuleFromDDF(context, vertex_module, ddf_vp))
        {
            delete vertex_module;
            return false;
        }

        WebGPUShaderModule* fragment_module = new WebGPUShaderModule;
        memset(fragment_module, 0, sizeof(WebGPUShaderModule));
        if (!WebGPUCreateShaderModuleFromDDF(context, fragment_module, ddf_fp))
        {
            delete vertex_module;
            delete fragment_module;
            return false;
        }

        CreateShaderMeta(&ddf->m_Reflection, &program->m_BaseProgram);
        WebGPUCreateGraphicsProgram(context, program, vertex_module, fragment_module);
    }

    return true;
}

static uint32_t WebGPUGetAttributeCount(HProgram _program)
{
    TRACE_CALL;
    WebGPUProgram* program = (WebGPUProgram*)_program;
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

static void WebGPUGetAttribute(HProgram _program, uint32_t index, dmhash_t* name_hash, Type* type, uint32_t* element_count, uint32_t* num_values, int32_t* location)
{
    TRACE_CALL;
    WebGPUProgram* program = (WebGPUProgram*)_program;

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

static void WebGPUSetConstantV4(HContext _context, const Vector4* data, int count, HUniformLocation base_location)
{
    TRACE_CALL;
    assert(_context);
    WebGPUContext* context = (WebGPUContext*)_context;
    assert(context->m_CurrentProgram);
    assert(base_location != INVALID_UNIFORM_LOCATION);

    const uint32_t set           = UNIFORM_LOCATION_GET_OP0(base_location);
    const uint32_t binding       = UNIFORM_LOCATION_GET_OP1(base_location);
    const uint32_t buffer_offset = UNIFORM_LOCATION_GET_OP2(base_location);
    assert(!(set == UNIFORM_LOCATION_MAX && binding == UNIFORM_LOCATION_MAX));

    const ProgramResourceBinding& pgm_res = context->m_CurrentProgram->m_BaseProgram.m_ResourceBindings[set][binding];
    uint8_t* write_ptr = context->m_CurrentProgram->m_UniformData + pgm_res.m_UniformBufferOffset + buffer_offset;

    if (memcmp(write_ptr, (uint8_t*)data, sizeof(dmVMath::Vector4) * count))
    {
        memcpy(write_ptr, (uint8_t*)data, sizeof(dmVMath::Vector4) * count);
        context->m_CurrentProgram->m_BindGroupIndices[set] = INVALID_BIND_GROUP_INDEX;
    }
}

static void WebGPUSetConstantM4(HContext _context, const Vector4* data, int count, HUniformLocation base_location)
{
    TRACE_CALL;
    assert(_context);
    WebGPUContext* context = (WebGPUContext*)_context;
    assert(context->m_CurrentProgram);
    assert(base_location != INVALID_UNIFORM_LOCATION);

    const uint32_t set           = UNIFORM_LOCATION_GET_OP0(base_location);
    const uint32_t binding       = UNIFORM_LOCATION_GET_OP1(base_location);
    const uint32_t buffer_offset = UNIFORM_LOCATION_GET_OP2(base_location);
    assert(!(set == UNIFORM_LOCATION_MAX && binding == UNIFORM_LOCATION_MAX));

    const ProgramResourceBinding& pgm_res = context->m_CurrentProgram->m_BaseProgram.m_ResourceBindings[set][binding];
    uint8_t* write_ptr = context->m_CurrentProgram->m_UniformData + pgm_res.m_UniformBufferOffset + buffer_offset;

    if (memcmp(write_ptr, (uint8_t*) data, sizeof(dmVMath::Vector4) * 4 * count))
    {
        memcpy(write_ptr, (uint8_t*) data, sizeof(dmVMath::Vector4) * 4 * count);
        context->m_CurrentProgram->m_BindGroupIndices[set] = INVALID_BIND_GROUP_INDEX;
    }
}

static void WebGPUSetSampler(HContext _context, HUniformLocation location, int32_t unit)
{
    TRACE_CALL;
    WebGPUContext* context = (WebGPUContext*)_context;
    assert(context->m_CurrentProgram);
    assert(location != INVALID_UNIFORM_LOCATION);

    const uint32_t set     = UNIFORM_LOCATION_GET_OP0(location);
    const uint32_t binding = UNIFORM_LOCATION_GET_OP1(location);
    assert(!(set == UNIFORM_LOCATION_MAX && binding == UNIFORM_LOCATION_MAX));

    ProgramResourceBinding* texture_binding = WebGPUGetAssociatedTextureBinding(
        context->m_CurrentProgram,
        &context->m_CurrentProgram->m_BaseProgram.m_ResourceBindings[set][binding]);
    if (texture_binding->m_TextureUnit != unit)
    {
        texture_binding->m_TextureUnit = unit;
        // The associated sampler may live in another bind group, so invalidate
        // every group belonging to this program after changing the shared unit.
        for (uint32_t i = 0; i < context->m_CurrentProgram->m_BaseProgram.m_MaxSet; ++i)
        {
            context->m_CurrentProgram->m_BindGroupIndices[i] = INVALID_BIND_GROUP_INDEX;
        }
    }
}

static uint32_t WebGPUGetMaxTextureSize(HContext context)
{
    TRACE_CALL;
#if defined(DM_GRAPHICS_WEBGPU2)
    return ((WebGPUContext*)context)->m_DeviceLimits.maxTextureDimension2D;
#else
    return ((WebGPUContext*)context)->m_DeviceLimits.limits.maxTextureDimension2D;
#endif
}

static HTexture WebGPUNewTexture(HContext _context, const TextureCreationParams& params)
{
    TRACE_CALL;
    WebGPUContext* context = (WebGPUContext*)_context;
    WebGPUTexture* texture = WebGPUNewTextureInternal(params);
    return StoreAssetInContainer(context->m_BaseContext.m_AssetHandleContainer, texture, ASSET_TYPE_TEXTURE);
}

static void WebGPUCleanupBindGroupCache(WebGPUContext* context, const uint64_t* key, uint32_t* value)
{
    wgpuBindGroupRelease(context->m_BindGroupPool->Get(*value).m_BindGroup);
    context->m_BindGroupPool->Free(*value, false);
}

static void WebGPUInvalidateBindGroups(WebGPUContext* context)
{
    context->m_BindGroupCache.Iterate(WebGPUCleanupBindGroupCache, context);
    context->m_BindGroupCache.Clear();
    if (context->m_CurrentProgram)
    {
        for (uint32_t set = 0; set < context->m_CurrentProgram->m_BaseProgram.m_MaxSet; ++set)
        {
            context->m_CurrentProgram->m_BindGroupIndices[set] = INVALID_BIND_GROUP_INDEX;
        }
    }
    for (uint32_t set = 0; set < MAX_SET_COUNT; ++set)
        context->m_CurrentRenderPass.m_BindGroups[set] = NULL;
}

static void WebGPUDeleteTexture(HContext context, HTexture _texture)
{
    TRACE_CALL;
    WebGPUContext* webgpu_context = (WebGPUContext*) context;
    WebGPUTexture* texture = GetAssetFromContainer<WebGPUTexture>(webgpu_context->m_BaseContext.m_AssetHandleContainer, _texture);
    if (texture)
    {
        for (uint32_t unit = 0; unit < MAX_TEXTURE_COUNT; ++unit)
        {
            if (webgpu_context->m_CurrentTextureUnits[unit] == texture)
                webgpu_context->m_CurrentTextureUnits[unit] = NULL;
        }

        // Cached bind groups may retain the native texture view even when the
        // texture is no longer current. Drop them before releasing the view.
        WebGPUInvalidateBindGroups(webgpu_context);

        WebGPUDestroyTexture(texture);
        webgpu_context->m_BaseContext.m_AssetHandleContainer.Release(_texture);
    }
}

static HandleResult WebGPUGetTextureHandle(HTexture texture, void** out_handle)
{
    TRACE_CALL;
    *out_handle = NULL;
    return HANDLE_RESULT_NOT_AVAILABLE;
}

static void WebGPUSetTextureParams(HContext context, HTexture _texture, TextureFilter minfilter, TextureFilter magfilter, TextureWrap uwrap, TextureWrap vwrap, TextureWrap wwrap, float max_anisotropy)
{
    TRACE_CALL;
    WebGPUTexture* texture = GetAssetFromContainer<WebGPUTexture>(g_WebGPUContext->m_BaseContext.m_AssetHandleContainer, _texture);
    WebGPUSetTextureParamsInternal(texture, minfilter, magfilter, uwrap, vwrap, wwrap, max_anisotropy);
}

static bool WebGPUIsTextureUploadValid(HContext _context, HTexture texture, const TextureParams& params)
{
    WebGPUContext* context = (WebGPUContext*)_context;
    DM_MUTEX_OPTIONAL_SCOPED_LOCK(context->m_BaseContext.m_AssetHandleContainerMutex);
    const WebGPUTexture* tex = GetAssetFromContainer<WebGPUTexture>(context->m_BaseContext.m_AssetHandleContainer, texture);
    return (!params.m_SubUpdate && params.m_MipMap == 0) ||
           (tex->m_Texture && tex->m_Format == WebGPUFormatFromTextureFormat(params.m_Format) &&
            params.m_MipMap < wgpuTextureGetMipLevelCount(tex->m_Texture));
}

static void WebGPUSetTexture(HContext context, HTexture _texture, const TextureParams& params)
{
    TRACE_CALL;
    WebGPUTexture* texture = GetAssetFromContainer<WebGPUTexture>(g_WebGPUContext->m_BaseContext.m_AssetHandleContainer, _texture);
    WebGPUSetTextureInternal(texture, params);
}

static void WebGPUEnableTexture(HContext _context, uint32_t unit, uint8_t id_index, HTexture _texture)
{
    TRACE_CALL;
    assert(unit < MAX_TEXTURE_COUNT);
    WebGPUContext* context = (WebGPUContext*)_context;
    WebGPUTexture* texture = GetAssetFromContainer<WebGPUTexture>(context->m_BaseContext.m_AssetHandleContainer, _texture);
    if (context->m_CurrentTextureUnits[unit] != texture)
    {
        context->m_CurrentTextureUnits[unit] = texture;
        if (context->m_CurrentProgram)
        {
            // A separated sampler can live in another bind group than its
            // associated texture, and both bindings refer to this unit.
            for (int set = 0; set < context->m_CurrentProgram->m_BaseProgram.m_MaxSet; ++set)
            {
                context->m_CurrentProgram->m_BindGroupIndices[set] = INVALID_BIND_GROUP_INDEX;
            }
        }
    }
}

static void WebGPUDisableTexture(HContext _context, uint32_t unit, HTexture texture)
{
    TRACE_CALL;
    assert(unit < MAX_TEXTURE_COUNT);
    WebGPUContext* context = (WebGPUContext*)_context;
    if (context->m_CurrentTextureUnits[unit])
    {
        context->m_CurrentTextureUnits[unit] = NULL;
        if (context->m_CurrentProgram)
        {
            for (int set = 0; set < context->m_CurrentProgram->m_BaseProgram.m_MaxSet; ++set)
            {
                context->m_CurrentProgram->m_BindGroupIndices[set] = INVALID_BIND_GROUP_INDEX;
            }
        }
    }
}

struct WebGPUReadbackState
{
    bool m_Done;
    bool m_Success;
};

#if defined(DM_GRAPHICS_WEBGPU2)
static void WebGPUReadbackMapped(WGPUMapAsyncStatus status, WGPUStringView message, void* userdata, void*)
#else
static void WebGPUReadbackMapped(WGPUBufferMapAsyncStatus status, void* userdata)
#endif
{
    WebGPUReadbackState* readback = (WebGPUReadbackState*) userdata;
#if defined(DM_GRAPHICS_WEBGPU2)
    readback->m_Success = status == WGPUMapAsyncStatus_Success;
#else
    readback->m_Success = status == WGPUBufferMapAsyncStatus_Success;
#endif
    readback->m_Done = true;
}

static Result WebGPUReadbackPixels(HContext _context, const PixelReadback& read, void* buffer)
{
    TRACE_CALL;
    WebGPUContext* context = (WebGPUContext*) _context;
#if defined(__EMSCRIPTEN__)
    dmPlatform::PollEvents(context->m_BaseContext.m_Window);
#endif
    if (context->m_FrameBegun && !WebGPUIsFrameValid(context))
    {
        return RESULT_ERROR;
    }

    const ReadbackParams& params = read.m_Params;
    HTexture color_handle = read.m_Texture;
    if (!color_handle && context->m_MainRenderTarget)
    {
        const RenderTarget& rt = context->m_MainRenderTarget->m_Base;
        color_handle = rt.m_TextureColorResolve[0] ? rt.m_TextureColorResolve[0] : rt.m_TextureColor[0];
    }

    WebGPUTexture* texture = GetAssetFromContainer<WebGPUTexture>(context->m_BaseContext.m_AssetHandleContainer, color_handle);
    if (!texture)
    {
        dmLogError("WebGPUReadbackPixels: no color attachment to read");
        return RESULT_NOT_SUPPORTED;
    }

    // Flip releases the surface texture but keeps its wrapper. A zero-sized
    // window skips acquisition in BeginFrame, leaving the wrapper empty.
    if (!texture->m_Texture)
    {
        return RESULT_ERROR;
    }

    if (WebGPUIsStale(texture->m_DeviceGeneration))
    {
        dmLogError("WebGPUReadbackPixels: the texture belongs to a lost device");
        return RESULT_ERROR;
    }

    if (params.m_MipMap >= wgpuTextureGetMipLevelCount(texture->m_Texture))
    {
        return RESULT_INVALID_ARGUMENT;
    }

    // Only volume depth shrinks with the mip level. Validate before ending
    // the pass, since a rejected copy invalidates the entire command encoder.
    const uint32_t first_slice = params.m_Z + params.m_Slice;
    uint32_t slices = wgpuTextureGetDepthOrArrayLayers(texture->m_Texture);
    if (wgpuTextureGetDimension(texture->m_Texture) == WGPUTextureDimension_3D)
    {
        slices = dmMath::Max(1u, slices >> params.m_MipMap);
    }

    if (first_slice + read.m_SliceCount > slices ||
        (uint32_t)params.m_X + params.m_Width > dmMath::Max(1u, wgpuTextureGetWidth(texture->m_Texture) >> params.m_MipMap) ||
        (uint32_t)params.m_Y + params.m_Height > dmMath::Max(1u, wgpuTextureGetHeight(texture->m_Texture) >> params.m_MipMap))
    {
        return RESULT_INVALID_ARGUMENT;
    }

    if (!(wgpuTextureGetUsage(texture->m_Texture) & WGPUTextureUsage_CopySrc))
    {
        dmLogError("WebGPUReadbackPixels: color attachment does not support copy-source usage");
        return RESULT_NOT_SUPPORTED;
    }

    const bool is_rgba = texture->m_Format == WGPUTextureFormat_RGBA8Unorm || texture->m_Format == WGPUTextureFormat_RGBA8UnormSrgb;
    const bool is_bgra = texture->m_Format == WGPUTextureFormat_BGRA8Unorm || texture->m_Format == WGPUTextureFormat_BGRA8UnormSrgb;
    if (!read.m_Texture && !is_rgba && !is_bgra)
    {
        return RESULT_NOT_SUPPORTED;
    }

    const TextureFormat storage_format = is_rgba ? TEXTURE_FORMAT_RGBA : is_bgra ? TEXTURE_FORMAT_BGRA8U : read.m_Format;
    const PixelReadbackLayout layout = GetReadbackLayout(read, storage_format, 256, 1);
    const uint64_t size = layout.m_BufferSize;
    // An invalid staging buffer would invalidate the encoder containing pending draws.
#if defined(DM_GRAPHICS_WEBGPU2)
    const uint64_t max_buffer_size = context->m_DeviceLimits.maxBufferSize;
#else
    const uint64_t max_buffer_size = context->m_DeviceLimits.limits.maxBufferSize;
#endif
    if (size > SIZE_MAX || size > max_buffer_size)
    {
        return RESULT_NOT_SUPPORTED;
    }
#if defined(DM_GRAPHICS_WEBGPU2)
    WGPUBufferDescriptor desc = WGPU_BUFFER_DESCRIPTOR_INIT;
    WGPUTexelCopyTextureInfo source = WGPU_TEXEL_COPY_TEXTURE_INFO_INIT;
    WGPUTexelCopyBufferInfo destination = WGPU_TEXEL_COPY_BUFFER_INFO_INIT;
#else
    WGPUBufferDescriptor desc = {};
    WGPUImageCopyTexture source = {};
    WGPUImageCopyBuffer destination = {};
#endif
    desc.usage = WGPUBufferUsage_CopyDst | WGPUBufferUsage_MapRead;
    desc.size  = size;
    WGPUBuffer staging = wgpuDeviceCreateBuffer(context->m_Device, &desc);
    if (!staging)
    {
        dmLogError("WebGPUReadbackPixels: failed to create staging buffer");
        return RESULT_ERROR;
    }

    source.texture  = texture->m_Texture;
    source.origin.x = params.m_X;
    source.origin.y = params.m_Y;
    source.origin.z = first_slice;
    source.mipLevel = params.m_MipMap;
    source.aspect   = WGPUTextureAspect_All;

    destination.buffer              = staging;
    destination.layout.bytesPerRow  = layout.m_RowPitch;
    destination.layout.rowsPerImage = params.m_Height;

    // Submit pending rendering and the copy before mapping the staging buffer.
    WGPUExtent3D extent = { params.m_Width, params.m_Height, read.m_SliceCount };
    WebGPUEndComputePass(context);
    WebGPUEndRenderPass(context);
    WebGPUCreateCommandEncoder(context);
    wgpuCommandEncoderCopyTextureToBuffer(context->m_CommandEncoder, &source, &destination, &extent);
    if (!WebGPUSubmitCommandEncoder(context))
    {
        wgpuBufferRelease(staging);
        return RESULT_ERROR;
    }

    // ReadPixels is synchronous; keep the callback state alive until mapping completes.
    WebGPUReadbackState readback = {};
#if defined(DM_GRAPHICS_WEBGPU2)
    WGPUBufferMapCallbackInfo callback = WGPU_BUFFER_MAP_CALLBACK_INFO_INIT;
    callback.mode      = WGPUCallbackMode_AllowProcessEvents;
    callback.callback  = WebGPUReadbackMapped;
    callback.userdata1 = &readback;
    wgpuBufferMapAsync(staging, WGPUMapMode_Read, 0, size, callback);
#else
    wgpuBufferMapAsync(staging, WGPUMapMode_Read, 0, size, WebGPUReadbackMapped, &readback);
#endif
    while (!readback.m_Done)
    {
#if defined(__EMSCRIPTEN__)
        emscripten_sleep(1);
#else
        wgpuInstanceProcessEvents(context->m_Instance);
        dmTime::Sleep(1000);
#endif
    }

    const uint8_t* mapped = readback.m_Success ? (const uint8_t*) wgpuBufferGetConstMappedRange(staging, 0, size) : 0;
    if (mapped)
    {
        CopyReadback(read, layout, mapped, buffer);
    }
    else
    {
        dmLogError("WebGPUReadbackPixels: buffer mapping failed");
    }
    if (readback.m_Success)
    {
        wgpuBufferUnmap(staging);
    }
    wgpuBufferRelease(staging);
    // Submission ended the pass and invalidated its cached bindings. The next
    // draw creates an encoder and reloads this target without clearing it.
    return mapped ? RESULT_OK : RESULT_ERROR;
}

#if defined(DM_GRAPHICS_WEBGPU2)
static void WebGPUAsyncReadbackMapped(WGPUMapAsyncStatus status, WGPUStringView message, void* userdata, void*)
#else
static void WebGPUAsyncReadbackMapped(WGPUBufferMapAsyncStatus status, void* userdata)
#endif
{
    WebGPUAsyncBufferReadback* request = (WebGPUAsyncBufferReadback*)userdata;
#if defined(DM_GRAPHICS_WEBGPU2)
    bool success = status == WGPUMapAsyncStatus_Success;
#else
    bool success = status == WGPUBufferMapAsyncStatus_Success;
#endif
    dmAtomicStore32(&request->m_Status, success ? BUFFER_READBACK_READY : BUFFER_READBACK_FAILED);
    WebGPUReleaseReadback(request);
}

static HAsyncBufferReadback WebGPURequestStorageBufferReadback(HContext _context, HStorageBuffer storage_buffer, uint32_t offset, uint32_t size)
{
    WebGPUContext*             context = (WebGPUContext*)_context;
    WebGPUAsyncBufferReadback* request = new WebGPUAsyncBufferReadback;
    WebGPUEnsureStorageBuffer(context, (WebGPUStorageBuffer*)storage_buffer);
    request->m_Context = context;
    request->m_Size = size;
    request->m_References = 2; // The caller and the encoder each hold a reference.
    request->m_Status = BUFFER_READBACK_PENDING;
    request->m_Submitted = false;
    request->m_MapStarted = false;
#if defined(DM_GRAPHICS_WEBGPU2)
    WGPUBufferDescriptor desc = WGPU_BUFFER_DESCRIPTOR_INIT;
#else
    WGPUBufferDescriptor desc = {};
#endif
    desc.size = size;
    desc.usage = WGPUBufferUsage_CopyDst | WGPUBufferUsage_MapRead;
    request->m_Buffer = wgpuDeviceCreateBuffer(context->m_Device, &desc);
    WebGPUEndComputePass(context);
    WebGPUEndRenderPass(context);
    WebGPUCreateCommandEncoder(context);
    wgpuCommandEncoderCopyBufferToBuffer(context->m_CommandEncoder, ((WebGPUStorageBuffer*)storage_buffer)->m_Buffer, offset, request->m_Buffer, 0, size);
    request->m_Next = context->m_PendingReadbacks;
    context->m_PendingReadbacks = request;
    return (HAsyncBufferReadback)request;
}

static BufferReadbackStatus WebGPUPollStorageBufferReadback(HAsyncBufferReadback handle, void* data)
{
    WebGPUAsyncBufferReadback* request = (WebGPUAsyncBufferReadback*)handle;
    // Mapping before this copy is submitted would make its destination unusable
    // by the GPU. Polling must not submit or wait for pending draw commands.
    if (!request->m_Submitted)
    {
        return (BufferReadbackStatus)dmAtomicGet32(&request->m_Status);
    }

    if (!request->m_MapStarted)
    {
        request->m_MapStarted = true;
        dmAtomicIncrement32(&request->m_References);
#if defined(DM_GRAPHICS_WEBGPU2)
        WGPUBufferMapCallbackInfo callback = WGPU_BUFFER_MAP_CALLBACK_INFO_INIT;
        callback.mode = WGPUCallbackMode_AllowProcessEvents;
        callback.callback = WebGPUAsyncReadbackMapped;
        callback.userdata1 = request;
        wgpuBufferMapAsync(request->m_Buffer, WGPUMapMode_Read, 0, request->m_Size, callback);
#else
        wgpuBufferMapAsync(request->m_Buffer, WGPUMapMode_Read, 0, request->m_Size, WebGPUAsyncReadbackMapped, request);
#endif
    }

#if !defined(__EMSCRIPTEN__)
    wgpuInstanceProcessEvents(request->m_Context->m_Instance);
#endif
    BufferReadbackStatus status = (BufferReadbackStatus)dmAtomicGet32(&request->m_Status);
    if (status != BUFFER_READBACK_READY)
    {
        return status;
    }

    const void* mapped = wgpuBufferGetConstMappedRange(request->m_Buffer, 0, request->m_Size);
    if (!mapped)
    {
        return BUFFER_READBACK_FAILED;
    }

    memcpy(data, mapped, request->m_Size);
    return BUFFER_READBACK_READY;
}

static void WebGPUDeleteStorageBufferReadback(HAsyncBufferReadback handle)
{
    WebGPUAsyncBufferReadback* request = (WebGPUAsyncBufferReadback*)handle;
    if (request->m_MapStarted && dmAtomicGet32(&request->m_Status) != BUFFER_READBACK_FAILED)
    {
        wgpuBufferUnmap(request->m_Buffer);
    }

    // A pending mapping callback retains the request even if its owner deletes it.
    WebGPUReleaseReadback(request);
}

static bool WebGPUIsRenderTargetTextureType(TextureType type)
{
    return type == TEXTURE_TYPE_2D || type == TEXTURE_TYPE_IMAGE_2D || type == TEXTURE_TYPE_TEXTURE_2D ||
        type == TEXTURE_TYPE_CUBE_MAP || type == TEXTURE_TYPE_TEXTURE_CUBE;
}

static bool WebGPUGetColorRenderTargetFormat(TextureFormat* format, WGPUTextureFormat* webgpu_format)
{
    if ((uint32_t)*format >= TEXTURE_FORMAT_COUNT)
        return false;

    // WebGPU has no renderable three-channel or packed 16-bit equivalents.
    // Match the other modern backends by promoting these formats to RGBA8.
    switch (*format)
    {
        case TEXTURE_FORMAT_RGB:
        case TEXTURE_FORMAT_RGB_16BPP:
        case TEXTURE_FORMAT_RGBA_16BPP:
            *format = TEXTURE_FORMAT_RGBA;
            *webgpu_format = WGPUTextureFormat_RGBA8Unorm;
            return true;
        default:
            *webgpu_format = WebGPUFormatFromTextureFormat(*format);
            break;
    }

    switch (*webgpu_format)
    {
        case WGPUTextureFormat_R8Unorm:
        case WGPUTextureFormat_RG8Unorm:
        case WGPUTextureFormat_RGBA8Unorm:
        case WGPUTextureFormat_BGRA8Unorm:
        case WGPUTextureFormat_R16Float:
        case WGPUTextureFormat_RG16Float:
        case WGPUTextureFormat_RGBA16Float:
        case WGPUTextureFormat_R32Float:
        case WGPUTextureFormat_RG32Float:
        case WGPUTextureFormat_RGBA32Float:
        case WGPUTextureFormat_R32Uint:
        case WGPUTextureFormat_RGBA32Uint:
            return true;
        default:
            return false;
    }
}

struct WebGPUColorAttachmentFormatInfo
{
    uint8_t m_ByteCost;
    uint8_t m_Alignment;
    bool    m_SupportsMultisampleResolve;
};

static bool WebGPUGetColorAttachmentFormatInfo(WGPUTextureFormat format, WebGPUColorAttachmentFormatInfo* info)
{
    *info = {};
    switch (format)
    {
        case WGPUTextureFormat_R8Unorm:
            *info = { 1, 1, true };
            return true;
        case WGPUTextureFormat_RG8Unorm:
            *info = { 2, 1, true };
            return true;
        case WGPUTextureFormat_RGBA8Unorm:
        case WGPUTextureFormat_BGRA8Unorm:
            *info = { 8, 1, true };
            return true;
        case WGPUTextureFormat_R16Float:
            *info = { 2, 2, true };
            return true;
        case WGPUTextureFormat_RG16Float:
            *info = { 4, 2, true };
            return true;
        case WGPUTextureFormat_RGBA16Float:
            *info = { 8, 2, true };
            return true;
        case WGPUTextureFormat_R32Float:
        case WGPUTextureFormat_R32Uint:
            *info = { 4, 4, false };
            return true;
        case WGPUTextureFormat_RG32Float:
            *info = { 8, 4, false };
            return true;
        case WGPUTextureFormat_RGBA32Float:
        case WGPUTextureFormat_RGBA32Uint:
            *info = { 16, 4, false };
            return true;
        default:
            return false;
    }
}

static bool WebGPUValidateRenderTargetTextureParams(WebGPUContext* context, const TextureCreationParams& creation_params, const TextureParams& params, const char* attachment_name)
{
#if defined(DM_GRAPHICS_WEBGPU2)
    const uint32_t max_dimension = context->m_DeviceLimits.maxTextureDimension2D;
#else
    const uint32_t max_dimension = context->m_DeviceLimits.limits.maxTextureDimension2D;
#endif
    if (!params.m_Width || !params.m_Height ||
        params.m_Width != creation_params.m_Width || params.m_Height != creation_params.m_Height)
    {
        dmLogError("Unable to create WebGPU render target: %s texture and attachment dimensions must match and be non-zero.", attachment_name);
        return false;
    }
    if (params.m_Width > max_dimension || params.m_Height > max_dimension)
    {
        dmLogError("Unable to create WebGPU render target: %s dimensions %ux%u exceed the device limit %u.", attachment_name, params.m_Width, params.m_Height, max_dimension);
        return false;
    }
    const bool is_cube_map = creation_params.m_Type == TEXTURE_TYPE_CUBE_MAP || creation_params.m_Type == TEXTURE_TYPE_TEXTURE_CUBE;
    if (!WebGPUIsRenderTargetTextureType(creation_params.m_Type) ||
        creation_params.m_Depth > 1 ||
        creation_params.m_MipMapCount != 1 ||
        (!is_cube_map && creation_params.m_LayerCount > 1) ||
        (is_cube_map && creation_params.m_LayerCount != CUBEMAP_FACE_COUNT))
    {
        dmLogError("Unable to create WebGPU render target: %s must be a single-layer 2D texture or a cubemap with one mip level.", attachment_name);
        return false;
    }
    return true;
}

static void WebGPUReplaceTextureResources(WebGPUTexture* destination, WebGPUTexture* source)
{
    WebGPUReleaseTextureResources(destination);
    destination->m_Base             = source->m_Base;
    destination->m_Texture          = source->m_Texture;
    destination->m_MemoryType       = source->m_MemoryType;
    destination->m_MemorySize       = source->m_MemorySize;
    destination->m_TextureView      = source->m_TextureView;
    destination->m_RenderTargetView = source->m_RenderTargetView;
    destination->m_Sampler          = source->m_Sampler;
    destination->m_Format           = source->m_Format;
    destination->m_UsageFlags       = source->m_UsageFlags;
    destination->m_TextureSamplerIndex = source->m_TextureSamplerIndex;
    destination->m_DeviceGeneration = source->m_DeviceGeneration;
    destination->m_Destroyed        = source->m_Destroyed;

    source->m_Texture = NULL;
    source->m_TextureView = NULL;
    source->m_RenderTargetView = NULL;
    delete source;
}

static WebGPUTexture* WebGPUCreateRenderTargetTexture(const TextureCreationParams& creation_params, const TextureParams& params,
    WGPUTextureFormat format, uint32_t sample_count, WGPUTextureUsage usage, bool depth_only_sample_view)
{
    WebGPUTexture* texture = WebGPUNewTextureInternal(creation_params);
    texture->m_Base.m_Width       = params.m_Width;
    texture->m_Base.m_Height      = params.m_Height;
    texture->m_Base.m_Depth       = 1;
    texture->m_Base.m_Format      = params.m_Format;
    texture->m_Base.m_MipMapCount = 1;
    texture->m_Base.m_PageCount   = creation_params.m_Type == TEXTURE_TYPE_CUBE_MAP || creation_params.m_Type == TEXTURE_TYPE_TEXTURE_CUBE ? CUBEMAP_FACE_COUNT : 1;

    const WGPUTextureAspect view_aspect = depth_only_sample_view ? WGPUTextureAspect_DepthOnly : WGPUTextureAspect_All;
    if (!WebGPURealizeTexture(texture, format, 1, sample_count, usage, view_aspect))
    {
        WebGPUDestroyTexture(texture);
        return NULL;
    }
    if (depth_only_sample_view)
    {
        texture->m_RenderTargetView = wgpuTextureCreateView(texture->m_Texture, NULL);
        if (!texture->m_RenderTargetView)
        {
            WebGPUDestroyTexture(texture);
            return NULL;
        }
    }
    WebGPUSetTextureParamsInternal(texture, params.m_MinFilter, params.m_MagFilter, params.m_UWrap, params.m_VWrap, params.m_WWrap, 1.0f);
    SetTextureResourceSize(&texture->m_Base, sizeof(WebGPUTexture));
    return texture;
}

static TextureCreationParams WebGPUGetResizedTextureCreationParams(const WebGPUTexture* texture, uint32_t width, uint32_t height)
{
    TextureCreationParams params;
    params.m_Type           = texture->m_Base.m_Type;
    params.m_Width          = width;
    params.m_Height         = height;
    params.m_Depth          = 1;
    params.m_OriginalWidth  = texture->m_Base.m_OriginalWidth;
    params.m_OriginalHeight = texture->m_Base.m_OriginalHeight;
    params.m_OriginalDepth  = texture->m_Base.m_OriginalDepth;
    params.m_LayerCount     = texture->m_Base.m_Type == TEXTURE_TYPE_CUBE_MAP || texture->m_Base.m_Type == TEXTURE_TYPE_TEXTURE_CUBE ? CUBEMAP_FACE_COUNT : 1;
    params.m_MipMapCount    = 1;
    params.m_UsageHintBits  = texture->m_Base.m_UsageHintFlags;
    return params;
}

static HRenderTarget WebGPUFailRenderTargetCreation(HContext context, WebGPURenderTarget* rt, const char* reason)
{
    dmLogError("Unable to create WebGPU render target: %s", reason);
    if (rt)
    {
        WebGPUReleaseRenderTargetCubeMapViews(rt);
        for (uint32_t i = 0; i < MAX_BUFFER_COLOR_ATTACHMENTS; ++i)
        {
            if (rt->m_TextureColor[i])
                WebGPUDeleteTexture(context, rt->m_TextureColor[i]);
            if (rt->m_TextureResolve[i])
                WebGPUDeleteTexture(context, rt->m_TextureResolve[i]);
        }
        if (rt->m_TextureDepthStencil)
            WebGPUDeleteTexture(context, rt->m_TextureDepthStencil);
        delete rt;
    }
    return 0;
}

static HRenderTarget WebGPUNewRenderTarget(HContext _context, uint32_t buffer_type_flags, const RenderTargetCreationParams params)
{
    TRACE_CALL;
    WebGPUContext* context = (WebGPUContext*)_context;
    WebGPURenderTarget* rt = new WebGPURenderTarget();
    rt->m_Base.m_Id        = GetNextRenderTargetId();
    rt->m_BufferTypeFlags  = buffer_type_flags;
    rt->m_Width = rt->m_Height = 0;
    memcpy(rt->m_Base.m_ColorTextureParams, params.m_ColorBufferParams, sizeof(TextureParams) * MAX_BUFFER_COLOR_ATTACHMENTS);
    rt->m_Base.m_DepthBufferParams         = params.m_DepthBufferParams;
    rt->m_Base.m_StencilBufferParams       = params.m_StencilBufferParams;
    rt->m_Base.m_DepthStencilTextureParams = (buffer_type_flags & BUFFER_TYPE_DEPTH_BIT) ? params.m_DepthBufferParams : params.m_StencilBufferParams;
    rt->m_Base.m_TextureType = params.m_TextureType;
    const uint32_t known_buffer_types = BUFFER_TYPE_COLOR0_BIT | BUFFER_TYPE_COLOR1_BIT | BUFFER_TYPE_COLOR2_BIT | BUFFER_TYPE_COLOR3_BIT | BUFFER_TYPE_DEPTH_BIT | BUFFER_TYPE_STENCIL_BIT;
    if (!buffer_type_flags || (buffer_type_flags & ~known_buffer_types))
        return WebGPUFailRenderTargetCreation(_context, rt, "no supported attachments were requested.");
    if (params.m_StencilTexture)
        return WebGPUFailRenderTargetCreation(_context, rt, "sampled stencil attachments are not supported by WebGPU.");
    uint32_t requested_color_count = 0;
    for (uint32_t i = 0; i < MAX_BUFFER_COLOR_ATTACHMENTS; ++i)
        requested_color_count += (buffer_type_flags & GetBufferTypeFromIndex(i)) != 0;
#if defined(DM_GRAPHICS_WEBGPU2)
    const uint32_t max_color_attachments = context->m_DeviceLimits.maxColorAttachments;
    const uint32_t max_color_bytes_per_sample = context->m_DeviceLimits.maxColorAttachmentBytesPerSample;
#else
    const uint32_t max_color_attachments = context->m_DeviceLimits.limits.maxColorAttachments;
    const uint32_t max_color_bytes_per_sample = context->m_DeviceLimits.limits.maxColorAttachmentBytesPerSample;
#endif
    if (requested_color_count > max_color_attachments)
        return WebGPUFailRenderTargetCreation(_context, rt, "the requested MRT attachment count exceeds the WebGPU device limit.");

    TextureFormat normalized_color_formats[MAX_BUFFER_COLOR_ATTACHMENTS] = {};
    WGPUTextureFormat webgpu_color_formats[MAX_BUFFER_COLOR_ATTACHMENTS] = {};
    uint32_t requested_color_bytes_per_sample = 0;
    uint32_t supported_sample_counts = params.m_TextureType == TEXTURE_TYPE_CUBE_MAP ? 1 : (1 | 4);
    for (uint32_t i = 0; i < MAX_BUFFER_COLOR_ATTACHMENTS; ++i)
    {
        if (!(buffer_type_flags & GetBufferTypeFromIndex(i)))
            continue;
        normalized_color_formats[i] = params.m_ColorBufferParams[i].m_Format;
        if (!WebGPUGetColorRenderTargetFormat(&normalized_color_formats[i], &webgpu_color_formats[i]))
            return WebGPUFailRenderTargetCreation(_context, rt, "the requested color attachment format is not renderable by WebGPU.");
        WebGPUColorAttachmentFormatInfo format_info;
        if (!WebGPUGetColorAttachmentFormatInfo(webgpu_color_formats[i], &format_info))
            return WebGPUFailRenderTargetCreation(_context, rt, "the requested color attachment format has no WebGPU capability information.");

        // WebGPU applies each format's render-target alignment before adding
        // its byte cost; this is not necessarily the format's texel size.
        requested_color_bytes_per_sample = DM_ALIGN(requested_color_bytes_per_sample, format_info.m_Alignment);
        requested_color_bytes_per_sample += format_info.m_ByteCost;

        // This backend exposes a single-sample texture for every multisampled
        // color attachment, so 4x MSAA requires both multisampling and resolve
        // support for every requested format.
        if (!format_info.m_SupportsMultisampleResolve)
            supported_sample_counts &= ~4u;
    }
    if (requested_color_bytes_per_sample > max_color_bytes_per_sample)
        return WebGPUFailRenderTargetCreation(_context, rt, "the requested color formats exceed maxColorAttachmentBytesPerSample.");

    // The WebGPU specification only permits texture sample counts of 1 and 4,
    // and the usable subset also depends on the requested attachment formats.
    rt->m_Base.m_SampleCount = ConformRenderTargetSampleCount(params.m_SampleCount, supported_sample_counts, "WebGPU");
    rt->m_Multisample        = rt->m_Base.m_SampleCount;
    // TODO: WebGPU only provides resolveTarget for color attachments. To support sampled MSAA depth,
    // add a shader pass that reads the depth samples and writes a single-sample depth texture.
    if (rt->m_Multisample > 1 && params.m_DepthTexture)
        return WebGPUFailRenderTargetCreation(_context, rt, "sampled multisampled depth attachments require a depth resolve path, which WebGPU does not provide.");

    uint32_t attachment_width = 0;
    uint32_t attachment_height = 0;
    for (uint32_t i = 0; i < MAX_BUFFER_COLOR_ATTACHMENTS; ++i)
    {
        if (!(buffer_type_flags & GetBufferTypeFromIndex(i)))
            continue;
        if (!WebGPUValidateRenderTargetTextureParams(context, params.m_ColorBufferCreationParams[i], params.m_ColorBufferParams[i], "color attachment"))
            return WebGPUFailRenderTargetCreation(_context, rt, "invalid color attachment parameters.");
        if (params.m_ColorBufferLoadOps[i] != ATTACHMENT_OP_DONT_CARE && params.m_ColorBufferLoadOps[i] != ATTACHMENT_OP_LOAD && params.m_ColorBufferLoadOps[i] != ATTACHMENT_OP_CLEAR)
            return WebGPUFailRenderTargetCreation(_context, rt, "invalid color attachment load operation.");
        if (params.m_ColorBufferStoreOps[i] != ATTACHMENT_OP_DONT_CARE && params.m_ColorBufferStoreOps[i] != ATTACHMENT_OP_STORE)
            return WebGPUFailRenderTargetCreation(_context, rt, "invalid color attachment store operation.");
        if (!attachment_width)
        {
            attachment_width = params.m_ColorBufferParams[i].m_Width;
            attachment_height = params.m_ColorBufferParams[i].m_Height;
        }
        else if (attachment_width != params.m_ColorBufferParams[i].m_Width || attachment_height != params.m_ColorBufferParams[i].m_Height)
        {
            return WebGPUFailRenderTargetCreation(_context, rt, "all color attachments must have identical dimensions.");
        }
    }

    const bool has_depth = (buffer_type_flags & BUFFER_TYPE_DEPTH_BIT) != 0;
    const bool has_stencil = (buffer_type_flags & BUFFER_TYPE_STENCIL_BIT) != 0;
    if (has_depth)
    {
        if (params.m_DepthBufferParams.m_Format != TEXTURE_FORMAT_DEPTH ||
            !WebGPUValidateRenderTargetTextureParams(context, params.m_DepthBufferCreationParams, params.m_DepthBufferParams, "depth attachment"))
            return WebGPUFailRenderTargetCreation(_context, rt, "invalid depth attachment parameters.");
        if (attachment_width && (attachment_width != params.m_DepthBufferParams.m_Width || attachment_height != params.m_DepthBufferParams.m_Height))
            return WebGPUFailRenderTargetCreation(_context, rt, "color and depth/stencil attachments must have identical dimensions.");
        attachment_width = params.m_DepthBufferParams.m_Width;
        attachment_height = params.m_DepthBufferParams.m_Height;
    }
    if (has_stencil)
    {
        if (params.m_StencilBufferParams.m_Format != TEXTURE_FORMAT_STENCIL ||
            !WebGPUValidateRenderTargetTextureParams(context, params.m_StencilBufferCreationParams, params.m_StencilBufferParams, "stencil attachment"))
            return WebGPUFailRenderTargetCreation(_context, rt, "invalid stencil attachment parameters.");
        if (attachment_width && (attachment_width != params.m_StencilBufferParams.m_Width || attachment_height != params.m_StencilBufferParams.m_Height))
            return WebGPUFailRenderTargetCreation(_context, rt, "color and depth/stencil attachments must have identical dimensions.");
    }

    // Don't retain caller-owned upload pointers in render-target metadata.
    for (uint32_t i = 0; i < MAX_BUFFER_COLOR_ATTACHMENTS; ++i)
        ClearTextureParamsData(rt->m_Base.m_ColorTextureParams[i]);
    ClearTextureParamsData(rt->m_Base.m_DepthBufferParams);
    ClearTextureParamsData(rt->m_Base.m_StencilBufferParams);
    ClearTextureParamsData(rt->m_Base.m_DepthStencilTextureParams);
    // colors
    const BufferType color_buffer_flags[] = {
        BUFFER_TYPE_COLOR0_BIT,
        BUFFER_TYPE_COLOR1_BIT,
        BUFFER_TYPE_COLOR2_BIT,
        BUFFER_TYPE_COLOR3_BIT,
    };
    for (int i = 0; i < MAX_BUFFER_COLOR_ATTACHMENTS; ++i)
    {
        const BufferType buffer_type = color_buffer_flags[i];
        if (buffer_type_flags & buffer_type)
        {
            TextureParams& color_params = rt->m_Base.m_ColorTextureParams[i];
            color_params.m_Format = normalized_color_formats[i];
            const WGPUTextureFormat color_format = webgpu_color_formats[i];

            const uint32_t attachment_index = rt->m_Base.m_ColorAttachmentCount;
            rt->m_ColorBufferTypes[attachment_index] = buffer_type;
            rt->m_ColorBufferLoadOps[attachment_index]  = params.m_ColorBufferLoadOps[i];
            rt->m_ColorBufferStoreOps[attachment_index] = params.m_ColorBufferStoreOps[i];
            memcpy(rt->m_ColorBufferClearValue[attachment_index], params.m_ColorBufferClearValue[i], sizeof(params.m_ColorBufferClearValue[i]));

            TextureCreationParams color_creation_params = params.m_ColorBufferCreationParams[i];
#if !defined(DM_GRAPHICS_WEBGPU_WAGYU)
            if (color_creation_params.m_UsageHintBits & TEXTURE_USAGE_FLAG_MEMORYLESS)
            {
                dmLogWarning("WebGPU memoryless color attachments are not supported by this implementation; using ordinary device-local storage.");
                color_creation_params.m_UsageHintBits &= ~TEXTURE_USAGE_FLAG_MEMORYLESS;
            }
#else
            if (rt->m_Multisample == 1 && (color_creation_params.m_UsageHintBits & TEXTURE_USAGE_FLAG_MEMORYLESS) &&
                (color_creation_params.m_UsageHintBits & (TEXTURE_USAGE_FLAG_SAMPLE | TEXTURE_USAGE_FLAG_INPUT | TEXTURE_USAGE_FLAG_STORAGE)))
            {
                dmLogWarning("WebGPU memoryless color attachments cannot also be shader-readable or writable; using ordinary device-local storage.");
                color_creation_params.m_UsageHintBits &= ~TEXTURE_USAGE_FLAG_MEMORYLESS;
            }
#endif
            TextureCreationParams multisample_creation_params = color_creation_params;
            if (rt->m_Multisample > 1)
                multisample_creation_params.m_UsageHintBits &= ~(TEXTURE_USAGE_FLAG_SAMPLE | TEXTURE_USAGE_FLAG_INPUT | TEXTURE_USAGE_FLAG_STORAGE);

            // Color render-target textures are exposed through
            // GetRenderTargetTexture() and must therefore be sampleable. The
            // multisampled attachment itself cannot be sampled; in that case
            // the single-sample resolve texture carries TextureBinding usage.
            const WGPUTextureUsage color_usage = (WGPUTextureUsage) (WGPUTextureUsage_RenderAttachment |
                (rt->m_Multisample == 1 ? WGPUTextureUsage_TextureBinding : (WGPUTextureUsage) 0));
            WebGPUTexture* texture = WebGPUCreateRenderTargetTexture(multisample_creation_params, color_params, color_format, rt->m_Multisample, color_usage, false);
            if (!texture)
                return WebGPUFailRenderTargetCreation(_context, rt, "color attachment allocation failed.");
            if (rt->m_Base.m_TextureType == TEXTURE_TYPE_CUBE_MAP && !WebGPUCreateCubeMapColorAttachmentViews(rt, texture, attachment_index))
            {
                WebGPUDestroyTexture(texture);
                return WebGPUFailRenderTargetCreation(_context, rt, "color cubemap attachment view allocation failed.");
            }
            rt->m_TextureColor[attachment_index] = StoreAssetInContainer(context->m_BaseContext.m_AssetHandleContainer, texture, ASSET_TYPE_TEXTURE);
            rt->m_Base.m_TextureColor[i] = rt->m_TextureColor[attachment_index];

            if (rt->m_Multisample > 1)
            {
                TextureCreationParams resolve_creation_params = GetResolveTextureCreationParams(color_creation_params);
                WebGPUTexture* resolve_texture = WebGPUCreateRenderTargetTexture(resolve_creation_params, color_params, color_format, 1,
                    (WGPUTextureUsage) (WGPUTextureUsage_RenderAttachment | WGPUTextureUsage_TextureBinding), false);
                if (!resolve_texture)
                    return WebGPUFailRenderTargetCreation(_context, rt, "color resolve attachment allocation failed.");
                rt->m_TextureResolve[attachment_index] = StoreAssetInContainer(context->m_BaseContext.m_AssetHandleContainer, resolve_texture, ASSET_TYPE_TEXTURE);
                rt->m_Base.m_TextureColorResolve[i] = rt->m_TextureResolve[attachment_index];
            }

            if (!rt->m_Width)
            {
                rt->m_Width  = color_params.m_Width;
                rt->m_Height = color_params.m_Height;
            }
            ++rt->m_Base.m_ColorAttachmentCount;
        }
    }

    // depth/stencil
    if (has_depth || has_stencil)
    {
        const TextureCreationParams& requested_creation_params = has_depth ? params.m_DepthBufferCreationParams : params.m_StencilBufferCreationParams;
        const TextureParams& requested_params = has_depth ? params.m_DepthBufferParams : params.m_StencilBufferParams;

        TextureCreationParams ds_creation_params = requested_creation_params;
        if (has_depth && params.m_DepthTexture)
            ds_creation_params.m_UsageHintBits |= TEXTURE_USAGE_FLAG_SAMPLE;
        else
            ds_creation_params.m_UsageHintBits &= ~(TEXTURE_USAGE_FLAG_SAMPLE | TEXTURE_USAGE_FLAG_INPUT);
        if (ds_creation_params.m_UsageHintBits & TEXTURE_USAGE_FLAG_STORAGE)
            return WebGPUFailRenderTargetCreation(_context, rt, "storage usage is not supported for depth/stencil attachments.");
#if !defined(DM_GRAPHICS_WEBGPU_WAGYU)
        if (ds_creation_params.m_UsageHintBits & TEXTURE_USAGE_FLAG_MEMORYLESS)
        {
            dmLogWarning("WebGPU memoryless depth/stencil attachments are not supported by this implementation; using ordinary device-local storage.");
            ds_creation_params.m_UsageHintBits &= ~TEXTURE_USAGE_FLAG_MEMORYLESS;
        }
#else
        if ((ds_creation_params.m_UsageHintBits & TEXTURE_USAGE_FLAG_MEMORYLESS) &&
            (ds_creation_params.m_UsageHintBits & (TEXTURE_USAGE_FLAG_SAMPLE | TEXTURE_USAGE_FLAG_INPUT)))
        {
            dmLogWarning("WebGPU memoryless depth/stencil attachments cannot be shader-readable; using ordinary device-local storage.");
            ds_creation_params.m_UsageHintBits &= ~TEXTURE_USAGE_FLAG_MEMORYLESS;
        }
#endif

        const WGPUTextureFormat format = has_depth ? (has_stencil ? WGPUTextureFormat_Depth24PlusStencil8 : WGPUTextureFormat_Depth32Float) : WGPUTextureFormat_Stencil8;
        const bool depth_only_sample_view = has_depth && has_stencil && params.m_DepthTexture;
        WebGPUTexture* texture = WebGPUCreateRenderTargetTexture(ds_creation_params, rt->m_Base.m_DepthStencilTextureParams, format, rt->m_Multisample, WGPUTextureUsage_RenderAttachment, depth_only_sample_view);
        if (!texture)
            return WebGPUFailRenderTargetCreation(_context, rt, "depth/stencil attachment allocation failed.");
        if (rt->m_Base.m_TextureType == TEXTURE_TYPE_CUBE_MAP && !WebGPUCreateCubeMapDepthStencilViews(rt, texture))
        {
            WebGPUDestroyTexture(texture);
            return WebGPUFailRenderTargetCreation(_context, rt, "depth/stencil cubemap attachment view allocation failed.");
        }
        rt->m_TextureDepthStencil = StoreAssetInContainer(context->m_BaseContext.m_AssetHandleContainer, texture, ASSET_TYPE_TEXTURE);
        rt->m_Base.m_TextureDepthStencil = rt->m_TextureDepthStencil;
        if (params.m_DepthTexture)
            rt->m_Base.m_TextureDepth = rt->m_TextureDepthStencil;
        if (!rt->m_Width)
        {
            rt->m_Width  = requested_params.m_Width;
            rt->m_Height = requested_params.m_Height;
        }
    }

    if (!rt->m_Width || !rt->m_Height)
        return WebGPUFailRenderTargetCreation(_context, rt, "attachment dimensions must be non-zero.");
    rt->m_Scissor[0] = 0;
    rt->m_Scissor[1] = 0;
    rt->m_Scissor[2] = rt->m_Width;
    rt->m_Scissor[3] = rt->m_Height;
    return StoreAssetInContainer(context->m_BaseContext.m_AssetHandleContainer, rt, ASSET_TYPE_RENDER_TARGET);
}

static void WebGPUDestroyRenderTarget(WebGPURenderTarget *rt)
{
    TRACE_CALL;
    HContext context = (HContext)g_WebGPUContext;
    WebGPUReleaseRenderTargetCubeMapViews(rt);
    for (size_t i = 0; i < rt->m_Base.m_ColorAttachmentCount; ++i)
    {
        const HTexture color_texture = rt->m_TextureColor[i] ? rt->m_TextureColor[i] : rt->m_Base.m_TextureColor[i];
        if (color_texture)
            WebGPUDeleteTexture(context, color_texture);
        if (rt->m_TextureResolve[i])
            WebGPUDeleteTexture(context, rt->m_TextureResolve[i]);
    }
    const HTexture depth_stencil_texture = rt->m_TextureDepthStencil ? rt->m_TextureDepthStencil : rt->m_Base.m_TextureDepthStencil;
    if (depth_stencil_texture)
        WebGPUDeleteTexture(context, depth_stencil_texture);
    delete rt;
}

static void WebGPUDeleteRenderTarget(HContext context, HRenderTarget _rt)
{
    TRACE_CALL;
    WebGPUContext* webgpu_context = (WebGPUContext*)context;
    WebGPURenderTarget* rt = GetAssetFromContainer<WebGPURenderTarget>(webgpu_context->m_BaseContext.m_AssetHandleContainer, _rt);
    if (!rt)
    {
        return;
    }

    if (webgpu_context->m_CommandEncoder)
    {
        WebGPUSubmitCommandEncoder(webgpu_context);
    }

    if (webgpu_context->m_CurrentRenderTarget == rt)
    {
        webgpu_context->m_CurrentRenderTarget = webgpu_context->m_MainRenderTarget;
        webgpu_context->m_BaseContext.m_BoundRenderTarget = 0;
        webgpu_context->m_ViewportChanged = 1;
        webgpu_context->m_ApplyRenderTargetLoadOps = 1;
    }
    WebGPUDestroyRenderTarget(rt);
    webgpu_context->m_BaseContext.m_AssetHandleContainer.Release(_rt);
}

static void WebGPUSetRenderTarget(HContext _context, HRenderTarget _rt, const RenderTargetBindingParams& params)
{
    TRACE_CALL;
    assert(_context);
    WebGPUContext* context         = (WebGPUContext*)_context;
    WebGPURenderTarget* rt         = GetAssetFromContainer<WebGPURenderTarget>(context->m_BaseContext.m_AssetHandleContainer, _rt);
    WebGPURenderTarget* next_target = rt ? rt : context->m_MainRenderTarget;
    const bool face_changed = next_target->m_Base.m_CubeMapFace != params.m_CubeMapFace;
    // Readback can end the native pass without changing the bound target.
    const bool starts_new_activation = context->m_CurrentRenderTarget != next_target || face_changed;

    // A render-target switch is also a resource-usage transition. End the
    // producer pass immediately so subsequent commands may safely bind its
    // attachments for sampling, even before the next draw starts a pass for
    // the newly selected target.
    if (starts_new_activation)
        WebGPUEndRenderPass(context);

    next_target->m_Base.m_CubeMapFace = params.m_CubeMapFace;
    context->m_ViewportChanged = 1;
    context->m_CurrentRenderTarget = next_target;
    context->m_BaseContext.m_BoundRenderTarget = rt ? _rt : DM_RENDER_TARGET_BACKBUFFER;
    context->m_CurrentRenderTarget->m_TransientBufferTypes = params.m_TransientBufferTypes;
    if (starts_new_activation)
        context->m_ApplyRenderTargetLoadOps = 1;
}

static bool WebGPURecreateRenderTargetAttachments(WebGPUContext* webgpu_context, WebGPURenderTarget* rt, uint32_t width, uint32_t height);

static void WebGPUSetRenderTargetSize(HContext context, HRenderTarget render_target, uint32_t width, uint32_t height)
{
    TRACE_CALL;
    WebGPUContext* webgpu_context = (WebGPUContext*)context;
    WebGPURenderTarget* rt = GetAssetFromContainer<WebGPURenderTarget>(webgpu_context->m_BaseContext.m_AssetHandleContainer, render_target);
    if (!rt || rt == webgpu_context->m_MainRenderTarget)
        return;

#if defined(DM_GRAPHICS_WEBGPU2)
    const uint32_t max_dimension = webgpu_context->m_DeviceLimits.maxTextureDimension2D;
#else
    const uint32_t max_dimension = webgpu_context->m_DeviceLimits.limits.maxTextureDimension2D;
#endif
    if (!width || !height || width > max_dimension || height > max_dimension || width > 0xFFFFu || height > 0xFFFFu)
    {
        dmLogError("Unable to resize WebGPU render target to %ux%u; dimensions must be non-zero and no larger than %u.", width, height, dmMath::Min(max_dimension, 0xFFFFu));
        return;
    }
    if (rt->m_Width == width && rt->m_Height == height)
        return;

    WebGPURecreateRenderTargetAttachments(webgpu_context, rt, width, height);
}

// Allocates every attachment before replacing any, so a failure keeps the previous attachments.
static bool WebGPURecreateRenderTargetAttachments(WebGPUContext* webgpu_context, WebGPURenderTarget* rt, uint32_t width, uint32_t height)
{
    WebGPUTexture* resized_colors[MAX_BUFFER_COLOR_ATTACHMENTS] = {};
    WebGPUTexture* resized_resolves[MAX_BUFFER_COLOR_ATTACHMENTS] = {};
    WebGPUTexture* resized_depth_stencil = NULL;
    WGPUTextureView resized_cube_color_views[CUBEMAP_FACE_COUNT][MAX_BUFFER_COLOR_ATTACHMENTS] = {};
    WGPUTextureView resized_cube_depth_stencil_views[CUBEMAP_FACE_COUNT] = {};
    bool allocation_failed = false;

    for (uint32_t i = 0; i < rt->m_Base.m_ColorAttachmentCount && !allocation_failed; ++i)
    {
        const uint32_t color_index = GetBufferTypeIndex(rt->m_ColorBufferTypes[i]);
        WebGPUTexture* old_color = GetAssetFromContainer<WebGPUTexture>(webgpu_context->m_BaseContext.m_AssetHandleContainer, rt->m_TextureColor[i]);
        if (!old_color)
        {
            allocation_failed = true;
            break;
        }
        TextureParams resized_params = rt->m_Base.m_ColorTextureParams[color_index];
        resized_params.m_Width = width;
        resized_params.m_Height = height;
        TextureCreationParams resized_creation_params = WebGPUGetResizedTextureCreationParams(old_color, width, height);
        const WGPUTextureUsage color_usage = (WGPUTextureUsage) (WGPUTextureUsage_RenderAttachment |
            (rt->m_Multisample == 1 ? WGPUTextureUsage_TextureBinding : (WGPUTextureUsage) 0));
        resized_colors[i] = WebGPUCreateRenderTargetTexture(resized_creation_params, resized_params, old_color->m_Format, rt->m_Multisample, color_usage, false);
        allocation_failed = resized_colors[i] == NULL;

        if (!allocation_failed && rt->m_TextureResolve[i])
        {
            WebGPUTexture* old_resolve = GetAssetFromContainer<WebGPUTexture>(webgpu_context->m_BaseContext.m_AssetHandleContainer, rt->m_TextureResolve[i]);
            if (!old_resolve)
            {
                allocation_failed = true;
                break;
            }
            TextureCreationParams resolve_creation_params = WebGPUGetResizedTextureCreationParams(old_resolve, width, height);
            resized_resolves[i] = WebGPUCreateRenderTargetTexture(resolve_creation_params, resized_params, old_resolve->m_Format, 1,
                (WGPUTextureUsage) (WGPUTextureUsage_RenderAttachment | WGPUTextureUsage_TextureBinding), false);
            allocation_failed = resized_resolves[i] == NULL;
        }
    }

    if (!allocation_failed && rt->m_TextureDepthStencil)
    {
        WebGPUTexture* old_depth_stencil = GetAssetFromContainer<WebGPUTexture>(webgpu_context->m_BaseContext.m_AssetHandleContainer, rt->m_TextureDepthStencil);
        if (!old_depth_stencil)
        {
            allocation_failed = true;
        }
        else
        {
            TextureParams resized_params = rt->m_Base.m_DepthStencilTextureParams;
            resized_params.m_Width = width;
            resized_params.m_Height = height;
            TextureCreationParams resized_creation_params = WebGPUGetResizedTextureCreationParams(old_depth_stencil, width, height);
            const bool depth_only_sample_view = (rt->m_BufferTypeFlags & BUFFER_TYPE_DEPTH_BIT) && (rt->m_BufferTypeFlags & BUFFER_TYPE_STENCIL_BIT) && rt->m_Base.m_TextureDepth;
            resized_depth_stencil = WebGPUCreateRenderTargetTexture(resized_creation_params, resized_params, old_depth_stencil->m_Format, rt->m_Multisample,
                                                                    WGPUTextureUsage_RenderAttachment, depth_only_sample_view);
            allocation_failed = resized_depth_stencil == NULL;
        }
    }

    if (!allocation_failed && rt->m_Base.m_TextureType == TEXTURE_TYPE_CUBE_MAP)
    {
        for (uint32_t i = 0; i < rt->m_Base.m_ColorAttachmentCount && !allocation_failed; ++i)
        {
            for (uint32_t face = 0; face < CUBEMAP_FACE_COUNT; ++face)
            {
                resized_cube_color_views[face][i] = WebGPUCreateCubeMapFaceView(resized_colors[i], face);
                if (!resized_cube_color_views[face][i])
                {
                    allocation_failed = true;
                    break;
                }
            }
        }
        if (!allocation_failed && resized_depth_stencil)
        {
            for (uint32_t face = 0; face < CUBEMAP_FACE_COUNT; ++face)
            {
                resized_cube_depth_stencil_views[face] = WebGPUCreateCubeMapFaceView(resized_depth_stencil, face);
                if (!resized_cube_depth_stencil_views[face])
                {
                    allocation_failed = true;
                    break;
                }
            }
        }
    }

    if (allocation_failed)
    {
        for (uint32_t face = 0; face < CUBEMAP_FACE_COUNT; ++face)
        {
            for (uint32_t color = 0; color < MAX_BUFFER_COLOR_ATTACHMENTS; ++color)
            {
                if (resized_cube_color_views[face][color])
                    wgpuTextureViewRelease(resized_cube_color_views[face][color]);
            }
            if (resized_cube_depth_stencil_views[face])
                wgpuTextureViewRelease(resized_cube_depth_stencil_views[face]);
        }
        for (uint32_t i = 0; i < MAX_BUFFER_COLOR_ATTACHMENTS; ++i)
        {
            if (resized_colors[i])
                WebGPUDestroyTexture(resized_colors[i]);
            if (resized_resolves[i])
                WebGPUDestroyTexture(resized_resolves[i]);
        }
        if (resized_depth_stencil)
            WebGPUDestroyTexture(resized_depth_stencil);
        dmLogError("Unable to create WebGPU render target textures of %ux%u (sample count %u).", width, height, rt->m_Base.m_SampleCount);
        return false;
    }

    // Submit every pass that references the old native attachments before
    // swapping resources into the stable Defold texture handles.
    WebGPUSubmitCommandEncoder(webgpu_context);

    // Bind groups retain the old native views even though the Defold texture
    // handles remain stable across a resize. Clear the cache before replacing
    // those views so subsequent draws rebuild bindings for the new textures.
    WebGPUInvalidateBindGroups(webgpu_context);
    if (rt->m_Base.m_TextureType == TEXTURE_TYPE_CUBE_MAP)
        WebGPUReleaseRenderTargetCubeMapViews(rt);

    for (uint32_t i = 0; i < rt->m_Base.m_ColorAttachmentCount; ++i)
    {
        const uint32_t color_index = GetBufferTypeIndex(rt->m_ColorBufferTypes[i]);
        WebGPUTexture* old_color = GetAssetFromContainer<WebGPUTexture>(webgpu_context->m_BaseContext.m_AssetHandleContainer, rt->m_TextureColor[i]);
        WebGPUReplaceTextureResources(old_color, resized_colors[i]);
        if (resized_resolves[i])
        {
            WebGPUTexture* old_resolve = GetAssetFromContainer<WebGPUTexture>(webgpu_context->m_BaseContext.m_AssetHandleContainer, rt->m_TextureResolve[i]);
            WebGPUReplaceTextureResources(old_resolve, resized_resolves[i]);
        }
        if (rt->m_Base.m_TextureType == TEXTURE_TYPE_CUBE_MAP)
        {
            for (uint32_t face = 0; face < CUBEMAP_FACE_COUNT; ++face)
                rt->m_CubeMapColorViews[face][i] = resized_cube_color_views[face][i];
        }
        rt->m_Base.m_ColorTextureParams[color_index].m_Width = width;
        rt->m_Base.m_ColorTextureParams[color_index].m_Height = height;
    }
    if (resized_depth_stencil)
    {
        WebGPUTexture* old_depth_stencil = GetAssetFromContainer<WebGPUTexture>(webgpu_context->m_BaseContext.m_AssetHandleContainer, rt->m_TextureDepthStencil);
        WebGPUReplaceTextureResources(old_depth_stencil, resized_depth_stencil);
        if (rt->m_Base.m_TextureType == TEXTURE_TYPE_CUBE_MAP)
        {
            for (uint32_t face = 0; face < CUBEMAP_FACE_COUNT; ++face)
                rt->m_CubeMapDepthStencilViews[face] = resized_cube_depth_stencil_views[face];
        }
    }

    if (rt->m_BufferTypeFlags & BUFFER_TYPE_DEPTH_BIT)
    {
        rt->m_Base.m_DepthBufferParams.m_Width = width;
        rt->m_Base.m_DepthBufferParams.m_Height = height;
    }
    if (rt->m_BufferTypeFlags & BUFFER_TYPE_STENCIL_BIT)
    {
        rt->m_Base.m_StencilBufferParams.m_Width = width;
        rt->m_Base.m_StencilBufferParams.m_Height = height;
    }
    rt->m_Base.m_DepthStencilTextureParams.m_Width = width;
    rt->m_Base.m_DepthStencilTextureParams.m_Height = height;
    rt->m_Width = width;
    rt->m_Height = height;
    rt->m_Scissor[0] = 0;
    rt->m_Scissor[1] = 0;
    rt->m_Scissor[2] = width;
    rt->m_Scissor[3] = height;
    webgpu_context->m_ViewportChanged = 1;
    if (webgpu_context->m_CurrentRenderTarget == rt)
        webgpu_context->m_ApplyRenderTargetLoadOps = 1;
    return true;
}

static void WebGPUEnableState(HContext context, State state)
{
    TRACE_CALL;
    assert(context);
    SetPipelineStateValue(((WebGPUContext*)context)->m_CurrentPipelineState, state, 1);
}

static void WebGPUDisableState(HContext context, State state)
{
    TRACE_CALL;
    assert(context);
    SetPipelineStateValue(((WebGPUContext*)context)->m_CurrentPipelineState, state, 0);
}

static void WebGPUSetBlendFunc(HContext _context, BlendFactor source_factor, BlendFactor destinaton_factor)
{
    TRACE_CALL;
    assert(_context);
    WebGPUContext* context                                = (WebGPUContext*)_context;
    context->m_CurrentPipelineState.m_BlendSrcFactor      = source_factor;
    context->m_CurrentPipelineState.m_BlendDstFactor      = destinaton_factor;
    context->m_CurrentPipelineState.m_BlendSrcFactorAlpha = source_factor;
    context->m_CurrentPipelineState.m_BlendDstFactorAlpha = destinaton_factor;
    context->m_CurrentPipelineState.m_BlendEquationColor  = BLEND_EQUATION_ADD;
    context->m_CurrentPipelineState.m_BlendEquationAlpha  = BLEND_EQUATION_ADD;
}

static void WebGPUSetBlendFuncSeparate(HContext _context, BlendFactor src_factor_color, BlendFactor dst_factor_color, BlendFactor src_factor_alpha, BlendFactor dst_factor_alpha)
{
    TRACE_CALL;
    assert(_context);
    WebGPUContext* context                                = (WebGPUContext*)_context;
    context->m_CurrentPipelineState.m_BlendSrcFactor      = src_factor_color;
    context->m_CurrentPipelineState.m_BlendDstFactor      = dst_factor_color;
    context->m_CurrentPipelineState.m_BlendSrcFactorAlpha = src_factor_alpha;
    context->m_CurrentPipelineState.m_BlendDstFactorAlpha = dst_factor_alpha;
}

static void WebGPUSetBlendEquationSeparate(HContext _context, BlendEquation equation_color, BlendEquation equation_alpha)
{
    TRACE_CALL;
    assert(_context);
    WebGPUContext* context                                = (WebGPUContext*)_context;
    context->m_CurrentPipelineState.m_BlendEquationColor  = equation_color;
    context->m_CurrentPipelineState.m_BlendEquationAlpha  = equation_alpha;
}

static void WebGPUSetColorMask(HContext _context, bool red, bool green, bool blue, bool alpha)
{
    TRACE_CALL;
    WebGPUContext* context                           = (WebGPUContext*)_context;
    context->m_CurrentPipelineState.m_WriteColorMask = 0;
    if (red)
        context->m_CurrentPipelineState.m_WriteColorMask |= DM_GRAPHICS_STATE_WRITE_R;
    if (green)
        context->m_CurrentPipelineState.m_WriteColorMask |= DM_GRAPHICS_STATE_WRITE_G;
    if (blue)
        context->m_CurrentPipelineState.m_WriteColorMask |= DM_GRAPHICS_STATE_WRITE_B;
    if (alpha)
        context->m_CurrentPipelineState.m_WriteColorMask |= DM_GRAPHICS_STATE_WRITE_A;
}

static void WebGPUSetDepthMask(HContext context, bool enable_mask)
{
    TRACE_CALL;
    assert(context);
    ((WebGPUContext*)context)->m_CurrentPipelineState.m_WriteDepth = enable_mask;
}

static void WebGPUSetDepthFunc(HContext context, CompareFunc func)
{
    TRACE_CALL;
    assert(context);
    ((WebGPUContext*)context)->m_CurrentPipelineState.m_DepthTestFunc = func;
}

static void WebGPUSetViewport(HContext _context, int32_t x, int32_t y, int32_t width, int32_t height)
{
    TRACE_CALL;
    WebGPUContext* context     = (WebGPUContext*)_context;
    context->m_ViewportChanged = 1;
    context->m_ViewportRect[0] = x;
    context->m_ViewportRect[1] = y;
    context->m_ViewportRect[2] = width;
    context->m_ViewportRect[3] = height;
}

static void WebGPUGetViewport(HContext _context, int32_t* x, int32_t* y, uint32_t* width, uint32_t* height)
{
    TRACE_CALL;
    WebGPUContext* context     = (WebGPUContext*)_context;
    *x = context->m_ViewportRect[0];
    *y = context->m_ViewportRect[1];
    *width = context->m_ViewportRect[2];
    *height = context->m_ViewportRect[3];
}

static void WebGPUSetScissor(HContext _context, int32_t x, int32_t y, int32_t width, int32_t height)
{
    TRACE_CALL;
    assert(_context);
    WebGPUContext* context     = (WebGPUContext*)_context;
    context->m_ViewportChanged = 1;
    context->m_ScissorRect[0]  = x;
    context->m_ScissorRect[1]  = y;
    context->m_ScissorRect[2]  = width;
    context->m_ScissorRect[3]  = height;
}

static void WebGPUSetStencilMask(HContext context, uint32_t mask)
{
    TRACE_CALL;
    assert(context);
    ((WebGPUContext*)context)->m_CurrentPipelineState.m_StencilWriteMask = mask;
}

static void WebGPUSetStencilFunc(HContext _context, CompareFunc func, uint32_t ref, uint32_t mask)
{
    TRACE_CALL;
    assert(_context);
    WebGPUContext* context                                 = (WebGPUContext*)_context;
    context->m_CurrentPipelineState.m_StencilFrontTestFunc = (uint8_t)func;
    context->m_CurrentPipelineState.m_StencilBackTestFunc  = (uint8_t)func;
    context->m_CurrentPipelineState.m_StencilReference     = (uint8_t)ref;
    context->m_CurrentPipelineState.m_StencilCompareMask   = (uint8_t)mask;
}

static void WebGPUSetStencilOp(HContext _context, StencilOp sfail, StencilOp dpfail, StencilOp dppass)
{
    TRACE_CALL;
    assert(_context);
    WebGPUContext* context                                    = (WebGPUContext*)_context;
    context->m_CurrentPipelineState.m_StencilFrontOpFail      = sfail;
    context->m_CurrentPipelineState.m_StencilFrontOpDepthFail = dpfail;
    context->m_CurrentPipelineState.m_StencilFrontOpPass      = dppass;
    context->m_CurrentPipelineState.m_StencilBackOpFail       = sfail;
    context->m_CurrentPipelineState.m_StencilBackOpDepthFail  = dpfail;
    context->m_CurrentPipelineState.m_StencilBackOpPass       = dppass;
}

static void WebGPUSetStencilFuncSeparate(HContext _context, FaceType face_type, CompareFunc func, uint32_t ref, uint32_t mask)
{
    TRACE_CALL;
    WebGPUContext* context = (WebGPUContext*)_context;

    if (face_type == FACE_TYPE_BACK)
    {
        context->m_CurrentPipelineState.m_StencilBackTestFunc = (uint8_t)func;
    }
    else
    {
        context->m_CurrentPipelineState.m_StencilFrontTestFunc = (uint8_t)func;
    }
    context->m_CurrentPipelineState.m_StencilReference   = (uint8_t)ref;
    context->m_CurrentPipelineState.m_StencilCompareMask = (uint8_t)mask;
}

static void WebGPUSetStencilOpSeparate(HContext _context, FaceType face_type, StencilOp sfail, StencilOp dpfail, StencilOp dppass)
{
    TRACE_CALL;
    WebGPUContext* context = (WebGPUContext*)_context;

    if (face_type == FACE_TYPE_BACK)
    {
        context->m_CurrentPipelineState.m_StencilBackOpFail      = sfail;
        context->m_CurrentPipelineState.m_StencilBackOpDepthFail = dpfail;
        context->m_CurrentPipelineState.m_StencilBackOpPass      = dppass;
    }
    else
    {
        context->m_CurrentPipelineState.m_StencilFrontOpFail      = sfail;
        context->m_CurrentPipelineState.m_StencilFrontOpDepthFail = dpfail;
        context->m_CurrentPipelineState.m_StencilFrontOpPass      = dppass;
    }
}

static void WebGPUSetFaceWinding(HContext context, FaceWinding face_winding)
{
    TRACE_CALL;
    ((WebGPUContext*)context)->m_CurrentPipelineState.m_FaceWinding = face_winding;
}

static void WebGPUSetCullFace(HContext context, FaceType face_type)
{
    TRACE_CALL;
    assert(context);
}

static void WebGPUSetPolygonOffset(HContext context, float factor, float units)
{
    TRACE_CALL;
    assert(context);
}

static PipelineState WebGPUGetPipelineState(HContext context)
{
    TRACE_CALL;
    return ((WebGPUContext*)context)->m_CurrentPipelineState;
}

static void WebGPUSetTextureAsync(HContext context, HTexture texture, const TextureParams& params, SetTextureAsyncCallback callback, void* user_data)
{
    TRACE_CALL;
    WebGPUSetTexture(context, texture, params);
    if (callback)
        callback(texture, user_data);
}

static bool WebGPUIsExtensionSupported(HContext context, const char* extension)
{
    TRACE_CALL;
    return true;
}

static uint32_t WebGPUGetNumSupportedExtensions(HContext context)
{
    TRACE_CALL;
    return 0;
}

static const char* WebGPUGetSupportedExtension(HContext context, uint32_t index)
{
    TRACE_CALL;
    return "";
}

void WebGPUCleanupRenderPipelineCache(WebGPUContext* context, const uint64_t* key, WGPURenderPipeline* value)
{
    if (*value)
    {
        wgpuRenderPipelineRelease(*value);
    }
}

void WebGPUCleanupComputePipelineCache(WebGPUContext* context, const uint64_t* key, WGPUComputePipeline* value)
{
    wgpuComputePipelineRelease(*value);
}

void WebGPUCleanupSamplerCache(WebGPUContext* context, const uint64_t* key, WGPUSampler* value)
{
    wgpuSamplerRelease(*value);
}

static void WebGPUCloseWindow(HContext _context)
{
    TRACE_CALL;
    assert(_context);
    WebGPUContext* context = (WebGPUContext*)_context;
    if (dmPlatform::GetWindowStateParam(context->m_BaseContext.m_Window, WINDOW_STATE_OPENED))
    {
        WebGPUDetachStencilClearPipelineRequest(context);
        context->m_RenderPipelineCache.Iterate(WebGPUCleanupRenderPipelineCache, context);
        context->m_ComputePipelineCache.Iterate(WebGPUCleanupComputePipelineCache, context);
        WebGPUInvalidateBindGroups(context);
        context->m_SamplerCache.Iterate(WebGPUCleanupSamplerCache, context);

        if (context->m_MainRenderTarget)
        {
            WebGPUDestroyRenderTarget(context->m_MainRenderTarget);
            context->m_MainRenderTarget = NULL;
        }

        context->m_BaseContext.m_Width  = 0;
        context->m_BaseContext.m_Height = 0;
        dmPlatform::CloseWindow(context->m_BaseContext.m_Window);
    }
}

// Objects of a lost device stay valid handles that ignore calls, so they are kept until the device is replaced.
static void WebGPUInvalidateGraphicsHandles(HContext context) { }

static void WebGPURecreateGraphicsHandles(HContext _context)
{
    TRACE_CALL;
    WebGPUContext* context = (WebGPUContext*)_context;
    dmArray<HRenderTarget>& render_targets = context->m_BaseContext.m_RenderTargets;
    for (uint32_t i = 0; i < render_targets.Size(); ++i)
    {
        WebGPURenderTarget* rt = GetAssetFromContainer<WebGPURenderTarget>(context->m_BaseContext.m_AssetHandleContainer, render_targets[i]);
        if (!rt || rt == context->m_MainRenderTarget)
        {
            continue;
        }

        HTexture attachment = rt->m_Base.m_ColorAttachmentCount ? rt->m_TextureColor[0] : rt->m_TextureDepthStencil;
        WebGPUTexture* texture = GetAssetFromContainer<WebGPUTexture>(context->m_BaseContext.m_AssetHandleContainer, attachment);
        // A reload without a preceding device loss keeps the attachments
        if (texture && WebGPUIsTextureStale(texture))
        {
            WebGPURecreateRenderTargetAttachments(context, rt, rt->m_Width, rt->m_Height);
        }
    }
}

// Releases everything owned by the lost device and adopts the requested one. Objects owned by
// the engine are recreated on first use, see WebGPUIsStale.
static void WebGPURestoreDevice(WebGPUContext* context, WebGPUDeviceRequest* request)
{
    TRACE_CALL;
    WebGPUEndComputePass(context);
    WebGPUEndRenderPass(context);
    if (context->m_CommandEncoder)
    {
        wgpuCommandEncoderRelease(context->m_CommandEncoder);
        context->m_CommandEncoder = NULL;
    }

    WebGPUFinishPendingReadbacks(context, false);
    context->m_LastSubmittedRenderPass = context->m_RenderPasses;

    WebGPUDetachStencilClearPipelineRequest(context);
    context->m_RenderPipelineCache.Iterate(WebGPUCleanupRenderPipelineCache, context);
    context->m_RenderPipelineCache.Clear();
    context->m_ComputePipelineCache.Iterate(WebGPUCleanupComputePipelineCache, context);
    context->m_ComputePipelineCache.Clear();
    WebGPUInvalidateBindGroups(context);
    context->m_SamplerCache.Iterate(WebGPUCleanupSamplerCache, context);
    context->m_SamplerCache.Clear();
    WebGPUReleaseScratchUniformBuffers(context);
    WebGPUDestroyDefaultTextures(context);

    if (context->m_Surface)
    {
        wgpuSurfaceUnconfigure(context->m_Surface);
    }

    wgpuQueueRelease(context->m_Queue);
    wgpuDeviceRelease(context->m_Device);
    wgpuAdapterRelease(context->m_Adapter);

    context->m_HasValidationError = 0;
    WebGPUSetDevice(context, request);
    WebGPUCreateDefaultTextures(context);
    context->m_SurfaceNeedsConfigure = 1;
}

static ContextEvent WebGPUPollContextEvent(HContext _context)
{
    TRACE_CALL;
    WebGPUContext* context = (WebGPUContext*)_context;
#if defined(DM_GRAPHICS_DAWN)
    wgpuInstanceProcessEvents(context->m_Instance);
#endif
    if (!context->m_DeviceLost)
    {
        return CONTEXT_EVENT_NONE;
    }

    // Report the loss before replacing the device, so rendering is paused first
    if (!context->m_DeviceLostReported)
    {
        context->m_DeviceLostReported = 1;
        return CONTEXT_EVENT_LOST;
    }

    if (context->m_DeviceRequestDelay)
    {
        --context->m_DeviceRequestDelay;
        return CONTEXT_EVENT_NONE;
    }

    if (!context->m_DeviceRequest)
    {
        WebGPURequestDevice(context);
    }

    WebGPUDeviceRequest* request = context->m_DeviceRequest;
    if (!request->m_Done)
    {
        return CONTEXT_EVENT_NONE;
    }

    context->m_DeviceRequest = NULL;

    if (!request->m_Device || request->m_DeviceLost)
    {
        WebGPUReleaseDeviceRequest(request);
        context->m_DeviceRequestDelay = WEBGPU_DEVICE_REQUEST_RETRY_FRAMES;
        dmLogWarning("WebGPU: Unable to restore the lost device, retrying in %u frames", WEBGPU_DEVICE_REQUEST_RETRY_FRAMES);
        return CONTEXT_EVENT_NONE;
    }

    WebGPURestoreDevice(context, request);
    delete request;
    context->m_DeviceLost         = 0;
    context->m_DeviceLostReported = 0;
    dmLogInfo("WebGPU: Restored device");
    return CONTEXT_EVENT_RESTORED;
}

///////////////////////////////////
// dmsdk / graphics_webgpu.h impls:
///////////////////////////////////


WGPUInstance dmGraphics::WebGPUGetInstance(HContext context)
{
    return ((WebGPUContext*)context)->m_Instance;
}
WGPUAdapter dmGraphics::WebGPUGetAdapter(HContext context)
{
    return ((WebGPUContext*)context)->m_Adapter;
}

WGPUDevice dmGraphics::WebGPUGetDevice(HContext context)
{
    return ((WebGPUContext*)context)->m_Device;
}

WGPUQueue dmGraphics::WebGPUGetQueue(HContext context)
{
    return ((WebGPUContext*)context)->m_Queue;
}

WGPUTexture dmGraphics::WebGPUGetTexture(HContext _context, HTexture _texture)
{
    WebGPUContext* context = (WebGPUContext*) _context;
    WebGPUTexture* texture = GetAssetFromContainer<WebGPUTexture>(context->m_BaseContext.m_AssetHandleContainer, _texture);
    assert(texture);
    return texture->m_Texture;
}

WGPUTextureView dmGraphics::WebGPUGetTextureView(HContext _context, HTexture _texture)
{
    WebGPUContext* context = (WebGPUContext*) _context;
    WebGPUTexture* texture = GetAssetFromContainer<WebGPUTexture>(context->m_BaseContext.m_AssetHandleContainer, _texture);
    assert(texture);
    return texture->m_TextureView;
}

HTexture dmGraphics::WebGPUGetActiveSwapChainTexture(HContext _context)
{
    WebGPUContext* context = (WebGPUContext*) _context;
    if (!context->m_MainRenderTarget)
    {
        return 0;
    }

    if (context->m_MainRenderTarget->m_Multisample == 1)
        return context->m_MainRenderTarget->m_Base.m_TextureColor[0];
    else
        return context->m_MainRenderTarget->m_TextureResolve[0];
}

WGPUCommandEncoder dmGraphics::WebGPUGetActiveCommandEncoder(HContext _context)
{
    WebGPUContext* context = (WebGPUContext*) _context;
    return context->m_CommandEncoder;
}

void dmGraphics::WebGPURenderPassEnd(HContext _context)
{
    TRACE_CALL;
    WebGPUContext* context = (WebGPUContext*) _context;
    RenderPassEnd(context);
}

void dmGraphics::WebGPURenderPassBegin(HContext _context)
{
    TRACE_CALL;
    WebGPUContext* context = (WebGPUContext*) _context;
    context->m_CurrentRenderPass.m_Encoder = RenderPassBegin(context, 0, 0, 0, 0);
}

static GraphicsAdapterFunctionTable WebGPURegisterFunctionTable()
{
    GraphicsAdapterFunctionTable fn_table = {};
    DM_REGISTER_GRAPHICS_FUNCTION_TABLE(fn_table, WebGPU);
    DM_REGISTER_INDIRECT_DRAW_FUNCTIONS(fn_table, WebGPU);
#if defined(DM_GRAPHICS_DAWN)
    DM_REGISTER_GRAPHICS_FUNCTION(fn_table, WebGPU, SetSwapInterval);
#endif
    return fn_table;
}
