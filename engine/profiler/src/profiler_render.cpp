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

#include "profiler_render.h"

#include <string.h>

#include <algorithm>

#include <dlib/dstrings.h>
#include <dlib/hash.h>
#include <dlib/index_pool.h>
#include <dlib/math.h>
#include <dlib/profile.h>
#include <dmsdk/dlib/hashtable.h>
#include <dmsdk/dlib/vmath.h>
#include <font/text_layout.h>
#include <render/font/font_renderer.h>
#include <render/font_ddf.h>

namespace dmProfileRender
{
/**
 * The on-screen profiler stores a copy of a profiled frame locally and tries
 * to be as efficitent as possible by only storing the necessary data.
 *
 * It also has a recording buffer where recorded frames are stored.
 *
 * A base frame (ProfileFrame) is a struct containing all the data related to
 * a sampled frame for all the threads.
 *
 * The profiler (RenderProfile) displays values from a ProfilerFrame
 *
 * Extra data such as filtered values for elapsed times and "last seen" information
 * is separated and only present in the RenderProfile, not in the actual frames.
 *
 * The lookup-by-hash and allocation information for data in the RenderProfile is
 * built on demand as a new frame is built from a frame sample on the go or when
 * picking up and displaying a frame from the recording buffer.
 *
 * The RenderProfile is created with a pre-defined number of sample/counters
 * available and no memory allocation is done when processing a frame.
 *
 * When recording profile frames only one malloc() call is done per recorded frame
 * to reduce overhead and keep the data compact.
 *
 * The profiler sorts the data on filtered values and keeps the coloring of sample
 * names consistent in an effort to reduce flickering and samples moving around to fast.
 *
 * It also automatically adjust the layout depending on the aspect ratio of the
 * profiler display area (which is directly derived from the window/screen size).
 *
 * Some terms:
 *  -   Counter         A counter - ie DM_COUNTER("DrawCalls", 1)
 *  -   Sample          A single sample of a ProfilerScope, ie DM_PROFILE(Physics, "UpdateKinematic")
            *  -   SampleAggregate The aggregation of all the samples for a ProfilerScope, ie DM_PROFILE(Physics, "UpdateKinematic")
            *                      it also has a list of all the Sample instances for the DM_PROFILE scope
 *  -   ProfileFrame    Information (Scopes, Counters, Samples, SampleAggregates etc) of a single profile frame
 *  -   ProfileSnapshot A recorded profile frame, embedds a ProfileFrame
 *  -   RenderProfile   The on-screen profiler instance, embeds a ProfileFrame and holds lookup tables and allocation
 *                      buffers for sampled data. It also holds information of filtered values, sorting and a
 *                      recording buffer (array of ProfileSnapshot)
 */
    static const int CHARACTER_HEIGHT  = 16;
    static const int CHARACTER_WIDTH   = 8;
    static const int CHARACTER_BORDER  = 1;
    static const int LINE_SPACING = CHARACTER_HEIGHT + CHARACTER_BORDER * 2;
    static const int BORDER_SIZE  = 8;
    static const int INDENT_WIDTH = 2 * CHARACTER_WIDTH;

    static const int PORTRAIT_SAMPLE_FRAMES_NAME_LENGTH = 40;
    static const int LANDSCAPE_SAMPLE_FRAMES_NAME_LENGTH = 60;
    static const int PORTRAIT_SAMPLE_FRAMES_NAME_WIDTH  = PORTRAIT_SAMPLE_FRAMES_NAME_LENGTH * CHARACTER_WIDTH;
    static const int LANDSCAPE_SAMPLE_FRAMES_NAME_WIDTH  = LANDSCAPE_SAMPLE_FRAMES_NAME_LENGTH * CHARACTER_WIDTH;
    static const int SAMPLE_FRAMES_TIME_WIDTH  = 6 * CHARACTER_WIDTH;
    static const int SAMPLE_FRAMES_COUNT_WIDTH = 3 * CHARACTER_WIDTH;

    static const int COUNTERS_NAME_WIDTH  = 32 * CHARACTER_WIDTH;
    static const int COUNTERS_COUNT_WIDTH = 10 * CHARACTER_WIDTH;
    static const int COUNTERS_WIDTH = COUNTERS_NAME_WIDTH + COUNTERS_COUNT_WIDTH;

    enum DisplayMode
    {
        DISPLAYMODE_MINIMIZED,
        DISPLAYMODE_LANDSCAPE,
        DISPLAYMODE_PORTRAIT
    };

    using namespace dmVMath;

    static const Vector4 PROFILER_BG_COLOR  = Vector4(0.1f, 0.1f, 0.1f, 0.6f);
    static const Vector4 TITLE_FACE_COLOR   = Vector4(1.0f, 1.0f, 1.0f, 1.0f);
    static const Vector4 TITLE_SHADOW_COLOR = Vector4(0.0f, 0.0f, 0.0f, 1.0f);
    static const Vector4 SAMPLES_BG_COLOR   = Vector4(0.15f, 0.15f, 0.15f, 0.2f);

    static ProfilerThread* GetSelectedThread(HRenderProfile render_profile, ProfilerFrame* frame);

    ProfilerThread::ProfilerThread()
    : m_NameHash(0)
    , m_Time(0)
    , m_SamplesTotalTime(0)
    {
    }

    ProfilerFrame::ProfilerFrame()
    : m_Time(0)
    , m_FPS(0.0f)
    {
    }

    // The RenderProfile contains the current "live" frame and
    // stats used to sort/purge sample items
    struct RenderProfile
    {
        static void Delete(RenderProfile* render_profile);

        uint32_t m_RecordBufferIncrement;
        uint64_t m_TicksPerSecond;
        uint64_t m_LifeTime;

        uint64_t m_FPSWindowStart;
        uint32_t m_FPSFrameCount;
        float    m_FPS;

        ProfilerFrame* m_CurrentFrame;
        ProfilerFrame* m_ActiveFrame;
        dmArray<ProfilerFrame*> m_RecordBuffer;
        ProfilerFrame* m_LastPeakFrame;

        ProfilerMode m_Mode;
        ProfilerViewMode m_ViewMode;

        ProfilerThread m_EmptyThread;

        uint64_t m_MaxFrameTime;
        int32_t m_PlaybackFrame;
        dmArray<HTextLayout> m_TransientTextLayouts;
        dmArray<uint32_t> m_TextCodePoints;
        dmHashTable64<HTextLayout> m_LabelTextLayouts;
        dmRender::HFontMap m_TextLayoutFontMap;

