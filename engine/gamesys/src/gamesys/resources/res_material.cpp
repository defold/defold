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

#include "res_material.h"

#include <string.h>
#include <algorithm> // std::sort

#include <dlib/array.h>
#include <dlib/dstrings.h>
#include <dlib/hash.h>
#include <dlib/log.h>
#include <dmsdk/dlib/math.h>

#include <render/render.h>
#include <render/material_ddf.h>

#include <dmsdk/dlib/hashtable.h>

namespace dmGameSystem
{
    static dmResource::Result LoadMaterial(const char* path, const void* data, uint32_t size, dmRenderDDF::CompiledMaterial** out)
    {
        dmRenderDDF::CompiledMaterial* material = 0;
        if (dmDDF::LoadMessage(data, size, &material) != dmDDF::RESULT_OK)
        {
            dmLogError("Failed to load compiled material '%s'. Rebuild the material with this engine version.", path);
            return dmResource::RESULT_DDF_ERROR;
        }

        bool valid = material->m_Name[0] && material->m_Program[0] && material->m_RenderState;
        if (valid)
        {
            const dmRenderDDF::MaterialRenderState& state = *material->m_RenderState;
            for (uint32_t i = 0; i < state.m_Constants.m_Count; ++i)
            {
                const dmRenderDDF::MaterialRenderState::Constant& constant = state.m_Constants[i];
                valid &= constant.m_ValueIndex <= state.m_Values.m_Count && constant.m_ValueCount <= state.m_Values.m_Count - constant.m_ValueIndex;
            }

            for (uint32_t i = 0; i < material->m_SamplerBindings.m_Count; ++i)
            {
                valid &= material->m_SamplerBindings[i].m_SamplerIndex < state.m_Samplers.m_Count;
            }
        }

        if (!valid)
        {
            dmDDF::FreeMessage(material);
            dmLogError("Invalid compiled material '%s'. Rebuild the material with this engine version.", path);
            return dmResource::RESULT_FORMAT_ERROR;
        }

        *out = material;
        return dmResource::RESULT_OK;
    }

    struct MaterialResources
    {
        MaterialResources()
        {
            memset(this, 0, sizeof(*this));
        }

        dmGraphics::HProgram m_Program;
        TextureResource*     m_Textures[dmRender::RenderObject::MAX_TEXTURE_COUNT];
        dmhash_t             m_TextureResourcePaths[dmRender::RenderObject::MAX_TEXTURE_COUNT];
        dmhash_t             m_SamplerNames[dmRender::RenderObject::MAX_TEXTURE_COUNT];
    };

    static void ReleaseTextures(dmResource::HFactory factory, TextureResource** textures)
    {
        for (uint32_t i = 0; i < dmRender::RenderObject::MAX_TEXTURE_COUNT; ++i)
        {
            if (textures[i])
                dmResource::Release(factory, (void*)textures[i]);
        }
        memset(textures, 0, sizeof(TextureResource*)*dmRender::RenderObject::MAX_TEXTURE_COUNT);
    }

    static void ReleaseResources(dmResource::HFactory factory, MaterialResources* resources)
    {
        if (resources->m_Program)
        {
            dmResource::Release(factory, (void*)resources->m_Program);
            resources->m_Program = 0;
        }

        memset(resources->m_TextureResourcePaths, 0, sizeof(resources->m_TextureResourcePaths));

        ReleaseTextures(factory, resources->m_Textures);
    }

