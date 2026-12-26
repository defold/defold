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

#include <stdint.h>
#include <string.h>
#define JC_TEST_IMPLEMENTATION
#include <jc_test/jc_test.h>

#include <testmain/testmain.h>

#include <dlib/hash.h>
#include <script/script.h>
#include <font/font.h>
#include <font/fontcollection.h>
#include <font/font_glyphbank.h>
#include <font/text_layout.h>
#include <platform/window.hpp>
#include <render/render.h>
#include <render/render_private.h>
#include <render/font/fontmap.h>

#include "../profiler_render.h"

static const uint32_t WIDTH = 640;
static const uint32_t HEIGHT = 360;

using namespace dmVMath;

static dmGraphics::ShaderDesc MakeDummyShaderDesc(dmGraphics::ShaderDesc::Shader* shaders)
{
    const char* shader_source = "foo";

    for (uint32_t i = 0; i < 2; ++i)
    {
        shaders[i] = {};
        shaders[i].m_Source.m_Data = (uint8_t*)shader_source;
        shaders[i].m_Source.m_Count = 3;
        shaders[i].m_Language = dmGraphics::ShaderDesc::LANGUAGE_GLSL_SM330;
    }

    shaders[0].m_ShaderType = dmGraphics::ShaderDesc::SHADER_TYPE_VERTEX;
    shaders[1].m_ShaderType = dmGraphics::ShaderDesc::SHADER_TYPE_FRAGMENT;

    dmGraphics::ShaderDesc shader_desc = {};
    shader_desc.m_Shaders.m_Data = shaders;
    shader_desc.m_Shaders.m_Count = 2;
    return shader_desc;
}

struct TestGlyphBank
{
    FontGlyphBankProvider m_Provider;
    FontGlyphBankGlyph*   m_Glyphs;
};

static uint32_t GetTestGlyphCodepoint(void* context, uint32_t glyph_index)
{
    return ((TestGlyphBank*)context)->m_Glyphs[glyph_index].m_Codepoint;
}

static bool GetTestGlyph(void* context, uint32_t glyph_index, FontGlyphBankGlyph* output)
{
    *output = ((TestGlyphBank*)context)->m_Glyphs[glyph_index];
    return true;
}

static TestGlyphBank* CreateGlyphBank(uint32_t max_ascent, uint32_t max_descent, uint32_t glyph_count)
{
    TestGlyphBank* bank = new TestGlyphBank;
    memset(bank, 0, sizeof(*bank));

    bank->m_Glyphs = new FontGlyphBankGlyph[glyph_count];

    memset(bank->m_Glyphs, 0, sizeof(FontGlyphBankGlyph) * glyph_count);
    for (uint32_t i = 0; i < glyph_count; ++i)
    {
        bank->m_Glyphs[i].m_Codepoint = i;
        bank->m_Glyphs[i].m_Width = 1;
        bank->m_Glyphs[i].m_LeftBearing = 1;
        bank->m_Glyphs[i].m_Advance = 2;
        bank->m_Glyphs[i].m_Ascent = 2;
        bank->m_Glyphs[i].m_Descent = 1;
    }

    bank->m_Provider.m_Context = bank;
    bank->m_Provider.m_GetCodepoint = GetTestGlyphCodepoint;
    bank->m_Provider.m_GetGlyph = GetTestGlyph;
    bank->m_Provider.m_GlyphCount = glyph_count;
    bank->m_Provider.m_MaxAscent = max_ascent;
    bank->m_Provider.m_MaxDescent = max_descent;

    return bank;
}

static void DestroyGlyphBank(TestGlyphBank* bank)
{
    delete[] bank->m_Glyphs;
    delete bank;
}

static dmProfileRender::ProfilerFrame* CreateProfilerFrame()
{
    dmProfileRender::ProfilerFrame* frame = new dmProfileRender::ProfilerFrame;
    frame->m_Time = 1;

    dmProfileRender::ProfilerThread* thread = dmProfileRender::FindOrCreateProfilerThread(frame, dmHashString32("Main"));
    thread->m_Time = 1;
    thread->m_SamplesTotalTime = 1000;
    return frame;
}

class ProfilerRenderTest : public jc_test_base_class
{
protected:
    HWindow                     m_Window;
    dmRender::HRenderContext    m_Context;
    dmGraphics::HContext        m_GraphicsContext;
    dmScript::HContext          m_ScriptContext;
    dmRender::HFontMap          m_SystemFontMap;
    dmGraphics::HProgram        m_FontProgram;
    dmRender::HMaterial         m_FontMaterial;
    HFont                       m_Font;
    TestGlyphBank*              m_GlyphBank;
    bool                        m_RenderContextDeleted;