        uint32_t m_IncludeFrameWait : 1;
        uint32_t m_MemoryVisible : 1;
        uint32_t m_PropertiesVisible : 1;

        RenderProfile(uint32_t update_frequency, uint64_t ticks_per_second, uint64_t lifetime_in_milliseconds);
    };

    void ClearTransientTextLayouts(HRenderProfile render_profile)
    {
        if (!render_profile)
            return;

        uint32_t count = render_profile->m_TransientTextLayouts.Size();
        for (uint32_t i = 0; i < count; ++i)
        {
            TextLayoutRelease(render_profile->m_TransientTextLayouts[i]);
        }
        render_profile->m_TransientTextLayouts.SetSize(0);
        render_profile->m_TextCodePoints.SetSize(0);
    }

    static void ClearCachedTextLayouts(HRenderProfile render_profile)
    {
        if (!render_profile)
            return;

        dmHashTable64<HTextLayout>::Iterator iter = render_profile->m_LabelTextLayouts.GetIterator();
        while (iter.Next())
        {
            TextLayoutRelease(iter.GetValue());
        }
        render_profile->m_LabelTextLayouts.Clear();
        render_profile->m_TextLayoutFontMap = 0;
    }

    static bool CreateProfilerTextLayout(HRenderProfile render_profile, dmRender::HFontMap font_map, const char* text, const dmRender::DrawTextParams& params, HTextLayout* out_layout)
    {
        TextLayoutSettings settings = {};
        settings.m_Width = params.m_Width;
        settings.m_LineBreak = params.m_LineBreak;
        settings.m_Leading = params.m_Leading;
        settings.m_Tracking = params.m_Tracking;
        settings.m_Size = dmRender::GetFontMapSize(font_map);
        settings.m_Monospace = dmRender::GetFontMapMonospaced(font_map);
        settings.m_Padding = dmRender::GetFontMapPadding(font_map);

        TextToCodePoints(text, render_profile->m_TextCodePoints);
        uint32_t* codepoints = render_profile->m_TextCodePoints.Empty() ? 0 : render_profile->m_TextCodePoints.Begin();

        HTextLayout layout = 0;
        TextResult r = TextLayoutCreate(dmRender::GetFontCollection(font_map), codepoints, render_profile->m_TextCodePoints.Size(), &settings, &layout);
        if (r != TEXT_RESULT_OK)
        {
            if (layout)
                TextLayoutRelease(layout);
            return false;
        }

        *out_layout = layout;
        return true;
    }

    static void DrawProfilerTextLayout(dmRender::HRenderContext render_context, dmRender::HFontMap font_map, uint64_t batch_key, const dmRender::DrawTextParams& params, HTextLayout layout)
    {
        dmRender::DrawTextParams prepared_params = params;
        prepared_params.m_Text = 0;
        prepared_params.m_TextLayout = layout;
        dmRender::DrawText(render_context, font_map, 0, batch_key, prepared_params);
    }

    static bool CreateTransientTextLayout(HRenderProfile render_profile, dmRender::HFontMap font_map, const char* text, const dmRender::DrawTextParams& params, HTextLayout* out_layout)
    {
        HTextLayout layout = 0;
        if (!CreateProfilerTextLayout(render_profile, font_map, text, params, &layout))
            return false;

        if (render_profile->m_TransientTextLayouts.Full())
            render_profile->m_TransientTextLayouts.OffsetCapacity(32);
        render_profile->m_TransientTextLayouts.Push(layout);
        *out_layout = layout;
        return true;
    }

    static HTextLayout GetOrCreateCachedTextLayout(HRenderProfile render_profile, dmRender::HFontMap font_map, const char* text, const dmRender::DrawTextParams& params)
    {
        const char* safe_text = text ? text : "";
        uint64_t text_hash = dmHashBufferNoReverse64(safe_text, (uint32_t)strlen(safe_text));

        HTextLayout* cached_layout = render_profile->m_LabelTextLayouts.Get(text_hash);
        if (cached_layout)
            return *cached_layout;

        HTextLayout layout = 0;
        if (!CreateProfilerTextLayout(render_profile, font_map, safe_text, params, &layout))
            return 0;

        if (render_profile->m_LabelTextLayouts.Full())
            render_profile->m_LabelTextLayouts.OffsetCapacity(64);
        render_profile->m_LabelTextLayouts.Put(text_hash, layout);
        return layout;
    }

    static void DrawProfilerTextCached(HRenderProfile render_profile, dmRender::HRenderContext render_context, dmRender::HFontMap font_map, uint64_t batch_key, const dmRender::DrawTextParams& params, const char* text)
    {
        HTextLayout layout = GetOrCreateCachedTextLayout(render_profile, font_map, text, params);
        if (layout)
        {
            DrawProfilerTextLayout(render_context, font_map, batch_key, params, layout);
            return;
        }

        dmRender::DrawTextParams raw_params = params;
        raw_params.m_Text = text ? text : "";
        raw_params.m_TextLayout = 0;
        dmRender::DrawText(render_context, font_map, 0, batch_key, raw_params);
    }

    static void DrawProfilerTextTransient(HRenderProfile render_profile, dmRender::HRenderContext render_context, dmRender::HFontMap font_map, uint64_t batch_key, const dmRender::DrawTextParams& params, const char* text)
    {
        HTextLayout layout = 0;
        if (CreateTransientTextLayout(render_profile, font_map, text, params, &layout))
        {
            DrawProfilerTextLayout(render_context, font_map, batch_key, params, layout);
            return;
        }

        dmRender::DrawTextParams raw_params = params;
        raw_params.m_Text = text ? text : "";
        raw_params.m_TextLayout = 0;
        dmRender::DrawText(render_context, font_map, 0, batch_key, raw_params);
    }

    static void FlushRecording(RenderProfile* render_profile, uint32_t capacity)
    {
        uint32_t c = render_profile->m_RecordBuffer.Size();
        for (uint32_t i = 0; i < c; ++i)
        {
            ProfilerFrame* frame = render_profile->m_RecordBuffer[i];
            DeleteProfilerFrame(frame);
        }
        if (render_profile->m_RecordBuffer.Capacity() < capacity)
            render_profile->m_RecordBuffer.SetCapacity(capacity);
        render_profile->m_RecordBuffer.SetSize(0);
        render_profile->m_PlaybackFrame = -1;
    }

