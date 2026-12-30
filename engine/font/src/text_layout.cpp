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

#include "text_layout.h"
#include "fontcollection.h"
#include "render/text_arc.h"
#include <assert.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <dlib/memprofile.h>
#include <dmsdk/dlib/hash.h>
#include <dmsdk/dlib/log.h>
#include <dmsdk/dlib/utf8.h>

static const dmhash_t TAG_SPRITE = dmHashString64("sprite");

uint32_t TextLayoutGetGlyphCount(HTextLayout layout)
{
    return layout->m_Glyphs.Size();
}

TextGlyph* TextLayoutGetGlyphs(HTextLayout layout)
{
    return layout->m_Glyphs.Begin();
}

uint32_t TextLayoutGetLineCount(HTextLayout layout)
{
    return layout->m_Lines.Size();
}

TextLine* TextLayoutGetLines(HTextLayout layout)
{
    return layout->m_Lines.Begin();
}

float TextLayoutGetLineOriginX(HTextLayout layout, uint32_t line_index)
{
    if (!layout->m_LineOrigins.Empty())
    {
        return layout->m_LineOrigins[line_index];
    }

    const TextLine& line = layout->m_Lines[line_index];
    if (line.m_Length == 0)
    {
        return 0.0f;
    }

    float origin_x = layout->m_Glyphs[line.m_Index].m_X;
    for (uint32_t i = line.m_Index + 1; i < line.m_Index + line.m_Length; ++i)
    {
        origin_x = fminf(origin_x, layout->m_Glyphs[i].m_X);
    }
    return origin_x;
}

uint32_t TextLayoutGetParagraphCount(HTextLayout layout)
{
    return layout->m_Paragraphs.Size();
}

TextParagraph* TextLayoutGetParagraphs(HTextLayout layout)
{
    return layout->m_Paragraphs.Begin();
}

uint32_t TextLayoutGetDecorationCount(HTextLayout layout)
{
    return layout->m_Decorations.Size();
}

const TextDecoration* TextLayoutGetDecorations(HTextLayout layout)
{
    return layout->m_Decorations.Begin();
}

static int CompareDecorationGeometry(const void* left, const void* right)
{
    const TextDecorationGeometry& left_geometry = *(const TextDecorationGeometry*)left;
    const TextDecorationGeometry& right_geometry = *(const TextDecorationGeometry*)right;

    if (left_geometry.m_X < right_geometry.m_X)
    {
        return -1;
    }

    if (left_geometry.m_X > right_geometry.m_X)
    {
        return 1;
    }

    if (left_geometry.m_Length > right_geometry.m_Length)
    {
        return -1;
    }

    if (left_geometry.m_Length < right_geometry.m_Length)
    {
        return 1;
    }

    return left_geometry.m_GlyphIndex < right_geometry.m_GlyphIndex ? -1 : left_geometry.m_GlyphIndex > right_geometry.m_GlyphIndex;
}

// A decoration can use one quad for constant or linear span colors. Split at
// glyph boundaries for different styles/spans, glyph-fitted gradients, or
// text-fitted gradients whose varying alpha becomes nonlinear when capped.
static bool DecorationRequiresGlyphSegments(HTextLayout layout, const TextDecoration& decoration)
{
    if (decoration.m_GlyphCount <= 1)
    {
        return false;
    }

    const TextGlyph* glyphs = layout->m_Glyphs.Begin();
    const TextGlyph& first = glyphs[decoration.m_GlyphStart];

    for (uint32_t i = 1; i < decoration.m_GlyphCount; ++i)
    {
        const TextGlyph& glyph = glyphs[decoration.m_GlyphStart + i];

        if (glyph.m_StyleIndex != first.m_StyleIndex || glyph.m_MarkupSpanIndex != first.m_MarkupSpanIndex)
        {
            return true;
        }
    }

    if (first.m_MarkupSpanIndex == UINT16_MAX || first.m_MarkupSpanIndex >= layout->m_ResolvedSpans.Size())
    {
        return false;
    }

    const TextResolvedSpan& span = layout->m_ResolvedSpans[first.m_MarkupSpanIndex];
    const TextEffect* gradient_effect = 0;

    for (uint32_t i = 0; i < span.m_EffectCount; ++i)
    {
        const TextEffect& effect = layout->m_Effects[layout->m_SpanEffects[span.m_EffectIndex + i]];

        if (effect.m_Type == TEXT_EFFECT_GRADIENT && effect.m_TextLength != 0)
        {
            gradient_effect = &effect;
        }
    }

    if (!gradient_effect)
    {
        return false;
    }

    const TextGradientEffect& gradient = gradient_effect->m_Gradient;
    return gradient.m_Fit == TEXT_EFFECT_FIT_GLYPH ||
           (gradient.m_Fit == TEXT_EFFECT_FIT_TEXT &&
            (gradient.m_Corners.m_BottomLeft[3] != gradient.m_Corners.m_BottomRight[3] || gradient.m_Corners.m_TopLeft[3] != gradient.m_Corners.m_TopRight[3]));
}

static uint32_t GetDecorationIndex(HTextLayout layout, const TextDecoration& decoration)
{
    const TextDecoration* decorations = layout->m_Decorations.Begin();
    assert(&decoration >= decorations && &decoration < decorations + layout->m_Decorations.Size());

    return (uint32_t)(&decoration - decorations);
}

void TextLayoutInitializeDecorationGeometry(HTextLayout layout, bool force_glyph_segments)
{
    const uint32_t decoration_count = layout->m_Decorations.Size();
    uint32_t       segment_count = 0;

    if (force_glyph_segments)
    {
        bool needs_geometry = false;
        for (uint32_t i = 0; i < decoration_count; ++i)
        {
            if (layout->m_Decorations[i].m_GlyphCount > 1 && layout->m_DecorationGeometryOffsets[i] == UINT32_MAX)
            {
                needs_geometry = true;
                break;
            }
        }
        if (!needs_geometry)
        {
            return;
        }
    }

    layout->m_DecorationGeometryOffsets.EnsureSize(decoration_count);

    for (uint32_t i = 0; i < decoration_count; ++i)
    {
        const TextDecoration& decoration = layout->m_Decorations[i];

        if (force_glyph_segments || DecorationRequiresGlyphSegments(layout, decoration))
        {
            layout->m_DecorationGeometryOffsets[i] = segment_count;
            segment_count += decoration.m_GlyphCount;
        }
        else
        {
            layout->m_DecorationGeometryOffsets[i] = UINT32_MAX;
        }
    }

    layout->m_DecorationGeometry.SetSize(0);
    if (layout->m_DecorationGeometry.Capacity() < segment_count)
    {
        layout->m_DecorationGeometry.SetCapacity(segment_count);
    }

    for (uint32_t decoration_index = 0; decoration_index < decoration_count; ++decoration_index)
    {
        const TextDecoration& decoration = layout->m_Decorations[decoration_index];
        const uint32_t        geometry_start = layout->m_DecorationGeometryOffsets[decoration_index];

        if (geometry_start == UINT32_MAX)
        {
            continue;
        }

        const float decoration_end = decoration.m_X + decoration.m_Length;
        assert(geometry_start == layout->m_DecorationGeometry.Size());

        for (uint32_t glyph_offset = 0; glyph_offset < decoration.m_GlyphCount; ++glyph_offset)
        {
            const uint32_t   glyph_index = decoration.m_GlyphStart + glyph_offset;
            const TextGlyph& glyph = layout->m_Glyphs[glyph_index];
            const float      glyph_end = glyph.m_X + glyph.m_Advance;
            const float      glyph_x0 = fminf(glyph.m_X, glyph_end);
            const float      glyph_x1 = fmaxf(glyph.m_X, glyph_end);
            TextDecorationGeometry geometry;
            geometry.m_GlyphIndex = glyph_index;
            geometry.m_X = fmaxf(decoration.m_X, fminf(decoration_end, glyph_x0));
            geometry.m_Length = fmaxf(geometry.m_X, fminf(decoration_end, glyph_x1)) - geometry.m_X;
            layout->m_DecorationGeometry.Push(geometry);
        }

        if (decoration.m_GlyphCount == 0)
        {
            continue;
        }

        TextDecorationGeometry* geometry = layout->m_DecorationGeometry.Begin() + geometry_start;
        qsort(geometry, decoration.m_GlyphCount, sizeof(TextDecorationGeometry), CompareDecorationGeometry);
        uint32_t first_nonempty = 0;

        while (first_nonempty < decoration.m_GlyphCount && geometry[first_nonempty].m_Length == 0.0f)
        {
            ++first_nonempty;
        }

        if (first_nonempty == decoration.m_GlyphCount)
        {
            geometry[0].m_X = decoration.m_X;
            geometry[0].m_Length = decoration.m_Length;

            continue;
        }

        float partition_x = decoration.m_X;

        for (uint32_t i = first_nonempty; i < decoration.m_GlyphCount; ++i)
        {
            if (geometry[i].m_Length == 0.0f)
            {
                continue;
            }

            uint32_t next_nonempty = i + 1;

            while (next_nonempty < decoration.m_GlyphCount && geometry[next_nonempty].m_Length == 0.0f)
            {
                ++next_nonempty;
            }

            float next_partition_x = decoration_end;

            if (next_nonempty < decoration.m_GlyphCount)
            {
                const float current_end = geometry[i].m_X + geometry[i].m_Length;
                const float next_start = geometry[next_nonempty].m_X;
                next_partition_x = (current_end + next_start) * 0.5f;
                next_partition_x = fmaxf(partition_x, fminf(decoration_end, next_partition_x));
            }

            geometry[i].m_X = partition_x;
            geometry[i].m_Length = next_partition_x - partition_x;
            partition_x = next_partition_x;
        }
    }
}

bool TextLayoutDecorationRequiresGlyphSegments(HTextLayout layout, const TextDecoration& decoration)
{
    const uint32_t decoration_index = GetDecorationIndex(layout, decoration);
    assert(decoration_index < layout->m_DecorationGeometryOffsets.Size());

    return layout->m_DecorationGeometryOffsets[decoration_index] != UINT32_MAX;
}

const TextDecorationGeometry* TextLayoutGetDecorationGeometry(HTextLayout layout, const TextDecoration& decoration, uint32_t segment_index)
{
    const uint32_t decoration_index = GetDecorationIndex(layout, decoration);
    assert(decoration_index < layout->m_DecorationGeometryOffsets.Size());
    assert(segment_index < decoration.m_GlyphCount);
    const uint32_t geometry_offset = layout->m_DecorationGeometryOffsets[decoration_index];
    assert(geometry_offset != UINT32_MAX);
    const uint32_t geometry_index = geometry_offset + segment_index;
    assert(geometry_index < layout->m_DecorationGeometry.Size());

    return &layout->m_DecorationGeometry[geometry_index];
}

uint32_t TextLayoutGetObjectCount(HTextLayout layout)
{
    return layout->m_Objects.Size();
}

const TextLayoutObject* TextLayoutGetObjects(HTextLayout layout)
{
    return layout->m_Objects.Begin();
}

