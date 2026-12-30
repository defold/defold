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


#include "fontmap.h"
#include "fontmap_private.h"
#include <font/internal/glyph_gen.h>
#include "font_renderer_private.h"

#include <dlib/math.h>
#include <dlib/memprofile.h>
#include <dlib/mutex.h>
#include <dlib/profile.h>
#include <dlib/utf8.h>
#include <dlib/zlib.h>
#include <dmsdk/dlib/static_assert.h>

#include <font/text_layout.h>
#include <font/fontcollection.h>

#include <algorithm> // std::sort
#include <math.h>
#include <stdio.h>
#include <string.h>

namespace dmRender
{
    static const dmhash_t CURVE_TEXTURE_HASH = dmHashString64("curve_texture");
    static const dmhash_t PAINT_TEXTURE_HASH = dmHashString64("paint_texture");
    static const uint32_t VECTOR_SLUG_TEXTURE_HEIGHT = 8;

    static void ResetVectorCache(HFontMap font_map);

    FontMapParams::FontMapParams()
    : m_FontCollection(0)
    , m_NameHash(0)
    , m_OnGlyphCacheMiss(0)
    , m_OnGlyphCacheMissContext(0)
    , m_Size(0.0f)
    , m_ShadowX(0.0f)
    , m_ShadowY(0.0f)
    , m_ShadowBlur(0.0f)
    , m_OutlineWidth(0.0f)
    , m_MaxAscent(0.0f)
    , m_MaxDescent(0.0f)
    , m_SdfSpread(1.0f)
    , m_SdfOutline(0)
    , m_SdfShadow(0)
    , m_Alpha(1.0f)
    , m_OutlineAlpha(0.0f)
    , m_ShadowAlpha(0.0f)
    , m_CacheWidth(0)
    , m_CacheHeight(0)
    , m_CacheMaxWidth(0)
    , m_CacheMaxHeight(0)
    , m_CacheCellWidth(0)
    , m_CacheCellHeight(0)
    , m_CacheCellMaxAscent(0)
    , m_GlyphChannels(1)
    , m_CacheCellPadding(0)
    , m_LayerMask(FACE)
    , m_VectorBitmapEffects(false)
    , m_IsMonospaced(false)
    , m_IsDynamic(false)
    , m_Padding(0)
    , m_ImageFormat(dmRenderDDF::TYPE_BITMAP)
    {
    }

    // https://en.wikipedia.org/wiki/Delta_encoding
    static void delta_decode(uint8_t* buffer, int length)
    {
        uint8_t last = 0;
        for (int i = 0; i < length; i++)
        {
            uint8_t delta = buffer[i];
            buffer[i] = delta + last;
            last = buffer[i];
        }
    }

    // Font maps have no mips, so we need to make sure we use a supported min filter
    static dmGraphics::TextureFilter ConvertMinTextureFilter(dmGraphics::TextureFilter filter)
    {
        if (filter == dmGraphics::TEXTURE_FILTER_NEAREST_MIPMAP_NEAREST)
        {
            filter = dmGraphics::TEXTURE_FILTER_NEAREST;
        }
        else if (filter == dmGraphics::TEXTURE_FILTER_LINEAR_MIPMAP_NEAREST)
        {
            filter = dmGraphics::TEXTURE_FILTER_LINEAR;
        }

        return filter;
    }

    static void SetupCache(HFontMap font_map, uint32_t texture_width, uint32_t texture_height,
                                             uint32_t cell_width, uint32_t cell_height, int32_t max_ascent)
    {
        if (font_map->m_Cache)
        {
            free(font_map->m_Cache);
            free(font_map->m_CellTempData);
            free(font_map->m_CacheIndices);
            font_map->m_GlyphCache.Clear();
        }

        ++font_map->m_AtlasVersion;
        font_map->m_CacheCellWidth = cell_width;
        font_map->m_CacheCellHeight = cell_height;
        font_map->m_CacheCellMaxAscent = max_ascent;

        font_map->m_CacheColumns = texture_width / cell_width;
        font_map->m_CacheRows = texture_height / cell_height;
        font_map->m_CacheCellCount = font_map->m_CacheColumns * font_map->m_CacheRows;

        font_map->m_CellTempData = (uint8_t*)malloc(font_map->m_CacheCellWidth*font_map->m_CacheCellHeight*4);

        font_map->m_CacheCursor = 0;
        font_map->m_CacheIndices = (uint16_t*)malloc(sizeof(uint16_t) * font_map->m_CacheCellCount);
        memset(font_map->m_CacheIndices, 0, sizeof(uint16_t) * font_map->m_CacheCellCount);

        font_map->m_Cache = (CacheGlyph*)malloc(sizeof(CacheGlyph) * font_map->m_CacheCellCount);
        memset(font_map->m_Cache, 0, sizeof(CacheGlyph) * font_map->m_CacheCellCount);
        for (uint32_t i = 0; i < font_map->m_CacheCellCount; ++i)
        {
            font_map->m_CacheIndices[i] = i;

            CacheGlyph* glyph = &font_map->m_Cache[i];
            glyph->m_Glyph = 0;
            glyph->m_Frame = 0;

            // We calculate these only once
            uint32_t col = i % font_map->m_CacheColumns;
            uint32_t row = i / font_map->m_CacheColumns;
            glyph->m_X = col * font_map->m_CacheCellWidth;
            glyph->m_Y = row * font_map->m_CacheCellHeight;
        }

        uint32_t old_cap = font_map->m_GlyphCache.Capacity();
        int new_cap = font_map->m_CacheCellCount;
        if (new_cap > old_cap)
        {
            font_map->m_GlyphCache.SetCapacity((new_cap*3)/2, new_cap);
        }
    }

    static void ClearTexture(HFontMap font_map, uint32_t width, uint32_t height)
    {
        dmGraphics::TextureParams tex_params;
        tex_params.m_Format = font_map->m_CacheFormat;
        tex_params.m_Width = width;
        tex_params.m_Height = height;
        tex_params.m_Depth = 1;
        tex_params.m_MinFilter = dmGraphics::TEXTURE_FILTER_LINEAR;
        tex_params.m_MagFilter = dmGraphics::TEXTURE_FILTER_LINEAR;

        tex_params.m_DataSize = width * height * font_map->m_CacheChannels;
        tex_params.m_Data = malloc(tex_params.m_DataSize);
        memset((void*)tex_params.m_Data, 0, tex_params.m_DataSize);

        dmGraphics::SetTexture(font_map->m_GraphicsContext, font_map->m_Texture, tex_params);

        free((void*)tex_params.m_Data);
    }

    static void RecreateTexture(HFontMap font_map, dmGraphics::HContext graphics_context, uint32_t width, uint32_t height)
    {
        // create new texture to be used as a cache
        dmGraphics::TextureCreationParams tex_create_params;
        tex_create_params.m_Width = width;
        tex_create_params.m_Height = height;
        tex_create_params.m_OriginalWidth = width;
        tex_create_params.m_OriginalHeight = height;

        if (font_map->m_Texture)
        {
            dmGraphics::DeleteTexture(graphics_context, font_map->m_Texture);
        }
        font_map->m_Texture = dmGraphics::NewTexture(graphics_context, tex_create_params);

        ClearTexture(font_map, width, height);
    }

    static void RecreateTextureWithData(dmGraphics::HContext graphics_context,
                                        dmGraphics::HTexture* texture,
                                        uint32_t width,
                                        uint32_t height,
                                        dmGraphics::TextureFormat format,
                                        dmGraphics::TextureFilter min_filter,
                                        dmGraphics::TextureFilter mag_filter,
                                        const void* data,
                                        uint32_t data_size)
    {
        dmGraphics::TextureCreationParams tex_create_params;
        tex_create_params.m_Width = width;
        tex_create_params.m_Height = height;
        tex_create_params.m_OriginalWidth = width;
        tex_create_params.m_OriginalHeight = height;

        if (*texture)
        {
            dmGraphics::DeleteTexture(graphics_context, *texture);
        }

        *texture = dmGraphics::NewTexture(graphics_context, tex_create_params);

        dmGraphics::TextureParams tex_params;
        tex_params.m_Format = format;
        tex_params.m_Width = width;
        tex_params.m_Height = height;
        tex_params.m_Depth = 1;
        tex_params.m_MinFilter = min_filter;
        tex_params.m_MagFilter = mag_filter;
        tex_params.m_DataSize = data_size;
        tex_params.m_Data = data;

        dmGraphics::SetTexture(graphics_context, *texture, tex_params);
    }

