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

#include "res_font.h"
#include "res_font_private.h"
#include "res_glyph_bank.h"
#include "res_ttf.h"
#include <font/fontgen.h>

#include <string.h>

#include <dlib/dstrings.h>
#include <dlib/log.h>
#include <dlib/static_assert.h>
#include <dlib/time.h>
#include <dlib/utf8.h>

#include <font/font.h>
#include <font/fontcollection.h>
#include <font/text_layout.h>
#include <render/font/fontmap.h>
#include <render/font/font_renderer.h>
#include <render/render_ddf.h>

#include <dmsdk/gamesys/resources/res_material.h>

namespace dmGameSystem
{
    DM_STATIC_ASSERT((uint32_t)dmRenderDDF::CompiledStyle::PIXELS == (uint32_t)TEXT_FONT_SIZE_PIXELS, Font_Size_Pixels_Mismatch);
    DM_STATIC_ASSERT((uint32_t)dmRenderDDF::CompiledStyle::EM == (uint32_t)TEXT_FONT_SIZE_EM, Font_Size_Em_Mismatch);
    DM_STATIC_ASSERT((uint32_t)dmRenderDDF::CompiledStyle::OFFSET == (uint32_t)TEXT_FONT_SIZE_OFFSET, Font_Size_Offset_Mismatch);

    const static dmhash_t EXT_HASH_TTF = dmHashString64("ttf");
    const static dmhash_t EXT_HASH_OTF = dmHashString64("otf");
    const static dmhash_t EXT_HASH_FONTC = dmHashString64("fontc");
    const static dmhash_t SAMPLER_HASH_CURVE_TEXTURE = dmHashString64("curve_texture");

    struct FontResourceContext
    {
        dmRender::HRenderContext m_RenderContext;
    };

    struct ImageDataHeader
    {
        uint8_t m_Compression; // FontGlyphCompression
    };

    static bool RegisterFontStyles(HFontCollection collection, const dmRenderDDF::FontMap* ddf)
    {
        for (uint32_t i = 0; i < ddf->m_Styles.m_Count; ++i)
        {
            const dmRenderDDF::CompiledStyle& source = ddf->m_Styles[i];
            if (!source.m_Name[0] || source.m_NameHash != dmHashString64(source.m_Name) ||
                FontCollectionGetNamedStyle(collection, source.m_NameHash) ||
                source.m_FaceColor.m_Count != 4 || source.m_OutlineColor.m_Count != 4 || source.m_ShadowColor.m_Count != 4 ||
                (source.m_FontSizeUnit != dmRenderDDF::CompiledStyle::PIXELS &&
                 source.m_FontSizeUnit != dmRenderDDF::CompiledStyle::EM &&
                 source.m_FontSizeUnit != dmRenderDDF::CompiledStyle::OFFSET) ||
                (source.m_Flags & ~1023u) || source.m_Effects.m_Count > UINT16_MAX)
                return false;
            TextRenderStyle style = {};
            memcpy(style.m_FaceColor, source.m_FaceColor.m_Data, sizeof(style.m_FaceColor));
            memcpy(style.m_OutlineColor, source.m_OutlineColor.m_Data, sizeof(style.m_OutlineColor));
            memcpy(style.m_ShadowColor, source.m_ShadowColor.m_Data, sizeof(style.m_ShadowColor));
            style.m_Flags = source.m_Flags;
            style.m_FontSize = source.m_FontSize;
            style.m_FontSizeUnit = (TextFontSizeUnit)(uint32_t)source.m_FontSizeUnit;
            style.m_OutlineWidth = source.m_OutlineWidth;
            style.m_ShadowX = source.m_ShadowX;
            style.m_ShadowY = source.m_ShadowY;
            style.m_ShadowBlur = source.m_ShadowBlur;
            style.m_OutlineAlpha = source.m_OutlineAlpha;
            style.m_ShadowAlpha = source.m_ShadowAlpha;
            TextNamedStyleDecoration decoration = {};
            decoration.m_Flags = source.m_DecorationFlags;
            decoration.m_UnderlinePattern = source.m_UnderlinePattern;
            decoration.m_StrikePattern = source.m_StrikePattern;
            dmArray<TextEffect> effects;
            effects.SetCapacity(source.m_Effects.m_Count);
            for (uint32_t j = 0; j < source.m_Effects.m_Count; ++j)
            {
                const dmRenderDDF::StyleEffect& input = source.m_Effects[j];
                TextEffect                      effect = {};
                effect.m_Type = (uint16_t)input.m_Type;
                if (input.m_Fit > TEXT_EFFECT_FIT_BLOCK)
                {
                    return false;
                }
                if (effect.m_Type == TEXT_EFFECT_GRADIENT)
                {
                    if (input.m_Colors.m_Count != 16 || input.m_GradientMode > TEXT_GRADIENT_MODE_SPATIAL)
                    {
                        return false;
                    }
                    if (input.m_GradientMode == TEXT_GRADIENT_MODE_SPATIAL)
                    {
                        if (input.m_Positions.m_Count != 4 || input.m_Parameters.m_Count != 6 ||
                            input.m_StopCount < 1 || input.m_StopCount > 4 || input.m_ColorType > FONT_COLOR_EFFECT_FOUR_CORNER ||
                            (input.m_ColorType == FONT_COLOR_EFFECT_COLOR && input.m_StopCount != 1) ||
                            (input.m_ColorType == FONT_COLOR_EFFECT_FOUR_CORNER && input.m_StopCount != 4))
                        {
                            return false;
                        }
                        FontColorEffect& color = effect.m_Gradient.m_Color;
                        for (uint32_t stop = 0; stop < 4; ++stop)
                        {
                            for (uint32_t channel = 0; channel < 4; ++channel)
                            {
                                color.m_Colors[stop][channel] = (uint8_t)(input.m_Colors[stop * 4 + channel] * 255.0f + 0.5f);
                            }
                        }
                        memcpy(color.m_Positions, input.m_Positions.m_Data, sizeof(color.m_Positions));
                        memcpy(color.m_Parameters, input.m_Parameters.m_Data, sizeof(color.m_Parameters));
                        color.m_Type = input.m_ColorType;
                        color.m_StopCount = input.m_StopCount;
                        color.m_Flags = input.m_Hz != 0.0f ? FONT_COLOR_EFFECT_MIRROR : 0;
                    }
                    else
                    {
                        memcpy(effect.m_Gradient.m_Corners.m_BottomLeft, input.m_Colors.m_Data, 16 * sizeof(float));
                    }
                    effect.m_Flags = TEXT_EFFECT_AFFECTS_COLOR;
                    effect.m_Gradient.m_Hz = input.m_Hz;
                    effect.m_Gradient.m_Fit = input.m_Fit;
                    effect.m_Gradient.m_Mode = input.m_GradientMode;
                }
                else if (effect.m_Type == TEXT_EFFECT_WAVE)
                {
                    effect.m_Flags = TEXT_EFFECT_AFFECTS_POSITION;
                    effect.m_Wave.m_Amplitude = input.m_Amplitude;
                    effect.m_Wave.m_Hz = input.m_Hz;
                    effect.m_Wave.m_Wavelength = input.m_Wavelength;
                    effect.m_Wave.m_Fit = input.m_Fit;
                }
                else if (effect.m_Type == TEXT_EFFECT_SHAKE)
                {
                    effect.m_Flags = TEXT_EFFECT_AFFECTS_POSITION;
                    effect.m_Shake.m_Amplitude = input.m_Amplitude;
                    effect.m_Shake.m_Hz = input.m_Hz;
                    effect.m_Shake.m_Fit = input.m_Fit;
                }
                else
                    return false;
                effects.Push(effect);
            }
            FontCollectionSetNamedStyle(collection, source.m_NameHash, style, effects.Begin(), effects.Size());
            FontCollectionSetNamedStyleDecoration(collection, source.m_NameHash, decoration);
        }
        return true;
    }