    //  float *r, *g, *b; /* red, green, blue in [0,1] */
    //  float h, s, l;    /* hue in [0,360]; saturation, light in [0,1] */
    static void hsl_to_rgb(float* r, float* g, float* b, float h, float s, float l)
    {
        float c      = (1.0f - dmMath::Abs(2.0f * l - 1.0f)) * s;
        float hp     = h / 60.0f;
        int hpi      = (int)hp;
        float hpmod2 = (hpi % 2) + (hp - hpi);
        float x      = c * (1.0f - dmMath::Abs(hpmod2 - 1.0f));
        switch (hpi)
        {
            case 0:
                *r = c;
                *g = x;
                *b = 0;
                break;
            case 1:
                *r = x;
                *g = c;
                *b = 0;
                break;
            case 2:
                *r = 0;
                *g = c;
                *b = x;
                break;
            case 3:
                *r = 0;
                *g = x;
                *b = c;
                break;
            case 4:
                *r = x;
                *g = 0;
                *b = c;
                break;
            case 5:
                *r = c;
                *g = 0;
                *b = x;
                break;
        }
        float m = l - 0.5f * c;
        *r += m;
        *g += m;
        *b += m;
    }

    static void HslToRgb2(float h, float s, float l, float* c)
    {
        hsl_to_rgb(&c[0], &c[1], &c[2], h * 360, s, l);
    }

    static void GotoRecordedFrame(HRenderProfile render_profile, int recorded_frame_index)
    {
        if (render_profile->m_RecordBuffer.Size() == 0)
        {
            return;
        }
        if (recorded_frame_index >= (int)render_profile->m_RecordBuffer.Size())
        {
            recorded_frame_index = (int)render_profile->m_RecordBuffer.Size() - 1;
        }
        else if (recorded_frame_index < 0)
        {
            recorded_frame_index = 0;
        }

        ProfilerFrame* snapshot = render_profile->m_RecordBuffer[recorded_frame_index];
        if (snapshot == render_profile->m_ActiveFrame)
        {
            return;
        }

        render_profile->m_PlaybackFrame = recorded_frame_index;
        render_profile->m_ActiveFrame = snapshot;
    }

    struct Position
    {
        Position(int x, int y)
            : x(x)
            , y(y)
        {
        }
        int x;
        int y;
    };

    struct Size
    {
        Size(int w, int h)
            : w(w)
            , h(h)
        {
        }
        int w;
        int h;
    };

    struct Area
    {
        Area(Position p, Size s)
            : p(p)
            , s(s)
        {
        }
        Position p;
        Size s;
    };

    static Area GetProfilerArea(DisplayMode display_mode, const Size& display_size)
    {
        if (display_mode == DISPLAYMODE_MINIMIZED)
        {
            Position p(BORDER_SIZE, display_size.h - (BORDER_SIZE + CHARACTER_HEIGHT + CHARACTER_BORDER * 2));
            Size s(display_size.w - (BORDER_SIZE * 2), CHARACTER_HEIGHT + CHARACTER_BORDER * 2);
            return Area(p, s);
        }
        Position p(BORDER_SIZE, BORDER_SIZE);
        Size s(display_size.w - (BORDER_SIZE * 2), display_size.h - (BORDER_SIZE * 2));
        return Area(p, s);
    }

    static Area GetHeaderArea(DisplayMode display_mode, const Area& profiler_area)
    {
        Size s(profiler_area.s.w, CHARACTER_HEIGHT + CHARACTER_BORDER * 2);
        Position p(profiler_area.p.x, profiler_area.p.y + profiler_area.s.h - s.h);
        return Area(p, s);
    }

    static Area GetDetailsArea(DisplayMode display_mode, const Area& profiler_area, const Area& header_area)
    {
        Size s(profiler_area.s.w, profiler_area.s.h - header_area.s.h);
        Position p(profiler_area.p.x, profiler_area.p.y);
        return Area(p, s);
    }

    static Area GetSamplesArea(DisplayMode display_mode, const Area& details_area)
    {
        return details_area;
    }

    static Area GetSampleFramesArea(int sample_frames_name_width, const Area& samples_area, int counters_width)
    {
        const int offset_y = LINE_SPACING;
        const int offset_x = sample_frames_name_width + CHARACTER_WIDTH + SAMPLE_FRAMES_TIME_WIDTH + CHARACTER_WIDTH + SAMPLE_FRAMES_COUNT_WIDTH + CHARACTER_WIDTH;

        Position p(samples_area.p.x + offset_x, samples_area.p.y);
        Size s(dmMath::Max(0, samples_area.s.w - offset_x - counters_width - CHARACTER_WIDTH), samples_area.s.h - offset_y);

        return Area(p, s);
    }

    static void FillArea(dmRender::HRenderContext render_context, const Area& a, const Vector4& col)
    {
        dmRender::Square2d(render_context, a.p.x, a.p.y, a.p.x + a.s.w, a.p.y + a.s.h, col);
    }

    struct ThreadSortTimePred
    {
        ThreadSortTimePred() {}
        bool operator()(ProfilerThread* a, ProfilerThread* b) const
        {
            return a->m_SamplesTotalTime > b->m_SamplesTotalTime;
        }
    };


    // Keep the shared property keys stable for Remotery and HTML5.
    struct MemoryLabel
    {
        uint32_t    m_Hash;
        const char* m_Name;
        const char* m_Compact;
        bool        m_Section;
    };

    static const MemoryLabel* GetMemoryLabel(uint32_t hash)
    {
        static const MemoryLabel labels[] = {
#if defined(__EMSCRIPTEN__)
            { dmHashString32("rmtp_Current"), "Wasm Memory", "Wasm", false },
            { dmHashString32("rmtp_Peak"), "Peak Wasm Memory", "Peak", false },
#else
            { dmHashString32("rmtp_Current"), "Resident", "RSS", false },
            { dmHashString32("rmtp_Peak"), "Peak Resident", "Peak", false },
#endif
            { dmHashString32("rmtp_Tracked"), "Heap", "Heap", true },
            { dmHashString32("rmtp_GraphicsEstimated"), "Graphics", "GPU", true },
        };
        for (uint32_t i = 0; i < DM_ARRAY_SIZE(labels); ++i)
        {
            if (labels[i].m_Hash == hash)
            {
                return &labels[i];
            }
        }

        return 0;
    }

    static int FormatMemory(char* buffer, size_t buffer_size, uint32_t kb, const char* label)
    {
        const double mb = kb / 1024.0;
        const int precision = kb > 0 && mb < 0.1 ? 3 : 2;
        if (label)
        {
            return dmSnPrintf(buffer, buffer_size, " %s: %.*f Mb", label, precision, mb);
        }

        return dmSnPrintf(buffer, buffer_size, "%.*f", precision, mb);
    }

