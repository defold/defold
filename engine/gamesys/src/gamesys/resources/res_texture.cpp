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

#include "res_texture.h"
#include "gamesys_private.h"

#include <dmsdk/gamesys/resources/res_texture.h>

#include <dlib/log.h>
#include <dlib/memory.h>
#include <dlib/profile.h>
#include <dlib/time.h>
#include <dlib/math.h>
#include <graphics/graphics.h>
namespace dmGameSystem
{
    static const uint32_t MAX_MIPMAP_COUNT = 15; // 2^14 => 16384 (+1 for base mipmap)

    TextureResource::TextureResource()
    {
        memset(this, 0, sizeof(*this));
    }

    struct ImageDesc
    {
        uint8_t*                         m_Memory; // the memory from the resource system, if we've taken ownership
        dmGraphics::TextureImage*        m_DDFImage;
        uint8_t*                         m_DDFImageBytes;
        uint8_t*                         m_DecompressedData[MAX_MIPMAP_COUNT];
        uint32_t                         m_DecompressedDataSize[MAX_MIPMAP_COUNT];
        dmGraphics::TextureImage::Image* m_Image;
        uint8_t*                         m_ImageData;
        dmGraphics::TextureFormat        m_OutputFormat;
        uint32_t                         m_NumMips;
    };

#define CASE_TT(_X, _T) case dmGraphics::TextureImage::_X: return dmGraphics::TEXTURE_ ## _T
    dmGraphics::TextureType TextureImageToTextureType(dmGraphics::TextureImage::Type type)
    {
        switch(type)
        {
            CASE_TT(TYPE_2D,       TYPE_2D);
            CASE_TT(TYPE_2D_ARRAY, TYPE_2D_ARRAY);
            CASE_TT(TYPE_3D,       TYPE_3D);
            CASE_TT(TYPE_CUBEMAP,  TYPE_CUBE_MAP);
            CASE_TT(TYPE_2D_IMAGE, TYPE_IMAGE_2D);
            CASE_TT(TYPE_3D_IMAGE, TYPE_IMAGE_3D);
            default: assert(0);
        }
        return (dmGraphics::TextureType) -1;
    }
#undef CASE_TT

    dmGraphics::TextureFormat TextureImageToTextureFormat(dmGraphics::TextureImage::TextureFormat format)
    {
#define CASE_TF(_X) case dmGraphics::TextureImage::TEXTURE_FORMAT_ ## _X:    return dmGraphics::TEXTURE_FORMAT_ ## _X
        switch (format)
        {
            CASE_TF(LUMINANCE);
            CASE_TF(LUMINANCE_ALPHA);
            CASE_TF(RGB);
            CASE_TF(RGBA);
            CASE_TF(RGB_16BPP);
            CASE_TF(RGBA_16BPP);
            CASE_TF(RGB_PVRTC_2BPPV1);
            CASE_TF(RGB_PVRTC_4BPPV1);
            CASE_TF(RGBA_PVRTC_2BPPV1);
            CASE_TF(RGBA_PVRTC_4BPPV1);
            CASE_TF(RGB_ETC1);
            CASE_TF(RGBA_ETC2);
            CASE_TF(RGB_BC1);
            CASE_TF(RGBA_BC3);
            CASE_TF(R_BC4);
            CASE_TF(RG_BC5);
            CASE_TF(RGBA_BC7);
            CASE_TF(RGB16F);
            CASE_TF(RGB32F);
            CASE_TF(RGBA16F);
            CASE_TF(RGBA32F);
            CASE_TF(R16F);
            CASE_TF(RG16F);
            CASE_TF(R32F);
            CASE_TF(RG32F);
            CASE_TF(R32UI);
            CASE_TF(RGBA32UI);
            // ASTC
            CASE_TF(RGBA_ASTC_4X4);
            CASE_TF(RGBA_ASTC_5X4);
            CASE_TF(RGBA_ASTC_5X5);
            CASE_TF(RGBA_ASTC_6X5);
            CASE_TF(RGBA_ASTC_6X6);
            CASE_TF(RGBA_ASTC_8X5);
            CASE_TF(RGBA_ASTC_8X6);
            CASE_TF(RGBA_ASTC_8X8);
            CASE_TF(RGBA_ASTC_10X5);
            CASE_TF(RGBA_ASTC_10X6);
            CASE_TF(RGBA_ASTC_10X8);
            CASE_TF(RGBA_ASTC_10X10);
            CASE_TF(RGBA_ASTC_12X10);
            CASE_TF(RGBA_ASTC_12X12);

            default: assert(0);
#undef CASE_TF
        }
        return (dmGraphics::TextureFormat)-1;
    }