    template<typename T>
    static void SwapVar(T& a, T& b)
    {
        T tmp = a;
        a = b;
        b = tmp;
    }

    static void TextCallbackJobInfo(void* cbk_ctx, int result, const char* errmsg);

    FontResource::FontResource()
    {
        memset(this, 0, sizeof(*this));
        m_Version = 1;
    }

    // Used when recreating a font
    void FontResource::Swap(FontResource* src)
    {
        SwapVar(m_DDF, src->m_DDF);
        SwapVar(m_FontMap, src->m_FontMap);
        ++m_MapGeneration;
        SwapVar(m_PathHash, src->m_PathHash);
        SwapVar(m_MaterialResource, src->m_MaterialResource);
        SwapVar(m_GlyphBankResource, src->m_GlyphBankResource);
        SwapVar(m_TTFResource, src->m_TTFResource);
        SwapVar(m_Jobs, src->m_Jobs);
        SwapVar(m_CacheCellPadding, src->m_CacheCellPadding);
        SwapVar(m_IsDynamic, src->m_IsDynamic);
        SwapVar(m_Padding, src->m_Padding);

        this->m_TTFResources.Swap(src->m_TTFResources);
        this->m_FontHashes.Swap(src->m_FontHashes);
        // Keep pending jobs with the swapped-out font state so the temporary resource
        // can cancel them during recreate teardown.
        this->m_PendingJobs.Swap(src->m_PendingJobs);
        SwapVar(m_PrewarmJob, src->m_PrewarmJob);
    }

    static void PushPendingJob(FontResource* font, FontJobResourceInfo* job_info)
    {
        if (font->m_PendingJobs.Full())
            font->m_PendingJobs.OffsetCapacity(2);
        font->m_PendingJobs.Push(job_info);

        if (job_info->m_Job)
            JobSystemPushJob(font->m_Jobs, job_info->m_Job);
    }

    static void RemovePendingJob(FontResource* font, FontJobResourceInfo* job_info)
    {
        for (uint32_t i = 0; i < font->m_PendingJobs.Size(); ++i)
        {
            if (font->m_PendingJobs[i] == job_info)
            {
                font->m_PendingJobs.EraseSwap(i);
                return;
            }
        }
    }

    static void DeallocateJobResourceInfo(dmResource::HFactory factory, FontJobResourceInfo* job_info)
    {
        // Job cleanup can still use the face to free unfinished glyphs.
        FontGenDestroyJobData(job_info->m_FontGenJobData);
        for (uint32_t i = 0; i < job_info->m_Faces.Size(); ++i)
        {
            ReleaseTTFReference(factory, job_info->m_Faces[i]);
        }

        delete job_info;
    }

    static void CancelPendingJobs(FontResource* font)
    {
        if (font->m_PendingJobs.Empty())
        {
            return;
        }

        font->m_Destroying = 1;
        for (uint32_t i = 0; i < font->m_PendingJobs.Size(); ++i)
        {
            FontJobResourceInfo* job_info = font->m_PendingJobs[i];
            HJob hjob = job_info->m_Job;

            if (hjob)
            {
                JobSystemResult jr = JobSystemCancelJob(font->m_Jobs, hjob);
                while (JOBSYSTEM_RESULT_PENDING == jr)
                {
                    dmTime::Sleep(1000);
                    jr = JobSystemCancelJob(font->m_Jobs, hjob);
                }
            }

            DeallocateJobResourceInfo(font->m_Factory, job_info);
        }
        font->m_PendingJobs.SetSize(0);
        font->m_PrewarmJob = 0;
        font->m_Destroying = 0;
    }

    static void OnTTFReload(void* context, HFont previous, HFont replacement);

    // A .fontc reload swaps maps between resources. Follow the map so the
    // listener always finds the owner of the collection that uses this face.
    static void ListenToTTF(TTFResource* ttf, dmRender::HFontMap map)
    {
        if (ttf->m_Listeners.Full())
        {
            ttf->m_Listeners.OffsetCapacity(2);
        }

        TTFListener listener;
        listener.m_Reload = OnTTFReload;
        listener.m_Context = map;
        ttf->m_Listeners.Push(listener);
    }

    static void StopListeningToTTF(TTFResource* ttf, dmRender::HFontMap map)
    {
        for (uint32_t i = 0; i < ttf->m_Listeners.Size(); ++i)
        {
            if (ttf->m_Listeners[i].m_Context == map)
            {
                ttf->m_Listeners.EraseSwap(i);
                return;
            }
        }
    }

    static void ReleaseResourceIter(FontResource* font, const uint64_t* hash, TTFResource** presource)
    {
        (void)hash;
        StopListeningToTTF(*presource, font->m_FontMap);
        dmResource::Release(font->m_Factory, *presource);
    }

    static void ReleaseResources(dmResource::HFactory factory, FontResource* resource)
    {
        if (resource->m_Jobs)
        {
            CancelPendingJobs(resource);
        }

        if (resource->m_MaterialResource)
            dmResource::Release(factory, (void*) resource->m_MaterialResource);
        resource->m_MaterialResource = 0;
        if (resource->m_GlyphBankResource)
            dmResource::Release(factory, (void*) resource->m_GlyphBankResource);
        resource->m_GlyphBankResource = 0;

        resource->m_TTFResources.Iterate(ReleaseResourceIter, resource);
        resource->m_TTFResources.Clear();
        resource->m_FontHashes.Clear();
    }

    static bool IsGlyphCachedCallback(void* context, HFont font, uint32_t glyph_index)
    {
        FontJobResourceInfo* job_info = (FontJobResourceInfo*)context;
        return ResFontIsGlyphIndexCached(job_info->m_Resource, font, glyph_index);
    }

    static FontResult AddGlyphCallback(void* context, HFont font, FontGlyph* glyph)
    {
        FontJobResourceInfo* job_info = (FontJobResourceInfo*)context;
        dmResource::Result result = ResFontAddGlyph(job_info->m_Resource, font, glyph);
        return result == dmResource::RESULT_OK ? FONT_RESULT_OK : FONT_RESULT_ERROR;
    }

