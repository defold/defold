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

#ifndef DM_GAMESYS_COMP_LABEL_RENDER_H
#define DM_GAMESYS_COMP_LABEL_RENDER_H

#include <render/font/font_renderer.h>

namespace dmGameSystem
{
    struct ComponentRenderCallbacks;
    struct FontResource;
    struct MaterialResource;

    enum LabelTableType
    {
        LABEL_TABLE_DRAWS,
    };

    // The frame owns the text inputs and holds both resources through the last pass.
    struct LabelRenderData
    {
        dmRender::DrawTextParams      m_Params;
        FontResource*                 m_Font;
        MaterialResource*             m_Material;
        uint32_t                      m_FontMapGeneration;
        uint32_t                      m_BatchKey;
        dmRender::HRenderListDispatch m_TextDispatch;
    };

    /** Set the callbacks that submit captured labels to the shared text renderer. */
    void GetLabelRenderCallbacks(ComponentRenderCallbacks* callbacks);
}

#endif // DM_GAMESYS_COMP_LABEL_RENDER_H