static uint8_t GetObjectPosition(HTextLayout layout, const TextLayoutObject* object, float paragraph_x, float paragraph_top, float paragraph_width, bool pivot_relative, float pivot_x, float pivot_y, float* x, float* y, uint32_t* object_line, uint32_t* object_glyph)
{
    if (!layout || !object || !x || !y)
    {
        return 0;
    }

    const uint32_t glyph_count = layout->m_Glyphs.Size();

    for (uint32_t line_index = 0; line_index < layout->m_Lines.Size(); ++line_index)
    {
        const TextLine& line = layout->m_Lines[line_index];
        const TextParagraph& paragraph = layout->m_Paragraphs[line.m_ParagraphIndex];
        const uint32_t paragraph_end = paragraph.m_TextIndex + paragraph.m_TextLength;

        if (object->m_TextOffset < paragraph.m_TextIndex || object->m_TextOffset > paragraph_end)
        {
            continue;
        }
        if (object_line)
        {
            *object_line = line_index;
        }
        if (object_glyph)
        {
            *object_glyph = UINT32_MAX;
        }

        const bool right_to_left = paragraph.m_Direction == TEXT_DIRECTION_RTL;
        float line_x = paragraph_x + (right_to_left ? paragraph_width - line.m_Width : 0.0f);
        float layout_y = paragraph_top - layout->m_Height;
        if (pivot_relative)
        {
            // Match rendering's direction-aware line alignment, then move the box origin to its pivot.
            const float alignment = right_to_left ? 1.0f - pivot_x : pivot_x;
            line_x = alignment * (paragraph_width - line.m_Width) - pivot_x * paragraph_width - layout->m_MonospacePadding * 0.5f;
            layout_y = -pivot_y * layout->m_Height;
        }

        if (line.m_Length == 0)
        {
            *x = line_x;
            *y = layout_y + line.m_Baseline - object->m_Height * 0.2f;

            return 1;
        }

        if (line.m_Index + line.m_Length > glyph_count)
        {
            continue;
        }

        uint32_t first_cluster = layout->m_Glyphs[line.m_Index].m_Cluster;
        uint32_t last_cluster = first_cluster;
        const float first_x = TextLayoutGetLineOriginX(layout, line_index);

        for (uint32_t i = line.m_Index + 1; i < line.m_Index + line.m_Length; ++i)
        {
            const TextGlyph& glyph = layout->m_Glyphs[i];
            first_cluster = first_cluster < glyph.m_Cluster ? first_cluster : glyph.m_Cluster;
            last_cluster = last_cluster > glyph.m_Cluster ? last_cluster : glyph.m_Cluster;
        }

        if (object->m_TextOffset > last_cluster && line_index + 1 < paragraph.m_LineIndex + paragraph.m_LineCount)
        {
            continue;
        }

        float object_x = line_x + line.m_Width;
        bool found_glyph = false;
        uint32_t nearest_cluster = UINT32_MAX;

        for (uint32_t i = line.m_Index; i < line.m_Index + line.m_Length; ++i)
        {
            const TextGlyph& glyph = layout->m_Glyphs[i];

            if (glyph.m_Cluster >= object->m_TextOffset && glyph.m_Cluster < nearest_cluster)
            {
                object_x = line_x + glyph.m_X - first_x;
                nearest_cluster = glyph.m_Cluster;
                found_glyph = true;
                if (object_glyph)
                {
                    *object_glyph = i;
                }
            }
        }

        if (!found_glyph && object->m_TextOffset <= first_cluster)
        {
            object_x = line_x;
        }

        *x = object_x;
        *y = layout_y + line.m_Baseline - object->m_Height * 0.2f;

        return 1;
    }

    return 0;
}

uint8_t TextLayoutGetObjectPosition(HTextLayout layout, const TextLayoutObject* object, float paragraph_x, float paragraph_top, float paragraph_width, float* x, float* y)
{
    return GetObjectPosition(layout, object, paragraph_x, paragraph_top, paragraph_width, false, 0.0f, 0.0f, x, y, 0, 0);
}

uint8_t TextLayoutGetObjectPositionLocal(HTextLayout layout, const TextLayoutObject* object, float width, float pivot_x, float pivot_y, float* x, float* y)
{
    return GetObjectPosition(layout, object, 0.0f, 0.0f, width, true, pivot_x, pivot_y, x, y, 0, 0);
}

uint8_t TextLayoutGetObjectPositionLocal(HTextLayout layout, const TextLayoutObject* object, float width, float pivot_x, float pivot_y, float arc_radius, float arc_angle, HFontTextCurve curve, dmVMath::Point3* position)
{
    if (!position)
    {
        return 0;
    }
    float    x, y;
    uint32_t line_index, glyph_index;
    if (!GetObjectPosition(layout, object, 0.0f, 0.0f, width, true, pivot_x, pivot_y, &x, &y, &line_index, &glyph_index))
    {
        return 0;
    }
    *position = dmVMath::Point3(x, y, 0.0f);
    if (!curve && arc_angle == 0.0f)
    {
        return 1;
    }

    // Curved rendering anchors the path at the node origin, without the
    // textbox's horizontal pivot translation. Alignment still positions lines.
    x += pivot_x * width;
    float           pivot = x;
    const TextLine& line = layout->m_Lines[line_index];
    if (glyph_index != UINT32_MAX)
    {
        const TextGlyph* glyphs = layout->m_Glyphs.Begin();
        pivot = FontGetTextClusterPivot(glyphs, &line, glyph_index, x, glyphs[glyph_index].m_X, 0);
    }
    const float      layout_y = -pivot_y * layout->m_Height;
    dmVMath::Matrix4 transform = dmVMath::Matrix4::identity();
    if (curve)
    {
        transform = FontTextCurveGetTransform(curve, pivot, layout_y + layout->m_Lines[0].m_Baseline);
    }
    else
    {
        FontTextArc arc;
        if (FontPrepareTextArc(layout, width, 0.0f, (uint32_t)(pivot_x * 2), (uint32_t)((1.0f - pivot_y) * 2), layout->m_MonospacePadding, arc_radius, arc_angle, &arc))
        {
            FontGetTextArcTransform(&arc, pivot, layout_y + line.m_Baseline, (float*)&transform);
        }
    }
    *position = dmVMath::Point3((transform * dmVMath::Point3(x, y, 0.0f)).getXYZ());
    return 1;
}

const TextLayoutObjectAttribute* TextLayoutGetObjectAttributes(HTextLayout layout)
{
    return layout->m_ObjectAttributes.Begin();
}

const char* TextLayoutGetObjectSource(HTextLayout layout)
{
    return layout->m_ObjectSource.Empty() ? "" : layout->m_ObjectSource.Begin();
}

static bool ObjectAttributeEquals(HTextLayout layout, const TextLayoutObjectAttribute& attribute, const char* name)
{
    const uint32_t name_length = (uint32_t)strlen(name);

    return attribute.m_NameLength == name_length &&
           memcmp(layout->m_ObjectSource.Begin() + attribute.m_NameOffset, name, name_length) == 0;
}

static dmhash_t GetObjectDefaultStyle(HTextLayout layout, const TextLayoutObject& object)
{
    for (uint32_t i = 0; i < object.m_AttributeCount; ++i)
    {
        const TextLayoutObjectAttribute& attribute = layout->m_ObjectAttributes[object.m_AttributeIndex + i];

        if (ObjectAttributeEquals(layout, attribute, "style") && attribute.m_ValueLength)
        {
            return dmHashBuffer64(layout->m_ObjectSource.Begin() + attribute.m_ValueOffset, attribute.m_ValueLength);
        }
    }

    return object.m_Tag;
}

static float ResolveFontSize(const TextRenderStyle* style, float base_size)
{
    if (!style || !(style->m_Flags & TEXT_RENDER_STYLE_FONT_SIZE))
    {
        return base_size;
    }
    const float size = style->m_FontSizeUnit == TEXT_FONT_SIZE_EM ? base_size * style->m_FontSize
                     : style->m_FontSizeUnit == TEXT_FONT_SIZE_OFFSET ? base_size + style->m_FontSize : style->m_FontSize;
    return isfinite(size) && size > 0.0f ? size : base_size;
}

static void OverlayStyle(TextRenderStyle* target, const TextRenderStyle& overlay)
{
    if (overlay.m_Flags & TEXT_RENDER_STYLE_FACE_COLOR)
    {
        memcpy(target->m_FaceColor, overlay.m_FaceColor, sizeof(target->m_FaceColor));
    }

    if (overlay.m_Flags & TEXT_RENDER_STYLE_FONT_SIZE)
    {
        target->m_FontSize = overlay.m_FontSize;
        target->m_FontSizeUnit = overlay.m_FontSizeUnit;
    }

    if (overlay.m_Flags & TEXT_RENDER_STYLE_OUTLINE_COLOR)
    {
        memcpy(target->m_OutlineColor, overlay.m_OutlineColor, sizeof(target->m_OutlineColor));
        target->m_Flags &= ~TEXT_RENDER_STYLE_OUTLINE_ALPHA;
    }

    if (overlay.m_Flags & TEXT_RENDER_STYLE_OUTLINE_WIDTH)
    {
        target->m_OutlineWidth = overlay.m_OutlineWidth;
    }

    if (overlay.m_Flags & TEXT_RENDER_STYLE_SHADOW_COLOR)
    {
        memcpy(target->m_ShadowColor, overlay.m_ShadowColor, sizeof(target->m_ShadowColor));
        target->m_Flags &= ~TEXT_RENDER_STYLE_SHADOW_ALPHA;
    }

    if (overlay.m_Flags & TEXT_RENDER_STYLE_SHADOW_X)
    {
        target->m_ShadowX = overlay.m_ShadowX;
    }

    if (overlay.m_Flags & TEXT_RENDER_STYLE_SHADOW_Y)
    {
        target->m_ShadowY = overlay.m_ShadowY;
    }

    if (overlay.m_Flags & TEXT_RENDER_STYLE_SHADOW_BLUR)
    {
        target->m_ShadowBlur = overlay.m_ShadowBlur;
    }

    if (overlay.m_Flags & TEXT_RENDER_STYLE_OUTLINE_ALPHA)
    {
        target->m_OutlineAlpha = overlay.m_OutlineAlpha;
    }
    if (overlay.m_Flags & TEXT_RENDER_STYLE_SHADOW_ALPHA)
    {
        target->m_ShadowAlpha = overlay.m_ShadowAlpha;
    }
    target->m_Flags |= overlay.m_Flags;
}

static uint16_t AddLayoutStyle(HTextLayout layout, const TextRenderStyle& style, uint32_t override_flags)
{
    for (uint32_t i = 0; i < layout->m_Styles.Size(); ++i)
    {
        if (layout->m_StyleOverrideFlags[i] == override_flags && memcmp(&layout->m_Styles[i], &style, sizeof(style)) == 0)
        {
            return (uint16_t)i;
        }
    }

    if (layout->m_Styles.Size() == 0xffff)
    {
        return 0xffff;
    }

    if (layout->m_Styles.Full())
    {
        layout->m_Styles.OffsetCapacity(1);
    }

    if (layout->m_StyleOverrideFlags.Full())
    {
        layout->m_StyleOverrideFlags.OffsetCapacity(1);
    }
    layout->m_Styles.Push(style);
    layout->m_StyleOverrideFlags.Push(override_flags);

    return (uint16_t)(layout->m_Styles.Size() - 1);
}