    static dmResource::Result AcquireResources(dmResource::HFactory factory, dmRenderDDF::CompiledMaterial* ddf, MaterialResources* resources)
    {
        memset(resources->m_Textures, 0, sizeof(resources->m_Textures));
        memset(resources->m_SamplerNames, 0, sizeof(resources->m_SamplerNames));
        memset(resources->m_TextureResourcePaths, 0, sizeof(resources->m_TextureResourcePaths));

        dmResource::Result factory_e = dmResource::Get(factory, ddf->m_Program, (void**) &resources->m_Program);
        if ( factory_e != dmResource::RESULT_OK)
        {
            ReleaseResources(factory, resources);
            return factory_e;
        }

        // Later, in the render.cpp, we do a mapping between the sampler's location and the texture unit.
        // We assume that the textures[8] are always sorted in the sampler appearance.
        // however, the order of samplers here may be different from the order in the actual material!
        const dmRenderDDF::CompiledMaterial::SamplerBinding* bindings = ddf->m_SamplerBindings.m_Data;
        uint32_t texture_index = 0;
        for (uint32_t i = 0; i < ddf->m_SamplerBindings.m_Count; i++)
        {
            dmhash_t name_hash = ddf->m_RenderState->m_Samplers[bindings[i].m_SamplerIndex].m_NameHash;
            if (texture_index == dmRender::RenderObject::MAX_TEXTURE_COUNT)
            {
                dmLogError("Material has more than %u ordinary texture samplers.", dmRender::RenderObject::MAX_TEXTURE_COUNT);
                ReleaseResources(factory, resources);
                return dmResource::RESULT_FORMAT_ERROR;
            }
            uint32_t index = texture_index++;
            resources->m_SamplerNames[index] = name_hash;
            const char* texture_path = bindings[i].m_Texture;
            if (*texture_path != 0)
            {
                factory_e = dmResource::Get(factory, texture_path, (void**)&resources->m_Textures[index]);
                resources->m_TextureResourcePaths[index] = dmHashString64(texture_path);

                if ( factory_e != dmResource::RESULT_OK)
                {
                    ReleaseResources(factory, resources);
                    return factory_e;
                }
            }
        }
        return dmResource::RESULT_OK;
    }

    static void SetMaterial(const char* path, MaterialResource* resource, MaterialResources* resources, dmRenderDDF::CompiledMaterial* ddf)
    {
        ++resource->m_TextureBindingsVersion;
        resource->m_NumTextures = 0;
        memset(resource->m_Textures, 0, sizeof(resource->m_Textures));
        memset(resource->m_TextureResourcePaths, 0, sizeof(resource->m_TextureResourcePaths));
        memset(resource->m_SamplerNames, 0, sizeof(resource->m_SamplerNames));

        dmhash_t tags[dmRender::MAX_MATERIAL_TAG_COUNT];
        uint32_t tag_count = ddf->m_Tags.m_Count;

        if (tag_count > dmRender::MAX_MATERIAL_TAG_COUNT) {
            dmLogError("The maximum number of tags per material is %d. Skipping the last ones for %s", dmRender::MAX_MATERIAL_TAG_COUNT, path);
            tag_count = dmRender::MAX_MATERIAL_TAG_COUNT;
        }

        for (uint32_t i = 0; i < tag_count; ++i)
        {
            tags[i] = dmHashString64(ddf->m_Tags[i]);
        }
        std::sort(tags, tags + tag_count);

        dmRender::HMaterial material = resource->m_Material;
        dmRender::SetMaterialTags(material, tag_count, tags);

        const dmRenderDDF::MaterialRenderState& state = *ddf->m_RenderState;
        dmRender::SetMaterialVertexSpace(material, state.m_VertexSpace);
        dmRender::SetMaterialPBRParameters(material, &state.m_PbrParameters);
        for (uint32_t i = 0; i < state.m_Constants.m_Count; ++i)
        {
            const dmRenderDDF::MaterialRenderState::Constant& constant = state.m_Constants[i];
            dmRender::SetMaterialProgramConstantType(material, constant.m_NameHash, constant.m_Type);
            if (constant.m_ValueCount)
            {
                dmRender::SetMaterialProgramConstant(material, constant.m_NameHash,
                                                     (dmVMath::Vector4*)&state.m_Values[constant.m_ValueIndex], constant.m_ValueCount);
            }
        }

        // Native reflection has already initialized the other attribute declarations.
        dmArray<dmGraphics::VertexAttribute> attributes;
        attributes.SetCapacity(state.m_Attributes.m_Count);
        for (uint32_t i = 0; i < state.m_Attributes.m_Count; ++i)
        {
            if (state.m_Attributes[i].m_Name[0])
            {
                attributes.Push(state.m_Attributes[i]);
            }
        }
        dmRender::SetMaterialProgramAttributes(material, attributes.Begin(), attributes.Size());

        uint32_t sampler_unit = 0;
        for (uint32_t i = 0; i < ddf->m_SamplerBindings.m_Count; i++)
        {
            const dmRenderDDF::CompiledMaterial::SamplerBinding& binding = ddf->m_SamplerBindings[i];
            const dmRenderDDF::MaterialRenderState::Sampler& sampler = state.m_Samplers[binding.m_SamplerIndex];
            dmhash_t base_name_hash = sampler.m_NameHash;
            dmGraphics::TextureWrap uwrap = (dmGraphics::TextureWrap)sampler.m_WrapU;
            dmGraphics::TextureWrap vwrap = (dmGraphics::TextureWrap)sampler.m_WrapV;
            dmGraphics::TextureWrap wwrap = (dmGraphics::TextureWrap)sampler.m_WrapW;
            dmGraphics::TextureFilter minfilter = (dmGraphics::TextureFilter)sampler.m_FilterMin;
            dmGraphics::TextureFilter magfilter = (dmGraphics::TextureFilter)sampler.m_FilterMag;
            float anisotropy = sampler.m_MaxAnisotropy;

            uint32_t sampler_unit_before = sampler_unit;
            if (dmRender::SetMaterialSampler(material, base_name_hash, sampler_unit, uwrap, vwrap, wwrap, minfilter, magfilter, anisotropy))
            {
                sampler_unit++;
            }

            for (int j = 0; j < binding.m_NameIndirections.m_Count; ++j)
            {
                if (dmRender::SetMaterialSampler(material, binding.m_NameIndirections[j], sampler_unit, uwrap, vwrap, wwrap, minfilter, magfilter, anisotropy))
                {
                    dmRender::SetMaterialSamplerLogicalName(material, sampler_unit, base_name_hash);
                    sampler_unit++;
                }
            }

            if (sampler_unit_before == sampler_unit)
            {
                dmLogWarning("Material %s has specified a sampler named '%s', but it does not exist or isn't used in any of the shaders.", path, dmHashReverseSafe64(base_name_hash));
            }
        }

        // Now we need to sort the textures based on sampler appearance
        for (uint32_t i = 0; i < dmRender::RenderObject::MAX_TEXTURE_COUNT; ++i)
        {
            uint32_t unit = dmRender::GetMaterialSamplerUnit(material, resources->m_SamplerNames[i]);
            if (unit == dmRender::INVALID_SAMPLER_UNIT)
            {
                continue;
            }
            resource->m_Textures[unit] = resources->m_Textures[i];
            resource->m_TextureResourcePaths[unit] = resources->m_TextureResourcePaths[i];
            resource->m_SamplerNames[unit] = resources->m_SamplerNames[i];
            resource->m_NumTextures = dmMath::Max(resource->m_NumTextures, unit + 1);
        }
        dmRender::SetMaterialRenderState(material, state);
    }