    void SetUp() override
    {
        m_RenderContextDeleted = false;

        dmGraphics::InstallAdapter();

        WindowCreateParams win_params;
        WindowCreateParamsInitialize(&win_params);
        win_params.m_Width = WIDTH;
        win_params.m_Height = HEIGHT;
        win_params.m_ContextAlphabits = 8;

        m_Window = dmPlatform::NewWindow();
        dmPlatform::OpenWindow(m_Window, win_params);

        dmGraphics::ContextParams graphics_context_params = {};
        graphics_context_params.m_Window = m_Window;
        graphics_context_params.m_DefaultTextureMinFilter = dmGraphics::TEXTURE_FILTER_DEFAULT;
        graphics_context_params.m_DefaultTextureMagFilter = dmGraphics::TEXTURE_FILTER_DEFAULT;

        m_GraphicsContext = dmGraphics::NewContext(graphics_context_params);

        dmScript::ContextParams script_context_params = {};
        script_context_params.m_GraphicsContext = m_GraphicsContext;
        m_ScriptContext = dmScript::NewContext(script_context_params);

        dmRender::RenderContextParams render_context_params = {};
        render_context_params.m_MaxRenderTargets = 1;
        render_context_params.m_MaxInstances = 2;
        render_context_params.m_ScriptContext = m_ScriptContext;
        render_context_params.m_MaxDebugVertexCount = 256;
        render_context_params.m_MaxCharacters = 512;
        render_context_params.m_MaxBatches = 256;
        m_Context = dmRender::NewRenderContext(m_GraphicsContext, render_context_params);
        dmRender::SetLightBufferCount(m_Context, 32);

        m_GlyphBank = CreateGlyphBank(2, 1, 128);
        m_Font = FontCreateGlyphBank("test.glyph_bankc", &m_GlyphBank->m_Provider);

        HFontCollection font_collection = FontCollectionCreate();
        FontCollectionAddFont(font_collection, m_Font);

        dmRender::FontMapParams font_map_params;
        font_map_params.m_CacheWidth = 128;
        font_map_params.m_CacheHeight = 128;
        font_map_params.m_CacheCellWidth = 8;
        font_map_params.m_CacheCellHeight = 8;
        font_map_params.m_MaxAscent = 2;
        font_map_params.m_MaxDescent = 1;
        font_map_params.m_FontCollection = font_collection;

        m_SystemFontMap = dmRender::NewFontMap(m_Context, m_GraphicsContext, font_map_params);

        dmGraphics::ShaderDesc::Shader shaders[2];
        dmGraphics::ShaderDesc shader_desc = MakeDummyShaderDesc(shaders);
        m_FontProgram = dmGraphics::NewProgram(m_GraphicsContext, &shader_desc, 0, 0);
        m_FontMaterial = dmRender::NewMaterial(m_Context, m_FontProgram);
        dmRender::SetFontMapMaterial(m_SystemFontMap, m_FontMaterial);
    }

    void TearDown() override
    {
        dmRender::DeleteFontMap(m_SystemFontMap);
        dmRender::DeleteMaterial(m_Context, m_FontMaterial);
        dmGraphics::DeleteProgram(m_GraphicsContext, m_FontProgram);
        if (!m_RenderContextDeleted)
        {
            dmRender::DeleteRenderContext(m_Context, 0);
        }

        FontDestroy(m_Font);
        DestroyGlyphBank(m_GlyphBank);

        dmGraphics::CloseWindow(m_GraphicsContext);
        dmGraphics::DeleteContext(m_GraphicsContext);
        dmScript::DeleteContext(m_ScriptContext);

        dmPlatform::CloseWindow(m_Window);
        dmPlatform::DeleteWindow(m_Window);
    }

    void QueueProfiler(dmProfileRender::HRenderProfile render_profile)
    {
        dmRender::RenderListBegin(m_Context);
        dmProfileRender::Draw(render_profile, m_Context, m_SystemFontMap);
        dmRender::RenderListEnd(m_Context);
        dmRender::SetViewMatrix(m_Context, Matrix4::identity());
        dmRender::SetProjectionMatrix(m_Context, Matrix4::orthographic(0.0f, WIDTH, 0.0f, HEIGHT, 1.0f, -1.0f));
    }