    static bool HasVectorEffects(HFontMap font_map)
    {
        return font_map->m_VectorBitmapEffects &&
               (font_map->m_LayerMask & (FONT_RENDER_LAYER_OUTLINE | FONT_RENDER_LAYER_SHADOW)) != 0;
    }

    static void RecreateVectorSdfTexture(HFontMap font_map)
    {
        uint32_t width = HasVectorEffects(font_map) ? font_map->m_CacheWidth : 1;
        uint32_t height = HasVectorEffects(font_map) ? font_map->m_CacheHeight : 1;
        uint32_t channels = 3;
        dmGraphics::TextureFormat format = dmGraphics::TEXTURE_FORMAT_RGB;
        uint32_t data_size = width * height * channels;
        uint8_t* data = (uint8_t*)calloc(data_size, 1);

        RecreateTextureWithData(font_map->m_GraphicsContext,
                                &font_map->m_VectorSdfTexture,
                                width,
                                height,
                                format,
                                dmGraphics::TEXTURE_FILTER_LINEAR,
                                dmGraphics::TEXTURE_FILTER_LINEAR,
                                data,
                                data_size);
        free(data);
    }

    static void DestroySlugData(HFontMap font_map)
    {
        delete font_map->m_VectorPaint;
        font_map->m_VectorPaint = 0;
        if (font_map->m_VectorPaintTexture)
            dmGraphics::DeleteTexture(font_map->m_GraphicsContext, font_map->m_VectorPaintTexture);
        font_map->m_VectorPaintTexture = 0;
        delete font_map->m_SlugData;
        font_map->m_SlugData = 0;
        font_map->m_SlugResetPending = false;
        if (font_map->m_VectorBandTexture)
            dmGraphics::DeleteTexture(font_map->m_GraphicsContext, font_map->m_VectorBandTexture);
        font_map->m_VectorBandTexture = 0;
    }

    // A band header texel is stored in CacheGlyph and passed to the vertex shader as a float.
    // Both must hold every texel of the largest band atlas.
    DM_STATIC_ASSERT((uint64_t)FONT_VECTOR_SLUG_WIDTH * FONT_VECTOR_SLUG_MAX_HEIGHT <= ((uint64_t)1 << (8 * sizeof(CacheGlyph::m_VectorCurveTexel))), Vector_Curve_Texel_Too_Small);
    DM_STATIC_ASSERT((uint64_t)FONT_VECTOR_SLUG_WIDTH * FONT_VECTOR_SLUG_MAX_HEIGHT <= ((uint64_t)1 << 24), Vector_Curve_Texel_Not_Exact_In_Float);

    static void ResizeSlugTextures(HFontMap font_map, uint32_t height)
    {
        FontVectorSlugData* data = font_map->m_SlugData;
        data->m_MaxTexels = FONT_VECTOR_SLUG_WIDTH * height;
        // Resize only between frames, while no queued vertices use the atlas.
        // Size remains the append cursor; capacity includes the zeroed tail.
        data->m_Curves.SetCapacity(data->m_MaxTexels * 4);
        data->m_Bands.SetCapacity(data->m_MaxTexels);
        memset(data->m_Curves.Begin(), 0, data->m_Curves.Capacity() * sizeof(uint16_t));
        memset(data->m_Bands.Begin(), 0, data->m_Bands.Capacity() * sizeof(uint32_t));
        RecreateTextureWithData(font_map->m_GraphicsContext, &font_map->m_Texture,
            FONT_VECTOR_SLUG_WIDTH, height, dmGraphics::TEXTURE_FORMAT_RGBA16F,
            dmGraphics::TEXTURE_FILTER_NEAREST, dmGraphics::TEXTURE_FILTER_NEAREST,
            data->m_Curves.Begin(), data->m_Curves.Capacity() * sizeof(uint16_t));
        RecreateTextureWithData(font_map->m_GraphicsContext, &font_map->m_VectorBandTexture,
            FONT_VECTOR_SLUG_WIDTH, height, dmGraphics::TEXTURE_FORMAT_R32UI,
            dmGraphics::TEXTURE_FILTER_NEAREST, dmGraphics::TEXTURE_FILTER_NEAREST,
            data->m_Bands.Begin(), data->m_Bands.Capacity() * sizeof(uint32_t));
    }

    static bool CreateVectorTextures(HFontMap font_map)
    {
        DestroySlugData(font_map);
        font_map->m_SlugData = new FontVectorSlugData;
        font_map->m_VectorPaint = new FontVectorPaintCache;
        font_map->m_VectorPaint->m_Slug = font_map->m_SlugData;
        float transparent[4] = {};
        RecreateTextureWithData(font_map->m_GraphicsContext, &font_map->m_VectorPaintTexture,
            1, 1, dmGraphics::TEXTURE_FORMAT_RGBA32F,
            dmGraphics::TEXTURE_FILTER_NEAREST, dmGraphics::TEXTURE_FILTER_NEAREST,
            transparent, sizeof(transparent));
        ResizeSlugTextures(font_map, VECTOR_SLUG_TEXTURE_HEIGHT);
        RecreateVectorSdfTexture(font_map);
        return true;
    }

    static void RestoreLegacyTexture(HFontMap font_map)
    {
        DestroySlugData(font_map);

        if (font_map->m_VectorSdfTexture)
        {
            dmGraphics::DeleteTexture(font_map->m_GraphicsContext, font_map->m_VectorSdfTexture);
            font_map->m_VectorSdfTexture = 0;
        }

        RecreateTexture(font_map, font_map->m_GraphicsContext, font_map->m_CacheWidth, font_map->m_CacheHeight);
    }

    /**
     * Update the font map with the specified parameters. The parameters are consumed and should not be read after this call.
     * @param font_map Font map handle
     * @param params Parameters to update
     * @return result true if the font map was created correctly
     */
    static bool SetFontMap(HFontMap font_map, dmRender::HRenderContext render_context, dmGraphics::HContext graphics_context, FontMapParams& params)
    {
        font_map->m_FontCollection = params.m_FontCollection;
        if (font_map->m_FontCollection)
            FontCollectionSetColorEmojiEnabled(font_map->m_FontCollection, false);
        font_map->m_NameHash = params.m_NameHash;
        font_map->m_Size = params.m_Size;
        font_map->m_ShadowX = params.m_ShadowX;
        font_map->m_ShadowY = params.m_ShadowY;
        font_map->m_ShadowBlur = params.m_ShadowBlur;
        font_map->m_OutlineWidth = params.m_OutlineWidth;
        font_map->m_MaxAscent = params.m_MaxAscent;
        font_map->m_MaxDescent = params.m_MaxDescent;
        font_map->m_SdfSpread = params.m_SdfSpread;
        font_map->m_SdfOutline = params.m_SdfOutline;
        font_map->m_SdfShadow = params.m_SdfShadow;
        font_map->m_Alpha = params.m_Alpha;
        font_map->m_OutlineAlpha = params.m_OutlineAlpha;
        font_map->m_ShadowAlpha = params.m_ShadowAlpha;
        font_map->m_LayerMask = params.m_LayerMask;
        font_map->m_IsMonospaced = params.m_IsMonospaced;
        font_map->m_IsDynamic = params.m_IsDynamic;
        font_map->m_VectorBitmapEffects = params.m_VectorBitmapEffects;
        font_map->m_VectorFontBands = render_context->m_VectorFontBands;
        font_map->m_Padding = params.m_Padding;

        font_map->m_OnGlyphCacheMiss = params.m_OnGlyphCacheMiss;
        font_map->m_OnGlyphCacheMissContext = params.m_OnGlyphCacheMissContext;

        // Is the cache allowed to grow?
        font_map->m_DynamicCacheSize = params.m_CacheWidth < params.m_CacheMaxWidth || params.m_CacheHeight < params.m_CacheMaxHeight;
        font_map->m_CacheWidth = params.m_CacheWidth;
        font_map->m_CacheHeight = params.m_CacheHeight;
        font_map->m_CacheMaxWidth = params.m_CacheMaxWidth;
        font_map->m_CacheMaxHeight = params.m_CacheMaxHeight;

        font_map->m_CacheCellPadding = params.m_CacheCellPadding;
        font_map->m_CacheChannels = params.m_GlyphChannels;

        // Leave the cell dimensions at zero until the first bitmap supplies metrics.
        if (params.m_CacheCellHeight != 0)
        {
            uint16_t cell_width = dmMath::Max(8U, params.m_CacheCellWidth);
            uint16_t cell_height = dmMath::Max(8U, params.m_CacheCellHeight);
            SetupCache(font_map, font_map->m_CacheWidth, font_map->m_CacheHeight,
                                    cell_width, cell_height, params.m_CacheCellMaxAscent);
        }

        switch (font_map->m_CacheChannels)
        {
            case 1:
                font_map->m_CacheFormat = dmGraphics::TEXTURE_FORMAT_LUMINANCE;
            break;
            case 3:
                font_map->m_CacheFormat = dmGraphics::TEXTURE_FORMAT_RGB;
            break;
            case 4:
                font_map->m_CacheFormat = dmGraphics::TEXTURE_FORMAT_RGBA;
            break;
            default:
                dmLogError("Invalid channel count for glyph data: %u", params.m_GlyphChannels);
                return false;
        };

        if (params.m_ImageFormat == dmRenderDDF::TYPE_BITMAP)
        {
            dmGraphics::GetDefaultTextureFilters(graphics_context, font_map->m_MinFilter, font_map->m_MagFilter);
            // No mips for font cache
            font_map->m_MinFilter = ConvertMinTextureFilter(font_map->m_MinFilter);
            font_map->m_IsSdf = 0;
        }
        else // Distance-field font
        {
            font_map->m_MinFilter = dmGraphics::TEXTURE_FILTER_LINEAR;
            font_map->m_MagFilter = dmGraphics::TEXTURE_FILTER_LINEAR;
            font_map->m_IsSdf = 1;
        }

        font_map->m_GraphicsContext = graphics_context;
        font_map->m_IsVector = 0;
        RecreateTexture(font_map, font_map->m_GraphicsContext, font_map->m_CacheWidth, font_map->m_CacheHeight);
        return true;
    }

