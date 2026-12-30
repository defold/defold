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

#include <assert.h>                 // for assert
#include <float.h>                  // for FLT_MAX
#include <math.h>
#include <new>
#include <stdint.h>                 // for UINT32_MAX, uint64_t
#include <string.h>                 // for memcpy

#include <dlib/log.h>               // for dmLogError, dmLogOnceError, dmLog...
#include <dlib/memory.h>            // for AlignedAlloc, AlignedFree
#include <dlib/profile.h>           // for DM_PROFILE, DM_PROPERTY_*
#include <dlib/math.h>              // for dmMath::Max

#include <graphics/graphics.h>      // for TextureParams, TextureFilter, Tex...
#include <graphics/graphics_util.h> // for PackRGBA

#include "fontmap.h"
#include "fontmap_private.h"
#include "font_renderer_private.h"  // for FontMap, RenderLayerMask
#include <font/render/text_arc.h>

#include "font_renderer.h"          // for FontGlyphCompression
#include "default/font_default_vertex.h"

#include <dmsdk/font/text_layout.h>
#include <font/font.h>
#include <font_render.h>
#include <font/render/glyph_vertex.h>
#include <font/render/layout_vertex.h>
#include <font/text_layout.h>

DM_PROPERTY_EXTERN(rmtp_Render);
DM_PROPERTY_U32(rmtp_FontCharacterCount, 0, PROFILE_PROPERTY_FRAME_RESET, "# glyphs", &rmtp_Render);
DM_PROPERTY_U32(rmtp_FontVertexSize, 0, PROFILE_PROPERTY_FRAME_RESET, "size of vertices in bytes", &rmtp_Render);

namespace dmRender
{
    using namespace dmVMath;

    static const uint32_t FALLBACK_CODEPOINT = 126U; // '~'
    static const dmhash_t FONT_EFFECTS_HASH = dmHashString64("font_effects");
    static const dmhash_t BAND_TEXTURE_HASH = dmHashString64("band_texture");
    static const dmhash_t PAINT_TEXTURE_HASH = dmHashString64("paint_texture");
    static const dmhash_t EFFECT_BITMAP_HASH = dmHashString64("effect_bitmap");
    static const dmhash_t VECTOR_TEXCOORD_HASH = dmHashString64("texcoord");
    static const dmhash_t VECTOR_EFFECT_PARAMS_HASH = dmHashString64("effect_params");

    static CacheGlyph* GetDecorationCacheGlyph(HFontMap font_map, uint32_t frame)
    {
        static uint8_t decoration_pixels[4][4] = {
            { 255, 0, 0, 0 }, { 255, 255, 0, 0 }, { 255, 255, 255, 0 }, { 255, 255, 255, 255 }
        };
        static FontGlyph decoration_glyphs[4] = {};
        const uint32_t channel_index = dmMath::Clamp((uint32_t)font_map->m_CacheChannels, 1U, 4U) - 1;
        FontGlyph& glyph = decoration_glyphs[channel_index];

        if (glyph.m_Bitmap.m_Data == 0)
        {
            glyph.m_Bitmap.m_Data = decoration_pixels[channel_index];
            glyph.m_Bitmap.m_DataSize = channel_index + 1;
            glyph.m_Bitmap.m_Width = 1;
            glyph.m_Bitmap.m_Height = 1;
            glyph.m_Bitmap.m_Channels = channel_index + 1;
            glyph.m_Width = glyph.m_Height = glyph.m_Advance = glyph.m_Ascent = 1.0f;
        }

        const uint64_t key = 0xfffffffffffffff0ULL | (channel_index + 1);
        CacheGlyph* cached = GetFromCache(font_map, key, frame);

        return cached ? cached : AddGlyphToCache(font_map, frame, key, &glyph, 0);
    }

    static uint32_t GetDecorationQuadCount(HTextLayout layout)
    {
        const TextDecoration* decorations = TextLayoutGetDecorations(layout);
        uint32_t count = 0;

        for (uint32_t i = 0; i < TextLayoutGetDecorationCount(layout); ++i)
        {
            count += FontGetDecorationQuadCount(layout, decorations[i]);
        }

        return count;
    }

    static void ReleaseTextEntry(const TextEntry& entry)
    {
        FontTextCurveRelease(entry.m_Curve);
        if (entry.m_TextLayout)
        {
            TextLayoutRelease(entry.m_TextLayout);
        }
    }

    static void ReverseTextEntries(TextEntry* entries, uint32_t count)
    {
        for (uint32_t i = 0; i < count / 2; ++i)
        {
            uint32_t j = count - 1 - i;
            TextEntry temp = entries[i];
            entries[i] = entries[j];
            entries[j] = temp;
        }
    }

    void DeferUnflushedTexts(TextContext& context)
    {
        dmArray<TextEntry>& entries = context.m_TextEntries;
        uint32_t count = entries.Size() - context.m_TextEntriesFlushed;
        if (count)
        {
            // Store messages backwards at the end of the fixed buffer. If the
            // two groups meet, the next component replaces the last message.
            memmove(entries.Begin() + entries.Capacity() - count, entries.End() - count, count * sizeof(TextEntry));
            ReverseTextEntries(entries.Begin() + entries.Capacity() - count, count);
            entries.SetSize(context.m_TextEntriesFlushed);
            context.m_DeferredTextCount = count;
        }
    }

    void RestoreDeferredTexts(TextContext& context)
    {
        uint32_t count = context.m_DeferredTextCount;
        if (count)
        {
            dmArray<TextEntry>& entries = context.m_TextEntries;
            memmove(entries.End(), entries.Begin() + entries.Capacity() - count, count * sizeof(TextEntry));
            ReverseTextEntries(entries.End(), count);
            entries.SetSize(entries.Size() + count);
            context.m_DeferredTextCount = 0;
        }
    }

    static void ReleaseTextEntries(TextContext& text_context)
    {
        RestoreDeferredTexts(text_context);
        uint32_t entry_count = text_context.m_TextEntries.Size();
        for (uint32_t i = 0; i < entry_count; ++i)
        {
            ReleaseTextEntry(text_context.m_TextEntries[i]);
        }
    }

