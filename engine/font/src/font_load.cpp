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

#include <dmsdk/dlib/dstrings.h>
#include <dmsdk/dlib/hash.h>
#include <dmsdk/dlib/log.h>

#include "font.h"
#include "font_ttf.h"
#include "util.h"

// Keep the SDK loaders in a separate object so glyph bank users can link font without a generator.
static FontType GetFontType(const char* path)
{
    const char* ext = strrchr(path, '.');
    if (!ext)
    {
        return FONT_TYPE_UNKNOWN;
    }

    if (strcmp(ext, ".ttf") == 0 || strcmp(ext, ".TTF") == 0)
    {
        return FONT_TYPE_TTF;
    }

    if (strcmp(ext, ".otf") == 0 || strcmp(ext, ".OTF") == 0)
    {
        return FONT_TYPE_OTF;
    }

    return FONT_TYPE_UNKNOWN;
}

HFont FontLoadFromMemory(const char* path, void* data, uint32_t data_size, bool allocate)
{
    Font* font = 0;

    FontType type = GetFontType(path);
    switch (type)
    {
        case FONT_TYPE_TTF:
        case FONT_TYPE_OTF:
        {
            font = FontLoadFromMemoryTTF(path, data, data_size, allocate);
            break;
        }
        default:
        {
            const char* ext = strrchr(path, '.');
            dmLogError("Unsupported file type: '%s'", ext ? ext : "");
            return 0;
        }
    }

    if (font)
    {
        font->m_Type    = type;
        font->m_Path    = strdup(path);
        font->m_PathHash = dmHashString32(path);
    }

    return font;
}

HFont FontLoadFromPath(const char* path)
{
    uint32_t data_size;
    void* data = FontReadFile(path, &data_size); // we pass the ownership to the font implementation
    if (!data)
    {
        return 0;
    }

    Font* font = FontLoadFromMemory(path, data, data_size, true);
    free(data);
    if (!font)
    {
        return 0;
    }

    return font;
}