    HFontMap NewFontMap(dmRender::HRenderContext render_context, dmGraphics::HContext graphics_context, FontMapParams& params)
    {
        FontMap* font_map = new FontMap;
        font_map->m_Mutex = dmMutex::New();
        bool result = SetFontMap(font_map, render_context, graphics_context, params);
        if (!result)
        {
            DeleteFontMap(font_map);
            return 0;
        }
        return font_map;
    }

    static void SetFontMapCacheSize(HFontMap font_map, uint16_t cell_width, uint16_t cell_height, int32_t max_ascent)
    {
        font_map->m_IsCacheSizeDirty = 1;

        SetupCache(font_map, font_map->m_CacheWidth, font_map->m_CacheHeight,
                            cell_width, cell_height, max_ascent);
    }
    static void GetFontMapCacheSize(HFontMap font_map, uint16_t* cell_width, uint16_t* cell_height, int32_t* max_ascent)
    {
        *cell_width = font_map->m_CacheCellWidth;
        *cell_height = font_map->m_CacheCellHeight;
        *max_ascent = font_map->m_CacheCellMaxAscent;
    }

    void DeleteFontMap(HFontMap font_map)
    {
        if (font_map->m_FontCollection)
        {
            FontCollectionDestroy(font_map->m_FontCollection);
        }
        dmMutex::Delete(font_map->m_Mutex);
        delete font_map;
    }

    void SetFontMapUserData(HFontMap font_map, void* user_data)
    {
        DM_MUTEX_SCOPED_LOCK(font_map->m_Mutex);
        font_map->m_UserData = user_data;
    }

    void* GetFontMapUserData(HFontMap font_map)
    {
        DM_MUTEX_SCOPED_LOCK(font_map->m_Mutex);
        return font_map->m_UserData;
    }

    dmGraphics::HTexture GetFontMapTexture(HFontMap font_map)
    {
        DM_MUTEX_SCOPED_LOCK(font_map->m_Mutex);
        return font_map->m_Texture;
    }

    bool SetFontMapMaterial(HFontMap font_map, HMaterial material)
    {
        DM_MUTEX_SCOPED_LOCK(font_map->m_Mutex);
        bool vector = false;
        bool slug = false;
        if (material)
        {
            slug = GetMaterialSamplerUnit(material, dmHashString64("band_texture")) != INVALID_SAMPLER_UNIT;
            vector = GetMaterialSamplerUnit(material, CURVE_TEXTURE_HASH) != INVALID_SAMPLER_UNIT;
            if (slug != vector)
            {
                dmLogError("Vector fonts require curve_texture and band_texture");
                return false;
            }
        }

        if (slug && (!dmGraphics::IsTextureFormatSupported(font_map->m_GraphicsContext, dmGraphics::TEXTURE_FORMAT_RGBA16F) ||
                     !dmGraphics::IsTextureFormatSupported(font_map->m_GraphicsContext, dmGraphics::TEXTURE_FORMAT_R32UI)))
        {
            dmLogError("Slug fonts require RGBA16F curves and R32UI bands");
            return false;
        }
        font_map->m_Material = material;
        if (vector)
        {
            if (!CreateVectorTextures(font_map))
            {
                return false;
            }
        }
        else if (font_map->m_IsVector)
        {
            RestoreLegacyTexture(font_map);
        }

        if (font_map->m_IsVector || vector)
            ResetVectorCache(font_map);
        font_map->m_IsVector = vector ? 1 : 0;
        if (font_map->m_FontCollection)
            FontCollectionSetColorEmojiEnabled(font_map->m_FontCollection, vector && GetMaterialSamplerUnit(material, PAINT_TEXTURE_HASH) != INVALID_SAMPLER_UNIT);
        return true;
    }

    HMaterial GetFontMapMaterial(HFontMap font_map)
    {
        DM_MUTEX_SCOPED_LOCK(font_map->m_Mutex);
        return font_map->m_Material;
    }

    bool GetFontMapIsVector(HFontMap font_map)
    {
        DM_MUTEX_SCOPED_LOCK(font_map->m_Mutex);
        return font_map->m_IsVector != 0;
    }

    float GetFontMapSize(dmRender::HFontMap font_map)
    {
        DM_MUTEX_SCOPED_LOCK(font_map->m_Mutex);
        return font_map->m_Size;
    }

    bool GetFontMapMonospaced(dmRender::HFontMap font_map)
    {
        DM_MUTEX_SCOPED_LOCK(font_map->m_Mutex);
        return font_map->m_IsMonospaced;
    }

    uint32_t GetFontMapPadding(dmRender::HFontMap font_map)
    {
        return font_map->m_Padding;
    }

    void GetTextMetrics(HFontMap font_map, const char* text, TextLayoutSettings* settings, TextMetrics* metrics)
    {
        DM_PROFILE(__FUNCTION__);
        DM_MUTEX_SCOPED_LOCK(font_map->m_Mutex);

        dmArray<uint32_t> codepoints;
        TextToCodePoints(text, codepoints);

        settings->m_Size = font_map->m_Size;

        HTextLayout layout = 0;
        TextResult  result = TextLayoutCreate(font_map->m_FontCollection, codepoints.Begin(), codepoints.Size(), settings, &layout);
        if (result == TEXT_RESULT_OK)
        {
            TextLayoutGetBounds(layout, &metrics->m_Width, &metrics->m_Height);
            metrics->m_LineCount = TextLayoutGetLineCount(layout);
            metrics->m_MaxAscent = font_map->m_MaxAscent;
            metrics->m_MaxDescent = font_map->m_MaxDescent;
        }

        TextLayoutRelease(layout);
    }

    void GetTextMetrics(HFontMap font_map, HTextLayout layout, TextMetrics* metrics)
    {
        metrics->m_Width = 0.0f;
        metrics->m_Height = 0.0f;
        metrics->m_LineCount = 0;
        {
            DM_MUTEX_SCOPED_LOCK(font_map->m_Mutex);
            metrics->m_MaxAscent = font_map->m_MaxAscent;
            metrics->m_MaxDescent = font_map->m_MaxDescent;
        }

        if (layout)
        {
            TextLayoutGetBounds(layout, &metrics->m_Width, &metrics->m_Height);
            metrics->m_LineCount = TextLayoutGetLineCount(layout);
        }
    }

    uint64_t MakeGlyphIndexKey(HFont font, uint32_t glyph_index)
    {
        uint64_t path_hash = (uint64_t)FontGetPathHash(font);
        return path_hash<<32 | glyph_index;
    }

