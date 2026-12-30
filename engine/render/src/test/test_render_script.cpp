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
#include <stdint.h>
#define JC_TEST_IMPLEMENTATION
#include <jc_test/jc_test.h>

#include <testmain/testmain.h>
#include <dmsdk/dlib/vmath.h>
#include <dmsdk/dlib/dstrings.h>

#include "render/render.h"
#include "render/render_private.h"
#include "render/render_script.h"
#include "render/font/font_renderer.h"
#include "font/font.h"
#include "font/font_glyphbank.h"
#include <platform/window.hpp>

#include <dmsdk/font/fontcollection.h>

#include "render/render_ddf.h"

#include <graphics/test_graphics_util.h>
#include <graphics/null/graphics_null_private.h>

using namespace dmVMath;

namespace
{
    // NOTE: we don't generate actual bytecode for this test-data, so
    // just pass in regular lua source instead.
    dmLuaDDF::LuaSource *LuaSourceFromStringAndFilename(const char *source, const char* filename)
    {
        static dmLuaDDF::LuaSource tmp;
        memset(&tmp, 0x00, sizeof(tmp));
        tmp.m_Script.m_Data = (uint8_t*)source;
        tmp.m_Script.m_Count = strlen(source);
        tmp.m_Bytecode.m_Data = (uint8_t*)source;
        tmp.m_Bytecode.m_Count = strlen(source);
        tmp.m_Bytecode64.m_Data = (uint8_t*)source;
        tmp.m_Bytecode64.m_Count = strlen(source);
        tmp.m_Filename = filename;
        return &tmp;
    }

    dmLuaDDF::LuaSource*LuaSourceFromString(const char* source)
    {
        return LuaSourceFromStringAndFilename(source, "render-dummy");
    }

    static const dmRender::Command* FindRecordedCommand(const dmRender::RenderFrameView& frame, dmRender::CommandType type, uint32_t occurrence)
    {
        for (uint32_t table_index = 0; table_index < frame.m_Usage.m_TableCount; ++table_index)
        {
            const dmRender::RenderFrameTable& table = frame.m_Tables[table_index];
            if (table.m_Type != dmRender::RENDER_COMMAND_TABLE_TYPE)
            {
                continue;
            }
            const dmRender::Command* commands = (const dmRender::Command*)dmRender::GetRenderFrameTableData(frame, table_index);
            for (uint32_t command_index = 0; command_index < table.m_Count; ++command_index)
            {
                if (commands[command_index].m_Type == type)
                {
                    if (occurrence == 0)
                    {
                        return &commands[command_index];
                    }
                    --occurrence;
                }
            }
        }
        return 0;
    }

    // Inspect/replay lifecycle commands through their owning frame, never the legacy
    // parser that deletes heap operands. Production discards these before update.
    static void ConsumeScriptCommands(dmRender::HRenderScriptInstance instance)
    {
        dmRender::HRenderFrameStorage frame = instance->m_ScratchFrame;
        if (!dmRender::GetRenderFrameView(frame))
        {
            ASSERT_EQ(dmRender::RENDER_FRAME_OK, dmRender::TrimRenderFrameTable(frame, instance->m_CommandTable, instance->m_CommandBuffer.Size()));
            ASSERT_EQ(dmRender::RENDER_FRAME_OK, dmRender::SealRenderFrame(frame));
        }
        instance->m_RecordingFrame = 0;
        dmRender::ConsumeRenderCommands(instance->m_RenderContext, *dmRender::GetRenderFrameView(frame));
    }

    static void ReleaseRecordedScriptReference(void*, void* resource)
    {
        ++*(uint32_t*)resource;
    }

    // A generic resource owner, independent of the resource factory and script lifetime.
    struct ScriptResourceOwner
    {
        uint32_t m_References;
    };

    // Tracks adoption and retirement while Lua verifies that capture precedes update.
    struct ScriptResourceCaptureProbe
    {
        lua_State*                   m_LuaState;
        dmRender::HRenderExecution   m_Execution;
        ScriptResourceOwner*         m_Owner;
        dmRender::RenderFrameResult  m_Result;
        uint32_t                     m_Captures;
        uint32_t                     m_Releases;
        uint32_t                     m_Rollbacks;
    };

    static void ReleaseScriptResourceOwner(void* context, void* resource)
    {
        ScriptResourceCaptureProbe* probe = (ScriptResourceCaptureProbe*)context;
        ScriptResourceOwner* owner = (ScriptResourceOwner*)resource;
        EXPECT_TRUE(dmRender::IsRenderExecutionOwner(probe->m_Execution, dmRender::EXECUTION_OWNER_GAME));
        EXPECT_EQ(probe->m_Owner, owner);
        EXPECT_GT(owner->m_References, 0u);
        --owner->m_References;
        ++probe->m_Releases;
    }

    static dmRender::RenderFrameResult CaptureScriptResourceOwner(void* context, void* resource, dmRender::HRenderFrameStorage frame)
    {
        ScriptResourceCaptureProbe* probe = (ScriptResourceCaptureProbe*)context;
        ScriptResourceOwner* owner = (ScriptResourceOwner*)resource;
        EXPECT_TRUE(dmRender::IsRenderExecutionOwner(probe->m_Execution, dmRender::EXECUTION_OWNER_GAME));
        EXPECT_EQ(probe->m_Owner, owner);
        ++probe->m_Captures;
        lua_pushinteger(probe->m_LuaState, probe->m_Captures);
        lua_setglobal(probe->m_LuaState, "resource_capture_count");
        if (probe->m_Result != dmRender::RENDER_FRAME_OK)
        {
            return probe->m_Result;
        }

        ++owner->m_References;
        dmRender::RenderFrameResult result = dmRender::AddRenderFrameReference(frame, owner, ReleaseScriptResourceOwner, probe);
        if (result != dmRender::RENDER_FRAME_OK)
        {
            // Rejected adoption remains the callback's responsibility, not frame storage's.
            ++probe->m_Rollbacks;
            ReleaseScriptResourceOwner(probe, owner);
        }

        return result;
    }

    static void SetScriptResourceCaptureProbe(dmRender::HRenderContext context, dmRender::HRenderScriptInstance instance,
                                              ScriptResourceCaptureProbe* probe, ScriptResourceOwner* owner)
    {
        memset(probe, 0, sizeof(*probe));
        probe->m_LuaState = context->m_Recording.m_RenderScriptContext.m_LuaState;
        probe->m_Execution = dmRender::GetRenderExecution(context);
        probe->m_Owner = owner;
        dmRender::SetRenderScriptInstanceResourceCapture(instance, CaptureScriptResourceOwner, probe, owner);
    }

    static uint32_t GetScriptResourceUpdateCount(lua_State* L)
    {
        lua_getglobal(L, "resource_capture_updates");
        uint32_t count = (uint32_t)lua_tointeger(L, -1);
        lua_pop(L, 1);
        return count;
    }

    static const dmRender::RenderCommandCamera* GetRecordedCamera(const dmRender::RenderFrameView& frame, uint64_t operand)
    {
        if (operand == dmRender::RENDER_COMMAND_CAMERA_INHERIT || operand == dmRender::RENDER_COMMAND_CAMERA_NONE)
        {
            return 0;
        }
        return (const dmRender::RenderCommandCamera*)dmRender::GetRenderFrameTableData(frame, (uint32_t)(operand - 1));
    }
} // namespace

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

class dmRenderScriptTest : public jc_test_base_class
{
protected:
    HWindow                     m_Window;
    dmScript::HContext          m_ScriptContext;
    dmRender::HRenderContext    m_Context;
    dmGraphics::HContext        m_GraphicsContext;
    dmRender::HFontMap          m_SystemFontMap;
    dmRender::HMaterial         m_FontMaterial;
    TestGlyphBank*              m_GlyphBank;
    HFont                       m_Font;

    dmGraphics::HProgram m_FontProgram;
    dmGraphics::HProgram m_ComputeProgram;

    dmRender::HComputeProgram m_Compute;

    void SetUp() override
    {
        SetUp(false);
    }

    void SetUp(bool disable_depth_stencil)
    {
        dmGraphics::InstallAdapter();

        WindowCreateParams win_params;
        WindowCreateParamsInitialize(&win_params);
        win_params.m_Width = 20;
        win_params.m_Height = 10;
        win_params.m_ContextAlphabits = 8;
        win_params.m_DisableDepthStencil = disable_depth_stencil;

        m_Window = dmPlatform::NewWindow();
        dmPlatform::OpenWindow(m_Window, win_params);

        dmGraphics::ContextParams graphics_context_params;
        graphics_context_params.m_Width = 20;
        graphics_context_params.m_Height = 10;
        graphics_context_params.m_Window = m_Window;
        graphics_context_params.m_DisableDepthStencil = disable_depth_stencil;

        m_GraphicsContext = dmGraphics::NewContext(graphics_context_params);

        dmScript::ContextParams script_context_params = {};
        script_context_params.m_GraphicsContext = m_GraphicsContext;
        m_ScriptContext = dmScript::NewContext(script_context_params);
        dmScript::Initialize(m_ScriptContext);

        m_GlyphBank = CreateGlyphBank(1, 1, 128);
        m_Font = FontCreateGlyphBank("test.glyph_bankc", &m_GlyphBank->m_Provider);

        HFontCollection font_collection = FontCollectionCreate();
        FontCollectionAddFont(font_collection, m_Font);

        dmRender::FontMapParams font_map_params;
        font_map_params.m_CacheWidth = 128;
        font_map_params.m_CacheHeight = 128;
        font_map_params.m_CacheCellWidth = 8;
        font_map_params.m_CacheCellHeight = 8;
        font_map_params.m_FontCollection = font_collection;

        dmRender::RenderContextParams params;
        params.m_ScriptContext = m_ScriptContext;
        params.m_MaxRenderTargets = 1;
        params.m_MaxInstances = 64;
        params.m_MaxCharacters = 32;
        params.m_MaxBatches = 128;
        m_Context = dmRender::NewRenderContext(m_GraphicsContext, params);
        m_SystemFontMap = dmRender::NewFontMap(m_Context, m_GraphicsContext, font_map_params);
        dmRender::SetSystemFontMap(m_Context, m_SystemFontMap);

        dmGraphics::ShaderDescBuilder shader_desc_builder;
        shader_desc_builder.AddShader(dmGraphics::ShaderDesc::SHADER_TYPE_VERTEX, dmGraphics::ShaderDesc::LANGUAGE_GLSL_SM330, "foo", 3);
        shader_desc_builder.AddShader(dmGraphics::ShaderDesc::SHADER_TYPE_FRAGMENT, dmGraphics::ShaderDesc::LANGUAGE_GLSL_SM330, "foo", 3);

        dmGraphics::ShaderDesc* shader_desc = shader_desc_builder.Get();
        m_FontProgram = dmGraphics::NewProgram(m_GraphicsContext, shader_desc, 0, 0);

        m_FontMaterial = dmRender::NewMaterial(m_Context, m_FontProgram);
        dmRender::SetFontMapMaterial(m_SystemFontMap, m_FontMaterial);

        const char* compute_program_src =
            "#version 430\n"
            "uniform vec4 tint;\n"
            "uniform sampler2D texture_sampler\n";

        dmGraphics::ShaderDescBuilder compute_desc_builder;
        compute_desc_builder.AddShader(dmGraphics::ShaderDesc::SHADER_TYPE_COMPUTE, dmGraphics::ShaderDesc::LANGUAGE_GLSL_SM430, compute_program_src, strlen(compute_program_src));
        m_ComputeProgram = dmGraphics::NewProgram(m_GraphicsContext, compute_desc_builder.Get(), 0, 0);
        m_Compute = dmRender::NewComputeProgram(m_Context, m_ComputeProgram);
    }

    void TearDown() override
    {
        dmGraphics::DeleteProgram(m_GraphicsContext, m_FontProgram);
        dmGraphics::DeleteProgram(m_GraphicsContext, m_ComputeProgram);
        dmRender::DeleteMaterial(m_Context, m_FontMaterial);
        dmRender::DeleteComputeProgram(m_Context, m_Compute);

        dmRender::DeleteRenderContext(m_Context, 0);
        dmRender::DeleteFontMap(m_SystemFontMap);

        FontDestroy(m_Font);
        DestroyGlyphBank(m_GlyphBank);

        dmGraphics::CloseWindow(m_GraphicsContext);
        dmGraphics::DeleteContext(m_GraphicsContext);
        dmPlatform::CloseWindow(m_Window);
        dmPlatform::DeleteWindow(m_Window);

        dmScript::Finalize(m_ScriptContext);
        dmScript::DeleteContext(m_ScriptContext);
    }
};

TEST_F(dmRenderScriptTest, TestNewDelete)
{
    dmRender::HRenderScript render_script = dmRender::NewRenderScript(m_Context, LuaSourceFromString(""));
    ASSERT_NE((void*)0, render_script);
    dmRender::DeleteRenderScript(m_Context, render_script);
}

static void TestRenderContextEventListener(void* user_data, dmRender::RenderContextEvent event)
{
    int* counters = (int*) user_data;
    counters[event == dmRender::CONTEXT_LOST ? 0 : 1]++;
}

TEST_F(dmRenderScriptTest, ContextEventListenerDispatch)
{
    // A context loss is forwarded to the native listener (the engine forwards it on to extensions)
    // right after rendering has been paused. The RESTORED counterpart is dispatched from
    // StartResourceReload once the context is safe to use again; that path needs a resource
    // factory and is exercised at the engine level.
    int counters[2] = {0, 0};
    dmRender::SetRenderContextEventListener(m_Context, TestRenderContextEventListener, counters);
    dmRender::OnContextEvent((void*) m_Context, dmRender::CONTEXT_LOST);
    ASSERT_EQ(1, counters[0]);
    ASSERT_EQ(0, counters[1]);
    ASSERT_TRUE(dmRender::IsRenderPaused(m_Context));
    dmRender::SetRenderPause(m_Context, 0u);
    dmRender::SetRenderContextEventListener(m_Context, 0, 0);
}

// Updates keep running while the context is lost, so GPU objects are created and uploaded then (a skinned
// model writes its pose texture every frame), and on WebGL they get names of the lost context. Verifies that
// the restore invalidates them again, and that the next upload makes them valid on the restored context.
// Guards against skinned models vanishing after a real WebGL context loss.
TEST_F(dmRenderScriptTest, ObjectsMadeWhileLostAreInvalidatedByRestore)
{
    dmGraphics::NullContext* null_context = (dmGraphics::NullContext*) m_GraphicsContext;

    dmGraphics::TextureCreationParams creation_params;
    creation_params.m_Width          = 2;
    creation_params.m_Height         = 2;
    creation_params.m_OriginalWidth  = 2;
    creation_params.m_OriginalHeight = 2;
    uint8_t data[4] = {};
    dmGraphics::TextureParams params;
    params.m_Data     = data;
    params.m_DataSize = sizeof(data);
    params.m_Width    = 2;
    params.m_Height   = 2;
    params.m_Format   = dmGraphics::TEXTURE_FORMAT_LUMINANCE;
    dmGraphics::HTexture uploaded = dmGraphics::NewTexture(m_GraphicsContext, creation_params);

    dmRender::OnContextEvent((void*) m_Context, dmRender::CONTEXT_LOST);
    dmGraphics::SetTexture(m_GraphicsContext, uploaded, params);
    dmGraphics::HTexture created = dmGraphics::NewTexture(m_GraphicsContext, creation_params);
    dmRender::OnContextEvent((void*) m_Context, dmRender::CONTEXT_RESTORED);

    dmGraphics::NullTexture* null_uploaded = dmGraphics::GetAssetFromContainer<dmGraphics::NullTexture>(null_context->m_BaseContext.m_AssetHandleContainer, uploaded);
    dmGraphics::NullTexture* null_created = dmGraphics::GetAssetFromContainer<dmGraphics::NullTexture>(null_context->m_BaseContext.m_AssetHandleContainer, created);
    ASSERT_NE(null_context->m_GpuGeneration, null_uploaded->m_GpuGeneration);
    ASSERT_NE(null_context->m_GpuGeneration, null_created->m_GpuGeneration);

    dmGraphics::SetTexture(m_GraphicsContext, uploaded, params);
    ASSERT_EQ(null_context->m_GpuGeneration, null_uploaded->m_GpuGeneration);

    dmRender::SetRenderPause(m_Context, 0u);
    dmGraphics::DeleteTexture(m_GraphicsContext, created);
    dmGraphics::DeleteTexture(m_GraphicsContext, uploaded);
}

// A graphics adapter can't create GPU objects while the context is lost, and creates placeholders then. Verifies
// that the render context tells the graphics context about the loss and the restore. Guards against programs
// created during a loss failing, or being created as placeholders after the restore.
TEST_F(dmRenderScriptTest, ContextEventsMarkGraphicsContextLost)
{
    ASSERT_FALSE(dmGraphics::IsContextLost(m_GraphicsContext));
    dmRender::OnContextEvent((void*) m_Context, dmRender::CONTEXT_LOST);
    ASSERT_TRUE(dmGraphics::IsContextLost(m_GraphicsContext));
    dmRender::OnContextEvent((void*) m_Context, dmRender::CONTEXT_RESTORED);
    ASSERT_FALSE(dmGraphics::IsContextLost(m_GraphicsContext));
    dmRender::SetRenderPause(m_Context, 0u);
}

// Context events detected by the graphics adapter (a lost WebGPU device) reach the same handling as
// the WebGL canvas events, and render.reload_resources() is refused until the restore. Guards against
// an adapter-side loss not pausing rendering, and against recreating resources into a lost context.
TEST_F(dmRenderScriptTest, AdapterContextEventsAreForwarded)
{
    const char* script =
        "function update(self)\n"
        "    local ok, err = pcall(render.reload_resources, function() end)\n"
        "    assert(not ok)\n"
        "    assert(string.find(err, \"CONTEXT_RESTORED\"))\n"
        "end\n";
    dmRender::HRenderScript render_script = dmRender::NewRenderScript(m_Context, LuaSourceFromString(script));
    dmRender::HRenderScriptInstance render_script_instance = dmRender::NewRenderScriptInstance(m_Context, render_script);

    int counters[2] = { 0, 0 };
    dmRender::SetRenderContextEventListener(m_Context, TestRenderContextEventListener, counters);
    dmGraphics::NullContext* null_context = (dmGraphics::NullContext*) m_GraphicsContext;

    dmRender::UpdateContextEvents(m_Context);
    ASSERT_EQ(0, counters[0]);
    ASSERT_FALSE(dmRender::IsRenderPaused(m_Context));

    null_context->m_PendingContextEvent = dmGraphics::CONTEXT_EVENT_LOST;
    dmRender::UpdateContextEvents(m_Context);
    ASSERT_EQ(1, counters[0]);
    ASSERT_TRUE(dmRender::IsRenderPaused(m_Context));
    ASSERT_FALSE(dmRender::StartResourceReload(m_Context, 0, 0));
    ASSERT_EQ(dmRender::RENDER_SCRIPT_RESULT_OK, dmRender::UpdateRenderScriptInstance(render_script_instance, 0.0f));

    dmRender::UpdateContextEvents(m_Context);
    ASSERT_EQ(1, counters[0]);

    // The native listener is told about the restore by the reload, once the context is usable
    null_context->m_PendingContextEvent = dmGraphics::CONTEXT_EVENT_RESTORED;
    dmRender::UpdateContextEvents(m_Context);
    ASSERT_EQ(0, dmAtomicLoadAcquire32(&m_Context->m_IsContextLost));
    ASSERT_EQ(0, counters[1]);
    ASSERT_TRUE(dmRender::IsRenderPaused(m_Context));

    dmRender::SetRenderPause(m_Context, 0u);
    dmRender::SetRenderContextEventListener(m_Context, 0, 0);
    dmRender::DeleteRenderScriptInstance(render_script_instance);
    dmRender::DeleteRenderScript(m_Context, render_script);
}

TEST_F(dmRenderScriptTest, TestNewDeleteInstance)
{
    dmRender::HRenderScript render_script = dmRender::NewRenderScript(m_Context, LuaSourceFromString(""));
    ASSERT_NE((void*)0, render_script);
    dmRender::DeleteRenderScript(m_Context, render_script);
}

TEST_F(dmRenderScriptTest, TestReload)
{
    const char* script_a =
        "function init(self)\n"
        "    if not self.counter then\n"
        "        self.count = 0\n"
        "    end\n"
        "    self.count = self.count + 1\n"
        "    assert(self.count == 1)\n"
        "end\n";
    const char* script_b =
        "function init(self)\n"
        "    assert(self.count == 1)\n"
        "end\n";

    dmRender::HRenderScript render_script = dmRender::NewRenderScript(m_Context, LuaSourceFromString(script_a));
    ASSERT_NE((void*)0, render_script);
    dmRender::HRenderScriptInstance render_script_instance = dmRender::NewRenderScriptInstance(m_Context, render_script);
    ASSERT_NE((void*)0, render_script_instance);
    ASSERT_EQ(dmRender::RENDER_SCRIPT_RESULT_OK, dmRender::InitRenderScriptInstance(render_script_instance));
    ASSERT_TRUE(dmRender::ReloadRenderScript(m_Context, render_script, LuaSourceFromString(script_b)));
    ASSERT_EQ(dmRender::RENDER_SCRIPT_RESULT_OK, dmRender::InitRenderScriptInstance(render_script_instance));

    dmRender::DeleteRenderScriptInstance(render_script_instance);
    dmRender::DeleteRenderScript(m_Context, render_script);
}

// https://github.com/defold/defold/issues/12218
TEST_F(dmRenderScriptTest, TestReloadPreservesInstanceReferenceAndUpdatesSourceFileName)
{
    const char* script_a =
        "function init(self)\n"
        "end\n";
    const char* script_b =
        "function update(self, dt)\n"
        "end\n";

    dmRender::HRenderScript render_script = dmRender::NewRenderScript(m_Context, LuaSourceFromStringAndFilename(script_a, "render-a"));
    ASSERT_NE((void*)0, render_script);

    int instance_reference = render_script->m_InstanceReference;
    const char* initial_source_file_name = render_script->m_SourceFileName;
    lua_State* L = m_Context->m_Recording.m_RenderScriptContext.m_LuaState;

    ASSERT_NE(LUA_NOREF, instance_reference);
    ASSERT_STREQ("render-a", initial_source_file_name);

    ASSERT_TRUE(dmRender::ReloadRenderScript(m_Context, render_script, LuaSourceFromStringAndFilename(script_b, "render-b")));

    ASSERT_EQ(instance_reference, render_script->m_InstanceReference);
    ASSERT_NE((const char*)0, render_script->m_SourceFileName);
    ASSERT_STREQ("render-b", render_script->m_SourceFileName);

    lua_rawgeti(L, LUA_REGISTRYINDEX, render_script->m_InstanceReference);
    ASSERT_TRUE(lua_isuserdata(L, -1));
    ASSERT_EQ((void*)render_script, lua_touserdata(L, -1));
    lua_pop(L, 1);

    dmRender::DeleteRenderScript(m_Context, render_script);
}

TEST_F(dmRenderScriptTest, TestSetRenderScript)
{
    const char* script_a =
        "function init(self)\n"
        "    if not self.counter then\n"
        "        self.count = 0\n"
        "    end\n"
        "    self.count = self.count + 1\n"
        "    assert(self.count == 1)\n"
        "end\n";
    const char* script_b =
        "function init(self)\n"
        "    assert(self.count == 1)\n"
        "end\n";

    dmRender::HRenderScript render_script_a = dmRender::NewRenderScript(m_Context, LuaSourceFromString(script_a));
    dmRender::HRenderScript render_script_b = dmRender::NewRenderScript(m_Context, LuaSourceFromString(script_b));
    ASSERT_NE((void*)0, render_script_a);
    ASSERT_NE((void*)0, render_script_b);
    dmRender::HRenderScriptInstance render_script_instance = dmRender::NewRenderScriptInstance(m_Context, render_script_a);
    ASSERT_NE((void*)0, render_script_instance);
    ASSERT_EQ(dmRender::RENDER_SCRIPT_RESULT_OK, dmRender::InitRenderScriptInstance(render_script_instance));
    dmRender::SetRenderScriptInstanceRenderScript(render_script_instance, render_script_b);
    ASSERT_EQ(dmRender::RENDER_SCRIPT_RESULT_OK, dmRender::InitRenderScriptInstance(render_script_instance));

    dmRender::DeleteRenderScriptInstance(render_script_instance);
    dmRender::DeleteRenderScript(m_Context, render_script_a);
    dmRender::DeleteRenderScript(m_Context, render_script_b);
}

TEST_F(dmRenderScriptTest, TestRenderScriptMaterial)
{
    const char* script = "function init(self)\n"
    "    render.enable_material(\"test_material\")\n"
    "    render.disable_material(\"test_material\")\n"
    "end\n";
    dmRender::HRenderScript render_script = dmRender::NewRenderScript(m_Context, LuaSourceFromString(script));
    dmRender::HRenderScriptInstance render_script_instance = dmRender::NewRenderScriptInstance(m_Context, render_script);

    dmRender::HMaterial material = dmRender::NewMaterial(m_Context, m_FontProgram);

    ASSERT_EQ(dmRender::RENDER_SCRIPT_RESULT_FAILED, dmRender::InitRenderScriptInstance(render_script_instance));
    dmRender::AddRenderScriptInstanceRenderResource(render_script_instance, "test_material", (uint64_t) material, dmRender::RENDER_RESOURCE_TYPE_MATERIAL);
    ASSERT_EQ(dmRender::RENDER_SCRIPT_RESULT_OK, dmRender::InitRenderScriptInstance(render_script_instance));

    dmArray<dmRender::Command>& commands = render_script_instance->m_CommandBuffer;
    ASSERT_EQ(2u, commands.Size());

    dmRender::Command* command = &commands[0];
    ASSERT_EQ(dmRender::COMMAND_TYPE_ENABLE_MATERIAL, command->m_Type);
    ASSERT_NE((void*)0, (void*)command->m_Operands[0]);

    command = &commands[1];
    ASSERT_EQ(dmRender::COMMAND_TYPE_DISABLE_MATERIAL, command->m_Type);

    dmRender::ClearRenderScriptInstanceRenderResources(render_script_instance);
    ASSERT_EQ(dmRender::RENDER_SCRIPT_RESULT_FAILED, dmRender::InitRenderScriptInstance(render_script_instance));

    ConsumeScriptCommands(render_script_instance);

    dmRender::DeleteMaterial(m_Context, material);
    dmRender::DeleteRenderScriptInstance(render_script_instance);
    dmRender::DeleteRenderScript(m_Context, render_script);
}

TEST_F(dmRenderScriptTest, TestRenderScriptMessage)
{
    const char* script =
    "function update(self)\n"
    "    assert(self.width == 1)\n"
    "    assert(self.height == 1)\n"
    "end\n"
    "\n"
    "function on_message(self, message_id, message, sender)\n"
    "    if message_id == hash(\"window_resized\") then\n"
    "        self.width = message.width\n"
    "        self.height = message.height\n"
    "    end\n"
    "    assert(sender.path == hash(\"test_path\"), \"incorrect path\")\n"
    "end\n";
    dmRender::HRenderScript render_script = dmRender::NewRenderScript(m_Context, LuaSourceFromString(script));
    dmRender::HRenderScriptInstance render_script_instance = dmRender::NewRenderScriptInstance(m_Context, render_script);

    ASSERT_EQ(dmRender::RENDER_SCRIPT_RESULT_OK, dmRender::DispatchRenderScriptInstance(render_script_instance));
    ASSERT_EQ(dmRender::RENDER_SCRIPT_RESULT_FAILED, dmRender::UpdateRenderScriptInstance(render_script_instance, 0.0f));

    dmRenderDDF::WindowResized window_resize;
    window_resize.m_Width = 1;
    window_resize.m_Height = 1;
    dmhash_t message_id = dmRenderDDF::WindowResized::m_DDFDescriptor->m_NameHash;
    uintptr_t descriptor = (uintptr_t)dmRenderDDF::WindowResized::m_DDFDescriptor;
    uint32_t data_size = sizeof(dmRenderDDF::WindowResized);
    dmMessage::URL sender;
    dmMessage::ResetURL(&sender);
    sender.m_Path = dmHashString64("test_path");
    dmMessage::URL receiver;
    dmMessage::ResetURL(&receiver);
    ASSERT_EQ(dmMessage::RESULT_OK, dmMessage::GetSocket(dmRender::RENDER_SOCKET_NAME, &receiver.m_Socket));
    ASSERT_EQ(dmMessage::RESULT_OK, dmMessage::Post(&sender, &receiver, message_id, 0, descriptor, &window_resize, data_size, 0));
    ASSERT_EQ(dmRender::RENDER_SCRIPT_RESULT_OK, dmRender::DispatchRenderScriptInstance(render_script_instance));
    ASSERT_EQ(dmRender::RENDER_SCRIPT_RESULT_OK, dmRender::UpdateRenderScriptInstance(render_script_instance, 0.0f));

    dmRender::DeleteRenderScriptInstance(render_script_instance);
    dmRender::DeleteRenderScript(m_Context, render_script);
}

