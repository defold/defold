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

#ifndef DM_READ_PIXELS_TESTS_H
#define DM_READ_PIXELS_TESTS_H

#include <string.h>
#include <dlib/array.h>
#include <dlib/log.h>
#include "../graphics.h"

// Compare vertically offset crops, including both edges, with a full read.
// This catches origin, row order, row pitch and writes beyond the requested size.
static bool CheckReadPixelsRegions(dmGraphics::HContext context, uint32_t width, uint32_t height, const uint8_t* expected_pixels)
{
    dmArray<uint8_t> full;
    if (!expected_pixels)
    {
        full.SetCapacity(width * height * 4);
        full.SetSize(full.Capacity());
        memset(full.Begin(), 0, full.Size());
        dmGraphics::ReadPixels(context, 0, 0, width, height, full.Begin(), full.Size());
        expected_pixels = full.Begin();
    }
    const uint32_t crop_width = width > 13 ? 13 : width;
    const uint32_t crop_height = height > 3 ? 3 : 1;
    const uint32_t x = (width - crop_width) / 2;
    const uint32_t ys[] = { 0, (height - crop_height) / 2, height - crop_height };
    dmArray<uint8_t> crop;
    crop.SetCapacity(crop_width * crop_height * 4 + 16);
    crop.SetSize(crop.Capacity());
    for (uint32_t i = 0; i < 3; ++i)
    {
        memset(crop.Begin(), 0xa5, crop.Size());
        dmGraphics::ReadPixels(context, x, ys[i], crop_width, crop_height, crop.Begin(), crop.Size());
        for (uint32_t row = 0; row < crop_height; ++row)
        {
            const uint8_t* expected = expected_pixels + ((height - ys[i] - crop_height + row) * width + x) * 4;
            if (memcmp(expected, crop.Begin() + row * crop_width * 4, crop_width * 4))
            {
                dmLogError("ReadPixels crop mismatch at y=%u, row=%u", ys[i], row);
                return false;
            }
        }
        for (uint32_t j = crop_width * crop_height * 4; j < crop.Size(); ++j)
            if (crop[j] != 0xa5) return false;
    }
    return true;
}

// Uploading a compatible format to mip 1 must preserve mip 0 and its readback layout.
static bool CheckMixedFormatMips(dmGraphics::HContext context, dmGraphics::TextureFormat base_format, dmGraphics::TextureFormat mip_format, bool declare_mips)
{
    using namespace dmGraphics;
    TextureCreationParams creation;
    creation.m_Width = creation.m_Height = 2;
    creation.m_MipMapCount = declare_mips ? 2 : 1;
    HTexture texture = NewTexture(context, creation);
    const uint8_t base[32] = { 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16 };
    const uint32_t pixel_size = GetTextureFormatDataSize(base_format, 1, 1);
    TextureParams upload;
    upload.m_Width = upload.m_Height = 2;
    upload.m_Format = base_format;
    upload.m_Data = base;
    upload.m_DataSize = 4 * pixel_size;
    SetTexture(context, texture, upload);

    const uint8_t mip[] = { 21, 22, 23, 255, 25, 26, 0, 60 };
    upload.m_MipMap = 1;
    upload.m_Width = upload.m_Height = 1;
    upload.m_Format = mip_format;
    upload.m_Data = mip;
    upload.m_DataSize = GetTextureFormatDataSize(mip_format, 1, 1);
    bool valid = IsTextureUploadValid(context, texture, upload);
    SetTexture(context, texture, upload);

    const TextureInfo info = GetTextureInfo(context, texture);
    ReadbackParams region;
    uint8_t pixels[sizeof(base)] = {};
    valid &= info.m_Format == base_format && GetTextureReadbackSize(info, region) == 4 * pixel_size;
    valid &= ReadTexture(context, texture, region, pixels, sizeof(pixels)) == RESULT_OK;
    valid &= !memcmp(pixels, base, 4 * pixel_size);
    region.m_MipMap = 1;
    valid &= GetTextureReadbackSize(info, region) == pixel_size;
    const Result status = ReadTexture(context, texture, region, pixels, sizeof(pixels));
    uint16_t major, minor;
    GetAdapterVersion(context, major, minor);
    const AdapterFamily family = GetInstalledAdapterFamily();
    const bool gles2 = (family == ADAPTER_FAMILY_OPENGL || family == ADAPTER_FAMILY_OPENGLES) && major < 3;
    if (gles2 && !IsExtensionSupported(context, "GL_OES_fbo_render_mipmap"))
    {
        valid &= status == RESULT_NOT_SUPPORTED;
    }
    else
    {
        valid &= status == RESULT_OK && !memcmp(pixels, mip, pixel_size);
    }

    // Sub-updates on GLES require the source channels to match the allocated format.
    upload.m_MipMap = 0;
    upload.m_SubUpdate = true;
    valid &= IsTextureUploadValid(context, texture, upload);
    SetTexture(context, texture, upload);
    region.m_MipMap = 0;
    valid &= GetTextureInfo(context, texture).m_Format == base_format;
    valid &= ReadTexture(context, texture, region, pixels, sizeof(pixels)) == RESULT_OK;
    valid &= !memcmp(pixels, mip, pixel_size) && !memcmp(pixels + pixel_size, base + pixel_size, 3 * pixel_size);
    upload.m_MipMap = 1;
    upload.m_SubUpdate = false;

    // A single-channel mip would need different storage and lose the base.
    upload.m_Format = TEXTURE_FORMAT_LUMINANCE;
    upload.m_DataSize = 1;
    valid &= !IsTextureUploadValid(context, texture, upload);

    // In GL the old mip still exists in the driver after a real format change.
    // It must be defined again before a sub-update can use the new layout.
    if (family == ADAPTER_FAMILY_OPENGL || family == ADAPTER_FAMILY_OPENGLES)
    {
        upload.m_MipMap = 0;
        upload.m_Width = upload.m_Height = 2;
        upload.m_DataSize = 4;
        SetTexture(context, texture, upload);
        valid &= GetTextureInfo(context, texture).m_MipMapCount == 1;
        upload.m_MipMap = 1;
        upload.m_Width = upload.m_Height = 1;
        upload.m_DataSize = 1;
        upload.m_SubUpdate = true;
        valid &= !IsTextureUploadValid(context, texture, upload);
    }

    DeleteTexture(context, texture);
    if (!valid)
    {
        dmLogError("Mixed mip upload changed the base image or readback format for %s.", GetTextureFormatLiteral(base_format));
    }

    return valid;
}