    static dmRender::HMaterial CreateAndInitializeRenderMaterial(dmRender::HRenderContext render_context, const MaterialResources& resources, const dmRenderDDF::CompiledMaterial* ddf)
    {
        dmRender::HMaterial material = dmRender::NewMaterial(render_context, resources.m_Program);
        if (!material)
            return 0;

        uint32_t sampler_count = 0;
        uint32_t user_texture_count = dmRender::GetMaterialUserTextureCount(material);
        for (uint32_t i = 0; i < ddf->m_SamplerBindings.m_Count; ++i)
        {
            const dmRenderDDF::CompiledMaterial::SamplerBinding& binding = ddf->m_SamplerBindings[i];
            dmhash_t name_hash = ddf->m_RenderState->m_Samplers[binding.m_SamplerIndex].m_NameHash;
            uint32_t first_sampler_unit = sampler_count;
            if (dmRender::GetMaterialConstantLocation(material, name_hash) != dmGraphics::INVALID_UNIFORM_LOCATION)
                ++sampler_count;
            for (uint32_t j = 0; j < binding.m_NameIndirections.m_Count; ++j)
            {
                if (dmRender::GetMaterialConstantLocation(material, binding.m_NameIndirections[j]) != dmGraphics::INVALID_UNIFORM_LOCATION)
                    ++sampler_count;
            }
            // The first active binding addresses the resource's texture array,
            // including when only fallback aliases exist in the program.
            if (sampler_count != first_sampler_unit && first_sampler_unit >= user_texture_count)
            {
                dmLogError("Material '%s' places texture sampler '%s' in slot %u, but only %u ordinary texture slots are available alongside its internal resources.",
                           ddf->m_Name, dmHashReverseSafe64(name_hash), first_sampler_unit, user_texture_count);
                dmRender::DeleteMaterial(render_context, material);
                return 0;
            }
        }
        return material;
    }