static void ApplyNamedStyle(HTextLayout layout, dmhash_t name, TextRenderStyle* style)
{
    const TextRenderStyle* named_style = FontCollectionGetNamedStyle(layout->m_FontCollection, name);

    if (named_style)
    {
        OverlayStyle(style, *named_style);
    }
}

static void AppendNamedStyleEffects(HTextLayout layout, dmhash_t name, const TextLayoutObject& object)
{
    uint32_t          effect_count = 0;
    const TextEffect* effects = FontCollectionGetNamedStyleEffects(layout->m_FontCollection, name, &effect_count);

    for (uint32_t i = 0; i < effect_count; ++i)
    {
        if (layout->m_Effects.Size() == MARKUP_INVALID_INDEX)
        {
            return;
        }

        TextEffect effect = effects[i];
        effect.m_TextOffset = object.m_TextOffset;
        effect.m_TextLength = object.m_TextLength;

        if (layout->m_Effects.Full())
        {
            layout->m_Effects.OffsetCapacity(1);
        }

        layout->m_Effects.Push(effect);
    }
}

struct TextObjectStyle
{
    TextRenderStyle          m_Style;
    TextNamedStyleDecoration m_Decoration;
    uint16_t                 m_EffectIndex;
    uint16_t                 m_EffectCount;
};

// A selected interaction style replaces the object's default style completely.
static TextObjectStyle ResolveObjectStyle(HTextLayout layout, const TextLayoutObject& object, dmhash_t style_override)
{
    TextObjectStyle result = {};
    result.m_EffectIndex = (uint16_t)layout->m_Effects.Size();

    const dmhash_t name = style_override ? style_override : GetObjectDefaultStyle(layout, object);
    AppendNamedStyleEffects(layout, name, object);
    ApplyNamedStyle(layout, name, &result.m_Style);
    const TextNamedStyleDecoration* decoration = FontCollectionGetNamedStyleDecoration(layout->m_FontCollection, name);
    if (decoration)
    {
        result.m_Decoration = *decoration;
    }

    result.m_EffectCount = (uint16_t)(layout->m_Effects.Size() - result.m_EffectIndex);

    return result;
}

// Keep authored inline styles intact so a font.set_style() revision can merge
// a new base underneath them without parsing or shaping the text again.
static void ApplyBaseStyle(HTextLayout layout)
{
    const TextRenderStyle* base = layout->m_BaseStyleName ? FontCollectionGetNamedStyle(layout->m_FontCollection, layout->m_BaseStyleName) : 0;
    if (!base)
    {
        return;
    }

    const TextNamedStyleDecoration* decoration = FontCollectionGetNamedStyleDecoration(layout->m_FontCollection, layout->m_BaseStyleName);
    for (uint32_t i = 0; i < layout->m_BaseResolvedSpanCount; ++i)
    {
        TextResolvedSpan& span = layout->m_ResolvedSpans[i];
        span.m_DecorationFlags = span.m_InlineDecorationFlags;
        if (decoration)
        {
            span.m_DecorationFlags |= decoration->m_Flags;
            if (!(span.m_InlineDecorationFlags & TEXT_RESOLVED_DECORATION_UNDERLINE))
            {
                span.m_UnderlinePattern = decoration->m_UnderlinePattern;
            }
            if (!(span.m_InlineDecorationFlags & TEXT_RESOLVED_DECORATION_STRIKE))
            {
                span.m_StrikePattern = decoration->m_StrikePattern;
            }
        }
    }

    dmArray<uint16_t> styles;
    styles.SetCapacity(layout->m_BaseStyleCount);
    for (uint32_t i = 0; i < layout->m_BaseStyleCount; ++i)
    {
        TextRenderStyle style = *base;
        OverlayStyle(&style, layout->m_Styles[i]);
        const uint16_t style_index = AddLayoutStyle(layout, style, layout->m_StyleOverrideFlags[i]);
        styles.Push(style_index != MARKUP_INVALID_INDEX ? style_index : (uint16_t)i);
    }
    for (uint32_t i = 0; i < layout->m_Glyphs.Size(); ++i)
    {
        TextGlyph& glyph = layout->m_Glyphs[i];
        if (glyph.m_StyleIndex < styles.Size())
        {
            glyph.m_StyleIndex = styles[glyph.m_StyleIndex];
        }
    }

    uint32_t          effect_count = 0;
    const TextEffect* effects = FontCollectionGetNamedStyleEffects(layout->m_FontCollection, layout->m_BaseStyleName, &effect_count);
    if (!effect_count)
    {
        return;
    }

    // Span and effect references are 16-bit. Keep the inline effects intact if
    // adding the base effects would exceed the layout's representable limits.
    uint64_t span_effect_count = layout->m_SpanEffects.Size();
    for (uint32_t i = 0; i < layout->m_BaseResolvedSpanCount; ++i)
    {
        span_effect_count += layout->m_ResolvedSpans[i].m_EffectCount + effect_count;
    }
    if (layout->m_Effects.Size() + effect_count > MARKUP_INVALID_INDEX ||
        layout->m_ResolvedSpans.Size() + layout->m_BaseResolvedSpanCount > MARKUP_INVALID_INDEX ||
        span_effect_count > MARKUP_INVALID_INDEX)
    {
        dmLogWarning("Base font style effects exceed the text layout limit");
        return;
    }

    const uint32_t effect_start = layout->m_Effects.Size();
    uint32_t text_length = 0;
    for (uint32_t i = 0; i < layout->m_BaseResolvedSpanCount; ++i)
    {
        const TextResolvedSpan& span = layout->m_ResolvedSpans[i];
        text_length = text_length > span.m_TextOffset + span.m_TextLength ? text_length : span.m_TextOffset + span.m_TextLength;
    }
    layout->m_Effects.SetCapacity(layout->m_Effects.Size() + effect_count);
    for (uint32_t i = 0; i < effect_count; ++i)
    {
        TextEffect effect = effects[i];
        effect.m_TextOffset = 0;
        effect.m_TextLength = text_length;
        layout->m_Effects.Push(effect);
    }

    const uint32_t span_start = layout->m_ResolvedSpans.Size();
    layout->m_ResolvedSpans.SetCapacity(span_start + layout->m_BaseResolvedSpanCount);
    layout->m_SpanEffects.SetCapacity((uint32_t)span_effect_count);
    for (uint32_t i = 0; i < layout->m_BaseResolvedSpanCount; ++i)
    {
        const TextResolvedSpan original = layout->m_ResolvedSpans[i];
        TextResolvedSpan       span = original;
        span.m_EffectIndex = (uint16_t)layout->m_SpanEffects.Size();
        const bool inline_color = (layout->m_StyleOverrideFlags[original.m_StyleIndex] & TEXT_RENDER_STYLE_FACE_COLOR) != 0;
        // Inline colors replace base gradients, while other inherited effects remain active.
        for (uint32_t j = 0; j < effect_count; ++j)
        {
            if (inline_color && layout->m_Effects[effect_start + j].m_Type == TEXT_EFFECT_GRADIENT)
            {
                continue;
            }
            layout->m_SpanEffects.Push((uint16_t)(effect_start + j));
            ++span.m_EffectCount;
        }
        for (uint32_t j = 0; j < original.m_EffectCount; ++j)
        {
            layout->m_SpanEffects.Push(layout->m_SpanEffects[original.m_EffectIndex + j]);
        }
        layout->m_ResolvedSpans.Push(span);
    }

    for (uint32_t i = 0; i < layout->m_Glyphs.Size(); ++i)
    {
        TextGlyph& glyph = layout->m_Glyphs[i];
        if (glyph.m_MarkupSpanIndex < layout->m_BaseResolvedSpanCount)
        {
            glyph.m_MarkupSpanIndex += span_start;
        }
    }
}