// Some adapters use RGBA storage for RGB uploads. Charge for the storage
// but return only the three requested channels, even for odd-width rows.
static bool CheckRGBReadback(dmGraphics::HContext context)
{
    using namespace dmGraphics;
    const AdapterFamily family = GetInstalledAdapterFamily();
    if (family != ADAPTER_FAMILY_OPENGL && family != ADAPTER_FAMILY_OPENGLES && family != ADAPTER_FAMILY_WEBGPU && family != ADAPTER_FAMILY_DIRECTX)
    {
        return true;
    }

    const uint8_t data[] = { 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18 };
    TextureCreationParams creation;
    creation.m_Width = 3;
    creation.m_Height = 2;
    HTexture texture = NewTexture(context, creation);
    TextureParams upload;
    upload.m_Width = creation.m_Width;
    upload.m_Height = creation.m_Height;
    upload.m_Format = TEXTURE_FORMAT_RGB;
    upload.m_Data = data;
    upload.m_DataSize = sizeof(data);
    SetTexture(context, texture, upload);
    const TextureInfo info = GetTextureInfo(context, texture);
    if (family == ADAPTER_FAMILY_WEBGPU || family == ADAPTER_FAMILY_DIRECTX)
    {
        const uint8_t rgba[24] = {};
        HTexture reference = NewTexture(context, creation);
        upload.m_Format = TEXTURE_FORMAT_RGBA;
        upload.m_Data = rgba;
        upload.m_DataSize = sizeof(rgba);
        SetTexture(context, reference, upload);
        const uint32_t rgb_size = GetTextureResourceSize(context, texture);
        const uint32_t rgba_size = GetTextureResourceSize(context, reference);
        DeleteTexture(context, reference);
        if (rgb_size != rgba_size)
        {
            dmLogError("Adapter reported %u bytes for RGB and %u bytes for equivalent RGBA storage.", rgb_size, rgba_size);
            DeleteTexture(context, texture);
            return false;
        }
    }

    uint8_t result[24];
    memset(result, 0xa5, sizeof(result));
    Result status = ReadTexture(context, texture, ReadbackParams(), result, sizeof(data));
    DeleteTexture(context, texture);
    if (info.m_Format != TEXTURE_FORMAT_RGB || status != RESULT_OK || memcmp(result, data, sizeof(data)) || result[sizeof(data)] != 0xa5)
    {
        dmLogError("RGB8 readback failed with result %d.", status);
        return false;
    }

    return true;
}

// Allocating mip 8 first must retain all 257 base slices. An invalid WebGPU
// copy would discard the queued red clear along with the rest of the encoder.
static bool CheckWebGPUVolumeReadback(dmGraphics::HContext context)
{
    using namespace dmGraphics;
    TextureCreationParams creation;
    creation.m_Type = TEXTURE_TYPE_3D;
    creation.m_Width = 256;
    creation.m_Height = 1;
    creation.m_Depth = 257;
    creation.m_MipMapCount = 9;
    HTexture volume = NewTexture(context, creation);
    const uint32_t texel = 0xff123456;
    TextureParams upload;
    upload.m_Width = upload.m_Height = upload.m_Depth = 1;
    upload.m_MipMap = 8;
    upload.m_Data = &texel;
    upload.m_DataSize = sizeof(texel);
    SetTexture(context, volume, upload);
    upload.m_MipMap = 0;
    upload.m_SubUpdate = 1;
    SetTexture(context, volume, upload);

    RenderTargetCreationParams params;
    params.m_ColorBufferCreationParams[0].m_Width = params.m_ColorBufferParams[0].m_Width = 1;
    params.m_ColorBufferCreationParams[0].m_Height = params.m_ColorBufferParams[0].m_Height = 1;
    params.m_ColorBufferStoreOps[0] = ATTACHMENT_OP_STORE;
    HRenderTarget target = NewRenderTarget(context, BUFFER_TYPE_COLOR0_BIT, params);
    if (!target)
    {
        DeleteTexture(context, volume);
        return false;
    }

    HTexture color = GetRenderTargetTexture(context, target, BUFFER_TYPE_COLOR0_BIT);
    SetRenderTarget(context, target, RenderTargetBindingParams());
    Clear(context, BUFFER_TYPE_COLOR0_BIT, 0, 0, 255, 255, 1.0f, 0);
    uint8_t pixel[4] = {};
    ReadbackParams region;
    region.m_Width = region.m_Height = 1;
    bool valid = ReadTexture(context, color, region, pixel, sizeof(pixel)) == RESULT_OK && pixel[2] == 255;
    Clear(context, BUFFER_TYPE_COLOR0_BIT, 255, 0, 0, 255, 1.0f, 0);
    region.m_Z = 256;
    valid &= ReadTexture(context, volume, region, pixel, sizeof(pixel)) == RESULT_OK;
    region.m_Z = 0;
    valid &= ReadTexture(context, color, region, pixel, sizeof(pixel)) == RESULT_OK && pixel[0] == 255 && pixel[2] == 0;
    SetRenderTarget(context, DM_RENDER_TARGET_BACKBUFFER, RenderTargetBindingParams());
    DeleteRenderTarget(context, target);
    DeleteTexture(context, volume);
    if (!valid)
    {
        dmLogError("WebGPU volume readback failed or discarded a pending clear.");
    }

    return valid;
}

// Float texture sampling alone does not guarantee a color-renderable framebuffer.
static bool SupportsFloatReadback(dmGraphics::HContext context, dmGraphics::TextureFormat format)
{
    using namespace dmGraphics;
    if (!IsTextureFormatSupported(context, format))
    {
        return false;
    }

    const AdapterFamily family = GetInstalledAdapterFamily();
    bool gles = family == ADAPTER_FAMILY_OPENGLES;
#if defined(__EMSCRIPTEN__) || defined(ANDROID) || defined(DM_PLATFORM_IOS)
    gles |= family == ADAPTER_FAMILY_OPENGL;
#endif
    if (!gles)
    {
        return true;
    }

    uint16_t major, minor;
    GetAdapterVersion(context, major, minor);
    return major > 3 || (major == 3 && minor >= 2) ||
           IsExtensionSupported(context, "GL_EXT_color_buffer_float") ||
           IsExtensionSupported(context, "EXT_color_buffer_float") ||
           (format == TEXTURE_FORMAT_RGBA32F && IsExtensionSupported(context, "WEBGL_color_buffer_float"));
}

