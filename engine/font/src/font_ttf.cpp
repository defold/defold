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

#include <dmsdk/dlib/array.h>

#include <math.h>
#include <stdlib.h> // free

#include "font_ttf.h"
#include "font_outline.h"
#include "font_sdf.h"
#include "truetype/font_colr.h"

#if defined(FONT_USE_HARFBUZZ)
    #include "harfbuzz/font_harfbuzz.h"

typedef FontHarfbuzz FontImpl;
    #define FontImplDestroy              FontHarfbuzzDestroy
    #define FontImplGetScaleFromSize     FontHarfbuzzGetScaleFromSize
    #define FontImplGetGlyphIndex        FontHarfbuzzGetGlyphIndex
    #define FontImplGetGlyphOutline      FontHarfbuzzGetGlyphOutline
    #define FontImplGetGlyphHMetrics     FontHarfbuzzGetGlyphHMetrics
    #define FontImplGetGlyphBox          FontHarfbuzzGetGlyphBox
    #define FontImplGetOutlineType       FontHarfbuzzGetOutlineType
    #define FontImplGetVerticalMetrics   FontHarfbuzzGetVerticalMetrics
    #define FontImplGetColr              FontHarfbuzzGetColr

#else
    #include "truetype/font_truetype.h"

typedef FontTrueType FontImpl;
    #define FontImplDestroy              FontTrueTypeDestroy
    #define FontImplGetScaleFromSize     FontTrueTypeGetScaleFromSize
    #define FontImplGetGlyphIndex        FontTrueTypeGetGlyphIndex
    #define FontImplGetGlyphOutline      FontTrueTypeGetGlyphOutline
    #define FontImplGetGlyphHMetrics     FontTrueTypeGetGlyphHMetrics
    #define FontImplGetGlyphBox          FontTrueTypeGetGlyphBox
    #define FontImplGetOutlineType       FontTrueTypeGetOutlineType
    #define FontImplGetVerticalMetrics   FontTrueTypeGetVerticalMetrics
    #define FontImplGetColr              FontTrueTypeGetColr
#endif

static inline FontImpl* GetFace(HFont font)
{
    return (FontImpl*)((TTFFont*)font)->m_Face;
}

bool FontOpenFaceTTF(TTFFont* font, const void* data, uint32_t data_size)
{
#if defined(FONT_USE_HARFBUZZ)
    font->m_Face = FontHarfbuzzCreate(data, data_size, 0);
#else
    font->m_Face = FontTrueTypeCreate(data, data_size, 0, true);
#endif
    return font->m_Face != 0;
}

void FontCloseFaceTTF(TTFFont* font)
{
    FontImplDestroy(GetFace(&font->m_Base));
}

bool FontReadFaceMetricsTTF(TTFFont* font)
{
    FontImpl* face = GetFace(&font->m_Base);
    font->m_HasGlyfOutlines = FontImplGetOutlineType(face) == FONT_OUTLINE_TYPE_GLYF;
    return FontImplGetVerticalMetrics(face, &font->m_Ascent, &font->m_Descent, &font->m_LineGap);
}

float FontGetScaleFromSizeTTF(HFont hfont, uint32_t size)
{
    return FontImplGetScaleFromSize(GetFace(hfont), size);
}

uint32_t FontGetGlyphIndexTTF(HFont hfont, uint32_t codepoint)
{
    return FontImplGetGlyphIndex(GetFace(hfont), codepoint);
}

static FontResult GetGlyphOutlineTTF(FontImpl* face, uint32_t glyph_index, FontOutline* outline)
{
    FontResult result = FontImplGetGlyphOutline(face, glyph_index, outline);
    if (result != FONT_RESULT_OK)
    {
        return result;
    }

    result = FontOutlineMakeYMonotonic(outline);
    if (result != FONT_RESULT_OK)
    {
        FontFreeGlyphOutline(outline);
    }

    return result;
}

