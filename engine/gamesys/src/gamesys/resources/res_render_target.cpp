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

#include "res_render_target.h"
#include "res_texture.h"
#include "gamesys_private.h"

#include <dmsdk/graphics/graphics.h>

#include <resource/resource.h>
#include <dlib/log.h>
#include <dlib/dstrings.h>

#include <render/render.h>
#include <render/render_frame.h>
#include <render/render_target_ddf.h>

namespace dmGameSystem
{
    dmResource::Result ResRenderTargetPreload(const dmResource::ResourcePreloadParams* params)
    {
        dmRenderDDF::RenderTargetDesc* RenderTarget;
        dmDDF::Result e = dmDDF::LoadMessage(params->m_Buffer, params->m_BufferSize, &dmRenderDDF_RenderTargetDesc_DESCRIPTOR, (void**) &RenderTarget);
        if (e != dmDDF::RESULT_OK)
        {
            return dmResource::RESULT_DDF_ERROR;
        }

        *params->m_PreloadData = RenderTarget;
        return dmResource::RESULT_OK;
    }

    static void GetRenderTargetParams(dmRenderDDF::RenderTargetDesc* ddf, uint32_t& buffer_type_flags, dmGraphics::RenderTargetCreationParams& params)
    {
        assert(ddf->m_ColorAttachments.m_Count <= dmGraphics::MAX_BUFFER_COLOR_ATTACHMENTS);
        params.m_SampleCount = ddf->m_SampleCount == 0 ? 1 : ddf->m_SampleCount;
        params.m_TextureType = TextureImageToTextureType(ddf->m_Type);

        for (int i = 0; i < ddf->m_ColorAttachments.m_Count; ++i)
        {
            buffer_type_flags                                  |= dmGraphics::GetBufferTypeFromIndex(i);
            dmRenderDDF::RenderTargetDesc::ColorAttachment& att = ddf->m_ColorAttachments[i];
            dmGraphics::TextureFormat format                    = TextureImageToTextureFormat(att.m_Format);

            params.m_ColorBufferCreationParams[i].m_Type           = dmGraphics::TEXTURE_TYPE_2D;
            params.m_ColorBufferCreationParams[i].m_Width          = att.m_Width;
            params.m_ColorBufferCreationParams[i].m_Height         = att.m_Height;
            params.m_ColorBufferCreationParams[i].m_OriginalWidth  = att.m_Width;
            params.m_ColorBufferCreationParams[i].m_OriginalHeight = att.m_Height;
            params.m_ColorBufferCreationParams[i].m_MipMapCount    = 1;

            params.m_ColorBufferParams[i].m_Data       = 0;
            params.m_ColorBufferParams[i].m_DataSize   = 0;
            params.m_ColorBufferParams[i].m_Format     = format;
            params.m_ColorBufferParams[i].m_Width      = att.m_Width;
            params.m_ColorBufferParams[i].m_Height     = att.m_Height;
            params.m_ColorBufferParams[i].m_Depth      = 1;
            params.m_ColorBufferParams[i].m_LayerCount = 1;

            // Preserve color contents across target switches and frames, as OpenGL does.
            params.m_ColorBufferLoadOps[i]  = dmGraphics::ATTACHMENT_OP_LOAD;
            params.m_ColorBufferStoreOps[i] = dmGraphics::ATTACHMENT_OP_STORE;
        }

        if (ddf->m_DepthStencilAttachment.m_Width > 0 && ddf->m_DepthStencilAttachment.m_Height > 0)
        {
            // TODO: At some point in the future we should support these formats in the engine,
            //       but for now we will always create a render target with whatever default format we use.
            const bool has_depth   = true;
            const bool has_stencil = true;

            if (has_depth)
            {
                buffer_type_flags |= dmGraphics::BUFFER_TYPE_DEPTH_BIT;
                params.m_DepthBufferCreationParams.m_Type           = dmGraphics::TEXTURE_TYPE_2D;
                params.m_DepthBufferCreationParams.m_Width          = ddf->m_DepthStencilAttachment.m_Width;
                params.m_DepthBufferCreationParams.m_Height         = ddf->m_DepthStencilAttachment.m_Height;
                params.m_DepthBufferCreationParams.m_OriginalWidth  = ddf->m_DepthStencilAttachment.m_Width;
                params.m_DepthBufferCreationParams.m_OriginalHeight = ddf->m_DepthStencilAttachment.m_Height;
                params.m_DepthBufferCreationParams.m_MipMapCount    = 1;

                params.m_DepthBufferParams.m_Data       = 0;
                params.m_DepthBufferParams.m_DataSize   = 0;
                params.m_DepthBufferParams.m_Format     = dmGraphics::TEXTURE_FORMAT_DEPTH;
                params.m_DepthBufferParams.m_Width      = ddf->m_DepthStencilAttachment.m_Width;
                params.m_DepthBufferParams.m_Height     = ddf->m_DepthStencilAttachment.m_Height;
                params.m_DepthBufferParams.m_Depth      = 1;
                params.m_DepthBufferParams.m_LayerCount = 1;

                params.m_DepthTexture = ddf->m_DepthStencilAttachment.m_TextureStorage;
            }

            if (has_stencil)
            {
                buffer_type_flags |= dmGraphics::BUFFER_TYPE_STENCIL_BIT;

                params.m_StencilBufferCreationParams.m_Type           = dmGraphics::TEXTURE_TYPE_2D;
                params.m_StencilBufferCreationParams.m_Width          = ddf->m_DepthStencilAttachment.m_Width;
                params.m_StencilBufferCreationParams.m_Height         = ddf->m_DepthStencilAttachment.m_Height;
                params.m_StencilBufferCreationParams.m_OriginalWidth  = ddf->m_DepthStencilAttachment.m_Width;
                params.m_StencilBufferCreationParams.m_OriginalHeight = ddf->m_DepthStencilAttachment.m_Height;
                params.m_StencilBufferCreationParams.m_MipMapCount    = 1;

                params.m_StencilBufferParams.m_Data       = 0;
                params.m_StencilBufferParams.m_DataSize   = 0;
                params.m_StencilBufferParams.m_Format     = dmGraphics::TEXTURE_FORMAT_STENCIL;
                params.m_StencilBufferParams.m_Width      = ddf->m_DepthStencilAttachment.m_Width;
                params.m_StencilBufferParams.m_Height     = ddf->m_DepthStencilAttachment.m_Height;
                params.m_StencilBufferParams.m_Depth      = 1;
                params.m_StencilBufferParams.m_LayerCount = 1;
                params.m_StencilTexture                   = false; // Currently not supported
            }
        }
    }