    static FontJobResourceInfo* CreateJobResourceInfo(dmResource::HFactory factory, FontResource* resource, uint32_t glyph_count,
                                                        FPrewarmTextCallback cbk, void* cbk_ctx)
    {
        FontJobResourceInfo* job_info = new FontJobResourceInfo;
        job_info->m_Job = 0;
        job_info->m_Callback = cbk;
        job_info->m_CallbackContext = cbk_ctx;
        job_info->m_Resource = resource;

        job_info->m_Faces.SetCapacity(resource->m_TTFResources.Size());
        dmHashTable64<TTFResource*>::Iterator iter = resource->m_TTFResources.GetIterator();
        while (iter.Next())
        {
            job_info->m_Faces.Push(AcquireTTFReference(factory, iter.GetValue()));
        }

        FontInfo font_info;
        ResFontGetInfo(resource, &font_info);

        FontGenParams font_gen_params = {};
        font_gen_params.m_UserContext  = job_info;
        font_gen_params.m_IsGlyphCached = IsGlyphCachedCallback;
        font_gen_params.m_AddGlyph      = AddGlyphCallback;
        font_gen_params.m_Complete      = TextCallbackJobInfo;
        font_gen_params.m_Jobs          = resource->m_Jobs;
        font_gen_params.m_Size          = font_info.m_Size;
        font_gen_params.m_OutlineWidth  = font_info.m_OutlineWidth;
        font_gen_params.m_ShadowBlur    = font_info.m_ShadowBlur;
        font_gen_params.m_IsSdf         = font_info.m_OutputFormat == dmRenderDDF::TYPE_DISTANCE_FIELD;
        font_gen_params.m_IsVector      = dmRender::GetFontMapIsVector(resource->m_FontMap);
        font_gen_params.m_BitmapEffects = resource->m_DDF->m_VectorBitmapEffects;
        font_gen_params.m_HasOutline = resource->m_DDF->m_OutlineWidth > 0.0f && resource->m_DDF->m_OutlineAlpha > 0.0f;
        font_gen_params.m_HasShadow = resource->m_DDF->m_ShadowAlpha > 0.0f &&
            (resource->m_DDF->m_ShadowBlur > 0 || resource->m_DDF->m_ShadowX != 0.0f || resource->m_DDF->m_ShadowY != 0.0f);

        // Preallocate the scratch memory for the job.
        job_info->m_FontGenJobData = FontGenCreateJobData(&font_gen_params, glyph_count);
        return job_info;
    }

    static void PrewarmGlyphsCallback(void* ctx, int, const char*)
    {
        FontResource* font = (FontResource*)ctx;
        font->m_Prewarming = 0;
        font->m_PrewarmDone = 1;
    }

    static void DestroyJobInfo(FontJobResourceInfo* job_info)
    {
        FontResource* resource = job_info->m_Resource;
        if (resource->m_PrewarmJob == job_info)
            resource->m_PrewarmJob = 0;
        RemovePendingJob(resource, job_info);
        DeallocateJobResourceInfo(resource->m_Factory, job_info);
    }

    static void TextCallbackJobInfo(void* cbk_ctx, int result, const char* errmsg)
    {
        FontJobResourceInfo* job_info = (FontJobResourceInfo*)cbk_ctx;

        FPrewarmTextCallback callback = job_info->m_Callback;
        void* callback_context = job_info->m_CallbackContext;
        char errmsg_copy[128];
        const char* callback_errmsg = 0;
        if (errmsg)
        {
            dmStrlCpy(errmsg_copy, errmsg, sizeof(errmsg_copy));
            callback_errmsg = errmsg_copy;
        }

        DestroyJobInfo(job_info);

        if (callback)
            callback(callback_context, result, callback_errmsg);
    }

    static dmResource::Result PrewarmText(FontResource* resource, const char* text, FPrewarmTextCallback cbk, void* cbk_ctx, bool update_from_resource)
    {
        if (!resource->m_IsDynamic)
        {
            return dmResource::RESULT_NOT_SUPPORTED;
        }

        if (resource->m_Destroying)
        {
            return dmResource::RESULT_INVAL;
        }

        dmRender::HFontMap font_map = resource->m_FontMap;

        dmArray<uint32_t> codepoints;
        TextToCodePoints(text ? text : "", codepoints);

        TextLayoutSettings settings = {0};
        settings.m_Size = dmRender::GetFontMapSize(font_map);

        TextLayout* layout = 0;
        HFontCollection font_collection = dmRender::GetFontCollection(font_map);
        TextResult r = TextLayoutCreate(font_collection, codepoints.Begin(), codepoints.Size(), &settings, &layout);
        if (TEXT_RESULT_OK != r)
        {
            return dmResource::RESULT_UNKNOWN_ERROR;
        }

        uint32_t    glyph_count = TextLayoutGetGlyphCount(layout);
        TextGlyph*  glyphs      = TextLayoutGetGlyphs(layout);

        // Increment all resource before we send them to the thread
        FontJobResourceInfo* job_info = CreateJobResourceInfo(resource->m_Factory, resource, glyph_count, cbk, cbk_ctx);
        bool started;
        if (update_from_resource)
            started = FontGenStartGlyphs(job_info->m_FontGenJobData, glyphs, glyph_count);
        else
        {
            job_info->m_Job = FontGenAddGlyphs(job_info->m_FontGenJobData, glyphs, glyph_count);
            started = job_info->m_Job != 0;
        }

        TextLayoutRelease(layout);

        if (!started)
        {
            DestroyJobInfo(job_info);
            return dmResource::RESULT_INVALID_DATA;
        }

        if (update_from_resource)
            resource->m_PrewarmJob = job_info;
        PushPendingJob(resource, job_info);
        return dmResource::RESULT_OK;
    }

    dmResource::Result ResFontPrewarmText(FontResource* resource, const char* text, FPrewarmTextCallback cbk, void* cbk_ctx)
    {
        return PrewarmText(resource, text, cbk, cbk_ctx, false);
    }

    static uint32_t GetResourceSize(FontResource* font)
    {
        uint32_t size = sizeof(FontResource);
        size += sizeof(dmRenderDDF::FontMap); // the ddf pointer
        size += font->m_ResourceSize;
        return size + dmRender::GetFontMapResourceSize(font->m_FontMap);
    }

    static void DeleteFontResource(dmResource::HFactory factory, FontResource* font_map)
    {
        ReleaseResources(factory, font_map);

        if (font_map->m_FontMap)
            dmRender::DeleteFontMap(font_map->m_FontMap);

        if (font_map->m_DDF)
        {
            dmDDF::FreeMessage(font_map->m_DDF);
            font_map->m_DDF = 0;
        }

        delete font_map;
    }

    // Api for the font renderer

    static inline bool IsDynamic(const dmRenderDDF::FontMap* ddf)
    {
        // If it's empty, we don't have a glyph bank
        return ddf->m_GlyphBank[0] == 0;
    }

    static bool IsVectorMaterial(MaterialResource* material_resource)
    {
        return material_resource &&
               material_resource->m_Material &&
               dmRender::GetMaterialSamplerUnit(material_resource->m_Material, SAMPLER_HASH_CURVE_TEXTURE) != dmRender::INVALID_SAMPLER_UNIT;
    }

