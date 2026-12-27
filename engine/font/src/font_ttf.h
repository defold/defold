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

#ifndef DM_FONT_TTF_H
#define DM_FONT_TTF_H

#include <stdint.h>

#include "font.h"

struct FontSDFParams;

// The generator owns the font. The layout library supplies a face that borrows the font data.
struct TTFFont
{
    Font     m_Base;
    void*    m_Face;
    void*    m_OwnedData; // Null when the caller owns the source buffer.
    uint32_t m_DataSize;
    int32_t  m_Ascent;
    int32_t  m_Descent;
    int32_t  m_LineGap;
    bool     m_HasGlyfOutlines;
};

HFont FontLoadFromMemoryTTF(const char* name, const void* data, uint32_t data_size, bool allocate);

// Backend operations provided by font or font_skribidi.
bool     FontOpenFaceTTF(TTFFont* font, const void* data, uint32_t data_size);
void     FontCloseFaceTTF(TTFFont* font);
bool     FontReadFaceMetricsTTF(TTFFont* font);
float    FontGetScaleFromSizeTTF(HFont font, uint32_t size);
uint32_t FontGetGlyphIndexTTF(HFont font, uint32_t codepoint);

// Internal image-generation options; the returned bitmap is released with FontFreeGlyph.
FontResult FontGetGlyphTTF(HFont font, uint32_t glyph_index, const FontGlyphOptions* options, const FontSDFParams* image_params, FontGlyph* glyph);
bool       FontGetGlyphBoxTTF(HFont font, uint32_t glyph_index, int32_t* x0, int32_t* y0, int32_t* x1, int32_t* y1);
FontResult FontGetGlyphSDFMetricsTTF(HFont font, uint32_t glyph_index, float scale, float padding, FontGlyph* glyph);

// Internal borrowed COLR/CPAL view for vector renderers. Only TTF/OTF sources.
struct FontColr;
const FontColr* FontGetColrTTF(HFont font);

#endif // DM_FONT_TTF_H