    static void ReleaseAttachments(dmResource::HFactory factory, RenderTargetResource* rt_resource)
    {
        for (int i = 0; i < dmGraphics::MAX_BUFFER_COLOR_ATTACHMENTS; ++i)
        {
            if (rt_resource->m_ColorAttachmentResources[i])
            {
                dmResource::Release(factory, rt_resource->m_ColorAttachmentResources[i]);
            }
        }

        if (rt_resource->m_DepthAttachmentResource)
        {
            dmResource::Release(factory, rt_resource->m_DepthAttachmentResource);
        }
    }

    static void SetAttachmentTexture(dmGraphics::HContext graphics_context, TextureResource* resource, dmGraphics::HTexture texture)
    {
        resource->m_Texture = texture;
        resource->m_OriginalWidth = texture ? dmGraphics::GetOriginalTextureWidth(graphics_context, texture) : 0;
        resource->m_OriginalHeight = texture ? dmGraphics::GetOriginalTextureHeight(graphics_context, texture) : 0;
    }

    static void UpdateAttachments(dmGraphics::HContext graphics_context, RenderTargetResource* rt_resource, dmGraphics::HRenderTarget target)
    {
        for (uint32_t i = 0; i < dmGraphics::MAX_BUFFER_COLOR_ATTACHMENTS; ++i)
        {
            if (rt_resource->m_ColorAttachmentResources[i])
            {
                dmGraphics::HTexture texture = target ? dmGraphics::GetRenderTargetTexture(graphics_context, target, dmGraphics::GetBufferTypeFromIndex(i)) : 0;
                SetAttachmentTexture(graphics_context, rt_resource->m_ColorAttachmentResources[i], texture);
            }
        }

        if (rt_resource->m_DepthAttachmentResource)
        {
            dmGraphics::HTexture texture = target ? dmGraphics::GetRenderTargetTexture(graphics_context, target, dmGraphics::BUFFER_TYPE_DEPTH_BIT) : 0;
            SetAttachmentTexture(graphics_context, rt_resource->m_DepthAttachmentResource, texture);
        }
    }