    void InitializeTextContext(HRenderContext render_context, uint32_t max_characters, uint32_t max_batches)
    {
        DM_STATIC_ASSERT( MAX_FONT_RENDER_CONSTANTS == MAX_TEXT_RENDER_CONSTANTS, Constant_Arrays_Must_Have_Same_Size );

        TextContext& text_context = render_context->m_TextContext;

        const uint32_t vertex_size = sizeof(FontDefaultVertex);
        const uint64_t requested_vertex_count = (uint64_t)max_characters * 6;
        const uint32_t max_vertex_count = UINT32_MAX / vertex_size;
        text_context.m_MaxVertexCount = requested_vertex_count <= max_vertex_count ? (uint32_t)requested_vertex_count : max_vertex_count;
        const uint32_t buffer_size = vertex_size * text_context.m_MaxVertexCount;
        text_context.m_VertexIndex = 0;
        text_context.m_VerticesFlushed = 0;
        text_context.m_VertexBytes = 0;
        text_context.m_VertexBytesFlushed = 0;
        text_context.m_Frame = 0;
        text_context.m_PreviousFrame = ~0;
        text_context.m_TextEntriesFlushed = 0;
        text_context.m_DeferredTextCount = 0;
        text_context.m_RenderDispatch = 0;
        text_context.m_ActiveRenderItemCount = 0;

        text_context.m_ClientBuffer = AlignedAlloc(16, buffer_size);
        if (!text_context.m_ClientBuffer)
        {
            dmLogError("Could not allocate text vertex buffer of size %u.", buffer_size);
            return;
        }

        text_context.m_VertexDecl = CreateFontVertexDeclaration(render_context->m_GraphicsContext);
        text_context.m_GlyphVertexDecl = FontCreateGlyphVertexDeclaration(render_context->m_GraphicsContext);
        text_context.m_VertexBuffer = NewBufferedRenderBuffer(render_context, RENDER_BUFFER_TYPE_VERTEX_BUFFER);

        text_context.m_ConstantBuffers.SetCapacity(max_batches); // 1:1 index mapping with render object
        text_context.m_RenderObjects.SetCapacity(max_batches);
        text_context.m_RenderObjectIndex = 0;

        // Approximately as we store terminating '\0'
        text_context.m_TextBuffer.SetCapacity(max_characters);
        // NOTE: 8 is "arbitrary" heuristic
        text_context.m_TextEntries.SetCapacity(max_characters / 8);

        for (uint32_t i = 0; i < text_context.m_RenderObjects.Capacity(); ++i)
        {
            RenderObject ro;
            ro.m_SourceBlendFactor = dmGraphics::BLEND_FACTOR_SRC_ALPHA;
            ro.m_DestinationBlendFactor = dmGraphics::BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
            ro.m_SetBlendFactors = 1;
            ro.m_VertexBuffer = (dmGraphics::HVertexBuffer)GetBuffer(render_context, text_context.m_VertexBuffer);
            ro.m_VertexDeclaration = text_context.m_VertexDecl;
            ro.m_PrimitiveType = dmGraphics::PRIMITIVE_TRIANGLES;
            text_context.m_RenderObjects.Push(ro);
            text_context.m_ConstantBuffers.Push(dmRender::NewNamedConstantBuffer());
        }
    }

    void FinalizeTextContext(HRenderContext render_context)
    {
        TextContext& text_context = render_context->m_TextContext;
        for (uint32_t i = 0; i < text_context.m_RenderItems.Size(); ++i)
            DeleteRenderItem(render_context, text_context.m_RenderItems[i]);
        if (text_context.m_RenderDispatch != 0)
            UnregisterRenderListDispatch(render_context, text_context.m_RenderDispatch);
        ReleaseTextEntries(text_context);
        for (uint32_t i = 0; i < text_context.m_ConstantBuffers.Size(); ++i)
        {
            dmRender::DeleteNamedConstantBuffer(text_context.m_ConstantBuffers[i]);
        }
        AlignedFree(text_context.m_ClientBuffer);
        DeleteBufferedRenderBuffer(render_context, text_context.m_VertexBuffer);
        dmGraphics::DeleteVertexDeclaration(text_context.m_VertexDecl);
        dmGraphics::DeleteVertexDeclaration(text_context.m_GlyphVertexDecl);
    }

    void ClearTextEntries(HRenderContext render_context)
    {
        TextContext& text_context = render_context->m_TextContext;
        for (uint32_t i = 0; i < text_context.m_ActiveRenderItemCount; ++i)
            Enable(render_context, text_context.m_RenderItems[i], false);
        text_context.m_ActiveRenderItemCount = 0;
        ReleaseTextEntries(text_context);
        text_context.m_TextEntries.SetSize(0);
        text_context.m_TextEntriesFlushed = 0;
    }

    void FlushTextGlyphs(HRenderContext render_context)
    {
        dmArray<HFontMap>& maps = render_context->m_TextContext.m_ActiveFontMaps;
        for (uint32_t i = 0; i < maps.Size(); ++i)
        {
            FlushPendingGlyphs(maps[i]);
        }

        maps.SetSize(0);
    }

    DrawTextParams::DrawTextParams()
    : m_WorldTransform(Matrix4::identity())
    , m_FaceColor(0.0f, 0.0f, 0.0f, 1.0f)
    , m_OutlineColor(0.0f, 0.0f, 0.0f, 1.0f)
    , m_ShadowColor(0.0f, 0.0f, 0.0f, 1.0f)
    , m_Text(0x0)
    , m_TextLayout(0x0)
    , m_Curve(0x0)
    , m_SourceBlendFactor(dmGraphics::BLEND_FACTOR_ONE)
    , m_DestinationBlendFactor(dmGraphics::BLEND_FACTOR_ONE_MINUS_SRC_ALPHA)
    , m_RenderOrder(0)
    , m_NumRenderConstants(0)
    , m_Width(FLT_MAX)
    , m_Height(0)
    , m_Leading(1.0f)
    , m_Tracking(0.0f)
    , m_FontSize(0.0f)
    , m_ArcRadius(0.0f)
    , m_ArcAngle(0.0f)
    , m_LineBreak(false)
    , m_Align(TEXT_ALIGN_LEFT)
    , m_VAlign(TEXT_VALIGN_TOP)
    , m_StencilTestParamsSet(0)
    , m_Captured(0)
    {
        m_StencilTestParams.Init();
    }

    static dmhash_t g_TextureSizeRecipHash = dmHashString64("texture_size_recip");
    static dmhash_t g_ViewportHash = dmHashString64("viewport");
    static dmhash_t g_CurveTextureHash = dmHashString64("curve_texture");
    static dmhash_t g_CurveTextureSizeHash = dmHashString64("curve_texture_size");
    static dmhash_t g_TextureSamplerHash = dmHashString64("texture_sampler");

    static float CalcSdfScale(const Matrix4& view_proj, float half_w, float half_h, const Matrix4& world_transform)
    {
        DM_PROFILE(__FUNCTION__);
        Matrix4 m = view_proj * world_transform;

        Vector4 col0 = m.getCol(0);
        Vector4 col1 = m.getCol(1);
        Vector4 col3 = m.getCol(3);

        Vector4 c0 = col3;
        Vector4 cx = col0 + col3;
        Vector4 cy = col1 + col3;

        const float kMinW = 1e-6f;
        if (fabsf(c0.getW()) < kMinW || fabsf(cx.getW()) < kMinW || fabsf(cy.getW()) < kMinW)
        {
            return 0.0f;
        }

        float inv_w0 = 1.0f / c0.getW();
        float inv_wx = 1.0f / cx.getW();
        float inv_wy = 1.0f / cy.getW();

        float ndc0_x = c0.getX() * inv_w0;
        float ndc0_y = c0.getY() * inv_w0;
        float ndc_dx_x = cx.getX() * inv_wx - ndc0_x;
        float ndc_dx_y = cx.getY() * inv_wx - ndc0_y;
        float ndc_dy_x = cy.getX() * inv_wy - ndc0_x;
        float ndc_dy_y = cy.getY() * inv_wy - ndc0_y;

        float dx = ndc_dx_x * half_w;
        float dy = ndc_dx_y * half_h;
        float len_sq_x = dx * dx + dy * dy;
        dx = ndc_dy_x * half_w;
        dy = ndc_dy_y * half_h;
        float len_sq_y = dx * dx + dy * dy;

        const float min_sdf_screen_scale = 0.5f;
        const float min_sdf_scale = 1e-6f;
        float scale = sqrtf(dmMath::Max(len_sq_x, len_sq_y));
        if (scale > 0.0f)
        {
            return dmMath::Max(scale, min_sdf_screen_scale);
        }

        // Fallback to local scale when screen scale is invalid.
        const Vector4 r0 = world_transform.getRow(0);
        float local_scale = sqrtf(r0.getX() * r0.getX() + r0.getY() * r0.getY());
        return dmMath::Max(local_scale, min_sdf_scale);
    }