// Message-handler commands must not fill the queue or grow constant snapshots while zero-size frames skip updates.
TEST_F(dmRenderScriptTest, ZeroSizeMessageCommands)
{
    const char* source =
        "function init(self)\n"
        "    self.predicate = render.predicate({ 'tile' })\n"
        "    self.constants = render.constant_buffer()\n"
        "    self.constants.color = vmath.vector4(1)\n"
        "end\n"
        "function update(self, dt)\n"
        "    assert(dt ~= 5, 'update must wait for a drawable window')\n"
        "    render.set_view(vmath.matrix4_translation(vmath.vector3(dt, 0, 0)))\n"
        "    render.set_projection(vmath.matrix4())\n"
        "end\n"
        "function on_message(self, id)\n"
        "    render.set_viewport(0, 0, 10, 10)\n"
        "    render.set_view(vmath.matrix4())\n"
        "    render.set_projection(vmath.matrix4())\n"
        "    render.draw(self.predicate, { constants = self.constants, frustum = vmath.matrix4() })\n"
        "    render.draw_debug3d({ frustum = vmath.matrix4() })\n"
        "    if id == hash('fail') then error('test callback failure') end\n"
        "end\n";
    dmRender::HRenderScript script = dmRender::NewRenderScript(m_Context, LuaSourceFromString(source));
    dmRender::HRenderScriptInstance instance = dmRender::NewRenderScriptInstance(m_Context, script);
    ASSERT_EQ(dmRender::RENDER_SCRIPT_RESULT_OK, dmRender::InitRenderScriptInstance(instance));
    ASSERT_EQ(dmRender::RENDER_SCRIPT_RESULT_OK, dmRender::UpdateRenderScriptInstance(instance, 0.0f));
    uint32_t command_capacity = instance->m_CommandCapacity;
    dmPlatform::SetWindowSize(m_Window, 0, 0);
    dmMessage::URL receiver;
    dmMessage::ResetURL(&receiver);
    ASSERT_EQ(dmMessage::RESULT_OK, dmMessage::GetSocket(dmRender::RENDER_SOCKET_NAME, &receiver.m_Socket));
    for (uint32_t frame = 0; frame <= command_capacity; ++frame)
    {
        ASSERT_EQ(dmMessage::RESULT_OK, dmMessage::Post(0, &receiver, dmHashString64("frame"), 0, 0, 0, 0, 0));
        ASSERT_EQ(dmRender::RENDER_SCRIPT_RESULT_OK, dmRender::DispatchRenderScriptInstance(instance));
        ASSERT_EQ(0u, instance->m_CommandBuffer.Size());
        ASSERT_EQ(0u, dmRender::GetRenderFrameUsage(instance->m_ScratchFrame).m_TableCount);
        ASSERT_EQ(0u, dmRender::GetRenderFrameUsage(instance->m_ScratchFrame).m_ReferenceCount);
    }

    ASSERT_EQ(dmMessage::RESULT_OK, dmMessage::Post(0, &receiver, dmHashString64("fail"), 0, 0, 0, 0, 0));
    ASSERT_EQ(dmRender::RENDER_SCRIPT_RESULT_FAILED, dmRender::DispatchRenderScriptInstance(instance));
    ASSERT_EQ(0u, instance->m_CommandBuffer.Size());
    ASSERT_EQ(0u, dmRender::GetRenderFrameUsage(instance->m_ScratchFrame).m_TableCount);
    ASSERT_EQ(0u, dmRender::GetRenderFrameUsage(instance->m_ScratchFrame).m_ReferenceCount);
    ASSERT_EQ(dmRender::RENDER_SCRIPT_RESULT_OK, dmRender::UpdateRenderScriptInstance(instance, 5.0f));
    ASSERT_EQ(0.0f, dmRender::GetViewMatrix(m_Context).getTranslation().getX());
    ASSERT_EQ((const dmRender::RenderFrameView*)0, dmRender::GetRenderFrameView(instance->m_ScratchFrame));
    dmPlatform::SetWindowSize(m_Window, 20, 10);
    ASSERT_EQ(dmRender::RENDER_SCRIPT_RESULT_OK, dmRender::UpdateRenderScriptInstance(instance, 7.0f));
    ASSERT_EQ(7.0f, dmRender::GetViewMatrix(m_Context).getTranslation().getX());
    dmRender::DeleteRenderScriptInstance(instance);
    dmRender::DeleteRenderScript(m_Context, script);
}

TEST_F(dmRenderScriptTest, TestRenderScriptUserMessage)
{
    const char* script =
    "function init(self)\n"
    "    msg.post(\"@render:\", \"test_message\", {test_value = 1})\n"
    "end\n"
    "function update(self)\n"
    "    assert(self.received)\n"
    "end\n"
    "\n"
    "function on_message(self, message_id, message, sender)\n"
    "    print(message_id)\n"
    "    if message_id == hash(\"test_message\") then\n"
    "        self.received = message.test_value == 1\n"
    "    end\n"
    "end\n";
    dmRender::HRenderScript render_script = dmRender::NewRenderScript(m_Context, LuaSourceFromString(script));
    dmRender::HRenderScriptInstance render_script_instance = dmRender::NewRenderScriptInstance(m_Context, render_script);

    ASSERT_EQ(dmRender::RENDER_SCRIPT_RESULT_OK, dmRender::DispatchRenderScriptInstance(render_script_instance));
    ASSERT_EQ(dmRender::RENDER_SCRIPT_RESULT_FAILED, dmRender::UpdateRenderScriptInstance(render_script_instance, 0.0f));

    ASSERT_EQ(dmRender::RENDER_SCRIPT_RESULT_OK, dmRender::InitRenderScriptInstance(render_script_instance));
    ASSERT_EQ(dmRender::RENDER_SCRIPT_RESULT_OK, dmRender::DispatchRenderScriptInstance(render_script_instance));
    ASSERT_EQ(dmRender::RENDER_SCRIPT_RESULT_OK, dmRender::UpdateRenderScriptInstance(render_script_instance, 0.0f));

    dmRender::DeleteRenderScriptInstance(render_script_instance);
    dmRender::DeleteRenderScript(m_Context, render_script);
}

TEST_F(dmRenderScriptTest, TestLuaState)
{
    const char* script =
    "function update(self)\n"
    "    render.enable_state(graphics.STATE_BLEND)\n"
    "    render.disable_state(graphics.STATE_BLEND)\n"
    "    render.set_blend_func(graphics.BLEND_FACTOR_ONE, graphics.BLEND_FACTOR_SRC_COLOR)\n"
    "    render.set_color_mask(true, true, true, true)\n"
    "    render.set_depth_mask(true)\n"
    "    render.set_depth_func(graphics.COMPARE_FUNC_GEQUAL)\n"
    "    render.set_stencil_mask(1)\n"
    "    render.set_stencil_func(graphics.COMPARE_FUNC_ALWAYS, 1, 2)\n"
    "    render.set_stencil_op(graphics.STENCIL_OP_REPLACE, graphics.STENCIL_OP_KEEP, graphics.STENCIL_OP_INVERT)\n"
    "    render.set_cull_face(graphics.FACE_TYPE_BACK)\n"
    "    render.set_polygon_offset(1, 2)\n"
    "end\n";
    dmRender::HRenderScript render_script = dmRender::NewRenderScript(m_Context, LuaSourceFromString(script));
    dmRender::HRenderScriptInstance render_script_instance = dmRender::NewRenderScriptInstance(m_Context, render_script);

    ASSERT_EQ(dmRender::RENDER_SCRIPT_RESULT_OK, dmRender::DispatchRenderScriptInstance(render_script_instance));
    ASSERT_EQ(dmRender::RENDER_SCRIPT_RESULT_OK, dmRender::UpdateRenderScriptInstance(render_script_instance, 0.0f));

    dmArray<dmRender::Command>& commands = render_script_instance->m_CommandBuffer;
    ASSERT_EQ(11u, commands.Size());

    dmRender::Command* command = &commands[0];
    ASSERT_EQ(dmRender::COMMAND_TYPE_ENABLE_STATE, command->m_Type);
    ASSERT_EQ(dmGraphics::STATE_BLEND, (int32_t)command->m_Operands[0]);

    command = &commands[1];
    ASSERT_EQ(dmRender::COMMAND_TYPE_DISABLE_STATE, command->m_Type);
    ASSERT_EQ(dmGraphics::STATE_BLEND, (int32_t)command->m_Operands[0]);

    command = &commands[2];
    ASSERT_EQ(dmRender::COMMAND_TYPE_SET_BLEND_FUNC, command->m_Type);
    ASSERT_EQ(dmGraphics::BLEND_FACTOR_ONE, (int32_t)command->m_Operands[0]);
    ASSERT_EQ(dmGraphics::BLEND_FACTOR_SRC_COLOR, (int32_t)command->m_Operands[1]);

    command = &commands[3];
    ASSERT_EQ(dmRender::COMMAND_TYPE_SET_COLOR_MASK, command->m_Type);
    ASSERT_EQ(1u, command->m_Operands[0]);
    ASSERT_EQ(1u, command->m_Operands[1]);
    ASSERT_EQ(1u, command->m_Operands[2]);
    ASSERT_EQ(1u, command->m_Operands[3]);

    command = &commands[4];
    ASSERT_EQ(dmRender::COMMAND_TYPE_SET_DEPTH_MASK, command->m_Type);
    ASSERT_EQ(1u, command->m_Operands[0]);

    command = &commands[5];
    ASSERT_EQ(dmRender::COMMAND_TYPE_SET_DEPTH_FUNC, command->m_Type);
    ASSERT_EQ(dmGraphics::COMPARE_FUNC_GEQUAL, (int32_t)command->m_Operands[0]);

    command = &commands[6];
    ASSERT_EQ(dmRender::COMMAND_TYPE_SET_STENCIL_MASK, command->m_Type);
    ASSERT_EQ(1u, command->m_Operands[0]);

    command = &commands[7];
    ASSERT_EQ(dmRender::COMMAND_TYPE_SET_STENCIL_FUNC, command->m_Type);
    ASSERT_EQ(dmGraphics::COMPARE_FUNC_ALWAYS, (int32_t)command->m_Operands[0]);
    ASSERT_EQ(1, (int32_t)command->m_Operands[1]);
    ASSERT_EQ(2, (int32_t)command->m_Operands[2]);

    command = &commands[8];
    ASSERT_EQ(dmRender::COMMAND_TYPE_SET_STENCIL_OP, command->m_Type);
    ASSERT_EQ(dmGraphics::STENCIL_OP_REPLACE, (int32_t)command->m_Operands[0]);
    ASSERT_EQ(dmGraphics::STENCIL_OP_KEEP, (int32_t)command->m_Operands[1]);
    ASSERT_EQ(dmGraphics::STENCIL_OP_INVERT, (int32_t)command->m_Operands[2]);

    command = &commands[9];
    ASSERT_EQ(dmRender::COMMAND_TYPE_SET_CULL_FACE, command->m_Type);
    ASSERT_EQ(dmGraphics::FACE_TYPE_BACK, (int32_t)command->m_Operands[0]);

    command = &commands[10];
    ASSERT_EQ(dmRender::COMMAND_TYPE_SET_POLYGON_OFFSET, command->m_Type);
    ASSERT_EQ(1u, command->m_Operands[0]);
    ASSERT_EQ(2u, command->m_Operands[1]);

    ConsumeScriptCommands(render_script_instance);

    dmRender::DeleteRenderScriptInstance(render_script_instance);
    dmRender::DeleteRenderScript(m_Context, render_script);
}

TEST_F(dmRenderScriptTest, TestSetBlendFuncSeparate)
{
    const char* script =
    "function update(self)\n"
    "    render.set_blend_func_separate(graphics.BLEND_FACTOR_SRC_ALPHA,\n"
    "                                   graphics.BLEND_FACTOR_ONE_MINUS_SRC_ALPHA,\n"
    "                                   graphics.BLEND_FACTOR_ONE,\n"
    "                                   graphics.BLEND_FACTOR_ZERO)\n"
    "end\n";
    dmRender::HRenderScript render_script = dmRender::NewRenderScript(m_Context, LuaSourceFromString(script));
    dmRender::HRenderScriptInstance render_script_instance = dmRender::NewRenderScriptInstance(m_Context, render_script);

    ASSERT_EQ(dmRender::RENDER_SCRIPT_RESULT_OK, dmRender::DispatchRenderScriptInstance(render_script_instance));
    ASSERT_EQ(dmRender::RENDER_SCRIPT_RESULT_OK, dmRender::UpdateRenderScriptInstance(render_script_instance, 0.0f));

    dmArray<dmRender::Command>& commands = render_script_instance->m_CommandBuffer;
    ASSERT_EQ(1u, commands.Size());

    dmRender::Command* command = &commands[0];
    ASSERT_EQ(dmRender::COMMAND_TYPE_SET_BLEND_FUNC_SEPARATE, command->m_Type);
    ASSERT_EQ(dmGraphics::BLEND_FACTOR_SRC_ALPHA,              (int32_t)command->m_Operands[0]);
    ASSERT_EQ(dmGraphics::BLEND_FACTOR_ONE_MINUS_SRC_ALPHA,    (int32_t)command->m_Operands[1]);
    ASSERT_EQ(dmGraphics::BLEND_FACTOR_ONE,                    (int32_t)command->m_Operands[2]);
    ASSERT_EQ(dmGraphics::BLEND_FACTOR_ZERO,                   (int32_t)command->m_Operands[3]);

    ConsumeScriptCommands(render_script_instance);

    dmRender::DeleteRenderScriptInstance(render_script_instance);
    dmRender::DeleteRenderScript(m_Context, render_script);
}

TEST_F(dmRenderScriptTest, TestSetBlendEquationSeparate)
{
    const char* script =
    "function update(self)\n"
    "    render.set_blend_equation_separate(graphics.BLEND_EQUATION_ADD,\n"
    "                                       graphics.BLEND_EQUATION_REVERSE_SUBTRACT)\n"
    "end\n";
    dmRender::HRenderScript render_script = dmRender::NewRenderScript(m_Context, LuaSourceFromString(script));
    dmRender::HRenderScriptInstance render_script_instance = dmRender::NewRenderScriptInstance(m_Context, render_script);

    ASSERT_EQ(dmRender::RENDER_SCRIPT_RESULT_OK, dmRender::DispatchRenderScriptInstance(render_script_instance));
    ASSERT_EQ(dmRender::RENDER_SCRIPT_RESULT_OK, dmRender::UpdateRenderScriptInstance(render_script_instance, 0.0f));

    dmArray<dmRender::Command>& commands = render_script_instance->m_CommandBuffer;
    ASSERT_EQ(1u, commands.Size());

    dmRender::Command* command = &commands[0];
    ASSERT_EQ(dmRender::COMMAND_TYPE_SET_BLEND_EQUATION_SEPARATE, command->m_Type);
    ASSERT_EQ(dmGraphics::BLEND_EQUATION_ADD,              (int32_t)command->m_Operands[0]);
    ASSERT_EQ(dmGraphics::BLEND_EQUATION_REVERSE_SUBTRACT, (int32_t)command->m_Operands[1]);

    ConsumeScriptCommands(render_script_instance);

    dmRender::DeleteRenderScriptInstance(render_script_instance);
    dmRender::DeleteRenderScript(m_Context, render_script);
}

TEST_F(dmRenderScriptTest, TestSetBlendFuncAndEquationSeparate)
{
    const char* script =
    "function update(self)\n"
    "    render.set_blend_func_separate(graphics.BLEND_FACTOR_ZERO,\n"
    "                                   graphics.BLEND_FACTOR_ONE,\n"
    "                                   graphics.BLEND_FACTOR_ONE,\n"
    "                                   graphics.BLEND_FACTOR_ONE)\n"
    "    render.set_blend_equation_separate(graphics.BLEND_EQUATION_SUBTRACT,\n"
    "                                       graphics.BLEND_EQUATION_ADD)\n"
    "end\n";
    dmRender::HRenderScript render_script = dmRender::NewRenderScript(m_Context, LuaSourceFromString(script));
    dmRender::HRenderScriptInstance render_script_instance = dmRender::NewRenderScriptInstance(m_Context, render_script);

    ASSERT_EQ(dmRender::RENDER_SCRIPT_RESULT_OK, dmRender::DispatchRenderScriptInstance(render_script_instance));
    ASSERT_EQ(dmRender::RENDER_SCRIPT_RESULT_OK, dmRender::UpdateRenderScriptInstance(render_script_instance, 0.0f));

    dmArray<dmRender::Command>& commands = render_script_instance->m_CommandBuffer;
    ASSERT_EQ(2u, commands.Size());

    dmRender::Command* cmd_func = &commands[0];
    ASSERT_EQ(dmRender::COMMAND_TYPE_SET_BLEND_FUNC_SEPARATE, cmd_func->m_Type);
    ASSERT_EQ(dmGraphics::BLEND_FACTOR_ZERO, (int32_t)cmd_func->m_Operands[0]);
    ASSERT_EQ(dmGraphics::BLEND_FACTOR_ONE,  (int32_t)cmd_func->m_Operands[1]);
    ASSERT_EQ(dmGraphics::BLEND_FACTOR_ONE,  (int32_t)cmd_func->m_Operands[2]);
    ASSERT_EQ(dmGraphics::BLEND_FACTOR_ONE,  (int32_t)cmd_func->m_Operands[3]);

    dmRender::Command* cmd_eq = &commands[1];
    ASSERT_EQ(dmRender::COMMAND_TYPE_SET_BLEND_EQUATION_SEPARATE, cmd_eq->m_Type);
    ASSERT_EQ(dmGraphics::BLEND_EQUATION_SUBTRACT, (int32_t)cmd_eq->m_Operands[0]);
    ASSERT_EQ(dmGraphics::BLEND_EQUATION_ADD,      (int32_t)cmd_eq->m_Operands[1]);

    ConsumeScriptCommands(render_script_instance);

    dmRender::DeleteRenderScriptInstance(render_script_instance);
    dmRender::DeleteRenderScript(m_Context, render_script);
}

TEST_F(dmRenderScriptTest, TestLuaRenderTargetTooLarge)
{
    const char* script =
    "function init(self)\n"
    "    local params_color = {\n"
    "        format = graphics.TEXTURE_FORMAT_RGBA,\n"
    "        width = 1000000000,\n"
    "        height = 2,\n"
    "        min_filter = graphics.TEXTURE_FILTER_NEAREST,\n"
    "        mag_filter = graphics.TEXTURE_FILTER_LINEAR,\n"
    "        u_wrap = graphics.TEXTURE_WRAP_REPEAT,\n"
    "        v_wrap = graphics.TEXTURE_WRAP_MIRRORED_REPEAT\n"
    "    }\n"
    "    self.rt = render.render_target({[graphics.BUFFER_TYPE_COLOR0_BIT] = params_color})\n"
    "end\n";

    dmRender::HRenderScript render_script = dmRender::NewRenderScript(m_Context, LuaSourceFromString(script));
    dmRender::HRenderScriptInstance render_script_instance = dmRender::NewRenderScriptInstance(m_Context, render_script);
    ASSERT_EQ(dmRender::RENDER_SCRIPT_RESULT_FAILED, dmRender::InitRenderScriptInstance(render_script_instance));
    dmRender::DeleteRenderScriptInstance(render_script_instance);
    dmRender::DeleteRenderScript(m_Context, render_script);
}

TEST_F(dmRenderScriptTest, TestLuaRenderTargetNonPositiveSize)
{
    const char* script_template =
    "function init(self)\n"
    "    local params_color = {\n"
    "        format = graphics.TEXTURE_FORMAT_RGBA,\n"
    "        width = %s,\n"
    "        height = 2,\n"
    "        min_filter = graphics.TEXTURE_FILTER_NEAREST,\n"
    "        mag_filter = graphics.TEXTURE_FILTER_LINEAR,\n"
    "        u_wrap = graphics.TEXTURE_WRAP_REPEAT,\n"
    "        v_wrap = graphics.TEXTURE_WRAP_MIRRORED_REPEAT\n"
    "    }\n"
    "    self.rt = render.render_target({[graphics.BUFFER_TYPE_COLOR0_BIT] = params_color})\n"
    "end\n";

    const char* invalid_widths[] = { "0", "-1" };
    for (uint32_t i = 0; i < DM_ARRAY_SIZE(invalid_widths); ++i)
    {
        char script[1024];
        dmSnPrintf(script, sizeof(script), script_template, invalid_widths[i]);

        dmRender::HRenderScript render_script = dmRender::NewRenderScript(m_Context, LuaSourceFromString(script));
        dmRender::HRenderScriptInstance render_script_instance = dmRender::NewRenderScriptInstance(m_Context, render_script);
        ASSERT_EQ(dmRender::RENDER_SCRIPT_RESULT_FAILED, dmRender::InitRenderScriptInstance(render_script_instance));
        dmRender::DeleteRenderScriptInstance(render_script_instance);
        dmRender::DeleteRenderScript(m_Context, render_script);
    }
}

TEST_F(dmRenderScriptTest, TestLuaRenderTargetSetSizeInvalid)
{
    const char* script_template =
    "function update(self)\n"
    "    local params_color = {\n"
    "        format = graphics.TEXTURE_FORMAT_RGBA,\n"
    "        width = 1,\n"
    "        height = 2,\n"
    "        min_filter = graphics.TEXTURE_FILTER_NEAREST,\n"
    "        mag_filter = graphics.TEXTURE_FILTER_LINEAR,\n"
    "        u_wrap = graphics.TEXTURE_WRAP_REPEAT,\n"
    "        v_wrap = graphics.TEXTURE_WRAP_MIRRORED_REPEAT\n"
    "    }\n"
    "    self.rt = render.render_target({[graphics.BUFFER_TYPE_COLOR0_BIT] = params_color})\n"
    "    local ok, err = pcall(render.set_render_target_size, self.rt, %s, 4)\n"
    "    render.delete_render_target(self.rt)\n"
    "    self.rt = nil\n"
    "    assert(not ok, \"expected render.set_render_target_size to fail\")\n"
    "    error(err, 0)\n"
    "end\n";

    const char* invalid_widths[] = { "0", "-1", "1000000000" };
    for (uint32_t i = 0; i < DM_ARRAY_SIZE(invalid_widths); ++i)
    {
        char script[1024];
        dmSnPrintf(script, sizeof(script), script_template, invalid_widths[i]);

        dmRender::HRenderScript render_script = dmRender::NewRenderScript(m_Context, LuaSourceFromString(script));
        dmRender::HRenderScriptInstance render_script_instance = dmRender::NewRenderScriptInstance(m_Context, render_script);
        ASSERT_EQ(dmRender::RENDER_SCRIPT_RESULT_OK, dmRender::DispatchRenderScriptInstance(render_script_instance));
        ASSERT_EQ(dmRender::RENDER_SCRIPT_RESULT_FAILED, dmRender::UpdateRenderScriptInstance(render_script_instance, 0.0f));
        dmRender::DeleteRenderScriptInstance(render_script_instance);
        dmRender::DeleteRenderScript(m_Context, render_script);
    }
}

TEST_F(dmRenderScriptTest, TestLuaRenderTarget)
{
    const char* script =
    "function update(self)\n"
    "    local params_color = {\n"
    "        format = graphics.TEXTURE_FORMAT_RGBA,\n"
    "        width = 1,\n"
    "        height = 2,\n"
    "        min_filter = graphics.TEXTURE_FILTER_NEAREST,\n"
    "        mag_filter = graphics.TEXTURE_FILTER_LINEAR,\n"
    "        u_wrap = graphics.TEXTURE_WRAP_REPEAT,\n"
    "        v_wrap = graphics.TEXTURE_WRAP_MIRRORED_REPEAT\n"
    "    }\n"
    "    local params_depth = {\n"
    "        format = graphics.TEXTURE_FORMAT_DEPTH,\n"
    "        width = 1,\n"
    "        height = 2,\n"
    "        min_filter = graphics.TEXTURE_FILTER_NEAREST,\n"
    "        mag_filter = graphics.TEXTURE_FILTER_LINEAR,\n"
    "        u_wrap = graphics.TEXTURE_WRAP_REPEAT,\n"
    "        v_wrap = graphics.TEXTURE_WRAP_MIRRORED_REPEAT\n"
    "    }\n"
    "    local params_stencil = {\n"
    "        format = graphics.TEXTURE_FORMAT_STENCIL,\n"
    "        width = 1,\n"
    "        height = 2,\n"
    "        min_filter = graphics.TEXTURE_FILTER_NEAREST,\n"
    "        mag_filter = graphics.TEXTURE_FILTER_LINEAR,\n"
    "        u_wrap = graphics.TEXTURE_WRAP_REPEAT,\n"
    "        v_wrap = graphics.TEXTURE_WRAP_MIRRORED_REPEAT\n"
    "    }\n"
    "    self.rt = render.render_target({[graphics.BUFFER_TYPE_COLOR0_BIT] = params_color, [graphics.BUFFER_TYPE_DEPTH_BIT] = params_depth, [graphics.BUFFER_TYPE_STENCIL_BIT] = params_stencil})\n"
    "    render.set_render_target(self.rt, {transient = {graphics.BUFFER_TYPE_DEPTH_BIT, graphics.BUFFER_TYPE_STENCIL_BIT}})\n"
    "    render.set_render_target(self.rt)\n"
    "    render.set_render_target_size(self.rt, 3, 4)\n"
            " local rt_w = render.get_render_target_width(self.rt, graphics.BUFFER_TYPE_COLOR0_BIT)\n"
            " assert(rt_w == 3)\n"
            " local rt_h = render.get_render_target_height(self.rt, graphics.BUFFER_TYPE_COLOR0_BIT)\n"
            " assert(rt_h == 4)\n"
            " local rt_w = render.get_render_target_width(self.rt, graphics.BUFFER_TYPE_DEPTH_BIT)\n"
            " assert(rt_w == 3)\n"
            " local rt_h = render.get_render_target_height(self.rt, graphics.BUFFER_TYPE_DEPTH_BIT)\n"
            " assert(rt_h == 4)\n"
            " local rt_w = render.get_render_target_width(self.rt, graphics.BUFFER_TYPE_DEPTH_BIT)\n"
            " assert(rt_w == 3)\n"
            " local rt_h = render.get_render_target_height(self.rt, graphics.BUFFER_TYPE_DEPTH_BIT)\n"
            " assert(rt_h == 4)\n"
    "    render.set_render_target(nil, {transient = {graphics.BUFFER_TYPE_COLOR0_BIT}})\n"
    "    render.delete_render_target(self.rt)\n"
    "    render.set_render_target(nil, {transient = {}})\n"
    "    render.set_render_target(nil, {})\n"
    "    render.set_render_target()\n"
    "    render.set_render_target(render.RENDER_TARGET_DEFAULT)\n"
    "end\n";
    dmRender::HRenderScript render_script = dmRender::NewRenderScript(m_Context, LuaSourceFromString(script));
    dmRender::HRenderScriptInstance render_script_instance = dmRender::NewRenderScriptInstance(m_Context, render_script);

    ASSERT_EQ(dmRender::RENDER_SCRIPT_RESULT_OK, dmRender::DispatchRenderScriptInstance(render_script_instance));
    ASSERT_EQ(dmRender::RENDER_SCRIPT_RESULT_OK, dmRender::UpdateRenderScriptInstance(render_script_instance, 0.0f));

    dmArray<dmRender::Command>& commands = render_script_instance->m_CommandBuffer;
    ASSERT_EQ(7u, commands.Size());

    dmRender::Command* command = &commands[0];
    ASSERT_EQ(dmRender::COMMAND_TYPE_SET_RENDER_TARGET, command->m_Type);
    ASSERT_NE((void*)0, (void*)command->m_Operands[0]);
    ASSERT_EQ(dmGraphics::BUFFER_TYPE_DEPTH_BIT | dmGraphics::BUFFER_TYPE_STENCIL_BIT, (uint32_t)command->m_Operands[1]);

    command = &commands[1];
    ASSERT_EQ(dmRender::COMMAND_TYPE_SET_RENDER_TARGET, command->m_Type);
    ASSERT_NE((void*)0, (void*)command->m_Operands[0]);
    ASSERT_EQ(0, (uint32_t)command->m_Operands[1]);

    command = &commands[2];
    ASSERT_EQ(dmRender::COMMAND_TYPE_SET_RENDER_TARGET, command->m_Type);
    ASSERT_EQ((void*)0, (void*)command->m_Operands[0]);
    ASSERT_EQ(dmGraphics::BUFFER_TYPE_COLOR0_BIT, (uint32_t)command->m_Operands[1]);

    for(uint32_t i = 3; i < 7; ++i)
    {
        command = &commands[i];
        ASSERT_EQ(dmRender::COMMAND_TYPE_SET_RENDER_TARGET, command->m_Type);
        ASSERT_EQ((void*)0, (void*)command->m_Operands[0]);
        ASSERT_EQ(0, (uint32_t)command->m_Operands[1]);
    }

    ConsumeScriptCommands(render_script_instance);
    dmRender::DeleteRenderScriptInstance(render_script_instance);
    dmRender::DeleteRenderScript(m_Context, render_script);
}

