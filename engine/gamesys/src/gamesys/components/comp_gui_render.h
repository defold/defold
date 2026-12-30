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

#ifndef DM_GAMESYS_COMP_GUI_RENDER_H
#define DM_GAMESYS_COMP_GUI_RENDER_H

#include "comp_gui_private.h"
#include <render/font/font_renderer.h>

namespace dmGameSystem
{
    struct ComponentRenderCallbacks;
    struct TextureResource;

    // Other tables in the same capture hold vertices, strings and constants.
    enum GuiTableType
    {
        GUI_TABLE_BATCH = 0x47554901,
        GUI_TABLE_TEXT,
        GUI_TABLE_SHAPES,
        GUI_TABLE_CUSTOM,
        GUI_TABLE_VERTICES,
        GUI_TABLE_BOX_GEOMETRY,
        GUI_TABLE_TEXT_MASK,
    };

    // Boxes using the same atlas image can share the captured polygon.
    struct GuiBoxGeometry
    {
        const float*    m_Positions;
        const float*    m_UVs;
        const uint32_t* m_Indices;
        uint32_t        m_PointCount;
        uint32_t        m_IndexCount;
    };

    // Values evaluated by GUI layout and animation. The renderer expands the visible shape.
    struct GuiShape
    {
        dmVMath::Matrix4      m_Transform;
        dmVMath::Vector4      m_Color;
        dmVMath::Vector4      m_Slice9;
        const GuiBoxGeometry* m_Geometry;
        float                 m_TexCoords[8];
        float                 m_Width;
        float                 m_Height;
        float                 m_PivotX;
        float                 m_PivotY;
        float                 m_InnerRadius;
        float                 m_FillAngle;
        uint32_t              m_PerimeterVertices;
        uint32_t              m_PageIndex;
        dmGui::PieBounds      m_OuterBounds;
        uint8_t               m_HasUV : 1;
        uint8_t               m_FlipU : 1;
        uint8_t               m_FlipV : 1;
    };

    struct GuiCustomNode
    {
        dmVMath::Matrix4 m_Transform;
        dmVMath::Vector4 m_Color;
        const BoxVertex* m_Vertices;
        uint32_t         m_Count;
    };

    // All text masks a batch depends on, including those above nested clippers.
    struct GuiTextMask
    {
        const GuiTextMask* m_Next;
        FontResource*      m_Font;
        uint32_t           m_FontMapGeneration;
    };

    // A run of adjacent nodes with the same draw state, in GUI traversal order.
    struct GuiBatch
    {
        union
        {
            const GuiShape*      m_Shapes;
            const GuiCustomNode* m_Custom;
            const BoxVertex*     m_Particles;
        };
        dmGraphics::HTexture           m_ExternalTexture;
        MaterialResource*              m_Material;
        TextureResource*               m_Texture;
        const GuiTextMask*             m_TextMask;
        dmRender::HNamedConstantBuffer m_Constants;
        dmRender::StencilTestParams    m_Stencil;
        dmGui::NodeType                m_Type;
        dmGraphics::BlendFactor        m_SourceBlend;
        dmGraphics::BlendFactor        m_DestinationBlend;
        uint32_t                       m_Order;
        uint32_t                       m_Count;
    };

    struct GuiText
    {
        dmRender::DrawTextParams      m_Params;
        FontResource*                 m_Font;
        MaterialResource*             m_Material;
        const GuiTextMask*            m_TextMask;
        uint32_t                      m_FontMapGeneration;
        dmRender::HRenderListDispatch m_Dispatch;
    };

    /** Set the callbacks that create, consume and release GUI render state. */
    void GetGuiRenderCallbacks(ComponentRenderCallbacks* callbacks);
}

#endif // DM_GAMESYS_COMP_GUI_RENDER_H