    static dmResource::Result AcquireResources(FontResourceContext* context, dmResource::HFactory factory, dmRenderDDF::FontMap* ddf,
                                                    FontResource* font_map, const char* filename)
    {
        font_map->m_DDF = ddf;

        const char* material_path = ddf->m_Material;
        dmResource::Result result = dmResource::Get(factory, material_path, (void**) &font_map->m_MaterialResource);
        if (result != dmResource::RESULT_OK)
        {
            return result;
        }

        if (IsDynamic(ddf))
        {
            result = dmResource::Get(factory, ddf->m_Font, (void**) &font_map->m_TTFResource);
            if (result != dmResource::RESULT_OK)
            {
                dmLogError("Failed to find font '%s': %d\n", ddf->m_Font, result);
                return result;
            }
        }
        else
        {
            result = dmResource::Get(factory, ddf->m_GlyphBank, (void**) &font_map->m_GlyphBankResource);
            if (result != dmResource::RESULT_OK)
            {
                return result;
            }
        }
        return dmResource::RESULT_OK;
    }

    static void SetupDynamicFontState(dmResource::HFactory factory, FontResource* font)
    {
        if (font->m_TTFResources.Full())
        {
            font->m_TTFResources.OffsetCapacity(4);
            font->m_FontHashes.OffsetCapacity(4);
        }

        HFont hfont = dmGameSystem::GetFont(font->m_TTFResource);
        uint32_t font_hash = FontGetPathHash(hfont);
        dmhash_t ttf_hash;
        dmResource::GetPath(factory, font->m_TTFResource, &ttf_hash);

        font->m_TTFResources.Put(ttf_hash, font->m_TTFResource);
        font->m_FontHashes.Put(font_hash, ttf_hash);

        font->m_Jobs = dmResource::GetJobThread(factory);
        font->m_PendingJobs.SetCapacity(1); // each font will need at least one job
    }

    static float CalcPadding(dmRenderDDF::FontMap* ddf, float* outline_padding, float* shadow_padding)
    {
        float base_padding = FontGenGetBasePadding();
        *outline_padding = ddf->m_OutlineWidth;
        *shadow_padding = ddf->m_ShadowBlur;
        return base_padding + *outline_padding + *shadow_padding;
    }

    static float CalcSdfValue(float padding, float width)
    {
        return SDF_EDGE_VALUE - FONT_SDF_DISTANCE_SCALE * width / padding;
    }

    static void SetupParamsBase(dmRenderDDF::FontMap* ddf, dmhash_t name_hash, dmRender::FontMapParams* params)
    {
        params->m_NameHash           = name_hash;
        params->m_ShadowX            = ddf->m_ShadowX;
        params->m_ShadowY            = ddf->m_ShadowY;
        params->m_ShadowBlur         = ddf->m_ShadowBlur;
        params->m_OutlineWidth       = ddf->m_OutlineWidth;
        params->m_OutlineAlpha       = ddf->m_OutlineAlpha;
        params->m_ShadowAlpha        = ddf->m_ShadowAlpha;
        params->m_Alpha              = ddf->m_Alpha;
        params->m_LayerMask          = ddf->m_LayerMask;
        params->m_Padding            = ddf->m_Padding;
        params->m_ImageFormat        = ddf->m_OutputFormat;

        params->m_SdfSpread          = ddf->m_SdfSpread;
        params->m_SdfOutline         = ddf->m_SdfOutline;
        params->m_SdfShadow          = ddf->m_SdfShadow;
        params->m_IsDynamic          = 0;
    }

    static float GetMaxCellWidth(HFont hfont, float scale, const char* text)
    {
        float cell_width = 0;

        FontGlyphOptions options;

        const char* cursor = text;
        uint32_t codepoint = 0;
        while ((codepoint = dmUtf8::NextChar(&cursor)))
        {
            if (dmUtf8::IsWhiteSpace(codepoint))
                continue;

            FontGlyph glyph;
            options.m_Scale = scale;
            FontResult r = FontGetGlyph(hfont, codepoint, &options, &glyph);
            if (r == FONT_RESULT_OK)
            {
                cell_width = dmMath::Max(cell_width, glyph.m_Width);
            }
        }
        return cell_width;
    }

    static void SetupParamsForDynamicFont(dmRenderDDF::FontMap* ddf, const char* filename, HFont hfont, dmRender::FontMapParams* params)
    {
        // font-df.fp reads blurred shadow data from the blue channel. Keep the
        // legacy three-channel cache contract for SDF fonts. Vector effect
        // atlases also use three channels: coverage, distance, and blurred shadow.
        params->m_GlyphChannels = ddf->m_VectorBitmapEffects || ddf->m_ShadowBlur > 0.0f ? 3 : 1;

        float outline_padding;
        float shadow_padding; // the extra padding for the shadow blur
        float padding           = CalcPadding(ddf, &outline_padding, &shadow_padding);
        if (ddf->m_VectorBitmapEffects)
            padding = dmMath::Max(padding, ddf->m_OutlineWidth + 3.0f * ddf->m_ShadowBlur + 3.0f);

        params->m_SdfSpread     = padding;
        params->m_SdfOutline    = CalcSdfValue(padding, outline_padding);
        params->m_IsDynamic     = 1;

        float sdf_shadow = 1.0f;
        if (shadow_padding)
        {
            sdf_shadow = CalcSdfValue(padding, shadow_padding);
        }
        params->m_SdfShadow = sdf_shadow;

        float scale = 0.0f;
        if (ddf->m_Size > 0)
        {
            scale = FontGetScaleFromSize(hfont, ddf->m_Size);
            params->m_MaxAscent     = FontGetAscent(hfont, scale);
            params->m_MaxDescent    = -FontGetDescent(hfont, scale);
        }

        bool dynamic_cache_size = ddf->m_CacheWidth == 0 || ddf->m_CacheHeight == 0;
        if (dynamic_cache_size)
        {
            // From Fontc.java
            params->m_CacheMaxWidth = 2048;
            params->m_CacheMaxHeight= 4096;
            // no real point in starting too small
            params->m_CacheWidth    = 64;
            params->m_CacheHeight   = 64;
        }
        else
        {
            // If we have a fixed size, let's stick to it
            params->m_CacheMaxWidth = ddf->m_CacheWidth;
            params->m_CacheMaxHeight= ddf->m_CacheHeight;
            params->m_CacheWidth    = ddf->m_CacheWidth;
            params->m_CacheHeight   = ddf->m_CacheHeight;
        }

        params->m_CacheCellWidth     = 0;
        params->m_CacheCellHeight    = 0;
        params->m_CacheCellMaxAscent = 0;

        bool all_chars = ddf->m_AllChars;
        bool has_chars = ddf->m_Characters != 0 && ddf->m_Characters[0] != 0;
        if (ddf->m_Size > 0 && !all_chars && has_chars)
        {
            // We can make a guesstimate of the needed cache and cell sizes
            float cell_width = GetMaxCellWidth(hfont, scale, ddf->m_Characters);
            int32_t cell_ascent = (int32_t)ceilf(params->m_MaxAscent) + (int32_t)ceilf(padding);
            int32_t cell_descent = (int32_t)ceilf(params->m_MaxDescent) + (int32_t)ceilf(padding);

            // The cell and its baseline must use the same padded vertical extents.
            params->m_CacheCellWidth     = (uint32_t)ceilf(cell_width) + 2 * ceilf(padding);
            params->m_CacheCellHeight    = (uint32_t)dmMath::Max(1, cell_ascent + cell_descent);
            params->m_CacheCellMaxAscent = cell_ascent;

            if (dynamic_cache_size)
            {
                // We want to grow dynamically, so let's make a good guesstimate to fit all prewarming glyphs
                params->m_CacheWidth = 1;
                params->m_CacheHeight = 1;
                uint32_t num_chars = dmUtf8::StrLen(ddf->m_Characters);

                uint32_t prewarm_area = params->m_CacheCellWidth * params->m_CacheCellHeight * num_chars;
                uint32_t max_area = params->m_CacheMaxWidth * params->m_CacheMaxHeight;

                uint32_t size = params->m_CacheWidth * params->m_CacheHeight;
                while (size < prewarm_area && size < max_area)
                {
                    if (params->m_CacheWidth < params->m_CacheHeight)
                        params->m_CacheWidth *= 2;
                    else
                        params->m_CacheHeight *= 2;
                    size = params->m_CacheWidth * params->m_CacheHeight;
                }
            }
        }
    }