// Preserve every Lua-created color attachment between passes, matching OpenGL (#13603).
TEST_F(dmRenderScriptTest, TestLuaRenderTargetPreservesColorAttachments)
{
    const char* script =
        "function update(self)\n"
        "    local color = { format = graphics.TEXTURE_FORMAT_RGBA, width = 4, height = 4 }\n"
        "    self.rt = render.render_target({\n"
        "        [graphics.BUFFER_TYPE_COLOR0_BIT] = color,\n"
        "        [graphics.BUFFER_TYPE_COLOR1_BIT] = color,\n"
        "        [graphics.BUFFER_TYPE_COLOR2_BIT] = color,\n"
        "        [graphics.BUFFER_TYPE_COLOR3_BIT] = color })\n"
        "    render.set_render_target(self.rt)\n"
        "end\n";

    dmRender::HRenderScript render_script = dmRender::NewRenderScript(m_Context, LuaSourceFromString(script));
    dmRender::HRenderScriptInstance render_script_instance = dmRender::NewRenderScriptInstance(m_Context, render_script);
    ASSERT_EQ(dmRender::RENDER_SCRIPT_RESULT_OK, dmRender::DispatchRenderScriptInstance(render_script_instance));
    ASSERT_EQ(dmRender::RENDER_SCRIPT_RESULT_OK, dmRender::UpdateRenderScriptInstance(render_script_instance, 0.0f));

    dmArray<dmRender::Command>& commands = render_script_instance->m_CommandBuffer;
    ASSERT_EQ(1u, commands.Size());
    dmGraphics::HRenderTarget rt = (dmGraphics::HRenderTarget) commands[0].m_Operands[0];
    for (uint32_t i = 0; i < dmGraphics::MAX_BUFFER_COLOR_ATTACHMENTS; ++i)
    {
        dmGraphics::AttachmentOp load_op, store_op;
        dmGraphics::TestGetRenderTargetColorAttachmentOps(m_GraphicsContext, rt, i, &load_op, &store_op);
        ASSERT_EQ(dmGraphics::ATTACHMENT_OP_LOAD, load_op);
        ASSERT_EQ(dmGraphics::ATTACHMENT_OP_STORE, store_op);
    }

    dmGraphics::DeleteRenderTarget(m_GraphicsContext, rt);
    dmRender::DeleteRenderScriptInstance(render_script_instance);
    dmRender::DeleteRenderScript(m_Context, render_script);
}

TEST_F(dmRenderScriptTest, TestLuaRenderTargetSampleCount)
{
    const char* script =
    "function update(self)\n"
    "    local params_color = {\n"
    "        format = graphics.TEXTURE_FORMAT_RGBA,\n"
    "        width = 1,\n"
    "        height = 2\n"
    "    }\n"
    "    local params_depth = {\n"
    "        format = graphics.TEXTURE_FORMAT_DEPTH,\n"
    "        width = 1,\n"
    "        height = 2\n"
    "    }\n"
    "    self.rt = render.render_target({sample_count = 4, [graphics.BUFFER_TYPE_COLOR0_BIT] = params_color, [graphics.BUFFER_TYPE_DEPTH_BIT] = params_depth})\n"
    "    render.set_render_target(self.rt)\n"
    "end\n";

    dmRender::HRenderScript render_script = dmRender::NewRenderScript(m_Context, LuaSourceFromString(script));
    dmRender::HRenderScriptInstance render_script_instance = dmRender::NewRenderScriptInstance(m_Context, render_script);

    ASSERT_EQ(dmRender::RENDER_SCRIPT_RESULT_OK, dmRender::DispatchRenderScriptInstance(render_script_instance));
    ASSERT_EQ(dmRender::RENDER_SCRIPT_RESULT_OK, dmRender::UpdateRenderScriptInstance(render_script_instance, 0.0f));

    dmArray<dmRender::Command>& commands = render_script_instance->m_CommandBuffer;
    ASSERT_EQ(1u, commands.Size());
    dmGraphics::HRenderTarget rt = (dmGraphics::HRenderTarget) commands[0].m_Operands[0];
    ASSERT_EQ(4u, dmGraphics::GetRenderTargetSampleCount(m_Context->m_GraphicsContext, rt));

    dmGraphics::DeleteRenderTarget(m_Context->m_GraphicsContext, rt);
    dmRender::DeleteRenderScriptInstance(render_script_instance);
    dmRender::DeleteRenderScript(m_Context, render_script);
}

TEST_F(dmRenderScriptTest, TestLuaCubeMapRenderTarget)
{
    const char* script =
    "function update(self)\n"
    "    self.rt = render.render_target({\n"
    "        type = graphics.TEXTURE_TYPE_CUBE_MAP,\n"
    "        [graphics.BUFFER_TYPE_COLOR0_BIT] = { format = graphics.TEXTURE_FORMAT_RGBA, width = 2, height = 2 }\n"
    "    })\n"
    "    render.set_render_target(self.rt, { face = graphics.CUBEMAP_FACE_NEGATIVE_Z })\n"
    "end\n";

    dmRender::HRenderScript render_script = dmRender::NewRenderScript(m_Context, LuaSourceFromString(script));
    dmRender::HRenderScriptInstance render_script_instance = dmRender::NewRenderScriptInstance(m_Context, render_script);
    ASSERT_EQ(dmRender::RENDER_SCRIPT_RESULT_OK, dmRender::DispatchRenderScriptInstance(render_script_instance));
    ASSERT_EQ(dmRender::RENDER_SCRIPT_RESULT_OK, dmRender::UpdateRenderScriptInstance(render_script_instance, 0.0f));

    dmArray<dmRender::Command>& commands = render_script_instance->m_CommandBuffer;
    ASSERT_EQ(1u, commands.Size());
    dmGraphics::HRenderTarget rt = (dmGraphics::HRenderTarget) commands[0].m_Operands[0];
    ASSERT_EQ(dmGraphics::TEXTURE_TYPE_CUBE_MAP, dmGraphics::GetRenderTargetTextureType(m_Context->m_GraphicsContext, rt));
    ASSERT_EQ(dmGraphics::CUBEMAP_FACE_NEGATIVE_Z, (dmGraphics::CubeMapFace) commands[0].m_Operands[2]);

    dmGraphics::DeleteRenderTarget(m_Context->m_GraphicsContext, rt);
    dmRender::DeleteRenderScriptInstance(render_script_instance);
    dmRender::DeleteRenderScript(m_Context, render_script);
}

TEST_F(dmRenderScriptTest, TestLuaCubeMapRenderTargetValidation)
{
    const char* script =
    "function init(self)\n"
    "    local ok = pcall(render.render_target, {\n"
    "        type = graphics.TEXTURE_TYPE_CUBE_MAP,\n"
    "        [graphics.BUFFER_TYPE_COLOR0_BIT] = { format = graphics.TEXTURE_FORMAT_RGBA, width = 2, height = 3 }\n"
    "    })\n"
    "    assert(not ok)\n"
    "    local cube_rt = render.render_target({\n"
    "        type = graphics.TEXTURE_TYPE_CUBE_MAP,\n"
    "        [graphics.BUFFER_TYPE_COLOR0_BIT] = { format = graphics.TEXTURE_FORMAT_RGBA, width = 2, height = 2 }\n"
    "    })\n"
    "    ok = pcall(render.set_render_target_size, cube_rt, 3, 2)\n"
    "    assert(not ok)\n"
    "    render.set_render_target_size(cube_rt, 3, 3)\n"
    "    render.delete_render_target(cube_rt)\n"
    "    local rt = render.render_target({\n"
    "        [graphics.BUFFER_TYPE_COLOR0_BIT] = { format = graphics.TEXTURE_FORMAT_RGBA, width = 2, height = 3 }\n"
    "    })\n"
    "    ok = pcall(render.set_render_target, rt, { face = graphics.CUBEMAP_FACE_POSITIVE_Y })\n"
    "    assert(not ok)\n"
    "    render.delete_render_target(rt)\n"
    "end\n";

    dmRender::HRenderScript render_script = dmRender::NewRenderScript(m_Context, LuaSourceFromString(script));
    dmRender::HRenderScriptInstance render_script_instance = dmRender::NewRenderScriptInstance(m_Context, render_script);
    ASSERT_EQ(dmRender::RENDER_SCRIPT_RESULT_OK, dmRender::InitRenderScriptInstance(render_script_instance));
    dmRender::DeleteRenderScriptInstance(render_script_instance);
    dmRender::DeleteRenderScript(m_Context, render_script);
}

TEST_F(dmRenderScriptTest, TestLuaRenderTargetInvalidSampleCount)
{
    const char* script =
    "function init(self)\n"
    "    local params_color = {\n"
    "        format = graphics.TEXTURE_FORMAT_RGBA,\n"
    "        width = 1,\n"
    "        height = 2\n"
    "    }\n"
    "    self.rt = render.render_target({sample_count = 0, [graphics.BUFFER_TYPE_COLOR0_BIT] = params_color})\n"
    "end\n";

    dmRender::HRenderScript render_script = dmRender::NewRenderScript(m_Context, LuaSourceFromString(script));
    dmRender::HRenderScriptInstance render_script_instance = dmRender::NewRenderScriptInstance(m_Context, render_script);
    ASSERT_EQ(dmRender::RENDER_SCRIPT_RESULT_FAILED, dmRender::InitRenderScriptInstance(render_script_instance));
    dmRender::DeleteRenderScriptInstance(render_script_instance);
    dmRender::DeleteRenderScript(m_Context, render_script);
}

TEST_F(dmRenderScriptTest, TestLuaRenderTargetSampleCountNormalization)
{
    const char* script =
    "function update(self)\n"
    "    self.rt = render.render_target({sample_count = 3, [graphics.BUFFER_TYPE_COLOR0_BIT] = {\n"
    "        format = graphics.TEXTURE_FORMAT_RGBA, width = 1, height = 2\n"
    "    }})\n"
    "    render.set_render_target(self.rt)\n"
    "end\n";

    dmRender::HRenderScript render_script = dmRender::NewRenderScript(m_Context, LuaSourceFromString(script));
    dmRender::HRenderScriptInstance render_script_instance = dmRender::NewRenderScriptInstance(m_Context, render_script);
    ASSERT_EQ(dmRender::RENDER_SCRIPT_RESULT_OK, dmRender::DispatchRenderScriptInstance(render_script_instance));
    ASSERT_EQ(dmRender::RENDER_SCRIPT_RESULT_OK, dmRender::UpdateRenderScriptInstance(render_script_instance, 0.0f));

    dmArray<dmRender::Command>& commands = render_script_instance->m_CommandBuffer;
    ASSERT_EQ(1u, commands.Size());
    dmGraphics::HRenderTarget rt = (dmGraphics::HRenderTarget) commands[0].m_Operands[0];
    ASSERT_EQ(2u, dmGraphics::GetRenderTargetSampleCount(m_Context->m_GraphicsContext, rt));

    dmGraphics::DeleteRenderTarget(m_Context->m_GraphicsContext, rt);
    dmRender::DeleteRenderScriptInstance(render_script_instance);
    dmRender::DeleteRenderScript(m_Context, render_script);
}

TEST_F(dmRenderScriptTest, TestLuaRenderTargetRequiredKeys)
{
    const char* script =
    "function init(self)\n"
    "    local params_color = {\n"
    //"        format = graphics.TEXTURE_FORMAT_RGBA,\n"
    "        width = 1,\n"
    "        height = 2,\n"
    "        min_filter = graphics.TEXTURE_FILTER_NEAREST,\n"
    "        mag_filter = graphics.TEXTURE_FILTER_LINEAR,\n"
    "        u_wrap = graphics.TEXTURE_WRAP_REPEAT,\n"
    "        v_wrap = graphics.TEXTURE_WRAP_MIRRORED_REPEAT\n"
    "    }\n"
    "    self.rt = render.render_target({[graphics.BUFFER_TYPE_COLOR0_BIT] = params_color})\n"
    "end\n";

    dmRender::HRenderScript render_script = dmRender::NewRenderScript(m_Context, LuaSourceFromString(script));
    dmRender::HRenderScriptInstance render_script_instance = dmRender::NewRenderScriptInstance(m_Context, render_script);
    ASSERT_EQ(dmRender::RENDER_SCRIPT_RESULT_FAILED, dmRender::InitRenderScriptInstance(render_script_instance));
    dmRender::DeleteRenderScriptInstance(render_script_instance);
    dmRender::DeleteRenderScript(m_Context, render_script);

    script =
    "function init(self)\n"
    "    local params_color = {\n"
    "        format = graphics.TEXTURE_FORMAT_RGBA,\n"
    //"        width = 1,\n"
    "        height = 2,\n"
    "        min_filter = graphics.TEXTURE_FILTER_NEAREST,\n"
    "        mag_filter = graphics.TEXTURE_FILTER_LINEAR,\n"
    "        u_wrap = graphics.TEXTURE_WRAP_REPEAT,\n"
    "        v_wrap = graphics.TEXTURE_WRAP_MIRRORED_REPEAT\n"
    "    }\n"
    "    self.rt = render.render_target({[graphics.BUFFER_TYPE_COLOR0_BIT] = params_color})\n"
    "end\n";

    render_script = dmRender::NewRenderScript(m_Context, LuaSourceFromString(script));
    render_script_instance = dmRender::NewRenderScriptInstance(m_Context, render_script);
    ASSERT_EQ(dmRender::RENDER_SCRIPT_RESULT_FAILED, dmRender::InitRenderScriptInstance(render_script_instance));
    dmRender::DeleteRenderScriptInstance(render_script_instance);
    dmRender::DeleteRenderScript(m_Context, render_script);

    script =
    "function init(self)\n"
    "    local params_color = {\n"
    "        format = graphics.TEXTURE_FORMAT_RGBA,\n"
    "        width = 1,\n"
    //"        height = 2,\n"
    "        min_filter = graphics.TEXTURE_FILTER_NEAREST,\n"
    "        mag_filter = graphics.TEXTURE_FILTER_LINEAR,\n"
    "        u_wrap = graphics.TEXTURE_WRAP_REPEAT,\n"
    "        v_wrap = graphics.TEXTURE_WRAP_MIRRORED_REPEAT\n"
    "    }\n"
    "    self.rt = render.render_target({[graphics.BUFFER_TYPE_COLOR0_BIT] = params_color})\n"
    "end\n";

    render_script = dmRender::NewRenderScript(m_Context, LuaSourceFromString(script));
    render_script_instance = dmRender::NewRenderScriptInstance(m_Context, render_script);
    ASSERT_EQ(dmRender::RENDER_SCRIPT_RESULT_FAILED, dmRender::InitRenderScriptInstance(render_script_instance));
    dmRender::DeleteRenderScriptInstance(render_script_instance);
    dmRender::DeleteRenderScript(m_Context, render_script);
}

// Lua supplies one clear color for all attachments. A depth-only clear must leave them untouched.
TEST_F(dmRenderScriptTest, TestLuaClear)
{
    const char* script =
    "function update(self)\n"
    "    render.clear({[graphics.BUFFER_TYPE_COLOR0_BIT] = vmath.vector4(0, 0, 0, 0), [graphics.BUFFER_TYPE_DEPTH_BIT] = 1})\n"
    "    render.clear({[graphics.BUFFER_TYPE_DEPTH_BIT] = 1})\n"
    "end\n";
    dmRender::HRenderScript render_script = dmRender::NewRenderScript(m_Context, LuaSourceFromString(script));
    dmRender::HRenderScriptInstance render_script_instance = dmRender::NewRenderScriptInstance(m_Context, render_script);

    ASSERT_EQ(dmRender::RENDER_SCRIPT_RESULT_OK, dmRender::DispatchRenderScriptInstance(render_script_instance));
    ASSERT_EQ(dmRender::RENDER_SCRIPT_RESULT_OK, dmRender::UpdateRenderScriptInstance(render_script_instance, 0.0f));

    dmArray<dmRender::Command>& commands = render_script_instance->m_CommandBuffer;
    ASSERT_EQ(2u, commands.Size());

    dmRender::Command* command = &commands[0];
    ASSERT_EQ(dmRender::COMMAND_TYPE_CLEAR, command->m_Type);
    const uint32_t colors = dmGraphics::BUFFER_TYPE_COLOR0_BIT | dmGraphics::BUFFER_TYPE_COLOR1_BIT |
                            dmGraphics::BUFFER_TYPE_COLOR2_BIT | dmGraphics::BUFFER_TYPE_COLOR3_BIT;
    ASSERT_EQ(colors | dmGraphics::BUFFER_TYPE_DEPTH_BIT, command->m_Operands[0]);
    ASSERT_EQ(0u, command->m_Operands[1]);
    union { float f; uint32_t i; } f_to_i;
    f_to_i.f = 1.0f;
    ASSERT_EQ(f_to_i.i, command->m_Operands[2]);
    ASSERT_EQ(0u, command->m_Operands[3]);

    ASSERT_EQ(dmRender::COMMAND_TYPE_CLEAR, commands[1].m_Type);
    ASSERT_EQ(dmGraphics::BUFFER_TYPE_DEPTH_BIT, commands[1].m_Operands[0]);

    ConsumeScriptCommands(render_script_instance);

    dmRender::DeleteRenderScriptInstance(render_script_instance);
    dmRender::DeleteRenderScript(m_Context, render_script);
}

TEST_F(dmRenderScriptTest, TestStencilBufferCleared)
{
    const char* script_no_stencil_clear =
    "function update(self)\n"
    "    render.clear({[graphics.BUFFER_TYPE_COLOR0_BIT] = vmath.vector4(0, 0, 0, 0), [graphics.BUFFER_TYPE_DEPTH_BIT] = 1})\n"
    "end\n";
    dmRender::HRenderScript render_script = dmRender::NewRenderScript(m_Context, LuaSourceFromString(script_no_stencil_clear));
    dmRender::HRenderScriptInstance render_script_instance = dmRender::NewRenderScriptInstance(m_Context, render_script);
    ASSERT_EQ(0u, m_Context->m_StencilBufferCleared);
    ASSERT_EQ(dmRender::RENDER_SCRIPT_RESULT_OK, dmRender::DispatchRenderScriptInstance(render_script_instance));
    ASSERT_EQ(dmRender::RENDER_SCRIPT_RESULT_OK, dmRender::UpdateRenderScriptInstance(render_script_instance, 0.0f));
    ASSERT_EQ(0u, m_Context->m_StencilBufferCleared);
    dmRender::DeleteRenderScriptInstance(render_script_instance);
    dmRender::DeleteRenderScript(m_Context, render_script);


    const char* script_stencil_clear =
        "function update(self)\n"
        "    if self.cleared then return end\n"
        "    render.clear({[graphics.BUFFER_TYPE_COLOR0_BIT] = vmath.vector4(0, 0, 0, 0), [graphics.BUFFER_TYPE_DEPTH_BIT] = 1, [graphics.BUFFER_TYPE_STENCIL_BIT] = 0})\n"
        "    self.cleared = true\n"
        "end\n";
    render_script = dmRender::NewRenderScript(m_Context, LuaSourceFromString(script_stencil_clear));
    render_script_instance = dmRender::NewRenderScriptInstance(m_Context, render_script);
    ASSERT_EQ(0u, m_Context->m_StencilBufferCleared);
    ASSERT_EQ(dmRender::RENDER_SCRIPT_RESULT_OK, dmRender::DispatchRenderScriptInstance(render_script_instance));
    ASSERT_EQ(dmRender::RENDER_SCRIPT_RESULT_OK, dmRender::UpdateRenderScriptInstance(render_script_instance, 0.0f));
    ASSERT_EQ(1u, m_Context->m_StencilBufferCleared);
    ASSERT_EQ(dmRender::RENDER_SCRIPT_RESULT_OK, dmRender::UpdateRenderScriptInstance(render_script_instance, 0.0f));
    ASSERT_EQ(0u, m_Context->m_StencilBufferCleared);
    dmRender::DeleteRenderScriptInstance(render_script_instance);
    dmRender::DeleteRenderScript(m_Context, render_script);
}

struct ColorOnlyRenderScriptTest : public dmRenderScriptTest
{
    void SetUp() override
    {
        dmRenderScriptTest::SetUp(true);
    }

};

// The first GUI clipper clears stale offscreen stencil after the render script clears a color-only backbuffer.
TEST_F(ColorOnlyRenderScriptTest, OffscreenGuiStencilClear)
{
    dmGraphics::RenderTargetCreationParams params = {};
    params.m_StencilTexture = 1;
    params.m_StencilBufferCreationParams.m_Width = params.m_StencilBufferParams.m_Width = 1;
    params.m_StencilBufferCreationParams.m_Height = params.m_StencilBufferParams.m_Height = 1;
    params.m_StencilBufferParams.m_Format = dmGraphics::TEXTURE_FORMAT_STENCIL;
    dmGraphics::HRenderTarget target = dmGraphics::NewRenderTarget(m_GraphicsContext, dmGraphics::BUFFER_TYPE_STENCIL_BIT, params);
    ASSERT_NE((dmGraphics::HRenderTarget)0, target);

    const char* script =
        "function update(self)\n"
        "    render.set_render_target('offscreen')\n"
        "    render.clear({[graphics.BUFFER_TYPE_STENCIL_BIT] = 7})\n"
        "    render.set_render_target()\n"
        "    render.clear({[graphics.BUFFER_TYPE_STENCIL_BIT] = 0})\n"
        "    render.set_render_target('offscreen')\n"
        "end";
    dmRender::HRenderScript render_script = dmRender::NewRenderScript(m_Context, LuaSourceFromString(script));
    dmRender::HRenderScriptInstance instance = dmRender::NewRenderScriptInstance(m_Context, render_script);
    dmRender::AddRenderScriptInstanceRenderResource(instance, "offscreen", target, dmRender::RENDER_RESOURCE_TYPE_RENDER_TARGET);
    ASSERT_EQ(dmRender::RENDER_SCRIPT_RESULT_OK, dmRender::UpdateRenderScriptInstance(instance, 0.0f));

    dmGraphics::HTexture texture = dmGraphics::GetRenderTargetTexture(m_GraphicsContext, target, dmGraphics::BUFFER_TYPE_STENCIL_BIT);
    ASSERT_NE((dmGraphics::HTexture)0, texture);
    const uint32_t* stencil = (const uint32_t*)dmGraphics::TestGetTextureData(m_GraphicsContext, texture);
    ASSERT_NE((const uint32_t*)0, stencil);
    ASSERT_EQ(7u, *stencil);

    dmRender::SetMaterialTags(m_FontMaterial, 0, 0);
    dmRender::RenderObject clipper;
    clipper.m_Material = m_FontMaterial;
    clipper.m_VertexCount = 3;
    clipper.m_SetStencilTest = 1;
    clipper.m_StencilTestParams.m_ClearBuffer = 1;
    ASSERT_EQ(dmRender::RESULT_OK, dmRender::AddToRender(m_Context, &clipper));
    ASSERT_EQ(dmRender::RESULT_OK, dmRender::Draw(m_Context, 0, 0));
    EXPECT_EQ(0u, *stencil);

    dmRender::ClearRenderObjects(m_Context);
    dmRender::DeleteRenderScriptInstance(instance);
    dmRender::DeleteRenderScript(m_Context, render_script);
    dmGraphics::SetRenderTarget(m_GraphicsContext, 0, dmGraphics::RenderTargetBindingParams());
    dmGraphics::DeleteRenderTarget(m_GraphicsContext, target);
}

TEST_F(dmRenderScriptTest, TestLuaTransform)
{
    const char* script =
    "function init(self)\n"
    "    render.set_viewport(1, 2, 3, 4)\n"
    "    render.set_view(vmath.matrix4())\n"
    "    render.set_projection(vmath.matrix4())\n"
    "end\n";
    dmRender::HRenderScript render_script = dmRender::NewRenderScript(m_Context, LuaSourceFromString(script));
    dmRender::HRenderScriptInstance render_script_instance = dmRender::NewRenderScriptInstance(m_Context, render_script);

    ASSERT_EQ(dmRender::RENDER_SCRIPT_RESULT_OK, dmRender::InitRenderScriptInstance(render_script_instance));

    dmArray<dmRender::Command>& commands = render_script_instance->m_CommandBuffer;
    ASSERT_EQ(3u, commands.Size());

    dmRender::Command* command = &commands[0];
    ASSERT_EQ(dmRender::COMMAND_TYPE_SET_VIEWPORT, command->m_Type);
    ASSERT_EQ(1u, command->m_Operands[0]);
    ASSERT_EQ(2u, command->m_Operands[1]);
    ASSERT_EQ(3u, command->m_Operands[2]);
    ASSERT_EQ(4u, command->m_Operands[3]);

    Matrix4 identity = Matrix4::identity();

    command = &commands[1];
    ASSERT_EQ(dmRender::COMMAND_TYPE_SET_VIEW, command->m_Type);
    Matrix4* m = (Matrix4*)command->m_Operands[0];
    ASSERT_NE((void*)0, m);
    for (int i = 0; i < 4; ++i)
        for (int j = 0; j < 4; ++j)
            ASSERT_EQ(m->getElem(i, j), identity.getElem(i, j));

    command = &commands[2];
    ASSERT_EQ(dmRender::COMMAND_TYPE_SET_PROJECTION, command->m_Type);
    m = (Matrix4*)command->m_Operands[0];
    ASSERT_NE((void*)0, m);
    for (int i = 0; i < 4; ++i)
    {
        for (int j = 0; j < 4; ++j)
        {
            ASSERT_EQ(m->getElem(i, j), identity.getElem(i, j));
        }
    }

    ConsumeScriptCommands(render_script_instance);

    dmRender::DeleteRenderScriptInstance(render_script_instance);
    dmRender::DeleteRenderScript(m_Context, render_script);
}

TEST_F(dmRenderScriptTest, TestLuaDraw_StringPredicate)
{
    const char* script =
    "function init(self)\n"
    "    self.test_pred = render.predicate({\"one\", \"two\"})\n"
    "    render.draw(self.test_pred)\n"
    "    render.draw_debug3d()\n"
    "end\n";
    dmRender::HRenderScript render_script = dmRender::NewRenderScript(m_Context, LuaSourceFromString(script));
    dmRender::HRenderScriptInstance render_script_instance = dmRender::NewRenderScriptInstance(m_Context, render_script);

    ASSERT_EQ(dmRender::RENDER_SCRIPT_RESULT_OK, dmRender::InitRenderScriptInstance(render_script_instance));

    dmArray<dmRender::Command>& commands = render_script_instance->m_CommandBuffer;
    ASSERT_EQ(2u, commands.Size());

    dmRender::Command* command = &commands[0];
    ASSERT_EQ(dmRender::COMMAND_TYPE_DRAW, command->m_Type);
    ASSERT_NE((void*)0, (void*)command->m_Operands[0]);

    command = &commands[1];
    ASSERT_EQ(dmRender::COMMAND_TYPE_DRAW_DEBUG3D, command->m_Type);

    ConsumeScriptCommands(render_script_instance);

    dmRender::DeleteRenderScriptInstance(render_script_instance);
    dmRender::DeleteRenderScript(m_Context, render_script);
}

TEST_F(dmRenderScriptTest, TestLuaDraw_HashPredicate)
{
    const char* script =
    "function init(self)\n"
    "    self.test_pred = render.predicate({hash(\"one\"), hash(\"two\")})\n"
    "    render.draw(self.test_pred)\n"
    "    render.draw_debug3d()\n"
    "end\n";
    dmRender::HRenderScript render_script = dmRender::NewRenderScript(m_Context, LuaSourceFromString(script));
    dmRender::HRenderScriptInstance render_script_instance = dmRender::NewRenderScriptInstance(m_Context, render_script);

    ASSERT_EQ(dmRender::RENDER_SCRIPT_RESULT_OK, dmRender::InitRenderScriptInstance(render_script_instance));

    dmArray<dmRender::Command>& commands = render_script_instance->m_CommandBuffer;
    ASSERT_EQ(2u, commands.Size());

    dmRender::Command* command = &commands[0];
    ASSERT_EQ(dmRender::COMMAND_TYPE_DRAW, command->m_Type);
    ASSERT_NE((void*)0, (void*)command->m_Operands[0]);

    command = &commands[1];
    ASSERT_EQ(dmRender::COMMAND_TYPE_DRAW_DEBUG3D, command->m_Type);

    ConsumeScriptCommands(render_script_instance);

    dmRender::DeleteRenderScriptInstance(render_script_instance);
    dmRender::DeleteRenderScript(m_Context, render_script);
}

