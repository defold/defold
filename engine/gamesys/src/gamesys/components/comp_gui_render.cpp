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

#include "comp_gui_render.h"
#include "../component_render.h"
#include "../geometry.h"
#include "../resources/res_font.h"
#include "../resources/res_material.h"
#include "../resources/res_texture.h"

#include <dlib/profile.h>
#include <dmsdk/dlib/trig_lookup.h>
#include <graphics/graphics.h>
#include <string.h>

DM_PROPERTY_EXTERN(rmtp_Gui);
DM_PROPERTY_U32(rmtp_GuiVertexCount, 0, PROFILE_PROPERTY_FRAME_RESET, "#", &rmtp_Gui);

namespace dmGameSystem
{
    using namespace dmVMath;

    static void RenderListDispatch(dmRender::RenderListDispatchParams const& params)
    {
        if (params.m_Operation == dmRender::RENDER_LIST_OPERATION_BATCH)
        {
            GuiRenderState* state = (GuiRenderState*)params.m_UserData;
            for (uint32_t* i = params.m_Begin; i != params.m_End; ++i)
            {
                dmRender::RenderObject* ro = &state->m_GuiRenderObjects[params.m_Buf[*i].m_UserData].m_RenderObject;
                dmRender::AddToRender(params.m_Context, ro);
            }
        }
    }

    static dmRender::RenderFrameResult InitializeGuiRenderer(void*, const void*, uint32_t, void** state)
    {
        *state = new GuiRenderState();
        return dmRender::RENDER_FRAME_OK;
    }

    static void ReleaseBuffers(dmRender::HRenderContext context, GuiRenderState* state)
    {
        if (state->m_RenderDispatch)
        {
            dmRender::UnregisterRenderListDispatch(context, state->m_RenderDispatch);
            state->m_RenderDispatch = 0;
        }

        if (state->m_VertexDeclaration)
        {
            dmGraphics::DeleteVertexDeclaration(state->m_VertexDeclaration);
            state->m_VertexDeclaration = 0;
        }

        if (state->m_VertexBuffer)
        {
            dmGraphics::DeleteVertexBuffer(state->m_VertexBuffer);
            state->m_VertexBuffer = 0;
        }

        if (state->m_WhiteTexture)
        {
            dmGraphics::DeleteTexture(dmRender::GetGraphicsContext(context), state->m_WhiteTexture);
            state->m_WhiteTexture = 0;
        }
    }

    // Text-only scenes use the shared font renderer and need no GUI buffers.
    static dmRender::RenderFrameResult CreateBuffers(dmRender::HRenderContext context, GuiRenderState* state)
    {
        state->m_RenderDispatch = dmRender::RegisterRenderListDispatch(context, RenderListDispatch, 0, state);
        if (!state->m_RenderDispatch)
        {
            return dmRender::RENDER_FRAME_CAPACITY_EXCEEDED;
        }

        dmGraphics::HContext graphics_context = dmRender::GetGraphicsContext(context);
        dmGraphics::HVertexStreamDeclaration stream_declaration = dmGraphics::NewVertexStreamDeclaration(graphics_context);
        dmGraphics::AddVertexStream(stream_declaration, dmRender::VERTEX_STREAM_POSITION,   3, dmGraphics::TYPE_FLOAT, false);
        dmGraphics::AddVertexStream(stream_declaration, dmRender::VERTEX_STREAM_TEXCOORD0,  2, dmGraphics::TYPE_FLOAT, false);
        dmGraphics::AddVertexStream(stream_declaration, dmRender::VERTEX_STREAM_COLOR,      4, dmGraphics::TYPE_FLOAT, true);
        dmGraphics::AddVertexStream(stream_declaration, dmRender::VERTEX_STREAM_PAGE_INDEX, 1, dmGraphics::TYPE_FLOAT, false);

        state->m_VertexDeclaration = dmGraphics::NewVertexDeclaration(graphics_context, stream_declaration);
        dmGraphics::DeleteVertexStreamDeclaration(stream_declaration);

        state->m_ClientVertexBuffer.SetCapacity(512);
        state->m_VertexBuffer = dmGraphics::NewVertexBuffer(graphics_context, 0, 0, dmGraphics::BUFFER_USAGE_STREAM_DRAW);

        uint8_t white_texture[] = { 0xff, 0xff, 0xff, 0xff,
                                    0xff, 0xff, 0xff, 0xff,
                                    0xff, 0xff, 0xff, 0xff,
                                    0xff, 0xff, 0xff, 0xff };

        dmGraphics::TextureCreationParams tex_create_params;
        dmGraphics::TextureParams tex_params;

        tex_create_params.m_Width = 2;
        tex_create_params.m_Height = 2;
        tex_create_params.m_OriginalWidth = 2;
        tex_create_params.m_OriginalHeight = 2;

        tex_params.m_Format = dmGraphics::TEXTURE_FORMAT_RGBA;
        tex_params.m_Data = white_texture;
        tex_params.m_DataSize = sizeof(white_texture);
        tex_params.m_Width = 2;
        tex_params.m_Height = 2;
        tex_params.m_Depth = 1;
        tex_params.m_MinFilter = dmGraphics::TEXTURE_FILTER_NEAREST;
        tex_params.m_MagFilter = dmGraphics::TEXTURE_FILTER_NEAREST;

        state->m_WhiteTexture = dmGraphics::NewTexture(graphics_context, tex_create_params);
        if (!state->m_VertexBuffer || !state->m_VertexDeclaration || !state->m_WhiteTexture)
        {
            ReleaseBuffers(context, state);
            return dmRender::RENDER_FRAME_OUT_OF_MEMORY;
        }

        dmGraphics::SetTexture(graphics_context, state->m_WhiteTexture, tex_params);

        return dmRender::RENDER_FRAME_OK;
    }