    static void DestroyTexture(dmGraphics::HContext graphics_context, TextureResource* resource)
    {
        // Attachment wrappers and partially created resources may own no texture.
        if (resource->m_Texture)
        {
            dmGraphics::DeleteTexture(graphics_context, resource->m_Texture);
        }
        delete resource;
    }

    static bool SynchronizeTexture(dmGraphics::HContext graphics_context, dmGraphics::HTexture texture, bool wait)
    {
        while(dmGraphics::GetTextureStatusFlags(graphics_context, texture) & dmGraphics::TEXTURE_STATUS_DATA_PENDING)
        {
            if(!wait)
                return false;
            dmTime::Sleep(250);
        }
        return true;
    }

    static void SetBlankTexture(dmGraphics::HContext context, dmGraphics::HTexture texture, dmGraphics::TextureParams& params)
    {
        const static uint8_t blank[6*4] = {0};
        params.m_Width = 1;
        params.m_Height = 1;
        params.m_Format = dmGraphics::TEXTURE_FORMAT_RGBA;
        params.m_Data = blank;
        params.m_DataSize = 4;
        params.m_MipMap = 0;
        dmGraphics::SetTextureAsync(context, texture, params, 0, (void*) 0);
    }

    static bool ValidateTextureParams(uint32_t tex_width_full, uint32_t tex_height_full, const dmGraphics::TextureParams& params)
    {
        uint16_t tex_width_mipmap  = dmMath::Max((uint16_t) 1, dmGraphics::GetMipmapSize(tex_width_full, params.m_MipMap));
        uint16_t tex_height_mipmap = dmMath::Max((uint16_t) 1, dmGraphics::GetMipmapSize(tex_height_full, params.m_MipMap));
        uint8_t  tex_mipmap_count  = dmGraphics::GetMipmapCount(dmMath::Max(tex_width_full, tex_height_full));

        // Validate mipmap dimensions
        if (params.m_MipMap > tex_mipmap_count || tex_width_mipmap != params.m_Width || tex_height_mipmap != params.m_Height)
        {
            return false;
        }

        // Validate data size (this should be true even if a NULL pointer is passed for the data, i.e blank texture)
        // NOTE! The params.m_Depth is NOT included here. This is because of how the pipeline (and I think, OpenGL adapter is built),
        //       the data size is supposed to be per slice and not the full data size. With this in mind, we unfortunately can't
        //       properly validate 3D textures here. We will have to solve this at some point.
        uint32_t data_size = dmGraphics::GetTextureFormatDataSize(params.m_Format, params.m_Width, params.m_Height);

        // NOTE! We can't check that the _exact_ size matches here (data_size != params.m_DataSize) because the data may be
        //       passed in from a buffer, which can align the data buffer being passed in. So best we can do is make sure
        //       the upload data is big enough.
        if (data_size > params.m_DataSize)
        {
            return false;
        }

        return true;
    }