    static void AddGlyph(dmRender::HFontMap font_map, uint64_t key, FontGlyph* glyph)
    {
        if (font_map->m_Glyphs.Full())
            font_map->m_Glyphs.OffsetCapacity(16);
        font_map->m_Glyphs.Put(key, glyph);
    }

    static FontResult HandleCacheMiss(dmRender::HFontMap font_map, HFont font, uint32_t glyph_index, uint64_t key, FontGlyph** glyph)
    {
        if (!font_map->m_OnGlyphCacheMiss)
            return FONT_RESULT_ERROR;

        FontResult r = font_map->m_OnGlyphCacheMiss(font_map->m_OnGlyphCacheMissContext, font_map, font, glyph_index, glyph);
        if (FONT_RESULT_OK == r && glyph != 0)
        {
            return FONT_RESULT_OK;
        }

        return FONT_RESULT_ERROR;
    }

    FontResult GetOrCreateGlyphByIndex(dmRender::HFontMap font_map, HFont font, uint32_t glyph_index, FontGlyph** glyph)
    {
        uint64_t key = MakeGlyphIndexKey(font, glyph_index);
        FontGlyph** pglyph = font_map->m_Glyphs.Get(key);
        if (pglyph)
        {
            *glyph = *pglyph;
            return FONT_RESULT_OK;
        }

        DM_MEMORY_SCOPE("Font/Glyphs");
        FontResult r;
        FontType type = FontGetType(font);

        if (type == FONT_TYPE_TTF || type == FONT_TYPE_OTF)
        {
            if (font_map->m_IsVector)
            {
                FontGlyphOptions glyph_options;
                // Generate effects at the authored .font size. Screen
                // transforms only affect sampling; they never resize the atlas.
                glyph_options.m_Scale = FontGetScaleFromSize(font, font_map->m_Size);
                glyph_options.m_GenerateOutline = true;

                FontGlyph temp;
                if (font_map->m_VectorBitmapEffects)
                {
                    FontGlyphGenParams params;
                    params.m_Scale = glyph_options.m_Scale;
                    params.m_SdfPadding = font_map->m_SdfSpread;
                    params.m_OutlineWidth = font_map->m_OutlineWidth;
                    params.m_ShadowBlur = font_map->m_ShadowBlur;
                    params.m_HasOutline = font_map->m_OutlineWidth > 0 && font_map->m_OutlineAlpha > 0;
                    params.m_HasShadow = (font_map->m_LayerMask & FONT_RENDER_LAYER_SHADOW) != 0;
                    r = FontGenerateVectorGlyph(font, glyph_index, &params, &temp);
                }
                else
                    r = FontGetGlyphByIndex(font, glyph_index, &glyph_options, &temp);
                if (FONT_RESULT_OK != r)
                {
                    return r;
                }

                FontGlyph* out = new FontGlyph;
                *out = temp;

                temp.m_Outline.m_Commands = 0;
                temp.m_Outline.m_CommandCount = 0;
                temp.m_Outline.m_Flags = 0;
                if (HasVectorEffects(font_map))
                {
                    temp.m_Bitmap.m_Data = 0;
                    temp.m_Bitmap.m_DataSize = 0;
                    temp.m_Bitmap.m_Channels = 0;
                    temp.m_Bitmap.m_Flags = 0;
                }
                FontFreeGlyph(font, &temp);

                if (!HasVectorEffects(font_map))
                {
                    out->m_Bitmap.m_Data = 0;
                    out->m_Bitmap.m_DataSize = 0;
                    out->m_Bitmap.m_Channels = 0;
                    out->m_Bitmap.m_Flags = 0;
                }

                *glyph = out;
                AddGlyph(font_map, key, *glyph);
                return r;
            }

            // Since generating the SDF takes a long time (several milliseconds)
            // we simply opt out of creating that data just-in-time
            r = HandleCacheMiss(font_map, font, glyph_index, key, glyph);
            if (FONT_RESULT_OK == r)
            {
                AddGlyph(font_map, key, *glyph);
                return r;
            }
            return FONT_RESULT_ERROR; // we don't yet have the glyph
        }

        // If we reached this point, it'a a .glyphbankc font

        FontGlyphOptions glyph_options;
        glyph_options.m_Scale = 1.0f;           // Glyph bank fonts are pre-rendered, so we use scale 1 for all its metrics
        glyph_options.m_GenerateImage = true;   // We want to get (or "generate" the glyphbank images)

        FontGlyph* out = new FontGlyph;
        r = FontGetGlyphByIndex(font, glyph_index, &glyph_options, out);
        if (FONT_RESULT_OK != r)
        {
            // Last chance to get the glyph just-in-time
            r = HandleCacheMiss(font_map, font, glyph_index, key, glyph);
            if (FONT_RESULT_OK == r)
            {
                AddGlyph(font_map, key, *glyph);
                return r;
            }

            delete out;
        }
        else
        {
            *glyph = out;
            AddGlyph(font_map, key, *glyph);
        }

        return r;
    }

    // Used for test
    FontResult GetOrCreateGlyph(dmRender::HFontMap font_map, HFont font, uint32_t codepoint, FontGlyph** glyph)
    {
        uint32_t glyph_index = FontGetGlyphIndex(font, codepoint);
        return GetOrCreateGlyphByIndex(font_map, font, glyph_index, glyph);
    }

    static void InstallGlyph(HFontMap font_map, uint64_t key, FontGlyph* glyph)
    {
        FontGlyph** pglyph = font_map->m_Glyphs.Get(key);
        if (pglyph)
        {
            DeleteMapGlyph(*pglyph);
        }

        AddGlyph(font_map, key, glyph);

        uint16_t prev_width, prev_height;
        int32_t prev_ascent;
        dmRender::GetFontMapCacheSize(font_map, &prev_width, &prev_height, &prev_ascent);

        uint16_t bitmap_width   = (uint16_t)glyph->m_Bitmap.m_Width;
        uint16_t bitmap_height  = (uint16_t)glyph->m_Bitmap.m_Height;
        int32_t  ascent         = (int32_t)glyph->m_Ascent;
        if (bitmap_width == 0 || bitmap_height == 0)
            return;

        // An empty cache has no baseline yet; its first bitmap may have a negative ascent.
        uint16_t cell_width = dmMath::Max((uint16_t)8, dmMath::Max(bitmap_width, prev_width));
        int32_t max_ascent = prev_height == 0 ? ascent : dmMath::Max(ascent, prev_ascent);
        // Moving the baseline down also moves every previously added bitmap down.
        int64_t cell_height = prev_height == 0 ? 8 : (int64_t)prev_height + max_ascent - prev_ascent;
        cell_height = dmMath::Max(cell_height, (int64_t)max_ascent - ascent + bitmap_height);
        if (cell_height > UINT16_MAX)
        {
            dmLogWarning("Font cache cell height exceeds the supported maximum for glyph %u.", glyph->m_GlyphIndex);
            return;
        }
        bool dirty = cell_width != prev_width ||
                      cell_height != prev_height ||
                      max_ascent != prev_ascent;
        if (dirty)
        {
            font_map->m_CacheCellWidth      = cell_width;
            font_map->m_CacheCellHeight     = (uint16_t)cell_height;
            font_map->m_CacheCellMaxAscent  = max_ascent;
            dmRender::SetFontMapCacheSize(font_map, font_map->m_CacheCellWidth, font_map->m_CacheCellHeight, font_map->m_CacheCellMaxAscent);
        }
    }

    void AddGlyphByIndex(HFontMap font_map, HFont font, uint32_t glyph_index, FontGlyph* glyph)
    {
        DM_MUTEX_SCOPED_LOCK(font_map->m_Mutex);
        uint64_t key = MakeGlyphIndexKey(font, glyph_index);
        if (font_map->m_DeferGlyphs)
        {
            // A larger glyph can reset the whole atlas. Keep the current cells
            // and texture coordinates valid through the last draw of the frame.
            if (font_map->m_PendingGlyphs.Full())
            {
                font_map->m_PendingGlyphs.OffsetCapacity(16);
            }

            PendingFontGlyph pending;
            pending.m_Key = key;
            pending.m_Glyph = glyph;
            font_map->m_PendingGlyphs.Push(pending);
            return;
        }

        InstallGlyph(font_map, key, glyph);
    }

    void FlushPendingGlyphs(HFontMap font_map)
    {
        DM_MUTEX_SCOPED_LOCK(font_map->m_Mutex);
        for (uint32_t i = 0; i < font_map->m_PendingGlyphs.Size(); ++i)
        {
            const PendingFontGlyph& pending = font_map->m_PendingGlyphs[i];
            InstallGlyph(font_map, pending.m_Key, pending.m_Glyph);
        }

        font_map->m_PendingGlyphs.SetSize(0);
        font_map->m_DeferGlyphs = 0;
    }