static bool RefreshObjectStyles(HTextLayout layout, bool restore_base)
{
    const uint32_t revision = FontCollectionGetNamedStyleRevision(layout->m_FontCollection);

    if (layout->m_NamedStyleRevision == revision)
    {
        return false;
    }

    if (restore_base)
    {
        layout->m_Styles.SetSize(layout->m_BaseStyleCount);
        layout->m_StyleOverrideFlags.SetSize(layout->m_BaseStyleCount);
        layout->m_Effects.SetSize(layout->m_BaseEffectCount);
        layout->m_SpanEffects.SetSize(layout->m_BaseSpanEffectCount);
        layout->m_ResolvedSpans.SetSize(layout->m_BaseResolvedSpanCount);

        for (uint32_t i = 0; i < layout->m_Glyphs.Size(); ++i)
        {
            layout->m_Glyphs[i].m_StyleIndex = layout->m_Glyphs[i].m_BaseStyleIndex;
            layout->m_Glyphs[i].m_MarkupSpanIndex = layout->m_Glyphs[i].m_BaseMarkupSpanIndex;
        }
    }

    ApplyBaseStyle(layout);

    dmArray<TextObjectStyle> object_styles;
    uint32_t text_length = 0;
    bool     has_object_styles = false;

    for (uint32_t object_index = 0; object_index < layout->m_Objects.Size(); ++object_index)
    {
        const TextLayoutObject& object = layout->m_Objects[object_index];

        if (object.m_TextLength == 0)
        {
            continue;
        }

        const dmhash_t style_override = layout->m_ObjectStyleOverrides[object_index];
        const TextObjectStyle object_style = ResolveObjectStyle(layout, object, style_override);

        if (object_style.m_Style.m_Flags != 0 || object_style.m_EffectCount != 0 || object_style.m_Decoration.m_Flags != 0)
        {
            if (object_styles.Empty())
            {
                object_styles.SetCapacity(layout->m_Objects.Size());
                object_styles.SetSize(layout->m_Objects.Size());
                memset(object_styles.Begin(), 0, object_styles.Size() * sizeof(TextObjectStyle));
            }

            object_styles[object_index] = object_style;
            const uint32_t object_end = object.m_TextOffset + object.m_TextLength;
            text_length = text_length > object_end ? text_length : object_end;
            has_object_styles = true;
        }
    }

    if (!has_object_styles)
    {
        layout->m_NamedStyleRevision = revision;

        return true;
    }

    dmArray<uint16_t> text_objects;
    text_objects.SetCapacity(text_length);
    text_objects.SetSize(text_length);

    if (!text_objects.Empty())
    {
        memset(text_objects.Begin(), 0xff, text_objects.Size() * sizeof(uint16_t));
    }

    for (uint32_t object_index = 0; object_index < layout->m_Objects.Size(); ++object_index)
    {
        const TextLayoutObject& object = layout->m_Objects[object_index];
        const TextObjectStyle&  object_style = object_styles[object_index];

        if (object.m_TextLength == 0 || (object_style.m_Style.m_Flags == 0 && object_style.m_EffectCount == 0 && object_style.m_Decoration.m_Flags == 0))
        {
            continue;
        }

        const uint32_t object_end = object.m_TextOffset + object.m_TextLength;

        for (uint32_t text_offset = object.m_TextOffset; text_offset < object_end; ++text_offset)
        {
            text_objects[text_offset] = (uint16_t)object_index;
        }
    }

    uint16_t previous_span = MARKUP_INVALID_INDEX;
    uint16_t previous_object = MARKUP_INVALID_INDEX;
    uint16_t previous_result = MARKUP_INVALID_INDEX;
    for (uint32_t glyph_index = 0; glyph_index < layout->m_Glyphs.Size(); ++glyph_index)
    {
        TextGlyph& glyph = layout->m_Glyphs[glyph_index];

        if (glyph.m_Cluster >= text_objects.Size())
        {
            continue;
        }

        const uint16_t object_index = text_objects[glyph.m_Cluster];

        if (object_index == MARKUP_INVALID_INDEX || glyph.m_StyleIndex >= layout->m_Styles.Size())
        {
            continue;
        }

        const TextObjectStyle& object_style = object_styles[object_index];
        TextRenderStyle        style = layout->m_Styles[glyph.m_StyleIndex];
        OverlayStyle(&style, object_style.m_Style);
        OverlayStyle(&style, layout->m_Styles[glyph.m_BaseStyleIndex]);
        const uint16_t style_index = AddLayoutStyle(layout, style, object_style.m_Style.m_Flags | layout->m_StyleOverrideFlags[glyph.m_BaseStyleIndex]);

        if (style_index != MARKUP_INVALID_INDEX)
        {
            glyph.m_StyleIndex = style_index;
        }

        if (object_style.m_EffectCount != 0 || object_style.m_Decoration.m_Flags != 0 ||
            (object_style.m_Style.m_Flags & TEXT_RENDER_STYLE_FACE_COLOR))
        {
            if (previous_span == glyph.m_MarkupSpanIndex && previous_object == object_index)
            {
                glyph.m_MarkupSpanIndex = previous_result;
                continue;
            }

            TextResolvedSpan span = {};
            if (glyph.m_MarkupSpanIndex < layout->m_ResolvedSpans.Size())
            {
                span = layout->m_ResolvedSpans[glyph.m_MarkupSpanIndex];
            }
            const uint32_t inline_count = glyph.m_BaseMarkupSpanIndex < layout->m_BaseResolvedSpanCount
                                          ? layout->m_ResolvedSpans[glyph.m_BaseMarkupSpanIndex].m_EffectCount : 0;
            const uint32_t base_count = span.m_EffectCount - inline_count;
            // Solid colors only need a new span when they remove an inherited gradient.
            if (object_style.m_EffectCount == 0 && object_style.m_Decoration.m_Flags == 0)
            {
                bool has_base_gradient = false;
                for (uint32_t i = 0; i < base_count; ++i)
                {
                    if (layout->m_Effects[layout->m_SpanEffects[span.m_EffectIndex + i]].m_Type == TEXT_EFFECT_GRADIENT)
                    {
                        has_base_gradient = true;
                        break;
                    }
                }
                if (!has_base_gradient)
                {
                    continue;
                }
            }
            if (layout->m_ResolvedSpans.Size() == MARKUP_INVALID_INDEX ||
                layout->m_SpanEffects.Size() + span.m_EffectCount + object_style.m_EffectCount > MARKUP_INVALID_INDEX)
            {
                continue;
            }

            const uint32_t effect_start = layout->m_SpanEffects.Size();
            const bool inline_color = (layout->m_StyleOverrideFlags[glyph.m_BaseStyleIndex] & TEXT_RENDER_STYLE_FACE_COLOR) != 0;
            const bool object_color = (object_style.m_Style.m_Flags & TEXT_RENDER_STYLE_FACE_COLOR) != 0;
            if (layout->m_SpanEffects.Remaining() < span.m_EffectCount + object_style.m_EffectCount)
            {
                layout->m_SpanEffects.OffsetCapacity(span.m_EffectCount + object_style.m_EffectCount);
            }
            for (uint32_t i = 0; i < base_count; ++i)
            {
                const uint16_t effect_index = layout->m_SpanEffects[span.m_EffectIndex + i];
                if (object_color && layout->m_Effects[effect_index].m_Type == TEXT_EFFECT_GRADIENT)
                {
                    continue;
                }
                layout->m_SpanEffects.Push(effect_index);
            }
            for (uint32_t i = 0; i < object_style.m_EffectCount; ++i)
            {
                if (inline_color && layout->m_Effects[object_style.m_EffectIndex + i].m_Type == TEXT_EFFECT_GRADIENT)
                {
                    continue;
                }
                layout->m_SpanEffects.Push(object_style.m_EffectIndex + i);
            }
            for (uint32_t i = base_count; i < span.m_EffectCount; ++i)
            {
                layout->m_SpanEffects.Push(layout->m_SpanEffects[span.m_EffectIndex + i]);
            }

            // Object decorations override the selected base style, while
            // explicitly authored inline decorations keep their precedence.
            if ((object_style.m_Decoration.m_Flags & TEXT_RESOLVED_DECORATION_UNDERLINE) &&
                !(span.m_InlineDecorationFlags & TEXT_RESOLVED_DECORATION_UNDERLINE))
            {
                span.m_UnderlinePattern = object_style.m_Decoration.m_UnderlinePattern;
            }
            if ((object_style.m_Decoration.m_Flags & TEXT_RESOLVED_DECORATION_STRIKE) &&
                !(span.m_InlineDecorationFlags & TEXT_RESOLVED_DECORATION_STRIKE))
            {
                span.m_StrikePattern = object_style.m_Decoration.m_StrikePattern;
            }
            span.m_DecorationFlags |= object_style.m_Decoration.m_Flags;

            span.m_EffectIndex = (uint16_t)effect_start;
            span.m_EffectCount = (uint16_t)(layout->m_SpanEffects.Size() - effect_start);

            if (layout->m_ResolvedSpans.Full())
            {
                layout->m_ResolvedSpans.OffsetCapacity(1);
            }

            previous_span = glyph.m_MarkupSpanIndex;
            previous_object = object_index;
            previous_result = (uint16_t)layout->m_ResolvedSpans.Size();
            layout->m_ResolvedSpans.Push(span);
            glyph.m_MarkupSpanIndex = previous_result;
        }
    }

    layout->m_NamedStyleRevision = revision;

    return true;
}

static uint8_t GetGlyphDecorationPattern(HTextLayout layout, uint32_t glyph_index, uint8_t flag)
{
    const uint16_t span_index = layout->m_Glyphs[glyph_index].m_MarkupSpanIndex;
    if (span_index < layout->m_ResolvedSpans.Size())
    {
        const TextResolvedSpan& span = layout->m_ResolvedSpans[span_index];
        if (span.m_DecorationFlags & flag)
        {
            return flag == TEXT_RESOLVED_DECORATION_UNDERLINE ? span.m_UnderlinePattern : span.m_StrikePattern;
        }
    }
    return UINT8_MAX;
}

static void RefreshDecorations(HTextLayout layout)
{
    layout->m_Decorations.SetSize(0);
    for (uint32_t i = 0; i < layout->m_DecorationSources.Size(); ++i)
    {
        const TextDecorationSource& source = layout->m_DecorationSources[i];
        const TextDecoration& original = source.m_Decoration;
        const uint32_t source_end = original.m_GlyphStart + original.m_GlyphCount;
        float source_x0 = INFINITY;
        float source_x1 = -INFINITY;
        for (uint32_t j = original.m_GlyphStart; j < source_end; ++j)
        {
            const TextGlyph& glyph = layout->m_Glyphs[j];
            source_x0 = fminf(source_x0, fminf(glyph.m_X, glyph.m_X + glyph.m_Advance));
            source_x1 = fmaxf(source_x1, fmaxf(glyph.m_X, glyph.m_X + glyph.m_Advance));
        }

        uint32_t start = original.m_GlyphStart;
        while (start < source_end)
        {
            const uint8_t pattern = GetGlyphDecorationPattern(layout, start, source.m_Flag);
            if (pattern == UINT8_MAX)
            {
                ++start;
                continue;
            }

            uint32_t end = start;
            float x0 = INFINITY;
            float x1 = -INFINITY;
            do
            {
                const TextGlyph& glyph = layout->m_Glyphs[end++];
                x0 = fminf(x0, fminf(glyph.m_X, glyph.m_X + glyph.m_Advance));
                x1 = fmaxf(x1, fmaxf(glyph.m_X, glyph.m_X + glyph.m_Advance));
            } while (end < source_end && GetGlyphDecorationPattern(layout, end, source.m_Flag) == pattern);

            TextDecoration decoration = original;
            decoration.m_Pattern = pattern;
            if (start != original.m_GlyphStart || end != source_end)
            {
                // Preserve the shaper's inset and pattern phase when adjacent
                // objects select different decorations within the same run.
                const float original_end = original.m_X + original.m_Length;
                decoration.m_X = fminf(original_end, original.m_X + x0 - source_x0);
                decoration.m_Length = fmaxf(0.0f, original_end - (source_x1 - x1) - decoration.m_X);
                decoration.m_PatternOffset += decoration.m_X - original.m_X;
                decoration.m_GlyphStart = start;
                decoration.m_GlyphCount = (uint16_t)(end - start);
            }
            if (layout->m_Decorations.Full())
            {
                layout->m_Decorations.OffsetCapacity(8);
            }
            layout->m_Decorations.Push(decoration);
            start = end;
        }
    }
}

static bool ComputeHasAnimatedEffects(HTextLayout layout)
{
    if (layout->m_SpanEffects.Empty())
    {
        return false;
    }

    // Style resolution can leave spans that no glyph uses.
    uint16_t previous_span_index = MARKUP_INVALID_INDEX;
    for (uint32_t i = 0; i < layout->m_Glyphs.Size(); ++i)
    {
        const uint16_t span_index = layout->m_Glyphs[i].m_MarkupSpanIndex;
        if (span_index == previous_span_index || span_index >= layout->m_ResolvedSpans.Size())
        {
            continue;
        }

        previous_span_index = span_index;

        const TextResolvedSpan& span = layout->m_ResolvedSpans[span_index];
        const TextEffect*       gradient_effect = 0;
        for (uint32_t j = 0; j < span.m_EffectCount; ++j)
        {
            const TextEffect& effect = layout->m_Effects[layout->m_SpanEffects[span.m_EffectIndex + j]];
            if ((effect.m_Type == TEXT_EFFECT_WAVE && effect.m_Wave.m_Hz != 0.0f && effect.m_Wave.m_Amplitude != 0.0f) ||
                (effect.m_Type == TEXT_EFFECT_SHAKE && effect.m_Shake.m_Hz != 0.0f && effect.m_Shake.m_Amplitude > 0.0f))
            {
                return true;
            }

            if (effect.m_Type == TEXT_EFFECT_GRADIENT && effect.m_TextLength != 0)
            {
                gradient_effect = &effect;
            }
        }

        // Match rendering precedence: only the last gradient affects a span.
        if (gradient_effect)
        {
            const TextGradientEffect& gradient = gradient_effect->m_Gradient;
            if (gradient.m_Hz != 0.0f &&
                (gradient.m_Mode != TEXT_GRADIENT_MODE_SPATIAL || gradient.m_Color.m_Type != FONT_COLOR_EFFECT_COLOR))
            {
                return true;
            }
        }
    }

    return false;
}

