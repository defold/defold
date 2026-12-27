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
#include <dlib/memory.h>
#include <dlib/testutil.h>

#include "../font.h"
#include "../font_vector_paint.hpp"
#include "../fontgen.h"

extern "C" void ResourceTypeTTF();

// The null font generator reports unsupported generation and creates no jobs.
TEST(FontGenNull, IsUnsupportedAndCannotCreateJobs)
{
    ASSERT_FALSE(FontGenIsSupported());

    FontGenParams params = {};
    ASSERT_EQ((FontGenJobData*)0, FontGenCreateJobData(&params, 1));
    ASSERT_EQ((HJob)0, FontGenAddGlyphByIndex(0, 0, 1));
    ASSERT_FALSE(FontGenStartGlyphs(0, 0, 0));
}

// Link the null resource type with color glyph lookup to catch duplicate FontLoadFromMemoryTTF definitions.
TEST(FontGenNull, LinksWithGlyphBankRendering)
{
    ResourceTypeTTF();

    Font font = {};
    font.m_Type = FONT_TYPE_GLYPH_BANK;
    ASSERT_FALSE(FontVectorPaintHasGlyph(&font, 1));
}

// Both SDK entry points must reject a valid font when font_gen_null supplies the loader.
TEST(FontGenNull, RejectsValidTrueTypeFont)
{
    const char* filename = "src/test/data/color-test.ttf";
    uint32_t size;
    uint8_t* data = dmTestUtil::ReadHostFile(filename, &size);
    ASSERT_NE((uint8_t*)0, data);
    ASSERT_GT(size, 0u);
    HFont font = FontLoadFromMemory(filename, data, size, false);
    dmMemory::AlignedFree(data);
    ASSERT_EQ((HFont)0, font);

    char path[512];
    ASSERT_EQ((HFont)0, FontLoadFromPath(dmTestUtil::MakeHostPath(path, sizeof(path), filename)));
}

int main(int argc, char** argv)
{
    jc_test_init(&argc, argv);
    return jc_test_run_all();
}