    static void DestroyGuiRenderer(void* render_context, void* renderer_state)
    {
        dmRender::HRenderContext context = (dmRender::HRenderContext)render_context;
        GuiRenderState* state = (GuiRenderState*)renderer_state;
        for (uint32_t i = 0; i < state->m_RenderItems.Size(); ++i)
        {
            dmRender::DeleteRenderItem(context, state->m_RenderItems[i]);
        }

        ReleaseBuffers(context, state);
        delete state;
    }

    static bool ReserveVertices(GuiRenderState* state, uint32_t count)
    {
        if (state->m_ClientVertexBuffer.Remaining() < count)
        {
            state->m_ClientVertexBuffer.OffsetCapacity(dmMath::Max(state->m_ClientVertexBuffer.Capacity() / 2, count));
        }

        return state->m_ClientVertexBuffer.Remaining() >= count;
    }

    static bool RenderBoxNodes(dmGraphics::HContext graphics_context, GuiRenderState* state, const GuiBatch& batch, dmGraphics::HTexture texture)
    {
        const float org_width = texture ? (float)dmGraphics::GetOriginalTextureWidth(graphics_context, texture) : 0;
        const float org_height = texture ? (float)dmGraphics::GetOriginalTextureHeight(graphics_context, texture) : 0;
        for (uint32_t i = 0; i < batch.m_Count; ++i)
        {
            const GuiShape& shape = batch.m_Shapes[i];
            const Vector4& pm_color = shape.m_Color;
            const Vector4& slice9 = shape.m_Slice9;
            bool use_slice_nine = sum(slice9) != 0;
            const float default_tc[8] = { 0, 0, 0, 1, 1, 1, 1, 0 };
            const float* tc = shape.m_HasUV ? shape.m_TexCoords : default_tc;
            if ((!use_slice_nine && !shape.m_HasUV) || !texture)
            {
                if (!ReserveVertices(state, 6))
                {
                    return false;
                }

                BoxVertex v00;
                v00.SetColor(pm_color);
                v00.SetPosition(shape.m_Transform * Point3(0, 0, 0));
                v00.SetUV(0, 0);
                v00.SetPageIndex(0);

                BoxVertex v10;
                v10.SetColor(pm_color);
                v10.SetPosition(shape.m_Transform * Point3(1, 0, 0));
                v10.SetUV(1, 0);
                v10.SetPageIndex(0);

                BoxVertex v01;
                v01.SetColor(pm_color);
                v01.SetPosition(shape.m_Transform * Point3(0, 1, 0));
                v01.SetUV(0, 1);
                v01.SetPageIndex(0);

                BoxVertex v11;
                v11.SetColor(pm_color);
                v11.SetPosition(shape.m_Transform * Point3(1, 1, 0));
                v11.SetUV(1, 1);
                v11.SetPageIndex(0);

                state->m_ClientVertexBuffer.Push(v00);
                state->m_ClientVertexBuffer.Push(v10);
                state->m_ClientVertexBuffer.Push(v11);
                state->m_ClientVertexBuffer.Push(v00);
                state->m_ClientVertexBuffer.Push(v11);
                state->m_ClientVertexBuffer.Push(v01);

                continue;
            }

            const bool flip_u = shape.m_FlipU;
            const bool flip_v = shape.m_FlipV;
            uint32_t page_index = shape.m_PageIndex;
            const GuiBoxGeometry* geometry = shape.m_Geometry;
            if (geometry)
            {
                const Matrix4& w = shape.m_Transform;

                // Flipping one axis reverses the winding of the triangles.
                int reverse = (int)flip_u ^ (int)flip_v;

                float scaleX = flip_u ? -1 : 1;
                float scaleY = flip_v ? -1 : 1;

                // Since we don't use an index buffer, we duplicate the vertices manually
                uint32_t index_count = geometry->m_IndexCount;
                if (!ReserveVertices(state, index_count))
                {
                    return false;
                }

                for (uint32_t index = 0; index < index_count; ++index)
                {
                    uint32_t i = geometry->m_Indices[index];
                    i = reverse ? (geometry->m_PointCount - i - 1) : i;

                    const float* point = &geometry->m_Positions[i * 2];
                    const float* uv = &geometry->m_UVs[i * 2];
                    // Convert from range [-0.5,+0.5] to [0.0, 1.0]
                    float x = (point[0] - shape.m_PivotX) * scaleX + 0.5f;
                    float y = (point[1] - shape.m_PivotY) * scaleY + 0.5f;

                    Vector4 p = w * Point3(x, y, 0.0f);
                    BoxVertex v(p, uv[0], uv[1], pm_color, page_index);
                    state->m_ClientVertexBuffer.Push(v);
                }

                continue;
            }

            if (!ReserveVertices(state, SLICE9_INDEX_COUNT))
            {
                return false;
            }

            Slice9Params slice9_params = {};
            slice9_params.m_Width = shape.m_Width;
            slice9_params.m_Height = shape.m_Height;
            slice9_params.m_Slice9[0] = slice9.getX();
            slice9_params.m_Slice9[1] = slice9.getY();
            slice9_params.m_Slice9[2] = slice9.getZ();
            slice9_params.m_Slice9[3] = slice9.getW();
            slice9_params.m_PivotX = shape.m_PivotX;
            slice9_params.m_PivotY = shape.m_PivotY;
            slice9_params.m_FlipHorizontal = flip_u;
            slice9_params.m_FlipVertical = flip_v;
            float positions[SLICE9_VERTEX_COUNT * 2];
            float uvs[SLICE9_VERTEX_COUNT * 2];
            GenerateSlice9Positions(slice9_params, positions);
            GenerateSlice9TexCoords(slice9_params, org_width, org_height, tc, uvs);

            // Node transforms already include size and the GUI node pivot.
            Vector4 points[SLICE9_VERTEX_COUNT];
            for (uint32_t vertex = 0; vertex < SLICE9_VERTEX_COUNT; ++vertex)
            {
                points[vertex] = shape.m_Transform * Point3(positions[vertex * 2], positions[vertex * 2 + 1], 0.0f);
            }

            const uint16_t* indices = GetSlice9Indices();
            for (uint32_t index = 0; index < SLICE9_INDEX_COUNT; ++index)
            {
                const uint32_t vertex = indices[index];
                state->m_ClientVertexBuffer.Push(BoxVertex(points[vertex], uvs[vertex * 2], uvs[vertex * 2 + 1], pm_color, page_index));
            }

        }

        return true;
    }