TEST_F(dmRenderScriptTest, TestLuaDraw_NoPredicate)
{
    const char* script =
    "function init(self)\n"
    "     self.test_pred = render.predicate({hash(\"one\")})"
    "    render.draw(self.test_pred, \"invalid_arg\")\n"
    "end\n";

    dmRender::HRenderScript render_script = dmRender::NewRenderScript(m_Context, LuaSourceFromString(script));
    dmRender::HRenderScriptInstance render_script_instance = dmRender::NewRenderScriptInstance(m_Context, render_script);

    ASSERT_EQ(dmRender::RENDER_SCRIPT_RESULT_FAILED, dmRender::InitRenderScriptInstance(render_script_instance));

    dmRender::DeleteRenderScriptInstance(render_script_instance);
    dmRender::DeleteRenderScript(m_Context, render_script);
}

TEST_F(dmRenderScriptTest, TestLuaDraw_InvalidArgument)
{
    const char* script =
    "function init(self)\n"
    "    render.draw()\n"
    "end\n";

    dmRender::HRenderScript render_script = dmRender::NewRenderScript(m_Context, LuaSourceFromString(script));
    dmRender::HRenderScriptInstance render_script_instance = dmRender::NewRenderScriptInstance(m_Context, render_script);

    ASSERT_EQ(dmRender::RENDER_SCRIPT_RESULT_FAILED, dmRender::InitRenderScriptInstance(render_script_instance));

    dmRender::DeleteRenderScriptInstance(render_script_instance);
    dmRender::DeleteRenderScript(m_Context, render_script);
}

TEST_F(dmRenderScriptTest, TestLuaWindowSize)
{
    const char* script =
    "function update(self)\n"
    "    assert(render.get_width() == 20)\n"
    "    assert(render.get_height() == 10)\n"
    "    assert(render.get_window_width() == 20)\n"
    "    assert(render.get_window_height() == 10)\n"
    "end\n";
    dmRender::HRenderScript render_script = dmRender::NewRenderScript(m_Context, LuaSourceFromString(script));
    dmRender::HRenderScriptInstance render_script_instance = dmRender::NewRenderScriptInstance(m_Context, render_script);

    ASSERT_EQ(dmRender::RENDER_SCRIPT_RESULT_OK, dmRender::DispatchRenderScriptInstance(render_script_instance));
    ASSERT_EQ(dmRender::RENDER_SCRIPT_RESULT_OK, dmRender::UpdateRenderScriptInstance(render_script_instance, 0.0f));

    dmRender::DeleteRenderScriptInstance(render_script_instance);
    dmRender::DeleteRenderScript(m_Context, render_script);
}

void TestDispatchCallback(dmMessage::Message *message, void* user_ptr)
{
    if (message->m_Id == dmHashString64("test_message"))
    {
        *((uint32_t*)user_ptr) = 1;
    }
}

TEST_F(dmRenderScriptTest, TestPost)
{
    const char* script =
    "function init(self)\n"
    "    msg.post(\"test_socket:\", \"test_message\")\n"
    "end\n";

    dmRender::HRenderScript render_script = dmRender::NewRenderScript(m_Context, LuaSourceFromString(script));
    dmRender::HRenderScriptInstance render_script_instance = dmRender::NewRenderScriptInstance(m_Context, render_script);

    dmMessage::HSocket test_socket;
    ASSERT_EQ(dmMessage::RESULT_OK, dmMessage::NewSocket("test_socket", &test_socket));

    ASSERT_EQ(dmRender::RENDER_SCRIPT_RESULT_OK, dmRender::InitRenderScriptInstance(render_script_instance));

    uint32_t test_value = 0;
    ASSERT_EQ(1u, dmMessage::Dispatch(test_socket, TestDispatchCallback, (void*)&test_value));
    ASSERT_EQ(1u, test_value);

    ASSERT_EQ(dmMessage::RESULT_OK, dmMessage::DeleteSocket(test_socket));

    dmRender::DeleteRenderScriptInstance(render_script_instance);
    dmRender::DeleteRenderScript(m_Context, render_script);
}

TEST_F(dmRenderScriptTest, TestPostToSelf)
{
    const char* script =
        "function init(self)\n"
        "    msg.post(\".\", \"test_message\", {test_value = 1})\n"
        "end\n"
        "function update(self, dt)\n"
        "    assert(self.test_value == 1, \"invalid test value\")\n"
        "end\n"
        "function on_message(self, message_id, message)\n"
        "    if (message_id == hash(\"test_message\")) then\n"
        "        self.test_value = message.test_value\n"
        "    end\n"
        "end\n";

    dmRender::HRenderScript render_script = dmRender::NewRenderScript(m_Context, LuaSourceFromString(script));
    dmRender::HRenderScriptInstance render_script_instance = dmRender::NewRenderScriptInstance(m_Context, render_script);

    ASSERT_EQ(dmRender::RENDER_SCRIPT_RESULT_OK, dmRender::InitRenderScriptInstance(render_script_instance));

    ASSERT_EQ(dmRender::RENDER_SCRIPT_RESULT_OK, dmRender::DispatchRenderScriptInstance(render_script_instance));
    ASSERT_EQ(dmRender::RENDER_SCRIPT_RESULT_OK, dmRender::UpdateRenderScriptInstance(render_script_instance, 0.0f));

    dmRender::DeleteRenderScriptInstance(render_script_instance);
    dmRender::DeleteRenderScript(m_Context, render_script);
}

TEST_F(dmRenderScriptTest, TestDrawText)
{
    const char* script =
        "function update(self, dt)\n"
        "    msg.post(\".\", \"draw_text\", {position = vmath.vector3(0, 0, 0), text = \"Hello world!\"})\n"
        "end\n";

    dmRender::HRenderScript render_script = dmRender::NewRenderScript(m_Context, LuaSourceFromString(script));
    dmRender::HRenderScriptInstance render_script_instance = dmRender::NewRenderScriptInstance(m_Context, render_script);

    ASSERT_EQ(0u, m_Context->m_TextContext.m_TextEntries.Size());

    ASSERT_EQ(dmRender::RENDER_SCRIPT_RESULT_OK, dmRender::InitRenderScriptInstance(render_script_instance));

    // We do three updates here,
    // First update: A "draw_text" message is sent
    ASSERT_EQ(dmRender::RENDER_SCRIPT_RESULT_OK, dmRender::DispatchRenderScriptInstance(render_script_instance));
    ASSERT_EQ(dmRender::RENDER_SCRIPT_RESULT_OK, dmRender::UpdateRenderScriptInstance(render_script_instance, 0.0f));
    dmRender::FlushTexts(m_Context, 0, true);

    // Second update: "draw_text" is processed, but no glyphs are in font cache,
    //                they are marked as missing and uploaded. A new "draw_text" also is sent.
    ASSERT_EQ(dmRender::RENDER_SCRIPT_RESULT_OK, dmRender::DispatchRenderScriptInstance(render_script_instance));
    ASSERT_EQ(dmRender::RENDER_SCRIPT_RESULT_OK, dmRender::UpdateRenderScriptInstance(render_script_instance, 0.0f));
    dmRender::FlushTexts(m_Context, 0, true);

    // Third update: The second "draw_text" is processed, this time the glyphs are uploaded
    //               and the text is drawn.
    ASSERT_EQ(dmRender::RENDER_SCRIPT_RESULT_OK, dmRender::DispatchRenderScriptInstance(render_script_instance));
    ASSERT_EQ(dmRender::RENDER_SCRIPT_RESULT_OK, dmRender::UpdateRenderScriptInstance(render_script_instance, 0.0f));
    dmRender::FlushTexts(m_Context, 0, true);

    ASSERT_NE(0u, m_Context->m_TextContext.m_TextEntries.Size());

    dmRender::DeleteRenderScriptInstance(render_script_instance);
    dmRender::DeleteRenderScript(m_Context, render_script);
}

// The engine keeps dispatching render script messages while rendering is paused for a lost graphics context.
// Verifies that the text and lines sent then are dropped, and that other messages still reach on_message.
// Guards against a backlog of draw_debug_text messages overflowing the text buffer in the first frame after
// a restore.
TEST_F(dmRenderScriptTest, DrawMessagesDroppedWhileRenderPaused)
{
    const char* script =
        "function init(self)\n"
        "    self.received = 0\n"
        "    msg.post(\"@render:\", \"draw_text\", {position = vmath.vector3(0, 0, 0), text = \"text\"})\n"
        "    msg.post(\"@render:\", \"draw_debug_text\", {position = vmath.vector3(0, 0, 0), text = \"debug\", color = vmath.vector4(1)})\n"
        "    msg.post(\"@render:\", \"draw_line\", {start_point = vmath.vector3(0, 0, 0), end_point = vmath.vector3(1, 1, 0), color = vmath.vector4(1)})\n"
        "    msg.post(\"@render:\", \"test_message\")\n"
        "end\n"
        "function update(self)\n"
        "    assert(self.received == 1)\n"
        "end\n"
        "function on_message(self, message_id, message, sender)\n"
        "    if message_id == hash(\"test_message\") then\n"
        "        self.received = self.received + 1\n"
        "    end\n"
        "end\n";
    dmRender::HRenderScript render_script = dmRender::NewRenderScript(m_Context, LuaSourceFromString(script));
    dmRender::HRenderScriptInstance render_script_instance = dmRender::NewRenderScriptInstance(m_Context, render_script);

    ASSERT_EQ(dmRender::RENDER_SCRIPT_RESULT_OK, dmRender::InitRenderScriptInstance(render_script_instance));
    dmRender::SetRenderPause(m_Context, 1u);
    ASSERT_EQ(dmRender::RENDER_SCRIPT_RESULT_OK, dmRender::DispatchRenderScriptInstance(render_script_instance));
    dmRender::SetRenderPause(m_Context, 0u);

    ASSERT_EQ(0u, m_Context->m_TextContext.m_TextEntries.Size());
    ASSERT_EQ(0u, m_Context->m_TextContext.m_TextBuffer.Size());
    ASSERT_EQ(0u, m_Context->m_DebugRenderer.m_TypeData[dmRender::DEBUG_RENDER_TYPE_LINE_3D].m_RenderObject.m_VertexCount);
    ASSERT_EQ(dmRender::RENDER_SCRIPT_RESULT_OK, dmRender::UpdateRenderScriptInstance(render_script_instance, 0.0f));

    dmRender::DeleteRenderScriptInstance(render_script_instance);
    dmRender::DeleteRenderScript(m_Context, render_script);
}

#define REF_VALUE "__ref_value"

int TestRef(lua_State* L)
{
    lua_getglobal(L, REF_VALUE);
    int* ref = (int*)lua_touserdata(L, -1);
    dmScript::GetInstance(L);
    *ref = dmScript::Ref(L, LUA_REGISTRYINDEX);
    lua_pop(L, 1);
    return 0;
}

TEST_F(dmRenderScriptTest, TestInstanceCallback)
{
    lua_State* L = m_Context->m_Recording.m_RenderScriptContext.m_LuaState;

    lua_register(L, "test_ref", TestRef);

    int ref = LUA_NOREF;

    lua_pushlightuserdata(L, &ref);
    lua_setglobal(L, REF_VALUE);

    const char* script =
        "function init(self)\n"
        "    test_ref()\n"
        "end\n";

    dmRender::HRenderScript render_script = dmRender::NewRenderScript(m_Context, LuaSourceFromString(script));
    dmRender::HRenderScriptInstance render_script_instance = dmRender::NewRenderScriptInstance(m_Context, render_script);

    ASSERT_EQ(dmRender::RENDER_SCRIPT_RESULT_OK, dmRender::InitRenderScriptInstance(render_script_instance));

    ASSERT_NE(ref, LUA_NOREF);
    lua_rawgeti(L, LUA_REGISTRYINDEX, ref);
    dmScript::SetInstance(L);
    ASSERT_TRUE(dmScript::IsInstanceValid(L));

    dmRender::DeleteRenderScriptInstance(render_script_instance);
    dmRender::DeleteRenderScript(m_Context, render_script);

    lua_rawgeti(L, LUA_REGISTRYINDEX, ref);
    dmScript::SetInstance(L);
    ASSERT_FALSE(dmScript::IsInstanceValid(L));
}

#undef REF_VALUE

TEST_F(dmRenderScriptTest, TestURL)
{
    const char* script =
    "local g_def_url = msg.url()\n"
    "local g_url = msg.url(\"@render:\")\n"
    "function init(self)\n"
    "    assert(g_def_url == g_url)\n"
    "    local url = msg.url(\"@render:\")\n"
    "    assert(msg.url() == url)\n"
    "end\n";
    dmRender::HRenderScript render_script = dmRender::NewRenderScript(m_Context, LuaSourceFromString(script));
    dmRender::HRenderScriptInstance render_script_instance = dmRender::NewRenderScriptInstance(m_Context, render_script);

    ASSERT_EQ(dmRender::RENDER_SCRIPT_RESULT_OK, dmRender::InitRenderScriptInstance(render_script_instance));

    dmRender::DeleteRenderScriptInstance(render_script_instance);
    dmRender::DeleteRenderScript(m_Context, render_script);
}

TEST_F(dmRenderScriptTest, TestInstanceContext)
{
    lua_State* L = m_Context->m_Recording.m_RenderScriptContext.m_LuaState;

    const char* script =
        "";

    dmRender::HRenderScript render_script = dmRender::NewRenderScript(m_Context, LuaSourceFromString(script));
    dmRender::HRenderScriptInstance render_script_instance = dmRender::NewRenderScriptInstance(m_Context, render_script);
    lua_rawgeti(L, LUA_REGISTRYINDEX, render_script_instance->m_InstanceReference);
    dmScript::SetInstance(L);
    ASSERT_TRUE(dmScript::IsInstanceValid(L));

    lua_pushstring(L, "__my_context_value");
    lua_pushnumber(L, 81233);
    ASSERT_TRUE(dmScript::SetInstanceContextValue(L));

    lua_pushstring(L, "__my_context_value");
    dmScript::GetInstanceContextValue(L);
    ASSERT_EQ(81233, lua_tonumber(L, -1));
    lua_pop(L, 1);

    dmRender::DeleteRenderScriptInstance(render_script_instance);
    dmRender::DeleteRenderScript(m_Context, render_script);

    lua_pushnil(L);
    dmScript::SetInstance(L);
    ASSERT_FALSE(dmScript::IsInstanceValid(L));
}

TEST_F(dmRenderScriptTest, DeltaTime)
{
    const char* script = "function update(self, dt)\n"
                    "assert (dt == 1122)\n"
                    "end\n";

    dmRender::HRenderScript render_script = dmRender::NewRenderScript(m_Context, LuaSourceFromString(script));
    dmRender::HRenderScriptInstance render_script_instance = dmRender::NewRenderScriptInstance(m_Context, render_script);

    ASSERT_EQ(dmRender::RENDER_SCRIPT_RESULT_OK, dmRender::UpdateRenderScriptInstance(render_script_instance, 1122));

    dmRender::DeleteRenderScriptInstance(render_script_instance);
    dmRender::DeleteRenderScript(m_Context, render_script);
}

TEST_F(dmRenderScriptTest, TestLuaConstantBuffers_NestedStructs)
{
    /////////////////////////////
    // MATERIAL
    /////////////////////////////
    const char* shader_src = "foo";

    dmGraphics::ShaderDescBuilder shader_desc_builder;
    shader_desc_builder.AddShader(dmGraphics::ShaderDesc::SHADER_TYPE_VERTEX, dmGraphics::ShaderDesc::LANGUAGE_GLSL_SM330, shader_src, strlen(shader_src));
    shader_desc_builder.AddShader(dmGraphics::ShaderDesc::SHADER_TYPE_FRAGMENT, dmGraphics::ShaderDesc::LANGUAGE_GLSL_SM330, shader_src, strlen(shader_src));

    dmGraphics::ShaderDesc::ResourceMember ubo_members[2] = {};
    ubo_members[0].m_Name                     = "color";
    ubo_members[0].m_NameHash                 = dmHashString64(ubo_members[0].m_Name);
    ubo_members[0].m_Type.m_Type.m_ShaderType = dmGraphics::ShaderDesc::SHADER_TYPE_VEC4;

    ubo_members[1].m_Name                     = "nested";
    ubo_members[1].m_NameHash                 = dmHashString64(ubo_members[0].m_Name);
    ubo_members[1].m_Offset                   = 4 * sizeof(float);
    ubo_members[1].m_Type.m_UseTypeIndex      = 1;
    ubo_members[1].m_Type.m_Type.m_TypeIndex  = 1;

    shader_desc_builder.AddTypeMemberWithMembers("ubo", ubo_members, 2);
    shader_desc_builder.AddTypeMember("color", dmGraphics::ShaderDesc::SHADER_TYPE_VEC4);

    shader_desc_builder.AddUniform("ubo", 0, 0);

    dmGraphics::HProgram program = dmGraphics::NewProgram(m_GraphicsContext, shader_desc_builder.Get(), 0, 0);
    dmRender::HMaterial material = dmRender::NewMaterial(m_Context, program);

    dmRender::HConstant constant;
    ASSERT_TRUE(dmRender::GetMaterialProgramConstant(material, dmHashString64("color"), constant));
    ASSERT_TRUE(dmRender::GetMaterialProgramConstant(material, dmHashString64("nested.color"), constant));

    dmRender::DeleteMaterial(m_Context, material);
    dmGraphics::DeleteProgram(m_GraphicsContext, program);
}

TEST_F(dmRenderScriptTest, TestLuaConstantBuffers_Baseline)
{
    const char* script =
    "local function assert_vec4_equal(a,b)\n"
    "    assert(a.x == b.x and a.y == b.y and a.z == b.z and a.w == b.w)\n"
    "end\n"
    "local function assert_mat4_equal(a,b)\n"
    "    assert(a.m00 == b.m00 and a.m01 == b.m01 and a.m02 == b.m02 and a.m03 == b.m03 and\n"
    "        a.m10 == b.m10 and a.m11 == b.m11 and a.m12 == b.m12 and a.m13 == b.m13 and\n"
    "        a.m20 == b.m20 and a.m21 == b.m21 and a.m22 == b.m22 and a.m23 == b.m23 and\n"
    "        a.m30 == b.m30 and a.m31 == b.m31 and a.m32 == b.m32 and a.m33 == b.m33)\n"
    "end\n"
    "function init(self)\n"
    "    local cb = render.constant_buffer()\n"
    "    cb.vec4 = vmath.vector4(1,2,3,4)\n"
    "    cb.mat4 = vmath.matrix4_translation(vmath.vector3(1,2,3))\n"
    "    assert_vec4_equal(vmath.vector4(1,2,3,4), cb.vec4)\n"
    "    assert_mat4_equal(vmath.matrix4_translation(vmath.vector3(1,2,3)), cb.mat4)\n"
    "    cb.vec4_array    = { vmath.vector4(1,2,3,4), vmath.vector4(4,3,2,1) }\n"
    "    cb.vec4_array[8] = vmath.vector4(-1, -2, -3, -4)\n"
    "    cb.mat4_array    = { vmath.matrix4_translation(vmath.vector3(1,2,3)), vmath.matrix4_translation(vmath.vector3(3,2,1))}\n"
    "    cb.mat4_array[3] = vmath.matrix4_translation(vmath.vector3(-1,-2,-3))\n"
    "    assert_vec4_equal(vmath.vector4(1,2,3,4),        cb.vec4_array[1])\n"
    "    assert_vec4_equal(vmath.vector4(4,3,2,1),        cb.vec4_array[2])\n"
    "    assert_vec4_equal(vmath.vector4(0,0,0,0),        cb.vec4_array[3])\n"
    "    assert_vec4_equal(vmath.vector4(-1, -2, -3, -4), cb.vec4_array[8])\n"
    "    assert_mat4_equal(vmath.matrix4_translation(vmath.vector3(1,2,3)),    cb.mat4_array[1])\n"
    "    assert_mat4_equal(vmath.matrix4_translation(vmath.vector3(3,2,1)),    cb.mat4_array[2])\n"
    "    assert_mat4_equal(vmath.matrix4_translation(vmath.vector3(-1,-2,-3)), cb.mat4_array[3])\n"
    "end\n";

    dmRender::HRenderScript render_script = dmRender::NewRenderScript(m_Context, LuaSourceFromString(script));
    dmRender::HRenderScriptInstance render_script_instance = dmRender::NewRenderScriptInstance(m_Context, render_script);

    ASSERT_EQ(dmRender::RENDER_SCRIPT_RESULT_OK, dmRender::InitRenderScriptInstance(render_script_instance));

    dmRender::DeleteRenderScriptInstance(render_script_instance);
    dmRender::DeleteRenderScript(m_Context, render_script);
}

TEST_F(dmRenderScriptTest, TestLuaConstantBuffers_ReuseSameTableKey)
{
    const char* script =
    "function init(self)\n"
    "    self.cb = render.constant_buffer()\n"
    "end\n"
    "function update(self)\n"
    "    -- create a new userdata entry every time this function is called\n"
    "    self.cb.tbl = {}\n"
    "end\n";

    dmRender::HRenderScript render_script = dmRender::NewRenderScript(m_Context, LuaSourceFromString(script));
    dmRender::HRenderScriptInstance render_script_instance = dmRender::NewRenderScriptInstance(m_Context, render_script);

    ASSERT_EQ(dmRender::RENDER_SCRIPT_RESULT_OK, dmRender::InitRenderScriptInstance(render_script_instance));

    int refCountStart = dmScript::GetLuaRefCount();
    for (int i = 0; i < 10; ++i)
    {
        ASSERT_EQ(dmRender::RENDER_SCRIPT_RESULT_OK, dmRender::UpdateRenderScriptInstance(render_script_instance, 0.0f));
    }
    int refCountEnd = dmScript::GetLuaRefCount();
    ASSERT_EQ(refCountStart + 1, refCountEnd);

    dmRender::DeleteRenderScriptInstance(render_script_instance);
    dmRender::DeleteRenderScript(m_Context, render_script);
}

TEST_F(dmRenderScriptTest, TestLuaConstantBuffers_InvalidUsage)
{
    const char* script =
        "function init(self)\n"
        "    self.cb = render.constant_buffer()\n"
        "    self.test = 0\n"
        "end\n"
        "function update(self)\n"
        "    self.test = self.test + 1\n"
        "    if self.test == 1 then self.cb.invalid_key   = { [-1] = vmath.vector4() } end\n"
        "    if self.test == 2 then self.cb.invalid_key   = { [\"bad_key\"] = vmath.vector4() } end\n"
        "    if self.test == 3 then self.cb.type_mismatch = { vmath.vector4(), vmath.matrix4() } end\n"
        "end\n";

    dmRender::HRenderScript render_script = dmRender::NewRenderScript(m_Context, LuaSourceFromString(script));
    dmRender::HRenderScriptInstance render_script_instance = dmRender::NewRenderScriptInstance(m_Context, render_script);

    ASSERT_EQ(dmRender::RENDER_SCRIPT_RESULT_OK, dmRender::InitRenderScriptInstance(render_script_instance));
    ASSERT_EQ(dmRender::RENDER_SCRIPT_RESULT_FAILED, dmRender::UpdateRenderScriptInstance(render_script_instance, 0.0f));
    ASSERT_EQ(dmRender::RENDER_SCRIPT_RESULT_FAILED, dmRender::UpdateRenderScriptInstance(render_script_instance, 0.0f));
    ASSERT_EQ(dmRender::RENDER_SCRIPT_RESULT_FAILED, dmRender::UpdateRenderScriptInstance(render_script_instance, 0.0f));

    dmRender::DeleteRenderScriptInstance(render_script_instance);
    dmRender::DeleteRenderScript(m_Context, render_script);
}

// Test that constant buffers passed to render.draw() are snapshotted and no
// longer depend on the Lua userdata surviving until command parsing.
TEST_F(dmRenderScriptTest, TestLuaConstantBuffers_GCBeforeCommandParse)
{
    // Create multiple constant buffers as locals only — no reference
        // from self, so they become eligible for GC after the loop.
    const char* script =
        "function init(self)\n"
        "    self.pred = render.predicate({\"tag\"})\n"
        "    for i = 1, 20 do\n"
        "        local cb = render.constant_buffer()\n"
        "        cb.tint = vmath.vector4(i, 0, 0, 1)\n"
        "        render.draw(self.pred, { constants = cb })\n"
        "    end\n"
        "end\n";

    dmRender::HRenderScript render_script = dmRender::NewRenderScript(m_Context, LuaSourceFromString(script));
    dmRender::HRenderScriptInstance render_script_instance = dmRender::NewRenderScriptInstance(m_Context, render_script);

    // init() records owned draw commands without executing them.
    ASSERT_EQ(dmRender::RENDER_SCRIPT_RESULT_OK, dmRender::InitRenderScriptInstance(render_script_instance));

    dmArray<dmRender::Command>& commands = render_script_instance->m_CommandBuffer;
    ASSERT_EQ(20u, commands.Size());
    ASSERT_GT(dmRender::GetRenderFrameUsage(render_script_instance->m_ScratchFrame).m_DynamicPayloadBytes, (uint64_t)0);

    // Force a full garbage collection cycle from C++
    lua_State* L = m_Context->m_Recording.m_RenderScriptContext.m_LuaState;
    lua_gc(L, LUA_GCCOLLECT, 0);
    lua_gc(L, LUA_GCCOLLECT, 0);

    for (uint32_t i = 0; i < commands.Size(); ++i)
    {
        ASSERT_EQ(dmRender::COMMAND_TYPE_DRAW, commands[i].m_Type);
        dmRender::HNamedConstantBuffer clone = (dmRender::HNamedConstantBuffer)commands[i].m_Operands[1];
        ASSERT_NE((dmRender::HNamedConstantBuffer)0, clone);
        dmVMath::Vector4* values = 0;
        uint32_t num_values = 0;
        dmRenderDDF::MaterialDesc::ConstantType constant_type;
        ASSERT_TRUE(dmRender::GetNamedConstant(clone, dmHashString64("tint"), &values, &num_values, &constant_type));
        ASSERT_EQ(1u, num_values);
        ASSERT_EQ((float)i + 1.0f, values[0].getX());
    }

    ConsumeScriptCommands(render_script_instance);

    dmRender::DeleteRenderScriptInstance(render_script_instance);
    dmRender::DeleteRenderScript(m_Context, render_script);
}

TEST_F(dmRenderScriptTest, TestLuaConstantBuffers_SnapshotOnDraw)
{
    const char* script =
        "function init(self)\n"
        "    self.pred = render.predicate({\"tag\"})\n"
        "    local cb = render.constant_buffer()\n"
        "    cb.tint = vmath.vector4(1, 0, 0, 1)\n"
        "    render.draw(self.pred, { constants = cb })\n"
        "    cb.tint = vmath.vector4(0, 1, 0, 1)\n"
        "    render.draw(self.pred, { constants = cb })\n"
        "end\n";

    dmRender::HRenderScript render_script = dmRender::NewRenderScript(m_Context, LuaSourceFromString(script));
    dmRender::HRenderScriptInstance render_script_instance = dmRender::NewRenderScriptInstance(m_Context, render_script);
    ASSERT_EQ(dmRender::RENDER_SCRIPT_RESULT_OK, dmRender::InitRenderScriptInstance(render_script_instance));

    dmArray<dmRender::Command>& commands = render_script_instance->m_CommandBuffer;
    ASSERT_EQ(2u, commands.Size());
    dmRender::HNamedConstantBuffer red_clone = (dmRender::HNamedConstantBuffer)commands[0].m_Operands[1];
    dmRender::HNamedConstantBuffer green_clone = (dmRender::HNamedConstantBuffer)commands[1].m_Operands[1];
    ASSERT_NE(red_clone, green_clone);

    dmVMath::Vector4* values = 0;
    uint32_t num_values = 0;
    dmRenderDDF::MaterialDesc::ConstantType constant_type;
    ASSERT_TRUE(dmRender::GetNamedConstant(red_clone, dmHashString64("tint"), &values, &num_values, &constant_type));
    ASSERT_EQ(1u, num_values);
    ASSERT_EQ(dmRenderDDF::MaterialDesc::CONSTANT_TYPE_USER, constant_type);
    ASSERT_EQ(1.0f, values[0].getX());
    ASSERT_EQ(0.0f, values[0].getY());
    ASSERT_EQ(0.0f, values[0].getZ());
    ASSERT_EQ(1.0f, values[0].getW());

    ASSERT_TRUE(dmRender::GetNamedConstant(green_clone, dmHashString64("tint"), &values, &num_values, &constant_type));
    ASSERT_EQ(1u, num_values);
    ASSERT_EQ(0.0f, values[0].getX());
    ASSERT_EQ(1.0f, values[0].getY());
    ASSERT_EQ(0.0f, values[0].getZ());
    ASSERT_EQ(1.0f, values[0].getW());

    ConsumeScriptCommands(render_script_instance);

    // A new lifecycle recording reuses the frame's retained storage.
    ASSERT_EQ(dmRender::RENDER_SCRIPT_RESULT_OK, dmRender::InitRenderScriptInstance(render_script_instance));
    ASSERT_EQ(red_clone, (dmRender::HNamedConstantBuffer)commands[0].m_Operands[1]);
    ASSERT_EQ(0u, dmRender::GetRenderFrameUsage(render_script_instance->m_ScratchFrame).m_DynamicAllocationCount);

    dmRender::DeleteRenderScriptInstance(render_script_instance);
    dmRender::DeleteRenderScript(m_Context, render_script);
}