    static dmVMath::Point3 CalcCenterPoint(const TextEntry& te, const TextMetrics& metrics)
    {
        float x_offset = OffsetX(te.m_Align, te.m_Width);
        float layout_y = OffsetLayoutY(te.m_VAlign, te.m_Height, metrics.m_Height);

        // find X,Y local coordinate of text center
        float center_x = x_offset; // start from the X position of the pivot point
        switch (te.m_Align)
        {
            case TEXT_ALIGN_LEFT:
                center_x += metrics.m_Width/2; // move halfway to the right since we're aligning left
            break;
            case TEXT_ALIGN_RIGHT:
                center_x -= metrics.m_Width/2; // move halfway to the left from pivot since we're aligning right
            break;
            // nothing to do for TEXT_ALIGN_CENTER. Pivot is already at the center of the text X-wise
        }
        float center_y = layout_y + metrics.m_Height * 0.5f;

        dmVMath::Point3 center_point(center_x, center_y, 0); // fix at Z 0
        return center_point;
    }

    static void ReleaseDrawLayout(void*, void* layout)
    {
        TextLayoutRelease((HTextLayout)layout);
    }

    static void ReleaseDrawCurve(void*, void* curve)
    {
        FontTextCurveRelease((HFontTextCurve)curve);
    }

    static HTextLayout CreatePlainTextLayout(HFontMap font_map, const char* text, float width, float leading, float tracking, bool line_break)
    {
        dmArray<uint32_t> codepoints;
        TextToCodePoints(text, codepoints);
        TextLayoutSettings settings = {};
        settings.m_Size = GetFontMapSize(font_map);
        settings.m_LineBreak = line_break;
        settings.m_Width = width;
        settings.m_Tracking = tracking;
        settings.m_Leading = leading;
        settings.m_Monospace = GetFontMapMonospaced(font_map);
        settings.m_Padding = GetFontMapPadding(font_map);

        HTextLayout layout = 0;
        TextLayoutCreate(font_map->m_FontCollection, codepoints.Begin(), codepoints.Size(), &settings, &layout);
        return layout;
    }

    static bool UsesGlyphJobs(HFontMap font_map)
    {
        return font_map->m_OnGlyphCacheMiss && !GetFontMapIsVector(font_map);
    }

    static void RequestTextGlyphs(HFontMap font_map, HTextLayout layout)
    {
        // A cache miss starts a job and retains font resources through the factory.
        // Do this on the game owner. Pending jobs already have a placeholder glyph.
        DM_MUTEX_SCOPED_LOCK(font_map->m_Mutex);
        for (uint32_t i = 0; i < layout->m_Glyphs.Size(); ++i)
        {
            const TextGlyph& glyph = layout->m_Glyphs[i];
            if ((glyph.m_Flags & TEXT_GLYPH_FLAG_OBJECT) || dmUtf8::IsWhiteSpace(glyph.m_Codepoint))
            {
                continue;
            }

            FontGlyph* bitmap;
            if (GetOrCreateGlyphByIndex(font_map, glyph.m_Font, glyph.m_GlyphIndex, &bitmap) != FONT_RESULT_OK)
            {
                GetOrCreateGlyphByIndex(font_map, glyph.m_Font, FontGetGlyphIndex(glyph.m_Font, FALLBACK_CODEPOINT), &bitmap);
            }
        }
    }

    RenderFrameResult CaptureDrawTextParams(HRenderFrameStorage frame, HFontMap font_map, const DrawTextParams& source, DrawTextParams* out)
    {
        *out = source;
        bool request_glyphs = UsesGlyphJobs(font_map);
        if (source.m_TextLayout || (request_glyphs && source.m_Text))
        {
            HTextLayout layout;
            if (source.m_TextLayout)
            {
                layout = TextLayoutAcquireDrawLayout(source.m_TextLayout);
            }
            else
            {
                layout = CreatePlainTextLayout(font_map, source.m_Text, source.m_Width, source.m_Leading, source.m_Tracking, source.m_LineBreak);
                if (layout)
                {
                    layout->m_IsFrozen = 1;
                }
            }

            if (!layout)
            {
                return FailRenderFrame(frame, RENDER_FRAME_OUT_OF_MEMORY);
            }

            RenderFrameResult result = AddRenderFrameReference(frame, layout, ReleaseDrawLayout, 0);
            if (result != RENDER_FRAME_OK)
            {
                TextLayoutRelease(layout);
                return result;
            }

            out->m_TextLayout = layout;
            out->m_Text = 0;
            out->m_Captured = 1;
            if (request_glyphs)
            {
                RequestTextGlyphs(font_map, layout);
            }
        }

        if (source.m_Curve)
        {
            FontTextCurveRetain(source.m_Curve);
            RenderFrameResult result = AddRenderFrameReference(frame, source.m_Curve, ReleaseDrawCurve, 0);
            if (result != RENDER_FRAME_OK)
            {
                FontTextCurveRelease(source.m_Curve);
                return result;
            }
        }

        // Pack constants, their vector values and any unshaped string into one table.
        uint32_t count = source.m_NumRenderConstants;
        uint32_t text_size = out->m_Text ? (uint32_t)strlen(out->m_Text) + 1 : 0;
        if (!count && !text_size)
        {
            return RENDER_FRAME_OK;
        }

        uint32_t values_offset = DM_ALIGN(count * sizeof(Constant), 16);
        uint32_t bytes = values_offset + text_size;
        for (uint32_t i = 0; i < count; ++i)
        {
            bytes += source.m_RenderConstants[i]->m_NumValues * sizeof(Vector4);
        }

        const uint32_t text_table_type = 0x54455854; // TEXT
        uint32_t index;
        void* storage;
        RenderFrameResult result = AllocateRenderFrameTable(frame, text_table_type, bytes, 1, 16, &index, &storage);
        if (result != RENDER_FRAME_OK)
        {
            return result;
        }

        Vector4* values = (Vector4*)((uint8_t*)storage + values_offset);
        for (uint32_t i = 0; i < count; ++i)
        {
            Constant* constant = new ((Constant*)storage + i) Constant(*source.m_RenderConstants[i]);
            CopyRenderFrameData(frame, values, constant->m_Values, constant->m_NumValues * sizeof(Vector4));
            constant->m_Values = values;
            constant->m_AllocatedValues = 0;
            values += constant->m_NumValues;
            out->m_RenderConstants[i] = constant;
        }

        if (text_size)
        {
            CopyRenderFrameData(frame, values, out->m_Text, text_size);
            out->m_Text = (const char*)values;
        }

        return RENDER_FRAME_OK;
    }