// The first upload establishes the readback format even when mip 0 has not been defined yet.
static bool CheckGLFirstMipFormat(dmGraphics::HContext context, dmGraphics::TextureFormat format, const void* pixel, uint32_t size)
{
    using namespace dmGraphics;
    TextureCreationParams creation;
    creation.m_Width = creation.m_Height = 2;
    creation.m_MipMapCount = 2;
    HTexture texture = NewTexture(context, creation);
    TextureParams upload;
    upload.m_MipMap = 1;
    upload.m_Width = upload.m_Height = 1;
    upload.m_Format = format;
    upload.m_Data = pixel;
    upload.m_DataSize = size;
    SetTexture(context, texture, upload);

    ReadbackParams region;
    region.m_MipMap = 1;
    const TextureInfo info = GetTextureInfo(context, texture);
    bool valid = info.m_Format == format && GetTextureReadbackSize(info, region) == size;
    // GLES 2 cannot restrict the framebuffer to a partially defined mip chain.
    uint16_t major, minor;
    GetAdapterVersion(context, major, minor);
    if (major >= 3)
    {
        uint8_t result[4] = {};
        valid &= ReadTexture(context, texture, region, result, size) == RESULT_OK && !memcmp(result, pixel, size);
    }

    DeleteTexture(context, texture);
    if (!valid)
    {
        dmLogError("Incorrect %s readback after uploading mip 1 first.", GetTextureFormatLiteral(format));
    }
    return valid;
}

// Check native float precision and tight packing of an odd-width texture crop.
static bool CheckTextureReadback(dmGraphics::HContext context)
{
    using namespace dmGraphics;
    if (!SupportsFloatReadback(context, TEXTURE_FORMAT_R32F))
    {
        return true;
    }

    TextureCreationParams creation;
    creation.m_Width = 4;
    creation.m_Height = 2;
    HTexture texture = NewTexture(context, creation);
    const float data[] = { 0, -4, 0.125f, 64, 1, 2, 3, 4 };
    TextureParams upload;
    upload.m_Format = TEXTURE_FORMAT_R32F;
    upload.m_Width = 4;
    upload.m_Height = 2;
    upload.m_Data = data;
    upload.m_DataSize = sizeof(data);
    SetTexture(context, texture, upload);
    ReadbackParams region;
    region.m_X = 1;
    float result[7] = {};
    const Result status = ReadTexture(context, texture, region, result, sizeof(result));
    DeleteTexture(context, texture);
    if (status != RESULT_OK || memcmp(result, data + 1, 3 * sizeof(float)) ||
        memcmp(result + 3, data + 5, 3 * sizeof(float)) || result[6] != 0)
    {
        dmLogError("R32F readback returned %d and values %g %g %g.", status, result[0], result[1], result[2]);
        return false;
    }
    return true;
}

// Float attachments must preserve the format and require the full destination size.
static bool CheckFloatTargetReadback(dmGraphics::HContext context)
{
    using namespace dmGraphics;
    if (!SupportsFloatReadback(context, TEXTURE_FORMAT_RGBA32F))
    {
        return true;
    }

    RenderTargetCreationParams params;
    params.m_ColorBufferCreationParams[0].m_Width = params.m_ColorBufferParams[0].m_Width = 4;
    params.m_ColorBufferCreationParams[0].m_Height = params.m_ColorBufferParams[0].m_Height = 4;
    params.m_ColorBufferParams[0].m_Format = TEXTURE_FORMAT_RGBA32F;
    params.m_ColorBufferStoreOps[0] = ATTACHMENT_OP_STORE;
    HRenderTarget target = NewRenderTarget(context, BUFFER_TYPE_COLOR0_BIT, params);
    if (!target)
    {
        return false;
    }

    SetRenderTarget(context, target, RenderTargetBindingParams());
    Clear(context, BUFFER_TYPE_COLOR0_BIT, 255, 0, 0, 255, 1.0f, 0);
    ReadbackParams region;
    region.m_Width = region.m_Height = 1;
    float pixel[4] = {};
    const HTexture texture = GetRenderTargetTexture(context, target, BUFFER_TYPE_COLOR0_BIT);
    bool valid = GetTextureInfo(context, texture).m_Format == TEXTURE_FORMAT_RGBA32F;
    valid &= ReadTexture(context, texture, region, pixel, 4) == RESULT_BUFFER_TOO_SMALL;
    valid &= ReadTexture(context, texture, region, pixel, sizeof(pixel)) == RESULT_OK;
    valid &= pixel[0] == 1.0f && pixel[1] == 0.0f && pixel[2] == 0.0f && pixel[3] == 1.0f;
    SetRenderTarget(context, DM_RENDER_TARGET_BACKBUFFER, RenderTargetBindingParams());
    DeleteRenderTarget(context, target);
    if (!valid)
    {
        dmLogError("RGBA32F attachment readback failed, got %g %g %g %g.", pixel[0], pixel[1], pixel[2], pixel[3]);
    }
    return valid;
}