    static dmGraphics::HTexture DetachTexture(dmGraphics::HContext graphics_context, dmGraphics::HRenderTarget target, dmGraphics::BufferType type, TextureResource* wrapper)
    {
        if (!wrapper)
        {
            return 0;
        }

        // A retry can repoint a named wrapper before a failed worker load is destroyed.
        dmGraphics::HTexture texture = dmGraphics::GetRenderTargetTexture(graphics_context, target, type);
        if (wrapper->m_Texture == texture)
        {
            SetAttachmentTexture(graphics_context, wrapper, 0);
        }

        return texture;
    }

    static inline void FillTextureAttachmentResourcePath(const char* file_name, dmGraphics::BufferType buffer_type, char* buf, uint32_t buf_size)
    {
        if (dmGraphics::IsColorBufferType(buffer_type))
        {
            dmSnPrintf(buf, buf_size, "%s_color_%d.texturec", file_name, dmGraphics::GetBufferTypeIndex(buffer_type));
        }
        else if (buffer_type == dmGraphics::BUFFER_TYPE_DEPTH_BIT)
        {
            dmSnPrintf(buf, buf_size, "%s_depth.texturec", file_name);
        }
        else if (buffer_type == dmGraphics::BUFFER_TYPE_STENCIL_BIT)
        {
            dmSnPrintf(buf, buf_size, "%s_stencil.texturec", file_name);
        }
    }

    static dmResource::Result CreateAttachmentTexture(dmResource::HFactory factory,
                                                      RenderTargetResource* rt_resource, dmGraphics::BufferType buffer_type, const char* path,
                                                      char* path_buffer, uint32_t path_buffer_size, dmArray<uint8_t>& buffer)
    {
        if (dmGraphics::IsColorBufferType(buffer_type))
        {
            uint32_t buffer_index = dmGraphics::GetBufferTypeIndex(buffer_type);
            assert(rt_resource->m_ColorAttachmentResources[buffer_index] == 0x0);
            FillTextureAttachmentResourcePath(path, buffer_type, path_buffer, path_buffer_size);
            dmResource::Result res = dmResource::CreateResource(factory, path_buffer, buffer.Begin(), buffer.Size(), (void**) &rt_resource->m_ColorAttachmentResources[buffer_index]);
            if (res != dmResource::RESULT_OK)
            {
                return res;
            }

            rt_resource->m_ColorAttachmentPaths[buffer_index] = dmHashString64(path_buffer);
        }
        else if (buffer_type == dmGraphics::BUFFER_TYPE_DEPTH_BIT)
        {
            assert(rt_resource->m_DepthAttachmentResource == 0x0);
            FillTextureAttachmentResourcePath(path, dmGraphics::BUFFER_TYPE_DEPTH_BIT, path_buffer, path_buffer_size);
            dmResource::Result res = dmResource::CreateResource(factory, path_buffer, buffer.Begin(), buffer.Size(), (void**) &rt_resource->m_DepthAttachmentResource);
            if (res != dmResource::RESULT_OK)
            {
                return res;
            }

            rt_resource->m_DepthAttachmentPath = dmHashString64(path_buffer);
        }

        return dmResource::RESULT_OK;
    }