static void DestroyDrawLayout(HTextLayout layout)
{
    delete layout;
}

static void InvalidateDrawLayout(HTextLayout layout)
{
    if (layout->m_DrawLayout)
    {
        TextLayoutRelease(layout->m_DrawLayout);
        layout->m_DrawLayout = 0;
    }
}

bool TextLayoutRefreshObjectStyles(HTextLayout layout)
{
    // Frozen layouts must never read live styles or rewrite captured glyphs.
    if (layout->m_IsFrozen)
    {
        return false;
    }

    const bool changed = RefreshObjectStyles(layout, true);

    if (changed)
    {
        InvalidateDrawLayout(layout);
        layout->m_HasAnimatedEffects = ComputeHasAnimatedEffects(layout);
        RefreshDecorations(layout);
        TextLayoutInitializeDecorationGeometry(layout, false);
    }

    return changed;
}

template <typename T>
static bool CopyDrawArray(dmArray<T>& dst, const dmArray<T>& src)
{
    dst.SetCapacity(src.Size());
    if (dst.Capacity() != src.Size())
    {
        return false;
    }

    dst.PushArray(src.Begin(), src.Size());
    return true;
}

void TextLayoutFreezeIfStatic(HTextLayout layout)
{
    // Objects can change styles. Effects and decorations can need per-draw
    // scratch space for gradients and curved text.
    layout->m_IsFrozen = layout->m_Objects.Empty() && layout->m_Effects.Empty() && layout->m_Decorations.Empty();
}

bool TextLayoutNeedsStyleRebuild(HTextLayout layout)
{
    // Mutable layouts refresh their styles in place. Replace frozen ones so
    // an earlier frame keeps drawing the style it captured.
    return layout->m_IsFrozen && layout->m_BaseStyleName &&
           layout->m_NamedStyleRevision != FontCollectionGetNamedStyleRevision(layout->m_FontCollection);
}

HTextLayout TextLayoutAcquireDrawLayout(HTextLayout layout)
{
    if (layout->m_IsFrozen)
    {
        TextLayoutAcquire(layout);
        return layout;
    }

    TextLayoutRefreshObjectStyles(layout);
    if (!layout->m_DrawLayout)
    {
        // Keep a resolved copy until styles or animation change. Only the renderer
        // uses its gradient and decoration scratch. Hit testing and object callbacks
        // stay on the original layout.
        HTextLayout draw = new TextLayout();
        draw->m_Destroy = DestroyDrawLayout;
        draw->m_IsFrozen = 1;
        draw->m_RefCount = 1;
        draw->m_FontCollection = layout->m_FontCollection;
        draw->m_UseRichText = layout->m_UseRichText;
        draw->m_HasAnimatedEffects = layout->m_HasAnimatedEffects;
        draw->m_NumValidGlyphs = layout->m_NumValidGlyphs;
        draw->m_Width = layout->m_Width;
        draw->m_Height = layout->m_Height;
        draw->m_MonospacePadding = layout->m_MonospacePadding;
        draw->m_ElapsedTime = layout->m_ElapsedTime;
        if (!CopyDrawArray(draw->m_Glyphs, layout->m_Glyphs) ||
            !CopyDrawArray(draw->m_Lines, layout->m_Lines) ||
            !CopyDrawArray(draw->m_LineOrigins, layout->m_LineOrigins) ||
            !CopyDrawArray(draw->m_Paragraphs, layout->m_Paragraphs) ||
            !CopyDrawArray(draw->m_Styles, layout->m_Styles) ||
            !CopyDrawArray(draw->m_StyleOverrideFlags, layout->m_StyleOverrideFlags) ||
            !CopyDrawArray(draw->m_Effects, layout->m_Effects) ||
            !CopyDrawArray(draw->m_SpanEffects, layout->m_SpanEffects) ||
            !CopyDrawArray(draw->m_ResolvedSpans, layout->m_ResolvedSpans) ||
            !CopyDrawArray(draw->m_Decorations, layout->m_Decorations) ||
            !CopyDrawArray(draw->m_DecorationGeometry, layout->m_DecorationGeometry) ||
            !CopyDrawArray(draw->m_DecorationGeometryOffsets, layout->m_DecorationGeometryOffsets))
        {
            delete draw;
            return 0;
        }

        layout->m_DrawLayout = draw;
    }

    TextLayoutAcquire(layout->m_DrawLayout);
    return layout->m_DrawLayout;
}

void TextLayoutInitializeObjectStyles(HTextLayout layout)
{
    if (layout->m_BaseStyleName && !FontCollectionGetNamedStyle(layout->m_FontCollection, layout->m_BaseStyleName))
    {
        dmLogWarning("Font style '%s' is unavailable; using no base style", dmHashReverseSafe64(layout->m_BaseStyleName));
    }
    layout->m_BaseStyleCount = (uint16_t)layout->m_Styles.Size();
    layout->m_StyleOverrideFlags.SetCapacity(layout->m_Styles.Size());
    layout->m_StyleOverrideFlags.SetSize(layout->m_Styles.Size());
    for (uint32_t i = 0; i < layout->m_Styles.Size(); ++i)
    {
        layout->m_StyleOverrideFlags[i] = layout->m_Styles[i].m_Flags;
    }
    layout->m_BaseEffectCount = (uint16_t)layout->m_Effects.Size();
    layout->m_BaseSpanEffectCount = (uint16_t)layout->m_SpanEffects.Size();
    layout->m_BaseResolvedSpanCount = (uint16_t)layout->m_ResolvedSpans.Size();
    layout->m_ObjectStyleOverrides.SetCapacity(layout->m_Objects.Size());
    layout->m_ObjectStyleOverrides.SetSize(layout->m_Objects.Size());

    if (!layout->m_ObjectStyleOverrides.Empty())
    {
        memset(layout->m_ObjectStyleOverrides.Begin(), 0, layout->m_ObjectStyleOverrides.Size() * sizeof(dmhash_t));
    }

    // Preserve inline spans even without a selected style: any named-style
    // update in the font collection can trigger a refresh of this layout.
    for (uint32_t i = 0; i < layout->m_Glyphs.Size(); ++i)
    {
        layout->m_Glyphs[i].m_BaseStyleIndex = layout->m_Glyphs[i].m_StyleIndex;
        layout->m_Glyphs[i].m_BaseMarkupSpanIndex = layout->m_Glyphs[i].m_MarkupSpanIndex;
    }

    if (layout->m_Objects.Empty() && !layout->m_BaseStyleName)
    {
        layout->m_NamedStyleRevision = FontCollectionGetNamedStyleRevision(layout->m_FontCollection);
    }
    else
    {
        layout->m_NamedStyleRevision = 0xffffffff;
        RefreshObjectStyles(layout, false);
    }

    layout->m_HasAnimatedEffects = ComputeHasAnimatedEffects(layout);
    RefreshDecorations(layout);
}

uint8_t TextLayoutSetObjectStyle(HTextLayout layout, uint64_t object_id, dmhash_t style)
{
    if (!layout || !object_id)
    {
        return 0;
    }

    bool changed = false;

    for (uint32_t i = 0; i < layout->m_Objects.Size(); ++i)
    {
        const TextLayoutObject& object = layout->m_Objects[i];

        if (object.m_Id != object_id)
        {
            continue;
        }

        if (layout->m_ObjectStyleOverrides[i] != style)
        {
            layout->m_ObjectStyleOverrides[i] = style;
            changed = true;
        }
    }

    if (changed)
    {
        layout->m_NamedStyleRevision = 0xffffffff;
        TextLayoutRefreshObjectStyles(layout);
    }

    return changed;
}

void TextLayoutAdoptResolvedMarkup(HTextLayout layout, ResolvedMarkup* resolved, TextLayoutSettings* settings, uint32_t text_length)
{
    if (resolved)
    {
        layout->m_Styles.Swap(resolved->m_Styles);
        layout->m_Effects.Swap(resolved->m_Effects);
        layout->m_SpanEffects.Swap(resolved->m_SpanEffects);
        layout->m_ResolvedSpans.Swap(resolved->m_Spans);
        layout->m_ObjectSource.Swap(resolved->m_ObjectSource);
        layout->m_Objects.Swap(resolved->m_Objects);
        layout->m_ObjectAttributes.Swap(resolved->m_ObjectAttributes);
        layout->m_ReleaseObject = settings->m_ReleaseObject;
        layout->m_ObjectContext = settings->m_ObjectContext;
        return;
    }

    TextRenderStyle style = {};
    style.m_FontSize = ResolveFontSize(FontCollectionGetNamedStyle(layout->m_FontCollection, layout->m_BaseStyleName), settings->m_Size);
    if (style.m_FontSize != settings->m_Size)
    {
        style.m_Flags |= TEXT_RENDER_STYLE_FONT_SIZE;
    }
    layout->m_Styles.EnsureSize(1);
    layout->m_Styles[0] = style;
    TextResolvedSpan span = {};
    span.m_TextLength = text_length;
    span.m_EffectIndex = MARKUP_INVALID_INDEX;
    const TextNamedStyleDecoration* decoration = FontCollectionGetNamedStyleDecoration(layout->m_FontCollection, settings->m_BaseStyle);
    if (decoration)
    {
        span.m_DecorationFlags = decoration->m_Flags;
        span.m_UnderlinePattern = decoration->m_UnderlinePattern;
        span.m_StrikePattern = decoration->m_StrikePattern;
    }
    layout->m_ResolvedSpans.EnsureSize(1);
    layout->m_ResolvedSpans[0] = span;
}

void TextLayoutReleaseObjects(HTextLayout layout)
{
    if (layout->m_ReleaseObject)
    {
        for (uint32_t i = 0; i < layout->m_Objects.Size(); ++i)
        {
            const TextLayoutObject& object = layout->m_Objects[i];

            if (object.m_Tag == TAG_SPRITE)
            {
                layout->m_ReleaseObject(layout->m_ObjectContext, &object);
            }
        }
    }
}

void TextLayoutGetBounds(HTextLayout layout, float* width, float* height)
{
    *width = layout->m_Width;
    *height = layout->m_Height;
}

static float TextLayoutOffsetX(uint32_t align, float width)
{
    if (align == 1)
    {
        return width * 0.5f;
    }

    if (align == 2)
    {
        return width;
    }

    return 0.0f;
}

static float TextLayoutOffsetY(uint32_t align, float height, float layout_height)
{
    if (align == 1)
    {
        return (height - layout_height) * 0.5f;
    }

    if (align == 2)
    {
        return 0.0f;
    }

    return height - layout_height;
}

static uint32_t TextLayoutResolveAlign(uint32_t align, TextDirection direction)
{
    if (direction == TEXT_DIRECTION_RTL)
    {
        if (align == 0)
        {
            return 2;
        }

        if (align == 2)
        {
            return 0;
        }
    }

    return align;
}

// Layout objects are source-ordered nested intervals. Assign each text offset
// to its innermost object, then propagate bounds to parents in reverse order.
struct TextLayoutObjectSweepEntry
{
    uint32_t m_TextEnd;
    uint16_t m_ObjectIndex;
};