    static dmResource::Result AcquireResources(const char* path, dmGraphics::HContext context, ImageDesc* image_desc,
        ResTextureUploadParams upload_params, dmGraphics::HTexture texture, dmGraphics::HTexture* texture_out)
    {
        DM_PROFILE_DYN(path, 0);

        if (!image_desc->m_Image)
        {
            dmLogError("No matching texture format found for %s. Using blank texture.", path);

            if (!texture)
            {
                dmGraphics::TextureCreationParams creation_params;
                creation_params.m_Type = TextureImageToTextureType(image_desc->m_DDFImage->m_Type);
                creation_params.m_Width = 1;
                creation_params.m_Height = 1;
                creation_params.m_OriginalWidth = 1;
                creation_params.m_OriginalHeight = 1;
                creation_params.m_MipMapCount = 1;
                texture = dmGraphics::NewTexture(context, creation_params);
            }

            if (texture)
            {
                dmGraphics::TextureParams params;
                dmGraphics::GetDefaultTextureFilters(context, params.m_MinFilter, params.m_MagFilter);
                SetBlankTexture(context, texture, params);
                *texture_out = texture;
                return dmResource::RESULT_OK;
            }
            return dmResource::RESULT_FORMAT_ERROR;
        }

        dmGraphics::TextureImage::Image* image = image_desc->m_Image;
        dmGraphics::TextureFormat output_format = image_desc->m_OutputFormat;
        uint8_t* image_data_alternative = image_desc->m_ImageData;
        uint32_t num_mips = image_desc->m_NumMips;
        bool specific_mip_requested = upload_params.m_UploadSpecificMipmap;

        dmGraphics::TextureParams params;
        dmGraphics::GetDefaultTextureFilters(context, params.m_MinFilter, params.m_MagFilter);

        params.m_Format     = output_format;
        params.m_Width      = image->m_Width;
        params.m_Height     = image->m_Height;
        params.m_Depth      = image->m_Depth;
        params.m_LayerCount = (uint8_t)image_desc->m_DDFImage->m_Count;
        params.m_X          = upload_params.m_X;
        params.m_Y          = upload_params.m_Y;
        params.m_Z          = upload_params.m_Z;
        params.m_Slice      = upload_params.m_Page;
        params.m_SubUpdate  = upload_params.m_SubUpdate;
        params.m_MipMap     = specific_mip_requested ? upload_params.m_MipMap : 0;

        bool new_texture = !texture;
        dmGraphics::TextureInfo texture_info;
        if (new_texture)
        {
            dmGraphics::TextureCreationParams creation_params;

            creation_params.m_Type           = TextureImageToTextureType(image_desc->m_DDFImage->m_Type);
            creation_params.m_Width          = image->m_Width;
            creation_params.m_Height         = image->m_Height;
            creation_params.m_Depth          = image->m_Depth;
            creation_params.m_LayerCount     = (uint8_t)image_desc->m_DDFImage->m_Count;
            creation_params.m_OriginalWidth  = image->m_OriginalWidth;
            creation_params.m_OriginalHeight = image->m_OriginalHeight;
            creation_params.m_MipMapCount    = num_mips;

            if (image_desc->m_DDFImage->m_UsageFlags != 0)
            {
                creation_params.m_UsageHintBits = image_desc->m_DDFImage->m_UsageFlags;
            }
            texture = dmGraphics::NewTexture(context, creation_params);
        }
        else
        {
            texture_info = dmGraphics::GetTextureInfo(context, texture);
            uint16_t tex_width_full    = texture_info.m_Width;
            uint16_t tex_height_full   = texture_info.m_Height;
            uint16_t tex_width_mipmap  = dmGraphics::GetMipmapSize(tex_width_full, params.m_MipMap);
            uint16_t tex_height_mipmap = dmGraphics::GetMipmapSize(tex_height_full, params.m_MipMap);
            uint8_t  tex_mipmap_count  = dmGraphics::GetMipmapCount(dmMath::Max(tex_width_full, tex_height_full));
            uint8_t  tex_page_count    = texture_info.m_PageCount;

            if (specific_mip_requested && params.m_MipMap > tex_mipmap_count)
            {
                dmLogError("Texture mipmap level %u exceeds maximum mipmap level %u.", params.m_MipMap, tex_mipmap_count);
                return dmResource::RESULT_INVALID_DATA;
            }

            if (params.m_SubUpdate && ((params.m_X + params.m_Width) > tex_width_mipmap || (params.m_Y + params.m_Height) > tex_height_mipmap))
            {
                dmLogError("Texture size %ux%u at offset %u,%u exceeds maximum texture size (%ux%u) for mipmap level %u.",
                    params.m_Width, params.m_Height, params.m_X, params.m_Y, tex_width_mipmap, tex_height_mipmap, params.m_MipMap);
                return dmResource::RESULT_INVALID_DATA;
            }

            if (params.m_SubUpdate && params.m_Slice >= tex_page_count)
            {
                dmLogError("Page index %u exceeds maximum texture page count %u", params.m_Slice, tex_page_count);
                return dmResource::RESULT_INVALID_DATA;
            }
        }

        // Need to revert to simple bilinear filtering if no mipmaps were supplied
        if (image->m_MipMapOffset.m_Count <= 1) {
            if (params.m_MinFilter == dmGraphics::TEXTURE_FILTER_LINEAR_MIPMAP_NEAREST) {
                params.m_MinFilter = dmGraphics::TEXTURE_FILTER_LINEAR;
            } else if (params.m_MinFilter == dmGraphics::TEXTURE_FILTER_NEAREST_MIPMAP_NEAREST) {
                params.m_MinFilter = dmGraphics::TEXTURE_FILTER_NEAREST;
            }
        }

        uint32_t max_size = dmGraphics::GetMaxTextureSize(context);
        if (params.m_Width > max_size || params.m_Height > max_size) {
            // dmGraphics::SetTextureAsync will fail if texture is too big; fall back to 1x1 texture.
            dmLogError("Texture size %ux%u exceeds maximum supported texture size (%ux%u). Using blank texture.", params.m_Width, params.m_Height, max_size, max_size);
            SetBlankTexture(context, texture, params);
            *texture_out = texture;
            return dmResource::RESULT_OK;
        }

        // This should not be happening if the max width/height check goes through
        assert(image->m_MipMapOffset.m_Count <= MAX_MIPMAP_COUNT);

        uint16_t tex_width_full  = image->m_Width;
        uint16_t tex_height_full = image->m_Height;

        // If we are uploading data for a mipmap, we need to pass the actual texture size for the validation
        if (params.m_MipMap > 0)
        {
            if (new_texture)
            {
                texture_info = dmGraphics::GetTextureInfo(context, texture);
            }
            tex_width_full  = texture_info.m_Width;
            tex_height_full = texture_info.m_Height;
        }

        // If we requested to upload a specific mipmap, upload only that level
        // It is expected that we only have offsets for that level in the image desc as well
        // -> See script_resource.cpp::SetTexture
        if (specific_mip_requested)
        {
            if (image_desc->m_DecompressedData[0] == 0)
            {
                params.m_Data     = &image_data_alternative[image->m_MipMapOffset[0]];
                params.m_DataSize = image->m_MipMapSize[0];
            }
            else
            {
                params.m_Data     = image_desc->m_DecompressedData[0];
                params.m_DataSize = image_desc->m_DecompressedDataSize[0];
            }

            if (!ValidateTextureParams(tex_width_full, tex_height_full, params))
            {
                dmLogError("Unable to create mipmap %d, texture parameters are invalid.", params.m_MipMap);
                return dmResource::RESULT_FORMAT_ERROR;
            }
            dmGraphics::SetTextureAsync(context, texture, params, 0, 0);
        }
        else
        {
            for (uint32_t i = 0; i < num_mips; ++i)
            {
                if (image_desc->m_DecompressedData[i] == 0)
                {
                    params.m_Data     = &image_data_alternative[image->m_MipMapOffset[i]];
                    params.m_DataSize = image->m_MipMapSize[i];
                }
                else
                {
                    params.m_Data     = image_desc->m_DecompressedData[i];
                    params.m_DataSize = image_desc->m_DecompressedDataSize[i];
                }

                params.m_MipMap = i;
                params.m_Width  = dmMath::Max((uint32_t) 1, image->m_MipMapDimensions[i * 2]);
                params.m_Height = dmMath::Max((uint32_t) 1, image->m_MipMapDimensions[i * 2 + 1]);

                if (!ValidateTextureParams(tex_width_full, tex_height_full, params))
                {
                    dmLogError("Unable to create mipmap %d, texture parameters are invalid.", params.m_MipMap);
                    return dmResource::RESULT_FORMAT_ERROR;
                }

                dmGraphics::SetTextureAsync(context, texture, params, 0, 0);
            }
        }

        *texture_out = texture;
        return dmResource::RESULT_OK;
    }

