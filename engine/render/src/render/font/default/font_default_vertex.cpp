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

#include <float.h>
#include <assert.h>                        // for assert
#include <stdint.h>                         // for uint32_t
#include <string.h>                         // for memset
#include <dlib/log.h>                       // for dmLog*
#include <dlib/math.h>                      // for dmMath::Max
#include <dlib/profile.h>                   // for DM_PROFILE, DM_PROPERTY_*
#include <dlib/vmath.h>                     // for Vector4

#include <graphics/graphics.h>              // for AddVertexStream etc
#include <graphics/graphics_util.h>         // for UnpackRGBA

#include "render/render_private.h"          // for TextEntry
#include "render/font/fontmap.h"
#include "render/font/fontmap_private.h"
#include "render/font/font_renderer_private.h"
#include "render/font/default/font_default_vertex.h"

#include <dmsdk/font/text_layout.h>
#include <font/text_layout.h>
#include <font_render.h>
#include <font/render/layout_vertex.h>
#include <font/render/text_arc.h>

namespace dmRender
{

static const dmhash_t FONT_EFFECTS_HASH = dmHashString64("font_effects");
typedef FontDefaultVertex GlyphVertex;

struct VectorEffectContext
{
    HFontMap m_FontMap;
    uint32_t m_Frame;
};

static uint32_t ResolveVectorEffect(void* context, const FontEffectRecord& record)
{
    VectorEffectContext* effect_context = (VectorEffectContext*)context;
    return FontCacheEffect(effect_context->m_FontMap->m_EffectCache, record, effect_context->m_Frame);
}

dmGraphics::HVertexDeclaration CreateFontVertexDeclaration(dmGraphics::HContext context)
{
    dmGraphics::HVertexStreamDeclaration stream_declaration = dmGraphics::NewVertexStreamDeclaration(context);
    dmGraphics::AddVertexStream(stream_declaration, "position", 4, dmGraphics::TYPE_FLOAT, false);
    dmGraphics::AddVertexStream(stream_declaration, "texcoord", 4, dmGraphics::TYPE_FLOAT, false);
    dmGraphics::AddVertexStream(stream_declaration, "effect_params", 4, dmGraphics::TYPE_FLOAT, false);
    dmGraphics::AddVertexStream(stream_declaration, "color", 4, dmGraphics::TYPE_UNSIGNED_BYTE, true);
    dmGraphics::AddVertexStream(stream_declaration, "texcoord0", 2, dmGraphics::TYPE_FLOAT, false);
    dmGraphics::AddVertexStream(stream_declaration, "face_color", 4, dmGraphics::TYPE_FLOAT, true);
    dmGraphics::AddVertexStream(stream_declaration, "outline_color", 4, dmGraphics::TYPE_FLOAT, true);
    dmGraphics::AddVertexStream(stream_declaration, "shadow_color", 4, dmGraphics::TYPE_FLOAT, true);
    dmGraphics::AddVertexStream(stream_declaration, "sdf_params", 4, dmGraphics::TYPE_FLOAT, false);
    dmGraphics::AddVertexStream(stream_declaration, "layer_mask", 3, dmGraphics::TYPE_FLOAT, false);
    dmGraphics::AddVertexStream(stream_declaration, "effect", 4, dmGraphics::TYPE_FLOAT, false);

    dmGraphics::HVertexDeclaration decl = dmGraphics::NewVertexDeclaration(context, stream_declaration, sizeof(GlyphVertex));

    dmGraphics::DeleteVertexStreamDeclaration(stream_declaration);

    return decl;
}

static void ClearGlyphVertex(GlyphVertex& vertex)
{
    memset(&vertex, 0, sizeof(vertex));
}

static void ExpandFontGlyphVertices(FontGlyphVertex* compact_vertices, uint32_t vertex_count, GlyphVertex* vertices)
{
    // GlyphVertex is wider than FontGlyphVertex. Expanding from back to front
    // keeps each unread compact record intact while reusing the output buffer.
    for (uint32_t i = vertex_count; i > 0; --i)
    {
        const uint32_t vertex_index = i - 1;
        const FontGlyphVertex compact = compact_vertices[vertex_index];
        GlyphVertex& vertex = vertices[vertex_index];
        ClearGlyphVertex(vertex);

        memcpy(vertex.m_Position, compact.m_Position, sizeof(compact.m_Position));
        vertex.m_Position[3] = 1.0f;
        vertex.m_UV[0] = FontUnpackGlyphUV(compact.m_UV[0]);
        vertex.m_UV[1] = FontUnpackGlyphUV(compact.m_UV[1]);

        const float recip_255 = 1.0f / 255.0f;
        for (uint32_t component = 0; component < 4; ++component)
        {
            vertex.m_FaceColor[component] = compact.m_FaceColor[component] * recip_255;
            vertex.m_OutlineColor[component] = compact.m_OutlineColor[component] * recip_255;
            vertex.m_ShadowColor[component] = compact.m_ShadowColor[component] * recip_255;
        }

        memcpy(vertex.m_SdfParams, compact.m_SdfParams, sizeof(compact.m_SdfParams));
        memcpy(vertex.m_LayerMasks, compact.m_LayerMasks, sizeof(compact.m_LayerMasks));
        memcpy(vertex.m_Effect, compact.m_Effect, sizeof(compact.m_Effect));
    }
}

static uint8_t ToUNorm8(float v)
{
    v = dmMath::Max(0.0f, dmMath::Min(1.0f, v));
    return (uint8_t)(v * 255.0f + 0.5f);
}

static void SetVectorColor(GlyphVertex& vertex, const Vector4& color)
{
    vertex.m_VectorColor[0] = ToUNorm8(color.getX());
    vertex.m_VectorColor[1] = ToUNorm8(color.getY());
    vertex.m_VectorColor[2] = ToUNorm8(color.getZ());
    vertex.m_VectorColor[3] = ToUNorm8(color.getW());
}

struct VectorGlyphPadding
{
    float m_X;
    float m_Y;
};

// Maximum change of a projected line equation over a one-pixel offset in either axis.
static float PixelExtent(const Vector3& line)
{
    return fabsf(line.getX()) + fabsf(line.getY());
}

static VectorGlyphPadding GetVectorGlyphPadding(const Matrix4& clip, float half_width, float half_height,
                                                float x, float y, float width, float height)
{
    // Map the glyph plane into homogeneous framebuffer coordinates (X, Y, W).
    const Vector4 p = clip.getCol3() + clip.getCol0() * x + clip.getCol1() * y;
    const Vector3 origin(p.getX() * half_width, p.getY() * half_height, p.getW());
    const Vector3 dx(clip.getCol0().getX() * half_width, clip.getCol0().getY() * half_height, clip.getCol0().getW());
    const Vector3 dy(clip.getCol1().getX() * half_width, clip.getCol1().getY() * half_height, clip.getCol1().getW());

    // These are the rows of the inverse projection before dividing by its determinant.
    const Vector3 left = cross(dy, origin);
    const Vector3 bottom = cross(origin, dx);
    const Vector3 divisor = cross(dx, dy);
    const float det = fabsf(dot(divisor, origin));
    VectorGlyphPadding padding = {};
    if (det > 0.0f)
    {
        // Slug's coverage ramp extends half a pixel and MSAA samples can lie
        // another half pixel out. Use the largest |W| of the four corners
        // and account for the change in the inverse denominator over a pixel.
        const float dw = dx.getZ() * width;
        const float dh = dy.getZ() * height;
        const float max_w = fabsf(p.getW() + (dw + dh) * 0.5f) + (fabsf(dw) + fabsf(dh)) * 0.5f;
        const float denominator = det - max_w * PixelExtent(divisor);
        // If the pixel crosses the projection horizon, use the local derivative.
        const float scale = max_w / (denominator > 0.0f ? denominator : det);
        // The opposite edges are at x = width and y = height in this local frame.
        padding.m_X = dmMath::Max(PixelExtent(left), PixelExtent(left - divisor * width)) * scale;
        padding.m_Y = dmMath::Max(PixelExtent(bottom), PixelExtent(bottom - divisor * height)) * scale;
    }

    return padding;
}

// Legacy gradients interpolate the four packed colors on two triangles. Their
// shared diagonal runs from top left to bottom right through the glyph center.
static void ExtendVectorCornerColors(GlyphVertex* vertices, float margin)
{
    for (uint32_t channel = 0; channel < 4; ++channel)
    {
        const int diagonal = vertices[1].m_VectorColor[channel] + vertices[2].m_VectorColor[channel];
        for (uint32_t i = 0; i < 6; ++i)
        {
            // Vector faces can reuse the bitmap outline stream for signed
            // corrections. The face stream holds the glyph's band count.
            vertices[i].m_OutlineColor[channel] = (2 * vertices[i].m_VectorColor[channel] - diagonal) * (margin / 255.0f);
        }
    }
}

// The caller clears the planned vertex range, including missing glyphs.
static void OutputGlyphVector(uint32_t vertexindex,
                              const dmVMath::Matrix4& transform,
                              float x,
                              float y,
                              float width,
                              float placement_width,
                              float placement_left_bearing,
                              float ascent,
                              float descent,
                              float curve_start,
                              float curve_count,
                              const float* banding,
                              uint32_t band_count,
                              float u_min,
                              float v_min,
                              float u_max,
                              float v_max,
                              bool bitmap_effect,
                              float sdf_outline,
                              float offset_x,
                              float offset_y,
                              float layer_mode,
                              const Vector4& color,
                              const uint32_t* face_colors,
                              GlyphVertex* vertices)
{
    GlyphVertex& v1 = vertices[vertexindex];
    GlyphVertex& v2 = vertices[vertexindex + 1];
    GlyphVertex& v3 = vertices[vertexindex + 2];
    GlyphVertex& v4 = vertices[vertexindex + 3];
    GlyphVertex& v5 = vertices[vertexindex + 4];
    GlyphVertex& v6 = vertices[vertexindex + 5];

    float size_diff = width - placement_width;
    float quad_left = x - size_diff * 0.5f + placement_left_bearing + offset_x;
    float quad_bottom = y - descent + offset_y;
    float height = dmMath::Max(0.0001f, ascent + descent);

    (Vector4&)v1.m_Position = transform * Vector4(quad_left, quad_bottom, 0.0f, 1.0f);
    (Vector4&)v2.m_Position = transform * Vector4(quad_left, quad_bottom + height, 0.0f, 1.0f);
    (Vector4&)v3.m_Position = transform * Vector4(quad_left + width, quad_bottom, 0.0f, 1.0f);
    (Vector4&)v6.m_Position = transform * Vector4(quad_left + width, quad_bottom + height, 0.0f, 1.0f);

    #define SET_VECTOR_VERTEX(v, u, vv) \
        v.m_Position[3] = v.m_Position[2]; \
        v.m_VectorTexcoord[0] = u; \
        v.m_VectorTexcoord[1] = vv; \
        v.m_VectorTexcoord[2] = curve_count; \
        v.m_VectorTexcoord[3] = layer_mode; \
        v.m_FaceColor[0] = (float)band_count; \
        if (bitmap_effect) \
        { \
            v.m_VectorEffectParams[0] = sdf_outline; \
        } \
        else \
        { \
            memcpy(v.m_VectorEffectParams, banding, sizeof(v.m_VectorEffectParams)); \
            v.m_Position[2] = curve_start; \
        }

    // Bitmap rows run downwards. Vector quad coordinates run upwards.
    const float bottom = bitmap_effect ? v_max : v_min;
    const float top = bitmap_effect ? v_min : v_max;
    SET_VECTOR_VERTEX(v1, u_min, bottom)
    SET_VECTOR_VERTEX(v2, u_min, top)
    SET_VECTOR_VERTEX(v3, u_max, bottom)
    SET_VECTOR_VERTEX(v6, u_max, top)

    if (face_colors)
    {
        memcpy(v1.m_VectorColor, &face_colors[0], sizeof(uint32_t));
        memcpy(v2.m_VectorColor, &face_colors[2], sizeof(uint32_t));
        memcpy(v3.m_VectorColor, &face_colors[1], sizeof(uint32_t));
        memcpy(v6.m_VectorColor, &face_colors[3], sizeof(uint32_t));
    }
    else
    {
        SetVectorColor(v1, color);
        memcpy(v2.m_VectorColor, v1.m_VectorColor, sizeof(v1.m_VectorColor));
        memcpy(v3.m_VectorColor, v1.m_VectorColor, sizeof(v1.m_VectorColor));
        memcpy(v6.m_VectorColor, v1.m_VectorColor, sizeof(v1.m_VectorColor));
    }

    #undef SET_VECTOR_VERTEX

    v4 = v3;
    v5 = v2;
}

static void ApplyVectorSpatialGradient(const FontLayoutVertexConfig& config, const TextLine& line, const TextGlyph& glyph, const TextGradientBounds& bounds, const TextGradientBounds& quad, FontSpatialGradientCache* cache, GlyphVertex* vertices)
{
    if (config.m_Layout->m_Effects.Empty())
        return;
    // Slug uses clockwise quads; the shared gradient path uses bitmap/SDF vertex order.
    static const uint32_t source_order[6] = { 0, 2, 1, 1, 2, 5 };
    FontGlyphVertex       color_vertices[6] = {};
    for (uint32_t v = 0; v < 6; ++v)
        memcpy(color_vertices[source_order[v]].m_FaceColor, vertices[v].m_VectorColor, 4);
    FontVertexLayerParams layers = {};
    layers.m_FaceVertices = color_vertices;
    FontApplySpatialGradient(config, line, glyph, bounds, quad, cache, layers);
    for (uint32_t v = 0; v < 6; ++v)
    {
        const FontGlyphVertex& source = color_vertices[source_order[v]];
        memcpy(vertices[v].m_VectorColor, source.m_FaceColor, 4);
        memcpy(vertices[v].m_Effect, source.m_Effect, sizeof(source.m_Effect));
    }
}

struct VectorGlyphMetricsContext
{
    HFontMap m_FontMap;
    bool     m_ColorEnabled;
};

static bool ResolveVectorGlyphMetrics(void* context, const TextGlyph& text_glyph, FontLayoutCachedGlyph* output)
{
    VectorGlyphMetricsContext* metrics_context = (VectorGlyphMetricsContext*)context;
    uint32_t  resolved_glyph_index;
    FontGlyph* glyph;
    output->m_Glyph = 0;
    output->m_CellX = 0;
    output->m_CellY = 0;
    return ResolveVectorGlyphOutput(metrics_context->m_FontMap, text_glyph.m_Font, text_glyph.m_GlyphIndex, metrics_context->m_ColorEnabled, &resolved_glyph_index, &glyph);
}

static uint32_t CreateFontVectorVertexData(HFontMap font_map,
                                           uint32_t frame,
                                           TextLayout* layout,
                                           const TextEntry& te,
                                           GlyphVertex* vertices,
                                           uint32_t num_vertices)
{
    if (num_vertices < 6)
        return 0;

    TextLayoutRefreshObjectStyles(layout);
    const Vector4 face_color = dmGraphics::UnpackRGBA(te.m_FaceColor);
    const float reference_size = GetFontMapSize(font_map);
    const float font_size = te.m_FontSize > 0.0f ? te.m_FontSize : reference_size;
    const float base_scale = reference_size > 0.0f ? font_size / reference_size : 1.0f;
    const uint8_t render_layer_mask = font_map->m_LayerMask;

    VectorEffectContext    effect_context = { font_map, frame };
    FontLayoutVertexConfig config = {};
    if (te.m_Material && GetMaterialSamplerUnit(te.m_Material, FONT_EFFECTS_HASH) != INVALID_SAMPLER_UNIT)
    {
        if (!font_map->m_EffectCache)
        {
            font_map->m_EffectCache = FontCreateEffectCache(font_map->m_GraphicsContext);
        }
        config.m_ResolveEffect = ResolveVectorEffect;
        config.m_ResolveEffectContext = &effect_context;
    }
    config.m_Layout = layout;
    config.m_GlyphScale = base_scale;
    config.m_OutlineColor = dmGraphics::UnpackRGBA(te.m_OutlineColor);
    config.m_ShadowColor = dmGraphics::UnpackRGBA(te.m_ShadowColor);
    config.m_OutlineColor.setW(te.m_OutlineAlpha);
    config.m_ShadowColor.setW(te.m_ShadowAlpha);
    for (uint32_t i = 0; i < 4; ++i)
        config.m_FaceColor[i] = face_color[i];
    config.m_SdfEdge = 0.75f;
    config.m_SdfOutline = font_map->m_SdfOutline;
    config.m_SdfShadow = font_map->m_SdfShadow;
    config.m_SdfSpread = font_map->m_SdfSpread;
    config.m_OutlineWidth = font_map->m_OutlineWidth;
    config.m_ShadowX = font_map->m_ShadowX;
    config.m_ShadowY = font_map->m_ShadowY;
    config.m_ShadowBlur = font_map->m_ShadowBlur;
    config.m_BaseShadowAlpha = font_map->m_ShadowAlpha;
    config.m_BaseLayerMask = font_map->m_LayerMask;
    config.m_IsSdf = true;
    config.m_ScaleShadowOffsets = true;
    config.m_MaxVertexCount = num_vertices;
    config.m_FaceOnly = render_layer_mask == FACE;
    config.m_RenderDecorations = true;
    config.m_Transform = te.m_Transform;
    config.m_Width = te.m_Width;
    config.m_Height = te.m_Height;
    config.m_Curve = te.m_Curve;
    config.m_ArcRadius = te.m_ArcRadius;
    config.m_ArcAngle = te.m_ArcAngle;
    config.m_Align = te.m_Align;
    config.m_VerticalAlign = te.m_VAlign;
    config.m_MonospacePadding = font_map->m_IsMonospaced ? font_map->m_Padding : 0.0f;

    const HMaterial material = te.m_Material ? te.m_Material : font_map->m_Material;
    const bool      color_enabled = GetMaterialSamplerUnit(material, dmHashString64("paint_texture")) != INVALID_SAMPLER_UNIT;
    VectorGlyphMetricsContext glyph_metrics_context = { font_map, color_enabled };
    config.m_ResolveGlyph = ResolveVectorGlyphMetrics;
    config.m_ResolveGlyphContext = &glyph_metrics_context;
    config.m_ResolveGlyphsForMetrics = true;

    FontLayoutVertexMetrics metrics;
    if (!FontGetLayoutVertexMetrics(config, &metrics))
    {
        return 0;
    }

    if (metrics.m_Truncated)
    {
        dmLogWarning("Character buffer exceeded (size: %u), increase the \"graphics.max_characters\" property in your game.project file.", num_vertices / 6);
    }

    if (color_enabled)
    {
        PrepareVectorPaintGlyphs(font_map, layout, frame, metrics.m_GlyphQuadCount);
    }

    // Layer offsets come from the bounded shared plan, including span effects.
    // Missing glyphs leave transparent quads.
    memset(vertices, 0, metrics.m_VertexCount * sizeof(*vertices));
    uint32_t shadow_vertexindex = 0;
    uint32_t outline_vertexindex = metrics.m_ShadowQuadCount * 6;
    uint32_t face_vertexindex = (metrics.m_ShadowQuadCount + metrics.m_OutlineQuadCount) * 6;
    uint32_t glyph_slot = 0;
    TextGlyph* glyphs = TextLayoutGetGlyphs(layout);
    TextLine* lines = TextLayoutGetLines(layout);
    TextParagraph* paragraphs = TextLayoutGetParagraphs(layout);
    float layout_width, layout_height;
    TextLayoutGetBounds(layout, &layout_width, &layout_height);
    const float layout_y = OffsetLayoutY(te.m_VAlign, te.m_Height, layout_height);
    FontTextArc              arc;
    const bool               use_arc = !te.m_Curve && FontPrepareTextArc(layout, te.m_Width, te.m_Height, te.m_Align, te.m_VAlign, config.m_MonospacePadding, te.m_ArcRadius, te.m_ArcAngle, &arc);
    const uint32_t line_count = TextLayoutGetLineCount(layout);
    FontSpatialGradientCache spatial_cache = {};
    FontPrepareSpatialGradientBounds(config);
    float sdf_atlas_width = 0.0f;
    float sdf_atlas_height = 0.0f;

    int32_t viewport_x, viewport_y;
    uint32_t viewport_width, viewport_height;
    dmGraphics::GetViewport(font_map->m_GraphicsContext, &viewport_x, &viewport_y, &viewport_width, &viewport_height);
    const float half_width = 0.5f * viewport_width;
    const float half_height = 0.5f * viewport_height;
    const Matrix4& view_proj = GetViewProjectionMatrix(GetMaterialRenderContext(material));
    Matrix4 clip = view_proj * te.m_Transform;
    VectorGlyphPadding padding = GetVectorGlyphPadding(clip, half_width, half_height, 0, 0, 0, 0);

    for (uint32_t i = 0; i < line_count; ++i)
    {
        const TextLine& line = lines[i];
        if (line.m_Length == 0)
            continue;
        const float first_x = TextLayoutGetLineOriginX(layout, i);
        const float first_y = glyphs[line.m_Index].m_Y;
        uint32_t align = te.m_Align;
        if (paragraphs[line.m_ParagraphIndex].m_Direction == TEXT_DIRECTION_RTL && align != TEXT_ALIGN_CENTER)
            align = align == TEXT_ALIGN_LEFT ? TEXT_ALIGN_RIGHT : TEXT_ALIGN_LEFT;
        const float line_start_x = OffsetX(align, te.m_Width) - OffsetX(align, line.m_Width) - (font_map->m_IsMonospaced ? font_map->m_Padding * 0.5f : 0.0f);
        const float line_start_y = layout_y + line.m_Baseline;
        uint32_t    cluster_end = line.m_Index;
        Matrix4     cluster_transform = te.m_Transform;

        for (uint32_t gi = line.m_Index; gi < line.m_Index + line.m_Length; ++gi)
        {
            TextGlyph* g = &glyphs[gi];
            if ((te.m_Curve || use_arc) && gi >= cluster_end)
            {
                const float pivot = FontGetTextClusterPivot(glyphs, &line, gi, line_start_x, first_x, &cluster_end);
                if (te.m_Curve)
                {
                    cluster_transform = FontTextCurveGetTransform(te.m_Curve, pivot, layout_y + lines[0].m_Baseline);
                }
                else
                {
                    FontGetTextArcTransform(&arc, pivot, line_start_y, (float*)&cluster_transform);
                }
                cluster_transform = te.m_Transform * cluster_transform;
                clip = view_proj * cluster_transform;
                padding = GetVectorGlyphPadding(clip, half_width, half_height, 0, 0, 0, 0);
            }
            if (!TextLayoutIsDrawable(*g))
            {
                continue;
            }

            uint32_t glyph_index = g->m_GlyphIndex;
            HFont font = g->m_Font;
            FontGlyph* glyph = 0;
            if (!ResolveVectorGlyphOutput(font_map, font, glyph_index, color_enabled, &glyph_index, &glyph))
            {
                continue;
            }

            if (glyph_slot == metrics.m_GlyphQuadCount)
            {
                continue;
            }

            TextGlyphRenderData render_data;
            TextLayoutGetGlyphRenderData(layout, *g, config.m_FaceColor, &render_data, true);
            // The cached curves and effects use the font's reference size.
            const float font_scale = base_scale * g->m_RenderScale;
            FontGlyphLayerRenderData layer_data;
            FontResolveGlyphLayerRenderData(config, *g, render_data, &layer_data);
            const bool emit_face = (render_layer_mask & FACE) != 0;
            const bool emit_outline = (render_layer_mask & layer_data.m_LayerMask & OUTLINE) != 0;
            const bool emit_shadow = (render_layer_mask & layer_data.m_LayerMask & SHADOW) != 0;
            const Vector4 outline_color = dmGraphics::UnpackRGBA(layer_data.m_OutlineColor);
            const Vector4 shadow_color = dmGraphics::UnpackRGBA(layer_data.m_ShadowColor);
            const float x = line_start_x + g->m_X - first_x + render_data.m_OffsetX;
            const float y = line_start_y + g->m_Y - first_y + render_data.m_OffsetY;
            const uint32_t glyph_shadow_vertexindex = shadow_vertexindex;
            const uint32_t glyph_outline_vertexindex = outline_vertexindex;
            const uint32_t glyph_face_vertexindex = face_vertexindex;
            shadow_vertexindex += (layer_data.m_LayerMask & SHADOW) != 0 ? 6 : 0;
            outline_vertexindex += (layer_data.m_LayerMask & OUTLINE) != 0 ? 6 : 0;
            face_vertexindex += 6;
            ++glyph_slot;

            const FontVectorPaintGlyph* paint = color_enabled ? GetVectorPaintGlyph(font_map, g->m_Font, g->m_GlyphIndex) : 0;
            if (paint)
            {
                if (!emit_face)
                    continue;
                float scale = FontGetScaleFromSize(g->m_Font, reference_size) * font_scale;
                float view_scale = dmMath::Max(length(cluster_transform.getCol0().getXYZ()), length(cluster_transform.getCol1().getXYZ()));
                FontVectorPaintVertex packed[6];
                FontVectorPaintPackGlyph(*paint, scale, scale * dmMath::Max(view_scale, 0.0001f), x, y, cluster_transform, Vector4(-FLT_MAX, -FLT_MAX, FLT_MAX, FLT_MAX), render_data.m_FaceColors, packed);
                for (uint32_t v = 0; v < 6; ++v)
                {
                    const FontVectorPaintVertex& src = packed[v];
                    GlyphVertex&                 dst = vertices[glyph_face_vertexindex + v];
                    (Vector4&)dst.m_Position = src.m_Position;
                    dst.m_Position[3] = src.m_Position.getZ();
                    dst.m_Position[2] = 0;
                    dst.m_VectorTexcoord[2] = 1;
                    dst.m_VectorTexcoord[3] = 4; // COLR paint; mode 3 is reserved for decorations.
                    SetVectorColor(dst, src.m_Color);
                    // Reuse streams occupied only by bitmap/SDF fonts.
                    memcpy(dst.m_UV, src.m_FontPosition, sizeof(dst.m_UV));
                    dst.m_FaceColor[2] = src.m_Paint;
                }
                const float              origin_x = x - render_data.m_OffsetX;
                const float              origin_y = y - render_data.m_OffsetY;
                const TextGradientBounds bounds = { origin_x + paint->m_Bounds.getX() * scale, origin_y + paint->m_Bounds.getY() * scale, origin_x + paint->m_Bounds.getZ() * scale, origin_y + paint->m_Bounds.getW() * scale };
                const TextGradientBounds quad = { origin_x + packed[0].m_FontPosition[0] * scale, origin_y + packed[0].m_FontPosition[1] * scale, origin_x + packed[5].m_FontPosition[0] * scale, origin_y + packed[5].m_FontPosition[1] * scale };
                ApplyVectorSpatialGradient(config, line, *g, bounds, quad, &spatial_cache, vertices + glyph_face_vertexindex);
                continue;
            }

            CacheGlyph* cache_glyph = 0;
            if (glyph &&
                (glyph->m_Outline.m_CommandCount > 0 || glyph->m_Vector.m_CurveCount > 0))
            {
                uint64_t glyph_key = dmRender::MakeGlyphIndexKey(font, glyph_index);
                if (!IsInCache(font_map, glyph_key))
                {
                    AddGlyphToCache(font_map, frame, glyph_key, glyph, 0);
                }
                cache_glyph = GetFromCache(font_map, glyph_key, frame);
            }

            if (!cache_glyph || !glyph)
                continue;

            float glyph_width = dmMath::Max(0.0001f, glyph->m_Outline.m_Width * font_scale);
            // Baked banks add an atlas border around the generated glyph.
            // It belongs to neither the glyph's geometry nor its sampled area.
            const float bitmap_border = FontGetType(font) == FONT_TYPE_GLYPH_BANK ? font_map->m_CacheCellPadding : 0.0f;
            float sdf_width = glyph->m_Bitmap.m_Width > 0 ? (glyph->m_Bitmap.m_Width - 2.0f * bitmap_border) * font_scale : glyph_width;
            float sdf_left_bearing = glyph->m_LeftBearing * font_scale;
            float sdf_ascent = glyph->m_Ascent * font_scale;
            float sdf_descent = glyph->m_Descent * font_scale;
            // SDF outlines and bitmap shadows share the vector material.
            const bool use_sdf_effect = cache_glyph->m_VectorSdfCached && (emit_shadow || emit_outline);
            float sdf_u0 = 0.0f;
            float sdf_v0 = 0.0f;
            float sdf_u1 = 0.0f;
            float sdf_v1 = 0.0f;
            if (use_sdf_effect)
            {
                if (sdf_atlas_width == 0.0f)
                {
                    // Cache growth is applied before vertex generation, so these dimensions
                    // stay fixed for this text. Face-only text never needs the effect atlas.
                    dmGraphics::TextureInfo texture_info = dmGraphics::GetTextureInfo(font_map->m_GraphicsContext, font_map->m_VectorSdfTexture);
                    sdf_atlas_width = (float)texture_info.m_Width;
                    sdf_atlas_height = (float)texture_info.m_Height;
                }
                // Use texel edges: pixel centers then map to texel centers
                // without stretching the generated field by a texel.
                sdf_u0 = (cache_glyph->m_X + bitmap_border) / sdf_atlas_width;
                sdf_v0 = (cache_glyph->m_Y + bitmap_border) / sdf_atlas_height;
                sdf_u1 = (cache_glyph->m_X + glyph->m_Bitmap.m_Width - bitmap_border) / sdf_atlas_width;
                sdf_v1 = (cache_glyph->m_Y + glyph->m_Bitmap.m_Height - bitmap_border) / sdf_atlas_height;
            }
            if (emit_shadow && cache_glyph->m_VectorSdfCached)
            {
                OutputGlyphVector(glyph_shadow_vertexindex,
                                  cluster_transform,
                                  x,
                                  y,
                                  sdf_width,
                                  sdf_width,
                                  sdf_left_bearing,
                                  sdf_ascent,
                                  sdf_descent,
                                  cache_glyph->m_VectorCurveTexel,
                                  cache_glyph->m_VectorCurveCount,
                                  cache_glyph->m_VectorBanding,
                                  font_map->m_VectorFontBands,
                                  sdf_u0,
                                  sdf_v0,
                                  sdf_u1,
                                  sdf_v1,
                                  true,
                                  layer_data.m_SdfOutline,
                                  layer_data.m_ShadowX,
                                  layer_data.m_ShadowY,
                                  2.0f,
                                  shadow_color,
                                  0,
                                  vertices);
            }

            if (emit_outline && cache_glyph->m_VectorSdfCached)
            {
                // Use the complete atlas entry, including padding for the outline threshold.
                OutputGlyphVector(glyph_outline_vertexindex,
                                  cluster_transform,
                                  x,
                                  y,
                                  sdf_width,
                                  sdf_width,
                                  sdf_left_bearing,
                                  sdf_ascent,
                                  sdf_descent,
                                  cache_glyph->m_VectorCurveTexel,
                                  cache_glyph->m_VectorCurveCount,
                                  cache_glyph->m_VectorBanding,
                                  font_map->m_VectorFontBands,
                                  sdf_u0,
                                  sdf_v0,
                                  sdf_u1,
                                  sdf_v1,
                                  true,
                                  layer_data.m_SdfOutline,
                                  0.0f,
                                  0.0f,
                                  1.0f,
                                  outline_color,
                                  0,
                                  vertices);
            }

            if (emit_face)
            {
                const float ascent = glyph->m_Outline.m_Ascent * font_scale;
                const float descent = glyph->m_Outline.m_Descent * font_scale;
                const float bearing = glyph->m_Outline.m_LeftBearing * font_scale;
                if (clip.getCol0().getW() != 0.0f || clip.getCol1().getW() != 0.0f)
                {
                    padding = GetVectorGlyphPadding(clip, half_width, half_height, x + bearing, y - descent, glyph_width, ascent + descent);
                }

                uint32_t colors[4];
                FontPackGlyphFaceColors(render_data.m_FaceColors, colors);
                const bool varies_x = colors[0] != colors[1] || colors[2] != colors[3];
                const bool varies_y = colors[0] != colors[2] || colors[1] != colors[3];
                VectorGlyphPadding margin = padding;
                float du = padding.m_X / glyph_width;
                float dv = padding.m_Y / dmMath::Max(0.0001f, ascent + descent);
                if (varies_x && varies_y)
                {
                    // Keep the triangle diagonal fixed in glyph space.
                    du = dv = dmMath::Max(du, dv);
                    margin.m_X = du * glyph_width;
                    margin.m_Y = dv * (ascent + descent);
                }

                OutputGlyphVector(glyph_face_vertexindex,
                                  cluster_transform,
                                  x,
                                  y,
                                  glyph_width + 2.0f * margin.m_X,
                                  glyph->m_Outline.m_Width * font_scale,
                                  bearing,
                                  ascent + margin.m_Y,
                                  descent + margin.m_Y,
                                  cache_glyph->m_VectorCurveTexel,
                                  cache_glyph->m_VectorCurveCount,
                                  cache_glyph->m_VectorBanding,
                                  font_map->m_VectorFontBands,
                                  -du,
                                  -dv,
                                  1.0f + du,
                                  1.0f + dv,
                                  false,
                                  layer_data.m_SdfOutline,
                                  0.0f,
                                  0.0f,
                                  0.0f,
                                  face_color,
                                  colors,
                                  vertices);
                if (varies_x || varies_y)
                {
                    ExtendVectorCornerColors(vertices + glyph_face_vertexindex, varies_x ? du : dv);
                }

                const float              origin_x = x - render_data.m_OffsetX;
                const float              origin_y = y - render_data.m_OffsetY;
                const float              left = origin_x + bearing;
                const TextGradientBounds bounds = { left, origin_y - descent, left + glyph_width, origin_y + ascent };
                const TextGradientBounds quad = { left - margin.m_X, origin_y - descent - margin.m_Y, left + glyph_width + margin.m_X, origin_y + ascent + margin.m_Y };
                ApplyVectorSpatialGradient(config, line, *g, bounds, quad, &spatial_cache, vertices + glyph_face_vertexindex);
            }
        }
    }

    if (metrics.m_DecorationQuadCount)
    {
        // Reuse the shared layout geometry for decorations. The glyph loop has
        // consumed its portion of each layer; only the decoration slots remain.
        FontLayoutVertexMetrics decoration_metrics = {};
        decoration_metrics.m_DecorationQuadCount = metrics.m_DecorationQuadCount;
        decoration_metrics.m_FaceQuadCount = metrics.m_DecorationQuadCount;
        decoration_metrics.m_ShadowQuadCount = metrics.m_ShadowQuadCount - shadow_vertexindex / 6;
        decoration_metrics.m_OutlineQuadCount = metrics.m_OutlineQuadCount - (outline_vertexindex / 6 - metrics.m_ShadowQuadCount);
        decoration_metrics.m_VertexCount = (decoration_metrics.m_FaceQuadCount + decoration_metrics.m_OutlineQuadCount + decoration_metrics.m_ShadowQuadCount) * 6;
        decoration_metrics.m_LayerCount = metrics.m_LayerCount;
        dmArray<FontGlyphVertex>& scratch = font_map->m_DecorationVertices;
        if (scratch.Capacity() < decoration_metrics.m_VertexCount)
            scratch.SetCapacity(decoration_metrics.m_VertexCount);
        scratch.SetSize(decoration_metrics.m_VertexCount);
        memset(scratch.Begin(), 0, scratch.Size() * sizeof(FontGlyphVertex));
        FontCreateLayoutVertices(config, decoration_metrics, scratch.Begin(), scratch.Size());
        const uint32_t counts[3] = { decoration_metrics.m_ShadowQuadCount * 6, decoration_metrics.m_OutlineQuadCount * 6, decoration_metrics.m_FaceQuadCount * 6 };
        const uint32_t offsets[3] = { shadow_vertexindex, outline_vertexindex, face_vertexindex };
        // Shared quads wind counterclockwise; vector glyphs wind clockwise.
        const uint32_t source_order[6] = { 0, 2, 1, 1, 2, 5 };
        uint32_t source_index = 0;
        for (uint32_t layer = 0; layer < 3; ++layer)
        {
            for (uint32_t i = 0; i < counts[layer]; ++i)
            {
                const FontGlyphVertex& source = scratch[source_index + i / 6 * 6 + source_order[i % 6]];
                GlyphVertex& destination = vertices[offsets[layer] + i];
                memcpy(destination.m_Position, source.m_Position, sizeof(source.m_Position));
                destination.m_Position[3] = source.m_Position[2];
                destination.m_VectorTexcoord[0] = source.m_LayerMasks[1];
                destination.m_VectorTexcoord[1] = dmMath::Max(0.0f, -source.m_LayerMasks[2]);
                destination.m_VectorTexcoord[3] = 3.0f; // Solid or dashed decoration.
                memcpy(destination.m_VectorColor, layer == 0 ? source.m_ShadowColor : layer == 1 ? source.m_OutlineColor : source.m_FaceColor, 4);
                if (layer == 2)
                {
                    memcpy(destination.m_Effect, source.m_Effect, sizeof(source.m_Effect));
                }
            }
            source_index += counts[layer];
        }
    }
    return metrics.m_VertexCount;
}

static uint32_t CreateFontVertexDataFromTextLayout(HFontMap font_map, uint32_t frame, HTextLayout layout, const TextEntry& te, uint8_t* _vertices, uint32_t num_vertices)
{
    assert(layout->m_FontCollection == GetFontCollection(font_map));
    assert(font_map->m_IsVector);

    return CreateFontVectorVertexData(font_map, frame, layout, te, (GlyphVertex*)_vertices, num_vertices);
}

uint32_t CreateFontVertexData(HFontMap font_map, uint32_t frame, const char* text, const TextEntry& te, float sdf_scale, float recip_w, float recip_h, uint8_t* _vertices, uint32_t num_vertices)
{
    DM_PROFILE(__FUNCTION__);

    if (!font_map->m_IsVector)
    {
        FontGlyphVertex* compact_vertices = (FontGlyphVertex*)_vertices;
        const uint32_t vertex_count = dmRender::CreateFontVertexData(font_map, frame, text, te, sdf_scale, recip_w, recip_h, compact_vertices, num_vertices);
        ExpandFontGlyphVertices(compact_vertices, vertex_count, (GlyphVertex*)_vertices);
        return vertex_count;
    }

    if (te.m_TextLayout)
    {
        return CreateFontVertexDataFromTextLayout(font_map, frame, te.m_TextLayout, te, _vertices, num_vertices);
    }

    dmArray<uint32_t> codepoints;
    TextToCodePoints(text, codepoints);

    TextLayoutSettings layoutsettings = {0};
    layoutsettings.m_Size = te.m_FontSize > 0.0f ? te.m_FontSize : dmRender::GetFontMapSize(font_map);
    layoutsettings.m_LineBreak = te.m_LineBreak;
    layoutsettings.m_Width = te.m_Width;
    layoutsettings.m_Tracking = te.m_Tracking;
    layoutsettings.m_Leading = te.m_Leading;
    // legacy options for glyph bank fonts
    layoutsettings.m_Monospace = dmRender::GetFontMapMonospaced(font_map);
    layoutsettings.m_Padding = dmRender::GetFontMapPadding(font_map);

    HTextLayout layout = 0;
    TextResult r = TextLayoutCreate(font_map->m_FontCollection, codepoints.Begin(), codepoints.Size(), &layoutsettings, &layout);
    if (TEXT_RESULT_OK != r)
    {
        if (layout)
            TextLayoutRelease(layout);
        return 0;
    }

    uint32_t vertex_count = CreateFontVertexDataFromTextLayout(font_map, frame, layout, te, _vertices, num_vertices);
    TextLayoutRelease(layout);
    return vertex_count;
}

} // namespace
