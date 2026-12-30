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

#include <graphics/graphics_test.hpp>
#include <stddef.h>
#include <stdint.h>
#define JC_TEST_IMPLEMENTATION
#include <jc_test/jc_test.h>
#include <dmsdk/dlib/intersection.h>

#include <testmain/testmain.h>
#include <dlib/hash.h>
#include <dlib/math.h>
#include <dlib/dstrings.h>
#include <script/script.h>
#include <font/font.h>
#include <font/fontcollection.h>
#include <font/glyphbank_ddf.h>
#include <font/render/glyph_vertex.h>
#include <font/render/text_arc.h>
#include <font/text_layout.h>
#include <platform/window.hpp>

#include <algorithm> // std::stable_sort

#include <graphics/graphics_util.h>
#include <graphics/test_graphics_util.h>

#include "render/render.h"
#include "render/render_frame.h"
#include "render/render_private.h"
#include "render/debug_renderer.h"
#include "render/font/fontmap.h"
#include "render/font/fontmap_private.h"
#include "render/font/font_renderer_private.h"
#include "render/font/default/font_default_vertex.h"
#include "render_consumer_benchmark.h"

#include <font/font_glyphbank.h>

#include "render/font_ddf.h"

const static uint32_t WIDTH = 600;
const static uint32_t HEIGHT = 400;
const static uint32_t COLOR_WHITE_RGBA = 0xffffffffu;
const static uint32_t COLOR_TRANSPARENT_RGBA = 0x00000000u;

#define EPSILON 0.0001f
#define ASSERT_VEC4(exp, act)\
    ASSERT_NEAR(exp.getX(), act.getX(), EPSILON);\
    ASSERT_NEAR(exp.getY(), act.getY(), EPSILON);\
    ASSERT_NEAR(exp.getZ(), act.getZ(), EPSILON);\
    ASSERT_NEAR(exp.getW(), act.getW(), EPSILON);

using namespace dmVMath;

static void AssertMatrixUniformData(const dmVMath::Matrix4& expected, const float* actual)
{
    const float* expected_values = (const float*) &expected;
    for (uint32_t i = 0; i < 16; ++i)
    {
        ASSERT_NEAR(expected_values[i], actual[i], EPSILON);
    }
}

static void AssertDefaultFontVerticesMatch(const FontGlyphVertex* packed_vertices, const dmRender::FontDefaultVertex* backend_vertices, uint32_t vertex_count)
{
    const float recip_255 = 1.0f / 255.0f;
    for (uint32_t i = 0; i < vertex_count; ++i)
    {
        for (uint32_t component = 0; component < 3; ++component)
        {
            ASSERT_EQ(packed_vertices[i].m_Position[component], backend_vertices[i].m_Position[component]);
            ASSERT_EQ(packed_vertices[i].m_LayerMasks[component], backend_vertices[i].m_LayerMasks[component]);
        }
        ASSERT_EQ(1.0f, backend_vertices[i].m_Position[3]);
        ASSERT_NEAR(FontUnpackGlyphUV(packed_vertices[i].m_UV[0]), backend_vertices[i].m_UV[0], EPSILON);
        ASSERT_NEAR(FontUnpackGlyphUV(packed_vertices[i].m_UV[1]), backend_vertices[i].m_UV[1], EPSILON);

        for (uint32_t component = 0; component < 4; ++component)
        {
            ASSERT_NEAR(packed_vertices[i].m_FaceColor[component] * recip_255, backend_vertices[i].m_FaceColor[component], EPSILON);
            ASSERT_NEAR(packed_vertices[i].m_OutlineColor[component] * recip_255, backend_vertices[i].m_OutlineColor[component], EPSILON);
            ASSERT_NEAR(packed_vertices[i].m_ShadowColor[component] * recip_255, backend_vertices[i].m_ShadowColor[component], EPSILON);
            ASSERT_EQ(packed_vertices[i].m_SdfParams[component], backend_vertices[i].m_SdfParams[component]);
            ASSERT_EQ(packed_vertices[i].m_Effect[component], backend_vertices[i].m_Effect[component]);
            ASSERT_EQ(0.0f, backend_vertices[i].m_VectorTexcoord[component]);
            ASSERT_EQ(0.0f, backend_vertices[i].m_VectorEffectParams[component]);
            ASSERT_EQ(0u, backend_vertices[i].m_VectorColor[component]);
        }
    }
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

static HTextLayout CreateTextLayout(dmRender::HFontMap font_map, const char* text, const TextLayoutSettings& settings)
{
    dmArray<uint32_t> codepoints;
    TextToCodePoints(text, codepoints);

    TextLayoutSettings layout_settings = settings;
    HTextLayout layout = 0;
    TextResult r = TextLayoutCreate(dmRender::GetFontCollection(font_map), codepoints.Begin(), codepoints.Size(), &layout_settings, &layout);
    EXPECT_EQ(TEXT_RESULT_OK, r);
    EXPECT_NE((HTextLayout)0, layout);
    return layout;
}

static uint32_t QueueTextAndCopyVertices(dmRender::HRenderContext render_context, dmRender::HFontMap font_map, const dmRender::DrawTextParams& params, dmArray<uint8_t>& out_vertices, HTextLayout* out_layout, float* out_radius_sq)
{
    dmRender::RenderListBegin(render_context);
    dmRender::DrawText(render_context, font_map, 0, 0, params);

    dmRender::TextContext& text_context = render_context->m_TextContext;
    if (out_layout)
    {
        *out_layout = text_context.m_TextEntries.Size() > 0 ? text_context.m_TextEntries[0].m_TextLayout : 0;
    }
    if (out_radius_sq)
    {
        *out_radius_sq = text_context.m_TextEntries.Size() > 0 ? text_context.m_TextEntries[0].m_FrustumCullingRadiusSq : 0.0f;
    }

    dmRender::FlushTexts(render_context, dmRender::RENDER_ORDER_AFTER_WORLD, true);
    dmRender::RenderListEnd(render_context);
    dmRender::DrawRenderList(render_context, 0, 0, 0, dmRender::SORT_BACK_TO_FRONT);

    uint32_t vertex_count = text_context.m_VertexIndex;
    uint32_t byte_count = text_context.m_VertexBytes;

    out_vertices.SetCapacity(byte_count);
    out_vertices.SetSize(byte_count);
    if (byte_count > 0)
    {
        memcpy(out_vertices.Begin(), text_context.m_ClientBuffer, byte_count);
    }

    return vertex_count;
}

class dmRenderTest : public jc_test_base_class
{
protected:
    HWindow                     m_Window;
    dmRender::HRenderContext    m_Context;
    dmGraphics::HContext        m_GraphicsContext;
    dmScript::HContext          m_ScriptContext;
    dmRender::HFontMap          m_SystemFontMap;

    HFont                       m_Font;
    TestGlyphBank*              m_GlyphBank;

    void SetUp() override
    {
        dmGraphics::InstallAdapter();

        WindowCreateParams win_params;
        WindowCreateParamsInitialize(&win_params);
        win_params.m_Width = 20;
        win_params.m_Height = 10;
        win_params.m_ContextAlphabits = 8;

        m_Window = dmPlatform::NewWindow();
        dmPlatform::OpenWindow(m_Window, win_params);

        dmGraphics::ContextParams graphics_context_params = {};
        graphics_context_params.m_Window                  = m_Window;
        graphics_context_params.m_DefaultTextureMinFilter = dmGraphics::TEXTURE_FILTER_DEFAULT;
        graphics_context_params.m_DefaultTextureMagFilter = dmGraphics::TEXTURE_FILTER_DEFAULT;

        m_GraphicsContext = dmGraphics::NewContext(graphics_context_params);
        dmRender::RenderContextParams params;
        dmScript::ContextParams script_context_params = {};
        script_context_params.m_GraphicsContext = m_GraphicsContext;
        m_ScriptContext = dmScript::NewContext(script_context_params);
        params.m_MaxRenderTargets = 1;
        params.m_MaxInstances = 2;
        params.m_ScriptContext = m_ScriptContext;
        params.m_MaxDebugVertexCount = 256;
        params.m_MaxCharacters = 256;
        params.m_MaxBatches = 128;
        m_Context = dmRender::NewRenderContext(m_GraphicsContext, params);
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
        font_map_params.m_OutlineWidth = 4.0f;
        font_map_params.m_FontCollection = font_collection;

        m_SystemFontMap = dmRender::NewFontMap(m_Context, m_GraphicsContext, font_map_params);
    }

    void TearDown() override
    {
        dmRender::DeleteRenderContext(m_Context, 0);
        dmRender::DeleteFontMap(m_SystemFontMap);

        FontDestroy(m_Font);
        DestroyGlyphBank(m_GlyphBank);

        dmGraphics::CloseWindow(m_GraphicsContext);
        dmGraphics::DeleteContext(m_GraphicsContext);
        dmScript::DeleteContext(m_ScriptContext);

        dmPlatform::CloseWindow(m_Window);
        dmPlatform::DeleteWindow(m_Window);
    }
};

// Renderer clients stay inline by default even when threaded execution is compiled in.
TEST_F(dmRenderTest, RenderContextOwnsInlineExecution)
{
    dmRender::HRenderExecution execution = dmRender::GetRenderExecution(m_Context);
    ASSERT_NE((dmRender::HRenderExecution)0, execution);
    ASSERT_EQ(dmRender::EXECUTION_MODE_INLINE, dmRender::GetRenderExecutionMode(execution));
    ASSERT_TRUE(dmRender::IsRenderExecutionOwner(execution, dmRender::EXECUTION_OWNER_GAME));
    ASSERT_TRUE(dmRender::IsRenderExecutionOwner(execution, dmRender::EXECUTION_OWNER_RENDER));
}

// A compiled-in capability alone must not enable an unmigrated renderer without an executor.
TEST(RenderContext, ThreadedExecutionRequiresExecutor)
{
    if (!dmRender::GetExecutionCapabilities(false).m_BuildEnabled)
        return;

    dmRender::RenderContextParams params;
    params.m_UseThread = true;
    ASSERT_EQ((dmRender::HRenderContext)0, dmRender::NewRenderContext(0, params));
}

// Out-of-range project settings fall back to eight bands before creating font maps.
TEST_F(dmRenderTest, VectorFontBandCountValidation)
{
    dmRender::RenderContextParams params;
    ASSERT_EQ(8u, params.m_VectorFontBands);
    params.m_ScriptContext = m_ScriptContext;
    params.m_MaxCharacters = 6;
    params.m_MaxBatches = 1;
    const uint32_t values[] = { 1, 8, 16, 32, 0, 33 };
    const uint32_t expected[] = { 1, 8, 16, 32, 8, 8 };
    for (uint32_t i = 0; i < DM_ARRAY_SIZE(values); ++i)
    {
        dmRender::DeleteRenderContext(m_Context, 0);
        params.m_VectorFontBands = values[i];
        m_Context = dmRender::NewRenderContext(m_GraphicsContext, params);
        ASSERT_NE((dmRender::HRenderContext)0, m_Context);
        EXPECT_EQ(expected[i], m_Context->m_VectorFontBands);
    }
}

// Effects stay immutable within a frame, grow when pinned, and reuse unpinned rows later.
TEST_F(dmRenderTest, FontEffectCachePinsRecordsUntilNextFrame)
{
    FontEffectCache* cache = FontCreateEffectCache(m_GraphicsContext);
    FontColorEffect  effect = {};
    effect.m_StopCount = 1;
    effect.m_Colors[0][3] = 255;
    FontEffectRecord record;
    for (uint32_t i = 1; i < FONT_EFFECT_TEXTURE_HEIGHT; ++i)
    {
        effect.m_Colors[0][0] = (uint8_t)i;
        FontPackEffect(effect, &record);
        ASSERT_EQ(i, FontCacheEffect(cache, record, 7));
    }
    effect.m_Colors[0][0] = 1;
    FontPackEffect(effect, &record);
    ASSERT_EQ(1u, FontCacheEffect(cache, record, 7));
    effect.m_Colors[0][1] = 255;
    FontPackEffect(effect, &record);
    ASSERT_EQ(FONT_EFFECT_TEXTURE_HEIGHT, FontCacheEffect(cache, record, 7));
    ASSERT_EQ(FONT_EFFECT_TEXTURE_HEIGHT, FontCacheEffect(cache, record, 8));
    for (uint32_t i = FONT_EFFECT_TEXTURE_HEIGHT + 1; i < FONT_EFFECT_TEXTURE_HEIGHT * 2; ++i)
    {
        effect.m_Colors[0][0] = (uint8_t)(i - FONT_EFFECT_TEXTURE_HEIGHT + 1);
        FontPackEffect(effect, &record);
        ASSERT_EQ(i, FontCacheEffect(cache, record, 7));
    }
    effect.m_Colors[0][2] = 1;
    FontPackEffect(effect, &record);
    ASSERT_EQ(1u, FontCacheEffect(cache, record, 8));
    const FontEffectRecord replacement = record;
    effect.m_Colors[0][0] = 1;
    effect.m_Colors[0][1] = effect.m_Colors[0][2] = 0;
    FontPackEffect(effect, &record);
    // The evicted content must be inserted again without aliasing its replacement.
    ASSERT_EQ(2u, FontCacheEffect(cache, record, 8));
    ASSERT_EQ(1u, FontCacheEffect(cache, replacement, 8));
    FontUploadEffects(cache);
    ASSERT_EQ(FONT_EFFECT_TEXTURE_WIDTH, dmGraphics::GetTextureWidth(m_GraphicsContext, FontGetEffectTexture(cache)));
    ASSERT_EQ(FONT_EFFECT_TEXTURE_HEIGHT * 2, dmGraphics::GetTextureHeight(m_GraphicsContext, FontGetEffectTexture(cache)));
    FontDeleteEffectCache(cache);
}

TEST_F(dmRenderTest, TestFontMapTextureFiltering)
{
    dmRender::HFontMap bitmap_font_map;
    dmRender::FontMapParams bitmap_font_map_params;
    bitmap_font_map_params.m_CacheWidth = 8;
    bitmap_font_map_params.m_CacheHeight = 8;
    bitmap_font_map_params.m_CacheCellWidth = 8;
    bitmap_font_map_params.m_CacheCellHeight = 8;
    bitmap_font_map_params.m_MaxAscent = 2;
    bitmap_font_map_params.m_MaxDescent = 1;
    bitmap_font_map_params.m_ImageFormat = dmRenderDDF::TYPE_BITMAP;

    bitmap_font_map = dmRender::NewFontMap(m_Context, m_GraphicsContext, bitmap_font_map_params);
    ASSERT_TRUE(VerifyFontMapMinFilter(bitmap_font_map, dmGraphics::TEXTURE_FILTER_LINEAR));
    ASSERT_TRUE(VerifyFontMapMagFilter(bitmap_font_map, dmGraphics::TEXTURE_FILTER_LINEAR));
    dmRender::DeleteFontMap(bitmap_font_map);
}

TEST_F(dmRenderTest, TestGraphicsContext)
{
    ASSERT_NE((void*)0x0, dmRender::GetGraphicsContext(m_Context));
}

TEST_F(dmRenderTest, TestViewProj)
{
    dmVMath::Matrix4 view = dmVMath::Matrix4::rotationX(M_PI);
    view.setTranslation(dmVMath::Vector3(1.0f, 2.0f, 3.0f));
    dmVMath::Matrix4 proj = dmVMath::Matrix4::orthographic(0.0f, WIDTH, 0.0f, HEIGHT, 1.0f, -1.0f);
    dmVMath::Matrix4 viewproj = proj * view;

    dmRender::SetViewMatrix(m_Context, view);
    dmRender::SetProjectionMatrix(m_Context, proj);
    const dmVMath::Matrix4& test = dmRender::GetViewProjectionMatrix(m_Context);

    for (int i = 0; i < 4; ++i)
        for (int j = 0; j < 4; ++j)
            ASSERT_EQ(viewproj.getElem(i, j), test.getElem(i, j));
}

TEST_F(dmRenderTest, TestRenderObjects)
{
    dmRender::RenderObject ro;
    ASSERT_EQ(dmRender::RESULT_OK, AddToRender(m_Context, &ro));
    ASSERT_EQ(dmRender::RESULT_OK, AddToRender(m_Context, &ro));
    ASSERT_NE(dmRender::RESULT_OK, AddToRender(m_Context, &ro));
    ASSERT_EQ(dmRender::RESULT_OK, ClearRenderObjects(m_Context));
    ASSERT_EQ(dmRender::RESULT_OK, AddToRender(m_Context, &ro));
}

TEST_F(dmRenderTest, TestRenderCamera)
{
    dmRender::HRenderCamera camera = dmRender::NewRenderCamera(m_Context);

    dmMessage::URL camera_url = {};
    camera_url.m_Socket   = dmHashString64("socket");
    camera_url.m_Path     = dmHashString64("my_go");
    camera_url.m_Fragment = dmHashString64("camera");

    dmRender::SetRenderCameraURL(m_Context, camera, &camera_url);

    dmRender::RenderCameraData data = {};
    data.m_Viewport               = dmVMath::Vector4(0.0f, 0.0f, WIDTH, HEIGHT);
    data.m_AspectRatio            = WIDTH / HEIGHT;
    data.m_Fov                    = M_PI / 4.0f;
    data.m_NearZ                  = 0.1f;
    data.m_FarZ                   = 1000.0f;
    data.m_OrthographicZoom       = 1.0f;
    data.m_AutoAspectRatio        = true;
    data.m_OrthographicProjection = true;

    dmRender::SetRenderCameraData(m_Context, camera, &data);

    dmRender::RenderCameraData data_other = {};
    dmRender::GetRenderCameraData(m_Context, camera, &data_other);

    ASSERT_VEC4(data.m_Viewport, data_other.m_Viewport);
    ASSERT_NEAR(data.m_AspectRatio, data_other.m_AspectRatio, EPSILON);
    ASSERT_NEAR(data.m_Fov, data_other.m_Fov, EPSILON);
    ASSERT_NEAR(data.m_NearZ, data_other.m_NearZ, EPSILON);
    ASSERT_NEAR(data.m_FarZ, data_other.m_FarZ, EPSILON);
    ASSERT_NEAR(data.m_OrthographicZoom, data_other.m_OrthographicZoom, EPSILON);
    ASSERT_EQ(data.m_AutoAspectRatio, data_other.m_AutoAspectRatio);
    ASSERT_EQ(data.m_OrthographicProjection, data_other.m_OrthographicProjection);

    dmRender::DeleteRenderCamera(m_Context, camera);
}

TEST_F(dmRenderTest, TestRenderCameraEffectiveAspectRatio)
{
    dmRender::HRenderCamera camera = dmRender::NewRenderCamera(m_Context);
    dmRender::RenderCameraData data = {};

    // Test 1: Auto aspect ratio disabled - should return stored aspect ratio
    data.m_AspectRatio        = 19.75f;  // Set specific aspect ratio
    data.m_AutoAspectRatio    = false; // Disable auto mode
    data.m_Fov                = M_PI / 4.0f;
    data.m_NearZ              = 0.1f;
    data.m_FarZ               = 1000.0f;
    data.m_OrthographicZoom   = 1.0f;
    data.m_OrthographicProjection = false;

    dmRender::SetRenderCameraData(m_Context, camera, &data);

    float effective_aspect_ratio = dmRender::GetRenderCameraEffectiveAspectRatio(m_Context, camera);
    ASSERT_NEAR(19.75f, effective_aspect_ratio, EPSILON);

    // Test 2: Auto aspect ratio enabled - should calculate from window dimensions
    data.m_AutoAspectRatio = true; // Enable auto mode
    dmRender::SetRenderCameraData(m_Context, camera, &data);

    effective_aspect_ratio = dmRender::GetRenderCameraEffectiveAspectRatio(m_Context, camera);

    // Window dimensions from SetUp(): width=20, height=10, so expected ratio = 20/10 = 2.0
    float expected_auto_ratio = 20.0f / 10.0f;
    ASSERT_NEAR(expected_auto_ratio, effective_aspect_ratio, EPSILON);

    // Test 3: Change stored aspect ratio with auto mode - should still use calculated ratio
    data.m_AspectRatio = 5.0f; // Different stored value
    dmRender::SetRenderCameraData(m_Context, camera, &data);

    effective_aspect_ratio = dmRender::GetRenderCameraEffectiveAspectRatio(m_Context, camera);
    ASSERT_NEAR(expected_auto_ratio, effective_aspect_ratio, EPSILON); // Should still be 2.0, not 5.0

    // Test 4: Switch back to manual mode - should use stored aspect ratio again
    data.m_AutoAspectRatio = false;
    dmRender::SetRenderCameraData(m_Context, camera, &data);

    effective_aspect_ratio = dmRender::GetRenderCameraEffectiveAspectRatio(m_Context, camera);
    ASSERT_NEAR(5.0f, effective_aspect_ratio, EPSILON); // Should use stored value now

    dmRender::DeleteRenderCamera(m_Context, camera);
}

// Cameras created before the first valid window size use project geometry and defer later projection changes.
TEST_F(dmRenderTest, ZeroSizeInitialRenderCamera)
{
    dmGraphics::TestSetContextSize(m_GraphicsContext, 640, 480);
    dmRender::DeleteRenderContext(m_Context, 0);
    dmPlatform::SetWindowSize(m_Window, 0, 0);
    dmRender::RenderContextParams params;
    params.m_ScriptContext = m_ScriptContext;
    m_Context = dmRender::NewRenderContext(m_GraphicsContext, params);
    for (uint32_t mode = 0; mode < 4; ++mode)
    {
        dmPlatform::SetWindowSize(m_Window, 0, 0);
        dmRender::HRenderCamera camera = dmRender::NewRenderCamera(m_Context);
        dmRender::RenderCameraData data = {};
        data.m_Viewport = Vector4(0.0f, 0.0f, 1.0f, 1.0f);
        data.m_AutoAspectRatio = true;
        data.m_Fov = M_PI / 4.0f;
        data.m_NearZ = 0.1f;
        data.m_FarZ = 100.0f;
        data.m_OrthographicZoom = 1.0f;
        data.m_OrthographicProjection = mode != 0;
        data.m_OrthographicMode = mode == 0 ? dmRender::ORTHO_MODE_FIXED : mode - 1;
        dmRender::SetRenderCameraData(m_Context, camera, &data);
        Point3 position(0.0f, 0.0f, 0.0f);
        Quat rotation = Quat::identity();
        dmRender::UpdateRenderCamera(m_Context, camera, &position, &rotation);
        ASSERT_NEAR(640.0f / 480.0f, dmRender::GetRenderCameraEffectiveAspectRatio(m_Context, camera), EPSILON);
        Matrix4 actual;
        dmRender::GetRenderCameraProjection(m_Context, camera, &actual);
        Matrix4 expected = mode == 0 ? Matrix4::perspective(data.m_Fov, 640.0f / 480.0f, data.m_NearZ, data.m_FarZ) :
                           Matrix4::orthographic(-320.0f, 320.0f, -240.0f, 240.0f, data.m_NearZ, data.m_FarZ);
        for (uint32_t row = 0; row < 4; ++row)
        {
            for (uint32_t col = 0; col < 4; ++col)
            {
                ASSERT_NEAR(expected.getElem(row, col), actual.getElem(row, col), EPSILON);
            }
        }

        Vector3 world, screen;
        ASSERT_EQ(dmRender::RESULT_OK, dmRender::CameraWorldToScreen(m_Context, camera, Vector3(1, 2, -10), &screen));
        ASSERT_EQ(dmRender::RESULT_OK, dmRender::CameraScreenToWorld(m_Context, camera, screen.getX(), screen.getY(), screen.getZ(), &world));
        ASSERT_NEAR(1.0f, world.getX(), 0.0001f);
        ASSERT_NEAR(2.0f, world.getY(), 0.0001f);
        ASSERT_NEAR(-10.0f, world.getZ(), 0.0001f);
        data.m_Fov = M_PI / 3.0f;
        data.m_OrthographicZoom = 2.0f;
        dmRender::SetRenderCameraData(m_Context, camera, &data);
        dmRender::UpdateRenderCamera(m_Context, camera, &position, &rotation);
        dmRender::GetRenderCameraProjection(m_Context, camera, &actual);
        ASSERT_EQ(expected.getElem(1, 1), actual.getElem(1, 1));
        dmPlatform::SetWindowSize(m_Window, 640, 480);
        dmRender::UpdateRenderCamera(m_Context, camera, &position, &rotation);
        dmRender::GetRenderCameraProjection(m_Context, camera, &actual);
        ASSERT_NE(expected.getElem(1, 1), actual.getElem(1, 1));
        dmRender::DeleteRenderCamera(m_Context, camera);
    }
}

// Window history survives camera deletion and resizes without cameras, so cameras created while minimized can convert coordinates.
TEST_F(dmRenderTest, ZeroSizeNewRenderCamera)
{
    const uint32_t sizes[][2] = { { 0, 0 }, { 1024, 0 }, { 0, 576 } };
    for (uint32_t mode = 0; mode < 4; ++mode)
    {
        dmPlatform::SetWindowSize(m_Window, 1024, 576);
        dmRender::SetCameraWindowSize(m_Context, 1024, 576);
        dmRender::RenderCameraData data = {};
        data.m_Viewport = Vector4(0.0f, 0.0f, 1.0f, 1.0f);
        data.m_AutoAspectRatio = true;
        data.m_Fov = M_PI / 4.0f;
        data.m_NearZ = 0.1f;
        data.m_FarZ = 100.0f;
        data.m_OrthographicZoom = 1.0f;
        data.m_OrthographicProjection = mode != 0;
        data.m_OrthographicMode = mode == 0 ? dmRender::ORTHO_MODE_FIXED : mode - 1;
        dmRender::HRenderCamera camera = dmRender::NewRenderCamera(m_Context);
        dmRender::SetRenderCameraData(m_Context, camera, &data);
        Point3 position(0.0f, 0.0f, 0.0f);
        Quat rotation = Quat::identity();
        dmRender::UpdateRenderCamera(m_Context, camera, &position, &rotation);
        Matrix4 expected;
        dmRender::GetRenderCameraProjection(m_Context, camera, &expected);
        Vector3 world(1.0f, 2.0f, -10.0f);
        Vector3 screen;
        ASSERT_EQ(dmRender::RESULT_OK, dmRender::CameraWorldToScreen(m_Context, camera, world, &screen));
        dmRender::DeleteRenderCamera(m_Context, camera);
        for (uint32_t i = 0; i < DM_ARRAY_SIZE(sizes); ++i)
        {
            dmPlatform::SetWindowSize(m_Window, sizes[i][0], sizes[i][1]);
            dmRender::SetCameraWindowSize(m_Context, sizes[i][0], sizes[i][1]);
            camera = dmRender::NewRenderCamera(m_Context);
            dmRender::SetRenderCameraData(m_Context, camera, &data);
            dmRender::UpdateRenderCamera(m_Context, camera, &position, &rotation);
            ASSERT_NEAR(1024.0f / 576.0f, dmRender::GetRenderCameraEffectiveAspectRatio(m_Context, camera), EPSILON);
            Matrix4 actual;
            dmRender::GetRenderCameraProjection(m_Context, camera, &actual);
            for (uint32_t row = 0; row < 4; ++row)
            {
                for (uint32_t col = 0; col < 4; ++col)
                {
                    ASSERT_EQ(expected.getElem(row, col), actual.getElem(row, col));
                }
            }

            Vector3 actual_screen, actual_world;
            ASSERT_EQ(dmRender::RESULT_OK, dmRender::CameraWorldToScreen(m_Context, camera, world, &actual_screen));
            ASSERT_NEAR(screen.getX(), actual_screen.getX(), EPSILON);
            ASSERT_NEAR(screen.getY(), actual_screen.getY(), EPSILON);
            ASSERT_EQ(dmRender::RESULT_OK, dmRender::CameraScreenToWorld(m_Context, camera, actual_screen.getX(), actual_screen.getY(), actual_screen.getZ(), &actual_world));
            ASSERT_NEAR(world.getX(), actual_world.getX(), 0.0001f);
            ASSERT_NEAR(world.getY(), actual_world.getY(), 0.0001f);
            ASSERT_NEAR(world.getZ(), actual_world.getZ(), 0.0001f);
            dmRender::DeleteRenderCamera(m_Context, camera);
        }
    }
}

// Zero-size viewports retain projections and coordinate geometry while transforms and valid-size recovery continue.
TEST_F(dmRenderTest, ZeroSizeRenderCamera)
{
    dmGraphics::TestSetContextSize(m_GraphicsContext, 20, 10);
    const uint32_t sizes[][2] = { { 0, 0 }, { 40, 0 }, { 0, 30 } };
    for (uint32_t mode = 0; mode < 4; ++mode)
    {
        dmPlatform::SetWindowSize(m_Window, 20, 10);
        dmRender::HRenderCamera camera = dmRender::NewRenderCamera(m_Context);
        dmRender::RenderCameraData data = {};
        data.m_Viewport = Vector4(0.0f, 0.0f, 1.0f, 1.0f);
        data.m_AspectRatio = 1.0f;
        data.m_AutoAspectRatio = true;
        data.m_Fov = M_PI / 4.0f;
        data.m_NearZ = 0.1f;
        data.m_FarZ = 100.0f;
        data.m_OrthographicZoom = 1.0f;
        data.m_OrthographicProjection = mode != 0;
        data.m_OrthographicMode = mode == 0 ? dmRender::ORTHO_MODE_FIXED : mode - 1;
        dmRender::SetRenderCameraData(m_Context, camera, &data);
        Point3 position(0.0f, 0.0f, 0.0f);
        Quat rotation = Quat::identity();
        dmRender::UpdateRenderCamera(m_Context, camera, &position, &rotation);
        Matrix4 expected;
        dmRender::GetRenderCameraProjection(m_Context, camera, &expected);
        float auto_zoom = dmRender::GetRenderCameraOrthographicAutoZoom(m_Context, camera);
        Vector3 world(1.0f, 2.0f, -10.0f);
        Vector3 screen;
        ASSERT_EQ(dmRender::RESULT_OK, dmRender::CameraWorldToScreen(m_Context, camera, world, &screen));
        data.m_Fov = M_PI / 3.0f;
        data.m_OrthographicZoom = 2.0f;
        dmRender::SetRenderCameraData(m_Context, camera, &data);

        for (uint32_t i = 0; i < DM_ARRAY_SIZE(sizes); ++i)
        {
            dmPlatform::SetWindowSize(m_Window, sizes[i][0], sizes[i][1]);
            ASSERT_NEAR(2.0f, dmRender::GetRenderCameraEffectiveAspectRatio(m_Context, camera), EPSILON);
            dmRender::UpdateRenderCamera(m_Context, camera, &position, &rotation);
            ASSERT_NEAR(auto_zoom, dmRender::GetRenderCameraOrthographicAutoZoom(m_Context, camera), EPSILON);
            Matrix4 actual;
            dmRender::GetRenderCameraProjection(m_Context, camera, &actual);
            for (uint32_t row = 0; row < 4; ++row)
            {
                for (uint32_t col = 0; col < 4; ++col)
                {
                    ASSERT_NEAR(expected.getElem(row, col), actual.getElem(row, col), EPSILON);
                }
            }

            Vector3 actual_screen, actual_world;
            ASSERT_EQ(dmRender::RESULT_OK, dmRender::CameraWorldToScreen(m_Context, camera, world, &actual_screen));
            ASSERT_NEAR(screen.getX(), actual_screen.getX(), EPSILON);
            ASSERT_NEAR(screen.getY(), actual_screen.getY(), EPSILON);
            ASSERT_EQ(dmRender::RESULT_OK, dmRender::CameraScreenToWorld(m_Context, camera, actual_screen.getX(), actual_screen.getY(), actual_screen.getZ(), &actual_world));
            ASSERT_NEAR(world.getX(), actual_world.getX(), 0.0001f);
            ASSERT_NEAR(world.getY(), actual_world.getY(), 0.0001f);
            ASSERT_NEAR(world.getZ(), actual_world.getZ(), 0.0001f);
        }

        position = Point3(3.0f, 4.0f, 5.0f);
        dmRender::UpdateRenderCamera(m_Context, camera, &position, &rotation);
        Matrix4 view;
        dmRender::GetRenderCameraView(m_Context, camera, &view);
        ASSERT_NEAR(-3.0f, view.getElem(3, 0), EPSILON);
        ASSERT_NEAR(-4.0f, view.getElem(3, 1), EPSILON);
        ASSERT_NEAR(-5.0f, view.getElem(3, 2), EPSILON);
        // Even restoration to identical dimensions must apply projection changes made while invalid.
        dmPlatform::SetWindowSize(m_Window, 20, 10);
        dmRender::UpdateRenderCamera(m_Context, camera, &position, &rotation);
        Matrix4 restored;
        dmRender::GetRenderCameraProjection(m_Context, camera, &restored);
        ASSERT_NE(expected.getElem(1, 1), restored.getElem(1, 1));
        dmPlatform::SetWindowSize(m_Window, 30, 10);
        dmRender::UpdateRenderCamera(m_Context, camera, &position, &rotation);
        ASSERT_NEAR(3.0f, dmRender::GetRenderCameraEffectiveAspectRatio(m_Context, camera), EPSILON);
        dmRender::DeleteRenderCamera(m_Context, camera);
    }
}

// A perspective camera with an explicit aspect ratio can update without depending on the window size.
TEST_F(dmRenderTest, ZeroSizeManualRenderCamera)
{
    dmPlatform::SetWindowSize(m_Window, 0, 0);
    dmRender::HRenderCamera camera = dmRender::NewRenderCamera(m_Context);
    dmRender::RenderCameraData data = {};
    data.m_Viewport = Vector4(0.0f, 0.0f, 1.0f, 1.0f);
    data.m_AspectRatio = 2.0f;
    data.m_Fov = M_PI / 3.0f;
    data.m_NearZ = 0.1f;
    data.m_FarZ = 100.0f;
    dmRender::SetRenderCameraData(m_Context, camera, &data);
    Point3 position(0.0f, 0.0f, 0.0f);
    Quat rotation = Quat::identity();
    dmRender::UpdateRenderCamera(m_Context, camera, &position, &rotation);
    Matrix4 actual;
    dmRender::GetRenderCameraProjection(m_Context, camera, &actual);
    Matrix4 expected = Matrix4::perspective(data.m_Fov, data.m_AspectRatio, data.m_NearZ, data.m_FarZ);
    for (uint32_t row = 0; row < 4; ++row)
    {
        for (uint32_t col = 0; col < 4; ++col)
        {
            ASSERT_NEAR(expected.getElem(row, col), actual.getElem(row, col), EPSILON);
        }
    }

    dmRender::DeleteRenderCamera(m_Context, camera);
}

TEST_F(dmRenderTest, TestRenderCameraOrthographicAutoZoom)
{
    dmRender::HRenderCamera camera = dmRender::NewRenderCamera(m_Context);

    dmGraphics::TestSetContextSize(m_GraphicsContext, 10, 10);

    dmRender::RenderCameraData data = {};
    data.m_Viewport               = dmVMath::Vector4(0.0f, 0.0f, 1.0f, 1.0f);
    data.m_AspectRatio            = 1.0f;
    data.m_Fov                    = M_PI / 4.0f;
    data.m_NearZ                  = 0.1f;
    data.m_FarZ                   = 100.0f;
    data.m_OrthographicZoom       = 3.0f;
    data.m_OrthographicProjection = true;
    data.m_OrthographicMode       = dmRender::ORTHO_MODE_AUTO_COVER;

    dmRender::RenderCameraData invalid_data = data;
    invalid_data.m_OrthographicZoom = 0.0f;
    dmRender::SetRenderCameraData(m_Context, camera, &invalid_data);
    dmRender::RenderCameraData sanitized_data = {};
    dmRender::GetRenderCameraData(m_Context, camera, &sanitized_data);
    ASSERT_NEAR(1.0f, sanitized_data.m_OrthographicZoom, EPSILON);

    invalid_data.m_OrthographicZoom = -1.0f;
    dmRender::SetRenderCameraData(m_Context, camera, &invalid_data);
    dmRender::GetRenderCameraData(m_Context, camera, &sanitized_data);
    ASSERT_NEAR(1.0f, sanitized_data.m_OrthographicZoom, EPSILON);

    dmRender::SetRenderCameraData(m_Context, camera, &data);
    ASSERT_NEAR(1.0f, dmRender::GetRenderCameraOrthographicAutoZoom(m_Context, camera), EPSILON);

    float display_scale = dmGraphics::GetDisplayScaleFactor(m_GraphicsContext);
    if (display_scale <= 0.0f)
    {
        display_scale = 1.0f;
    }
    float width         = (float) dmGraphics::GetWindowWidth(m_GraphicsContext);
    float height        = (float) dmGraphics::GetWindowHeight(m_GraphicsContext);
    float proj_width    = (float) dmGraphics::GetWidth(m_GraphicsContext);
    float proj_height   = (float) dmGraphics::GetHeight(m_GraphicsContext);
    float zx            = width / (display_scale * proj_width);
    float zy            = height / (display_scale * proj_height);
    float auto_cover    = zx > zy ? zx : zy;
    float auto_fit      = zx < zy ? zx : zy;

    dmVMath::Point3 position(0.0f, 0.0f, 0.0f);
    dmVMath::Quat rotation(0.0f, 0.0f, 0.0f, 1.0f);
    dmRender::UpdateRenderCamera(m_Context, camera, &position, &rotation);
    ASSERT_NEAR(auto_cover, dmRender::GetRenderCameraOrthographicAutoZoom(m_Context, camera), EPSILON);

    dmVMath::Matrix4 projection;
    dmRender::GetRenderCameraProjection(m_Context, camera, &projection);

    float effective_zoom = auto_cover * data.m_OrthographicZoom;
    float zoomed_width   = width / display_scale / effective_zoom;
    float zoomed_height  = height / display_scale / effective_zoom;
    dmVMath::Matrix4 expected_projection = dmVMath::Matrix4::orthographic(
        -zoomed_width / 2.0f, zoomed_width / 2.0f,
        -zoomed_height / 2.0f, zoomed_height / 2.0f,
        data.m_NearZ, data.m_FarZ);

    for (int row = 0; row < 4; ++row)
    {
        for (int col = 0; col < 4; ++col)
        {
            ASSERT_NEAR(expected_projection.getElem(row, col), projection.getElem(row, col), EPSILON);
        }
    }

    data.m_OrthographicMode = dmRender::ORTHO_MODE_AUTO_FIT;
    dmRender::SetRenderCameraData(m_Context, camera, &data);
    dmRender::UpdateRenderCamera(m_Context, camera, &position, &rotation);
    ASSERT_NEAR(auto_fit, dmRender::GetRenderCameraOrthographicAutoZoom(m_Context, camera), EPSILON);

    data.m_OrthographicMode = dmRender::ORTHO_MODE_FIXED;
    dmRender::SetRenderCameraData(m_Context, camera, &data);
    dmRender::UpdateRenderCamera(m_Context, camera, &position, &rotation);
    ASSERT_NEAR(1.0f, dmRender::GetRenderCameraOrthographicAutoZoom(m_Context, camera), EPSILON);

    dmRender::DeleteRenderCamera(m_Context, camera);
}

TEST_F(dmRenderTest, TestSquare2d)
{
    Square2d(m_Context, 10.0f, 20.0f, 30.0f, 40.0f, Vector4(0.1f, 0.2f, 0.3f, 0.4f));
}

TEST_F(dmRenderTest, TestLine2d)
{
    Line2D(m_Context, 10.0f, 20.0f, 30.0f, 40.0f, Vector4(0.1f, 0.2f, 0.3f, 0.4f), Vector4(0.1f, 0.2f, 0.3f, 0.4f));
}

TEST_F(dmRenderTest, TestLine3d)
{
    Line3D(m_Context, Point3(10.0f, 20.0f, 30.0f), Point3(10.0f, 20.0f, 30.0f), Vector4(0.1f, 0.2f, 0.3f, 0.4f), Vector4(0.1f, 0.2f, 0.3f, 0.4f));
}

struct TestDrawDispatchCtx
{
    int m_BeginCalls;
    int m_BatchCalls;
    int m_EndCalls;
    int m_EntriesRendered;
    int m_Order;
    float m_Z;
    int m_DrawnBefore;
    int m_DrawnWorld;
    int m_DrawnAfter;
};

static void TestDrawDispatch(dmRender::RenderListDispatchParams const & params)
{
    TestDrawDispatchCtx *ctx = (TestDrawDispatchCtx*) params.m_UserData;
    uint32_t* i;

    switch (params.m_Operation)
    {
        case dmRender::RENDER_LIST_OPERATION_BEGIN:
            ASSERT_EQ(ctx->m_BatchCalls, 0);
            ASSERT_EQ(ctx->m_EndCalls, 0);
            ctx->m_BeginCalls++;
            break;
        case dmRender::RENDER_LIST_OPERATION_BATCH:
            ASSERT_EQ(ctx->m_BeginCalls, 1);
            ASSERT_EQ(ctx->m_EndCalls, 0);
            ctx->m_BatchCalls++;
            for (i=params.m_Begin;i!=params.m_End;i++)
            {
                if (params.m_Buf[*i].m_MajorOrder != dmRender::RENDER_ORDER_WORLD)
                {
                    // verify strictly increasing order
                    ASSERT_GT(params.m_Buf[*i].m_Order, ctx->m_Order);
                    ctx->m_Order = params.m_Buf[*i].m_Order;
                }
                else
                {
                    // verify strictly increasing z for world entries.
                    ASSERT_GT(params.m_Buf[*i].m_WorldPosition.getZ(), ctx->m_Z);
                    ctx->m_Z = params.m_Buf[*i].m_WorldPosition.getZ();
                    // reset order for the _AFTER_WORLD batch
                    ctx->m_Order = 0;
                }

                ctx->m_EntriesRendered++;

                // verify sequence of things.
                switch (params.m_Buf[*i].m_MajorOrder)
                {
                    case dmRender::RENDER_ORDER_BEFORE_WORLD:
                        ctx->m_DrawnBefore = 1;
                        ASSERT_EQ(ctx->m_DrawnWorld, 0);
                        ASSERT_EQ(ctx->m_DrawnAfter, 0);
                        break;
                    case dmRender::RENDER_ORDER_WORLD:
                        ctx->m_DrawnWorld = 1;
                        ASSERT_EQ(ctx->m_DrawnBefore, 1);
                        ASSERT_EQ(ctx->m_DrawnAfter, 0);
                        break;
                    case dmRender::RENDER_ORDER_AFTER_WORLD:
                        ctx->m_DrawnAfter = 1;
                        ASSERT_EQ(ctx->m_DrawnBefore, 1);
                        ASSERT_EQ(ctx->m_DrawnWorld, 1);
                        break;
                }
            }
            break;
        default:
            ASSERT_EQ(params.m_Operation, dmRender::RENDER_LIST_OPERATION_END);
            ASSERT_EQ(ctx->m_BeginCalls, 1);
            ASSERT_EQ(ctx->m_EndCalls, 0);
            ctx->m_EndCalls++;
            break;
    }
}

TEST_F(dmRenderTest, TestRenderListDraw)
{
    TestDrawDispatchCtx ctx;
    memset(&ctx, 0x00, sizeof(TestDrawDispatchCtx));

    dmVMath::Matrix4 view = dmVMath::Matrix4::identity();
    dmVMath::Matrix4 proj = dmVMath::Matrix4::orthographic(0.0f, WIDTH, 0.0f, HEIGHT, 0.1f, 1.0f);
    dmRender::SetViewMatrix(m_Context, view);
    dmRender::SetProjectionMatrix(m_Context, proj);

    dmRender::RenderListBegin(m_Context);

    uint8_t dispatch = dmRender::RenderListMakeDispatch(m_Context, TestDrawDispatch, 0, &ctx);

    const uint32_t n = 32;

    const uint32_t orders[n] = {
        99999,99998,99997,57734,75542,86333,64399,20415,15939,58565,34577,9813,3428,5503,49328,
        25189,24801,18298,83657,55459,27204,69430,72376,37545,43725,54023,68259,85984,6852,34106,
        37169,55555,
    };

    const dmRender::RenderOrder majors[3] = {
        dmRender::RENDER_ORDER_BEFORE_WORLD,
        dmRender::RENDER_ORDER_WORLD,
        dmRender::RENDER_ORDER_AFTER_WORLD
    };

    dmRender::RenderListEntry* out = dmRender::RenderListAlloc(m_Context, n);

    for (uint32_t i=0;i!=n;i++)
    {
        dmRender::RenderListEntry & entry = out[i];
        entry.m_WorldPosition = Point3(0,0,orders[i]);
        entry.m_MajorOrder = majors[i % 3];
        entry.m_MinorOrder = 0;
        entry.m_TagListKey = 0;
        entry.m_Order = orders[i];
        entry.m_BatchKey = i & 3; // no particular system
        entry.m_Dispatch = dispatch;
        entry.m_UserData = 0;
    }

    dmRender::RenderListSubmit(m_Context, out, out + n);
    dmRender::RenderListEnd(m_Context);

    dmRender::DrawRenderList(m_Context, 0, 0, 0, dmRender::SORT_BACK_TO_FRONT);

    ASSERT_EQ(ctx.m_BeginCalls, 1);
    ASSERT_GT(ctx.m_BatchCalls, 1);
    ASSERT_EQ(ctx.m_EntriesRendered, n);
    ASSERT_EQ(ctx.m_EndCalls, 1);
    ASSERT_EQ(ctx.m_Order, orders[2]); // highest after world entry
    ASSERT_EQ(ctx.m_Z, orders[1]);
}

struct TestDrawStateDispatchCtx
{
    dmRender::HRenderContext       m_Context;
    dmRender::HMaterial            m_Material;
    dmRender::RenderObject         m_RenderObjects[2];
    dmGraphics::HVertexDeclaration m_VertexDeclaration;
    dmGraphics::HVertexBuffer      m_VertexBuffer;
};

static void TestDrawStateDispatch(dmRender::RenderListDispatchParams const & params)
{
    if (params.m_Operation == dmRender::RENDER_LIST_OPERATION_BATCH)
    {
        TestDrawStateDispatchCtx* user_ctx = (TestDrawStateDispatchCtx*) params.m_UserData;
        dmRender::RenderObject* ro_0       = &user_ctx->m_RenderObjects[0];

        ro_0->Init();
        ro_0->m_Material = user_ctx->m_Material;
        ro_0->m_VertexCount = 1;
        ro_0->m_VertexDeclaration = user_ctx->m_VertexDeclaration;
        ro_0->m_VertexBuffer      = user_ctx->m_VertexBuffer;

        // Override blending factors
        ro_0->m_SetBlendFactors        = true;
        ro_0->m_SourceBlendFactor      = dmGraphics::BLEND_FACTOR_ONE;
        ro_0->m_DestinationBlendFactor = dmGraphics::BLEND_FACTOR_ONE_MINUS_CONSTANT_ALPHA;

        // Override face winding
        ro_0->m_SetFaceWinding = true;
        ro_0->m_FaceWinding    = dmGraphics::FACE_WINDING_CW;

        ro_0->m_SetStencilTest                      = true;
        ro_0->m_StencilTestParams.m_Front.m_Func    = dmGraphics::COMPARE_FUNC_EQUAL;
        ro_0->m_StencilTestParams.m_Ref             = 16; // expected: 0xff after render
        ro_0->m_StencilTestParams.m_RefMask         = 22; // expected: 0x0f after render
        ro_0->m_StencilTestParams.m_ColorBufferMask = dmGraphics::DM_GRAPHICS_STATE_WRITE_R | dmGraphics::DM_GRAPHICS_STATE_WRITE_A;
        ro_0->m_StencilTestParams.m_BufferMask      = 1;

        dmRender::RenderObject* ro_1 = &user_ctx->m_RenderObjects[1];
        ro_1->Init();
        ro_1->m_Material          = user_ctx->m_Material;
        ro_1->m_VertexCount       = 1;
        ro_1->m_VertexDeclaration = user_ctx->m_VertexDeclaration;
        ro_1->m_VertexBuffer      = user_ctx->m_VertexBuffer;

        ro_1->m_SetStencilTest                         = true;
        ro_1->m_StencilTestParams.m_SeparateFaceStates = 1;

        // Set some non-specific state values
        ro_1->m_StencilTestParams.m_Front.m_Func     = dmGraphics::COMPARE_FUNC_NOTEQUAL;
        ro_1->m_StencilTestParams.m_Front.m_OpSFail  = dmGraphics::STENCIL_OP_INCR_WRAP;
        ro_1->m_StencilTestParams.m_Front.m_OpDPFail = dmGraphics::STENCIL_OP_DECR;
        ro_1->m_StencilTestParams.m_Front.m_OpDPPass = dmGraphics::STENCIL_OP_DECR_WRAP;

        ro_1->m_StencilTestParams.m_Back.m_Func     = dmGraphics::COMPARE_FUNC_GEQUAL;
        ro_1->m_StencilTestParams.m_Back.m_OpSFail  = dmGraphics::STENCIL_OP_REPLACE;
        ro_1->m_StencilTestParams.m_Back.m_OpDPFail = dmGraphics::STENCIL_OP_INVERT;
        ro_1->m_StencilTestParams.m_Back.m_OpDPPass = dmGraphics::STENCIL_OP_INCR_WRAP;

        ro_1->m_StencilTestParams.m_Ref     = 127; // expected: 0xff after render
        ro_1->m_StencilTestParams.m_RefMask = 11; // expected: 0x0f after render

        AddToRender(user_ctx->m_Context, ro_0);
        AddToRender(user_ctx->m_Context, ro_1);
    }
}

TEST_F(dmRenderTest, TestRenderListDrawState)
{
    dmRender::RenderListBegin(m_Context);

    dmGraphics::ShaderDescBuilder shader_desc_builder;
    shader_desc_builder.AddShader(dmGraphics::ShaderDesc::SHADER_TYPE_VERTEX, dmGraphics::ShaderDesc::LANGUAGE_GLSL_SM330, "foo", 3);
    shader_desc_builder.AddShader(dmGraphics::ShaderDesc::SHADER_TYPE_FRAGMENT, dmGraphics::ShaderDesc::LANGUAGE_GLSL_SM330, "foo", 3);

    dmGraphics::HProgram program = dmGraphics::NewProgram(m_GraphicsContext, shader_desc_builder.Get(), 0, 0);
    dmRender::HMaterial material = dmRender::NewMaterial(m_Context, program);
    dmhash_t tag = dmHashString64("tag");
    dmRender::SetMaterialTags(material, 1, &tag);

    dmGraphics::HVertexDeclaration vx_decl = dmGraphics::NewVertexDeclaration(m_GraphicsContext, 0, 0);
    dmGraphics::HVertexBuffer vx_buffer = dmGraphics::NewVertexBuffer(m_GraphicsContext, 0, 0, dmGraphics::BUFFER_USAGE_STATIC_DRAW);

    TestDrawStateDispatchCtx user_ctx;
    user_ctx.m_Context           = m_Context;
    user_ctx.m_Material          = material;
    user_ctx.m_VertexDeclaration = vx_decl;
    user_ctx.m_VertexBuffer      = vx_buffer;

    uint8_t dispatch = dmRender::RenderListMakeDispatch(m_Context, TestDrawStateDispatch, 0, &user_ctx);

    dmRender::RenderListEntry* out = dmRender::RenderListAlloc(m_Context, 1);

    dmRender::RenderListEntry & entry = out[0];
    entry.m_WorldPosition             = Point3(0,0,0);
    entry.m_MajorOrder                = 0;
    entry.m_MinorOrder                = 0;
    entry.m_TagListKey                = 0;
    entry.m_Order                     = 1;
    entry.m_BatchKey                  = 0;
    entry.m_Dispatch                  = dispatch;
    entry.m_UserData                  = 0;

    dmGraphics::EnableState(m_GraphicsContext, dmGraphics::STATE_BLEND);
    dmGraphics::EnableState(m_GraphicsContext, dmGraphics::STATE_STENCIL_TEST);

    dmGraphics::SetBlendFunc(m_GraphicsContext, dmGraphics::BLEND_FACTOR_ZERO, dmGraphics::BLEND_FACTOR_ZERO);
    dmGraphics::SetStencilFunc(m_GraphicsContext, dmGraphics::COMPARE_FUNC_NEVER, 0xff, 0xf);
    dmGraphics::SetFaceWinding(m_GraphicsContext, dmGraphics::FACE_WINDING_CCW);
    dmGraphics::SetStencilOp(m_GraphicsContext, dmGraphics::STENCIL_OP_ZERO, dmGraphics::STENCIL_OP_ZERO, dmGraphics::STENCIL_OP_ZERO);

    dmGraphics::SetColorMask(m_GraphicsContext, 0, 0, 0, 0);
    dmGraphics::SetStencilMask(m_GraphicsContext, 0);

    dmGraphics::PipelineState ps_before = dmGraphics::GetPipelineState(m_GraphicsContext);

    dmRender::RenderListSubmit(m_Context, out, out + 1);
    dmRender::RenderListEnd(m_Context);
    dmRender::DrawRenderList(m_Context, 0, 0, 0, dmRender::SORT_BACK_TO_FRONT);

    dmGraphics::PipelineState ps_after = dmGraphics::GetPipelineState(m_GraphicsContext);

    ASSERT_EQ(0, memcmp(&ps_before, &ps_after, sizeof(dmGraphics::PipelineState)));

    dmRender::DeleteMaterial(m_Context, material);
    dmGraphics::DeleteProgram(m_GraphicsContext, program);

    dmGraphics::DeleteVertexBuffer(vx_buffer);
    printf("DeleteVertexDeclaration; %p\n", vx_decl);

    dmGraphics::DeleteVertexDeclaration(vx_decl);
}

struct TestEnableTextureByHashDispatchCtx
{
    dmRender::HRenderContext        m_Context;
    dmRender::RenderObject          m_RenderObject;
    dmGraphics::HTexture*           m_Textures;

    dmRender::HMaterial             m_Material;
    dmGraphics::HVertexDeclaration  m_VertexDeclaration;
    dmGraphics::HVertexBuffer       m_VertexBuffer;
};

static void TestEnableTextureByHashDispatch(dmRender::RenderListDispatchParams const & params)
{
    if (params.m_Operation == dmRender::RENDER_LIST_OPERATION_BATCH)
    {
        TestEnableTextureByHashDispatchCtx* user_ctx = (TestEnableTextureByHashDispatchCtx*) params.m_UserData;
        dmRender::RenderObject* ro_0                 = &user_ctx->m_RenderObject;

        ro_0->m_Material          = user_ctx->m_Material;
        ro_0->m_VertexCount       = 1;
        ro_0->m_VertexDeclaration = user_ctx->m_VertexDeclaration;
        ro_0->m_VertexBuffer      = user_ctx->m_VertexBuffer;
        memcpy(ro_0->m_Textures, user_ctx->m_Textures, sizeof(ro_0->m_Textures));

        AddToRender(user_ctx->m_Context, ro_0);
    }
}

static dmGraphics::HTexture MakeDummyTexture(dmGraphics::HContext context, uint32_t depth = 1)
{
    dmGraphics::TextureCreationParams creation_params;
    creation_params.m_Type           = depth > 1 ? dmGraphics::TEXTURE_TYPE_2D_ARRAY : dmGraphics::TEXTURE_TYPE_2D;
    creation_params.m_Width          = 2;
    creation_params.m_Height         = 2;
    creation_params.m_OriginalWidth  = 2;
    creation_params.m_OriginalHeight = 2;
    creation_params.m_Depth          = depth;

    uint8_t tex_data[2 * 2];
    dmGraphics::TextureParams params;
    params.m_DataSize  = sizeof(tex_data);
    params.m_Data      = tex_data;
    params.m_Width     = creation_params.m_Width;
    params.m_Height    = creation_params.m_Height;
    params.m_Format    = dmGraphics::TEXTURE_FORMAT_LUMINANCE;
    params.m_MinFilter = dmGraphics::TEXTURE_FILTER_DEFAULT;
    params.m_MagFilter = dmGraphics::TEXTURE_FILTER_DEFAULT;

    dmGraphics::HTexture texture = dmGraphics::NewTexture(context, creation_params);
    dmGraphics::SetTexture(context, texture, params);
    return texture;
}

static inline int CountSamplersInTextureBindTable(dmRender::HRenderContext context, dmhash_t sampler_name)
{
    int c = 0;
    for (int i = 0; i < context->m_TextureBindTable.Size(); ++i)
    {
        if (context->m_TextureBindTable[i].m_Samplerhash == sampler_name)
        {
            c++;
        }
    }
    return c;
}

TEST_F(dmRenderTest, TestEnableTextureByHash)
{
    const char* shader_src = "uniform lowp sampler2D texture_sampler_1;\n"
                             "uniform lowp sampler2D texture_sampler_2;\n"
                             "uniform lowp sampler2DArray texture_sampler_3;\n"
                             "uniform lowp sampler2D texture_sampler_4;\n";

    dmGraphics::ShaderDescBuilder shader_desc_builder;
    shader_desc_builder.AddShader(dmGraphics::ShaderDesc::SHADER_TYPE_VERTEX, dmGraphics::ShaderDesc::LANGUAGE_GLSL_SM330, "foo", 3);
    shader_desc_builder.AddShader(dmGraphics::ShaderDesc::SHADER_TYPE_FRAGMENT, dmGraphics::ShaderDesc::LANGUAGE_GLSL_SM330, shader_src, strlen(shader_src));

    shader_desc_builder.AddTexture("texture_sampler_1", 0, dmGraphics::ShaderDesc::SHADER_TYPE_SAMPLER2D);
    shader_desc_builder.AddTexture("texture_sampler_2", 1, dmGraphics::ShaderDesc::SHADER_TYPE_SAMPLER2D);
    shader_desc_builder.AddTexture("texture_sampler_3", 2, dmGraphics::ShaderDesc::SHADER_TYPE_SAMPLER2D_ARRAY);
    shader_desc_builder.AddTexture("texture_sampler_4", 3, dmGraphics::ShaderDesc::SHADER_TYPE_SAMPLER2D);

    dmGraphics::HProgram program = dmGraphics::NewProgram(m_GraphicsContext, shader_desc_builder.Get(), 0, 0);

    dmRender::HMaterial material    = dmRender::NewMaterial(m_Context, program);
    dmhash_t texture_sampler_1_hash = dmHashString64("texture_sampler_1");
    dmhash_t texture_sampler_2_hash = dmHashString64("texture_sampler_2");
    dmhash_t texture_sampler_3_hash = dmHashString64("texture_sampler_3");
    dmhash_t texture_sampler_4_hash = dmHashString64("texture_sampler_4");

    SetMaterialSampler(material, texture_sampler_1_hash, 0, dmGraphics::TEXTURE_WRAP_REPEAT, dmGraphics::TEXTURE_WRAP_REPEAT, dmGraphics::TEXTURE_FILTER_LINEAR, dmGraphics::TEXTURE_FILTER_LINEAR, 1.0f);
    SetMaterialSampler(material, texture_sampler_2_hash, 1, dmGraphics::TEXTURE_WRAP_REPEAT, dmGraphics::TEXTURE_WRAP_REPEAT, dmGraphics::TEXTURE_FILTER_LINEAR, dmGraphics::TEXTURE_FILTER_LINEAR, 1.0f);
    SetMaterialSampler(material, texture_sampler_3_hash, 2, dmGraphics::TEXTURE_WRAP_REPEAT, dmGraphics::TEXTURE_WRAP_REPEAT, dmGraphics::TEXTURE_FILTER_LINEAR, dmGraphics::TEXTURE_FILTER_LINEAR, 1.0f);
    SetMaterialSampler(material, texture_sampler_4_hash, 3, dmGraphics::TEXTURE_WRAP_REPEAT, dmGraphics::TEXTURE_WRAP_REPEAT, dmGraphics::TEXTURE_FILTER_LINEAR, dmGraphics::TEXTURE_FILTER_LINEAR, 1.0f);

    dmhash_t tag = dmHashString64("tag");
    dmRender::SetMaterialTags(material, 1, &tag);

    dmGraphics::HVertexDeclaration vx_decl = dmGraphics::NewVertexDeclaration(m_GraphicsContext, 0, 0);
    dmGraphics::HVertexBuffer vx_buffer = dmGraphics::NewVertexBuffer(m_GraphicsContext, 0, 0, dmGraphics::BUFFER_USAGE_STATIC_DRAW);

    dmGraphics::HTexture textures[dmRender::RenderObject::MAX_TEXTURE_COUNT] = {};

    for (int i = 0; i < dmRender::RenderObject::MAX_TEXTURE_COUNT; ++i)
    {
        textures[i] = MakeDummyTexture(m_GraphicsContext);
    }

    TestEnableTextureByHashDispatchCtx user_ctx;
    user_ctx.m_Context           = m_Context;
    user_ctx.m_Material          = material;
    user_ctx.m_VertexDeclaration = vx_decl;
    user_ctx.m_VertexBuffer      = vx_buffer;
    user_ctx.m_Textures          = textures;

    dmRender::RenderListBegin(m_Context);

    uint8_t dispatch = dmRender::RenderListMakeDispatch(m_Context, TestEnableTextureByHashDispatch, 0, &user_ctx);
    dmRender::RenderListEntry* out = dmRender::RenderListAlloc(m_Context, 1);

    dmRender::RenderListEntry & entry = out[0];
    entry.m_WorldPosition             = Point3(0,0,0);
    entry.m_MajorOrder                = 0;
    entry.m_MinorOrder                = 0;
    entry.m_TagListKey                = 0;
    entry.m_Order                     = 1;
    entry.m_BatchKey                  = 0;
    entry.m_Dispatch                  = dispatch;
    entry.m_UserData                  = 0;

    // Turn off all context features (mostly for testing array textutes here)
    dmGraphics::TestSetContextFeatures(m_GraphicsContext, 0);

    dmGraphics::HTexture test_texture_0     = MakeDummyTexture(m_GraphicsContext);
    dmGraphics::HTexture test_texture_1     = MakeDummyTexture(m_GraphicsContext);
    dmGraphics::HTexture test_texture_array = MakeDummyTexture(m_GraphicsContext, 4);

    SetTextureBindingByUnit(m_Context, 0, test_texture_0);
    SetTextureBindingByHash(m_Context, texture_sampler_1_hash, test_texture_1);

    dmRender::RenderListSubmit(m_Context, out, out + 1);
    dmRender::RenderListEnd(m_Context);

    dmRender::DrawRenderList(m_Context, 0, 0, 0, dmRender::SORT_BACK_TO_FRONT);

    // we bind test_texture_0 to unit 0, but that binding will be overwritten by the name hash binding
    // since the "texture_sampler_1" sampler is bound to unit 0
    dmGraphics::HTexture tex0_ptr = test_texture_0;
    ASSERT_EQ(m_Context->m_TextureBindTable[0].m_Texture, test_texture_0);
    ASSERT_EQ(-1, dmGraphics::TestGetTextureLastBoundUnit(m_GraphicsContext, tex0_ptr, 0));

    // test_texture_1 is bound by hash to unit 0 ("texture_sampler_1")
    dmGraphics::HTexture tex1_ptr = test_texture_1;
    ASSERT_EQ(m_Context->m_TextureBindTable[1].m_Texture, test_texture_1);
    ASSERT_EQ(0, dmGraphics::TestGetTextureLastBoundUnit(m_GraphicsContext, tex1_ptr, 0));

    // we should allow binding the same texture to multiple logical units
    SetTextureBindingByHash(m_Context, texture_sampler_2_hash, test_texture_1);
    dmRender::DrawRenderList(m_Context, 0, 0, 0, dmRender::SORT_BACK_TO_FRONT);

    ASSERT_EQ(m_Context->m_TextureBindTable[1].m_Texture, test_texture_1);
    ASSERT_EQ(m_Context->m_TextureBindTable[2].m_Texture, test_texture_1);

    // The last bound texture should be unit 1, since we bind it to the second sampler (and not the first)
    ASSERT_EQ(1, dmGraphics::TestGetTextureLastBoundUnit(m_GraphicsContext, tex1_ptr, 0));

    // Bind an array texture with 4 sub-ids
    SetTextureBindingByHash(m_Context, texture_sampler_3_hash, test_texture_array);

    // Bind another texture after, to make sure we can bind something after an array and all the unit offsets should be valid
    SetTextureBindingByHash(m_Context, texture_sampler_4_hash, test_texture_0);

    dmRender::DrawRenderList(m_Context, 0, 0, 0, dmRender::SORT_BACK_TO_FRONT);

    dmGraphics::HTexture tex_array = test_texture_array;
    ASSERT_EQ(m_Context->m_TextureBindTable[3].m_Texture, test_texture_array);
    ASSERT_EQ(2, dmGraphics::TestGetTextureLastBoundUnit(m_GraphicsContext, tex_array, 0));
    ASSERT_EQ(3, dmGraphics::TestGetTextureLastBoundUnit(m_GraphicsContext, tex_array, 1));
    ASSERT_EQ(4, dmGraphics::TestGetTextureLastBoundUnit(m_GraphicsContext, tex_array, 2));
    ASSERT_EQ(5, dmGraphics::TestGetTextureLastBoundUnit(m_GraphicsContext, tex_array, 3));

    ASSERT_EQ(m_Context->m_TextureBindTable[0].m_Texture, test_texture_0);
    ASSERT_EQ(m_Context->m_TextureBindTable[4].m_Texture, test_texture_0);
    ASSERT_EQ(6, dmGraphics::TestGetTextureLastBoundUnit(m_GraphicsContext, tex0_ptr, 0));

    // Unbind everything
    for (int i = 0; i < dmRender::RenderObject::MAX_TEXTURE_COUNT; ++i)
    {
        SetTextureBindingByUnit(m_Context, i, 0);
    }

    // Drawing should trim the texture bind table based on where the last valid texture was found
    // which will set the table to zero in this case
    dmRender::DrawRenderList(m_Context, 0, 0, 0, dmRender::SORT_BACK_TO_FRONT);
    ASSERT_EQ(0, m_Context->m_TextureBindTable.Size());

    // table is [t0, 0, 0, t0];
    SetTextureBindingByUnit(m_Context, 0, test_texture_0);
    SetTextureBindingByUnit(m_Context, 3, test_texture_0);
    ASSERT_EQ(4, m_Context->m_TextureBindTable.Size());
    ASSERT_EQ(test_texture_0, m_Context->m_TextureBindTable[0].m_Texture);
    ASSERT_EQ(test_texture_0, m_Context->m_TextureBindTable[3].m_Texture);
    // Unbind [t0, 0, 0, 0]
    SetTextureBindingByUnit(m_Context, 3, 0);

    // Draw should trim the array to [t0]
    dmRender::DrawRenderList(m_Context, 0, 0, 0, dmRender::SORT_BACK_TO_FRONT);
    ASSERT_EQ(1, m_Context->m_TextureBindTable.Size());
    ASSERT_EQ(test_texture_0, m_Context->m_TextureBindTable[0].m_Texture);

    // Reset bind table
    m_Context->m_TextureBindTable.SetSize(0);

    // Test binding and unbinding in different order, each sampler can only have one entry in the list
    SetTextureBindingByHash(m_Context, texture_sampler_1_hash, textures[0]);
    SetTextureBindingByHash(m_Context, texture_sampler_2_hash, textures[0]);

    ASSERT_EQ(1, CountSamplersInTextureBindTable(m_Context, texture_sampler_1_hash));
    ASSERT_EQ(1, CountSamplersInTextureBindTable(m_Context, texture_sampler_2_hash));

    // Unbinding the first sampler will clear up one slot
    SetTextureBindingByHash(m_Context, texture_sampler_1_hash, 0);
    SetTextureBindingByHash(m_Context, texture_sampler_2_hash, textures[1]);

    // The second sampler should just be present once in the table
    ASSERT_EQ(0, CountSamplersInTextureBindTable(m_Context, texture_sampler_1_hash));
    ASSERT_EQ(1, CountSamplersInTextureBindTable(m_Context, texture_sampler_2_hash));

    dmGraphics::DeleteTexture(m_GraphicsContext, test_texture_0);
    dmGraphics::DeleteTexture(m_GraphicsContext, test_texture_1);
    dmGraphics::DeleteTexture(m_GraphicsContext, test_texture_array);

    for (int i = 0; i < dmRender::RenderObject::MAX_TEXTURE_COUNT; ++i)
    {
        dmGraphics::DeleteTexture(m_GraphicsContext, textures[i]);
    }

    dmGraphics::DeleteTexture(m_GraphicsContext, test_texture_0);

    dmGraphics::DeleteProgram(m_GraphicsContext, program);
    dmRender::DeleteMaterial(m_Context, material);

    dmGraphics::DeleteVertexBuffer(vx_buffer);
    dmGraphics::DeleteVertexDeclaration(vx_decl);
}

static const char* SPARSE_TEXTURE_SAMPLERS[] = {
    "texture_sampler_0", "texture_sampler_1", "texture_sampler_2",
    "texture_sampler_3", "texture_sampler_4", "scene_ao_texture"
};

static dmGraphics::HProgram MakeSparseTextureProgram(dmGraphics::HContext context, bool compute)
{
    const char* shader_src = "uniform sampler2D texture_sampler_0;\n"
                             "uniform sampler2D texture_sampler_1;\n"
                             "uniform sampler2D texture_sampler_2;\n"
                             "uniform sampler2D texture_sampler_3;\n"
                             "uniform sampler2D texture_sampler_4;\n"
                             "uniform sampler2D scene_ao_texture;\n";
    dmGraphics::ShaderDescBuilder builder;
    if (compute)
    {
        builder.AddShader(dmGraphics::ShaderDesc::SHADER_TYPE_COMPUTE, dmGraphics::ShaderDesc::LANGUAGE_GLSL_SM430, shader_src, strlen(shader_src));
    }
    else
    {
        builder.AddShader(dmGraphics::ShaderDesc::SHADER_TYPE_VERTEX, dmGraphics::ShaderDesc::LANGUAGE_GLSL_SM330, "foo", 3);
        builder.AddShader(dmGraphics::ShaderDesc::SHADER_TYPE_FRAGMENT, dmGraphics::ShaderDesc::LANGUAGE_GLSL_SM330, shader_src, strlen(shader_src));
    }

    for (uint32_t i = 0; i < DM_ARRAY_SIZE(SPARSE_TEXTURE_SAMPLERS); ++i)
    {
        builder.AddTexture(SPARSE_TEXTURE_SAMPLERS[i], i, dmGraphics::ShaderDesc::SHADER_TYPE_SAMPLER2D);
    }

    return dmGraphics::NewProgram(context, builder.Get(), 0, 0);
}

// Keeps scene AO at sampler 5 when optional material maps are absent, including material overrides and later unbinding.
TEST_F(dmRenderTest, TestSparseNamedTextureBindings)
{
    dmGraphics::HProgram program = MakeSparseTextureProgram(m_GraphicsContext, false);
    dmRender::HMaterial materials[] = {
        dmRender::NewMaterial(m_Context, program), dmRender::NewMaterial(m_Context, program)
    };
    dmhash_t tag = dmHashString64("sparse_textures");
    for (uint32_t material = 0; material < DM_ARRAY_SIZE(materials); ++material)
    {
        dmRender::SetMaterialTags(materials[material], 1, &tag);
        for (uint32_t i = 0; i < DM_ARRAY_SIZE(SPARSE_TEXTURE_SAMPLERS); ++i)
        {
            ASSERT_TRUE(dmRender::SetMaterialSampler(materials[material], dmHashString64(SPARSE_TEXTURE_SAMPLERS[i]), i,
                                                     dmGraphics::TEXTURE_WRAP_REPEAT, dmGraphics::TEXTURE_WRAP_REPEAT,
                                                     dmGraphics::TEXTURE_FILTER_LINEAR, dmGraphics::TEXTURE_FILTER_LINEAR, 1.0f));
        }
    }

    dmGraphics::HTexture material_textures[] = {
        MakeDummyTexture(m_GraphicsContext), MakeDummyTexture(m_GraphicsContext), MakeDummyTexture(m_GraphicsContext)
    };
    dmRender::RenderObject object;
    object.m_Material = materials[0];
    object.m_VertexDeclaration = dmGraphics::NewVertexDeclaration(m_GraphicsContext, 0, 0);
    object.m_VertexBuffer = dmGraphics::NewVertexBuffer(m_GraphicsContext, 0, 0, dmGraphics::BUFFER_USAGE_STATIC_DRAW);
    object.m_VertexCount = 1;
    ASSERT_EQ(dmRender::RESULT_OK, dmRender::AddToRender(m_Context, &object));

    const dmhash_t ao_sampler = dmHashString64("scene_ao_texture");
    for (uint32_t override_material = 0; override_material < 2; ++override_material)
    {
        m_Context->m_Material = override_material ? materials[1] : 0;
        for (uint32_t use_material_maps = 0; use_material_maps < 2; ++use_material_maps)
        {
            for (uint32_t i = 0; i < DM_ARRAY_SIZE(material_textures); ++i)
            {
                object.m_Textures[i] = use_material_maps ? material_textures[i] : 0;
            }

            dmGraphics::HTexture ao_texture = MakeDummyTexture(m_GraphicsContext);
            dmRender::SetTextureBindingByHash(m_Context, ao_sampler, ao_texture);
            ASSERT_EQ(dmRender::RESULT_OK, dmRender::Draw(m_Context, 0, 0));
            ASSERT_EQ(5, dmGraphics::TestGetTextureLastBoundUnit(m_GraphicsContext, ao_texture, 0));
            if (use_material_maps)
            {
                for (uint32_t i = 0; i < DM_ARRAY_SIZE(material_textures); ++i)
                {
                    ASSERT_EQ((int32_t) i, dmGraphics::TestGetTextureLastBoundUnit(m_GraphicsContext, material_textures[i], 0));
                }
            }

            // Mark the texture so a stale binding in the next draw is observable.
            dmGraphics::EnableTexture(m_GraphicsContext, 15, 0, ao_texture);
            dmGraphics::DisableTexture(m_GraphicsContext, 15, ao_texture);
            dmRender::SetTextureBindingByHash(m_Context, ao_sampler, 0);
            ASSERT_EQ(dmRender::RESULT_OK, dmRender::Draw(m_Context, 0, 0));
            ASSERT_EQ(15, dmGraphics::TestGetTextureLastBoundUnit(m_GraphicsContext, ao_texture, 0));
            ASSERT_EQ(0u, m_Context->m_TextureBindTable.Size());
            dmGraphics::DeleteTexture(m_GraphicsContext, ao_texture);
        }
    }

    m_Context->m_Material = 0;
    dmRender::ClearRenderObjects(m_Context);
    dmGraphics::DeleteVertexBuffer(object.m_VertexBuffer);
    dmGraphics::DeleteVertexDeclaration(object.m_VertexDeclaration);
    for (uint32_t i = 0; i < DM_ARRAY_SIZE(material_textures); ++i)
    {
        dmGraphics::DeleteTexture(m_GraphicsContext, material_textures[i]);
    }

    for (uint32_t i = 0; i < DM_ARRAY_SIZE(materials); ++i)
    {
        dmRender::DeleteMaterial(m_Context, materials[i]);
    }

    dmGraphics::DeleteProgram(m_GraphicsContext, program);
}

// Compute dispatches preserve named sampler slots with gaps and stop using textures after unbinding.
TEST_F(dmRenderTest, TestSparseComputeTextureBindings)
{
    dmGraphics::TestSetContextFeatures(m_GraphicsContext, 1 << dmGraphics::CONTEXT_FEATURE_COMPUTE_SHADER);
    dmGraphics::HProgram program = MakeSparseTextureProgram(m_GraphicsContext, true);
    dmRender::HComputeProgram compute_program = dmRender::NewComputeProgram(m_Context, program);
    for (uint32_t i = 0; i < DM_ARRAY_SIZE(SPARSE_TEXTURE_SAMPLERS); ++i)
    {
        ASSERT_TRUE(dmRender::SetComputeProgramSampler(compute_program, dmHashString64(SPARSE_TEXTURE_SAMPLERS[i]), i,
                                                       dmGraphics::TEXTURE_WRAP_REPEAT, dmGraphics::TEXTURE_WRAP_REPEAT,
                                                       dmGraphics::TEXTURE_FILTER_LINEAR, dmGraphics::TEXTURE_FILTER_LINEAR, 1.0f));
    }

    m_Context->m_ComputeProgram = compute_program;
    dmGraphics::HTexture texture = MakeDummyTexture(m_GraphicsContext);
    const dmhash_t sampler = dmHashString64("scene_ao_texture");
    dmRender::SetTextureBindingByHash(m_Context, sampler, texture);
    dmRender::DispatchCompute(m_Context, 1, 1, 1, 0);
    ASSERT_EQ(5, dmGraphics::TestGetTextureLastBoundUnit(m_GraphicsContext, texture, 0));

    dmGraphics::EnableTexture(m_GraphicsContext, 15, 0, texture);
    dmGraphics::DisableTexture(m_GraphicsContext, 15, texture);
    dmRender::SetTextureBindingByHash(m_Context, sampler, 0);
    dmRender::DispatchCompute(m_Context, 1, 1, 1, 0);
    ASSERT_EQ(15, dmGraphics::TestGetTextureLastBoundUnit(m_GraphicsContext, texture, 0));
    ASSERT_EQ(0u, m_Context->m_TextureBindTable.Size());

    m_Context->m_ComputeProgram = 0;
    dmGraphics::DeleteTexture(m_GraphicsContext, texture);
    dmRender::DeleteComputeProgram(m_Context, compute_program);
    dmGraphics::DeleteProgram(m_GraphicsContext, program);
}

TEST_F(dmRenderTest, TestRenderObjectMaxTextureBindings)
{
    dmGraphics::ShaderDescBuilder shader_desc_builder;
    dmGraphics::HTexture textures[dmRender::RenderObject::MAX_TEXTURE_COUNT] = {};
    char tex_names[dmRender::RenderObject::MAX_TEXTURE_COUNT][16] = {}; // Ensure enough space for the longest texture name
    char fs_buf[2048];
    size_t off = 0;

    // Generate a fs-shader with MAX_TEXTURE_COUNT samplers
    for (uint32_t i = 0; i < dmRender::RenderObject::MAX_TEXTURE_COUNT; ++i)
    {
        off += dmSnPrintf(fs_buf + off, sizeof(fs_buf) - off, "uniform lowp sampler2D tex%u;\n", i);
        dmSnPrintf(tex_names[i], sizeof(tex_names[i]), "tex%u", i);

        shader_desc_builder.AddTexture(tex_names[i], i, dmGraphics::ShaderDesc::SHADER_TYPE_SAMPLER2D);
        textures[i] = MakeDummyTexture(m_GraphicsContext);
    }

    shader_desc_builder.AddShader(dmGraphics::ShaderDesc::SHADER_TYPE_VERTEX, dmGraphics::ShaderDesc::LANGUAGE_GLSL_SM330, "foo", 3);
    shader_desc_builder.AddShader(dmGraphics::ShaderDesc::SHADER_TYPE_FRAGMENT, dmGraphics::ShaderDesc::LANGUAGE_GLSL_SM330, fs_buf, (uint32_t) strlen(fs_buf));

    dmGraphics::HProgram program = dmGraphics::NewProgram(m_GraphicsContext, shader_desc_builder.Get(), 0, 0);
    dmRender::HMaterial material = dmRender::NewMaterial(m_Context, program);

    for (uint32_t i = 0; i < dmRender::RenderObject::MAX_TEXTURE_COUNT; ++i)
    {
        ASSERT_TRUE(dmRender::SetMaterialSampler(material, dmHashString64(tex_names[i]), i, dmGraphics::TEXTURE_WRAP_REPEAT, dmGraphics::TEXTURE_WRAP_REPEAT, dmGraphics::TEXTURE_FILTER_LINEAR, dmGraphics::TEXTURE_FILTER_LINEAR, 1.0f));
    }

    dmhash_t tag = dmHashString64("tag");
    dmRender::SetMaterialTags(material, 1, &tag);

    dmGraphics::HVertexDeclaration vx_decl = dmGraphics::NewVertexDeclaration(m_GraphicsContext, 0, 0);
    dmGraphics::HVertexBuffer vx_buffer    = dmGraphics::NewVertexBuffer(m_GraphicsContext, 0, 0, dmGraphics::BUFFER_USAGE_STATIC_DRAW);

    TestEnableTextureByHashDispatchCtx user_ctx;
    user_ctx.m_Context           = m_Context;
    user_ctx.m_Material          = material;
    user_ctx.m_VertexDeclaration = vx_decl;
    user_ctx.m_VertexBuffer      = vx_buffer;
    user_ctx.m_Textures          = textures;

    dmRender::RenderListBegin(m_Context);
    dmRender::RenderListEntry* out   = dmRender::RenderListAlloc(m_Context, 1);
    dmRender::RenderListEntry& entry = out[0];
    entry.m_WorldPosition            = Point3(0, 0, 0);
    entry.m_MajorOrder               = 0;
    entry.m_MinorOrder               = 0;
    entry.m_TagListKey               = 0;
    entry.m_Order                    = 1;
    entry.m_BatchKey                 = 0;
    entry.m_Dispatch                 = dmRender::RenderListMakeDispatch(m_Context, TestEnableTextureByHashDispatch, 0, &user_ctx);
    entry.m_UserData                 = 0;

    dmRender::RenderListSubmit(m_Context, out, out + 1);
    dmRender::RenderListEnd(m_Context);
    dmRender::DrawRenderList(m_Context, 0, 0, 0, dmRender::SORT_BACK_TO_FRONT);

    // Note: After a render, the textures are unbound from the context.
    //       Hence we need to check the last bound unit for each texture.
    for (uint32_t i = 0; i < dmRender::RenderObject::MAX_TEXTURE_COUNT; ++i)
    {
        dmGraphics::HTexture tex = textures[i];
        ASSERT_EQ((int32_t) i, dmGraphics::TestGetTextureLastBoundUnit(m_GraphicsContext, tex, 0));
        dmGraphics::DeleteTexture(m_GraphicsContext, textures[i]);
    }

    dmGraphics::DeleteProgram(m_GraphicsContext, program);
    dmRender::DeleteMaterial(m_Context, material);
    dmGraphics::DeleteVertexBuffer(vx_buffer);
    dmGraphics::DeleteVertexDeclaration(vx_decl);
}

TEST_F(dmRenderTest, TestEnableDisableContextTextures)
{
    dmGraphics::ShaderDescBuilder shader_desc_builder;
    shader_desc_builder.AddShader(dmGraphics::ShaderDesc::SHADER_TYPE_VERTEX, dmGraphics::ShaderDesc::LANGUAGE_GLSL_SM330, "foo", 3);
    shader_desc_builder.AddShader(dmGraphics::ShaderDesc::SHADER_TYPE_FRAGMENT, dmGraphics::ShaderDesc::LANGUAGE_GLSL_SM330, "foo", 3);

    dmGraphics::HProgram program = dmGraphics::NewProgram(m_GraphicsContext, shader_desc_builder.Get(), 0, 0);
    dmRender::HMaterial material = dmRender::NewMaterial(m_Context, program);

    dmhash_t tag = dmHashString64("tag");
    dmRender::SetMaterialTags(material, 1, &tag);

    dmGraphics::HVertexDeclaration vx_decl = dmGraphics::NewVertexDeclaration(m_GraphicsContext, 0, 0);
    dmGraphics::HVertexBuffer vx_buffer = dmGraphics::NewVertexBuffer(m_GraphicsContext, 0, 0, dmGraphics::BUFFER_USAGE_STATIC_DRAW);

    ASSERT_EQ(0, m_Context->m_TextureBindTable.Size());

    SetTextureBindingByUnit(m_Context, 0, 13);
    SetTextureBindingByUnit(m_Context, 7, 99);
    SetTextureBindingByUnit(m_Context, 31, 1337);

    ASSERT_EQ(32, m_Context->m_TextureBindTable.Size());
    ASSERT_EQ(13,   m_Context->m_TextureBindTable[0].m_Texture);
    ASSERT_EQ(99,   m_Context->m_TextureBindTable[7].m_Texture);
    ASSERT_EQ(1337, m_Context->m_TextureBindTable[31].m_Texture);

    // Unbind by unit
    SetTextureBindingByUnit(m_Context, 0, 0);
    SetTextureBindingByUnit(m_Context, 7, 0);
    SetTextureBindingByUnit(m_Context, 31, 0);

    ASSERT_EQ(0, m_Context->m_TextureBindTable[0].m_Texture);
    ASSERT_EQ(0, m_Context->m_TextureBindTable[7].m_Texture);
    ASSERT_EQ(0, m_Context->m_TextureBindTable[31].m_Texture);

    // Bind by unit and hashes
    dmhash_t sampler_0 = dmHashString64("sampler_0");
    dmhash_t sampler_1 = dmHashString64("sampler_1");

    SetTextureBindingByHash(m_Context, sampler_0, 13); // -> slot 0
    SetTextureBindingByUnit(m_Context, 0,         31); // -> overwrite slot 0
    ASSERT_EQ(31, m_Context->m_TextureBindTable[0].m_Texture);
    ASSERT_EQ(0,  m_Context->m_TextureBindTable[0].m_Samplerhash);

    SetTextureBindingByUnit(m_Context, 1,         64); // -> slot 1
    SetTextureBindingByHash(m_Context, sampler_0, 46); // -> slot 2 (not overwriting)

    ASSERT_EQ(64,        m_Context->m_TextureBindTable[1].m_Texture);
    ASSERT_EQ(0,         m_Context->m_TextureBindTable[1].m_Samplerhash);
    ASSERT_EQ(46,        m_Context->m_TextureBindTable[2].m_Texture);
    ASSERT_EQ(sampler_0, m_Context->m_TextureBindTable[2].m_Samplerhash);

    SetTextureBindingByUnit(m_Context, 1, 0); // reset 1
    ASSERT_EQ(0, m_Context->m_TextureBindTable[1].m_Texture);
    ASSERT_EQ(0, m_Context->m_TextureBindTable[1].m_Samplerhash);

    SetTextureBindingByHash(m_Context, sampler_1, 999); // -> reuse slot 1
    ASSERT_EQ(999,       m_Context->m_TextureBindTable[1].m_Texture);
    ASSERT_EQ(sampler_1, m_Context->m_TextureBindTable[1].m_Samplerhash);

    SetTextureBindingByHash(m_Context, sampler_1, 9000); // -> reuse hash sampler_1
    ASSERT_EQ(9000,      m_Context->m_TextureBindTable[1].m_Texture);
    ASSERT_EQ(sampler_1, m_Context->m_TextureBindTable[1].m_Samplerhash);

    SetTextureBindingByHash(m_Context, sampler_1, 0); // -> unbind sampler_1
    ASSERT_EQ(0, m_Context->m_TextureBindTable[1].m_Texture);
    ASSERT_EQ(0, m_Context->m_TextureBindTable[1].m_Samplerhash);

    dmRender::DeleteMaterial(m_Context, material);
    dmGraphics::DeleteProgram(m_GraphicsContext, program);

    dmGraphics::DeleteVertexBuffer(vx_buffer);
    dmGraphics::DeleteVertexDeclaration(vx_decl);
}

struct TestDefaultSamplerFiltersDispatchCtx
{
    dmRender::HRenderContext        m_Context;
    dmRender::RenderObject          m_RenderObjects[2];
    dmRender::HMaterial             m_Material[2];
    dmGraphics::HVertexDeclaration  m_VertexDeclaration;
    dmGraphics::HVertexBuffer       m_VertexBuffer;
    dmGraphics::HTexture            m_Texture;
    uint8_t                         m_Dispatch;
};

static void TestDefaultSamplerFiltersDispatch(dmRender::RenderListDispatchParams const & params)
{
    if (params.m_Operation == dmRender::RENDER_LIST_OPERATION_BATCH)
    {
        TestDefaultSamplerFiltersDispatchCtx* user_ctx = (TestDefaultSamplerFiltersDispatchCtx*) params.m_UserData;
        dmRender::RenderObject* ro = &user_ctx->m_RenderObjects[user_ctx->m_Dispatch];

        ro->Init();
        ro->m_Material          = user_ctx->m_Material[user_ctx->m_Dispatch];
        ro->m_VertexCount       = 1;
        ro->m_VertexDeclaration = user_ctx->m_VertexDeclaration;
        ro->m_VertexBuffer      = user_ctx->m_VertexBuffer;
        ro->m_Textures[0]       = user_ctx->m_Texture;
        ro->m_Textures[1]       = user_ctx->m_Texture;
        ro->m_Textures[2]       = user_ctx->m_Texture;

        AddToRender(user_ctx->m_Context, ro);
    }
}

TEST_F(dmRenderTest, TestDefaultSamplerFilters)
{
    dmGraphics::TextureFilter gfx_min_filter_default;
    dmGraphics::TextureFilter gfx_mag_filter_default;
    dmGraphics::GetDefaultTextureFilters(m_GraphicsContext, gfx_min_filter_default, gfx_mag_filter_default);
    ASSERT_EQ(dmGraphics::TEXTURE_FILTER_LINEAR, gfx_min_filter_default);
    ASSERT_EQ(dmGraphics::TEXTURE_FILTER_LINEAR, gfx_mag_filter_default);

    const char* shader_src = "uniform lowp sampler2D texture_sampler_1;\n"
                             "uniform lowp sampler2D texture_sampler_2;\n"
                             "uniform lowp sampler2D texture_sampler_3;\n";

    dmGraphics::ShaderDescBuilder shader_desc_builder;
    shader_desc_builder.AddShader(dmGraphics::ShaderDesc::SHADER_TYPE_VERTEX, dmGraphics::ShaderDesc::LANGUAGE_GLSL_SM330, shader_src, strlen(shader_src));
    shader_desc_builder.AddShader(dmGraphics::ShaderDesc::SHADER_TYPE_FRAGMENT, dmGraphics::ShaderDesc::LANGUAGE_GLSL_SM330, shader_src, strlen(shader_src));

    shader_desc_builder.AddTexture("texture_sampler_1", 0, dmGraphics::ShaderDesc::SHADER_TYPE_SAMPLER2D);
    shader_desc_builder.AddTexture("texture_sampler_2", 1, dmGraphics::ShaderDesc::SHADER_TYPE_SAMPLER2D);
    shader_desc_builder.AddTexture("texture_sampler_3", 2, dmGraphics::ShaderDesc::SHADER_TYPE_SAMPLER2D);

    dmGraphics::HProgram program             = dmGraphics::NewProgram(m_GraphicsContext, shader_desc_builder.Get(), 0, 0);
    dmRender::HMaterial material             = dmRender::NewMaterial(m_Context, program);
    dmRender::HMaterial material_no_samplers = dmRender::NewMaterial(m_Context, program);

    dmhash_t tag = dmHashString64("tag");
    dmRender::SetMaterialTags(material, 1, &tag);

    dmGraphics::TextureCreationParams creation_params;
    creation_params.m_Width          = 2;
    creation_params.m_Height         = 2;
    creation_params.m_OriginalWidth  = 2;
    creation_params.m_OriginalHeight = 2;
    dmGraphics::HTexture texture     = dmGraphics::NewTexture(m_GraphicsContext, creation_params);

    uint8_t tex_data[2 * 2];
    dmGraphics::TextureParams params;
    params.m_DataSize  = sizeof(tex_data);
    params.m_Data      = tex_data;
    params.m_Width     = creation_params.m_Width;
    params.m_Height    = creation_params.m_Height;
    params.m_Format    = dmGraphics::TEXTURE_FORMAT_LUMINANCE;
    params.m_MinFilter = dmGraphics::TEXTURE_FILTER_DEFAULT;
    params.m_MagFilter = dmGraphics::TEXTURE_FILTER_DEFAULT;
    dmGraphics::SetTexture(m_GraphicsContext, texture, params);

    ASSERT_TRUE(dmRender::SetMaterialSampler(material,
        dmHashString64("texture_sampler_1"), 0,
        dmGraphics::TEXTURE_WRAP_REPEAT,
        dmGraphics::TEXTURE_WRAP_REPEAT,
        dmGraphics::TEXTURE_FILTER_NEAREST,
        dmGraphics::TEXTURE_FILTER_NEAREST,
        1.0f));

    ASSERT_TRUE(dmRender::SetMaterialSampler(material,
        dmHashString64("texture_sampler_2"), 1,
        dmGraphics::TEXTURE_WRAP_REPEAT,
        dmGraphics::TEXTURE_WRAP_REPEAT,
        dmGraphics::TEXTURE_FILTER_DEFAULT,
        dmGraphics::TEXTURE_FILTER_NEAREST,
        1.0f));

    ASSERT_TRUE(dmRender::SetMaterialSampler(material,
        dmHashString64("texture_sampler_3"), 2,
        dmGraphics::TEXTURE_WRAP_REPEAT,
        dmGraphics::TEXTURE_WRAP_REPEAT,
        dmGraphics::TEXTURE_FILTER_DEFAULT,
        dmGraphics::TEXTURE_FILTER_DEFAULT,
        1.0f));

    dmGraphics::HVertexDeclaration vx_decl = dmGraphics::NewVertexDeclaration(m_GraphicsContext, 0, 0);
    dmGraphics::HVertexBuffer vx_buffer = dmGraphics::NewVertexBuffer(m_GraphicsContext, 0, 0, dmGraphics::BUFFER_USAGE_STATIC_DRAW);

    TestDefaultSamplerFiltersDispatchCtx user_ctx;
    user_ctx.m_Context           = m_Context;
    user_ctx.m_Dispatch          = 0;
    user_ctx.m_Material[0]       = material;
    user_ctx.m_Material[1]       = material_no_samplers;
    user_ctx.m_Texture           = texture;
    user_ctx.m_VertexDeclaration = vx_decl;
    user_ctx.m_VertexBuffer      = vx_buffer;

    dmRender::RenderListBegin(m_Context);
    uint8_t dispatch = dmRender::RenderListMakeDispatch(m_Context, TestDefaultSamplerFiltersDispatch, 0, &user_ctx);

    dmRender::RenderListEntry* out = dmRender::RenderListAlloc(m_Context, 1);
    dmRender::RenderListEntry& entry = out[0];
    entry.m_WorldPosition             = Point3(0,0,0);
    entry.m_MajorOrder                = 0;
    entry.m_MinorOrder                = 0;
    entry.m_TagListKey                = 0;
    entry.m_Order                     = 1;
    entry.m_BatchKey                  = 0;
    entry.m_Dispatch                  = dispatch;
    entry.m_UserData                  = 0;

    dmGraphics::TextureFilter gfx_min_filter_active;
    dmGraphics::TextureFilter gfx_mag_filter_active;

    {
        dmRender::RenderListSubmit(m_Context, out, out + 1);
        dmRender::RenderListEnd(m_Context);
        dmRender::DrawRenderList(m_Context, 0, 0, 0, dmRender::SORT_BACK_TO_FRONT);

        dmGraphics::GetTextureFilters(m_GraphicsContext, 0, gfx_min_filter_active, gfx_mag_filter_active);
        ASSERT_EQ(dmGraphics::TEXTURE_FILTER_NEAREST, gfx_min_filter_active);
        ASSERT_EQ(dmGraphics::TEXTURE_FILTER_NEAREST, gfx_mag_filter_active);

        dmGraphics::GetTextureFilters(m_GraphicsContext, 1, gfx_min_filter_active, gfx_mag_filter_active);
        ASSERT_EQ(gfx_min_filter_default, gfx_min_filter_active);
        ASSERT_EQ(dmGraphics::TEXTURE_FILTER_NEAREST, gfx_mag_filter_active);

        dmGraphics::GetTextureFilters(m_GraphicsContext, 2, gfx_min_filter_active, gfx_mag_filter_active);
        ASSERT_EQ(gfx_min_filter_default, gfx_min_filter_active);
        ASSERT_EQ(gfx_mag_filter_default, gfx_mag_filter_active);
    }

    user_ctx.m_Dispatch++;

    {
        dmRender::RenderListSubmit(m_Context, out, out + 1);
        dmRender::RenderListEnd(m_Context);
        dmRender::DrawRenderList(m_Context, 0, 0, 0, dmRender::SORT_BACK_TO_FRONT);

        dmGraphics::GetTextureFilters(m_GraphicsContext, 0, gfx_min_filter_active, gfx_mag_filter_active);
        ASSERT_EQ(gfx_min_filter_default, gfx_min_filter_active);
        ASSERT_EQ(gfx_mag_filter_default, gfx_mag_filter_active);

        dmGraphics::GetTextureFilters(m_GraphicsContext, 1, gfx_min_filter_active, gfx_mag_filter_active);
        ASSERT_EQ(gfx_min_filter_default, gfx_min_filter_active);
        ASSERT_EQ(gfx_mag_filter_default, gfx_mag_filter_active);

        dmGraphics::GetTextureFilters(m_GraphicsContext, 2, gfx_min_filter_active, gfx_mag_filter_active);
        ASSERT_EQ(gfx_min_filter_default, gfx_min_filter_active);
        ASSERT_EQ(gfx_mag_filter_default, gfx_mag_filter_active);
    }

    dmRender::DeleteMaterial(m_Context, material);
    dmRender::DeleteMaterial(m_Context, material_no_samplers);
    dmGraphics::DeleteProgram(m_GraphicsContext, program);

    dmGraphics::DeleteTexture(m_GraphicsContext, texture);
    dmGraphics::DeleteVertexBuffer(vx_buffer);
    dmGraphics::DeleteVertexDeclaration(vx_decl);
}


static void NoopDrawDispatch(dmRender::RenderListDispatchParams const & params)
{
    (void) params;
}

static void PersistentItemVisibility(const dmRender::RenderListVisibilityParams& params)
{
    for (uint32_t i = 0; i < params.m_NumEntries; ++i)
    {
        dmRender::RenderListEntry& entry = params.m_Entries[i];
        Vector4                    center(entry.m_WorldPosition.getX(), entry.m_WorldPosition.getY(), entry.m_WorldPosition.getZ(), 1.0f);
        entry.m_Visibility = dmIntersection::TestFrustumSphereSq(*params.m_Frustum, center, 1.0f) ? dmRender::VISIBILITY_FULL : dmRender::VISIBILITY_NONE;
    }
}

static void PersistentItemDispatch(const dmRender::RenderListDispatchParams& params)
{
    if (params.m_Operation == dmRender::RENDER_LIST_OPERATION_BATCH)
        *(uint32_t*)params.m_UserData += params.m_End - params.m_Begin;
}

static void AssertInvalidRenderItem(dmRender::HRenderContext context, dmRender::HRenderItem item)
{
    ASSERT_FALSE(dmRender::Enable(context, item, true));
    ASSERT_FALSE(dmRender::Enable(context, item, false));
    ASSERT_FALSE(dmRender::SetWorldTransform(context, item, Matrix4::identity()));
    ASSERT_FALSE(dmRender::SetBoundingSphere(context, item, Point3(0, 0, 0), 1.0f));
    ASSERT_FALSE(dmRender::SetBoundingAABB(context, item, Vector3(-1, -1, -1), Vector3(1, 1, 1)));
    ASSERT_FALSE(dmRender::SetBoundingOBB(context, item, Vector3(-1, -1, -1), Vector3(1, 1, 1)));
    ASSERT_FALSE(dmRender::SetBoundingAABB(context, item, Vector3(1), Vector3(-1)));
    ASSERT_FALSE(dmRender::SetBatchKey(context, item, 1));
    ASSERT_FALSE(dmRender::SetMaterial(context, item, 0));
    ASSERT_FALSE(dmRender::SetOrder(context, item, dmRender::RENDER_ORDER_AFTER_WORLD, 1));
    ASSERT_FALSE(dmRender::DeleteRenderItem(context, item));
}

// Verifies GUI/text ordering survives material changes and overrides, and a
// recycled slot returns to world ordering instead of inheriting its owner.
TEST_F(dmRenderTest, PersistentRenderItemExplicitOrder)
{
    dmRender::RenderContext*      context = (dmRender::RenderContext*)m_Context;
    dmGraphics::ShaderDescBuilder shader;
    shader.AddShader(dmGraphics::ShaderDesc::SHADER_TYPE_VERTEX, dmGraphics::ShaderDesc::LANGUAGE_GLSL_SM330, "foo", 3);
    shader.AddShader(dmGraphics::ShaderDesc::SHADER_TYPE_FRAGMENT, dmGraphics::ShaderDesc::LANGUAGE_GLSL_SM330, "foo", 3);
    dmGraphics::HProgram program = dmGraphics::NewProgram(m_GraphicsContext, shader.Get(), 0, 0);
    dmRender::HMaterial  material = dmRender::NewMaterial(m_Context, program);
    dmRender::SetMaterialTags(material, 0, 0);
    dmRender::HRenderItemDispatch dispatch = dmRender::RegisterRenderListDispatch(m_Context, NoopDrawDispatch, 0, 0);
    dmRender::HRenderItem         items[3];
    for (uint32_t i = 0; i < DM_ARRAY_SIZE(items); ++i)
    {
        items[i] = dmRender::NewRenderItem(m_Context, dispatch, i);
        ASSERT_TRUE(dmRender::SetOrder(m_Context, items[i], i == 2 ? dmRender::RENDER_ORDER_BEFORE_WORLD : dmRender::RENDER_ORDER_AFTER_WORLD, 20 - i * 5));
        ASSERT_TRUE(dmRender::SetMaterial(m_Context, items[i], material));
        ASSERT_TRUE(dmRender::Enable(m_Context, items[i], true));
    }
    dmRender::RenderListBegin(m_Context);
    dmRender::SubmitRenderListDispatch(m_Context, dispatch);
    dmRender::RenderListEnd(m_Context);
    for (uint32_t pass = 0; pass < 2; ++pass)
    {
        context->m_Material = pass ? material : 0;
        ASSERT_TRUE(dmRender::SetMaterial(m_Context, items[0], 0));
        ASSERT_EQ(dmRender::RESULT_OK, dmRender::DrawRenderList(m_Context, 0, 0, 0, dmRender::SORT_BACK_TO_FRONT));
        ASSERT_EQ(3u, context->m_RenderListScratch.m_SortBuffer.Size());
        ASSERT_EQ((uint32_t)items[2], context->m_RenderListScratch.m_SortBuffer[0]);
        ASSERT_EQ((uint32_t)items[1], context->m_RenderListScratch.m_SortBuffer[1]);
        ASSERT_EQ((uint32_t)items[0], context->m_RenderListScratch.m_SortBuffer[2]);
    }
    context->m_Material = 0;
    uint32_t recycled_slot = (uint32_t)items[2];
    for (uint32_t i = 0; i < DM_ARRAY_SIZE(items); ++i)
        ASSERT_TRUE(dmRender::DeleteRenderItem(m_Context, items[i]));
    dmRender::HRenderItem replacement = dmRender::NewRenderItem(m_Context, dispatch, 99);
    ASSERT_EQ(recycled_slot, (uint32_t)replacement);
    ASSERT_TRUE(dmRender::SetMaterial(m_Context, replacement, 0));
    ASSERT_EQ(dmRender::RENDER_ORDER_WORLD, context->m_RenderList[recycled_slot].m_MajorOrder);
    ASSERT_EQ(0u, context->m_RenderList[recycled_slot].m_Order);
    ASSERT_TRUE(dmRender::DeleteRenderItem(m_Context, replacement));
    dmRender::UnregisterRenderListDispatch(m_Context, dispatch);
    dmRender::DeleteMaterial(m_Context, material);
    dmGraphics::DeleteProgram(m_GraphicsContext, program);
}

// A captured item keeps its culling result until the transform or bounds
// change. Explicit transform setters must still invalidate visibility.
TEST_F(dmRenderTest, CapturedRenderItemVisibility)
{
    uint32_t drawn = 0;
    dmRender::HRenderItemDispatch dispatch = dmRender::RegisterRenderListDispatch(m_Context, PersistentItemDispatch, 0, &drawn);
    dmRender::HRenderItem item = dmRender::NewRenderItem(m_Context, dispatch, 0);
    uint32_t key = dmRender::RegisterMaterialTagList(m_Context, 0, 0);
    dmRender::RenderListEntry& entry = m_Context->m_RenderList[(uint32_t)item];

    ASSERT_TRUE(dmRender::UpdateRenderItem(m_Context, item, Matrix4::identity(), key, 1, 0));
    ASSERT_TRUE(dmRender::SetBoundingSphere(m_Context, item, Point3(0, 0, 0), 1.0f));
    entry.m_FrustumHash = 123;
    ASSERT_FALSE(dmRender::UpdateRenderItem(m_Context, item, Matrix4::identity(), key, 2, 17));
    ASSERT_EQ(17u, entry.m_UserData);
    ASSERT_EQ(123u, entry.m_FrustumHash);
    ASSERT_EQ(2u, entry.m_BatchKey);

    Matrix4 moved = Matrix4::translation(Vector3(10, 0, 0));
    ASSERT_TRUE(dmRender::UpdateRenderItem(m_Context, item, moved, key, 2, 17));
    ASSERT_EQ(0u, entry.m_FrustumHash);
    ASSERT_EQ(10.0f, entry.m_WorldPosition.getX());

    entry.m_FrustumHash = 123;
    ASSERT_TRUE(dmRender::SetWorldTransform(m_Context, item, moved));
    ASSERT_EQ(0u, entry.m_FrustumHash);
    ASSERT_TRUE(dmRender::Enable(m_Context, item, false));
    ASSERT_TRUE(dmRender::UpdateRenderItem(m_Context, item, moved, key, 2, 17));

    ASSERT_TRUE(dmRender::DeleteRenderItem(m_Context, item));
    dmRender::UnregisterRenderListDispatch(m_Context, dispatch);
}

// A captured batch key change must invalidate GPU batches. Moving the same
// item must queue its transform without invalidating the GPU culling marker.
TEST_F(dmRenderTest, CapturedRenderItemGpuUpdates)
{
    dmRender::HRenderItemDispatch dispatch = dmRender::RegisterRenderListDispatch(m_Context, NoopDrawDispatch, 0, 0);
    dmRender::HRenderItem item = dmRender::NewRenderItem(m_Context, dispatch, 0);
    uint32_t key = dmRender::RegisterMaterialTagList(m_Context, 0, 0);
    ASSERT_TRUE(dmRender::UpdateRenderItem(m_Context, item, Matrix4::identity(), key, 1, 0));
    ASSERT_TRUE(dmRender::SetBoundingSphere(m_Context, item, Point3(0, 0, 0), 1.0f));

    dmRender::GpuCullingContext& gpu = m_Context->m_GpuCullingContext;
    dmGraphics::HProgram program = gpu.m_Program;
    gpu.m_Program = (dmGraphics::HProgram)1;
    dmRender::SetRenderItemGpuDriven(m_Context, item, true);
    gpu.m_Program = program;

    // Simulate the first transform upload on the null graphics backend.
    uint32_t slot = (uint32_t)item;
    gpu.m_DirtyWorldSlots.SetSize(0);
    m_Context->m_PersistentRenderItems[slot].m_GpuWorldDirty = 0;
    m_Context->m_RenderList[slot].m_FrustumHash = dmRender::FRUSTUM_HASH_GPU_CULLING;

    const dmRender::RenderItemDispatch& cache = *m_Context->m_RenderItemDispatches[dispatch];
    uint64_t revision = cache.m_GpuBatchRevision;
    ASSERT_FALSE(dmRender::UpdateRenderItem(m_Context, item, Matrix4::identity(), key, 2, 0));
    ASSERT_NE(revision, cache.m_GpuBatchRevision);
    ASSERT_TRUE(gpu.m_DirtyWorldSlots.Empty());

    revision = cache.m_GpuBatchRevision;
    Matrix4 moved = Matrix4::translation(Vector3(10, 0, 0));
    ASSERT_TRUE(dmRender::UpdateRenderItem(m_Context, item, moved, key, 2, 0));
    ASSERT_EQ(revision, cache.m_GpuBatchRevision);
    ASSERT_EQ(1u, gpu.m_DirtyWorldSlots.Size());
    ASSERT_EQ(slot, gpu.m_DirtyWorldSlots[0]);
    ASSERT_EQ(dmRender::FRUSTUM_HASH_GPU_CULLING, m_Context->m_RenderList[slot].m_FrustumHash);

    ASSERT_TRUE(dmRender::DeleteRenderItem(m_Context, item));
    dmRender::UnregisterRenderListDispatch(m_Context, dispatch);
}

// Cache the logical order before drawing. A second pass must see order changes
// even if the transforms, tags and number of visible items all stayed the same.
TEST_F(dmRenderTest, CachedRenderItemOrder)
{
    dmRender::HRenderItemDispatch dispatch = dmRender::RegisterRenderListDispatch(m_Context, NoopDrawDispatch, 0, 0);
    dmRender::RenderItemDispatch* cache = m_Context->m_RenderItemDispatches[dispatch];
    uint32_t key = dmRender::RegisterMaterialTagList(m_Context, 0, 0);
    const uint64_t order[] = { 40, 20, 20, 10, 30 };
    dmRender::HRenderItem items[DM_ARRAY_SIZE(order)];
    for (uint32_t i = 0; i < DM_ARRAY_SIZE(items); ++i)
    {
        items[i] = dmRender::NewRenderItem(m_Context, dispatch, order[i]);
        ASSERT_TRUE(dmRender::UpdateRenderItem(m_Context, items[i], Matrix4::identity(), key, 0, order[i]));
    }

    dmRender::RenderListBegin(m_Context);
    dmRender::SubmitRenderListDispatchWithOrder(m_Context, dispatch, dmRender::RENDERLIST_INVALID_DISPATCH, true);
    dmRender::RenderListEnd(m_Context);
    ASSERT_EQ(dmRender::RESULT_OK, dmRender::DrawRenderList(m_Context, 0, 0, 0, dmRender::SORT_NONE));
    const uint32_t initial[] = { 3, 1, 2, 4, 0 };
    ASSERT_EQ(DM_ARRAY_SIZE(initial), cache->m_SortIndices.Size());
    for (uint32_t i = 0; i < DM_ARRAY_SIZE(initial); ++i)
    {
        ASSERT_EQ((uint32_t)items[initial[i]], cache->m_SortIndices[i]);
    }

    // Exchange the first and last keys and reuse a slot before the next draw.
    ASSERT_FALSE(dmRender::UpdateRenderItem(m_Context, items[0], Matrix4::identity(), key, 0, 10));
    ASSERT_FALSE(dmRender::UpdateRenderItem(m_Context, items[3], Matrix4::identity(), key, 0, 40));
    ASSERT_TRUE(dmRender::DeleteRenderItem(m_Context, items[1]));
    items[1] = dmRender::NewRenderItem(m_Context, dispatch, 35);
    ASSERT_TRUE(dmRender::UpdateRenderItem(m_Context, items[1], Matrix4::identity(), key, 0, 35));
    ASSERT_FALSE(cache->m_RebuildCache);
    ASSERT_EQ(3u, cache->m_NumChanges);

    const uint32_t updated[] = { 0, 2, 4, 1, 3 };
    const dmRender::SortOrder passes[] = { dmRender::SORT_NONE, dmRender::SORT_BACK_TO_FRONT };
    for (uint32_t pass = 0; pass < DM_ARRAY_SIZE(passes); ++pass)
    {
        ASSERT_EQ(dmRender::RESULT_OK, dmRender::DrawRenderList(m_Context, 0, 0, 0, passes[pass]));
        ASSERT_EQ(0u, cache->m_NumChanges);
        ASSERT_EQ(DM_ARRAY_SIZE(updated), m_Context->m_RenderListScratch.m_SortBuffer.Size());
        for (uint32_t i = 0; i < DM_ARRAY_SIZE(updated); ++i)
        {
            ASSERT_EQ((uint32_t)items[updated[i]], cache->m_SortIndices[i]);
            ASSERT_EQ(cache->m_SortIndices[i], m_Context->m_RenderListScratch.m_SortBuffer[i]);
        }
    }

    // The same registration can opt out of logical ordering on its next submission.
    dmRender::RenderListBegin(m_Context);
    dmRender::SubmitRenderListDispatch(m_Context, dispatch);
    dmRender::RenderListEnd(m_Context);
    ASSERT_EQ(dmRender::RESULT_OK, dmRender::DrawRenderList(m_Context, 0, 0, 0, dmRender::SORT_NONE));
    for (uint32_t i = 0; i < DM_ARRAY_SIZE(items); ++i)
    {
        ASSERT_EQ((uint32_t)items[i], cache->m_SortIndices[i]);
        ASSERT_TRUE(dmRender::DeleteRenderItem(m_Context, items[i]));
    }

    dmRender::UnregisterRenderListDispatch(m_Context, dispatch);
}

// Filling a reserved dispatch after its neighbors must preserve traversal order,
// including passes that skip the depth sort.
TEST_F(dmRenderTest, ReservedDispatchOrder)
{
    dmRender::HRenderItemDispatch dispatches[3];
    dmRender::HRenderItem items[3];
    for (uint32_t i = 0; i < DM_ARRAY_SIZE(dispatches); ++i)
    {
        dispatches[i] = dmRender::RegisterRenderListDispatch(m_Context, NoopDrawDispatch, 0, 0);
        items[i] = dmRender::NewRenderItem(m_Context, dispatches[i], i);
        ASSERT_TRUE(dmRender::SetMaterial(m_Context, items[i], 0));
        ASSERT_TRUE(dmRender::Enable(m_Context, items[i], true));
    }

    dmRender::RenderListBegin(m_Context);
    dmRender::SubmitRenderListDispatch(m_Context, dispatches[0]);
    dmRender::HRenderListDispatch reserved = dmRender::ReserveRenderListDispatch(m_Context);
    dmRender::SubmitRenderListDispatch(m_Context, dispatches[2]);
    dmRender::SubmitRenderListDispatchWithOrder(m_Context, dispatches[1], reserved, false);
    dmRender::RenderListEnd(m_Context);

    const dmRender::SortOrder orders[] = { dmRender::SORT_NONE, dmRender::SORT_BACK_TO_FRONT };
    for (uint32_t pass = 0; pass < DM_ARRAY_SIZE(orders); ++pass)
    {
        ASSERT_EQ(dmRender::RESULT_OK, dmRender::DrawRenderList(m_Context, 0, 0, 0, orders[pass]));
        ASSERT_EQ(3u, m_Context->m_RenderListScratch.m_SortBuffer.Size());
        for (uint32_t i = 0; i < DM_ARRAY_SIZE(items); ++i)
        {
            ASSERT_EQ((uint32_t)items[i], m_Context->m_RenderListScratch.m_SortBuffer[i]);
        }
    }

    for (uint32_t i = 0; i < DM_ARRAY_SIZE(items); ++i)
    {
        ASSERT_TRUE(dmRender::DeleteRenderItem(m_Context, items[i]));
        dmRender::UnregisterRenderListDispatch(m_Context, dispatches[i]);
    }
}

// Verifies retained items coexist with legacy submissions, updates invalidate
// callback visibility, and recycled handles cannot mutate replacement items.
TEST_F(dmRenderTest, PersistentRenderItemLifecycle)
{
    dmRender::RenderContext*      context = (dmRender::RenderContext*)m_Context;
    uint32_t                      drawn = 0;
    dmRender::HRenderItemDispatch dispatch = dmRender::RegisterRenderListDispatch(m_Context, PersistentItemDispatch, PersistentItemVisibility, &drawn);
    dmRender::RenderListBegin(m_Context);
    dmRender::SubmitRenderListDispatch(m_Context, dispatch);
    dmRender::HRenderListDispatch transient_dispatch = dmRender::RenderListMakeDispatch(m_Context, PersistentItemDispatch, PersistentItemVisibility, &drawn);
    dmRender::RenderListEntry*    transient = dmRender::RenderListAlloc(m_Context, 1);
    transient->m_Dispatch = transient_dispatch;
    transient->m_UserData = 77;
    transient->m_TagListKey = dmRender::RegisterMaterialTagList(m_Context, 0, 0);
    transient->m_WorldPosition = Point3(0, 0, 0);
    dmRender::RenderListSubmit(m_Context, transient, transient + 1);

    dmRender::HRenderItem item = dmRender::NewRenderItem(m_Context, dispatch, 42);
    uint32_t              slot = (uint32_t)item;
    ASSERT_EQ(dmRender::RENDERLIST_INVALID_DISPATCH, context->m_RenderList[slot].m_Dispatch);
    ASSERT_TRUE(dmRender::SetMaterial(m_Context, item, 0));
    ASSERT_TRUE(dmRender::SetWorldTransform(m_Context, item, Matrix4::translation(Vector3(0, 0, 0.5f))));
    ASSERT_TRUE(dmRender::Enable(m_Context, item, true));
    dmRender::RenderListEnd(m_Context);
    dmRender::FrustumOptions options;
    options.m_Matrix = Matrix4::orthographic(-10, 10, -10, 10, -10, 10);
    options.m_NumPlanes = dmRender::FRUSTUM_PLANES_ALL;
    ASSERT_EQ(dmRender::RESULT_OK, dmRender::DrawRenderList(m_Context, 0, 0, &options, dmRender::SORT_NONE));
    ASSERT_EQ(2u, drawn);
    ASSERT_EQ(77u, context->m_RenderList[1].m_UserData);
    ASSERT_EQ(42u, context->m_RenderList[slot].m_UserData);
    ASSERT_EQ(0.5f, context->m_RenderList[slot].m_WorldPosition.getZ());
    uint32_t hash = context->m_RenderList[slot].m_FrustumHash;
    ASSERT_TRUE(dmRender::Enable(m_Context, item, true));
    ASSERT_FALSE(context->m_RenderItemDispatches[dispatch]->m_RebuildCache);
    ASSERT_EQ(hash, context->m_RenderList[slot].m_FrustumHash);
    ASSERT_EQ(1u, context->m_RenderListScratch.m_Ranges.Size());

    dmRender::RenderListBegin(m_Context);
    dmRender::SubmitRenderListDispatch(m_Context, dispatch);
    ASSERT_EQ(1u, context->m_RenderList.Size());
    ASSERT_EQ(1u, context->m_RenderListDispatch.Size());
    ASSERT_EQ(0u, context->m_RenderList[slot].m_FrustumHash);
    ASSERT_TRUE(dmRender::SetWorldTransform(m_Context, item, Matrix4::translation(Vector3(100, 0, 0.5f))));
    ASSERT_EQ(dmRender::RESULT_OK, dmRender::DrawRenderList(m_Context, 0, 0, &options, dmRender::SORT_NONE));
    ASSERT_EQ(dmRender::VISIBILITY_NONE, context->m_RenderList[slot].m_Visibility);
    ASSERT_EQ(2u, drawn);
    ASSERT_TRUE(dmRender::Enable(m_Context, item, false));
    ASSERT_EQ(dmRender::RESULT_OK, dmRender::DrawRenderList(m_Context, 0, 0, 0, dmRender::SORT_NONE));
    ASSERT_EQ(0u, context->m_RenderListScratch.m_SortBuffer.Size());
    ASSERT_TRUE(dmRender::Enable(m_Context, item, false));
    ASSERT_FALSE(context->m_RenderItemDispatches[dispatch]->m_RebuildCache);
    ASSERT_EQ(100.0f, context->m_PersistentRenderItems[slot].m_WorldTransform.getTranslation().getX());
    ASSERT_TRUE(dmRender::Enable(m_Context, item, true));
    ASSERT_EQ(dmRender::RESULT_OK, dmRender::DrawRenderList(m_Context, 0, 0, 0, dmRender::SORT_NONE));
    ASSERT_EQ(3u, drawn);
    dmhash_t                      tag = dmHashString64("persistent_tag");
    dmGraphics::ShaderDescBuilder shader;
    shader.AddShader(dmGraphics::ShaderDesc::SHADER_TYPE_VERTEX, dmGraphics::ShaderDesc::LANGUAGE_GLSL_SM330, "foo", 3);
    shader.AddShader(dmGraphics::ShaderDesc::SHADER_TYPE_FRAGMENT, dmGraphics::ShaderDesc::LANGUAGE_GLSL_SM330, "foo", 3);
    dmGraphics::HProgram program = dmGraphics::NewProgram(m_GraphicsContext, shader.Get(), 0, 0);
    dmRender::HMaterial  material = dmRender::NewMaterial(m_Context, program);
    dmRender::SetMaterialTags(material, 1, &tag);
    dmRender::HPredicate predicate = dmRender::NewPredicate();
    ASSERT_EQ(dmRender::RESULT_OK, dmRender::AddPredicateTag(predicate, tag));
    ASSERT_TRUE(dmRender::SetMaterial(m_Context, item, material));
    ASSERT_EQ(dmRender::RESULT_OK, dmRender::DrawRenderList(m_Context, predicate, 0, 0, dmRender::SORT_NONE));
    ASSERT_EQ(4u, drawn);
    ASSERT_TRUE(dmRender::SetMaterial(m_Context, item, 0));
    ASSERT_EQ(dmRender::RESULT_OK, dmRender::DrawRenderList(m_Context, predicate, 0, 0, dmRender::SORT_NONE));
    ASSERT_EQ(4u, drawn);
    dmRender::DeletePredicate(predicate);
    ASSERT_TRUE(dmRender::SetMaterial(m_Context, item, material));
    ASSERT_TRUE(dmRender::DeleteRenderItem(m_Context, item));
    dmRender::DeleteMaterial(m_Context, material);
    dmGraphics::DeleteProgram(m_GraphicsContext, program);
    AssertInvalidRenderItem(m_Context, 0);
    AssertInvalidRenderItem(m_Context, item);
    dmRender::HRenderItem replacement = dmRender::NewRenderItem(m_Context, dispatch, 99);
    ASSERT_EQ((uint32_t)item, (uint32_t)replacement);
    ASSERT_NE(item, replacement);
    AssertInvalidRenderItem(m_Context, item);
    ASSERT_EQ(99u, context->m_RenderList[slot].m_UserData);
    ASSERT_EQ(0u, context->m_RenderList[slot].m_BatchKey);
    ASSERT_EQ(0u, context->m_RenderList[slot].m_TagListKey);
    ASSERT_EQ(0u, context->m_RenderList[slot].m_Order);
    ASSERT_EQ(0u, context->m_RenderList[slot].m_MinorOrder);
    ASSERT_EQ(dmRender::RENDER_ORDER_WORLD, context->m_RenderList[slot].m_MajorOrder);
    ASSERT_EQ(dmRender::RENDERLIST_INVALID_DISPATCH, context->m_RenderList[slot].m_Dispatch);
    ASSERT_EQ(0.0f, context->m_RenderList[slot].m_WorldPosition.getX());
    ASSERT_EQ(dmRender::BOUNDING_VOLUME_NONE, context->m_PersistentRenderItems[slot].m_BoundingVolumeType);
    const Matrix4& replacement_transform = context->m_PersistentRenderItems[slot].m_WorldTransform;
    AssertMatrixUniformData(Matrix4::identity(), (const float*)&replacement_transform);
    ASSERT_TRUE(dmRender::DeleteRenderItem(m_Context, replacement));
    dmRender::UnregisterRenderListDispatch(m_Context, dispatch);
    ASSERT_EQ(dispatch, dmRender::RegisterRenderListDispatch(m_Context, PersistentItemDispatch, 0, &drawn));
    dmRender::UnregisterRenderListDispatch(m_Context, dispatch);
    dmRender::RenderListBegin(m_Context);
    ASSERT_EQ(0u, context->m_RenderListDispatch.Size());
}

static void CountingPersistentItemVisibility(const dmRender::RenderListVisibilityParams& params)
{
    *(uint32_t*)params.m_UserData += params.m_NumEntries;
    PersistentItemVisibility(params);
}

// Retained growth must preserve outstanding legacy allocations and submitted
// entries, including partial submissions and visibility cached by earlier draws.
TEST_F(dmRenderTest, PersistentRenderItemsDuringTransientAllocation)
{
    dmRender::RenderContext*      context = (dmRender::RenderContext*)m_Context;
    uint32_t                      visibility_count = 0;
    dmRender::HRenderItemDispatch dispatch = dmRender::RegisterRenderListDispatch(m_Context, NoopDrawDispatch, CountingPersistentItemVisibility, &visibility_count);
    dmRender::RenderListBegin(m_Context);
    dmRender::SubmitRenderListDispatch(m_Context, dispatch);
    dmRender::HRenderListDispatch transient_dispatch = dmRender::RenderListMakeDispatch(m_Context, NoopDrawDispatch, CountingPersistentItemVisibility, &visibility_count);
    dmRender::RenderListEntry*    transient = dmRender::RenderListAlloc(m_Context, 3);
    for (uint32_t i = 0; i < 3; ++i)
    {
        transient[i].m_Dispatch = transient_dispatch;
        transient[i].m_UserData = 77 + i;
        transient[i].m_TagListKey = dmRender::RegisterMaterialTagList(m_Context, 0, 0);
    }
    dmRender::HRenderItem items[270];
    for (uint32_t i = 0; i < DM_ARRAY_SIZE(items); ++i)
        items[i] = dmRender::NewRenderItem(m_Context, dispatch, i);
    ASSERT_EQ(transient, context->m_TransientRenderList.Begin());
    ASSERT_EQ(77u, transient[0].m_UserData);
    ASSERT_EQ(78u, transient[1].m_UserData);
    ASSERT_TRUE(dmRender::SetMaterial(m_Context, items[0], 0));
    ASSERT_TRUE(dmRender::Enable(m_Context, items[0], true));
    dmRender::RenderListSubmit(m_Context, transient, transient + 2);
    ASSERT_EQ(2u, context->m_TransientRenderList.Size());
    dmRender::RenderListEnd(m_Context);
    dmRender::FrustumOptions options;
    options.m_Matrix = Matrix4::orthographic(-10, 10, -10, 10, -10, 10);
    options.m_NumPlanes = dmRender::FRUSTUM_PLANES_ALL;
    ASSERT_EQ(dmRender::RESULT_OK, dmRender::DrawRenderList(m_Context, 0, 0, &options, dmRender::SORT_NONE));
    ASSERT_EQ(3u, visibility_count);
    ASSERT_EQ(3u, context->m_RenderListScratch.m_SortBuffer.Size());
    ASSERT_EQ(77u, context->m_RenderList[270].m_UserData);
    ASSERT_EQ(78u, context->m_RenderList[271].m_UserData);
    uint32_t hash = context->m_TransientRenderList[0].m_FrustumHash;

    transient = dmRender::RenderListAlloc(m_Context, 1);
    transient->m_Dispatch = transient_dispatch;
    transient->m_UserData = 88;
    transient->m_TagListKey = dmRender::RegisterMaterialTagList(m_Context, 0, 0);
    dmRender::HRenderItem extra = dmRender::NewRenderItem(m_Context, dispatch, 999);
    ASSERT_EQ(88u, transient->m_UserData);
    ASSERT_EQ(hash, context->m_TransientRenderList[0].m_FrustumHash);
    dmRender::RenderListSubmit(m_Context, transient, transient + 1);
    ASSERT_EQ(dmRender::RESULT_OK, dmRender::DrawRenderList(m_Context, 0, 0, &options, dmRender::SORT_NONE));
    ASSERT_EQ(4u, visibility_count);
    ASSERT_EQ(4u, context->m_RenderListScratch.m_SortBuffer.Size());
    ASSERT_EQ(77u, context->m_RenderList[271].m_UserData);
    ASSERT_EQ(78u, context->m_RenderList[272].m_UserData);
    ASSERT_EQ(88u, context->m_RenderList[273].m_UserData);
    ASSERT_EQ(dmRender::RESULT_OK, dmRender::DrawRenderList(m_Context, 0, 0, &options, dmRender::SORT_NONE));
    ASSERT_EQ(4u, visibility_count);
    ASSERT_FALSE(context->m_TransientRenderListDirty);
    for (uint32_t i = 0; i < DM_ARRAY_SIZE(items); ++i)
        ASSERT_TRUE(dmRender::DeleteRenderItem(m_Context, items[i]));
    ASSERT_TRUE(dmRender::DeleteRenderItem(m_Context, extra));
    dmRender::UnregisterRenderListDispatch(m_Context, dispatch);
}

// Unchanged legacy draws reuse the snapshot; visibility changes must refresh it.
// A snapshot-only hash canary detects a redundant copy without timing assertions.
TEST_F(dmRenderTest, TransientRenderListSnapshotReuse)
{
    dmRender::RenderContext* context = (dmRender::RenderContext*)m_Context;
    uint32_t                 visibility_count = 0;
    dmRender::RenderListBegin(m_Context);
    dmRender::HRenderListDispatch dispatches[] = {
        dmRender::RenderListMakeDispatch(m_Context, NoopDrawDispatch, CountingPersistentItemVisibility, &visibility_count),
        dmRender::RenderListMakeDispatch(m_Context, NoopDrawDispatch, 0),
    };
    dmRender::RenderListEntry* entries = dmRender::RenderListAlloc(m_Context, 2);
    for (uint32_t i = 0; i < 2; ++i)
    {
        entries[i].m_Dispatch = dispatches[i];
        entries[i].m_TagListKey = dmRender::RegisterMaterialTagList(m_Context, 0, 0);
    }
    dmRender::RenderListSubmit(m_Context, entries, entries + 2);
    dmRender::RenderListEnd(m_Context);
    dmRender::FrustumOptions options;
    options.m_Matrix = Matrix4::orthographic(-10, 10, -10, 10, -10, 10);
    options.m_NumPlanes = dmRender::FRUSTUM_PLANES_ALL;
    for (uint32_t pass = 0; pass < 2; ++pass)
    {
        const dmRender::FrustumOptions* frustum = pass ? &options : 0;
        ASSERT_EQ(dmRender::RESULT_OK, dmRender::DrawRenderList(m_Context, 0, 0, frustum, dmRender::SORT_NONE));
        uint32_t hash = context->m_TransientRenderList[0].m_FrustumHash;
        ASSERT_EQ(pass, visibility_count);
        for (uint32_t i = 0; i < 2; ++i)
            context->m_RenderList[i].m_FrustumHash = 0x12345678;
        ASSERT_EQ(dmRender::RESULT_OK, dmRender::DrawRenderList(m_Context, 0, 0, frustum, dmRender::SORT_NONE));
        ASSERT_EQ(pass, visibility_count);
        ASSERT_EQ(hash, context->m_TransientRenderList[0].m_FrustumHash);
        for (uint32_t i = 0; i < 2; ++i)
            ASSERT_EQ(0x12345678u, context->m_RenderList[i].m_FrustumHash);
    }
    ASSERT_EQ(dmRender::RESULT_OK, dmRender::DrawRenderList(m_Context, 0, 0, 0, dmRender::SORT_NONE));
    ASSERT_EQ(0u, context->m_RenderList[0].m_FrustumHash);
    ASSERT_EQ(2u, context->m_RenderListScratch.m_SortBuffer.Size());
}

// Slot zero stays invalid. Unloading worlds must leave their slots available without
// moving surviving handles or confusing registration IDs with frame IDs.
TEST_F(dmRenderTest, PersistentRenderItemDispatchSlotReuse)
{
    dmRender::RenderContext*      context = (dmRender::RenderContext*)m_Context;
    dmRender::HRenderItemDispatch dispatches[514];
    for (uint32_t i = 0; i < DM_ARRAY_SIZE(dispatches); ++i)
    {
        dispatches[i] = dmRender::RegisterRenderListDispatch(m_Context, NoopDrawDispatch, 0, 0);
        ASSERT_NE(0u, dispatches[i]);
    }
    for (uint32_t i = 0; i < DM_ARRAY_SIZE(dispatches) - 1; ++i)
        dmRender::UnregisterRenderListDispatch(m_Context, dispatches[i]);
    dmRender::HRenderItemDispatch survivor = dispatches[513];
    dmRender::HRenderItem         item = dmRender::NewRenderItem(m_Context, survivor, 42);
    ASSERT_TRUE(dmRender::SetMaterial(m_Context, item, 0));
    ASSERT_TRUE(dmRender::Enable(m_Context, item, true));
    ASSERT_EQ(1u, dispatches[0]);
    ASSERT_EQ((dmRender::RenderItemDispatch*)0, context->m_RenderItemDispatches[0]);
    for (uint32_t frame = 0; frame < 2; ++frame)
    {
        dmRender::RenderListBegin(m_Context);
        ASSERT_EQ(0u, context->m_RenderListDispatch.Size());
        dmRender::SubmitRenderListDispatch(m_Context, survivor);
        dmRender::HRenderListDispatch first = dmRender::RenderListMakeDispatch(m_Context, NoopDrawDispatch, 0);
        dmRender::HRenderListDispatch second = dmRender::RenderListMakeDispatch(m_Context, NoopDrawDispatch, 0);
        ASSERT_EQ(1u, first);
        ASSERT_EQ(2u, second);
        dmRender::RenderListEntry* entries = dmRender::RenderListAlloc(m_Context, 2);
        entries[0].m_Dispatch = first;
        entries[1].m_Dispatch = second;
        for (uint32_t i = 0; i < 2; ++i)
            entries[i].m_TagListKey = dmRender::RegisterMaterialTagList(m_Context, 0, 0);
        dmRender::RenderListSubmit(m_Context, entries, entries + 2);
        dmRender::RenderListEnd(m_Context);
        ASSERT_EQ(dmRender::RESULT_OK, dmRender::DrawRenderList(m_Context, 0, 0, 0, dmRender::SORT_NONE));
        ASSERT_EQ(3u, context->m_RenderListScratch.m_SortBuffer.Size());
        ASSERT_EQ(0u, context->m_RenderItemDispatches[survivor]->m_FrameDispatch);
        ASSERT_EQ(0u, context->m_RenderList[(uint32_t)item].m_Dispatch);
    }
    dmRender::HRenderItemDispatch replacement = dmRender::RegisterRenderListDispatch(m_Context, NoopDrawDispatch, 0, 0);
    ASSERT_EQ(dispatches[0], replacement);
    ASSERT_EQ((dmRender::RenderItemDispatch*)0, context->m_RenderItemDispatches[0]);
    dmRender::RenderListBegin(m_Context);
    ASSERT_EQ(dmRender::RENDERLIST_INVALID_DISPATCH, context->m_RenderItemDispatches[replacement]->m_FrameDispatch);
    ASSERT_EQ(dmRender::RENDERLIST_INVALID_DISPATCH, context->m_RenderItemDispatches[survivor]->m_FrameDispatch);
    ASSERT_EQ(0u, dmRender::RenderListMakeDispatch(m_Context, NoopDrawDispatch, 0));
    dmRender::SubmitRenderListDispatch(m_Context, survivor);
    dmRender::SubmitRenderListDispatch(m_Context, replacement);
    dmRender::RenderListEnd(m_Context);
    ASSERT_EQ(dmRender::RESULT_OK, dmRender::DrawRenderList(m_Context, 0, 0, 0, dmRender::SORT_NONE));
    ASSERT_EQ(1u, context->m_RenderList[(uint32_t)item].m_Dispatch);
    ASSERT_TRUE(dmRender::DeleteRenderItem(m_Context, item));
    dmRender::UnregisterRenderListDispatch(m_Context, survivor);
    dmRender::UnregisterRenderListDispatch(m_Context, replacement);
}

// Idle worlds consume no frame dispatch slots or cache work, even when their
// registration IDs exceed eight bits. Equal-tag worlds follow submission order.
TEST_F(dmRenderTest, PersistentRenderItemIdleWorlds)
{
    dmRender::RenderContext*      context = (dmRender::RenderContext*)m_Context;
    dmRender::HRenderItemDispatch dispatches[514];
    dmRender::HRenderItem         items[514];
    for (uint32_t i = 0; i < DM_ARRAY_SIZE(dispatches); ++i)
    {
        dispatches[i] = dmRender::RegisterRenderListDispatch(m_Context, NoopDrawDispatch, 0, 0);
        ASSERT_NE(0u, dispatches[i]);
        items[i] = dmRender::NewRenderItem(m_Context, dispatches[i], i);
        ASSERT_TRUE(dmRender::SetMaterial(m_Context, items[i], 0));
        ASSERT_TRUE(dmRender::Enable(m_Context, items[i], true));
    }
    dmRender::RenderListBegin(m_Context);
    dmRender::SubmitRenderListDispatch(m_Context, dispatches[513]);
    dmRender::SubmitRenderListDispatch(m_Context, dispatches[513]);
    ASSERT_EQ(1u, context->m_RenderListDispatch.Size());
    ASSERT_EQ(1u, context->m_SubmittedRenderItemDispatches.Size());
    dmRender::RenderListEntry* entries = dmRender::RenderListAlloc(m_Context, 2);
    for (uint32_t i = 0; i < 2; ++i)
    {
        entries[i].m_Dispatch = dmRender::RenderListMakeDispatch(m_Context, NoopDrawDispatch, 0);
        ASSERT_EQ(i + 1, entries[i].m_Dispatch);
        entries[i].m_TagListKey = dmRender::RegisterMaterialTagList(m_Context, 0, 0);
    }
    dmRender::RenderListSubmit(m_Context, entries, entries + 2);
    dmRender::RenderListEnd(m_Context);
    ASSERT_EQ(dmRender::RESULT_OK, dmRender::DrawRenderList(m_Context, 0, 0, 0, dmRender::SORT_NONE));
    ASSERT_EQ(3u, context->m_RenderListScratch.m_SortBuffer.Size());
    ASSERT_EQ(dispatches[513], context->m_PersistentRenderItems[(uint32_t)items[513]].m_Dispatch);
    ASSERT_EQ(0u, context->m_RenderList[(uint32_t)items[513]].m_Dispatch);
    for (uint32_t i = 0; i < 513; ++i)
    {
        ASSERT_TRUE(context->m_RenderItemDispatches[dispatches[i]]->m_RebuildCache);
        ASSERT_TRUE(context->m_RenderItemDispatches[dispatches[i]]->m_SortIndices.Empty());
    }
    ASSERT_FALSE(context->m_RenderItemDispatches[dispatches[513]]->m_RebuildCache);
    // Mutating an idle world leaves the current draw's ranges valid.
    ASSERT_TRUE(dmRender::Enable(m_Context, items[1], false));
    ASSERT_EQ(1u, context->m_RenderListScratch.m_Ranges.Size());
    dmRender::RenderListBegin(m_Context);
    dmRender::SubmitRenderListDispatch(m_Context, dispatches[513]);
    dmRender::SubmitRenderListDispatch(m_Context, dispatches[0]);
    dmRender::RenderListEnd(m_Context);
    ASSERT_EQ(dmRender::RESULT_OK, dmRender::DrawRenderList(m_Context, 0, 0, 0, dmRender::SORT_NONE));
    ASSERT_EQ(2u, context->m_RenderListScratch.m_SortBuffer.Size());
    ASSERT_EQ((uint32_t)items[513], context->m_RenderListScratch.m_SortBuffer[0]);
    ASSERT_EQ((uint32_t)items[0], context->m_RenderListScratch.m_SortBuffer[1]);
    for (uint32_t i = 0; i < DM_ARRAY_SIZE(items); ++i)
    {
        ASSERT_TRUE(dmRender::DeleteRenderItem(m_Context, items[i]));
        dmRender::UnregisterRenderListDispatch(m_Context, dispatches[i]);
    }
}

// Sparse-world cache rebuilds use the dense enabled list after an allocation
// peak. Erase-swap, slot reuse and disabled-item churn preserve that list.
TEST_F(dmRenderTest, PersistentRenderItemDenseEnabledList)
{
    dmRender::RenderContext*       context = (dmRender::RenderContext*)m_Context;
    dmRender::HRenderItemDispatch  dispatch = dmRender::RegisterRenderListDispatch(m_Context, NoopDrawDispatch, 0, 0);
    dmArray<dmRender::HRenderItem> items;
    items.SetCapacity(100000);
    for (uint32_t i = 0; i < items.Capacity(); ++i)
        items.Push(dmRender::NewRenderItem(m_Context, dispatch, i));
    uint32_t enabled[] = { 0, 50000, 99999 };
    for (uint32_t i = 0; i < DM_ARRAY_SIZE(enabled); ++i)
    {
        ASSERT_TRUE(dmRender::SetMaterial(m_Context, items[enabled[i]], 0));
        ASSERT_TRUE(dmRender::Enable(m_Context, items[enabled[i]], true));
    }
    dmRender::RenderItemDispatch* registration = context->m_RenderItemDispatches[dispatch];
    ASSERT_TRUE(dmRender::Enable(m_Context, items[50000], false));
    ASSERT_EQ(1u, context->m_PersistentRenderItems[99999].m_EnabledIndex);
    ASSERT_TRUE(dmRender::Enable(m_Context, items[50000], true));
    dmRender::RenderListBegin(m_Context);
    dmRender::SubmitRenderListDispatch(m_Context, dispatch);
    dmRender::RenderListEnd(m_Context);
    ASSERT_EQ(dmRender::RESULT_OK, dmRender::DrawRenderList(m_Context, 0, 0, 0, dmRender::SORT_NONE));
    ASSERT_EQ(3u, registration->m_SortIndices.Size());
    ASSERT_LT(registration->m_SortIndices.Capacity(), 1000u);
    for (uint32_t i = 0; i < DM_ARRAY_SIZE(enabled); ++i)
        ASSERT_EQ(enabled[i], registration->m_SortIndices[i]);
    ASSERT_TRUE(dmRender::DeleteRenderItem(m_Context, items[0]));
    ASSERT_EQ(0u, context->m_PersistentRenderItems[50000].m_EnabledIndex);
    ASSERT_EQ(dmRender::RESULT_OK, dmRender::DrawRenderList(m_Context, 0, 0, 0, dmRender::SORT_NONE));
    ASSERT_FALSE(registration->m_RebuildCache);
    dmRender::HRenderItem replacement = dmRender::NewRenderItem(m_Context, dispatch, 42);
    ASSERT_EQ(0u, (uint32_t)replacement);
    ASSERT_TRUE(dmRender::SetMaterial(m_Context, replacement, 0));
    ASSERT_TRUE(dmRender::DeleteRenderItem(m_Context, replacement));
    ASSERT_FALSE(registration->m_RebuildCache);
    for (uint32_t i = 1; i < items.Size(); ++i)
        ASSERT_TRUE(dmRender::DeleteRenderItem(m_Context, items[i]));
    ASSERT_TRUE(registration->m_EnabledItems.Empty());
    ASSERT_EQ(dmRender::RESULT_OK, dmRender::DrawRenderList(m_Context, 0, 0, 0, dmRender::SORT_NONE));
    ASSERT_TRUE(registration->m_SortIndices.Empty());
    dmRender::UnregisterRenderListDispatch(m_Context, dispatch);
}

// Visibility resets must not touch disabled, deleted or unsubmitted retained
// entries. The dense enabled list is shared with tag sorting.
TEST_F(dmRenderTest, PersistentRenderItemInactiveVisibility)
{
    dmRender::RenderContext*      context = (dmRender::RenderContext*)m_Context;
    dmRender::HRenderItemDispatch dispatch = dmRender::RegisterRenderListDispatch(m_Context, NoopDrawDispatch, 0, 0);
    dmRender::HRenderItemDispatch skipped = dmRender::RegisterRenderListDispatch(m_Context, NoopDrawDispatch, 0, 0);
    dmRender::HRenderItem         items[4];
    for (uint32_t i = 0; i < DM_ARRAY_SIZE(items); ++i)
    {
        items[i] = dmRender::NewRenderItem(m_Context, i == 3 ? skipped : dispatch, i);
        ASSERT_TRUE(dmRender::SetMaterial(m_Context, items[i], 0));
        ASSERT_TRUE(dmRender::SetBoundingSphere(m_Context, items[i], Point3(0, 0, 0), 1));
        ASSERT_TRUE(dmRender::Enable(m_Context, items[i], true));
    }
    ASSERT_TRUE(dmRender::Enable(m_Context, items[1], false));
    ASSERT_TRUE(dmRender::DeleteRenderItem(m_Context, items[2]));
    for (uint32_t i = 0; i < DM_ARRAY_SIZE(items); ++i)
    {
        context->m_RenderList[(uint32_t)items[i]].m_FrustumHash = 0x12345678;
        context->m_RenderList[(uint32_t)items[i]].m_Visibility = dmRender::VISIBILITY_NONE;
    }
    dmRender::RenderListBegin(m_Context);
    dmRender::SubmitRenderListDispatch(m_Context, dispatch);
    dmRender::RenderListEnd(m_Context);
    dmRender::FrustumOptions options;
    options.m_Matrix = Matrix4::orthographic(-10, 10, -10, 10, -10, 10);
    options.m_NumPlanes = dmRender::FRUSTUM_PLANES_ALL;
    ASSERT_EQ(dmRender::RESULT_OK, dmRender::DrawRenderList(m_Context, 0, 0, &options, dmRender::SORT_NONE));
    ASSERT_EQ(1u, context->m_RenderListScratch.m_SortBuffer.Size());
    ASSERT_EQ(1u, context->m_RenderItemDispatches[dispatch]->m_SortIndices.Size());
    ASSERT_TRUE(context->m_RenderItemDispatches[skipped]->m_SortIndices.Empty());
    ASSERT_TRUE(context->m_RenderItemDispatches[skipped]->m_RebuildCache);
    ASSERT_EQ(dmRender::RESULT_OK, dmRender::DrawRenderList(m_Context, 0, 0, 0, dmRender::SORT_NONE));
    ASSERT_EQ(0u, context->m_RenderList[0].m_FrustumHash);
    for (uint32_t i = 1; i < DM_ARRAY_SIZE(items); ++i)
    {
        ASSERT_EQ(0x12345678u, context->m_RenderList[(uint32_t)items[i]].m_FrustumHash);
        ASSERT_EQ(dmRender::VISIBILITY_NONE, context->m_RenderList[(uint32_t)items[i]].m_Visibility);
    }
    ASSERT_TRUE(dmRender::DeleteRenderItem(m_Context, items[0]));
    ASSERT_TRUE(dmRender::DeleteRenderItem(m_Context, items[1]));
    ASSERT_TRUE(dmRender::DeleteRenderItem(m_Context, items[3]));
    dmRender::UnregisterRenderListDispatch(m_Context, skipped);
    dmRender::UnregisterRenderListDispatch(m_Context, dispatch);
}

// Verifies world transforms are copied and retained, their translations drive
// depth sorting, and transform updates invalidate cached visibility within a frame.
TEST_F(dmRenderTest, PersistentRenderItemTransform)
{
    dmRender::RenderContext*      context = (dmRender::RenderContext*)m_Context;
    uint32_t                      visibility_count = 0;
    dmRender::HRenderItemDispatch dispatch = dmRender::RegisterRenderListDispatch(m_Context, NoopDrawDispatch, CountingPersistentItemVisibility, &visibility_count);
    dmRender::HRenderItem         first = dmRender::NewRenderItem(m_Context, dispatch, 1);
    dmRender::HRenderItem         second = dmRender::NewRenderItem(m_Context, dispatch, 2);
    ASSERT_TRUE(dmRender::SetMaterial(m_Context, first, 0));
    ASSERT_TRUE(dmRender::SetMaterial(m_Context, second, 0));
    Matrix4       world_transform = Matrix4::translation(Vector3(0, 0, 0.5f)) * Matrix4::rotationZ(0.5f) * Matrix4::scale(Vector3(2, 3, 4));
    const Matrix4 expected = world_transform;
    ASSERT_TRUE(dmRender::SetWorldTransform(m_Context, first, world_transform));
    world_transform = Matrix4::identity();
    ASSERT_TRUE(dmRender::SetWorldTransform(m_Context, second, Matrix4::translation(Vector3(0, 0, 1.5f))));
    ASSERT_TRUE(dmRender::Enable(m_Context, first, true));
    ASSERT_TRUE(dmRender::Enable(m_Context, second, true));
    dmRender::SetViewMatrix(m_Context, Matrix4::identity());
    dmRender::SetProjectionMatrix(m_Context, Matrix4::identity());
    dmRender::RenderListBegin(m_Context);
    dmRender::SubmitRenderListDispatch(m_Context, dispatch);
    dmRender::RenderListEnd(m_Context);
    AssertMatrixUniformData(expected, (const float*)&context->m_PersistentRenderItems[(uint32_t)first].m_WorldTransform);

    dmRender::FrustumOptions options;
    options.m_Matrix = Matrix4::orthographic(-10, 10, -10, 10, -10, 10);
    options.m_NumPlanes = dmRender::FRUSTUM_PLANES_ALL;
    ASSERT_EQ(dmRender::RESULT_OK, dmRender::DrawRenderList(m_Context, 0, 0, &options, dmRender::SORT_BACK_TO_FRONT));
    ASSERT_EQ(2u, visibility_count);
    ASSERT_EQ(2u, context->m_RenderListScratch.m_SortBuffer.Size());
    ASSERT_EQ((uint32_t)second, context->m_RenderListScratch.m_SortBuffer[0]);
    ASSERT_EQ((uint32_t)first, context->m_RenderListScratch.m_SortBuffer[1]);

    ASSERT_TRUE(dmRender::SetBatchKey(m_Context, first, 0xaabbccddu));
    ASSERT_TRUE(dmRender::SetMaterial(m_Context, first, 0));
    ASSERT_FALSE(context->m_RenderItemDispatches[dispatch]->m_RebuildCache);
    ASSERT_EQ(dmRender::RESULT_OK, dmRender::DrawRenderList(m_Context, 0, 0, &options, dmRender::SORT_BACK_TO_FRONT));
    ASSERT_EQ(2u, visibility_count);

    world_transform = expected;
    world_transform.setTranslation(Vector3(0, 0, 2.5f));
    ASSERT_TRUE(dmRender::SetWorldTransform(m_Context, first, world_transform));
    ASSERT_FALSE(context->m_RenderItemDispatches[dispatch]->m_RebuildCache);
    ASSERT_EQ(dmRender::RESULT_OK, dmRender::DrawRenderList(m_Context, 0, 0, &options, dmRender::SORT_BACK_TO_FRONT));
    ASSERT_EQ(3u, visibility_count);
    ASSERT_EQ((uint32_t)first, context->m_RenderListScratch.m_SortBuffer[0]);
    ASSERT_EQ((uint32_t)second, context->m_RenderListScratch.m_SortBuffer[1]);
    dmRender::RenderListBegin(m_Context);
    dmRender::SubmitRenderListDispatch(m_Context, dispatch);
    dmRender::RenderListEnd(m_Context);
    AssertMatrixUniformData(world_transform, (const float*)&context->m_PersistentRenderItems[(uint32_t)first].m_WorldTransform);
    ASSERT_EQ(dmRender::RESULT_OK, dmRender::DrawRenderList(m_Context, 0, 0, &options, dmRender::SORT_BACK_TO_FRONT));
    ASSERT_EQ(5u, visibility_count);

    // The same transform also lets callers notify a change to callback-owned bounds.
    ASSERT_TRUE(dmRender::SetWorldTransform(m_Context, first, world_transform));
    ASSERT_EQ(dmRender::RESULT_OK, dmRender::DrawRenderList(m_Context, 0, 0, &options, dmRender::SORT_BACK_TO_FRONT));
    ASSERT_EQ(6u, visibility_count);
    ASSERT_TRUE(dmRender::DeleteRenderItem(m_Context, first));
    ASSERT_TRUE(dmRender::DeleteRenderItem(m_Context, second));
    dmRender::UnregisterRenderListDispatch(m_Context, dispatch);
}

// Verifies explicit spheres, AABBs and OBBs override legacy visibility, use the
// documented coordinate spaces, and refresh visibility when type or data changes.
TEST_F(dmRenderTest, PersistentRenderItemBoundingVolumes)
{
    dmRender::RenderContext*      context = (dmRender::RenderContext*)m_Context;
    uint32_t                      callback_entries = 0;
    dmRender::HRenderItemDispatch dispatch = dmRender::RegisterRenderListDispatch(m_Context, NoopDrawDispatch, CountingPersistentItemVisibility, &callback_entries);
    dmRender::HRenderItem         items[3];
    for (uint32_t i = 0; i < DM_ARRAY_SIZE(items); ++i)
    {
        items[i] = dmRender::NewRenderItem(m_Context, dispatch, i);
        ASSERT_TRUE(dmRender::SetMaterial(m_Context, items[i], 0));
        ASSERT_TRUE(dmRender::Enable(m_Context, items[i], true));
    }
    ASSERT_TRUE(dmRender::SetWorldTransform(m_Context, items[0], Matrix4::translation(Vector3(100, 0, 0))));
    ASSERT_TRUE(dmRender::SetBoundingSphere(m_Context, items[0], Point3(1.5f, 0, 0), 0.5f));
    ASSERT_TRUE(dmRender::SetWorldTransform(m_Context, items[1], Matrix4::translation(Vector3(100, 0, 0))));
    ASSERT_TRUE(dmRender::SetBoundingAABB(m_Context, items[1], Vector3(1.5f, -0.25f, -0.25f), Vector3(2, 0.25f, 0.25f)));
    Vector3 local_min(-0.25f, -0.5f, -0.25f);
    Vector3 local_max(0.25f, 0.5f, 0.25f);
    Matrix4 box_world = Matrix4::translation(Vector3(1.625f, 0, 0)) * Matrix4::scale(Vector3(3, 1, 1));
    ASSERT_TRUE(dmRender::SetWorldTransform(m_Context, items[2], box_world));
    ASSERT_TRUE(dmRender::SetBoundingOBB(m_Context, items[2], local_min, local_max));
    dmRender::RenderListBegin(m_Context);
    dmRender::SubmitRenderListDispatch(m_Context, dispatch);
    dmRender::RenderListEnd(m_Context);
    dmRender::FrustumOptions options;
    options.m_Matrix = Matrix4::orthographic(-1, 1, -1, 1, -1, 1);
    options.m_NumPlanes = dmRender::FRUSTUM_PLANES_ALL;
    ASSERT_EQ(dmRender::RESULT_OK, dmRender::DrawRenderList(m_Context, 0, 0, &options, dmRender::SORT_NONE));
    ASSERT_EQ(0u, callback_entries);
    ASSERT_EQ(2u, context->m_RenderListScratch.m_SortBuffer.Size());
    ASSERT_EQ((uint32_t)items[0], context->m_RenderListScratch.m_SortBuffer[0]);
    ASSERT_EQ((uint32_t)items[2], context->m_RenderListScratch.m_SortBuffer[1]);
    uint32_t hash = context->m_RenderList[0].m_FrustumHash;
    ASSERT_NE(0u, hash);
    ASSERT_TRUE(dmRender::SetBoundingSphere(m_Context, items[0], Point3(1.5f, 0, 0), 0.5f));
    ASSERT_TRUE(dmRender::SetBoundingAABB(m_Context, items[1], Vector3(1.5f, -0.25f, -0.25f), Vector3(2, 0.25f, 0.25f)));
    ASSERT_TRUE(dmRender::SetBoundingOBB(m_Context, items[2], local_min, local_max));
    for (uint32_t i = 0; i < DM_ARRAY_SIZE(items); ++i)
        ASSERT_EQ(hash, context->m_RenderList[(uint32_t)items[i]].m_FrustumHash);

    ASSERT_TRUE(dmRender::SetBoundingSphere(m_Context, items[0], Point3(1.5f, 0, 0), 0.25f));
    ASSERT_EQ(0u, context->m_RenderList[0].m_FrustumHash);
    ASSERT_TRUE(dmRender::SetBoundingAABB(m_Context, items[1], Vector3(-0.25f, -0.25f, -0.25f), Vector3(0.25f, 0.25f, 0.25f)));
    box_world = Matrix4::translation(Vector3(1.625f, 0, 0)) * Matrix4::rotationZ(M_PI * 0.5f) * Matrix4::scale(Vector3(3, 1, 1));
    ASSERT_TRUE(dmRender::SetWorldTransform(m_Context, items[2], box_world));
    ASSERT_EQ(dmRender::RESULT_OK, dmRender::DrawRenderList(m_Context, 0, 0, &options, dmRender::SORT_NONE));
    ASSERT_EQ(1u, context->m_RenderListScratch.m_SortBuffer.Size());
    ASSERT_EQ((uint32_t)items[1], context->m_RenderListScratch.m_SortBuffer[0]);

    // Replacing a world-space volume with an OBB now uses the retained transform.
    ASSERT_TRUE(dmRender::SetBoundingOBB(m_Context, items[1], local_min, local_max));
    ASSERT_TRUE(dmRender::SetBoundingAABB(m_Context, items[2], Vector3(-0.25f, -0.25f, -0.25f), Vector3(0.25f, 0.25f, 0.25f)));
    ASSERT_EQ(dmRender::RESULT_OK, dmRender::DrawRenderList(m_Context, 0, 0, &options, dmRender::SORT_NONE));
    ASSERT_EQ(1u, context->m_RenderListScratch.m_SortBuffer.Size());
    ASSERT_EQ((uint32_t)items[2], context->m_RenderListScratch.m_SortBuffer[0]);
    ASSERT_EQ(0u, callback_entries);
    for (uint32_t i = 0; i < DM_ARRAY_SIZE(items); ++i)
        ASSERT_TRUE(dmRender::DeleteRenderItem(m_Context, items[i]));
    dmRender::UnregisterRenderListDispatch(m_Context, dispatch);
}

// Verifies a retained volume and legacy entries can share a dispatch without
// callbacks overriding the volume, and an inverted AABB restores the callback.
// An idle registration keeps persistent and frame dispatch IDs distinct.
TEST_F(dmRenderTest, PersistentRenderItemBoundingVolumeFallback)
{
    dmRender::RenderContext*      context = (dmRender::RenderContext*)m_Context;
    uint32_t                      callback_entries = 0;
    dmRender::HRenderItemDispatch idle = dmRender::RegisterRenderListDispatch(m_Context, NoopDrawDispatch, 0, 0);
    dmRender::HRenderItemDispatch dispatch = dmRender::RegisterRenderListDispatch(m_Context, NoopDrawDispatch, CountingPersistentItemVisibility, &callback_entries);
    dmRender::HRenderItem         item = dmRender::NewRenderItem(m_Context, dispatch, 42);
    ASSERT_TRUE(dmRender::SetMaterial(m_Context, item, 0));
    ASSERT_TRUE(dmRender::Enable(m_Context, item, true));
    ASSERT_TRUE(dmRender::SetBoundingSphere(m_Context, item, Point3(100, 0, 0), 1));
    dmRender::RenderListBegin(m_Context);
    dmRender::SubmitRenderListDispatch(m_Context, dispatch);
    dmRender::HRenderListDispatch frame_dispatch = context->m_RenderItemDispatches[dispatch]->m_FrameDispatch;
    ASSERT_NE(dispatch, (uint32_t)frame_dispatch);
    dmRender::RenderListEntry* transient = dmRender::RenderListAlloc(m_Context, 1);
    transient->m_Dispatch = frame_dispatch;
    transient->m_WorldPosition = Point3(0, 0, 0);
    transient->m_TagListKey = dmRender::RegisterMaterialTagList(m_Context, 0, 0);
    dmRender::RenderListSubmit(m_Context, transient, transient + 1);
    dmRender::RenderListEnd(m_Context);
    dmRender::FrustumOptions options;
    options.m_Matrix = Matrix4::orthographic(-10, 10, -10, 10, -10, 10);
    options.m_NumPlanes = dmRender::FRUSTUM_PLANES_ALL;
    ASSERT_EQ(dmRender::RESULT_OK, dmRender::DrawRenderList(m_Context, 0, 0, &options, dmRender::SORT_NONE));
    ASSERT_EQ(1u, callback_entries);
    ASSERT_EQ(1u, context->m_RenderListScratch.m_SortBuffer.Size());
    ASSERT_EQ(1u, context->m_RenderListScratch.m_SortBuffer[0]);
    ASSERT_TRUE(dmRender::SetBoundingAABB(m_Context, item, Vector3(1), Vector3(-1)));
    ASSERT_EQ(dmRender::RESULT_OK, dmRender::DrawRenderList(m_Context, 0, 0, &options, dmRender::SORT_NONE));
    ASSERT_EQ(2u, callback_entries);
    ASSERT_EQ(2u, context->m_RenderListScratch.m_SortBuffer.Size());
    uint32_t hash = context->m_RenderList[(uint32_t)item].m_FrustumHash;
    ASSERT_TRUE(dmRender::SetBoundingAABB(m_Context, item, Vector3(1), Vector3(-1)));
    ASSERT_EQ(hash, context->m_RenderList[(uint32_t)item].m_FrustumHash);

    ASSERT_TRUE(dmRender::SetBoundingSphere(m_Context, item, Point3(100, 0, 0), 1));
    ASSERT_EQ(dmRender::RESULT_OK, dmRender::DrawRenderList(m_Context, 0, 0, &options, dmRender::SORT_NONE));
    ASSERT_EQ(1u, context->m_RenderListScratch.m_SortBuffer.Size());
    ASSERT_EQ(dmRender::RESULT_OK, dmRender::DrawRenderList(m_Context, 0, 0, 0, dmRender::SORT_NONE));
    ASSERT_EQ(2u, context->m_RenderListScratch.m_SortBuffer.Size());
    ASSERT_TRUE(dmRender::DeleteRenderItem(m_Context, item));
    dmRender::HRenderItem replacement = dmRender::NewRenderItem(m_Context, dispatch, 99);
    ASSERT_TRUE(dmRender::SetMaterial(m_Context, replacement, 0));
    ASSERT_TRUE(dmRender::Enable(m_Context, replacement, true));
    AssertInvalidRenderItem(m_Context, item);
    ASSERT_EQ(dmRender::RESULT_OK, dmRender::DrawRenderList(m_Context, 0, 0, &options, dmRender::SORT_NONE));
    ASSERT_EQ(2u, context->m_RenderListScratch.m_SortBuffer.Size());
    ASSERT_TRUE(dmRender::DeleteRenderItem(m_Context, replacement));
    dmRender::UnregisterRenderListDispatch(m_Context, dispatch);
    dmRender::UnregisterRenderListDispatch(m_Context, idle);
}

// Inverted AABBs on any axis remove stale bounds without a visibility callback;
// repeated resets keep cached visibility, while point boxes still undergo culling.
TEST_F(dmRenderTest, PersistentRenderItemInvalidAABB)
{
    dmRender::RenderContext*      context = (dmRender::RenderContext*)m_Context;
    dmRender::HRenderItemDispatch dispatch = dmRender::RegisterRenderListDispatch(m_Context, NoopDrawDispatch, 0, 0);
    dmRender::HRenderItem         item = dmRender::NewRenderItem(m_Context, dispatch, 0);
    ASSERT_TRUE(dmRender::SetMaterial(m_Context, item, 0));
    ASSERT_TRUE(dmRender::Enable(m_Context, item, true));
    ASSERT_TRUE(dmRender::SetWorldTransform(m_Context, item, Matrix4::translation(Vector3(100, 0, 0))));
    dmRender::RenderListBegin(m_Context);
    dmRender::SubmitRenderListDispatch(m_Context, dispatch);
    dmRender::RenderListEnd(m_Context);
    dmRender::FrustumOptions options;
    options.m_Matrix = Matrix4::orthographic(-10, 10, -10, 10, -10, 10);
    options.m_NumPlanes = dmRender::FRUSTUM_PLANES_ALL;
    for (uint32_t axis = 0; axis < 3; ++axis)
    {
        ASSERT_TRUE(dmRender::SetBoundingOBB(m_Context, item, Vector3(-1), Vector3(1)));
        ASSERT_EQ(dmRender::RESULT_OK, dmRender::DrawRenderList(m_Context, 0, 0, &options, dmRender::SORT_NONE));
        ASSERT_EQ(0u, context->m_RenderListScratch.m_SortBuffer.Size());
        Vector3 min(-1);
        Vector3 max(1);
        min.setElem(axis, 2);
        ASSERT_TRUE(dmRender::SetBoundingAABB(m_Context, item, min, max));
        ASSERT_EQ(dmRender::RESULT_OK, dmRender::DrawRenderList(m_Context, 0, 0, &options, dmRender::SORT_NONE));
        ASSERT_EQ(1u, context->m_RenderListScratch.m_SortBuffer.Size());
        uint32_t hash = context->m_RenderList[(uint32_t)item].m_FrustumHash;
        ASSERT_TRUE(dmRender::SetBoundingAABB(m_Context, item, Vector3(10), Vector3(-10)));
        ASSERT_EQ(hash, context->m_RenderList[(uint32_t)item].m_FrustumHash);
    }
    ASSERT_TRUE(dmRender::SetBoundingAABB(m_Context, item, Vector3(100, 0, 0), Vector3(100, 0, 0)));
    ASSERT_EQ(dmRender::RESULT_OK, dmRender::DrawRenderList(m_Context, 0, 0, &options, dmRender::SORT_NONE));
    ASSERT_EQ(0u, context->m_RenderListScratch.m_SortBuffer.Size());
    ASSERT_TRUE(dmRender::SetBoundingAABB(m_Context, item, Vector3(0), Vector3(0)));
    ASSERT_EQ(dmRender::RESULT_OK, dmRender::DrawRenderList(m_Context, 0, 0, &options, dmRender::SORT_NONE));
    ASSERT_EQ(1u, context->m_RenderListScratch.m_SortBuffer.Size());
    ASSERT_TRUE(dmRender::DeleteRenderItem(m_Context, item));
    dmRender::UnregisterRenderListDispatch(m_Context, dispatch);
}

// Verifies mirrored non-uniform scale and shear affect an OBB's visible extent,
// and near/far rejection depends on the selected frustum planes.
TEST_F(dmRenderTest, PersistentRenderItemBoundingOBBAffineTransforms)
{
    dmRender::RenderContext*      context = (dmRender::RenderContext*)m_Context;
    dmRender::HRenderItemDispatch dispatch = dmRender::RegisterRenderListDispatch(m_Context, NoopDrawDispatch, 0, 0);
    dmRender::HRenderItem         item = dmRender::NewRenderItem(m_Context, dispatch, 0);
    ASSERT_TRUE(dmRender::SetMaterial(m_Context, item, 0));
    ASSERT_TRUE(dmRender::SetBoundingOBB(m_Context, item, Vector3(-1, -2, -0.5f), Vector3(1, 2, 0.5f)));
    ASSERT_TRUE(dmRender::Enable(m_Context, item, true));
    dmRender::RenderListBegin(m_Context);
    dmRender::SubmitRenderListDispatch(m_Context, dispatch);
    dmRender::RenderListEnd(m_Context);
    dmRender::FrustumOptions options;
    options.m_Matrix = Matrix4::orthographic(-2, 2, -2, 2, -2, 2);
    for (uint32_t planes = 0; planes < 2; ++planes)
    {
        options.m_NumPlanes = planes ? dmRender::FRUSTUM_PLANES_ALL : dmRender::FRUSTUM_PLANES_SIDES;
        for (uint32_t depth = 0; depth < 2; ++depth)
        {
            for (uint32_t i = 0; i < 9; ++i)
            {
                Matrix4 world = Matrix4::rotationZ(0.3f) * Matrix4::scale(Vector3(-2, 0.5f, 3));
                world.setElem(1, 0, 1.25f);
                world.setTranslation(Vector3((float)i * 2 - 8, 0, depth ? 20 : 0));
                ASSERT_TRUE(dmRender::SetWorldTransform(m_Context, item, world));
                // The transformed X half-width is about 4.41, so centers at
                // +/-8 miss this frustum while centers at +/-6 intersect it.
                bool visible = i > 0 && i < 8 && (!planes || !depth);
                ASSERT_EQ(dmRender::RESULT_OK, dmRender::DrawRenderList(m_Context, 0, 0, &options, dmRender::SORT_NONE));
                ASSERT_EQ(visible ? 1u : 0u, context->m_RenderListScratch.m_SortBuffer.Size());
            }
        }
    }
    ASSERT_TRUE(dmRender::DeleteRenderItem(m_Context, item));
    dmRender::UnregisterRenderListDispatch(m_Context, dispatch);
}

static void CountingPersistentItemBatches(const dmRender::RenderListDispatchParams& params)
{
    if (params.m_Operation == dmRender::RENDER_LIST_OPERATION_BATCH)
        ++*(uint32_t*)params.m_UserData;
}

// Verifies full batch-key matching, depth sorting and visibility updates without
// rebuilding the registration's cached tag ranges.
TEST_F(dmRenderTest, PersistentRenderItemBatchKeys)
{
    dmRender::RenderContext*      context = (dmRender::RenderContext*)m_Context;
    uint32_t                      batches = 0;
    dmRender::HRenderItemDispatch dispatch = dmRender::RegisterRenderListDispatch(m_Context, CountingPersistentItemBatches, 0, &batches);
    dmRender::HRenderItem         items[3];
    for (uint32_t i = 0; i < DM_ARRAY_SIZE(items); ++i)
    {
        items[i] = dmRender::NewRenderItem(m_Context, dispatch, i);
        ASSERT_TRUE(dmRender::SetMaterial(m_Context, items[i], 0));
        ASSERT_TRUE(dmRender::SetBatchKey(m_Context, items[i], 7));
        ASSERT_TRUE(dmRender::SetWorldTransform(m_Context, items[i], Matrix4::translation(Vector3(0, 0, 3.0f - i))));
        ASSERT_TRUE(dmRender::Enable(m_Context, items[i], true));
    }
    dmRender::SetViewMatrix(m_Context, Matrix4::identity());
    dmRender::SetProjectionMatrix(m_Context, Matrix4::identity());
    dmRender::RenderListBegin(m_Context);
    dmRender::SubmitRenderListDispatch(m_Context, dispatch);
    dmRender::RenderListEnd(m_Context);
    ASSERT_EQ(dmRender::RESULT_OK, dmRender::DrawRenderList(m_Context, 0, 0, 0, dmRender::SORT_FRONT_TO_BACK));
    ASSERT_EQ(1u, batches);
    ASSERT_EQ(3u, context->m_RenderListScratch.m_SortBuffer.Size());
    ASSERT_EQ((uint32_t)items[2], context->m_RenderListScratch.m_SortBuffer[0]);
    ASSERT_EQ((uint32_t)items[1], context->m_RenderListScratch.m_SortBuffer[1]);
    ASSERT_EQ((uint32_t)items[0], context->m_RenderListScratch.m_SortBuffer[2]);

    batches = 0;
    // Equal low 24 bits share a sort key, but full batch keys must still match.
    ASSERT_TRUE(dmRender::SetBatchKey(m_Context, items[1], 0x01000007));
    ASSERT_FALSE(context->m_RenderItemDispatches[dispatch]->m_RebuildCache);
    ASSERT_EQ(1u, context->m_RenderListScratch.m_Ranges.Size());
    ASSERT_EQ(dmRender::RESULT_OK, dmRender::DrawRenderList(m_Context, 0, 0, 0, dmRender::SORT_FRONT_TO_BACK));
    ASSERT_EQ(3u, batches);
    ASSERT_TRUE(dmRender::SetBatchKey(m_Context, items[1], 7));

    ASSERT_TRUE(dmRender::SetBoundingSphere(m_Context, items[1], Point3(100, 0, 0), 1.0f));
    dmRender::FrustumOptions options;
    options.m_Matrix = Matrix4::orthographic(-10, 10, -10, 10, -10, 10);
    options.m_NumPlanes = dmRender::FRUSTUM_PLANES_ALL;
    batches = 0;
    ASSERT_EQ(dmRender::RESULT_OK, dmRender::DrawRenderList(m_Context, 0, 0, &options, dmRender::SORT_FRONT_TO_BACK));
    ASSERT_EQ(1u, batches);
    ASSERT_EQ(2u, context->m_RenderListScratch.m_SortBuffer.Size());
    ASSERT_TRUE(dmRender::SetBoundingAABB(m_Context, items[1], Vector3(1), Vector3(-1)));
    batches = 0;
    ASSERT_EQ(dmRender::RESULT_OK, dmRender::DrawRenderList(m_Context, 0, 0, 0, dmRender::SORT_FRONT_TO_BACK));
    ASSERT_EQ(1u, batches);
    ASSERT_EQ((uint32_t)items[2], context->m_RenderListScratch.m_SortBuffer[0]);
    ASSERT_EQ((uint32_t)items[1], context->m_RenderListScratch.m_SortBuffer[1]);
    ASSERT_EQ((uint32_t)items[0], context->m_RenderListScratch.m_SortBuffer[2]);
    for (uint32_t i = 0; i < DM_ARRAY_SIZE(items); ++i)
        ASSERT_TRUE(dmRender::DeleteRenderItem(m_Context, items[i]));
    dmRender::UnregisterRenderListDispatch(m_Context, dispatch);
}

// Materials supply predicate tags without choosing a geometry path or sort order.
// Explicit order survives material changes and render-script overrides.
TEST_F(dmRenderTest, PersistentRenderItemMaterialTagsPreserveOrder)
{
    dmGraphics::ShaderDescBuilder shader;
    shader.AddShader(dmGraphics::ShaderDesc::SHADER_TYPE_VERTEX, dmGraphics::ShaderDesc::LANGUAGE_GLSL_SM330, "foo", 3);
    shader.AddShader(dmGraphics::ShaderDesc::SHADER_TYPE_FRAGMENT, dmGraphics::ShaderDesc::LANGUAGE_GLSL_SM330, "foo", 3);
    shader.AddInput(dmGraphics::ShaderDesc::SHADER_TYPE_VERTEX, "custom_transform", 0, dmGraphics::ShaderDesc::SHADER_TYPE_MAT4);
    dmGraphics::HProgram        program = dmGraphics::NewProgram(m_GraphicsContext, shader.Get(), 0, 0);
    dmRender::HMaterial         regular = dmRender::NewMaterial(m_Context, program);
    dmRender::HMaterial         instanced = dmRender::NewMaterial(m_Context, program);
    dmGraphics::VertexAttribute attribute = {};
    attribute.m_NameHash = dmHashString64("custom_transform");
    attribute.m_SemanticType = dmGraphics::VertexAttribute::SEMANTIC_TYPE_WORLD_MATRIX;
    attribute.m_VectorType = dmGraphics::VertexAttribute::VECTOR_TYPE_MAT4;
    attribute.m_DataType = dmGraphics::VertexAttribute::TYPE_FLOAT;
    attribute.m_StepFunction = dmGraphics::VERTEX_STEP_FUNCTION_INSTANCE;
    Matrix4 identity = Matrix4::identity();
    attribute.m_Values.m_BinaryValues.m_Data = (uint8_t*)&identity;
    attribute.m_Values.m_BinaryValues.m_Count = sizeof(identity);
    dmRender::SetMaterialProgramAttributes(instanced, &attribute, 1);
    ASSERT_NE((dmGraphics::HVertexDeclaration)0, dmRender::GetVertexDeclaration(instanced, dmGraphics::VERTEX_STEP_FUNCTION_INSTANCE));
    ASSERT_EQ((dmGraphics::HVertexDeclaration)0, dmRender::GetVertexDeclaration(regular, dmGraphics::VERTEX_STEP_FUNCTION_INSTANCE));
    dmhash_t tag = dmHashString64("instanced");
    dmRender::SetMaterialTags(instanced, 1, &tag);
    dmRender::SetMaterialTags(regular, 0, 0);

    dmRender::RenderContext*      context = (dmRender::RenderContext*)m_Context;
    dmRender::HRenderItemDispatch dispatch = dmRender::RegisterRenderListDispatch(m_Context, NoopDrawDispatch, 0, 0);
    dmRender::HRenderItem         items[3];
    for (uint32_t i = 0; i < DM_ARRAY_SIZE(items); ++i)
    {
        items[i] = dmRender::NewRenderItem(m_Context, dispatch, i);
        ASSERT_TRUE(dmRender::SetMaterial(m_Context, items[i], instanced));
        ASSERT_EQ(dmRender::RENDER_ORDER_WORLD, context->m_RenderList[(uint32_t)items[i]].m_MajorOrder);
        ASSERT_TRUE(dmRender::SetWorldTransform(m_Context, items[i], Matrix4::translation(Vector3(0, 0, 3.0f - i))));
        ASSERT_TRUE(dmRender::Enable(m_Context, items[i], true));
    }
    ASSERT_TRUE(dmRender::SetOrder(m_Context, items[0], dmRender::RENDER_ORDER_BEFORE_WORLD, 0));
    dmRender::SetViewMatrix(m_Context, identity);
    dmRender::SetProjectionMatrix(m_Context, identity);
    dmRender::RenderListBegin(m_Context);
    dmRender::SubmitRenderListDispatch(m_Context, dispatch);
    dmRender::RenderListEnd(m_Context);
    ASSERT_EQ(dmRender::RESULT_OK, dmRender::DrawRenderList(m_Context, 0, 0, 0, dmRender::SORT_FRONT_TO_BACK));
    ASSERT_EQ((uint32_t)items[0], context->m_RenderListScratch.m_SortBuffer[0]);
    ASSERT_EQ((uint32_t)items[2], context->m_RenderListScratch.m_SortBuffer[1]);
    ASSERT_EQ((uint32_t)items[1], context->m_RenderListScratch.m_SortBuffer[2]);
    ASSERT_TRUE(dmRender::SetMaterial(m_Context, items[0], regular));
    ASSERT_EQ(1u, context->m_RenderItemDispatches[dispatch]->m_NumChanges);
    ASSERT_FALSE(context->m_RenderItemDispatches[dispatch]->m_RebuildCache);
    for (uint32_t pass = 0; pass < 2; ++pass)
    {
        context->m_Material = pass ? regular : instanced;
        ASSERT_EQ(dmRender::RESULT_OK, dmRender::DrawRenderList(m_Context, 0, 0, 0, dmRender::SORT_FRONT_TO_BACK));
        ASSERT_EQ((uint32_t)items[0], context->m_RenderListScratch.m_SortBuffer[0]);
        ASSERT_EQ((uint32_t)items[2], context->m_RenderListScratch.m_SortBuffer[1]);
        ASSERT_EQ((uint32_t)items[1], context->m_RenderListScratch.m_SortBuffer[2]);
    }
    context->m_Material = 0;
    dmRender::HPredicate predicate = dmRender::NewPredicate();
    ASSERT_EQ(dmRender::RESULT_OK, dmRender::AddPredicateTag(predicate, tag));
    ASSERT_EQ(dmRender::RESULT_OK, dmRender::DrawRenderList(m_Context, predicate, 0, 0, dmRender::SORT_FRONT_TO_BACK));
    ASSERT_EQ(2u, context->m_RenderListScratch.m_SortBuffer.Size());
    ASSERT_EQ((uint32_t)items[2], context->m_RenderListScratch.m_SortBuffer[0]);
    ASSERT_EQ((uint32_t)items[1], context->m_RenderListScratch.m_SortBuffer[1]);
    ASSERT_TRUE(dmRender::SetMaterial(m_Context, items[1], 0));
    ASSERT_EQ(dmRender::RESULT_OK, dmRender::DrawRenderList(m_Context, predicate, 0, 0, dmRender::SORT_FRONT_TO_BACK));
    ASSERT_EQ(1u, context->m_RenderListScratch.m_SortBuffer.Size());
    ASSERT_EQ((uint32_t)items[2], context->m_RenderListScratch.m_SortBuffer[0]);
    // Refresh tags even when the material handle itself stays unchanged.
    dmRender::SetMaterialTags(instanced, 0, 0);
    ASSERT_TRUE(dmRender::SetMaterial(m_Context, items[2], instanced));
    ASSERT_EQ(1u, context->m_RenderItemDispatches[dispatch]->m_NumChanges);
    ASSERT_EQ(dmRender::RESULT_OK, dmRender::DrawRenderList(m_Context, predicate, 0, 0, dmRender::SORT_FRONT_TO_BACK));
    ASSERT_EQ(0u, context->m_RenderListScratch.m_SortBuffer.Size());
    ASSERT_TRUE(dmRender::SetMaterial(m_Context, items[2], instanced));
    ASSERT_FALSE(context->m_RenderItemDispatches[dispatch]->m_RebuildCache);
    for (uint32_t i = 0; i < DM_ARRAY_SIZE(items); ++i)
        ASSERT_TRUE(dmRender::DeleteRenderItem(m_Context, items[i]));
    dmRender::UnregisterRenderListDispatch(m_Context, dispatch);
    dmRender::DeletePredicate(predicate);
    dmRender::DeleteMaterial(m_Context, regular);
    dmRender::DeleteMaterial(m_Context, instanced);
    dmGraphics::DeleteProgram(m_GraphicsContext, program);
}

// Verifies 100K handles, incremental membership updates and sparse sort-value
// storage after most registrations are deleted.
TEST_F(dmRenderTest, PersistentRenderItems100K)
{
    uint32_t                       drawn = 0;
    dmRender::HRenderItemDispatch  dispatch = dmRender::RegisterRenderListDispatch(m_Context, PersistentItemDispatch, 0, &drawn);
    dmArray<dmRender::HRenderItem> items;
    items.SetCapacity(100000);
    for (uint32_t i = 0; i < items.Capacity(); ++i)
    {
        dmRender::HRenderItem item = dmRender::NewRenderItem(m_Context, dispatch, i);
        items.Push(item);
        dmRender::Enable(m_Context, item, true);
    }
    dmRender::RenderContext* context = (dmRender::RenderContext*)m_Context;
    ASSERT_NE(items[65535], items[65536]);
    ASSERT_EQ(100000u, context->m_PersistentRenderItems.Size());
    dmRender::RenderListBegin(m_Context);
    dmRender::SubmitRenderListDispatch(m_Context, dispatch);
    ASSERT_EQ(dmRender::RESULT_OK, dmRender::DrawRenderList(m_Context, 0, 0, 0, dmRender::SORT_NONE));
    ASSERT_EQ(100000u, drawn);
    dmRender::RenderItemDispatch* registration = context->m_RenderItemDispatches[dispatch];
    const uint32_t*               cached_indices = registration->m_SortIndices.Begin();
    ASSERT_TRUE(dmRender::Enable(m_Context, items[0], false));
    ASSERT_TRUE(dmRender::Enable(m_Context, items[0], true));
    ASSERT_FALSE(registration->m_RebuildCache);
    ASSERT_EQ(1u, registration->m_NumChanges);
    ASSERT_EQ(dmRender::RESULT_OK, dmRender::DrawRenderList(m_Context, 0, 0, 0, dmRender::SORT_NONE));
    ASSERT_EQ(200000u, drawn);
    ASSERT_EQ(0u, registration->m_NumChanges);
    ASSERT_EQ(cached_indices, registration->m_SortIndices.Begin());
    ASSERT_EQ(0u, registration->m_SortIndices[0]);
    ASSERT_EQ(99999u, registration->m_SortIndices.Back());
    uint32_t                         capacity = context->m_RenderList.Capacity();
    const dmRender::RenderListEntry* storage = context->m_RenderList.Begin();
    for (uint32_t i = 0; i < items.Size() - 1; ++i)
        dmRender::DeleteRenderItem(m_Context, items[i]);
    dmRender::RenderListBegin(m_Context);
    dmRender::SubmitRenderListDispatch(m_Context, dispatch);
    ASSERT_EQ(storage, context->m_RenderList.Begin());
    ASSERT_EQ(capacity, context->m_RenderList.Capacity());
    ASSERT_EQ(dmRender::RESULT_OK, dmRender::DrawRenderList(m_Context, 0, 0, 0, dmRender::SORT_NONE));
    ASSERT_EQ(1u, context->m_RenderListScratch.m_SortBuffer.Size());
    ASSERT_EQ(99999u, context->m_RenderListScratch.m_SortBuffer[0]);
    ASSERT_EQ(200001u, drawn);
    ASSERT_TRUE(dmRender::DeleteRenderItem(m_Context, items[99999]));
    dmRender::UnregisterRenderListDispatch(m_Context, dispatch);
}

// Verifies skipped component worlds keep their handles but produce neither
// visibility callbacks nor draws until their dispatch is submitted again.
TEST_F(dmRenderTest, PersistentRenderItemDispatchSubmission)
{
    dmRender::RenderContext*      context = (dmRender::RenderContext*)m_Context;
    uint32_t                      visibility_count = 0;
    dmRender::HRenderItemDispatch dispatch = dmRender::RegisterRenderListDispatch(m_Context, NoopDrawDispatch, CountingPersistentItemVisibility, &visibility_count);
    dmRender::HRenderItem         item = dmRender::NewRenderItem(m_Context, dispatch, 42);
    ASSERT_TRUE(dmRender::SetMaterial(m_Context, item, 0));
    ASSERT_TRUE(dmRender::Enable(m_Context, item, true));
    dmRender::FrustumOptions options;
    options.m_Matrix = Matrix4::orthographic(-10, 10, -10, 10, -10, 10);
    options.m_NumPlanes = dmRender::FRUSTUM_PLANES_ALL;
    for (uint32_t frame = 0; frame < 3; ++frame)
    {
        dmRender::RenderListBegin(m_Context);
        if (frame != 1)
        {
            dmRender::SubmitRenderListDispatch(m_Context, dispatch);
            dmRender::SubmitRenderListDispatch(m_Context, dispatch);
        }
        dmRender::RenderListEnd(m_Context);
        ASSERT_EQ(dmRender::RESULT_OK, dmRender::DrawRenderList(m_Context, 0, 0, &options, dmRender::SORT_NONE));
        ASSERT_EQ(frame == 1 ? 0u : 1u, context->m_RenderListScratch.m_SortBuffer.Size());
        ASSERT_EQ(frame == 2 ? 2u : 1u, visibility_count);
        ASSERT_EQ(1u, context->m_PersistentRenderItems.Size());
        ASSERT_EQ(42u, context->m_RenderList[(uint32_t)item].m_UserData);
    }
    ASSERT_TRUE(dmRender::DeleteRenderItem(m_Context, item));
    dmRender::UnregisterRenderListDispatch(m_Context, dispatch);
}

struct CapturedVisibilityState
{
    Point3   m_Center;
    uint32_t m_EntriesTested;
};

static void CapturedItemVisibility(const dmRender::RenderListVisibilityParams& params)
{
    CapturedVisibilityState* state = (CapturedVisibilityState*)params.m_UserData;
    state->m_EntriesTested += params.m_NumEntries;
    bool visible = dmIntersection::TestFrustumSphereSq(*params.m_Frustum, state->m_Center, 0.25f);
    for (uint32_t i = 0; i < params.m_NumEntries; ++i)
    {
        params.m_Entries[i].m_Visibility = visible ? dmRender::VISIBILITY_FULL : dmRender::VISIBILITY_NONE;
    }
}

// Callback-owned bounds may change with each captured frame even when no item
// setter runs. Repeated passes cache within a frame; typed bounds keep their cache.
TEST_F(dmRenderTest, PersistentRenderItemCallbackVisibilityRefreshesPerFrame)
{
    dmRender::RenderContext* context = (dmRender::RenderContext*)m_Context;
    CapturedVisibilityState state;
    state.m_Center = Point3(0, 0, 0);
    state.m_EntriesTested = 0;

    dmRender::HRenderItemDispatch dispatch = dmRender::RegisterRenderListDispatch(m_Context, NoopDrawDispatch, CapturedItemVisibility, &state);
    dmRender::HRenderItem items[3];
    for (uint32_t i = 0; i < DM_ARRAY_SIZE(items); ++i)
    {
        items[i] = dmRender::NewRenderItem(m_Context, dispatch, i);
        ASSERT_TRUE(dmRender::SetMaterial(m_Context, items[i], 0));
        ASSERT_TRUE(dmRender::SetWorldTransform(m_Context, items[i], Matrix4::identity()));
        ASSERT_TRUE(dmRender::Enable(m_Context, items[i], i < 2));
    }

    ASSERT_TRUE(dmRender::SetBoundingSphere(m_Context, items[1], Point3(0, 0, 0), 0.5f));
    context->m_RenderList[(uint32_t)items[2]].m_FrustumHash = 0x12345678;

    dmRender::FrustumOptions frustum;
    frustum.m_Matrix = Matrix4::orthographic(-1, 1, -1, 1, -1, 1);
    frustum.m_NumPlanes = dmRender::FRUSTUM_PLANES_ALL;
    uint32_t typed_hash = 0;

    for (uint32_t frame = 0; frame < 3; ++frame)
    {
        state.m_Center = Point3(frame == 1 ? 100.0f : 0.0f, 0, 0);
        dmRender::RenderListBegin(m_Context);
        dmRender::SubmitRenderListDispatch(m_Context, dispatch);
        dmRender::RenderListEnd(m_Context);

        ASSERT_EQ(0u, context->m_RenderList[(uint32_t)items[0]].m_FrustumHash);
        ASSERT_EQ(typed_hash, context->m_RenderList[(uint32_t)items[1]].m_FrustumHash);
        ASSERT_EQ(0x12345678u, context->m_RenderList[(uint32_t)items[2]].m_FrustumHash);

        ASSERT_EQ(dmRender::RESULT_OK, dmRender::DrawRenderList(m_Context, 0, 0, &frustum, dmRender::SORT_NONE));
        ASSERT_EQ(frame + 1, state.m_EntriesTested);
        ASSERT_EQ(frame == 1 ? 1u : 2u, context->m_RenderListScratch.m_SortBuffer.Size());
        ASSERT_EQ((uint32_t)items[1], context->m_RenderListScratch.m_SortBuffer.Back());
        typed_hash = context->m_RenderList[(uint32_t)items[1]].m_FrustumHash;
        ASSERT_NE(0u, typed_hash);

        // Duplicate submission must not invalidate the current frame's cached visibility.
        dmRender::SubmitRenderListDispatch(m_Context, dispatch);
        ASSERT_EQ(dmRender::RESULT_OK, dmRender::DrawRenderList(m_Context, 0, 0, &frustum, dmRender::SORT_NONE));
        ASSERT_EQ(frame + 1, state.m_EntriesTested);
        ASSERT_EQ(frame == 1 ? 1u : 2u, context->m_RenderListScratch.m_SortBuffer.Size());
    }

    for (uint32_t i = 0; i < DM_ARRAY_SIZE(items); ++i)
    {
        ASSERT_TRUE(dmRender::DeleteRenderItem(m_Context, items[i]));
    }

    dmRender::UnregisterRenderListDispatch(m_Context, dispatch);
}

// Changing views must recompute visibility for both callback and typed bounds;
// drawing without a frustum restores all items and an empty pass clears old output.
TEST_F(dmRenderTest, PersistentRenderItemVisibilityFollowsEachPass)
{
    dmRender::RenderContext* context = (dmRender::RenderContext*)m_Context;
    CapturedVisibilityState state;
    state.m_Center = Point3(0, 0, 0);
    state.m_EntriesTested = 0;

    dmRender::HRenderItemDispatch dispatch = dmRender::RegisterRenderListDispatch(m_Context, NoopDrawDispatch, CapturedItemVisibility, &state);
    dmRender::HRenderItem items[2];
    for (uint32_t i = 0; i < DM_ARRAY_SIZE(items); ++i)
    {
        items[i] = dmRender::NewRenderItem(m_Context, dispatch, i);
        ASSERT_TRUE(dmRender::SetMaterial(m_Context, items[i], 0));
        ASSERT_TRUE(dmRender::SetWorldTransform(m_Context, items[i], Matrix4::identity()));
        ASSERT_TRUE(dmRender::Enable(m_Context, items[i], true));
    }

    ASSERT_TRUE(dmRender::SetBoundingSphere(m_Context, items[1], Point3(10, 0, 0), 0.5f));

    dmRender::FrustumOptions frusta[2];
    frusta[0].m_Matrix = Matrix4::orthographic(-1, 1, -1, 1, -1, 1);
    frusta[0].m_NumPlanes = dmRender::FRUSTUM_PLANES_ALL;
    frusta[1].m_Matrix = Matrix4::orthographic(9, 11, -1, 1, -1, 1);
    frusta[1].m_NumPlanes = dmRender::FRUSTUM_PLANES_ALL;
    const uint32_t passes[] = { 0, 0, 1, 0, 2, 0, 1, 1 };
    const uint32_t expected_tests[] = { 1, 1, 2, 3, 3, 4, 5, 5 };

    dmRender::RenderListBegin(m_Context);
    dmRender::SubmitRenderListDispatch(m_Context, dispatch);
    dmRender::RenderListEnd(m_Context);

    for (uint32_t pass = 0; pass < DM_ARRAY_SIZE(passes); ++pass)
    {
        uint32_t view = passes[pass];
        const dmRender::FrustumOptions* frustum = view < 2 ? &frusta[view] : 0;
        ASSERT_EQ(dmRender::RESULT_OK, dmRender::DrawRenderList(m_Context, 0, 0, frustum, dmRender::SORT_NONE));
        ASSERT_EQ(expected_tests[pass], state.m_EntriesTested);
        ASSERT_EQ(view < 2 ? 1u : 2u, context->m_RenderListScratch.m_SortBuffer.Size());
        ASSERT_EQ((uint32_t)items[view == 1 ? 1 : 0], context->m_RenderListScratch.m_SortBuffer[0]);
        if (view == 2)
        {
            ASSERT_EQ((uint32_t)items[1], context->m_RenderListScratch.m_SortBuffer[1]);
        }
    }

    // Seed previous pass output. This pass selects nothing and must not retain it.
    dmRender::RenderObject previous_output;
    context->m_RenderObjects.Push(&previous_output);
    frusta[0].m_Matrix = Matrix4::orthographic(99, 101, -1, 1, -1, 1);
    ASSERT_EQ(dmRender::RESULT_OK, dmRender::DrawRenderList(m_Context, 0, 0, &frusta[0], dmRender::SORT_NONE));
    ASSERT_EQ(6u, state.m_EntriesTested);
    ASSERT_TRUE(context->m_RenderListScratch.m_SortBuffer.Empty());
    ASSERT_TRUE(context->m_RenderObjects.Empty());

    for (uint32_t i = 0; i < DM_ARRAY_SIZE(items); ++i)
    {
        ASSERT_TRUE(dmRender::DeleteRenderItem(m_Context, items[i]));
    }

    dmRender::UnregisterRenderListDispatch(m_Context, dispatch);
}

static void TestDrawVisibilityDispatch(dmRender::RenderListDispatchParams const & params)
{
    TestDrawDispatchCtx *ctx = (TestDrawDispatchCtx*) params.m_UserData;
    uint32_t* i;

    switch (params.m_Operation)
    {
        case dmRender::RENDER_LIST_OPERATION_BEGIN:
            ctx->m_BeginCalls++;
            break;
        case dmRender::RENDER_LIST_OPERATION_BATCH:
            ctx->m_BatchCalls++;
            for (i=params.m_Begin;i!=params.m_End;i++)
            {
                if (params.m_Buf[*i].m_MajorOrder != dmRender::RENDER_ORDER_WORLD)
                {
                    // verify strictly increasing order
                    ASSERT_GT(params.m_Buf[*i].m_Order, ctx->m_Order);
                    ctx->m_Order = params.m_Buf[*i].m_Order;
                }
                else
                {
                    // verify strictly increasing z for world entries.
                    ASSERT_GT(params.m_Buf[*i].m_WorldPosition.getZ(), ctx->m_Z);
                    ctx->m_Z = params.m_Buf[*i].m_WorldPosition.getZ();
                    // reset order for the _AFTER_WORLD batch
                    ctx->m_Order = 0;
                }

                ctx->m_EntriesRendered++;

                // verify sequence of things.
                switch (params.m_Buf[*i].m_MajorOrder)
                {
                    case dmRender::RENDER_ORDER_BEFORE_WORLD:
                        ctx->m_DrawnBefore = 1;
                        ASSERT_EQ(ctx->m_DrawnWorld, 0);
                        ASSERT_EQ(ctx->m_DrawnAfter, 0);
                        break;
                    case dmRender::RENDER_ORDER_WORLD:
                        ctx->m_DrawnWorld = 1;
                        ASSERT_EQ(ctx->m_DrawnBefore, 1);
                        ASSERT_EQ(ctx->m_DrawnAfter, 0);
                        break;
                    case dmRender::RENDER_ORDER_AFTER_WORLD:
                        ctx->m_DrawnAfter = 1;
                        ASSERT_EQ(ctx->m_DrawnBefore, 1);
                        ASSERT_EQ(ctx->m_DrawnWorld, 1);
                        break;
                }
            }
            break;
        default:
            ASSERT_EQ(params.m_Operation, dmRender::RENDER_LIST_OPERATION_END);
            ctx->m_EndCalls++;
            break;
    }
}

static void TestDrawVisibility(dmRender::RenderListVisibilityParams const &params)
{
    // Special test to only enable every other render item
    for (uint32_t i = 0; i < params.m_NumEntries; ++i)
    {
        dmRender::RenderListEntry* entry = &params.m_Entries[i];
        bool intersect = dmIntersection::TestFrustumPoint(*params.m_Frustum, entry->m_WorldPosition);
        entry->m_Visibility = intersect ? dmRender::VISIBILITY_FULL : dmRender::VISIBILITY_NONE;
    }
}

struct TestDispatchOperationsCtx
{
    uint32_t                       m_Operations[3];
    uint32_t                       m_EntriesRendered;
    dmRender::RenderListOperation* m_LastOperation;
};

static void TestDispatchOperations(const dmRender::RenderListDispatchParams& params)
{
    TestDispatchOperationsCtx* ctx = (TestDispatchOperationsCtx*)params.m_UserData;
    ASSERT_LE(*ctx->m_LastOperation, params.m_Operation);
    *ctx->m_LastOperation = params.m_Operation;
    ++ctx->m_Operations[params.m_Operation];

    if (params.m_Operation == dmRender::RENDER_LIST_OPERATION_BATCH)
    {
        ASSERT_EQ(1u, ctx->m_Operations[dmRender::RENDER_LIST_OPERATION_BEGIN]);
        ASSERT_NE((dmRender::RenderListEntry*)0, params.m_Buf);
        ASSERT_LT(params.m_Begin, params.m_End);
        ctx->m_EntriesRendered += params.m_End - params.m_Begin;
    }
    else
    {
        ASSERT_EQ((dmRender::RenderListEntry*)0, params.m_Buf);
        ASSERT_EQ((uint32_t*)0, params.m_Begin);
        ASSERT_EQ((uint32_t*)0, params.m_End);
    }
}

// Verifies only dispatches with selected entries receive begin/end, including
// predicate and frustum changes between draws for legacy and retained entries.
// Unmatched predicates must leave visibility untouched. All begins must still
// precede interleaved batches, and all ends follow them.
TEST_F(dmRenderTest, RenderListSkipsEmptyDispatches)
{
    dmGraphics::ShaderDescBuilder shader;
    shader.AddShader(dmGraphics::ShaderDesc::SHADER_TYPE_VERTEX, dmGraphics::ShaderDesc::LANGUAGE_GLSL_SM330, "foo", 3);
    shader.AddShader(dmGraphics::ShaderDesc::SHADER_TYPE_FRAGMENT, dmGraphics::ShaderDesc::LANGUAGE_GLSL_SM330, "foo", 3);
    dmGraphics::HProgram program = dmGraphics::NewProgram(m_GraphicsContext, shader.Get(), 0, 0);
    dmhash_t tags[] = { dmHashString64("dispatch_a"), dmHashString64("dispatch_b"), dmHashString64("unmatched") };
    dmRender::HMaterial materials[2];
    dmRender::Predicate predicates[3] = {};
    for (uint32_t i = 0; i < DM_ARRAY_SIZE(tags); ++i)
    {
        predicates[i].m_Tags[0] = tags[i];
        predicates[i].m_TagCount = 1;
        if (i < DM_ARRAY_SIZE(materials))
        {
            materials[i] = dmRender::NewMaterial(m_Context, program);
            dmRender::SetMaterialTags(materials[i], 1, &tags[i]);
        }
    }

    dmRender::FrustumOptions frustum;
    frustum.m_Matrix = Matrix4::identity();
    frustum.m_NumPlanes = dmRender::FRUSTUM_PLANES_ALL;
    dmRender::FrustumOptions empty_frustum = frustum;
    empty_frustum.m_Matrix = Matrix4::orthographic(200, 210, 200, 210, -1, 1);

    struct DrawCase
    {
        dmRender::HPredicate            m_Predicate;
        const dmRender::FrustumOptions* m_Frustum;
        uint32_t                        m_Entries[4];
        uint32_t                        m_Batches[4];
    };
    const DrawCase draws[] = {
        { 0,              0,              { 2, 1, 1, 0 }, { 2, 1, 1, 0 } },
        { &predicates[0], 0,              { 2, 0, 1, 0 }, { 1, 0, 1, 0 } },
        { &predicates[1], 0,              { 0, 1, 0, 0 }, { 0, 1, 0, 0 } },
        { &predicates[0], &frustum,       { 2, 0, 0, 0 }, { 1, 0, 0, 0 } },
        { 0,              &frustum,       { 2, 1, 0, 0 }, { 2, 1, 0, 0 } },
        { 0,              0,              { 2, 1, 1, 0 }, { 2, 1, 1, 0 } },
        { &predicates[2], 0,              { 0, 0, 0, 0 }, { 0, 0, 0, 0 } },
        { &predicates[2], &frustum,       { 0, 0, 0, 0 }, { 0, 0, 0, 0 } },
        { 0,              &empty_frustum, { 0, 0, 0, 0 }, { 0, 0, 0, 0 } },
        { &predicates[0], &frustum,       { 2, 0, 0, 0 }, { 1, 0, 0, 0 } },
    };

    for (uint32_t retained = 0; retained < 2; ++retained)
    {
        TestDispatchOperationsCtx contexts[4];
        dmRender::HRenderItemDispatch dispatches[4];
        dmRender::HRenderItem items[4];
        dmRender::RenderListBegin(m_Context);
        for (uint32_t i = 0; i < DM_ARRAY_SIZE(dispatches); ++i)
        {
            if (retained)
            {
                dispatches[i] = dmRender::RegisterRenderListDispatch(m_Context, TestDispatchOperations, TestDrawVisibility, &contexts[i]);
                dmRender::SubmitRenderListDispatch(m_Context, dispatches[i]);
            }
            else
            {
                dispatches[i] = dmRender::RenderListMakeDispatch(m_Context, TestDispatchOperations, TestDrawVisibility, &contexts[i]);
            }
        }

        dmRender::RenderListEntry* entries = retained ? 0 : dmRender::RenderListAlloc(m_Context, DM_ARRAY_SIZE(items));
        const uint32_t entry_dispatches[] = { 0, 1, 0, 2 };
        for (uint32_t i = 0; i < DM_ARRAY_SIZE(items); ++i)
        {
            uint32_t dispatch = entry_dispatches[i];
            dmRender::HMaterial material = materials[i == 1 ? 1 : 0];
            Point3 position(i == 3 ? 100.0f : 0.0f, 0, 0);
            if (retained)
            {
                items[i] = dmRender::NewRenderItem(m_Context, dispatches[dispatch], i);
                ASSERT_TRUE(dmRender::SetMaterial(m_Context, items[i], material));
                ASSERT_TRUE(dmRender::SetOrder(m_Context, items[i], dmRender::RENDER_ORDER_BEFORE_WORLD, i));
                ASSERT_TRUE(dmRender::SetBoundingSphere(m_Context, items[i], position, 0.1f));
                ASSERT_TRUE(dmRender::Enable(m_Context, items[i], true));
            }
            else
            {
                entries[i].m_Dispatch = dispatches[dispatch];
                entries[i].m_TagListKey = dmRender::GetMaterialTagListKey(material);
                entries[i].m_MajorOrder = dmRender::RENDER_ORDER_BEFORE_WORLD;
                entries[i].m_Order = i;
                entries[i].m_WorldPosition = position;
            }
        }
        if (!retained)
        {
            dmRender::RenderListSubmit(m_Context, entries, entries + DM_ARRAY_SIZE(items));
        }
        dmRender::RenderListEnd(m_Context);

        for (uint32_t pass = 0; pass < DM_ARRAY_SIZE(draws); ++pass)
        {
            const DrawCase& draw = draws[pass];
            dmRender::RenderListOperation last_operation = dmRender::RENDER_LIST_OPERATION_BEGIN;
            memset(contexts, 0, sizeof(contexts));
            for (uint32_t i = 0; i < DM_ARRAY_SIZE(contexts); ++i)
            {
                contexts[i].m_LastOperation = &last_operation;
            }

            uint32_t visibility_hashes[DM_ARRAY_SIZE(items)];
            dmRender::RenderContext* context = (dmRender::RenderContext*)m_Context;
            if (draw.m_Predicate == &predicates[2])
            {
                for (uint32_t i = 0; i < DM_ARRAY_SIZE(items); ++i)
                {
                    uint32_t index = retained ? (uint32_t)items[i] : context->m_PersistentRenderItems.Size() + i;
                    visibility_hashes[i] = context->m_RenderList[index].m_FrustumHash;
                }
            }

            ASSERT_EQ(dmRender::RESULT_OK, dmRender::DrawRenderList(m_Context, draw.m_Predicate, 0, draw.m_Frustum, dmRender::SORT_BACK_TO_FRONT));
            if (draw.m_Predicate == &predicates[2])
            {
                ASSERT_EQ(0u, context->m_RenderListScratch.m_SortBuffer.Size());
                for (uint32_t i = 0; i < DM_ARRAY_SIZE(items); ++i)
                {
                    uint32_t index = retained ? (uint32_t)items[i] : context->m_PersistentRenderItems.Size() + i;
                    ASSERT_EQ(visibility_hashes[i], context->m_RenderList[index].m_FrustumHash);
                }
            }

            for (uint32_t i = 0; i < DM_ARRAY_SIZE(contexts); ++i)
            {
                uint32_t expected_calls = draw.m_Entries[i] ? 1 : 0;
                ASSERT_EQ(expected_calls, contexts[i].m_Operations[dmRender::RENDER_LIST_OPERATION_BEGIN]);
                ASSERT_EQ(draw.m_Batches[i], contexts[i].m_Operations[dmRender::RENDER_LIST_OPERATION_BATCH]);
                ASSERT_EQ(expected_calls, contexts[i].m_Operations[dmRender::RENDER_LIST_OPERATION_END]);
                ASSERT_EQ(draw.m_Entries[i], contexts[i].m_EntriesRendered);
            }
        }
        if (retained)
        {
            for (uint32_t i = 0; i < DM_ARRAY_SIZE(items); ++i)
            {
                ASSERT_TRUE(dmRender::DeleteRenderItem(m_Context, items[i]));
            }
            for (uint32_t i = 0; i < DM_ARRAY_SIZE(dispatches); ++i)
            {
                dmRender::UnregisterRenderListDispatch(m_Context, dispatches[i]);
            }
        }
    }
    for (uint32_t i = 0; i < DM_ARRAY_SIZE(materials); ++i)
    {
        dmRender::DeleteMaterial(m_Context, materials[i]);
    }
    dmGraphics::DeleteProgram(m_GraphicsContext, program);
}

TEST_F(dmRenderTest, TestRenderListCulling)
{
    dmVMath::Matrix4 view = dmVMath::Matrix4::identity();
    dmVMath::Matrix4 proj = dmVMath::Matrix4::orthographic(0.0f, WIDTH, 0.0f, HEIGHT, -1.0f, 1.0f);
    dmRender::SetViewMatrix(m_Context, view);
    dmRender::SetProjectionMatrix(m_Context, proj);

    const uint32_t num_x = 8;
    const uint32_t num_y = 8;
    const uint32_t n = num_y * num_y;

    const dmRender::RenderOrder majors[3] = {
        dmRender::RENDER_ORDER_BEFORE_WORLD,
        dmRender::RENDER_ORDER_WORLD,
        dmRender::RENDER_ORDER_AFTER_WORLD
    };

    uint32_t            num_rendered[2] = {};
    dmVMath::Matrix4*   frustum_matrices[2] = {};
    uint32_t num_cases = DM_ARRAY_SIZE(frustum_matrices);

    frustum_matrices[0]     = 0;            // testing no frustum culling
    num_rendered[0]         = n;            // expecting all items to be rendered

    dmVMath::Matrix4 view_proj = proj * view;
    frustum_matrices[1]     = &view_proj;
    num_rendered[1]         = 5*5;          // Testing the function by setting every other entry as visible

    float step_x = WIDTH / num_x * 2;
    float step_y = HEIGHT / num_y * 2;

    for (uint32_t c = 0; c < num_cases; ++c)
    {
        TestDrawDispatchCtx ctx;
        memset(&ctx, 0x00, sizeof(TestDrawDispatchCtx));

        dmRender::RenderListBegin(m_Context);

        uint8_t dispatch1 = dmRender::RenderListMakeDispatch(m_Context, TestDrawVisibilityDispatch, TestDrawVisibility, &ctx);
        uint8_t dispatch2 = dmRender::RenderListMakeDispatch(m_Context, TestDrawVisibilityDispatch, TestDrawVisibility, &ctx);

        dmRender::RenderListEntry* out = dmRender::RenderListAlloc(m_Context, n);

        for (uint32_t y = 0; y < num_y; ++y)
        {
            for (uint32_t x = 0; x < num_x; ++x)
            {
                uint32_t i = y * num_x + x;

                dmRender::RenderListEntry & entry = out[i];
                bool group1 = i < (n/2);
                entry.m_WorldPosition = Point3(x * step_x, y * step_y, group1 ? i : (i*100 + i));
                entry.m_MajorOrder = majors[i % 3];
                entry.m_MinorOrder = 0;
                entry.m_TagListKey = 0;
                entry.m_Order = i+1;
                entry.m_BatchKey = group1 ? 1 : 2;
                entry.m_Dispatch = group1 ? dispatch1 : dispatch2;
                entry.m_UserData = 0;
                entry.m_Visibility = dmRender::VISIBILITY_NONE;
            }
        }

        dmRender::RenderListSubmit(m_Context, out, out + n);
        dmRender::RenderListEnd(m_Context);

        if (frustum_matrices[c])
        {
            dmRender::FrustumOptions frustum_options;
            frustum_options.m_Matrix = *frustum_matrices[c];
            frustum_options.m_NumPlanes = dmRender::FRUSTUM_PLANES_SIDES;
            dmRender::DrawRenderList(m_Context, 0, 0, &frustum_options, dmRender::SORT_BACK_TO_FRONT);
        }
        else
        {
            dmRender::DrawRenderList(m_Context, 0, 0, 0, dmRender::SORT_BACK_TO_FRONT);
        }

        ASSERT_EQ(ctx.m_BeginCalls, 2);
        ASSERT_GT(ctx.m_BatchCalls, 2);
        ASSERT_EQ(ctx.m_EntriesRendered, num_rendered[c]);
        ASSERT_EQ(ctx.m_EndCalls, 2);
    }
}

struct FrustumCullDedupTestCtx
{
    uint32_t m_VisibilityEntryProcessCount;
};

static void CountingTestDrawVisibility(dmRender::RenderListVisibilityParams const &params)
{
    FrustumCullDedupTestCtx* ctx = (FrustumCullDedupTestCtx*)params.m_UserData;
    ASSERT_NE(ctx, (FrustumCullDedupTestCtx*)0);
    ctx->m_VisibilityEntryProcessCount += params.m_NumEntries;
    TestDrawVisibility(params);
}

TEST_F(dmRenderTest, TestRenderListFrustumCullDeduplication)
{
    dmVMath::Matrix4 view = dmVMath::Matrix4::identity();
    dmVMath::Matrix4 proj = dmVMath::Matrix4::orthographic(0.0f, WIDTH, 0.0f, HEIGHT, -1.0f, 1.0f);
    dmRender::SetViewMatrix(m_Context, view);
    dmRender::SetProjectionMatrix(m_Context, proj);

    dmVMath::Matrix4 view_proj = proj * view;
    dmRender::FrustumOptions frustum_options;
    frustum_options.m_Matrix = view_proj;
    frustum_options.m_NumPlanes = dmRender::FRUSTUM_PLANES_SIDES;

    FrustumCullDedupTestCtx test_ctx;
    memset(&test_ctx, 0, sizeof(test_ctx));

    const uint32_t n = 16;
    dmRender::RenderListBegin(m_Context);
    uint8_t dispatch = dmRender::RenderListMakeDispatch(m_Context, NoopDrawDispatch, CountingTestDrawVisibility, &test_ctx);
    dmRender::RenderListEntry* out = dmRender::RenderListAlloc(m_Context, n);
    for (uint32_t i = 0; i < n; ++i)
    {
        dmRender::RenderListEntry& entry = out[i];
        entry.m_WorldPosition = Point3((float)i * 10.f, 0.f, (float)(i + 1));
        entry.m_MajorOrder = dmRender::RENDER_ORDER_WORLD;
        entry.m_MinorOrder = 0;
        entry.m_TagListKey = 0;
        entry.m_Order = i + 1;
        entry.m_BatchKey = 1;
        entry.m_Dispatch = dispatch;
        entry.m_UserData = 0;
    }

    dmRender::RenderListSubmit(m_Context, out, out + n);
    dmRender::RenderListEnd(m_Context);

    // First frustum draw: every entry is uncached, visibility runs for all n entries.
    dmRender::DrawRenderList(m_Context, 0, 0, &frustum_options, dmRender::SORT_BACK_TO_FRONT);
    const uint32_t after_first = test_ctx.m_VisibilityEntryProcessCount;
    ASSERT_EQ(after_first, n);

    // Same frustum and list size: culling is skipped for existing entries (counter unchanged).
    dmRender::DrawRenderList(m_Context, 0, 0, &frustum_options, dmRender::SORT_BACK_TO_FRONT);
    ASSERT_EQ(test_ctx.m_VisibilityEntryProcessCount, after_first);

    const uint32_t k = 4;
    dmRender::RenderListEntry* extra = dmRender::RenderListAlloc(m_Context, k);
    for (uint32_t i = 0; i < k; ++i)
    {
        dmRender::RenderListEntry& entry = extra[i];
        entry.m_WorldPosition = Point3((float)(n + i) * 10.f, 100.f, (float)(n + i + 1));
        entry.m_MajorOrder = dmRender::RENDER_ORDER_WORLD;
        entry.m_MinorOrder = 0;
        entry.m_TagListKey = 0;
        entry.m_Order = n + i + 1;
        entry.m_BatchKey = 1;
        entry.m_Dispatch = dispatch;
        entry.m_UserData = 0;
    }
    dmRender::RenderListSubmit(m_Context, extra, extra + k);

    // List grew: only the k new entries run visibility; original n stay skipped (counter += k).
    dmRender::DrawRenderList(m_Context, 0, 0, &frustum_options, dmRender::SORT_BACK_TO_FRONT);
    ASSERT_EQ(test_ctx.m_VisibilityEntryProcessCount, after_first + k);

    frustum_options.m_NumPlanes = dmRender::FRUSTUM_PLANES_ALL;
    // Different frustum key (plane count): all n+k entries must be culled again.
    dmRender::DrawRenderList(m_Context, 0, 0, &frustum_options, dmRender::SORT_BACK_TO_FRONT);
    const uint32_t total_after_plane_change = (n + k) * 2;
    ASSERT_EQ(test_ctx.m_VisibilityEntryProcessCount, total_after_plane_change);

    // No frustum: every render list entry is forced to VISIBILITY_FULL (asserted below).
    dmRender::DrawRenderList(m_Context, 0, 0, 0, dmRender::SORT_BACK_TO_FRONT);

    dmRender::RenderContext* rc = (dmRender::RenderContext*)m_Context;
    const uint32_t total_entries = n + k;
    ASSERT_EQ(rc->m_RenderList.Size(), total_entries);
    for (uint32_t i = 0; i < total_entries; ++i)
    {
        ASSERT_EQ(rc->m_RenderList[i].m_Visibility, dmRender::VISIBILITY_FULL);
    }
}

struct TestRenderListOrderDispatchCtx
{
    int m_BeginCalls;
    int m_BatchCalls;
    int m_EndCalls;
    int m_EntriesRendered;
    int m_Order;
    int m_MajorOrder;
    float m_Z;
};

static void TestRenderListOrderDispatch(dmRender::RenderListDispatchParams const & params)
{
    TestRenderListOrderDispatchCtx *ctx = (TestRenderListOrderDispatchCtx*) params.m_UserData;
    uint32_t* i;
    switch (params.m_Operation)
    {
        case dmRender::RENDER_LIST_OPERATION_BEGIN:
            ASSERT_EQ(ctx->m_BatchCalls, 0);
            ASSERT_EQ(ctx->m_EndCalls, 0);
            ctx->m_BeginCalls++;
            break;
        case dmRender::RENDER_LIST_OPERATION_BATCH:
            ASSERT_EQ(ctx->m_BeginCalls, 1);
            ASSERT_EQ(ctx->m_EndCalls, 0);
            ctx->m_BatchCalls++;

            for ( i=params.m_Begin; i != params.m_End; ++i, ++ctx->m_MajorOrder)
            {
                // major order, sequential (world before, world, after) indpenendent of minor order
                ASSERT_EQ(ctx->m_MajorOrder, params.m_Buf[*i].m_MajorOrder);
                 // verify strictly increasing z for world entries.
                 ASSERT_GT(params.m_Buf[*i].m_WorldPosition.getZ(), ctx->m_Z);
                 ctx->m_Z = params.m_Buf[*i].m_WorldPosition.getZ();
                 ctx->m_Order = params.m_Buf[*i].m_Order;
             }
             ctx->m_EntriesRendered++;
            break;
        default:
            ASSERT_EQ(params.m_Operation, dmRender::RENDER_LIST_OPERATION_END);
            ASSERT_EQ(ctx->m_BeginCalls, 1);
            ASSERT_EQ(ctx->m_EndCalls, 0);
            ctx->m_EndCalls++;
            break;
    }
}

TEST_F(dmRenderTest, TestRenderListOrder)
{
    // Test order (sort), major order and minor order integrity and minor order breaking batching
    TestRenderListOrderDispatchCtx ctx;
    memset(&ctx, 0x00, sizeof(TestRenderListOrderDispatchCtx));

    dmVMath::Matrix4 view = dmVMath::Matrix4::identity();
    dmVMath::Matrix4 proj = dmVMath::Matrix4::orthographic(0.0f, WIDTH, 0.0f, HEIGHT, 0.1f, 1.0f);
    dmRender::SetViewMatrix(m_Context, view);
    dmRender::SetProjectionMatrix(m_Context, proj);

    dmRender::RenderListBegin(m_Context);
    uint8_t dispatch = dmRender::RenderListMakeDispatch(m_Context, TestRenderListOrderDispatch, 0, &ctx);

    const uint32_t n = 3;
    const uint32_t orders[n] = {  99997,99998,99999 };
    const uint32_t major_orders[n] = {
        dmRender::RENDER_ORDER_BEFORE_WORLD,
        dmRender::RENDER_ORDER_WORLD,
        dmRender::RENDER_ORDER_AFTER_WORLD
    };
    const uint32_t minor_orders[n] = { 0,1,1 };

    dmRender::RenderListEntry* out = dmRender::RenderListAlloc(m_Context, n);
    for (uint32_t i=0;i!=n;i++)
    {
        dmRender::RenderListEntry & entry = out[i];
        entry.m_WorldPosition = Point3(0,0,orders[i]);
        entry.m_MajorOrder = major_orders[i];
        entry.m_MinorOrder = 0;
        entry.m_TagListKey = 0;
        entry.m_Order = orders[i];
        entry.m_BatchKey = 0;
        entry.m_Dispatch = dispatch;
        entry.m_UserData = 0;
    }
    dmRender::RenderListSubmit(m_Context, out, out + n);
    dmRender::RenderListEnd(m_Context);
    dmRender::DrawRenderList(m_Context, 0, 0, 0, dmRender::SORT_BACK_TO_FRONT);
    ASSERT_EQ(ctx.m_BeginCalls, 1);
    ASSERT_EQ(ctx.m_BatchCalls, 1);
    ASSERT_EQ(ctx.m_EntriesRendered, 1);
    ASSERT_EQ(ctx.m_EndCalls, 1);
    ASSERT_EQ(ctx.m_Order, orders[2]); // highest after world entry
    ASSERT_EQ(ctx.m_Z, orders[2]);

    dmRender::RenderListBegin(m_Context);
    memset(&ctx, 0x00, sizeof(TestRenderListOrderDispatchCtx));
    dispatch = dmRender::RenderListMakeDispatch(m_Context, TestRenderListOrderDispatch, 0, &ctx);
    out = dmRender::RenderListAlloc(m_Context, n);
    for (uint32_t i=0;i!=n;i++)
    {
        dmRender::RenderListEntry & entry = out[i];
        entry.m_WorldPosition = Point3(0,0,orders[i]);
        entry.m_MajorOrder = major_orders[i];
        entry.m_MinorOrder = minor_orders[i];
        entry.m_TagListKey = 0;
        entry.m_Order = orders[i];
        entry.m_BatchKey = 0;
        entry.m_Dispatch = dispatch;
        entry.m_UserData = 0;
    }
    dmRender::RenderListSubmit(m_Context, out, out + n);
    dmRender::RenderListEnd(m_Context);
    dmRender::DrawRenderList(m_Context, 0, 0, 0, dmRender::SORT_BACK_TO_FRONT);
    ASSERT_EQ(ctx.m_BeginCalls, 1);
    ASSERT_EQ(ctx.m_BatchCalls, 2);
    ASSERT_EQ(ctx.m_EntriesRendered, 2);
    ASSERT_EQ(ctx.m_EndCalls, 1);
    ASSERT_EQ(ctx.m_Order, orders[2]);
    ASSERT_EQ(ctx.m_Z, orders[2]);
}

TEST_F(dmRenderTest, TestRenderListDebug)
{
    // Test submitting debug drawing when there is no other drawing going on

    // See DEF-1475 Crash: Physics debug with one GO containing collision object crashes engine
    //
    //   Reason: Render system failed to set Capacity properly to account for debug
    //           render objects being flushed in during render.

    dmVMath::Matrix4 view = dmVMath::Matrix4::identity();
    dmVMath::Matrix4 proj = dmVMath::Matrix4::orthographic(0.0f, WIDTH, 0.0f, HEIGHT, 0.1f, 1.0f);
    dmRender::SetViewMatrix(m_Context, view);
    dmRender::SetProjectionMatrix(m_Context, proj);

    dmRender::RenderListBegin(m_Context);
    dmRender::Square2d(m_Context, 0, 0, 100, 100, Vector4(0,0,0,0));
    dmRender::RenderListEnd(m_Context);

    dmRender::DrawRenderList(m_Context, 0, 0, 0, dmRender::SORT_BACK_TO_FRONT);
    dmRender::DrawDebug3d(m_Context, 0);
}

static void InitializeTestDebugRenderer(dmRender::HRenderContext context)
{
    dmGraphics::ShaderDescBuilder shader_desc;
    shader_desc.AddShader(dmGraphics::ShaderDesc::SHADER_TYPE_VERTEX, dmGraphics::ShaderDesc::LANGUAGE_GLSL_SM330, "foo", 3);
    shader_desc.AddShader(dmGraphics::ShaderDesc::SHADER_TYPE_FRAGMENT, dmGraphics::ShaderDesc::LANGUAGE_GLSL_SM330, "foo", 3);
    dmArray<uint8_t> shader_data;
    ASSERT_EQ(dmDDF::RESULT_OK, dmDDF::SaveMessageToArray(shader_desc.Get(), dmGraphics::ShaderDesc::m_DDFDescriptor, shader_data));
    dmRender::InitializeDebugRenderer(context, 256, shader_data.Begin(), shader_data.Size());
}

// Failed vertex buffer creation must leave debug drawing and teardown safe with no renderer resources.
TEST_F(dmRenderTest, DebugRendererDisabledOnBufferFailure)
{
    dmGraphics::TestSetBufferCreationFailures(m_GraphicsContext, true, false);
    InitializeTestDebugRenderer(m_Context);
    dmGraphics::TestSetBufferCreationFailures(m_GraphicsContext, false, false);

    ASSERT_EQ((dmRender::HRenderContext) 0, m_Context->m_DebugRenderer.m_RenderContext);
    dmRender::Line2D(m_Context, 0, 0, 10, 10, Vector4(1), Vector4(1));
    ASSERT_EQ(dmRender::RESULT_INVALID_CONTEXT, dmRender::DrawDebug3d(m_Context, 0));
    ASSERT_EQ(0u, m_Context->m_RenderObjects.Size());
}

// Faces must precede outlines even when a line-only frame allocated its persistent item first.
TEST_F(dmRenderTest, DebugFacesBeforeLinesAfterLazyAllocation)
{
    InitializeTestDebugRenderer(m_Context);
    dmRender::RenderListBegin(m_Context);
    dmRender::Line2D(m_Context, 0, 0, 10, 10, Vector4(1), Vector4(1));
    dmRender::RenderListEnd(m_Context);
    ASSERT_EQ(dmRender::RESULT_OK, dmRender::DrawDebug3d(m_Context, 0));
    ASSERT_EQ(1U, m_Context->m_RenderObjects.Size());
    ASSERT_EQ(dmGraphics::PRIMITIVE_LINES, m_Context->m_RenderObjects[0]->m_PrimitiveType);

    for (uint32_t frame = 0; frame < 2; ++frame)
    {
        ASSERT_EQ(dmRender::RESULT_OK, dmRender::ClearRenderObjects(m_Context));
        dmRender::RenderListBegin(m_Context);
        dmRender::Square2d(m_Context, 0, 0, 10, 10, Vector4(1));
        dmRender::Line2D(m_Context, 0, 0, 10, 10, Vector4(1), Vector4(1));
        dmRender::RenderListEnd(m_Context);
        for (uint32_t pass = 0; pass < 2; ++pass)
        {
            ASSERT_EQ(dmRender::RESULT_OK, dmRender::DrawDebug3d(m_Context, 0));
            ASSERT_EQ(2U, m_Context->m_RenderObjects.Size());
            ASSERT_EQ(dmGraphics::PRIMITIVE_TRIANGLES, m_Context->m_RenderObjects[0]->m_PrimitiveType);
            ASSERT_EQ(dmGraphics::PRIMITIVE_LINES, m_Context->m_RenderObjects[1]->m_PrimitiveType);
        }
    }
}

// Verifies that empty and unrelated passes do not upload debug geometry, and repeated debug draws reuse it.
// Each upload must resize the buffer once without a redundant zero-sized update.
TEST_F(dmRenderTest, DebugGeometryUploadDeferred)
{
    InitializeTestDebugRenderer(m_Context);
    dmGraphics::HVertexBuffer vertex_buffer = (dmGraphics::HVertexBuffer) m_Context->m_DebugRenderer.m_VertexBuffer;
    dmRender::Predicate unrelated_predicate = {};
    unrelated_predicate.m_Tags[0] = dmHashString64("unrelated");
    unrelated_predicate.m_TagCount = 1;

    dmRender::RenderListBegin(m_Context);
    dmRender::RenderListEnd(m_Context);
    ASSERT_EQ(dmRender::RESULT_OK, dmRender::DrawDebug3d(m_Context, 0));
    ASSERT_EQ(0U, dmGraphics::TestGetVertexBufferUploads(vertex_buffer).m_DataSetCount);
    ASSERT_EQ(0U, dmGraphics::TestGetVertexBufferUploads(vertex_buffer).m_SubDataSetCount);

    dmRender::Square2d(m_Context, 0, 0, 100, 100, Vector4(1, 0, 0, 1));
    dmRender::Line3D(m_Context, Point3(1, 2, 3), Point3(4, 5, 6), Vector4(0, 1, 0, 1), Vector4(0, 0, 1, 1));
    ASSERT_EQ(dmRender::RESULT_OK, dmRender::DrawRenderList(m_Context, &unrelated_predicate, 0, 0, dmRender::SORT_BACK_TO_FRONT));
    ASSERT_EQ(0U, dmGraphics::TestGetVertexBufferUploads(vertex_buffer).m_DataSetCount);
    ASSERT_EQ(0U, dmGraphics::TestGetVertexBufferUploads(vertex_buffer).m_SubDataSetCount);

    ASSERT_EQ(dmRender::RESULT_OK, dmRender::DrawDebug3d(m_Context, 0));
    ASSERT_EQ(2U, m_Context->m_RenderObjects.Size());
    ASSERT_EQ(1U, dmGraphics::TestGetVertexBufferUploads(vertex_buffer).m_DataSetCount);
    ASSERT_EQ(2U, dmGraphics::TestGetVertexBufferUploads(vertex_buffer).m_SubDataSetCount);
    ASSERT_EQ((uint64_t)(8 * 2 * sizeof(Vector4)), dmGraphics::TestGetVertexBufferUploads(vertex_buffer).m_SubDataSetBytes);
    const uint32_t data_set_count = dmGraphics::TestGetVertexBufferUploads(vertex_buffer).m_DataSetCount;

    for (uint32_t i = 0; i < 3; ++i)
    {
        ASSERT_EQ(dmRender::RESULT_OK, dmRender::DrawRenderList(m_Context, &unrelated_predicate, 0, 0, dmRender::SORT_BACK_TO_FRONT));
        ASSERT_EQ(dmRender::RESULT_OK, dmRender::DrawDebug3d(m_Context, 0));
        ASSERT_EQ(2U, m_Context->m_RenderObjects.Size());
        ASSERT_EQ(data_set_count, dmGraphics::TestGetVertexBufferUploads(vertex_buffer).m_DataSetCount);
        ASSERT_EQ(2U, dmGraphics::TestGetVertexBufferUploads(vertex_buffer).m_SubDataSetCount);
        ASSERT_EQ((uint64_t)(8 * 2 * sizeof(Vector4)), dmGraphics::TestGetVertexBufferUploads(vertex_buffer).m_SubDataSetBytes);
    }
}

// Verifies that geometry added between passes is uploaded before drawing, including shifted line offsets.
TEST_F(dmRenderTest, DebugGeometryAddedBetweenPasses)
{
    InitializeTestDebugRenderer(m_Context);
    dmRender::DebugRenderer& debug_renderer = m_Context->m_DebugRenderer;
    dmGraphics::HVertexBuffer vertex_buffer = (dmGraphics::HVertexBuffer) debug_renderer.m_VertexBuffer;
    const uint32_t vertex_stride = 2 * sizeof(Vector4);

    dmRender::RenderListBegin(m_Context);
    dmRender::Line3D(m_Context, Point3(1, 2, 3), Point3(4, 5, 6), Vector4(1, 0, 0, 1), Vector4(0, 1, 0, 1));
    dmRender::RenderListEnd(m_Context);
    ASSERT_EQ(dmRender::RESULT_OK, dmRender::DrawDebug3d(m_Context, 0));
    ASSERT_EQ(1U, dmGraphics::TestGetVertexBufferUploads(vertex_buffer).m_DataSetCount);
    ASSERT_EQ((uint64_t)(2 * vertex_stride), dmGraphics::TestGetVertexBufferUploads(vertex_buffer).m_SubDataSetBytes);

    Point3 triangle[3] = {Point3(10, 0, 0), Point3(0, 10, 0), Point3(0, 0, 10)};
    dmRender::Triangle3d(m_Context, triangle, Vector4(0, 0, 1, 1));
    dmRender::Predicate unrelated_predicate = {};
    unrelated_predicate.m_Tags[0] = dmHashString64("unrelated");
    unrelated_predicate.m_TagCount = 1;
    ASSERT_EQ(dmRender::RESULT_OK, dmRender::DrawRenderList(m_Context, &unrelated_predicate, 0, 0, dmRender::SORT_BACK_TO_FRONT));
    ASSERT_EQ(1U, dmGraphics::TestGetVertexBufferUploads(vertex_buffer).m_DataSetCount);
    ASSERT_EQ((uint64_t)(2 * vertex_stride), dmGraphics::TestGetVertexBufferUploads(vertex_buffer).m_SubDataSetBytes);

    dmRender::Line2D(m_Context, 20, 30, 40, 50, Vector4(1, 1, 0, 1), Vector4(0, 1, 1, 1));
    ASSERT_EQ(dmRender::RESULT_OK, dmRender::DrawDebug3d(m_Context, 0));
    ASSERT_EQ(2U, m_Context->m_RenderObjects.Size());
    ASSERT_EQ(2U, dmGraphics::TestGetVertexBufferUploads(vertex_buffer).m_DataSetCount);
    ASSERT_EQ((uint64_t)((2 + 7) * vertex_stride), dmGraphics::TestGetVertexBufferUploads(vertex_buffer).m_SubDataSetBytes);

    const dmRender::DebugRenderTypeData& faces = debug_renderer.m_TypeData[dmRender::DEBUG_RENDER_TYPE_FACE_3D];
    const dmRender::DebugRenderTypeData& lines = debug_renderer.m_TypeData[dmRender::DEBUG_RENDER_TYPE_LINE_3D];
    ASSERT_EQ(0U, faces.m_RenderObject.m_VertexStart);
    ASSERT_EQ(3U, faces.m_RenderObject.m_VertexCount);
    ASSERT_EQ(3U, lines.m_RenderObject.m_VertexStart);
    ASSERT_EQ(4U, lines.m_RenderObject.m_VertexCount);
    ASSERT_EQ(0, memcmp(dmGraphics::TestGetVertexBufferData(vertex_buffer), faces.m_ClientBuffer, 3 * vertex_stride));
    ASSERT_EQ(0, memcmp(dmGraphics::TestGetVertexBufferData(vertex_buffer) + 3 * vertex_stride, lines.m_ClientBuffer, 4 * vertex_stride));

    const uint32_t data_set_count = dmGraphics::TestGetVertexBufferUploads(vertex_buffer).m_DataSetCount;
    ASSERT_EQ(dmRender::RESULT_OK, dmRender::DrawDebug3d(m_Context, 0));
    ASSERT_EQ(2U, m_Context->m_RenderObjects.Size());
    ASSERT_EQ(data_set_count, dmGraphics::TestGetVertexBufferUploads(vertex_buffer).m_DataSetCount);
    ASSERT_EQ((uint64_t)((2 + 7) * vertex_stride), dmGraphics::TestGetVertexBufferUploads(vertex_buffer).m_SubDataSetBytes);
}

// Verifies that a new frame with the same vertex count uploads fresh data and empty frames do not upload.
TEST_F(dmRenderTest, DebugGeometryUploadResetPerFrame)
{
    InitializeTestDebugRenderer(m_Context);
    dmRender::DebugRenderer& debug_renderer = m_Context->m_DebugRenderer;
    dmGraphics::HVertexBuffer vertex_buffer = (dmGraphics::HVertexBuffer) debug_renderer.m_VertexBuffer;
    const uint32_t vertex_stride = 2 * sizeof(Vector4);

    dmRender::RenderListBegin(m_Context);
    dmRender::Line3D(m_Context, Point3(1, 2, 3), Point3(4, 5, 6), Vector4(1, 0, 0, 1), Vector4(0, 1, 0, 1));
    dmRender::RenderListEnd(m_Context);
    ASSERT_EQ(dmRender::RESULT_OK, dmRender::DrawDebug3d(m_Context, 0));
    ASSERT_EQ(1U, dmGraphics::TestGetVertexBufferUploads(vertex_buffer).m_DataSetCount);
    const uint32_t data_set_count = dmGraphics::TestGetVertexBufferUploads(vertex_buffer).m_DataSetCount;
    ASSERT_EQ((uint64_t)(2 * vertex_stride), dmGraphics::TestGetVertexBufferUploads(vertex_buffer).m_SubDataSetBytes);

    ASSERT_EQ(dmRender::RESULT_OK, dmRender::ClearRenderObjects(m_Context));
    dmRender::RenderListBegin(m_Context);
    dmRender::RenderListEnd(m_Context);
    ASSERT_EQ(dmRender::RESULT_OK, dmRender::DrawDebug3d(m_Context, 0));
    ASSERT_EQ(0U, m_Context->m_RenderObjects.Size());
    ASSERT_EQ(data_set_count, dmGraphics::TestGetVertexBufferUploads(vertex_buffer).m_DataSetCount);
    ASSERT_EQ((uint64_t)(2 * vertex_stride), dmGraphics::TestGetVertexBufferUploads(vertex_buffer).m_SubDataSetBytes);

    dmRender::Line3D(m_Context, Point3(7, 8, 9), Point3(10, 11, 12), Vector4(0, 0, 1, 1), Vector4(1, 1, 0, 1));
    ASSERT_EQ(dmRender::RESULT_OK, dmRender::DrawDebug3d(m_Context, 0));
    ASSERT_EQ(1U, m_Context->m_RenderObjects.Size());
    ASSERT_EQ(2U, dmGraphics::TestGetVertexBufferUploads(vertex_buffer).m_DataSetCount);
    ASSERT_EQ((uint64_t)(4 * vertex_stride), dmGraphics::TestGetVertexBufferUploads(vertex_buffer).m_SubDataSetBytes);
    ASSERT_EQ(0, memcmp(dmGraphics::TestGetVertexBufferData(vertex_buffer), debug_renderer.m_TypeData[dmRender::DEBUG_RENDER_TYPE_LINE_3D].m_ClientBuffer, 2 * vertex_stride));
}

struct TestSortFrontToBackCtx
{
    int   m_BeginCalls;
    int   m_BatchCalls;
    int   m_EndCalls;
    float m_LastZ;
    int   m_Count;
};

static void TestSortFrontToBackDispatch(dmRender::RenderListDispatchParams const & params)
{
    TestSortFrontToBackCtx* ctx = (TestSortFrontToBackCtx*) params.m_UserData;
    switch (params.m_Operation)
    {
        case dmRender::RENDER_LIST_OPERATION_BEGIN:
            ctx->m_BeginCalls++;
            break;
        case dmRender::RENDER_LIST_OPERATION_BATCH:
        {
            ctx->m_BatchCalls++;
            for (uint32_t* i = params.m_Begin; i != params.m_End; ++i)
            {
                const dmRender::RenderListEntry& e = params.m_Buf[*i];
                if (e.m_MajorOrder == dmRender::RENDER_ORDER_WORLD)
                {
                    if (ctx->m_Count > 0)
                    {
                        // For FRONT_TO_BACK we expect decreasing world z (relative to the default back-to-front tests)
                        ASSERT_LT(e.m_WorldPosition.getZ(), ctx->m_LastZ);
                    }
                    ctx->m_LastZ = e.m_WorldPosition.getZ();
                    ctx->m_Count++;
                }
            }
        } break;
        default:
            ctx->m_EndCalls++;
            break;
    }
}

TEST_F(dmRenderTest, TestRenderListSortFrontToBack)
{
    // Ensure FRONT_TO_BACK produces the inverse ordering compared to the existing back-to-front behavior
    TestSortFrontToBackCtx ctx = {};
    ctx.m_LastZ = 0.0f;

    dmVMath::Matrix4 view = dmVMath::Matrix4::identity();
    dmVMath::Matrix4 proj = dmVMath::Matrix4::orthographic(0.0f, WIDTH, 0.0f, HEIGHT, 0.1f, 1.0f);
    dmRender::SetViewMatrix(m_Context, view);
    dmRender::SetProjectionMatrix(m_Context, proj);

    dmRender::RenderListBegin(m_Context);
    uint8_t dispatch = dmRender::RenderListMakeDispatch(m_Context, TestSortFrontToBackDispatch, 0, &ctx);

    const uint32_t n = 5;
    const uint32_t orders[n] = { 2, 5, 1, 4, 3 }; // unsorted insertion order

    dmRender::RenderListEntry* out = dmRender::RenderListAlloc(m_Context, n);
    for (uint32_t i = 0; i < n; ++i)
    {
        dmRender::RenderListEntry& e = out[i];
        e.m_WorldPosition = Point3(0, 0, (float)orders[i]);
        e.m_MajorOrder    = dmRender::RENDER_ORDER_WORLD;
        e.m_MinorOrder    = 0;
        e.m_TagListKey    = 0;
        e.m_Order         = orders[i];
        e.m_BatchKey      = 0;
        e.m_Dispatch      = dispatch;
        e.m_UserData      = 0;
    }
    dmRender::RenderListSubmit(m_Context, out, out + n);
    dmRender::RenderListEnd(m_Context);

    dmRender::DrawRenderList(m_Context, 0, 0, 0, dmRender::SORT_FRONT_TO_BACK);

    ASSERT_EQ(ctx.m_BeginCalls, 1);
    ASSERT_EQ(ctx.m_BatchCalls, 1);
    ASSERT_EQ(ctx.m_EndCalls, 1);
    ASSERT_EQ(ctx.m_Count, (int)n);
}

struct TestSortNoneCtx
{
    const uint32_t* m_Expected;
    uint32_t        m_Count;
    uint32_t        m_Index;
};

static void TestSortNoneDispatch(dmRender::RenderListDispatchParams const & params)
{
    TestSortNoneCtx* ctx = (TestSortNoneCtx*) params.m_UserData;
    if (params.m_Operation != dmRender::RENDER_LIST_OPERATION_BATCH)
        return;

    for (uint32_t* i = params.m_Begin; i != params.m_End; ++i)
    {
        const dmRender::RenderListEntry& e = params.m_Buf[*i];
        if (e.m_MajorOrder != dmRender::RENDER_ORDER_WORLD)
            continue;
        ASSERT_LT(ctx->m_Index, ctx->m_Count);
        ASSERT_EQ((uint32_t)e.m_WorldPosition.getZ(), ctx->m_Expected[ctx->m_Index]);
        ctx->m_Index++;
    }
}

TEST_F(dmRenderTest, TestRenderListSortNoneUsesInsertionOrder)
{
    // With SORT_NONE we should iterate entries in insertion order
    const uint32_t expected[] = { 7, 1, 5, 3, 9 };

    TestSortNoneCtx ctx = {};
    ctx.m_Expected = expected;
    ctx.m_Count    = DM_ARRAY_SIZE(expected);
    ctx.m_Index    = 0;

    dmVMath::Matrix4 view = dmVMath::Matrix4::identity();
    dmVMath::Matrix4 proj = dmVMath::Matrix4::orthographic(0.0f, WIDTH, 0.0f, HEIGHT, 0.1f, 1.0f);
    dmRender::SetViewMatrix(m_Context, view);
    dmRender::SetProjectionMatrix(m_Context, proj);

    dmRender::RenderListBegin(m_Context);
    uint8_t dispatch = dmRender::RenderListMakeDispatch(m_Context, TestSortNoneDispatch, 0, &ctx);

    dmRender::RenderListEntry* out = dmRender::RenderListAlloc(m_Context, ctx.m_Count);
    for (uint32_t i = 0; i < ctx.m_Count; ++i)
    {
        dmRender::RenderListEntry& e = out[i];
        e.m_WorldPosition = Point3(0, 0, (float)expected[i]);
        e.m_MajorOrder    = dmRender::RENDER_ORDER_WORLD;
        e.m_MinorOrder    = 0;
        e.m_TagListKey    = 0;
        e.m_Order         = expected[i];
        e.m_BatchKey      = 0;
        e.m_Dispatch      = dispatch;
        e.m_UserData      = 0;
    }

    dmRender::RenderListSubmit(m_Context, out, out + ctx.m_Count);
    dmRender::RenderListEnd(m_Context);

    dmRender::DrawRenderList(m_Context, 0, 0, 0, dmRender::SORT_NONE);

    ASSERT_EQ(ctx.m_Index, ctx.m_Count);
}

// Verify tag sorting keeps submission order within each tag list for sorted and unsorted input.
TEST_F(dmRenderTest, TestRenderListTagSortStableOrder)
{
    const dmhash_t tags[] = { dmHashString64("sort_tag_a"), dmHashString64("sort_tag_b"), dmHashString64("sort_tag_c") };
    uint32_t tag_keys[DM_ARRAY_SIZE(tags)];
    for (uint32_t i = 0; i < DM_ARRAY_SIZE(tags); ++i)
        tag_keys[i] = dmRender::RegisterMaterialTagList(m_Context, 1, &tags[i]);
    std::sort(tag_keys, tag_keys + DM_ARRAY_SIZE(tag_keys));

    // Empty, singleton, equal tags, ordered tags, interleaved tags, and a final inversion.
    const uint32_t counts[] = { 0, 1, 48, 48, 48, 48 };
    for (uint32_t layout = 0; layout < DM_ARRAY_SIZE(counts); ++layout)
    {
        dmRender::RenderListBegin(m_Context);
        uint8_t dispatch = dmRender::RenderListMakeDispatch(m_Context, NoopDrawDispatch, 0, 0);
        uint32_t count = counts[layout];
        dmRender::RenderListEntry* entries = dmRender::RenderListAlloc(m_Context, count);
        for (uint32_t i = 0; i < count; ++i)
        {
            uint32_t tag_index = layout < 3 ? 0 : i / 16;
            if (layout == 4)
                tag_index = (i * 2) % DM_ARRAY_SIZE(tag_keys);
            else if (layout == 5 && i == count - 1)
                tag_index = 0;

            entries[i].m_MajorOrder = dmRender::RENDER_ORDER_AFTER_WORLD;
            entries[i].m_TagListKey = tag_keys[tag_index];
            entries[i].m_Dispatch = dispatch;
        }
        dmRender::RenderListSubmit(m_Context, entries, entries + count);
        dmRender::RenderListEnd(m_Context);
        ASSERT_EQ(dmRender::RESULT_OK, dmRender::DrawRenderList(m_Context, 0, 0, 0, dmRender::SORT_NONE));

        dmRender::RenderContext* context = (dmRender::RenderContext*)m_Context;
        ASSERT_EQ(count, context->m_TransientRenderListIndices.Size());
        uint32_t index = 0;
        for (uint32_t tag = 0; tag < DM_ARRAY_SIZE(tag_keys); ++tag)
        {
            for (uint32_t i = 0; i < count; ++i)
            {
                if (context->m_RenderList[i].m_TagListKey == tag_keys[tag])
                {
                    ASSERT_EQ(i, context->m_TransientRenderListIndices[index]);
                    ++index;
                }
            }
        }
        ASSERT_EQ(count, index);
    }
}

struct TestRenderItemRangeOrder
{
    const uint32_t*    m_Indices;
    dmArray<uint32_t>* m_DrawOrder;
};

static void AppendRenderItemRangeOrder(void* ctx, uint32_t tag_list_key, size_t start, size_t count)
{
    TestRenderItemRangeOrder* order = (TestRenderItemRangeOrder*)ctx;
    order->m_DrawOrder->PushArray(order->m_Indices + start, count);
}

static void AssertRenderItemTagOrder(dmRender::HRenderContext render_context)
{
    dmRender::RenderContext*           context = (dmRender::RenderContext*)render_context;
    dmArray<dmRender::RenderListEntry> entries;
    uint32_t                           num_persistent = context->m_PersistentRenderItems.Size();
    entries.SetCapacity(num_persistent + context->m_TransientRenderList.Size());
    entries.PushArray(context->m_RenderList.Begin(), num_persistent);
    entries.PushArray(context->m_TransientRenderList.Begin(), context->m_TransientRenderList.Size());
    dmArray<uint32_t> indices;
    indices.SetCapacity(entries.Size());
    for (uint32_t i = 0; i < context->m_PersistentRenderItems.Size(); ++i)
    {
        if (context->m_PersistentRenderItems[i].m_Enabled)
            indices.Push(i);
    }
    for (uint32_t i = 0; i < context->m_TransientRenderListIndices.Size(); ++i)
        indices.Push(num_persistent + context->m_TransientRenderListIndices[i]);
    dmRender::RenderListEntrySorter sort;
    sort.m_Base = entries.Begin();
    if (indices.Size() > 1)
        std::stable_sort(indices.Begin(), indices.End(), sort);
    dmArray<uint32_t> expected;
    expected.SetCapacity(indices.Size());
    TestRenderItemRangeOrder      order = { indices.Begin(), &expected };
    dmRender::FindRangeComparator comp;
    comp.m_Entries = entries.Begin();
    dmRender::FindRenderListRanges(indices.Begin(), 0, indices.Size(), entries.Begin(), comp, &order, AppendRenderItemRangeOrder);

    const dmRender::SortOrder sort_orders[] = { dmRender::SORT_NONE, dmRender::SORT_FRONT_TO_BACK };
    for (uint32_t s = 0; s < DM_ARRAY_SIZE(sort_orders); ++s)
    {
        ASSERT_EQ(dmRender::RESULT_OK, dmRender::DrawRenderList(render_context, 0, 0, 0, sort_orders[s]));
        ASSERT_EQ(expected.Size(), context->m_RenderListScratch.m_SortBuffer.Size());
        for (uint32_t i = 0; i < expected.Size(); ++i)
            ASSERT_EQ(expected[i], context->m_RenderListScratch.m_SortBuffer[i]);
    }
}

// Verifies cached tag ranges preserve legacy equal-key draw order across frames,
// mixed submissions, mid-frame additions and retained membership/tag changes.
// Legacy entries use the mapped frame ID rather than the persistent registration.
TEST_F(dmRenderTest, PersistentRenderItemTagRangeMerge)
{
    dmGraphics::ShaderDescBuilder shader;
    shader.AddShader(dmGraphics::ShaderDesc::SHADER_TYPE_VERTEX, dmGraphics::ShaderDesc::LANGUAGE_GLSL_SM330, "foo", 3);
    shader.AddShader(dmGraphics::ShaderDesc::SHADER_TYPE_FRAGMENT, dmGraphics::ShaderDesc::LANGUAGE_GLSL_SM330, "foo", 3);
    dmGraphics::HProgram program = dmGraphics::NewProgram(m_GraphicsContext, shader.Get(), 0, 0);
    dmhash_t             tags[] = { dmHashString64("range_a"), dmHashString64("range_b"), dmHashString64("range_c") };
    dmRender::HMaterial  materials[DM_ARRAY_SIZE(tags)];
    for (uint32_t i = 0; i < DM_ARRAY_SIZE(materials); ++i)
    {
        materials[i] = dmRender::NewMaterial(m_Context, program);
        dmRender::SetMaterialTags(materials[i], 1, &tags[i]);
    }
    dmRender::RenderContext*      context = (dmRender::RenderContext*)m_Context;
    dmRender::HRenderItemDispatch idle = dmRender::RegisterRenderListDispatch(m_Context, NoopDrawDispatch, 0, 0);
    dmRender::HRenderItemDispatch dispatch = dmRender::RegisterRenderListDispatch(m_Context, NoopDrawDispatch, 0, 0);
    dmRender::HRenderItem         items[9];
    for (uint32_t i = 0; i < DM_ARRAY_SIZE(items); ++i)
    {
        items[i] = dmRender::NewRenderItem(m_Context, dispatch, i);
        ASSERT_TRUE(dmRender::SetMaterial(m_Context, items[i], materials[i % DM_ARRAY_SIZE(materials)]));
        ASSERT_TRUE(dmRender::Enable(m_Context, items[i], true));
    }
    const uint32_t transient_counts[] = { 0, 1, 17, 2, 0 };
    for (uint32_t frame = 0; frame < DM_ARRAY_SIZE(transient_counts); ++frame)
    {
        dmRender::RenderListBegin(m_Context);
        dmRender::SubmitRenderListDispatch(m_Context, dispatch);
        dmRender::HRenderListDispatch frame_dispatch = context->m_RenderItemDispatches[dispatch]->m_FrameDispatch;
        ASSERT_NE(dispatch, (uint32_t)frame_dispatch);
        dmRender::RenderListEntry* entries = dmRender::RenderListAlloc(m_Context, transient_counts[frame]);
        for (uint32_t i = 0; i < transient_counts[frame]; ++i)
        {
            entries[i].m_Dispatch = frame_dispatch;
            entries[i].m_MajorOrder = dmRender::RENDER_ORDER_WORLD;
            entries[i].m_TagListKey = dmRender::GetMaterialTagListKey(materials[(frame + i * 2) % DM_ARRAY_SIZE(materials)]);
        }
        dmRender::RenderListSubmit(m_Context, entries, entries + transient_counts[frame]);
        dmRender::RenderListEnd(m_Context);
        AssertRenderItemTagOrder(m_Context);
        ASSERT_EQ(3u, context->m_RenderItemDispatches[dispatch]->m_Ranges.Size());

        // A filtered draw must not store its skip flags in the retained cache.
        dmRender::HPredicate predicate = dmRender::NewPredicate();
        ASSERT_EQ(dmRender::RESULT_OK, dmRender::AddPredicateTag(predicate, tags[0]));
        ASSERT_EQ(dmRender::RESULT_OK, dmRender::DrawRenderList(m_Context, predicate, 0, 0, dmRender::SORT_NONE));
        uint32_t expected_count = 0;
        for (uint32_t i = 0; i < context->m_RenderList.Size(); ++i)
        {
            if (context->m_RenderList[i].m_Dispatch != dmRender::RENDERLIST_INVALID_DISPATCH &&
                context->m_RenderList[i].m_TagListKey == dmRender::GetMaterialTagListKey(materials[0]))
                ++expected_count;
        }
        ASSERT_EQ(expected_count, context->m_RenderListScratch.m_SortBuffer.Size());
        dmRender::DeletePredicate(predicate);
        AssertRenderItemTagOrder(m_Context);

        entries = dmRender::RenderListAlloc(m_Context, 1);
        entries->m_Dispatch = frame_dispatch;
        entries->m_MajorOrder = dmRender::RENDER_ORDER_WORLD;
        entries->m_TagListKey = dmRender::GetMaterialTagListKey(materials[frame % DM_ARRAY_SIZE(materials)]);
        dmRender::RenderListSubmit(m_Context, entries, entries + 1);
        AssertRenderItemTagOrder(m_Context);

        ASSERT_TRUE(dmRender::Enable(m_Context, items[0], false));
        AssertRenderItemTagOrder(m_Context);
        ASSERT_TRUE(dmRender::Enable(m_Context, items[0], true));
        ASSERT_TRUE(dmRender::SetMaterial(m_Context, items[0], materials[(frame + 1) % DM_ARRAY_SIZE(materials)]));
        AssertRenderItemTagOrder(m_Context);
    }
    // Growing the retained prefix preserves submitted transient entries.
    dmRender::HRenderItem extra = dmRender::NewRenderItem(m_Context, dispatch, 100);
    ASSERT_TRUE(dmRender::SetMaterial(m_Context, extra, materials[0]));
    ASSERT_TRUE(dmRender::Enable(m_Context, extra, true));
    AssertRenderItemTagOrder(m_Context);
    ASSERT_TRUE(dmRender::DeleteRenderItem(m_Context, extra));
    AssertRenderItemTagOrder(m_Context);
    for (uint32_t i = 0; i < DM_ARRAY_SIZE(items); ++i)
        ASSERT_TRUE(dmRender::DeleteRenderItem(m_Context, items[i]));
    AssertRenderItemTagOrder(m_Context);
    dmRender::RenderListBegin(m_Context);
    AssertRenderItemTagOrder(m_Context);
    for (uint32_t i = 0; i < DM_ARRAY_SIZE(materials); ++i)
        dmRender::DeleteMaterial(m_Context, materials[i]);
    dmGraphics::DeleteProgram(m_GraphicsContext, program);
    dmRender::UnregisterRenderListDispatch(m_Context, dispatch);
    dmRender::UnregisterRenderListDispatch(m_Context, idle);
}

// Small tag and membership edits must preserve legacy draw order, coalesce
// repeated changes and remove/insert complete tag ranges without rebuilding.
TEST_F(dmRenderTest, PersistentRenderItemIncrementalTagCache)
{
    dmGraphics::ShaderDescBuilder shader;
    shader.AddShader(dmGraphics::ShaderDesc::SHADER_TYPE_VERTEX, dmGraphics::ShaderDesc::LANGUAGE_GLSL_SM330, "foo", 3);
    shader.AddShader(dmGraphics::ShaderDesc::SHADER_TYPE_FRAGMENT, dmGraphics::ShaderDesc::LANGUAGE_GLSL_SM330, "foo", 3);
    dmGraphics::HProgram program = dmGraphics::NewProgram(m_GraphicsContext, shader.Get(), 0, 0);
    dmhash_t             tags[] = { dmHashString64("incremental_a"), dmHashString64("incremental_b"), dmHashString64("incremental_c") };
    dmRender::HMaterial  materials[DM_ARRAY_SIZE(tags)];
    for (uint32_t i = 0; i < DM_ARRAY_SIZE(materials); ++i)
    {
        materials[i] = dmRender::NewMaterial(m_Context, program);
        dmRender::SetMaterialTags(materials[i], 1, &tags[i]);
    }
    dmRender::RenderContext*      context = (dmRender::RenderContext*)m_Context;
    dmRender::HRenderItemDispatch dispatch = dmRender::RegisterRenderListDispatch(m_Context, NoopDrawDispatch, 0, 0);
    dmRender::RenderItemDispatch* registration = context->m_RenderItemDispatches[dispatch];
    dmRender::HRenderItem         items[9];
    for (uint32_t i = 0; i < DM_ARRAY_SIZE(items); ++i)
    {
        items[i] = dmRender::NewRenderItem(m_Context, dispatch, i);
        ASSERT_TRUE(dmRender::SetMaterial(m_Context, items[i], materials[i % 3]));
        ASSERT_TRUE(dmRender::Enable(m_Context, items[i], true));
    }
    dmRender::RenderListBegin(m_Context);
    dmRender::SubmitRenderListDispatch(m_Context, dispatch);
    dmRender::RenderListEnd(m_Context);
    AssertRenderItemTagOrder(m_Context);
    ASSERT_EQ(3u, registration->m_Ranges.Size());

    ASSERT_TRUE(dmRender::Enable(m_Context, items[0], false));
    ASSERT_TRUE(dmRender::SetMaterial(m_Context, items[0], materials[1]));
    ASSERT_TRUE(dmRender::Enable(m_Context, items[0], true));
    ASSERT_TRUE(dmRender::SetMaterial(m_Context, items[0], materials[0]));
    ASSERT_TRUE(dmRender::SetMaterial(m_Context, items[1], materials[0]));
    ASSERT_TRUE(dmRender::DeleteRenderItem(m_Context, items[2]));
    dmRender::HRenderItem replacement = dmRender::NewRenderItem(m_Context, dispatch, 42);
    ASSERT_EQ((uint32_t)items[2], (uint32_t)replacement);
    items[2] = replacement;
    ASSERT_TRUE(dmRender::SetMaterial(m_Context, items[2], materials[1]));
    ASSERT_TRUE(dmRender::Enable(m_Context, items[2], true));
    ASSERT_TRUE(dmRender::Enable(m_Context, items[3], false));
    ASSERT_TRUE(dmRender::SetMaterial(m_Context, items[4], 0));
    ASSERT_FALSE(registration->m_RebuildCache);
    ASSERT_EQ(5u, registration->m_NumChanges);
    AssertRenderItemTagOrder(m_Context);
    ASSERT_EQ(0u, registration->m_NumChanges);
    ASSERT_EQ(4u, registration->m_Ranges.Size());

    ASSERT_TRUE(dmRender::Enable(m_Context, items[5], false));
    ASSERT_TRUE(dmRender::Enable(m_Context, items[8], false));
    AssertRenderItemTagOrder(m_Context);
    ASSERT_EQ(3u, registration->m_Ranges.Size());
    ASSERT_TRUE(dmRender::SetMaterial(m_Context, items[1], materials[2]));
    AssertRenderItemTagOrder(m_Context);
    ASSERT_EQ(4u, registration->m_Ranges.Size());
    for (uint32_t i = 0; i < DM_ARRAY_SIZE(items); ++i)
        ASSERT_TRUE(dmRender::Enable(m_Context, items[i], false));
    ASSERT_FALSE(registration->m_RebuildCache);
    AssertRenderItemTagOrder(m_Context);
    ASSERT_TRUE(registration->m_Ranges.Empty());
    ASSERT_TRUE(registration->m_SortIndices.Empty());
    ASSERT_TRUE(dmRender::Enable(m_Context, items[1], true));
    AssertRenderItemTagOrder(m_Context);
    ASSERT_EQ(1u, registration->m_Ranges.Size());
    ASSERT_EQ((uint32_t)items[1], registration->m_SortIndices[0]);
    for (uint32_t i = 0; i < DM_ARRAY_SIZE(items); ++i)
        ASSERT_TRUE(dmRender::DeleteRenderItem(m_Context, items[i]));
    dmRender::UnregisterRenderListDispatch(m_Context, dispatch);
    for (uint32_t i = 0; i < DM_ARRAY_SIZE(materials); ++i)
        dmRender::DeleteMaterial(m_Context, materials[i]);
    dmGraphics::DeleteProgram(m_GraphicsContext, program);
}

// A pending removal in an idle world must not retain or remove a replacement
// item that reuses its slot in another world, in either direction.
TEST_F(dmRenderTest, PersistentRenderItemIncrementalSlotTransfer)
{
    dmRender::RenderContext*      context = (dmRender::RenderContext*)m_Context;
    dmRender::HRenderItemDispatch first = dmRender::RegisterRenderListDispatch(m_Context, NoopDrawDispatch, 0, 0);
    dmRender::HRenderItemDispatch second = dmRender::RegisterRenderListDispatch(m_Context, NoopDrawDispatch, 0, 0);
    dmRender::RenderItemDispatch* a = context->m_RenderItemDispatches[first];
    dmRender::RenderItemDispatch* b = context->m_RenderItemDispatches[second];
    dmRender::HRenderItem         moving = dmRender::NewRenderItem(m_Context, first, 0);
    dmRender::HRenderItem         survivor = dmRender::NewRenderItem(m_Context, second, 1);
    ASSERT_TRUE(dmRender::SetMaterial(m_Context, moving, 0));
    ASSERT_TRUE(dmRender::SetMaterial(m_Context, survivor, 0));
    ASSERT_TRUE(dmRender::Enable(m_Context, moving, true));
    ASSERT_TRUE(dmRender::Enable(m_Context, survivor, true));
    dmRender::RenderListBegin(m_Context);
    dmRender::SubmitRenderListDispatch(m_Context, first);
    dmRender::SubmitRenderListDispatch(m_Context, second);
    dmRender::RenderListEnd(m_Context);
    ASSERT_EQ(dmRender::RESULT_OK, dmRender::DrawRenderList(m_Context, 0, 0, 0, dmRender::SORT_NONE));
    ASSERT_TRUE(dmRender::DeleteRenderItem(m_Context, moving));
    moving = dmRender::NewRenderItem(m_Context, second, 2);
    ASSERT_EQ(0u, (uint32_t)moving);
    ASSERT_TRUE(dmRender::SetMaterial(m_Context, moving, 0));
    ASSERT_TRUE(dmRender::Enable(m_Context, moving, true));
    dmRender::RenderListBegin(m_Context);
    dmRender::SubmitRenderListDispatch(m_Context, second);
    dmRender::RenderListEnd(m_Context);
    ASSERT_EQ(dmRender::RESULT_OK, dmRender::DrawRenderList(m_Context, 0, 0, 0, dmRender::SORT_NONE));
    ASSERT_EQ(1u, a->m_NumChanges);
    ASSERT_EQ(2u, b->m_SortIndices.Size());
    ASSERT_EQ(0u, b->m_SortIndices[0]);
    ASSERT_EQ(1u, b->m_SortIndices[1]);
    dmRender::RenderListBegin(m_Context);
    dmRender::SubmitRenderListDispatch(m_Context, first);
    dmRender::SubmitRenderListDispatch(m_Context, second);
    dmRender::RenderListEnd(m_Context);
    ASSERT_EQ(dmRender::RESULT_OK, dmRender::DrawRenderList(m_Context, 0, 0, 0, dmRender::SORT_NONE));
    ASSERT_TRUE(a->m_SortIndices.Empty());
    ASSERT_EQ(0u, a->m_NumChanges);
    ASSERT_TRUE(dmRender::DeleteRenderItem(m_Context, moving));
    moving = dmRender::NewRenderItem(m_Context, first, 3);
    ASSERT_EQ(0u, (uint32_t)moving);
    ASSERT_TRUE(dmRender::SetMaterial(m_Context, moving, 0));
    ASSERT_TRUE(dmRender::Enable(m_Context, moving, true));
    dmRender::RenderListBegin(m_Context);
    dmRender::SubmitRenderListDispatch(m_Context, first);
    dmRender::SubmitRenderListDispatch(m_Context, second);
    dmRender::RenderListEnd(m_Context);
    ASSERT_EQ(dmRender::RESULT_OK, dmRender::DrawRenderList(m_Context, 0, 0, 0, dmRender::SORT_NONE));
    ASSERT_EQ(1u, a->m_SortIndices.Size());
    ASSERT_EQ(0u, a->m_SortIndices[0]);
    ASSERT_EQ(1u, b->m_SortIndices.Size());
    ASSERT_EQ(1u, b->m_SortIndices[0]);
    ASSERT_TRUE(dmRender::DeleteRenderItem(m_Context, moving));
    ASSERT_TRUE(dmRender::DeleteRenderItem(m_Context, survivor));
    dmRender::UnregisterRenderListDispatch(m_Context, first);
    dmRender::UnregisterRenderListDispatch(m_Context, second);
}

// Bulk membership edits discard the small-change queue and rebuild once from
// the dense enabled list; subsequent small edits return to the incremental path.
TEST_F(dmRenderTest, PersistentRenderItemIncrementalBulkFallback)
{
    dmRender::RenderContext*      context = (dmRender::RenderContext*)m_Context;
    dmRender::HRenderItemDispatch dispatch = dmRender::RegisterRenderListDispatch(m_Context, NoopDrawDispatch, 0, 0);
    dmRender::RenderItemDispatch* registration = context->m_RenderItemDispatches[dispatch];
    dmRender::HRenderItem         items[dmRender::MAX_RENDER_ITEM_CACHE_CHANGES + 4];
    for (uint32_t i = 0; i < DM_ARRAY_SIZE(items); ++i)
    {
        items[i] = dmRender::NewRenderItem(m_Context, dispatch, i);
        ASSERT_TRUE(dmRender::SetMaterial(m_Context, items[i], 0));
        ASSERT_TRUE(dmRender::Enable(m_Context, items[i], true));
    }
    dmRender::RenderListBegin(m_Context);
    dmRender::SubmitRenderListDispatch(m_Context, dispatch);
    dmRender::RenderListEnd(m_Context);
    AssertRenderItemTagOrder(m_Context);
    for (uint32_t i = 0; i <= dmRender::MAX_RENDER_ITEM_CACHE_CHANGES; ++i)
        ASSERT_TRUE(dmRender::Enable(m_Context, items[i], false));
    ASSERT_TRUE(registration->m_RebuildCache);
    ASSERT_EQ(0u, registration->m_NumChanges);
    AssertRenderItemTagOrder(m_Context);
    ASSERT_FALSE(registration->m_RebuildCache);
    ASSERT_EQ(3u, registration->m_SortIndices.Size());
    ASSERT_TRUE(dmRender::Enable(m_Context, items[0], true));
    ASSERT_EQ(1u, registration->m_NumChanges);
    ASSERT_FALSE(registration->m_RebuildCache);
    AssertRenderItemTagOrder(m_Context);
    for (uint32_t i = 0; i < DM_ARRAY_SIZE(items); ++i)
        ASSERT_TRUE(dmRender::DeleteRenderItem(m_Context, items[i]));
    dmRender::UnregisterRenderListDispatch(m_Context, dispatch);
}

// Verify draw sorting preserves equal-key order, including when only the final entry is out of order.
TEST_F(dmRenderTest, TestRenderListDrawSortStableOrder)
{
    const dmhash_t tag = dmHashString64("sort_tag");
    const uint32_t tag_key = dmRender::RegisterMaterialTagList(m_Context, 1, &tag);
    const uint32_t count = 48;
    // Ordered, interleaved, reversed, and ordered except for the final entry.
    for (uint32_t layout = 0; layout < 4; ++layout)
    {
        dmRender::RenderListBegin(m_Context);
        uint8_t dispatch = dmRender::RenderListMakeDispatch(m_Context, NoopDrawDispatch, 0, 0);
        dmRender::RenderListEntry* entries = dmRender::RenderListAlloc(m_Context, count);
        for (uint32_t i = 0; i < count; ++i)
        {
            uint32_t order = i / 2;
            if (layout == 1)
                order = i % 6;
            else if (layout == 2)
                order = (count - 1 - i) / 2;
            else if (layout == 3 && i == count - 1)
                order = 0;

            entries[i].m_MajorOrder = dmRender::RENDER_ORDER_AFTER_WORLD;
            entries[i].m_Order = order;
            entries[i].m_TagListKey = tag_key;
            entries[i].m_Dispatch = dispatch;
        }
        dmRender::RenderListSubmit(m_Context, entries, entries + count);
        dmRender::RenderListEnd(m_Context);
        ASSERT_EQ(dmRender::RESULT_OK, dmRender::DrawRenderList(m_Context, 0, 0, 0, dmRender::SORT_BACK_TO_FRONT));

        dmRender::RenderContext* context = (dmRender::RenderContext*)m_Context;
        ASSERT_EQ(count, context->m_RenderListScratch.m_SortBuffer.Size());
        uint32_t index = 0;
        for (uint32_t order = 0; order < count / 2; ++order)
        {
            for (uint32_t i = 0; i < count; ++i)
            {
                if (context->m_RenderList[i].m_Order == order)
                {
                    ASSERT_EQ(i, context->m_RenderListScratch.m_SortBuffer[index]);
                    ++index;
                }
            }
        }
        ASSERT_EQ(count, index);
    }
}

TEST(Render, TextAlignmentOffsets)
{
    const float text_width = 14.0f;
    ASSERT_EQ(0.0f, dmRender::OffsetX(dmRender::TEXT_ALIGN_LEFT, text_width));
    ASSERT_EQ(text_width * 0.5f, dmRender::OffsetX(dmRender::TEXT_ALIGN_CENTER, text_width));
    ASSERT_EQ(text_width, dmRender::OffsetX(dmRender::TEXT_ALIGN_RIGHT, text_width));

    const float box_height = 100.0f;
    const float layout_height = 9.0f;
    ASSERT_EQ(box_height - layout_height, OffsetLayoutY(dmRender::TEXT_VALIGN_TOP, box_height, layout_height));
    ASSERT_EQ((box_height - layout_height) * 0.5f, OffsetLayoutY(dmRender::TEXT_VALIGN_MIDDLE, box_height, layout_height));
    ASSERT_EQ(0.0f, OffsetLayoutY(dmRender::TEXT_VALIGN_BOTTOM, box_height, layout_height));
}

// Script messages arrive before captured labels and GUI text. Only RenderListEnd
// should flush them, in message order and after the component entries.
TEST_F(dmRenderTest, ScriptTextFollowsCapturedComponents)
{
    dmRender::RenderFrameLimits limits = {};
    dmRender::HRenderFrameStorage frame = dmRender::NewRenderFrame(limits, true);
    dmRender::BeginRenderFrame(frame, 1);
    ASSERT_EQ(dmRender::RENDER_FRAME_OK, dmRender::RecordRenderFrameInfo(frame, dmRender::GetRenderFrameInfo(m_Context)));
    ASSERT_EQ(dmRender::RENDER_FRAME_OK, dmRender::SealRenderFrame(frame));

    dmRender::TextContext& text = m_Context->m_TextContext;
    text.m_TextEntries.SetCapacity(5);
    dmRender::RenderListBegin(m_Context);
    dmRender::DrawTextParams draw;
    draw.m_Text = "Legacy";
    dmRender::DrawText(m_Context, m_SystemFontMap, 0, 0, draw);
    dmRender::FlushTexts(m_Context, dmRender::RENDER_ORDER_WORLD, false);

    draw.m_Text = "Script";
    dmRender::DrawText(m_Context, m_SystemFontMap, 0, 0, draw);
    draw.m_Text = "Debug";
    dmRender::DrawText(m_Context, m_SystemFontMap, 0, 0, draw);
    dmRender::BeginRenderFrameConsumption(m_Context, *dmRender::GetRenderFrameView(frame), dmRender::RENDER_FRAME_PREPARATION_LEGACY);

    draw.m_Text = "Label";
    dmRender::DrawText(m_Context, m_SystemFontMap, 0, 0, draw);
    dmRender::FlushTexts(m_Context, dmRender::RENDER_ORDER_WORLD, false);
    ASSERT_EQ(2u, text.m_ActiveRenderItemCount);
    draw.m_Text = "GUI";
    dmRender::DrawText(m_Context, m_SystemFontMap, 0, 0, draw);
    dmRender::FlushTexts(m_Context, dmRender::RENDER_ORDER_AFTER_WORLD, false);
    ASSERT_EQ(3u, text.m_ActiveRenderItemCount);

    dmRender::RenderListEnd(m_Context);
    const char* expected[] = { "Legacy", "Label", "GUI", "Script", "Debug" };
    ASSERT_EQ(DM_ARRAY_SIZE(expected), text.m_ActiveRenderItemCount);
    for (uint32_t i = 0; i < DM_ARRAY_SIZE(expected); ++i)
    {
        const dmRender::RenderListEntry& entry = m_Context->m_RenderList[(uint32_t)text.m_RenderItems[i]];
        ASSERT_EQ(i < 2 ? dmRender::RENDER_ORDER_WORLD : dmRender::RENDER_ORDER_AFTER_WORLD, entry.m_MajorOrder);
        ASSERT_EQ(0, strcmp(expected[i], &text.m_TextBuffer[text.m_TextEntries[entry.m_UserData].m_StringOffset]));
    }

    dmRender::EndRenderFrameConsumption(m_Context, dmRender::RENDER_FRAME_PREPARATION_LEGACY);
    dmRender::DeleteRenderFrame(frame);
}

// At the entry limit, the last debug message should be dropped before a
// component draw. Its layout reference must be released exactly once.
TEST_F(dmRenderTest, CapturedTextHasPriorityAtEntryLimit)
{
    dmRender::TextContext& text = m_Context->m_TextContext;
    text.m_TextEntries.SetCapacity(3);
    dmRender::DrawTextParams draw;
    draw.m_Text = "Script";
    dmRender::DrawText(m_Context, m_SystemFontMap, 0, 0, draw);
    draw.m_Text = "Debug";
    dmRender::DrawText(m_Context, m_SystemFontMap, 0, 0, draw);

    TextLayoutSettings settings = {};
    settings.m_Leading = 1.0f;
    HTextLayout layout = CreateTextLayout(m_SystemFontMap, "Last", settings);
    ASSERT_NE((HTextLayout)0, layout);
    draw.m_Text = 0;
    draw.m_TextLayout = layout;
    dmRender::DrawText(m_Context, m_SystemFontMap, 0, 0, draw);
    ASSERT_EQ(2u, layout->m_RefCount);

    dmRender::DeferUnflushedTexts(text);
    draw.m_TextLayout = 0;
    draw.m_Text = "Label";
    dmRender::DrawText(m_Context, m_SystemFontMap, 0, 0, draw);
    dmRender::RestoreDeferredTexts(text);
    EXPECT_EQ(1u, layout->m_RefCount);
    TextLayoutRelease(layout);

    const char* expected[] = { "Label", "Script", "Debug" };
    ASSERT_EQ(DM_ARRAY_SIZE(expected), text.m_TextEntries.Size());
    for (uint32_t i = 0; i < DM_ARRAY_SIZE(expected); ++i)
    {
        ASSERT_EQ(0, strcmp(expected[i], &text.m_TextBuffer[text.m_TextEntries[i].m_StringOffset]));
    }
}

static FontResult TestGlyphCacheMiss(void*, dmRender::HFontMap, HFont, uint32_t, FontGlyph**)
{
    return FONT_RESULT_ERROR;
}

// A glyph job completing between two draws must not change the atlas layout
// used by the first draw. Both draws keep the original entries until flush.
TEST_F(dmRenderTest, CapturedTextDefersGlyphGrowth)
{
    m_SystemFontMap->m_OnGlyphCacheMiss = TestGlyphCacheMiss;
    dmRender::RenderFrameLimits limits = {};
    dmRender::HRenderFrameStorage frame = dmRender::NewRenderFrame(limits, true);
    dmRender::BeginRenderFrame(frame, 1);
    dmRender::DrawTextParams draw;
    draw.m_Text = "A";
    ASSERT_EQ(dmRender::RENDER_FRAME_OK, dmRender::CaptureDrawTextParams(frame, m_SystemFontMap, draw, &draw));
    ASSERT_EQ(dmRender::RENDER_FRAME_OK, dmRender::SealRenderFrame(frame));

    dmRender::DrawText(m_Context, m_SystemFontMap, 0, 0, draw);
    uint32_t index = FontGetGlyphIndex(m_Font, 'A');
    uint64_t key = dmRender::MakeGlyphIndexKey(m_Font, index);
    ASSERT_NE((FontGlyph**)0, m_SystemFontMap->m_Glyphs.Get(key));
    FontGlyph* first = *m_SystemFontMap->m_Glyphs.Get(key);
    FontGlyph* replacement = new FontGlyph();
    replacement->m_GlyphIndex = index;
    replacement->m_Bitmap.m_Width = 16;
    replacement->m_Bitmap.m_Height = 8;
    dmRender::AddGlyphByIndex(m_SystemFontMap, m_Font, index, replacement);

    dmRender::DrawText(m_Context, m_SystemFontMap, 0, 0, draw);
    ASSERT_EQ(first, *m_SystemFontMap->m_Glyphs.Get(key));
    ASSERT_EQ(8u, m_SystemFontMap->m_CacheCellWidth);
    dmRender::FlushTextGlyphs(m_Context);
    ASSERT_EQ(replacement, *m_SystemFontMap->m_Glyphs.Get(key));
    ASSERT_EQ(16u, m_SystemFontMap->m_CacheCellWidth);
    dmRender::ClearTextEntries(m_Context);
    dmRender::DeleteRenderFrame(frame);
}

// The game can change its text and delete the constant immediately after capture.
TEST_F(dmRenderTest, CaptureDrawTextOwnsStringsAndConstants)
{
    dmRender::RenderFrameLimits limits = {};
    dmRender::HRenderFrameStorage frame = dmRender::NewRenderFrame(limits, true);
    dmRender::BeginRenderFrame(frame, 1);
    char text[] = "Hello";
    dmRender::DrawTextParams params;
    params.m_Text = text;
    dmRender::HConstant constant = dmRender::NewConstant(dmHashString64("color"));
    Vector4 values[] = { Vector4(1), Vector4(2) };
    dmRender::SetConstantValues(constant, values, DM_ARRAY_SIZE(values));
    params.m_NumRenderConstants = 1;
    params.m_RenderConstants[0] = constant;

    ASSERT_EQ(dmRender::RENDER_FRAME_OK, dmRender::CaptureDrawTextParams(frame, m_SystemFontMap, params, &params));
    ASSERT_EQ(dmRender::RENDER_FRAME_OK, dmRender::SealRenderFrame(frame));
    text[0] = 'X';
    dmRender::DeleteConstant(constant);

    ASSERT_EQ(0, strcmp("Hello", params.m_Text));
    ASSERT_EQ(dmHashString64("color"), dmRender::GetConstantName(params.m_RenderConstants[0]));
    uint32_t count;
    Vector4* captured = dmRender::GetConstantValues(params.m_RenderConstants[0], &count);
    ASSERT_EQ(2u, count);
    ASSERT_VEC4(values[0], captured[0]);
    ASSERT_VEC4(values[1], captured[1]);
    dmRender::DeleteRenderFrame(frame);
}

TEST_F(dmRenderTest, GetTextMetrics)
{
    dmRender::TextMetrics metrics = {0};

    TextLayoutSettings settings = {0};
    settings.m_Leading = 1.0f;

    GetTextMetrics(m_SystemFontMap, "Hello World", &settings, &metrics);
    ASSERT_EQ(2.0f, metrics.m_MaxAscent);
    ASSERT_EQ(1.0f, metrics.m_MaxDescent);
    ASSERT_EQ(22.0f, metrics.m_Width);
    ASSERT_EQ(3.0f, metrics.m_Height);
    ASSERT_EQ(1u, metrics.m_LineCount);

    settings.m_Width = 16.0f;
    settings.m_LineBreak = true;
    GetTextMetrics(m_SystemFontMap, "Hello World Bonanza", &settings, &metrics);
    ASSERT_EQ(14.0f, metrics.m_Width);
    ASSERT_EQ(9.0f, metrics.m_Height);
    ASSERT_EQ(3u, metrics.m_LineCount);
}

// Verifies unwrapped glyph-bank metrics preserve whitespace, guarding against #13375.
TEST_F(dmRenderTest, GetTextMetricsWhitespace)
{
    // Spaces have an advance but no visible glyph bounds.
    m_GlyphBank->m_Glyphs[' '].m_Width = 0;
    m_GlyphBank->m_Glyphs[' '].m_LeftBearing = 0;

    const struct
    {
        const char* m_Text;
        float       m_ExpectedWidth;
        float       m_ExpectedHeight;
        uint32_t    m_ExpectedLineCount;
    } cases[] = {
        // Input, then expected width, height and line count.
        { "",            0.0f,  0.0f, 0 },
        { " ",           2.0f,  3.0f, 1 },
        { "   ",         6.0f,  3.0f, 1 },
        { "Trailing",    16.0f, 3.0f, 1 },
        { "Trailing ",   18.0f, 3.0f, 1 },
        { "Trailing   ", 22.0f, 3.0f, 1 },
        { "Leading",     14.0f, 3.0f, 1 },
        { " Leading",    16.0f, 3.0f, 1 },
        { "   Leading",  20.0f, 3.0f, 1 },
        { " Both ",      12.0f, 3.0f, 1 },
        { "120",         6.0f,  3.0f, 1 },
        { "120 ",        8.0f,  3.0f, 1 },
        { "XX",          4.0f,  3.0f, 1 },
        { "XX ",         6.0f,  3.0f, 1 },
        { "A\nXX\nA",    4.0f,  9.0f, 3 },
        { "XX\nA\n",     4.0f,  6.0f, 2 },
        { "A\nXX \nA",   6.0f,  9.0f, 3 },
        { "XX \nA\n",    6.0f,  6.0f, 2 },
    };

    TextLayoutSettings settings = {};
    settings.m_Leading = 1.0f;
    for (uint32_t i = 0; i < DM_ARRAY_SIZE(cases); ++i)
    {
        dmRender::TextMetrics metrics = {};
        GetTextMetrics(m_SystemFontMap, cases[i].m_Text, &settings, &metrics);
        printf("Text metrics for '%s': width %g, expected %g\n", cases[i].m_Text, metrics.m_Width, cases[i].m_ExpectedWidth);
        EXPECT_EQ(cases[i].m_ExpectedWidth, metrics.m_Width);
        EXPECT_EQ(cases[i].m_ExpectedHeight, metrics.m_Height);
        EXPECT_EQ(cases[i].m_ExpectedLineCount, metrics.m_LineCount);
        EXPECT_EQ(2.0f, metrics.m_MaxAscent);
        EXPECT_EQ(1.0f, metrics.m_MaxDescent);
    }
}

// Verifies raw and prepared wrapped metrics report actual line widths, including overflowing words (#13387).
TEST_F(dmRenderTest, GetTextMetricsWrapped)
{
    m_GlyphBank->m_Glyphs[' '].m_Width = 0;
    m_GlyphBank->m_Glyphs[' '].m_LeftBearing = 0;

    const struct
    {
        const char* m_Text;
        float       m_Width;
        float       m_ExpectedWidth;
        float       m_ExpectedHeight;
        uint32_t    m_ExpectedLineCount;
    } cases[] = {
        { "",               100.0f,  0.0f, 0.0f, 0 },
        { "OverflowX",        1.0f, 18.0f, 3.0f, 1 },
        { "OverflowX",       10.0f, 18.0f, 3.0f, 1 },
        { "OverflowX",      100.0f, 18.0f, 3.0f, 1 },
        { "XX",             100.0f,  4.0f, 3.0f, 1 },
        { " XX",            100.0f,  6.0f, 3.0f, 1 },
        { "XX A",             5.0f,  4.0f, 6.0f, 2 },
        { "A XX",             5.0f,  4.0f, 6.0f, 2 },
        { "XX A",           100.0f,  8.0f, 3.0f, 1 },
        { "XX A OverflowX",   5.0f, 18.0f, 9.0f, 3 },
        { "XX\nA",          100.0f,  4.0f, 6.0f, 2 },
        { "XX\r\nA",        100.0f,  4.0f, 6.0f, 2 },
        { "XX\n\nA",        100.0f,  4.0f, 9.0f, 3 },
        { "A\nXX\nA",       100.0f,  4.0f, 9.0f, 3 },
        { "XX\nA\n",        100.0f,  4.0f, 6.0f, 2 },
        { "XX \nA",         100.0f,  4.0f, 6.0f, 2 },
        { "XX \nA\n",       100.0f,  4.0f, 6.0f, 2 },
        { "XX ",            100.0f,  4.0f, 3.0f, 1 },
    };

    TextLayoutSettings settings = {};
    settings.m_Leading = 1.0f;
    settings.m_LineBreak = true;
    for (uint32_t i = 0; i < DM_ARRAY_SIZE(cases); ++i)
    {
        settings.m_Width = cases[i].m_Width;
        dmRender::TextMetrics metrics[2] = {};
        GetTextMetrics(m_SystemFontMap, cases[i].m_Text, &settings, &metrics[0]);
        HTextLayout layout = CreateTextLayout(m_SystemFontMap, cases[i].m_Text, settings);
        ASSERT_NE((HTextLayout)0, layout);
        GetTextMetrics(m_SystemFontMap, layout, &metrics[1]);
        TextLayoutRelease(layout);

        for (uint32_t m = 0; m < DM_ARRAY_SIZE(metrics); ++m)
        {
            printf("%s wrapped metrics for '%s', container %g: width %g, expected %g\n", m ? "Prepared" : "Raw", cases[i].m_Text, cases[i].m_Width, metrics[m].m_Width, cases[i].m_ExpectedWidth);
            EXPECT_EQ(cases[i].m_ExpectedWidth, metrics[m].m_Width);
            EXPECT_EQ(cases[i].m_ExpectedHeight, metrics[m].m_Height);
            EXPECT_EQ(cases[i].m_ExpectedLineCount, metrics[m].m_LineCount);
        }
    }
}

TEST_F(dmRenderTest, GetPreparedTextMetrics)
{
    const char* text = "Hello World Bonanza";
    TextLayoutSettings settings = {0};
    settings.m_Width = 16.0f;
    settings.m_Leading = 1.0f;
    settings.m_Tracking = 0.0f;
    settings.m_LineBreak = true;

    dmRender::TextMetrics raw_metrics = {0};
    dmRender::GetTextMetrics(m_SystemFontMap, text, &settings, &raw_metrics);

    HTextLayout layout = CreateTextLayout(m_SystemFontMap, text, settings);
    ASSERT_NE((HTextLayout)0, layout);
    dmRender::TextMetrics prepared_metrics = {0};
    dmRender::GetTextMetrics(m_SystemFontMap, layout, &prepared_metrics);

    ASSERT_EQ(raw_metrics.m_Width, prepared_metrics.m_Width);
    ASSERT_EQ(raw_metrics.m_Height, prepared_metrics.m_Height);
    ASSERT_EQ(raw_metrics.m_MaxAscent, prepared_metrics.m_MaxAscent);
    ASSERT_EQ(raw_metrics.m_MaxDescent, prepared_metrics.m_MaxDescent);
    ASSERT_EQ(raw_metrics.m_LineCount, prepared_metrics.m_LineCount);

    TextLayoutRelease(layout);
}

TEST_F(dmRenderTest, GetTextMetricsWithNullPreparedLayout)
{
    dmRender::TextMetrics metrics = {};
    dmRender::GetTextMetrics(m_SystemFontMap, (HTextLayout)0, &metrics);

    ASSERT_EQ(0.0f, metrics.m_Width);
    ASSERT_EQ(0.0f, metrics.m_Height);
    ASSERT_EQ(2.0f, metrics.m_MaxAscent);
    ASSERT_EQ(1.0f, metrics.m_MaxDescent);
    ASSERT_EQ(0u, metrics.m_LineCount);
}

TEST_F(dmRenderTest, SdfEdgeTransitionWidth)
{
    // Both native generation and legacy banks use the same distance encoding.
    const float distance_per_texel = 1.0f / 12.0f;
    m_SystemFontMap->m_IsSdf = true;
    m_SystemFontMap->m_SdfSpread = 3.0f;
    m_SystemFontMap->m_OutlineWidth = 0.0f;
    m_SystemFontMap->m_LayerMask = FONT_RENDER_LAYER_FACE;

    dmRender::TextEntry te = {};
    te.m_Transform = Matrix4::identity();
    te.m_FaceColor = COLOR_WHITE_RGBA;
    te.m_Leading = 1.0f;
    te.m_Align = dmRender::TEXT_ALIGN_LEFT;
    te.m_VAlign = dmRender::TEXT_VALIGN_TOP;
    const float scales[] = { 0.5f, 1.0f, 2.0f };
    for (uint32_t i = 0; i < DM_ARRAY_SIZE(scales); ++i)
    {
        FontGlyphVertex vertices[6];
        ASSERT_EQ(DM_ARRAY_SIZE(vertices), dmRender::CreateFontVertexData(m_SystemFontMap, 0, "H", te, scales[i], 1.0f, 1.0f, vertices, DM_ARRAY_SIZE(vertices)));
        float width = 2.0f * vertices[0].m_SdfParams[2] * scales[i] / distance_per_texel;
        // The selected filter has a two-screen-pixel smoothstep band.
        EXPECT_NEAR(2.0f, width, 0.05f);
    }
}

TEST_F(dmRenderTest, CreateFontVertexDataWithPreparedTextLayoutMatchesRawTextLayout)
{
    const char* text = "Hello World Bonanza";
    const uint32_t max_vertices = 128;
    const uint32_t     vertex_stride = sizeof(FontGlyphVertex);

    TextLayoutSettings settings = {0};
    settings.m_Width = 16.0f;
    settings.m_Leading = 1.0f;
    settings.m_Tracking = 0.0f;
    settings.m_LineBreak = true;

    dmRender::TextEntry te = {};
    te.m_Transform = Matrix4::identity();
    te.m_FaceColor = COLOR_WHITE_RGBA;
    te.m_OutlineColor = COLOR_TRANSPARENT_RGBA;
    te.m_ShadowColor = COLOR_TRANSPARENT_RGBA;
    te.m_Width = settings.m_Width;
    te.m_Height = 0.0f;
    te.m_Leading = settings.m_Leading;
    te.m_Tracking = settings.m_Tracking;
    te.m_LineBreak = settings.m_LineBreak;
    te.m_Align = dmRender::TEXT_ALIGN_LEFT;
    te.m_VAlign = dmRender::TEXT_VALIGN_TOP;

    dmArray<uint8_t> raw_vertices;
    raw_vertices.SetCapacity(max_vertices * vertex_stride);
    raw_vertices.SetSize(max_vertices * vertex_stride);
    memset(raw_vertices.Begin(), 0, raw_vertices.Size());

    uint32_t    raw_count = dmRender::CreateFontVertexData(m_SystemFontMap, 0, text, te, 1.0f, 1.0f, 1.0f, (FontGlyphVertex*)raw_vertices.Begin(), max_vertices);

    HTextLayout layout = CreateTextLayout(m_SystemFontMap, text, settings);
    ASSERT_NE((HTextLayout)0, layout);
    dmRender::TextEntry prepared_te = te;
    prepared_te.m_TextLayout = layout;

    dmArray<uint8_t> prepared_vertices;
    prepared_vertices.SetCapacity(max_vertices * vertex_stride);
    prepared_vertices.SetSize(max_vertices * vertex_stride);
    memset(prepared_vertices.Begin(), 0, prepared_vertices.Size());

    uint32_t prepared_count = dmRender::CreateFontVertexData(m_SystemFontMap, 0, text, prepared_te, 1.0f, 1.0f, 1.0f, (FontGlyphVertex*)prepared_vertices.Begin(), max_vertices);

    ASSERT_EQ(raw_count, prepared_count);
    ASSERT_EQ(0, memcmp(raw_vertices.Begin(), prepared_vertices.Begin(), raw_count * vertex_stride));

    TextLayoutRelease(layout);
}

TEST_F(dmRenderTest, MarkupOutlineLayerOnlyCoversSpan)
{
    // Separate effect quads require a multi-layer font; markup does not change its layer mode.
    m_SystemFontMap->m_LayerMask = FONT_RENDER_LAYER_FACE | FONT_RENDER_LAYER_OUTLINE | FONT_RENDER_LAYER_SHADOW;

    const char source[] = "<outline size=1>A</outline>B";
    const char text[] = "AB";
    HMarkup markup = 0;
    ASSERT_EQ(MARKUP_RESULT_OK, MarkupCreate(source, sizeof(source) - 1, &markup, 0));

    TextLayoutSettings settings = {};
    settings.m_Size = 16.0f;
    settings.m_Width = 128.0f;
    settings.m_Leading = 1.0f;
    HTextLayout layout = 0;
    ASSERT_EQ(TEXT_RESULT_OK, TextLayoutCreateMarkup(dmRender::GetFontCollection(m_SystemFontMap), markup, &settings, &layout));

    dmRender::TextEntry te = {};
    te.m_Transform = Matrix4::identity();
    te.m_FaceColor = COLOR_WHITE_RGBA;
    te.m_OutlineColor = COLOR_WHITE_RGBA;
    te.m_OutlineAlpha = 1.0f;
    te.m_ShadowColor = COLOR_TRANSPARENT_RGBA;
    te.m_Width = settings.m_Width;
    te.m_Leading = settings.m_Leading;
    te.m_Align = dmRender::TEXT_ALIGN_LEFT;
    te.m_VAlign = dmRender::TEXT_VALIGN_TOP;
    te.m_TextLayout = layout;

    FontGlyphVertex vertices[18];
    memset(vertices, 0, sizeof(vertices));
    ASSERT_EQ(DM_ARRAY_SIZE(vertices), dmRender::CreateFontVertexData(m_SystemFontMap, 0, text, te, 1.0f, 1.0f, 1.0f, vertices, DM_ARRAY_SIZE(vertices)));

    dmRender::FontDefaultVertex backend_vertices[18];
    memset(backend_vertices, 0xff, sizeof(backend_vertices));
    ASSERT_EQ(DM_ARRAY_SIZE(backend_vertices), dmRender::CreateFontVertexData(m_SystemFontMap, 0, text, te, 1.0f, 1.0f, 1.0f, (uint8_t*)backend_vertices, DM_ARRAY_SIZE(backend_vertices)));

    AssertDefaultFontVerticesMatch(vertices, backend_vertices, DM_ARRAY_SIZE(vertices));

    for (uint32_t i = 0; i < 6; ++i)
    {
        ASSERT_EQ(255u, vertices[i].m_OutlineColor[3]);
        ASSERT_EQ(1.0f, vertices[i].m_LayerMasks[1]);
        ASSERT_EQ(0u, vertices[12 + i].m_OutlineColor[3]);
        ASSERT_EQ(0.0f, vertices[12 + i].m_LayerMasks[1]);
    }

    // The same markup on a single-layer font stays at one combined quad per glyph.
    // Only the tagged glyph receives outline alpha; channel masks alone do not hide it.
    m_SystemFontMap->m_LayerMask = FONT_RENDER_LAYER_FACE;
    FontGlyphVertex single_vertices[12];
    memset(single_vertices, 0, sizeof(single_vertices));
    ASSERT_EQ(DM_ARRAY_SIZE(single_vertices), dmRender::CreateFontVertexData(m_SystemFontMap, 0, text, te, 1.0f, 1.0f, 1.0f, single_vertices, DM_ARRAY_SIZE(single_vertices)));
    for (uint32_t i = 0; i < 6; ++i)
    {
        ASSERT_EQ(255u, single_vertices[i].m_OutlineColor[3]);
        ASSERT_EQ(0u, single_vertices[6 + i].m_OutlineColor[3]);
        ASSERT_EQ(1.0f, single_vertices[i].m_LayerMasks[1]);
        ASSERT_EQ(1.0f, single_vertices[6 + i].m_LayerMasks[1]);
    }

    TextLayoutRelease(layout);
    MarkupDestroy(markup);
}

TEST_F(dmRenderTest, MarkupWithoutEffectTagsSuppressesBaseEffects)
{
    const char source[] = "A";
    HMarkup markup = 0;
    ASSERT_EQ(MARKUP_RESULT_OK, MarkupCreate(source, sizeof(source) - 1, &markup, 0));

    TextLayoutSettings settings = {};
    settings.m_Size = 16.0f;
    settings.m_Width = 128.0f;
    settings.m_Leading = 1.0f;
    HTextLayout legacy_layout = CreateTextLayout(m_SystemFontMap, source, settings);
    HTextLayout rich_layout = 0;
    ASSERT_EQ(TEXT_RESULT_OK, TextLayoutCreateMarkup(dmRender::GetFontCollection(m_SystemFontMap), markup, &settings, &rich_layout));

    dmRender::TextEntry te = {};
    te.m_Transform = Matrix4::identity();
    te.m_FaceColor = COLOR_WHITE_RGBA;
    te.m_OutlineColor = dmGraphics::PackRGBA(Vector4(1.0f, 1.0f, 1.0f, 0.5f));
    te.m_OutlineAlpha = 0.5f;
    te.m_ShadowColor = dmGraphics::PackRGBA(Vector4(1.0f, 1.0f, 1.0f, 0.5f));
    te.m_ShadowAlpha = 0.5f;
    te.m_Width = settings.m_Width;
    te.m_Leading = settings.m_Leading;
    te.m_Align = dmRender::TEXT_ALIGN_LEFT;
    te.m_VAlign = dmRender::TEXT_VALIGN_TOP;

    const float old_shadow_alpha = m_SystemFontMap->m_ShadowAlpha;
    const float old_outline_width = m_SystemFontMap->m_OutlineWidth;
    const float old_sdf_outline = m_SystemFontMap->m_SdfOutline;
    const uint8_t old_layer_mask = m_SystemFontMap->m_LayerMask;
    m_SystemFontMap->m_ShadowAlpha = 0.5f;
    m_SystemFontMap->m_LayerMask = FONT_RENDER_LAYER_FACE;

    FontGlyphVertex legacy_vertices[6];
    memset(legacy_vertices, 0, sizeof(legacy_vertices));
    te.m_TextLayout = legacy_layout;
    ASSERT_EQ(DM_ARRAY_SIZE(legacy_vertices), dmRender::CreateFontVertexData(m_SystemFontMap, 0, source, te, 1.0f, 1.0f, 1.0f, legacy_vertices, DM_ARRAY_SIZE(legacy_vertices)));

    // Preserve compatibility with FontMapParams callers that provide the
    // legacy layer mask and SDF threshold without the new capacity field.
    m_SystemFontMap->m_OutlineWidth = 0.0f;
    m_SystemFontMap->m_SdfOutline = 0.5f;
    m_SystemFontMap->m_LayerMask = FONT_RENDER_LAYER_FACE | FONT_RENDER_LAYER_OUTLINE | FONT_RENDER_LAYER_SHADOW;
    FontGlyphVertex fallback_vertices[18];
    memset(fallback_vertices, 0, sizeof(fallback_vertices));
    ASSERT_EQ(DM_ARRAY_SIZE(fallback_vertices), dmRender::CreateFontVertexData(m_SystemFontMap, 0, source, te, 1.0f, 1.0f, 1.0f, fallback_vertices, DM_ARRAY_SIZE(fallback_vertices)));

    m_SystemFontMap->m_OutlineWidth = old_outline_width;
    m_SystemFontMap->m_SdfOutline = old_sdf_outline;
    m_SystemFontMap->m_LayerMask = FONT_RENDER_LAYER_FACE;
    FontGlyphVertex rich_vertices[6];
    memset(rich_vertices, 0, sizeof(rich_vertices));
    te.m_TextLayout = rich_layout;
    ASSERT_EQ(DM_ARRAY_SIZE(rich_vertices), dmRender::CreateFontVertexData(m_SystemFontMap, 0, source, te, 1.0f, 1.0f, 1.0f, rich_vertices, DM_ARRAY_SIZE(rich_vertices)));

    m_SystemFontMap->m_ShadowAlpha = old_shadow_alpha;
    m_SystemFontMap->m_LayerMask = old_layer_mask;

    ASSERT_EQ(127u, legacy_vertices[0].m_OutlineColor[3]);
    ASSERT_EQ(63u, legacy_vertices[0].m_ShadowColor[3]);
    ASSERT_EQ(1.0f, legacy_vertices[0].m_LayerMasks[0]);
    ASSERT_EQ(1.0f, legacy_vertices[0].m_LayerMasks[1]);
    ASSERT_EQ(1.0f, legacy_vertices[0].m_LayerMasks[2]);
    ASSERT_EQ(127u, fallback_vertices[6].m_OutlineColor[3]);
    ASSERT_EQ(63u, fallback_vertices[0].m_ShadowColor[3]);
    ASSERT_EQ(0.5f, fallback_vertices[0].m_SdfParams[1]);
    ASSERT_EQ(1.0f, fallback_vertices[0].m_LayerMasks[2]);
    ASSERT_EQ(1.0f, fallback_vertices[6].m_LayerMasks[1]);
    ASSERT_EQ(1.0f, fallback_vertices[12].m_LayerMasks[0]);
    ASSERT_EQ(0u, rich_vertices[0].m_OutlineColor[3]);
    ASSERT_EQ(0u, rich_vertices[0].m_ShadowColor[3]);
    ASSERT_EQ(1.0f, rich_vertices[0].m_LayerMasks[0]);
    // Single-layer compositing keeps all channels enabled; zero alpha suppresses the effects.
    ASSERT_EQ(1.0f, rich_vertices[0].m_LayerMasks[1]);
    ASSERT_EQ(1.0f, rich_vertices[0].m_LayerMasks[2]);

    TextLayoutRelease(legacy_layout);
    TextLayoutRelease(rich_layout);
    MarkupDestroy(markup);
}

TEST_F(dmRenderTest, MarkupOutlineColorOverridesBaseOutlineColor)
{
    const char source[] = "<outline color=#FFFFFF>Outlined text</outline>";
    const char text[] = "Outlined text";
    HMarkup markup = 0;
    ASSERT_EQ(MARKUP_RESULT_OK, MarkupCreate(source, sizeof(source) - 1, &markup, 0));

    TextLayoutSettings settings = {};
    settings.m_Size = 16.0f;
    settings.m_Width = 256.0f;
    settings.m_Leading = 1.0f;
    HTextLayout layout = 0;
    ASSERT_EQ(TEXT_RESULT_OK, TextLayoutCreateMarkup(dmRender::GetFontCollection(m_SystemFontMap), markup, &settings, &layout));

    dmRender::TextEntry te = {};
    te.m_Transform = Matrix4::identity();
    te.m_FaceColor = COLOR_WHITE_RGBA;
    te.m_OutlineColor = 0xffff0000u;
    te.m_OutlineAlpha = 1.0f;
    te.m_ShadowColor = COLOR_TRANSPARENT_RGBA;
    te.m_Width = settings.m_Width;
    te.m_Leading = settings.m_Leading;
    te.m_Align = dmRender::TEXT_ALIGN_LEFT;
    te.m_VAlign = dmRender::TEXT_VALIGN_TOP;
    te.m_TextLayout = layout;

    FontGlyphVertex vertices[256];
    const uint32_t vertex_count = dmRender::CreateFontVertexData(m_SystemFontMap, 0, text, te, 1.0f, 1.0f, 1.0f, vertices, DM_ARRAY_SIZE(vertices));
    ASSERT_GT(vertex_count, 0u);
    ASSERT_EQ(1.0f, vertices[0].m_LayerMasks[1]);
    ASSERT_EQ(255u, vertices[0].m_OutlineColor[0]);
    ASSERT_EQ(255u, vertices[0].m_OutlineColor[1]);
    ASSERT_EQ(255u, vertices[0].m_OutlineColor[2]);
    ASSERT_EQ(255u, vertices[0].m_OutlineColor[3]);

    TextLayoutRelease(layout);
    MarkupDestroy(markup);
}

TEST_F(dmRenderTest, MarkupOutlineSizeZeroDisablesAndOversizeClamps)
{
    // Separate effect quads require a multi-layer font; markup does not change its layer mode.
    m_SystemFontMap->m_LayerMask = FONT_RENDER_LAYER_FACE | FONT_RENDER_LAYER_OUTLINE | FONT_RENDER_LAYER_SHADOW;

    const char zero_source[] = "<outline size=0>A</outline>";
    const char oversize_source[] = "<outline size=8>A</outline>";
    HMarkup zero_markup = 0;
    HMarkup oversize_markup = 0;
    ASSERT_EQ(MARKUP_RESULT_OK, MarkupCreate(zero_source, sizeof(zero_source) - 1, &zero_markup, 0));
    ASSERT_EQ(MARKUP_RESULT_OK, MarkupCreate(oversize_source, sizeof(oversize_source) - 1, &oversize_markup, 0));

    TextLayoutSettings settings = {};
    settings.m_Size = 16.0f;
    settings.m_Width = 128.0f;
    settings.m_Leading = 1.0f;
    HTextLayout zero_layout = 0;
    HTextLayout oversize_layout = 0;
    ASSERT_EQ(TEXT_RESULT_OK, TextLayoutCreateMarkup(dmRender::GetFontCollection(m_SystemFontMap), zero_markup, &settings, &zero_layout));
    ASSERT_EQ(TEXT_RESULT_OK, TextLayoutCreateMarkup(dmRender::GetFontCollection(m_SystemFontMap), oversize_markup, &settings, &oversize_layout));

    dmRender::TextEntry te = {};
    te.m_Transform = Matrix4::identity();
    te.m_FaceColor = COLOR_WHITE_RGBA;
    te.m_OutlineColor = COLOR_WHITE_RGBA;
    te.m_OutlineAlpha = 1.0f;
    te.m_ShadowColor = COLOR_TRANSPARENT_RGBA;
    te.m_Width = settings.m_Width;
    te.m_Leading = settings.m_Leading;
    te.m_Align = dmRender::TEXT_ALIGN_LEFT;
    te.m_VAlign = dmRender::TEXT_VALIGN_TOP;

    const float old_sdf_spread = m_SystemFontMap->m_SdfSpread;
    const bool  old_is_sdf = m_SystemFontMap->m_IsSdf;
    m_SystemFontMap->m_SdfSpread = 8.0f;
    m_SystemFontMap->m_IsSdf = true;

    FontGlyphVertex zero_vertices[6];
    memset(zero_vertices, 0, sizeof(zero_vertices));
    te.m_TextLayout = zero_layout;
    ASSERT_EQ(DM_ARRAY_SIZE(zero_vertices), dmRender::CreateFontVertexData(m_SystemFontMap, 0, "A", te, 1.0f, 1.0f, 1.0f, zero_vertices, DM_ARRAY_SIZE(zero_vertices)));

    FontGlyphVertex oversize_vertices[12];
    memset(oversize_vertices, 0, sizeof(oversize_vertices));
    te.m_TextLayout = oversize_layout;
    ASSERT_EQ(DM_ARRAY_SIZE(oversize_vertices), dmRender::CreateFontVertexData(m_SystemFontMap, 0, "A", te, 1.0f, 1.0f, 1.0f, oversize_vertices, DM_ARRAY_SIZE(oversize_vertices)));

    m_SystemFontMap->m_SdfSpread = old_sdf_spread;
    m_SystemFontMap->m_IsSdf = old_is_sdf;

    ASSERT_EQ(1.0f, zero_vertices[0].m_LayerMasks[0]);
    ASSERT_EQ(0.0f, zero_vertices[0].m_LayerMasks[1]);
    ASSERT_EQ(1.0f, oversize_vertices[0].m_LayerMasks[1]);
    ASSERT_NEAR(0.75f - 0.25f * 4.0f / 8.0f, oversize_vertices[0].m_SdfParams[1], EPSILON);

    TextLayoutRelease(zero_layout);
    TextLayoutRelease(oversize_layout);
    MarkupDestroy(zero_markup);
    MarkupDestroy(oversize_markup);
}

TEST_F(dmRenderTest, MarkupCrispShadowOnlyCoversSpan)
{
    // Separate effect quads require a multi-layer font; markup does not change its layer mode.
    m_SystemFontMap->m_LayerMask = FONT_RENDER_LAYER_FACE | FONT_RENDER_LAYER_OUTLINE | FONT_RENDER_LAYER_SHADOW;

    const char source[] = "<shadow x=0 y=0 blur=0 color=#FFFFFFFF>A</shadow>B";
    const char text[] = "AB";
    HMarkup markup = 0;
    ASSERT_EQ(MARKUP_RESULT_OK, MarkupCreate(source, sizeof(source) - 1, &markup, 0));

    TextLayoutSettings settings = {};
    settings.m_Size = 16.0f;
    settings.m_Width = 128.0f;
    settings.m_Leading = 1.0f;
    HTextLayout layout = 0;
    ASSERT_EQ(TEXT_RESULT_OK, TextLayoutCreateMarkup(dmRender::GetFontCollection(m_SystemFontMap), markup, &settings, &layout));

    dmRender::TextEntry te = {};
    te.m_Transform = Matrix4::identity();
    te.m_FaceColor = COLOR_WHITE_RGBA;
    te.m_OutlineColor = COLOR_TRANSPARENT_RGBA;
    te.m_ShadowColor = dmGraphics::PackRGBA(Vector4(1.0f, 1.0f, 1.0f, 0.5f));
    te.m_ShadowAlpha = 0.5f;
    te.m_Width = settings.m_Width;
    te.m_Leading = settings.m_Leading;
    te.m_Align = dmRender::TEXT_ALIGN_LEFT;
    te.m_VAlign = dmRender::TEXT_VALIGN_TOP;
    te.m_TextLayout = layout;

    const float old_shadow_alpha = m_SystemFontMap->m_ShadowAlpha;
    const bool  old_is_sdf = m_SystemFontMap->m_IsSdf;
    m_SystemFontMap->m_ShadowAlpha = 0.0f;
    m_SystemFontMap->m_IsSdf = true;

    FontGlyphVertex vertices[18];
    memset(vertices, 0, sizeof(vertices));
    ASSERT_EQ(DM_ARRAY_SIZE(vertices), dmRender::CreateFontVertexData(m_SystemFontMap, 0, text, te, 1.0f, 1.0f, 1.0f, vertices, DM_ARRAY_SIZE(vertices)));
    m_SystemFontMap->m_ShadowAlpha = old_shadow_alpha;
    m_SystemFontMap->m_IsSdf = old_is_sdf;

    for (uint32_t i = 0; i < 6; ++i)
    {
        ASSERT_EQ(127u, vertices[i].m_ShadowColor[3]);
        ASSERT_EQ(1.0f, vertices[i].m_LayerMasks[2]);
        ASSERT_EQ(1.875f, vertices[i].m_SdfParams[3]);
        ASSERT_EQ(vertices[6 + i].m_Position[0], vertices[i].m_Position[0]);
        ASSERT_EQ(vertices[6 + i].m_Position[1], vertices[i].m_Position[1]);
        ASSERT_EQ(0u, vertices[12 + i].m_ShadowColor[3]);
        ASSERT_EQ(0.0f, vertices[12 + i].m_LayerMasks[2]);
    }

    TextLayoutRelease(layout);
    MarkupDestroy(markup);
}

TEST_F(dmRenderTest, MarkupBitmapShadowDoesNotRevealUntaggedOutline)
{
    // Separate effect quads require a multi-layer font; markup does not change its layer mode.
    m_SystemFontMap->m_LayerMask = FONT_RENDER_LAYER_FACE | FONT_RENDER_LAYER_OUTLINE | FONT_RENDER_LAYER_SHADOW;

    const char source[] = "<shadow blur=2>A</shadow>";
    HMarkup markup = 0;
    ASSERT_EQ(MARKUP_RESULT_OK, MarkupCreate(source, sizeof(source) - 1, &markup, 0));

    TextLayoutSettings settings = {};
    settings.m_Size = 16.0f;
    settings.m_Width = 128.0f;
    settings.m_Leading = 1.0f;
    HTextLayout layout = 0;
    ASSERT_EQ(TEXT_RESULT_OK, TextLayoutCreateMarkup(dmRender::GetFontCollection(m_SystemFontMap), markup, &settings, &layout));

    dmRender::TextEntry te = {};
    te.m_Transform = Matrix4::identity();
    te.m_FaceColor = COLOR_WHITE_RGBA;
    te.m_OutlineColor = COLOR_WHITE_RGBA;
    te.m_OutlineAlpha = 1.0f;
    te.m_ShadowColor = COLOR_WHITE_RGBA;
    te.m_ShadowAlpha = 1.0f;
    te.m_Width = settings.m_Width;
    te.m_Leading = settings.m_Leading;
    te.m_Align = dmRender::TEXT_ALIGN_LEFT;
    te.m_VAlign = dmRender::TEXT_VALIGN_TOP;
    te.m_TextLayout = layout;

    const bool    old_is_sdf = m_SystemFontMap->m_IsSdf;
    const uint8_t old_cache_channels = m_SystemFontMap->m_CacheChannels;
    const float   old_outline_alpha = m_SystemFontMap->m_OutlineAlpha;
    const float   old_shadow_alpha = m_SystemFontMap->m_ShadowAlpha;
    const float   old_shadow_blur = m_SystemFontMap->m_ShadowBlur;
    const float   old_sdf_spread = m_SystemFontMap->m_SdfSpread;
    m_SystemFontMap->m_IsSdf = false;
    m_SystemFontMap->m_CacheChannels = 3;
    m_SystemFontMap->m_OutlineAlpha = 1.0f;
    m_SystemFontMap->m_ShadowAlpha = 1.0f;
    m_SystemFontMap->m_ShadowBlur = 4.0f;
    m_SystemFontMap->m_SdfSpread = 8.0f;

    FontGlyphVertex outlined_shadow_vertices[12];
    memset(outlined_shadow_vertices, 0, sizeof(outlined_shadow_vertices));
    ASSERT_EQ(DM_ARRAY_SIZE(outlined_shadow_vertices), dmRender::CreateFontVertexData(m_SystemFontMap, 0, "A", te, 1.0f, 1.0f, 1.0f, outlined_shadow_vertices, DM_ARRAY_SIZE(outlined_shadow_vertices)));

    m_SystemFontMap->m_OutlineAlpha = 0.0f;
    FontGlyphVertex face_shadow_vertices[12];
    memset(face_shadow_vertices, 0, sizeof(face_shadow_vertices));
    ASSERT_EQ(DM_ARRAY_SIZE(face_shadow_vertices), dmRender::CreateFontVertexData(m_SystemFontMap, 0, "A", te, 1.0f, 1.0f, 1.0f, face_shadow_vertices, DM_ARRAY_SIZE(face_shadow_vertices)));

    m_SystemFontMap->m_IsSdf = old_is_sdf;
    m_SystemFontMap->m_CacheChannels = old_cache_channels;
    m_SystemFontMap->m_OutlineAlpha = old_outline_alpha;
    m_SystemFontMap->m_ShadowAlpha = old_shadow_alpha;
    m_SystemFontMap->m_ShadowBlur = old_shadow_blur;
    m_SystemFontMap->m_SdfSpread = old_sdf_spread;

    ASSERT_EQ(1.875f, outlined_shadow_vertices[0].m_SdfParams[3]);
    ASSERT_NEAR(0.75f - 0.25f * 2.0f / 8.0f, face_shadow_vertices[0].m_SdfParams[3], EPSILON);

    TextLayoutRelease(layout);
    MarkupDestroy(markup);
}

TEST_F(dmRenderTest, DrawTextPreservesNodeShadowAlpha)
{
    const float old_shadow_alpha = m_SystemFontMap->m_ShadowAlpha;
    m_SystemFontMap->m_ShadowAlpha = 0.0f;

    dmRender::DrawTextParams params;
    params.m_Text = "A";
    params.m_ShadowColor = Vector4(0.0f, 0.0f, 0.0f, 0.5f);

    ASSERT_EQ(dmRender::RESULT_OK, dmRender::ClearRenderObjects(m_Context));
    dmRender::DrawText(m_Context, m_SystemFontMap, 0, 0, params);
    ASSERT_EQ(1u, m_Context->m_TextContext.m_TextEntries.Size());
    ASSERT_EQ(0.5f, m_Context->m_TextContext.m_TextEntries[0].m_ShadowAlpha);

    ASSERT_EQ(dmRender::RESULT_OK, dmRender::ClearRenderObjects(m_Context));
    m_SystemFontMap->m_ShadowAlpha = old_shadow_alpha;
}

TEST_F(dmRenderTest, DrawTextPreservesEffectAlphaAboveOne)
{
    const struct
    {
        float m_NodeAlpha;
        float m_FontAlpha;
        uint8_t m_ExpectedAlpha;
    } cases[] = {
        { 4.0f, 0.25f, 255 },
        { 4.0f, 0.375f, 255 },
        { 4.0f, 0.5f, 255 },
        { 2.0f, 0.25f, 127 },
        { 0.5f, 0.5f, 63 },
    };
    HFontCollection collection = dmRender::GetFontCollection(m_SystemFontMap);
    m_SystemFontMap->m_LayerMask = FONT_RENDER_LAYER_FACE;

    for (uint32_t i = 0; i < DM_ARRAY_SIZE(cases); ++i)
    {
        TextRenderStyle style = {};
        style.m_Flags = TEXT_RENDER_STYLE_OUTLINE_WIDTH | TEXT_RENDER_STYLE_OUTLINE_ALPHA | TEXT_RENDER_STYLE_SHADOW_ALPHA;
        style.m_OutlineWidth = 4.0f;
        style.m_OutlineAlpha = style.m_ShadowAlpha = cases[i].m_FontAlpha;
        FontCollectionSetNamedStyle(collection, dmHashString64("default"), style, 0, 0);
        m_SystemFontMap->m_OutlineAlpha = m_SystemFontMap->m_ShadowAlpha = cases[i].m_FontAlpha;

        // The default style is also used by GUI and labels without inline markup.
        TextLayoutSettings settings = {};
        settings.m_Size = 16.0f;
        settings.m_Leading = 1.0f;
        settings.m_UseBaseStyle = 1;
        settings.m_BaseStyle = dmHashString64("default");
        HTextLayout layout = CreateTextLayout(m_SystemFontMap, "A", settings);

        dmRender::DrawTextParams params;
        params.m_Text = "A";
        params.m_TextLayout = layout;
        params.m_OutlineColor = Vector4(0.0f, 0.0f, 1.0f, cases[i].m_NodeAlpha);
        params.m_ShadowColor = Vector4(0.0f, 1.0f, 0.0f, cases[i].m_NodeAlpha);
        ASSERT_EQ(dmRender::RESULT_OK, dmRender::ClearRenderObjects(m_Context));
        dmRender::DrawText(m_Context, m_SystemFontMap, 0, 0, params);
        ASSERT_EQ(1u, m_Context->m_TextContext.m_TextEntries.Size());

        FontGlyphVertex vertices[6];
        const dmRender::TextEntry& entry = m_Context->m_TextContext.m_TextEntries[0];
        ASSERT_EQ(DM_ARRAY_SIZE(vertices), dmRender::CreateFontVertexData(m_SystemFontMap, 0, "A", entry, 1.0f, 1.0f, 1.0f, vertices, DM_ARRAY_SIZE(vertices)));
        EXPECT_EQ(cases[i].m_ExpectedAlpha, vertices[0].m_OutlineColor[3]);
        EXPECT_EQ(cases[i].m_ExpectedAlpha, vertices[0].m_ShadowColor[3]);
        TextLayoutRelease(layout);
    }
}

TEST_F(dmRenderTest, DrawTextPreservesEffectAlphaOverrides)
{
    HFontCollection collection = dmRender::GetFontCollection(m_SystemFontMap);
    TextRenderStyle style = {};
    style.m_Flags = TEXT_RENDER_STYLE_OUTLINE_WIDTH | TEXT_RENDER_STYLE_OUTLINE_ALPHA | TEXT_RENDER_STYLE_SHADOW_ALPHA;
    style.m_OutlineWidth = 4.0f;
    style.m_OutlineAlpha = style.m_ShadowAlpha = 0.125f;
    FontCollectionSetNamedStyle(collection, dmHashString64("default"), style, 0, 0);
    m_SystemFontMap->m_OutlineAlpha = m_SystemFontMap->m_ShadowAlpha = 0.0f;
    m_SystemFontMap->m_LayerMask = FONT_RENDER_LAYER_FACE;

    const char source[] = "A<outline alpha=0><shadow alpha=0.25>B</shadow></outline><outline alpha=0.25><shadow alpha=0>C</shadow></outline>D";
    HMarkup markup = 0;
    ASSERT_EQ(MARKUP_RESULT_OK, MarkupCreate(source, sizeof(source) - 1, &markup, 0));
    TextLayoutSettings settings = {};
    settings.m_Size = 16.0f;
    settings.m_Leading = 1.0f;
    settings.m_UseBaseStyle = 1;
    settings.m_BaseStyle = dmHashString64("default");
    HTextLayout layout = 0;
    ASSERT_EQ(TEXT_RESULT_OK, TextLayoutCreateMarkup(collection, markup, &settings, &layout));

    dmRender::DrawTextParams params;
    params.m_Text = source;
    params.m_TextLayout = layout;
    params.m_OutlineColor = params.m_ShadowColor = Vector4(1.0f, 1.0f, 1.0f, 4.0f);
    ASSERT_EQ(dmRender::RESULT_OK, dmRender::ClearRenderObjects(m_Context));
    dmRender::DrawText(m_Context, m_SystemFontMap, 0, 0, params);
    ASSERT_EQ(1u, m_Context->m_TextContext.m_TextEntries.Size());

    FontGlyphVertex vertices[24];
    const dmRender::TextEntry& entry = m_Context->m_TextContext.m_TextEntries[0];
    ASSERT_EQ(DM_ARRAY_SIZE(vertices), dmRender::CreateFontVertexData(m_SystemFontMap, 0, source, entry, 1.0f, 1.0f, 1.0f, vertices, DM_ARRAY_SIZE(vertices)));
    const uint8_t outline[] = { 127, 0, 255, 127 };
    const uint8_t shadow[] = { 127, 255, 0, 127 };
    for (uint32_t i = 0; i < DM_ARRAY_SIZE(outline); ++i)
    {
        EXPECT_EQ(outline[i], vertices[i * 6].m_OutlineColor[3]);
        EXPECT_EQ(shadow[i], vertices[i * 6].m_ShadowColor[3]);
    }
    TextLayoutRelease(layout);
    MarkupDestroy(markup);
}

TEST_F(dmRenderTest, DrawTextOnlyAppliesBaseOutlineAlphaToLegacyText)
{
    const char source[] = "<outline color=#FFFFFFFF>A</outline>";
    HMarkup markup = 0;
    ASSERT_EQ(MARKUP_RESULT_OK, MarkupCreate(source, sizeof(source) - 1, &markup, 0));

    TextLayoutSettings settings = {};
    settings.m_Size = 16.0f;
    settings.m_Width = 128.0f;
    settings.m_Leading = 1.0f;
    HTextLayout layout = 0;
    ASSERT_EQ(TEXT_RESULT_OK, TextLayoutCreateMarkup(dmRender::GetFontCollection(m_SystemFontMap), markup, &settings, &layout));

    const float old_outline_alpha = m_SystemFontMap->m_OutlineAlpha;
    m_SystemFontMap->m_OutlineAlpha = 0.0f;

    dmRender::DrawTextParams params;
    params.m_Text = "A";
    params.m_TextLayout = layout;
    params.m_OutlineColor = Vector4(1.0f, 1.0f, 1.0f, 0.5f);

    ASSERT_EQ(dmRender::RESULT_OK, dmRender::ClearRenderObjects(m_Context));
    dmRender::DrawText(m_Context, m_SystemFontMap, 0, 0, params);
    ASSERT_EQ(1u, m_Context->m_TextContext.m_TextEntries.Size());
    ASSERT_EQ(0.5f, m_Context->m_TextContext.m_TextEntries[0].m_OutlineAlpha);

    ASSERT_EQ(dmRender::RESULT_OK, dmRender::ClearRenderObjects(m_Context));
    params.m_TextLayout = 0;
    dmRender::DrawText(m_Context, m_SystemFontMap, 0, 0, params);
    ASSERT_EQ(1u, m_Context->m_TextContext.m_TextEntries.Size());
    ASSERT_EQ(0.0f, m_Context->m_TextContext.m_TextEntries[0].m_OutlineAlpha);

    ASSERT_EQ(dmRender::RESULT_OK, dmRender::ClearRenderObjects(m_Context));
    m_SystemFontMap->m_OutlineAlpha = old_outline_alpha;
    TextLayoutRelease(layout);
    MarkupDestroy(markup);
}

TEST_F(dmRenderTest, MarkupShadowUsesFontBlurWhenOmitted)
{
    // Separate effect quads require a multi-layer font; markup does not change its layer mode.
    m_SystemFontMap->m_LayerMask = FONT_RENDER_LAYER_FACE | FONT_RENDER_LAYER_OUTLINE | FONT_RENDER_LAYER_SHADOW;

    const char source[] = "<shadow x=1>A</shadow>";
    HMarkup markup = 0;
    ASSERT_EQ(MARKUP_RESULT_OK, MarkupCreate(source, sizeof(source) - 1, &markup, 0));

    TextLayoutSettings settings = {};
    settings.m_Size = 16.0f;
    settings.m_Width = 128.0f;
    settings.m_Leading = 1.0f;
    HTextLayout layout = 0;
    ASSERT_EQ(TEXT_RESULT_OK, TextLayoutCreateMarkup(dmRender::GetFontCollection(m_SystemFontMap), markup, &settings, &layout));

    dmRender::TextEntry te = {};
    te.m_Transform = Matrix4::identity();
    te.m_FaceColor = COLOR_WHITE_RGBA;
    te.m_OutlineColor = COLOR_TRANSPARENT_RGBA;
    te.m_ShadowColor = COLOR_WHITE_RGBA;
    te.m_ShadowAlpha = 1.0f;
    te.m_Width = settings.m_Width;
    te.m_Leading = settings.m_Leading;
    te.m_Align = dmRender::TEXT_ALIGN_LEFT;
    te.m_VAlign = dmRender::TEXT_VALIGN_TOP;
    te.m_TextLayout = layout;

    const float old_shadow_blur = m_SystemFontMap->m_ShadowBlur;
    const float old_sdf_spread = m_SystemFontMap->m_SdfSpread;
    const bool  old_is_sdf = m_SystemFontMap->m_IsSdf;
    m_SystemFontMap->m_ShadowBlur = 4.0f;
    m_SystemFontMap->m_SdfSpread = 8.0f;
    m_SystemFontMap->m_IsSdf = true;

    FontGlyphVertex vertices[12];
    memset(vertices, 0, sizeof(vertices));
    ASSERT_EQ(DM_ARRAY_SIZE(vertices), dmRender::CreateFontVertexData(m_SystemFontMap, 0, "A", te, 1.0f, 1.0f, 1.0f, vertices, DM_ARRAY_SIZE(vertices)));

    m_SystemFontMap->m_ShadowBlur = old_shadow_blur;
    m_SystemFontMap->m_SdfSpread = old_sdf_spread;
    m_SystemFontMap->m_IsSdf = old_is_sdf;

    ASSERT_EQ(1.0f, vertices[0].m_LayerMasks[2]);
    ASSERT_NEAR(1.5f + 0.5f * (0.75f - 0.25f * 4.0f / 8.0f), vertices[0].m_SdfParams[3], EPSILON);
    ASSERT_EQ(vertices[6].m_Position[0] + 1.0f, vertices[0].m_Position[0]);

    TextLayoutRelease(layout);
    MarkupDestroy(markup);
}

// Changing the vector draw size leaves the cached curve reference size unchanged.
TEST_F(dmRenderTest, VectorFontReferenceSizeIsIndependentOfDrawSize)
{
    const float old_size = m_SystemFontMap->m_Size;
    const uint8_t old_is_vector = m_SystemFontMap->m_IsVector;
    m_SystemFontMap->m_Size = 24.0f;
    m_SystemFontMap->m_IsVector = 1;

    dmRender::DrawTextParams params;
    params.m_Text = "A";
    params.m_FontSize = 48.0f;
    dmRender::DrawText(m_Context, m_SystemFontMap, 0, 0, params);
    ASSERT_EQ(24.0f, dmRender::GetFontMapSize(m_SystemFontMap));

    m_SystemFontMap->m_Size = old_size;
    m_SystemFontMap->m_IsVector = old_is_vector;
}

// Vector fonts cache numeric band data and restore the original material when switching modes.
TEST_F(dmRenderTest, SlugFontCachesNumericBandsAndRestoresLegacyMaterial)
{
    dmGraphics::HContext context = m_GraphicsContext;
    const uint64_t formats = dmGraphics::TestGetTextureFormats(context);
    dmGraphics::TestSetTextureFormats(context, dmGraphics::TestGetTextureFormats(context) | ((1ULL << dmGraphics::TEXTURE_FORMAT_RGBA16F) | (1ULL << dmGraphics::TEXTURE_FORMAT_R32UI)));
    const char* shader_src = "uniform sampler2D curve_texture; uniform utexture2D band_texture;";
    dmGraphics::ShaderDescBuilder builder;
    builder.AddShader(dmGraphics::ShaderDesc::SHADER_TYPE_VERTEX, dmGraphics::ShaderDesc::LANGUAGE_GLSL_SM330, shader_src, strlen(shader_src));
    builder.AddShader(dmGraphics::ShaderDesc::SHADER_TYPE_FRAGMENT, dmGraphics::ShaderDesc::LANGUAGE_GLSL_SM330, shader_src, strlen(shader_src));
    builder.AddTexture("curve_texture", 0, dmGraphics::ShaderDesc::SHADER_TYPE_SAMPLER2D);
    builder.AddTexture("band_texture", 1, dmGraphics::ShaderDesc::SHADER_TYPE_UTEXTURE2D);
    dmGraphics::HProgram program = dmGraphics::NewProgram(m_GraphicsContext, builder.Get(), 0, 0);
    dmRender::HMaterial material = dmRender::NewMaterial(m_Context, program);
    const char* samplers[] = { "curve_texture", "band_texture" };
    for (uint32_t i = 0; i < 2; ++i)
        ASSERT_TRUE(dmRender::SetMaterialSampler(material, dmHashString64(samplers[i]), i,
            dmGraphics::TEXTURE_WRAP_CLAMP_TO_EDGE, dmGraphics::TEXTURE_WRAP_CLAMP_TO_EDGE,
            dmGraphics::TEXTURE_FILTER_NEAREST, dmGraphics::TEXTURE_FILTER_NEAREST, 1.0f));
    dmRender::HMaterial old = dmRender::GetFontMapMaterial(m_SystemFontMap);
    dmGraphics::TestSetTextureFormats(context, dmGraphics::TestGetTextureFormats(context) & (~(1ULL << dmGraphics::TEXTURE_FORMAT_R32UI)));
    ASSERT_FALSE(dmRender::SetFontMapMaterial(m_SystemFontMap, material));
    ASSERT_EQ(old, dmRender::GetFontMapMaterial(m_SystemFontMap));
    ASSERT_FALSE(m_SystemFontMap->m_IsVector);
    dmGraphics::TestSetTextureFormats(context, dmGraphics::TestGetTextureFormats(context) | (1ULL << dmGraphics::TEXTURE_FORMAT_R32UI));
    ASSERT_TRUE(dmRender::SetFontMapMaterial(m_SystemFontMap, material));
    ASSERT_TRUE(m_SystemFontMap->m_IsVector);
    ASSERT_NE((FontVectorSlugData*)0, m_SystemFontMap->m_SlugData);
    ASSERT_NE((dmGraphics::HTexture)0, m_SystemFontMap->m_VectorBandTexture);
    const float curve[] = { 0,0, .5f,1, 1,0, 0,0 };
    FontGlyph glyph = {};
    glyph.m_Vector.m_Data = (const uint8_t*)curve;
    glyph.m_Vector.m_DataSize = sizeof(curve);
    glyph.m_Vector.m_CurveCount = 1;
    dmRender::CacheGlyph* cached = dmRender::AddGlyphToCache(m_SystemFontMap, 1, 65, &glyph, 0);
    ASSERT_NE((dmRender::CacheGlyph*)0, cached);
    ASSERT_EQ(1u, cached->m_VectorCurveCount);
    ASSERT_EQ(&glyph, cached->m_Glyph);
    FontVectorSlugData* data = m_SystemFontMap->m_SlugData;
    dmGraphics::HTexture bands = m_SystemFontMap->m_VectorBandTexture;
    ASSERT_EQ(0, memcmp(data->m_Bands.Begin(), dmGraphics::TestGetTextureData(m_GraphicsContext, bands), data->m_Bands.Size() * sizeof(uint32_t)));
    uint32_t used = data->m_Curves.Size();
    ASSERT_EQ(cached, dmRender::GetFromCache(m_SystemFontMap, 65, 2));
    ASSERT_EQ(used, data->m_Curves.Size());
    // An invalid prebaked glyph cannot reset the valid glyph's cache entry.
    glyph.m_Vector.m_DataSize -= 1;
    ASSERT_EQ((dmRender::CacheGlyph*)0, dmRender::AddGlyphToCache(m_SystemFontMap, 2, 66, &glyph, 0));
    ASSERT_EQ(cached, dmRender::GetFromCache(m_SystemFontMap, 65, 2));
    ASSERT_EQ(used, data->m_Curves.Size());
    // Atlas pressure must not invalidate vertices from this frame.
    glyph.m_Vector.m_DataSize += 1;
    uint32_t band_size = data->m_Bands.Size();
    uint32_t curve_count = data->m_CurveCount;
    uint32_t max_texels = data->m_MaxTexels;
    data->m_MaxTexels = band_size;
    ASSERT_EQ((dmRender::CacheGlyph*)0, dmRender::AddGlyphToCache(m_SystemFontMap, 2, 67, &glyph, 0));
    ASSERT_TRUE(m_SystemFontMap->m_SlugResetPending);
    ASSERT_EQ(used, data->m_Curves.Size());
    ASSERT_EQ(band_size, data->m_Bands.Size());
    ASSERT_EQ(curve_count, data->m_CurveCount);
    ASSERT_EQ(cached, dmRender::GetFromCache(m_SystemFontMap, 65, 2));
    ASSERT_EQ(0, memcmp(data->m_Bands.Begin(), dmGraphics::TestGetTextureData(m_GraphicsContext, bands), band_size * sizeof(uint32_t)));
    data->m_MaxTexels = max_texels;
    dmRender::PrepareVectorCache(m_SystemFontMap, 3);
    ASSERT_EQ((dmRender::CacheGlyph*)0, dmRender::GetFromCache(m_SystemFontMap, 65, 3));
    ASSERT_FALSE(m_SystemFontMap->m_SlugResetPending);
    ASSERT_EQ(0u, data->m_Curves.Size());
    ASSERT_NE((dmRender::CacheGlyph*)0, dmRender::AddGlyphToCache(m_SystemFontMap, 3, 67, &glyph, 0));
    // Exercise the production layout-to-vertex bridge with prebaked curves.
    m_GlyphBank->m_Glyphs[65].m_VectorData = (const uint8_t*)curve;
    m_GlyphBank->m_Glyphs[65].m_VectorDataSize = sizeof(curve);
    m_SystemFontMap->m_LayerMask = FONT_RENDER_LAYER_FACE;
    m_SystemFontMap->m_OutlineWidth = 0.0f;
    dmRender::TextEntry te = {};
    te.m_Transform = Matrix4::identity();
    te.m_FaceColor = COLOR_WHITE_RGBA;
    te.m_Width = 128.0f;
    te.m_Leading = 1.0f;
    te.m_Align = dmRender::TEXT_ALIGN_LEFT;
    te.m_VAlign = dmRender::TEXT_VALIGN_TOP;
    dmRender::FontDefaultVertex vertices[6];
    ASSERT_EQ(6u, dmRender::CreateFontVertexData(m_SystemFontMap, 4, "A", te,
        1.0f, 1.0f, 1.0f, (uint8_t*)vertices, 6));
    for (uint32_t i = 0; i < 6; ++i)
    {
        ASSERT_EQ(1.0f, vertices[i].m_VectorTexcoord[2]);
        ASSERT_EQ(8.0f, vertices[i].m_VectorEffectParams[0]);
        ASSERT_EQ(8.0f, vertices[i].m_VectorEffectParams[1]);
        ASSERT_EQ(0.0f, vertices[i].m_VectorEffectParams[2]);
        ASSERT_EQ(0.0f, vertices[i].m_VectorEffectParams[3]);
        ASSERT_EQ(255u, vertices[i].m_VectorColor[3]);
    }
    // Bitmap effects must use top-down atlas rows on the bottom-up vector quad.
    ASSERT_TRUE(dmRender::SetFontMapMaterial(m_SystemFontMap, old));
    m_SystemFontMap->m_VectorBitmapEffects = true;
    m_SystemFontMap->m_LayerMask = FONT_RENDER_LAYER_FACE | FONT_RENDER_LAYER_OUTLINE | FONT_RENDER_LAYER_SHADOW;
    m_SystemFontMap->m_OutlineWidth = 2.0f;
    m_SystemFontMap->m_CacheCellMaxAscent = 2;
    ASSERT_TRUE(dmRender::SetFontMapMaterial(m_SystemFontMap, material));
    const uint8_t bitmap[45] = {}; // One by three glyph texels, plus a one-texel border.
    m_GlyphBank->m_Provider.m_GlyphPadding = 1;
    m_SystemFontMap->m_CacheCellPadding = 1;
    FontGlyphBankGlyph& effect_glyph = m_GlyphBank->m_Glyphs[66];
    effect_glyph.m_VectorData = (const uint8_t*)curve;
    effect_glyph.m_VectorDataSize = sizeof(curve);
    effect_glyph.m_Data = bitmap;
    effect_glyph.m_DataSize = sizeof(bitmap);
    effect_glyph.m_OutlineWidth = 1;
    effect_glyph.m_OutlineLeftBearing = effect_glyph.m_LeftBearing;
    effect_glyph.m_OutlineAscent = 2;
    effect_glyph.m_OutlineDescent = 1;
    m_GlyphBank->m_Provider.m_GlyphChannels = 3;
    te.m_OutlineColor = te.m_ShadowColor = COLOR_WHITE_RGBA;
    dmRender::FontDefaultVertex effect_vertices[18];
    ASSERT_EQ(18u, dmRender::CreateFontVertexData(m_SystemFontMap, 5, "B", te,
        1.0f, 1.0f, 1.0f, (uint8_t*)effect_vertices, 18));
    for (uint32_t layer = 0; layer < 2; ++layer)
    {
        const dmRender::FontDefaultVertex* quad = effect_vertices + layer * 6;
        ASSERT_LT(quad[0].m_Position[1], quad[1].m_Position[1]);
        ASSERT_GT(quad[0].m_VectorTexcoord[1], quad[1].m_VectorTexcoord[1]);
        ASSERT_EQ(layer == 0 ? 2.0f : 1.0f, quad[0].m_VectorTexcoord[3]);
        ASSERT_EQ(1.0f, quad[2].m_Position[0] - quad[0].m_Position[0]);
        ASSERT_EQ(3.0f, quad[1].m_Position[1] - quad[0].m_Position[1]);
        ASSERT_NEAR(1.0f / 128.0f, quad[2].m_VectorTexcoord[0] - quad[0].m_VectorTexcoord[0], EPSILON);
        ASSERT_NEAR(3.0f / 128.0f, quad[0].m_VectorTexcoord[1] - quad[1].m_VectorTexcoord[1], EPSILON);
    }

    // The 1x3 face still meets the bitmap outline at UV (0, 0), inside the padded quad.
    ASSERT_NEAR(effect_vertices[6].m_Position[0], effect_vertices[12].m_Position[0] - effect_vertices[12].m_VectorTexcoord[0], EPSILON);
    ASSERT_NEAR(effect_vertices[6].m_Position[1], effect_vertices[12].m_Position[1] - effect_vertices[12].m_VectorTexcoord[1] * 3.0f, EPSILON);
    ASSERT_LT(effect_vertices[12].m_VectorTexcoord[1], effect_vertices[13].m_VectorTexcoord[1]);
    ASSERT_TRUE(dmRender::SetFontMapMaterial(m_SystemFontMap, old));
    ASSERT_FALSE(m_SystemFontMap->m_IsVector);
    ASSERT_EQ((FontVectorSlugData*)0, m_SystemFontMap->m_SlugData);
    ASSERT_EQ((dmGraphics::HTexture)0, m_SystemFontMap->m_VectorBandTexture);
    dmGraphics::TestSetTextureFormats(context, formats);
    dmRender::DeleteMaterial(m_Context, material);
    dmGraphics::DeleteProgram(m_GraphicsContext, program);
}

class VectorFontTest : public dmRenderTest
{
protected:
    dmRender::HMaterial m_OriginalMaterial;
    dmRender::HMaterial m_Material;
    dmGraphics::HProgram m_Program;
    uint64_t m_Formats;

    void CreateVectorMaterial(bool color, dmRender::HMaterial* material, dmGraphics::HProgram* program)
    {
        const char*                   shader_src = color ? "uniform sampler2D curve_texture; uniform utexture2D band_texture; uniform sampler2D effect_bitmap; uniform sampler2D paint_texture;" :
                                                           "uniform sampler2D curve_texture; uniform utexture2D band_texture; uniform sampler2D effect_bitmap;";
        dmGraphics::ShaderDescBuilder builder;
        builder.AddShader(dmGraphics::ShaderDesc::SHADER_TYPE_VERTEX, dmGraphics::ShaderDesc::LANGUAGE_GLSL_SM330, shader_src, strlen(shader_src));
        builder.AddShader(dmGraphics::ShaderDesc::SHADER_TYPE_FRAGMENT, dmGraphics::ShaderDesc::LANGUAGE_GLSL_SM330, shader_src, strlen(shader_src));
        // Even a shader that only reads position must keep the vector font layout.
        builder.AddInput(dmGraphics::ShaderDesc::SHADER_TYPE_VERTEX, "position", 0, dmGraphics::ShaderDesc::SHADER_TYPE_VEC4);
        builder.AddTexture("curve_texture", 0, dmGraphics::ShaderDesc::SHADER_TYPE_SAMPLER2D);
        builder.AddTexture("band_texture", 1, dmGraphics::ShaderDesc::SHADER_TYPE_UTEXTURE2D);
        builder.AddTexture("effect_bitmap", 2, dmGraphics::ShaderDesc::SHADER_TYPE_SAMPLER2D);
        if (color)
            builder.AddTexture("paint_texture", 3, dmGraphics::ShaderDesc::SHADER_TYPE_SAMPLER2D);
        *program = dmGraphics::NewProgram(m_GraphicsContext, builder.Get(), 0, 0);
        *material = dmRender::NewMaterial(m_Context, *program);
        const char* samplers[] = { "curve_texture", "band_texture", "effect_bitmap", "paint_texture" };
        for (uint32_t i = 0; i < (color ? 4u : 3u); ++i)
            ASSERT_TRUE(dmRender::SetMaterialSampler(*material, dmHashString64(samplers[i]), i,
                dmGraphics::TEXTURE_WRAP_CLAMP_TO_EDGE, dmGraphics::TEXTURE_WRAP_CLAMP_TO_EDGE,
                dmGraphics::TEXTURE_FILTER_NEAREST, dmGraphics::TEXTURE_FILTER_NEAREST, 1.0f));
    }

    void SetUp() override
    {
        dmRenderTest::SetUp();
        dmGraphics::HContext context = m_GraphicsContext;
        m_Formats = dmGraphics::TestGetTextureFormats(context);
        dmGraphics::TestSetTextureFormats(context, dmGraphics::TestGetTextureFormats(context) | ((1ULL << dmGraphics::TEXTURE_FORMAT_RGBA16F) | (1ULL << dmGraphics::TEXTURE_FORMAT_R32UI)));
        CreateVectorMaterial(true, &m_Material, &m_Program);
        m_OriginalMaterial = dmRender::GetFontMapMaterial(m_SystemFontMap);
        m_SystemFontMap->m_Size = 1.0f;
        ASSERT_TRUE(dmRender::SetFontMapMaterial(m_SystemFontMap, m_Material));
        static const float curve[] = { 0,0, .5f,1, 1,0, 0,0 };
        m_GlyphBank->m_Glyphs[65].m_VectorData = (const uint8_t*)curve;
        m_GlyphBank->m_Glyphs[65].m_VectorDataSize = sizeof(curve);
        m_GlyphBank->m_Glyphs[65].m_OutlineWidth = 1;
        m_GlyphBank->m_Glyphs[65].m_OutlineAscent = 2;
        m_GlyphBank->m_Glyphs[65].m_OutlineDescent = 1;
    }

    void TearDown() override
    {
        dmRender::SetFontMapMaterial(m_SystemFontMap, m_OriginalMaterial);
        dmGraphics::TestSetTextureFormats(m_GraphicsContext, m_Formats);
        dmRender::DeleteMaterial(m_Context, m_Material);
        dmGraphics::DeleteProgram(m_GraphicsContext, m_Program);
        dmRenderTest::TearDown();
    }

    uint32_t Render(const char* source, bool markup, dmRender::FontDefaultVertex* vertices, uint32_t capacity, float elapsed = 0.0f, float font_size = 1.0f)
    {
        TextLayoutSettings settings = {};
        settings.m_Size = font_size;
        settings.m_Width = 128.0f;
        settings.m_Leading = 1.0f;
        HTextLayout layout = 0;
        HMarkup document = 0;
        if (markup)
        {
            EXPECT_EQ(MARKUP_RESULT_OK, MarkupCreate(source, strlen(source), &document, 0));
            EXPECT_EQ(TEXT_RESULT_OK, TextLayoutCreateMarkup(dmRender::GetFontCollection(m_SystemFontMap), document, &settings, &layout));
        }
        else
            layout = CreateTextLayout(m_SystemFontMap, source, settings);
        TextLayoutUpdate(layout, elapsed);
        dmRender::TextEntry te = {};
        te.m_Transform = Matrix4::identity();
        te.m_FaceColor = te.m_OutlineColor = te.m_ShadowColor = COLOR_WHITE_RGBA;
        te.m_OutlineAlpha = te.m_ShadowAlpha = 1.0f;
        te.m_Width = settings.m_Width;
        te.m_Leading = settings.m_Leading;
        te.m_FontSize = font_size;
        te.m_Align = dmRender::TEXT_ALIGN_LEFT;
        te.m_VAlign = dmRender::TEXT_VALIGN_TOP;
        te.m_TextLayout = layout;
        te.m_Material = m_Material;
        const uint32_t count = dmRender::CreateFontVertexData(m_SystemFontMap, 1, "", te, 1.0f, 1.0f, 1.0f, (uint8_t*)vertices, capacity);
        TextLayoutRelease(layout);
        if (document)
            MarkupDestroy(document);
        return count;
    }

    void RenderWithoutPrewarm(const char* path, bool effects)
    {
        HFont font = FontLoadFromPath(path);
        ASSERT_NE((HFont)0, font);
        HFontCollection collection = FontCollectionCreate();
        FontCollectionAddFont(collection, font);
        dmRender::FontMapParams params;
        params.m_FontCollection = collection;
        params.m_Size = 36;
        params.m_IsDynamic = 1;
        params.m_CacheWidth = params.m_CacheHeight = 64;
        params.m_CacheMaxWidth = params.m_CacheMaxHeight = 512;
        params.m_CacheCellWidth = params.m_CacheCellHeight = 0;
        params.m_CacheCellMaxAscent = 0;
        params.m_VectorBitmapEffects = effects;
        params.m_GlyphChannels = effects ? 3 : 1;
        params.m_LayerMask = effects ? 7 : 1;
        params.m_OutlineWidth = effects ? 2.0f : 0.0f;
        params.m_OutlineAlpha = params.m_ShadowAlpha = effects ? 1.0f : 0.0f;
        params.m_ShadowBlur = effects ? 2.0f : 0.0f;
        params.m_SdfSpread = effects ? 11.0f : 3.0f;
        dmRender::HFontMap map = dmRender::NewFontMap(m_Context, m_GraphicsContext, params);
        ASSERT_TRUE(dmRender::SetFontMapMaterial(map, m_Material));
        dmRender::DrawTextParams draw;
        draw.m_Text = "Wi";
        draw.m_Width = 128.0f;
        draw.m_FaceColor = draw.m_OutlineColor = draw.m_ShadowColor = Vector4(1.0f);
        for (uint32_t frame = 0; frame < 3; ++frame)
        {
            dmRender::ClearRenderObjects(m_Context);
            dmRender::RenderListBegin(m_Context);
            dmRender::DrawText(m_Context, map, 0, 0, draw);
            dmRender::FlushTexts(m_Context, dmRender::RENDER_ORDER_AFTER_WORLD, true);
            dmRender::RenderListEnd(m_Context);
            dmRender::DrawRenderList(m_Context, 0, 0, 0, dmRender::SORT_BACK_TO_FRONT);
        }
        const dmRender::FontDefaultVertex* vertices = (const dmRender::FontDefaultVertex*)m_Context->m_TextContext.m_ClientBuffer;
        uint32_t visible_vertices = 0;
        for (uint32_t i = 0; i < m_Context->m_TextContext.m_VertexIndex; ++i)
            visible_vertices += vertices[i].m_VectorColor[3] != 0;
        EXPECT_EQ(effects ? 36u : 12u, visible_vertices);
        EXPECT_GT(map->m_CacheCellCount, 0u);

        if (effects)
        {
            // A taller glyph in a later batch must not recreate the texture
            // already captured by the earlier batch in this render dispatch.
            const dmGraphics::HTexture texture = map->m_VectorSdfTexture;
            dmRender::ClearRenderObjects(m_Context);
            m_Context->m_RenderObjects.SetCapacity(3);
            dmRender::RenderListBegin(m_Context);
            draw.m_RenderOrder = 0;
            dmRender::DrawText(m_Context, map, 0, 1, draw);
            draw.m_RenderOrder = 1;
            draw.m_Text = "\xc3\x85"; // A with ring above.
            dmRender::DrawText(m_Context, map, 0, 2, draw);
            draw.m_RenderOrder = 2;
            draw.m_Text = "Wi";
            dmRender::DrawText(m_Context, map, 0, 3, draw);
            dmRender::FlushTexts(m_Context, dmRender::RENDER_ORDER_AFTER_WORLD, true);
            dmRender::RenderListEnd(m_Context);
            dmRender::DrawRenderList(m_Context, 0, 0, 0, dmRender::SORT_BACK_TO_FRONT);
            EXPECT_TRUE(map->m_IsCacheSizeDirty);
            EXPECT_EQ(texture, map->m_VectorSdfTexture);
        }
        dmRender::ClearRenderObjects(m_Context);
        dmRender::DeleteFontMap(map);
        FontDestroy(font);
    }
};

// The configured band count must reach both the lookup tables and every glyph vertex.
TEST_F(VectorFontTest, BandCountMatchesCacheAndVertices)
{
    const uint32_t values[] = { 1, 8, 16, 32 };
    dmRender::HFontMap original_map = m_SystemFontMap;
    for (uint32_t i = 0; i < DM_ARRAY_SIZE(values); ++i)
    {
        m_Context->m_VectorFontBands = values[i];
        HFontCollection collection = FontCollectionCreate();
        FontCollectionAddFont(collection, m_Font);
        dmRender::FontMapParams params;
        params.m_FontCollection = collection;
        params.m_Size = 1;
        params.m_CacheWidth = params.m_CacheHeight = 128;
        params.m_CacheCellWidth = params.m_CacheCellHeight = 8;
        m_SystemFontMap = dmRender::NewFontMap(m_Context, m_GraphicsContext, params);
        ASSERT_TRUE(dmRender::SetFontMapMaterial(m_SystemFontMap, m_Material));
        dmRender::FontDefaultVertex vertices[6];
        ASSERT_EQ(6u, Render("A", false, vertices, DM_ARRAY_SIZE(vertices)));
        EXPECT_EQ(values[i] * 2, m_SystemFontMap->m_SlugData->m_BandReferences);
        EXPECT_EQ(values[i] * 4, m_SystemFontMap->m_SlugData->m_BandTexels);
        for (uint32_t v = 0; v < DM_ARRAY_SIZE(vertices); ++v)
        {
            EXPECT_EQ((float)values[i], vertices[v].m_FaceColor[0]);
            EXPECT_EQ((float)values[i], vertices[v].m_VectorEffectParams[0]);
        }

        // Extending a legacy gradient onto the padded corners must preserve the band count.
        ASSERT_EQ(6u, Render("<gradient tl=#ff0000 tr=#0000ff bl=#ff0000 br=#0000ff fit=glyph>A</gradient>", true, vertices, DM_ARRAY_SIZE(vertices)));
        ASSERT_NE(vertices[0].m_VectorColor[0], vertices[2].m_VectorColor[0]);
        for (uint32_t v = 0; v < DM_ARRAY_SIZE(vertices); ++v)
        {
            EXPECT_EQ((float)values[i], vertices[v].m_FaceColor[0]);
        }

        dmRender::DeleteFontMap(m_SystemFontMap);
        m_SystemFontMap = original_map;
    }
}

// Atlas overflow recovery must preserve queued texture handles and every glyph.
TEST_F(VectorFontTest, OverflowKeepsQueuedTexturesAndFirstGlyph)
{
    m_SystemFontMap->m_VectorBitmapEffects = true;
    m_SystemFontMap->m_LayerMask = FONT_RENDER_LAYER_FACE;
    dmRender::DrawTextParams draw;
    draw.m_Text = "AA";
    draw.m_Width = 128.0f;
    draw.m_FaceColor = Vector4(1.0f);
    for (uint32_t pass = 0; pass < 2; ++pass)
    {
        dmRender::ClearRenderObjects(m_Context);
        dmRender::RenderListBegin(m_Context);
        dmRender::DrawText(m_Context, m_SystemFontMap, 0, 0, draw);
        dmRender::FlushTexts(m_Context, dmRender::RENDER_ORDER_AFTER_WORLD, true);
        dmRender::RenderListEnd(m_Context);
        dmRender::DrawRenderList(m_Context, 0, 0, 0, dmRender::SORT_BACK_TO_FRONT);
        dmRender::TextContext& text = m_Context->m_TextContext;
        ASSERT_EQ(sizeof(dmRender::FontDefaultVertex), dmGraphics::GetVertexDeclarationStride(text.m_RenderObjects[0].m_VertexDeclaration));
        const dmRender::FontDefaultVertex* vertices = (const dmRender::FontDefaultVertex*)text.m_ClientBuffer;
        uint32_t visible = 0;
        for (uint32_t i = 0; i < text.m_VertexIndex; ++i)
            visible += vertices[i].m_VectorColor[3] != 0;
        EXPECT_EQ(12u, visible);
        EXPECT_EQ(m_SystemFontMap->m_VectorSdfTexture, text.m_RenderObjects[0].m_Textures[2]);
        if (pass == 0)
        {
            const float curve[] = { 0,0, .5f,1, 1,0, 0,0 };
            FontGlyph glyph = {};
            glyph.m_Vector.m_Data = (const uint8_t*)curve;
            glyph.m_Vector.m_DataSize = sizeof(curve);
            glyph.m_Vector.m_CurveCount = 1;
            FontVectorSlugData* data = m_SystemFontMap->m_SlugData;
            uint32_t maximum = data->m_MaxTexels;
            data->m_MaxTexels = data->m_Bands.Size();
            EXPECT_EQ((dmRender::CacheGlyph*)0, dmRender::AddGlyphToCache(m_SystemFontMap, text.m_Frame, 999, &glyph, 0));
            EXPECT_TRUE(m_SystemFontMap->m_SlugResetPending);
            data->m_MaxTexels = maximum;
        }
    }
}

// A visible glyph set larger than the initial numeric atlas must fit after
// growth, without replacing textures or invalidating records in the same frame.
TEST_F(VectorFontTest, AtlasGrowsBetweenFramesToFitVisibleGlyphs)
{
    float       curves[64 * 8];
    const float curve[] = { 0, 0, .5f, 1, 1, 0, 0, 0 };
    for (uint32_t i = 0; i < 64; ++i)
        memcpy(curves + i * 8, curve, sizeof(curve));
    FontGlyph glyph = {};
    glyph.m_Vector.m_Data = (const uint8_t*)curves;
    glyph.m_Vector.m_DataSize = sizeof(curves);
    glyph.m_Vector.m_CurveCount = 64;
    FontVectorSlugData* data = m_SystemFontMap->m_SlugData;
    const uint32_t      initial_capacity = data->m_MaxTexels;
    uint32_t            cached_count = 0;
    for (uint32_t frame = 1; frame <= 4; ++frame)
    {
        dmRender::PrepareVectorCache(m_SystemFontMap, frame);
        const dmGraphics::HTexture curves_texture = m_SystemFontMap->m_Texture;
        const dmGraphics::HTexture bands_texture = m_SystemFontMap->m_VectorBandTexture;
        cached_count = 0;
        for (uint32_t i = 0; i < 100; ++i)
        {
            dmRender::CacheGlyph* cached = dmRender::GetFromCache(m_SystemFontMap, i, frame);
            if (!cached)
                cached = dmRender::AddGlyphToCache(m_SystemFontMap, frame, i, &glyph, 0);
            cached_count += cached != 0;
        }
        dmRender::PrepareVectorCache(m_SystemFontMap, frame);
        ASSERT_EQ(curves_texture, m_SystemFontMap->m_Texture);
        ASSERT_EQ(bands_texture, m_SystemFontMap->m_VectorBandTexture);
        ASSERT_NE((dmRender::CacheGlyph*)0, dmRender::GetFromCache(m_SystemFontMap, 0, frame));
        if (frame == 1)
        {
            ASSERT_LT(cached_count, 100u);
            ASSERT_TRUE(m_SystemFontMap->m_SlugResetPending);
        }
    }
    EXPECT_EQ(100u, cached_count);
    EXPECT_FALSE(m_SystemFontMap->m_SlugResetPending);
    EXPECT_GT(data->m_MaxTexels, initial_capacity);
    ASSERT_EQ(data->m_MaxTexels / FONT_VECTOR_SLUG_WIDTH, dmGraphics::GetTextureHeight(m_GraphicsContext, m_SystemFontMap->m_Texture));
    ASSERT_EQ(data->m_MaxTexels / FONT_VECTOR_SLUG_WIDTH, dmGraphics::GetTextureHeight(m_GraphicsContext, m_SystemFontMap->m_VectorBandTexture));
    dmGraphics::HTexture bands = m_SystemFontMap->m_VectorBandTexture;
    ASSERT_EQ(0, memcmp(data->m_Bands.Begin(), dmGraphics::TestGetTextureData(m_GraphicsContext, bands), data->m_Bands.Size() * sizeof(uint32_t)));
}

// A band header texel must reach the glyph cache and the face vertices unchanged at any
// position in the largest band atlas (4096 x 256 texels, so 20 bits).
TEST_F(VectorFontTest, BandHeaderTexelsUseTwentyBits)
{
    m_SystemFontMap->m_VectorBitmapEffects = false;
    m_SystemFontMap->m_LayerMask = FONT_RENDER_LAYER_FACE;
    m_SystemFontMap->m_SlugOverflowFrame = 0;
    const float curve[] = { 0, 0, .5f, 1, 1, 0, 0, 0 };
    FontGlyph   glyph = {};
    glyph.m_Vector.m_Data = (const uint8_t*)curve;
    glyph.m_Vector.m_DataSize = sizeof(curve);
    glyph.m_Vector.m_CurveCount = 1;
    const uint32_t max_texels = FONT_VECTOR_SLUG_WIDTH * FONT_VECTOR_SLUG_MAX_HEIGHT;
    uint32_t       frame = 1;
    // Each deferred reset doubles the atlas height until it reaches the maximum.
    for (uint32_t i = 0; i < 16 && m_SystemFontMap->m_SlugData->m_MaxTexels < max_texels; ++i)
    {
        m_SystemFontMap->m_SlugResetPending = true;
        dmRender::PrepareVectorCache(m_SystemFontMap, ++frame);
    }

    FontVectorSlugData* data = m_SystemFontMap->m_SlugData;
    ASSERT_EQ(max_texels, data->m_MaxTexels);
    // The last header in row 15 still fits in 16 bits. The first header in row 16 does not.
    // A header in row 255 sets all of bits 16-19. With the default 8 bands, a header block
    // is 16 texels, so a header at the end of row 15 stays in that row.
    const uint32_t texels[] = { 16 * FONT_VECTOR_SLUG_WIDTH - 16, 16 * FONT_VECTOR_SLUG_WIDTH, 255 * FONT_VECTOR_SLUG_WIDTH };
    for (uint32_t i = 0; i < DM_ARRAY_SIZE(texels); ++i)
    {
        m_SystemFontMap->m_SlugResetPending = true;
        dmRender::PrepareVectorCache(m_SystemFontMap, ++frame);
        data->m_Bands.SetSize(texels[i]);
        dmRender::CacheGlyph* cached = dmRender::AddGlyphToCache(m_SystemFontMap, frame, 999, &glyph, 0);
        ASSERT_NE((dmRender::CacheGlyph*)0, cached);
        EXPECT_EQ(texels[i], cached->m_VectorCurveTexel);

        m_SystemFontMap->m_SlugResetPending = true;
        dmRender::PrepareVectorCache(m_SystemFontMap, ++frame);
        data->m_Bands.SetSize(texels[i]);
        dmRender::FontDefaultVertex vertices[6];
        ASSERT_EQ(6u, Render("A", false, vertices, DM_ARRAY_SIZE(vertices)));
        for (uint32_t v = 0; v < DM_ARRAY_SIZE(vertices); ++v)
        {
            EXPECT_EQ((float)texels[i], vertices[v].m_Position[2]);
        }
    }
}

// Inherited offsets scale with vector glyphs and decorations; explicit pixel offsets stay fixed.
TEST_F(VectorFontTest, RichTextShadowOffsetsScaleWithGlyphsAndDecorations)
{
    const uint8_t bitmap[45] = {};
    m_GlyphBank->m_Provider.m_GlyphPadding = 1;
    m_GlyphBank->m_Provider.m_GlyphChannels = 3;
    m_GlyphBank->m_Glyphs[65].m_Data = bitmap;
    m_GlyphBank->m_Glyphs[65].m_DataSize = sizeof(bitmap);
    m_SystemFontMap->m_CacheCellPadding = 1;
    m_SystemFontMap->m_CacheCellMaxAscent = 2;
    m_SystemFontMap->m_VectorBitmapEffects = true;
    m_SystemFontMap->m_LayerMask = FONT_RENDER_LAYER_FACE | FONT_RENDER_LAYER_SHADOW;
    ASSERT_TRUE(dmRender::SetFontMapMaterial(m_SystemFontMap, m_Material));
    const char* inherited = "<shadow color=#ff0000><size=2em><ul>A</ul></size></shadow>";
    const char* explicit_offsets = "<shadow color=#ff0000 x=3 y=-2><size=2em><ul>A</ul></size></shadow>";
    for (uint32_t size = 1; size <= 2; ++size)
    {
        dmRender::FontDefaultVertex before[24] = {};
        dmRender::FontDefaultVertex after[24] = {};
        m_SystemFontMap->m_ShadowX = m_SystemFontMap->m_ShadowY = 0;
        ASSERT_EQ(24u, Render(inherited, true, before, 24, 0.0f, (float)size));
        m_SystemFontMap->m_ShadowX = 3;
        m_SystemFontMap->m_ShadowY = -2;
        for (uint32_t explicit_offset = 0; explicit_offset < 2; ++explicit_offset)
        {
            ASSERT_EQ(24u, Render(explicit_offset ? explicit_offsets : inherited, true, after, 24, 0.0f, (float)size));
            const float scale = explicit_offset ? 1.0f : 2.0f * size;
            for (uint32_t vertex = 0; vertex < 24; ++vertex)
            {
                const float shadow_scale = vertex < 12 ? scale : 0.0f;
                ASSERT_NEAR(3.0f * shadow_scale, after[vertex].m_Position[0] - before[vertex].m_Position[0], EPSILON);
                ASSERT_NEAR(-2.0f * shadow_scale, after[vertex].m_Position[1] - before[vertex].m_Position[1], EPSILON);
            }
        }
    }
}

// Dynamic face-only vector fonts render on demand without a prewarmed glyph cache.
TEST_F(VectorFontTest, DynamicFaceWithoutPrewarm)
{
    RenderWithoutPrewarm("../font/src/test/data/vera_mo_bd.ttf", false);
    RenderWithoutPrewarm("../font/src/test/data/SourceCodePro-Regular.otf", false);
}

// Dynamic vector effects initialize their cache when first rendered without prewarming.
TEST_F(VectorFontTest, DynamicEffectsWithoutPrewarm)
{
    RenderWithoutPrewarm("../font/src/test/data/vera_mo_bd.ttf", true);
    RenderWithoutPrewarm("../font/src/test/data/SourceCodePro-Regular.otf", true);
}

// Curve/band-only Slug materials retain ordinary outlines when switching from
// color rendering, rather than interpreting color vertices as solid decorations.
TEST_F(VectorFontTest, ColorRequiresPaintSampler)
{
    dmRender::HMaterial  material;
    dmGraphics::HProgram program;
    CreateVectorMaterial(false, &material, &program);
    ASSERT_EQ(dmRender::INVALID_SAMPLER_UNIT, dmRender::GetMaterialSamplerUnit(material, dmHashString64("paint_texture")));
    HFont font = FontLoadFromPath("../font/src/test/data/color-test.ttf");
    ASSERT_NE((HFont)0, font);
    HFontCollection collection = dmRender::GetFontCollection(m_SystemFontMap);
    FontCollectionRemoveFont(collection, m_Font);
    FontCollectionAddFont(collection, font);
    dmRender::HMaterial original = m_Material;
    for (uint32_t pass = 0; pass < 3; ++pass)
    {
        bool color = pass != 1;
        EXPECT_TRUE(dmRender::SetFontMapMaterial(m_SystemFontMap, color ? original : material));
        m_Material = color ? original : material;
        dmRender::FontDefaultVertex vertices[6];
        EXPECT_EQ(6u, Render("J", false, vertices, DM_ARRAY_SIZE(vertices)));
        for (uint32_t i = 0; i < DM_ARRAY_SIZE(vertices); ++i)
            EXPECT_EQ(color ? 4.0f : 0.0f, vertices[i].m_VectorTexcoord[3]);
        EXPECT_EQ(color ? 1u : 0u, m_SystemFontMap->m_VectorPaint->m_Glyphs.Size());
    }
    m_Material = original;
    FontCollectionRemoveFont(collection, font);
    FontCollectionAddFont(collection, m_Font);
    FontDestroy(font);
    dmRender::DeleteMaterial(m_Context, material);
    dmGraphics::DeleteProgram(m_GraphicsContext, program);
}

// A per-draw override must reject paint vertices even after another draw warms the color cache.
TEST_F(VectorFontTest, ColorRequiresDrawMaterialPaintSampler)
{
    dmRender::HMaterial  material;
    dmGraphics::HProgram program;
    CreateVectorMaterial(false, &material, &program);
    HFont font = FontLoadFromPath("../font/src/test/data/color-test.ttf");
    ASSERT_NE((HFont)0, font);
    HFontCollection collection = dmRender::GetFontCollection(m_SystemFontMap);
    FontCollectionRemoveFont(collection, m_Font);
    FontCollectionAddFont(collection, font);
    dmRender::HMaterial original = m_Material;
    for (uint32_t pass = 0; pass < 4; ++pass)
    {
        const bool color = pass % 2 != 0;
        m_Material = color ? original : material;
        dmRender::FontDefaultVertex vertices[6];
        EXPECT_EQ(6u, Render("J", false, vertices, 6));
        for (uint32_t i = 0; i < 6; ++i)
            EXPECT_EQ(color ? 4.0f : 0.0f, vertices[i].m_VectorTexcoord[3]);
        EXPECT_EQ(pass == 0 ? 0u : 1u, m_SystemFontMap->m_VectorPaint->m_Glyphs.Size());
        EXPECT_EQ(original, dmRender::GetFontMapMaterial(m_SystemFontMap));
    }
    m_Material = original;
    FontCollectionRemoveFont(collection, font);
    FontCollectionAddFont(collection, m_Font);
    FontDestroy(font);
    dmRender::DeleteMaterial(m_Context, material);
    dmGraphics::DeleteProgram(m_GraphicsContext, program);
}

// Color glyphs use the same rigid cluster frame as ordinary glyphs on arcs and 3D paths.
TEST_F(VectorFontTest, ColorFollowsArcAndCurve)
{
    HFont font = FontLoadFromPath("../font/src/test/data/color-test.ttf");
    ASSERT_NE((HFont)0, font);
    HFontCollection collection = dmRender::GetFontCollection(m_SystemFontMap);
    FontCollectionRemoveFont(collection, m_Font);
    FontCollectionAddFont(collection, font);
    TextLayoutSettings settings = {};
    settings.m_Size = 32;
    settings.m_Width = 128;
    settings.m_Leading = 1;
    HTextLayout layout = CreateTextLayout(m_SystemFontMap, "J", settings);
    ASSERT_NE((HTextLayout)0, layout);
    dmRender::TextEntry entry = {};
    entry.m_Transform = Matrix4::identity();
    entry.m_TextLayout = layout;
    entry.m_Material = m_Material;
    entry.m_FontSize = settings.m_Size;
    entry.m_Width = settings.m_Width;
    entry.m_FaceColor = COLOR_WHITE_RGBA;
    entry.m_Align = dmRender::TEXT_ALIGN_LEFT;
    entry.m_VAlign = dmRender::TEXT_VALIGN_TOP;
    FontTextCurveKnot knots[2] = {};
    knots[0].m_Position = Vector3(0, 40, 20);
    knots[1].m_Position = Vector3(128, 40, 20);
    knots[0].m_OutHandle = Vector3(128.0f / 3, 0, 0);
    knots[1].m_InHandle = -knots[0].m_OutHandle;
    knots[0].m_RollDegrees = knots[1].m_RollDegrees = 30;
    knots[0].m_Scale = knots[1].m_Scale = 1.5f;
    HFontTextCurve curve = FontTextCurveCreate(knots, 2, false, Vector3(0, 1, 0));
    ASSERT_NE((HFontTextCurve)0, curve);
    const TextLine& line = TextLayoutGetLines(layout)[0];
    float layout_width, layout_height;
    TextLayoutGetBounds(layout, &layout_width, &layout_height);
    const float baseline = dmRender::OffsetLayoutY(entry.m_VAlign, entry.m_Height, layout_height) + line.m_Baseline;
    const float padding = m_SystemFontMap->m_IsMonospaced ? m_SystemFontMap->m_Padding : 0;
    const float x = -padding * 0.5f;
    const float pivot = FontGetTextClusterPivot(TextLayoutGetGlyphs(layout), &line, 0, x, TextLayoutGetLineOriginX(layout, 0), 0);
    const float scale = FontGetScaleFromSize(font, settings.m_Size);
    for (uint32_t mode = 0; mode < 3; ++mode)
    {
        entry.m_ArcRadius = 100;
        entry.m_ArcAngle = mode == 1 ? 90 : 0;
        entry.m_Curve = mode == 2 ? curve : 0;
        Matrix4 frame = Matrix4::identity();
        if (entry.m_Curve)
        {
            frame = FontTextCurveGetTransform(curve, pivot, baseline);
        }
        else if (entry.m_ArcAngle)
        {
            FontTextArc arc;
            ASSERT_TRUE(FontPrepareTextArc(layout, entry.m_Width, 0, entry.m_Align, entry.m_VAlign, padding, entry.m_ArcRadius, entry.m_ArcAngle, &arc));
            FontGetTextArcTransform(&arc, pivot, baseline, (float*)&frame);
        }
        dmRender::FontDefaultVertex vertices[6];
        ASSERT_EQ(6u, dmRender::CreateFontVertexData(m_SystemFontMap, 1, "", entry, 1, 1, 1, (uint8_t*)vertices, 6));
        for (uint32_t i = 0; i < 6; ++i)
        {
            const Vector4 expected = frame * Point3(x + vertices[i].m_UV[0] * scale, baseline + vertices[i].m_UV[1] * scale, 0);
            EXPECT_EQ(4.0f, vertices[i].m_VectorTexcoord[3]);
            EXPECT_NEAR(expected.getX(), vertices[i].m_Position[0], EPSILON);
            EXPECT_NEAR(expected.getY(), vertices[i].m_Position[1], EPSILON);
            EXPECT_NEAR(expected.getZ(), vertices[i].m_Position[3], EPSILON);
        }
    }
    FontTextCurveRelease(curve);
    TextLayoutRelease(layout);
    FontCollectionRemoveFont(collection, font);
    FontCollectionAddFont(collection, m_Font);
    FontDestroy(font);
}

// Color paint must honor spatial gradient opacity when the material uses the CPU fallback.
TEST_F(VectorFontTest, ColorSpatialGradientCpuFallback)
{
    m_SystemFontMap->m_LayerMask = FONT_RENDER_LAYER_FACE;
    HFont font = FontLoadFromPath("../font/src/test/data/color-test.ttf");
    ASSERT_NE((HFont)0, font);
    HFontCollection collection = dmRender::GetFontCollection(m_SystemFontMap);
    FontCollectionRemoveFont(collection, m_Font);
    FontCollectionAddFont(collection, font);
    dmRender::FontDefaultVertex vertices[6];
    EXPECT_EQ(6u, Render("<gradient type=linear color0=#ffffff00 color1=#ffffff00>J</gradient>", true, vertices, 6));
    for (uint32_t i = 0; i < 6; ++i)
    {
        EXPECT_EQ(4.0f, vertices[i].m_VectorTexcoord[3]);
        EXPECT_EQ(0u, vertices[i].m_VectorColor[3]);
    }
    FontCollectionRemoveFont(collection, font);
    FontCollectionAddFont(collection, m_Font);
    FontDestroy(font);
}

// Color-cache preparation follows the vertex budget, including whitespace,
// ordinary outlines and the extra quads consumed by rich-text effects.
TEST_F(VectorFontTest, TruncationBoundsColorCachePreparation)
{
    HFont font = FontLoadFromPath("../font/src/test/data/color-test.ttf");
    ASSERT_NE((HFont)0, font);
    HFontCollection collection = dmRender::GetFontCollection(m_SystemFontMap);
    FontCollectionRemoveFont(collection, m_Font);
    FontCollectionAddFont(collection, font);
    m_SystemFontMap->m_LayerMask = FONT_RENDER_LAYER_FACE | FONT_RENDER_LAYER_SHADOW;

    const struct
    {
        const char* m_Text;
        uint32_t    m_Capacity;
        uint32_t    m_Vertices;
        uint32_t    m_ColorGlyphs;
    } cases[] = {
        { "AB", 0, 0, 0 },
        { "AB", 5, 0, 0 },
        { "AB", 6, 6, 1 },
        { "AB", 12, 12, 2 },
        { " A B", 6, 6, 1 },
        { "?AB", 6, 6, 0 },
        { "? AB", 12, 12, 1 },
        { "<shadow color=#000000>AB</shadow>", 6, 0, 0 },
        { "<shadow color=#000000>AB</shadow>", 12, 12, 1 },
    };
    for (uint32_t i = 0; i < DM_ARRAY_SIZE(cases); ++i)
    {
        // Switching material resets both the color and ordinary glyph caches.
        EXPECT_TRUE(dmRender::SetFontMapMaterial(m_SystemFontMap, m_OriginalMaterial));
        EXPECT_TRUE(dmRender::SetFontMapMaterial(m_SystemFontMap, m_Material));
        EXPECT_EQ(0u, m_SystemFontMap->m_VectorPaint->m_Glyphs.Size());
        dmRender::FontDefaultVertex vertices[12];
        EXPECT_EQ(cases[i].m_Vertices, Render(cases[i].m_Text, true, vertices, cases[i].m_Capacity));
        EXPECT_EQ(cases[i].m_ColorGlyphs, m_SystemFontMap->m_VectorPaint->m_Glyphs.Size());
        EXPECT_FALSE(m_SystemFontMap->m_SlugResetPending);
    }
    FontCollectionRemoveFont(collection, font);
    FontCollectionAddFont(collection, m_Font);
    FontDestroy(font);
}

// Truncated vector text never writes beyond the supplied vertex buffer.
TEST_F(VectorFontTest, TruncationPreservesBufferBounds)
{
    m_SystemFontMap->m_LayerMask = FONT_RENDER_LAYER_FACE | FONT_RENDER_LAYER_OUTLINE | FONT_RENDER_LAYER_SHADOW;
    m_SystemFontMap->m_OutlineWidth = 2.0f;
    const char* sources[] = { "AA", " A A ", "BAB", "A<outline>A</outline>A", "<shadow>A</shadow>AA" };
    const uint32_t capacities[] = { 0, 5, 6, 11, 12, 17, 18, 19, 29, 30, 35, 36, 53, 54 };
    for (uint32_t text = 0; text < DM_ARRAY_SIZE(sources); ++text)
    {
        for (uint32_t c = 0; c < DM_ARRAY_SIZE(capacities); ++c)
        {
            dmRender::FontDefaultVertex vertices[60];
            memset(vertices, 0x5a, sizeof(vertices));
            dmRender::FontDefaultVertex untouched;
            memcpy(&untouched, vertices, sizeof(untouched));
            const uint32_t count = Render(sources[text], text >= 3, vertices, capacities[c]);
            ASSERT_LE(count, capacities[c]);
            ASSERT_EQ(0u, count % 6);
            for (uint32_t i = capacities[c]; i < DM_ARRAY_SIZE(vertices); ++i)
                ASSERT_EQ(0, memcmp(&untouched, &vertices[i], sizeof(untouched)));
        }
    }
}

// A rotated, nonuniformly scaled glyph must cover the pixel footprint without stretching its outline (#14000).
TEST_F(VectorFontTest, FacePaddingFollowsProjectedAxes)
{
    m_SystemFontMap->m_LayerMask = FONT_RENDER_LAYER_FACE;
    int32_t x, y;
    uint32_t width, height;
    dmGraphics::GetViewport(m_GraphicsContext, &x, &y, &width, &height);
    const Matrix4 projection = Matrix4::orthographic(0, width, 0, height, -1, 1);
    dmRender::SetProjectionMatrix(m_Context, projection * Matrix4::rotationZ(dmMath::DegToRad(45.0f)) * Matrix4::scale(Vector3(2, 4, 1)));

    dmRender::FontDefaultVertex vertices[6];
    ASSERT_EQ(6u, Render("A", false, vertices, DM_ARRAY_SIZE(vertices)));
    // At 45 degrees, the pixel diagonal projects onto each axis of the 1x3 glyph.
    const float pad_x = sqrtf(2.0f) / 2.0f;
    const float pad_y = sqrtf(2.0f) / 4.0f;
    ASSERT_NEAR(1.0f + 2.0f * pad_x, vertices[5].m_Position[0] - vertices[0].m_Position[0], EPSILON);
    ASSERT_NEAR(3.0f + 2.0f * pad_y, vertices[5].m_Position[1] - vertices[0].m_Position[1], EPSILON);
    ASSERT_NEAR(-pad_x, vertices[0].m_VectorTexcoord[0], EPSILON);
    ASSERT_NEAR(-pad_y / 3.0f, vertices[0].m_VectorTexcoord[1], EPSILON);
    ASSERT_NEAR(1.0f + pad_x, vertices[5].m_VectorTexcoord[0], EPSILON);
    ASSERT_NEAR(1.0f + pad_y / 3.0f, vertices[5].m_VectorTexcoord[1], EPSILON);
}

// The far edge under steep perspective needs more padding than the glyph center (#14000).
TEST_F(VectorFontTest, FacePaddingCoversForeshortenedEdge)
{
    m_SystemFontMap->m_LayerMask = FONT_RENDER_LAYER_FACE;
    int32_t x, y;
    uint32_t width, height;
    dmGraphics::GetViewport(m_GraphicsContext, &x, &y, &width, &height);
    dmRender::FontDefaultVertex vertices[6];
    ASSERT_EQ(6u, Render("A", false, vertices, DM_ARRAY_SIZE(vertices)));
    const float left = vertices[0].m_Position[0] - vertices[0].m_VectorTexcoord[0];
    const Matrix4 projection = Matrix4::perspective(dmMath::DegToRad(110.0f), 1.0f, 0.1f, 10.0f) *
                               Matrix4::translation(Vector3(0, 0, -0.65f)) * Matrix4::rotationY(dmMath::DegToRad(74.0f)) *
                               Matrix4::translation(Vector3(-left - 0.5f, 0, 0));
    dmRender::SetProjectionMatrix(m_Context, projection);
    ASSERT_EQ(6u, Render("A", false, vertices, DM_ARRAY_SIZE(vertices)));
    const Vector4 edge = projection * Vector4(left + 1.0f, 0, 0, 1);
    const Vector4 padded = projection * Vector4(vertices[2].m_Position[0], 0, 0, 1);
    const float pixels = 0.5f * width * (padded.getX() / padded.getW() - edge.getX() / edge.getW());
    EXPECT_NEAR(1.0f, pixels, EPSILON);
}

// Vector rich-text spans apply their own font size and color to generated vertices.
TEST_F(VectorFontTest, RichTextUsesSpanSizeAndColor)
{
    m_SystemFontMap->m_LayerMask = FONT_RENDER_LAYER_FACE;
    dmRender::FontDefaultVertex vertices[12] = {};
    ASSERT_EQ(12u, Render("<color=#ff0000><size=200%>A</size></color>A", true, vertices, 12));
    const float large_width = (vertices[2].m_Position[0] - vertices[0].m_Position[0]) / (vertices[2].m_VectorTexcoord[0] - vertices[0].m_VectorTexcoord[0]);
    const float base_width = (vertices[8].m_Position[0] - vertices[6].m_Position[0]) / (vertices[8].m_VectorTexcoord[0] - vertices[6].m_VectorTexcoord[0]);
    ASSERT_NEAR(base_width * 2.0f, large_width, EPSILON);
    ASSERT_EQ(255u, vertices[0].m_VectorColor[0]);
    ASSERT_EQ(0u, vertices[0].m_VectorColor[1]);
    ASSERT_EQ(0u, vertices[0].m_VectorColor[2]);
    ASSERT_EQ(255u, vertices[6].m_VectorColor[1]);
}

// Vector glyph vertices retain rich-text corner colors and animated offsets.
TEST_F(VectorFontTest, RichTextPreservesCornerColorsAndAnimatedOffsets)
{
    m_SystemFontMap->m_LayerMask = FONT_RENDER_LAYER_FACE;
    dmRender::FontDefaultVertex before[6] = {};
    dmRender::FontDefaultVertex after[6] = {};
    ASSERT_EQ(6u, Render("<gradient tl=#ff0000 tr=#0000ff bl=#ff0000 br=#0000ff fit=glyph>A</gradient>", true, before, 6));
    ASSERT_GT(before[0].m_VectorColor[0], before[2].m_VectorColor[0]);
    ASSERT_LT(before[0].m_VectorColor[2], before[2].m_VectorColor[2]);
    ASSERT_EQ(0, memcmp(before[0].m_VectorColor, before[1].m_VectorColor, 4));
    ASSERT_EQ(6u, Render("<gradient tl=#ff0000 tr=#00ff00 bl=#0000ff br=#ffff00 fit=glyph>A</gradient>", true, before, 6));
    const uint8_t corner_colors[6][4] = {
        { 0, 0, 255, 255 }, { 255, 0, 0, 255 }, { 255, 255, 0, 255 },
        { 255, 255, 0, 255 }, { 255, 0, 0, 255 }, { 0, 255, 0, 255 }
    };
    for (uint32_t i = 0; i < 6; ++i)
        ASSERT_EQ(0, memcmp(corner_colors[i], before[i].m_VectorColor, 4));

    const char* source = "<shake hz=20 amplitude=0.3>A</shake>";
    ASSERT_EQ(6u, Render(source, true, before, 6));
    ASSERT_EQ(6u, Render(source, true, after, 6, 0.25f));
    ASSERT_TRUE(before[0].m_Position[0] != after[0].m_Position[0] || before[0].m_Position[1] != after[0].m_Position[1]);
    ASSERT_NEAR(before[2].m_Position[0] - before[0].m_Position[0], after[2].m_Position[0] - after[0].m_Position[0], EPSILON);
}

// Spatial gradients must reach vector face vertices even with a custom material lacking the metadata sampler.
TEST_F(VectorFontTest, SpatialGradientCpuFallback)
{
    m_SystemFontMap->m_LayerMask = FONT_RENDER_LAYER_FACE;
    dmRender::FontDefaultVertex vertices[6];
    ASSERT_EQ(6u, Render("<gradient type=color color0=#ff0000>A</gradient>", true, vertices, 6, 0.0f, 1.0f));
    for (uint32_t i = 0; i < 6; ++i)
    {
        ASSERT_EQ(255u, vertices[i].m_VectorColor[0]);
        ASSERT_EQ(0u, vertices[i].m_VectorColor[1]);
        ASSERT_EQ(0u, vertices[i].m_VectorColor[2]);
        ASSERT_EQ(0.0f, vertices[i].m_Effect[2]);
    }
    ASSERT_EQ(6u, Render("<gradient type=linear angle=90 color0=#ff0000 color1=#0000ff>A</gradient>", true, vertices, 6, 0.0f, 1.0f));
    ASSERT_EQ(255u, vertices[0].m_VectorColor[2]); // Left ends at blue.
    ASSERT_EQ(255u, vertices[2].m_VectorColor[0]); // Right starts at red.
}

// Every fit carries its metadata and bounded animation phase through the vector vertex path.
TEST_F(VectorFontTest, SpatialGradientGpuMetadata)
{
    dmGraphics::ShaderDescBuilder shaders;
    shaders.AddShader(dmGraphics::ShaderDesc::SHADER_TYPE_VERTEX, dmGraphics::ShaderDesc::LANGUAGE_GLSL_SM330, "foo", 3);
    shaders.AddShader(dmGraphics::ShaderDesc::SHADER_TYPE_FRAGMENT, dmGraphics::ShaderDesc::LANGUAGE_GLSL_SM330, "foo", 3);
    shaders.AddTexture("font_effects", 0, dmGraphics::ShaderDesc::SHADER_TYPE_SAMPLER2D);
    dmGraphics::HProgram program = dmGraphics::NewProgram(m_GraphicsContext, shaders.Get(), 0, 0);
    dmRender::HMaterial  material = dmRender::NewMaterial(m_Context, program);
    ASSERT_TRUE(dmRender::SetMaterialSampler(material, dmHashString64("font_effects"), 0, dmGraphics::TEXTURE_WRAP_CLAMP_TO_EDGE, dmGraphics::TEXTURE_WRAP_CLAMP_TO_EDGE, dmGraphics::TEXTURE_FILTER_NEAREST, dmGraphics::TEXTURE_FILTER_NEAREST, 1.0f));
    dmRender::HMaterial original = m_Material;
    m_Material = material;
    m_SystemFontMap->m_LayerMask = FONT_RENDER_LAYER_FACE;
    const char* fits[] = { "glyph", "span", "block" };
    const char* types[] = { "linear", "radial" };
    for (uint32_t type = 0; type < 2; ++type)
    {
        for (uint32_t fit = 0; fit < 3; ++fit)
        {
            char markup[256];
            dmSnPrintf(markup, sizeof(markup), "<gradient type=%s fit=%s angle=45 hz=0.5 color0=#ff0000 color1=#00ff00 color2=#0000ff color3=#ffff00>AA</gradient>", types[type], fits[fit]);
            dmRender::FontDefaultVertex vertices[12];
            ASSERT_EQ(12u, Render(markup, true, vertices, 12, 0.25f, 1.0f));
            ASSERT_GT(vertices[0].m_Effect[2], 0.0f);
            ASSERT_NEAR(0.25f, vertices[0].m_Effect[3], EPSILON);
            ASSERT_EQ(vertices[0].m_Effect[2], vertices[6].m_Effect[2]);
            ASSERT_LT(vertices[0].m_Effect[0], vertices[2].m_Effect[0]);
            ASSERT_LT(vertices[0].m_Effect[1], vertices[1].m_Effect[1]);
            if (fit == 0)
                ASSERT_NEAR(vertices[0].m_Effect[0], vertices[6].m_Effect[0], EPSILON);
            else
                ASSERT_LT(vertices[0].m_Effect[0], vertices[6].m_Effect[0]);
        }
    }
    m_Material = original;
    dmRender::DeleteMaterial(m_Context, material);
    dmGraphics::DeleteProgram(m_GraphicsContext, program);
}

// Vector rich text emits outline and shadow layers only for spans that enable them.
TEST_F(VectorFontTest, RichTextOnlyEmitsStyledEffects)
{
    const uint8_t bitmap[45] = {}; // One by three RGB texels, plus a one-texel border.
    m_GlyphBank->m_Provider.m_GlyphPadding = 1;
    m_GlyphBank->m_Provider.m_GlyphChannels = 3;
    m_GlyphBank->m_Glyphs[65].m_Data = bitmap;
    m_GlyphBank->m_Glyphs[65].m_DataSize = sizeof(bitmap);
    m_SystemFontMap->m_CacheCellPadding = 1;
    m_SystemFontMap->m_CacheCellMaxAscent = 2;
    m_SystemFontMap->m_VectorBitmapEffects = true;
    m_SystemFontMap->m_LayerMask = FONT_RENDER_LAYER_FACE | FONT_RENDER_LAYER_OUTLINE | FONT_RENDER_LAYER_SHADOW;
    m_SystemFontMap->m_OutlineWidth = 2.0f;
    ASSERT_TRUE(dmRender::SetFontMapMaterial(m_SystemFontMap, m_Material));
    dmRender::FontDefaultVertex vertices[36] = {};
    ASSERT_EQ(12u, Render("AA", true, vertices, 36));
    ASSERT_EQ(18u, Render("A<outline color=#00ff00 size=1>A</outline>", true, vertices, 36));
    ASSERT_EQ(0u, vertices[0].m_VectorColor[0]);
    ASSERT_EQ(255u, vertices[0].m_VectorColor[1]);
    ASSERT_EQ(0u, vertices[0].m_VectorColor[2]);
    ASSERT_EQ(12u, Render("A<outline size=0>A</outline>", true, vertices, 36));
    ASSERT_EQ(18u, Render("<shadow color=#ff0000 x=3 y=-2>A</shadow>A", true, vertices, 36));
    ASSERT_EQ(255u, vertices[0].m_VectorColor[0]);
    ASSERT_EQ(0u, vertices[0].m_VectorColor[1]);
}

TEST_F(dmRenderTest, MarkupShadowBlurClampsToBakedCapacity)
{
    const char source[] = "<shadow blur=2>A</shadow>";
    const char text[] = "A";
    HMarkup markup = 0;
    ASSERT_EQ(MARKUP_RESULT_OK, MarkupCreate(source, sizeof(source) - 1, &markup, 0));

    TextLayoutSettings settings = {};
    settings.m_Size = 16.0f;
    settings.m_Width = 128.0f;
    settings.m_Leading = 1.0f;
    HTextLayout layout = 0;
    ASSERT_EQ(TEXT_RESULT_OK, TextLayoutCreateMarkup(dmRender::GetFontCollection(m_SystemFontMap), markup, &settings, &layout));

    dmRender::TextEntry te = {};
    te.m_Transform = Matrix4::identity();
    te.m_FaceColor = COLOR_WHITE_RGBA;
    te.m_OutlineColor = COLOR_TRANSPARENT_RGBA;
    te.m_ShadowColor = COLOR_WHITE_RGBA;
    te.m_ShadowAlpha = 1.0f;
    te.m_Width = settings.m_Width;
    te.m_Leading = settings.m_Leading;
    te.m_Align = dmRender::TEXT_ALIGN_LEFT;
    te.m_VAlign = dmRender::TEXT_VALIGN_TOP;
    te.m_TextLayout = layout;

    const uint8_t old_layer_mask = m_SystemFontMap->m_LayerMask;
    const float old_shadow_blur = m_SystemFontMap->m_ShadowBlur;
    const float old_sdf_spread = m_SystemFontMap->m_SdfSpread;
    const float old_sdf_shadow = m_SystemFontMap->m_SdfShadow;
    const bool old_is_sdf = m_SystemFontMap->m_IsSdf;
    m_SystemFontMap->m_LayerMask = FONT_RENDER_LAYER_FACE | FONT_RENDER_LAYER_SHADOW;
    m_SystemFontMap->m_ShadowBlur = 4.0f;
    m_SystemFontMap->m_SdfSpread = 8.0f;
    m_SystemFontMap->m_SdfShadow = 0.25f;
    m_SystemFontMap->m_IsSdf = true;

    FontGlyphVertex vertices[12];
    memset(vertices, 0, sizeof(vertices));
    ASSERT_EQ(DM_ARRAY_SIZE(vertices), dmRender::CreateFontVertexData(m_SystemFontMap, 0, text, te, 1.0f, 1.0f, 1.0f, vertices, DM_ARRAY_SIZE(vertices)));
    const float reduced_sdf_shadow = vertices[0].m_SdfParams[3];

    TextLayout* internal = (TextLayout*)layout;
    TextRenderStyle& style = internal->m_Styles[TextLayoutGetGlyphs(layout)[0].m_StyleIndex];
    ASSERT_NE(0u, style.m_Flags & TEXT_RENDER_STYLE_SHADOW_BLUR);
    style.m_ShadowBlur = 8.0f;
    memset(vertices, 0, sizeof(vertices));
    ASSERT_EQ(DM_ARRAY_SIZE(vertices), dmRender::CreateFontVertexData(m_SystemFontMap, 0, text, te, 1.0f, 1.0f, 1.0f, vertices, DM_ARRAY_SIZE(vertices)));
    const float clamped_sdf_shadow = vertices[0].m_SdfParams[3];

    m_SystemFontMap->m_ShadowBlur = 0.0f;
    memset(vertices, 0, sizeof(vertices));
    ASSERT_EQ(DM_ARRAY_SIZE(vertices), dmRender::CreateFontVertexData(m_SystemFontMap, 0, text, te, 1.0f, 1.0f, 1.0f, vertices, DM_ARRAY_SIZE(vertices)));
    const float no_capacity_sdf_shadow = vertices[0].m_SdfParams[3];

    m_SystemFontMap->m_LayerMask = old_layer_mask;
    m_SystemFontMap->m_ShadowBlur = old_shadow_blur;
    m_SystemFontMap->m_SdfSpread = old_sdf_spread;
    m_SystemFontMap->m_SdfShadow = old_sdf_shadow;
    m_SystemFontMap->m_IsSdf = old_is_sdf;

    ASSERT_NEAR(1.5f + 0.5f * (0.75f - 0.25f * 2.0f / 8.0f), reduced_sdf_shadow, EPSILON);
    ASSERT_NEAR(1.5f + 0.5f * (0.75f - 0.25f * 4.0f / 8.0f), clamped_sdf_shadow, EPSILON);
    ASSERT_EQ(1.875f, no_capacity_sdf_shadow);

    TextLayoutRelease(layout);
    MarkupDestroy(markup);
}

TEST_F(dmRenderTest, MarkupFontSizeScalesFinalGlyphVertices)
{
    const char source[] = "<size=200%>A</size>A";
    HMarkup markup = 0;
    ASSERT_EQ(MARKUP_RESULT_OK, MarkupCreate(source, sizeof(source) - 1, &markup, 0));

    TextLayoutSettings settings = {};
    settings.m_Size = 1.0f;
    settings.m_Width = 128.0f;
    settings.m_Leading = 1.0f;
    HTextLayout layout = 0;
    ASSERT_EQ(TEXT_RESULT_OK, TextLayoutCreateMarkup(dmRender::GetFontCollection(m_SystemFontMap), markup, &settings, &layout));
    ASSERT_EQ(2.0f, TextLayoutGetGlyphs(layout)[0].m_RenderScale);
    ASSERT_EQ(1.0f, TextLayoutGetGlyphs(layout)[1].m_RenderScale);

    dmRender::TextEntry te = {};
    te.m_Transform = Matrix4::identity();
    te.m_FaceColor = COLOR_WHITE_RGBA;
    te.m_OutlineColor = COLOR_TRANSPARENT_RGBA;
    te.m_ShadowColor = COLOR_TRANSPARENT_RGBA;
    te.m_Width = settings.m_Width;
    te.m_Leading = settings.m_Leading;
    te.m_Align = dmRender::TEXT_ALIGN_LEFT;
    te.m_VAlign = dmRender::TEXT_VALIGN_TOP;
    te.m_TextLayout = layout;

    FontGlyphVertex vertices[12];
    memset(vertices, 0, sizeof(vertices));
    ASSERT_EQ(DM_ARRAY_SIZE(vertices), dmRender::CreateFontVertexData(m_SystemFontMap, 0, "AA", te, 1.0f, 1.0f, 1.0f, vertices, DM_ARRAY_SIZE(vertices)));
    const float large_width = vertices[1].m_Position[0] - vertices[0].m_Position[0];
    const float base_width = vertices[7].m_Position[0] - vertices[6].m_Position[0];
    ASSERT_NEAR(base_width * 2.0f, large_width, 0.0001f);

    TextLayoutRelease(layout);
    MarkupDestroy(markup);
}

TEST_F(dmRenderTest, MarkupUnderlineGeneratesGradientVertices)
{
    const char source[] = "<ul><gradient left=#FF0000 right=#0000FF>A</gradient></ul>";
    HMarkup markup = 0;
    ASSERT_EQ(MARKUP_RESULT_OK, MarkupCreate(source, sizeof(source) - 1, &markup, 0));

    TextLayoutSettings settings = {};
    settings.m_Size = 16.0f;
    settings.m_Width = 128.0f;
    settings.m_Leading = 1.0f;
    HTextLayout layout = 0;
    ASSERT_EQ(TEXT_RESULT_OK, TextLayoutCreateMarkup(dmRender::GetFontCollection(m_SystemFontMap), markup, &settings, &layout));
    ASSERT_EQ(1U, TextLayoutGetDecorationCount(layout));

    dmRender::TextEntry te = {};
    te.m_Transform = Matrix4::identity();
    te.m_FaceColor = COLOR_WHITE_RGBA;
    te.m_OutlineColor = COLOR_TRANSPARENT_RGBA;
    te.m_ShadowColor = COLOR_TRANSPARENT_RGBA;
    te.m_Width = settings.m_Width;
    te.m_Leading = settings.m_Leading;
    te.m_Align = dmRender::TEXT_ALIGN_LEFT;
    te.m_VAlign = dmRender::TEXT_VALIGN_TOP;
    te.m_TextLayout = layout;

    const uint8_t old_layer_mask = m_SystemFontMap->m_LayerMask;
    m_SystemFontMap->m_LayerMask = FONT_RENDER_LAYER_FACE;
    FontGlyphVertex vertices[12];
    memset(vertices, 0, sizeof(vertices));
    const uint32_t vertex_count = dmRender::CreateFontVertexData(m_SystemFontMap, 0, "A", te, 1.0f, 1.0f, 1.0f,
                                                                 vertices, DM_ARRAY_SIZE(vertices));
    m_SystemFontMap->m_LayerMask = old_layer_mask;

    ASSERT_EQ(DM_ARRAY_SIZE(vertices), vertex_count);
    ASSERT_GT(vertices[8].m_Position[1], vertices[6].m_Position[1]);
    ASSERT_EQ(1.0f, vertices[6].m_LayerMasks[0]);
    ASSERT_EQ(255u, vertices[6].m_FaceColor[0]);
    ASSERT_EQ(0u, vertices[6].m_FaceColor[2]);
    ASSERT_EQ(0u, vertices[7].m_FaceColor[0]);
    ASSERT_EQ(255u, vertices[7].m_FaceColor[2]);

    TextLayoutRelease(layout);
    MarkupDestroy(markup);
}

TEST_F(dmRenderTest, MarkupDashedDecorationsGenerateOneProceduralQuadEach)
{
    const char source[] = "<ul pattern=dashed>ABCDE</ul><strike pattern=dashed>ABCDE</strike>";
    HMarkup markup = 0;
    ASSERT_EQ(MARKUP_RESULT_OK, MarkupCreate(source, sizeof(source) - 1, &markup, 0));

    TextLayoutSettings settings = {};
    settings.m_Size = 16.0f;
    settings.m_Width = 128.0f;
    settings.m_Leading = 1.0f;
    HTextLayout layout = 0;
    ASSERT_EQ(TEXT_RESULT_OK, TextLayoutCreateMarkup(dmRender::GetFontCollection(m_SystemFontMap), markup, &settings, &layout));
    ASSERT_EQ(2U, TextLayoutGetDecorationCount(layout));
    ASSERT_EQ(1U, FontGetDecorationQuadCount(layout, TextLayoutGetDecorations(layout)[0]));
    ASSERT_EQ(1U, FontGetDecorationQuadCount(layout, TextLayoutGetDecorations(layout)[1]));

    dmRender::TextEntry te = {};
    te.m_Transform = Matrix4::identity();
    te.m_FaceColor = COLOR_WHITE_RGBA;
    te.m_OutlineColor = COLOR_TRANSPARENT_RGBA;
    te.m_ShadowColor = COLOR_TRANSPARENT_RGBA;
    te.m_Width = settings.m_Width;
    te.m_Leading = settings.m_Leading;
    te.m_Align = dmRender::TEXT_ALIGN_LEFT;
    te.m_VAlign = dmRender::TEXT_VALIGN_TOP;
    te.m_TextLayout = layout;

    const uint8_t old_layer_mask = m_SystemFontMap->m_LayerMask;
    m_SystemFontMap->m_LayerMask = FONT_RENDER_LAYER_FACE;
    FontGlyphVertex vertices[72];
    memset(vertices, 0, sizeof(vertices));
    const uint32_t vertex_count = dmRender::CreateFontVertexData(m_SystemFontMap, 0, "ABCDEABCDE", te, 1.0f, 1.0f, 1.0f,
                                                                 vertices, DM_ARRAY_SIZE(vertices));
    m_SystemFontMap->m_LayerMask = old_layer_mask;

    ASSERT_EQ(DM_ARRAY_SIZE(vertices), vertex_count);
    ASSERT_EQ(1.0f, vertices[60].m_LayerMasks[0]);
    ASSERT_LT(vertices[60].m_LayerMasks[2], 0.0f);
    ASSERT_LT(vertices[60].m_LayerMasks[1], vertices[61].m_LayerMasks[1]);
    ASSERT_EQ(1.0f, vertices[66].m_LayerMasks[0]);
    ASSERT_LT(vertices[66].m_LayerMasks[2], 0.0f);
    ASSERT_LT(vertices[66].m_LayerMasks[1], vertices[67].m_LayerMasks[1]);
    ASSERT_LT(vertices[60].m_Position[1], vertices[66].m_Position[1]);

    TextLayoutRelease(layout);
    MarkupDestroy(markup);
}

TEST_F(dmRenderTest, MarkupDecorationInheritsOutlineAndShadowLayers)
{
    const char source[] = "<ul pattern=dashed><outline size=2 color=#00FF00><shadow x=2 y=-3 color=#FF0000>A</shadow></outline></ul>";
    HMarkup markup = 0;
    ASSERT_EQ(MARKUP_RESULT_OK, MarkupCreate(source, sizeof(source) - 1, &markup, 0));

    TextLayoutSettings settings = {};
    settings.m_Size = 16.0f;
    settings.m_Width = 128.0f;
    settings.m_Leading = 1.0f;
    HTextLayout layout = 0;
    ASSERT_EQ(TEXT_RESULT_OK, TextLayoutCreateMarkup(dmRender::GetFontCollection(m_SystemFontMap), markup, &settings, &layout));

    dmRender::TextEntry te = {};
    te.m_Transform = Matrix4::identity();
    te.m_FaceColor = COLOR_WHITE_RGBA;
    te.m_OutlineColor = COLOR_WHITE_RGBA;
    te.m_OutlineAlpha = 1.0f;
    te.m_ShadowColor = COLOR_WHITE_RGBA;
    te.m_ShadowAlpha = 0.5f;
    te.m_Width = settings.m_Width;
    te.m_Leading = settings.m_Leading;
    te.m_Align = dmRender::TEXT_ALIGN_LEFT;
    te.m_VAlign = dmRender::TEXT_VALIGN_TOP;
    te.m_TextLayout = layout;

    const uint8_t old_layer_mask = m_SystemFontMap->m_LayerMask;
    const bool    old_is_sdf = m_SystemFontMap->m_IsSdf;
    // These assertions inspect separate shadow/outline quads.
    m_SystemFontMap->m_LayerMask = FONT_RENDER_LAYER_FACE | FONT_RENDER_LAYER_OUTLINE | FONT_RENDER_LAYER_SHADOW;
    m_SystemFontMap->m_IsSdf = true;
    FontGlyphVertex vertices[36];
    memset(vertices, 0, sizeof(vertices));
    const uint32_t vertex_count = dmRender::CreateFontVertexData(m_SystemFontMap, 0, "A", te, 1.0f, 1.0f, 1.0f,
                                                                 vertices, DM_ARRAY_SIZE(vertices));

    dmRender::FontDefaultVertex backend_vertices[36];
    memset(backend_vertices, 0xff, sizeof(backend_vertices));
    const uint32_t backend_vertex_count = dmRender::CreateFontVertexData(m_SystemFontMap, 0, "A", te, 1.0f, 1.0f, 1.0f,
                                                                         (uint8_t*)backend_vertices, DM_ARRAY_SIZE(backend_vertices));
    m_SystemFontMap->m_LayerMask = old_layer_mask;
    m_SystemFontMap->m_IsSdf = old_is_sdf;

    ASSERT_EQ(DM_ARRAY_SIZE(vertices), vertex_count);
    ASSERT_EQ(vertex_count, backend_vertex_count);
    AssertDefaultFontVerticesMatch(vertices, backend_vertices, vertex_count);
    const FontGlyphVertex& shadow = vertices[6];
    const FontGlyphVertex& outline = vertices[18];
    const FontGlyphVertex& face = vertices[30];
    ASSERT_EQ(3.0f, shadow.m_LayerMasks[0]);
    ASSERT_LT(shadow.m_LayerMasks[2], 0.0f);
    ASSERT_EQ(1.875f, shadow.m_SdfParams[3]);
    ASSERT_EQ(2.0f, outline.m_LayerMasks[0]);
    ASSERT_LT(outline.m_LayerMasks[2], 0.0f);
    ASSERT_EQ(1.875f, outline.m_SdfParams[3]);
    ASSERT_EQ(1.0f, face.m_LayerMasks[0]);
    ASSERT_LT(face.m_LayerMasks[2], 0.0f);
    ASSERT_EQ(1.875f, face.m_SdfParams[3]);
    ASSERT_NEAR(face.m_Position[0] + 2.0f, shadow.m_Position[0], 0.0001f);
    ASSERT_NEAR(face.m_Position[1] - 3.0f, shadow.m_Position[1], 0.0001f);
    ASSERT_NEAR(face.m_Position[0] - 2.0f, outline.m_Position[0], 0.0001f);
    ASSERT_NEAR(face.m_Position[1] - 2.0f, outline.m_Position[1], 0.0001f);
    ASSERT_EQ(255u, outline.m_OutlineColor[1]);
    ASSERT_EQ(255u, shadow.m_ShadowColor[0]);
    ASSERT_EQ(127u, shadow.m_ShadowColor[3]);

    TextLayoutRelease(layout);
    MarkupDestroy(markup);
}

TEST_F(dmRenderTest, MarkupAnimatedGlyphGradientReachesFinalVertices)
{
    const char source[] = "<gradient hz=0.25 left=#FF5555 right=#5555FF fit=glyph>Flowing Glyph Colors</gradient>";
    const char text[] = "Flowing Glyph Colors";
    HMarkup markup = 0;
    ASSERT_EQ(MARKUP_RESULT_OK, MarkupCreate(source, sizeof(source) - 1, &markup, 0));

    TextLayoutSettings settings = {};
    settings.m_Size = 16.0f;
    settings.m_Width = 256.0f;
    settings.m_Leading = 1.0f;
    HTextLayout layout = 0;
    ASSERT_EQ(TEXT_RESULT_OK, TextLayoutCreateMarkup(dmRender::GetFontCollection(m_SystemFontMap), markup, &settings, &layout));

    dmRender::TextEntry te = {};
    te.m_Transform = Matrix4::identity();
    te.m_FaceColor = COLOR_WHITE_RGBA;
    te.m_OutlineColor = COLOR_TRANSPARENT_RGBA;
    te.m_ShadowColor = COLOR_TRANSPARENT_RGBA;
    te.m_Width = settings.m_Width;
    te.m_Leading = settings.m_Leading;
    te.m_Align = dmRender::TEXT_ALIGN_LEFT;
    te.m_VAlign = dmRender::TEXT_VALIGN_TOP;
    te.m_TextLayout = layout;

    FontGlyphVertex before[256];
    FontGlyphVertex after[256];
    const uint32_t old_layer_mask = m_SystemFontMap->m_LayerMask;
    m_SystemFontMap->m_LayerMask = FONT_RENDER_LAYER_FACE;
    const uint32_t before_count = dmRender::CreateFontVertexData(m_SystemFontMap, 0, text, te, 1.0f, 1.0f, 1.0f, before, DM_ARRAY_SIZE(before));
    ASSERT_GT(before_count, 12u);

    for (uint32_t i = 1; i < 6; ++i)
    {
        ASSERT_EQ(before[0].m_FaceColor[0], before[i].m_FaceColor[0]);
        ASSERT_EQ(before[0].m_FaceColor[2], before[i].m_FaceColor[2]);
    }

    ASSERT_NE(before[0].m_FaceColor[0], before[6].m_FaceColor[0]);
    ASSERT_NE(before[0].m_FaceColor[2], before[6].m_FaceColor[2]);

    TextLayoutUpdate(layout, 1.0f);
    const uint32_t after_count = dmRender::CreateFontVertexData(m_SystemFontMap, 0, text, te, 1.0f, 1.0f, 1.0f, after, DM_ARRAY_SIZE(after));
    m_SystemFontMap->m_LayerMask = old_layer_mask;
    ASSERT_EQ(before_count, after_count);
    ASSERT_NE(before[0].m_FaceColor[0], after[0].m_FaceColor[0]);
    ASSERT_NE(before[0].m_FaceColor[2], after[0].m_FaceColor[2]);

    TextLayoutRelease(layout);
    MarkupDestroy(markup);
}

TEST_F(dmRenderTest, MarkupAnimatedSpanGradientUsesOneFinalVertexColor)
{
    const char source[] = "<gradient hz=0.25 left=#FF00FF right=#FFFFFF fit=span>Flowing Span Color</gradient>";
    const char text[] = "Flowing Span Color";
    HMarkup markup = 0;
    ASSERT_EQ(MARKUP_RESULT_OK, MarkupCreate(source, sizeof(source) - 1, &markup, 0));

    TextLayoutSettings settings = {};
    settings.m_Size = 16.0f;
    settings.m_Width = 256.0f;
    settings.m_Leading = 1.0f;
    HTextLayout layout = 0;
    ASSERT_EQ(TEXT_RESULT_OK, TextLayoutCreateMarkup(dmRender::GetFontCollection(m_SystemFontMap), markup, &settings, &layout));

    dmRender::TextEntry te = {};
    te.m_Transform = Matrix4::identity();
    te.m_FaceColor = COLOR_WHITE_RGBA;
    te.m_OutlineColor = COLOR_TRANSPARENT_RGBA;
    te.m_ShadowColor = COLOR_TRANSPARENT_RGBA;
    te.m_Width = settings.m_Width;
    te.m_Leading = settings.m_Leading;
    te.m_Align = dmRender::TEXT_ALIGN_LEFT;
    te.m_VAlign = dmRender::TEXT_VALIGN_TOP;
    te.m_TextLayout = layout;

    FontGlyphVertex before[256];
    FontGlyphVertex after[256];
    const uint32_t old_layer_mask = m_SystemFontMap->m_LayerMask;
    m_SystemFontMap->m_LayerMask = FONT_RENDER_LAYER_FACE;
    const uint32_t before_count = dmRender::CreateFontVertexData(m_SystemFontMap, 0, text, te, 1.0f, 1.0f, 1.0f, before, DM_ARRAY_SIZE(before));
    ASSERT_GT(before_count, 0u);
    ASSERT_EQ(255u, before[0].m_FaceColor[0]);
    ASSERT_EQ(0u, before[0].m_FaceColor[1]);
    ASSERT_EQ(255u, before[0].m_FaceColor[2]);

    for (uint32_t i = 1; i < before_count; ++i)
    {
        ASSERT_EQ(before[0].m_FaceColor[0], before[i].m_FaceColor[0]);
        ASSERT_EQ(before[0].m_FaceColor[1], before[i].m_FaceColor[1]);
        ASSERT_EQ(before[0].m_FaceColor[2], before[i].m_FaceColor[2]);
    }

    TextLayoutUpdate(layout, 1.0f);
    const uint32_t after_count = dmRender::CreateFontVertexData(m_SystemFontMap, 0, text, te, 1.0f, 1.0f, 1.0f, after, DM_ARRAY_SIZE(after));
    m_SystemFontMap->m_LayerMask = old_layer_mask;
    ASSERT_EQ(before_count, after_count);
    ASSERT_EQ(255u, after[0].m_FaceColor[0]);
    ASSERT_EQ(127u, after[0].m_FaceColor[1]);
    ASSERT_EQ(255u, after[0].m_FaceColor[2]);

    for (uint32_t i = 1; i < after_count; ++i)
    {
        ASSERT_EQ(after[0].m_FaceColor[0], after[i].m_FaceColor[0]);
        ASSERT_EQ(after[0].m_FaceColor[1], after[i].m_FaceColor[1]);
        ASSERT_EQ(after[0].m_FaceColor[2], after[i].m_FaceColor[2]);
    }

    TextLayoutRelease(layout);
    MarkupDestroy(markup);
}

TEST_F(dmRenderTest, MarkupUnderlineIgnoresGlyphPositionEffects)
{
    const char source[] = "<ul><shake hz=20 amplitude=0.3>A</shake></ul>";
    HMarkup markup = 0;
    ASSERT_EQ(MARKUP_RESULT_OK, MarkupCreate(source, sizeof(source) - 1, &markup, 0));

    TextLayoutSettings settings = {};
    settings.m_Size = 16.0f;
    settings.m_Width = 128.0f;
    settings.m_Leading = 1.0f;
    HTextLayout layout = 0;
    ASSERT_EQ(TEXT_RESULT_OK, TextLayoutCreateMarkup(dmRender::GetFontCollection(m_SystemFontMap), markup, &settings, &layout));
    ASSERT_EQ(1U, TextLayoutGetDecorationCount(layout));

    dmRender::TextEntry te = {};
    te.m_Transform = Matrix4::identity();
    te.m_FaceColor = COLOR_WHITE_RGBA;
    te.m_OutlineColor = COLOR_TRANSPARENT_RGBA;
    te.m_ShadowColor = COLOR_TRANSPARENT_RGBA;
    te.m_Width = settings.m_Width;
    te.m_Leading = settings.m_Leading;
    te.m_Align = dmRender::TEXT_ALIGN_LEFT;
    te.m_VAlign = dmRender::TEXT_VALIGN_TOP;
    te.m_TextLayout = layout;

    const uint8_t old_layer_mask = m_SystemFontMap->m_LayerMask;
    m_SystemFontMap->m_LayerMask = FONT_RENDER_LAYER_FACE;
    FontGlyphVertex before[12];
    FontGlyphVertex after[12];
    memset(before, 0, sizeof(before));
    memset(after, 0, sizeof(after));
    ASSERT_EQ(DM_ARRAY_SIZE(before), dmRender::CreateFontVertexData(m_SystemFontMap, 0, "A", te, 1.0f, 1.0f, 1.0f,
                                                                   before, DM_ARRAY_SIZE(before)));
    TextLayoutUpdate(layout, 0.25f);
    ASSERT_EQ(DM_ARRAY_SIZE(after), dmRender::CreateFontVertexData(m_SystemFontMap, 0, "A", te, 1.0f, 1.0f, 1.0f,
                                                                  after, DM_ARRAY_SIZE(after)));
    m_SystemFontMap->m_LayerMask = old_layer_mask;

    ASSERT_TRUE(before[0].m_Position[0] != after[0].m_Position[0] || before[0].m_Position[1] != after[0].m_Position[1]);

    for (uint32_t i = 6; i < DM_ARRAY_SIZE(before); ++i)
    {
        ASSERT_EQ(before[i].m_Position[0], after[i].m_Position[0]);
        ASSERT_EQ(before[i].m_Position[1], after[i].m_Position[1]);
    }

    TextLayoutRelease(layout);
    MarkupDestroy(markup);
}

TEST_F(dmRenderTest, CreateFontVertexDataUsesPreparedTextLayout)
{
    const char* text = "Hello World";
    const uint32_t max_vertices = 128;
    const uint32_t      vertex_stride = sizeof(FontGlyphVertex);

    dmRender::TextEntry te = {};
    te.m_Transform = Matrix4::identity();
    te.m_FaceColor = COLOR_WHITE_RGBA;
    te.m_OutlineColor = COLOR_TRANSPARENT_RGBA;
    te.m_ShadowColor = COLOR_TRANSPARENT_RGBA;
    te.m_Width = 128.0f;
    te.m_Height = 0.0f;
    te.m_Leading = 1.0f;
    te.m_Tracking = 0.0f;
    te.m_LineBreak = false;
    te.m_Align = dmRender::TEXT_ALIGN_LEFT;
    te.m_VAlign = dmRender::TEXT_VALIGN_TOP;

    dmArray<uint8_t> raw_vertices;
    raw_vertices.SetCapacity(max_vertices * vertex_stride);
    raw_vertices.SetSize(max_vertices * vertex_stride);
    memset(raw_vertices.Begin(), 0, raw_vertices.Size());

    uint32_t         raw_count = dmRender::CreateFontVertexData(m_SystemFontMap, 0, text, te, 1.0f, 1.0f, 1.0f, (FontGlyphVertex*)raw_vertices.Begin(), max_vertices);

    const uint32_t   limited_vertex_count = 6;
    dmArray<uint8_t> limited_vertices;
    limited_vertices.SetCapacity(limited_vertex_count * vertex_stride + 1);
    limited_vertices.SetSize(limited_vertex_count * vertex_stride + 1);
    memset(limited_vertices.Begin(), 0, limited_vertices.Size());
    limited_vertices[limited_vertices.Size() - 1] = 0x7f;
    ASSERT_EQ(limited_vertex_count, dmRender::CreateFontVertexData(m_SystemFontMap, 0, text, te, 1.0f, 1.0f, 1.0f, (FontGlyphVertex*)limited_vertices.Begin(), limited_vertex_count));
    ASSERT_EQ(0x7f, limited_vertices[limited_vertices.Size() - 1]);

    TextLayoutSettings wrapped_settings = {0};
    wrapped_settings.m_Width = 16.0f;
    wrapped_settings.m_Leading = 1.0f;
    wrapped_settings.m_Tracking = 0.0f;
    wrapped_settings.m_LineBreak = true;

    HTextLayout wrapped_layout = CreateTextLayout(m_SystemFontMap, text, wrapped_settings);
    ASSERT_NE((HTextLayout)0, wrapped_layout);
    dmRender::TextEntry prepared_te = te;
    prepared_te.m_TextLayout = wrapped_layout;

    dmArray<uint8_t> prepared_vertices;
    prepared_vertices.SetCapacity(max_vertices * vertex_stride);
    prepared_vertices.SetSize(max_vertices * vertex_stride);
    memset(prepared_vertices.Begin(), 0, prepared_vertices.Size());

    uint32_t prepared_count = dmRender::CreateFontVertexData(m_SystemFontMap, 0, text, prepared_te, 1.0f, 1.0f, 1.0f, (FontGlyphVertex*)prepared_vertices.Begin(), max_vertices);

    ASSERT_EQ(raw_count, prepared_count);
    ASSERT_NE(0, memcmp(raw_vertices.Begin(), prepared_vertices.Begin(), raw_count * vertex_stride));

    TextLayoutRelease(wrapped_layout);
}

class dmRenderTextUploadTest : public dmRenderTest
{
protected:
    dmGraphics::HProgram m_Program;
    dmGraphics::HProgram m_GlyphProgram;
    dmRender::HMaterial  m_Materials[3];
    dmRender::Predicate  m_Predicates[3];

    dmGraphics::HProgram NewFontProgram(const char* texcoord, dmGraphics::ShaderDesc::ShaderDataType type)
    {
        dmGraphics::ShaderDescBuilder shader;
        shader.AddShader(dmGraphics::ShaderDesc::SHADER_TYPE_VERTEX, dmGraphics::ShaderDesc::LANGUAGE_GLSL_SM330, "foo", 3);
        shader.AddShader(dmGraphics::ShaderDesc::SHADER_TYPE_FRAGMENT, dmGraphics::ShaderDesc::LANGUAGE_GLSL_SM330, "foo", 3);
        shader.AddInput(dmGraphics::ShaderDesc::SHADER_TYPE_VERTEX, "position", 0, dmGraphics::ShaderDesc::SHADER_TYPE_VEC4);
        shader.AddInput(dmGraphics::ShaderDesc::SHADER_TYPE_VERTEX, texcoord, 1, type);
        return dmGraphics::NewProgram(m_GraphicsContext, shader.Get(), 0, 0);
    }

    void SetUp() override
    {
        dmRenderTest::SetUp();
        m_Program = NewFontProgram("texcoord", dmGraphics::ShaderDesc::SHADER_TYPE_VEC4);
        m_GlyphProgram = NewFontProgram("texcoord0", dmGraphics::ShaderDesc::SHADER_TYPE_VEC2);
        const char* tags[] = { "text_a", "text_b", "other" };
        for (uint32_t i = 0; i < DM_ARRAY_SIZE(m_Materials); ++i)
        {
            dmhash_t tag = dmHashString64(tags[i]);
            m_Materials[i] = dmRender::NewMaterial(m_Context, i == 2 ? m_GlyphProgram : m_Program);
            dmRender::SetMaterialTags(m_Materials[i], 1, &tag);
            memset(&m_Predicates[i], 0, sizeof(m_Predicates[i]));
            m_Predicates[i].m_Tags[0] = tag;
            m_Predicates[i].m_TagCount = 1;
        }
    }

    void TearDown() override
    {
        dmRender::ClearRenderObjects(m_Context);
        for (uint32_t i = 0; i < DM_ARRAY_SIZE(m_Materials); ++i)
            dmRender::DeleteMaterial(m_Context, m_Materials[i]);
        dmGraphics::DeleteProgram(m_GraphicsContext, m_GlyphProgram);
        dmGraphics::DeleteProgram(m_GraphicsContext, m_Program);
        dmRenderTest::TearDown();
    }

    void BeginFrame(uint32_t multi_buffering)
    {
        ASSERT_EQ(dmRender::RESULT_OK, dmRender::ClearRenderObjects(m_Context));
        m_Context->m_MultiBufferingRequired = multi_buffering;
        dmRender::RenderListBegin(m_Context);
    }

    void QueueText(uint32_t material, const char* text, float red, uint32_t order = 0)
    {
        dmRender::DrawTextParams params;
        params.m_Text = text;
        params.m_FaceColor = Vector4(red, 0, 0, 1);
        params.m_RenderOrder = order;
        dmRender::DrawText(m_Context, m_SystemFontMap, m_Materials[material], 0, params);
    }

    void EndFrame()
    {
        dmRender::FlushTexts(m_Context, dmRender::RENDER_ORDER_AFTER_WORLD, true);
        dmRender::RenderListEnd(m_Context);
    }

    void DrawPredicate(uint32_t predicate)
    {
        ASSERT_EQ(dmRender::RESULT_OK, dmRender::DrawRenderList(m_Context, &m_Predicates[predicate], 0, 0, dmRender::SORT_BACK_TO_FRONT));
    }

    void GetUploadTotals(uint64_t* count, uint64_t* bytes)
    {
        *count = 0;
        *bytes = 0;
        dmRender::HBufferedRenderBuffer buffers = m_Context->m_TextContext.m_VertexBuffer;
        for (uint32_t i = 0; i < buffers->m_Buffers.Size(); ++i)
        {
            dmGraphics::HVertexBuffer buffer = (dmGraphics::HVertexBuffer) buffers->m_Buffers[i];
            *count += dmGraphics::TestGetVertexBufferUploads(buffer).m_DataSetCount;
            *bytes += dmGraphics::TestGetVertexBufferUploads(buffer).m_DataSetBytes;
            ASSERT_EQ(0U, dmGraphics::TestGetVertexBufferUploads(buffer).m_SubDataSetCount);
        }
    }

    void AssertUploadedVertices(uint32_t client_start, uint32_t vertex_count)
    {
        const dmRender::TextContext& text = m_Context->m_TextContext;
        dmGraphics::HVertexBuffer buffer = (dmGraphics::HVertexBuffer) dmRender::GetBuffer(m_Context, text.m_VertexBuffer);
        const uint32_t byte_count = vertex_count * sizeof(dmRender::FontDefaultVertex);
        ASSERT_EQ(byte_count, dmGraphics::GetVertexBufferSize(buffer));
        ASSERT_EQ(0, memcmp(dmGraphics::TestGetVertexBufferData(buffer), (const uint8_t*) text.m_ClientBuffer + client_start * sizeof(dmRender::FontDefaultVertex), byte_count));
    }
};

// Compact and full vertices share one upload, even when the second batch needs
// a different stride. Check the actual buffer so an incorrect offset cannot pass.
TEST_F(dmRenderTextUploadTest, MixedFontVertexFormatsShareOneUpload)
{
    const uint32_t compact_bytes = 6 * sizeof(FontGlyphVertex);
    const uint32_t full_bytes = 6 * sizeof(dmRender::FontDefaultVertex);
    for (uint32_t multi_buffering = 0; multi_buffering < 2; ++multi_buffering)
    {
        BeginFrame(multi_buffering);
        QueueText(2, "A", 0.5f, 0);
        QueueText(0, "A", 0.5f, 1);
        EndFrame();

        uint64_t initial_count, initial_bytes;
        GetUploadTotals(&initial_count, &initial_bytes);
        ASSERT_EQ(dmRender::RESULT_OK, dmRender::DrawRenderList(m_Context, 0, 0, 0, dmRender::SORT_BACK_TO_FRONT));
        ASSERT_EQ(2U, m_Context->m_RenderObjects.Size());
        const dmRender::RenderObject& compact = *m_Context->m_RenderObjects[0];
        const dmRender::RenderObject& full = *m_Context->m_RenderObjects[1];
        ASSERT_EQ(sizeof(FontGlyphVertex), dmGraphics::GetVertexDeclarationStride(compact.m_VertexDeclaration));
        ASSERT_EQ(sizeof(dmRender::FontDefaultVertex), dmGraphics::GetVertexDeclarationStride(full.m_VertexDeclaration));
        ASSERT_EQ(compact.m_VertexBuffer, full.m_VertexBuffer);
        ASSERT_EQ(0U, compact.m_VertexBufferOffsets[0]);
        ASSERT_EQ(compact_bytes, full.m_VertexBufferOffsets[0]);
        ASSERT_EQ(0U, compact.m_VertexStart);
        ASSERT_EQ(0U, full.m_VertexStart);
        ASSERT_EQ(6U, compact.m_VertexCount);
        ASSERT_EQ(6U, full.m_VertexCount);

        uint64_t count, bytes;
        GetUploadTotals(&count, &bytes);
        ASSERT_EQ(initial_count + 1, count);
        ASSERT_EQ(initial_bytes + compact_bytes + full_bytes, bytes);
        const uint8_t* data = (const uint8_t*)dmGraphics::TestGetVertexBufferData(compact.m_VertexBuffer);
        AssertDefaultFontVerticesMatch((const FontGlyphVertex*)data, (const dmRender::FontDefaultVertex*)(data + compact_bytes), 6);
    }
}

// Four draws share one upload, but keep their own constant buffers. A new
// frame must replace the data even when it uses the same text entry indices.
TEST_F(dmRenderTextUploadTest, ReuseGlyphVerticesWithinFrame)
{
    m_SystemFontMap->m_IsSdf = false;
    for (uint32_t multi_buffering = 0; multi_buffering < 2; ++multi_buffering)
    {
        for (uint32_t frame = 0; frame < 2; ++frame)
        {
            BeginFrame(multi_buffering);
            QueueText(2, "A", (float)frame);
            QueueText(2, "AA", 1.0f);
            EndFrame();

            uint64_t initial_count, initial_bytes;
            GetUploadTotals(&initial_count, &initial_bytes);
            dmRender::HNamedConstantBuffer previous = 0;
            for (uint32_t pass = 0; pass < 4; ++pass)
            {
                DrawPredicate(2);
                ASSERT_EQ(1U, m_Context->m_RenderObjects.Size());
                const dmRender::RenderObject& ro = *m_Context->m_RenderObjects[0];
                ASSERT_EQ(18U, ro.m_VertexCount);
                ASSERT_EQ(18U, m_Context->m_TextContext.m_VertexIndex);
                const FontGlyphVertex* vertices = (const FontGlyphVertex*)dmGraphics::TestGetVertexBufferData(ro.m_VertexBuffer);
                ASSERT_EQ(frame * 255, vertices[0].m_FaceColor[0]);

                ASSERT_NE(previous, ro.m_ConstantBuffer);
                previous = ro.m_ConstantBuffer;
            }

            uint64_t count, bytes;
            GetUploadTotals(&count, &bytes);
            ASSERT_EQ(initial_count + 1, count);
            ASSERT_EQ(initial_bytes + 18 * sizeof(FontGlyphVertex), bytes);
        }
    }
}

// An empty batch cannot reuse the render object slot filled by the next batch.
TEST_F(dmRenderTextUploadTest, EmptyTextDoesNotReuseNextBatch)
{
    BeginFrame(0);
    QueueText(2, "", 0.0f, 0);
    QueueText(2, "A", 1.0f, 1);
    EndFrame();

    DrawPredicate(2);
    DrawPredicate(2);
    ASSERT_EQ(1U, m_Context->m_RenderObjects.Size());
    ASSERT_EQ(6U, m_Context->m_TextContext.m_VertexIndex);
}

// A pass with new batches on either side of a reused batch must preserve
// the old buffer and calculate offsets relative to the new upload.
TEST_F(dmRenderTextUploadTest, ReusedBatchBetweenNewBatches)
{
    m_Context->m_RenderObjects.SetCapacity(3);
    for (uint32_t multi_buffering = 0; multi_buffering < 2; ++multi_buffering)
    {
        BeginFrame(multi_buffering);
        QueueText(0, "A", 0.0f, 0);
        QueueText(2, "AA", 1.0f, 1);
        QueueText(0, "A", 0.0f, 2);
        EndFrame();

        DrawPredicate(2);
        ASSERT_EQ(1U, m_Context->m_RenderObjects.Size());
        dmGraphics::HVertexBuffer cached = m_Context->m_RenderObjects[0]->m_VertexBuffer;
        m_Context->m_Material = m_Materials[2];
        ASSERT_EQ(dmRender::RESULT_OK, dmRender::DrawRenderList(m_Context, 0, 0, 0, dmRender::SORT_BACK_TO_FRONT));
        m_Context->m_Material = 0;
        ASSERT_EQ(3U, m_Context->m_RenderObjects.Size());
        const dmRender::RenderObject& first = *m_Context->m_RenderObjects[0];
        const dmRender::RenderObject& middle = *m_Context->m_RenderObjects[1];
        const dmRender::RenderObject& last = *m_Context->m_RenderObjects[2];
        ASSERT_NE(cached, first.m_VertexBuffer);
        ASSERT_EQ(cached, middle.m_VertexBuffer);
        ASSERT_EQ(first.m_VertexBuffer, last.m_VertexBuffer);
        ASSERT_EQ(6 * sizeof(FontGlyphVertex), last.m_VertexBufferOffsets[0]);
        ASSERT_EQ(0U, last.m_VertexStart);
        ASSERT_EQ(24U, m_Context->m_TextContext.m_VertexIndex);
        const FontGlyphVertex* vertices = (const FontGlyphVertex*)dmGraphics::TestGetVertexBufferData(cached);
        ASSERT_EQ(255, vertices[0].m_FaceColor[0]);
    }
}

// The same first entry and batch size are insufficient when a different
// frustum selects another text entry for the second half of a batch.
TEST_F(dmRenderTextUploadTest, GlyphReuseChecksVisibleEntries)
{
    BeginFrame(0);
    const float positions[] = { 0, -100, 100 };
    for (uint32_t i = 0; i < DM_ARRAY_SIZE(positions); ++i)
    {
        dmRender::DrawTextParams params;
        params.m_WorldTransform = Matrix4::translation(Vector3(positions[i], 0, 0));
        params.m_Text = i == 2 ? "AA" : "A";
        dmRender::DrawText(m_Context, m_SystemFontMap, m_Materials[2], 0, params);
    }

    EndFrame();

    dmRender::FrustumOptions options;
    options.m_NumPlanes = dmRender::FRUSTUM_PLANES_ALL;
    options.m_Matrix = Matrix4::orthographic(-150, 50, -100, 100, -10, 10);
    ASSERT_EQ(dmRender::RESULT_OK, dmRender::DrawRenderList(m_Context, 0, 0, &options, dmRender::SORT_BACK_TO_FRONT));
    ASSERT_EQ(1U, m_Context->m_RenderObjects.Size());
    ASSERT_EQ(12U, m_Context->m_RenderObjects[0]->m_VertexCount);

    options.m_Matrix = Matrix4::orthographic(-50, 150, -100, 100, -10, 10);
    ASSERT_EQ(dmRender::RESULT_OK, dmRender::DrawRenderList(m_Context, 0, 0, &options, dmRender::SORT_BACK_TO_FRONT));
    ASSERT_EQ(1U, m_Context->m_RenderObjects.Size());
    ASSERT_EQ(18U, m_Context->m_RenderObjects[0]->m_VertexCount);
    ASSERT_EQ(30U, m_Context->m_TextContext.m_VertexIndex);
}

// Projected size changes SDF smoothing. Rebuilding the atlas can also move
// glyphs without changing its texture dimensions.
TEST_F(dmRenderTextUploadTest, SdfScaleAndAtlasChangesRegenerateVertices)
{
    BeginFrame(0);
    m_SystemFontMap->m_IsSdf = true;
    m_SystemFontMap->m_SdfSpread = 4.0f;
    QueueText(2, "A", 1.0f);
    EndFrame();

    DrawPredicate(2);
    DrawPredicate(2);
    ASSERT_EQ(6U, m_Context->m_TextContext.m_VertexIndex);
    dmRender::SetProjectionMatrix(m_Context, Matrix4::scale(Vector3(2, 2, 1)));
    DrawPredicate(2);
    ASSERT_EQ(12U, m_Context->m_TextContext.m_VertexIndex);
    const FontGlyphVertex* vertices = (const FontGlyphVertex*)m_Context->m_TextContext.m_ClientBuffer;
    ASSERT_NE(vertices[0].m_SdfParams[2], vertices[6].m_SdfParams[2]);

    m_SystemFontMap->m_IsCacheSizeDirty = true;
    DrawPredicate(2);
    ASSERT_EQ(18U, m_Context->m_TextContext.m_VertexIndex);
}

// A shader override needs the full declaration. Switching back must still
// find the original compact upload, including its second batch.
TEST_F(dmRenderTextUploadTest, FontMaterialOverrideSelectsVertexFormatPerPass)
{
    for (uint32_t multi_buffering = 0; multi_buffering < 2; ++multi_buffering)
    {
        BeginFrame(multi_buffering);
        QueueText(2, "A", 1.0f, 0);
        QueueText(2, "AA", 0.0f, 1);
        EndFrame();

        for (uint32_t pass = 0; pass < 3; ++pass)
        {
            m_Context->m_Material = pass == 1 ? m_Materials[0] : 0;
            DrawPredicate(2);
            m_Context->m_Material = 0;
            ASSERT_EQ(2U, m_Context->m_RenderObjects.Size());
            const dmRender::RenderObject& first = *m_Context->m_RenderObjects[0];
            const dmRender::RenderObject& second = *m_Context->m_RenderObjects[1];
            const uint32_t stride = pass == 1 ? sizeof(dmRender::FontDefaultVertex) : sizeof(FontGlyphVertex);
            ASSERT_EQ(stride, dmGraphics::GetVertexDeclarationStride(first.m_VertexDeclaration));
            ASSERT_EQ(first.m_VertexDeclaration, second.m_VertexDeclaration);
            ASSERT_EQ(0U, first.m_VertexBufferOffsets[0]);
            ASSERT_EQ(0U, second.m_VertexBufferOffsets[0]);
            ASSERT_EQ(0U, first.m_VertexStart);
            ASSERT_EQ(6U, second.m_VertexStart);
            ASSERT_EQ(18 * stride, dmGraphics::GetVertexBufferSize(first.m_VertexBuffer));
            const uint32_t byte_offset = pass == 1 ? 18 * sizeof(FontGlyphVertex) : 0;
            const uint8_t* src = (const uint8_t*)m_Context->m_TextContext.m_ClientBuffer + byte_offset;
            ASSERT_EQ(0, memcmp(dmGraphics::TestGetVertexBufferData(first.m_VertexBuffer), src, 18 * stride));
            ASSERT_EQ(pass == 0 ? 18U : 36U, m_Context->m_TextContext.m_VertexIndex);
        }
    }
}

// Each predicate draw uploads only its own text, preserving earlier passes when separate buffers are required.
TEST_F(dmRenderTextUploadTest, TextUploadsOnlyVerticesGeneratedByEachPass)
{
    const uint32_t predicates[] = { 0, 1, 0 };
    const uint32_t vertex_counts[] = { 6, 12, 6 };
    const uint32_t vertex_stride = sizeof(dmRender::FontDefaultVertex);
    for (uint32_t multi_buffering = 0; multi_buffering < 2; ++multi_buffering)
    {
        BeginFrame(multi_buffering);
        QueueText(0, "A", 1.0f);
        QueueText(1, "AA", 0.0f);
        EndFrame();
        uint64_t initial_count, initial_bytes;
        GetUploadTotals(&initial_count, &initial_bytes);
        uint32_t total_vertices = 0;
        dmGraphics::HVertexBuffer handles[3];
        dmRender::FontDefaultVertex saved_vertices[3][12];
        for (uint32_t pass = 0; pass < DM_ARRAY_SIZE(predicates); ++pass)
        {
            DrawPredicate(predicates[pass]);
            ASSERT_EQ(1U, m_Context->m_RenderObjects.Size());
            const dmRender::RenderObject& ro = *m_Context->m_RenderObjects[0];
            ASSERT_EQ(0U, ro.m_VertexStart);
            ASSERT_EQ(vertex_counts[pass], ro.m_VertexCount);
            ASSERT_EQ(0U, ro.m_VertexBufferOffsets[0]);
            AssertUploadedVertices(total_vertices, vertex_counts[pass]);
            total_vertices += vertex_counts[pass];
            uint64_t upload_count, upload_bytes;
            GetUploadTotals(&upload_count, &upload_bytes);
            ASSERT_EQ(initial_count + pass + 1, upload_count);
            ASSERT_EQ(initial_bytes + total_vertices * vertex_stride, upload_bytes);
            handles[pass] = ro.m_VertexBuffer;
            dmGraphics::HVertexBuffer buffer = (dmGraphics::HVertexBuffer) handles[pass];
            memcpy(saved_vertices[pass], dmGraphics::TestGetVertexBufferData(buffer), vertex_counts[pass] * vertex_stride);
            ASSERT_EQ(predicates[pass] == 0 ? 1.0f : 0.0f, saved_vertices[pass][0].m_FaceColor[0]);
            for (uint32_t previous = 0; previous < pass; ++previous)
            {
                if (multi_buffering)
                {
                    ASSERT_NE(handles[previous], handles[pass]);
                    dmGraphics::HVertexBuffer previous_buffer = (dmGraphics::HVertexBuffer) handles[previous];
                    ASSERT_EQ(0, memcmp(saved_vertices[previous], dmGraphics::TestGetVertexBufferData(previous_buffer), vertex_counts[previous] * vertex_stride));
                }
                else
                {
                    ASSERT_EQ(handles[previous], handles[pass]);
                }
            }
            ASSERT_EQ(multi_buffering ? pass + 1 : 1U, m_Context->m_TextContext.m_VertexBuffer->m_Buffers.Size());
        }
    }
}

// Batch starts remain relative to the current upload after an earlier predicate has generated text.
TEST_F(dmRenderTextUploadTest, TextBatchOffsetsAreRelativeToEachPass)
{
    for (uint32_t multi_buffering = 0; multi_buffering < 2; ++multi_buffering)
    {
        BeginFrame(multi_buffering);
        QueueText(0, "A", 1.0f);
        QueueText(1, "A", 0.0f, 0);
        QueueText(1, "AA", 1.0f, 1);
        EndFrame();
        DrawPredicate(0);
        ASSERT_EQ(6U, m_Context->m_TextContext.m_VertexIndex);
        DrawPredicate(1);
        ASSERT_EQ(2U, m_Context->m_RenderObjects.Size());
        const dmRender::RenderObject& first = *m_Context->m_RenderObjects[0];
        const dmRender::RenderObject& second = *m_Context->m_RenderObjects[1];
        ASSERT_EQ(0U, first.m_VertexStart);
        ASSERT_EQ(6U, first.m_VertexCount);
        ASSERT_EQ(6U, second.m_VertexStart);
        ASSERT_EQ(12U, second.m_VertexCount);
        ASSERT_EQ(first.m_VertexBuffer, second.m_VertexBuffer);
        AssertUploadedVertices(6, 18);
        dmGraphics::HVertexBuffer buffer = (dmGraphics::HVertexBuffer) first.m_VertexBuffer;
        const dmRender::FontDefaultVertex* vertices = (const dmRender::FontDefaultVertex*) dmGraphics::TestGetVertexBufferData(buffer);
        ASSERT_EQ(0.0f, vertices[first.m_VertexStart].m_FaceColor[0]);
        ASSERT_EQ(1.0f, vertices[second.m_VertexStart].m_FaceColor[0]);
        ASSERT_EQ(multi_buffering ? 2U : 1U, m_Context->m_TextContext.m_VertexBuffer->m_Buffers.Size());
    }
}

// Empty frames, non-text predicates, and zero-vertex text batches must not upload or consume a buffer slot.
TEST_F(dmRenderTextUploadTest, TextPassesWithoutVerticesDoNotUpload)
{
    for (uint32_t multi_buffering = 0; multi_buffering < 2; ++multi_buffering)
    {
        BeginFrame(multi_buffering);
        EndFrame();
        uint64_t initial_count, initial_bytes;
        GetUploadTotals(&initial_count, &initial_bytes);
        DrawPredicate(0);
        uint64_t upload_count, upload_bytes;
        GetUploadTotals(&upload_count, &upload_bytes);
        ASSERT_EQ(initial_count, upload_count);
        ASSERT_EQ(initial_bytes, upload_bytes);

        BeginFrame(multi_buffering);
        dmRender::HRenderItemDispatch dispatch = dmRender::RegisterRenderListDispatch(m_Context, NoopDrawDispatch, 0, 0);
        dmRender::HRenderItem item = dmRender::NewRenderItem(m_Context, dispatch, 0);
        ASSERT_TRUE(dmRender::SetMaterial(m_Context, item, m_Materials[2]));
        ASSERT_TRUE(dmRender::Enable(m_Context, item, true));
        dmRender::SubmitRenderListDispatch(m_Context, dispatch);
        QueueText(0, "", 0.0f);
        QueueText(1, "A", 1.0f);
        EndFrame();
        GetUploadTotals(&initial_count, &initial_bytes);
        for (uint32_t pass = 0; pass < 2; ++pass)
        {
            const uint32_t buffer_index = m_Context->m_TextContext.m_VertexBuffer->m_BufferIndex;
            const uint32_t buffer_count = m_Context->m_TextContext.m_VertexBuffer->m_Buffers.Size();
            DrawPredicate(2);
            ASSERT_EQ(1U, m_Context->m_RenderListScratch.m_SortBuffer.Size());
            DrawPredicate(0);
            ASSERT_EQ(0U, m_Context->m_RenderObjects.Size());
            GetUploadTotals(&upload_count, &upload_bytes);
            ASSERT_EQ(initial_count + pass, upload_count);
            ASSERT_EQ(initial_bytes + pass * 6 * sizeof(dmRender::FontDefaultVertex), upload_bytes);
            ASSERT_EQ(buffer_index, m_Context->m_TextContext.m_VertexBuffer->m_BufferIndex);
            ASSERT_EQ(buffer_count, m_Context->m_TextContext.m_VertexBuffer->m_Buffers.Size());
            DrawPredicate(1);
            ASSERT_EQ(1U, m_Context->m_RenderObjects.Size());
            ASSERT_EQ(0U, m_Context->m_RenderObjects[0]->m_VertexStart);
            AssertUploadedVertices(pass * 6, 6);
        }
        ASSERT_EQ(multi_buffering ? 2U : 1U, m_Context->m_TextContext.m_VertexBuffer->m_Buffers.Size());
        ASSERT_TRUE(dmRender::DeleteRenderItem(m_Context, item));
        dmRender::UnregisterRenderListDispatch(m_Context, dispatch);
    }
}

// New frames upload changed text of equal size, reuse existing pass buffers, and trim unused buffers later.
TEST_F(dmRenderTextUploadTest, TextUploadBuffersAreReusedAcrossFrames)
{
    const uint32_t pass_counts[] = { 3, 3, 1, 1 };
    const uint32_t pool_sizes[] = { 3, 3, 3, 1 };
    for (uint32_t multi_buffering = 0; multi_buffering < 2; ++multi_buffering)
    {
        dmGraphics::HVertexBuffer first_frame_handles[3];
        for (uint32_t frame = 0; frame < DM_ARRAY_SIZE(pass_counts); ++frame)
        {
            BeginFrame(multi_buffering);
            QueueText(0, "A", (float)(frame % 2));
            EndFrame();
            uint64_t initial_count, initial_bytes;
            GetUploadTotals(&initial_count, &initial_bytes);
            ASSERT_EQ(0U, m_Context->m_TextContext.m_VertexIndex);
            ASSERT_EQ(0U, m_Context->m_TextContext.m_VertexBuffer->m_BufferIndex);
            for (uint32_t pass = 0; pass < pass_counts[frame]; ++pass)
            {
                DrawPredicate(0);
                ASSERT_EQ(1U, m_Context->m_RenderObjects.Size());
                const dmRender::RenderObject& ro = *m_Context->m_RenderObjects[0];
                ASSERT_EQ(0U, ro.m_VertexStart);
                ASSERT_EQ(6U, ro.m_VertexCount);
                AssertUploadedVertices(pass * 6, 6);
                dmGraphics::HVertexBuffer buffer = (dmGraphics::HVertexBuffer) ro.m_VertexBuffer;
                const dmRender::FontDefaultVertex* vertices = (const dmRender::FontDefaultVertex*) dmGraphics::TestGetVertexBufferData(buffer);
                ASSERT_EQ((float)(frame % 2), vertices[0].m_FaceColor[0]);
                if (frame == 0)
                    first_frame_handles[pass] = ro.m_VertexBuffer;
                else
                    ASSERT_EQ(first_frame_handles[pass], ro.m_VertexBuffer);
            }
            uint64_t upload_count, upload_bytes;
            GetUploadTotals(&upload_count, &upload_bytes);
            ASSERT_EQ(initial_count + pass_counts[frame], upload_count);
            ASSERT_EQ(initial_bytes + pass_counts[frame] * 6 * sizeof(dmRender::FontDefaultVertex), upload_bytes);
            ASSERT_EQ(multi_buffering ? pool_sizes[frame] : 1U, m_Context->m_TextContext.m_VertexBuffer->m_Buffers.Size());
        }
    }
}

// Reused persistent slots must not reverse text vertices with equal keys or override explicit render order.
TEST_F(dmRenderTest, DrawTextOrderAfterRenderItemSlotReuse)
{
    dmGraphics::ShaderDescBuilder shader_desc;
    shader_desc.AddShader(dmGraphics::ShaderDesc::SHADER_TYPE_VERTEX, dmGraphics::ShaderDesc::LANGUAGE_GLSL_SM330, "foo", 3);
    shader_desc.AddShader(dmGraphics::ShaderDesc::SHADER_TYPE_FRAGMENT, dmGraphics::ShaderDesc::LANGUAGE_GLSL_SM330, "foo", 3);
    dmGraphics::HProgram program = dmGraphics::NewProgram(m_GraphicsContext, shader_desc.Get(), 0, 0);
    dmRender::HMaterial old_material = dmRender::GetFontMapMaterial(m_SystemFontMap);
    dmRender::HMaterial material = dmRender::NewMaterial(m_Context, program);
    dmRender::SetMaterialTags(material, 0, 0);
    dmRender::SetFontMapMaterial(m_SystemFontMap, material);

    const uint32_t count = 32;
    dmRender::HRenderItemDispatch dispatch = dmRender::RegisterRenderListDispatch(m_Context, NoopDrawDispatch, 0, 0);
    dmRender::HRenderItem items[count];
    for (uint32_t i = 0; i < count; ++i)
        items[i] = dmRender::NewRenderItem(m_Context, dispatch, i);
    for (uint32_t i = 0; i < count; ++i)
        dmRender::DeleteRenderItem(m_Context, items[i]);
    dmRender::UnregisterRenderListDispatch(m_Context, dispatch);

    const dmRender::SortOrder sort_orders[] = { dmRender::SORT_BACK_TO_FRONT, dmRender::SORT_FRONT_TO_BACK, dmRender::SORT_NONE };
    for (uint32_t pass = 0; pass < DM_ARRAY_SIZE(sort_orders); ++pass)
    {
        ASSERT_EQ(dmRender::RESULT_OK, dmRender::ClearRenderObjects(m_Context));
        dmRender::RenderListBegin(m_Context);
        for (uint32_t i = 0; i < count; ++i)
        {
            dmRender::DrawTextParams params;
            params.m_Text = "A";
            params.m_FaceColor = Vector4(i / 255.0f, 0, 0, 1);
            dmRender::DrawText(m_Context, m_SystemFontMap, 0, 123, params);
        }
        dmRender::FlushTexts(m_Context, dmRender::RENDER_ORDER_AFTER_WORLD, true);
        dmRender::RenderListEnd(m_Context);
        ASSERT_EQ(dmRender::RESULT_OK, dmRender::DrawRenderList(m_Context, 0, 0, 0, sort_orders[pass]));
        ASSERT_EQ(1U, m_Context->m_RenderObjects.Size());
        ASSERT_EQ(count * 6, m_Context->m_RenderObjects[0]->m_VertexCount);
        const dmRender::FontDefaultVertex* vertices = (const dmRender::FontDefaultVertex*)m_Context->m_TextContext.m_ClientBuffer;
        for (uint32_t i = 0; i < count; ++i)
            ASSERT_NEAR(i / 255.0f, vertices[i * 6].m_FaceColor[0], EPSILON);
    }

    ASSERT_EQ(dmRender::RESULT_OK, dmRender::ClearRenderObjects(m_Context));
    dmRender::RenderListBegin(m_Context);
    for (uint32_t i = 0; i < 2; ++i)
    {
        dmRender::DrawTextParams params;
        params.m_Text = "A";
        params.m_FaceColor = Vector4((float)i, 0, 0, 1);
        params.m_RenderOrder = 1 - i;
        dmRender::DrawText(m_Context, m_SystemFontMap, 0, 123, params);
    }
    dmRender::FlushTexts(m_Context, dmRender::RENDER_ORDER_AFTER_WORLD, true);
    dmRender::RenderListEnd(m_Context);
    ASSERT_EQ(dmRender::RESULT_OK, dmRender::DrawRenderList(m_Context, 0, 0, 0, dmRender::SORT_BACK_TO_FRONT));
    ASSERT_EQ(1U, m_Context->m_RenderObjects.Size());
    ASSERT_EQ(12U, m_Context->m_RenderObjects[0]->m_VertexCount);
    const dmRender::FontDefaultVertex* vertices = (const dmRender::FontDefaultVertex*)m_Context->m_TextContext.m_ClientBuffer;
    ASSERT_EQ(1.0f, vertices[0].m_FaceColor[0]);
    ASSERT_EQ(0.0f, vertices[6].m_FaceColor[0]);

    ASSERT_EQ(dmRender::RESULT_OK, dmRender::ClearRenderObjects(m_Context));
    dmRender::SetFontMapMaterial(m_SystemFontMap, old_material);
    dmRender::DeleteMaterial(m_Context, material);
    dmGraphics::DeleteProgram(m_GraphicsContext, program);
}

TEST_F(dmRenderTest, DrawTextUsesPreparedTextLayoutThroughRenderQueue)
{
    dmVMath::Matrix4 view = dmVMath::Matrix4::identity();
    dmVMath::Matrix4 proj = dmVMath::Matrix4::orthographic(0.0f, WIDTH, 0.0f, HEIGHT, 0.1f, 1.0f);
    dmRender::SetViewMatrix(m_Context, view);
    dmRender::SetProjectionMatrix(m_Context, proj);

    dmGraphics::ShaderDescBuilder shader_desc_builder;
    shader_desc_builder.AddShader(dmGraphics::ShaderDesc::SHADER_TYPE_VERTEX, dmGraphics::ShaderDesc::LANGUAGE_GLSL_SM330, "foo", 3);
    shader_desc_builder.AddShader(dmGraphics::ShaderDesc::SHADER_TYPE_FRAGMENT, dmGraphics::ShaderDesc::LANGUAGE_GLSL_SM330, "foo", 3);
    shader_desc_builder.AddInput(dmGraphics::ShaderDesc::SHADER_TYPE_VERTEX, "position", 0, dmGraphics::ShaderDesc::SHADER_TYPE_VEC4);

    dmGraphics::HProgram program = dmGraphics::NewProgram(m_GraphicsContext, shader_desc_builder.Get(), 0, 0);
    dmRender::HMaterial old_material = dmRender::GetFontMapMaterial(m_SystemFontMap);
    dmRender::HMaterial material = dmRender::NewMaterial(m_Context, program);
    dmRender::SetFontMapMaterial(m_SystemFontMap, material);

    const char* text = "Hello World Bonanza";

    dmRender::DrawTextParams raw_params;
    raw_params.m_Text = text;
    raw_params.m_Width = 128.0f;
    raw_params.m_Height = 0.0f;
    raw_params.m_Leading = 1.0f;
    raw_params.m_Tracking = 0.0f;
    raw_params.m_LineBreak = false;
    raw_params.m_Align = dmRender::TEXT_ALIGN_LEFT;
    raw_params.m_VAlign = dmRender::TEXT_VALIGN_TOP;

    ASSERT_EQ(dmRender::RESULT_OK, dmRender::ClearRenderObjects(m_Context));

    dmArray<uint8_t> raw_vertices;
    HTextLayout queued_raw_layout = 0;
    float raw_radius_sq = 0.0f;
    uint32_t raw_count = QueueTextAndCopyVertices(m_Context, m_SystemFontMap, raw_params, raw_vertices, &queued_raw_layout, &raw_radius_sq);

    ASSERT_EQ((HTextLayout)0, queued_raw_layout);
    ASSERT_EQ(1u, m_Context->m_TextContext.m_TextEntries.Size());
    ASSERT_GT(raw_count, 0u);
    ASSERT_GT(raw_vertices.Size(), 0u);
    ASSERT_EQ((uint32_t)(strlen(text) + 1), m_Context->m_TextContext.m_TextBuffer.Size());

    TextLayoutSettings wrapped_settings = {0};
    wrapped_settings.m_Width = 16.0f;
    wrapped_settings.m_Leading = 1.0f;
    wrapped_settings.m_Tracking = 0.0f;
    wrapped_settings.m_LineBreak = true;

    HTextLayout wrapped_layout = CreateTextLayout(m_SystemFontMap, text, wrapped_settings);
    ASSERT_NE((HTextLayout)0, wrapped_layout);

    dmRender::DrawTextParams prepared_params = raw_params;
    prepared_params.m_Text = 0;
    prepared_params.m_TextLayout = wrapped_layout;

    ASSERT_EQ(dmRender::RESULT_OK, dmRender::ClearRenderObjects(m_Context));

    dmArray<uint8_t> prepared_vertices;
    HTextLayout queued_prepared_layout = 0;
    float prepared_radius_sq = 0.0f;
    uint32_t prepared_count = QueueTextAndCopyVertices(m_Context, m_SystemFontMap, prepared_params, prepared_vertices, &queued_prepared_layout, &prepared_radius_sq);

    ASSERT_EQ(wrapped_layout, queued_prepared_layout);
    ASSERT_EQ(1u, m_Context->m_TextContext.m_TextEntries.Size());
    ASSERT_EQ(raw_count, prepared_count);
    ASSERT_EQ(raw_vertices.Size(), prepared_vertices.Size());
    ASSERT_EQ(prepared_count * sizeof(FontGlyphVertex), prepared_vertices.Size());
    ASSERT_NE(0, memcmp(raw_vertices.Begin(), prepared_vertices.Begin(), raw_vertices.Size()));
    ASSERT_NE(raw_radius_sq, prepared_radius_sq);
    ASSERT_EQ(0u, m_Context->m_TextContext.m_TextBuffer.Size());

    TextLayoutRelease(wrapped_layout);
    ASSERT_EQ(dmRender::RESULT_OK, dmRender::ClearRenderObjects(m_Context));
    dmRender::SetFontMapMaterial(m_SystemFontMap, old_material);
    dmRender::DeleteMaterial(m_Context, material);
    dmGraphics::DeleteProgram(m_GraphicsContext, program);
}

TEST_F(dmRenderTest, DrawTextPreparedTextLayoutRetainedUntilClear)
{
    // Once DrawText queues a prepared layout, the render queue must keep it
    // alive until ClearRenderObjects drops the queued text entries.
    dmVMath::Matrix4 view = dmVMath::Matrix4::identity();
    dmVMath::Matrix4 proj = dmVMath::Matrix4::orthographic(0.0f, WIDTH, 0.0f, HEIGHT, 0.1f, 1.0f);
    dmRender::SetViewMatrix(m_Context, view);
    dmRender::SetProjectionMatrix(m_Context, proj);

    dmGraphics::ShaderDescBuilder shader_desc_builder;
    shader_desc_builder.AddShader(dmGraphics::ShaderDesc::SHADER_TYPE_VERTEX, dmGraphics::ShaderDesc::LANGUAGE_GLSL_SM330, "foo", 3);
    shader_desc_builder.AddShader(dmGraphics::ShaderDesc::SHADER_TYPE_FRAGMENT, dmGraphics::ShaderDesc::LANGUAGE_GLSL_SM330, "foo", 3);

    dmGraphics::HProgram program = dmGraphics::NewProgram(m_GraphicsContext, shader_desc_builder.Get(), 0, 0);
    dmRender::HMaterial old_material = dmRender::GetFontMapMaterial(m_SystemFontMap);
    dmRender::HMaterial material = dmRender::NewMaterial(m_Context, program);
    dmRender::SetFontMapMaterial(m_SystemFontMap, material);

    TextLayoutSettings settings = {};
    settings.m_Width = 16.0f;
    settings.m_Leading = 1.0f;
    settings.m_Tracking = 0.0f;
    settings.m_LineBreak = true;

    HTextLayout layout = CreateTextLayout(m_SystemFontMap, "Hello World Bonanza", settings);
    ASSERT_NE((HTextLayout)0, layout);

    TextLayoutAcquire(layout);
    ASSERT_EQ(2u, layout->m_RefCount);

    dmRender::DrawTextParams params;
    params.m_Text = 0;
    params.m_TextLayout = layout;
    params.m_Width = settings.m_Width;
    params.m_Height = 0.0f;
    params.m_Leading = settings.m_Leading;
    params.m_Tracking = settings.m_Tracking;
    params.m_LineBreak = settings.m_LineBreak;
    params.m_Align = dmRender::TEXT_ALIGN_LEFT;
    params.m_VAlign = dmRender::TEXT_VALIGN_TOP;

    ASSERT_EQ(dmRender::RESULT_OK, dmRender::ClearRenderObjects(m_Context));

    dmRender::RenderListBegin(m_Context);
    dmRender::DrawText(m_Context, m_SystemFontMap, 0, 0, params);
    ASSERT_EQ(1u, m_Context->m_TextContext.m_TextEntries.Size());
    ASSERT_EQ(layout, m_Context->m_TextContext.m_TextEntries[0].m_TextLayout);
    ASSERT_EQ(3u, layout->m_RefCount);

    TextLayoutRelease(layout);
    ASSERT_EQ(2u, layout->m_RefCount);

    dmRender::FlushTexts(m_Context, dmRender::RENDER_ORDER_AFTER_WORLD, true);
    dmRender::RenderListEnd(m_Context);
    dmRender::DrawRenderList(m_Context, 0, 0, 0, dmRender::SORT_BACK_TO_FRONT);
    ASSERT_EQ(2u, layout->m_RefCount);

    ASSERT_EQ(dmRender::RESULT_OK, dmRender::ClearRenderObjects(m_Context));
    ASSERT_EQ(1u, layout->m_RefCount);

    TextLayoutRelease(layout);
    dmRender::SetFontMapMaterial(m_SystemFontMap, old_material);
    dmRender::DeleteMaterial(m_Context, material);
    dmGraphics::DeleteProgram(m_GraphicsContext, program);
}

// Gradients share one batch, and reusing it without GPU effects clears the metadata binding.
TEST_F(dmRenderTest, GradientRecordsDoNotSplitFontBatch)
{
    dmGraphics::ShaderDescBuilder shaders;
    shaders.AddShader(dmGraphics::ShaderDesc::SHADER_TYPE_VERTEX, dmGraphics::ShaderDesc::LANGUAGE_GLSL_SM330, "foo", 3);
    shaders.AddShader(dmGraphics::ShaderDesc::SHADER_TYPE_FRAGMENT, dmGraphics::ShaderDesc::LANGUAGE_GLSL_SM330, "foo", 3);
    shaders.AddInput(dmGraphics::ShaderDesc::SHADER_TYPE_VERTEX, "position", 0, dmGraphics::ShaderDesc::SHADER_TYPE_VEC4);
    shaders.AddInput(dmGraphics::ShaderDesc::SHADER_TYPE_VERTEX, "effect", 1, dmGraphics::ShaderDesc::SHADER_TYPE_VEC4);
    shaders.AddTexture("texture_sampler", 0, dmGraphics::ShaderDesc::SHADER_TYPE_SAMPLER2D);
    shaders.AddTexture("font_effects", 1, dmGraphics::ShaderDesc::SHADER_TYPE_SAMPLER2D);
    dmGraphics::HProgram program = dmGraphics::NewProgram(m_GraphicsContext, shaders.Get(), 0, 0);
    dmRender::HMaterial  material = dmRender::NewMaterial(m_Context, program);
    ASSERT_TRUE(dmRender::SetMaterialSampler(material, dmHashString64("font_effects"), 1, dmGraphics::TEXTURE_WRAP_CLAMP_TO_EDGE, dmGraphics::TEXTURE_WRAP_CLAMP_TO_EDGE, dmGraphics::TEXTURE_FILTER_NEAREST, dmGraphics::TEXTURE_FILTER_NEAREST, 1.0f));
    const char* sources[] = {
        "<gradient hz=0.5 left=#ff0000 right=#0000ff>A</gradient>",
        "<gradient hz=0.5 left=#00ff00 right=#ffffff>B</gradient>"
    };
    HTextLayout        layouts[2];
    TextLayoutSettings settings = {};
    settings.m_Size = 16.0f;
    settings.m_Leading = 1.0f;
    dmRender::RenderListBegin(m_Context);
    for (uint32_t i = 0; i < 2; ++i)
    {
        HMarkup markup = 0;
        ASSERT_EQ(MARKUP_RESULT_OK, MarkupCreate(sources[i], strlen(sources[i]), &markup, 0));
        ASSERT_EQ(TEXT_RESULT_OK, TextLayoutCreateMarkup(dmRender::GetFontCollection(m_SystemFontMap), markup, &settings, &layouts[i]));
        MarkupDestroy(markup);
        TextLayoutUpdate(layouts[i], i * 0.25f);
        dmRender::DrawTextParams params;
        params.m_TextLayout = layouts[i];
        params.m_FaceColor = Vector4(1.0f);
        params.m_WorldTransform = Matrix4::identity();
        dmRender::DrawText(m_Context, m_SystemFontMap, material, 0, params);
    }
    dmRender::FlushTexts(m_Context, dmRender::RENDER_ORDER_AFTER_WORLD, true);
    dmRender::RenderListEnd(m_Context);
    dmRender::DrawRenderList(m_Context, 0, 0, 0, dmRender::SORT_BACK_TO_FRONT);
    ASSERT_EQ(1u, m_Context->m_TextContext.m_RenderObjectIndex);
    const FontGlyphVertex* vertices = (const FontGlyphVertex*)m_Context->m_TextContext.m_ClientBuffer;
    ASSERT_NE(0.0f, vertices[0].m_Effect[2]);
    ASSERT_NE(vertices[0].m_Effect[2], vertices[6].m_Effect[2]);
    ASSERT_NEAR(0.0f, vertices[0].m_Effect[3], 0.00001f);
    ASSERT_NEAR(0.25f, vertices[6].m_Effect[3], 0.00001f);
    ASSERT_EQ(FontGetEffectTexture(m_SystemFontMap->m_EffectCache), m_Context->m_TextContext.m_RenderObjects[0].m_Textures[1]);
    dmRender::ClearRenderObjects(m_Context);

    dmRender::HMaterial      fallback_material = dmRender::NewMaterial(m_Context, program);
    dmRender::DrawTextParams params;
    params.m_TextLayout = layouts[0];
    params.m_FaceColor = Vector4(1.0f);
    params.m_WorldTransform = Matrix4::identity();
    dmRender::RenderListBegin(m_Context);
    dmRender::DrawText(m_Context, m_SystemFontMap, fallback_material, 0, params);
    dmRender::FlushTexts(m_Context, dmRender::RENDER_ORDER_AFTER_WORLD, true);
    dmRender::RenderListEnd(m_Context);
    dmRender::DrawRenderList(m_Context, 0, 0, 0, dmRender::SORT_BACK_TO_FRONT);
    ASSERT_EQ(1u, m_Context->m_TextContext.m_RenderObjectIndex);
    const dmRender::RenderObject& render_object = m_Context->m_TextContext.m_RenderObjects[0];
    ASSERT_EQ(m_SystemFontMap->m_Texture, render_object.m_Textures[0]);
    for (uint32_t i = 1; i < dmRender::RenderObject::MAX_TEXTURE_COUNT; ++i)
    {
        ASSERT_EQ((dmGraphics::HTexture)0, render_object.m_Textures[i]);
    }
    dmRender::ClearRenderObjects(m_Context);
    TextLayoutRelease(layouts[0]);
    TextLayoutRelease(layouts[1]);
    dmRender::DeleteMaterial(m_Context, fallback_material);
    dmRender::DeleteMaterial(m_Context, material);
    dmGraphics::DeleteProgram(m_GraphicsContext, program);
}

TEST_F(dmRenderTest, FontVertexDeclaration)
{
    ASSERT_NE((dmGraphics::HVertexDeclaration)0, m_Context->m_TextContext.m_VertexDecl);
    ASSERT_EQ(sizeof(dmRender::FontDefaultVertex), dmGraphics::GetVertexDeclarationStride(m_Context->m_TextContext.m_VertexDecl));

    dmGraphics::VertexDeclaration* declaration = (dmGraphics::VertexDeclaration*)m_Context->m_TextContext.m_VertexDecl;
    ASSERT_EQ(11u, declaration->m_StreamCount);
    for (uint32_t i = 0; i <= 2; ++i)
    {
        ASSERT_EQ(4u, declaration->m_Streams[i].m_Size);
        ASSERT_EQ(dmGraphics::TYPE_FLOAT, declaration->m_Streams[i].m_Type);
        ASSERT_FALSE(declaration->m_Streams[i].m_Normalize);
    }

    ASSERT_EQ(4u, declaration->m_Streams[3].m_Size);
    ASSERT_EQ(dmGraphics::TYPE_UNSIGNED_BYTE, declaration->m_Streams[3].m_Type);
    ASSERT_TRUE(declaration->m_Streams[3].m_Normalize);

    ASSERT_EQ(2u, declaration->m_Streams[4].m_Size);
    ASSERT_EQ(dmGraphics::TYPE_FLOAT, declaration->m_Streams[4].m_Type);
    ASSERT_FALSE(declaration->m_Streams[4].m_Normalize);

    for (uint32_t i = 5; i <= 7; ++i)
    {
        ASSERT_EQ(4u, declaration->m_Streams[i].m_Size);
        ASSERT_EQ(dmGraphics::TYPE_FLOAT, declaration->m_Streams[i].m_Type);
        ASSERT_TRUE(declaration->m_Streams[i].m_Normalize);
    }

    ASSERT_EQ(4u, declaration->m_Streams[8].m_Size);
    ASSERT_EQ(dmGraphics::TYPE_FLOAT, declaration->m_Streams[8].m_Type);
    ASSERT_FALSE(declaration->m_Streams[8].m_Normalize);
    ASSERT_EQ(3u, declaration->m_Streams[9].m_Size);
    ASSERT_EQ(dmGraphics::TYPE_FLOAT, declaration->m_Streams[9].m_Type);
    ASSERT_FALSE(declaration->m_Streams[9].m_Normalize);

    ASSERT_EQ(offsetof(dmRender::FontDefaultVertex, m_Position), declaration->m_Streams[0].m_Offset);
    ASSERT_EQ(offsetof(dmRender::FontDefaultVertex, m_VectorTexcoord), declaration->m_Streams[1].m_Offset);
    ASSERT_EQ(offsetof(dmRender::FontDefaultVertex, m_VectorEffectParams), declaration->m_Streams[2].m_Offset);
    ASSERT_EQ(offsetof(dmRender::FontDefaultVertex, m_VectorColor), declaration->m_Streams[3].m_Offset);
    ASSERT_EQ(offsetof(dmRender::FontDefaultVertex, m_UV), declaration->m_Streams[4].m_Offset);
    ASSERT_EQ(offsetof(dmRender::FontDefaultVertex, m_FaceColor), declaration->m_Streams[5].m_Offset);
    ASSERT_EQ(offsetof(dmRender::FontDefaultVertex, m_OutlineColor), declaration->m_Streams[6].m_Offset);
    ASSERT_EQ(offsetof(dmRender::FontDefaultVertex, m_ShadowColor), declaration->m_Streams[7].m_Offset);
    ASSERT_EQ(offsetof(dmRender::FontDefaultVertex, m_SdfParams), declaration->m_Streams[8].m_Offset);
    ASSERT_EQ(offsetof(dmRender::FontDefaultVertex, m_LayerMasks), declaration->m_Streams[9].m_Offset);
    ASSERT_EQ(offsetof(dmRender::FontDefaultVertex, m_Effect), declaration->m_Streams[10].m_Offset);
    ASSERT_EQ(4u, declaration->m_Streams[10].m_Size);
    ASSERT_EQ(dmGraphics::TYPE_FLOAT, declaration->m_Streams[10].m_Type);
    ASSERT_FALSE(declaration->m_Streams[10].m_Normalize);
}

// TEST_F(dmRenderTest, GetTextMetricsMeasureTrailingSpace)
// {
//     dmRender::TextMetrics metricsHello;
//     dmRender::TextMetrics metricsMultiLineHelloAndSpace;
//     dmRender::TextMetrics metricsSingleLineHelloAndSpace;
//     dmRender::TextMetrics metricsSingleLineSpace;

//     GetTextMetrics(m_SystemFontMap, "Hello", 0, true, 1.0f, 0.0f, &metricsHello);
//     GetTextMetrics(m_SystemFontMap, "Hello      ", 0, true, 1.0f, 0.0f, &metricsMultiLineHelloAndSpace);
//     ASSERT_EQ(metricsHello.m_Width, metricsMultiLineHelloAndSpace.m_Width);

//     GetTextMetrics(m_SystemFontMap, "Hello      ", 0, false, 1.0f, 0.0f, &metricsSingleLineHelloAndSpace);
//     ASSERT_LT(metricsHello.m_Width, metricsSingleLineHelloAndSpace.m_Width);

//     GetTextMetrics(m_SystemFontMap, " ", 0, false, 1.0f, 0.0f, &metricsSingleLineSpace);
//     ASSERT_GT(metricsSingleLineSpace.m_Width, 0);
// }


struct SRangeCtx
{
    uint32_t m_NumRanges;
    dmRender::RenderListRange m_Ranges[16];
};

static void CollectRenderEntryRange(void* _ctx, uint32_t tag_list_key, size_t start, size_t count)
{
    SRangeCtx* ctx = (SRangeCtx*)_ctx;
    if (ctx->m_NumRanges >= sizeof(ctx->m_Ranges)/sizeof(ctx->m_Ranges[0]))
    {
        return;
    }
    dmRender::RenderListRange& range = ctx->m_Ranges[ctx->m_NumRanges++];
    range.m_TagListKey = tag_list_key;
    range.m_Start = start;
    range.m_Count = count;
}

TEST_F(dmRenderTest, FindRanges)
{
    // Create unsorted list
    const uint32_t count = 32; // Large enough to avoid the initial intro sort
    dmRender::RenderListEntry entries[count];
    uint32_t indices[count];
    for( uint32_t i = 0; i < count; ++i) {
        indices[i] = i;
        entries[i].m_Order = i;
        entries[i].m_TagListKey = i % 5;
    }

    // Sort the entries
    dmRender::RenderListEntrySorter sort;
    sort.m_Base = entries;
    std::stable_sort(indices, indices + count, sort);

    // Make sure it's sorted
    bool sorted = true;
    uint32_t last_idx = 0;
    uint32_t tag_list_key = entries[0].m_TagListKey;
    for( uint32_t i = 0; i < count; ++i)
    {
        uint32_t idx = indices[i];

        if (entries[idx].m_TagListKey < tag_list_key)
        {
            sorted = false;
            break;
        }
        else if(entries[idx].m_TagListKey > tag_list_key)
        {
            last_idx = idx;
        }

        if (idx < last_idx)
        {
            sorted = false;
            break;
        }

        tag_list_key = entries[idx].m_TagListKey;
        last_idx = idx;
    }
    ASSERT_TRUE(sorted);

    SRangeCtx ctx;
    ctx.m_NumRanges = 0;

    dmRender::FindRangeComparator comp;
    comp.m_Entries = entries;
    dmRender::FindRenderListRanges(indices, 0, sizeof(indices)/sizeof(indices[0]), entries, comp, &ctx, CollectRenderEntryRange);

    ASSERT_EQ(5, ctx.m_NumRanges);

    dmRender::RenderListRange range;
    ASSERT_TRUE(dmRender::FindTagListRange(ctx.m_Ranges, ctx.m_NumRanges, 0, range));
    ASSERT_EQ(0, range.m_TagListKey);
    ASSERT_EQ(0, range.m_Start);
    ASSERT_EQ(7, range.m_Count);
    ASSERT_TRUE(dmRender::FindTagListRange(ctx.m_Ranges, ctx.m_NumRanges, 1, range));
    ASSERT_EQ(1, range.m_TagListKey);
    ASSERT_EQ(7, range.m_Start);
    ASSERT_EQ(7, range.m_Count);
    ASSERT_TRUE(dmRender::FindTagListRange(ctx.m_Ranges, ctx.m_NumRanges, 2, range));
    ASSERT_EQ(2, range.m_TagListKey);
    ASSERT_EQ(14, range.m_Start);
    ASSERT_EQ(6, range.m_Count);
    ASSERT_TRUE(dmRender::FindTagListRange(ctx.m_Ranges, ctx.m_NumRanges, 3, range));
    ASSERT_EQ(3, range.m_TagListKey);
    ASSERT_EQ(20, range.m_Start);
    ASSERT_EQ(6, range.m_Count);
    ASSERT_TRUE(dmRender::FindTagListRange(ctx.m_Ranges, ctx.m_NumRanges, 4, range));
    ASSERT_EQ(4, range.m_TagListKey);
    ASSERT_EQ(26, range.m_Start);
    ASSERT_EQ(6, range.m_Count);
}

TEST_F(dmRenderTest, FontMapSetup)
{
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

    font_map_params.m_GlyphChannels = 4; // Issue https://github.com/defold/defold/issues/11397

    dmRender::HFontMap font = dmRender::NewFontMap(m_Context, m_GraphicsContext, font_map_params);

    ASSERT_NE((dmRender::HFontMap)0, font);

    dmRender::DeleteFontMap(font);
}

TEST_F(dmRenderTest, FontMapNegativeGlyphAscent)
{
    HFontCollection font_collection = FontCollectionCreate();
    FontCollectionAddFont(font_collection, m_Font);

    dmRender::FontMapParams font_map_params;
    font_map_params.m_FontCollection = font_collection;
    font_map_params.m_CacheWidth = 128;
    font_map_params.m_CacheHeight = 128;
    font_map_params.m_CacheMaxWidth = 128;
    font_map_params.m_CacheMaxHeight = 128;
    font_map_params.m_CacheCellWidth = 64;
    font_map_params.m_CacheCellHeight = 128;
    font_map_params.m_CacheCellMaxAscent = 102;
    font_map_params.m_MaxAscent = 102.0f;
    font_map_params.m_MaxDescent = 26.0f;
    font_map_params.m_Alpha = 1.0f;
    font_map_params.m_OutlineAlpha = 0.0f;
    font_map_params.m_ShadowAlpha = 0.0f;
    font_map_params.m_IsDynamic = 1;
    font_map_params.m_Padding = 0;

    dmRender::DeleteFontMap(m_SystemFontMap);
    m_SystemFontMap = dmRender::NewFontMap(m_Context, m_GraphicsContext, font_map_params);
    ASSERT_NE((dmRender::HFontMap)0, m_SystemFontMap);

    // The underscore in IBM Plex Mono at size 96 lies entirely below the baseline.
    const uint32_t codepoints[] = {'_', 'I'};
    const uint16_t widths[] = {53, 50};
    const uint16_t heights[] = {19, 74};
    const float ascents[] = {-3.0f, 71.0f};
    FontGlyph* glyphs[2];
    for (uint32_t i = 0; i < 2; ++i)
    {
        FontGlyph* glyph = new FontGlyph;
        memset(glyph, 0, sizeof(*glyph));
        glyph->m_Codepoint = codepoints[i];
        glyph->m_GlyphIndex = FontGetGlyphIndex(m_Font, codepoints[i]);
        glyph->m_Ascent = ascents[i];
        glyph->m_Bitmap.m_Width = widths[i];
        glyph->m_Bitmap.m_Height = heights[i];
        glyph->m_Bitmap.m_Channels = 1;
        glyph->m_Bitmap.m_DataSize = widths[i] * heights[i];
        glyph->m_Bitmap.m_Data = (uint8_t*)malloc(glyph->m_Bitmap.m_DataSize);
        memset(glyph->m_Bitmap.m_Data, 255, glyph->m_Bitmap.m_DataSize);
        glyphs[i] = glyph;

        dmRender::AddGlyphByIndex(m_SystemFontMap, m_Font, glyph->m_GlyphIndex, glyph);

        ASSERT_EQ(102, m_SystemFontMap->m_CacheCellMaxAscent);
        ASSERT_EQ(64, m_SystemFontMap->m_CacheCellWidth);
        ASSERT_EQ(128, m_SystemFontMap->m_CacheCellHeight);
        ASSERT_FALSE(m_SystemFontMap->m_IsCacheSizeDirty);
    }

    FontGlyph* glyph = glyphs[1];
    const int32_t cell_offset_y = m_SystemFontMap->m_CacheCellMaxAscent - (int32_t)glyph->m_Ascent;
    ASSERT_EQ(31, cell_offset_y);

    const uint64_t glyph_key = dmRender::MakeGlyphIndexKey(m_Font, glyph->m_GlyphIndex);
    dmRender::CacheGlyph* cached = dmRender::AddGlyphToCache(m_SystemFontMap, 1, glyph_key, glyph, cell_offset_y);
    ASSERT_NE((dmRender::CacheGlyph*)0, cached);
    ASSERT_EQ(glyph, cached->m_Glyph);
    ASSERT_TRUE(cached->m_Y + cell_offset_y >= 0);
    ASSERT_TRUE(cached->m_Y + cell_offset_y + glyph->m_Bitmap.m_Height <= m_SystemFontMap->m_CacheHeight);

    // Preserve a negative maximum through serialization, cache creation, and a later cache reset.
    dmFontDDF::GlyphBank glyph_bank = {};
    glyph_bank.m_CacheCellMaxAscent = -8;
    dmArray<uint8_t> glyph_bank_data;
    ASSERT_EQ(dmDDF::RESULT_OK, dmDDF::SaveMessageToArray(&glyph_bank, dmFontDDF::GlyphBank::m_DDFDescriptor, glyph_bank_data));
    dmFontDDF::GlyphBank* loaded_glyph_bank = 0;
    ASSERT_EQ(dmDDF::RESULT_OK, dmDDF::LoadMessage(glyph_bank_data.Begin(), glyph_bank_data.Size(), &loaded_glyph_bank));
    ASSERT_EQ(-8, loaded_glyph_bank->m_CacheCellMaxAscent);
    font_collection = FontCollectionCreate();
    FontCollectionAddFont(font_collection, m_Font);
    dmRender::FontMapParams negative_font_map_params;
    negative_font_map_params.m_FontCollection = font_collection;
    negative_font_map_params.m_CacheWidth = 128;
    negative_font_map_params.m_CacheHeight = 256;
    negative_font_map_params.m_CacheMaxWidth = 128;
    negative_font_map_params.m_CacheMaxHeight = 256;
    negative_font_map_params.m_CacheCellWidth = 64;
    negative_font_map_params.m_CacheCellHeight = 123;
    negative_font_map_params.m_CacheCellMaxAscent = loaded_glyph_bank->m_CacheCellMaxAscent;
    negative_font_map_params.m_Alpha = 1.0f;
    negative_font_map_params.m_OutlineAlpha = 0.0f;
    negative_font_map_params.m_ShadowAlpha = 0.0f;
    negative_font_map_params.m_IsDynamic = 1;
    negative_font_map_params.m_Padding = 0;
    dmDDF::FreeMessage(loaded_glyph_bank);
    dmRender::DeleteFontMap(m_SystemFontMap);
    m_SystemFontMap = dmRender::NewFontMap(m_Context, m_GraphicsContext, negative_font_map_params);
    ASSERT_NE((dmRender::HFontMap)0, m_SystemFontMap);
    ASSERT_EQ(-8, m_SystemFontMap->m_CacheCellMaxAscent);

    glyph = new FontGlyph;
    memset(glyph, 0, sizeof(*glyph));
    glyph->m_Codepoint = '_';
    glyph->m_GlyphIndex = FontGetGlyphIndex(m_Font, '_');
    glyph->m_Ascent = -3.0f;
    glyph->m_Descent = 22.0f;
    glyph->m_Bitmap.m_Width = 53;
    glyph->m_Bitmap.m_Height = 19;
    glyph->m_Bitmap.m_Channels = 1;
    glyph->m_Bitmap.m_DataSize = 53 * 19;
    glyph->m_Bitmap.m_Data = (uint8_t*)calloc(1, glyph->m_Bitmap.m_DataSize);
    dmRender::AddGlyphByIndex(m_SystemFontMap, m_Font, glyph->m_GlyphIndex, glyph);
    ASSERT_EQ(-3, m_SystemFontMap->m_CacheCellMaxAscent);
    ASSERT_EQ(-3.0f, glyph->m_Ascent);
    ASSERT_TRUE(m_SystemFontMap->m_IsCacheSizeDirty);

    dmRender::UpdateCacheTexture(m_SystemFontMap);
    ASSERT_EQ(-3, m_SystemFontMap->m_CacheCellMaxAscent);
    ASSERT_EQ(128, m_SystemFontMap->m_CacheCellHeight);
    ASSERT_FALSE(m_SystemFontMap->m_IsCacheSizeDirty);
    const uint64_t underscore_key = dmRender::MakeGlyphIndexKey(m_Font, glyph->m_GlyphIndex);
    cached = dmRender::AddGlyphToCache(m_SystemFontMap, 1, underscore_key, glyph, 0);
    ASSERT_NE((dmRender::CacheGlyph*)0, cached);

    // A negative upload origin must be rejected before conversion to graphics coordinates.
    ASSERT_EQ((dmRender::CacheGlyph*)0, dmRender::AddGlyphToCache(m_SystemFontMap, 1, underscore_key + 1, glyph, -1));
    ASSERT_FALSE(m_SystemFontMap->m_IsCacheSizeDirty);
    // An upload may fit in the texture and still overlap the next cache row.
    ASSERT_EQ((dmRender::CacheGlyph*)0, dmRender::AddGlyphToCache(m_SystemFontMap, 1, underscore_key + 2, glyph, 120));
}

TEST_F(dmRenderTest, LightBufferTestSimple)
{
    ASSERT_EQ(8u, sizeof(dmRender::LightInstance));

    // Default params (point light, white, intensity 1, range 10, etc.)
    dmRender::LightPrototypeParams light_params;
    dmRender::HLightPrototype light_prototype = dmRender::NewLightPrototype(m_Context, light_params);
    ASSERT_NE((dmRender::HLightPrototype)0, light_prototype);

    {
        dmRender::HLightInstance light0 = dmRender::NewLightInstance(m_Context, light_prototype);
        ASSERT_NE((dmRender::HLightInstance)0, light0);

        dmVMath::Point3 p0(0.0f, 0.0f, 0.0f);
        dmVMath::Quat r0 = dmVMath::Quat::identity();
        dmRender::SetLightInstance(m_Context, light0, p0, r0, 1.0f);
        dmRender::DeleteLightInstance(m_Context, light0);
    }

    dmRender::DeleteLightPrototype(m_Context, light_prototype);
}

TEST_F(dmRenderTest, LightBufferTestAllTypes)
{
    dmRender::LightPrototypeParams params;

    params.m_Type = dmRender::LIGHT_TYPE_AMBIENT;
    params.m_Color = dmVMath::Vector4(0.25f, 0.5f, 0.75f, 1.0f);
    params.m_Intensity = 2.0f;
    dmRender::HLightPrototype proto_ambient = dmRender::NewLightPrototype(m_Context, params);
    ASSERT_NE((dmRender::HLightPrototype)0, proto_ambient);
    dmRender::HLightInstance inst_ambient = dmRender::NewLightInstance(m_Context, proto_ambient);
    ASSERT_NE((dmRender::HLightInstance)0, inst_ambient);
    dmRender::SetLightInstance(m_Context, inst_ambient, dmVMath::Point3(0, 0, 0), dmVMath::Quat::identity(), 1.0f);
    dmRender::DeleteLightInstance(m_Context, inst_ambient);
    dmRender::DeleteLightPrototype(m_Context, proto_ambient);

    params.m_Type = dmRender::LIGHT_TYPE_DIRECTIONAL;
    params.m_Color = dmVMath::Vector4(1.0f, 0.0f, 0.0f, 1.0f);
    params.m_Intensity = 2.0f;
    dmRender::HLightPrototype proto_dir = dmRender::NewLightPrototype(m_Context, params);
    ASSERT_NE((dmRender::HLightPrototype)0, proto_dir);
    dmRender::HLightInstance inst_dir = dmRender::NewLightInstance(m_Context, proto_dir);
    ASSERT_NE((dmRender::HLightInstance)0, inst_dir);
    dmRender::SetLightInstance(m_Context, inst_dir, dmVMath::Point3(0, 10, 0), dmVMath::Quat::identity(), 1.0f);
    dmRender::DeleteLightInstance(m_Context, inst_dir);
    dmRender::DeleteLightPrototype(m_Context, proto_dir);

    params.m_Type = dmRender::LIGHT_TYPE_POINT;
    params.m_Color = dmVMath::Vector4(0.0f, 1.0f, 0.0f, 1.0f);
    params.m_Range = 25.0f;
    params.m_Intensity = 0.5f;
    dmRender::HLightPrototype proto_point = dmRender::NewLightPrototype(m_Context, params);
    ASSERT_NE((dmRender::HLightPrototype)0, proto_point);
    dmRender::HLightInstance inst_point = dmRender::NewLightInstance(m_Context, proto_point);
    ASSERT_NE((dmRender::HLightInstance)0, inst_point);
    dmRender::SetLightInstance(m_Context, inst_point, dmVMath::Point3(5.0f, 0.0f, -3.0f), dmVMath::Quat::identity(), 1.0f);
    dmRender::DeleteLightInstance(m_Context, inst_point);
    dmRender::DeleteLightPrototype(m_Context, proto_point);

    params.m_Type = dmRender::LIGHT_TYPE_SPOT;
    params.m_Color = dmVMath::Vector4(0.0f, 0.0f, 1.0f, 1.0f);
    params.m_InnerConeAngle = 0.2f;
    params.m_OuterConeAngle = 0.8f;
    params.m_Range = 15.0f;
    dmRender::HLightPrototype proto_spot = dmRender::NewLightPrototype(m_Context, params);
    ASSERT_NE((dmRender::HLightPrototype)0, proto_spot);
    dmRender::HLightInstance inst_spot = dmRender::NewLightInstance(m_Context, proto_spot);
    ASSERT_NE((dmRender::HLightInstance)0, inst_spot);
    dmRender::SetLightInstance(m_Context, inst_spot, dmVMath::Point3(0, 0, 10), dmVMath::Quat::identity(), 1.0f);
    dmRender::DeleteLightInstance(m_Context, inst_spot);
    dmRender::DeleteLightPrototype(m_Context, proto_spot);
}

TEST_F(dmRenderTest, LightBufferSubmissionIsPerFrame)
{
    dmRender::LightPrototypeParams params;
    dmRender::HLightPrototype prototype = dmRender::NewLightPrototype(m_Context, params);
    dmRender::HLightInstance instance = dmRender::NewLightInstance(m_Context, prototype);
    ASSERT_NE((dmRender::HLightInstance)0, instance);

    uint16_t light_buffer_index = instance & 0xFFFF;
    dmRender::RenderContext* render_context = (dmRender::RenderContext*) m_Context;

    dmRender::BeginFrame(m_Context, 1.0f, 1.0f / 60.0f);
    dmRender::RenderListBegin(m_Context);
    dmRender::SubmitLightInstance(m_Context, instance);
    ASSERT_EQ(1, render_context->m_LightBufferSubmitted[light_buffer_index]);

    // Starting another render list in the same frame must preserve submissions.
    dmRender::RenderListBegin(m_Context);
    ASSERT_EQ(1, render_context->m_LightBufferSubmitted[light_buffer_index]);

    dmRender::BeginFrame(m_Context, 2.0f, 1.0f / 60.0f);
    ASSERT_EQ(0, render_context->m_LightBufferSubmitted[light_buffer_index]);

    dmRender::DeleteLightInstance(m_Context, instance);
    dmRender::DeleteLightPrototype(m_Context, prototype);
}

TEST_F(dmRenderTest, LightBufferTestMultipleInstances)
{
    dmRender::LightPrototypeParams params;
    params.m_Type = dmRender::LIGHT_TYPE_POINT;
    params.m_Intensity = 1.0f;
    params.m_Range = 10.0f;

    dmRender::HLightPrototype prototype = dmRender::NewLightPrototype(m_Context, params);
    ASSERT_NE((dmRender::HLightPrototype)0, prototype);

    dmRender::HLightInstance lights[4];
    for (uint32_t i = 0; i < 4; ++i)
    {
        lights[i] = dmRender::NewLightInstance(m_Context, prototype);
        ASSERT_NE((dmRender::HLightInstance)0, lights[i]);
        dmRender::SetLightInstance(m_Context, lights[i], dmVMath::Point3((float)i, (float)i * 2.0f, (float)i * -1.0f), dmVMath::Quat::identity(), 1.0f);
    }

    for (uint32_t i = 0; i < 4; ++i)
    {
        dmRender::DeleteLightInstance(m_Context, lights[i]);
    }
    dmRender::DeleteLightPrototype(m_Context, prototype);
}

TEST_F(dmRenderTest, LightBufferTestIndexReuse)
{
    dmRender::LightPrototypeParams params;
    params.m_Type = dmRender::LIGHT_TYPE_POINT;
    dmRender::HLightPrototype prototype = dmRender::NewLightPrototype(m_Context, params);
    ASSERT_NE((dmRender::HLightPrototype)0, prototype);

    dmRender::HLightInstance a = dmRender::NewLightInstance(m_Context, prototype);
    dmRender::HLightInstance b = dmRender::NewLightInstance(m_Context, prototype);
    ASSERT_NE((dmRender::HLightInstance)0, a);
    ASSERT_NE((dmRender::HLightInstance)0, b);

    dmRender::DeleteLightInstance(m_Context, a);
    dmRender::HLightInstance c = dmRender::NewLightInstance(m_Context, prototype);
    ASSERT_NE((dmRender::HLightInstance)0, c);

    dmRender::SetLightInstance(m_Context, b, dmVMath::Point3(1, 0, 0), dmVMath::Quat::identity(), 1.0f);
    dmRender::SetLightInstance(m_Context, c, dmVMath::Point3(2, 0, 0), dmVMath::Quat::identity(), 1.0f);

    dmRender::DeleteLightInstance(m_Context, b);
    dmRender::DeleteLightInstance(m_Context, c);
    dmRender::DeleteLightPrototype(m_Context, prototype);
}

TEST_F(dmRenderTest, LightBufferTestSetLightInstanceUpdates)
{
    dmRender::LightPrototypeParams params;
    params.m_Type = dmRender::LIGHT_TYPE_SPOT;
    dmRender::HLightPrototype prototype = dmRender::NewLightPrototype(m_Context, params);
    ASSERT_NE((dmRender::HLightPrototype)0, prototype);

    dmRender::HLightInstance instance = dmRender::NewLightInstance(m_Context, prototype);
    ASSERT_NE((dmRender::HLightInstance)0, instance);

    dmRender::RenderContext* render_ctx = (dmRender::RenderContext*) m_Context;
    dmRender::SetLightInstance(m_Context, instance, dmVMath::Point3(0, 0, 0), dmVMath::Quat::identity(), 1.0f);
    ASSERT_VEC4(dmVMath::Vector4(0.0f, 0.0f, -1.0f, params.m_Range), render_ctx->m_LightBufferScratch[0].m_DirectionRange);

    dmRender::SetLightInstance(m_Context, instance, dmVMath::Point3(1, 2, 3), dmVMath::Quat::identity(), 1.0f);
    // Y rotation by 90 degrees rotates the fixed local forward vector into world space.
    const float half = 3.14159265f / 4.0f;
    dmVMath::Quat rot_y(0.0f, sinf(half), 0.0f, cosf(half));
    dmRender::SetLightInstance(m_Context, instance, dmVMath::Point3(1, 2, 3), rot_y, 1.0f);
    dmVMath::Vector3 rotated_direction = dmVMath::Rotate(rot_y, dmVMath::Vector3(0.0f, 0.0f, -1.0f));
    ASSERT_VEC4(dmVMath::Vector4(rotated_direction, params.m_Range), render_ctx->m_LightBufferScratch[0].m_DirectionRange);

    dmRender::DeleteLightInstance(m_Context, instance);
    dmRender::DeleteLightPrototype(m_Context, prototype);
}

TEST(Constants, Constant)
{
    dmhash_t original_name_hash = dmHashString64("test_constant");
    dmRender::HConstant constant = dmRender::NewConstant(original_name_hash);
    ASSERT_TRUE(constant != 0);
    ASSERT_EQ(original_name_hash, dmRender::GetConstantName(constant));

    dmhash_t original_name_hash_new = dmHashString64("test_constant_new");
    dmRender::SetConstantName(constant, original_name_hash_new);
    ASSERT_EQ(original_name_hash_new, dmRender::GetConstantName(constant));

    ////////////////////////////////////////////////////////////
    dmRender::SetConstantLocation(constant, 17);
    ASSERT_EQ(17, dmRender::GetConstantLocation(constant));

    ////////////////////////////////////////////////////////////
    dmVMath::Vector4 original_values[] = {dmVMath::Vector4(1,2,3,4), dmVMath::Vector4(5,6,7,8)};

    dmRender::SetConstantValues(constant, original_values, DM_ARRAY_SIZE(original_values));
    uint32_t num_values = 0;
    dmVMath::Vector4* values = dmRender::GetConstantValues(constant, &num_values);
    ASSERT_TRUE(values != 0);
    ASSERT_EQ(DM_ARRAY_SIZE(original_values), num_values);
    ASSERT_ARRAY_EQ_LEN(original_values, values, num_values);

    ////////////////////////////////////////////////////////////
    dmRender::SetConstantType(constant, dmRenderDDF::MaterialDesc::CONSTANT_TYPE_NORMAL);
    ASSERT_EQ(dmRenderDDF::MaterialDesc::CONSTANT_TYPE_NORMAL, dmRender::GetConstantType(constant));

    ////////////////////////////////////////////////////////////
    dmRender::SetConstantType(constant, dmRenderDDF::MaterialDesc::CONSTANT_TYPE_TIME);
    ASSERT_EQ(dmRenderDDF::MaterialDesc::CONSTANT_TYPE_TIME, dmRender::GetConstantType(constant));

    ////////////////////////////////////////////////////////////
    dmRender::SetConstantType(constant, dmRenderDDF::MaterialDesc::CONSTANT_TYPE_WORLD_INVERSE);
    ASSERT_EQ(dmRenderDDF::MaterialDesc::CONSTANT_TYPE_WORLD_INVERSE, dmRender::GetConstantType(constant));

    ////////////////////////////////////////////////////////////
    dmRender::SetConstantType(constant, dmRenderDDF::MaterialDesc::CONSTANT_TYPE_VIEW_INVERSE);
    ASSERT_EQ(dmRenderDDF::MaterialDesc::CONSTANT_TYPE_VIEW_INVERSE, dmRender::GetConstantType(constant));

    ////////////////////////////////////////////////////////////
    dmRender::SetConstantType(constant, dmRenderDDF::MaterialDesc::CONSTANT_TYPE_PROJECTION_INVERSE);
    ASSERT_EQ(dmRenderDDF::MaterialDesc::CONSTANT_TYPE_PROJECTION_INVERSE, dmRender::GetConstantType(constant));

    ////////////////////////////////////////////////////////////
    dmRender::SetConstantType(constant, dmRenderDDF::MaterialDesc::CONSTANT_TYPE_VIEWPROJ_INVERSE);
    ASSERT_EQ(dmRenderDDF::MaterialDesc::CONSTANT_TYPE_VIEWPROJ_INVERSE, dmRender::GetConstantType(constant));

    ////////////////////////////////////////////////////////////
    dmRender::SetConstantType(constant, dmRenderDDF::MaterialDesc::CONSTANT_TYPE_WORLDVIEW_INVERSE);
    ASSERT_EQ(dmRenderDDF::MaterialDesc::CONSTANT_TYPE_WORLDVIEW_INVERSE, dmRender::GetConstantType(constant));

    ////////////////////////////////////////////////////////////
    dmRender::SetConstantType(constant, dmRenderDDF::MaterialDesc::CONSTANT_TYPE_WORLDVIEWPROJ_INVERSE);
    ASSERT_EQ(dmRenderDDF::MaterialDesc::CONSTANT_TYPE_WORLDVIEWPROJ_INVERSE, dmRender::GetConstantType(constant));

    ////////////////////////////////////////////////////////////
    dmRender::DeleteConstant(constant);
}

static void BuildExplicitUniformBufferShader(dmGraphics::ShaderDescBuilder& builder, uint32_t binding)
{
    builder.AddTypeMember("color", dmGraphics::ShaderDesc::SHADER_TYPE_VEC4);
    dmGraphics::ShaderDesc::ResourceMember member = {};
    member.m_Name = "pbr";
    member.m_NameHash = dmHashString64(member.m_Name);
    member.m_Type.m_UseTypeIndex = true;
    member.m_Type.m_Type.m_TypeIndex = 0;
    builder.AddTypeMemberWithMembers("PbrMaterial", &member, 1);
    builder.AddUniformBuffer("PbrMaterial", binding, 1, sizeof(Vector4));
    builder.AddTypeMember("unrelated", dmGraphics::ShaderDesc::SHADER_TYPE_VEC4);
    builder.AddUniformBuffer("Other", binding + 1, 2, sizeof(Vector4));
    builder.AddShader(dmGraphics::ShaderDesc::SHADER_TYPE_VERTEX, dmGraphics::ShaderDesc::LANGUAGE_GLSL_SM330, "", 0);
    builder.AddShader(dmGraphics::ShaderDesc::SHADER_TYPE_FRAGMENT, dmGraphics::ShaderDesc::LANGUAGE_GLSL_SM330, "", 0);
}

// Explicit blocks, including bindings after empty slots, suppress constant overrides
// and cannot leak into the next draw. Unbound blocks still accept named constants.
TEST_F(dmRenderTest, ExplicitUniformBuffersSuppressConstantsAndClearBindings)
{
    dmGraphics::ShaderDescBuilder builder;
    BuildExplicitUniformBufferShader(builder, 0);
    builder.Get()->m_Reflection.m_UniformBuffers[0].m_InstanceName = "material";
    builder.Get()->m_Reflection.m_UniformBuffers[0].m_InstanceNameHash = dmHashString64("material");
    dmGraphics::HProgram program = dmGraphics::NewProgram(m_GraphicsContext, builder.Get(), 0, 0);
    dmRender::HMaterial material = dmRender::NewMaterial(m_Context, program);
    dmhash_t tag = dmHashString64("explicit_uniform_buffer");
    dmRender::SetMaterialTags(material, 1, &tag);
    dmhash_t pbr_name = dmHashString64("material.pbr.color");
    dmhash_t other_name = dmHashString64("unrelated");
    Vector4 material_value(1.0f), component_value(2.0f), draw_value(3.0f), immutable_value(4.0f), sentinel(5.0f);
    dmRender::SetMaterialProgramConstant(material, pbr_name, &material_value, 1);
    dmRender::SetMaterialProgramConstant(material, other_name, &material_value, 1);
    dmRender::HNamedConstantBuffer component_constants = dmRender::NewNamedConstantBuffer();
    dmRender::HNamedConstantBuffer draw_constants = dmRender::NewNamedConstantBuffer();
    dmRender::SetNamedConstant(component_constants, pbr_name, &component_value, 1);
    dmRender::SetNamedConstant(component_constants, other_name, &component_value, 1);
    dmRender::SetNamedConstant(draw_constants, pbr_name, &draw_value, 1);
    dmRender::SetNamedConstant(draw_constants, other_name, &draw_value, 1);

    dmGraphics::UniformBufferBindingInfo info;
    ASSERT_TRUE(dmGraphics::GetUniformBufferBinding(program, dmHashString64("PbrMaterial"), &info));
    dmRender::UniformBufferBinding binding = { info.m_NameHash, dmGraphics::NewUniformBuffer(m_GraphicsContext, info.m_Layout, info.m_Size), info.m_Layout, info.m_Size };
    dmGraphics::SetUniformBuffer(m_GraphicsContext, binding.m_Buffer, 0, sizeof(immutable_value), &immutable_value);
    dmGraphics::HUniformLocation pbr_location = dmGraphics::FindUniformLocation(program, pbr_name);
    dmGraphics::HUniformLocation other_location = dmGraphics::FindUniformLocation(program, other_name);
    ASSERT_NE(dmGraphics::INVALID_UNIFORM_LOCATION, pbr_location);
    ASSERT_NE(dmGraphics::INVALID_UNIFORM_LOCATION, other_location);
    dmGraphics::EnableProgram(m_GraphicsContext, program);
    dmGraphics::SetConstantV4(m_GraphicsContext, &sentinel, 1, pbr_location);
    dmGraphics::DisableProgram(m_GraphicsContext);

    dmRender::RenderObject ro;
    ro.m_Material = material;
    ro.m_VertexCount = 3;
    ro.m_PrimitiveType = dmGraphics::PRIMITIVE_TRIANGLES;
    ro.m_ConstantBuffer = component_constants;
    ro.m_UniformBuffers[0] = &binding;
    dmRender::AddToRender(m_Context, &ro);
    ASSERT_EQ(dmRender::RESULT_OK, dmRender::Draw(m_Context, 0, draw_constants));

    Vector4 written;
    memcpy(&written, dmGraphics::TestGetPerDrawUniformData(m_GraphicsContext, program, pbr_location), sizeof(written));
    ASSERT_VEC4(immutable_value, written);
    memcpy(&written, dmGraphics::TestGetUniformData(program, pbr_location), sizeof(written));
    ASSERT_VEC4(sentinel, written);
    memcpy(&written, dmGraphics::TestGetPerDrawUniformData(m_GraphicsContext, program, other_location), sizeof(written));
    ASSERT_VEC4(draw_value, written);
    ASSERT_EQ((dmGraphics::HUniformBuffer) 0, dmGraphics::TestGetBoundUniformBuffer(m_GraphicsContext, 0, 0));

    // Bind both blocks with gaps in the array, including an empty first slot.
    ASSERT_TRUE(dmGraphics::GetUniformBufferBinding(program, dmHashString64("Other"), &info));
    dmRender::UniformBufferBinding other_binding = { info.m_NameHash, dmGraphics::NewUniformBuffer(m_GraphicsContext, info.m_Layout, info.m_Size), info.m_Layout, info.m_Size };
    Vector4 other_value(7.0f);
    dmGraphics::SetUniformBuffer(m_GraphicsContext, other_binding.m_Buffer, 0, sizeof(other_value), &other_value);
    ro.m_UniformBuffers[0] = 0;
    ro.m_UniformBuffers[1] = &binding;
    ro.m_UniformBuffers[dmRender::RenderObject::MAX_UNIFORM_BUFFER_COUNT - 1] = &other_binding;
    ASSERT_EQ(dmRender::RESULT_OK, dmRender::Draw(m_Context, 0, draw_constants));
    memcpy(&written, dmGraphics::TestGetPerDrawUniformData(m_GraphicsContext, program, pbr_location), sizeof(written));
    ASSERT_VEC4(immutable_value, written);
    memcpy(&written, dmGraphics::TestGetPerDrawUniformData(m_GraphicsContext, program, other_location), sizeof(written));
    ASSERT_VEC4(other_value, written);
    ASSERT_EQ((dmGraphics::HUniformBuffer) 0, dmGraphics::TestGetBoundUniformBuffer(m_GraphicsContext, 0, 0));
    ASSERT_EQ((dmGraphics::HUniformBuffer) 0, dmGraphics::TestGetBoundUniformBuffer(m_GraphicsContext, 0, 1));

    // Validation must also visit bindings after empty slots.
    other_binding.m_Layout ^= 1;
    ASSERT_FALSE(dmRender::ValidateRenderObjectUniformBuffers(material, &ro));
    other_binding.m_Layout ^= 1;
    uint32_t context_features = dmGraphics::TestGetContextFeatures(m_GraphicsContext);
    dmGraphics::TestSetContextFeatures(m_GraphicsContext, context_features & ~(1 << dmGraphics::CONTEXT_FEATURE_UNIFORM_BUFFER));
    ASSERT_FALSE(dmRender::ValidateRenderObjectUniformBuffers(material, &ro));
    dmGraphics::TestSetContextFeatures(m_GraphicsContext, context_features);

    ro.m_UniformBuffers[1] = 0;
    ro.m_UniformBuffers[dmRender::RenderObject::MAX_UNIFORM_BUFFER_COUNT - 1] = 0;
    ASSERT_EQ(dmRender::RESULT_OK, dmRender::Draw(m_Context, 0, draw_constants));
    memcpy(&written, dmGraphics::TestGetPerDrawUniformData(m_GraphicsContext, program, pbr_location), sizeof(written));
    ASSERT_VEC4(draw_value, written);

    dmRender::ClearRenderObjects(m_Context);
    dmGraphics::DeleteUniformBuffer(m_GraphicsContext, other_binding.m_Buffer);
    dmGraphics::DeleteUniformBuffer(m_GraphicsContext, binding.m_Buffer);
    dmRender::DeleteNamedConstantBuffer(draw_constants);
    dmRender::DeleteNamedConstantBuffer(component_constants);
    dmRender::DeleteMaterial(m_Context, material);
    dmGraphics::DeleteProgram(m_GraphicsContext, program);
}

// Effective materials and reloaded programs resolve their own slots; incompatible layouts never fall back to constants.
TEST_F(dmRenderTest, ExplicitUniformBuffersUseEffectiveMaterial)
{
    dmGraphics::ShaderDescBuilder original_builder, override_builder;
    BuildExplicitUniformBufferShader(original_builder, 0);
    BuildExplicitUniformBufferShader(override_builder, 3);
    dmGraphics::HProgram original_program = dmGraphics::NewProgram(m_GraphicsContext, original_builder.Get(), 0, 0);
    dmGraphics::HProgram override_program = dmGraphics::NewProgram(m_GraphicsContext, override_builder.Get(), 0, 0);
    dmRender::HMaterial original_material = dmRender::NewMaterial(m_Context, original_program);
    dmRender::HMaterial override_material = dmRender::NewMaterial(m_Context, override_program);
    dmhash_t tag = dmHashString64("explicit_uniform_buffer");
    dmRender::SetMaterialTags(original_material, 1, &tag);
    dmGraphics::UniformBufferBindingInfo info;
    ASSERT_TRUE(dmGraphics::GetUniformBufferBinding(original_program, dmHashString64("PbrMaterial"), &info));
    dmRender::UniformBufferBinding binding = { info.m_NameHash, dmGraphics::NewUniformBuffer(m_GraphicsContext, info.m_Layout, info.m_Size), info.m_Layout, info.m_Size };
    Vector4 expected(6.0f);
    dmGraphics::SetUniformBuffer(m_GraphicsContext, binding.m_Buffer, 0, sizeof(expected), &expected);

    dmRender::RenderObject ro;
    ro.m_Material = original_material;
    ro.m_VertexCount = 3;
    ro.m_PrimitiveType = dmGraphics::PRIMITIVE_TRIANGLES;
    ro.m_UniformBuffers[0] = &binding;
    m_Context->m_Material = override_material;
    dmRender::AddToRender(m_Context, &ro);
    ASSERT_EQ(dmRender::RESULT_OK, dmRender::Draw(m_Context, 0, 0));
    ASSERT_TRUE(dmRender::IsRenderObjectUniformBufferConstant(override_material, &ro, dmHashString64("pbr.color")));
    ASSERT_FALSE(dmRender::IsRenderObjectUniformBufferConstant(override_material, &ro, dmHashString64("unrelated")));
    dmGraphics::HUniformLocation pbr_location = dmGraphics::FindUniformLocation(override_program, dmHashString64("pbr.color"));
    ASSERT_NE(dmGraphics::INVALID_UNIFORM_LOCATION, pbr_location);
    Vector4 written;
    memcpy(&written, dmGraphics::TestGetPerDrawUniformData(m_GraphicsContext, override_program, pbr_location), sizeof(written));
    ASSERT_VEC4(expected, written);
    ASSERT_EQ((dmGraphics::HUniformBuffer) 0, dmGraphics::TestGetBoundUniformBuffer(m_GraphicsContext, 0, 3));

    binding.m_Layout ^= 1;
    ASSERT_FALSE(dmRender::ValidateRenderObjectUniformBuffers(override_material, &ro));
    binding.m_Layout ^= 1;
    binding.m_NameHash = dmHashString64("MissingBlock");
    ASSERT_FALSE(dmRender::ValidateRenderObjectUniformBuffers(override_material, &ro));

    dmGraphics::ShaderDescBuilder reloaded_builder;
    BuildExplicitUniformBufferShader(reloaded_builder, 6);
    ASSERT_TRUE(dmGraphics::ReloadProgram(m_GraphicsContext, override_program, reloaded_builder.Get(), 0, 0));
    binding.m_NameHash = info.m_NameHash;
    ASSERT_TRUE(dmRender::ValidateRenderObjectUniformBuffers(override_material, &ro));
    dmRender::EnableRenderObjectUniformBuffers(m_Context, override_material, &ro);
    ASSERT_EQ(binding.m_Buffer, dmGraphics::TestGetBoundUniformBuffer(m_GraphicsContext, 0, 6));
    ASSERT_EQ((dmGraphics::HUniformBuffer) 0, dmGraphics::TestGetBoundUniformBuffer(m_GraphicsContext, 0, 3));
    dmRender::DisableRenderObjectUniformBuffers(m_Context, &ro);

    m_Context->m_Material = 0;
    dmRender::ClearRenderObjects(m_Context);
    dmGraphics::DeleteUniformBuffer(m_GraphicsContext, binding.m_Buffer);
    dmRender::DeleteMaterial(m_Context, override_material);
    dmRender::DeleteMaterial(m_Context, original_material);
    dmGraphics::DeleteProgram(m_GraphicsContext, override_program);
    dmGraphics::DeleteProgram(m_GraphicsContext, original_program);
}

TEST_F(dmRenderTest, ConstantTypeTimeSetsTimeAndDt)
{
    // Build a simple shader with a single vec4 uniform "time" backed by a uniform buffer.
    dmGraphics::ShaderDescBuilder shader_desc_builder;
    shader_desc_builder.AddTypeMember("time", dmGraphics::ShaderDesc::SHADER_TYPE_VEC4);
    shader_desc_builder.AddUniformBuffer("time", 0, 0, dmGraphics::GetShaderTypeSize(dmGraphics::ShaderDesc::SHADER_TYPE_VEC4));

    const char* vertex_data   = "";
    const char* fragment_data = "";
    shader_desc_builder.AddShader(dmGraphics::ShaderDesc::SHADER_TYPE_VERTEX, dmGraphics::ShaderDesc::LANGUAGE_GLSL_SM330, vertex_data, (uint32_t) strlen(vertex_data));
    shader_desc_builder.AddShader(dmGraphics::ShaderDesc::SHADER_TYPE_FRAGMENT, dmGraphics::ShaderDesc::LANGUAGE_GLSL_SM330, fragment_data, (uint32_t) strlen(fragment_data));

    dmGraphics::ShaderDesc* shader = shader_desc_builder.Get();
    dmGraphics::HProgram program = dmGraphics::NewProgram(m_GraphicsContext, shader, 0, 0);

    dmGraphics::HUniformLocation time_uniform = dmGraphics::FindUniformLocation(program, dmHashString64("time"));
    ASSERT_NE(dmGraphics::INVALID_UNIFORM_LOCATION, time_uniform);

    // Begin the frame with time values on the render context.
    float time = 123.0f;
    float dt   = 1.0f / 60.0f;
    dmRender::BeginFrame(m_Context, time, dt);

    // Enable the program so constants can be written to its uniform buffer.
    dmGraphics::EnableProgram(m_GraphicsContext, program);

    dmVMath::Matrix4 identity = dmVMath::Matrix4::identity();
    dmRender::SetProgramConstant(m_Context,
                                 m_GraphicsContext,
                                 identity,
                                 identity,
                                 dmRenderDDF::MaterialDesc::CONSTANT_TYPE_TIME,
                                 time_uniform,
                                 0);

    // Verify that the written uniform data matches (time, dt, 0, 0).
    const float* written = (const float*)dmGraphics::TestGetUniformData(program, time_uniform);
    ASSERT_NEAR(time, written[0], EPSILON);
    ASSERT_NEAR(dt,   written[1], EPSILON);
    ASSERT_NEAR(0.0f, written[2], EPSILON);
    ASSERT_NEAR(0.0f, written[3], EPSILON);

    dmGraphics::DisableProgram(m_GraphicsContext);
    dmGraphics::DeleteProgram(m_GraphicsContext, program);
}

TEST_F(dmRenderTest, ConstantTypeInverseMatricesSetExpectedValues)
{
    dmGraphics::ShaderDescBuilder shader_desc_builder;
    shader_desc_builder.AddTypeMember("matrix", dmGraphics::ShaderDesc::SHADER_TYPE_MAT4);
    shader_desc_builder.AddUniformBuffer("matrix", 0, 0, dmGraphics::GetShaderTypeSize(dmGraphics::ShaderDesc::SHADER_TYPE_MAT4));

    const char* vertex_data   = "";
    const char* fragment_data = "";
    shader_desc_builder.AddShader(dmGraphics::ShaderDesc::SHADER_TYPE_VERTEX, dmGraphics::ShaderDesc::LANGUAGE_GLSL_SM330, vertex_data, (uint32_t) strlen(vertex_data));
    shader_desc_builder.AddShader(dmGraphics::ShaderDesc::SHADER_TYPE_FRAGMENT, dmGraphics::ShaderDesc::LANGUAGE_GLSL_SM330, fragment_data, (uint32_t) strlen(fragment_data));

    dmGraphics::ShaderDesc* shader = shader_desc_builder.Get();
    dmGraphics::HProgram program = dmGraphics::NewProgram(m_GraphicsContext, shader, 0, 0);

    dmGraphics::HUniformLocation matrix_uniform = dmGraphics::FindUniformLocation(program, dmHashString64("matrix"));
    ASSERT_NE(dmGraphics::INVALID_UNIFORM_LOCATION, matrix_uniform);

    const float* written = (const float*)dmGraphics::TestGetUniformData(program, matrix_uniform);

    dmVMath::Matrix4 world = dmVMath::Matrix4::translation(dmVMath::Vector3(2.0f, -3.0f, 4.0f)) * dmVMath::Matrix4::rotationZ(0.25f);
    dmVMath::Matrix4 view = dmVMath::Matrix4::translation(dmVMath::Vector3(-1.0f, 2.0f, -5.0f)) * dmVMath::Matrix4::rotationY(0.5f);
    dmVMath::Matrix4 projection = dmVMath::Matrix4::perspective(1.1f, 1.3f, 0.1f, 100.0f);
    dmVMath::Matrix4 texture = dmVMath::Matrix4::identity();

    dmRender::SetViewMatrix(m_Context, view);
    dmRender::SetProjectionMatrix(m_Context, projection);

    dmGraphics::EnableProgram(m_GraphicsContext, program);

    struct ConstantMatrixExpectation
    {
        dmRenderDDF::MaterialDesc::ConstantType m_Type;
        dmGraphics::ShaderDesc::Language        m_Language;
        dmVMath::Matrix4                        m_Expected;
    };

    const dmVMath::Matrix4 view_projection = projection * view;
    m_Context->m_UseAdjustedNDC = 1;
    const dmVMath::Matrix4 adjusted_projection = dmRender::GetProjectionMatrixForProgram(m_Context);
    const dmVMath::Matrix4 adjusted_view_projection = dmRender::GetViewProjectionMatrixForProgram(m_Context);
    m_Context->m_UseAdjustedNDC = 0;

    ConstantMatrixExpectation expectations[] =
    {
        { dmRenderDDF::MaterialDesc::CONSTANT_TYPE_WORLD_INVERSE, dmGraphics::ShaderDesc::LANGUAGE_GLSL_SM330, dmVMath::Inverse(world) },
        { dmRenderDDF::MaterialDesc::CONSTANT_TYPE_VIEW_INVERSE, dmGraphics::ShaderDesc::LANGUAGE_GLSL_SM330, dmVMath::Inverse(view) },
        { dmRenderDDF::MaterialDesc::CONSTANT_TYPE_PROJECTION_INVERSE, dmGraphics::ShaderDesc::LANGUAGE_GLSL_SM330, dmVMath::Inverse(projection) },
        { dmRenderDDF::MaterialDesc::CONSTANT_TYPE_VIEWPROJ_INVERSE, dmGraphics::ShaderDesc::LANGUAGE_GLSL_SM330, dmVMath::Inverse(view_projection) },
        { dmRenderDDF::MaterialDesc::CONSTANT_TYPE_WORLDVIEW_INVERSE, dmGraphics::ShaderDesc::LANGUAGE_GLSL_SM330, dmVMath::Inverse(view * world) },
        { dmRenderDDF::MaterialDesc::CONSTANT_TYPE_WORLDVIEWPROJ_INVERSE, dmGraphics::ShaderDesc::LANGUAGE_GLSL_SM330, dmVMath::Inverse(view_projection * world) },
        { dmRenderDDF::MaterialDesc::CONSTANT_TYPE_PROJECTION_INVERSE, dmGraphics::ShaderDesc::LANGUAGE_SPIRV, dmVMath::Inverse(adjusted_projection) },
        { dmRenderDDF::MaterialDesc::CONSTANT_TYPE_VIEWPROJ_INVERSE, dmGraphics::ShaderDesc::LANGUAGE_SPIRV, dmVMath::Inverse(adjusted_view_projection) },
        { dmRenderDDF::MaterialDesc::CONSTANT_TYPE_WORLDVIEWPROJ_INVERSE, dmGraphics::ShaderDesc::LANGUAGE_SPIRV, dmVMath::Inverse(adjusted_view_projection * world) },
    };

    for (uint32_t i = 0; i < DM_ARRAY_SIZE(expectations); ++i)
    {
        const ConstantMatrixExpectation& expectation = expectations[i];
        m_Context->m_UseAdjustedNDC = expectation.m_Language == dmGraphics::ShaderDesc::LANGUAGE_SPIRV;
        dmRender::SetProgramConstant(m_Context,
                                     m_GraphicsContext,
                                     world,
                                     texture,
                                     expectation.m_Type,
                                     matrix_uniform,
                                     0);
        AssertMatrixUniformData(expectation.m_Expected, written);
    }
    m_Context->m_UseAdjustedNDC = 0;

    dmGraphics::DisableProgram(m_GraphicsContext);
    dmGraphics::DeleteProgram(m_GraphicsContext, program);
}

struct IterConstantContext
{
    int m_Count;
    dmArray<dmhash_t> m_Expected;
};

static void IterateNameConstantsCallback(dmhash_t name_hash, void* _ctx)
{
    IterConstantContext* ctx = (IterConstantContext*)_ctx;
    ctx->m_Count++;

    for (uint32_t i = 0; i < ctx->m_Expected.Size(); ++i)
    {
        if (ctx->m_Expected[i] == name_hash)
        {
            ctx->m_Expected.EraseSwap(i);
            break;
        }
    }
}

TEST(Constants, NamedConstantsArray)
{
    dmHashEnableReverseHash(true);
    dmRender::HNamedConstantBuffer buffer = dmRender::NewNamedConstantBuffer();
    ASSERT_TRUE(buffer != 0);

    dmVMath::Vector4* values = 0;
    uint32_t num_values;
    bool result;

    dmVMath::Vector4 original_values[] = {
        dmVMath::Vector4(2,4,8,10),
        dmVMath::Vector4(1,3,5,7),
        dmVMath::Vector4(11,12,13,14),
    };

    dmhash_t name_hash_array = dmHashString64("test_constant_array");

    ////////////////////////////////////////////////////////////
    // Test 1: set a single value
    ////////////////////////////////////////////////////////////
    dmRender::SetNamedConstantAtIndex(buffer, name_hash_array, &original_values[0], 1, 0, dmRenderDDF::MaterialDesc::CONSTANT_TYPE_USER);
    result = dmRender::GetNamedConstant(buffer, name_hash_array, &values, &num_values);
    ASSERT_TRUE(result);
    ASSERT_EQ(num_values, 1);
    ASSERT_VEC4(original_values[0], values[0]);

    ////////////////////////////////////////////////////////////
    // Test 2: set two values
    ////////////////////////////////////////////////////////////
    dmRender::SetNamedConstantAtIndex(buffer, name_hash_array, &original_values[1], 1, 1, dmRenderDDF::MaterialDesc::CONSTANT_TYPE_USER);
    result = dmRender::GetNamedConstant(buffer, name_hash_array, &values, &num_values);
    ASSERT_TRUE(result);
    ASSERT_EQ(num_values, 2);
    ASSERT_VEC4(original_values[0], values[0]);
    ASSERT_VEC4(original_values[1], values[1]);

    ////////////////////////////////////////////////////////////
    // Test 3: set a third value at an offset
    ////////////////////////////////////////////////////////////
    dmRender::SetNamedConstantAtIndex(buffer, name_hash_array, &original_values[2], 1, 6, dmRenderDDF::MaterialDesc::CONSTANT_TYPE_USER);
    result = dmRender::GetNamedConstant(buffer, name_hash_array, &values, &num_values);
    ASSERT_TRUE(result);
    ASSERT_EQ(num_values, 7);
    ASSERT_VEC4(original_values[0], values[0]);
    ASSERT_VEC4(original_values[1], values[1]);
    ASSERT_VEC4(original_values[2], values[6]);

    ////////////////////////////////////////////////////////////
    // Test 4: add a second constant after array
    ////////////////////////////////////////////////////////////
    dmhash_t name_hash_single_value = dmHashString64("test_single_value");
    dmVMath::Vector4 test_single_value(1337,7331,3311,1133);

    dmRender::SetNamedConstant(buffer, name_hash_single_value, &test_single_value, 1);
    result = dmRender::GetNamedConstant(buffer, name_hash_single_value, &values, &num_values);
    ASSERT_TRUE(result);
    ASSERT_EQ(num_values, 1);
    ASSERT_VEC4(test_single_value, values[0]);

    ////////////////////////////////////////////////////////////
    // Test 4: resize test_constant_array to a single value, test_single_value should be the same
    ////////////////////////////////////////////////////////////
    dmRender::SetNamedConstant(buffer, name_hash_array, original_values, 1);
    result = dmRender::GetNamedConstant(buffer, name_hash_single_value, &values, &num_values);
    ASSERT_TRUE(result);
    ASSERT_EQ(num_values, 1);
    ASSERT_VEC4(test_single_value, values[0]);

    ////////////////////////////////////////////////////////////
    // Test 5: remove test_single_value constant
    ////////////////////////////////////////////////////////////
    dmRender::SetNamedConstantAtIndex(buffer, name_hash_array, &original_values[2], 1, 6, dmRenderDDF::MaterialDesc::CONSTANT_TYPE_USER);
    ASSERT_EQ(GetNamedConstantCount(buffer), 2);
    dmRender::RemoveNamedConstant(buffer, name_hash_single_value);
    ASSERT_EQ(GetNamedConstantCount(buffer), 1);

    result = dmRender::GetNamedConstant(buffer, name_hash_array, &values, &num_values);
    ASSERT_TRUE(result);
    ASSERT_EQ(num_values, 7);

    // All intermediate vectors should be 0 i.e values of index [1...6]
    dmVMath::Vector4 test_zero_vec(0,0,0,0);
    for (int i = 1; i < num_values-1; ++i)
    {
        ASSERT_VEC4(test_zero_vec, values[i]);
    }
    ASSERT_VEC4(original_values[2], values[6]);

    ////////////////////////////////////////////////////////////
    // Test: Test iteration of the names constants
    ////////////////////////////////////////////////////////////

    // Readd it to have some more data
    dmRender::SetNamedConstant(buffer, dmHashString64("Value1"), &test_single_value, 1);
    dmRender::SetNamedConstant(buffer, dmHashString64("Value2"), &test_single_value, 1);

    IterConstantContext iter_ctx;
    iter_ctx.m_Count = 0;
    iter_ctx.m_Expected.SetCapacity(3);
    iter_ctx.m_Expected.Push(name_hash_array);
    iter_ctx.m_Expected.Push(dmHashString64("Value1"));
    iter_ctx.m_Expected.Push(dmHashString64("Value2"));
    dmRender::IterateNamedConstants(buffer, IterateNameConstantsCallback, &iter_ctx);

    ASSERT_EQ(0u, iter_ctx.m_Expected.Size());
    ASSERT_EQ(3, iter_ctx.m_Count);

    dmRender::DeleteNamedConstantBuffer(buffer);
}

TEST(Constants, NamedConstants)
{
    dmHashEnableReverseHash(true);

    dmRender::HNamedConstantBuffer buffer = dmRender::NewNamedConstantBuffer();
    ASSERT_TRUE(buffer != 0);

    dmVMath::Vector4* values = 0;
    uint32_t num_values;
    bool result;

    ////////////////////////////////////////////////////////////
    dmVMath::Vector4 original_values[] = {dmVMath::Vector4(2,4,8,10), dmVMath::Vector4(1,3,5,7)};
    dmhash_t name_hash = dmHashString64("test_constant");

    dmRender::HConstant constant = dmRender::NewConstant(name_hash);
    dmRender::SetConstantValues(constant, original_values, DM_ARRAY_SIZE(original_values));

    values = dmRender::GetConstantValues(constant, &num_values);
    ASSERT_TRUE(values != 0);
    ASSERT_EQ(DM_ARRAY_SIZE(original_values), num_values);
    ASSERT_ARRAY_EQ_LEN(original_values, values, num_values);

    dmRender::SetNamedConstants(buffer, &constant, 1);

    ////////////////////////////////////////////////////////////
    result = dmRender::GetNamedConstant(buffer, name_hash, &values, &num_values);
    ASSERT_TRUE(result);
    ASSERT_TRUE(values != 0);
    ASSERT_EQ(DM_ARRAY_SIZE(original_values), num_values);
    ASSERT_ARRAY_EQ_LEN(original_values, values, num_values);

    ////////////////////////////////////////////////////////////
    dmVMath::Vector4 original_values2[] = {dmVMath::Vector4(2,4,8,10), dmVMath::Vector4(1,3,5,7)};

    dmhash_t name_hash_2 = dmHashString64("test_constant_2");
    dmRender::SetNamedConstant(buffer, name_hash_2, original_values2, DM_ARRAY_SIZE(original_values2));

    result = dmRender::GetNamedConstant(buffer, name_hash_2, &values, &num_values);
    ASSERT_TRUE(result);
    ASSERT_TRUE(values != 0);
    ASSERT_EQ(DM_ARRAY_SIZE(original_values2), num_values);
    ASSERT_ARRAY_EQ_LEN(original_values2, values, num_values);

    ////////////////////////////////////////////////////////////
    dmRender::RemoveNamedConstant(buffer, name_hash_2);

    result = dmRender::GetNamedConstant(buffer, name_hash_2, &values, &num_values);
    ASSERT_FALSE(result);

    result = dmRender::GetNamedConstant(buffer, name_hash, &values, &num_values);
    ASSERT_TRUE(result);

    ////////////////////////////////////////////////////////////
    dmRender::ClearNamedConstantBuffer(buffer);

    result = dmRender::GetNamedConstant(buffer, name_hash, &values, &num_values);
    ASSERT_FALSE(result);

    ////////////////////////////////////////////////////////////
    // Test matrix constants
    ////////////////////////////////////////////////////////////
    dmVMath::Matrix4 original_matrix_value[] = {
        dmVMath::Matrix4::identity(),
        dmVMath::Matrix4::identity()};

    original_matrix_value[0].setElem(0,0,1.0f).setElem(1,1,2.0f).setElem(2,2,3.0f).setElem(3,3,4.0f);
    original_matrix_value[1].setElem(0,0,-1.0f).setElem(1,1,-2.0f).setElem(2,2,-3.0f).setElem(3,3,-4.0f);

    dmhash_t matrix_name_hash_1 = dmHashString64("test_matrix_constant_1");

    uint32_t num_values_matrix_test = sizeof(original_matrix_value[0]) / sizeof(dmVMath::Vector4);

    ////////////////////////////////////////////////////////////
    // Set a single matrix value
    dmRender::SetNamedConstant(buffer, matrix_name_hash_1, (dmVMath::Vector4*) &original_matrix_value[0],
        num_values_matrix_test, dmRenderDDF::MaterialDesc::CONSTANT_TYPE_USER_MATRIX4);

    dmRenderDDF::MaterialDesc::ConstantType constant_type;
    result = dmRender::GetNamedConstant(buffer, matrix_name_hash_1, &values, &num_values, &constant_type);
    ASSERT_TRUE(result);
    ASSERT_TRUE(constant_type == dmRenderDDF::MaterialDesc::CONSTANT_TYPE_USER_MATRIX4);
    ASSERT_TRUE(num_values == num_values_matrix_test);
    ASSERT_ARRAY_EQ_LEN(values, (dmVMath::Vector4*) original_matrix_value, num_values);

    ////////////////////////////////////////////////////////////
    // Remove constant and add the entire array of matrices
    dmRender::RemoveNamedConstant(buffer, matrix_name_hash_1);
    dmRender::SetNamedConstant(buffer, name_hash_2, original_values2, DM_ARRAY_SIZE(original_values2));

    num_values_matrix_test *= DM_ARRAY_SIZE(original_matrix_value);
    dmRender::SetNamedConstant(buffer, matrix_name_hash_1, (dmVMath::Vector4*) original_matrix_value,
        num_values_matrix_test, dmRenderDDF::MaterialDesc::CONSTANT_TYPE_USER_MATRIX4);
    result = dmRender::GetNamedConstant(buffer, matrix_name_hash_1, &values, &num_values, &constant_type);
    ASSERT_TRUE(result);
    ASSERT_TRUE(constant_type == dmRenderDDF::MaterialDesc::CONSTANT_TYPE_USER_MATRIX4);
    ASSERT_TRUE(num_values == num_values_matrix_test);
    ASSERT_ARRAY_EQ_LEN(values, (dmVMath::Vector4*) original_matrix_value, num_values);

    ////////////////////////////////////////////////////////////
    dmRender::DeleteConstant(constant);
    dmRender::DeleteNamedConstantBuffer(buffer);
}

static bool BatchEntryTestEq(int* a, int* b)
{
    return *a == *b;
}

TEST(Render, BatchIterator)
{
    int array1[] = {1, 1, 1, 2, 2, 5, 5, 5, 5};
    dmRender::BatchIterator<int*> iterator1(DM_ARRAY_SIZE(array1), array1, BatchEntryTestEq);

    ASSERT_TRUE(iterator1.Next());
    ASSERT_EQ(3U, iterator1.Length());
    ASSERT_EQ(array1+0, iterator1.Begin());
    ASSERT_EQ(1U, *iterator1.Begin());

    ASSERT_TRUE(iterator1.Next());
    ASSERT_EQ(2U, iterator1.Length());
    ASSERT_EQ(array1+3, iterator1.Begin());
    ASSERT_EQ(2U, *iterator1.Begin());

    ASSERT_TRUE(iterator1.Next());
    ASSERT_EQ(4U, iterator1.Length());
    ASSERT_EQ(array1+5, iterator1.Begin());
    ASSERT_EQ(5U, *iterator1.Begin());

    ASSERT_FALSE(iterator1.Next());
}

static void GpuFallbackDispatch(const dmRender::RenderListDispatchParams&)
{
}

// Verifies GPU culling requires all three context capabilities and enough storage
// bindings. Unsupported devices must leave CPU visibility and batching active.
// Initialization must clear any previous frustum before batches are submitted.
TEST_F(dmRenderTest, GpuContextCapabilityFallback)
{
    dmGraphics::GraphicsContextLimits context_limits;
    dmGraphics::GetGraphicsContextLimits(m_GraphicsContext, context_limits);
    uint32_t previous_limit = context_limits.m_MaxStorageBuffersPerStage;
    uint32_t previous_features = 0;
    for (uint32_t i = 0; i < dmGraphics::MAX_CONTEXT_FEATURE_COUNT; ++i)
    {
        if (dmGraphics::IsContextFeatureSupported(m_GraphicsContext, (dmGraphics::ContextFeature)i))
        {
            previous_features |= 1u << i;
        }
    }

    const dmGraphics::ContextFeature required[] = {
        dmGraphics::CONTEXT_FEATURE_COMPUTE_SHADER,
        dmGraphics::CONTEXT_FEATURE_STORAGE_BUFFER,
        dmGraphics::CONTEXT_FEATURE_INDIRECT_DRAW
    };
    uint32_t required_mask = 0;
    for (uint32_t i = 0; i < DM_ARRAY_SIZE(required); ++i)
    {
        required_mask |= 1u << required[i];
    }

    dmGraphics::EnableState(m_GraphicsContext, dmGraphics::STATE_DEPTH_TEST);
    dmGraphics::SetDepthMask(m_GraphicsContext, true);
    dmGraphics::SetDepthFunc(m_GraphicsContext, dmGraphics::COMPARE_FUNC_LEQUAL);
    dmGraphics::DisableState(m_GraphicsContext, dmGraphics::STATE_BLEND);
    dmGraphics::DisableState(m_GraphicsContext, dmGraphics::STATE_STENCIL_TEST);

    // Disabled, missing capabilities, then below/at the binding limit.
    for (uint32_t mode = 0; mode < 7; ++mode)
    {
        uint32_t features = previous_features | required_mask;
        context_limits.m_MaxStorageBuffersPerStage = mode >= 5 ? mode - 1 : previous_limit;
        dmGraphics::TestSetContextLimits(m_GraphicsContext, context_limits);
        if (mode >= 1 && mode <= 3)
        {
            features &= ~(1u << required[mode - 1]);
        }

        if (mode == 4)
        {
            features &= ~required_mask;
        }

        dmGraphics::TestSetContextFeatures(m_GraphicsContext, features);
        dmRender::RenderContextParams params;
        if (mode == 0)
        {
            params.m_GpuDrivenInstancingEnabled = false;
        }

        dmRender::HRenderContext context = m_Context;
        context->m_GpuCullingContext.m_Frustum.m_NumPlanes = 6;
        dmRender::InitializeGpuIndirect(context, params);
        ASSERT_EQ(0, context->m_GpuCullingContext.m_Frustum.m_NumPlanes);
        bool supported = mode == 6;
        ASSERT_EQ(supported, dmRender::IsGpuIndirectSupported(context));
        ASSERT_EQ(supported, context->m_GpuCullingContext.m_Program != 0);
        uint32_t                      dispatched = 0;
        dmRender::HRenderItemDispatch dispatch = dmRender::RegisterRenderListDispatch(context, PersistentItemDispatch, 0, &dispatched);
        dmRender::Material            material;
        material.m_RenderContext = context;
        dmRender::SetMaterialTags(&material, 0, 0);
        dmRender::HRenderItem items[2];
        for (uint32_t i = 0; i < 2; ++i)
        {
            items[i] = dmRender::NewRenderItem(context, dispatch, i);
            dmRender::SetMaterial(context, items[i], &material);
            dmRender::SetOrder(context, items[i], dmRender::RENDER_ORDER_BEFORE_WORLD, 0);
            dmRender::SetBoundingOBB(context, items[i], Vector3(-0.1f), Vector3(0.1f));
            dmRender::SetRenderItemGpuDriven(context, items[i], true);
            dmRender::SetWorldTransform(context, items[i], Matrix4::translation(Vector3(i ? 100 : 0, 0, 0)));
            dmRender::Enable(context, items[i], true);
            ASSERT_EQ(supported, context->m_PersistentRenderItems[(uint32_t)items[i]].m_GpuSlot != ~0u);
        }

        dmRender::FrustumOptions options;
        options.m_Matrix = Matrix4::identity();
        options.m_NumPlanes = dmRender::FRUSTUM_PLANES_ALL;
        dmRender::RenderListBegin(context);
        dmRender::SubmitRenderListDispatch(context, dispatch);
        ASSERT_EQ(dmRender::RESULT_OK, dmRender::DrawRenderList(context, 0, 0, &options, dmRender::SORT_NONE));
        ASSERT_EQ(supported ? 2u : 1u, dispatched);
        ASSERT_EQ(supported, dmRender::IsRenderItemGpuDriven(context, items[0]));
        ASSERT_EQ(dmRender::VISIBILITY_FULL, context->m_RenderList[(uint32_t)items[0]].m_Visibility);
        ASSERT_EQ(supported ? dmRender::VISIBILITY_FULL : dmRender::VISIBILITY_NONE, context->m_RenderList[(uint32_t)items[1]].m_Visibility);
        if (!supported)
        {
            dmRender::RenderObject object;
            ASSERT_EQ(dmRender::RESULT_OK, dmRender::AddToRender(context, &object));
            ASSERT_EQ(0u, context->m_GpuCullingContext.m_RenderBatches.Capacity());
            dmRender::ClearRenderObjects(context);
            ASSERT_TRUE(context->m_GpuCullingContext.m_RenderSlots.Empty());
            ASSERT_TRUE(context->m_GpuCullingContext.m_DrawCaches.Empty());
            ASSERT_TRUE(context->m_GpuCullingContext.m_DirtyWorldSlots.Empty());
            ASSERT_TRUE(context->m_GpuCullingContext.m_DirtyBoundsSlots.Empty());
            ASSERT_EQ((dmGraphics::HStorageBuffer)0, context->m_GpuCullingContext.m_WorldBuffer);
            ASSERT_EQ((dmGraphics::HStorageBuffer)0, context->m_GpuCullingContext.m_BoundsBuffer);
        }

        for (uint32_t i = 0; i < 2; ++i)
        {
            dmRender::DeleteRenderItem(context, items[i]);
        }

        dmRender::UnregisterRenderListDispatch(context, dispatch);
        if (context->m_GpuCullingContext.m_Program)
        {
            dmGraphics::DeleteProgram(m_GraphicsContext, context->m_GpuCullingContext.m_Program);
            context->m_GpuCullingContext.m_Program = 0;
        }
    }

    dmGraphics::TestSetContextFeatures(m_GraphicsContext, previous_features);
    context_limits.m_MaxStorageBuffersPerStage = previous_limit;
    dmGraphics::TestSetContextLimits(m_GraphicsContext, context_limits);
}

// Verifies renderer-owned batches are distinct for queued objects, reuse their
// draw slots, and do not grow for empty or rejected submissions.
TEST_F(dmRenderTest, GpuBatchOwnershipAndReuse)
{
    const dmRender::InstanceTransformLayout world_layout = { sizeof(Matrix4), 0, -1, 0 };
    m_Context->m_RenderObjects.SetCapacity(3);
    dmGraphics::GraphicsContextLimits context_limits;
    dmGraphics::GetGraphicsContextLimits(m_GraphicsContext, context_limits);
    uint64_t previous_limit = context_limits.m_MaxStorageBufferRange;
    context_limits.m_MaxStorageBufferRange = 4;
    dmGraphics::TestSetContextLimits(m_GraphicsContext, context_limits);
    m_Context->m_GpuCullingContext.m_Program = (dmGraphics::HProgram)1;
    dmRender::HRenderItemDispatch dispatch = dmRender::RegisterRenderListDispatch(m_Context, GpuFallbackDispatch, 0, 0);
    dmRender::HRenderItem items[2];
    uint32_t slots[2];
    Matrix4 worlds[2] = { Matrix4::identity(), Matrix4::translation(Vector3(0.25f, 0, 0)) };
    for (uint32_t i = 0; i < 2; ++i)
    {
        items[i] = dmRender::NewRenderItem(m_Context, dispatch, 0);
        slots[i] = (uint32_t)items[i];
        dmRender::SetBoundingOBB(m_Context, items[i], Vector3(-0.1f), Vector3(0.1f));
        dmRender::SetWorldTransform(m_Context, items[i], worlds[i]);
        dmRender::SetRenderItemGpuDriven(m_Context, items[i], true);
        dmRender::Enable(m_Context, items[i], true);
    }

    dmRender::RenderObject objects[3];
    ASSERT_EQ(dmRender::RESULT_INVALID_CONTEXT, dmRender::AddToRender(0, &objects[0], slots, 1, world_layout));
    ASSERT_EQ(dmRender::RESULT_OK, dmRender::AddToRender(m_Context, &objects[0], slots, 0, world_layout));
    ASSERT_TRUE(m_Context->m_GpuCullingContext.m_Batches.Empty());
    ASSERT_EQ(dmRender::RESULT_OK, dmRender::AddToRender(m_Context, &objects[0], slots, 1, world_layout));
    dmRender::HGpuRenderBatch first = m_Context->m_GpuCullingContext.m_Batches[0];
    ASSERT_EQ((const dmRender::GpuRenderListCache*)0, first->m_ListCache);
    ASSERT_EQ(0u, first->m_ListGeneration);
    ASSERT_EQ(dmRender::RESULT_OK, dmRender::AddToRender(m_Context, &objects[1]));
    ASSERT_EQ(dmRender::RESULT_OK, dmRender::AddToRender(m_Context, &objects[2], slots + 1, 1, world_layout));
    ASSERT_EQ(2u, m_Context->m_GpuCullingContext.m_Batches.Size());
    dmRender::HGpuRenderBatch second = m_Context->m_GpuCullingContext.m_Batches[1];
    ASSERT_NE(first, second);
    ASSERT_NE(first->m_FallbackBuffer, second->m_FallbackBuffer);
    for (uint32_t i = 0; i < 2; ++i)
    {
        const char* buffer = dmGraphics::TestGetVertexBufferData(objects[i * 2].m_VertexBuffers[1]);
        ASSERT_EQ(0, memcmp(buffer, &worlds[i], sizeof(Matrix4)));
    }

    ASSERT_EQ(dmRender::RESULT_OUT_OF_RESOURCES, dmRender::AddToRender(m_Context, &objects[0], slots, 1, world_layout));
    ASSERT_EQ(2u, m_Context->m_GpuCullingContext.m_Batches.Size());
    dmRender::ClearRenderObjects(m_Context);
    ASSERT_EQ(dmRender::RESULT_OK, dmRender::AddToRender(m_Context, &objects[0], slots + 1, 1, world_layout));
    ASSERT_EQ(first, m_Context->m_GpuCullingContext.m_Batches[0]);
    ASSERT_EQ(first->m_FallbackBuffer, objects[0].m_VertexBuffers[1]);
    const char* reused = dmGraphics::TestGetVertexBufferData(objects[0].m_VertexBuffers[1]);
    ASSERT_EQ(0, memcmp(reused, &worlds[1], sizeof(Matrix4)));
    ASSERT_EQ(2u, m_Context->m_GpuCullingContext.m_Batches.Size());
    for (uint32_t i = 0; i < 2; ++i)
    {
        dmRender::DeleteRenderItem(m_Context, items[i]);
    }

    dmRender::UnregisterRenderListDispatch(m_Context, dispatch);
    context_limits.m_MaxStorageBufferRange = previous_limit;
    dmGraphics::TestSetContextLimits(m_GraphicsContext, context_limits);
    m_Context->m_GpuCullingContext.m_Program = 0;
}

// Verifies the CPU allocation fallback packs mat3 normals without overwriting
// adjacent world matrices or the next instance.
TEST_F(dmRenderTest, GpuPackedNormalFallback)
{
    dmGraphics::GraphicsContextLimits context_limits;
    dmGraphics::GetGraphicsContextLimits(m_GraphicsContext, context_limits);
    uint64_t previous_limit = context_limits.m_MaxStorageBufferRange;
    context_limits.m_MaxStorageBufferRange = 4;
    dmGraphics::TestSetContextLimits(m_GraphicsContext, context_limits);
    m_Context->m_GpuCullingContext.m_Program = (dmGraphics::HProgram)1;
    dmRender::HRenderItemDispatch dispatch = dmRender::RegisterRenderListDispatch(m_Context, GpuFallbackDispatch, 0, 0);
    dmRender::RenderListBegin(m_Context);
    ASSERT_EQ(dmRender::RESULT_OK, dmRender::DrawRenderList(m_Context, 0, 0, 0, dmRender::SORT_NONE));
    dmRender::HRenderItem items[2];
    uint32_t slots[2];
    Matrix4 worlds[2] = {
        Matrix4::rotationY(0.35f) * Matrix4::scale(Vector3(2, 3, 4)),
        Matrix4::translation(Vector3(1, 0, 0)) * Matrix4::rotationX(0.7f) * Matrix4::scale(Vector3(5, 6, 7))
    };
    Matrix4 view = Matrix4::rotationZ(0.2f);
    dmRender::SetViewMatrix(m_Context, view);
    for (uint32_t i = 0; i < 2; ++i)
    {
        items[i] = dmRender::NewRenderItem(m_Context, dispatch, 0);
        slots[i] = (uint32_t)items[i];
        dmRender::SetWorldTransform(m_Context, items[i], worlds[i]);
        dmRender::SetRenderItemGpuDriven(m_Context, items[i], true);
        dmRender::Enable(m_Context, items[i], true);
    }

    const dmRender::InstanceTransformLayout layouts[] = {
        { 100, 0, 64, 3 },
        { 100, 36, 0, 3 },
        { 36, -1, 0, 3 },
    };
    for (uint32_t index = 0; index < DM_ARRAY_SIZE(layouts); ++index)
    {
        const dmRender::InstanceTransformLayout& layout = layouts[index];
        dmRender::ClearRenderObjects(m_Context);
        dmRender::RenderObject object;
        ASSERT_EQ(dmRender::RESULT_OK, dmRender::AddToRender(m_Context, &object, slots, 2, layout));
        ASSERT_EQ(2u, object.m_InstanceCount);
        ASSERT_EQ((dmRender::HGpuRenderBatch)0, m_Context->m_GpuCullingContext.GetRenderBatch(0));
        const char* buffer = dmGraphics::TestGetVertexBufferData(object.m_VertexBuffers[1]);
        for (uint32_t i = 0; i < 2; ++i)
        {
            const char* instance = buffer + i * layout.m_Stride;
            if (layout.m_WorldOffset >= 0)
            {
                ASSERT_EQ(0, memcmp(instance + layout.m_WorldOffset, &worlds[i], sizeof(Matrix4)));
            }

            const float* normal = (const float*)(instance + layout.m_NormalOffset);
            Matrix4 expected = transpose(inverse(view * worlds[i]));
            for (uint32_t column = 0; column < 3; ++column)
            {
                for (uint32_t row = 0; row < 3; ++row)
                {
                    ASSERT_NEAR(expected.getElem(column, row), normal[column * 3 + row], EPSILON);
                }
            }
        }
    }

    for (uint32_t i = 0; i < 2; ++i)
    {
        dmRender::DeleteRenderItem(m_Context, items[i]);
    }

    dmRender::UnregisterRenderListDispatch(m_Context, dispatch);
    context_limits.m_MaxStorageBufferRange = previous_limit;
    dmGraphics::TestSetContextLimits(m_GraphicsContext, context_limits);
    m_Context->m_GpuCullingContext.m_Program = 0;
}

// Verifies every storage allocation failure retains visible instances through
// conventional drawing, preserves dirty transforms and keeps old buffers usable.
TEST_F(dmRenderTest, GpuBufferLimitFallback)
{
    const dmRender::InstanceTransformLayout matrix_layout = { 2 * sizeof(Matrix4), 0, sizeof(Matrix4), 4 };
    const dmRender::InstanceTransformLayout id_layout = { sizeof(uint32_t), -1, -1, 0 };
    dmGraphics::GraphicsContextLimits context_limits;
    dmGraphics::GetGraphicsContextLimits(m_GraphicsContext, context_limits);
    uint64_t                     previous_limit = context_limits.m_MaxStorageBufferRange;
    m_Context->m_GpuCullingContext.m_Program = (dmGraphics::HProgram)1;
    dmRender::HRenderItemDispatch dispatch = dmRender::RegisterRenderListDispatch(m_Context, GpuFallbackDispatch, 0, 0);
    dmRender::HRenderItem         items[2];
    uint32_t                      slots[2];
    Matrix4                       world = Matrix4::translation(Vector3(0.25f, 0, 0));
    for (uint32_t i = 0; i < 2; ++i)
    {
        items[i] = dmRender::NewRenderItem(m_Context, dispatch, 0);
        slots[i] = (uint32_t)items[i];
        dmRender::SetBoundingOBB(m_Context, items[i], Vector3(-0.1f), Vector3(0.1f));
        dmRender::SetWorldTransform(m_Context, items[i], i ? Matrix4::translation(Vector3(100, 0, 0)) : world);
        dmRender::SetRenderItemGpuDriven(m_Context, items[i], true);
        dmRender::Enable(m_Context, items[i], true);
    }

    dmIntersection::CreateFrustumFromMatrix(Matrix4::identity(), true, 6, m_Context->m_GpuCullingContext.m_Frustum);
    // Prime the renderer-owned slot with a small membership buffer. Growing it
    // below must retain this allocation when the backend refuses the resize.
    context_limits.m_MaxStorageBufferRange = 4;
    dmGraphics::TestSetContextLimits(m_GraphicsContext, context_limits);
    dmRender::RenderObject prime;
    ASSERT_EQ(dmRender::RESULT_OK, dmRender::AddToRender(m_Context, &prime, slots, 1, matrix_layout));
    dmRender::HGpuRenderBatch batch = m_Context->m_GpuCullingContext.m_Batches[0];
    dmGraphics::HStorageBuffer old_membership = batch->m_SlotBuffer;
    context_limits.m_MaxStorageBufferRange = previous_limit;
    dmGraphics::TestSetContextLimits(m_GraphicsContext, context_limits);
    // Fail membership, output, arguments, bounds and worlds respectively.
    const uint32_t limits[] = { 4, 32, 16, 4096, 12000 };
    for (uint32_t stage = 0; stage < DM_ARRAY_SIZE(limits); ++stage)
    {
        context_limits.m_MaxStorageBufferRange = limits[stage];
        dmGraphics::TestSetContextLimits(m_GraphicsContext, context_limits);
        for (uint32_t repeat = 0; repeat < 2; ++repeat)
        {
            dmRender::ClearRenderObjects(m_Context);
            dmRender::RenderObject object;
            const dmRender::InstanceTransformLayout& layout = stage == 2 ? id_layout : matrix_layout;
            ASSERT_EQ(dmRender::RESULT_OK, dmRender::AddToRender(m_Context, &object, slots, 2, layout));
            ASSERT_EQ(1u, m_Context->m_RenderObjects.Size());
            ASSERT_EQ(1u, object.m_InstanceCount);
            ASSERT_EQ((dmRender::HGpuRenderBatch)0, m_Context->m_GpuCullingContext.GetRenderBatch(0));
            ASSERT_EQ(batch->m_FallbackBuffer, object.m_VertexBuffers[1]);
            if (stage == 0)
            {
                ASSERT_EQ(old_membership, batch->m_SlotBuffer);
            }

            if (stage != 2)
            {
                const char* buffer = dmGraphics::TestGetVertexBufferData(object.m_VertexBuffers[1]);
                ASSERT_EQ(0, memcmp(buffer, &world, sizeof(world)));
                Matrix4 normal = dmRender::GetNormalMatrix(m_Context, world);
                ASSERT_EQ(0, memcmp(buffer + 64, &normal, sizeof(normal)));
            }
        }

        ASSERT_EQ(2u, m_Context->m_GpuCullingContext.m_DirtyWorldSlots.Size());
        context_limits.m_MaxStorageBufferRange = previous_limit;
        dmGraphics::TestSetContextLimits(m_GraphicsContext, context_limits);
    }

    // The same allocation fallback must also handle an entirely culled batch.
    context_limits.m_MaxStorageBufferRange = 4;
    dmGraphics::TestSetContextLimits(m_GraphicsContext, context_limits);
    dmRender::SetWorldTransform(m_Context, items[0], Matrix4::translation(Vector3(100, 0, 0)));
    dmGraphics::HVertexBuffer old_fallback = batch->m_FallbackBuffer;
    dmRender::RenderObject    empty_object;
    dmRender::ClearRenderObjects(m_Context);
    uint32_t cached_batches = m_Context->m_GpuCullingContext.m_Batches.Size();
    ASSERT_EQ(dmRender::RESULT_OK, dmRender::AddToRender(m_Context, &empty_object, slots, 2, matrix_layout));
    ASSERT_EQ(0u, m_Context->m_RenderObjects.Size());
    ASSERT_EQ(old_fallback, batch->m_FallbackBuffer);
    // A byte-size overflow must be rejected before any large CPU allocation.
    const dmRender::InstanceTransformLayout overflow_layout = { 0x80000000u, 0, -1, 0 };
    ASSERT_EQ(dmRender::RESULT_OUT_OF_RESOURCES, dmRender::AddToRender(m_Context, &empty_object, slots, 2, overflow_layout));
    ASSERT_EQ(cached_batches, m_Context->m_GpuCullingContext.m_Batches.Size());
    context_limits.m_MaxStorageBufferRange = previous_limit;
    dmGraphics::TestSetContextLimits(m_GraphicsContext, context_limits);
    for (uint32_t i = 0; i < 2; ++i)
    {
        dmRender::DeleteRenderItem(m_Context, items[i]);
    }

    dmRender::UnregisterRenderListDispatch(m_Context, dispatch);
    m_Context->m_GpuCullingContext.m_Program = 0;
}

// Reusing a render-item slot must not make an old or index-only handle GPU-driven.
TEST_F(dmRenderTest, GpuRenderItemHandleGeneration)
{
    m_Context->m_GpuCullingContext.m_Program = (dmGraphics::HProgram)1;
    m_Context->m_GpuCullingContext.m_DrawEnabled = 1;
    dmRender::HRenderItemDispatch dispatch = dmRender::RegisterRenderListDispatch(m_Context, GpuFallbackDispatch, 0, 0);
    dmRender::HRenderItem old_item = dmRender::NewRenderItem(m_Context, dispatch, 0);
    dmRender::SetBoundingSphere(m_Context, old_item, Point3(0, 0, 0), 0.1f);
    dmRender::SetRenderItemGpuDriven(m_Context, old_item, true);
    dmRender::Enable(m_Context, old_item, true);
    ASSERT_TRUE(dmRender::IsRenderItemGpuDriven(m_Context, old_item));

    ASSERT_TRUE(dmRender::DeleteRenderItem(m_Context, old_item));
    ASSERT_FALSE(dmRender::IsRenderItemGpuDriven(m_Context, old_item));

    dmRender::HRenderItem new_item = dmRender::NewRenderItem(m_Context, dispatch, 0);
    ASSERT_EQ((uint32_t)old_item, (uint32_t)new_item);
    dmRender::SetBoundingSphere(m_Context, new_item, Point3(0, 0, 0), 0.1f);
    dmRender::SetRenderItemGpuDriven(m_Context, new_item, true);
    dmRender::Enable(m_Context, new_item, true);
    ASSERT_TRUE(dmRender::IsRenderItemGpuDriven(m_Context, new_item));
    ASSERT_FALSE(dmRender::IsRenderItemGpuDriven(m_Context, old_item));
    ASSERT_FALSE(dmRender::IsRenderItemGpuDriven(m_Context, (dmRender::HRenderItem)(uint32_t)new_item));

    ASSERT_TRUE(dmRender::DeleteRenderItem(m_Context, new_item));
    dmRender::UnregisterRenderListDispatch(m_Context, dispatch);
    m_Context->m_GpuCullingContext.m_Program = 0;
    m_Context->m_GpuCullingContext.m_DrawEnabled = 0;
}

// Depth, stencil and blend changes must reuse the ordered GPU candidates.
TEST_F(dmRenderTest, GpuDrawStateChanges)
{
    m_Context->m_GpuCullingContext.m_Program = (dmGraphics::HProgram)1;
    dmRender::HRenderItemDispatch dispatch = dmRender::RegisterRenderListDispatch(m_Context, GpuFallbackDispatch, 0, 0);
    dmRender::Material            material;
    material.m_RenderContext = m_Context;
    dmhash_t tag = dmHashString64("model");
    dmRender::SetMaterialTags(&material, 1, &tag);
    dmRender::HRenderItem item = dmRender::NewRenderItem(m_Context, dispatch, 0);
    dmRender::SetMaterial(m_Context, item, &material);
    dmRender::SetOrder(m_Context, item, dmRender::RENDER_ORDER_BEFORE_WORLD, 0);
    dmRender::SetBoundingSphere(m_Context, item, Point3(100, 0, 0), 0.1f);
    dmRender::SetRenderItemGpuDriven(m_Context, item, true);
    dmRender::Enable(m_Context, item, true);
    dmRender::FrustumOptions options;
    options.m_Matrix = Matrix4::identity();
    options.m_NumPlanes = dmRender::FRUSTUM_PLANES_ALL;
    uint64_t generation = 0;
    for (uint32_t state = 0; state < 7; ++state)
    {
        dmGraphics::EnableState(m_GraphicsContext, dmGraphics::STATE_DEPTH_TEST);
        dmGraphics::SetDepthMask(m_GraphicsContext, true);
        dmGraphics::SetDepthFunc(m_GraphicsContext, dmGraphics::COMPARE_FUNC_LEQUAL);
        dmGraphics::DisableState(m_GraphicsContext, dmGraphics::STATE_BLEND);
        dmGraphics::DisableState(m_GraphicsContext, dmGraphics::STATE_STENCIL_TEST);
        if (state == 1)
        {
            dmGraphics::DisableState(m_GraphicsContext, dmGraphics::STATE_DEPTH_TEST);
        }

        if (state == 2)
        {
            dmGraphics::SetDepthMask(m_GraphicsContext, false);
        }

        if (state == 3)
        {
            dmGraphics::EnableState(m_GraphicsContext, dmGraphics::STATE_STENCIL_TEST);
        }

        if (state == 4)
        {
            dmGraphics::SetDepthFunc(m_GraphicsContext, dmGraphics::COMPARE_FUNC_ALWAYS);
        }

        if (state == 5)
        {
            dmGraphics::EnableState(m_GraphicsContext, dmGraphics::STATE_BLEND);
        }

        dmRender::RenderListBegin(m_Context);
        dmRender::SubmitRenderListDispatch(m_Context, dispatch);
        ASSERT_EQ(dmRender::RESULT_OK, dmRender::DrawRenderList(m_Context, 0, 0, &options, dmRender::SORT_NONE));
        ASSERT_TRUE(dmRender::IsRenderItemGpuDriven(m_Context, item));
        ASSERT_EQ(1u, m_Context->m_GpuCullingContext.m_DrawCaches.Size());
        const dmRender::GpuRenderListCache& cache = *m_Context->m_GpuCullingContext.m_DrawCaches[0];
        ASSERT_TRUE(cache.m_Prepared);
        if (state == 0)
        {
            generation = cache.m_Generation;
        }

        ASSERT_EQ(generation, cache.m_Generation);
        ASSERT_EQ(dmRender::VISIBILITY_FULL, m_Context->m_RenderList[(uint32_t)item].m_Visibility);
    }

    dmRender::DeleteRenderItem(m_Context, item);
    dmRender::UnregisterRenderListDispatch(m_Context, dispatch);
    m_Context->m_GpuCullingContext.m_Program = 0;
}

extern "C" void dmExportedSymbols();

int main(int argc, char **argv)
{
    dmExportedSymbols();
    TestMainPlatformInit();
    for (int i = 1; i < argc; ++i)
    {
        if (strcmp(argv[i], "--render-consumer-benchmark") == 0)
        {
            return RunRenderConsumerBenchmark(argc, argv);
        }
    }

    jc_test_init(&argc, argv);
    return jc_test_run_all();
}