    void RemoveGlyphByIndex(dmRender::HFontMap font_map, HFont font, uint32_t glyph_index)
    {
        DM_MUTEX_SCOPED_LOCK(font_map->m_Mutex);
        uint64_t key = MakeGlyphIndexKey(font, glyph_index);
        FontGlyph** pglyph = font_map->m_Glyphs.Get(key);
        if (pglyph)
        {
            FontFreeGlyph(font, *pglyph);
            delete *pglyph;
            font_map->m_Glyphs.Erase(key);
        }
    }

    struct FontGlyphInflaterContext {
        uint32_t m_Cursor;
        uint8_t* m_Output;
    };

    static bool FontGlyphInflater(void* context, const void* data, uint32_t data_len)
    {
        FontGlyphInflaterContext* ctx = (FontGlyphInflaterContext*)context;
        memcpy(ctx->m_Output + ctx->m_Cursor, data, data_len);
        ctx->m_Cursor += data_len;
        return true;
    }

    // static void DebugCache(HFontMap font_map)
    // {
    //     printf("Glyph cache:\n");
    //     for (uint32_t i = 0; i < font_map->m_CacheCursor; ++i)
    //     {
    //         uint16_t index = font_map->m_CacheIndices[i];
    //         CacheGlyph* g = &font_map->m_Cache[index];
    //         printf("%d: %p  t: %u  x/y: %u, %u  in cache: %d\n", i, (void*)(uintptr_t)g->m_GlyphKey, g->m_Frame, g->m_X, g->m_Y, IsInCache(font_map, g->m_GlyphKey));
    //     }
    // }

    // From Box2D
    inline bool IsPowerOfTwo(uint32_t x)
    {
        return x > 0 && (x & (x - 1)) == 0;
    }

    // From Box2D
    inline uint32_t NextPowerOfTwo(uint32_t x)
    {
        x |= (x >> 1);
        x |= (x >> 2);
        x |= (x >> 4);
        x |= (x >> 8);
        x |= (x >> 16);
        return x + 1;
    }

    static bool GetNextCacheSize(HFontMap font_map, uint16_t* width, uint16_t* height)
    {
        const uint16_t max_width = font_map->m_CacheMaxWidth;
        const uint16_t max_height = font_map->m_CacheMaxHeight;
        if (*height <= *width)
            *height = NextPowerOfTwo(*height);
        else
            *width = NextPowerOfTwo(*width);

        return *width <= max_width && *height <= max_height;
    }

    static void ResetCache(HFontMap font_map, dmGraphics::HContext graphics_context, bool recreate_texture,
                            uint16_t cell_width, uint16_t cell_height, int32_t max_ascent)
    {
        if (font_map->m_IsCacheSizeTooSmall)
        {
            GetNextCacheSize(font_map, &font_map->m_CacheWidth, &font_map->m_CacheHeight);
            font_map->m_IsCacheSizeTooSmall = 0;
        }
        else
        {
            font_map->m_CacheWidth = dmMath::Max(font_map->m_CacheWidth, (uint16_t)cell_width);
            font_map->m_CacheHeight = dmMath::Max(font_map->m_CacheHeight, (uint16_t)cell_height);
        }

        if (!IsPowerOfTwo(font_map->m_CacheWidth))
            font_map->m_CacheWidth = NextPowerOfTwo(font_map->m_CacheWidth);
        if (!IsPowerOfTwo(font_map->m_CacheHeight))
            font_map->m_CacheHeight = NextPowerOfTwo(font_map->m_CacheHeight);

#if defined(__EMSCRIPTEN__)
        // Currently the web gpu backend has a bug in the SetTexture mechanism.
        // So we recreate the texture for now.
        RecreateTexture(font_map, graphics_context, font_map->m_CacheWidth, font_map->m_CacheHeight);
#else
        if (recreate_texture)
            RecreateTexture(font_map, graphics_context, font_map->m_CacheWidth, font_map->m_CacheHeight);
        else
            ClearTexture(font_map, font_map->m_CacheWidth, font_map->m_CacheHeight);
#endif

        SetFontMapCacheSize(font_map, cell_width, cell_height, max_ascent);
    }

    // Is the font cache too small for the largest glyph?
    static bool IsTextureTooSmall(HFontMap font_map)
    {
        // If the texture is actually too small
        return font_map->m_CacheWidth < font_map->m_CacheCellWidth ||
               font_map->m_CacheHeight < font_map->m_CacheCellHeight;
    }

    void UpdateCacheTexture(HFontMap font_map)
    {
        DM_MUTEX_SCOPED_LOCK(font_map->m_Mutex);
        bool texture_too_small = IsTextureTooSmall(font_map);
        bool update_cache = font_map->m_IsCacheSizeDirty || texture_too_small;

        if (update_cache)
        {
            if (font_map->m_IsVector)
            {
                if (font_map->m_IsCacheSizeTooSmall)
                {
                    GetNextCacheSize(font_map, &font_map->m_CacheWidth, &font_map->m_CacheHeight);
                    font_map->m_IsCacheSizeTooSmall = 0;
                }

                font_map->m_CacheWidth = dmMath::Max(font_map->m_CacheWidth, font_map->m_CacheCellWidth);
                font_map->m_CacheHeight = dmMath::Max(font_map->m_CacheHeight, font_map->m_CacheCellHeight);
                if (!IsPowerOfTwo(font_map->m_CacheWidth))
                    font_map->m_CacheWidth = NextPowerOfTwo(font_map->m_CacheWidth);
                if (!IsPowerOfTwo(font_map->m_CacheHeight))
                    font_map->m_CacheHeight = NextPowerOfTwo(font_map->m_CacheHeight);

                SetupCache(font_map,
                           font_map->m_CacheWidth,
                           font_map->m_CacheHeight,
                           font_map->m_CacheCellWidth,
                           font_map->m_CacheCellHeight,
                           font_map->m_CacheCellMaxAscent);
                ResetVectorCache(font_map);
                font_map->m_IsCacheSizeDirty = 0;
                return;
            }

            ResetCache(font_map, font_map->m_GraphicsContext, texture_too_small,
                        font_map->m_CacheCellWidth, font_map->m_CacheCellHeight, font_map->m_CacheCellMaxAscent);
            font_map->m_IsCacheSizeDirty = 0;
        }
    }

    void PrepareVectorCache(HFontMap font_map, uint32_t frame)
    {
        UpdateCacheTexture(font_map);
        DM_MUTEX_SCOPED_LOCK(font_map->m_Mutex);
        if (font_map->m_SlugResetPending && frame != font_map->m_SlugOverflowFrame)
            ResetVectorCache(font_map);
    }