    static void SetupParamsForGlyphBank(dmRenderDDF::FontMap* ddf, const char* filename, dmFontDDF::GlyphBank* glyph_bank, dmRender::FontMapParams* params)
    {
        params->m_GlyphChannels      = glyph_bank->m_GlyphChannels;
        params->m_CacheWidth         = glyph_bank->m_CacheWidth;
        params->m_CacheHeight        = glyph_bank->m_CacheHeight;

        params->m_MaxAscent          = glyph_bank->m_MaxAscent;
        params->m_MaxDescent         = glyph_bank->m_MaxDescent;
        params->m_CacheCellWidth     = glyph_bank->m_CacheCellWidth;
        params->m_CacheCellHeight    = glyph_bank->m_CacheCellHeight;
        params->m_CacheCellMaxAscent = glyph_bank->m_CacheCellMaxAscent;
        params->m_CacheCellPadding   = glyph_bank->m_GlyphPadding;
        // These settings compensate for legacy bitmap-based measurement.
        // Native layout metrics already match the editor's text measurement.
        params->m_IsMonospaced       = glyph_bank->m_IsMonospaced && !glyph_bank->m_HasLayoutMetrics;
        params->m_Padding            = glyph_bank->m_HasLayoutMetrics ? 0 : glyph_bank->m_Padding;
    }

    HFontCollection ResFontGetFontCollection(FontResource* resource)
    {
        return dmRender::GetFontCollection(resource->m_FontMap);
    }

    TTFResource* ResFontGetTTFResourceFromFont(FontResource* resource, HFont font)
    {
        dmhash_t* path_hash = resource->m_FontHashes.Get(FontGetPathHash(font));
        if (!path_hash)
            return 0;
        TTFResource** ttfresource = resource->m_TTFResources.Get(*path_hash);
        return ttfresource != 0 ? *ttfresource : 0;
    }

    dmhash_t ResFontGetPathHashFromFont(FontResource* resource, HFont font)
    {
        dmhash_t* path_hash = resource->m_FontHashes.Get(FontGetPathHash(font));
        if (!path_hash)
            return 0;
        return *path_hash;
    }

    static TTFResource* ResFontGetTTFResourceFromPathHash(FontResource* resource, dmhash_t path_hash)
    {
        TTFResource** ttfresource = resource->m_TTFResources.Get(path_hash);
        return ttfresource != 0 ? *ttfresource : 0;
    }

    // Called by the fontmap, if the glyph didn't exist when it's time to render
    static FontResult OnGlyphCacheMiss(void*, dmRender::HFontMap font_map, HFont font, uint32_t glyph_index, FontGlyph** out)
    {
        FontResource* resource = (FontResource*)dmRender::GetFontMapUserData(font_map);
        if (resource->m_Destroying)
        {
            return FONT_RESULT_ERROR;
        }

        bool is_vector = dmRender::GetFontMapIsVector(font_map);

        if (!is_vector)
        {
            // A captured layout can still use a removed fallback. A cache miss
            // must not start a job that outlives the frame holding that face.
            TTFResource* ttf = ResFontGetTTFResourceFromFont(resource, font);
            if (!ttf || GetFont(ttf) != font)
            {
                return FONT_RESULT_ERROR;
            }

            FontJobResourceInfo* job_info = CreateJobResourceInfo(resource->m_Factory, resource, 1, 0, 0);
            job_info->m_Job = FontGenAddGlyphByIndex(job_info->m_FontGenJobData, font, glyph_index);
            if (!job_info->m_Job)
            {
                DestroyJobInfo(job_info);
                return FONT_RESULT_ERROR;
            }

            PushPendingJob(resource, job_info);

            // Instead of keeping track of the async creation process here, we create a null dummy glyph
            // and instead rely on the font generator to overwrite the dummy glyph once it's fully generated.
            // This will prevent from further calls to this cache miss function in the meantime.
            FontGlyph* glyph = new FontGlyph;
            memset(glyph, 0, sizeof(*glyph));
            glyph->m_GlyphIndex = (uint16_t)glyph_index;
            *out = glyph;
            return FONT_RESULT_OK;
        }

        FontGlyphOptions options;
        options.m_Scale = FontGetScaleFromSize(font, dmRender::GetFontMapSize(font_map));
        options.m_GenerateOutline = true;

        FontGlyph temp;
        memset(&temp, 0, sizeof(temp));
        FontResult r = FontGetGlyphByIndex(font, glyph_index, &options, &temp);
        if (r != FONT_RESULT_OK)
        {
            return r;
        }

        FontGlyph* glyph = new FontGlyph;
        *glyph = temp;

        temp.m_Outline.m_Commands = 0;
        temp.m_Outline.m_CommandCount = 0;
        temp.m_Outline.m_Flags = 0;
        FontFreeGlyph(font, &temp);

        glyph->m_Bitmap.m_Data = 0;
        glyph->m_Bitmap.m_DataSize = 0;
        glyph->m_Bitmap.m_Channels = 0;
        glyph->m_Bitmap.m_Flags = 0;

        *out = glyph;
        return FONT_RESULT_OK;
    }