static void TextLayoutBuildHitTestObjects(HTextLayout layout, uint32_t text_length, dmArray<uint16_t>* text_objects)
{
    const TextLayoutObject* objects = layout->m_Objects.Begin();
    const uint32_t          object_count = layout->m_Objects.Size();

    text_objects->SetCapacity(text_length);
    text_objects->SetSize(text_length);

    dmArray<TextLayoutObjectSweepEntry> active_objects;
    active_objects.SetCapacity(object_count);
    uint32_t object_index = 0;

    for (uint32_t text_offset = 0; text_offset < text_length; ++text_offset)
    {
        while (!active_objects.Empty() && active_objects.Back().m_TextEnd <= text_offset)
        {
            active_objects.Pop();
        }

        while (object_index < object_count && objects[object_index].m_TextOffset <= text_offset)
        {
            const TextLayoutObject& object = objects[object_index];

            if (object.m_TextLength != 0)
            {
                layout->m_ObjectBounds[object_index].m_Parent = active_objects.Empty() ? MARKUP_INVALID_INDEX : active_objects.Back().m_ObjectIndex;
                TextLayoutObjectSweepEntry entry;
                entry.m_TextEnd = object.m_TextOffset + object.m_TextLength;
                entry.m_ObjectIndex = (uint16_t)object_index;
                active_objects.Push(entry);
            }

            ++object_index;
        }

        (*text_objects)[text_offset] = active_objects.Empty() ? MARKUP_INVALID_INDEX : active_objects.Back().m_ObjectIndex;
    }
}

static void ExpandObjectBounds(TextLayoutObjectBounds* bounds, float min_x, float min_y, float max_x, float max_y)
{
    bounds->m_MinX = fminf(bounds->m_MinX, min_x);
    bounds->m_MinY = fminf(bounds->m_MinY, min_y);
    bounds->m_MaxX = fmaxf(bounds->m_MaxX, max_x);
    bounds->m_MaxY = fmaxf(bounds->m_MaxY, max_y);
}

static void ExpandGlyphHitBounds(TextLayoutObjectBounds* bounds, const TextGlyph& glyph, float x, float y, float baseline, float font_size)
{
    if (glyph.m_Flags & TEXT_GLYPH_FLAG_OBJECT)
    {
        const float bottom = baseline - glyph.m_Height * 0.2f;
        ExpandObjectBounds(bounds, x, bottom, x + glyph.m_Width, bottom + glyph.m_Height);
        return;
    }

    // Use layout metrics so whitespace is interactive and hover effects
    // cannot displace the bounds that triggered the style transition.
    const float glyph_size = font_size * glyph.m_RenderScale;
    const float scale = FontGetScaleFromSize(glyph.m_Font, glyph_size);
    const float ascent = FontGetAscent(glyph.m_Font, scale);
    const float descent = fabsf(FontGetDescent(glyph.m_Font, scale));
    const float width = fmaxf(glyph.m_Width, glyph_size * 0.35f);
    ExpandObjectBounds(bounds, x + fminf(0.0f, glyph.m_Advance), y - descent, x + fmaxf(width, glyph.m_Advance), y + ascent);
}

static void TextLayoutUpdateObjectBounds(HTextLayout layout, const TextLayoutHitTestParams& params)
{
    const TextLayoutHitTestParams& cached = layout->m_ObjectBoundsParams;
    const uint32_t                 object_count = layout->m_Objects.Size();
    if (layout->m_ObjectBounds.Size() == object_count &&
        cached.m_Width == params.m_Width && cached.m_Height == params.m_Height &&
        cached.m_FontSize == params.m_FontSize && cached.m_MonospacePadding == params.m_MonospacePadding &&
        cached.m_Align == params.m_Align && cached.m_VAlign == params.m_VAlign)
    {
        return;
    }

    layout->m_ObjectBounds.EnsureSize(object_count);
    layout->m_ObjectBoundsParams = params;
    uint32_t text_length = 0;
    for (uint32_t i = 0; i < object_count; ++i)
    {
        TextLayoutObjectBounds& bounds = layout->m_ObjectBounds[i];
        bounds.m_MinX = bounds.m_MinY = INFINITY;
        bounds.m_MaxX = bounds.m_MaxY = -INFINITY;
        bounds.m_Parent = MARKUP_INVALID_INDEX;
        const TextLayoutObject& object = layout->m_Objects[i];
        const uint32_t          object_end = object.m_TextOffset + object.m_TextLength;
        text_length = text_length > object_end ? text_length : object_end;
    }

    dmArray<uint16_t> text_objects;
    TextLayoutBuildHitTestObjects(layout, text_length, &text_objects);

    const TextGlyph*     glyphs = layout->m_Glyphs.Begin();
    const TextLine*      lines = layout->m_Lines.Begin();
    const TextParagraph* paragraphs = layout->m_Paragraphs.Begin();
    const float          layout_y = TextLayoutOffsetY(params.m_VAlign, params.m_Height, layout->m_Height);

    for (uint32_t line_index = 0; line_index < layout->m_Lines.Size(); ++line_index)
    {
        const TextLine& line = lines[line_index];
        if (line.m_Length == 0)
        {
            continue;
        }

        const float first_x = TextLayoutGetLineOriginX(layout, line_index);
        const float first_y = glyphs[line.m_Index].m_Y;

        const uint32_t align = TextLayoutResolveAlign(params.m_Align, paragraphs[line.m_ParagraphIndex].m_Direction);
        const float    line_x = TextLayoutOffsetX(align, params.m_Width) - TextLayoutOffsetX(align, line.m_Width) - params.m_MonospacePadding * 0.5f;
        const float    line_y = layout_y + line.m_Baseline;

        for (uint32_t i = line.m_Index; i < line.m_Index + line.m_Length; ++i)
        {
            const TextGlyph& glyph = glyphs[i];
            const uint16_t   object_index = glyph.m_Cluster < text_objects.Size() ? text_objects[glyph.m_Cluster] : MARKUP_INVALID_INDEX;
            if (object_index == MARKUP_INVALID_INDEX)
            {
                continue;
            }

            TextLayoutObjectBounds* bounds = &layout->m_ObjectBounds[object_index];
            const float             x = line_x + glyph.m_X - first_x;
            const float             y = line_y + glyph.m_Y - first_y;
            ExpandGlyphHitBounds(bounds, glyph, x, y, line_y, params.m_FontSize);
        }
    }

    for (uint32_t i = object_count; i-- > 0;)
    {
        const TextLayoutObjectBounds& bounds = layout->m_ObjectBounds[i];
        if (bounds.m_Parent != MARKUP_INVALID_INDEX)
        {
            ExpandObjectBounds(&layout->m_ObjectBounds[bounds.m_Parent], bounds.m_MinX, bounds.m_MinY, bounds.m_MaxX, bounds.m_MaxY);
        }
    }
}

static bool HitTestProjectedBounds(const TextLayoutObjectBounds& bounds, const dmVMath::Matrix4& transform, float x, float y)
{
    const dmVMath::Vector4 origin = transform * dmVMath::Point3(bounds.m_MinX, bounds.m_MinY, 0.0f);
    const dmVMath::Vector4 right = transform.getCol0() * (bounds.m_MaxX - bounds.m_MinX);
    const dmVMath::Vector4 up = transform.getCol1() * (bounds.m_MaxY - bounds.m_MinY);
    const float            determinant = right.getX() * up.getY() - right.getY() * up.getX();
    if (determinant == 0.0f)
    {
        return false;
    }
    const float dx = x - origin.getX();
    const float dy = y - origin.getY();
    const float u = (dx * up.getY() - dy * up.getX()) / determinant;
    const float v = (right.getX() * dy - right.getY() * dx) / determinant;
    return u >= 0.0f && u <= 1.0f && v >= 0.0f && v <= 1.0f;
}

// Picking uses the same rigid cluster frames as rendering. Projecting their
// bounds also handles signed radii, overlapping paths and depth without a global inverse.
static uint32_t HitTestLayoutClusters(HTextLayout layout, const TextLayoutHitTestParams& params, bool objects_only)
{
    const TextGlyph*       glyphs = TextLayoutGetGlyphs(layout);
    const TextLine*        lines = TextLayoutGetLines(layout);
    const TextParagraph*   paragraphs = TextLayoutGetParagraphs(layout);
    const float            layout_y = TextLayoutOffsetY(params.m_VAlign, params.m_Height, layout->m_Height);
    const dmVMath::Matrix4 transform = params.m_Transform ? *params.m_Transform : dmVMath::Matrix4::identity();
    FontTextArc            arc;
    const bool             use_arc = !params.m_Curve && FontPrepareTextArc(layout, params.m_Width, params.m_Height, params.m_Align, params.m_VAlign, params.m_MonospacePadding, params.m_ArcRadius, params.m_ArcAngle, &arc);
    uint32_t               hit_object = UINT32_MAX;
    for (uint32_t line_index = 0; line_index < layout->m_Lines.Size(); ++line_index)
    {
        const TextLine& line = lines[line_index];
        if (line.m_Length == 0)
        {
            continue;
        }
        const float    first_x = TextLayoutGetLineOriginX(layout, line_index);
        const float    first_y = glyphs[line.m_Index].m_Y;
        const uint32_t align = TextLayoutResolveAlign(params.m_Align, paragraphs[line.m_ParagraphIndex].m_Direction);
        const float    line_x = TextLayoutOffsetX(align, params.m_Width) - TextLayoutOffsetX(align, line.m_Width) - params.m_MonospacePadding * 0.5f;
        const float    baseline = layout_y + line.m_Baseline;
        for (uint32_t start = line.m_Index; start < line.m_Index + line.m_Length;)
        {
            uint32_t               end;
            const float            pivot = FontGetTextClusterPivot(glyphs, &line, start, line_x, first_x, &end);
            TextLayoutObjectBounds bounds;
            bounds.m_MinX = bounds.m_MinY = INFINITY;
            bounds.m_MaxX = bounds.m_MaxY = -INFINITY;
            for (uint32_t i = start; i < end; ++i)
            {
                const TextGlyph& glyph = glyphs[i];
                ExpandGlyphHitBounds(&bounds, glyph, line_x + glyph.m_X - first_x, baseline + glyph.m_Y - first_y, baseline, params.m_FontSize);
            }
            dmVMath::Matrix4 cluster_transform = transform;
            if (params.m_Curve)
            {
                cluster_transform = transform * FontTextCurveGetTransform(params.m_Curve, pivot, layout_y + lines[0].m_Baseline);
            }
            else if (use_arc)
            {
                FontGetTextArcTransform(&arc, pivot, baseline, (float*)&cluster_transform);
                cluster_transform = transform * cluster_transform;
            }
            if (HitTestProjectedBounds(bounds, cluster_transform, params.m_X, params.m_Y))
            {
                if (!objects_only)
                {
                    return start;
                }
                const uint32_t cluster = glyphs[start].m_Cluster;
                for (uint32_t i = layout->m_Objects.Size(); i-- > 0;)
                {
                    const TextLayoutObject& object = layout->m_Objects[i];
                    if ((params.m_Tag == 0 || object.m_Tag == params.m_Tag) &&
                        cluster >= object.m_TextOffset && cluster < object.m_TextOffset + object.m_TextLength)
                    {
                        hit_object = hit_object == UINT32_MAX ? i : dmMath::Max(hit_object, i);
                        break;
                    }
                }
            }
            start = end;
        }
    }
    return hit_object;
}