    void DrawText(HRenderContext render_context, HFontMap font_map, HMaterial material, uint64_t batch_key, const DrawTextParams& params)
    {
        DM_PROFILE("DrawText");

        TextContext* text_context = &render_context->m_TextContext;
        HTextLayout text_layout = params.m_TextLayout;
        const char* text = params.m_Text ? params.m_Text : "";

        if (text_context->m_TextEntries.Full())
        {
            dmLogWarning("Out of text-render entries: %u", text_context->m_TextEntries.Capacity());
            return;
        }

        // The gui doesn't currently generate a batch key for each gui node, but instead rely on this being generated by the DrawText
        // The label component however, generates a batchkey when the label changes (which is usually not every frame)
        if( batch_key == 0 )
        {
            HashState64 key_state;
            dmHashInit64(&key_state, false);
            dmHashUpdateBuffer64(&key_state, &font_map, sizeof(font_map));
            dmHashUpdateBuffer64(&key_state, &params.m_RenderOrder, sizeof(params.m_RenderOrder));
            if (params.m_StencilTestParamsSet)
            {
                dmHashUpdateBuffer64(&key_state, &params.m_StencilTestParams, sizeof(params.m_StencilTestParams));
            }
            if (material)
            {
                dmHashUpdateBuffer64(&key_state, &material, sizeof(material));
            }
            batch_key = dmHashFinal64(&key_state);
        }

        uint32_t offset = 0;
        if (text_layout == 0x0)
        {
            uint32_t text_len = strlen(text);
            offset = text_context->m_TextBuffer.Size();
            if (text_context->m_TextBuffer.Capacity() < (offset + text_len + 1))
            {
                dmLogWarning("Out of text-render buffer %u. Modify the graphics.max_characters in game.project.", text_context->m_TextBuffer.Capacity());
                return;
            }

            text_context->m_TextBuffer.PushArray(text, text_len);
            text_context->m_TextBuffer.Push('\0');
        }

        material = material ? material : GetFontMapMaterial(font_map);
        if (text_layout)
        {
            TextLayoutAcquire(text_layout);
            // Only captured text keeps the font map alive until the frame ends.
            // Debug text and direct DrawText calls do not own their maps.
            if (params.m_Captured && font_map->m_OnGlyphCacheMiss)
            {
                DM_MUTEX_SCOPED_LOCK(font_map->m_Mutex);
                if (!font_map->m_DeferGlyphs)
                {
                    if (text_context->m_ActiveFontMaps.Full())
                    {
                        text_context->m_ActiveFontMaps.OffsetCapacity(4);
                    }

                    text_context->m_ActiveFontMaps.Push(font_map);
                    font_map->m_DeferGlyphs = 1;
                }
            }
        }

        TextEntry te;
        te.m_Transform = params.m_WorldTransform;
        te.m_StringOffset = offset;
        te.m_FontMap = font_map;
        te.m_Material = material;
        te.m_TextLayout = text_layout;
        te.m_UsePreparedGlyphs = params.m_Captured && UsesGlyphJobs(font_map);
        te.m_Curve = params.m_Curve;
        FontTextCurveRetain(te.m_Curve);
        te.m_BatchKey = batch_key;
        te.m_VertexBatch = UINT32_MAX;

        te.m_FaceColor = dmGraphics::PackRGBA(Vector4(params.m_FaceColor.getXYZ(), params.m_FaceColor.getW() * font_map->m_Alpha));
        te.m_OutlineAlpha = params.m_OutlineColor.getW() * (text_layout && text_layout->m_UseRichText ? 1.0f : font_map->m_OutlineAlpha);
        te.m_ShadowAlpha = params.m_ShadowColor.getW();
        te.m_OutlineColor = dmGraphics::PackRGBA(Vector4(params.m_OutlineColor.getXYZ(), 1.0f));
        te.m_ShadowColor = dmGraphics::PackRGBA(Vector4(params.m_ShadowColor.getXYZ(), 1.0f));
        te.m_RenderOrder = params.m_RenderOrder;
        te.m_Width = params.m_Width;
        te.m_Height = params.m_Height;
        te.m_Leading = params.m_Leading;
        te.m_Tracking = params.m_Tracking;
        te.m_FontSize = params.m_FontSize > 0.0f ? params.m_FontSize : GetFontMapSize(font_map);
        te.m_ArcRadius = params.m_ArcRadius;
        te.m_ArcAngle = params.m_ArcAngle;
        te.m_LineBreak = params.m_LineBreak;
        te.m_Align = params.m_Align;
        te.m_VAlign = params.m_VAlign;
        te.m_StencilTestParams = params.m_StencilTestParams;
        te.m_StencilTestParamsSet = params.m_StencilTestParamsSet;
        te.m_SourceBlendFactor = params.m_SourceBlendFactor;
        te.m_DestinationBlendFactor = params.m_DestinationBlendFactor;

        // Culling only needs the bounds already computed when shaping the text.
        TextMetrics metrics = {};
        if (text_layout)
        {
            assert(text_layout->m_FontCollection == GetFontCollection(font_map));
            TextLayoutGetBounds(text_layout, &metrics.m_Width, &metrics.m_Height);
        }
        else
        {
            TextLayoutSettings settings = {};
            settings.m_Width = params.m_Width;
            settings.m_LineBreak = params.m_LineBreak;
            settings.m_Leading = params.m_Leading;
            settings.m_Tracking = params.m_Tracking;
            settings.m_Size = te.m_FontSize;
            settings.m_Monospace = GetFontMapMonospaced(font_map);
            settings.m_Padding = GetFontMapPadding(font_map);
            GetTextMetrics(font_map, text, &settings, &metrics);
        }

        // find center and radius for frustum culling
        // TODO: Calculate proper AABB
        dmVMath::Point3 centerpoint_local = CalcCenterPoint(te, metrics);
        dmVMath::Point3 cornerpoint_local(centerpoint_local.getX() + metrics.m_Width/2, centerpoint_local.getY() + metrics.m_Height/2, centerpoint_local.getZ());
        dmVMath::Vector4 centerpoint_world = te.m_Transform * centerpoint_local; // transform to world coordinates
        dmVMath::Vector4 cornerpoint_world = te.m_Transform * cornerpoint_local;

        te.m_FrustumCullingRadiusSq = dmVMath::LengthSqr(cornerpoint_world - centerpoint_world);
        te.m_FrustumCullingCenter = dmVMath::Point3(centerpoint_world.getXYZ());

        FontTextArc arc;
        if (te.m_Curve)
        {
            Vector3 minimum, maximum;
            float scale;
            FontTextCurveGetBounds(te.m_Curve, &minimum, &maximum, &scale);
            const Vector3 center = (minimum + maximum) * 0.5f;
            const float radius = Length(maximum - minimum) * 0.5f + scale * (metrics.m_Width + metrics.m_Height + font_map->m_CacheCellPadding);
            te.m_FrustumCullingCenter = Point3((te.m_Transform * Point3(center)).getXYZ());
            te.m_FrustumCullingRadiusSq = radius * radius * (LengthSqr(te.m_Transform.getCol0()) + LengthSqr(te.m_Transform.getCol1()) + LengthSqr(te.m_Transform.getCol2()));
        }
        else if (text_layout && te.m_ArcAngle != 0.0f &&
                 FontPrepareTextArc(text_layout, te.m_Width, te.m_Height, te.m_Align, te.m_VAlign,
                                    GetFontMapMonospaced(font_map) ? GetFontMapPadding(font_map) : 0.0f,
                                    te.m_ArcRadius, te.m_ArcAngle, &arc))
        {
            // Include the circle, baseline offsets and glyph extents so curved
            // text cannot disappear at the straight-text bounds.
            const float radius = fabsf(arc.m_Radius) + metrics.m_Width + metrics.m_Height + font_map->m_CacheCellPadding;
            te.m_FrustumCullingCenter = Point3(te.m_Transform.getTranslation());
            te.m_FrustumCullingRadiusSq = radius * radius * (LengthSqr(te.m_Transform.getCol0()) + LengthSqr(te.m_Transform.getCol1()));
        }

        assert(params.m_NumRenderConstants <= dmRender::MAX_FONT_RENDER_CONSTANTS);
        te.m_NumRenderConstants = params.m_NumRenderConstants;
        memcpy(te.m_RenderConstants, params.m_RenderConstants, params.m_NumRenderConstants * sizeof(dmRender::HConstant));

        // Components used to submit before script messages. Keep that priority
        // at the entry limit and release the displaced message's references.
        if (text_context->m_TextEntries.Remaining() == text_context->m_DeferredTextCount)
        {
            dmLogWarning("Out of text-render entries: %u", text_context->m_TextEntries.Capacity());
            ReleaseTextEntry(*text_context->m_TextEntries.End());
            --text_context->m_DeferredTextCount;
        }

        text_context->m_TextEntries.Push(te);
    }