    static dmResource::Result CreateFont(FontResourceContext* context, dmRenderDDF::FontMap* ddf, const char* path, FontResource* resource)
    {
        if (IsVectorMaterial(resource->m_MaterialResource) && ddf->m_Size == 0)
        {
            dmLogError("Vector font '%s' has no generation size. Set Size for outline/shadow effects in the .font resource and rebuild it.", path);
            return dmResource::RESULT_INVALID_DATA;
        }
        dmRender::FontMapParams params;
        SetupParamsBase(ddf, resource->m_PathHash, &params);
        params.m_VectorBitmapEffects = ddf->m_VectorBitmapEffects;

        HFont hfont;

        resource->m_IsDynamic = IsDynamic(ddf);
        if (resource->m_IsDynamic)
        {
            hfont = dmGameSystem::GetFont(resource->m_TTFResource);
            SetupParamsForDynamicFont(ddf, path, hfont, &params);
        }
        else
        {
            hfont = dmGameSystem::GetFont(resource->m_GlyphBankResource);
            dmFontDDF::GlyphBank* glyph_bank = GetGlyphBank(resource->m_GlyphBankResource);
            if (ddf->m_VectorBitmapEffects != glyph_bank->m_VectorBitmapEffects)
            {
                dmLogError("Vector font and glyph bank effect formats differ; rebuild '%s'", path);
                return dmResource::RESULT_INVALID_DATA;
            }
            SetupParamsForGlyphBank(ddf, path, glyph_bank, &params);
            if (glyph_bank->m_ImageFormat == dmFontDDF::TYPE_VECTOR)
            {
                // The bank is compiled for this font's generation settings.
                SetGlyphBankReferenceSize(resource->m_GlyphBankResource, ddf->m_Size);
            }
        }

        HFontCollection font_collection = FontCollectionCreate();
        if (!RegisterFontStyles(font_collection, ddf))
        {
            dmLogError("Invalid style table in font '%s'", path);
            FontCollectionDestroy(font_collection);
            return dmResource::RESULT_INVALID_DATA;
        }
        FontCollectionAddFont(font_collection, hfont);

        params.m_FontCollection = font_collection;
        params.m_Size = ddf->m_Size;

        // If glyphs aren't already present in the .glyph_bankc font, we can't resolve it at runtime either
        if (resource->m_IsDynamic)
        {
            params.m_OnGlyphCacheMiss        = OnGlyphCacheMiss;
        }

        dmRender::HRenderContext render_context = context->m_RenderContext;
        dmGraphics::HContext graphics_context = dmRender::GetGraphicsContext(render_context);
        resource->m_FontMap = dmRender::NewFontMap(render_context, graphics_context, params);
        if (!resource->m_FontMap)
        {
            dmLogError("Failed creating resource '%s'", path);
            return dmResource::RESULT_INVALID_DATA;
        }

        resource->m_CacheCellPadding  = params.m_CacheCellPadding;
        resource->m_Padding           = ddf->m_Padding;

        if (!dmRender::SetFontMapMaterial(resource->m_FontMap, resource->m_MaterialResource->m_Material))
        {
            dmLogError("Font material is not supported for resource '%s'", path);
            return dmResource::RESULT_NOT_SUPPORTED;
        }

        dmRender::SetFontMapUserData(resource->m_FontMap, resource);
        if (resource->m_TTFResource)
        {
            ListenToTTF(resource->m_TTFResource, resource->m_FontMap);
        }

        return dmResource::RESULT_OK;
    }

    static dmResource::Result PrewarmFont(dmResource::HFactory, const char* path, FontResource* font, bool update_from_resource)
    {
        if (!font->m_IsDynamic)
        {
            font->m_PrewarmDone = 1;
            return dmResource::RESULT_OK;
        }

        bool has_chars = font->m_DDF->m_Characters != 0 && font->m_DDF->m_Characters[0] != 0;
        if (!has_chars)
        {
            font->m_PrewarmDone = 1;
            return dmResource::RESULT_OK;
        }

        font->m_Prewarming = 1;
        font->m_PrewarmDone = 0;

        dmResource::Result result = PrewarmText(font, font->m_DDF->m_Characters, PrewarmGlyphsCallback, font, update_from_resource);
        if (result != dmResource::RESULT_OK)
        {
            font->m_Prewarming = 0;
            font->m_PrewarmDone = 1;
            dmLogError("Failed to prewarm glyph cache for font '%s'", path);
            return dmResource::RESULT_OK;
        }
        return dmResource::RESULT_PENDING;
    }

    static void OnTTFReload(void* context, HFont previous, HFont replacement)
    {
        dmRender::HFontMap map = (dmRender::HFontMap)context;
        FontResource* font = (FontResource*)dmRender::GetFontMapUserData(map);

        // A reloaded face can give the same glyph index a different shape.
        // Stop old jobs before clearing the cache and rebuilding layouts.
        CancelPendingJobs(font);
        font->m_Prewarming = 0;
        FontCollectionReplaceFont(dmRender::GetFontCollection(map), previous, replacement);
        dmRender::ResetFontMapGlyphs(map);
        ++font->m_Version;
        ++font->m_MapGeneration;
        PrewarmFont(font->m_Factory, dmHashReverseSafe64(font->m_PathHash), font, font->m_PostCreatePending);
    }

    static dmResource::Result ResFontPreload(const dmResource::ResourcePreloadParams* params)
    {
        dmRenderDDF::FontMap* ddf;
        dmDDF::Result e = dmDDF::LoadMessage<dmRenderDDF::FontMap>(params->m_Buffer, params->m_BufferSize, &ddf);
        if ( e != dmDDF::RESULT_OK )
        {
            return dmResource::RESULT_FORMAT_ERROR;
        }

        if (IsDynamic(ddf) && !FontGenIsSupported())
        {
            dmLogError("Dynamic font '%s' cannot be loaded because this custom engine was built without font_gen", params->m_Filename);
            dmDDF::FreeMessage(ddf);
            return dmResource::RESULT_NOT_SUPPORTED;
        }

        dmResource::PreloadHint(params->m_HintInfo, ddf->m_Material);
        if (IsDynamic(ddf))
            dmResource::PreloadHint(params->m_HintInfo, ddf->m_Font);

        *params->m_PreloadData = ddf;
        return dmResource::RESULT_OK;
    }

    static dmResource::Result ResFontCreate(const dmResource::ResourceCreateParams* params)
    {
        FontResource* font = new FontResource;
        font->m_Factory = params->m_Factory;
        FontResourceContext* context = (FontResourceContext*) params->m_Context;

        const char* path = params->m_Filename;
        dmRenderDDF::FontMap* ddf = (dmRenderDDF::FontMap*) params->m_PreloadData;
        dmResource::Result r = AcquireResources(context, params->m_Factory, ddf, font, path);
        if (r != dmResource::RESULT_OK)
        {
            DeleteFontResource(params->m_Factory, font);
            dmResource::SetResource(params->m_Resource, 0);
            return r;
        }

        if (IsDynamic(ddf))
        {
            if (ddf->m_OutputFormat != dmRenderDDF::TYPE_DISTANCE_FIELD)
            {
                dmLogError("Currently only distance field fonts are supported: %s", path);
                return dmResource::RESULT_NOT_SUPPORTED;
            }

            SetupDynamicFontState(params->m_Factory, font);
        }

        font->m_PathHash = ResourceDescriptorGetNameHash(params->m_Resource);
        r = CreateFont(context, ddf, path, font);
        if (r != dmResource::RESULT_OK)
        {
            DeleteFontResource(params->m_Factory, font);
            dmResource::SetResource(params->m_Resource, 0);
            return r;
        }

        font->m_PostCreatePending = 1;
        dmResource::SetResource(params->m_Resource, font);
        PrewarmFont(params->m_Factory, path, font, true);
        dmResource::SetResourceSize(params->m_Resource, GetResourceSize(font));
        return r;
    }

    static dmResource::Result ResFontPostCreate(const dmResource::ResourcePostCreateParams* params)
    {
        FontResource* font = (FontResource*)dmResource::GetResource(params->m_Resource);
        if (!font->m_PrewarmDone)
            FontGenUpdateGlyphs(font->m_PrewarmJob->m_FontGenJobData, 8000);
        font->m_PostCreatePending = !font->m_PrewarmDone;
        return font->m_PostCreatePending ? dmResource::RESULT_PENDING : dmResource::RESULT_OK;
    }