    static void UpdateGlyphTexture(HFontMap font_map, FontGlyph* g, int32_t x, int32_t y, int32_t offset_y)
    {
        uint32_t glyph_image_width      = g->m_Bitmap.m_Width;
        uint32_t glyph_image_height     = g->m_Bitmap.m_Height;
        uint32_t glyph_image_channels   = g->m_Bitmap.m_Channels;
        uint8_t* glyph_data             = g->m_Bitmap.m_Data;
        uint32_t glyph_data_flags       = g->m_Bitmap.m_Flags; // E.g. FONT_GLYPH_COMPRESSION_NONE;
        uint32_t glyph_data_size        = g->m_Bitmap.m_DataSize;

        void* data = 0;
        if ((FONT_GLYPH_COMPRESSION_DEFLATE & glyph_data_flags))
        {
            // When if came to choosing between the different algorithms, here are some speed/compression tests
            // Decoding 100 glyphs
            // lz4:     0.1060 ms  compression: 72%
            // deflate: 0.2190 ms  compression: 66%
            // png:     0.6930 ms  compression: 67%
            // webp:    1.5170 ms  compression: 55%
            // further improvements (different test, Android, 92 glyphs)
            // webp          2.9440 ms  compression: 55%
            // deflate       0.7110 ms  compression: 66%
            // deflate+delta 0.7680 ms  compression: 62%

            FontGlyphInflaterContext deflate_context;
            deflate_context.m_Output = font_map->m_CellTempData;
            deflate_context.m_Cursor = 0;
            dmZlib::Result zlib_result = dmZlib::InflateBuffer(glyph_data, glyph_data_size, &deflate_context, FontGlyphInflater);
            if (zlib_result != dmZlib::RESULT_OK)
            {
                dmLogError("Failed to decompress glyph (%c / %u) in font %s: %d", g->m_Codepoint, g->m_GlyphIndex, dmHashReverseSafe64(font_map->m_NameHash), zlib_result);
                return;
            }

            uint32_t uncompressed_size = deflate_context.m_Cursor;
            delta_decode(font_map->m_CellTempData, uncompressed_size);

            data = font_map->m_CellTempData;
        }
        else
        {
            uint32_t num_out_channels;
            switch(font_map->m_CacheFormat)
            {
            case dmGraphics::TEXTURE_FORMAT_LUMINANCE:  num_out_channels = 1; break;
            case dmGraphics::TEXTURE_FORMAT_RGB:        num_out_channels = 3; break;
            case dmGraphics::TEXTURE_FORMAT_RGBA:       num_out_channels = 4; break;
            default:
                dmLogWarning("Unknown texture format: %d", font_map->m_CacheFormat);
                num_out_channels = glyph_image_channels;
            }

            data = glyph_data;
            if (glyph_image_channels != num_out_channels)
            {
                data = font_map->m_CellTempData;

                uint32_t cursor = 0;
                uint8_t* tmp = font_map->m_CellTempData;;
                for (uint32_t y = 0; y < glyph_image_height; ++y)
                {
                    for (uint32_t x = 0; x < glyph_image_width; ++x)
                    {
                        uint8_t v = glyph_data[y * glyph_image_width + x];
                        for (uint32_t c = 0; c < num_out_channels; ++c)
                            tmp[cursor++] = v;
                    }
                }
            }
        }

        dmGraphics::TextureParams tex_params;
        tex_params.m_SubUpdate = true;
        tex_params.m_MipMap = 0;
        tex_params.m_Format = font_map->m_CacheFormat;
        tex_params.m_MinFilter = font_map->m_MinFilter;
        tex_params.m_MagFilter = font_map->m_MagFilter;

        tex_params.m_Width = glyph_image_width;
        tex_params.m_Height = glyph_image_height;
        tex_params.m_Depth = 1;

        tex_params.m_X = x;
        tex_params.m_Y = y + offset_y;

        tex_params.m_Data = data;

        // Upload glyph data to GPU
        dmGraphics::SetTexture(font_map->m_GraphicsContext, font_map->m_Texture, tex_params);
    }

    static bool UpdateVectorSdfGlyphTexture(HFontMap font_map, FontGlyph* glyph, int32_t x, int32_t y)
    {
        if (!font_map->m_VectorSdfTexture || !glyph->m_Bitmap.m_Data)
        {
            return false;
        }

        uint32_t width = glyph->m_Bitmap.m_Width;
        uint32_t height = glyph->m_Bitmap.m_Height;
        uint32_t channels = glyph->m_Bitmap.m_Channels;
        const uint8_t* source = glyph->m_Bitmap.m_Data;
        uint8_t* unpacked = font_map->m_CellTempData;

        if ((glyph->m_Bitmap.m_Flags & FONT_GLYPH_COMPRESSION_DEFLATE) != 0)
        {
            FontGlyphInflaterContext inflate_context;
            inflate_context.m_Output = unpacked;
            inflate_context.m_Cursor = 0;
            dmZlib::Result result = dmZlib::InflateBuffer(glyph->m_Bitmap.m_Data,
                                                          glyph->m_Bitmap.m_DataSize,
                                                          &inflate_context,
                                                          FontGlyphInflater);
            if (result != dmZlib::RESULT_OK)
            {
                dmLogError("Failed to decompress vector SDF glyph %u in font %s: %d",
                           glyph->m_GlyphIndex,
                           dmHashReverseSafe64(font_map->m_NameHash),
                           result);
                return false;
            }
            delta_decode(unpacked, inflate_context.m_Cursor);
            source = unpacked;
        }

        const uint32_t output_channels = 3;
        if (channels != output_channels)
        {
            dmLogError("Vector bitmap effects require RGB glyph data; rebuild the font");
            return false;
        }

        dmGraphics::TextureParams tex_params;
        memset(&tex_params, 0, sizeof(tex_params));
        tex_params.m_SubUpdate = true;
        tex_params.m_MipMap = 0;
        tex_params.m_Format = output_channels == 3
            ? dmGraphics::TEXTURE_FORMAT_RGB
            : dmGraphics::TEXTURE_FORMAT_LUMINANCE;
        tex_params.m_MinFilter = dmGraphics::TEXTURE_FILTER_LINEAR;
        tex_params.m_MagFilter = dmGraphics::TEXTURE_FILTER_LINEAR;
        tex_params.m_Width = width;
        tex_params.m_Height = height;
        tex_params.m_Depth = 1;
        tex_params.m_X = x;
        tex_params.m_Y = y;
        tex_params.m_Data = source;
        tex_params.m_DataSize = width * height * output_channels;
        dmGraphics::SetTexture(font_map->m_GraphicsContext, font_map->m_VectorSdfTexture, tex_params);
        return true;
    }

    static void UpdateVectorTexture(HFontMap font_map,
                                    dmGraphics::HTexture texture,
                                    dmGraphics::TextureFormat format,
                                    uint32_t width,
                                    uint32_t height,
                                    const void* data,
                                    uint32_t data_size)
    {
        dmGraphics::TextureParams tex_params;
        memset(&tex_params, 0, sizeof(tex_params));
        tex_params.m_Format = format;
        tex_params.m_Width = width;
        tex_params.m_Height = height;
        tex_params.m_Depth = 1;
        tex_params.m_MinFilter = dmGraphics::TEXTURE_FILTER_NEAREST;
        tex_params.m_MagFilter = dmGraphics::TEXTURE_FILTER_NEAREST;
        tex_params.m_Data = data;
        tex_params.m_DataSize = data_size;
        dmGraphics::SetTexture(font_map->m_GraphicsContext, texture, tex_params);
    }

    static void InvalidateGlyphCache(HFontMap font_map)
    {
        ++font_map->m_AtlasVersion;
        font_map->m_GlyphCache.Clear();
        font_map->m_CacheCursor = 0;

        for (uint32_t i = 0; i < font_map->m_CacheCellCount; ++i)
        {
            CacheGlyph* glyph = &font_map->m_Cache[i];
            glyph->m_Glyph = 0;
            glyph->m_Frame = 0;
            glyph->m_GlyphKey = 0;
            glyph->m_VectorCurveTexel = 0;
            glyph->m_VectorCurveCount = 0;
            glyph->m_VectorSdfCached = 0;
            memset(glyph->m_VectorBanding, 0, sizeof(glyph->m_VectorBanding));
        }

        if (font_map->m_SlugData)
        {
            FontVectorSlugBegin(font_map->m_SlugData);
            FontVectorPaintClear(font_map->m_VectorPaint);
        }
    }

    void ResetFontMapGlyphs(HFontMap font_map)
    {
        DM_MUTEX_SCOPED_LOCK(font_map->m_Mutex);
        // Glyph keys include the path, which stays the same across a reload.
        // Reuse the allocated cells and textures as new glyphs overwrite them.
        InvalidateGlyphCache(font_map);
        font_map->ClearGlyphs();
        font_map->m_SlugResetPending = false;
        font_map->m_IsCacheSizeTooSmall = 0;

        if (font_map->m_IsDynamic && font_map->m_Size > 0)
        {
            HFont font = FontCollectionGetFont(font_map->m_FontCollection, 0);
            float scale = FontGetScaleFromSize(font, font_map->m_Size);
            font_map->m_MaxAscent = FontGetAscent(font, scale);
            font_map->m_MaxDescent = -FontGetDescent(font, scale);
        }
    }

    static void ResetVectorCache(HFontMap font_map)
    {
        InvalidateGlyphCache(font_map);
        if (font_map->m_SlugData)
        {
            const uint32_t height = font_map->m_SlugData->m_MaxTexels / FONT_VECTOR_SLUG_WIDTH;
            if (font_map->m_SlugResetPending && height < FONT_VECTOR_SLUG_MAX_HEIGHT)
                ResizeSlugTextures(font_map, dmMath::Min(height * 2, FONT_VECTOR_SLUG_MAX_HEIGHT));
            font_map->m_SlugResetPending = false;
        }
        RecreateVectorSdfTexture(font_map);
    }

