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

#include <dlib/log.h>
#include <dlib/dstrings.h>

#include "render.h"
#include "render_private.h"

namespace dmRender
{
    const Matrix4& GetProjectionMatrixForProgram(HRenderContext render_context)
    {
        if (render_context->m_UseAdjustedNDC)
        {
            return render_context->m_ProjectionAdjustedNDC;
        }
        return render_context->m_Projection;
    }

    const Matrix4& GetViewProjectionMatrixForProgram(HRenderContext render_context)
    {
        if (render_context->m_UseAdjustedNDC)
        {
            return render_context->m_ViewProjAdjustedNDC;
        }
        return render_context->m_ViewProj;
    }

    static inline bool IsUniformTypeSupported(dmGraphics::Type type)
    {
        return type == dmGraphics::TYPE_FLOAT_VEC4 || type == dmGraphics::TYPE_FLOAT_MAT4 || dmGraphics::IsTypeTextureType(type) || type == dmGraphics::TYPE_SAMPLER;
    }

    void FillElementIds(const char* name, char* buffer, uint32_t buffer_size, dmhash_t element_ids[4])
    {
        dmSnPrintf(buffer, buffer_size, "%s.x", name);
        element_ids[0] = dmHashString64(buffer);
        dmSnPrintf(buffer, buffer_size, "%s.y", name);
        element_ids[1] = dmHashString64(buffer);
        dmSnPrintf(buffer, buffer_size, "%s.z", name);
        element_ids[2] = dmHashString64(buffer);
        dmSnPrintf(buffer, buffer_size, "%s.w", name);
        element_ids[3] = dmHashString64(buffer);
    }

    int32_t GetProgramSamplerIndex(const dmArray<Sampler>& samplers, dmhash_t name_hash)
    {
        uint32_t num_samplers = samplers.Size();
        for (int i = 0; i < num_samplers; ++i)
        {
            if (samplers[i].m_NameHash == name_hash)
            {
                return i;
            }
        }
        return -1;
    }

    static inline const RenderConstant* GetRenderConstant(const dmArray<RenderConstant>& constants, dmhash_t name_hash)
    {
        uint32_t n = constants.Size();
        for (uint32_t i = 0; i < n; ++i)
        {
            if (GetConstantName(constants[i].m_Constant) == name_hash)
            {
                return &constants[i];
            }
        }
        return 0;
    }

    void SetProgramRenderConstant(const dmArray<RenderConstant>& constants, dmhash_t name_hash, const dmVMath::Vector4* values, uint32_t count)
    {
        const RenderConstant* rc = GetRenderConstant(constants, name_hash);
        if (!rc)
            return;

        uint32_t num_default_values;
        dmVMath::Vector4* constant_values = dmRender::GetConstantValues(rc->m_Constant, &num_default_values);

        // we cannot set more values than are already registered with the program
        if (num_default_values < count)
        {
            count = num_default_values;
        }

        // we musn't set less values than are already registered with the program
        // so we write to the previous buffer
        memcpy(constant_values, values, count * sizeof(dmVMath::Vector4));
    }

    void SetProgramConstantType(const dmArray<RenderConstant>& constants, dmhash_t name_hash, dmRenderDDF::MaterialDesc::ConstantType type)
    {
        const RenderConstant* rc = GetRenderConstant(constants, name_hash);
        if (rc)
        {
            SetConstantType(rc->m_Constant, type);
        }
    }

    bool GetProgramConstant(const dmArray<RenderConstant>& constants, dmhash_t name_hash, HConstant& out_value)
    {
        const RenderConstant* rc = GetRenderConstant(constants, name_hash);
        if (!rc)
        {
            return false;
        }
        out_value = rc->m_Constant;
        return true;
    }

    bool SetProgramSampler(dmArray<Sampler>& samplers, dmHashTable64<dmGraphics::HUniformLocation>& name_hash_to_location, dmhash_t name_hash, uint32_t unit, dmGraphics::TextureWrap u_wrap, dmGraphics::TextureWrap v_wrap, dmGraphics::TextureWrap w_wrap, dmGraphics::TextureFilter min_filter, dmGraphics::TextureFilter mag_filter, float max_anisotropy)
    {
        if (unit < samplers.Size() && name_hash != 0)
        {
            dmGraphics::HUniformLocation* location = name_hash_to_location.Get(name_hash);
            if (location)
            {
                Sampler& s        = samplers[unit];
                s.m_NameHash      = name_hash;
                s.m_Location      = *location;
                s.m_UWrap         = u_wrap;
                s.m_VWrap         = v_wrap;
                s.m_WWrap         = w_wrap;
                s.m_MinFilter     = min_filter;
                s.m_MagFilter     = mag_filter;
                s.m_MaxAnisotropy = max_anisotropy;
                return true;
            }
        }
        return false;
    }