    struct LayoutGlyphContext
    {
        HFontMap m_FontMap;
        uint32_t m_Frame;
        uint8_t  m_UsePreparedGlyphs : 1;
    };

    static FontResult GetLayoutGlyph(const LayoutGlyphContext* context, HFont font, uint32_t index, FontGlyph** glyph)
    {
        if (context->m_UsePreparedGlyphs)
        {
            // The game owner already requested these glyphs. Retry failed requests
            // at the next capture, outside the render thread.
            FontGlyph** found = context->m_FontMap->m_Glyphs.Get(MakeGlyphIndexKey(font, index));
            *glyph = found ? *found : 0;
            return found ? FONT_RESULT_OK : FONT_RESULT_ERROR;
        }

        return GetOrCreateGlyphByIndex(context->m_FontMap, font, index, glyph);
    }

    static bool ResolveLayoutGlyph(void* context, const TextGlyph& text_glyph, FontLayoutCachedGlyph* output)
    {
        LayoutGlyphContext* glyph_context = (LayoutGlyphContext*)context;
        uint32_t glyph_index = text_glyph.m_GlyphIndex;
        FontGlyph* glyph = 0;
        FontResult result = GetLayoutGlyph(glyph_context, text_glyph.m_Font, glyph_index, &glyph);

        if (result != FONT_RESULT_OK)
        {
            glyph_index = FontGetGlyphIndex(text_glyph.m_Font, FALLBACK_CODEPOINT);
            result = GetLayoutGlyph(glyph_context, text_glyph.m_Font, glyph_index, &glyph);
        }

        if (result != FONT_RESULT_OK || !glyph || glyph->m_Bitmap.m_Width == 0)
        {
            output->m_Glyph = 0;
            output->m_CellX = 0;
            output->m_CellY = 0;

            return true;
        }

        const uint64_t glyph_key = dmRender::MakeGlyphIndexKey(text_glyph.m_Font, glyph_index);
        CacheGlyph* cached = GetFromCache(glyph_context->m_FontMap, glyph_key, glyph_context->m_Frame);

        if (!cached)
        {
            const int32_t cell_offset_y = glyph_context->m_FontMap->m_CacheCellMaxAscent - (int32_t)glyph->m_Ascent;
            cached = AddGlyphToCache(glyph_context->m_FontMap, glyph_context->m_Frame, glyph_key, glyph, cell_offset_y);
        }

        output->m_Glyph = glyph;
        output->m_CellX = cached ? cached->m_X : 0;
        output->m_CellY = cached ? cached->m_Y : 0;

        return true;
    }

    static uint32_t ResolveLayoutEffect(void* context, const FontEffectRecord& record)
    {
        LayoutGlyphContext* glyph_context = (LayoutGlyphContext*)context;
        return FontCacheEffect(glyph_context->m_FontMap->m_EffectCache, record, glyph_context->m_Frame);
    }

    static uint32_t CreateFontVertexDataFromTextLayout(HFontMap font_map, uint32_t frame, HTextLayout layout, const TextEntry& te, float sdf_scale, float recip_w, float recip_h, FontGlyphVertex* vertices, uint32_t max_vertices)
    {
        assert(layout->m_FontCollection == GetFontCollection(font_map));
        TextLayoutRefreshObjectStyles(layout);

        const Vector4 face_color = dmGraphics::UnpackRGBA(te.m_FaceColor);
        LayoutGlyphContext glyph_context;
        glyph_context.m_FontMap = font_map;
        glyph_context.m_Frame = frame;
        glyph_context.m_UsePreparedGlyphs = te.m_UsePreparedGlyphs;
        CacheGlyph* decoration_cache = GetDecorationQuadCount(layout) > 0 ? GetDecorationCacheGlyph(font_map, frame) : 0;

        FontLayoutVertexConfig config = {};
        config.m_Layout = layout;
        config.m_ResolveGlyph = ResolveLayoutGlyph;
        config.m_ResolveGlyphContext = &glyph_context;
        if (te.m_Material && GetMaterialSamplerUnit(te.m_Material, FONT_EFFECTS_HASH) != INVALID_SAMPLER_UNIT)
        {
            if (!font_map->m_EffectCache)
            {
                font_map->m_EffectCache = FontCreateEffectCache(font_map->m_GraphicsContext);
            }
            config.m_ResolveEffect = ResolveLayoutEffect;
            config.m_ResolveEffectContext = &glyph_context;
        }
        config.m_Transform = te.m_Transform;
        config.m_OutlineColor = dmGraphics::UnpackRGBA(te.m_OutlineColor);
        config.m_ShadowColor = dmGraphics::UnpackRGBA(te.m_ShadowColor);
        config.m_OutlineColor.setW(te.m_OutlineAlpha);
        config.m_ShadowColor.setW(te.m_ShadowAlpha);
        config.m_FaceColor[0] = face_color.getX();
        config.m_FaceColor[1] = face_color.getY();
        config.m_FaceColor[2] = face_color.getZ();
        config.m_FaceColor[3] = face_color.getW();
        config.m_Width = te.m_Width;
        config.m_Height = te.m_Height;
        config.m_ArcRadius = te.m_ArcRadius;
        config.m_ArcAngle = te.m_ArcAngle;
        config.m_Curve = te.m_Curve;
        config.m_RecipAtlasWidth = recip_w;
        config.m_RecipAtlasHeight = recip_h;
        config.m_DecorationU = decoration_cache ? (decoration_cache->m_X + 0.5f) * recip_w : 0.0f;
        config.m_DecorationV = decoration_cache ? (decoration_cache->m_Y + 0.5f) * recip_h : 0.0f;
        config.m_SdfEdge = 0.75f;
        config.m_SdfOutline = font_map->m_SdfOutline;
        config.m_SdfSmoothing = FONT_SDF_DISTANCE_SCALE / (font_map->m_SdfSpread * sdf_scale);
        config.m_SdfShadow = font_map->m_SdfShadow;
        config.m_SdfSpread = font_map->m_SdfSpread;
        config.m_OutlineWidth = font_map->m_OutlineWidth;
        config.m_ShadowX = font_map->m_ShadowX;
        config.m_ShadowY = font_map->m_ShadowY;
        config.m_ShadowBlur = font_map->m_ShadowBlur;
        config.m_BaseShadowAlpha = font_map->m_ShadowAlpha;
        config.m_MonospacePadding = font_map->m_IsMonospaced ? font_map->m_Padding : 0.0f;
        config.m_CacheCellMaxAscent = font_map->m_CacheCellMaxAscent;
        config.m_CacheCellPadding = font_map->m_CacheCellPadding;
        config.m_MaxVertexCount = max_vertices;
        config.m_Align = te.m_Align;
        config.m_VerticalAlign = te.m_VAlign;
        config.m_BaseLayerMask = font_map->m_LayerMask;
        config.m_MetricsFromTtf = font_map->m_IsDynamic;
        config.m_IsSdf = font_map->m_IsSdf;
        // Authored BMFont atlases are RGBA and use a shader without separate outline or shadow layers.
        config.m_IsBMFont = !font_map->m_IsSdf && font_map->m_CacheChannels == 4;
        config.m_ShadowUsesFaceCoverage = !font_map->m_IsSdf && !config.m_IsBMFont && font_map->m_CacheChannels == 1;
        config.m_ShadowIncludesOutline = !font_map->m_IsSdf && !config.m_IsBMFont &&
                                         font_map->m_CacheChannels == 3 && font_map->m_OutlineWidth > 0.0f &&
                                         font_map->m_OutlineAlpha > 0.0f &&
                                         (font_map->m_ShadowAlpha > 0.0f || font_map->m_ShadowBlur > 0.0f);
        config.m_RenderDecorations = decoration_cache != 0;
        config.m_RenderObjectOutlines = false;
        config.m_ResolveGlyphsForMetrics = false;

        FontLayoutVertexMetrics metrics;

        if (!FontGetLayoutVertexMetrics(config, &metrics))
        {
            dmLogError("Encountered invalid layer mask when rendering font!");

            return 0;
        }
        if (metrics.m_Truncated)
        {
            dmLogWarning("Character buffer exceeded (size: %u), increase the \"graphics.max_characters\" property in your game.project file.", max_vertices / 6);
        }

        return FontCreateLayoutVertices(config, metrics, vertices, max_vertices);
    }