    void GetQueuedText(char* text, size_t capacity)
    {
        size_t offset = 0;
        for (uint32_t i = 0; i < m_Context->m_TextContext.m_TextEntries.Size(); ++i)
        {
            HTextLayout layout = m_Context->m_TextContext.m_TextEntries[i].m_TextLayout;
            ASSERT_NE((HTextLayout)0, layout);
            const uint32_t count = TextLayoutGetGlyphCount(layout);
            const TextGlyph* glyphs = TextLayoutGetGlyphs(layout);
            ASSERT_LT(offset + count + 1, capacity);
            for (uint32_t j = 0; j < count; ++j)
            {
                text[offset++] = (char) glyphs[j].m_Codepoint;
            }

            text[offset++] = '\n';
        }

        text[offset] = 0;
    }

    void DeleteRenderContext()
    {
        ASSERT_FALSE(m_RenderContextDeleted);
        ASSERT_EQ(dmRender::RESULT_OK, dmRender::DeleteRenderContext(m_Context, 0));
        m_RenderContextDeleted = true;
        m_Context = 0;
    }
};

// Toggling a section on a frozen frame must hide only its rows and preserve them for redisplay.
TEST_F(ProfilerRenderTest, IndependentMemoryAndProperties)
{
    using namespace dmProfileRender;
    HRenderProfile profile = NewRenderProfile(60.0f);
    ProfilerFrame* frame = CreateProfilerFrame();
    ProfilePropertyValue value = {};
    value.m_U32 = 12;
    AddProperty(frame, dmHashString32("rmtp_Memory"), PROFILE_PROPERTY_TYPE_GROUP, value, 0, true);
    AddProperty(frame, dmHashString32("rmtp_Current"), PROFILE_PROPERTY_TYPE_U32, value, 1, true);
    AddProperty(frame, dmHashString32("rmtp_Lua"), PROFILE_PROPERTY_TYPE_U32, value, 2, true);
    AddProperty(frame, dmHashString32("rmtp_DrawCalls"), PROFILE_PROPERTY_TYPE_U32, value, 0, false);
    UpdateRenderProfile(profile, frame);
    DeleteProfilerFrame(frame);
    SetMode(profile, PROFILER_MODE_PAUSE);

    QueueProfiler(profile);
    uint32_t both = m_Context->m_TextContext.m_TextEntries.Size();
    ASSERT_EQ(dmRender::RESULT_OK, dmRender::ClearRenderObjects(m_Context));

    // Each number has a label and a value, plus one heading per section.
    SetPropertiesVisible(profile, false);
    QueueProfiler(profile);
    ASSERT_EQ(both - 3, m_Context->m_TextContext.m_TextEntries.Size());
    ASSERT_EQ(dmRender::RESULT_OK, dmRender::ClearRenderObjects(m_Context));

    SetMemoryVisible(profile, false);
    QueueProfiler(profile);
    ASSERT_EQ(both - 8, m_Context->m_TextContext.m_TextEntries.Size());
    ASSERT_EQ(dmRender::RESULT_OK, dmRender::ClearRenderObjects(m_Context));

    SetPropertiesVisible(profile, true);
    QueueProfiler(profile);
    ASSERT_EQ(both - 5, m_Context->m_TextContext.m_TextEntries.Size());
    ASSERT_EQ(dmRender::RESULT_OK, dmRender::ClearRenderObjects(m_Context));

    SetMemoryVisible(profile, true);
    QueueProfiler(profile);
    ASSERT_EQ(both, m_Context->m_TextContext.m_TextEntries.Size());
    ASSERT_EQ(dmRender::RESULT_OK, dmRender::ClearRenderObjects(m_Context));
    DeleteRenderProfile(profile);
}