bool TextLayoutHitTestText(HTextLayout layout, const TextLayoutHitTestParams& params)
{
    if (!layout)
    {
        return false;
    }
    TextLayoutRefreshObjectStyles(layout);
    return HitTestLayoutClusters(layout, params, false) != UINT32_MAX;
}

uint32_t TextLayoutHitTestObject(HTextLayout layout, const TextLayoutHitTestParams& params)
{
    if (!layout || layout->m_Objects.Empty())
    {
        return UINT32_MAX;
    }

    TextLayoutRefreshObjectStyles(layout);
    if (params.m_Curve || params.m_ArcAngle != 0.0f)
    {
        return HitTestLayoutClusters(layout, params, true);
    }
    TextLayoutUpdateObjectBounds(layout, params);

    for (uint32_t i = layout->m_Objects.Size(); i-- > 0;)
    {
        const TextLayoutObject&       object = layout->m_Objects[i];
        const TextLayoutObjectBounds& bounds = layout->m_ObjectBounds[i];
        if ((params.m_Tag == 0 || object.m_Tag == params.m_Tag) &&
            params.m_X >= bounds.m_MinX && params.m_X <= bounds.m_MaxX &&
            params.m_Y >= bounds.m_MinY && params.m_Y <= bounds.m_MaxY)
        {
            return i;
        }
    }

    return UINT32_MAX;
}

void TextLayoutAcquire(HTextLayout layout)
{
    assert(layout);
    dmAtomicIncrement32(&layout->m_RefCount);
}

void TextLayoutRelease(HTextLayout layout)
{
    assert(layout);
    if (dmAtomicDecrement32(&layout->m_RefCount) == 1)
    {
        InvalidateDrawLayout(layout);
        layout->m_Destroy(layout);
    }
}

void TextLayoutUpdateCached(HTextLayout layout, float dt, double* frozen_time)
{
    if (!layout->m_IsFrozen)
    {
        TextLayoutUpdate(layout, dt);
    }
    else if (dt > 0.0f && isfinite(dt))
    {
        *frozen_time += dt;
    }
}

void TextLayoutUpdate(HTextLayout layout, float delta_time)
{
    assert(layout);
    if (layout->m_IsFrozen)
    {
        return;
    }

    TextLayoutRefreshObjectStyles(layout);

    if (delta_time > 0.0f && isfinite(delta_time))
    {
        layout->m_ElapsedTime += delta_time;
        if (layout->m_DrawLayout && layout->m_HasAnimatedEffects)
        {
            // Once the last frame has retired, only this cache holds a reference.
            // Reuse the resolved glyphs and update just the animation time.
            if (dmAtomicGet32(&layout->m_DrawLayout->m_RefCount) == 1)
            {
                layout->m_DrawLayout->m_ElapsedTime = layout->m_ElapsedTime;
            }
            else
            {
                InvalidateDrawLayout(layout);
            }
        }
    }
}

void TextLayoutFinalizeLineBaselines(HTextLayout layout, TextLayoutSettings* settings)
{
    TextLine* lines = layout->m_Lines.Begin();
    TextGlyph* glyphs = layout->m_Glyphs.Begin();
    HFont default_font = FontCollectionGetFont(layout->m_FontCollection, 0);
    const float default_scale = FontGetScaleFromSize(default_font, settings->m_Size);
    const float default_ascent = FontGetAscent(default_font, default_scale);
    const float default_descent = fabsf(FontGetDescent(default_font, default_scale));
    float layout_height = 0.0f;
    float last_line_height = 0.0f;
    HFont measured_font = 0;
    float measured_render_scale = 0.0f;
    float measured_ascent = 0.0f;
    float measured_descent = 0.0f;

    for (uint32_t line_index = 0; line_index < layout->m_Lines.Size(); ++line_index)
    {
        TextLine& line = lines[line_index];
        float line_ascent = 0.0f;
        float line_descent = 0.0f;

        // The first glyph establishes the maxima so a negative ascent is preserved.
        for (uint32_t glyph_index = line.m_Index; glyph_index < line.m_Index + line.m_Length; ++glyph_index)
        {
            const TextGlyph& glyph = glyphs[glyph_index];

            if (glyph.m_Flags & TEXT_GLYPH_FLAG_OBJECT)
            {
                line_ascent = glyph_index == line.m_Index ? glyph.m_Height * 0.8f : fmaxf(line_ascent, glyph.m_Height * 0.8f);
                line_descent = glyph_index == line.m_Index ? glyph.m_Height * 0.2f : fmaxf(line_descent, glyph.m_Height * 0.2f);
                continue;
            }

            if (measured_font != glyph.m_Font || measured_render_scale != glyph.m_RenderScale)
            {
                const float font_scale = FontGetScaleFromSize(glyph.m_Font, settings->m_Size) * glyph.m_RenderScale;
                measured_font = glyph.m_Font;
                measured_render_scale = glyph.m_RenderScale;
                measured_ascent = FontGetAscent(glyph.m_Font, font_scale);
                measured_descent = fabsf(FontGetDescent(glyph.m_Font, font_scale));
            }

            line_ascent = glyph_index == line.m_Index ? measured_ascent : fmaxf(line_ascent, measured_ascent);
            line_descent = glyph_index == line.m_Index ? measured_descent : fmaxf(line_descent, measured_descent);
        }

        if (line_ascent == 0.0f && line_descent == 0.0f)
        {
            line_ascent = default_ascent;
            line_descent = default_descent;
        }

        last_line_height = line_ascent + line_descent;
        line.m_Baseline = layout_height + line_ascent;
        layout_height += last_line_height * settings->m_Leading;
    }

    if (!layout->m_Lines.Empty())
    {
        layout_height -= last_line_height * (settings->m_Leading - 1.0f);
    }

    for (uint32_t line_index = 0; line_index < layout->m_Lines.Size(); ++line_index)
    {
        lines[line_index].m_Baseline = layout_height - lines[line_index].m_Baseline;
    }

    layout->m_Height = layout_height;
}

uint32_t TextToCodePoints(const char* text, dmArray<uint32_t>& codepoints)
{
    const char* safe_text = text ? text : "";
    uint32_t len = dmUtf8::StrLen(safe_text);
    if (codepoints.Capacity() < len)
    {
        codepoints.SetCapacity(len);
    }
    codepoints.SetSize(0);

    const char* cursor = safe_text;
    while (uint32_t c = dmUtf8::NextChar(&cursor))
    {
        // StrLen skips leading continuation bytes that NextChar still decodes.
        if (codepoints.Full())
        {
            codepoints.OffsetCapacity(1);
        }
        codepoints.Push(c);
    }
    return codepoints.Size();
}

TextResult TextLayoutCreate(HFontCollection collection,
                            uint32_t* codepoints, uint32_t num_codepoints,
                            TextLayoutSettings* settings, HTextLayout* outlayout)
{
    DM_MEMORY_SCOPE("Font/Layout");
#if defined(FONT_USE_SKRIBIDI)
    TextLayoutType layout_type = FontCollectionGetLayoutType(collection);
    if (layout_type == TEXT_LAYOUT_TYPE_FULL)
    {
        return TextLayoutSkribidiCreate(collection, codepoints, num_codepoints, settings, outlayout);
    }
#endif
    return TextLayoutLegacyCreate(collection, codepoints, num_codepoints, settings, outlayout);
}

TextResult TextLayoutCreateMarkup(HFontCollection collection, HMarkup markup,
                                  TextLayoutSettings* settings, HTextLayout* outlayout)
{
    DM_MEMORY_SCOPE("Font/Layout");
#if defined(FONT_USE_SKRIBIDI)
    if (FontCollectionGetLayoutType(collection) == TEXT_LAYOUT_TYPE_FULL)
    {
        return TextLayoutSkribidiCreateMarkup(collection, markup, settings, outlayout);
    }
#endif

    return TextLayoutLegacyCreateMarkup(collection, markup, settings, outlayout);
}

// Render resolved styles and effects even when the markup parser is excluded.
static float MirroredWrap(float value)
{
    value = value - floorf(value * 0.5f) * 2.0f;

    return value <= 1.0f ? value : 2.0f - value;
}

static float Clamp01(float value)
{
    if (value < 0.0f)
    {
        return 0.0f;
    }

    if (value > 1.0f)
    {
        return 1.0f;
    }

    return value;
}

static void ApplyGradientColor(float color[4], const TextGradientEffect& gradient, float x, float y)
{
    for (uint32_t i = 0; i < 4; ++i)
    {
        const float bottom = gradient.m_Corners.m_BottomLeft[i] + (gradient.m_Corners.m_BottomRight[i] - gradient.m_Corners.m_BottomLeft[i]) * x;
        const float top = gradient.m_Corners.m_TopLeft[i] + (gradient.m_Corners.m_TopRight[i] - gradient.m_Corners.m_TopLeft[i]) * x;
        const float value = bottom + (top - bottom) * y;
        color[i] = i == 3 ? fminf(color[i], value) : value;
    }
}

static uint32_t MixHash(uint32_t value)
{
    value ^= value >> 16;
    value *= 0x7feb352dU;
    value ^= value >> 15;
    value *= 0x846ca68bU;

    return value ^ (value >> 16);
}

static float ShakeAngle(uint32_t effect_index, uint32_t glyph_key, uint32_t tick)
{
    const uint32_t hash = MixHash(glyph_key ^ MixHash(effect_index + 0x9e3779b9U) ^ MixHash(tick));

    return (hash & 0x00ffffffU) * (6.28318530717958647692f / 16777216.0f);
}

// Initializes render data from the glyph's static style before applying effects.
static void InitializeGlyphRenderData(const TextRenderStyle* style, const float base_color[4], TextGlyphRenderData* data)
{
    TextGlyphFaceColors* colors = &data->m_FaceColors;
    data->m_OffsetX = 0.0f;
    data->m_OffsetY = 0.0f;
    data->m_OutlineWidth = style ? style->m_OutlineWidth : 0.0f;
    data->m_ShadowX = style ? style->m_ShadowX : 0.0f;
    data->m_ShadowY = style ? style->m_ShadowY : 0.0f;
    data->m_ShadowBlur = style ? style->m_ShadowBlur : 0.0f;
    data->m_StyleFlags = style ? style->m_Flags : 0;

    for (uint32_t channel = 0; channel < 4; ++channel)
    {
        float value = base_color[channel];

        if (style && (style->m_Flags & TEXT_RENDER_STYLE_FACE_COLOR))
        {
            value = channel == 3 ? fminf(value, style->m_FaceColor[channel]) : style->m_FaceColor[channel];
        }

        colors->m_BottomLeft[channel] = value;
        colors->m_BottomRight[channel] = value;
        colors->m_TopLeft[channel] = value;
        colors->m_TopRight[channel] = value;
        data->m_OutlineColor[channel] = style && (style->m_Flags & TEXT_RENDER_STYLE_OUTLINE_COLOR) ? style->m_OutlineColor[channel] : 1.0f;
        data->m_ShadowColor[channel] = style && (style->m_Flags & TEXT_RENDER_STYLE_SHADOW_COLOR) ? style->m_ShadowColor[channel] : 1.0f;
    }

    if (style && (style->m_Flags & TEXT_RENDER_STYLE_OUTLINE_ALPHA))
    {
        data->m_OutlineColor[3] = style->m_OutlineAlpha;
    }
    if (style && (style->m_Flags & TEXT_RENDER_STYLE_SHADOW_ALPHA))
    {
        data->m_ShadowColor[3] = style->m_ShadowAlpha;
    }

    if ((data->m_StyleFlags & TEXT_RENDER_STYLE_OUTLINE_WIDTH) && data->m_OutlineWidth <= 0.0f)
    {
        data->m_OutlineColor[3] = 0.0f;
    }
}