    // Computes max vertices required in the vertex buffer to draw a pie node with a
    // given number of perimeter vertices in its configuration.
    inline uint32_t ComputeRequiredVertices(uint32_t perimeter_vertices)
    {
        // 1.  Minimum is capped to 4
        // 2a. There will always be one extra needed to complete a full fill.
        //     I.e. an 8-gon will need 9 vertices around, where the first and last
        //     overlap. (+1)
        // 2b. If the shape has rectangular bounds and pass through all four corners,
        //     there will be 4 vertices inserted around the loop. (+4)
        // 3.  Each vertex around the perimeter has its twin along the inside (*2)
        // 4.  To draw all pie nodes in one draw call as a strip, each pie adds two
        //     doubled vertices to tie it together (+2)
        return 2 * (dmMath::Max<uint32_t>(perimeter_vertices, 4) + 5) + 2;
    }

    static bool RenderPieNodes(GuiRenderState* state, const GuiBatch& batch)
    {
        for (uint32_t i = 0; i < batch.m_Count; ++i)
        {
            const GuiShape& shape = batch.m_Shapes[i];
            if (dmMath::Abs(shape.m_Width) < 0.001f)
            {
                continue;
            }

            if (!ReserveVertices(state, ComputeRequiredVertices(shape.m_PerimeterVertices)))
            {
                return false;
            }

            uint32_t page_index = shape.m_PageIndex;
            const Vector4& pm_color = shape.m_Color;
            const uint32_t perimeterVertices = dmMath::Max<uint32_t>(4, shape.m_PerimeterVertices);
            const float innerMultiplier = shape.m_InnerRadius / shape.m_Width;
            const dmGui::PieBounds outerBounds = shape.m_OuterBounds;

            const float PI = 3.1415926535f;
            const float ad = PI * 2.0f / (float)perimeterVertices;

            float stopAngle = shape.m_FillAngle;
            bool backwards = false;
            if (stopAngle < 0)
            {
                stopAngle = -stopAngle;
                backwards = true;
            }

            stopAngle = dmMath::DegToRad(dmMath::Min(360.0f, stopAngle));

            // Include the first vertex and round up for a partial last segment.
            // Allow for small rounding errors near an exact multiple.
            const uint32_t generate = floorf(stopAngle / ad + 0.999f) + 1;

            float lastAngle = 0;
            float nextCorner = 0.25f * PI; // upper right rectangle corner at 45 deg
            bool first = true;

            float u0, su, v0, sv;
            bool uv_rotated;
            const float* tc = shape.m_HasUV ? shape.m_TexCoords : 0;

            if (tc)
            {
                bool flip_u = shape.m_FlipU;
                bool flip_v = shape.m_FlipV;
                uv_rotated = tc[0] != tc[2] && tc[3] != tc[5];
                if (uv_rotated ? flip_v : flip_u)
                {
                    su = -(tc[4] - tc[0]);
                    u0 = tc[0] - su;
                }
                else
                {
                    u0 = tc[0];
                    su = tc[4] - u0;
                }

                uint32_t v0i = uv_rotated ? 1 : 3;
                uint32_t v1i = uv_rotated ? 5 : 1;
                if (uv_rotated ? flip_u : flip_v)
                {
                    sv = -(tc[v1i] - tc[v0i]);
                    v0 = tc[v0i] - sv;
                }
                else
                {
                    v0 = tc[v0i];
                    sv = tc[v1i] - v0;
                }
            }
            else
            {
                uv_rotated = false;
                u0 = 0.0f;
                su = 1.0f;
                v0 = 1.0f;
                sv = -1.0f;
            }

            uint32_t sizeBefore = state->m_ClientVertexBuffer.Size();
            for (uint32_t j = 0; j != generate; j++)
            {
                float a;
                if (j == (generate - 1))
                {
                    a = stopAngle;
                }
                else
                {
                    a = ad * j;
                }

                if (outerBounds == dmGui::PIEBOUNDS_RECTANGLE)
                {
                    // insert extra vertex (and ignore == case)
                    if (lastAngle < nextCorner && a >= nextCorner)
                    {
                        a = nextCorner;
                        nextCorner += 0.50f * PI;
                        --j;
                    }

                    lastAngle = a;
                }

                const float s = dmTrigLookup::Sin(backwards ? -a : a);
                const float c = dmTrigLookup::Cos(backwards ? -a : a);

                // make inner vertex
                float u = 0.5f + innerMultiplier * c;
                float v = 0.5f + innerMultiplier * s;
                BoxVertex vInner(shape.m_Transform * Point3(u, v, 0), u0 + ((uv_rotated ? v : u) * su), v0 + ((uv_rotated ? u : 1 - v) * sv), pm_color, page_index);

                // make outer vertex
                float d;
                if (outerBounds == dmGui::PIEBOUNDS_RECTANGLE)
                {
                    d = 0.5f / dmMath::Max(dmMath::Abs(s), dmMath::Abs(c));
                }
                else
                {
                    d = 0.5f;
                }

                u = 0.5f + d * c;
                v = 0.5f + d * s;
                BoxVertex vOuter(shape.m_Transform * Point3(u, v, 0), u0 + ((uv_rotated ? v : u) * su), v0 + ((uv_rotated ? u : 1 - v) * sv), pm_color, page_index);

                // both outer & inner are doubled at first / last entry to generate degenerate triangles
                // for the triangle strip, allowing more than one pie to be chained together in the same
                // drawcall.
                // CCW winding order: push outer before inner so front face points toward camera
                if (first)
                {
                    state->m_ClientVertexBuffer.Push(vOuter);
                    first = false;
                }

                state->m_ClientVertexBuffer.Push(vOuter);
                state->m_ClientVertexBuffer.Push(vInner);

                if (j == generate - 1)
                {
                    state->m_ClientVertexBuffer.Push(vInner);
                }
            }

            assert((state->m_ClientVertexBuffer.Size() - sizeBefore) <= ComputeRequiredVertices(shape.m_PerimeterVertices));
        }

        return true;
    }