// Full mode converts memory to Mb without rounding a 1 Kb scope to zero or scaling ordinary counters.
TEST_F(ProfilerRenderTest, FullMemoryUnits)
{
    using namespace dmProfileRender;
    HRenderProfile profile = NewRenderProfile(60.0f);
    ProfilerFrame* frame = CreateProfilerFrame();
    ProfilePropertyValue value = {};
    value.m_U32 = 98765;
    AddProperty(frame, dmHashString32("rmtp_Current"), PROFILE_PROPERTY_TYPE_U32, value, 1, true);
    value.m_U32 = 1;
    AddProperty(frame, dmHashString32("rmtp_Lua"), PROFILE_PROPERTY_TYPE_U32, value, 2, true);
    value.m_U32 = 131072;
    AddProperty(frame, dmHashString32("rmtp_Peak"), PROFILE_PROPERTY_TYPE_U32, value, 1, true);
    value.m_U32 = 16384;
    AddProperty(frame, dmHashString32("rmtp_GraphicsEstimated"), PROFILE_PROPERTY_TYPE_U32, value, 1, true);
    value.m_U32 = 10240;
    AddProperty(frame, dmHashString32("rmtp_Tracked"), PROFILE_PROPERTY_TYPE_U32, value, 1, true);
    value.m_U32 = 23;
    AddProperty(frame, dmHashString32("rmtp_DrawCalls"), PROFILE_PROPERTY_TYPE_U32, value, 0, false);
    value.m_Bool = true;
    AddProperty(frame, dmHashString32("rmtp_Visible"), PROFILE_PROPERTY_TYPE_BOOL, value, 0, false);
    UpdateRenderProfile(profile, frame);
    DeleteProfilerFrame(frame);
    QueueProfiler(profile);

    char text[512] = {};
    GetQueuedText(text, sizeof(text));
    ASSERT_NE((char*)0, strstr(text, "Memory (Mb)\n"));
#if defined(__EMSCRIPTEN__)
    ASSERT_NE((char*)0, strstr(text, "Wasm Memory\n96.45\n"));
    ASSERT_NE((char*)0, strstr(text, "Peak Wasm Memory\n128.00\n"));
#else
    ASSERT_NE((char*)0, strstr(text, "Resident\n96.45\n"));
    ASSERT_NE((char*)0, strstr(text, "Peak Resident\n128.00\n"));
#endif
    ASSERT_NE((char*)0, strstr(text, "Graphics\n16.00\n"));
    const char* heap = strstr(text, "Heap\n10.00\n");
    ASSERT_NE((const char*)0, heap);
    ASSERT_NE((const char*)0, strstr(heap, "\n0.001\n"));
    ASSERT_NE((char*)0, strstr(text, "\n23\n"));
    ASSERT_NE((char*)0, strstr(text, "\nTrue\n"));

    ASSERT_EQ(dmRender::RESULT_OK, dmRender::ClearRenderObjects(m_Context));
    DeleteRenderProfile(profile);
}

// Minimized playback must show the recorded memory readings after DrawCalls,
// honor the Memory toggle and keep both detail panels hidden.
TEST_F(ProfilerRenderTest, MinimizedMemory)
{
    using namespace dmProfileRender;
    HRenderProfile profile = NewRenderProfile(60.0f);
    ProfilerFrame* frame = CreateProfilerFrame();
    ProfilePropertyValue value = {};
    value.m_U32 = 23;
    AddProperty(frame, dmHashString32("rmtp_DrawCalls"), PROFILE_PROPERTY_TYPE_U32, value, 0, false);
    AddProperty(frame, dmHashString32("rmtp_Current"), PROFILE_PROPERTY_TYPE_U32, value, 1, false);
    value.m_U32 = 98765;
    AddProperty(frame, dmHashString32("rmtp_Current"), PROFILE_PROPERTY_TYPE_U32, value, 1, true);
    value.m_U32 = 123456;
    AddProperty(frame, dmHashString32("rmtp_Peak"), PROFILE_PROPERTY_TYPE_U32, value, 1, true);
    value.m_U32 = 16384;
    AddProperty(frame, dmHashString32("rmtp_GraphicsEstimated"), PROFILE_PROPERTY_TYPE_U32, value, 1, true);
    value.m_U32 = 10240;
    AddProperty(frame, dmHashString32("rmtp_Tracked"), PROFILE_PROPERTY_TYPE_U32, value, 1, true);
    UpdateRenderProfile(profile, frame);
    DeleteProfilerFrame(frame);
    SetMode(profile, PROFILER_MODE_PAUSE);
    SetViewMode(profile, PROFILER_VIEW_MODE_MINIMIZED);
    SetPropertiesVisible(profile, false);

    for (uint32_t i = 0; i < 3; ++i)
    {
        QueueProfiler(profile);
        ASSERT_EQ(1u, m_Context->m_TextContext.m_TextEntries.Size());
        char header[256] = {};
        GetQueuedText(header, sizeof(header));

        const char* draw_calls = strstr(header, "DrawCalls:");
        ASSERT_NE((const char*)0, draw_calls);
        ASSERT_NE((const char*)0, strstr(draw_calls, "23"));
        ASSERT_NE((char*)0, strstr(header, "(Paused)"));
        if (i == 0)
        {
#if defined(__EMSCRIPTEN__)
            ASSERT_NE((const char*)0, strstr(draw_calls, "Wasm: 96.45 Mb"));
#else
            ASSERT_NE((const char*)0, strstr(draw_calls, "RSS: 96.45 Mb"));
#endif
            ASSERT_EQ((const char*)0, strstr(draw_calls, "Heap:"));
            dmGraphics::SetWindowSize(m_GraphicsContext, 1280, HEIGHT);
        }
        else if (i == 1)
        {
#if defined(__EMSCRIPTEN__)
            ASSERT_NE((const char*)0, strstr(draw_calls, "Wasm Memory: 96.45 Mb Peak Wasm Memory: 120.56 Mb"));
#else
            ASSERT_NE((const char*)0, strstr(draw_calls, "Resident: 96.45 Mb Peak Resident: 120.56 Mb"));
#endif
            ASSERT_NE((const char*)0, strstr(draw_calls, "Graphics: 16.00 Mb"));
            ASSERT_NE((const char*)0, strstr(draw_calls, "Heap: 10.00 Mb"));
            SetMemoryVisible(profile, false);
        }
        else
        {
            ASSERT_EQ((char*)0, strstr(header, " Mb"));
        }

        ASSERT_EQ(dmRender::RESULT_OK, dmRender::ClearRenderObjects(m_Context));
    }

    DeleteRenderProfile(profile);
}