    static int FormatHeaderMemory(char* buffer, size_t buffer_size, int available, const ProfilerFrame* frame, bool compact)
    {
        int length = 0;
        for (uint32_t i = 0; i < frame->m_Properties.Size(); ++i)
        {
            const ProfilerProperty& property = frame->m_Properties[i];
            if (!property.m_IsMemory || property.m_Indent != 1)
            {
                continue;
            }

            const MemoryLabel* label = GetMemoryLabel(property.m_NameHash);
            if (!label)
            {
                continue;
            }

            const int n = FormatMemory(buffer + length, buffer_size - length, property.m_Value.m_U32, compact ? label->m_Compact : label->m_Name);
            if (n < 0 || length + n > available)
            {
                return compact ? length : -1;
            }

            length += n;
        }

        return length;
    }

    static int FormatPropertyValue(char* buffer, size_t buffer_size, const ProfilerProperty& property)
    {
        switch (property.m_Type)
        {
            case PROFILE_PROPERTY_TYPE_BOOL:
            {
                return dmSnPrintf(buffer, buffer_size, "%s", property.m_Value.m_Bool ? "True" : "False");
            }
            case PROFILE_PROPERTY_TYPE_S32:
            {
                return dmSnPrintf(buffer, buffer_size, "%d", property.m_Value.m_S32);
            }
            case PROFILE_PROPERTY_TYPE_U32:
            {
                return dmSnPrintf(buffer, buffer_size, "%u", property.m_Value.m_U32);
            }
            case PROFILE_PROPERTY_TYPE_F32:
            {
                return dmSnPrintf(buffer, buffer_size, "%f", property.m_Value.m_F32);
            }
            case PROFILE_PROPERTY_TYPE_S64:
            {
                return dmSnPrintf(buffer, buffer_size, "%lld", (long long)property.m_Value.m_S64);
            }
            case PROFILE_PROPERTY_TYPE_U64:
            {
                return dmSnPrintf(buffer, buffer_size, "%llx", (unsigned long long)property.m_Value.m_U64);
            }
            case PROFILE_PROPERTY_TYPE_F64:
            {
                return dmSnPrintf(buffer, buffer_size, "%g", property.m_Value.m_F64);
            }
            default:
            {
                buffer[0] = 0;
                return 0;
            }
        }
    }

    static int DrawCounters(HRenderProfile render_profile, dmRender::HRenderContext render_context, dmRender::HFontMap font_map,
                            uint32_t batch_key, const ProfilerFrame* frame, bool memory, int name_x, int y, int bottom)
    {
        const int count_x = name_x + COUNTERS_NAME_WIDTH + CHARACTER_WIDTH;
        dmRender::DrawTextParams params;
        params.m_FaceColor = TITLE_FACE_COLOR;
        params.m_ShadowColor = TITLE_SHADOW_COLOR;
        params.m_RenderOrder = 0xFFFFFFu;
        params.m_WorldTransform.setElem(3, 0, name_x);
        params.m_WorldTransform.setElem(3, 1, y);
        DrawProfilerTextCached(render_profile, render_context, font_map, batch_key, params, memory ? "Memory (Mb)" : "Properties");

        char buffer[256];
        for (uint32_t i = 0; i < frame->m_Properties.Size(); ++i)
        {
            const ProfilerProperty& property = frame->m_Properties[i];
            // The Memory root is already shown as the section heading.
            if (property.m_IsMemory != memory || (memory && property.m_Indent == 0))
            {
                continue;
            }

            const MemoryLabel* label = memory && property.m_Indent == 1 ? GetMemoryLabel(property.m_NameHash) : 0;
            const char* name = label ? label->m_Name : dmHashReverseSafe32(property.m_NameHash);
            if (strncmp(name, "rmtp_", 5) == 0)
            {
                name += 5;
            }

            const bool section = label && label->m_Section;
            if (section)
            {
                y -= LINE_SPACING / 2;
            }

            if (y - LINE_SPACING < bottom)
            {
                break;
            }

            // Reserve a row for Unscoped on small displays, even if Debug follows it.
            if (memory && property.m_Indent >= 2 && y - 2 * LINE_SPACING < bottom &&
                strcmp(name, "Lua") != 0 && strcmp(name, "Unscoped") != 0)
            {
                continue;
            }

            y -= LINE_SPACING;
            params.m_FaceColor = TITLE_FACE_COLOR;
            if (property.m_Type == PROFILE_PROPERTY_TYPE_GROUP || section)
            {
                float col[3];
                uint32_t color_index = (property.m_NameHash >> 6) & 0x1f;
                HslToRgb2(color_index / 31.0f, 1.0f, 0.65f, col);
                params.m_FaceColor = Vector4(col[0], col[1], col[2], 1.0f);
            }

            int indent = property.m_Indent - (memory ? 1 : 0);
            params.m_WorldTransform.setElem(3, 0, name_x + indent * INDENT_WIDTH);
            params.m_WorldTransform.setElem(3, 1, y);
            DrawProfilerTextCached(render_profile, render_context, font_map, batch_key, params, name);

            if (memory && property.m_Type == PROFILE_PROPERTY_TYPE_U32)
            {
                FormatMemory(buffer, sizeof(buffer), property.m_Value.m_U32, 0);
            }
            else if (FormatPropertyValue(buffer, sizeof(buffer), property) <= 0)
            {
                continue;
            }

            params.m_WorldTransform.setElem(3, 0, count_x);
            DrawProfilerTextTransient(render_profile, render_context, font_map, batch_key, params, buffer);
        }

        return y;
    }