    static dmResource::Result CreateAttachmentResources(dmResource::HFactory factory, RenderTargetResource* rt_resource, const char* path, uint32_t num_color_textures, bool depth_texture)
    {
        // Create 'dummy' texture resources for each color buffer (and depth/stencil buffer)
        // so that each attachment can be used as a texture elsewhere in the engine.
        // Existing named wrappers are retained without changing their handles until
        // every attachment is ready. A failed reload leaves the published target intact.
        dmGraphics::TextureImage texture_image = {};
        dmArray<uint8_t> texture_resource_buffer;
        FillTextureResourceBuffer(&texture_image, texture_resource_buffer);

        char path_buffer[256];
        for (int i = 0; i < num_color_textures; ++i)
        {
            dmResource::Result res = CreateAttachmentTexture(factory, rt_resource, dmGraphics::GetBufferTypeFromIndex(i), path, path_buffer, sizeof(path_buffer), texture_resource_buffer);
            if (res != dmResource::RESULT_OK)
            {
                return res;
            }
        }

        if (depth_texture)
        {
            dmResource::Result res = CreateAttachmentTexture(factory, rt_resource, dmGraphics::BUFFER_TYPE_DEPTH_BIT, path, path_buffer, sizeof(path_buffer), texture_resource_buffer);
            if (res != dmResource::RESULT_OK)
            {
                return res;
            }
        }

        return dmResource::RESULT_OK;
    }

    dmResource::Result ResRenderTargetCreate(const dmResource::ResourceCreateParams* params)
    {
        dmRender::HRenderContext render_context = (dmRender::HRenderContext) params->m_Context;
        dmGraphics::HContext graphics_context = dmRender::GetGraphicsContext(render_context);

        dmRenderDDF::RenderTargetDesc* ddf = (dmRenderDDF::RenderTargetDesc*) params->m_PreloadData;

        uint32_t num_color_textures = ddf->m_ColorAttachments.m_Count;
        uint32_t buffer_type_flags = 0;
        dmGraphics::RenderTargetCreationParams rt_params = {};
        GetRenderTargetParams(ddf, buffer_type_flags, rt_params);

        dmDDF::FreeMessage(ddf);

        RenderTargetResource* rt_resource = new RenderTargetResource();
        rt_resource->m_RenderTarget       = dmGraphics::NewRenderTarget(graphics_context, buffer_type_flags, rt_params);
        if (!rt_resource->m_RenderTarget)
        {
            delete rt_resource;
            return dmResource::RESULT_FORMAT_ERROR;
        }

        dmResource::Result res = CreateAttachmentResources(params->m_Factory, rt_resource, params->m_Filename, num_color_textures, rt_params.m_DepthTexture);
        if (res != dmResource::RESULT_OK)
        {
            dmGraphics::DeleteRenderTarget(graphics_context, rt_resource->m_RenderTarget);
            ReleaseAttachments(params->m_Factory, rt_resource);
            delete rt_resource;
            return res;
        }

        rt_resource->m_Path = strdup(params->m_Filename);
        UpdateAttachments(graphics_context, rt_resource, rt_resource->m_RenderTarget);
        dmResource::SetResource(params->m_Resource, (void*) rt_resource);

        return dmResource::RESULT_OK;
    }

    static void GetAttachmentTextures(const RenderTargetResource* resource, dmGraphics::HTexture* textures)
    {
        for (uint32_t i = 0; i < dmGraphics::MAX_BUFFER_COLOR_ATTACHMENTS; ++i)
        {
            textures[i] = resource->m_ColorAttachmentResources[i] ? resource->m_ColorAttachmentResources[i]->m_Texture : 0;
        }

        textures[dmGraphics::MAX_BUFFER_COLOR_ATTACHMENTS] = resource->m_DepthAttachmentResource ? resource->m_DepthAttachmentResource->m_Texture : 0;
    }

    dmResource::Result ResRenderTargetDestroy(const dmResource::ResourceDestroyParams* params)
    {
        dmRender::HRenderContext render_context = (dmRender::HRenderContext) params->m_Context;
        dmGraphics::HContext graphics_context = dmRender::GetGraphicsContext(render_context);
        RenderTargetResource* rt_resource = (RenderTargetResource*) dmResource::GetResource(params->m_Resource);
        dmGraphics::HTexture textures[dmGraphics::MAX_BUFFER_COLOR_ATTACHMENTS + 1];
        dmGraphics::HRenderTarget target = rt_resource->m_RenderTarget;
        for (uint32_t i = 0; i < dmGraphics::MAX_BUFFER_COLOR_ATTACHMENTS; ++i)
        {
            textures[i] = DetachTexture(graphics_context, target, dmGraphics::GetBufferTypeFromIndex(i), rt_resource->m_ColorAttachmentResources[i]);
        }

        textures[dmGraphics::MAX_BUFFER_COLOR_ATTACHMENTS] = DetachTexture(graphics_context, target, dmGraphics::BUFFER_TYPE_DEPTH_BIT, rt_resource->m_DepthAttachmentResource);
        dmRender::ClearRenderResourceBindings(render_context, dmRender::RENDER_RESOURCE_TYPE_RENDER_TARGET, (uint64_t)target, textures, DM_ARRAY_SIZE(textures));
        dmGraphics::DeleteRenderTarget(graphics_context, target);
        ReleaseAttachments(params->m_Factory, rt_resource);
        free(rt_resource->m_Path);
        delete rt_resource;
        return dmResource::RESULT_OK;
    }