    dmResource::Result ResMaterialCreate(const dmResource::ResourceCreateParams* params)
    {
        dmRender::HRenderContext render_context = (dmRender::HRenderContext) params->m_Context;
        dmRenderDDF::CompiledMaterial* ddf = (dmRenderDDF::CompiledMaterial*)params->m_PreloadData;
        MaterialResources resources;
        dmResource::Result r = AcquireResources(params->m_Factory, ddf, &resources);
        if (r == dmResource::RESULT_OK)
        {
            dmRender::HMaterial material = CreateAndInitializeRenderMaterial(render_context, resources, ddf);

            if (!material)
            {
                ReleaseResources(params->m_Factory, &resources);
                dmDDF::FreeMessage(ddf);
                return dmResource::RESULT_DDF_ERROR;
            }

            MaterialResource* resource = new MaterialResource;
            memset(resource, 0, sizeof(MaterialResource));

            resource->m_Material = material;
            SetMaterial(params->m_Filename, resource, &resources, ddf);

            dmResource::SetResource(params->m_Resource, resource);
        }
        dmDDF::FreeMessage(ddf);
        return r;
    }

    static void ReleaseMaterialFromResource(dmResource::HFactory factory, MaterialResource* resource, dmRender::HRenderContext render_context)
    {
        ReleaseTextures(factory, resource->m_Textures);

        dmRender::HMaterial material = resource->m_Material;
        dmGraphics::HProgram program = dmRender::GetMaterialProgram(material);

        dmRender::DeleteMaterial(render_context, material);

        dmResource::Release(factory, (void*) program);
    }

    dmResource::Result ResMaterialDestroy(const dmResource::ResourceDestroyParams* params)
    {
        dmRender::HRenderContext render_context = (dmRender::HRenderContext) params->m_Context;
        MaterialResource* resource = (MaterialResource*) dmResource::GetResource(params->m_Resource);

        ReleaseMaterialFromResource(params->m_Factory, resource, render_context);

        delete resource;
        return dmResource::RESULT_OK;
    }

    dmResource::Result ResMaterialRecreate(const dmResource::ResourceRecreateParams* params)
    {
        dmRenderDDF::CompiledMaterial* ddf;
        const char* path = params->m_Filename ? params->m_Filename : dmHashReverseSafe64(params->m_FilenameHash);
        dmResource::Result result = LoadMaterial(path, params->m_Buffer, params->m_BufferSize, &ddf);
        if (result != dmResource::RESULT_OK)
        {
            return result;
        }

        MaterialResources resources;
        dmResource::Result r = AcquireResources(params->m_Factory, ddf, &resources);
        if (r == dmResource::RESULT_OK)
        {
            MaterialResource* resource = (MaterialResource*) dmResource::GetResource(params->m_Resource);
            dmRender::HRenderContext render_context = (dmRender::HRenderContext) params->m_Context;

            dmRender::HMaterial material = CreateAndInitializeRenderMaterial(render_context, resources, ddf);
            if (!material)
            {
                ReleaseResources(params->m_Factory, &resources);
                dmDDF::FreeMessage(ddf);
                return dmResource::RESULT_DDF_ERROR;
            }

            ReleaseMaterialFromResource(params->m_Factory, resource, render_context);
            resource->m_Material = material;
            SetMaterial(path, resource, &resources, ddf);
        }
        dmDDF::FreeMessage(ddf);
        return r;
    }

    dmResource::Result ResMaterialPreload(const dmResource::ResourcePreloadParams* params)
    {
        dmRenderDDF::CompiledMaterial* ddf;
        dmResource::Result result = LoadMaterial(params->m_Filename, params->m_Buffer, params->m_BufferSize, &ddf);
        if (result != dmResource::RESULT_OK)
        {
            return result;
        }

        dmResource::PreloadHint(params->m_HintInfo, ddf->m_Program);

        const dmRenderDDF::CompiledMaterial::SamplerBinding* bindings = ddf->m_SamplerBindings.m_Data;
        for (uint32_t i = 0; i < ddf->m_SamplerBindings.m_Count; i++)
        {
            if (bindings[i].m_Texture && bindings[i].m_Texture[0] != 0)
            {
                dmResource::PreloadHint(params->m_HintInfo, bindings[i].m_Texture);
            }
        }

        *params->m_PreloadData = ddf;
        return dmResource::RESULT_OK;
    }
}