// A sparse attachment must keep its logical slot and format after a resize.
// A lone COLOR2 also requires a valid read and draw buffer when the GL framebuffer is created.
static bool CheckSparseReadback(dmGraphics::HContext context, bool with_color0)
{
    using namespace dmGraphics;
    GraphicsContextLimits limits;
    GetGraphicsContextLimits(context, limits);
    if (limits.m_MaxColorAttachments < 3 || !IsContextFeatureSupported(context, CONTEXT_FEATURE_MULTI_TARGET_RENDERING) ||
        !SupportsFloatReadback(context, TEXTURE_FORMAT_RGBA32F))
    {
        return true;
    }

    RenderTargetCreationParams params;
    params.m_ColorBufferCreationParams[2].m_Width = params.m_ColorBufferParams[2].m_Width = 8;
    params.m_ColorBufferCreationParams[2].m_Height = params.m_ColorBufferParams[2].m_Height = 8;
    params.m_ColorBufferParams[2].m_Format = TEXTURE_FORMAT_RGBA32F;
    params.m_ColorBufferStoreOps[2] = ATTACHMENT_OP_STORE;
    params.m_ColorBufferCreationParams[0] = params.m_ColorBufferCreationParams[2];
    params.m_ColorBufferParams[0] = params.m_ColorBufferParams[2];
    params.m_ColorBufferParams[0].m_Format = TEXTURE_FORMAT_RGBA;
    params.m_ColorBufferStoreOps[0] = ATTACHMENT_OP_STORE;
    const uint32_t flags = BUFFER_TYPE_COLOR2_BIT | (with_color0 ? BUFFER_TYPE_COLOR0_BIT : 0);
    HRenderTarget target = NewRenderTarget(context, flags, params);
    if (!target)
    {
        return false;
    }

    SetRenderTargetSize(context, target, 16, 16);
    SetRenderTarget(context, target, RenderTargetBindingParams());
    // Clear all outputs together. The distinct formats identify the two sparse slots.
    Clear(context, BUFFER_TYPE_COLOR0_BIT | BUFFER_TYPE_COLOR1_BIT | BUFFER_TYPE_COLOR2_BIT, 255, 0, 0, 255, 1.0f, 0);
    const HTexture texture = GetRenderTargetTexture(context, target, BUFFER_TYPE_COLOR2_BIT);
    HTexture bound = 0;
    bool valid = GetRenderTargetTexture(context, DM_RENDER_TARGET_CURRENTLY_BOUND, BUFFER_TYPE_COLOR2_BIT, &bound, 0) == RESULT_OK;
    valid &= bound == texture;
    TextureInfo info = {};
    valid &= GetTextureInfo(context, texture, &info) == RESULT_OK;
    valid &= info.m_Format == TEXTURE_FORMAT_RGBA32F && info.m_Width == 16 && info.m_Height == 16;
    valid &= GetRenderTargetTexture(context, target, BUFFER_TYPE_COLOR1_BIT) == 0;
    ReadbackParams region;
    region.m_X = region.m_Y = 15;
    float pixel[4] = {};
    valid &= ReadTexture(context, bound, region, pixel, sizeof(pixel)) == RESULT_OK;
    valid &= pixel[0] == 1 && pixel[1] == 0 && pixel[2] == 0 && pixel[3] == 1;
    if (with_color0)
    {
        uint8_t rgba[4] = {};
        const HTexture color0 = GetRenderTargetTexture(context, target, BUFFER_TYPE_COLOR0_BIT);
        valid &= color0 != texture && GetTextureInfo(context, color0).m_Format == TEXTURE_FORMAT_RGBA;
        valid &= ReadTexture(context, color0, region, rgba, sizeof(rgba)) == RESULT_OK;
        valid &= rgba[0] == 255 && rgba[1] == 0 && rgba[2] == 0 && rgba[3] == 255;
    }
    SetRenderTarget(context, DM_RENDER_TARGET_BACKBUFFER, RenderTargetBindingParams());
    DeleteRenderTarget(context, target);
    if (!valid)
    {
        dmLogError("Sparse COLOR2 readback failed (mask %u, texture %d, pixel %g %g %g %g).",
                   flags, info.m_Format, pixel[0], pixel[1], pixel[2], pixel[3]);
    }
    return valid;
}

// An active pass can be read with DONT_CARE storage. A stored MSAA resolve remains
// readable even if the multisampled attachment requested memoryless storage.
static bool CheckActivePassReadback(dmGraphics::HContext context, bool msaa)
{
    using namespace dmGraphics;
    RenderTargetCreationParams params;
    params.m_ColorBufferCreationParams[0].m_Width = params.m_ColorBufferParams[0].m_Width = 8;
    params.m_ColorBufferCreationParams[0].m_Height = params.m_ColorBufferParams[0].m_Height = 8;
    if (msaa)
    {
        params.m_SampleCount = 4;
        params.m_ColorBufferCreationParams[0].m_UsageHintBits |= TEXTURE_USAGE_FLAG_MEMORYLESS;
        params.m_ColorBufferStoreOps[0] = ATTACHMENT_OP_STORE;
    }
    HRenderTarget target = NewRenderTarget(context, BUFFER_TYPE_COLOR0_BIT, params);
    if (!target)
    {
        return false;
    }
    const HTexture texture = GetRenderTargetTexture(context, target, BUFFER_TYPE_COLOR0_BIT);
    const TextureInfo info = GetTextureInfo(context, texture);
    const uint32_t samples = GetRenderTargetSampleCount(context, target);
    if (msaa && samples == 1)
    {
        DeleteRenderTarget(context, target);
        return true;
    }

    SetRenderTarget(context, target, RenderTargetBindingParams());
    Clear(context, BUFFER_TYPE_COLOR0_BIT, 21, 34, 56, 255, 1.0f, 0);
    ReadbackParams region;
    region.m_Width = region.m_Height = 1;
    uint8_t pixel[4] = {};
    uint8_t legacy[4] = {};
    bool valid = !(info.m_UsageHintFlags & TEXTURE_USAGE_FLAG_MEMORYLESS);
    valid &= ReadTexture(context, texture, region, pixel, sizeof(pixel)) == RESULT_OK;
    ReadPixels(context, 0, 0, 1, 1, legacy, sizeof(legacy));
    valid &= pixel[0] == 21 && pixel[1] == 34 && pixel[2] == 56 && pixel[3] == 255;
    valid &= legacy[0] == 56 && legacy[1] == 34 && legacy[2] == 21 && legacy[3] == 255;
    SetRenderTarget(context, DM_RENDER_TARGET_BACKBUFFER, RenderTargetBindingParams());
    DeleteRenderTarget(context, target);
    if (!valid)
    {
        dmLogError("Active pass readback failed with %u samples and usage flags %u.", samples, info.m_UsageHintFlags);
    }
    return valid;
}

static void UploadSquareMip(dmGraphics::HContext context, dmGraphics::HTexture texture, uint8_t level, uint16_t size, const uint32_t* pixels)
{
    dmGraphics::TextureParams upload;
    upload.m_MipMap = level;
    upload.m_Width = upload.m_Height = size;
    upload.m_Data = pixels;
    upload.m_DataSize = dmGraphics::GetTextureFormatDataSize(upload.m_Format, size, size);
    dmGraphics::SetTexture(context, texture, upload);
}

