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

#include <gamesys/resources/res_ttf.h>
#include <dmsdk/dlib/log.h>
#include <dmsdk/font/font.h>
#include <dmsdk/resource/resource.h>

namespace dmGameSystem
{

    static TTFFace* NewFace(TTFResource* resource, HFont font)
    {
        TTFFace* face = new TTFFace;
        face->m_Resource = resource;
        face->m_Font = font;
        face->m_RefCount = 1;
        return face;
    }

    static void DeleteResource(TTFResource* resource)
    {
        ReleaseTTFFace(resource->m_Face);
        delete resource;
    }

    static dmResource::Result TTF_Create(const dmResource::ResourceCreateParams* params)
    {
        HFont font = FontLoadFromMemory(params->m_Filename, (void*)params->m_Buffer, params->m_BufferSize, true);
        if (!font)
        {
            dmLogError("Failed to load font from '%s'", params->m_Filename);
            return dmResource::RESULT_INVALID_DATA;
        }
        TTFResource* resource = new TTFResource;
        resource->m_Face = NewFace(resource, font);

        dmResource::SetResource(params->m_Resource, resource);
        dmResource::SetResourceSize(params->m_Resource, FontGetResourceSize(font));
        return dmResource::RESULT_OK;
    }

    static dmResource::Result TTF_Destroy(const dmResource::ResourceDestroyParams* params)
    {
        TTFResource* resource = (TTFResource*)dmResource::GetResource(params->m_Resource);
        DeleteResource(resource);
        return dmResource::RESULT_OK;
    }

    static dmResource::Result TTF_Recreate(const dmResource::ResourceRecreateParams* params)
    {
        TTFResource* resource = (TTFResource*)dmResource::GetResource(params->m_Resource);
        TTFFace* previous = resource->m_Face;
        // resource.set supplies bytes without a filename. Preserve the font's
        // original path so fallback lookups keep using the same key.
        const char* path = FontGetPath(previous->m_Font);
        HFont new_font = FontLoadFromMemory(path, (void*)params->m_Buffer, params->m_BufferSize, true);
        if (!new_font)
        {
            dmLogError("Failed to reload font from '%s'", path);
            return dmResource::RESULT_INVALID_DATA;
        }

        resource->m_Face = NewFace(resource, new_font);
        for (uint32_t i = 0; i < resource->m_Listeners.Size(); ++i)
        {
            const TTFListener& listener = resource->m_Listeners[i];
            listener.m_Reload(listener.m_Context, previous->m_Font, new_font);
        }

        ReleaseTTFFace(previous);
        dmResource::SetResourceSize(params->m_Resource, FontGetResourceSize(new_font));
        return dmResource::RESULT_OK;
    }

    static ResourceResult RegisterResourceType_TTFFont(HResourceTypeContext ctx, HResourceType type)
    {
        return (ResourceResult)dmResource::SetupType(ctx,
                                                     type,
                                                     0, // context
                                                     0, // preload
                                                     TTF_Create,
                                                     0, // post create
                                                     TTF_Destroy,
                                                     TTF_Recreate);

    }

    static ResourceResult DeregisterResourceType_TTFFont(HResourceTypeContext ctx, HResourceType type)
    {
        return RESOURCE_RESULT_OK;
    }

    // Fontgen api

    HFont GetFont(TTFResource* resource)
    {
        return resource->m_Face->m_Font;
    }

} // namespace


static uint8_t DM_ALIGNED(16) g_TTFResourceTypeDesc[ResourceTypeCreatorDescBufferSize];
static uint8_t DM_ALIGNED(16) g_OTFResourceTypeDesc[ResourceTypeCreatorDescBufferSize];

extern "C" void ResourceTypeTTF()
{
    ResourceRegisterTypeCreatorDesc(g_TTFResourceTypeDesc, sizeof(g_TTFResourceTypeDesc), "ttf",
                                    dmGameSystem::RegisterResourceType_TTFFont,
                                    dmGameSystem::DeregisterResourceType_TTFFont);
    ResourceRegisterTypeCreatorDesc(g_OTFResourceTypeDesc, sizeof(g_OTFResourceTypeDesc), "otf",
                                    dmGameSystem::RegisterResourceType_TTFFont,
                                    dmGameSystem::DeregisterResourceType_TTFFont);
}
