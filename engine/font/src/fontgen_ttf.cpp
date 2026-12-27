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

#include <stdlib.h>
#include <string.h>

#include <dmsdk/dlib/log.h>

#include "font_sdf.h"
#include "font_ttf.h"

static void FontDestroyTTF(HFont hfont)
{
    TTFFont* font = (TTFFont*)hfont;
    FontCloseFaceTTF(font);
    free(font->m_OwnedData);
    delete font;
}

static uint32_t GetResourceSizeTTF(HFont hfont)
{
    return ((TTFFont*)hfont)->m_DataSize;
}

static float GetAscentTTF(HFont hfont, float scale)
{
    return ((TTFFont*)hfont)->m_Ascent * scale;
}

static float GetDescentTTF(HFont hfont, float scale)
{
    return ((TTFFont*)hfont)->m_Descent * scale;
}

static float GetLineGapTTF(HFont hfont, float scale)
{
    return ((TTFFont*)hfont)->m_LineGap * scale;
}

static FontResult FreeGlyphTTF(HFont hfont, FontGlyph* glyph)
{
    (void)hfont;
    FontSDFFree(&glyph->m_Bitmap);

    free(glyph->m_Outline.m_Commands);
    glyph->m_Outline.m_Commands = 0;
    glyph->m_Outline.m_CommandCount = 0;
    glyph->m_Outline.m_Flags = 0;
    return FONT_RESULT_OK;
}

static FontResult GetGlyphTTF(HFont hfont, uint32_t glyph_index, const FontGlyphOptions* options, FontGlyph* glyph)
{
    return FontGetGlyphTTF(hfont, glyph_index, options, 0, glyph);
}

HFont FontLoadFromMemoryTTF(const char* path, const void* buffer, uint32_t buffer_size, bool allocate)
{
    TTFFont* font = new TTFFont;
    memset(font, 0, sizeof(*font));

    font->m_Base.m_LoadFontFromMemory = FontLoadFromMemoryTTF;
    font->m_Base.m_DestroyFont = FontDestroyTTF;
    font->m_Base.m_GetResourceSize = GetResourceSizeTTF;
    font->m_Base.m_GetScaleFromSize = FontGetScaleFromSizeTTF;
    font->m_Base.m_GetAscent = GetAscentTTF;
    font->m_Base.m_GetDescent = GetDescentTTF;
    font->m_Base.m_GetLineGap = GetLineGapTTF;
    font->m_Base.m_GetGlyphIndex = FontGetGlyphIndexTTF;
    font->m_Base.m_GetGlyph = GetGlyphTTF;
    font->m_Base.m_FreeGlyph = FreeGlyphTTF;
    font->m_DataSize = buffer_size;

    if (allocate)
    {
        font->m_OwnedData = malloc(buffer_size);
        if (!font->m_OwnedData)
        {
            delete font;
            return 0;
        }

        memcpy(font->m_OwnedData, buffer, buffer_size);
        buffer = font->m_OwnedData;
    }

    if (!FontOpenFaceTTF(font, buffer, buffer_size))
    {
        dmLogError("Failed to load font from '%s'", path);
        FontDestroyTTF(&font->m_Base);
        return 0;
    }

    if (!FontReadFaceMetricsTTF(font))
    {
        dmLogError("Failed to load font metrics from '%s'", path);
        FontDestroyTTF(&font->m_Base);
        return 0;
    }

    return &font->m_Base;
}