// Defining mip 2 after a resize must not make the old mip 1 readable again.
static bool CheckGLMipGapAfterResize(dmGraphics::HContext context)
{
    using namespace dmGraphics;
    TextureCreationParams creation;
    creation.m_Width = creation.m_Height = 8;
    creation.m_MipMapCount = 4;
    HTexture texture = NewTexture(context, creation);
    const uint32_t base[8 * 8] = {};
    const uint32_t old_mip[4 * 4] = { 0xff000022 };
    UploadSquareMip(context, texture, 0, 8, base);
    UploadSquareMip(context, texture, 1, 4, old_mip);

    ReadbackParams region;
    region.m_MipMap = 1;
    region.m_Width = region.m_Height = 1;
    uint32_t pixel = 0xdeadbeef;
    UploadSquareMip(context, texture, 0, 4, base);
    bool valid = ReadTexture(context, texture, region, &pixel, sizeof(pixel)) == RESULT_INVALID_ARGUMENT && pixel == 0xdeadbeef;

    UploadSquareMip(context, texture, 2, 1, base);
    valid &= GetTextureInfo(context, texture).m_MipMapCount == 3;
    valid &= ReadTexture(context, texture, region, &pixel, sizeof(pixel)) == RESULT_INVALID_ARGUMENT && pixel == 0xdeadbeef;

    const uint32_t new_mip[2 * 2] = { 0xff000055 };
    UploadSquareMip(context, texture, 1, 2, new_mip);
    uint16_t major, minor;
    GetAdapterVersion(context, major, minor);
    if (major >= 3 || IsExtensionSupported(context, "GL_OES_fbo_render_mipmap"))
    {
        valid &= ReadTexture(context, texture, region, &pixel, sizeof(pixel)) == RESULT_OK && pixel == new_mip[0];
    }

    DeleteTexture(context, texture);
    if (!valid)
    {
        dmLogError("OpenGL mip 1 readback failed after resizing a texture and defining mip 2.");
    }
    return valid;
}

// The first array mip establishes the layer count. A matching base upload must preserve its pixels.
static bool CheckArrayMipFirst(dmGraphics::HContext context, bool declare_layers)
{
    using namespace dmGraphics;
    TextureCreationParams creation;
    creation.m_Type = TEXTURE_TYPE_2D_ARRAY;
    creation.m_Width = creation.m_Height = 2;
    creation.m_MipMapCount = 2;
    if (declare_layers)
    {
        creation.m_LayerCount = 3;
    }
    HTexture texture = NewTexture(context, creation);
    const uint32_t mip[] = { 0xff000011, 0xff000022, 0xff0000ff };
    const uint32_t base[3 * 2 * 2] = {};
    TextureParams upload;
    upload.m_LayerCount = 3;
    ReadbackParams region;
    region.m_MipMap = 1;
    region.m_Slice = 2;
    bool valid = true;
    for (int level = 1; level >= 0; --level)
    {
        upload.m_MipMap = level;
        upload.m_Width = upload.m_Height = 2 >> level;
        upload.m_Data = level ? mip : base;
        upload.m_DataSize = GetTextureFormatDataSize(upload.m_Format, upload.m_Width, upload.m_Height);
        SetTexture(context, texture, upload);

        const TextureInfo info = GetTextureInfo(context, texture);
        uint32_t pixel = 0;
        const Result result = ReadTexture(context, texture, region, &pixel, sizeof(pixel));
        if (info.m_PageCount != 3 || GetTextureReadbackSize(info, region) != sizeof(pixel) || result != RESULT_OK || pixel != mip[2])
        {
            dmLogError("Array mip 1, slice 2 %s base upload (initial layer count %u) returned layer count %u, result %d and pixel %08x.",
                       level ? "before" : "after", creation.m_LayerCount, info.m_PageCount, result, pixel);
            valid = false;
        }
    }
    DeleteTexture(context, texture);
    return valid;
}

// GLES expands RGB for a declared mip chain and drops alpha for an RGBA update
// to native RGB. Both conversions must skip the padding between cube faces.
static bool CheckCubemapFaceStride(dmGraphics::HContext context, dmGraphics::TextureFormat format)
{
    using namespace dmGraphics;
    TextureCreationParams creation;
    creation.m_Type = TEXTURE_TYPE_CUBE_MAP;
    creation.m_Width = creation.m_Height = 2;
    creation.m_LayerCount = CUBEMAP_FACE_COUNT;
    creation.m_MipMapCount = format == TEXTURE_FORMAT_RGB ? 2 : 1;
    HTexture texture = NewTexture(context, creation);
    TextureParams upload;
    upload.m_Width = upload.m_Height = 2;
    upload.m_LayerCount = CUBEMAP_FACE_COUNT;
    upload.m_MinFilter = TEXTURE_FILTER_NEAREST;
    uint8_t data[CUBEMAP_FACE_COUNT * (4 * 4 + 4)] = {};
    upload.m_Data = data;
    if (format == TEXTURE_FORMAT_RGBA)
    {
        upload.m_Format = TEXTURE_FORMAT_RGB;
        upload.m_DataSize = 4 * 3;
        SetTexture(context, texture, upload);
        upload.m_SubUpdate = true;
    }

    const uint32_t channels = format == TEXTURE_FORMAT_RGB ? 3 : 4;
    upload.m_Format = format;
    upload.m_DataSize = 4 * channels + 4;
    memset(data, 0xee, sizeof(data));
    uint8_t expected[CUBEMAP_FACE_COUNT][4 * 3];
    for (uint32_t face = 0; face < CUBEMAP_FACE_COUNT; ++face)
    {
        for (uint32_t i = 0; i < 4; ++i)
        {
            const uint8_t rgb[] = { (uint8_t)(face + 1), (uint8_t)(i + 11), 37 };
            memcpy(data + face * upload.m_DataSize + i * channels, rgb, sizeof(rgb));
            memcpy(expected[face] + i * 3, rgb, sizeof(rgb));
        }
    }
    SetTexture(context, texture, upload);

    bool valid = GetTextureInfo(context, texture).m_Format == TEXTURE_FORMAT_RGB;
    for (uint32_t face = 0; face < CUBEMAP_FACE_COUNT; ++face)
    {
        ReadbackParams region;
        region.m_CubeMapFace = (CubeMapFace) face;
        uint8_t pixels[4 * 3] = {};
        const Result result = ReadTexture(context, texture, region, pixels, sizeof(pixels));
        if (result != RESULT_OK || memcmp(pixels, expected[face], sizeof(pixels)))
        {
            dmLogError("Cubemap %s face %u with stride %u returned %d and first pixel (%u, %u, %u).",
                       GetTextureFormatLiteral(format), face, upload.m_DataSize, result, pixels[0], pixels[1], pixels[2]);
            valid = false;
        }
    }
    DeleteTexture(context, texture);
    return valid;
}