    uint32_t GetProgramSamplerUnit(const dmArray<Sampler>& samplers, dmhash_t name_hash)
    {
        uint32_t num_samplers = samplers.Size();
        for (uint32_t i = 0; i < num_samplers; ++i)
        {
            if (samplers[i].m_NameHash == name_hash)
            {
                return i;
            }
        }
        return INVALID_SAMPLER_UNIT;
    }

    HSampler GetProgramSampler(const dmArray<Sampler>& samplers, uint32_t unit)
    {
        if (unit < samplers.Size())
        {
            return (HSampler) &samplers[unit];
        }
        return 0x0;
    }

    bool GetSamplerInfo(HSampler sampler, SamplerInfo* info)
    {
        if (!sampler || !info)
            return false;

        info->m_NameHash      = sampler->m_NameHash;
        info->m_TextureType   = sampler->m_Type;
        info->m_Location      = sampler->m_Location;
        info->m_UWrap         = sampler->m_UWrap;
        info->m_VWrap         = sampler->m_VWrap;
        info->m_WWrap         = sampler->m_WWrap;
        info->m_MinFilter     = sampler->m_MinFilter;
        info->m_MagFilter     = sampler->m_MagFilter;
        info->m_MaxAnisotropy = sampler->m_MaxAnisotropy;

        return true;
    }

    void ApplyProgramSampler(dmRender::HRenderContext render_context, HSampler sampler, uint8_t unit, dmGraphics::HTexture texture)
    {
        if (!sampler)
        {
            return;
        }

        Sampler* s = (Sampler*) sampler;
        dmGraphics::HContext graphics_context = dmRender::GetGraphicsContext(render_context);

        if (s->m_Location != -1)
        {
            dmGraphics::SetSampler(graphics_context, s->m_Location, unit);
            dmGraphics::SetTextureParams(graphics_context, texture, s->m_MinFilter, s->m_MagFilter, s->m_UWrap, s->m_VWrap, s->m_WWrap, s->m_MaxAnisotropy);
        }
    }

    void GetProgramUniformCount(dmGraphics::HProgram program, uint32_t total_constants_count, uint32_t* constant_count_out, uint32_t* samplers_count_out)
    {
        uint32_t constants_count = 0;
        uint32_t samplers_count  = 0;

        for (uint32_t i = 0; i < total_constants_count; ++i)
        {
            dmGraphics::Uniform uniform_desc = {};
            dmGraphics::GetUniform(program, i, &uniform_desc);

            if (!IsUniformTypeSupported(uniform_desc.m_Type))
            {
                dmLogWarning("Type for uniform %s is not supported (%d)", uniform_desc.m_Name, uniform_desc.m_Type);
                continue;
            }

            if (uniform_desc.m_Type == dmGraphics::TYPE_FLOAT_VEC4 || uniform_desc.m_Type == dmGraphics::TYPE_FLOAT_MAT4)
            {
                constants_count++;
            }
            else if (dmGraphics::IsTypeTextureType(uniform_desc.m_Type))
            {
                samplers_count++;
            }
            else if (uniform_desc.m_Type == dmGraphics::TYPE_SAMPLER)
            {
                // ignore samplers for now
            }
        }

        *constant_count_out = constants_count;
        *samplers_count_out = samplers_count;
    }

    static Constant* FindConstant(dmArray<RenderConstant>& constants, dmhash_t name_hash)
    {
        uint32_t n = constants.Size();
        for (uint32_t i = 0; i < n; ++i)
        {
            RenderConstant* constant = &constants[i];
            if (constant->m_Constant->m_NameHash == name_hash)
                return constant->m_Constant;
        }
        return 0;
    }