TEST_F(dmRenderScriptTest, TestLuaConstantBuffers_RejectedCommandsDoNotAllocateSnapshots)
{
    const char* script =
        "function init(self)\n"
        "    self.pred = render.predicate({\"tag\"})\n"
        "    self.cb = render.constant_buffer()\n"
        "    self.cb.tint = vmath.vector4(1, 0, 0, 1)\n"
        "end\n"
        "function update(self)\n"
        "    render.enable_state(graphics.STATE_BLEND)\n"
        "    for i = 1, 10 do\n"
        "        assert(not pcall(render.draw, self.pred, { constants = self.cb }))\n"
        "        assert(not pcall(render.dispatch_compute, 1, 1, 1, { constants = self.cb }))\n"
        "    end\n"
        "end\n";

    dmRender::HRenderScript render_script = dmRender::NewRenderScript(m_Context, LuaSourceFromString(script));
    dmRender::HRenderScriptInstance render_script_instance = dmRender::NewRenderScriptInstance(m_Context, render_script);
    ASSERT_EQ(dmRender::RENDER_SCRIPT_RESULT_OK, dmRender::InitRenderScriptInstance(render_script_instance));

    dmArray<dmRender::Command>& commands = render_script_instance->m_CommandBuffer;
    render_script_instance->m_CommandCapacity = 1;

    ASSERT_EQ(dmRender::RENDER_SCRIPT_RESULT_FAILED, dmRender::UpdateRenderScriptInstance(render_script_instance, 0.0f));
    ASSERT_EQ((uint64_t)0, dmRender::GetRenderFrameUsage(render_script_instance->m_ScratchFrame).m_DynamicPayloadCapacity);

    dmRender::DeleteRenderScriptInstance(render_script_instance);
    dmRender::DeleteRenderScript(m_Context, render_script);
}

// Synchronous updates snapshot Lua operands, reuse frame storage, and expose only initialized commands.
TEST_F(dmRenderScriptTest, SynchronousCommandsUseFrameStorage)
{
    const char* script =
        "function init(self) self.frame = 0 end\n"
        "function update(self)\n"
        "    self.frame = self.frame + 1\n"
        "    if self.frame == 2 then return end\n"
        "    local matrix = vmath.matrix4_translation(vmath.vector3(self.frame, 0, 0))\n"
        "    render.set_view(matrix)\n"
        "    matrix.m03 = 99\n"
        "    matrix = nil\n"
        "    collectgarbage('collect')\n"
        "end\n";
    dmRender::HRenderScript render_script = dmRender::NewRenderScript(m_Context, LuaSourceFromString(script));
    dmRender::HRenderScriptInstance instance = dmRender::NewRenderScriptInstance(m_Context, render_script);
    ASSERT_EQ(dmRender::RENDER_SCRIPT_RESULT_OK, dmRender::InitRenderScriptInstance(instance));
    ASSERT_EQ((dmRender::HRenderFrameStorage)0, instance->m_ScratchFrame);
    const void* first_commands = 0;
    for (uint32_t frame = 1; frame <= 3; ++frame)
    {
        ASSERT_EQ(dmRender::RENDER_SCRIPT_RESULT_OK, dmRender::UpdateRenderScriptInstance(instance, 0.0f));
        const dmRender::RenderFrameView& view = *dmRender::GetRenderFrameView(instance->m_ScratchFrame);
        ASSERT_EQ(frame == 2 ? 1.0f : (float)frame, dmRender::GetViewMatrix(m_Context).getTranslation().getX());
        if (frame == 2)
        {
            ASSERT_EQ(0u, view.m_Usage.m_TableCount);
            ASSERT_EQ(0u, instance->m_CommandBuffer.Size());
        }
        else
        {
            ASSERT_EQ(2u, view.m_Usage.m_TableCount);
            ASSERT_EQ(1u, view.m_Tables[0].m_Count);
            ASSERT_EQ((const void*)instance->m_CommandBuffer.Begin(), view.m_Tables[0].m_Data);
            ASSERT_EQ((uint64_t)sizeof(Matrix4), view.m_Usage.m_CopiedBytes);
            if (frame == 1)
            {
                first_commands = view.m_Tables[0].m_Data;
            }
            else
            {
                ASSERT_EQ(first_commands, view.m_Tables[0].m_Data);
            }
        }
    }
    dmRender::DeleteRenderScriptInstance(instance);
    dmRender::DeleteRenderScript(m_Context, render_script);
}

// The synchronous wrapper must reject partial commands on Lua failure and recover on the next update.
TEST_F(dmRenderScriptTest, SynchronousFailureCancelsPartialFrame)
{
    const char* script =
        "function update(self)\n"
        "    self.attempt = (self.attempt or 0) + 1\n"
        "    render.set_view(vmath.matrix4_translation(vmath.vector3(9, 0, 0)))\n"
        "    if self.attempt == 1 then error('cancel synchronous frame') end\n"
        "end\n";
    dmRender::HRenderScript render_script = dmRender::NewRenderScript(m_Context, LuaSourceFromString(script));
    dmRender::HRenderScriptInstance instance = dmRender::NewRenderScriptInstance(m_Context, render_script);
    ASSERT_EQ(dmRender::RENDER_SCRIPT_RESULT_FAILED, dmRender::UpdateRenderScriptInstance(instance, 0.0f));
    ASSERT_EQ(0.0f, dmRender::GetViewMatrix(m_Context).getTranslation().getX());
    ASSERT_EQ(0u, instance->m_CommandBuffer.Size());
    ASSERT_EQ((const dmRender::RenderFrameView*)0, dmRender::GetRenderFrameView(instance->m_ScratchFrame));
    ASSERT_EQ(dmRender::RENDER_SCRIPT_RESULT_OK, dmRender::UpdateRenderScriptInstance(instance, 0.0f));
    ASSERT_EQ(9.0f, dmRender::GetViewMatrix(m_Context).getTranslation().getX());
    dmRender::DeleteRenderScriptInstance(instance);
    dmRender::DeleteRenderScript(m_Context, render_script);
}

// Unifying command recording must not replay init, message, or reload commands at the update boundary.
TEST_F(dmRenderScriptTest, LifecycleCommandsAreDiscardedBeforeUpdate)
{
    const char* script =
        "function init(self) render.set_view(vmath.matrix4_translation(vmath.vector3(9, 0, 0))) end\n"
        "function on_message(self) render.set_view(vmath.matrix4_translation(vmath.vector3(8, 0, 0))) end\n"
        "function on_reload(self) render.set_view(vmath.matrix4_translation(vmath.vector3(7, 0, 0))) end\n"
        "function update(self) end\n";
    dmRender::HRenderScript render_script = dmRender::NewRenderScript(m_Context, LuaSourceFromString(script));
    dmRender::HRenderScriptInstance instance = dmRender::NewRenderScriptInstance(m_Context, render_script);
    ASSERT_EQ(dmRender::RENDER_SCRIPT_RESULT_OK, dmRender::InitRenderScriptInstance(instance));
    dmMessage::URL receiver;
    dmMessage::ResetURL(&receiver);
    ASSERT_EQ(dmMessage::RESULT_OK, dmMessage::GetSocket(dmRender::RENDER_SOCKET_NAME, &receiver.m_Socket));
    ASSERT_EQ(dmMessage::RESULT_OK, dmMessage::Post(0, &receiver, dmHashString64("discard"), 0, 0, 0, 0, 0));
    ASSERT_EQ(dmRender::RENDER_SCRIPT_RESULT_OK, dmRender::DispatchRenderScriptInstance(instance));
    dmRender::OnReloadRenderScriptInstance(instance);
    ASSERT_EQ(3u, instance->m_CommandBuffer.Size());
    ASSERT_EQ(0.0f, dmRender::GetViewMatrix(m_Context).getTranslation().getX());
    ASSERT_EQ(dmRender::RENDER_SCRIPT_RESULT_OK, dmRender::UpdateRenderScriptInstance(instance, 0.0f));
    ASSERT_EQ(0u, instance->m_CommandBuffer.Size());
    ASSERT_EQ(0.0f, dmRender::GetViewMatrix(m_Context).getTranslation().getX());
    dmRender::DeleteRenderScriptInstance(instance);
    dmRender::DeleteRenderScript(m_Context, render_script);
}

// Every external frame retains the declared owner before Lua, even when material bindings are inherited.
TEST_F(dmRenderScriptTest, ExternalFramesRetainScriptResourceOwner)
{
    const char* script =
        "resource_capture_updates = 0\n"
        "function update(self)\n"
        "    resource_capture_updates = resource_capture_updates + 1\n"
        "    assert(resource_capture_count == resource_capture_updates)\n"
        "    if resource_capture_updates == 1 then render.enable_material('owner') end\n"
        "end\n";
    dmRender::HRenderScript render_script = dmRender::NewRenderScript(m_Context, LuaSourceFromString(script));
    dmRender::HRenderScriptInstance instance = dmRender::NewRenderScriptInstance(m_Context, render_script);
    dmRender::AddRenderScriptInstanceRenderResource(instance, "owner", (uint64_t)m_FontMaterial, dmRender::RENDER_RESOURCE_TYPE_MATERIAL);

    ScriptResourceOwner owner = {};
    ScriptResourceCaptureProbe probe;
    SetScriptResourceCaptureProbe(m_Context, instance, &probe, &owner);
    const dmRender::RenderFrameLimits component_limits = {};
    dmRender::RenderFrameLimits limits;
    ASSERT_EQ(dmRender::RENDER_FRAME_OK, dmRender::CalculateRenderFrameLimits(m_Context, component_limits, &limits));
    dmRender::HRenderFrameStorage frames[2];

    for (uint32_t i = 0; i < 2; ++i)
    {
        frames[i] = dmRender::NewRenderFrame(limits, false);
        ASSERT_NE((dmRender::HRenderFrameStorage)0, frames[i]);
        dmRender::BeginRenderFrame(frames[i], i + 1);
        ASSERT_EQ(dmRender::RENDER_FRAME_OK, dmRender::RecordRenderScriptInstance(instance, 0.0f, frames[i]));
        ASSERT_EQ(dmRender::RENDER_FRAME_OK, dmRender::SealRenderFrame(frames[i]));

        const dmRender::RenderFrameView& view = *dmRender::GetRenderFrameView(frames[i]);
        ASSERT_EQ(1u, view.m_Usage.m_ReferenceCount);
        ASSERT_EQ(i + 1, probe.m_Captures);
        ASSERT_EQ(i + 1, owner.m_References);
        ASSERT_EQ(i + 1, GetScriptResourceUpdateCount(probe.m_LuaState));
        const dmRender::Command* enable = FindRecordedCommand(view, dmRender::COMMAND_TYPE_ENABLE_MATERIAL, 0);
        ASSERT_EQ(i == 0, enable != 0);
        dmRender::ConsumeRenderCommands(m_Context, view);
        ASSERT_EQ(m_FontMaterial, dmRender::GetContextMaterial(m_Context));
    }

    dmRender::DeleteRenderScriptInstance(instance);
    dmRender::DeleteRenderScript(m_Context, render_script);
    ASSERT_EQ(2u, owner.m_References);
    ASSERT_EQ(0u, probe.m_Releases);

    dmRender::ResetRenderFrame(frames[0]);
    ASSERT_EQ(1u, owner.m_References);
    dmRender::ResetRenderFrame(frames[1]);
    ASSERT_EQ(0u, owner.m_References);
    ASSERT_EQ(2u, probe.m_Releases);
    dmRender::DeleteRenderFrame(frames[0]);
    dmRender::DeleteRenderFrame(frames[1]);
    ASSERT_EQ(2u, probe.m_Releases);
}

// A failed ownership capture rejects the whole frame before Lua side effects, then permits a later retry.
TEST_F(dmRenderScriptTest, ResourceCaptureFailurePrecedesLuaUpdate)
{
    const char* script =
        "resource_capture_updates = 0\n"
        "function update(self) resource_capture_updates = resource_capture_updates + 1 end\n";
    dmRender::HRenderScript render_script = dmRender::NewRenderScript(m_Context, LuaSourceFromString(script));
    dmRender::HRenderScriptInstance instance = dmRender::NewRenderScriptInstance(m_Context, render_script);
    ScriptResourceOwner owner = {};
    ScriptResourceCaptureProbe probe;
    SetScriptResourceCaptureProbe(m_Context, instance, &probe, &owner);
    probe.m_Result = dmRender::RENDER_FRAME_INVALID_ARGUMENT;

    const dmRender::RenderFrameLimits limits = { 0, 0, 1 };
    dmRender::HRenderFrameStorage frame = dmRender::NewRenderFrame(limits, false);
    dmRender::BeginRenderFrame(frame, 1);
    ASSERT_EQ(dmRender::RENDER_FRAME_INVALID_ARGUMENT, dmRender::RecordRenderScriptInstance(instance, 0.0f, frame));
    ASSERT_EQ(dmRender::RENDER_FRAME_INVALID_ARGUMENT, dmRender::SealRenderFrame(frame));
    ASSERT_EQ(0u, GetScriptResourceUpdateCount(probe.m_LuaState));
    ASSERT_EQ(0u, owner.m_References);
    ASSERT_EQ(0u, instance->m_CommandBuffer.Size());
    ASSERT_EQ((dmRender::HRenderFrameStorage)0, instance->m_RecordingFrame);
    dmRender::ResetRenderFrame(frame);

    probe.m_Result = dmRender::RENDER_FRAME_OK;
    dmRender::BeginRenderFrame(frame, 2);
    ASSERT_EQ(dmRender::RENDER_FRAME_OK, dmRender::RecordRenderScriptInstance(instance, 0.0f, frame));
    ASSERT_EQ(dmRender::RENDER_FRAME_OK, dmRender::SealRenderFrame(frame));
    ASSERT_EQ(2u, probe.m_Captures);
    ASSERT_EQ(1u, GetScriptResourceUpdateCount(probe.m_LuaState));
    ASSERT_EQ(1u, owner.m_References);

    dmRender::DeleteRenderFrame(frame);
    ASSERT_EQ(1u, probe.m_Releases);
    ASSERT_EQ(0u, owner.m_References);
    dmRender::DeleteRenderScriptInstance(instance);
    dmRender::DeleteRenderScript(m_Context, render_script);
}

// Reference-budget exhaustion leaves the rejected reference with the callback and does not run Lua.
TEST_F(dmRenderScriptTest, ResourceCaptureRollsBackRejectedReference)
{
    const char* script =
        "resource_capture_updates = 0\n"
        "function update(self) resource_capture_updates = resource_capture_updates + 1 end\n";
    dmRender::HRenderScript render_script = dmRender::NewRenderScript(m_Context, LuaSourceFromString(script));
    dmRender::HRenderScriptInstance instance = dmRender::NewRenderScriptInstance(m_Context, render_script);
    ScriptResourceOwner owner = {};
    ScriptResourceCaptureProbe probe;
    SetScriptResourceCaptureProbe(m_Context, instance, &probe, &owner);

    const dmRender::RenderFrameLimits limits = {};
    dmRender::HRenderFrameStorage frame = dmRender::NewRenderFrame(limits, false);
    dmRender::BeginRenderFrame(frame, 1);
    ASSERT_EQ(dmRender::RENDER_FRAME_CAPACITY_EXCEEDED, dmRender::RecordRenderScriptInstance(instance, 0.0f, frame));
    ASSERT_EQ(dmRender::RENDER_FRAME_CAPACITY_EXCEEDED, dmRender::SealRenderFrame(frame));
    ASSERT_EQ(0u, GetScriptResourceUpdateCount(probe.m_LuaState));
    ASSERT_EQ(1u, probe.m_Captures);
    ASSERT_EQ(1u, probe.m_Rollbacks);
    ASSERT_EQ(1u, probe.m_Releases);
    ASSERT_EQ(0u, owner.m_References);
    ASSERT_EQ(0u, dmRender::GetRenderFrameUsage(frame).m_ReferenceCount);

    dmRender::ResetRenderFrame(frame);
    dmRender::DeleteRenderFrame(frame);
    ASSERT_EQ(1u, probe.m_Releases);
    dmRender::DeleteRenderScriptInstance(instance);
    dmRender::DeleteRenderScript(m_Context, render_script);
}

// Lua failure after successful capture keeps the adopted owner alive until whole-frame cancellation.
TEST_F(dmRenderScriptTest, LuaFailureReleasesCapturedOwnerOnReset)
{
    const char* script = "function update(self) error('failure after resource capture') end\n";
    dmRender::HRenderScript render_script = dmRender::NewRenderScript(m_Context, LuaSourceFromString(script));
    dmRender::HRenderScriptInstance instance = dmRender::NewRenderScriptInstance(m_Context, render_script);
    ScriptResourceOwner owner = {};
    ScriptResourceCaptureProbe probe;
    SetScriptResourceCaptureProbe(m_Context, instance, &probe, &owner);

    const dmRender::RenderFrameLimits limits = { 0, 0, 1 };
    dmRender::HRenderFrameStorage frame = dmRender::NewRenderFrame(limits, false);
    dmRender::BeginRenderFrame(frame, 1);
    ASSERT_EQ(dmRender::RENDER_FRAME_INVALID_ARGUMENT, dmRender::RecordRenderScriptInstance(instance, 0.0f, frame));
    ASSERT_EQ(1u, owner.m_References);
    ASSERT_EQ(0u, probe.m_Releases);
    dmRender::DeleteRenderScriptInstance(instance);
    dmRender::DeleteRenderScript(m_Context, render_script);
    ASSERT_EQ(1u, owner.m_References);

    dmRender::ResetRenderFrame(frame);
    ASSERT_EQ(0u, owner.m_References);
    ASSERT_EQ(1u, probe.m_Releases);
    dmRender::DeleteRenderFrame(frame);
}

// Direct synchronous scratch updates borrow their caller's ownership and must not retain their own owner.
TEST_F(dmRenderScriptTest, SynchronousScratchSkipsResourceCapture)
{
    const char* script =
        "resource_capture_updates = 0\n"
        "function update(self)\n"
        "    resource_capture_updates = resource_capture_updates + 1\n"
        "    render.set_view(vmath.matrix4_translation(vmath.vector3(resource_capture_updates, 0, 0)))\n"
        "end\n";
    dmRender::HRenderScript render_script = dmRender::NewRenderScript(m_Context, LuaSourceFromString(script));
    dmRender::HRenderScriptInstance instance = dmRender::NewRenderScriptInstance(m_Context, render_script);
    ScriptResourceOwner owner = {};
    ScriptResourceCaptureProbe probe;
    SetScriptResourceCaptureProbe(m_Context, instance, &probe, &owner);
    probe.m_Result = dmRender::RENDER_FRAME_INVALID_ARGUMENT;

    for (uint32_t i = 0; i < 2; ++i)
    {
        ASSERT_EQ(dmRender::RENDER_SCRIPT_RESULT_OK, dmRender::UpdateRenderScriptInstance(instance, 0.0f));
        ASSERT_EQ(i + 1, GetScriptResourceUpdateCount(probe.m_LuaState));
        ASSERT_EQ((float)(i + 1), dmRender::GetViewMatrix(m_Context).getTranslation().getX());
        ASSERT_EQ(0u, dmRender::GetRenderFrameUsage(instance->m_ScratchFrame).m_ReferenceCount);
    }

    ASSERT_EQ(0u, probe.m_Captures);
    ASSERT_EQ(0u, owner.m_References);
    dmRender::DeleteRenderScriptInstance(instance);
    dmRender::DeleteRenderScript(m_Context, render_script);
    ASSERT_EQ(0u, probe.m_Releases);
}

// Target reload refreshes attachment aliases once, clears removed attachments and preserves unrelated textures.
TEST_F(dmRenderScriptTest, RefreshTargetRemapsInheritedAttachmentTextures)
{
    const dmGraphics::HTexture previous[] = { 11, 22, 33, 0 };
    const dmGraphics::HTexture textures[] = { 22, 44, 0, 55 };
    dmRender::SetTextureBindingByUnit(m_Context, 0, previous[0]);
    dmRender::SetTextureBindingByUnit(m_Context, 1, previous[1]);
    dmRender::SetTextureBindingByUnit(m_Context, 2, previous[2]);
    dmRender::SetTextureBindingByUnit(m_Context, 3, 66);
    dmRender::SetTextureBindingByUnit(m_Context, 4, 0);
    m_Context->m_TextureBindTable[0].m_Samplerhash = dmHashString64("retained_sampler");
    m_Context->m_TextureBindTable[2].m_Samplerhash = dmHashString64("removed_sampler");

    dmRender::RefreshRenderTargetTextureBindings(m_Context, previous, textures, DM_ARRAY_SIZE(textures));
    ASSERT_EQ(textures[0], m_Context->m_TextureBindTable[0].m_Texture);
    ASSERT_EQ(dmHashString64("retained_sampler"), m_Context->m_TextureBindTable[0].m_Samplerhash);
    ASSERT_EQ(textures[1], m_Context->m_TextureBindTable[1].m_Texture);
    ASSERT_EQ((dmGraphics::HTexture)0, m_Context->m_TextureBindTable[2].m_Texture);
    ASSERT_EQ((dmhash_t)0, m_Context->m_TextureBindTable[2].m_Samplerhash);
    ASSERT_EQ((dmGraphics::HTexture)66, m_Context->m_TextureBindTable[3].m_Texture);
    ASSERT_EQ((dmGraphics::HTexture)0, m_Context->m_TextureBindTable[4].m_Texture);

    m_Context->m_TextureBindTable.SetSize(0);
}

// Resource destruction clears only matching compute and texture bindings, preserving unrelated state.
TEST_F(dmRenderScriptTest, ClearDestroyedResourceBindings)
{
    dmRender::HComputeProgram unrelated = dmRender::NewComputeProgram(m_Context, m_ComputeProgram);
    m_Context->m_ComputeProgram = m_Compute;
    m_Context->m_Material = m_FontMaterial;
    dmRender::SetTextureBindingByHash(m_Context, dmHashString64("removed"), 11);
    dmRender::SetTextureBindingByUnit(m_Context, 1, 22);
    const dmGraphics::HTexture textures[] = { 11, 0 };

    dmRender::ClearRenderResourceBindings(m_Context, dmRender::RENDER_RESOURCE_TYPE_COMPUTE, (uint64_t)unrelated, 0, 0);
    ASSERT_EQ(m_Compute, m_Context->m_ComputeProgram);
    dmRender::ClearRenderResourceBindings(m_Context, dmRender::RENDER_RESOURCE_TYPE_COMPUTE, (uint64_t)m_Compute, 0, 0);
    ASSERT_EQ((dmRender::HComputeProgram)0, m_Context->m_ComputeProgram);
    ASSERT_EQ(m_FontMaterial, dmRender::GetContextMaterial(m_Context));

    dmRender::ClearRenderResourceBindings(m_Context, dmRender::RENDER_RESOURCE_TYPE_RENDER_TARGET, 0, textures, DM_ARRAY_SIZE(textures));
    ASSERT_EQ((dmGraphics::HTexture)0, m_Context->m_TextureBindTable[0].m_Texture);
    ASSERT_EQ((dmhash_t)0, m_Context->m_TextureBindTable[0].m_Samplerhash);
    ASSERT_EQ((dmGraphics::HTexture)22, m_Context->m_TextureBindTable[1].m_Texture);
    ASSERT_EQ(m_FontMaterial, dmRender::GetContextMaterial(m_Context));

    m_Context->m_Material = 0;
    dmRender::DeleteComputeProgram(m_Context, unrelated);
}

// Metadata and a full configured draw buffer must fit without allocating dynamic storage.
TEST_F(dmRenderScriptTest, DerivedLimitsRecordFullCommandCapacity)
{
    const uint32_t command_capacities[] = { 1024, 2048 };
    for (uint32_t capacity_index = 0; capacity_index < 2; ++capacity_index)
    {
        const uint32_t command_capacity = command_capacities[capacity_index];
        m_Context->m_Recording.m_RenderScriptContext.m_CommandBufferSize = command_capacity;
        char script[512];
        dmSnPrintf(script, sizeof(script),
                   "function update(self)\n"
                   "    local pred = render.predicate({'tag'})\n"
                   "    for i = 1, %u do render.draw(pred) end\n"
                   "end\n", command_capacity);
        dmRender::HRenderScript render_script = dmRender::NewRenderScript(m_Context, LuaSourceFromString(script));
        dmRender::HRenderScriptInstance instance = dmRender::NewRenderScriptInstance(m_Context, render_script);
        ASSERT_EQ(command_capacity, instance->m_CommandCapacity);

        // An odd-sized component payload also exercises alignment between producer inputs.
        const char component_data[37] = {};
        const dmRender::RenderFrameLimits component_limits = { sizeof(component_data), 1, 0 };
        dmRender::RenderFrameLimits limits;
        ASSERT_EQ(dmRender::RENDER_FRAME_OK, dmRender::CalculateRenderFrameLimits(m_Context, component_limits, &limits));
        dmRender::HRenderFrameStorage frame = dmRender::NewRenderFrame(limits, false);
        ASSERT_NE((dmRender::HRenderFrameStorage)0, frame);
        dmRender::BeginRenderFrame(frame, capacity_index + 1);
        uint32_t component_table;
        ASSERT_EQ(dmRender::RENDER_FRAME_OK, dmRender::CopyRenderFrameTable(frame, 1, sizeof(component_data), 1, 1, component_data, &component_table));
        ASSERT_EQ(dmRender::RENDER_FRAME_OK, dmRender::RecordRenderFrameInfo(frame, dmRender::GetRenderFrameInfo(m_Context)));
        ASSERT_EQ(dmRender::RENDER_FRAME_OK, dmRender::RecordRenderScriptInstance(instance, 0.0f, frame));
        ASSERT_EQ(dmRender::RENDER_FRAME_OK, dmRender::SealRenderFrame(frame));

        const dmRender::RenderFrameView& view = *dmRender::GetRenderFrameView(frame);
        const dmRender::Command* last_draw = FindRecordedCommand(view, dmRender::COMMAND_TYPE_DRAW, command_capacity - 1);
        ASSERT_NE((const dmRender::Command*)0, last_draw);
        ASSERT_EQ(dmRender::RENDER_COMMAND_CAMERA_NONE, last_draw->m_Operands[4]);
        ASSERT_EQ((const dmRender::Command*)0, FindRecordedCommand(view, dmRender::COMMAND_TYPE_DRAW, command_capacity));
        ASSERT_EQ(command_capacity + 3, view.m_Usage.m_TableCount);
        ASSERT_EQ((uint64_t)0, view.m_Usage.m_DynamicPayloadBytes);
        ASSERT_EQ(0u, view.m_Usage.m_DynamicAllocationCount);
        ASSERT_EQ(0u, instance->m_CommandBuffer.Size());

        dmRender::DeleteRenderFrame(frame);
        dmRender::DeleteRenderScriptInstance(instance);
        dmRender::DeleteRenderScript(m_Context, render_script);
    }
}

// graphics.max_render_commands sets the capacity: a frame that fills it records, one more command drops the frame.
TEST_F(dmRenderScriptTest, ConfiguredCommandCapacityBoundary)
{
    ASSERT_EQ(1024u, dmRender::RenderContextParams().m_CommandBufferSize);
    ASSERT_EQ(1024u, m_Context->m_Recording.m_RenderScriptContext.m_CommandBufferSize);

    const uint32_t command_capacity = 1100;
    m_Context->m_Recording.m_RenderScriptContext.m_CommandBufferSize = command_capacity;
    const uint32_t draw_counts[] = { command_capacity, command_capacity + 1 };
    for (uint32_t count_index = 0; count_index < 2; ++count_index)
    {
        const uint32_t draw_count = draw_counts[count_index];
        char script[512];
        dmSnPrintf(script, sizeof(script),
                   "function update(self)\n"
                   "    local pred = render.predicate({'tag'})\n"
                   "    for i = 1, %u do render.draw(pred) end\n"
                   "end\n", draw_count);
        dmRender::HRenderScript render_script = dmRender::NewRenderScript(m_Context, LuaSourceFromString(script));
        dmRender::HRenderScriptInstance instance = dmRender::NewRenderScriptInstance(m_Context, render_script);
        ASSERT_EQ(command_capacity, instance->m_CommandCapacity);

        dmRender::RenderFrameLimits limits;
        ASSERT_EQ(dmRender::RENDER_FRAME_OK, dmRender::CalculateRenderFrameLimits(m_Context, dmRender::RenderFrameLimits(), &limits));
        dmRender::HRenderFrameStorage frame = dmRender::NewRenderFrame(limits, false);
        ASSERT_NE((dmRender::HRenderFrameStorage)0, frame);
        dmRender::BeginRenderFrame(frame, count_index + 1);
        ASSERT_EQ(dmRender::RENDER_FRAME_OK, dmRender::RecordRenderFrameInfo(frame, dmRender::GetRenderFrameInfo(m_Context)));

        const dmRender::RenderFrameResult expected = draw_count <= command_capacity ? dmRender::RENDER_FRAME_OK : dmRender::RENDER_FRAME_CAPACITY_EXCEEDED;
        ASSERT_EQ(expected, dmRender::RecordRenderScriptInstance(instance, 0.0f, frame));
        ASSERT_EQ(expected, dmRender::SealRenderFrame(frame));
        if (expected == dmRender::RENDER_FRAME_OK)
        {
            const dmRender::RenderFrameView& view = *dmRender::GetRenderFrameView(frame);
            ASSERT_NE((const dmRender::Command*)0, FindRecordedCommand(view, dmRender::COMMAND_TYPE_DRAW, command_capacity - 1));
        }
        else
        {
            ASSERT_EQ((const dmRender::RenderFrameView*)0, dmRender::GetRenderFrameView(frame));
        }

        dmRender::DeleteRenderFrame(frame);
        dmRender::DeleteRenderScriptInstance(instance);
        dmRender::DeleteRenderScript(m_Context, render_script);
    }
}