// Upload distinct rows, layers and mip levels so an incorrect subresource cannot match.
static bool CheckReadbackSubresources(dmGraphics::HContext context, dmGraphics::TextureType type)
{
    using namespace dmGraphics;
    const bool array = type == TEXTURE_TYPE_2D_ARRAY;
    const bool volume = type == TEXTURE_TYPE_3D;
    if ((array && !IsContextFeatureSupported(context, CONTEXT_FEATURE_TEXTURE_ARRAY)) ||
        (volume && !IsContextFeatureSupported(context, CONTEXT_FEATURE_3D_TEXTURES)))
    {
        return true;
    }

    TextureCreationParams creation;
    creation.m_Type = type;
    creation.m_Width = 4;
    creation.m_Height = 4;
    // GLES 2 cannot clamp the mip range, even with OES_fbo_render_mipmap.
    // On newer contexts intentionally leave out level 2 to exercise partial chains.
    uint16_t major, minor;
    GetAdapterVersion(context, major, minor);
    const AdapterFamily family = GetInstalledAdapterFamily();
    const bool gles2 = (family == ADAPTER_FAMILY_OPENGL || family == ADAPTER_FAMILY_OPENGLES) && major < 3;
    creation.m_MipMapCount = array || volume ? 1 : (gles2 ? 3 : 2);
    creation.m_Depth = volume ? 3 : 1;
    creation.m_LayerCount = array ? 3 : 1;
    HTexture texture = NewTexture(context, creation);
    if (!texture)
    {
        return false;
    }

    uint32_t data[48];
    TextureParams upload;
    upload.m_Format = TEXTURE_FORMAT_RGBA;
    upload.m_Depth = creation.m_Depth;
    upload.m_LayerCount = creation.m_LayerCount;
    upload.m_Data = data;
    for (uint32_t mip = 0; mip < creation.m_MipMapCount; ++mip)
    {
        for (uint32_t i = 0; i < DM_ARRAY_SIZE(data); ++i)
        {
            data[i] = 0xff020100u + 64 * mip + i;
        }
        upload.m_MipMap = mip;
        upload.m_Width = creation.m_Width >> mip;
        upload.m_Height = creation.m_Height >> mip;
        upload.m_DataSize = upload.m_Width * upload.m_Height * upload.m_Depth * 4;
        SetTexture(context, texture, upload);
    }

    ReadbackParams region;
    region.m_Slice = array ? 1 : 0;
    region.m_LayerCount = array ? 2 : 1;
    region.m_Z = volume ? 1 : 0;
    region.m_Depth = volume ? 2 : 1;
    region.m_MipMap = array || volume ? 0 : 1;
    region.m_X = 1;
    region.m_Y = 1;
    region.m_Width = region.m_Height = 1;
    uint32_t result[2] = {};
    const uint32_t size = GetTextureReadbackSize(GetTextureInfo(context, texture), region);
    if (size != (array || volume ? sizeof(result) : sizeof(result[0])))
    {
        DeleteTexture(context, texture);
        return false;
    }

    Result status = ReadTexture(context, texture, region, result, size);
    bool valid = status == RESULT_OK;
    if (array || volume)
    {
        valid &= result[0] == data[21] && result[1] == data[37];
    }
    else
    {
        const bool base_only = gles2 && !IsExtensionSupported(context, "GL_OES_fbo_render_mipmap");
        valid = base_only ? status == RESULT_NOT_SUPPORTED : valid && result[0] == 0xff020143u && !result[1];
        // Translating the top-left offset uses the dimensions of this mip, not the base level.
        region.m_Origin = READBACK_ORIGIN_TOP_LEFT;
        if (!base_only)
        {
            valid &= ReadTexture(context, texture, region, result, sizeof(result)) == RESULT_OK;
            valid &= result[0] == 0xff020141u;
        }
        // The temporary mip range must be restored, even if the read failed.
        region.m_Origin = READBACK_ORIGIN_TEXTURE;
        region.m_MipMap = 0;
        uint32_t base_pixel = 0;
        valid &= ReadTexture(context, texture, region, &base_pixel, sizeof(base_pixel)) == RESULT_OK;
        valid &= base_pixel == 0xff020105u;

        // A two-row crop at the top catches a flipped buffer with an untranslated crop.
        region.m_Origin = READBACK_ORIGIN_TOP_LEFT;
        region.m_Y = 0;
        region.m_Height = 2;
        valid &= ReadTexture(context, texture, region, result, sizeof(result)) == RESULT_OK;
        valid &= result[0] == 0xff02010du && result[1] == 0xff020109u;
    }
    DeleteTexture(context, texture);
    if (!valid)
    {
        dmLogError("Subresource readback for %s returned %d and pixels %08x %08x.", GetTextureTypeLiteral(type), status, result[0], result[1]);
        return false;
    }
    return true;
}

