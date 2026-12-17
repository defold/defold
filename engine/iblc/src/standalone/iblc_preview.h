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

#ifndef DM_IBLC_PREVIEW_H
#define DM_IBLC_PREVIEW_H
#include "iblc.h"
namespace dmIblc
{
    struct PreviewSettings
    {
        PreviewSettings() : m_Exposure(0), m_Metallic(1), m_Roughness(0.25f), m_Reflection(false), m_UseSH(true), m_FrameCount(0), m_Capture(0)
        {
        }

        float       m_Exposure;
        float       m_Metallic;
        float       m_Roughness;
        bool        m_Reflection;
        bool        m_UseSH;
        uint32_t    m_FrameCount;
        const char* m_Capture;
    };
    Result Preview(HContext context, const BakeResult& baked, const PreviewSettings& settings);
}
#endif