    uint32_t CreateFontVertexData(HFontMap font_map, uint32_t frame, const char* text, const TextEntry& te, float sdf_scale, float recip_w, float recip_h, FontGlyphVertex* vertices, uint32_t max_vertices)
    {
        DM_PROFILE(__FUNCTION__);
        if (te.m_TextLayout)
        {
            return CreateFontVertexDataFromTextLayout(font_map, frame, te.m_TextLayout, te, sdf_scale, recip_w, recip_h, vertices, max_vertices);
        }

        HTextLayout layout = CreatePlainTextLayout(font_map, text, te.m_Width, te.m_Leading, te.m_Tracking, te.m_LineBreak);
        if (!layout)
        {
            return 0;
        }

        const uint32_t vertex_count = CreateFontVertexDataFromTextLayout(font_map, frame, layout, te, sdf_scale, recip_w, recip_h, vertices, max_vertices);
        TextLayoutRelease(layout);
        return vertex_count;
    }

    static bool CanUseGlyphVertices(HMaterial material)
    {
        // The compact declaration omits three streams used by vector font shaders.
        // Custom shaders can read them even when drawing a bitmap font.
        const dmGraphics::VertexAttributeInfo* attributes;
        uint32_t count;
        GetMaterialProgramAttributes(material, &attributes, &count);
        bool has_position = false;
        for (uint32_t i = 0; i < count; ++i)
        {
            dmhash_t name = attributes[i].m_NameHash;
            if (name == VECTOR_TEXCOORD_HASH || name == VECTOR_EFFECT_PARAMS_HASH || name == VERTEX_STREAM_COLOR)
            {
                return false;
            }

            has_position |= name == VERTEX_STREAM_POSITION;
        }

        return has_position;
    }

    static bool ReuseGlyphVertices(TextContext& context, const RenderListEntry* buf, const uint32_t* begin, const uint32_t* end,
                                   const Matrix4& view_proj, float half_w, float half_h, RenderObject* ro)
    {
        const TextEntry& first = context.m_TextEntries[buf[*begin].m_UserData];
        if (first.m_VertexBatch == UINT32_MAX || first.m_AtlasVersion != first.m_FontMap->m_AtlasVersion)
        {
            return false;
        }

        // Culling and sorting can change the members or the order of a batch.
        // SDF smoothing also depends on the projected size of each entry.
        for (const uint32_t* i = begin; i != end; ++i)
        {
            const TextEntry& te = context.m_TextEntries[buf[*i].m_UserData];
            if (te.m_VertexBatch != first.m_VertexBatch || te.m_BatchOffset != (uint32_t)(i - begin) ||
                te.m_LastInBatch != (i + 1 == end))
            {
                return false;
            }

            const float scale = half_w ? CalcSdfScale(view_proj, half_w, half_h, te.m_Transform) : 0.0f;
            if (scale != te.m_SdfScale)
            {
                return false;
            }
        }

        // Keep this pass's material, constants, textures and stencil state.
        const RenderObject& cached = context.m_RenderObjects[first.m_VertexBatch];
        ro->m_VertexBuffer = cached.m_VertexBuffer;
        ro->m_VertexBufferOffsets[0] = cached.m_VertexBufferOffsets[0];
        ro->m_VertexStart = cached.m_VertexStart;
        ro->m_VertexCount = cached.m_VertexCount;
        return true;
    }

