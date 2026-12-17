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

#ifndef DM_IBLC_PROGRAM_H
#define DM_IBLC_PROGRAM_H
#include <graphics/graphics.h>
#include "iblc.h"
namespace dmIblc
{
    struct ProgramMapping
    {
        const char* m_Name;
        uint32_t    m_Index;
    };
    struct ProgramSource
    {
        const unsigned char*  m_Spirv;
        uint32_t              m_SpirvSize;
        const unsigned char*  m_Msl;
        uint32_t              m_MslSize;
        const ProgramMapping* m_Mappings;
    };
    struct ProgramAttribute
    {
        const char*                            m_Name;
        dmGraphics::ShaderDesc::ShaderDataType m_Type;
    };
    struct ProgramConstant
    {
        const char* m_Name;
        uint32_t    m_Count;
    };
    struct ProgramTexture
    {
        const char*                            m_Name;
        const char*                            m_Sampler;
        dmGraphics::ShaderDesc::ShaderDataType m_Type;
    };
    // Fixed tooling interface: vec4 members in Parameters at binding 0 (if present),
    // followed by fragment texture/sampler pairs. All resources use descriptor set 0.
    dmGraphics::HProgram NewRasterProgram(dmGraphics::HContext context, Backend backend,
                                          const ProgramSource& vertex, const ProgramSource& fragment,
                                          const ProgramAttribute* attributes, uint32_t attribute_count,
                                          const ProgramConstant* constants, uint32_t constant_count, uint32_t constant_stages,
                                          const ProgramTexture* textures, uint32_t texture_count);
}
#endif