TEST_F(ProfilerRenderTest, TransientLayoutsSurviveProfilerClearBeforeDraw)
{
    // Clearing transient profiler layouts before the queued draw executes used
    // to leave the render list with dangling prepared-layout pointers.
    dmProfileRender::HRenderProfile render_profile = dmProfileRender::NewRenderProfile(60.0f);
    dmProfileRender::ProfilerFrame* frame = CreateProfilerFrame();
    dmProfileRender::UpdateRenderProfile(render_profile, frame);
    dmProfileRender::DeleteProfilerFrame(frame);

    ASSERT_EQ(dmRender::RESULT_OK, dmRender::ClearRenderObjects(m_Context));
    QueueProfiler(render_profile);

    dmProfileRender::ClearTransientTextLayouts(render_profile);
    ASSERT_EQ(dmRender::RESULT_OK, dmRender::DrawRenderList(m_Context, 0, 0, 0, dmRender::SORT_BACK_TO_FRONT));
    ASSERT_EQ(dmRender::RESULT_OK, dmRender::ClearRenderObjects(m_Context));
    dmProfileRender::DeleteRenderProfile(render_profile);
}

TEST_F(ProfilerRenderTest, CachedLayoutsSurviveProfileDeletionBeforeDraw)
{
    // Deleting the profiler profile before DrawRenderList must still leave the
    // queued text alive until the render queue is flushed and cleared.
    dmProfileRender::HRenderProfile render_profile = dmProfileRender::NewRenderProfile(60.0f);
    dmProfileRender::ProfilerFrame* frame = CreateProfilerFrame();
    dmProfileRender::UpdateRenderProfile(render_profile, frame);
    dmProfileRender::DeleteProfilerFrame(frame);

    ASSERT_EQ(dmRender::RESULT_OK, dmRender::ClearRenderObjects(m_Context));
    QueueProfiler(render_profile);

    dmProfileRender::DeleteRenderProfile(render_profile);
    ASSERT_EQ(dmRender::RESULT_OK, dmRender::DrawRenderList(m_Context, 0, 0, 0, dmRender::SORT_BACK_TO_FRONT));
    ASSERT_EQ(dmRender::RESULT_OK, dmRender::ClearRenderObjects(m_Context));
}

TEST_F(ProfilerRenderTest, LayoutsAreReleasedWhenRenderContextIsDeletedBeforeProfile)
{
    // The opposite teardown order also matters: deleting the render context
    // first must release queued text ownership without double-freeing later.
    dmProfileRender::HRenderProfile render_profile = dmProfileRender::NewRenderProfile(60.0f);
    dmProfileRender::ProfilerFrame* frame = CreateProfilerFrame();
    dmProfileRender::UpdateRenderProfile(render_profile, frame);
    dmProfileRender::DeleteProfilerFrame(frame);

    ASSERT_EQ(dmRender::RESULT_OK, dmRender::ClearRenderObjects(m_Context));
    QueueProfiler(render_profile);

    DeleteRenderContext();
    dmProfileRender::DeleteRenderProfile(render_profile);
}

extern "C" void dmExportedSymbols();

int main(int argc, char** argv)
{
    dmExportedSymbols();
    TestMainPlatformInit();
    jc_test_init(&argc, argv);
    return jc_test_run_all();
}