    static void CreateFontRenderBatch(HRenderContext render_context, dmRender::RenderListEntry* buf, uint32_t* begin, uint32_t* end)
    {
        DM_PROFILE("FontRenderBatch");
        TextContext& text_context = render_context->m_TextContext;

        const TextEntry& first_te = text_context.m_TextEntries[buf[*begin].m_UserData];

        HFontMap font_map = first_te.m_FontMap;
        // Keep glyph pointers and atlas dimensions stable while generating a batch.
        // Completed glyph jobs can replace placeholders on the game owner.
        DM_MUTEX_SCOPED_LOCK(font_map->m_Mutex);
        if (!font_map->m_IsVector)
        {
            UpdateCacheTexture(font_map);
        }

        HMaterial material = first_te.m_Material;
        if (!material)
        {
            dmLogError("Cannot render font batch without a material.");
            return;
        }

        float im_recip = 1.0f;
        float ih_recip = 1.0f;
        float cache_cell_width_ratio  = 0.0;
        float cache_cell_height_ratio = 0.0;

        if (font_map->m_Texture)
        {
            dmGraphics::HContext graphics_context = dmRender::GetGraphicsContext(render_context);
            dmGraphics::TextureInfo texture_info = dmGraphics::GetTextureInfo(graphics_context, font_map->m_Texture);
            float cache_width  = (float)texture_info.m_Width;
            float cache_height = (float)texture_info.m_Height;

            im_recip /= cache_width;
            ih_recip /= cache_height;

            cache_cell_width_ratio  = ((float) font_map->m_CacheCellWidth) / cache_width;
            cache_cell_height_ratio = ((float) font_map->m_CacheCellHeight) / cache_height;
        }

        HMaterial override_material = GetContextMaterial(render_context);
        const bool compact = !font_map->m_IsVector && CanUseGlyphVertices(override_material ? override_material : material);
        const uint32_t vertex_stride = compact ? sizeof(FontGlyphVertex) : sizeof(FontDefaultVertex);
        const uint32_t first_vertex = text_context.m_VertexIndex;

        if (text_context.m_RenderObjectIndex >= text_context.m_RenderObjects.Size())
        {
            dmLogWarning("Fontrenderer: Render object count reached limit (%d). Increase the capacity with graphics.max_font_batches", text_context.m_RenderObjectIndex);
            return;
        }

        dmRender::HNamedConstantBuffer constants_buffer = text_context.m_ConstantBuffers[text_context.m_RenderObjectIndex];
        RenderObject* ro = &text_context.m_RenderObjects[text_context.m_RenderObjectIndex];

        ro->m_SourceBlendFactor = first_te.m_SourceBlendFactor;
        ro->m_DestinationBlendFactor = first_te.m_DestinationBlendFactor;
        ro->m_SetBlendFactors = 1;
        ro->m_Material = material;
        memset(ro->m_Textures, 0, sizeof(ro->m_Textures));
        uint32_t curve_unit = dmRender::GetMaterialSamplerUnit(material, g_CurveTextureHash);
        uint32_t band_unit = dmRender::GetMaterialSamplerUnit(material, BAND_TEXTURE_HASH);
        if (band_unit != dmRender::INVALID_SAMPLER_UNIT && font_map->m_IsVector)
            ro->m_Textures[band_unit] = font_map->m_VectorBandTexture;
        uint32_t paint_unit = dmRender::GetMaterialSamplerUnit(material, PAINT_TEXTURE_HASH);
        if (paint_unit != dmRender::INVALID_SAMPLER_UNIT && font_map->m_IsVector)
            ro->m_Textures[paint_unit] = font_map->m_VectorPaintTexture;
        uint32_t bitmap_unit = dmRender::GetMaterialSamplerUnit(material, EFFECT_BITMAP_HASH);
        if (bitmap_unit != dmRender::INVALID_SAMPLER_UNIT && font_map->m_VectorBitmapEffects)
            ro->m_Textures[bitmap_unit] = font_map->m_VectorSdfTexture;
        uint32_t texture_unit = dmRender::GetMaterialSamplerUnit(material, g_TextureSamplerHash);
        if (curve_unit != dmRender::INVALID_SAMPLER_UNIT)
            ro->m_Textures[curve_unit] = font_map->m_Texture;
        else if (texture_unit != dmRender::INVALID_SAMPLER_UNIT)
            ro->m_Textures[texture_unit] = font_map->m_Texture;
        else
            ro->m_Textures[0] = font_map->m_Texture;
        const uint32_t effect_unit = GetMaterialSamplerUnit(material, FONT_EFFECTS_HASH);
        if (effect_unit != INVALID_SAMPLER_UNIT)
        {
            if (!font_map->m_EffectCache)
            {
                font_map->m_EffectCache = FontCreateEffectCache(font_map->m_GraphicsContext);
            }
            ro->m_Textures[effect_unit] = FontGetEffectTexture(font_map->m_EffectCache);
        }
        ro->m_VertexDeclaration = compact ? text_context.m_GlyphVertexDecl : text_context.m_VertexDecl;
        ro->m_StencilTestParams = first_te.m_StencilTestParams;
        ro->m_SetStencilTest = first_te.m_StencilTestParamsSet;

        Vector4 texture_size_recip(im_recip, ih_recip, cache_cell_width_ratio, cache_cell_height_ratio);
        Vector4 curve_texture_size(0.0f, 0.0f, 0.0f, 0.0f);
        Vector4 viewport(0.0f, 0.0f, 0.0f, 0.0f);

        dmGraphics::HContext gc = GetGraphicsContext(render_context);
        if (curve_unit != dmRender::INVALID_SAMPLER_UNIT && font_map->m_Texture)
        {
            dmGraphics::TextureInfo texture_info = dmGraphics::GetTextureInfo(gc, font_map->m_Texture);
            float width = (float)texture_info.m_Width;
            float height = (float)texture_info.m_Height;
            curve_texture_size = Vector4(width, height, 1.0f / width, 1.0f / height);
        }
        int32_t vp_x = 0;
        int32_t vp_y = 0;
        uint32_t vp_w = 0;
        uint32_t vp_h = 0;
        dmGraphics::GetViewport(gc, &vp_x, &vp_y, &vp_w, &vp_h);
        (void)vp_x;
        (void)vp_y;
        if (vp_w != 0 && vp_h != 0)
        {
            viewport = Vector4((float)vp_w, (float)vp_h, 1.0f / (float)vp_w, 1.0f / (float)vp_h);
        }

        dmRender::ClearNamedConstantBuffer(constants_buffer);
        dmRender::SetNamedConstants(constants_buffer, (HConstant*)first_te.m_RenderConstants, first_te.m_NumRenderConstants);
        dmRender::SetNamedConstant(constants_buffer, g_TextureSizeRecipHash, &texture_size_recip, 1);
        dmRender::SetNamedConstant(constants_buffer, g_ViewportHash, &viewport, 1);
        dmRender::SetNamedConstant(constants_buffer, g_CurveTextureSizeHash, &curve_texture_size, 1);

        ro->m_ConstantBuffer = constants_buffer;

        const bool calc_sdf_scale = font_map->m_IsSdf && vp_w && vp_h;
        const float sdf_half_w = calc_sdf_scale ? 0.5f * vp_w : 0.0f;
        const float sdf_half_h = calc_sdf_scale ? 0.5f * vp_h : 0.0f;

        // Job results for captured text are deferred until the end of the frame.
        // Live layouts and glyphs can change between draws.
        bool reusable = compact && (!font_map->m_OnGlyphCacheMiss || font_map->m_DeferGlyphs);
        if (reusable && ReuseGlyphVertices(text_context, buf, begin, end, render_context->m_ViewProj, sdf_half_w, sdf_half_h, ro))
        {
            ++text_context.m_RenderObjectIndex;
            AddToRender(render_context, ro);
            return;
        }

        uint8_t* dst = (uint8_t*)text_context.m_ClientBuffer + text_context.m_VertexBytes;
        for (uint32_t* i = begin; i != end; ++i)
        {
            TextEntry& te = text_context.m_TextEntries[buf[*i].m_UserData];
            const char* text = te.m_TextLayout ? "" : &text_context.m_TextBuffer[te.m_StringOffset];

            const float sdf_scale = calc_sdf_scale ? CalcSdfScale(render_context->m_ViewProj, sdf_half_w, sdf_half_h, te.m_Transform) : 0.0f;
            if (reusable)
            {
                reusable = (!te.m_TextLayout || te.m_TextLayout->m_IsFrozen) &&
                           (!font_map->m_OnGlyphCacheMiss || te.m_UsePreparedGlyphs);
                te.m_VertexBatch = reusable ? text_context.m_RenderObjectIndex : UINT32_MAX;
                te.m_BatchOffset = (uint32_t)(i - begin);
                te.m_LastInBatch = i + 1 == end;
                te.m_AtlasVersion = font_map->m_AtlasVersion;
                te.m_SdfScale = sdf_scale;
            }

            const uint32_t remaining = text_context.m_MaxVertexCount - text_context.m_VertexIndex;
            uint32_t num_vertices = compact
                ? CreateFontVertexData(font_map, text_context.m_Frame, text, te, sdf_scale, im_recip, ih_recip, (FontGlyphVertex*)dst, remaining)
                : CreateFontVertexData(font_map, text_context.m_Frame, text, te, sdf_scale, im_recip, ih_recip, dst, remaining);
            text_context.m_VertexIndex += num_vertices;
            dst += num_vertices * vertex_stride;
        }

        if (effect_unit != INVALID_SAMPLER_UNIT)
        {
            FontUploadEffects(font_map->m_EffectCache);
        }
        ro->m_VertexCount = text_context.m_VertexIndex - first_vertex;
        if (!ro->m_VertexCount && compact)
        {
            // An empty batch leaves its render object slot available to the next batch.
            for (uint32_t* i = begin; i != end; ++i)
            {
                text_context.m_TextEntries[buf[*i].m_UserData].m_VertexBatch = UINT32_MAX;
            }
        }

        if (ro->m_VertexCount > 0)
        {
            if (first_vertex == text_context.m_VerticesFlushed && first_vertex != 0)
            {
                // Advance only on the first new geometry of a pass. Reused batches
                // continue to draw from the buffer where they were first uploaded.
                AddRenderBuffer(render_context, text_context.m_VertexBuffer);
            }

            if (reusable)
            {
                text_context.m_VertexBuffer->m_PreserveContents = 1;
            }

            ro->m_VertexBuffer = (dmGraphics::HVertexBuffer)GetBuffer(render_context, text_context.m_VertexBuffer);

            // Start a new byte range when the stride changes. Consecutive batches
            // of the same format share a binding and draw at different vertex indices.
            ro->m_VertexBufferOffsets[0] = text_context.m_VertexBytes - text_context.m_VertexBytesFlushed;
            ro->m_VertexStart = 0;
            if (first_vertex != text_context.m_VerticesFlushed)
            {
                const RenderObject& previous = text_context.m_RenderObjects[text_context.m_RenderObjectIndex - 1];
                if (previous.m_VertexBuffer == ro->m_VertexBuffer && previous.m_VertexDeclaration == ro->m_VertexDeclaration)
                {
                    ro->m_VertexBufferOffsets[0] = previous.m_VertexBufferOffsets[0];
                    ro->m_VertexStart = previous.m_VertexStart + previous.m_VertexCount;
                }
            }

            text_context.m_VertexBytes += ro->m_VertexCount * vertex_stride;
            ++text_context.m_RenderObjectIndex;
            dmRender::AddToRender(render_context, ro);
        }
    }