    static bool RenderCustomNodes(GuiRenderState* state, const GuiBatch& batch)
    {
        for (uint32_t i = 0; i < batch.m_Count; ++i)
        {
            const GuiCustomNode& node = batch.m_Custom[i];
            if (!ReserveVertices(state, node.m_Count))
            {
                return false;
            }

            const Vector4& color = node.m_Color;
            const Matrix4& transform = node.m_Transform;
            for (uint32_t v = 0; v < node.m_Count; ++v)
            {
                BoxVertex vertex = node.m_Vertices[v];
                Point3 p(vertex.m_Position[0], vertex.m_Position[1], vertex.m_Position[2]);
                Vector4 wp = transform * p;
                vertex.m_Position[0] = wp.getX();
                vertex.m_Position[1] = wp.getY();
                vertex.m_Position[2] = wp.getZ();

                vertex.m_Color[0] = color.getX() * vertex.m_Color[0];
                vertex.m_Color[1] = color.getY() * vertex.m_Color[1];
                vertex.m_Color[2] = color.getZ() * vertex.m_Color[2];
                vertex.m_Color[3] = color.getW() * vertex.m_Color[3];

                state->m_ClientVertexBuffer.Push(vertex);
            }
        }

        return true;
    }

    static bool BuildGuiBatch(dmRender::HRenderContext context, GuiRenderState* state, const GuiBatch& batch)
    {
        const uint32_t index = state->m_GuiRenderObjects.Size();
        if (state->m_GuiRenderObjects.Full())
        {
            state->m_GuiRenderObjects.OffsetCapacity(dmMath::Max(32u, index / 2));
            if (state->m_GuiRenderObjects.Full())
            {
                return false;
            }
        }

        state->m_GuiRenderObjects.SetSize(index + 1);
        GuiRenderObject& object = state->m_GuiRenderObjects[index];
        object.m_SortOrder = batch.m_Order;
        dmRender::RenderObject& ro = object.m_RenderObject;
        ro.Init();
        ro.m_VertexDeclaration = state->m_VertexDeclaration;
        ro.m_VertexBuffer = state->m_VertexBuffer;
        ro.m_PrimitiveType = dmGraphics::PRIMITIVE_TRIANGLES;
        ro.m_VertexStart = state->m_ClientVertexBuffer.Size();
        ro.m_Material = batch.m_Material->m_Material;
        // A retained attachment can outlive its render target and have no handle.
        dmGraphics::HTexture texture = batch.m_Texture ? batch.m_Texture->m_Texture : batch.m_ExternalTexture;
        ro.m_Textures[0] = texture ? texture : state->m_WhiteTexture;
        ro.m_ConstantBuffer = batch.m_Constants;
        ro.m_SetStencilTest = 1;
        ro.m_StencilTestParams = batch.m_Stencil;
        ro.m_SourceBlendFactor = batch.m_SourceBlend;
        ro.m_DestinationBlendFactor = batch.m_DestinationBlend;
        ro.m_SetBlendFactors = 1;

        switch (batch.m_Type)
        {
            case dmGui::NODE_TYPE_BOX:
            {
                if (!RenderBoxNodes(dmRender::GetGraphicsContext(context), state, batch, texture))
                {
                    return false;
                }

                break;
            }
            case dmGui::NODE_TYPE_PIE:
            {
                ro.m_PrimitiveType = dmGraphics::PRIMITIVE_TRIANGLE_STRIP;
                if (!RenderPieNodes(state, batch))
                {
                    return false;
                }

                break;
            }
            case dmGui::NODE_TYPE_CUSTOM:
            {
                if (!RenderCustomNodes(state, batch))
                {
                    return false;
                }

                break;
            }
            case dmGui::NODE_TYPE_PARTICLEFX:
            {
                if (!ReserveVertices(state, batch.m_Count))
                {
                    return false;
                }

                if (batch.m_Count)
                {
                    state->m_ClientVertexBuffer.PushArray(batch.m_Particles, batch.m_Count);
                }

                break;
            }
            default:
            {
                assert(false);
                return false;
            }
        }

        ro.m_VertexCount = state->m_ClientVertexBuffer.Size() - ro.m_VertexStart;
        if (index == state->m_RenderItems.Size())
        {
            if (state->m_RenderItems.Full())
            {
                state->m_RenderItems.OffsetCapacity(dmMath::Max(32u, index / 2));
                if (state->m_RenderItems.Full())
                {
                    return false;
                }
            }

            state->m_RenderItems.Push(dmRender::NewRenderItem(context, state->m_RenderDispatch, index));
        }

        dmRender::HRenderItem item = state->m_RenderItems[index];
        dmRender::SetMaterial(context, item, ro.m_Material);
        dmRender::SetOrder(context, item, dmRender::RENDER_ORDER_AFTER_WORLD, batch.m_Order);
        dmRender::SetBatchKey(context, item, index);
        dmRender::Enable(context, item, true);
        // Remember each enabled item even if a later batch fails.
        state->m_ActiveRenderItemCount = dmMath::Max(state->m_ActiveRenderItemCount, index + 1);
        return true;
    }