    static void Draw(HRenderProfile render_profile, dmRender::HRenderContext render_context, dmRender::HFontMap font_map, const Size display_size, DisplayMode display_mode)
    {
        uint32_t batch_key = 0;
        {
            HashState64 key_state;
            dmHashInit64(&key_state, false);
            dmHashUpdateBuffer64(&key_state, &font_map, sizeof(font_map));
            uint16_t render_order = 0;
            dmHashUpdateBuffer64(&key_state, &render_order, sizeof(uint16_t));
            batch_key = dmHashFinal64(&key_state);
        }

        const int SAMPLE_FRAMES_NAME_WIDTH = display_mode == DISPLAYMODE_LANDSCAPE ? LANDSCAPE_SAMPLE_FRAMES_NAME_WIDTH : PORTRAIT_SAMPLE_FRAMES_NAME_WIDTH;

        const Area profiler_area = GetProfilerArea(display_mode, display_size);
        FillArea(render_context, profiler_area, PROFILER_BG_COLOR);

        const Area header_area  = GetHeaderArea(display_mode, profiler_area);
        const Area details_area = GetDetailsArea(display_mode, profiler_area, header_area);

        ProfilerFrame empty_frame;
        ProfilerFrame* frame = render_profile->m_ActiveFrame ? render_profile->m_ActiveFrame : render_profile->m_CurrentFrame;
        frame = frame ? frame : &empty_frame;

        std::sort(frame->m_Threads.Begin(), frame->m_Threads.End(), ThreadSortTimePred());

        const bool memory = render_profile->m_MemoryVisible && display_mode != DISPLAYMODE_MINIMIZED;
        const bool properties = render_profile->m_PropertiesVisible && display_mode != DISPLAYMODE_MINIMIZED;
        const Area samples_area = GetSamplesArea(display_mode, details_area);
        int counters_width = memory || properties ? COUNTERS_WIDTH : 0;
        // Stack the sections when a second column would crowd the frame timeline.
        const int second_column = COUNTERS_WIDTH + 2 * CHARACTER_WIDTH;
        Area sample_frames_area = GetSampleFramesArea(SAMPLE_FRAMES_NAME_WIDTH, samples_area, counters_width);
        const bool side_by_side = memory && properties && sample_frames_area.s.w >= second_column + 24 * CHARACTER_WIDTH;
        if (side_by_side)
        {
            counters_width += second_column;
            sample_frames_area.s.w -= second_column;
        }

        char buffer[256];

        dmRender::DrawTextParams params;
        params.m_FaceColor   = TITLE_FACE_COLOR;
        params.m_ShadowColor = TITLE_SHADOW_COLOR;
        params.m_RenderOrder = 0xFFFFFFu;

        ProfilerThread* thread = GetSelectedThread(render_profile, frame);

        const uint64_t ticks_per_second = render_profile->m_TicksPerSecond;
        const double   frame_time_ms    = thread->m_SamplesTotalTime * 1000.0 / ticks_per_second;
        const double   max_frame_time_ms = render_profile->m_MaxFrameTime * 1000.0 / ticks_per_second;
        uint32_t       drawcalls        = 0;

        // Use the displayed frame so a paused or recorded header keeps its own reading.
        static const uint32_t draw_calls_hash = dmHashString32("rmtp_DrawCalls");
        for (uint32_t i = 0; i < frame->m_Properties.Size(); ++i)
        {
            const ProfilerProperty& property = frame->m_Properties[i];
            if (!property.m_IsMemory && property.m_NameHash == draw_calls_hash)
            {
                drawcalls = property.m_Value.m_U32;
                break;
            }
        }

        const int right = details_area.p.x + details_area.s.w;
        const int top = details_area.p.y + details_area.s.h;
        const int bottom = details_area.p.y + LINE_SPACING;
        int properties_y = top;
        if (memory)
        {
            // A long scope list must not push the Properties section off screen.
            const int reserved = properties && !side_by_side ? dmMath::Min(6 * LINE_SPACING, details_area.s.h / 3) : 0;
            int y = DrawCounters(render_profile, render_context, font_map, batch_key, frame, true, right - counters_width, top, bottom + reserved);
            if (!side_by_side)
            {
                properties_y = y - 2 * LINE_SPACING;
            }
        }

        if (properties && properties_y >= bottom)
        {
            DrawCounters(render_profile, render_context, font_map, batch_key, frame, false, right - COUNTERS_WIDTH, properties_y, bottom);
        }

        char mode[32] = {};
        switch (render_profile->m_Mode)
        {
            case PROFILER_MODE_RUN:
            {
                break;
            }
            case PROFILER_MODE_PAUSE:
            {
                if (render_profile->m_PlaybackFrame < 0 || render_profile->m_PlaybackFrame == (int32_t)render_profile->m_RecordBuffer.Size())
                {
                    dmSnPrintf(mode, sizeof(mode), " (Paused)");
                }
                else
                {
                    dmSnPrintf(mode, sizeof(mode), " (Show: %d)", render_profile->m_PlaybackFrame);
                }

                break;
            }
            case PROFILER_MODE_SHOW_PEAK_FRAME:
            {
                dmSnPrintf(mode, sizeof(mode), " (Peak)");
                break;
            }
            case PROFILER_MODE_RECORD:
            {
                dmSnPrintf(mode, sizeof(mode), " (Rec: %d)", render_profile->m_PlaybackFrame);
                break;
            }
        }

        // Measure the entire header, including the mode and any extra digits in the counters.
        static const char* const formats[] = {
            "FPS: %3.0f Frame: %6.3f ms Max: %6.3f ms DrawCalls: %5u",
            "FPS:%.0f %.3fms Max:%.3fms Draws:%u"
        };
        dmRender::DrawTextParams header_params = params;
        header_params.m_WorldTransform.setElem(3, 0, header_area.p.x);
        header_params.m_WorldTransform.setElem(3, 1, header_area.p.y + CHARACTER_HEIGHT);
        for (uint32_t i = 0; i < DM_ARRAY_SIZE(formats) && header_area.s.w > 0; ++i)
        {
            const bool compact = i + 1 == DM_ARRAY_SIZE(formats);
            int length = dmSnPrintf(buffer, sizeof(buffer), formats[i], frame->m_FPS, frame_time_ms, max_frame_time_ms, drawcalls);
            if (display_mode == DISPLAYMODE_MINIMIZED && render_profile->m_MemoryVisible)
            {
                // Reserve room for playback status and only show complete readings.
                const int available = header_area.s.w / CHARACTER_WIDTH - length - (int)strlen(mode);
                const int n = FormatHeaderMemory(buffer + length, sizeof(buffer) - length, available, frame, compact);
                if (n < 0)
                {
                    continue;
                }

                length += n;
            }

            dmStrlCpy(buffer + length, mode, sizeof(buffer) - length);
            HTextLayout layout = 0;
            if (!CreateTransientTextLayout(render_profile, font_map, buffer, header_params, &layout))
            {
                header_params.m_Text = buffer;
                dmRender::DrawText(render_context, font_map, 0, batch_key, header_params);
                break;
            }

            float width, height;
            TextLayoutGetBounds(layout, &width, &height);
            if (width > header_area.s.w)
            {
                if (!compact)
                {
                    continue;
                }

                // Keep the compact header on one line even in very small windows.
                header_params.m_WorldTransform.setElem(0, 0, header_area.s.w / width);
            }

            DrawProfilerTextLayout(render_context, font_map, batch_key, header_params, layout);
            break;
        }

        if (render_profile->m_ViewMode == PROFILER_VIEW_MODE_MINIMIZED)
        {
            return;
        }

        FillArea(render_context, sample_frames_area, SAMPLES_BG_COLOR);

        {
            // Samples
            int y = samples_area.p.y + samples_area.s.h;

            params.m_WorldTransform.setElem(3, 1, y);

            int name_x   = samples_area.p.x;
            int time_x   = name_x + SAMPLE_FRAMES_NAME_WIDTH + CHARACTER_WIDTH;
            int frames_x = sample_frames_area.p.x;

            params.m_FaceColor = TITLE_FACE_COLOR;

            const char* name = dmHashReverseSafe32(thread->m_NameHash);
            dmSnPrintf(buffer, sizeof(buffer), "Thread: %s", name);
            params.m_WorldTransform.setElem(3, 0, name_x);
            DrawProfilerTextCached(render_profile, render_context, font_map, batch_key, params, buffer);
            params.m_WorldTransform.setElem(3, 0, time_x);
            DrawProfilerTextCached(render_profile, render_context, font_map, batch_key, params, "    ms   #");
            params.m_WorldTransform.setElem(3, 0, frames_x);
            DrawProfilerTextCached(render_profile, render_context, font_map, batch_key, params, "Frame:");

            uint32_t sample_frame_width         = sample_frames_area.s.w;

            uint32_t num_samples = thread->m_Samples.Size();

            uint64_t frame_start = num_samples ? thread->m_Samples[0].m_StartTime : 0;
            for (uint32_t i = 0; i < num_samples; ++i)
            {
                ProfilerSample& sample = thread->m_Samples[i];
                sample.m_StartTime -= frame_start;
            }

            uint64_t frame_length = num_samples ? thread->m_Samples[0].m_Time : 1;

            for (uint32_t i = 0; i < num_samples; ++i)
            {
                const ProfilerSample& sample = thread->m_Samples[i];

                // There are so many samples and so little screen space, so we omit the smallest ones
                if (sample.m_Indent > 4)
                    continue;

                y -= LINE_SPACING;

                if (y < (samples_area.p.y + LINE_SPACING))
                {
                    break;
                }

                float t = (sample.m_Time * 1000) / (float)ticks_per_second; // in milliseconds

                float x = sample.m_Indent * INDENT_WIDTH;
                params.m_WorldTransform.setElem(3, 0, name_x + x);
                params.m_WorldTransform.setElem(3, 1, y);

                uint32_t color = sample.m_Color;
                float b = ((color >> 0 ) & 0xFF) / 255.0f;
                float g = ((color >> 8 ) & 0xFF) / 255.0f;
                float r = ((color >> 16) & 0xFF) / 255.0f;
                params.m_FaceColor = Vector4(r, g, b, 1.0f);

                const char* name = dmHashReverseSafe32(sample.m_NameHash);
                DrawProfilerTextCached(render_profile, render_context, font_map, batch_key, params, name);

                dmSnPrintf(buffer, sizeof(buffer), "%6.3f %3u", t, sample.m_Count);
                params.m_WorldTransform.setElem(3, 0, time_x);
                DrawProfilerTextTransient(render_profile, render_context, font_map, batch_key, params, buffer);

                float unit_start = sample.m_StartTime / (float)frame_length;
                float unit_length = sample.m_Time / (float)frame_length;
                x = frames_x + unit_start * sample_frame_width;
                float w = unit_length * sample_frame_width;

                if (w < 0.5f)
                {
                    w = 0.5f;
                }

                dmRender::Square2d(render_context, x, y - CHARACTER_HEIGHT, x + w, y, Vector4(r, g, b, 1.0f));

            }
        }
    }

