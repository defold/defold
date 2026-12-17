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
#include <dlib/hash.h>
#include <dlib/log.h>
#include "iblc_program.h"
namespace dmIblc
{
    static dmGraphics::ShaderDesc::ResourceBinding Binding(const char* name, uint32_t binding, uint32_t stages)
    {
        dmGraphics::ShaderDesc::ResourceBinding r = {};
        r.m_Name = name;
        r.m_NameHash = dmHashString64(name);
        r.m_Binding = binding;
        r.m_StageFlags = stages;
        return r;
    }

    dmGraphics::HProgram NewRasterProgram(dmGraphics::HContext context, Backend backend,
                                          const ProgramSource& vertex, const ProgramSource& fragment,
                                          const ProgramAttribute* attributes, uint32_t attribute_count,
                                          const ProgramConstant* constants, uint32_t constant_count, uint32_t constant_stages,
                                          const ProgramTexture* textures, uint32_t texture_count)
    {
        using namespace dmGraphics;
        if (attribute_count > 4 || constant_count > 8 || texture_count > 4)
        {
            return 0;
        }

        const ProgramSource sources[] = { vertex, fragment };
        ShaderDesc::Shader shaders[2] = {};
        ShaderDesc::MSLResourceMapping mappings[2][9] = {};
        for (uint32_t stage = 0; stage < 2; ++stage)
        {
            shaders[stage].m_ShaderType = (ShaderDesc::ShaderType)stage;
            shaders[stage].m_Language = backend == BACKEND_METAL ? ShaderDesc::LANGUAGE_MSL_22 : ShaderDesc::LANGUAGE_SPIRV;
            shaders[stage].m_Source.m_Data = (uint8_t*)(backend == BACKEND_METAL ? sources[stage].m_Msl : sources[stage].m_Spirv);
            shaders[stage].m_Source.m_Count = backend == BACKEND_METAL ? sources[stage].m_MslSize : sources[stage].m_SpirvSize;
            if (!shaders[stage].m_Source.m_Data)
            {
                return 0;
            }

            uint32_t count = 0;
            if (backend == BACKEND_METAL)
            {
                for (const ProgramMapping* mapping = sources[stage].m_Mappings; mapping && mapping->m_Name; ++mapping)
                {
                    if (count >= 9)
                    {
                        return 0;
                    }

                    ShaderDesc::MSLResourceMapping& output = mappings[stage][count++];
                    output.m_NameHash = dmHashString64(mapping->m_Name);
                    output.m_MslIndex = mapping->m_Index;
                    bool found = constant_count && !strcmp(mapping->m_Name, "Parameters");
                    for (uint32_t i = 0; i < texture_count * 2; ++i)
                    {
                        const char* name = i % 2 ? textures[i / 2].m_Sampler : textures[i / 2].m_Name;
                        if (!strcmp(name, mapping->m_Name))
                        {
                            output.m_Binding = (constant_count ? 1 : 0) + i;
                            found = true;
                        }
                    }

                    if (!found)
                    {
                        return 0;
                    }
                }
            }

            shaders[stage].m_MslResourceMapping.m_Data = mappings[stage];
            shaders[stage].m_MslResourceMapping.m_Count = count;
        }

        ShaderDesc::ResourceBinding inputs[4] = {};
        for (uint32_t i = 0; i < attribute_count; ++i)
        {
            inputs[i] = Binding(attributes[i].m_Name, i, 1);
            inputs[i].m_Type.m_Type.m_ShaderType = attributes[i].m_Type;
        }

        ShaderDesc::ResourceMember members[8] = {};
        uint32_t block_size = 0;
        for (uint32_t i = 0; i < constant_count; ++i)
        {
            members[i].m_Name = constants[i].m_Name;
            members[i].m_NameHash = dmHashString64(constants[i].m_Name);
            members[i].m_Type.m_Type.m_ShaderType = ShaderDesc::SHADER_TYPE_VEC4;
            members[i].m_ElementCount = constants[i].m_Count;
            members[i].m_Offset = block_size;
            block_size += constants[i].m_Count * 16;
        }

        ShaderDesc::ResourceTypeInfo type = {};
        type.m_Name = "Parameters";
        type.m_NameHash = dmHashString64(type.m_Name);
        type.m_Members.m_Data = members;
        type.m_Members.m_Count = constant_count;
        ShaderDesc::ResourceBinding block = Binding("Parameters", 0, constant_stages);
        block.m_Type.m_UseTypeIndex = true;
        block.m_Type.m_Type.m_TypeIndex = 0;
        block.m_Bindinginfo.m_BlockSize = block_size;
        ShaderDesc::ResourceBinding bindings[8] = {};
        for (uint32_t i = 0; i < texture_count * 2; ++i)
        {
            bindings[i] = Binding(i % 2 ? textures[i / 2].m_Sampler : textures[i / 2].m_Name, (constant_count ? 1 : 0) + i, 2);
            bindings[i].m_Type.m_Type.m_ShaderType = i % 2 ? ShaderDesc::SHADER_TYPE_SAMPLER : textures[i / 2].m_Type;
            if (i % 2)
            {
                bindings[i].m_Bindinginfo.m_SamplerTextureIndex = i - 1;
            }
        }

        ShaderDesc desc = {};
        desc.m_Shaders.m_Data = shaders;
        desc.m_Shaders.m_Count = 2;
        desc.m_Reflection.m_Inputs.m_Data = inputs;
        desc.m_Reflection.m_Inputs.m_Count = attribute_count;
        desc.m_Reflection.m_Textures.m_Data = bindings;
        desc.m_Reflection.m_Textures.m_Count = texture_count * 2;
        desc.m_Reflection.m_UniformBuffers.m_Data = &block;
        desc.m_Reflection.m_UniformBuffers.m_Count = constant_count ? 1 : 0;
        desc.m_Reflection.m_Types.m_Data = &type;
        desc.m_Reflection.m_Types.m_Count = constant_count ? 1 : 0;
        char error[1024] = {};
        HProgram program = NewProgram(context, &desc, error, sizeof(error));
        if (!program)
        {
            dmLogError("Failed to create IBL shader: %s", error);
        }

        return program;
    }

}