struct OutlineBuildContext
{
    dmArray<FontCurveCommand> m_Commands;
    bool                      m_Unsupported;

    OutlineBuildContext()
    : m_Unsupported(false)
    {
    }
};

static void EnsureOutlineCapacity(OutlineBuildContext* ctx)
{
    if (ctx->m_Commands.Full())
    {
        ctx->m_Commands.OffsetCapacity(16);
    }
}

static void PushOutlineCommand(OutlineBuildContext* ctx, const FontCurveCommand& command)
{
    EnsureOutlineCapacity(ctx);
    ctx->m_Commands.Push(command);
}

static void OutlineMoveTo(OutlineBuildContext* ctx, float scale, float to_x, float to_y)
{
    FontCurveCommand command;
    memset(&command, 0, sizeof(command));
    command.m_Type = FONT_CURVE_MOVE_TO;
    command.m_Points[0].m_X = to_x * scale;
    command.m_Points[0].m_Y = to_y * scale;
    PushOutlineCommand(ctx, command);
}

static void OutlineLineTo(OutlineBuildContext* ctx, float scale, float to_x, float to_y)
{
    FontCurveCommand command;
    memset(&command, 0, sizeof(command));
    command.m_Type = FONT_CURVE_LINE_TO;
    command.m_Points[0].m_X = to_x * scale;
    command.m_Points[0].m_Y = to_y * scale;
    PushOutlineCommand(ctx, command);
}

static void OutlineQuadraticTo(OutlineBuildContext* ctx, float scale,
                               float control_x, float control_y,
                               float to_x, float to_y)
{
    FontCurveCommand command;
    memset(&command, 0, sizeof(command));
    command.m_Type = FONT_CURVE_QUADRATIC_TO;
    command.m_Points[0].m_X = control_x * scale;
    command.m_Points[0].m_Y = control_y * scale;
    command.m_Points[1].m_X = to_x * scale;
    command.m_Points[1].m_Y = to_y * scale;
    PushOutlineCommand(ctx, command);
}

static void OutlineClosePath(OutlineBuildContext* ctx)
{
    FontCurveCommand command;
    memset(&command, 0, sizeof(command));
    command.m_Type = FONT_CURVE_CLOSE;
    PushOutlineCommand(ctx, command);
}

static FontOutlinePoint OutlineMidpoint(const FontOutlinePoint& a, const FontOutlinePoint& b)
{
    FontOutlinePoint point = { (a.m_X + b.m_X) * 0.5f, (a.m_Y + b.m_Y) * 0.5f };
    return point;
}

static bool OutlineCubicTo(OutlineBuildContext* ctx, float scale, float tolerance_squared,
                           const FontOutlinePoint& p0, const FontOutlinePoint& p1,
                           const FontOutlinePoint& p2, const FontOutlinePoint& p3, uint32_t depth)
{
    // Degree reduction followed by degree elevation bounds the error by the
    // largest control-point difference. Subdivide until that bound is small
    // in font units, keeping the approximation independent of bitmap size.
    const float error_x = (3.0f * (p1.m_X - p2.m_X) - p0.m_X + p3.m_X) / 6.0f;
    const float error_y = (3.0f * (p1.m_Y - p2.m_Y) - p0.m_Y + p3.m_Y) / 6.0f;
    if (error_x * error_x + error_y * error_y <= tolerance_squared)
    {
        const float control_x = (3.0f * (p1.m_X + p2.m_X) - p0.m_X - p3.m_X) * 0.25f;
        const float control_y = (3.0f * (p1.m_Y + p2.m_Y) - p0.m_Y - p3.m_Y) * 0.25f;
        OutlineQuadraticTo(ctx, scale, control_x, control_y, p3.m_X, p3.m_Y);
        return true;
    }
    if (depth == 16)
    {
        return false;
    }

    const FontOutlinePoint p01 = OutlineMidpoint(p0, p1);
    const FontOutlinePoint p12 = OutlineMidpoint(p1, p2);
    const FontOutlinePoint p23 = OutlineMidpoint(p2, p3);
    const FontOutlinePoint p012 = OutlineMidpoint(p01, p12);
    const FontOutlinePoint p123 = OutlineMidpoint(p12, p23);
    const FontOutlinePoint middle = OutlineMidpoint(p012, p123);
    return OutlineCubicTo(ctx, scale, tolerance_squared, p0, p01, p012, middle, depth + 1) &&
           OutlineCubicTo(ctx, scale, tolerance_squared, middle, p123, p23, p3, depth + 1);
}