    static ImageDesc* CreateImage(const char* path, dmGraphics::HContext context, dmGraphics::TextureImage* texture_image, uint8_t* memory, uint8_t* image_bytes)
    {
        ImageDesc* image_desc = new ImageDesc;
        memset(image_desc, 0x0, sizeof(ImageDesc));
        image_desc->m_Memory = memory;
        image_desc->m_DDFImage = texture_image;
        image_desc->m_DDFImageBytes = image_bytes;
        image_desc->m_Image = 0x0;
        image_desc->m_ImageData = 0x0;
        image_desc->m_OutputFormat = dmGraphics::TextureFormat::TEXTURE_FORMAT_RGBA;
        image_desc->m_NumMips = 0;

        if (!image_desc->m_DDFImage || image_desc->m_DDFImage->m_Alternatives.m_Count == 0)
        {
            return image_desc;
        }

        uint32_t alternative_offset = 0;
        for (uint32_t i = 0; i < image_desc->m_DDFImage->m_Alternatives.m_Count; ++i)
        {
            dmGraphics::TextureImage::Image* image = &image_desc->m_DDFImage->m_Alternatives[i];
            dmGraphics::TextureFormat original_format = TextureImageToTextureFormat(image->m_Format);
            dmGraphics::TextureFormat output_format = original_format;
            uint8_t* image_data_alternative = image_desc->m_DDFImageBytes + alternative_offset;
            alternative_offset += image->m_DataSize;
            uint32_t num_mips = image->m_MipMapOffset.m_Count;

            if (dmGraphics::IsFormatTranscoded(image->m_CompressionType))
            {
                num_mips = MAX_MIPMAP_COUNT;
                dmGraphics::TextureType texture_type = TextureImageToTextureType(image_desc->m_DDFImage->m_Type);
                if (image->m_CompressionType == dmGraphics::TextureImage::COMPRESSION_TYPE_BASIS_XUASTC)
                {
                    if (!dmGraphics::IsTextureFormatSupportedForType(context, texture_type, original_format))
                    {
                        if (dmGraphics::IsTextureFormatSupportedForType(context, texture_type, dmGraphics::TEXTURE_FORMAT_RGBA_BC7))
                        {
                            output_format = dmGraphics::TEXTURE_FORMAT_RGBA_BC7;
                        }
                        else if (dmGraphics::IsTextureFormatSupportedForType(context, texture_type, dmGraphics::TEXTURE_FORMAT_RGBA_ETC2))
                        {
                            output_format = dmGraphics::TEXTURE_FORMAT_RGBA_ETC2;
                        }
                        else
                        {
                            output_format = dmGraphics::TEXTURE_FORMAT_RGBA;
                        }
                    }
                }
                else
                {
                    output_format = dmGraphics::GetSupportedCompressionFormatForType(context, output_format, image->m_Width, image->m_Height, texture_type);
                }

                if (!dmGraphics::Transcode(path, image, image_desc->m_DDFImage->m_Count, image_data_alternative, output_format, image_desc->m_DecompressedData, image_desc->m_DecompressedDataSize, &num_mips))
                {
                    dmLogError("Failed to transcode %s", path);
                    continue;
                }
            }

            if (dmGraphics::IsTextureFormatSupportedForType(context, TextureImageToTextureType(image_desc->m_DDFImage->m_Type), output_format))
            {
                image_desc->m_Image = image;
                image_desc->m_ImageData = image_data_alternative;
                image_desc->m_OutputFormat = output_format;
                image_desc->m_NumMips = num_mips;
                break;
            }

        }
        return image_desc;
    }