// Verifies target selection, MSAA resolve, cube faces, BGRA packing and invalid
// regions. The capture harness supplies an MRT draw; DX12 uses per-attachment clears.
// The caller owns an active frame and supplies a target to restore afterwards.
static bool CheckReadPixelsTargets(dmGraphics::HContext context, dmGraphics::HRenderTarget restore_target,
    void (*draw_mrt)(dmGraphics::HContext, uint32_t, void*), void* user_data)
{
    using namespace dmGraphics;
    const uint32_t size = 16;
    bool valid = CheckRGBReadback(context);
    const AdapterFamily family = GetInstalledAdapterFamily();
    if (family == ADAPTER_FAMILY_OPENGL || family == ADAPTER_FAMILY_OPENGLES || family == ADAPTER_FAMILY_WEBGPU)
    {
        valid &= CheckCubemapFaceStride(context, TEXTURE_FORMAT_RGB);
        valid &= CheckCubemapFaceStride(context, TEXTURE_FORMAT_RGBA);
    }
    valid &= CheckMixedFormatMips(context, TEXTURE_FORMAT_RGB, TEXTURE_FORMAT_RGBA, true);
    valid &= CheckMixedFormatMips(context, TEXTURE_FORMAT_RGBA, TEXTURE_FORMAT_RGB, true);
    if (family == ADAPTER_FAMILY_OPENGL || family == ADAPTER_FAMILY_OPENGLES)
    {
        // GL also accepts levels added to an existing native RGB texture.
        valid &= CheckMixedFormatMips(context, TEXTURE_FORMAT_RGB, TEXTURE_FORMAT_RGBA, false);
        valid &= CheckGLMipGapAfterResize(context);
        const uint8_t rgb[] = { 12, 78, 201 };
        valid &= CheckGLFirstMipFormat(context, TEXTURE_FORMAT_RGB, rgb, sizeof(rgb));
        if (SupportsFloatReadback(context, TEXTURE_FORMAT_R32F))
        {
            const float value = 0.25f;
            valid &= CheckGLFirstMipFormat(context, TEXTURE_FORMAT_R32F, &value, sizeof(value));
        }
    }
    if (family == ADAPTER_FAMILY_METAL || family == ADAPTER_FAMILY_DIRECTX)
    {
        valid &= CheckMixedFormatMips(context, TEXTURE_FORMAT_RGB16F, TEXTURE_FORMAT_RGBA16F, true);
    }
    valid &= CheckTextureReadback(context);
    valid &= CheckFloatTargetReadback(context);
    if ((family == ADAPTER_FAMILY_OPENGL || family == ADAPTER_FAMILY_OPENGLES ||
         family == ADAPTER_FAMILY_WEBGPU || family == ADAPTER_FAMILY_VULKAN) &&
        IsContextFeatureSupported(context, CONTEXT_FEATURE_TEXTURE_ARRAY))
    {
        valid &= CheckArrayMipFirst(context, false);
        valid &= CheckArrayMipFirst(context, true);
    }
    valid &= CheckReadbackSubresources(context, TEXTURE_TYPE_2D);
    valid &= CheckReadbackSubresources(context, TEXTURE_TYPE_2D_ARRAY);
    valid &= CheckReadbackSubresources(context, TEXTURE_TYPE_3D);
    DisableState(context, STATE_SCISSOR_TEST);
    SetColorMask(context, true, true, true, true);
    if (GetInstalledAdapterFamily() == ADAPTER_FAMILY_WEBGPU)
    {
        valid &= CheckWebGPUVolumeReadback(context);
    }
    valid &= CheckSparseReadback(context, false);
    valid &= CheckSparseReadback(context, true);
    valid &= CheckActivePassReadback(context, false);
    valid &= CheckActivePassReadback(context, true);
    if (!valid)
    {
        SetRenderTarget(context, restore_target, RenderTargetBindingParams());
        return false;
    }
    for (uint32_t kind = 0; kind < 3; ++kind)
    {
        RenderTargetCreationParams params;
        if (kind == 1 && !IsContextFeatureSupported(context, CONTEXT_FEATURE_MULTI_TARGET_RENDERING))
        {
            continue;
        }
        params.m_SampleCount = kind == 1 ? 4 : 1;
        params.m_TextureType = kind == 2 ? TEXTURE_TYPE_CUBE_MAP : TEXTURE_TYPE_2D;
        params.m_ColorBufferCreationParams[0].m_Width = size;
        params.m_ColorBufferCreationParams[0].m_Height = size;
        params.m_ColorBufferParams[0].m_Width = size;
        params.m_ColorBufferParams[0].m_Height = size;
        params.m_ColorBufferParams[0].m_Format = TEXTURE_FORMAT_RGBA;
        params.m_ColorBufferLoadOps[0] = ATTACHMENT_OP_LOAD;
        params.m_ColorBufferStoreOps[0] = ATTACHMENT_OP_STORE;
        params.m_ColorBufferCreationParams[1] = params.m_ColorBufferCreationParams[0];
        params.m_ColorBufferParams[1] = params.m_ColorBufferParams[0];
        params.m_ColorBufferLoadOps[1] = ATTACHMENT_OP_LOAD;
        params.m_ColorBufferStoreOps[1] = ATTACHMENT_OP_STORE;
        const uint32_t buffers = BUFFER_TYPE_COLOR0_BIT | (kind == 1 ? BUFFER_TYPE_COLOR1_BIT : 0);
        HRenderTarget target = NewRenderTarget(context, buffers, params);
        if (!target) return false;
        const uint32_t faces = kind == 2 ? 6 : 1;
        // Populate every face before reading, to distinguish the selected face
        // from face zero even when readback interrupts and resumes a render pass.
        for (uint32_t face = 0; face < faces; ++face)
        {
            RenderTargetBindingParams binding = {};
            binding.m_CubeMapFace = (CubeMapFace) face;
            SetRenderTarget(context, target, binding);
            Clear(context, BUFFER_TYPE_COLOR0_BIT, 31 + face * 23, 73, 149, 255, 1.0f, 0);
            if (kind == 1)
            {
                if (draw_mrt)
                {
                    draw_mrt(context, size, user_data);
                }
                else if (family == ADAPTER_FAMILY_DIRECTX)
                {
                    Clear(context, BUFFER_TYPE_COLOR1_BIT, 0, 255, 0, 255, 1.0f, 0);
                }
            }
        }
        for (uint32_t face = 0; face < faces; ++face)
        {
            RenderTargetBindingParams binding = {};
            binding.m_CubeMapFace = (CubeMapFace) face;
            // Select a face independently of the face bound for rendering.
            ReadbackParams sample;
            sample.m_Width = sample.m_Height = 1;
            sample.m_CubeMapFace = (CubeMapFace)face;
            uint8_t pixel[4] = {};
            // Reading the texture first must also resolve pending multisample work.
            const HTexture color = GetRenderTargetTexture(context, target, BUFFER_TYPE_COLOR0_BIT);
            valid &= ReadTexture(context, color, sample, pixel, sizeof(pixel)) == RESULT_OK;
            valid &= pixel[0] == 31 + face * 23 && pixel[1] == 73 && pixel[2] == 149 && pixel[3] == 255;
            if (kind == 1)
            {
                const HTexture color1 = GetRenderTargetTexture(context, target, BUFFER_TYPE_COLOR1_BIT);
                // Without a shader, GL clears both draw buffers to the same color.
                const uint8_t green[] = { 0, 255, 0, 255 };
                const uint8_t* expected = draw_mrt || family == ADAPTER_FAMILY_DIRECTX ? green : pixel;
                uint8_t secondary[4] = {};
                valid &= color1 != color;
                valid &= ReadTexture(context, color1, sample, secondary, sizeof(secondary)) == RESULT_OK;
                valid &= memcmp(secondary, expected, sizeof(secondary)) == 0;
            }
            SetRenderTarget(context, target, binding);

            // The bound face must come from the binding, independently of the previous explicit read.
            HTexture bound = 0;
            sample.m_CubeMapFace = CUBEMAP_FACE_POSITIVE_X;
            valid &= GetRenderTargetTexture(context, DM_RENDER_TARGET_CURRENTLY_BOUND, BUFFER_TYPE_COLOR0_BIT, &bound, &sample.m_CubeMapFace) == RESULT_OK;
            valid &= bound == color && sample.m_CubeMapFace == binding.m_CubeMapFace;
            valid &= ReadTexture(context, bound, sample, pixel, sizeof(pixel)) == RESULT_OK;
            valid &= pixel[0] == 31 + face * 23 && pixel[1] == 73 && pixel[2] == 149 && pixel[3] == 255;
            uint8_t pixels[size * size * 4];
            memset(pixels, 0, sizeof(pixels));
            ReadPixels(context, 0, 0, size, size, pixels, sizeof(pixels));
            for (uint32_t i = 0; i < sizeof(pixels); i += 4)
                valid &= pixels[i] == 149 && pixels[i + 1] == 73 && pixels[i + 2] == 31 + face * 23 && pixels[i + 3] == 255;
            // A second clear and read must include the new work after resuming.
            Clear(context, BUFFER_TYPE_COLOR0_BIT, 197, 59, 11, 255, 1.0f, 0);
            ReadPixels(context, 1, 2, 1, 1, pixels, sizeof(pixels));
            valid &= pixels[0] == 11 && pixels[1] == 59 && pixels[2] == 197 && pixels[3] == 255;
        }
        uint8_t pixels[size * size * 4];
        memset(pixels, 0xa5, sizeof(pixels));
        if (kind == 0)
        {
            // Reading an unbound target leaves the window selected and vice versa.
            ReadbackParams sample;
            sample.m_Width = sample.m_Height = 1;
            SetRenderTarget(context, DM_RENDER_TARGET_BACKBUFFER, RenderTargetBindingParams());
            HTexture window = 0;
            valid &= GetRenderTargetTexture(context, DM_RENDER_TARGET_CURRENTLY_BOUND, BUFFER_TYPE_COLOR0_BIT, &window, 0) == RESULT_OK;
            valid &= window == DM_TEXTURE_BACKBUFFER;
            const HTexture offscreen = GetRenderTargetTexture(context, target, BUFFER_TYPE_COLOR0_BIT);
            valid &= ReadTexture(context, offscreen, sample, pixels, sizeof(pixels)) == RESULT_OK;
            valid &= pixels[0] == 197 && pixels[1] == 59 && pixels[2] == 11;
            Clear(context, BUFFER_TYPE_COLOR0_BIT, 23, 67, 137, 255, 1.0f, 0);
            SetRenderTarget(context, target, RenderTargetBindingParams());
            if (IsContextFeatureSupported(context, CONTEXT_FEATURE_BACKBUFFER_READBACK))
            {
                valid &= ReadTexture(context, window, sample, pixels, sizeof(pixels)) == RESULT_OK;
                valid &= pixels[0] == 137 && pixels[1] == 67 && pixels[2] == 23;
            }

            HTexture bound = 0;
            valid &= GetRenderTargetTexture(context, DM_RENDER_TARGET_CURRENTLY_BOUND, BUFFER_TYPE_COLOR0_BIT, &bound, 0) == RESULT_OK;
            valid &= bound == offscreen;
            valid &= ReadTexture(context, bound, sample, pixels, sizeof(pixels)) == RESULT_OK;
            valid &= pixels[0] == 197 && pixels[1] == 59 && pixels[2] == 11;
            memset(pixels, 0xa5, sizeof(pixels));
        }
        // Expected validation errors must not fail the image runner. Common
        // argument validation only needs one target; bounds vary by adapter.
        const LogSeverity log_level = dmLogGetLevel();
        dmLogSetLevel(LOG_SEVERITY_FATAL);
        if (kind == 0)
        {
            ReadPixels(context, -1, 0, 1, 1, pixels, sizeof(pixels));
            ReadPixels(context, 0, -1, 1, 1, pixels, sizeof(pixels));
            ReadPixels(context, 0, 0, size, size, pixels, 1);
            ReadPixels(context, 0, 0, 0, 1, pixels, sizeof(pixels));
            ReadPixels(context, 0, 0, 1, 0, pixels, sizeof(pixels));
            ReadPixels(context, 0, 0, 1, 1, 0, sizeof(pixels));
            ReadPixels(context, 0, 0, 0xffffffffu, 0xffffffffu, pixels, sizeof(pixels));
        }
        ReadPixels(context, size, 0, 1, 1, pixels, sizeof(pixels));
        ReadPixels(context, 0, size, 1, 1, pixels, sizeof(pixels));
        dmLogSetLevel(log_level);
        for (uint32_t i = 0; i < sizeof(pixels); ++i) valid &= pixels[i] == 0xa5;
        SetRenderTarget(context, restore_target, RenderTargetBindingParams());
        DeleteRenderTarget(context, target);
        if (!valid)
        {
            dmLogError("ReadPixels target checks failed for kind %u (2D=0, MSAA=1, cube=2)", kind);
            return false;
        }
    }
    return valid;
}

#endif