    static dmResource::Result ResFontDestroy(const dmResource::ResourceDestroyParams* params)
    {
        FontResource* font = (FontResource*)dmResource::GetResource(params->m_Resource);
        DeleteFontResource(params->m_Factory, font);
        return dmResource::RESULT_OK;
    }

    static dmResource::Result ResFontRecreate(const dmResource::ResourceRecreateParams* params)
    {
        dmRenderDDF::FontMap* ddf;
        dmDDF::Result e = dmDDF::LoadMessage<dmRenderDDF::FontMap>(params->m_Buffer, params->m_BufferSize, &ddf);
        if ( e != dmDDF::RESULT_OK )
        {
            return dmResource::RESULT_FORMAT_ERROR;
        }

        // resource.set() provides a hash and buffer without a filename.
        const dmhash_t path_hash = ResourceDescriptorGetNameHash(params->m_Resource);
        const char* path = params->m_Filename ? params->m_Filename : dmHashReverseSafe64(path_hash);
        if (IsDynamic(ddf) && !FontGenIsSupported())
        {
            dmLogError("Dynamic font '%s' cannot be reloaded because this custom engine was built without font_gen", path);
            dmDDF::FreeMessage(ddf);
            return dmResource::RESULT_NOT_SUPPORTED;
        }

        FontResource* tmp_font_map = new FontResource;
        tmp_font_map->m_Factory = params->m_Factory;
        tmp_font_map->m_PathHash = path_hash;
        FontResourceContext* context = (FontResourceContext*) params->m_Context;

        dmResource::Result r = AcquireResources(context, params->m_Factory, ddf, tmp_font_map, path);
        if(r != dmResource::RESULT_OK)
        {
            DeleteFontResource(params->m_Factory, tmp_font_map);
            return r;
        }

        if (IsDynamic(ddf))
        {
            SetupDynamicFontState(params->m_Factory, tmp_font_map);
        }

        r = CreateFont(context, ddf, path, tmp_font_map);
        if (r != dmResource::RESULT_OK)
        {
            DeleteFontResource(params->m_Factory, tmp_font_map);
            dmResource::SetResource(params->m_Resource, 0);
            return r;
        }

        FontResource* font = (FontResource*)dmResource::GetResource(params->m_Resource);
        font->Swap(tmp_font_map);
        // The new map still points to the temporary resource after the swap.
        dmRender::SetFontMapUserData(font->m_FontMap, font);
        PrewarmFont(params->m_Factory, path, font, font->m_PostCreatePending);
        DeleteFontResource(params->m_Factory, tmp_font_map);

        ++font->m_Version;
        dmResource::SetResourceSize(params->m_Resource, GetResourceSize(font));
        return dmResource::RESULT_OK;
    }

    // Api

    dmRender::HFontMap ResFontGetHandle(FontResource* resource)
    {
        return resource->m_FontMap;
    }

    uint32_t ResFontGetVersion(FontResource* resource)
    {
        return resource->m_Version;
    }

    uint32_t ResFontGetMapGeneration(FontResource* resource)
    {
        return resource->m_MapGeneration;
    }

    dmResource::Result ResFontGetInfo(FontResource* resource, FontInfo* desc)
    {
        dmRenderDDF::FontMap* ddf = resource->m_DDF;
        desc->m_Size         = dmRender::GetFontMapSize(resource->m_FontMap);
        desc->m_ShadowX      = ddf->m_ShadowX;
        desc->m_ShadowY      = ddf->m_ShadowY;
        desc->m_ShadowBlur   = ddf->m_ShadowBlur;
        desc->m_ShadowAlpha  = ddf->m_ShadowAlpha;
        desc->m_Alpha        = ddf->m_Alpha;
        desc->m_OutlineAlpha = ddf->m_OutlineAlpha;
        desc->m_OutlineWidth = ddf->m_OutlineWidth;
        desc->m_OutputFormat = ddf->m_OutputFormat;
        desc->m_RenderMode   = ddf->m_RenderMode;
        return dmResource::RESULT_OK;
    }

    bool ResFontIsGlyphIndexCached(FontResource* font, HFont hfont, uint32_t glyph_index)
    {
        uint64_t key = dmRender::MakeGlyphIndexKey(hfont, glyph_index);
        return dmRender::IsInCache(font->m_FontMap, key);
    }

    dmResource::Result ResFontAddGlyph(FontResource* font, HFont hfont, FontGlyph* glyph)
    {
        if (hfont == 0)
        {
            hfont = dmGameSystem::GetFont(font->m_TTFResource);
        }
        dmRender::AddGlyphByIndex(font->m_FontMap, hfont, glyph->m_GlyphIndex, glyph);
        // Cached label/GUI text layouts may have been created while this
        // asynchronous glyph was represented by a zero-metric placeholder.
        // Advance the resource version so they rebuild with the final metrics.
        ++font->m_Version;
        ResourceDescriptor* rd = dmResource::FindByHash(font->m_Factory, font->m_PathHash);
        if (rd) // may be 0 when actually loading the font
            dmResource::SetResourceSize(rd, GetResourceSize(font));
        return dmResource::RESULT_OK;
    }

    static dmResource::Result AddFontInternal(dmResource::HFactory factory, FontResource* resource, dmGameSystem::TTFResource* ttfresource, dmhash_t ttf_hash)
    {
        if (resource->m_TTFResource == ttfresource)
        {
            dmLogError("The default font is already added to the font collection: '%s'", dmHashReverseSafe64(ttf_hash));
            dmResource::Release(factory, ttfresource);
            return dmResource::RESULT_INVALID_DATA;
        }

        HFont hfont = dmGameSystem::GetFont(ttfresource);
        HFontCollection font_collection = dmRender::GetFontCollection(resource->m_FontMap);

        uint32_t num_fonts = FontCollectionGetFontCount(font_collection);
        for (uint32_t i = 0; i < num_fonts; ++i)
        {
            HFont font_i = FontCollectionGetFont(font_collection, i);
            if (hfont == font_i)
            {
                dmLogError("The font is already added to the font collection: '%s'", dmHashReverseSafe64(ttf_hash));
                dmResource::Release(factory, ttfresource);
                return dmResource::RESULT_INVALID_DATA;
            }
        }

        FontResult fr = FontCollectionAddFont(font_collection, hfont);
        if (FONT_RESULT_OK != fr)
        {
            dmResource::Release(factory, ttfresource);
            return dmResource::RESULT_INVALID_DATA;
        }

        if (resource->m_TTFResources.Full())
        {
            resource->m_TTFResources.OffsetCapacity(4);
            resource->m_FontHashes.OffsetCapacity(4);
        }
        resource->m_TTFResources.Put(ttf_hash, ttfresource);
        resource->m_FontHashes.Put(FontGetPathHash(hfont), ttf_hash);
        ListenToTTF(ttfresource, resource->m_FontMap);

        return dmResource::RESULT_OK;
    }