// A full pass grows constants beyond 512 KiB while preserving all earlier camera and operand copies.
// An odd-sized component prefix exercises alignment and the derived fixed-storage padding budget.
TEST_F(dmRenderScriptTest, DerivedLimitsRecordFullOperandCapacity)
{
    const uint32_t command_capacity = 1024;
    m_Context->m_Recording.m_RenderScriptContext.m_CommandBufferSize = command_capacity;
    dmRender::HRenderCamera camera = dmRender::NewRenderCamera(m_Context);
    dmRender::RenderCamera* camera_data = m_Context->m_Recording.m_RenderCameras.Get(camera);
    camera_data->m_View = Matrix4::translation(Vector3(7, 0, 0));
    camera_data->m_Projection = Matrix4::identity();
    camera_data->m_ViewProjection = camera_data->m_View;
    camera_data->m_Dirty = 0;

    char script[1024];
    dmSnPrintf(script, sizeof(script),
               "function update(self)\n"
               "    local pred = render.predicate({'tag'})\n"
               "    local cb = render.constant_buffer()\n"
               "    cb.tint = {}\n"
               "    local matrix = vmath.matrix4()\n"
               "    render.set_camera(camera.get_cameras()[1], {use_frustum = true})\n"
               "    for i = 1, %u do\n"
               "        cb.tint[1] = vmath.vector4(i, 0, 0, 1)\n"
               "        cb.tint[32] = vmath.vector4(i + 0.5, 0, 0, 1)\n"
               "        matrix.m03 = i\n"
               "        render.draw(pred, {constants = cb, frustum = matrix})\n"
               "    end\n"
               "    cb.tint[1] = vmath.vector4(-1)\n"
               "    cb.tint[32] = vmath.vector4(-2)\n"
               "    matrix.m03 = -1\n"
               "    pred, cb, matrix = nil, nil, nil\n"
               "    collectgarbage('collect')\n"
               "end\n", command_capacity - 1);
    dmRender::HRenderScript render_script = dmRender::NewRenderScript(m_Context, LuaSourceFromString(script));
    dmRender::HRenderScriptInstance instance = dmRender::NewRenderScriptInstance(m_Context, render_script);
    ASSERT_EQ(command_capacity, instance->m_CommandCapacity);
    const char component_data[37] = {};
    const dmRender::RenderFrameLimits component_limits = { sizeof(component_data), 1, 0 };
    dmRender::RenderFrameLimits limits;
    ASSERT_EQ(dmRender::RENDER_FRAME_OK, dmRender::CalculateRenderFrameLimits(m_Context, component_limits, &limits));
    dmRender::HRenderFrameStorage frame = dmRender::NewRenderFrame(limits, false);
    ASSERT_NE((dmRender::HRenderFrameStorage)0, frame);
    dmRender::BeginRenderFrame(frame, 1);
    uint32_t component_table;
    ASSERT_EQ(dmRender::RENDER_FRAME_OK, dmRender::CopyRenderFrameTable(frame, 1, sizeof(component_data), 1, 1, component_data, &component_table));
    ASSERT_EQ(dmRender::RENDER_FRAME_OK, dmRender::RecordRenderFrameInfo(frame, dmRender::GetRenderFrameInfo(m_Context)));
    ASSERT_EQ(dmRender::RENDER_FRAME_OK, dmRender::RecordRenderScriptInstance(instance, 0.0f, frame));
    ASSERT_EQ(dmRender::RENDER_FRAME_OK, dmRender::SealRenderFrame(frame));

    camera_data->m_View = Matrix4::identity();
    dmRender::DeleteRenderCamera(m_Context, camera);
    dmRender::DeleteRenderScriptInstance(instance);
    dmRender::DeleteRenderScript(m_Context, render_script);
    lua_gc(m_Context->m_Recording.m_RenderScriptContext.m_LuaState, LUA_GCCOLLECT, 0);

    const dmRender::RenderFrameView& view = *dmRender::GetRenderFrameView(frame);
    ASSERT_EQ(4 * (command_capacity - 1) + 4, view.m_Usage.m_TableCount);
    ASSERT_GT(view.m_Usage.m_DynamicPayloadBytes, (uint64_t)512 * 1024);
    ASSERT_GT(view.m_Usage.m_DynamicAllocationCount, 1u);
    ASSERT_EQ((const dmRender::Command*)0, FindRecordedCommand(view, dmRender::COMMAND_TYPE_DRAW, command_capacity - 1));
    const dmRender::Command* set_camera = FindRecordedCommand(view, dmRender::COMMAND_TYPE_SET_RENDER_CAMERA_SNAPSHOT, 0);
    ASSERT_NE((const dmRender::Command*)0, set_camera);
    const dmRender::RenderCommandCamera* selected_camera = GetRecordedCamera(view, set_camera->m_Operands[0]);
    ASSERT_NE((const dmRender::RenderCommandCamera*)0, selected_camera);
    ASSERT_EQ((uintptr_t)0, (uintptr_t)selected_camera % alignof(dmRender::RenderCommandCamera));
    ASSERT_EQ(7.0f, selected_camera->m_View.getTranslation().getX());
    ASSERT_TRUE(selected_camera->m_UseFrustum);
    for (uint32_t i = 0; i < command_capacity - 1; ++i)
    {
        const dmRender::Command* draw = FindRecordedCommand(view, dmRender::COMMAND_TYPE_DRAW, i);
        ASSERT_NE((const dmRender::Command*)0, draw);
        ASSERT_EQ((uintptr_t)0, (uintptr_t)draw % alignof(dmRender::Command));
        ASSERT_EQ((uintptr_t)0, (uintptr_t)draw->m_Operands[0] % alignof(dmRender::Predicate));
        ASSERT_EQ((uintptr_t)0, (uintptr_t)draw->m_Operands[2] % alignof(dmRender::FrustumOptions));
        const dmRender::RenderCommandCamera* draw_camera = GetRecordedCamera(view, draw->m_Operands[4]);
        ASSERT_NE((const dmRender::RenderCommandCamera*)0, draw_camera);
        ASSERT_EQ((uintptr_t)0, (uintptr_t)draw_camera % alignof(dmRender::RenderCommandCamera));
        ASSERT_EQ(7.0f, draw_camera->m_View.getTranslation().getX());
        ASSERT_TRUE(draw_camera->m_UseFrustum);
        ASSERT_EQ(1u, ((const dmRender::Predicate*)draw->m_Operands[0])->m_TagCount);
        ASSERT_EQ((float)i + 1.0f, ((const dmRender::FrustumOptions*)draw->m_Operands[2])->m_Matrix.getTranslation().getX());
        Vector4* values = 0;
        uint32_t value_count = 0;
        ASSERT_TRUE(dmRender::GetNamedConstant((dmRender::HNamedConstantBuffer)draw->m_Operands[1], dmHashString64("tint"), &values, &value_count));
        ASSERT_EQ(32u, value_count);
        ASSERT_EQ((float)i + 1.0f, values[0].getX());
        ASSERT_EQ((float)i + 1.5f, values[31].getX());
    }
    dmRender::DeleteRenderFrame(frame);
}

// Catching exhausted table storage cancels all commands and reset reuses already grown constant storage.
TEST_F(dmRenderScriptTest, CaughtTableOverflowCancelsAndReusesFrame)
{
    const char* script =
        "function update(self)\n"
        "    self.attempt = (self.attempt or 0) + 1\n"
        "    local pred = render.predicate({'tag'})\n"
        "    local cb = render.constant_buffer()\n"
        "    cb.tint = vmath.vector4(1)\n"
        "    render.set_view(vmath.matrix4_translation(vmath.vector3(9, 0, 0)))\n"
        "    render.draw(pred, {constants = cb})\n"
        "    if self.attempt == 1 then\n"
        "        assert(not pcall(render.draw, pred, {constants = cb}))\n"
        "        assert(not pcall(render.enable_state, graphics.STATE_BLEND))\n"
        "    end\n"
        "end\n";
    dmRender::HRenderScript render_script = dmRender::NewRenderScript(m_Context, LuaSourceFromString(script));
    dmRender::HRenderScriptInstance instance = dmRender::NewRenderScriptInstance(m_Context, render_script);
    // Metadata, view, predicate, constants and commands fit; a second draw exceeds the table limit.
    const dmRender::RenderFrameLimits limits = { 4096 + instance->m_CommandCapacity * (uint32_t)sizeof(dmRender::Command), 5, 1 };
    dmRender::HRenderFrameStorage frame = dmRender::NewRenderFrame(limits, false);
    dmRender::BeginRenderFrame(frame, 1);
    uint32_t released = 0;
    ASSERT_EQ(dmRender::RENDER_FRAME_OK, dmRender::AddRenderFrameReference(frame, &released, ReleaseRecordedScriptReference, 0));
    ASSERT_EQ(dmRender::RENDER_FRAME_OK, dmRender::RecordRenderFrameInfo(frame, dmRender::GetRenderFrameInfo(m_Context)));
    ASSERT_EQ(dmRender::RENDER_FRAME_CAPACITY_EXCEEDED, dmRender::RecordRenderScriptInstance(instance, 0.0f, frame));
    ASSERT_EQ(dmRender::RENDER_FRAME_CAPACITY_EXCEEDED, dmRender::SealRenderFrame(frame));
    ASSERT_EQ((const dmRender::RenderFrameView*)0, dmRender::GetRenderFrameView(frame));
    ASSERT_EQ(limits.m_MaxTables, dmRender::GetRenderFrameUsage(frame).m_TableCount);
    ASSERT_GT(dmRender::GetRenderFrameUsage(frame).m_DynamicPayloadBytes, (uint64_t)0);
    ASSERT_LT(dmRender::GetRenderFrameUsage(frame).m_PayloadBytes, limits.m_PayloadBytes);
    ASSERT_EQ(0.0f, dmRender::GetViewMatrix(m_Context).getTranslation().getX());
    ASSERT_EQ(0u, instance->m_CommandBuffer.Size());
    ASSERT_EQ((dmRender::HRenderFrameStorage)0, instance->m_RecordingFrame);
    ASSERT_EQ(0u, released);

    const uint64_t retained_capacity = dmRender::GetRenderFrameUsage(frame).m_DynamicPayloadCapacity;
    dmRender::ResetRenderFrame(frame);
    ASSERT_EQ(1u, released);
    ASSERT_EQ((uint64_t)0, dmRender::GetRenderFrameUsage(frame).m_DynamicPayloadBytes);
    ASSERT_EQ(retained_capacity, dmRender::GetRenderFrameUsage(frame).m_DynamicPayloadCapacity);
    dmRender::BeginRenderFrame(frame, 2);
    ASSERT_EQ(dmRender::RENDER_FRAME_OK, dmRender::RecordRenderFrameInfo(frame, dmRender::GetRenderFrameInfo(m_Context)));
    ASSERT_EQ(dmRender::RENDER_FRAME_OK, dmRender::RecordRenderScriptInstance(instance, 0.0f, frame));
    ASSERT_EQ(dmRender::RENDER_FRAME_OK, dmRender::SealRenderFrame(frame));
    ASSERT_EQ(0u, dmRender::GetRenderFrameUsage(frame).m_DynamicAllocationCount);
    ASSERT_EQ(retained_capacity, dmRender::GetRenderFrameUsage(frame).m_DynamicPayloadCapacity);
    dmRender::ConsumeRenderCommands(m_Context, *dmRender::GetRenderFrameView(frame));
    ASSERT_EQ(9.0f, dmRender::GetViewMatrix(m_Context).getTranslation().getX());

    dmRender::DeleteRenderFrame(frame);
    ASSERT_EQ(1u, released);
    dmRender::DeleteRenderScriptInstance(instance);
    dmRender::DeleteRenderScript(m_Context, render_script);
}

// Recording must copy each draw's operands before Lua changes or collects its userdata.
TEST_F(dmRenderScriptTest, RecordedInputsSurviveMutationAndGC)
{
    const char* script =
        "function update(self)\n"
        "    local pred = render.predicate({'tag'})\n"
        "    local cb = render.constant_buffer()\n"
        "    local matrix = vmath.matrix4_translation(vmath.vector3(7, 0, 0))\n"
        "    cb.tint = vmath.vector4(1, 0, 0, 1)\n"
        "    render.set_view(matrix)\n"
        "    render.draw(pred, {constants = cb, frustum = matrix})\n"
        "    matrix.m03 = 70\n"
        "    cb.tint = vmath.vector4(2, 0, 0, 1)\n"
        "    render.draw(pred, {constants = cb, frustum = matrix})\n"
        "    matrix.m03 = 700\n"
        "    cb.tint = vmath.vector4(3, 0, 0, 1)\n"
        "    pred, cb, matrix = nil, nil, nil\n"
        "    collectgarbage('collect')\n"
        "end\n";

    dmRender::HRenderScript render_script = dmRender::NewRenderScript(m_Context, LuaSourceFromString(script));
    dmRender::HRenderScriptInstance instance = dmRender::NewRenderScriptInstance(m_Context, render_script);
    const dmRender::RenderFrameLimits limits = { 8192 + instance->m_CommandCapacity * (uint32_t)sizeof(dmRender::Command), 64, 8 };
    dmRender::HRenderFrameStorage frame = dmRender::NewRenderFrame(limits, false);
    dmRender::BeginRenderFrame(frame, 1);

    ASSERT_EQ(dmRender::RENDER_FRAME_OK, dmRender::RecordRenderScriptInstance(instance, 0.0f, frame));
    ASSERT_EQ(dmRender::RENDER_FRAME_OK, dmRender::SealRenderFrame(frame));
    ASSERT_EQ(0.0f, dmRender::GetViewMatrix(m_Context).getTranslation().getX());

    dmRender::DeleteRenderScriptInstance(instance);
    dmRender::DeleteRenderScript(m_Context, render_script);
    lua_gc(m_Context->m_Recording.m_RenderScriptContext.m_LuaState, LUA_GCCOLLECT, 0);

    const dmRender::RenderFrameView& view = *dmRender::GetRenderFrameView(frame);
    const dmRender::Command* set_view = FindRecordedCommand(view, dmRender::COMMAND_TYPE_SET_VIEW, 0);
    ASSERT_NE((const dmRender::Command*)0, set_view);
    ASSERT_EQ(7.0f, ((const Matrix4*)set_view->m_Operands[0])->getTranslation().getX());

    for (uint32_t i = 0; i < 2; ++i)
    {
        const dmRender::Command* draw = FindRecordedCommand(view, dmRender::COMMAND_TYPE_DRAW, i);
        ASSERT_NE((const dmRender::Command*)0, draw);
        const dmRender::Predicate* predicate = (const dmRender::Predicate*)draw->m_Operands[0];
        ASSERT_EQ(1u, predicate->m_TagCount);
        ASSERT_EQ(dmHashString64("tag"), predicate->m_Tags[0]);

        Vector4* values = 0;
        uint32_t value_count = 0;
        ASSERT_TRUE(dmRender::GetNamedConstant((dmRender::HNamedConstantBuffer)draw->m_Operands[1], dmHashString64("tint"), &values, &value_count));
        ASSERT_EQ(1u, value_count);
        ASSERT_EQ((float)i + 1.0f, values[0].getX());

        const dmRender::FrustumOptions* frustum = (const dmRender::FrustumOptions*)draw->m_Operands[2];
        ASSERT_EQ(i == 0 ? 7.0f : 70.0f, frustum->m_Matrix.getTranslation().getX());
    }

    dmRender::ConsumeRenderCommands(m_Context, view);
    ASSERT_EQ(7.0f, dmRender::GetViewMatrix(m_Context).getTranslation().getX());
    dmRender::DeleteRenderFrame(frame);
}

// Reusing the producer's command array cannot overwrite an earlier accepted frame.
TEST_F(dmRenderScriptTest, RecordedFramesSurviveSubsequentUpdates)
{
    const char* script =
        "function update(self)\n"
        "    self.frame = (self.frame or 0) + 1\n"
        "    local pred = render.predicate({'tag'})\n"
        "    local cb = render.constant_buffer()\n"
        "    cb.tint = vmath.vector4(self.frame, 0, 0, 1)\n"
        "    render.set_view(vmath.matrix4_translation(vmath.vector3(self.frame, 0, 0)))\n"
        "    render.draw(pred, {constants = cb})\n"
        "end\n";

    dmRender::HRenderScript render_script = dmRender::NewRenderScript(m_Context, LuaSourceFromString(script));
    dmRender::HRenderScriptInstance instance = dmRender::NewRenderScriptInstance(m_Context, render_script);
    const dmRender::RenderFrameLimits limits = { 8192 + instance->m_CommandCapacity * (uint32_t)sizeof(dmRender::Command), 64, 8 };
    dmRender::HRenderFrameStorage frames[2];
    for (uint32_t i = 0; i < 2; ++i)
    {
        frames[i] = dmRender::NewRenderFrame(limits, false);
        dmRender::BeginRenderFrame(frames[i], i + 1);
        ASSERT_EQ(dmRender::RENDER_FRAME_OK, dmRender::RecordRenderScriptInstance(instance, 0.0f, frames[i]));
        ASSERT_EQ(dmRender::RENDER_FRAME_OK, dmRender::SealRenderFrame(frames[i]));
        ASSERT_EQ(0u, instance->m_CommandBuffer.Size());
    }

    dmRender::DeleteRenderScriptInstance(instance);
    dmRender::DeleteRenderScript(m_Context, render_script);
    lua_gc(m_Context->m_Recording.m_RenderScriptContext.m_LuaState, LUA_GCCOLLECT, 0);

    // Replay the first frame again after the second to verify immutable, reusable inputs.
    for (uint32_t i = 0; i < 3; ++i)
    {
        const uint32_t frame_index = i % 2;
        const dmRender::RenderFrameView& view = *dmRender::GetRenderFrameView(frames[frame_index]);
        const dmRender::Command* draw = FindRecordedCommand(view, dmRender::COMMAND_TYPE_DRAW, 0);
        ASSERT_NE((const dmRender::Command*)0, draw);

        Vector4* values = 0;
        uint32_t value_count = 0;
        ASSERT_TRUE(dmRender::GetNamedConstant((dmRender::HNamedConstantBuffer)draw->m_Operands[1], dmHashString64("tint"), &values, &value_count));
        ASSERT_EQ((float)frame_index + 1.0f, values[0].getX());

        dmRender::ConsumeRenderCommands(m_Context, view);
        ASSERT_EQ((float)frame_index + 1.0f, dmRender::GetViewMatrix(m_Context).getTranslation().getX());
    }

    dmRender::DeleteRenderFrame(frames[0]);
    dmRender::DeleteRenderFrame(frames[1]);
}

// A camera selected once supplies fresh snapshots on later updates, without replay reading the camera pool.
TEST_F(dmRenderScriptTest, RecordedCameraSelectionPersistsWithOwnedValues)
{
    dmRender::HRenderCamera camera = dmRender::NewRenderCamera(m_Context);
    dmRender::RenderCameraData camera_data = {};
    camera_data.m_Fov = 90.0f;
    camera_data.m_NearZ = 1.0f;
    camera_data.m_FarZ = 100.0f;
    camera_data.m_AspectRatio = 2.0f;
    camera_data.m_OrthographicZoom = 1.0f;
    dmRender::SetRenderCameraData(m_Context, camera, &camera_data);

    const char* script =
        "function update(self)\n"
        "    if not self.selected then\n"
        "        render.set_camera(camera.get_cameras()[1], {use_frustum = true})\n"
        "        self.selected = true\n"
        "    end\n"
        "    render.draw(render.predicate({'tag'}))\n"
        "end\n";
    dmRender::HRenderScript render_script = dmRender::NewRenderScript(m_Context, LuaSourceFromString(script));
    dmRender::HRenderScriptInstance instance = dmRender::NewRenderScriptInstance(m_Context, render_script);
    const dmRender::RenderFrameLimits limits = { 8192 + instance->m_CommandCapacity * (uint32_t)sizeof(dmRender::Command), 64, 8 };
    dmRender::HRenderFrameStorage frames[2];
    for (uint32_t i = 0; i < 2; ++i)
    {
        Point3 position((float)i + 1.0f, 0.0f, 0.0f);
        Quat rotation = Quat::identity();
        dmRender::UpdateRenderCamera(m_Context, camera, &position, &rotation);

        frames[i] = dmRender::NewRenderFrame(limits, false);
        dmRender::BeginRenderFrame(frames[i], i + 1);
        ASSERT_EQ(dmRender::RENDER_FRAME_OK, dmRender::RecordRenderScriptInstance(instance, 0.0f, frames[i]));
        ASSERT_EQ(dmRender::RENDER_FRAME_OK, dmRender::SealRenderFrame(frames[i]));
    }

    dmRender::DeleteRenderCamera(m_Context, camera);
    dmRender::DeleteRenderScriptInstance(instance);
    dmRender::DeleteRenderScript(m_Context, render_script);

    for (uint32_t i = 0; i < 2; ++i)
    {
        dmRender::ConsumeRenderCommands(m_Context, *dmRender::GetRenderFrameView(frames[i]));
        ASSERT_EQ(-((float)i + 1.0f), dmRender::GetViewMatrix(m_Context).getTranslation().getX());
        dmRender::DeleteRenderFrame(frames[i]);
    }
}

// Camera setters inside update must affect that draw, including a selection inherited from an earlier frame.
TEST_F(dmRenderScriptTest, RecordedDrawSnapshotsCameraAfterLuaEdits)
{
    dmRender::HRenderCamera camera = dmRender::NewRenderCamera(m_Context);
    dmRender::RenderCameraData camera_data = {};
    camera_data.m_Fov = 0.25f;
    camera_data.m_NearZ = 1.0f;
    camera_data.m_FarZ = 100.0f;
    camera_data.m_AspectRatio = 2.0f;
    dmRender::SetRenderCameraData(m_Context, camera, &camera_data);
    Point3 position(0.0f, 0.0f, 0.0f);
    Quat rotation = Quat::identity();
    dmRender::UpdateRenderCamera(m_Context, camera, &position, &rotation);

    const char* script =
        "function update(self)\n"
        "    local cam = camera.get_cameras()[1]\n"
        "    if not self.frame then render.set_camera(cam, {use_frustum = true}) end\n"
        "    self.frame = (self.frame or 0) + 1\n"
        "    camera.set_fov(cam, self.frame * 0.5)\n"
        "    render.draw(render.predicate({'tag'}))\n"
        "    camera.set_fov(cam, self.frame * 0.5 + 0.25)\n"
        "    render.draw_debug3d()\n"
        "    camera.set_fov(cam, 2)\n"
        "end\n";
    dmRender::HRenderScript render_script = dmRender::NewRenderScript(m_Context, LuaSourceFromString(script));
    dmRender::HRenderScriptInstance instance = dmRender::NewRenderScriptInstance(m_Context, render_script);
    const dmRender::RenderFrameLimits limits = { 8192 + instance->m_CommandCapacity * (uint32_t)sizeof(dmRender::Command), 64, 8 };
    dmRender::HRenderFrameStorage frames[2];
    for (uint32_t i = 0; i < 2; ++i)
    {
        frames[i] = dmRender::NewRenderFrame(limits, false);
        dmRender::BeginRenderFrame(frames[i], i + 1);
        ASSERT_EQ(dmRender::RENDER_FRAME_OK, dmRender::RecordRenderScriptInstance(instance, 0.0f, frames[i]));
        ASSERT_EQ(dmRender::RENDER_FRAME_OK, dmRender::SealRenderFrame(frames[i]));
    }

    dmRender::DeleteRenderCamera(m_Context, camera);
    dmRender::DeleteRenderScriptInstance(instance);
    dmRender::DeleteRenderScript(m_Context, render_script);

    for (uint32_t i = 0; i < 2; ++i)
    {
        const dmRender::RenderFrameView& view = *dmRender::GetRenderFrameView(frames[i]);
        const dmRender::Command* draw = FindRecordedCommand(view, dmRender::COMMAND_TYPE_DRAW, 0);
        const dmRender::Command* debug_draw = FindRecordedCommand(view, dmRender::COMMAND_TYPE_DRAW_DEBUG3D, 0);
        ASSERT_NE((const dmRender::Command*)0, draw);
        ASSERT_NE((const dmRender::Command*)0, debug_draw);

        Matrix4 expected_draw = Matrix4::perspective((float)(i + 1) * 0.5f, 2.0f, 1.0f, 100.0f);
        Matrix4 expected_debug = Matrix4::perspective((float)(i + 1) * 0.5f + 0.25f, 2.0f, 1.0f, 100.0f);
        const dmRender::RenderCommandCamera* draw_camera = GetRecordedCamera(view, draw->m_Operands[4]);
        const dmRender::RenderCommandCamera* debug_camera = GetRecordedCamera(view, debug_draw->m_Operands[4]);
        ASSERT_NE((const dmRender::RenderCommandCamera*)0, draw_camera);
        ASSERT_NE((const dmRender::RenderCommandCamera*)0, debug_camera);
        ASSERT_EQ(expected_draw.getElem(0, 0), draw_camera->m_Projection.getElem(0, 0));
        ASSERT_EQ(expected_debug.getElem(0, 0), debug_camera->m_Projection.getElem(0, 0));

        dmRender::ConsumeRenderCommands(m_Context, view);
        ASSERT_EQ(expected_debug.getElem(0, 0), m_Context->m_Projection.getElem(0, 0));
        dmRender::DeleteRenderFrame(frames[i]);
    }
}

// The render script is not updated while rendering is paused, e.g. by a lost graphics context, but still gets its
// messages. Verifies that commands recorded in on_message() are discarded then. Guards against a full command buffer
// failing on_message() during a long pause.
TEST_F(dmRenderScriptTest, MessageCommandsDiscardedWhileRenderPaused)
{
    const char* source = "function on_message(self) render.set_depth_mask(true) end\n";
    dmRender::HRenderScript script = dmRender::NewRenderScript(m_Context, LuaSourceFromString(source));
    dmRender::HRenderScriptInstance instance = dmRender::NewRenderScriptInstance(m_Context, script);
    dmMessage::URL receiver;
    dmMessage::ResetURL(&receiver);
    EXPECT_EQ(dmMessage::RESULT_OK, dmMessage::GetSocket(dmRender::RENDER_SOCKET_NAME, &receiver.m_Socket));

    dmRender::SetRenderPause(m_Context, 1);
    EXPECT_EQ(dmMessage::RESULT_OK, dmMessage::Post(0, &receiver, dmHashString64("paused"), 0, 0, 0, 0, 0));
    EXPECT_EQ(dmRender::RENDER_SCRIPT_RESULT_OK, dmRender::DispatchRenderScriptInstance(instance));
    EXPECT_EQ(0u, instance->m_CommandBuffer.Size());

    dmRender::SetRenderPause(m_Context, 0);
    EXPECT_EQ(dmMessage::RESULT_OK, dmMessage::Post(0, &receiver, dmHashString64("resumed"), 0, 0, 0, 0, 0));
    EXPECT_EQ(dmRender::RENDER_SCRIPT_RESULT_OK, dmRender::DispatchRenderScriptInstance(instance));
    EXPECT_EQ(1u, instance->m_CommandBuffer.Size());
    dmRender::DeleteRenderScriptInstance(instance);
    dmRender::DeleteRenderScript(m_Context, script);
}