    dmResource::Result ResRenderTargetRecreate(const dmResource::ResourceRecreateParams* params)
    {
        dmRender::HRenderContext render_context = (dmRender::HRenderContext) params->m_Context;
        // Publication updates both game-owned wrappers and render-owned bindings inline.
        dmRender::HRenderExecution execution = dmRender::GetRenderExecution(render_context);
        if (!dmRender::IsRenderExecutionOwner(execution, dmRender::EXECUTION_OWNER_GAME) ||
            !dmRender::IsRenderExecutionOwner(execution, dmRender::EXECUTION_OWNER_RENDER))
        {
            return dmResource::RESULT_NOT_SUPPORTED;
        }

        dmGraphics::HContext graphics_context = dmRender::GetGraphicsContext(render_context);
        dmRenderDDF::RenderTargetDesc* ddf;
        dmDDF::Result e = dmDDF::LoadMessage(params->m_Buffer, params->m_BufferSize, &dmRenderDDF_RenderTargetDesc_DESCRIPTOR, (void**) &ddf);
        if (e != dmDDF::RESULT_OK)
        {
            return dmResource::RESULT_DDF_ERROR;
        }

        RenderTargetResource* rt_resource = (RenderTargetResource*) dmResource::GetResource(params->m_Resource);

        uint32_t num_color_textures = ddf->m_ColorAttachments.m_Count;
        uint32_t buffer_type_flags = 0;
        dmGraphics::RenderTargetCreationParams rt_params = {};
        GetRenderTargetParams(ddf, buffer_type_flags, rt_params);
        dmDDF::FreeMessage(ddf);

        RenderTargetResource replacement = {};
        replacement.m_Path = rt_resource->m_Path;
        replacement.m_RenderTarget = dmGraphics::NewRenderTarget(graphics_context, buffer_type_flags, rt_params);
        if (!replacement.m_RenderTarget)
        {
            return dmResource::RESULT_FORMAT_ERROR;
        }

        dmResource::Result res = CreateAttachmentResources(params->m_Factory, &replacement, replacement.m_Path, num_color_textures, rt_params.m_DepthTexture);
        if (res != dmResource::RESULT_OK)
        {
            dmGraphics::DeleteRenderTarget(graphics_context, replacement.m_RenderTarget);
            ReleaseAttachments(params->m_Factory, &replacement);
            return res;
        }

        // The factory mutation guard has drained old frame readers. Publish all
        // handles together, preserving wrappers held by materials or other users.
        // Removed attachments remain empty if an external owner still retains them.
        RenderTargetResource previous = *rt_resource;
        dmGraphics::HTexture previous_textures[dmGraphics::MAX_BUFFER_COLOR_ATTACHMENTS + 1];
        GetAttachmentTextures(&previous, previous_textures);
        UpdateAttachments(graphics_context, &previous, 0);
        *rt_resource = replacement;
        UpdateAttachments(graphics_context, rt_resource, rt_resource->m_RenderTarget);

        dmGraphics::HTexture textures[dmGraphics::MAX_BUFFER_COLOR_ATTACHMENTS + 1];
        GetAttachmentTextures(rt_resource, textures);
        dmRender::RefreshRenderTargetTextureBindings(render_context, previous_textures, textures, DM_ARRAY_SIZE(textures));
        dmGraphics::DeleteRenderTarget(graphics_context, previous.m_RenderTarget);
        ReleaseAttachments(params->m_Factory, &previous);
        return dmResource::RESULT_OK;
    }

}