    static void DestroyImage(ImageDesc* image_desc)
    {
        for (uint32_t i = 0; i < MAX_MIPMAP_COUNT; ++i)
        {
            if(image_desc->m_DecompressedData[i])
            {
                delete[] image_desc->m_DecompressedData[i];
            }
        }

        dmMemory::AlignedFree(image_desc->m_Memory);
        delete image_desc;
    }

    dmResource::Result ResTexturePreload(const dmResource::ResourcePreloadParams* params)
    {
        uint8_t* message_bytes = (uint8_t*) params->m_Buffer;
        int32_t header_size    = ((int32_t*) message_bytes)[0];
        void* buffer           = (void*) (message_bytes + sizeof(int32_t));

        dmGraphics::TextureImage* texture_image;
        dmDDF::Result e = dmDDF::LoadMessage<dmGraphics::TextureImage>(buffer, header_size, (&texture_image));
        if ( e != dmDDF::RESULT_OK )
        {
            return dmResource::RESULT_FORMAT_ERROR;
        }

        uint8_t* image_payload;
        if (texture_image->m_ImageDataAddress)
        {
            image_payload = (uint8_t*) texture_image->m_ImageDataAddress;
        }
        else
        {
            image_payload = message_bytes + header_size + sizeof(int32_t);
        }

        // Depending on whether the call comes from a blocking call on the main thread, or the resource loader
        // we don't want to make an extra copy of the memory.
        // Specifically, if it's a blocking call, we know the main thread won't delete the memory until the texture is created
        uint8_t* memory = 0;
        if (params->m_IsBufferTransferrable) // synchronous call, from dmResource::DoCreateResource()
        {
            memory = (uint8_t*)params->m_Buffer;
        }

        ImageDesc* image_desc = CreateImage(params->m_Filename, (dmGraphics::HContext) params->m_Context, texture_image, memory, image_payload);
        *params->m_PreloadData = image_desc;
        if (params->m_IsBufferOwnershipTransferred && memory != 0)
        {
            *params->m_IsBufferOwnershipTransferred = true;
        }
        return dmResource::RESULT_OK;
    }