    const FontVectorPaintGlyph* GetVectorPaintGlyph(HFontMap font_map, HFont font, uint32_t glyph)
    {
        uint64_t  key[2] = { (uint64_t)(uintptr_t)font, glyph };
        uint32_t* index = font_map->m_VectorPaint->m_GlyphLookup.Get(dmHashBuffer64(key, sizeof(key)));
        return index ? &font_map->m_VectorPaint->m_Glyphs[*index] : 0;
    }

    void PrepareVectorPaintGlyphs(HFontMap font_map, HTextLayout layout, uint32_t frame, uint32_t max_glyph_count)
    {
        FontVectorPaintCache* cache = font_map->m_VectorPaint;
        uint32_t              previous_count = cache->m_Glyphs.Size();
        TextGlyph*            glyphs = TextLayoutGetGlyphs(layout);
        uint32_t              glyph_slot = 0;
        for (uint32_t i = 0; i < TextLayoutGetGlyphCount(layout) && glyph_slot < max_glyph_count; ++i)
        {
            const TextGlyph& glyph = glyphs[i];
            if (glyph.m_Flags & TEXT_GLYPH_FLAG_OBJECT || dmUtf8::IsWhiteSpace(glyph.m_Codepoint))
                continue;
            ++glyph_slot;
            if (!FontVectorPaintHasGlyph(glyph.m_Font, glyph.m_GlyphIndex))
                continue;
            uint32_t index;
            bool     has_color;
            if (!FontVectorPaintAddGlyph(cache, glyph.m_Font, glyph.m_GlyphIndex, &index, &has_color) && cache->m_Slug->m_Overflow)
            {
                font_map->m_SlugResetPending = true;
                font_map->m_SlugOverflowFrame = frame;
                break;
            }
        }
        if (cache->m_Glyphs.Size() == previous_count)
            return;
        FontVectorSlugData* data = cache->m_Slug;
        const uint32_t      atlas_height = data->m_MaxTexels / FONT_VECTOR_SLUG_WIDTH;
        UpdateVectorTexture(font_map, font_map->m_Texture, dmGraphics::TEXTURE_FORMAT_RGBA16F,
            FONT_VECTOR_SLUG_WIDTH, atlas_height, data->m_Curves.Begin(), data->m_Curves.Capacity() * sizeof(uint16_t));
        UpdateVectorTexture(font_map, font_map->m_VectorBandTexture, dmGraphics::TEXTURE_FORMAT_R32UI,
            FONT_VECTOR_SLUG_WIDTH, atlas_height, data->m_Bands.Begin(), data->m_Bands.Capacity() * sizeof(uint32_t));
        uint32_t height = dmMath::Max(1u, (cache->m_Paints.Size() + FONT_VECTOR_SLUG_WIDTH - 1) / FONT_VECTOR_SLUG_WIDTH);
        uint32_t texels = height * FONT_VECTOR_SLUG_WIDTH;
        if (cache->m_Paints.Capacity() < texels)
            cache->m_Paints.SetCapacity(texels);
        memset(cache->m_Paints.Begin() + cache->m_Paints.Size(), 0, (texels - cache->m_Paints.Size()) * sizeof(Vector4));
        UpdateVectorTexture(font_map, font_map->m_VectorPaintTexture, dmGraphics::TEXTURE_FORMAT_RGBA32F,
            FONT_VECTOR_SLUG_WIDTH, height, cache->m_Paints.Begin(), texels * sizeof(Vector4));
    }

    static bool EncodeSlugGlyph(HFontMap font_map, CacheGlyph* cache_glyph, const FontGlyph& source)
    {
        FontVectorSlugData* data = font_map->m_SlugData;
        FontVectorSlugGlyph glyph;
        if (!FontVectorSlugAddFontGlyph(data, source, font_map->m_VectorFontBands, &glyph))
        {
            if (!data->m_Overflow)
                return false;
            // Do not invalidate glyphs already submitted in this frame.
            font_map->m_SlugResetPending = true;
            font_map->m_SlugOverflowFrame = cache_glyph->m_Frame;
            dmLogWarning("Slug font atlas is full; deferring cache growth/reset to the next frame");
            return false;
        }
        if (!glyph.m_CurveCount)
            return false;
        cache_glyph->m_VectorCurveTexel = glyph.m_BandTexel;
        cache_glyph->m_VectorCurveCount = glyph.m_CurveCount;
        memcpy(cache_glyph->m_VectorBanding, glyph.m_BandTransform, sizeof(glyph.m_BandTransform));
        const uint32_t height = data->m_MaxTexels / FONT_VECTOR_SLUG_WIDTH;
        UpdateVectorTexture(font_map, font_map->m_Texture, dmGraphics::TEXTURE_FORMAT_RGBA16F,
            FONT_VECTOR_SLUG_WIDTH, height, data->m_Curves.Begin(), data->m_Curves.Capacity() * sizeof(uint16_t));
        UpdateVectorTexture(font_map, font_map->m_VectorBandTexture, dmGraphics::TEXTURE_FORMAT_R32UI,
            FONT_VECTOR_SLUG_WIDTH, height, data->m_Bands.Begin(), data->m_Bands.Capacity() * sizeof(uint32_t));
        return true;
    }

    static bool EncodeGlyphOutlineToVectorCache(HFontMap font_map, CacheGlyph* cache_glyph, FontGlyph* glyph)
    {
        return EncodeSlugGlyph(font_map, cache_glyph, *glyph);
    }

    struct CompareCacheGlyphPred
    {
        CacheGlyph* m_Glyphs;
        CompareCacheGlyphPred(CacheGlyph* glyphs)
        : m_Glyphs(glyphs) {}

        bool operator()(uint16_t ia, uint16_t ib) const
        {
            const CacheGlyph& a = m_Glyphs[ia];
            const CacheGlyph& b = m_Glyphs[ib];
            // Sort the oldest last (e.g. 0 is at the end)
            return a.m_Frame > b.m_Frame;
        }
    };

    static void SortCache(HFontMap font_map)
    {
        std::sort(font_map->m_CacheIndices, font_map->m_CacheIndices + font_map->m_CacheCursor, CompareCacheGlyphPred(font_map->m_Cache));
    }

    // Either get a free slot, or the oldest one
    static CacheGlyph* AcquireFreeGlyphFromCache(HFontMap font_map)
    {
        uint32_t i;
        if (font_map->m_CacheCursor < font_map->m_CacheCellCount)
            i = font_map->m_CacheCursor++;      // Get the unused slot
        else
            i = font_map->m_CacheCellCount-1;   // Get the oldest slot

        uint32_t index = font_map->m_CacheIndices[i];
        return &font_map->m_Cache[index];
    }

    CacheGlyph* GetFromCache(HFontMap font_map, uint64_t glyph_key, uint32_t frame)
    {
        CacheGlyph** glyphp = font_map->m_GlyphCache.Get(glyph_key);
        if (glyphp)
        {
            (*glyphp)->m_Frame = frame;
            return *glyphp;
        }
        return 0;
    }

    bool IsInCache(HFontMap font_map, uint64_t glyph_key)
    {
        DM_MUTEX_SCOPED_LOCK(font_map->m_Mutex);
        CacheGlyph** glyphp = font_map->m_GlyphCache.Get(glyph_key);
        return glyphp != 0;
    }

    static bool CanCacheTextureGrow(HFontMap font_map)
    {
        if (!font_map->m_DynamicCacheSize)
        {
            return false;
        }

        uint16_t width  = font_map->m_CacheWidth;
        uint16_t height = font_map->m_CacheHeight;
        bool result = GetNextCacheSize(font_map, &width, &height);
        return result;
    }