    void SetProgramConstantValues(dmGraphics::HContext graphics_context, dmGraphics::HProgram program, uint32_t total_constants_count, dmHashTable64<dmGraphics::HUniformLocation>& name_hash_to_location, dmArray<RenderConstant>& constants, dmArray<Sampler>& samplers)
    {
        const uint32_t buffer_size = 128;
        char buffer[buffer_size];

        uint32_t default_values_capacity = 0;
        dmVMath::Vector4* default_values = 0;
        uint32_t sampler_index = 0;

        for (uint32_t i = 0; i < total_constants_count; ++i)
        {
            dmGraphics::Uniform uniform_desc;
            dmGraphics::GetUniform(program, i, &uniform_desc);

        #if 0
            dmLogInfo("Uniform[%d]: name=%s, type=%s, num_values=%d, location=%lld",
                i, uniform_desc.m_Name, dmGraphics::GetGraphicsTypeLiteral(uniform_desc.m_Type),
                uniform_desc.m_Count, uniform_desc.m_Location);
        #endif

            // DEF-2971-hotfix
            // Previously this check was an assert. In Emscripten 1.38.3 they made changes
            // to how uniforms are collected and reported back from WebGL. Simply speaking
            // in previous Emscripten versions you would get "valid" locations for uniforms
            // that wasn't used, but after the upgrade these unused uniforms will return -1
            // as location instead. The fix here is to avoid asserting on such values, but
            // not saving them in the m_Constants and m_NameHashToLocation structs.
            if (uniform_desc.m_Location == dmGraphics::INVALID_UNIFORM_LOCATION || !IsUniformTypeSupported(uniform_desc.m_Type))
            {
                continue;
            }

            name_hash_to_location.Put(uniform_desc.m_NameHash, uniform_desc.m_Location);

            uint32_t num_values = uniform_desc.m_Count;

            if (uniform_desc.m_Type == dmGraphics::TYPE_FLOAT_VEC4 || uniform_desc.m_Type == dmGraphics::TYPE_FLOAT_MAT4)
            {
                HConstant render_constant = dmRender::NewConstant(uniform_desc.m_NameHash);

                dmRender::SetConstantLocation(render_constant, uniform_desc.m_Location);

                // We are about to add a duplicate. Make sure to reuse the data
                HConstant prev_constant = FindConstant(constants, uniform_desc.m_NameHash);
                if (prev_constant != 0)
                {
                    uint32_t prev_num_values;
                    dmVMath::Vector4* prev_values = GetConstantValues(prev_constant, &prev_num_values);

                    dmRender::SetConstantValuesRef(render_constant, prev_values, prev_num_values);
                    dmRender::SetConstantType(render_constant, GetConstantType(prev_constant));
                }
                else
                {
                    if (uniform_desc.m_Type == dmGraphics::TYPE_FLOAT_MAT4)
                    {
                        num_values *= 4;
                        dmRender::SetConstantType(render_constant, dmRenderDDF::MaterialDesc::CONSTANT_TYPE_USER_MATRIX4);
                    }

                    // Set correct size of the constant (Until the shader builder provides all the default values)
                    if (num_values > default_values_capacity)
                    {
                        default_values_capacity = num_values;
                        delete[] default_values;
                        default_values = new dmVMath::Vector4[default_values_capacity];
                        memset(default_values, 0, default_values_capacity * sizeof(dmVMath::Vector4));
                    }

                    dmRender::SetConstantValues(render_constant, default_values, num_values);
                }

                RenderConstant constant;
                constant.m_Constant = render_constant;

                if (uniform_desc.m_Type == dmGraphics::TYPE_FLOAT_VEC4)
                {
                    FillElementIds(uniform_desc.m_Name, buffer, buffer_size, constant.m_ElementIdsName);
                }
                else
                {
                    // Clear element ids, otherwise we will compare against
                    // uninitialized values in GetMaterialProgramConstantInfo.
                    memset(constant.m_ElementIdsName, 0, sizeof(constant.m_ElementIdsName));
                }
                constants.Push(constant);
            }
            else if (dmGraphics::IsTypeTextureType(uniform_desc.m_Type))
            {
                Sampler& s         = samplers[sampler_index];
                s.m_UnitValueCount = num_values;
                s.m_Type           = TypeToTextureType(uniform_desc.m_Type);
                sampler_index++;
            }
        }

        delete[] default_values;
    }

    // A name can be reflected once per shader stage, so the n-th constant with a name maps to the n-th uniform with it.
    static dmGraphics::HUniformLocation FindConstantUniformLocation(dmGraphics::HProgram program, uint32_t uniform_count, dmhash_t name_hash, uint32_t occurrence)
    {
        for (uint32_t i = 0; i < uniform_count; ++i)
        {
            dmGraphics::Uniform uniform_desc;
            dmGraphics::GetUniform(program, i, &uniform_desc);

            if (uniform_desc.m_NameHash != name_hash || uniform_desc.m_Location == dmGraphics::INVALID_UNIFORM_LOCATION)
            {
                continue;
            }
            if (uniform_desc.m_Type != dmGraphics::TYPE_FLOAT_VEC4 && uniform_desc.m_Type != dmGraphics::TYPE_FLOAT_MAT4)
            {
                continue;
            }
            if (occurrence == 0)
            {
                return uniform_desc.m_Location;
            }
            occurrence--;
        }
        return dmGraphics::INVALID_UNIFORM_LOCATION;
    }