static FontResult GenerateGlyphOutlineTTF(FontImpl* face, uint32_t glyph_index, float scale, FontGlyph* glyph)
{

    FontOutline outline = {};
    FontResult result = FontImplGetGlyphOutline(face, glyph_index, &outline);
    if (result != FONT_RESULT_OK)
    {
        return result;
    }

    result = FontOutlineMakeYMonotonic(&outline);
    if (result != FONT_RESULT_OK)
    {
        FontFreeGlyphOutline(&outline);
        return result;
    }

    OutlineBuildContext ctx;
    ctx.m_Commands.SetCapacity(32);
    ctx.m_Commands.SetSize(0);
    FontOutlinePoint current = {};
    FontOutlinePoint start = {};
    const float tolerance = 1.0f / (4096.0f * FontImplGetScaleFromSize(face, 1));

    for (uint32_t i = 0; i < outline.m_CommandCount; ++i)
    {
        const FontOutlineCommand& command = outline.m_Commands[i];
        switch (command.m_Type)
        {
            case FONT_OUTLINE_MOVE_TO:
            {
                OutlineMoveTo(&ctx, scale, command.m_Points[0].m_X, command.m_Points[0].m_Y);
                current = start = command.m_Points[0];
                break;
            }
            case FONT_OUTLINE_LINE_TO:
            {
                OutlineLineTo(&ctx, scale, command.m_Points[0].m_X, command.m_Points[0].m_Y);
                current = command.m_Points[0];
                break;
            }
            case FONT_OUTLINE_QUADRATIC_TO:
            {
                OutlineQuadraticTo(&ctx, scale,
                                   command.m_Points[0].m_X, command.m_Points[0].m_Y,
                                   command.m_Points[1].m_X, command.m_Points[1].m_Y);
                current = command.m_Points[1];
                break;
            }
            case FONT_OUTLINE_CUBIC_TO:
            {
                if (!OutlineCubicTo(&ctx, scale, tolerance * tolerance, current,
                                    command.m_Points[0], command.m_Points[1], command.m_Points[2], 0))
                {
                    ctx.m_Unsupported = true;
                }
                current = command.m_Points[2];
                break;
            }
            case FONT_OUTLINE_CLOSE:
            {
                OutlineClosePath(&ctx);
                current = start;
                break;
            }
            default:
            {
                break;
            }
        }
    }

    FontFreeGlyphOutline(&outline);

    if (ctx.m_Unsupported)
    {
        return FONT_RESULT_NOT_SUPPORTED;
    }

    if (ctx.m_Commands.Size() == 0)
    {
        return FONT_RESULT_OK;
    }

    uint32_t data_size = ctx.m_Commands.Size() * sizeof(FontCurveCommand);
    FontCurveCommand* commands = (FontCurveCommand*)malloc(data_size);
    if (!commands)
    {
        return FONT_RESULT_ERROR;
    }

    memcpy(commands, ctx.m_Commands.Begin(), data_size);
    glyph->m_Outline.m_Commands = commands;
    glyph->m_Outline.m_CommandCount = ctx.m_Commands.Size();
    glyph->m_Outline.m_Flags = 0;
    return FONT_RESULT_OK;
}

static bool GetOutlineBox(void* data, uint32_t glyph, int32_t* x0, int32_t* y0, int32_t* x1, int32_t* y1)
{
    return FontImplGetGlyphBox((FontImpl*)data, glyph, x0, y0, x1, y1);
}

