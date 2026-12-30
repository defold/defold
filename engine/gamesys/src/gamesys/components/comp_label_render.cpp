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

#include "comp_label_render.h"

#include <dlib/profile.h>
#include <dmsdk/gamesys/resources/res_material.h>

#include "../component_render.h"
#include "../resources/res_font.h"

namespace dmGameSystem
{
    // The shared text renderer owns the render items and buffers for all worlds.
    // Labels need no separate renderer state or per-world cleanup.
    static dmRender::RenderFrameResult InitializeLabelRenderer(void*, const void*, uint32_t, void** state)
    {
        *state = 0;
        return dmRender::RENDER_FRAME_OK;
    }

    static dmRender::RenderFrameResult ConsumeLabels(void* render_context, void*, const ComponentRenderFrame& frame)
    {
        DM_PROFILE("ConsumeLabels");
        if (!frame.m_TableCount)
        {
            return dmRender::RENDER_FRAME_OK;
        }

        dmRender::HRenderContext context = (dmRender::HRenderContext)render_context;
        const dmRender::RenderFrameTable& table = frame.m_Frame->m_Tables[frame.m_FirstTable];
        const LabelRenderData* labels = (const LabelRenderData*)table.m_Data;
        for (uint32_t i = 0; i < table.m_Count; ++i)
        {
            const LabelRenderData& label = labels[i];
            // An inline font reload replaces the map and its font collection.
            // The game rebuilds layouts for the new collection on the next capture.
            if (label.m_FontMapGeneration != ResFontGetMapGeneration(label.m_Font))
            {
                continue;
            }

            dmRender::DrawText(context, ResFontGetHandle(label.m_Font), label.m_Material->m_Material, label.m_BatchKey, label.m_Params);
        }

        dmRender::FlushTexts(context, dmRender::RENDER_ORDER_WORLD, false, labels[0].m_TextDispatch);
        return dmRender::RENDER_FRAME_OK;
    }

    static void EndLabelFrame(void*, void*, const ComponentRenderFrame&)
    {
    }

    static void DestroyLabelRenderer(void*, void*)
    {
    }

    void GetLabelRenderCallbacks(ComponentRenderCallbacks* callbacks)
    {
        callbacks->m_Initialize = InitializeLabelRenderer;
        callbacks->m_Consume = ConsumeLabels;
        callbacks->m_EndFrame = EndLabelFrame;
        callbacks->m_Destroy = DestroyLabelRenderer;
    }

}
