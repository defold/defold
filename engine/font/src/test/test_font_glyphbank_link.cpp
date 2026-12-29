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

#define JC_TEST_IMPLEMENTATION
#include <jc_test/jc_test.h>

#include <font/font_glyphbank.h>

static uint32_t GetCodepoint(void* context, uint32_t index)
{
    return ((FontGlyphBankGlyph*)context)[index].m_Codepoint;
}

static bool GetGlyph(void* context, uint32_t index, FontGlyphBankGlyph* glyph)
{
    *glyph = ((FontGlyphBankGlyph*)context)[index];
    return true;
}

// Using a compiled glyph bank must not pull in the SDK loaders or require either generator.
TEST(FontGlyphBank, LinksWithoutGenerator)
{
    FontGlyphBankGlyph entry = {};
    entry.m_Codepoint = 'A';
    entry.m_Advance = 7.0f;
    FontGlyphBankProvider provider = {};
    provider.m_Context = &entry;
    provider.m_GetCodepoint = GetCodepoint;
    provider.m_GetGlyph = GetGlyph;
    provider.m_GlyphCount = 1;

    HFont font = FontCreateGlyphBank("test.glyph_bankc", &provider);
    ASSERT_NE((HFont)0, font);
    ASSERT_EQ(FONT_TYPE_GLYPH_BANK, FontGetType(font));
    FontGlyphOptions options = {};
    FontGlyph glyph;
    ASSERT_EQ(FONT_RESULT_OK, FontGetGlyph(font, 'A', &options, &glyph));
    ASSERT_EQ(entry.m_Advance, glyph.m_Advance);
    FontFreeGlyph(font, &glyph);
    FontDestroy(font);
}

int main(int argc, char** argv)
{
    jc_test_init(&argc, argv);
    return jc_test_run_all();
}