    CacheGlyph* AddGlyphToCache(HFontMap font_map, uint32_t frame, uint64_t glyph_key, FontGlyph* glyph, int32_t g_offset_y)
    {
        DM_MUTEX_SCOPED_LOCK(font_map->m_Mutex);

        if (font_map->m_IsVector)
        {
            // Synchronous Vector generation has no AddGlyphByIndex callback to
            // initialize an empty cache or grow cells for newly requested glyphs.
            uint16_t width = dmMath::Max((uint16_t)8, (uint16_t)glyph->m_Bitmap.m_Width);
            uint16_t height = dmMath::Max((uint16_t)8, (uint16_t)glyph->m_Bitmap.m_Height);
            if (width > font_map->m_CacheCellWidth || height > font_map->m_CacheCellHeight)
            {
                font_map->m_CacheCellWidth = dmMath::Max(width, font_map->m_CacheCellWidth);
                font_map->m_CacheCellHeight = dmMath::Max(height, font_map->m_CacheCellHeight);
                font_map->m_IsCacheSizeDirty = 1;
            }
            // Keep the current atlas intact until the next render dispatch.
            if (font_map->m_IsCacheSizeDirty)
                return 0;
        }

        if (font_map->m_CacheCellCount == 0)
            return 0;

        // Fitting inside the texture is not enough: never overwrite another cache cell.
        if (g_offset_y < 0 || glyph->m_Bitmap.m_Width > font_map->m_CacheCellWidth ||
            (int64_t)g_offset_y + glyph->m_Bitmap.m_Height > font_map->m_CacheCellHeight)
        {
            dmLogWarning("Glyph %u does not fit inside its font cache cell (%u x %u).", glyph->m_GlyphIndex, font_map->m_CacheCellWidth, font_map->m_CacheCellHeight);
            return 0;
        }

        // Since accessing glyphs will update their timestamps, we need to sort them when
        // we need to allocate a new glyph, so that we pick the oldest one
        SortCache(font_map);
        //DebugCache(font_map);

        // Locate a cache cell candidate
        CacheGlyph* cache_glyph = AcquireFreeGlyphFromCache(font_map);

        if (cache_glyph->m_Glyph)
        {
            if (cache_glyph->m_Frame == frame)
            {
                bool can_resize = CanCacheTextureGrow(font_map);
                if (can_resize)
                {
                    font_map->m_IsCacheSizeDirty = 1;
                    font_map->m_IsCacheSizeTooSmall = 1;
                    return 0;
                }

                // It means we've filled the entire cache with upload requests
                // We might then just as well skip the next uploads until the next frame
                dmLogWarning("Entire font glyph cache (%u x %u) is filled in a single frame %u ('%c' %u / %u). Consider increasing the cache for %s", font_map->m_CacheWidth, font_map->m_CacheHeight, frame, glyph->m_Codepoint < 255 ? glyph->m_Codepoint : ' ', glyph->m_Codepoint, glyph->m_GlyphIndex  , dmHashReverseSafe64(font_map->m_NameHash));
                return 0;
            }
        }

        if (cache_glyph->m_Glyph) // It already existed in the cache
        {
            // Clear the old data from the cache
            font_map->m_GlyphCache.Erase(cache_glyph->m_GlyphKey);
        }

        if (font_map->m_IsVector)
        {
            uint32_t glyph_image_width = glyph->m_Bitmap.m_Width;
            uint32_t glyph_image_height = glyph->m_Bitmap.m_Height;
            cache_glyph->m_Glyph = glyph;
            cache_glyph->m_GlyphKey = glyph_key;
            cache_glyph->m_Frame = frame;
            cache_glyph->m_VectorSdfCached = 0;

            if (!EncodeGlyphOutlineToVectorCache(font_map, cache_glyph, glyph))
            {
                cache_glyph->m_Glyph = 0;
                cache_glyph->m_GlyphKey = 0;
                cache_glyph->m_Frame = 0;
                return 0;
            }

            if (HasVectorEffects(font_map))
            {
                if ((cache_glyph->m_X + glyph_image_width) > font_map->m_CacheWidth ||
                    (cache_glyph->m_Y + glyph_image_height) > font_map->m_CacheHeight)
                {
                    cache_glyph->m_Glyph = 0;
                    cache_glyph->m_GlyphKey = 0;
                    cache_glyph->m_Frame = 0;
                    font_map->m_IsCacheSizeDirty = 1;
                    font_map->m_IsCacheSizeTooSmall = 1;
                    return 0;
                }
                cache_glyph->m_VectorSdfCached =
                    UpdateVectorSdfGlyphTexture(font_map, glyph, cache_glyph->m_X, cache_glyph->m_Y) ? 1 : 0;
                if (!cache_glyph->m_VectorSdfCached)
                {
                    dmLogError("Failed to cache the runtime SDF shadow for glyph %u in %s",
                               glyph->m_GlyphIndex,
                               dmHashReverseSafe64(font_map->m_NameHash));
                    cache_glyph->m_Glyph = 0;
                    cache_glyph->m_GlyphKey = 0;
                    cache_glyph->m_Frame = 0;
                    return 0;
                }
            }

            font_map->m_GlyphCache.Put(glyph_key, cache_glyph);
            return cache_glyph;
        }

        // If the blit would write outside of the texture, then we try to resize it
        int32_t  glyph_image_width  = glyph->m_Bitmap.m_Width;
        int32_t  glyph_image_height = glyph->m_Bitmap.m_Height;
        int32_t  glyph_x            = cache_glyph->m_X;
        int32_t  glyph_y            = cache_glyph->m_Y + g_offset_y;
        if (glyph_x < 0 || glyph_y < 0 ||
            glyph_x + glyph_image_width > font_map->m_CacheWidth ||
            glyph_y + glyph_image_height > font_map->m_CacheHeight)
        {
            bool can_resize = glyph_x >= 0 && glyph_y >= 0 && CanCacheTextureGrow(font_map);
            if (can_resize)
            {
                font_map->m_IsCacheSizeDirty = 1;
                font_map->m_IsCacheSizeTooSmall = 1;
                return 0;
            }

            // It means we've filled the entire cache with upload requests
            // We might then just as well skip the next uploads until the next frame
            dmLogWarning("The font glyph cache (%u x %u) needed resizing to fit glyph bitmap.", font_map->m_CacheWidth, font_map->m_CacheHeight);
            return 0;
        }

        cache_glyph->m_Glyph = glyph;
        cache_glyph->m_GlyphKey = glyph_key;
        cache_glyph->m_Frame = frame;

        font_map->m_GlyphCache.Put(glyph_key, cache_glyph);

        UpdateGlyphTexture(font_map, glyph, cache_glyph->m_X, cache_glyph->m_Y, g_offset_y);
        return cache_glyph;
    }


    HFontCollection GetFontCollection(dmRender::HFontMap font_map)
    {
        return font_map->m_FontCollection;
    }

    uint32_t GetFontMapResourceSize(HFontMap font_map)
    {
        DM_MUTEX_SCOPED_LOCK(font_map->m_Mutex);
        uint32_t size = sizeof(FontMap);
        // The cache size
        size += font_map->m_CacheCellCount*( (sizeof(CacheGlyph) * sizeof(uint32_t)) );
        // The texture size
        if (font_map->m_Texture)
            size += dmGraphics::GetTextureResourceSize(font_map->m_GraphicsContext, font_map->m_Texture);
        if (font_map->m_VectorBandTexture)
            size += dmGraphics::GetTextureResourceSize(font_map->m_GraphicsContext, font_map->m_VectorBandTexture);
        if (font_map->m_SlugData)
            size += sizeof(FontVectorSlugData) + font_map->m_SlugData->m_Curves.Capacity() * sizeof(uint16_t) + font_map->m_SlugData->m_Bands.Capacity() * sizeof(uint32_t);
        if (font_map->m_VectorPaintTexture)
            size += dmGraphics::GetTextureResourceSize(font_map->m_GraphicsContext, font_map->m_VectorPaintTexture);
        if (font_map->m_VectorPaint)
        {
            FontVectorPaintCache* paint = font_map->m_VectorPaint;
            size += sizeof(*paint) + paint->m_Paths.Capacity() * sizeof(FontVectorPaintPath) +
                    paint->m_LayerScratch.Capacity() * sizeof(FontVectorPaintLayer) + paint->m_Glyphs.Capacity() * sizeof(FontVectorPaintGlyph) +
                    paint->m_Paints.Capacity() * sizeof(Vector4);
        }
        if (font_map->m_VectorSdfTexture)
            size += dmGraphics::GetTextureResourceSize(font_map->m_GraphicsContext, font_map->m_VectorSdfTexture);
        size += font_map->m_DecorationVertices.Capacity() * sizeof(FontGlyphVertex);
        if (font_map->m_EffectCache)
        {
            size += FontGetEffectCacheResourceSize(font_map->m_EffectCache);
        }
        return size;
    }

    // Test functions begin
    bool VerifyFontMapMinFilter(dmRender::HFontMap font_map, dmGraphics::TextureFilter filter)
    {
        return font_map->m_MinFilter == filter;
    }

    bool VerifyFontMapMagFilter(dmRender::HFontMap font_map, dmGraphics::TextureFilter filter)
    {
        return font_map->m_MagFilter == filter;
    }
}