// Applies one color sample uniformly to all four glyph corners.
static void ApplyFaceColor(TextGlyphFaceColors* colors, const float sample[4])
{
    for (uint32_t channel = 0; channel < 3; ++channel)
    {
        colors->m_BottomLeft[channel] = sample[channel];
        colors->m_BottomRight[channel] = sample[channel];
        colors->m_TopLeft[channel] = sample[channel];
        colors->m_TopRight[channel] = sample[channel];
    }

    colors->m_BottomLeft[3] = fminf(colors->m_BottomLeft[3], sample[3]);
    colors->m_BottomRight[3] = fminf(colors->m_BottomRight[3], sample[3]);
    colors->m_TopLeft[3] = fminf(colors->m_TopLeft[3], sample[3]);
    colors->m_TopRight[3] = fminf(colors->m_TopRight[3], sample[3]);
}

// Applies a gradient using its fit mode to choose span, glyph, or corner samples.
static void ApplyGradientEffect(const TextLayout* layout, const TextGlyph& glyph, const TextEffect& effect, TextGlyphFaceColors* colors)
{
    const TextGradientEffect& gradient = effect.m_Gradient;
    if (gradient.m_Mode == TEXT_GRADIENT_MODE_SPATIAL)
    {
        return;
    }
    const float animation_t = (float)(layout->m_ElapsedTime * gradient.m_Hz * 2.0);

    if (gradient.m_Fit == TEXT_EFFECT_FIT_SPAN)
    {
        const float first_glyph_center = 0.5f / effect.m_TextLength;
        float       sample_x;

        if (gradient.m_Mode == TEXT_GRADIENT_MODE_HORIZONTAL)
        {
            sample_x = MirroredWrap(fabsf(animation_t));

            if (gradient.m_Hz < 0.0f)
            {
                sample_x = 1.0f - sample_x;
            }
        }
        else
        {
            sample_x = MirroredWrap(first_glyph_center + animation_t);
        }

        const float sample_y = MirroredWrap(0.5f + animation_t);
        float       sample[4] = { 1.0f, 1.0f, 1.0f, 1.0f };
        ApplyGradientColor(sample, gradient, sample_x, sample_y);
        ApplyFaceColor(colors, sample);

        return;
    }

    if (gradient.m_Fit == TEXT_EFFECT_FIT_GLYPH && gradient.m_Mode == TEXT_GRADIENT_MODE_HORIZONTAL)
    {
        const float glyph_center = ((float)((int64_t)glyph.m_Cluster - effect.m_TextOffset) + 0.5f) / effect.m_TextLength;
        const float sample_x = MirroredWrap(glyph_center + animation_t);
        float       sample[4] = { 1.0f, 1.0f, 1.0f, 1.0f };
        ApplyGradientColor(sample, gradient, sample_x, 0.5f);
        ApplyFaceColor(colors, sample);

        return;
    }

    const bool  fit_text = gradient.m_Fit == TEXT_EFFECT_FIT_TEXT;
    const float left_u = fit_text ? Clamp01((float)((int64_t)glyph.m_Cluster - effect.m_TextOffset) / effect.m_TextLength) : 0.0f;
    const float right_u = fit_text ? Clamp01((float)((int64_t)glyph.m_Cluster + 1 - effect.m_TextOffset) / effect.m_TextLength) : 1.0f;
    const float left_t = MirroredWrap(left_u + animation_t);
    const float right_t = MirroredWrap(right_u + animation_t);
    const float bottom_t = MirroredWrap(animation_t);
    const float top_t = MirroredWrap(1.0f + animation_t);
    ApplyGradientColor(colors->m_BottomLeft, gradient, left_t, bottom_t);
    ApplyGradientColor(colors->m_BottomRight, gradient, right_t, bottom_t);
    ApplyGradientColor(colors->m_TopLeft, gradient, left_t, top_t);
    ApplyGradientColor(colors->m_TopRight, gradient, right_t, top_t);
}

// Interpolates deterministic shake samples so motion remains continuous.
static void ApplyShakeEffect(const TextLayout* layout, const TextGlyph& glyph, const TextEffect& effect, uint32_t effect_index, TextGlyphRenderData* data)
{
    const double   tick_time = layout->m_ElapsedTime * effect.m_Shake.m_Hz;
    const double   tick_floor = floor(tick_time);
    const uint32_t tick = (uint32_t)tick_floor;
    const float    t = (float)(tick_time - tick_floor);
    const uint32_t glyph_key = effect.m_Shake.m_Fit == TEXT_EFFECT_FIT_SPAN ? effect.m_TextOffset : glyph.m_Cluster;
    const float    current_angle = ShakeAngle(effect_index, glyph_key, tick);
    const float    next_angle = ShakeAngle(effect_index, glyph_key, tick + 1);
    const float    current_x = sinf(current_angle);
    const float    current_y = cosf(current_angle);
    data->m_OffsetX += (current_x + (sinf(next_angle) - current_x) * t) * effect.m_Shake.m_Amplitude;
    data->m_OffsetY += (current_y + (cosf(next_angle) - current_y) * t) * effect.m_Shake.m_Amplitude;
}

// Applies a sinusoidal vertical offset using either one span phase or per-glyph phases.
static void ApplyWaveEffect(const TextLayout* layout, const TextGlyph& glyph, const TextEffect& effect, TextGlyphRenderData* data)
{
    const float position = effect.m_Wave.m_Fit == TEXT_EFFECT_FIT_SPAN ? 0.0f :
                           (float)((int64_t)glyph.m_Cluster - effect.m_TextOffset);
    const double cycles = layout->m_ElapsedTime * effect.m_Wave.m_Hz;
    const float  t = (float)(cycles - floor(cycles));
    const float  phase = 6.28318530717958647692f * (t + position / effect.m_Wave.m_Wavelength);
    data->m_OffsetY += sinf(phase) * effect.m_Wave.m_Amplitude;
}

void TextLayoutGetGlyphRenderData(HTextLayout layout, const TextGlyph& glyph, const float base_color[4], TextGlyphRenderData* data, bool apply_gradients)
{
    TextLayout* internal = (TextLayout*)layout;
    const TextRenderStyle* style = internal && glyph.m_StyleIndex < internal->m_Styles.Size() ? &internal->m_Styles[glyph.m_StyleIndex] : 0;
    InitializeGlyphRenderData(style, base_color, data);

    if (!internal || glyph.m_MarkupSpanIndex >= internal->m_ResolvedSpans.Size())
    {
        return;
    }

    const TextResolvedSpan& span = internal->m_ResolvedSpans[glyph.m_MarkupSpanIndex];
    const TextEffect*       gradient_effect = 0;

    for (uint32_t i = 0; i < span.m_EffectCount; ++i)
    {
        const uint32_t    effect_index = internal->m_SpanEffects[span.m_EffectIndex + i];
        const TextEffect& effect = internal->m_Effects[effect_index];

        if (effect.m_Type == TEXT_EFFECT_GRADIENT)
        {
            if (apply_gradients && effect.m_TextLength != 0)
            {
                gradient_effect = &effect;
            }

            continue;
        }

        if (effect.m_Type == TEXT_EFFECT_SHAKE)
        {
            if (effect.m_Shake.m_Amplitude > 0.0f)
            {
                ApplyShakeEffect(internal, glyph, effect, effect_index, data);
            }

            continue;
        }

        if (effect.m_Type == TEXT_EFFECT_WAVE && effect.m_Wave.m_Amplitude != 0.0f)
        {
            ApplyWaveEffect(internal, glyph, effect, data);
        }
    }

    // Effects are ordered by precedence. Overridden gradients must not cap the winning gradient's alpha.
    if (gradient_effect)
    {
        ApplyGradientEffect(internal, glyph, *gradient_effect, &data->m_FaceColors);
    }
}

bool TextLayoutHasAnimatedEffects(HTextLayout layout)
{
    return layout->m_HasAnimatedEffects;
}

bool TextLayoutHasMarkupOutline(HTextLayout layout)
{
    if (!layout)
    {
        return false;
    }
    TextLayout* internal = (TextLayout*)layout;
    const uint32_t outline_flags = TEXT_RENDER_STYLE_OUTLINE_COLOR | TEXT_RENDER_STYLE_OUTLINE_WIDTH;

    for (uint32_t i = 0; i < internal->m_Styles.Size(); ++i)
    {
        const TextRenderStyle& style = internal->m_Styles[i];

        if ((style.m_Flags & outline_flags) != 0 &&
            ((style.m_Flags & TEXT_RENDER_STYLE_OUTLINE_WIDTH) == 0 || style.m_OutlineWidth > 0.0f))
        {
            return true;
        }
    }

    return false;
}

float TextLayoutGetMaxMarkupOutlineWidth(HTextLayout layout)
{
    if (!layout)
    {
        return 0.0f;
    }
    TextLayout* internal = (TextLayout*)layout;
    float       width = 0.0f;

    for (uint32_t i = 0; i < internal->m_Styles.Size(); ++i)
    {
        const TextRenderStyle& style = internal->m_Styles[i];

        if (style.m_Flags & TEXT_RENDER_STYLE_OUTLINE_WIDTH)
        {
            width = fmaxf(width, style.m_OutlineWidth);
        }
    }

    return width;
}

bool TextLayoutHasMarkupShadow(HTextLayout layout)
{
    if (!layout)
    {
        return false;
    }
    TextLayout* internal = (TextLayout*)layout;
    const uint32_t shadow_flags = TEXT_RENDER_STYLE_SHADOW_COLOR | TEXT_RENDER_STYLE_SHADOW_X | TEXT_RENDER_STYLE_SHADOW_Y | TEXT_RENDER_STYLE_SHADOW_BLUR;

    for (uint32_t i = 0; i < internal->m_Styles.Size(); ++i)
    {
        if (internal->m_Styles[i].m_Flags & shadow_flags)
        {
            return true;
        }
    }

    return false;
}

void TextLayoutGetGlyphFaceColors(HTextLayout layout, const TextGlyph& glyph, const float base_color[4], TextGlyphFaceColors* colors)
{
    TextGlyphRenderData data;
    TextLayoutGetGlyphRenderData(layout, glyph, base_color, &data, true);
    *colors = data.m_FaceColors;
}