    RenderProfile::RenderProfile(
            uint32_t update_frequency,
            uint64_t ticks_per_second,
            uint64_t lifetime_in_milliseconds)
        : m_RecordBufferIncrement(dmMath::Max(1u, update_frequency))
        , m_TicksPerSecond(ticks_per_second)
        , m_LifeTime((uint32_t)((lifetime_in_milliseconds * ticks_per_second) / 1000))
        , m_FPSWindowStart(0)
        , m_FPSFrameCount(0)
        , m_FPS(0.0f)
        , m_CurrentFrame(0)
        , m_ActiveFrame(0)
        , m_LastPeakFrame(0)
        , m_Mode(PROFILER_MODE_RUN)
        , m_ViewMode(PROFILER_VIEW_MODE_FULL)
        , m_MaxFrameTime(0)
        , m_PlaybackFrame(0)
        , m_TextLayoutFontMap(0)
        , m_IncludeFrameWait(0)
        , m_MemoryVisible(1)
        , m_PropertiesVisible(1)
    {
        m_TransientTextLayouts.SetCapacity(128);
        m_TextCodePoints.SetCapacity(128);
        m_LabelTextLayouts.SetCapacity(256);
    }

    void RenderProfile::Delete(RenderProfile* render_profile)
    {
        ClearTransientTextLayouts(render_profile);
        ClearCachedTextLayouts(render_profile);
        FlushRecording(render_profile, 0);
        DeleteProfilerFrame(render_profile->m_CurrentFrame);
        DeleteProfilerFrame(render_profile->m_LastPeakFrame);
        delete render_profile;
    }

    HRenderProfile NewRenderProfile(uint32_t update_frequency)
    {
        const uint32_t LIFETIME_IN_MILLISECONDS = 6000u;
        return new RenderProfile(update_frequency, 1000000, LIFETIME_IN_MILLISECONDS);
    }

    static ProfilerThread* GetSelectedThread(HRenderProfile render_profile, ProfilerFrame* frame)
    {
        if (frame == 0 || frame->m_Threads.Empty())
            return &render_profile->m_EmptyThread;
        return frame->m_Threads[0];
    }