    dmResource::Result ResTexturePostCreate(const dmResource::ResourcePostCreateParams* params)
    {
        // Poll state of texture async texture processing and return state. RESULT_PENDING indicates we need to poll again.
        TextureResource* texture_res = (TextureResource*) dmResource::GetResource(params->m_Resource);
        dmGraphics::HContext graphics_context = (dmGraphics::HContext)params->m_Context;

        if (texture_res->m_DelayDelete)
        {
            DestroyTexture(graphics_context, texture_res);
            return dmResource::RESULT_OK;
        }

        if(!SynchronizeTexture(graphics_context, texture_res->m_Texture, false))
        {
            return dmResource::RESULT_PENDING;
        }

        texture_res->m_Uploading = 0;
        ImageDesc* image_desc = (ImageDesc*) params->m_PreloadData;
        dmDDF::FreeMessage(image_desc->m_DDFImage);
        DestroyImage(image_desc);
        dmResource::SetResourceSize(params->m_Resource, dmGraphics::GetTextureResourceSize(graphics_context, texture_res->m_Texture));
        return dmResource::RESULT_OK;
    }

    dmResource::Result ResTextureCreate(const dmResource::ResourceCreateParams* params)
    {
        ResTextureUploadParams upload_params = {};
        dmGraphics::HContext graphics_context = (dmGraphics::HContext) params->m_Context;
        ImageDesc* image_desc = (ImageDesc*) params->m_PreloadData;
        TextureResource* texture_res = new TextureResource();
        texture_res->m_OriginalWidth = 0;
        texture_res->m_OriginalHeight = 0;

        if (image_desc->m_DDFImage->m_Alternatives.m_Count > 0)
        {
            texture_res->m_Uploading = 1;
            dmResource::Result r = AcquireResources(params->m_Filename, graphics_context, image_desc, upload_params, 0, &texture_res->m_Texture);
            if (r == dmResource::RESULT_OK)
            {
                dmResource::SetResource(params->m_Resource, texture_res);

                texture_res->m_OriginalWidth = dmGraphics::GetOriginalTextureWidth(graphics_context, texture_res->m_Texture);
                texture_res->m_OriginalHeight = dmGraphics::GetOriginalTextureHeight(graphics_context, texture_res->m_Texture);
            }
            else
            {
                delete texture_res;
            }
            return r;
        }
        else
        {
            // This allows us to create a texture resource that can contain an empty texture handle,
            // which is needed in some cases where we don't want to have to create a small texture that then
            // has to be removed, e.g render target resources.
            texture_res->m_Texture        = 0;
            dmResource::SetResource(params->m_Resource, texture_res);
        }

        return dmResource::RESULT_OK;
    }