    void UpdateProgramUniformLocations(dmGraphics::HProgram program, dmHashTable64<dmGraphics::HUniformLocation>& name_hash_to_location, dmArray<RenderConstant>& constants, dmArray<Sampler>& samplers)
    {
        uint32_t uniform_count = dmGraphics::GetUniformCount(program);

        name_hash_to_location.Clear();
        if (uniform_count > name_hash_to_location.Capacity())
        {
            name_hash_to_location.SetCapacity(uniform_count, uniform_count * 2);
        }

        for (uint32_t i = 0; i < uniform_count; ++i)
        {
            dmGraphics::Uniform uniform_desc;
            dmGraphics::GetUniform(program, i, &uniform_desc);
            if (uniform_desc.m_Location == dmGraphics::INVALID_UNIFORM_LOCATION || !IsUniformTypeSupported(uniform_desc.m_Type))
            {
                continue;
            }
            name_hash_to_location.Put(uniform_desc.m_NameHash, uniform_desc.m_Location);

            if (dmGraphics::IsTypeTextureType(uniform_desc.m_Type))
            {
                // The units were typed in the uniform order of the previous program, which can differ from this one
                for (uint32_t j = 0; j < samplers.Size(); ++j)
                {
                    if (samplers[j].m_NameHash == uniform_desc.m_NameHash)
                    {
                        samplers[j].m_Type           = TypeToTextureType(uniform_desc.m_Type);
                        samplers[j].m_UnitValueCount = uniform_desc.m_Count;
                    }
                }
            }
        }

        uint32_t constant_count = constants.Size();
        for (uint32_t i = 0; i < constant_count; ++i)
        {
            dmhash_t name_hash  = GetConstantName(constants[i].m_Constant);
            uint32_t occurrence = 0;
            for (uint32_t j = 0; j < i; ++j)
            {
                if (GetConstantName(constants[j].m_Constant) == name_hash)
                {
                    occurrence++;
                }
            }
            SetConstantLocation(constants[i].m_Constant, FindConstantUniformLocation(program, uniform_count, name_hash, occurrence));
        }

        uint32_t sampler_count = samplers.Size();
        for (uint32_t i = 0; i < sampler_count; ++i)
        {
            Sampler& s = samplers[i];
            if (s.m_NameHash == 0)
            {
                continue;
            }
            dmGraphics::HUniformLocation* location = name_hash_to_location.Get(s.m_NameHash);
            s.m_Location = location ? *location : dmGraphics::INVALID_UNIFORM_LOCATION;
        }
    }