    static float UpdateFrameRate(HRenderProfile render_profile, uint64_t frame_start)
    {
        // Count only rendered frames, using their start times to include waits outside the sampled scopes.
        const uint32_t intervals = render_profile->m_FPSFrameCount++;
        if (intervals == 0)
        {
            render_profile->m_FPSWindowStart = frame_start;
            return 0.0f;
        }

        const uint64_t elapsed = frame_start - render_profile->m_FPSWindowStart;
        const bool window_complete = elapsed >= render_profile->m_TicksPerSecond / 2;
        if (elapsed == 0 || (!window_complete && render_profile->m_FPS > 0.0f))
        {
            return render_profile->m_FPS;
        }

        // Show the running average until the first half-second window is complete.
        const float fps = intervals * render_profile->m_TicksPerSecond / (float)elapsed;
        if (window_complete)
        {
            render_profile->m_FPS = fps;
            render_profile->m_FPSWindowStart = frame_start;
            render_profile->m_FPSFrameCount = 1;
        }

        return fps;
    }

    void UpdateRenderProfile(HRenderProfile render_profile, const ProfilerFrame* current_frame, uint64_t frame_start)
    {
        // Keep measuring live renders while the displayed frame is paused.
        const float fps = UpdateFrameRate(render_profile, frame_start);
        if (render_profile->m_Mode == PROFILER_MODE_PAUSE)
        {
            return;
        }

        uint32_t last_thread_name = GetSelectedThread(render_profile, render_profile->m_CurrentFrame)->m_NameHash;
        if (render_profile->m_CurrentFrame)
        {
            DeleteProfilerFrame(render_profile->m_CurrentFrame);
            render_profile->m_CurrentFrame = 0;
        }

        if (!current_frame)
        {
            return;
        }

        render_profile->m_CurrentFrame = DuplicateProfilerFrame(current_frame);
        render_profile->m_CurrentFrame->m_FPS = fps;

        ProfilerThread* current_thread = GetSelectedThread(render_profile, render_profile->m_CurrentFrame);
        if (last_thread_name != current_thread->m_NameHash)
        {
            render_profile->m_MaxFrameTime = 0;
        }

        uint64_t this_frame_time = current_thread->m_SamplesTotalTime;

        bool new_peak_frame = render_profile->m_MaxFrameTime < this_frame_time;
        render_profile->m_MaxFrameTime = dmMath::Max(render_profile->m_MaxFrameTime, this_frame_time);

        if (new_peak_frame)
        {
            if (render_profile->m_LastPeakFrame)
            {
                DeleteProfilerFrame(render_profile->m_LastPeakFrame);
            }
            render_profile->m_LastPeakFrame = DuplicateProfilerFrame(render_profile->m_CurrentFrame);
        }

        if (render_profile->m_Mode == PROFILER_MODE_SHOW_PEAK_FRAME)
        {
            render_profile->m_ActiveFrame = render_profile->m_LastPeakFrame;
            return;
        }

        if (render_profile->m_Mode == PROFILER_MODE_RECORD)
        {
            ProfilerFrame* snapshot = DuplicateProfilerFrame(render_profile->m_CurrentFrame);

            if (render_profile->m_RecordBuffer.Remaining() == 0)
            {
                render_profile->m_RecordBuffer.OffsetCapacity(render_profile->m_RecordBufferIncrement);
            }

            render_profile->m_RecordBuffer.Push(snapshot);
            render_profile->m_PlaybackFrame = (int32_t)render_profile->m_RecordBuffer.Size();
        }

        render_profile->m_ActiveFrame = 0;
    }

    void SetMode(HRenderProfile render_profile, ProfilerMode mode)
    {
        if ((render_profile->m_Mode != PROFILER_MODE_RECORD) && (mode == PROFILER_MODE_RECORD))
        {
            FlushRecording(render_profile, render_profile->m_RecordBufferIncrement);
        }
        if ((render_profile->m_Mode == PROFILER_MODE_PAUSE) && (mode == PROFILER_MODE_RUN))
        {
            render_profile->m_PlaybackFrame = (int32_t)render_profile->m_RecordBuffer.Size();
        }
        assert(mode >= 0 && mode <= 4);
        render_profile->m_Mode = mode;
    }

    void SetViewMode(HRenderProfile render_profile, ProfilerViewMode view_mode)
    {
        render_profile->m_ViewMode = view_mode;
    }

    void SetMemoryVisible(HRenderProfile render_profile, bool visible)
    {
        render_profile->m_MemoryVisible = visible;
    }

    void SetPropertiesVisible(HRenderProfile render_profile, bool visible)
    {
        render_profile->m_PropertiesVisible = visible;
    }

    void SetWaitTime(HRenderProfile render_profile, bool include_wait_time)
    {
        render_profile->m_IncludeFrameWait = include_wait_time ? 1 : 0;
    }

    void AdjustShownFrame(HRenderProfile render_profile, int distance)
    {
        render_profile->m_Mode = PROFILER_MODE_PAUSE;

        GotoRecordedFrame(render_profile, render_profile->m_PlaybackFrame + distance);
    }

    void ShowRecordedFrame(HRenderProfile render_profile, int frame)
    {
        render_profile->m_Mode = PROFILER_MODE_PAUSE;

        GotoRecordedFrame(render_profile, frame);
    }

    int GetRecordedFrameCount(HRenderProfile render_profile)
    {
        return render_profile->m_RecordBuffer.Size();
    }

    void DeleteRenderProfile(HRenderProfile render_profile)
    {
        RenderProfile::Delete(render_profile);
    }

    void Draw(HRenderProfile render_profile, dmRender::HRenderContext render_context, dmRender::HFontMap font_map)
    {
        if (render_profile->m_TextLayoutFontMap != font_map)
        {
            ClearCachedTextLayouts(render_profile);
            render_profile->m_TextLayoutFontMap = font_map;
        }
        ClearTransientTextLayouts(render_profile);

        dmGraphics::HContext graphics_context = dmRender::GetGraphicsContext(render_context);
        const Size display_size(dmGraphics::GetWindowWidth(graphics_context), dmGraphics::GetWindowHeight(graphics_context));

        const DisplayMode display_mode = render_profile->m_ViewMode == PROFILER_VIEW_MODE_MINIMIZED ?
        DISPLAYMODE_MINIMIZED :
        (display_size.w > display_size.h ? DISPLAYMODE_LANDSCAPE : DISPLAYMODE_PORTRAIT);

        Draw(render_profile, render_context, font_map, display_size, display_mode);
    }

    static ProfilerThread* FindProfilerThread(ProfilerFrame* ctx, dmhash_t name_hash)
    {
        for (uint32_t i = 0; i < ctx->m_Threads.Size(); ++i)
        {
            if (name_hash == ctx->m_Threads[i]->m_NameHash)
            {
                return ctx->m_Threads[i];
            }
        }
        return 0;
    }