    dmResource::Result ResFontAddFontByPathHash(dmResource::HFactory factory, FontResource* resource, dmhash_t path_hash)
    {
        if (!resource->m_TTFResource) // Only dynamic fonts are supported
        {
            dmLogError("Fonts can only be added to dynamic font collections.");
            return dmResource::RESULT_NOT_SUPPORTED;
        }

        dmGameSystem::TTFResource* ttfresource;
        dmResource::Result r = dmResource::GetWithExt(factory, path_hash, EXT_HASH_TTF, (void**)&ttfresource);
        if (r == dmResource::RESULT_INVALID_FILE_EXTENSION)
            r = dmResource::GetWithExt(factory, path_hash, EXT_HASH_OTF, (void**)&ttfresource);
        if (dmResource::RESULT_OK != r)
        {
            dmLogError("Failed to get font '%s': %d", dmHashReverseSafe64(path_hash), r);
            return dmResource::RESULT_RESOURCE_NOT_FOUND;
        }

        r = AddFontInternal(factory, resource, ttfresource, path_hash);
        if (r == dmResource::RESULT_OK)
        {
            ++resource->m_Version;
        }
        return r;
    }

    dmResource::Result ResFontAddFontByPath(dmResource::HFactory factory, FontResource* resource, const char* ttf_path)
    {
        if (!resource->m_TTFResource) // Only dynamic fonts are supported
        {
            dmLogError("Fonts can only be added to dynamic font collections.");
            return dmResource::RESULT_NOT_SUPPORTED;
        }

        dmGameSystem::TTFResource* ttfresource;
        dmResource::Result r = dmResource::GetWithExt(factory, ttf_path, "ttf", (void**)&ttfresource);
        if (r == dmResource::RESULT_INVALID_FILE_EXTENSION)
            r = dmResource::GetWithExt(factory, ttf_path, "otf", (void**)&ttfresource);
        if (dmResource::RESULT_OK != r)
        {
            dmLogError("Failed to get font '%s': %d", ttf_path, r);
            return dmResource::RESULT_RESOURCE_NOT_FOUND;
        }

        dmhash_t ttf_hash;
        dmResource::GetPath(factory, ttfresource, &ttf_hash); // We get it like this in case the path != canonical path

        r = AddFontInternal(factory, resource, ttfresource, ttf_hash);
        if (r == dmResource::RESULT_OK)
        {
            ++resource->m_Version;
        }
        return r;
    }

    dmResource::Result ResFontRemoveFont(dmResource::HFactory factory, FontResource* font, dmhash_t ttf_hash)
    {
        TTFResource* ttfresource = ResFontGetTTFResourceFromPathHash(font, ttf_hash);
        if (!ttfresource)
        {
            return dmResource::RESULT_RESOURCE_NOT_FOUND;
        }

        if (font->m_TTFResource == ttfresource)
        {
            dmLogError("You cannot remove the default font from the font collection: '%s'", dmHashReverseSafe64(ttf_hash));
            return dmResource::RESULT_INVALID_DATA;
        }

        HFont hfont = dmGameSystem::GetFont(ttfresource);
        uint32_t font_hash = FontGetPathHash(hfont);
        uint64_t* path_hash = font->m_FontHashes.Get(font_hash);
        if (path_hash)
        {
            font->m_TTFResources.Erase(*path_hash);
            font->m_FontHashes.Erase(font_hash);
        }

        HFontCollection font_collection = dmRender::GetFontCollection(font->m_FontMap);
        FontResult fr = FontCollectionRemoveFont(font_collection, hfont);
        StopListeningToTTF(ttfresource, font->m_FontMap);

        dmResource::Release(factory, ttfresource);

        if (FONT_RESULT_OK != fr)
        {
            return dmResource::RESULT_INVALID_DATA;
        }

        ++font->m_Version;
        return dmResource::RESULT_OK;
    }

    // static void PrintGlyph(uint32_t codepoint, dmFontDDF::GlyphBank::Glyph* glyph, FontResource* font)
    // {
    //     dmFontDDF::GlyphBank* glyph_bank = font->m_GlyphBankResource->m_DDF;

    //     printf("    ");
    //     printf("c: '%c' 0x%0X w: %.2f    ", codepoint, codepoint, glyph->m_Width);
    //     printf("adv: %.2f  l: %.2f ", glyph->m_Advance, glyph->m_LeftBearing);
    //     printf("asc/dsc: %d, %d ", glyph->m_Ascent, glyph->m_Descent);

    //     printf("img w/h: %2d, %2d  masc: %2d", glyph_bank->m_CacheCellWidth, glyph_bank->m_CacheCellHeight, glyph_bank->m_CacheCellMaxAscent);
    //     printf("\n");
    // }

    // static void PrintDynamicGlyph(uint32_t codepoint, DynamicGlyph* glyph, FontResource* font)
    // {
    //     printf("    ");
    //     printf("c: '%c' 0x%0X  w: %.2f  imgw: %.u  ", codepoint, codepoint, glyph->m_Glyph.m_Width, glyph->m_Glyph.m_ImageWidth);
    //     printf("adv: %.2f  l: %.2f ", glyph->m_Glyph.m_Advance, glyph->m_Glyph.m_LeftBearing);
    //     printf("asc/dsc: %d, %d ", glyph->m_Glyph.m_Ascent, glyph->m_Glyph.m_Descent);

    //     printf("img w/h: %2d, %2d ", glyph->m_DataImageWidth, glyph->m_DataImageHeight);
    //     printf("\n");
    // }

    // static void PrintGlyphs(FontResource* font, const uint32_t* key, dmFontDDF::GlyphBank::Glyph** pglyph)
    // {
    //     PrintGlyph(*key, *pglyph, font);
    // }

    // static void PrintDynamicGlyphs(FontResource* font, const uint32_t* key, DynamicGlyph** pglyph)
    // {
    //     PrintDynamicGlyph(*key, *pglyph, font);
    // }

    // void ResFontDebugPrint(FontResource* font)
    // {
    //     printf("FONT:\n");
    //     printf("  cache cell padding: %u\n", font->m_CacheCellPadding);
    //     printf("  glyphs:\n");
    //     font->m_Glyphs.Iterate(PrintGlyphs, font);
    //     printf("  dyn glyphs:\n");
    //     font->m_DynamicGlyphs.Iterate(PrintDynamicGlyphs, font);

    //     printf("\n");
    // }

    static ResourceResult RegisterResourceType_Font(HResourceTypeContext ctx, HResourceType type)
    {
        // The engine.cpp creates the contexts for some of our our built in types (i.e. same context for some types)
        void* render_context = ResourceTypeContextGetContextByHash(ctx, ResourceTypeGetNameHash(type));
        assert(render_context);
        FontResourceContext* font_context = new FontResourceContext();
        memset(font_context, 0, sizeof(*font_context));
        font_context->m_RenderContext = (dmRender::HRenderContext) render_context;

        return (ResourceResult)dmResource::SetupType(ctx,
                                           type,
                                           font_context,
                                           ResFontPreload,
                                           ResFontCreate,
                                           ResFontPostCreate,
                                           ResFontDestroy,
                                           ResFontRecreate);
    }

    static ResourceResult DeregisterResourceType_Font(HResourceTypeContext ctx, HResourceType type)
    {
        FontResourceContext* font_context = (FontResourceContext*) ResourceTypeGetContext(type);
        delete font_context;
        return RESOURCE_RESULT_OK;
    }
}

DM_DECLARE_RESOURCE_TYPE(ResourceTypeFont, "fontc", dmGameSystem::RegisterResourceType_Font, dmGameSystem::DeregisterResourceType_Font);