// Message commands discarded at zero size must not change the camera or frustum inherited by the restored frame.
TEST_F(dmRenderScriptTest, ZeroSizeMessagesPreserveCameraSelection)
{
    dmRender::HRenderCamera camera = dmRender::NewRenderCamera(m_Context);
    dmRender::RenderCamera* camera_data = m_Context->m_Recording.m_RenderCameras.Get(camera);
    camera_data->m_View = Matrix4::translation(Vector3(7, 0, 0));
    camera_data->m_Projection = Matrix4::identity();
    camera_data->m_ViewProjection = camera_data->m_View;
    const char* source =
        "function update(self)\n"
        "    if not self.selected then\n"
        "        render.set_camera(camera.get_cameras()[1], {use_frustum = true})\n"
        "        self.selected = true\n"
        "    end\n"
        "    render.draw(render.predicate({'tag'}))\n"
        "end\n"
        "function on_message(self) render.set_camera() end\n";
    dmRender::HRenderScript script = dmRender::NewRenderScript(m_Context, LuaSourceFromString(source));
    dmRender::HRenderScriptInstance instance = dmRender::NewRenderScriptInstance(m_Context, script);
    EXPECT_EQ(dmRender::RENDER_SCRIPT_RESULT_OK, dmRender::UpdateRenderScriptInstance(instance, 0.0f));
    dmPlatform::SetWindowSize(m_Window, 0, 0);
    dmMessage::URL receiver;
    dmMessage::ResetURL(&receiver);
    EXPECT_EQ(dmMessage::RESULT_OK, dmMessage::GetSocket(dmRender::RENDER_SOCKET_NAME, &receiver.m_Socket));
    EXPECT_EQ(dmMessage::RESULT_OK, dmMessage::Post(0, &receiver, dmHashString64("discard_selection"), 0, 0, 0, 0, 0));
    EXPECT_EQ(dmRender::RENDER_SCRIPT_RESULT_OK, dmRender::DispatchRenderScriptInstance(instance));
    EXPECT_EQ(camera, instance->m_SelectedRenderCamera);
    EXPECT_TRUE(instance->m_SelectedCameraUseFrustum);
    EXPECT_EQ(0u, instance->m_CommandBuffer.Size());
    dmPlatform::SetWindowSize(m_Window, 20, 10);
    EXPECT_EQ(dmRender::RENDER_SCRIPT_RESULT_OK, dmRender::UpdateRenderScriptInstance(instance, 0.0f));
    EXPECT_EQ(7.0f, dmRender::GetViewMatrix(m_Context).getTranslation().getX());
    dmRender::DeleteRenderScriptInstance(instance);
    dmRender::DeleteRenderScript(m_Context, script);
    dmRender::DeleteRenderCamera(m_Context, camera);
}

// Discarded init commands and failed recordings must not change the camera inherited by a later frame.
TEST_F(dmRenderScriptTest, CameraSelectionCommitsOnlySuccessfulRecording)
{
    dmRender::HRenderCamera camera = dmRender::NewRenderCamera(m_Context);
    dmRender::RenderCamera* camera_data = m_Context->m_Recording.m_RenderCameras.Get(camera);
    camera_data->m_View = Matrix4::identity();
    camera_data->m_Projection = Matrix4::identity();
    camera_data->m_ViewProjection = Matrix4::identity();

    const char* script =
        "function init(self)\n"
        "    self.cam = camera.get_cameras()[1]\n"
        "    render.set_camera(self.cam, {use_frustum = true})\n"
        "end\n"
        "function update(self)\n"
        "    self.attempt = (self.attempt or 0) + 1\n"
        "    if self.attempt == 1 or self.attempt == 3 then\n"
        "        render.set_camera(self.cam, {use_frustum = true})\n"
        "    elseif self.attempt == 4 then\n"
        "        render.set_camera()\n"
        "    end\n"
        "    if self.attempt == 1 or self.attempt == 4 then error('cancel selection') end\n"
        "    render.draw(render.predicate({'tag'}))\n"
        "end\n";
    dmRender::HRenderScript render_script = dmRender::NewRenderScript(m_Context, LuaSourceFromString(script));
    dmRender::HRenderScriptInstance instance = dmRender::NewRenderScriptInstance(m_Context, render_script);
    ASSERT_EQ(dmRender::RENDER_SCRIPT_RESULT_OK, dmRender::InitRenderScriptInstance(instance));
    ASSERT_EQ((dmRender::HRenderCamera)0, instance->m_SelectedRenderCamera);

    const dmRender::RenderFrameLimits limits = { 8192 + instance->m_CommandCapacity * (uint32_t)sizeof(dmRender::Command), 64, 8 };
    dmRender::HRenderFrameStorage frame = dmRender::NewRenderFrame(limits, false);
    for (uint32_t attempt = 1; attempt <= 5; ++attempt)
    {
        dmRender::BeginRenderFrame(frame, attempt);
        dmRender::RenderFrameResult result = dmRender::RecordRenderScriptInstance(instance, 0.0f, frame);
        const bool failed = attempt == 1 || attempt == 4;
        const dmRender::HRenderCamera selected = attempt < 3 ? 0 : camera;

        // Attempt 1 must not select a camera. Attempt 3 commits it, and the failed
        // deselection in attempt 4 must leave both its identity and frustum flag intact.
        ASSERT_EQ(selected, instance->m_SelectedRenderCamera);
        ASSERT_EQ(selected != 0, instance->m_SelectedCameraUseFrustum != 0);
        if (failed)
        {
            ASSERT_EQ(dmRender::RENDER_FRAME_INVALID_ARGUMENT, result);
            ASSERT_EQ(dmRender::RENDER_FRAME_INVALID_ARGUMENT, dmRender::SealRenderFrame(frame));
        }
        else
        {
            ASSERT_EQ(dmRender::RENDER_FRAME_OK, result);
            ASSERT_EQ(dmRender::RENDER_FRAME_OK, dmRender::SealRenderFrame(frame));
            const dmRender::RenderFrameView& view = *dmRender::GetRenderFrameView(frame);
            const dmRender::Command* draw = FindRecordedCommand(view, dmRender::COMMAND_TYPE_DRAW, 0);
            ASSERT_NE((const dmRender::Command*)0, draw);
            ASSERT_NE(dmRender::RENDER_COMMAND_CAMERA_INHERIT, draw->m_Operands[4]);
            ASSERT_EQ(selected == 0, draw->m_Operands[4] == dmRender::RENDER_COMMAND_CAMERA_NONE);
            ASSERT_EQ(selected != 0, GetRecordedCamera(view, draw->m_Operands[4]) != 0);
        }
        dmRender::ResetRenderFrame(frame);
    }

    dmRender::DeleteRenderFrame(frame);
    dmRender::DeleteRenderCamera(m_Context, camera);
    dmRender::DeleteRenderScriptInstance(instance);
    dmRender::DeleteRenderScript(m_Context, render_script);
}

// Lua failure rejects the whole partial snapshot and lets ordinary cancellation release its references.
TEST_F(dmRenderScriptTest, RecordingFailureCancelsPartialFrame)
{
    const char* script =
        "function update(self)\n"
        "    render.set_view(vmath.matrix4_translation(vmath.vector3(9, 0, 0)))\n"
        "    error('intentional recording failure')\n"
        "end\n";

    dmRender::HRenderScript render_script = dmRender::NewRenderScript(m_Context, LuaSourceFromString(script));
    dmRender::HRenderScriptInstance instance = dmRender::NewRenderScriptInstance(m_Context, render_script);
    const dmRender::RenderFrameLimits limits = { 4096 + instance->m_CommandCapacity * (uint32_t)sizeof(dmRender::Command), 16, 1 };
    dmRender::HRenderFrameStorage frame = dmRender::NewRenderFrame(limits, false);
    dmRender::BeginRenderFrame(frame, 1);
    uint32_t released = 0;
    ASSERT_EQ(dmRender::RENDER_FRAME_OK, dmRender::AddRenderFrameReference(frame, &released, ReleaseRecordedScriptReference, 0));

    ASSERT_EQ(dmRender::RENDER_FRAME_INVALID_ARGUMENT, dmRender::RecordRenderScriptInstance(instance, 0.0f, frame));
    ASSERT_EQ(dmRender::RENDER_FRAME_INVALID_ARGUMENT, dmRender::SealRenderFrame(frame));
    ASSERT_EQ((const dmRender::RenderFrameView*)0, dmRender::GetRenderFrameView(frame));
    ASSERT_EQ(0.0f, dmRender::GetViewMatrix(m_Context).getTranslation().getX());
    ASSERT_EQ(0u, instance->m_CommandBuffer.Size());
    ASSERT_EQ((dmRender::HRenderFrameStorage)0, instance->m_RecordingFrame);
    ASSERT_EQ(0u, released);

    dmRender::ResetRenderFrame(frame);
    ASSERT_EQ(1u, released);
    dmRender::DeleteRenderFrame(frame);
    dmRender::DeleteRenderScriptInstance(instance);
    dmRender::DeleteRenderScript(m_Context, render_script);
}

// Catching command overflow in Lua must not publish a silently truncated pass sequence.
TEST_F(dmRenderScriptTest, CaughtRecordingOverflowStillRejectsFrame)
{
    const char* script =
        "function update(self)\n"
        "    render.set_view(vmath.matrix4())\n"
        "    assert(not pcall(render.set_projection, vmath.matrix4()))\n"
        "    assert(not pcall(render.enable_state, graphics.STATE_BLEND))\n"
        "end\n";

    dmRender::HRenderScript render_script = dmRender::NewRenderScript(m_Context, LuaSourceFromString(script));
    dmRender::HRenderScriptInstance instance = dmRender::NewRenderScriptInstance(m_Context, render_script);
    instance->m_CommandCapacity = 1;
    const dmRender::RenderFrameLimits limits = { 4096 + instance->m_CommandCapacity * (uint32_t)sizeof(dmRender::Command), 16, 0 };
    dmRender::HRenderFrameStorage frame = dmRender::NewRenderFrame(limits, false);
    dmRender::BeginRenderFrame(frame, 1);

    ASSERT_EQ(dmRender::RENDER_FRAME_CAPACITY_EXCEEDED, dmRender::RecordRenderScriptInstance(instance, 0.0f, frame));
    ASSERT_EQ(dmRender::RENDER_FRAME_CAPACITY_EXCEEDED, dmRender::SealRenderFrame(frame));
    ASSERT_EQ(0u, instance->m_CommandBuffer.Size());
    dmRender::ResetRenderFrame(frame);

    dmRender::DeleteRenderFrame(frame);
    dmRender::DeleteRenderScriptInstance(instance);
    dmRender::DeleteRenderScript(m_Context, render_script);
}

TEST_F(dmRenderScriptTest, TestAssetHandlesValidRenderTarget)
{
    const char* script =
        "function init(self)\n"
        "   self.my_rt = render.render_target({[graphics.BUFFER_TYPE_COLOR0_BIT] = { format = graphics.TEXTURE_FORMAT_RGBA, width = 128, height = 128 }})\n"
        "   self.counter = 0\n"
        "end\n"
        "function update(self)\n"
        "    self.counter = self.counter + 1"
        "    if self.counter == 1 then"
        "       render.enable_texture(0, self.my_rt)\n"
        "       render.set_render_target(self.my_rt)\n"
        "    end"
        "    if self.counter == 2 then"
        "       render.delete_render_target(self.my_rt)\n"
        "       self.my_rt = nil\n"
        "    end\n"
        "end\n";

    dmRender::HRenderScript render_script                  = dmRender::NewRenderScript(m_Context, LuaSourceFromString(script));
    dmRender::HRenderScriptInstance render_script_instance = dmRender::NewRenderScriptInstance(m_Context, render_script);

    ASSERT_EQ(dmRender::RENDER_SCRIPT_RESULT_OK, dmRender::InitRenderScriptInstance(render_script_instance));
    ASSERT_EQ(dmRender::RENDER_SCRIPT_RESULT_OK, dmRender::UpdateRenderScriptInstance(render_script_instance, 0.0f));
    ASSERT_EQ(dmRender::RENDER_SCRIPT_RESULT_OK, dmRender::UpdateRenderScriptInstance(render_script_instance, 0.0f));

    dmRender::DeleteRenderScriptInstance(render_script_instance);
    dmRender::DeleteRenderScript(m_Context, render_script);
}

TEST_F(dmRenderScriptTest, TestAssetHandlesValidTexture)
{
    const uint32_t unit = 1;

    const char* script =
        "function init(self)\n"
        "   self.my_texture = %llu\n"
        "end\n"
        "function update(self)\n"
        "    render.enable_texture(%d, self.my_texture)\n"
        "end\n";

    dmGraphics::TextureCreationParams creation_params;
    creation_params.m_Width          = 16;
    creation_params.m_Height         = 16;
    creation_params.m_OriginalWidth  = 16;
    creation_params.m_OriginalHeight = 16;

    dmGraphics::HTexture texture = dmGraphics::NewTexture(m_GraphicsContext, creation_params);

    char buf[256];
    dmSnPrintf(buf, sizeof(buf), script, texture, unit);

    dmRender::HRenderScript render_script                  = dmRender::NewRenderScript(m_Context, LuaSourceFromString(buf));
    dmRender::HRenderScriptInstance render_script_instance = dmRender::NewRenderScriptInstance(m_Context, render_script);

    ASSERT_EQ(dmRender::RENDER_SCRIPT_RESULT_OK, dmRender::InitRenderScriptInstance(render_script_instance));
    ASSERT_EQ(dmRender::RENDER_SCRIPT_RESULT_OK, dmRender::UpdateRenderScriptInstance(render_script_instance, 0.0f));

    dmArray<dmRender::Command>& commands = render_script_instance->m_CommandBuffer;
    ASSERT_EQ(1u, commands.Size());

    dmRender::Command* command = &commands[0];
    ASSERT_EQ(dmRender::COMMAND_TYPE_ENABLE_TEXTURE, command->m_Type);
    ASSERT_EQ(0,       command->m_Operands[0]);
    ASSERT_EQ(unit,    command->m_Operands[1]);
    ASSERT_EQ(texture, command->m_Operands[2]);

    ConsumeScriptCommands(render_script_instance);
    ASSERT_EQ(m_Context->m_TextureBindTable[unit].m_Texture, texture);

    dmGraphics::DeleteTexture(m_GraphicsContext, texture);

    dmRender::DeleteRenderScriptInstance(render_script_instance);
    dmRender::DeleteRenderScript(m_Context, render_script);
}

/*
TEST_F(dmRenderScriptTest, TestAssetHandlesInvalid)
{
    // Out-of-range handle should cause assert
    ASSERT_DEATH(dmGraphics::MakeAssetHandle(0, (dmGraphics::AssetType) -1), "");

    const char* script =
        "function init(self)\n"
        "   self.test = 0\n"
        "end\n"
        "function update(self)\n"
        "    self.test = self.test + 1\n"
        "    if self.test == 1 then render.enable_texture(0, %llu) end\n"
        "    if self.test == 2 then render.enable_texture(0, %llu) end\n"
        "    if self.test == 3 then render.enable_texture(0, %llu) end\n"
        "end\n";

    dmGraphics::TextureCreationParams creation_params;
    creation_params.m_Width          = 16;
    creation_params.m_Height         = 16;
    creation_params.m_OriginalWidth  = 16;
    creation_params.m_OriginalHeight = 16;

    // Invalid type and the asset doesn't exist
    dmGraphics::HTexture texture_invalid_0 = 0;

    // Valid type, but the asset doesn't exist
    dmGraphics::HTexture texture_invalid_1 = dmGraphics::MakeAssetHandle(0, dmGraphics::ASSET_TYPE_TEXTURE);

    // Invalid type, but the asset does exist
    dmGraphics::HTexture texture           = dmGraphics::NewTexture(m_GraphicsContext, creation_params);
    HOpaqueHandle texture_opaque_bits      = dmGraphics::GetOpaqueHandle((dmGraphics::HAssetHandle) texture);
    dmGraphics::HTexture texture_invalid_2 = ((uint64_t) -1) << 32 | texture_opaque_bits;

    char buf[512];
    dmSnPrintf(buf, sizeof(buf), script,
        texture_invalid_0,
        texture_invalid_1,
        texture_invalid_2);

    dmRender::HRenderScript render_script                  = dmRender::NewRenderScript(m_Context, LuaSourceFromString(buf));
    dmRender::HRenderScriptInstance render_script_instance = dmRender::NewRenderScriptInstance(m_Context, render_script);

    ASSERT_EQ(dmRender::RENDER_SCRIPT_RESULT_OK, dmRender::InitRenderScriptInstance(render_script_instance));
    ASSERT_EQ(dmRender::RENDER_SCRIPT_RESULT_FAILED, dmRender::UpdateRenderScriptInstance(render_script_instance, 0.0f));
    ASSERT_EQ(dmRender::RENDER_SCRIPT_RESULT_FAILED, dmRender::UpdateRenderScriptInstance(render_script_instance, 0.0f));

    // Third update will cause an assert due to the handle being out-of-range
    ASSERT_DEATH(dmRender::UpdateRenderScriptInstance(render_script_instance, 0.0f), "");

    dmRender::DeleteRenderScriptInstance(render_script_instance);
    dmRender::DeleteRenderScript(m_Context, render_script);
}
*/

TEST_F(dmRenderScriptTest, TestRenderTargetResource)
{
    const char* script =
        "function assert_rt_buffer_size(rt, buffer, exp_w, exp_h)\n"
        "   assert(exp_w == render.get_render_target_width(rt, buffer))\n"
        "   assert(exp_h == render.get_render_target_height(rt, buffer))\n"
        "end\n"
        "function assert_rt_size(rt, ds, ss, c0s, c1s, c2s, c3s)\n"
        "   assert_rt_buffer_size(rt, graphics.BUFFER_TYPE_DEPTH_BIT, ds, ds)\n"
        "   assert_rt_buffer_size(rt, graphics.BUFFER_TYPE_STENCIL_BIT, ss, ss)\n"
        "   assert_rt_buffer_size(rt, graphics.BUFFER_TYPE_COLOR0_BIT, c0s, c0s)\n"
        "   assert_rt_buffer_size(rt, graphics.BUFFER_TYPE_COLOR1_BIT, c1s, c1s)\n"
        "   assert_rt_buffer_size(rt, graphics.BUFFER_TYPE_COLOR2_BIT, c2s, c2s)\n"
        "   assert_rt_buffer_size(rt, graphics.BUFFER_TYPE_COLOR3_BIT, c3s, c3s)\n"
        "end\n"
        "function init(self)\n"
        "   assert_rt_size('valid_rt', 8, 16, 32, 64, 96, 128)\n"
        "   render.set_render_target_size('valid_rt', 512, 512)\n"
        "   assert_rt_size('valid_rt', 512, 512, 512, 512, 512, 512)\n"
        "end\n";

    dmRender::HRenderScript render_script                  = dmRender::NewRenderScript(m_Context, LuaSourceFromString(script));
    dmRender::HRenderScriptInstance render_script_instance = dmRender::NewRenderScriptInstance(m_Context, render_script);

    dmGraphics::RenderTargetCreationParams params          = {};

    params.m_DepthBufferCreationParams.m_Width          = 8;
    params.m_DepthBufferCreationParams.m_Height         = 8;
    params.m_DepthBufferCreationParams.m_OriginalWidth  = 8;
    params.m_DepthBufferCreationParams.m_OriginalHeight = 8;

    params.m_DepthBufferParams.m_Width  = params.m_DepthBufferCreationParams.m_Width;
    params.m_DepthBufferParams.m_Height = params.m_DepthBufferCreationParams.m_Height;
    params.m_DepthBufferParams.m_Format = dmGraphics::TEXTURE_FORMAT_DEPTH;

    params.m_StencilBufferCreationParams.m_Width          = 16;
    params.m_StencilBufferCreationParams.m_Height         = 16;
    params.m_StencilBufferCreationParams.m_OriginalWidth  = 16;
    params.m_StencilBufferCreationParams.m_OriginalHeight = 16;

    params.m_StencilBufferParams.m_Width  = params.m_StencilBufferCreationParams.m_Width;
    params.m_StencilBufferParams.m_Height = params.m_StencilBufferCreationParams.m_Height;
    params.m_StencilBufferParams.m_Format = dmGraphics::TEXTURE_FORMAT_STENCIL;

    for (int i = 0; i < DM_ARRAY_SIZE(params.m_ColorBufferCreationParams); ++i)
    {
        params.m_ColorBufferCreationParams[i].m_Width          = 32 + 32 * i;
        params.m_ColorBufferCreationParams[i].m_Height         = 32 + 32 * i;
        params.m_ColorBufferCreationParams[i].m_OriginalWidth  = 32 + 32 * i;
        params.m_ColorBufferCreationParams[i].m_OriginalHeight = 32 + 32 * i;

        params.m_ColorBufferParams[i].m_Width  = params.m_ColorBufferCreationParams[i].m_Width;
        params.m_ColorBufferParams[i].m_Height = params.m_ColorBufferCreationParams[i].m_Height;
        params.m_ColorBufferParams[i].m_Format = dmGraphics::TEXTURE_FORMAT_LUMINANCE;
    }

    uint32_t rt_flags = 0xffff;

    dmGraphics::HRenderTarget rt = dmGraphics::NewRenderTarget(m_GraphicsContext, rt_flags, params);
    dmRender::AddRenderScriptInstanceRenderResource(render_script_instance, "valid_rt", rt, dmRender::RENDER_RESOURCE_TYPE_RENDER_TARGET);
    ASSERT_EQ(dmRender::RENDER_SCRIPT_RESULT_OK, dmRender::InitRenderScriptInstance(render_script_instance));

    ClearRenderScriptInstanceRenderResources(render_script_instance);

    dmGraphics::DeleteRenderTarget(m_GraphicsContext, rt);
    dmRender::DeleteRenderScriptInstance(render_script_instance);
    dmRender::DeleteRenderScript(m_Context, render_script);
}

TEST_F(dmRenderScriptTest, TestRenderCameraGetSetInfo)
{
    dmRender::HRenderCamera camera = dmRender::NewRenderCamera(m_Context);

    dmMessage::URL camera_url = {};
    camera_url.m_Socket   = dmHashString64("main");
    camera_url.m_Path     = dmHashString64("test_go");
    camera_url.m_Fragment = dmHashString64("camera");

    dmRender::SetRenderCameraURL(m_Context, camera, &camera_url);

    dmRender::RenderCameraData data = {};
    data.m_Viewport         = dmVMath::Vector4(0.0f, 0.0f, 1.0f, 1.0f);
    data.m_Fov              = 90.0f;
    data.m_NearZ            = 0.1f;
    data.m_FarZ             = 100.0f;
    data.m_AspectRatio      = 1.0f;
    data.m_OrthographicZoom = 1.0f;

    dmRender::SetRenderCameraData(m_Context, camera, &data);

    dmRender::RenderCamera* camera_ptr = dmRender::GetRenderCameraByUrl(m_Context, camera_url);
    ASSERT_NE((void*)0, camera_ptr);

    const char* script =
        "function assert_near(a,b)\n"
        "    assert(math.abs(a-b) < 0.00001)\n"
        "end\n"
        "function init(self)\n"
        "    local cams = camera.get_cameras()\n"
        "    assert(#cams == 1)\n"
        "    assert(cams[1].socket == hash('main'))\n"
        "    assert(cams[1].path == hash('test_go'))\n"
        "    assert(cams[1].fragment == hash('camera'))\n"
        // Test "get"
        "    assert_near(camera.get_aspect_ratio(cams[1]), 1)\n"
        "    assert_near(camera.get_near_z(cams[1]), 0.1)\n"
        "    assert_near(camera.get_far_z(cams[1]), 100)\n"
        "    assert_near(camera.get_fov(cams[1]), 90)\n"
        "    assert_near(camera.get_orthographic_zoom(cams[1]), 1)\n"
        "    assert_near(camera.get_orthographic_auto_zoom(cams[1]), 1)\n"
        // Test "set"
        "    camera.set_near_z(cams[1], -1)\n"
        "    assert_near(camera.get_near_z(cams[1]), -1)\n"
        "    camera.set_far_z(cams[1], 1)\n"
        "    assert_near(camera.get_far_z(cams[1]), 1)\n"
        "    camera.set_fov(cams[1], 45)\n"
        "    assert_near(camera.get_fov(cams[1]), 45)\n"
        "    camera.set_orthographic_zoom(cams[1], 2)\n"
        "    assert_near(camera.get_orthographic_zoom(cams[1]), 2)\n"
        "    assert(pcall(camera.set_orthographic_zoom, cams[1], 0) == false)\n"
        "    assert(pcall(camera.set_orthographic_zoom, cams[1], -1) == false)\n"
        "    assert_near(camera.get_orthographic_zoom(cams[1]), 2)\n"
        // Test set_camera()
        "    render.set_camera(cams[1])\n"
        "    render.set_camera()\n"
        "end\n";

    dmRender::HRenderScript render_script                  = dmRender::NewRenderScript(m_Context, LuaSourceFromString(script));
    dmRender::HRenderScriptInstance render_script_instance = dmRender::NewRenderScriptInstance(m_Context, render_script);
    ASSERT_EQ(dmRender::RENDER_SCRIPT_RESULT_OK, dmRender::InitRenderScriptInstance(render_script_instance));

    dmArray<dmRender::Command>& commands = render_script_instance->m_CommandBuffer;
    ASSERT_EQ(2u, commands.Size());

    // set_camera(camera)
    ASSERT_EQ(dmRender::COMMAND_TYPE_SET_RENDER_CAMERA_SNAPSHOT, commands[0].m_Type);
    ASSERT_NE(dmRender::RENDER_COMMAND_CAMERA_NONE, commands[0].m_Operands[0]);

    // draw
    ASSERT_EQ(dmRender::COMMAND_TYPE_SET_RENDER_CAMERA_SNAPSHOT, commands[1].m_Type);
    ASSERT_EQ(dmRender::RENDER_COMMAND_CAMERA_NONE, commands[1].m_Operands[0]);

    ConsumeScriptCommands(render_script_instance);

    ClearRenderScriptInstanceRenderResources(render_script_instance);

    dmRender::DeleteRenderScriptInstance(render_script_instance);
    dmRender::DeleteRenderScript(m_Context, render_script);
    dmRender::DeleteRenderCamera(m_Context, camera);
}