    void SetProgramConstant(dmRender::HRenderContext render_context, dmGraphics::HContext graphics_context, const dmVMath::Matrix4& world_matrix, const dmVMath::Matrix4& texture_matrix, dmRenderDDF::MaterialDesc::ConstantType type, dmGraphics::HUniformLocation location, HConstant constant)
    {
        switch (type)
        {
            case dmRenderDDF::MaterialDesc::CONSTANT_TYPE_USER:
            case dmRenderDDF::MaterialDesc::CONSTANT_TYPE_USER_COLOR:
            {
                uint32_t num_values;
                dmVMath::Vector4* values = GetConstantValues(constant, &num_values);
                dmGraphics::SetConstantV4(graphics_context, values, num_values, location);
                break;
            }
            case dmRenderDDF::MaterialDesc::CONSTANT_TYPE_USER_MATRIX4:
            {
                uint32_t num_values;
                dmVMath::Vector4* values = GetConstantValues(constant, &num_values);
                dmGraphics::SetConstantM4(graphics_context, values, num_values / 4, location);
                break;
            }
            case dmRenderDDF::MaterialDesc::CONSTANT_TYPE_VIEWPROJ:
            {
                const Matrix4 view_projection = GetViewProjectionMatrixForProgram(render_context);
                dmGraphics::SetConstantM4(graphics_context, (Vector4*)&view_projection, 1, location);
                break;
            }
            case dmRenderDDF::MaterialDesc::CONSTANT_TYPE_WORLD:
            {
                dmGraphics::SetConstantM4(graphics_context, (Vector4*)&world_matrix, 1, location);
                break;
            }
            case dmRenderDDF::MaterialDesc::CONSTANT_TYPE_TEXTURE:
            {
                dmGraphics::SetConstantM4(graphics_context, (Vector4*)&texture_matrix, 1, location);
                break;
            }
            case dmRenderDDF::MaterialDesc::CONSTANT_TYPE_VIEW:
            {
                dmGraphics::SetConstantM4(graphics_context, (Vector4*)&render_context->m_View, 1, location);
                break;
            }
            case dmRenderDDF::MaterialDesc::CONSTANT_TYPE_PROJECTION:
            {
                const Matrix4 projection = GetProjectionMatrixForProgram(render_context);
                dmGraphics::SetConstantM4(graphics_context, (Vector4*)&projection, 1, location);
                break;
            }
            case dmRenderDDF::MaterialDesc::CONSTANT_TYPE_NORMAL:
            {
                {
                    // normalT = transp(inv(view * world))
                    Matrix4 normalT = render_context->m_View * world_matrix;
                    // The world transform might include non-uniform scaling, which breaks the orthogonality of the combined model-view transform
                    // It is always affine however
                    normalT = affineInverse(normalT);
                    normalT = transpose(normalT);
                    dmGraphics::SetConstantM4(graphics_context, (Vector4*)&normalT, 1, location);
                }
                break;
            }
            case dmRenderDDF::MaterialDesc::CONSTANT_TYPE_WORLDVIEW:
            {
                {
                    Matrix4 world_view = render_context->m_View * world_matrix;
                    dmGraphics::SetConstantM4(graphics_context, (Vector4*)&world_view, 1, location);
                }
                break;
            }
            case dmRenderDDF::MaterialDesc::CONSTANT_TYPE_WORLDVIEWPROJ:
            {
                const Matrix4 world_view_projection = GetViewProjectionMatrixForProgram(render_context) * world_matrix;
                dmGraphics::SetConstantM4(graphics_context, (Vector4*)&world_view_projection, 1, location);
                break;
            }
            case dmRenderDDF::MaterialDesc::CONSTANT_TYPE_WORLD_INVERSE:
            {
                const Matrix4 world_inverse = Inverse(world_matrix);
                dmGraphics::SetConstantM4(graphics_context, (Vector4*)&world_inverse, 1, location);
                break;
            }
            case dmRenderDDF::MaterialDesc::CONSTANT_TYPE_VIEW_INVERSE:
            {
                const Matrix4 view_inverse = Inverse(render_context->m_View);
                dmGraphics::SetConstantM4(graphics_context, (Vector4*)&view_inverse, 1, location);
                break;
            }
            case dmRenderDDF::MaterialDesc::CONSTANT_TYPE_PROJECTION_INVERSE:
            {
                const Matrix4 projection_inverse = Inverse(GetProjectionMatrixForProgram(render_context));
                dmGraphics::SetConstantM4(graphics_context, (Vector4*)&projection_inverse, 1, location);
                break;
            }
            case dmRenderDDF::MaterialDesc::CONSTANT_TYPE_VIEWPROJ_INVERSE:
            {
                const Matrix4 view_projection_inverse = Inverse(GetViewProjectionMatrixForProgram(render_context));
                dmGraphics::SetConstantM4(graphics_context, (Vector4*)&view_projection_inverse, 1, location);
                break;
            }
            case dmRenderDDF::MaterialDesc::CONSTANT_TYPE_WORLDVIEW_INVERSE:
            {
                const Matrix4 world_view_inverse = Inverse(render_context->m_View * world_matrix);
                dmGraphics::SetConstantM4(graphics_context, (Vector4*)&world_view_inverse, 1, location);
                break;
            }
            case dmRenderDDF::MaterialDesc::CONSTANT_TYPE_WORLDVIEWPROJ_INVERSE:
            {
                const Matrix4 world_view_projection_inverse = Inverse(GetViewProjectionMatrixForProgram(render_context) * world_matrix);
                dmGraphics::SetConstantM4(graphics_context, (Vector4*)&world_view_projection_inverse, 1, location);
                break;
            }
            case dmRenderDDF::MaterialDesc::CONSTANT_TYPE_TIME:
            {
                dmVMath::Vector4 time(render_context->m_Time, render_context->m_Dt, 0.0f, 0.0f);
                dmGraphics::SetConstantV4(graphics_context, &time, 1, location);
                break;
            }
        }
    }

}
