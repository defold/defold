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

#ifndef DM_IBLC_PRIVATE_H
#define DM_IBLC_PRIVATE_H

#include <dmsdk/graphics/graphics.h>
#include <platform/window.hpp>
#include "iblc.h"

namespace dmIblc
{
    void    RegisterGraphicsAdapters();
    Result  ValidateContext(HContext context);
    HWindow GetPlatformWindow(HContext context);
    bool    UpdateContext(HContext context);
    Result  WritePNG(const char* path, const Image& image);

    struct CubeFaceInfo
    {
        const char* m_Name;
        float       m_Forward[3];
        float       m_Right[3];
        float       m_Down[3];
    };
    extern const CubeFaceInfo CUBE_FACES[CUBE_FACE_COUNT];
    bool IsValidImage(const Image& image);
    uint32_t SpecularMipCount(const BakeSettings& settings);
    float    SpecularRoughness(uint32_t mip, uint32_t mip_count);
    Result   ProjectDiffuseSH(const Image& panorama, float* coefficients);

    // Internal access for bake passes; only valid on the context's creating thread.
    dmGraphics::HContext GetGraphicsContext(HContext context);
}

#endif // DM_IBLC_PRIVATE_H