    ProfilerThread* FindOrCreateProfilerThread(ProfilerFrame* ctx, uint32_t name_hash)
    {
        ProfilerThread* thread = FindProfilerThread(ctx, name_hash);
        if (thread != 0)
            return thread;

        thread = new ProfilerThread;
        thread->m_NameHash = name_hash;
        thread->m_Samples.SetCapacity(1); //TODO: Increase!!

        if (ctx->m_Threads.Full())
            ctx->m_Threads.OffsetCapacity(8);
        ctx->m_Threads.Push(thread);
        return thread;
    }

    void ClearProfilerThreadSamples(ProfilerThread* thread)
    {
        thread->m_Samples.SetSize(0);
    }

    static void DeleteProfilerThread(ProfilerThread* thread)
    {
        ClearProfilerThreadSamples(thread);
        delete thread;
    }

    void DeleteProfilerFrame(ProfilerFrame* frame)
    {
        if (!frame)
            return;
        for (uint32_t i = 0; i < frame->m_Threads.Size(); ++i)
        {
            DeleteProfilerThread(frame->m_Threads[i]);
        }
        delete frame;
    }

    static ProfilerThread* DuplicateProfilerThread(ProfilerThread* thread)
    {
        ProfilerThread* cpy = new ProfilerThread;
        cpy->m_SamplesTotalTime = thread->m_SamplesTotalTime;
        cpy->m_NameHash = thread->m_NameHash;

        uint32_t num_samples = thread->m_Samples.Size();
        cpy->m_Samples.SetCapacity(num_samples);

        for (uint32_t i = 0; i < num_samples; ++i)
        {
            cpy->m_Samples.Push(thread->m_Samples[i]);
        }
        return cpy;
    }

    ProfilerFrame* DuplicateProfilerFrame(const ProfilerFrame* frame)
    {
        ProfilerFrame* cpy = new ProfilerFrame;
        cpy->m_Time = frame->m_Time;
        cpy->m_FPS = frame->m_FPS;

        uint32_t num_threads = frame->m_Threads.Size();
        cpy->m_Threads.SetCapacity(num_threads);
        for (uint32_t i = 0; i < num_threads; ++i)
        {
            cpy->m_Threads.Push(DuplicateProfilerThread(frame->m_Threads[i]));
        }

        uint32_t num_properties = frame->m_Properties.Size();
        cpy->m_Properties.SetCapacity(num_properties);
        for (uint32_t i = 0; i < num_properties; ++i)
        {
            cpy->m_Properties.Push(frame->m_Properties[i]);
        }
        return cpy;
    }

    void PruneProfilerThreads(ProfilerFrame* frame, uint64_t time)
    {
        for (uint32_t i = 0; i < frame->m_Threads.Size(); )
        {
            ProfilerThread* thread = frame->m_Threads[i];
            if (thread->m_Time < time)
            {
                DeleteProfilerThread(thread);
                frame->m_Threads.EraseSwap(i);
            }
            else
            {
                ++i;
            }
        }
    }

    void AddProperty(ProfilerFrame* frame, uint32_t name_hash, ProfilePropertyType type, ProfilePropertyValue value, int indent, bool memory)
    {
        ProfilerProperty prop;
        prop.m_NameHash = name_hash;
        prop.m_Value = value;
        prop.m_Type = type;
        prop.m_Indent = (uint8_t)indent;
        prop.m_IsMemory = memory;

        if (frame->m_Properties.Full())
            frame->m_Properties.OffsetCapacity(32);
        frame->m_Properties.Push(prop);

        // The shared tree always has Current/Lua. When Heap is available,
        // show Lua as its first child in the overlay, ahead of the other scopes.
        if (!memory || indent != 1)
        {
            return;
        }

        static const uint32_t heap_hash = dmHashString32("rmtp_Tracked");
        static const uint32_t lua_hash = dmHashString32("rmtp_Lua");
        if (name_hash == heap_hash)
        {
            ProfilerProperty* end = frame->m_Properties.End();
            for (ProfilerProperty* row = end - 1; row != frame->m_Properties.Begin();)
            {
                --row;
                if (!row->m_IsMemory || !row->m_Indent)
                {
                    break;
                }

                if (row->m_Indent == 2 && row->m_NameHash == lua_hash)
                {
                    std::rotate(row, row + 1, end);
                    break;
                }
            }
        }
    }

    static const char* GetIndent(int i)
    {
        static char buf[512];
        uint32_t count = i * 4;
        if (count >= sizeof(buf))
            count = sizeof(buf) - 1;

        memset(buf, ' ', count);
        buf[count] = 0;
        return buf;
    }

    static void DumpThread(ProfilerThread* thread)
    {
        const float ticks_per_second = 1000000.0f;
        float frame_time_f = thread->m_SamplesTotalTime / ticks_per_second;
        dmLogInfo("%sThread '%s': %f", GetIndent(1), dmHashReverseSafe32(thread->m_NameHash), frame_time_f);

        uint32_t num_samples = thread->m_Samples.Size();
        for (uint32_t i = 0; i < num_samples; ++i)
        {
            ProfilerSample& sample = thread->m_Samples[i];
            float time = (sample.m_Time * 1000) / (float)ticks_per_second; // in milliseconds
            float self_time = (sample.m_SelfTime * 1000) / (float)ticks_per_second; // in milliseconds

            dmLogInfo("%s'%s': time: %.3f ms self: %.3f ms  count: %u", GetIndent(sample.m_Indent+1), dmHashReverseSafe32(sample.m_NameHash), time, self_time, sample.m_Count);
        }
    }

    static void DumpProperties(ProfilerFrame* frame)
    {
        uint32_t num_properties = frame->m_Properties.Size();
        for (uint32_t i = 0; i < num_properties; ++i)
        {
            const ProfilerProperty& property = frame->m_Properties[i];

            char buffer[128];
            FormatPropertyValue(buffer, sizeof(buffer), property);
            dmLogInfo("%s'%s': %s", GetIndent(property.m_Indent+1), dmHashReverseSafe32(property.m_NameHash), buffer);
        }
    }

    void DumpFrame(ProfilerFrame* frame)
    {
        dmLogInfo("**********************************************************************");
        dmLogInfo("**********************************************************************");
        dmLogInfo("Profiler threads:");
        for (uint32_t i = 0; i < frame->m_Threads.Size(); ++i)
        {
            DumpThread(frame->m_Threads[i]);
        }

        dmLogInfo("");
        dmLogInfo("Profiler properties:");

        DumpProperties(frame);
        dmLogInfo("**********************************************************************");
    }

} // namespace dmProfileRender