FontResult FontGetGlyphTTF(HFont hfont, uint32_t glyph_index, const FontGlyphOptions* options, const FontSDFParams* image_params, FontGlyph* glyph)
{
    FontImpl* face = GetFace(hfont);

    memset(glyph, 0, sizeof(*glyph));
    glyph->m_GlyphIndex = glyph_index;

    int advx = 0;
    int lsb = 0;
    int x0 = 0;
    int y0 = 0;
    int x1 = 0;
    int y1 = 0;
    // A glyf header provides bounds without decoding or traversing an outline.
    // CFF has no stored per-glyph box, so reuse the outline that image
    // generation already needs instead of interpreting its CharString twice.
    bool bounds_from_outline = options->m_GenerateImage && !((TTFFont*)hfont)->m_HasGlyfOutlines;
    FontImplGetGlyphHMetrics(face, glyph_index, &advx, &lsb);
    // Metrics-only requests also serve legacy layout. Drawing a PaintGlyph or
    // rasterizing an outline must ignore the glyph's independent COLR bounds.
    bool color_bounds = !options->m_GenerateOutline && !options->m_GenerateImage &&
                        FontColrGetGlyphBox(FontImplGetColr(face), glyph_index, GetOutlineBox, face, &x0, &y0, &x1, &y1);
    if (!bounds_from_outline && !color_bounds)
    {
        FontImplGetGlyphBox(face, glyph_index, &x0, &y0, &x1, &y1);
    }

    float scale = options->m_Scale;
    float padding = options->m_UseUnpaddedBounds && !options->m_GenerateImage ? 0.0f : options->m_StbttSDFPadding;
    int on_edge_value = options->m_StbttSDFOnEdgeValue;

    float ascent = y1 * scale;
    float descent = -y0 * scale;
    int srch = 0;
    int offsetx = 0;
    int offsety = 0;

    if (options->m_GenerateImage)
    {
        FontOutline outline = {};
        FontResult outline_result = GetGlyphOutlineTTF(face, glyph_index, &outline);
        if (outline_result != FONT_RESULT_OK)
        {
            return outline_result;
        }

        if (bounds_from_outline)
        {
            float fx0, fy0, fx1, fy1;
            if (FontGetOutlineBounds(&outline, &fx0, &fy0, &fx1, &fy1))
            {
                x0 = (int32_t)floorf(fx0);
                y0 = (int32_t)floorf(fy0);
                x1 = (int32_t)ceilf(fx1);
                y1 = (int32_t)ceilf(fy1);
            }
        }

        FontSDFParams sdf_params = {};
        sdf_params.m_Scale = scale;
        sdf_params.m_Spread = padding;
        sdf_params.m_OnEdgeValue = on_edge_value;
        if (image_params)
        {
            sdf_params = *image_params;
        }
        FontResult result = FontSDFGenerate(&outline, &sdf_params, &glyph->m_Bitmap, &offsetx, &offsety);
        if (result != FONT_RESULT_OK)
        {
            FontFreeGlyphOutline(&outline);
            return result;
        }

        if (glyph->m_Bitmap.m_Data)
        {
            srch = glyph->m_Bitmap.m_Height;
            ascent = -offsety;
            descent = srch - ascent;
        }

        FontFreeGlyphOutline(&outline);
    }

    bool has_sdf_image = options->m_GenerateImage && glyph->m_Bitmap.m_Data;

    if (options->m_GenerateOutline)
    {
        glyph->m_Outline.m_Width = (x1 - x0) * scale;
        glyph->m_Outline.m_Height = (y1 - y0) * scale;
        glyph->m_Outline.m_LeftBearing = x0 * scale;
        glyph->m_Outline.m_Ascent = y1 * scale;
        glyph->m_Outline.m_Descent = -y0 * scale;
    }

    // The dimensions of the visible area
    if ((!options->m_GenerateOutline || options->m_GenerateImage) && x0 != x1 && y0 != y1)
    {
        // Preserve legacy layout bounds while keeping analytical outlines unpadded.
        x0 -= padding;
        y0 -= padding;
        x1 += padding;
        y1 += padding;
    }

    glyph->m_Advance = advx * scale;
    glyph->m_Ascent = ascent;
    glyph->m_Descent = descent;

    // Preserve the sampled image bounds and origin; advances remain floating point.
    if (has_sdf_image)
    {
        glyph->m_Width = (float)glyph->m_Bitmap.m_Width;
        glyph->m_Height = (float)srch;
        glyph->m_LeftBearing = (float)offsetx;
    }
    else
    {
        glyph->m_Width = (x1 - x0) * scale;
        glyph->m_Height = (y1 - y0) * scale;
        glyph->m_LeftBearing = (options->m_GenerateOutline && !options->m_GenerateImage) ? x0 * scale : lsb * scale;
    }

    if (options->m_GenerateOutline)
    {
        FontResult outline_result = GenerateGlyphOutlineTTF(face, glyph_index, scale, glyph);
        if (outline_result != FONT_RESULT_OK)
        {
            if (glyph->m_Bitmap.m_Data)
            {
                FontSDFFree(&glyph->m_Bitmap);
            }
            return outline_result;
        }
    }

    return FONT_RESULT_OK;
}