    dmResource::Result ResTextureDestroy(const dmResource::ResourceDestroyParams* params)
    {
        TextureResource* texture_res = (TextureResource*) dmResource::GetResource(params->m_Resource);

        if (texture_res->m_Uploading)
        {
            // The job is currently in flight
            texture_res->m_DelayDelete = 1;
            return dmResource::RESULT_OK;
        }

        dmGraphics::HContext graphics_context = (dmGraphics::HContext)params->m_Context;
        DestroyTexture(graphics_context, texture_res);
        return dmResource::RESULT_OK;
    }

    dmResource::Result ResTextureRecreate(const dmResource::ResourceRecreateParams* params)
    {
        ResTextureReCreateParams* recreate_params = (ResTextureReCreateParams*)params->m_Message;
        dmGraphics::HContext graphics_context = (dmGraphics::HContext)params->m_Context;
        TextureResource* texture_res = (TextureResource*)dmResource::GetResource(params->m_Resource);

        if (recreate_params && recreate_params->m_Mode == RES_TEXTURE_RECREATE_REPLACE)
        {
            // The factory's mutation scope has finished captured readers. Publishing
            // through recreation also refreshes render bindings via reload notifications.
            dmGraphics::HTexture previous = texture_res->m_Texture;
            texture_res->m_Texture = recreate_params->m_Texture;
            texture_res->m_OriginalWidth = dmGraphics::GetOriginalTextureWidth(graphics_context, texture_res->m_Texture);
            texture_res->m_OriginalHeight = dmGraphics::GetOriginalTextureHeight(graphics_context, texture_res->m_Texture);
            dmResource::SetResourceSize(params->m_Resource, dmGraphics::GetTextureResourceSize(graphics_context, texture_res->m_Texture));
            if (previous)
            {
                dmGraphics::DeleteTexture(graphics_context, previous);
            }
            return dmResource::RESULT_OK;
        }

        dmGraphics::TextureImage* texture_image = 0x0;

        if (recreate_params)
        {
            texture_image = (dmGraphics::TextureImage*) recreate_params->m_TextureImage;
        }

        bool texture_image_raw = texture_image != 0x0;

        if(!texture_image_raw)
        {
            uint8_t* message_bytes = (uint8_t*) params->m_Buffer;
            int32_t header_size    = ((int32_t*) message_bytes)[0];
            void* buffer           = (void*) (message_bytes + sizeof(int32_t));

            dmDDF::Result e = dmDDF::LoadMessage<dmGraphics::TextureImage>(buffer, header_size, (&texture_image));
            if ( e != dmDDF::RESULT_OK )
            {
                return dmResource::RESULT_FORMAT_ERROR;
            }

            texture_image->m_ImageDataAddress = (uint64_t) (message_bytes + header_size + sizeof(int32_t));
        }
        dmGraphics::HTexture texture = texture_res->m_Texture;

        // Create the image from the DDF data.
        // Note that the image desc for performance reasons keeps references to the DDF image, meaning they're invalid after the DDF message has been free'd!
        ImageDesc* image_desc = CreateImage(params->m_Filename, (dmGraphics::HContext) params->m_Context, texture_image, 0, (uint8_t*) texture_image->m_ImageDataAddress);

        ResTextureUploadParams upload_params = {};

        if (recreate_params)
        {
            upload_params = recreate_params->m_UploadParams;
        }

        // Set up the new texture (version), wait for it to finish before issuing new requests
        SynchronizeTexture(graphics_context, texture, true);
        dmResource::Result r = AcquireResources(params->m_Filename, graphics_context, image_desc, upload_params, texture, &texture);

        // Texture might have changed
        texture_res->m_Texture = texture;

        // Wait for any async texture uploads
        SynchronizeTexture(graphics_context, texture, true);

        DestroyImage(image_desc);

        if(!texture_image_raw)
        {
            dmDDF::FreeMessage(texture_image);
        }
        if(r == dmResource::RESULT_OK)
        {
            dmResource::SetResourceSize(params->m_Resource, dmGraphics::GetTextureResourceSize(graphics_context, texture));
        }
        return r;
    }
}