    static void FontRenderListDispatch(dmRender::RenderListDispatchParams const &params)
    {
        HRenderContext render_context = (HRenderContext)params.m_UserData;
        TextContext& text_context = render_context->m_TextContext;

        switch (params.m_Operation)
        {
            case dmRender::RENDER_LIST_OPERATION_BEGIN:
            {
                // Vector glyphs are generated synchronously while making vertices.
                // Apply pending growth and overflow resets before any batch captures texture handles.
                HFontMap previous = 0;
                for (uint32_t i = 0; i < text_context.m_TextEntries.Size(); ++i)
                {
                    HFontMap font_map = text_context.m_TextEntries[i].m_FontMap;
                    if (font_map == previous)
                    {
                        continue;
                    }

                    previous = font_map;
                    if (GetFontMapIsVector(font_map))
                    {
                        PrepareVectorCache(font_map, text_context.m_Frame);
                    }
                }

                break;
            }
            case dmRender::RENDER_LIST_OPERATION_END:
            {
                // A selected text batch can produce no glyph vertices.
                if (text_context.m_VerticesFlushed != text_context.m_VertexIndex)
                {
                    const uint32_t num_vertices = text_context.m_VertexIndex - text_context.m_VerticesFlushed;
                    const uint32_t byte_count = text_context.m_VertexBytes - text_context.m_VertexBytesFlushed;
                    uint8_t* vertices = (uint8_t*)text_context.m_ClientBuffer + text_context.m_VertexBytesFlushed;
                    SetBufferData(render_context, text_context.m_VertexBuffer, byte_count, vertices, dmGraphics::BUFFER_USAGE_STREAM_DRAW);
                    text_context.m_VerticesFlushed = text_context.m_VertexIndex;
                    text_context.m_VertexBytesFlushed = text_context.m_VertexBytes;

                    DM_PROPERTY_ADD_U32(rmtp_FontCharacterCount, num_vertices / 6);
                    DM_PROPERTY_ADD_U32(rmtp_FontVertexSize, byte_count);
                }
                break;
            }
            case dmRender::RENDER_LIST_OPERATION_BATCH:
            {
                SortRenderListBatchByUserData(params);
                CreateFontRenderBatch(render_context, params.m_Buf, params.m_Begin, params.m_End);
                break;
            }
            default:
            {
                break;
            }
        }
    }

    void FlushTexts(HRenderContext render_context, uint32_t major_order, bool final)
    {
        FlushTexts(render_context, major_order, final, RENDERLIST_INVALID_DISPATCH);
    }

    void FlushTexts(HRenderContext render_context, uint32_t major_order, bool final, HRenderListDispatch reserved)
    {
        DM_PROFILE("FlushTexts");

        TextContext& text_context = render_context->m_TextContext;
        if (final)
        {
            RestoreDeferredTexts(text_context);
        }

        if (text_context.m_TextEntries.Size() > 0)
        {
            // This function is called for both game object text (labels) and gui
            // Once the sprites are done rendering, it is ok to reuse/reset the state
            // and the gui can start rendering its text
            // See also ClearRenderObjects() in render.cpp for clearing the text entries
            if (text_context.m_Frame != text_context.m_PreviousFrame)
            {
                TrimBuffer(render_context, text_context.m_VertexBuffer);
                RewindBuffer(render_context, text_context.m_VertexBuffer);
                text_context.m_PreviousFrame = text_context.m_Frame;
                text_context.m_RenderObjectIndex = 0;
                text_context.m_VertexIndex = 0;
                text_context.m_VerticesFlushed = 0;
                text_context.m_VertexBytes = 0;
                text_context.m_VertexBytesFlushed = 0;
                text_context.m_TextEntriesFlushed = 0;
            }

            uint32_t count = text_context.m_TextEntries.Size() - text_context.m_TextEntriesFlushed;

            if (count > 0)
            {
                if (text_context.m_RenderDispatch == 0)
                    text_context.m_RenderDispatch = RegisterRenderListDispatch(render_context, FontRenderListDispatch, 0, render_context);

                for( uint32_t i = 0; i < count; ++i )
                {
                    uint32_t   index = text_context.m_TextEntriesFlushed + i;
                    TextEntry& te = text_context.m_TextEntries[index];
                    if (index == text_context.m_RenderItems.Size())
                    {
                        if (text_context.m_RenderItems.Full())
                            text_context.m_RenderItems.OffsetCapacity(32);
                        text_context.m_RenderItems.Push(NewRenderItem(render_context, text_context.m_RenderDispatch, index));
                    }
                    HRenderItem item = text_context.m_RenderItems[index];
                    SetWorldTransform(render_context, item, te.m_Transform);
                    SetBoundingSphere(render_context, item, te.m_FrustumCullingCenter, sqrtf(te.m_FrustumCullingRadiusSq));
                    SetMaterial(render_context, item, te.m_Material);
                    SetOrder(render_context, item, (RenderOrder)major_order, te.m_RenderOrder);
                    SetBatchKey(render_context, item, te.m_BatchKey);
                    Enable(render_context, item, true);
                }
                text_context.m_ActiveRenderItemCount = text_context.m_TextEntries.Size();
                SubmitRenderListDispatchWithOrder(render_context, text_context.m_RenderDispatch, reserved, false);
            }
        }

        // Always update after flushing
        text_context.m_TextEntriesFlushed = text_context.m_TextEntries.Size();
    }

} // namespace dmRender