bool FontGetGlyphBoxTTF(HFont hfont, uint32_t glyph_index, int32_t* x0, int32_t* y0, int32_t* x1, int32_t* y1)
{
    return FontImplGetGlyphBox(GetFace(hfont), glyph_index, x0, y0, x1, y1);
}

#if defined(FONT_USE_HARFBUZZ)
hb_font_t* FontGetHarfbuzzFontFromTTF(HFont hfont)
{
    return FontHarfbuzzGetFont(GetFace(hfont));
}

#endif

FontResult FontGetGlyphSDFMetricsTTF(HFont hfont, uint32_t glyph_index, float scale, float padding, FontGlyph* glyph)
{
    if (!hfont || !glyph || glyph_index == 0 || scale <= 0.0f || padding <= 0.0f)
    {
        return FONT_RESULT_ERROR;
    }

    FontImpl* face = GetFace(hfont);
    memset(glyph, 0, sizeof(*glyph));

    int advance = 0;
    int left_bearing = 0;
    FontImplGetGlyphHMetrics(face, glyph_index, &advance, &left_bearing);

    int x0 = 0;
    int y0 = 0;
    int x1 = 0;
    int y1 = 0;
    int font_x0 = 0;
    int font_y0 = 0;
    int font_x1 = 0;
    int font_y1 = 0;
    if (FontImplGetGlyphBox(face, glyph_index, &font_x0, &font_y0, &font_x1, &font_y1))
    {
        // Match stbtt_GetGlyphBitmapBoxSubpixel(): convert the font's
        // y-up coordinates to the bitmap's y-down pixel coordinates.
        x0 = (int)floorf(font_x0 * scale);
        y0 = (int)floorf(-font_y1 * scale);
        x1 = (int)ceilf(font_x1 * scale);
        y1 = (int)ceilf(-font_y0 * scale);
    }

    if (x0 != x1 && y0 != y1)
    {
        const int sdf_padding = (int)padding;
        x0 -= sdf_padding;
        y0 -= sdf_padding;
        x1 += sdf_padding;
        y1 += sdf_padding;
    }

    glyph->m_GlyphIndex = glyph_index;
    glyph->m_Width = (float)(x1 - x0);
    glyph->m_Height = (float)(y1 - y0);
    glyph->m_Advance = advance * scale;
    glyph->m_LeftBearing = x0;
    glyph->m_Ascent = -y0;
    glyph->m_Descent = y1;
    return FONT_RESULT_OK;
}

const FontColr* FontGetColrTTF(HFont font)
{
    return FontImplGetColr(GetFace(font));
}