    static bool HasInvalidTextMask(const GuiTextMask* mask)
    {
        for (; mask; mask = mask->m_Next)
        {
            if (mask->m_FontMapGeneration != ResFontGetMapGeneration(mask->m_Font))
            {
                return true;
            }
        }

        return false;
    }

    // The first stencil draw in a scene normally clears the buffer. If that
    // draw was skipped, pass the clear on to the next surviving stencil draw.
    static bool TakeStencilClear(const dmRender::StencilTestParams& stencil, bool* pending)
    {
        if (!*pending || stencil.m_Front.m_Func != dmGraphics::COMPARE_FUNC_EQUAL)
        {
            return false;
        }

        *pending = false;
        return true;
    }

    static dmRender::RenderFrameResult ConsumeGui(void* render_context, void* renderer_state, const ComponentRenderFrame& frame)
    {
        DM_PROFILE("ConsumeGui");
        dmRender::HRenderContext context = (dmRender::HRenderContext)render_context;
        GuiRenderState* state = (GuiRenderState*)renderer_state;
        // Recursive collection traversal can capture a world more than once.
        // Append to its buffers until all passes for this frame have finished.
        if (!state->m_Consuming)
        {
            state->m_GuiRenderObjects.SetSize(0);
            state->m_ClientVertexBuffer.SetSize(0);
            state->m_Consuming = 1;
        }

        uint32_t first = state->m_GuiRenderObjects.Size();
        dmRender::HRenderListDispatch text_dispatch = dmRender::RENDERLIST_INVALID_DISPATCH;
        bool has_text = false;
        bool pending_clear = false;
        for (uint32_t i = 0; i < frame.m_TableCount; ++i)
        {
            const dmRender::RenderFrameTable& table = frame.m_Frame->m_Tables[frame.m_FirstTable + i];
            if (table.m_Type == GUI_TABLE_TEXT)
            {
                const GuiText* texts = (const GuiText*)table.m_Data;
                for (uint32_t j = 0; j < table.m_Count; ++j)
                {
                    const GuiText& text = texts[j];
                    const dmRender::StencilTestParams& stencil = text.m_Params.m_StencilTestParams;
                    pending_clear |= stencil.m_ClearBuffer;
                    // A reload can replace the map or a face used by this layout.
                    if (text.m_FontMapGeneration != ResFontGetMapGeneration(text.m_Font) || HasInvalidTextMask(text.m_TextMask))
                    {
                        continue;
                    }

                    dmRender::HFontMap font_map = ResFontGetHandle(text.m_Font);
                    dmRender::HMaterial material = text.m_Material ? text.m_Material->m_Material : dmRender::GetFontMapMaterial(font_map);
                    if (TakeStencilClear(stencil, &pending_clear) && !stencil.m_ClearBuffer)
                    {
                        dmRender::DrawTextParams params = text.m_Params;
                        params.m_StencilTestParams.m_ClearBuffer = 1;
                        dmRender::DrawText(context, font_map, material, 0, params);
                    }
                    else
                    {
                        dmRender::DrawText(context, font_map, material, 0, text.m_Params);
                    }

                    text_dispatch = text.m_Dispatch;
                    has_text = true;
                }
            }
            else if (table.m_Type == GUI_TABLE_BATCH)
            {
                const GuiBatch& batch = *(const GuiBatch*)table.m_Data;
                pending_clear |= batch.m_Stencil.m_ClearBuffer;
                if (HasInvalidTextMask(batch.m_TextMask))
                {
                    continue;
                }

                if (!state->m_RenderDispatch)
                {
                    dmRender::RenderFrameResult result = CreateBuffers(context, state);
                    if (result != dmRender::RENDER_FRAME_OK)
                    {
                        return result;
                    }
                }

                if (!BuildGuiBatch(context, state, batch))
                {
                    return dmRender::RENDER_FRAME_OUT_OF_MEMORY;
                }

                // Empty batches are skipped before the renderer applies stencil state.
                dmRender::RenderObject& ro = state->m_GuiRenderObjects.Back().m_RenderObject;
                ro.m_StencilTestParams.m_ClearBuffer = ro.m_VertexCount && TakeStencilClear(batch.m_Stencil, &pending_clear);
            }
        }

        if (has_text)
        {
            dmRender::FlushTexts(context, dmRender::RENDER_ORDER_AFTER_WORLD, false, text_dispatch);
        }

        // Hide items left over when a scene shrinks or becomes empty.
        const uint32_t count = state->m_GuiRenderObjects.Size();
        for (uint32_t i = count; i < state->m_ActiveRenderItemCount; ++i)
        {
            dmRender::Enable(context, state->m_RenderItems[i], false);
        }

        state->m_ActiveRenderItemCount = count;
        if (count > first)
        {
            dmRender::SubmitRenderListDispatchWithOrder(context, state->m_RenderDispatch, frame.m_ReservedDispatch, false);
            const uint32_t vertices = state->m_ClientVertexBuffer.Size();
            if (vertices)
            {
                dmGraphics::SetVertexBufferData(state->m_VertexBuffer, vertices * sizeof(BoxVertex),
                                                state->m_ClientVertexBuffer.Begin(), dmGraphics::BUFFER_USAGE_STREAM_DRAW);
                DM_PROPERTY_ADD_U32(rmtp_GuiVertexCount, vertices);
            }
        }

        return dmRender::RENDER_FRAME_OK;
    }

    static void EndGuiFrame(void*, void* renderer_state, const ComponentRenderFrame&)
    {
        GuiRenderState* state = (GuiRenderState*)renderer_state;
        // The frame owns the constants. Render objects are reused next frame.
        for (uint32_t i = 0; i < state->m_GuiRenderObjects.Size(); ++i)
        {
            state->m_GuiRenderObjects[i].m_RenderObject.m_ConstantBuffer = 0;
        }

        state->m_Consuming = 0;
    }

    void GetGuiRenderCallbacks(ComponentRenderCallbacks* callbacks)
    {
        callbacks->m_Initialize = InitializeGuiRenderer;
        callbacks->m_Consume = ConsumeGui;
        callbacks->m_EndFrame = EndGuiFrame;
        callbacks->m_Destroy = DestroyGuiRenderer;
    }

    // For tests
    dmRender::RenderListDispatchFn GetGuiRenderDispatch()
    {
        return RenderListDispatch;
    }

}