TEST_F(dmRenderScriptTest, TestRenderResourceTable)
{
    const char* script =
        "function init(self)\n"
        "   self.update_num = -1\n"
        "end\n"
        "function update(self)\n"
        "   self.update_num = self.update_num + 1\n"
        "   if self.update_num == 0 then\n"
        "       render.enable_texture(0, 'valid_rt')\n"
        "       render.set_render_target('valid_rt')\n"
        "   elseif self.update_num == 1 then\n"
        "       render.disable_texture(0)\n"
        "       render.set_render_target(render.RENDER_TARGET_DEFAULT)\n"
        "   elseif self.update_num == 2 then\n"
        "       render.enable_texture(0, 'invalid_rt')\n"
        "   elseif self.update_num == 3 then\n"
        "       render.enable_material('valid_material')\n"
        "       render.enable_texture('texture_sampler_1', 'valid_rt')\n"
        "       render.enable_texture('texture_sampler_2', 'valid_rt')\n"
        "       render.enable_texture('texture_sampler_3', 'valid_rt')\n"
        "   elseif self.update_num == 4 then\n"
        "       render.enable_material('invalid_material')\n"
        "   end\n"
        "end\n";

    dmRender::HRenderScript render_script                  = dmRender::NewRenderScript(m_Context, LuaSourceFromString(script));
    dmRender::HRenderScriptInstance render_script_instance = dmRender::NewRenderScriptInstance(m_Context, render_script);


    /////////////////////////////
    // MATERIAL
    /////////////////////////////
    const char* shader_src = "uniform lowp sampler2D texture_sampler_1;\n"
                             "uniform lowp sampler2D texture_sampler_2;\n"
                             "uniform lowp sampler2D texture_sampler_3;\n";

    dmGraphics::ShaderDescBuilder shader_desc_builder;
    shader_desc_builder.AddShader(dmGraphics::ShaderDesc::SHADER_TYPE_VERTEX, dmGraphics::ShaderDesc::LANGUAGE_GLSL_SM330, shader_src, strlen(shader_src));
    shader_desc_builder.AddShader(dmGraphics::ShaderDesc::SHADER_TYPE_FRAGMENT, dmGraphics::ShaderDesc::LANGUAGE_GLSL_SM330, shader_src, strlen(shader_src));

    dmGraphics::HProgram program = dmGraphics::NewProgram(m_GraphicsContext, shader_desc_builder.Get(), 0, 0);
    dmRender::HMaterial material = dmRender::NewMaterial(m_Context, program);

    /////////////////////////////
    // RENDER TARGET
    /////////////////////////////
    dmGraphics::RenderTargetCreationParams params          = {};
    params.m_ColorBufferCreationParams[0].m_Width          = 32;
    params.m_ColorBufferCreationParams[0].m_Height         = 32;
    params.m_ColorBufferCreationParams[0].m_OriginalWidth  = 32;
    params.m_ColorBufferCreationParams[0].m_OriginalHeight = 32;

    params.m_ColorBufferParams[0].m_Width  = 32;
    params.m_ColorBufferParams[0].m_Height = 32;
    params.m_ColorBufferParams[0].m_Format = dmGraphics::TEXTURE_FORMAT_LUMINANCE;

    dmGraphics::HRenderTarget rt = dmGraphics::NewRenderTarget(m_GraphicsContext, dmGraphics::BUFFER_TYPE_COLOR0_BIT, params);
    dmGraphics::HTexture tex = dmGraphics::GetRenderTargetTexture(m_GraphicsContext, rt, dmGraphics::BUFFER_TYPE_COLOR0_BIT);

    dmRender::AddRenderScriptInstanceRenderResource(render_script_instance, "valid_rt", rt, dmRender::RENDER_RESOURCE_TYPE_RENDER_TARGET);
    dmRender::AddRenderScriptInstanceRenderResource(render_script_instance, "invalid_rt", 0x1337, dmRender::RENDER_RESOURCE_TYPE_RENDER_TARGET);

    dmRender::AddRenderScriptInstanceRenderResource(render_script_instance, "valid_material", (uint64_t) material, dmRender::RENDER_RESOURCE_TYPE_MATERIAL);
    dmRender::AddRenderScriptInstanceRenderResource(render_script_instance, "invalid_material", 0xBAD, dmRender::RENDER_RESOURCE_TYPE_INVALID);

    dmArray<dmRender::Command>& commands = render_script_instance->m_CommandBuffer;

    ASSERT_EQ(dmRender::RENDER_SCRIPT_RESULT_OK, dmRender::InitRenderScriptInstance(render_script_instance));

    // Update 1 - enable texture + set render target from render resource
    {
        ASSERT_EQ(dmRender::RENDER_SCRIPT_RESULT_OK, dmRender::UpdateRenderScriptInstance(render_script_instance, 0.0f));
        ConsumeScriptCommands(render_script_instance);
        ASSERT_TRUE(dmGraphics::TestIsRenderTargetBound(m_GraphicsContext, rt));
        ASSERT_EQ(tex, m_Context->m_TextureBindTable[0].m_Texture);

        commands.SetSize(0);
    }

    // Update 2 - unbind both
    {
        ASSERT_EQ(dmRender::RENDER_SCRIPT_RESULT_OK, dmRender::UpdateRenderScriptInstance(render_script_instance, 0.0f));
        ConsumeScriptCommands(render_script_instance);

        ASSERT_TRUE(dmGraphics::TestIsRenderTargetBound(m_GraphicsContext, 0));
        ASSERT_EQ(0, m_Context->m_TextureBindTable[0].m_Texture);
        commands.SetSize(0);
    }

    // Update 3 - try binding invalid render target
    {
        ASSERT_EQ(dmRender::RENDER_SCRIPT_RESULT_FAILED, dmRender::UpdateRenderScriptInstance(render_script_instance, 0.0f));
    }

    // Update 4 - bind valid material + rt
    {
        m_Context->m_TextureBindTable.SetSize(0);

        ASSERT_EQ(dmRender::RENDER_SCRIPT_RESULT_OK, dmRender::UpdateRenderScriptInstance(render_script_instance, 0.0f));
        ConsumeScriptCommands(render_script_instance);

        ASSERT_EQ(m_Context->m_Material, material);
        ASSERT_EQ(tex, m_Context->m_TextureBindTable[0].m_Texture);
        ASSERT_EQ(dmHashString64("texture_sampler_1"), m_Context->m_TextureBindTable[0].m_Samplerhash);

        ASSERT_EQ(tex, m_Context->m_TextureBindTable[1].m_Texture);
        ASSERT_EQ(dmHashString64("texture_sampler_2"), m_Context->m_TextureBindTable[1].m_Samplerhash);

        ASSERT_EQ(tex, m_Context->m_TextureBindTable[2].m_Texture);
        ASSERT_EQ(dmHashString64("texture_sampler_3"), m_Context->m_TextureBindTable[2].m_Samplerhash);

        commands.SetSize(0);
    }

    // Update 5 - try binding invalid material
    {
        ASSERT_EQ(dmRender::RENDER_SCRIPT_RESULT_FAILED, dmRender::UpdateRenderScriptInstance(render_script_instance, 0.0f));
    }

    ClearRenderScriptInstanceRenderResources(render_script_instance);

    dmGraphics::DeleteRenderTarget(m_GraphicsContext, rt);
    dmRender::DeleteMaterial(m_Context, material);
    dmGraphics::DeleteProgram(m_GraphicsContext, program);

    dmRender::DeleteRenderScriptInstance(render_script_instance);
    dmRender::DeleteRenderScript(m_Context, render_script);
}

TEST_F(dmRenderScriptTest, TestCameraScreenToWorldPerspective)
{
    // Create a perspective camera with known parameters
    dmRender::HRenderCamera cam_handle = dmRender::NewRenderCamera(m_Context);

    dmMessage::URL cam_url = {};
    cam_url.m_Socket   = dmHashString64("main");
    cam_url.m_Path     = dmHashString64("test_go");
    cam_url.m_Fragment = dmHashString64("camera");
    dmRender::SetRenderCameraURL(m_Context, cam_handle, &cam_url);

    dmRender::RenderCameraData data = {};
    data.m_Viewport                 = dmVMath::Vector4(0.0f, 0.0f, 1.0f, 1.0f);
    data.m_Fov                      = 90.0f;
    data.m_NearZ                    = 1.0f;
    data.m_FarZ                     = 100.0f;
    data.m_AspectRatio              = 2.0f; // match window (20/10)
    data.m_OrthographicZoom         = 1.0f;
    data.m_OrthographicProjection   = 0;
    data.m_AutoAspectRatio          = 0;
    dmRender::SetRenderCameraData(m_Context, cam_handle, &data);

    // Update camera transform: identity rotation, position at (25, 0, 0)
    dmVMath::Point3 pos(25.0f, 0.0f, 0.0f);
    dmVMath::Quat   rot(0.0f, 0.0f, 0.0f, 1.0f);
    dmRender::UpdateRenderCamera(m_Context, cam_handle, &pos, &rot);

    const char* script =
        "local function assert_near(a,b)\n"
        "    assert(math.abs(a-b) < 1e-3, tostring(a)..' ~= '..tostring(b))\n"
        "end\n"
        "function init(self)\n"
        "    local cams = camera.get_cameras()\n"
        "    assert(#cams == 1)\n"
        "    local cam = cams[1]\n"
        "    local cx = render.get_window_width() / 2\n"
        "    local cy = render.get_window_height() / 2\n"
        "    local p = camera.screen_to_world(vmath.vector3(cx, cy, 5), cam)\n"
        "    assert_near(p.x, 25)\n"
        "    assert_near(p.y, 0)\n"
        "    assert_near(p.z, -5)\n"
        "    local pn = camera.screen_xy_to_world(cx, cy, cam)\n"
        "    assert_near(pn.x, 25)\n"
        "    assert_near(pn.y, 0)\n"
        "    assert_near(pn.z, -camera.get_near_z(cam))\n"
        "end\n";

    dmRender::HRenderScript                  render_script = dmRender::NewRenderScript(m_Context, LuaSourceFromString(script));
    dmRender::HRenderScriptInstance          inst          = dmRender::NewRenderScriptInstance(m_Context, render_script);
    ASSERT_EQ(dmRender::RENDER_SCRIPT_RESULT_OK, dmRender::InitRenderScriptInstance(inst));
    dmRender::DeleteRenderScriptInstance(inst);
    dmRender::DeleteRenderScript(m_Context, render_script);
    dmRender::DeleteRenderCamera(m_Context, cam_handle);
}

TEST_F(dmRenderScriptTest, TestCameraWorldToScreenPerspective)
{
    // Perspective camera
    dmRender::HRenderCamera cam_handle = dmRender::NewRenderCamera(m_Context);

    dmMessage::URL cam_url = {};
    cam_url.m_Socket   = dmHashString64("main");
    cam_url.m_Path     = dmHashString64("test_go");
    cam_url.m_Fragment = dmHashString64("camera");
    dmRender::SetRenderCameraURL(m_Context, cam_handle, &cam_url);

    dmRender::RenderCameraData data = {};
    data.m_Viewport                 = dmVMath::Vector4(0.0f, 0.0f, 1.0f, 1.0f);
    data.m_Fov                      = 90.0f;
    data.m_NearZ                    = 1.0f;
    data.m_FarZ                     = 100.0f;
    data.m_AspectRatio              = 2.0f; // 20/10
    data.m_OrthographicProjection   = 0;
    data.m_AutoAspectRatio          = 0;
    dmRender::SetRenderCameraData(m_Context, cam_handle, &data);

    dmVMath::Point3 pos(25.0f, 0.0f, 0.0f);
    dmVMath::Quat   rot(0.0f, 0.0f, 0.0f, 1.0f);
    dmRender::UpdateRenderCamera(m_Context, cam_handle, &pos, &rot);

    const char* script =
        "local function assert_near(a,b)\n"
        "    assert(math.abs(a-b) < 1e-3, tostring(a)..' ~= '..tostring(b))\n"
        "end\n"
        "function init(self)\n"
        "    local cams = camera.get_cameras()\n"
        "    assert(#cams == 1)\n"
        "    local cam = cams[1]\n"
        "    local cx = render.get_window_width() / 2\n"
        "    local cy = render.get_window_height() / 2\n"
        "    -- world at center pixel with depth 5\n"
        "    local s = camera.world_to_screen(vmath.vector3(25, 0, -5), cam)\n"
        "    assert_near(s.x, cx)\n"
        "    assert_near(s.y, cy)\n"
        "    assert_near(s.z, 5)\n"
        "    -- near plane center maps back to (cx,cy,near_z)\n"
        "    local pn = camera.screen_xy_to_world(cx, cy, cam)\n"
        "    local sn = camera.world_to_screen(pn, cam)\n"
        "    assert_near(sn.x, cx)\n"
        "    assert_near(sn.y, cy)\n"
        "    assert_near(sn.z, camera.get_near_z(cam))\n"
        "end\n";

    dmRender::HRenderScript         render_script = dmRender::NewRenderScript(m_Context, LuaSourceFromString(script));
    dmRender::HRenderScriptInstance inst          = dmRender::NewRenderScriptInstance(m_Context, render_script);
    ASSERT_EQ(dmRender::RENDER_SCRIPT_RESULT_OK, dmRender::InitRenderScriptInstance(inst));
    dmRender::DeleteRenderScriptInstance(inst);
    dmRender::DeleteRenderScript(m_Context, render_script);
    dmRender::DeleteRenderCamera(m_Context, cam_handle);
}

TEST_F(dmRenderScriptTest, TestCameraWorldToScreenOrthographic)
{
    dmRender::HRenderCamera cam_handle = dmRender::NewRenderCamera(m_Context);

    dmMessage::URL cam_url = {};
    cam_url.m_Socket   = dmHashString64("main");
    cam_url.m_Path     = dmHashString64("test_go");
    cam_url.m_Fragment = dmHashString64("camera");
    dmRender::SetRenderCameraURL(m_Context, cam_handle, &cam_url);

    dmRender::RenderCameraData data = {};
    data.m_Viewport                 = dmVMath::Vector4(0.0f, 0.0f, 1.0f, 1.0f);
    data.m_NearZ                    = 1.0f;
    data.m_FarZ                     = 100.0f;
    data.m_AspectRatio              = 2.0f;
    data.m_OrthographicProjection   = 1;
    data.m_OrthographicZoom         = 1.0f;
    data.m_AutoAspectRatio          = 0;
    dmRender::SetRenderCameraData(m_Context, cam_handle, &data);

    dmVMath::Point3 pos(0.0f, 0.0f, 0.0f);
    dmVMath::Quat   rot(0.0f, 0.0f, 0.0f, 1.0f);
    dmRender::UpdateRenderCamera(m_Context, cam_handle, &pos, &rot);

    const char* script =
        "local function assert_near(a,b)\n"
        "    assert(math.abs(a-b) < 1e-3, tostring(a)..' ~= '..tostring(b))\n"
        "end\n"
        "function init(self)\n"
        "    local cams = camera.get_cameras()\n"
        "    assert(#cams == 1)\n"
        "    local cam = cams[1]\n"
        "    local cx = render.get_window_width() / 2\n"
        "    local cy = render.get_window_height() / 2\n"
        "    local s = camera.world_to_screen(vmath.vector3(0, 0, -camera.get_near_z(cam)), cam)\n"
        "    assert_near(s.x, cx)\n"
        "    assert_near(s.y, cy)\n"
        "    assert_near(s.z, camera.get_near_z(cam))\n"
        "end\n";

    dmRender::HRenderScript         render_script = dmRender::NewRenderScript(m_Context, LuaSourceFromString(script));
    dmRender::HRenderScriptInstance inst          = dmRender::NewRenderScriptInstance(m_Context, render_script);
    ASSERT_EQ(dmRender::RENDER_SCRIPT_RESULT_OK, dmRender::InitRenderScriptInstance(inst));
    dmRender::DeleteRenderScriptInstance(inst);
    dmRender::DeleteRenderScript(m_Context, render_script);
    dmRender::DeleteRenderCamera(m_Context, cam_handle);
}

TEST_F(dmRenderScriptTest, TestCameraScreenWorldRoundtrip)
{
    // Perspective camera
    dmRender::HRenderCamera cam_handle = dmRender::NewRenderCamera(m_Context);

    dmMessage::URL cam_url = {};
    cam_url.m_Socket   = dmHashString64("main");
    cam_url.m_Path     = dmHashString64("test_go");
    cam_url.m_Fragment = dmHashString64("camera");
    dmRender::SetRenderCameraURL(m_Context, cam_handle, &cam_url);

    dmRender::RenderCameraData data = {};
    data.m_Viewport                 = dmVMath::Vector4(0.0f, 0.0f, 1.0f, 1.0f);
    data.m_Fov                      = 60.0f;
    data.m_NearZ                    = 0.5f;
    data.m_FarZ                     = 250.0f;
    data.m_AspectRatio              = 2.0f;
    data.m_OrthographicProjection   = 0;
    data.m_AutoAspectRatio          = 0;
    dmRender::SetRenderCameraData(m_Context, cam_handle, &data);

    dmVMath::Point3 pos(4.0f, 3.0f, 2.0f);
    dmVMath::Quat   rot(0.0f, 0.0f, 0.0f, 1.0f);
    dmRender::UpdateRenderCamera(m_Context, cam_handle, &pos, &rot);

    const char* script =
        "local function assert_near(a,b)\n"
        "    assert(math.abs(a-b) < 1e-3, tostring(a)..' ~= '..tostring(b))\n"
        "end\n"
        "function init(self)\n"
        "    local cam = camera.get_cameras()[1]\n"
        "    local x, y, z = 8, 3, 7\n"
        "    local w = camera.screen_to_world(vmath.vector3(x,y,z), cam)\n"
        "    local s = camera.world_to_screen(w, cam)\n"
        "    assert_near(s.x, x)\n"
        "    assert_near(s.y, y)\n"
        "    assert_near(s.z, z)\n"
        "end\n";

    dmRender::HRenderScript         render_script = dmRender::NewRenderScript(m_Context, LuaSourceFromString(script));
    dmRender::HRenderScriptInstance inst          = dmRender::NewRenderScriptInstance(m_Context, render_script);
    ASSERT_EQ(dmRender::RENDER_SCRIPT_RESULT_OK, dmRender::InitRenderScriptInstance(inst));
    dmRender::DeleteRenderScriptInstance(inst);
    dmRender::DeleteRenderScript(m_Context, render_script);
    dmRender::DeleteRenderCamera(m_Context, cam_handle);
}
TEST_F(dmRenderScriptTest, TestCameraScreenToWorldOrthographic)
{
    // Create an orthographic camera with near=1, far=100
    dmRender::HRenderCamera cam_handle = dmRender::NewRenderCamera(m_Context);

    dmMessage::URL cam_url = {};
    cam_url.m_Socket   = dmHashString64("main");
    cam_url.m_Path     = dmHashString64("test_go");
    cam_url.m_Fragment = dmHashString64("camera");
    dmRender::SetRenderCameraURL(m_Context, cam_handle, &cam_url);

    dmRender::RenderCameraData data = {};
    data.m_Viewport                 = dmVMath::Vector4(0.0f, 0.0f, 1.0f, 1.0f);
    data.m_Fov                      = 60.0f; // ignored in ortho
    data.m_NearZ                    = 1.0f;
    data.m_FarZ                     = 100.0f;
    data.m_AspectRatio              = 2.0f;
    data.m_OrthographicZoom         = 1.0f;
    data.m_OrthographicProjection   = 1;
    data.m_AutoAspectRatio          = 0;
    dmRender::SetRenderCameraData(m_Context, cam_handle, &data);

    // Update matrices with identity transform at origin
    dmVMath::Point3 pos(0.0f, 0.0f, 0.0f);
    dmVMath::Quat   rot(0.0f, 0.0f, 0.0f, 1.0f);
    dmRender::UpdateRenderCamera(m_Context, cam_handle, &pos, &rot);

    const char* script =
        "local function assert_near(a,b)\n"
        "    assert(math.abs(a-b) < 1e-3, tostring(a)..' ~= '..tostring(b))\n"
        "end\n"
        "function init(self)\n"
        "    local cams = camera.get_cameras()\n"
        "    assert(#cams == 1)\n"
        "    local cam = cams[1]\n"
        "    local cx = render.get_window_width() / 2\n"
        "    local cy = render.get_window_height() / 2\n"
        "    local pn = camera.screen_to_world(vmath.vector3(cx, cy, camera.get_near_z(cam)), cam)\n"
        "    assert_near(pn.x, 0)\n"
        "    assert_near(pn.y, 0)\n"
        "    assert_near(pn.z, -camera.get_near_z(cam))\n"
        "    local pf = camera.screen_to_world(vmath.vector3(cx, cy, camera.get_far_z(cam)), cam)\n"
        "    assert_near(pf.x, 0)\n"
        "    assert_near(pf.y, 0)\n"
        "    assert_near(pf.z, -camera.get_far_z(cam))\n"
        "    local p0 = camera.screen_xy_to_world(cx, cy, cam)\n"
        "    assert_near(p0.x, 0)\n"
        "    assert_near(p0.y, 0)\n"
        "    assert_near(p0.z, -camera.get_near_z(cam))\n"
        "end\n";

    dmRender::HRenderScript                  render_script = dmRender::NewRenderScript(m_Context, LuaSourceFromString(script));
    dmRender::HRenderScriptInstance          inst          = dmRender::NewRenderScriptInstance(m_Context, render_script);
    ASSERT_EQ(dmRender::RENDER_SCRIPT_RESULT_OK, dmRender::InitRenderScriptInstance(inst));
    dmRender::DeleteRenderScriptInstance(inst);
    dmRender::DeleteRenderScript(m_Context, render_script);
    dmRender::DeleteRenderCamera(m_Context, cam_handle);
}

TEST_F(dmRenderScriptTest, TestCameraScreenToWorldViewport)
{
    // Orthographic camera with viewport covering left half of the window
    dmRender::HRenderCamera cam_handle = dmRender::NewRenderCamera(m_Context);

    dmMessage::URL cam_url = {};
    cam_url.m_Socket   = dmHashString64("main");
    cam_url.m_Path     = dmHashString64("test_go");
    cam_url.m_Fragment = dmHashString64("camera");
    dmRender::SetRenderCameraURL(m_Context, cam_handle, &cam_url);

    dmRender::RenderCameraData data = {};
    data.m_Viewport                 = dmVMath::Vector4(0.0f, 0.0f, 0.5f, 1.0f); // left half
    data.m_Fov                      = 60.0f;
    data.m_NearZ                    = 1.0f;
    data.m_FarZ                     = 100.0f;
    data.m_AspectRatio              = 2.0f;
    data.m_OrthographicZoom         = 1.0f;
    data.m_OrthographicProjection   = 1;
    data.m_AutoAspectRatio          = 0;
    dmRender::SetRenderCameraData(m_Context, cam_handle, &data);

    dmVMath::Point3 pos(0.0f, 0.0f, 0.0f);
    dmVMath::Quat   rot(0.0f, 0.0f, 0.0f, 1.0f);
    dmRender::UpdateRenderCamera(m_Context, cam_handle, &pos, &rot);

    const char* script =
        "local function assert_near(a,b)\n"
        "    assert(math.abs(a-b) < 1e-3, tostring(a)..' ~= '..tostring(b))\n"
        "end\n"
        "function init(self)\n"
        "    local cams = camera.get_cameras()\n"
        "    local cam = cams[1]\n"
        "    local cx = render.get_window_width() * 0.25 -- center of left-half viewport\n"
        "    local cy = render.get_window_height() * 0.5\n"
        "    local p = camera.screen_to_world(vmath.vector3(cx, cy, camera.get_near_z(cam)), cam)\n"
        "    assert_near(p.x, 0)\n"
        "    assert_near(p.y, 0)\n"
        "    local p0 = camera.screen_xy_to_world(cx, cy, cam)\n"
        "    assert_near(p0.x, 0)\n"
        "    assert_near(p0.y, 0)\n"
        "    assert_near(p0.z, -camera.get_near_z(cam))\n"
        "end\n";

    dmRender::HRenderScript                  render_script = dmRender::NewRenderScript(m_Context, LuaSourceFromString(script));
    dmRender::HRenderScriptInstance          inst          = dmRender::NewRenderScriptInstance(m_Context, render_script);
    ASSERT_EQ(dmRender::RENDER_SCRIPT_RESULT_OK, dmRender::InitRenderScriptInstance(inst));
    dmRender::DeleteRenderScriptInstance(inst);
    dmRender::DeleteRenderScript(m_Context, render_script);
    dmRender::DeleteRenderCamera(m_Context, cam_handle);
}

TEST_F(dmRenderScriptTest, TestCameraScreenToWorld_Ortho_LargeCoords_ExplicitURL)
{
    // Orthographic camera with explicit URL and large screen coordinates
    dmRender::HRenderCamera cam_handle = dmRender::NewRenderCamera(m_Context);

    dmMessage::URL cam_url = {};
    cam_url.m_Socket   = dmHashString64("main");
    cam_url.m_Path     = dmHashString64("go");
    cam_url.m_Fragment = dmHashString64("camera1");
    dmRender::SetRenderCameraURL(m_Context, cam_handle, &cam_url);

    dmRender::RenderCameraData data = {};
    data.m_Viewport                 = dmVMath::Vector4(0.0f, 0.0f, 1.0f, 1.0f);
    data.m_Fov                      = 60.0f; // ignored in ortho
    data.m_NearZ                    = 0.1f;
    data.m_FarZ                     = 1000.0f;
    data.m_AspectRatio              = 2.0f;
    data.m_OrthographicZoom         = 1.0f;
    data.m_OrthographicProjection   = 1;
    data.m_AutoAspectRatio          = 0;
    dmRender::SetRenderCameraData(m_Context, cam_handle, &data);

    dmVMath::Point3 pos(0.0f, 0.0f, 0.0f);
    dmVMath::Quat   rot(0.0f, 0.0f, 0.0f, 1.0f);
    dmRender::UpdateRenderCamera(m_Context, cam_handle, &pos, &rot);

    const char* script =
        "local function assert_near(a,b)\n"
        "    assert(math.abs(a-b) < 1e-3, tostring(a)..' ~= '..tostring(b))\n"
        "end\n"
        "function init(self)\n"
        "    local cams = camera.get_cameras()\n"
        "    assert(#cams >= 1)\n"
        "    local cam = cams[#cams]\n"
        "    local x, y = 2230, 818\n"
        "    local p0 = camera.screen_xy_to_world(x, y, cam)\n"
        "    assert_near(p0.z, -camera.get_near_z(cam))\n"
        "    local p1 = camera.screen_to_world(vmath.vector3(x, y, camera.get_near_z(cam)), cam)\n"
        "    assert_near(p1.z, -camera.get_near_z(cam))\n"
        "end\n";

    dmRender::HRenderScript                  render_script = dmRender::NewRenderScript(m_Context, LuaSourceFromString(script));
    dmRender::HRenderScriptInstance          inst          = dmRender::NewRenderScriptInstance(m_Context, render_script);
    ASSERT_EQ(dmRender::RENDER_SCRIPT_RESULT_OK, dmRender::InitRenderScriptInstance(inst));
    dmRender::DeleteRenderScriptInstance(inst);
    dmRender::DeleteRenderScript(m_Context, render_script);
    dmRender::DeleteRenderCamera(m_Context, cam_handle);
}

TEST_F(dmRenderScriptTest, TestComputeEnableDisable)
{
    const char* script =
    "function init(self)\n"
    "   render.set_compute('test_compute')\n"
    "   render.set_compute(hash('test_compute'))\n"
    "   render.set_compute(nil)\n"
    "   render.set_compute()\n"
    "end\n";
    dmRender::HRenderScript render_script = dmRender::NewRenderScript(m_Context, LuaSourceFromString(script));
    dmRender::HRenderScriptInstance render_script_instance = dmRender::NewRenderScriptInstance(m_Context, render_script);

    ASSERT_EQ(dmRender::RENDER_SCRIPT_RESULT_FAILED, dmRender::InitRenderScriptInstance(render_script_instance));
    dmRender::AddRenderScriptInstanceRenderResource(render_script_instance, "test_compute", (uint64_t) m_Compute, dmRender::RENDER_RESOURCE_TYPE_COMPUTE);
    ASSERT_EQ(dmRender::RENDER_SCRIPT_RESULT_OK, dmRender::InitRenderScriptInstance(render_script_instance));

    dmRender::DeleteRenderScriptInstance(render_script_instance);
    dmRender::DeleteRenderScript(m_Context, render_script);
}

TEST_F(dmRenderScriptTest, TestDispatch)
{
    const char* script =
    "function init(self)\n"
    "   self.cb = render.constant_buffer()\n"
    "   self.cb.tint = vmath.vector4(1,0,0,1)\n"
    "   render.set_compute('test_compute')\n"
    "   render.dispatch_compute(1,2,3, {constants = self.cb})\n"
    "   self.cb.tint = vmath.vector4(0,1,0,1)\n"
    "   render.set_compute()\n"
    "end\n";
    dmRender::HRenderScript render_script = dmRender::NewRenderScript(m_Context, LuaSourceFromString(script));
    dmRender::HRenderScriptInstance render_script_instance = dmRender::NewRenderScriptInstance(m_Context, render_script);

    ASSERT_EQ(dmRender::RENDER_SCRIPT_RESULT_FAILED, dmRender::InitRenderScriptInstance(render_script_instance));
    dmRender::AddRenderScriptInstanceRenderResource(render_script_instance, "test_compute", (uint64_t) m_Compute, dmRender::RENDER_RESOURCE_TYPE_COMPUTE);
    ASSERT_EQ(dmRender::RENDER_SCRIPT_RESULT_OK, dmRender::InitRenderScriptInstance(render_script_instance));

    dmArray<dmRender::Command>& commands = render_script_instance->m_CommandBuffer;
    ConsumeScriptCommands(render_script_instance);

    ASSERT_EQ(dmRender::COMMAND_TYPE_SET_COMPUTE, commands[0].m_Type);
    ASSERT_EQ(m_Compute, (dmRender::HComputeProgram) commands[0].m_Operands[0]);

    ASSERT_EQ(dmRender::COMMAND_TYPE_DISPATCH_COMPUTE, commands[1].m_Type);
    ASSERT_EQ(1, commands[1].m_Operands[0]);
    ASSERT_EQ(2, commands[1].m_Operands[1]);
    ASSERT_EQ(3, commands[1].m_Operands[2]);

    dmRender::HNamedConstantBuffer constant_buffer_clone = (dmRender::HNamedConstantBuffer)commands[1].m_Operands[3];
    ASSERT_NE((dmRender::HNamedConstantBuffer)0, constant_buffer_clone);
    dmVMath::Vector4* values = 0;
    uint32_t num_values = 0;
    ASSERT_TRUE(dmRender::GetNamedConstant(constant_buffer_clone, dmHashString64("tint"), &values, &num_values));
    ASSERT_EQ(1u, num_values);
    ASSERT_EQ(1.0f, values[0].getX());
    ASSERT_EQ(0.0f, values[0].getY());

    ASSERT_EQ(dmRender::COMMAND_TYPE_SET_COMPUTE, commands[2].m_Type);
    ASSERT_EQ(0, commands[2].m_Operands[0]);

    commands.SetSize(0);

    dmRender::DeleteRenderScriptInstance(render_script_instance);
    dmRender::DeleteRenderScript(m_Context, render_script);
}

extern "C" void dmExportedSymbols();
int             RunRenderScriptBenchmark(int argc, char** argv);

int main(int argc, char** argv)
{
    dmExportedSymbols();
    TestMainPlatformInit();
    dmDDF::RegisterAllTypes();
    for (int i = 1; i < argc; ++i)
    {
        if (strcmp(argv[i], "--benchmark-render-script") == 0)
        {
            return RunRenderScriptBenchmark(argc, argv);
        }
    }
    jc_test_init(&argc, argv);
    return jc_test_run_all();
}
