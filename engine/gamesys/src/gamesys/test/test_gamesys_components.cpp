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

#include "test_gamesys_private.h"
#include <input/input.h>
#include <dlib/thread.h>
#include "gamesys/gamesys_context_private.h"
extern "C" {
#include <lua/lualib.h>
}
#include "../components/comp_factory.h"
#include "../geometry.h"
#include "../scripts/script_window.h"

using namespace dmVMath;

class GamesysErrorLogCapture;
static void CaptureGamesysErrorLog(LogSeverity severity, const char* domain, const char* formatted_string);
static GamesysErrorLogCapture* g_GamesysErrorLogCapture = 0;

static bool WaitForGamesysErrorLogCapture()
{
    uint64_t stop_time = dmTime::GetMonotonicTime() + 5000000;
    while (dmLog::GetPendingLogCount() != 0 && dmTime::GetMonotonicTime() < stop_time)
    {
        dmTime::Sleep(1000);
    }
    return dmLog::GetPendingLogCount() == 0;
}

class GamesysErrorLogCapture
{
public:
    GamesysErrorLogCapture()
    {
        assert(g_GamesysErrorLogCapture == 0);
        g_GamesysErrorLogCapture = this;
        dmLogRegisterListener(CaptureGamesysErrorLog);
        WaitForGamesysErrorLogCapture();
        m_Output.SetSize(0);
    }

    ~GamesysErrorLogCapture()
    {
        dmLogUnregisterListener(CaptureGamesysErrorLog);
        if (g_GamesysErrorLogCapture == this)
            g_GamesysErrorLogCapture = 0;
    }

    void Append(const char* formatted_string)
    {
        uint32_t len = (uint32_t)strlen(formatted_string);
        m_Output.OffsetCapacity(len + 1);
        m_Output.PushArray(formatted_string, len);
    }

    bool Empty() const
    {
        return WaitForGamesysErrorLogCapture() && m_Output.Size() == 0;
    }

    bool Contains(const char* needle)
    {
        WaitForGamesysErrorLogCapture();
        return strstr(Output(), needle) != 0;
    }

    const char* Output()
    {
        WaitForGamesysErrorLogCapture();
        if (m_Output.Size() == 0)
        {
            return "";
        }
        if (m_Output[m_Output.Size() - 1] != '\0')
        {
            m_Output.OffsetCapacity(1);
            m_Output.Push('\0');
        }
        return m_Output.Begin();
    }

private:
    dmArray<char> m_Output;
};

static bool GamesysErrorLogCaptureEmpty(GamesysErrorLogCapture& log_capture)
{
    bool empty = log_capture.Empty();
    if (!empty)
    {
        printf("Unexpected GAMESYS error log output:\n%s", log_capture.Output());
    }
    return empty;
}

static void CaptureGamesysErrorLog(LogSeverity severity, const char* domain, const char* formatted_string)
{
    if (severity < LOG_SEVERITY_ERROR || g_GamesysErrorLogCapture == 0 || strcmp(domain, "GAMESYS") != 0)
        return;

    if (strstr(formatted_string, "Log server started on port") != 0)
        return;

    g_GamesysErrorLogCapture->Append(formatted_string);
}

static void PostSpritePlayAnimation(dmGameObject::HCollection collection, dmhash_t go_id, dmhash_t component_id, dmhash_t animation_id, float offset, float playback_rate)
{
    dmMessage::URL msg_url;
    dmMessage::ResetURL(&msg_url);
    msg_url.m_Socket = dmGameObject::GetMessageSocket(collection);
    msg_url.m_Path = go_id;
    msg_url.m_Fragment = component_id;

    dmGameSystemDDF::PlayAnimation msg;
    msg.m_Id = animation_id;
    msg.m_Offset = offset;
    msg.m_PlaybackRate = playback_rate;

    ASSERT_EQ(dmMessage::RESULT_OK, dmMessage::PostDDF(&msg, &msg_url, &msg_url, (uintptr_t)go_id, 0, 0));
}

static void PostSpriteFlip(dmGameObject::HCollection collection, dmhash_t go_id, dmhash_t component_id, bool horizontal, bool vertical)
{
    dmMessage::URL msg_url;
    dmMessage::ResetURL(&msg_url);
    msg_url.m_Socket = dmGameObject::GetMessageSocket(collection);
    msg_url.m_Path = go_id;
    msg_url.m_Fragment = component_id;

    dmGameSystemDDF::SetFlipHorizontal horizontal_msg;
    horizontal_msg.m_Flip = horizontal;
    ASSERT_EQ(dmMessage::RESULT_OK, dmMessage::PostDDF(&horizontal_msg, &msg_url, &msg_url, 0, 0, 0));

    dmGameSystemDDF::SetFlipVertical vertical_msg;
    vertical_msg.m_Flip = vertical;
    ASSERT_EQ(dmMessage::RESULT_OK, dmMessage::PostDDF(&vertical_msg, &msg_url, &msg_url, 0, 0, 0));
}

static void* GetSpriteComponent(dmGameObject::HInstance instance, dmhash_t component_id)
{
    uint32_t component_type = 0;
    dmGameObject::HComponent component = 0;
    dmGameObject::HComponentWorld world = 0;
    EXPECT_EQ(dmGameObject::RESULT_OK, dmGameObject::GetComponent(instance, component_id, &component_type, &component, &world));
    EXPECT_NE((void*)0, component);
    return component;
}

TEST_F(SoundTest, UpdateSoundResource)
{
    // import 'resource' lua api among others
    dmGameSystem::ScriptLibContext scriptlibcontext;
    scriptlibcontext.m_Factory         = m_Factory;
    scriptlibcontext.m_Register        = m_Register;
    scriptlibcontext.m_LuaState        = dmScript::GetLuaState(m_ScriptContext);
    scriptlibcontext.m_GraphicsContext = m_GraphicsContext;
    scriptlibcontext.m_ScriptContext   = m_ScriptContext;

    dmGameSystem::InitializeScriptLibs(scriptlibcontext);

    const char* go_path = "/sound/updated_sound.goc";
    dmhash_t comp_name = dmHashString64("dynamic-sound"); // id of soundc component
    dmhash_t prop_name = dmHashString64("sound"); // property of sound data resource within a sound component

    // Create gameobject
    dmGameObject::HInstance go = Spawn(m_Factory, m_Collection, go_path, dmHashString64("/go"));
    ASSERT_NE(0, go);

    // Get hash of the sounddata resource
    dmhash_t soundata_hash = 0;
    GetResourceProperty(go, comp_name, prop_name, &soundata_hash);

    HResourceDescriptor descp = dmResource::FindByHash(m_Factory, soundata_hash);
    dmLogInfo("Original size: %d", ResourceDescriptorGetResourceSize(descp));
    ASSERT_EQ(42270+32, dmResource::GetResourceSize(descp));  // valid.wav. Size returned is always +16 from size of wav: sound_data->m_Size + sizeof(SoundData) from sound_null.cpp;

    // Update sound component with custom buffer from lua. See set_sound.script:update()
    ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
    ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));

    // Check the size of the updated resource

    descp = dmResource::FindByHash(m_Factory, soundata_hash);
    dmLogInfo("New size: %d", ResourceDescriptorGetResourceSize(descp));
    ASSERT_EQ(98510 + 32, ResourceDescriptorGetResourceSize(descp));  // replacement.wav. Size returned is always +16 from size of wav: sound_data->m_Size + sizeof(SoundData) from sound_null.cpp;

    ASSERT_TRUE(dmGameObject::Final(m_Collection));

    // release GO
    DeleteInstance(m_Collection, go);

    // release lua api deps
    dmGameSystem::FinalizeScriptLibs(scriptlibcontext);
}

TEST_F(SoundTest, LuaCallback)
{
    // import 'resource' lua api among others
    dmGameSystem::ScriptLibContext scriptlibcontext;
    scriptlibcontext.m_Factory         = m_Factory;
    scriptlibcontext.m_Register        = m_Register;
    scriptlibcontext.m_LuaState        = dmScript::GetLuaState(m_ScriptContext);
    scriptlibcontext.m_GraphicsContext = m_GraphicsContext;
    scriptlibcontext.m_ScriptContext   = m_ScriptContext;

    dmGameSystem::InitializeScriptLibs(scriptlibcontext);

    const char* go_path = "/sound/luacallback.goc";

    // Create gameobject
    dmGameObject::HInstance go = Spawn(m_Factory, m_Collection, go_path, dmHashString64("/go"));
    ASSERT_NE(0, go);

    // Update sound component with custom buffer from lua. See set_sound.script:update()
    ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
    ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));

    // Update sound system once to ensure state updates etc.
    dmSound::Update();

    // Allow for one more update for messages to go through
    ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
    ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));

    ASSERT_TRUE(dmGameObject::Final(m_Collection));

    // release GO
    DeleteInstance(m_Collection, go);

    // release lua api deps
    dmGameSystem::FinalizeScriptLibs(scriptlibcontext);
}

class SoundBroadcastTest : public ScriptBaseTest
{
    public:
    SoundBroadcastTest()
    {
        SetContentFolder("sound");
        m_ExtraConfig = "[sound]\nmax_sound_instances = 2\n";
    }

    void RunBroadcast(uint32_t free_slots)
    {
        lua_pushinteger(m_Scriptlibcontext.m_LuaState, free_slots);
        lua_setglobal(m_Scriptlibcontext.m_LuaState, "free_slots");
        ASSERT_TRUE(dmGameObject::Init(m_Collection));
        ASSERT_NE((dmGameObject::HInstance)0, Spawn(m_Factory, m_Collection, "/sound/broadcast.goc", dmHashString64("/pair")));
        ASSERT_NE((dmGameObject::HInstance)0, Spawn(m_Factory, m_Collection, "/sound/broadcast_controller.goc", dmHashString64("/controller")));
        if (free_slots == 2)
        {
            // Start both voices, then let the null backend finish the non-looping voice.
            ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
            ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));
            ASSERT_EQ(dmSound::RESULT_OK, dmSound::Update());
        }

        WaitForTestsDone(20, false, 0);
    }

    void RunPlayRelay(const char* prototype)
    {
        ASSERT_TRUE(dmGameObject::Init(m_Collection));
        ASSERT_NE((dmGameObject::HInstance)0, Spawn(m_Factory, m_Collection, prototype, dmHashString64("/player")));
        WaitForTestsDone(20, false, 0);
    }

    void RunWithReplacedSender(bool complete_play)
    {
        dmGameObject::HCollection pending = dmGameObject::NewCollection("pending", m_Factory, m_Register, 1, 0);
        ASSERT_NE((dmGameObject::HCollection)0, pending);
        dmMessage::HSocket socket = dmGameObject::GetMessageSocket(pending);
        ASSERT_TRUE(dmGameObject::Init(pending));
        ASSERT_NE((dmGameObject::HInstance)0, Spawn(m_Factory, pending, "/sound/valid_sound.goc", dmHashString64("/target")));

        ASSERT_TRUE(dmGameObject::Init(m_Collection));
        const char* owner = "/sound/callback_owner.goc";
        dmhash_t id = dmHashString64("/sender");
        dmGameObject::HInstance original = Spawn(m_Factory, m_Collection, owner, id);
        ASSERT_NE((dmGameObject::HInstance)0, original);
        if (complete_play)
        {
            ASSERT_TRUE(dmGameObject::DispatchMessages(pending, &socket, 1));
        }

        dmGameObject::Delete(m_Collection, original, false);
        ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));
        ASSERT_NE((dmGameObject::HInstance)0, Spawn(m_Factory, m_Collection, owner, id));

        if (complete_play)
        {
            ASSERT_TRUE(dmGameObject::Update(pending, &m_UpdateContext));
            ASSERT_TRUE(dmGameObject::PostUpdate(pending));
        }
        else
        {
            // Collection unload consumes pending requests without dispatching them.
            ASSERT_EQ(2u, dmMessage::Consume(socket));
        }

        dmGameObject::DeleteCollection(pending);
        WaitForTestsDone(20, false, 0);
    }

};

// A second component rejecting a broadcast must leave the accepted play's callback intact.
TEST_F(SoundBroadcastTest, OneComponentAccepts)
{
    RunBroadcast(1);
}

// If both components reject the play, freeing its callback twice can swap later callbacks.
TEST_F(SoundBroadcastTest, BothComponentsReject)
{
    RunBroadcast(0);
}

// The second component finishes before the first loop and must deliver the only callback.
TEST_F(SoundBroadcastTest, SecondComponentFinishesFirst)
{
    RunBroadcast(2);
}

// A script forwarding play_sound through sound.play(".") must not receive its own requests.
TEST_F(SoundBroadcastTest, ScriptForwardsPlayOnce)
{
    RunPlayRelay("/sound/play_relay.goc");
}

// GUI scripts must also receive only the explicit play_sound and the requested completion.
TEST_F(SoundBroadcastTest, GuiScriptForwardsPlayOnce)
{
    RunPlayRelay("/sound/play_relay_gui.goc");
}

// Dropping a queued play must not release a replacement script's callback at the same URL.
TEST_F(SoundBroadcastTest, SenderReplacedBeforeDispatch)
{
    RunWithReplacedSender(false);
}

// A queued completion for the original script must not invoke its replacement's callback.
TEST_F(SoundBroadcastTest, SenderReplacedBeforeCompletion)
{
    RunWithReplacedSender(true);
}

// Reloading a GUI must release the old sound callback without invoking it or losing the new one.
TEST_F(SoundBroadcastTest, GuiReloadReleasesCallback)
{
    ASSERT_TRUE(dmGameObject::Init(m_Collection));
    ASSERT_NE((dmGameObject::HInstance)0, Spawn(m_Factory, m_Collection, "/sound/callback_reload.goc", dmHashString64("/player")));
    dmMessage::HSocket socket = dmGameObject::GetMessageSocket(m_Collection);
    ASSERT_TRUE(dmGameObject::DispatchMessages(m_Collection, &socket, 1));
    ASSERT_EQ(dmResource::RESULT_OK, dmResource::ReloadResource(m_Factory, "/sound/callback_reload.guic", 0));
    WaitForTestsDone(20, false, 0);
}

TEST_F(SoundTest, DelayedSoundStoppedBeforePlay)
{
    // import 'resource' lua api among others
    dmGameSystem::ScriptLibContext scriptlibcontext;
    scriptlibcontext.m_Factory         = m_Factory;
    scriptlibcontext.m_Register        = m_Register;
    scriptlibcontext.m_LuaState        = dmScript::GetLuaState(m_ScriptContext);
    scriptlibcontext.m_GraphicsContext = m_GraphicsContext;
    scriptlibcontext.m_ScriptContext   = m_ScriptContext;

    dmGameSystem::InitializeScriptLibs(scriptlibcontext);

    const char* go_path = "/sound/delayed_sound_stopped_before_play.goc";

    // Create gameobject
    dmGameObject::HInstance go = Spawn(m_Factory, m_Collection, go_path, dmHashString64("/go"));
    ASSERT_NE(0, go);

    lua_State* L = scriptlibcontext.m_LuaState;

    bool tests_done = false;
    while (!tests_done)
    {
        ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
        ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));

        // check if tests are done
        lua_getglobal(L, "tests_done");
        tests_done = lua_toboolean(L, -1);
        lua_pop(L, 1);
    }

    ASSERT_TRUE(dmGameObject::Final(m_Collection));

    // release GO
    DeleteInstance(m_Collection, go);

    // release lua api deps
    dmGameSystem::FinalizeScriptLibs(scriptlibcontext);
}

TEST_F(SoundTest, LuaSetSpeedToZero)
{
    dmGameSystem::ScriptLibContext scriptlibcontext;
    scriptlibcontext.m_Factory         = m_Factory;
    scriptlibcontext.m_Register        = m_Register;
    scriptlibcontext.m_LuaState        = dmScript::GetLuaState(m_ScriptContext);
    scriptlibcontext.m_GraphicsContext = m_GraphicsContext;
    scriptlibcontext.m_ScriptContext   = m_ScriptContext;
    scriptlibcontext.m_JobContext      = m_JobContext;

    dmGameSystem::InitializeScriptLibs(scriptlibcontext);

    const char* go_path = "/sound/set_speed_zero.goc";
    dmGameObject::HInstance go = Spawn(m_Factory, m_Collection, go_path, dmHashString64("/go"));
    ASSERT_NE(0, go);

    EXPECT_TRUE(UpdateAndWaitUntilDone(scriptlibcontext, m_Collection, &m_UpdateContext, false, "tests_done"));

    dmGameObject::PropertyDesc property_desc;
    dmGameObject::PropertyOptions property_opt;
    ASSERT_EQ(dmGameObject::PROPERTY_RESULT_OK, dmGameObject::GetProperty(go, dmHashString64("sound"), dmHashString64("speed"), property_opt, property_desc));
    ASSERT_EQ(0.0f, property_desc.m_Variant.m_Number);

    ASSERT_TRUE(dmGameObject::Final(m_Collection));

    DeleteInstance(m_Collection, go);

    dmGameSystem::FinalizeScriptLibs(scriptlibcontext);
}


TEST_P(ResourcePropTest, ResourceRefCounting)
{
    const char* go_path = "/resource/res_getset_prop.goc";
    const ResourcePropParams& p = GetParam();
    void* resources[] = {0x0, 0x0, 0x0};
    const char* paths[] = {p.m_ResourcePath, p.m_ResourcePathNotFound, p.m_ResourcePathInvExt};
    dmhash_t path_hashes[] = {0, 0, 0};
    // Acquire new resource
    for (uint32_t i = 0; i < 3; ++i)
    {
        if (*paths[i] != 0) {
            path_hashes[i] = dmHashString64(paths[i]);
            dmResource::Result res = dmResource::Get(m_Factory, paths[i], &resources[i]);
            if (i == 1) { // second resource is non-existing by design
                ASSERT_EQ(dmResource::RESULT_RESOURCE_NOT_FOUND, res);
            } else {
                ASSERT_EQ(dmResource::RESULT_OK, res);
            }
        }
    }
    dmhash_t prop_name = dmHashString64(p.m_PropertyName);
    dmhash_t new_res_hash = path_hashes[0];
    dmhash_t new_res_hash_not_found = path_hashes[1];
    dmhash_t new_res_hash_inv_ext = path_hashes[2];

    const char* component_name[] = {p.m_Component0, p.m_Component1, p.m_Component2, p.m_Component3, p.m_Component4, p.m_Component5};
    for(uint32_t i = 0; i < 6; ++i)
    {
        if(component_name[i] == 0)
            break;
        dmhash_t comp_name = dmHashString64(component_name[i]);

        // Spawn a go with all supported component types
        dmGameObject::HInstance go = Spawn(m_Factory, m_Collection, go_path, dmHashString64("/go"));
        ASSERT_NE(0, go);

        dmhash_t orig_res_hash;
        GetResourceProperty(go, comp_name, prop_name, &orig_res_hash);

        // Spawn is expected to inc the ref count
        uint32_t orig_rc = dmResource::GetRefCount(m_Factory, orig_res_hash);
        ASSERT_LT(0u, orig_rc);
        uint32_t new_rc = dmResource::GetRefCount(m_Factory, new_res_hash);
        ASSERT_LT(0u, new_rc);

        // Spawn/delete are balanced w.r.t ref count
        DeleteInstance(m_Collection, go);
        go = Spawn(m_Factory, m_Collection, go_path, dmHashString64("/go"));
        ASSERT_EQ(orig_rc, dmResource::GetRefCount(m_Factory, orig_res_hash));

        // Graceful failure when resource does not exist
        if (new_res_hash_not_found != 0)
        {
            ASSERT_EQ(dmGameObject::PROPERTY_RESULT_RESOURCE_NOT_FOUND, SetResourceProperty(go, comp_name, prop_name, new_res_hash_not_found));
            ASSERT_EQ(orig_rc, dmResource::GetRefCount(m_Factory, orig_res_hash));
        }

        // Graceful failure when resource has incorrect extension
        if (new_res_hash_inv_ext != 0)
        {
            ASSERT_EQ(dmGameObject::PROPERTY_RESULT_UNSUPPORTED_VALUE, SetResourceProperty(go, comp_name, prop_name, new_res_hash_inv_ext));
            ASSERT_EQ(orig_rc, dmResource::GetRefCount(m_Factory, orig_res_hash));
        }

        // No release when setting prop to different resource
        ASSERT_EQ(dmGameObject::PROPERTY_RESULT_OK, SetResourceProperty(go, comp_name, prop_name, new_res_hash));
        dmhash_t res_hash;
        GetResourceProperty(go, comp_name, prop_name, &res_hash);
        ASSERT_EQ(new_res_hash, res_hash);
        ASSERT_EQ(orig_rc, dmResource::GetRefCount(m_Factory, orig_res_hash));
        ASSERT_EQ(new_rc + 1, dmResource::GetRefCount(m_Factory, new_res_hash));

        // Acquire it again when setting prop back to original
        ASSERT_EQ(dmGameObject::PROPERTY_RESULT_OK, SetResourceProperty(go, comp_name, prop_name, orig_res_hash));
        ASSERT_EQ(orig_rc + 1, dmResource::GetRefCount(m_Factory, orig_res_hash));
        ASSERT_EQ(new_rc, dmResource::GetRefCount(m_Factory, new_res_hash));

        // Setting to same val has no effect on ref counting
        ASSERT_EQ(dmGameObject::PROPERTY_RESULT_OK, SetResourceProperty(go, comp_name, prop_name, orig_res_hash));
        ASSERT_EQ(orig_rc + 1, dmResource::GetRefCount(m_Factory, orig_res_hash));

        DeleteInstance(m_Collection, go);
    }
    for (uint32_t i = 0; i < 3; ++i)
    {
        if (resources[i]) {
            dmResource::Release(m_Factory, resources[i]);
        }
    }
}

TEST_F(ResourceComponentTest, ModelTexturePropertyAllTextureSlots)
{
    const char* go_path = "/resource/res_getset_prop.goc";
    const char* tex_path = "/resource/texture_valid_png.texturec";
    dmhash_t tex_hash = dmHashString64(tex_path);
    dmhash_t comp_name = dmHashString64("model");

    void* tex_res = 0x0;
    ASSERT_EQ(dmResource::RESULT_OK, dmResource::Get(m_Factory, tex_path, &tex_res));

    dmGameObject::HInstance go = Spawn(m_Factory, m_Collection, go_path, dmHashString64("/go"));
    ASSERT_NE(0, go);

    char prop_buf[32];
    dmGameObject::PropertyOptions opt;
    for (uint32_t i = 0; i < dmRender::RenderObject::MAX_TEXTURE_COUNT; ++i)
    {
        dmSnPrintf(prop_buf, sizeof(prop_buf), "texture%u", i);
        dmhash_t prop = dmHashString64(prop_buf);
        dmGameObject::PropertyVar v(tex_hash);
        ASSERT_EQ(dmGameObject::PROPERTY_RESULT_OK, dmGameObject::SetProperty(go, comp_name, prop, opt, v));

        dmGameObject::PropertyDesc desc;
        ASSERT_EQ(dmGameObject::PROPERTY_RESULT_OK, dmGameObject::GetProperty(go, comp_name, prop, opt, desc));
        ASSERT_EQ(dmGameObject::PROPERTY_TYPE_HASH, desc.m_Variant.m_Type);
        ASSERT_EQ(tex_hash, desc.m_Variant.m_Hash);
    }

    DeleteInstance(m_Collection, go);
    dmResource::Release(m_Factory, tex_res);
}

class MixedSpriteTest : public InlineRenderTest<ResourceComponentTest>
{
};

// Sprites precede tilemaps in component traversal. They must keep that order
// at equal depth even though the tilemap submits its items before consumption.
TEST_F(MixedSpriteTest, SpriteAndTilemapDrawOrder)
{
    ASSERT_TRUE(dmGameObject::Init(m_Collection));
    ASSERT_NE((dmGameObject::HInstance)0, Spawn(m_Factory, m_Collection, "/resource/sprite.goc", dmHashString64("/sprites")));
    ASSERT_NE((dmGameObject::HInstance)0, Spawn(m_Factory, m_Collection, "/resource/tilemap.goc", dmHashString64("/tilemaps")));
    ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
    DrawInlineCollection(m_GameSystem, m_Collection, 0, 1);

    // Both prototypes have three components and each tilemap covers one region.
    ASSERT_EQ(6u, dmRender::TestGetSortedRenderListCount(m_RenderContext));
    for (uint32_t i = 0; i < 6; ++i)
    {
        uint32_t index = dmRender::TestGetSortedRenderListEntry(m_RenderContext, i);
        const dmRender::RenderListEntry& entry = dmRender::TestGetRenderListEntry(m_RenderContext, index);
        dmRender::TestRenderListDispatch dispatch = dmRender::TestGetRenderListDispatch(m_RenderContext, entry.m_Dispatch);
        ASSERT_EQ(i < 3, dispatch.m_DispatchFn == dmGameSystem::GetSpriteRenderDispatch());
    }

    ASSERT_TRUE(dmGameObject::Final(m_Collection));
}

// Cancelling a frame must release its reserved position. Repeated visits to
// the same world in the next frame share one dispatch and draw both snapshots.
TEST_F(SpriteTest, InlineSpriteDispatchLifetime)
{
    ASSERT_TRUE(dmGameObject::Init(m_Collection));
    ASSERT_NE((dmGameObject::HInstance)0, Spawn(m_Factory, m_Collection, "/sprite/valid_sprite.goc", dmHashString64("/go")));
    ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));

    ASSERT_TRUE(dmGameSystem::BeginFrame(m_GameSystem));
    dmGameSystem::BeginRender(m_GameSystem, 0, 0, false);
    ASSERT_TRUE(dmGameSystem::Render(m_GameSystem, m_Collection));
    ASSERT_TRUE(dmGameSystem::PostUpdate(m_GameSystem, m_Collection));
    dmGameSystem::EndRender(m_GameSystem);

    ASSERT_TRUE(dmGameSystem::BeginFrame(m_GameSystem));
    dmGameSystem::BeginRender(m_GameSystem, 0, 0, false);
    ASSERT_TRUE(dmGameSystem::Render(m_GameSystem, m_Collection));
    ASSERT_TRUE(dmGameSystem::Render(m_GameSystem, m_Collection));
    ASSERT_TRUE(dmGameSystem::SubmitRender(m_GameSystem, 0, 0, 0));
    ASSERT_TRUE(dmGameSystem::PostUpdate(m_GameSystem, m_Collection));
    dmGameSystem::EndRender(m_GameSystem);

    ASSERT_EQ(1u, dmRender::TestGetRenderListDispatchCount(m_RenderContext));
    ASSERT_EQ(2u, dmRender::TestGetSortedRenderListCount(m_RenderContext));
    ASSERT_TRUE(dmGameObject::Final(m_Collection));
}

// Run real sprite assets through the same capture and submission calls as the engine.
class CapturedSpriteTest : public SpriteTest
{
    protected:
    void SetUpGameSystem(const dmGameSystem::ContextParams& params) override
    {
        m_GameSystem = dmGameSystem::NewContext(params, dmRender::RENDER_FRAME_PREPARATION_CONSUMER);
        ASSERT_NE((dmGameSystem::HContext)0, m_GameSystem);
    }

    bool Capture()
    {
        if (!dmGameSystem::BeginFrame(m_GameSystem) || !dmGameObject::Update(m_Collection, &m_UpdateContext))
        {
            return false;
        }

        dmGameSystem::BeginRender(m_GameSystem, 0.0f, m_UpdateContext.m_DT, false);
        return dmGameSystem::Render(m_GameSystem, m_Collection);
    }

    bool Draw()
    {
        dmGraphics::ResetDrawCount();
        bool submitted = dmGameSystem::SubmitRender(m_GameSystem, 0, m_UpdateContext.m_DT, 0);
        bool retired = dmGameSystem::PostUpdate(m_GameSystem, m_Collection);
        dmGameSystem::EndRender(m_GameSystem);
        return submitted && retired;
    }

    dmRender::RenderFrameUsage CaptureUsage()
    {
        return dmRender::GetRenderFrameUsage(dmGameSystem::GetComponentRenderFrame(m_GameSystem->m_ComponentRenderContext));
    }

    void GetBuffers(dmRender::HBufferedRenderBuffer* vertices, dmRender::HBufferedRenderBuffer* indices)
    {
        const dmRender::RenderListEntry& entry = dmRender::TestGetRenderListEntry(m_RenderContext, 0);
        dmRender::TestRenderListDispatch dispatch = dmRender::TestGetRenderListDispatch(m_RenderContext, entry.m_Dispatch);
        dmGameSystem::GetSpriteRenderBuffers(dispatch.m_UserData, vertices, indices);
    }

};

class CapturedResourceTest : public CapturedSpriteTest
{
    public:
    CapturedResourceTest()
    {
        SetContentFolder("resource");
    }

};

// Reloading a live sprite as a tilemap must create the new components without
// submitting their legacy draws to the consumer or leaving stale sprite draws.
TEST_F(CapturedResourceTest, ReloadSpriteAsTilemap)
{
    ASSERT_TRUE(dmGameObject::Init(m_Collection));
    const char* path = "/resource/sprite.goc";
    dmhash_t id = dmHashString64("/go");
    ASSERT_NE((dmGameObject::HInstance)0, Spawn(m_Factory, m_Collection, path, id));
    ASSERT_TRUE(Capture());
    ASSERT_TRUE(Draw());
    ASSERT_EQ(3u, dmRender::TestGetSortedRenderListCount(m_RenderContext));

    void* data;
    uint32_t size;
    ASSERT_EQ(dmResource::RESULT_OK, dmResource::GetRaw(m_Factory, "/resource/tilemap.goc", &data, &size));
    dmResource::Result result = dmResource::SetResource(m_Factory, dmHashString64(path), data, size);
    free(data);
    ASSERT_EQ(dmResource::RESULT_OK, result);

    dmGameObject::HInstance go = dmGameObject::GetInstanceFromIdentifier(m_Collection, id);
    ASSERT_NE((dmGameObject::HInstance)0, go);
    uint32_t type;
    dmGameObject::HComponent tilemap;
    ASSERT_EQ(dmGameObject::RESULT_OK, dmGameObject::GetComponent(go, dmHashString64("tilemap_1_1"), &type, &tilemap, 0));
    ASSERT_NE((dmGameObject::HComponent)0, tilemap);
    ASSERT_TRUE(Capture());
    ASSERT_TRUE(Draw());
    ASSERT_EQ(0u, dmGraphics::GetDrawCount());
    ASSERT_TRUE(dmGameObject::Final(m_Collection));
}

// Destroy the component and its attribute pool entry before drawing. The frame
// must still produce the original world transform and vertex colors.
TEST_F(CapturedSpriteTest, DrawAfterDeletion)
{
    ASSERT_TRUE(dmGameObject::Init(m_Collection));
    dmGameObject::HInstance go = Spawn(m_Factory, m_Collection, "/sprite/texture_transform_sprite.goc", dmHashString64("/go"),
                                       0, Point3(17, 3, 5), Quat::identity(), Vector3(1));
    ASSERT_NE((dmGameObject::HInstance)0, go);

    dmGameObject::PropertyOptions options;
    dmhash_t sprite = dmHashString64("sprite");
    dmhash_t color = dmHashString64("color");
    dmGameObject::PropertyVar red(Vector4(1, 0, 0, 1));
    dmGameObject::PropertyVar green(Vector4(0, 1, 0, 1));
    ASSERT_EQ(dmGameObject::PROPERTY_RESULT_OK, dmGameObject::SetProperty(go, sprite, color, options, red));
    ASSERT_TRUE(Capture());
    ASSERT_EQ(0u, dmRender::TestGetPersistentRenderItemCount(m_RenderContext));

    ASSERT_EQ(dmGameObject::PROPERTY_RESULT_OK, dmGameObject::SetProperty(go, sprite, color, options, green));
    dmGameObject::Delete(m_Collection, go, false);
    ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));
    ASSERT_TRUE(Draw());
    ASSERT_EQ(1u, dmGraphics::GetDrawCount());
    ASSERT_EQ(1u, dmRender::TestGetSortedRenderListCount(m_RenderContext));
    ASSERT_EQ(17.0f, dmRender::TestGetPersistentRenderItem(m_RenderContext, 0).m_WorldTransform.getTranslation().getX());

    dmGameSystem::MaterialResource* material;
    ASSERT_EQ(dmResource::RESULT_OK, dmResource::Get(m_Factory, "/sprite/material_attributes_texture_transform_valid.materialc", (void**)&material));
    dmGraphics::HVertexDeclaration declaration = dmRender::GetVertexDeclaration(material->m_Material);
    uint32_t offset = dmGraphics::GetVertexStreamOffset(declaration, color);
    uint32_t stride = dmGraphics::GetVertexDeclarationStride(declaration);
    dmResource::Release(m_Factory, material);

    dmRender::HBufferedRenderBuffer vertices, indices;
    GetBuffers(&vertices, &indices);
    ASSERT_EQ(4u * stride, dmGraphics::GetVertexBufferSize(dmRender::TestGetBufferedBuffer(vertices, 0)));
    const char* data = dmGraphics::TestGetVertexBufferData(dmRender::TestGetBufferedBuffer(vertices, 0));
    ASSERT_EQ(1.0f, ReadUnalignedFloat(data + offset));
    ASSERT_EQ(0.0f, ReadUnalignedFloat(data + offset + sizeof(float)));

    ASSERT_TRUE(Capture());
    ASSERT_TRUE(Draw());
    ASSERT_EQ(0u, dmGraphics::GetDrawCount());
    ASSERT_FALSE(dmRender::TestGetPersistentRenderItem(m_RenderContext, 0).m_Enabled);
}

// Shared sprites batch into one draw. Shrinking and growing the set must not
// submit stale items or allocate a fresh handle for a previously used slot.
TEST_F(CapturedSpriteTest, ReuseRenderItems)
{
    ASSERT_TRUE(dmGameObject::Init(m_Collection));
    dmGameObject::HInstance first = Spawn(m_Factory, m_Collection, "/sprite/valid_sprite.goc", dmHashString64("/first"));
    dmGameObject::HInstance second = Spawn(m_Factory, m_Collection, "/sprite/valid_sprite.goc", dmHashString64("/second"));
    ASSERT_NE((dmGameObject::HInstance)0, first);
    ASSERT_NE((dmGameObject::HInstance)0, second);

    ASSERT_TRUE(Capture());
    ASSERT_TRUE(Draw());
    ASSERT_EQ(1u, dmGraphics::GetDrawCount());
    ASSERT_EQ(2u, dmRender::TestGetSortedRenderListCount(m_RenderContext));
    uint32_t generation = dmRender::TestGetPersistentRenderItem(m_RenderContext, 1).m_Generation;

    dmGameObject::Delete(m_Collection, first, false);
    ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));
    ASSERT_TRUE(Capture());
    ASSERT_TRUE(Draw());
    ASSERT_EQ(1u, dmRender::TestGetSortedRenderListCount(m_RenderContext));
    ASSERT_FALSE(dmRender::TestGetPersistentRenderItem(m_RenderContext, 1).m_Enabled);

    ASSERT_NE((dmGameObject::HInstance)0, Spawn(m_Factory, m_Collection, "/sprite/textureless.goc", dmHashString64("/third")));
    ASSERT_TRUE(Capture());
    ASSERT_TRUE(Draw());
    ASSERT_EQ(2u, dmGraphics::GetDrawCount());
    ASSERT_EQ(2u, dmRender::TestGetPersistentRenderItemCount(m_RenderContext));
    ASSERT_EQ(generation, dmRender::TestGetPersistentRenderItem(m_RenderContext, 1).m_Generation);
}

// Deleting the first sprite moves the last one in memory. Equal-depth sprites
// must keep their relative draw order even when their render slots change.
TEST_F(CapturedSpriteTest, SpriteOrderAfterDeletion)
{
    ASSERT_TRUE(dmGameObject::Init(m_Collection));
    dmGameObject::HInstance sprites[3];
    for (uint32_t i = 0; i < DM_ARRAY_SIZE(sprites); ++i)
    {
        sprites[i] = Spawn(m_Factory, m_Collection, "/sprite/valid_sprite.goc", i + 1, 0,
                           Point3(i + 1, 0, 0), Quat::identity(), Vector3(1));
        ASSERT_NE((dmGameObject::HInstance)0, sprites[i]);
    }

    ASSERT_TRUE(Capture());
    ASSERT_TRUE(Draw());
    dmGameObject::Delete(m_Collection, sprites[0], false);
    ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));

    ASSERT_TRUE(Capture());
    ASSERT_TRUE(Draw());
    ASSERT_EQ(2u, dmRender::TestGetSortedRenderListCount(m_RenderContext));
    for (uint32_t i = 0; i < 2; ++i)
    {
        uint32_t index = dmRender::TestGetSortedRenderListEntry(m_RenderContext, i);
        ASSERT_EQ((float)(i + 2), dmRender::TestGetRenderListEntry(m_RenderContext, index).m_WorldPosition.getX());
    }

    // The last sprite now occupies the first physical slot. Repeated compaction
    // must keep both survivors in order and reuse storage for just two pointers.
    void* world = dmGameObject::GetWorld(m_Collection, dmGameObject::GetComponentTypeIndex(m_Collection, dmHashString64("spritec")));
    const void* scratch = 0;
    for (uint32_t pass = 0; pass < 2; ++pass)
    {
        for (uint32_t i = 0; i < 2 * m_GameSystem->m_SpriteContext.m_MaxSpriteCount; ++i)
        {
            dmGameObject::HInstance temporary = Spawn(m_Factory, m_Collection, "/sprite/valid_sprite.goc", 4);
            ASSERT_NE((dmGameObject::HInstance)0, temporary);
            dmGameObject::Delete(m_Collection, temporary, false);
            ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));
        }

        uint32_t capacity;
        const void* storage = dmGameSystem::GetSpriteOrderScratch(world, &capacity);
        ASSERT_NE((const void*)0, storage);
        ASSERT_EQ(2u, capacity);
        if (pass)
        {
            ASSERT_EQ(scratch, storage);
        }

        scratch = storage;
    }

    ASSERT_TRUE(Capture());
    ASSERT_TRUE(Draw());
    ASSERT_EQ(2u, dmRender::TestGetSortedRenderListCount(m_RenderContext));
    uint32_t survivor = dmRender::TestGetSortedRenderListEntry(m_RenderContext, 0);
    ASSERT_EQ(2.0f, dmRender::TestGetRenderListEntry(m_RenderContext, survivor).m_WorldPosition.getX());

    // Moving a sprite across the other one in Z must still reverse their order.
    dmGameObject::SetPosition(sprites[2], Point3(3, 0, 1));
    ASSERT_TRUE(Capture());
    ASSERT_TRUE(Draw());
    uint32_t first = dmRender::TestGetSortedRenderListEntry(m_RenderContext, 0);

    dmGameObject::SetPosition(sprites[2], Point3(3, 0, -1));
    ASSERT_TRUE(Capture());
    ASSERT_TRUE(Draw());
    ASSERT_NE(first, dmRender::TestGetSortedRenderListEntry(m_RenderContext, 0));

    ASSERT_TRUE(dmGameObject::Final(m_Collection));
}

// A replacement sprite must draw after the survivor even when another
// collection creates a sprite between deletion and respawn.
TEST_F(SpriteTest, SpriteOrderAfterRespawn)
{
    ASSERT_TRUE(dmGameObject::Init(m_Collection));
    const char* path = "/sprite/valid_sprite.goc";
    dmGameObject::HInstance first = Spawn(m_Factory, m_Collection, path, 1, 0, Point3(1, 0, 0), Quat::identity(), Vector3(1));
    ASSERT_NE((dmGameObject::HInstance)0, first);
    ASSERT_NE((dmGameObject::HInstance)0, Spawn(m_Factory, m_Collection, path, 2, 0, Point3(2, 0, 0), Quat::identity(), Vector3(1)));
    ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
    DrawInlineCollection(m_GameSystem, m_Collection, 0, 1);

    dmGameObject::Delete(m_Collection, first, false);
    ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));
    dmGameObject::HCollection other = dmGameObject::NewCollection("other", m_Factory, m_Register, 1, 0);
    ASSERT_TRUE(dmGameObject::Init(other));
    ASSERT_NE((dmGameObject::HInstance)0, Spawn(m_Factory, other, path, 1));
    ASSERT_NE((dmGameObject::HInstance)0, Spawn(m_Factory, m_Collection, path, 3, 0, Point3(3, 0, 0), Quat::identity(), Vector3(1)));

    const dmRender::SortOrder orders[] = { dmRender::SORT_NONE, dmRender::SORT_BACK_TO_FRONT };
    for (uint32_t i = 0; i < DM_ARRAY_SIZE(orders); ++i)
    {
        ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
        DrawInlineCollection(m_GameSystem, m_Collection, 0, 1, orders[i]);
        ASSERT_EQ(2u, dmRender::TestGetSortedRenderListCount(m_RenderContext));
        for (uint32_t j = 0; j < 2; ++j)
        {
            uint32_t index = dmRender::TestGetSortedRenderListEntry(m_RenderContext, j);
            EXPECT_EQ((float)(j + 2), dmRender::TestGetRenderListEntry(m_RenderContext, index).m_WorldPosition.getX());
        }
    }

    ASSERT_TRUE(dmGameObject::Final(other));
    dmGameObject::DeleteCollection(other);
    ASSERT_TRUE(dmGameObject::Final(m_Collection));
}

// SORT_NONE must keep surviving sprites in submission order across depths
// and batch keys when deleting the first sprite moves the last into its slot.
TEST_F(SpriteTest, UnsortedSpriteOrderAfterDeletion)
{
    ASSERT_TRUE(dmGameObject::Init(m_Collection));
    const float depths[] = { 0, 2, 1, 3 };
    dmGameObject::HInstance sprites[DM_ARRAY_SIZE(depths)];
    for (uint32_t i = 0; i < DM_ARRAY_SIZE(sprites); ++i)
    {
        const char* path = i == 2 ? "/sprite/textureless.goc" : "/sprite/valid_sprite.goc";
        sprites[i] = Spawn(m_Factory, m_Collection, path, i + 1, 0, Point3(i + 1, 0, depths[i]), Quat::identity(), Vector3(1));
        ASSERT_NE((dmGameObject::HInstance)0, sprites[i]);
    }

    ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
    DrawInlineCollection(m_GameSystem, m_Collection, 0, 1, dmRender::SORT_NONE);
    dmGameObject::Delete(m_Collection, sprites[0], false);
    ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));

    ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
    dmGraphics::ResetDrawCount();
    DrawInlineCollection(m_GameSystem, m_Collection, 0, 1, dmRender::SORT_NONE);
    ASSERT_EQ(3u, dmRender::TestGetSortedRenderListCount(m_RenderContext));
    for (uint32_t i = 0; i < 3; ++i)
    {
        uint32_t index = dmRender::TestGetSortedRenderListEntry(m_RenderContext, i);
        ASSERT_EQ((float)(i + 2), dmRender::TestGetRenderListEntry(m_RenderContext, index).m_WorldPosition.getX());
    }

    // The textureless sprite separates the two otherwise batchable sprites.
    ASSERT_EQ(3u, dmGraphics::GetDrawCount());
    dmGameObject::Delete(m_Collection, sprites[2], false);
    ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));

    // The remaining sprites share a batch but have different depths.
    ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
    dmGraphics::ResetDrawCount();
    DrawInlineCollection(m_GameSystem, m_Collection, 0, 1, dmRender::SORT_NONE);
    ASSERT_EQ(1u, dmGraphics::GetDrawCount());
    ASSERT_EQ(2u, dmRender::TestGetSortedRenderListCount(m_RenderContext));
    uint32_t first = dmRender::TestGetSortedRenderListEntry(m_RenderContext, 0);
    ASSERT_EQ(2.0f, dmRender::TestGetRenderListEntry(m_RenderContext, first).m_WorldPosition.getX());
    ASSERT_TRUE(dmGameObject::Final(m_Collection));
}

// The game side follows the parent's live transform, but an already captured
// frame must keep its own matrix. Both scale messages and properties affect capture.
TEST_F(CapturedSpriteTest, CaptureParentTransformAndSpriteScale)
{
    dmGameObject::HInstance parent = dmGameObject::New(m_Collection, 0);
    ASSERT_NE((dmGameObject::HInstance)0, parent);
    ASSERT_TRUE(dmGameObject::Init(m_Collection));
    dmGameObject::HInstance child = Spawn(m_Factory, m_Collection, "/sprite/valid_sprite.goc", dmHashString64("/child"));
    ASSERT_NE((dmGameObject::HInstance)0, child);
    ASSERT_EQ(dmGameObject::RESULT_OK, dmGameObject::SetParent(child, parent));
    dmGameObject::SetPosition(parent, Point3(10, 0, 0));

    dmMessage::URL receiver;
    receiver.m_Socket = dmGameObject::GetMessageSocket(m_Collection);
    receiver.m_Path = dmHashString64("/child");
    receiver.m_Fragment = dmHashString64("sprite");
    dmGameSystemDDF::SetScale scale;
    scale.m_Scale = Vector3(2, 1, 1);
    ASSERT_EQ(dmMessage::RESULT_OK, dmMessage::PostDDF(&scale, &receiver, &receiver, 0, 0, 0));
    ASSERT_TRUE(Capture());

    dmGameObject::SetPosition(parent, Point3(20, 0, 0));
    dmGameObject::UpdateTransforms(m_Collection);
    ASSERT_EQ(20.0f, dmGameObject::GetWorldPosition(child).getX());
    ASSERT_TRUE(Draw());
    Matrix4 first = dmRender::TestGetPersistentRenderItem(m_RenderContext, 0).m_WorldTransform;
    ASSERT_EQ(10.0f, first.getTranslation().getX());
    ASSERT_EQ(2.0f, first.getCol0().getX());

    dmGameObject::PropertyOptions options;
    ASSERT_EQ(dmGameObject::PROPERTY_RESULT_OK, dmGameObject::SetProperty(child, receiver.m_Fragment, dmHashString64("scale.x"), options, dmGameObject::PropertyVar(1.0)));
    ASSERT_TRUE(Capture());
    ASSERT_TRUE(Draw());
    Matrix4 second = dmRender::TestGetPersistentRenderItem(m_RenderContext, 0).m_WorldTransform;
    ASSERT_EQ(20.0f, second.getTranslation().getX());
    ASSERT_EQ(1.0f, second.getCol0().getX());

    // Change back from identity by writing just one axis.
    ASSERT_EQ(dmGameObject::PROPERTY_RESULT_OK, dmGameObject::SetProperty(child, receiver.m_Fragment, dmHashString64("scale.x"), options, dmGameObject::PropertyVar(3.0f)));
    ASSERT_TRUE(Capture());
    ASSERT_TRUE(Draw());
    ASSERT_EQ(3.0f, dmRender::TestGetPersistentRenderItem(m_RenderContext, 0).m_WorldTransform.getCol0().getX());
}

// Adjacent quads can reuse UVs only while their flip settings match.
TEST_F(CapturedSpriteTest, SharedDrawWithOppositeFlips)
{
    ASSERT_TRUE(dmGameObject::Init(m_Collection));
    ASSERT_NE((dmGameObject::HInstance)0, Spawn(m_Factory, m_Collection, "/sprite/valid_sprite.goc", dmHashString64("/first")));
    ASSERT_NE((dmGameObject::HInstance)0, Spawn(m_Factory, m_Collection, "/sprite/valid_sprite.goc", dmHashString64("/second")));
    ASSERT_NE((dmGameObject::HInstance)0, Spawn(m_Factory, m_Collection, "/sprite/valid_sprite.goc", dmHashString64("/third")));
    PostSpriteFlip(m_Collection, dmHashString64("/second"), dmHashString64("sprite"), true, false);
    PostSpriteFlip(m_Collection, dmHashString64("/third"), dmHashString64("sprite"), true, false);

    ASSERT_TRUE(Capture());
    ASSERT_TRUE(Draw());
    ASSERT_EQ(1u, dmGraphics::GetDrawCount());

    dmRender::HBufferedRenderBuffer vertices, indices;
    GetBuffers(&vertices, &indices);
    dmGraphics::HVertexBuffer buffer = dmRender::TestGetBufferedBuffer(vertices, 0);
    const uint32_t stride = 6 * sizeof(float);
    ASSERT_EQ(12u * stride, dmGraphics::GetVertexBufferSize(buffer));

    // The second and third quads both mirror the first horizontally.
    const char* uv = dmGraphics::TestGetVertexBufferData(buffer) + 4 * sizeof(float);
    ASSERT_NE(ReadUnalignedFloat(uv), ReadUnalignedFloat(uv + 3 * stride));
    for (uint32_t i = 0; i < 4; ++i)
    {
        ASSERT_EQ(0, memcmp(uv + i * stride, uv + (7 - i) * stride, 2 * sizeof(float)));
        ASSERT_EQ(0, memcmp(uv + i * stride, uv + (11 - i) * stride, 2 * sizeof(float)));
    }
}

// Changing vertex stride between batches must align both the vertex data and its indices.
TEST_F(CapturedSpriteTest, MixedVertexStrides)
{
    ASSERT_TRUE(dmGameObject::Init(m_Collection));
    ASSERT_NE((dmGameObject::HInstance)0, Spawn(m_Factory, m_Collection, "/sprite/valid_sprite.goc", dmHashString64("/quad")));
    dmGameObject::HInstance scalar = Spawn(m_Factory, m_Collection, "/sprite/attribute_stride.goc", dmHashString64("/scalar"));
    ASSERT_NE((dmGameObject::HInstance)0, scalar);

    // Move the scalar sprite across the quad in Z to test both batch orders.
    uint32_t previous_first = 0;
    for (uint32_t i = 0; i < 2; ++i)
    {
        dmGameObject::SetPosition(scalar, Point3(1, 0, i == 0 ? -1 : 1));
        ASSERT_TRUE(Capture());
        ASSERT_TRUE(Draw());
        ASSERT_EQ(2u, dmGraphics::GetDrawCount());

        // Four 24-byte vertices need 4 bytes of padding before a 20-byte vertex.
        // In the opposite order, four 20-byte vertices need 16 bytes of padding.
        uint32_t first = dmRender::TestGetSortedRenderListEntry(m_RenderContext, 0);
        if (i)
        {
            ASSERT_NE(previous_first, first);
        }

        previous_first = first;

        bool quad_first = dmRender::TestGetRenderListEntry(m_RenderContext, first).m_WorldPosition.getX() == 0.0f;
        uint32_t second_stride = quad_first ? 20 : 24;
        uint32_t second_vertex = quad_first ? 5 : 4;

        dmRender::HBufferedRenderBuffer vertices, indices;
        GetBuffers(&vertices, &indices);
        dmGraphics::HVertexBuffer vb = dmRender::TestGetBufferedBuffer(vertices, 0);
        dmGraphics::HIndexBuffer ib = dmRender::TestGetBufferedBuffer(indices, 0);
        ASSERT_EQ((second_vertex + 4) * second_stride, dmGraphics::GetVertexBufferSize(vb));
        ASSERT_EQ(12u * sizeof(uint16_t), dmGraphics::GetIndexBufferSize(ib));

        uint16_t index;
        memcpy(&index, dmGraphics::TestGetIndexBufferData(ib) + 6 * sizeof(uint16_t), sizeof(index));
        ASSERT_EQ(second_vertex, index);
        const char* position = dmGraphics::TestGetVertexBufferData(vb) + index * second_stride;
        ASSERT_EQ(1.0f, ReadUnalignedFloat(position + 3 * sizeof(float)));
    }
}

class LargeSpriteTest : public SpriteTest
{
    public:
    LargeSpriteTest()
    {
        m_projectOptions.m_MaxInstances = 20000;
        m_ExtraConfig = "[sprite]\nmax_count = 20000\n";
    }

    void SetEnabled(uint32_t first, uint32_t count, bool enabled)
    {
        const dmDDF::Descriptor* message = enabled ? dmGameObjectDDF::Enable::m_DDFDescriptor : dmGameObjectDDF::Disable::m_DDFDescriptor;
        dmMessage::URL receiver;
        receiver.m_Socket = dmGameObject::GetMessageSocket(m_Collection);
        receiver.m_Fragment = dmHashString64("sprite");
        for (uint32_t i = 0; i < count; ++i)
        {
            receiver.m_Path = first + i;
            ASSERT_EQ(dmMessage::RESULT_OK, dmMessage::Post(0, &receiver, message->m_NameHash, 0, (uintptr_t)message, 0, 0, 0));
        }
    }

    template <typename Index>
    void DrawAndCheckIndices(uint32_t quads, uint32_t slice9_count, uint32_t last_quad_start)
    {
        ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
        DrawInlineCollection(m_GameSystem, m_Collection, 0, 1, dmRender::SORT_BACK_TO_FRONT);
        ASSERT_EQ(quads + slice9_count, dmRender::TestGetSortedRenderListCount(m_RenderContext));

        dmRender::HBufferedRenderBuffer vertices, indices;
        dmGameSystem::GetSpriteRenderBuffers(GetSpriteRenderState(m_RenderContext), &vertices, &indices);
        dmGraphics::HIndexBuffer ib = dmRender::TestGetBufferedBuffer(indices, 0);
        uint32_t index_count = quads * 6 + slice9_count * dmGameSystem::SLICE9_INDEX_COUNT;
        ASSERT_EQ(index_count * sizeof(Index), dmGraphics::GetIndexBufferSize(ib));

        const uint32_t offsets[] = { 0, 3, 2, 0, 2, 1 };
        Index last_quad[6];
        memcpy(last_quad, dmGraphics::TestGetIndexBufferData(ib) + (index_count - 6) * sizeof(Index), sizeof(last_quad));
        for (uint32_t i = 0; i < DM_ARRAY_SIZE(offsets); ++i)
        {
            ASSERT_EQ(last_quad_start + offsets[i], last_quad[i]);
        }
    }

};

// The worst-case padding estimate can exceed 16 bits even when both
// batches fit. The second draw must start at the first narrow vertex.
TEST_F(LargeSpriteTest, MixedVertexStridesWith16BitIndicesOnly)
{
    dmGraphics::TestSet32BitIndexSupport(dmRender::GetGraphicsContext(m_RenderContext), false);
    ASSERT_TRUE(dmGameObject::Init(m_Collection));
    const uint32_t batch_size = 6500;
    for (uint32_t id = 1; id <= 2 * batch_size; ++id)
    {
        bool wide = id <= batch_size;
        const char* path = wide ? "/sprite/valid_sprite.goc" : "/sprite/attribute_stride.goc";
        ASSERT_NE((dmGameObject::HInstance)0, Spawn(m_Factory, m_Collection, path, id, 0, Point3(0, 0, wide ? 1 : 0), Quat::identity(), Vector3(1)));
    }

    dmGraphics::ResetDrawCount();
    DrawAndCheckIndices<uint16_t>(2 * batch_size, 0, (batch_size - 1) * 4);
    ASSERT_EQ(2u, dmGraphics::GetDrawCount());
    const dmRender::RenderObject* second = dmGameSystem::GetSpriteRenderObject(GetSpriteRenderState(m_RenderContext), 1);
    ASSERT_EQ(batch_size * 4 * 24, second->m_VertexBufferOffsets[0]);
    ASSERT_EQ(batch_size * 6 * sizeof(uint16_t), second->m_VertexStart);
    ASSERT_TRUE(dmGameObject::Final(m_Collection));
}

// The first draw uses the full 16-bit range. The last quad must start
// a new draw with indices relative to its own vertex buffer offset.
TEST_F(LargeSpriteTest, SplitBatchWith16BitIndicesOnly)
{
    dmGraphics::TestSet32BitIndexSupport(dmRender::GetGraphicsContext(m_RenderContext), false);
    ASSERT_TRUE(dmGameObject::Init(m_Collection));
    const uint32_t batch_size = 16384;
    for (uint32_t id = 1; id <= batch_size + 1; ++id)
    {
        ASSERT_NE((dmGameObject::HInstance)0, Spawn(m_Factory, m_Collection, "/sprite/valid_sprite.goc", id));
    }

    dmGraphics::ResetDrawCount();
    DrawAndCheckIndices<uint16_t>(batch_size + 1, 0, 0);
    ASSERT_EQ(2u, dmGraphics::GetDrawCount());
    void* state = GetSpriteRenderState(m_RenderContext);
    ASSERT_EQ(batch_size * 6, dmGameSystem::GetSpriteRenderObject(state, 0)->m_VertexCount);
    const dmRender::RenderObject* second = dmGameSystem::GetSpriteRenderObject(state, 1);
    ASSERT_EQ(batch_size * 4 * 24, second->m_VertexBufferOffsets[0]);
    ASSERT_EQ(batch_size * 6 * sizeof(uint16_t), second->m_VertexStart);
    ASSERT_EQ(6u, second->m_VertexCount);
    ASSERT_TRUE(dmGameObject::Final(m_Collection));
}

// Resizing the vertex buffer must keep 32-bit indices when switching to a
// smaller stride pushes the last quad past the 16-bit limit.
TEST_F(LargeSpriteTest, MixedVertexStridesAfterResize)
{
    ASSERT_TRUE(dmGameObject::Init(m_Collection));
    const uint32_t count = 16385 + 6;
    for (uint32_t id = 1; id <= count; ++id)
    {
        bool wide = id >= 2 && id <= 7;
        const char* path = wide ? "/sprite/valid_sprite.goc" : "/sprite/attribute_stride.goc";
        ASSERT_NE((dmGameObject::HInstance)0, Spawn(m_Factory, m_Collection, path, id, 0, Point3(0, 0, wide ? 1 : 0), Quat::identity(), Vector3(1)));
    }

    SetEnabled(2, 6, false);
    DrawAndCheckIndices<uint32_t>(16385, 0, 65536);

    // Six wide quads occupy 576 bytes. The next 20-byte vertex starts at
    // byte 580 (index 29), even though only 24 vertices have been written.
    SetEnabled(2, 6, true);
    SetEnabled(count - 6, 7, false);
    DrawAndCheckIndices<uint32_t>(16384, 0, 65537);
    ASSERT_TRUE(dmGameObject::Final(m_Collection));
}

// Changing just the last quad to a smaller stride needs wider indices even
// though both the vertex bytes and the index count fit in the old buffers.
TEST_F(LargeSpriteTest, MixedVertexStridesWithoutGrowth)
{
    ASSERT_TRUE(dmGameObject::Init(m_Collection));
    const uint32_t quads = 16383;
    for (uint32_t id = 1; id <= quads; ++id)
    {
        ASSERT_NE((dmGameObject::HInstance)0, Spawn(m_Factory, m_Collection, "/sprite/valid_sprite.goc", id, 0, Point3(0, 0, 1), Quat::identity(), Vector3(1)));
    }

    DrawAndCheckIndices<uint16_t>(quads, 0, 65528);

    SetEnabled(quads, 1, false);
    ASSERT_NE((dmGameObject::HInstance)0, Spawn(m_Factory, m_Collection, "/sprite/attribute_stride.goc", quads + 1));
    DrawAndCheckIndices<uint32_t>(quads, 0, (65528 * 24 + 19) / 20);

    // Reuse the larger allocation but upload only 16 bits per index again.
    SetEnabled(quads + 1, 1, false);
    SetEnabled(quads, 1, true);
    DrawAndCheckIndices<uint16_t>(quads, 0, 65528);
    ASSERT_TRUE(dmGameObject::Final(m_Collection));
}

// The last quad references vertex 65535. WebGL 2 treats that value as a
// restart marker in a 16-bit index buffer, even after a vertex buffer resize.
TEST_F(LargeSpriteTest, PrimitiveRestartAfterResize)
{
    ASSERT_TRUE(dmGameObject::Init(m_Collection));
    for (uint32_t id = 1; id <= 19660; ++id)
    {
        ASSERT_NE((dmGameObject::HInstance)0, Spawn(m_Factory, m_Collection, "/sprite/attribute_stride.goc", id));
    }

    DrawAndCheckIndices<uint32_t>(19660, 0, 78636);
    dmGameObject::DeleteAll(m_Collection);
    ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));

    // Two 16-vertex slices and 16,376 quads grow the vertex data by 64 bytes.
    for (uint32_t id = 1; id <= 16378; ++id)
    {
        const char* path = id <= 2 ? "/sprite/sprite_slice9.goc" : "/sprite/valid_sprite.goc";
        Point3 position(0, 0, id <= 2 ? 1 : 0);
        ASSERT_NE((dmGameObject::HInstance)0, Spawn(m_Factory, m_Collection, path, id, 0, position, Quat::identity(), Vector3(1)));
    }

    DrawAndCheckIndices<uint32_t>(16376, 2, 65532);
    ASSERT_TRUE(dmGameObject::Final(m_Collection));
}

// A single wide sprite can only change the stride twice, regardless of sort
// order. It must not force a 32-bit upload for thousands of narrow quads.
TEST_F(LargeSpriteTest, SingleWideSpriteKeeps16BitIndices)
{
    ASSERT_TRUE(dmGameObject::Init(m_Collection));
    const char* path = "/sprite/attribute_stride_mat4.materialc";
    dmGameSystem::MaterialResource* material;
    ASSERT_EQ(dmResource::RESULT_OK, dmResource::Get(m_Factory, path, (void**)&material));
    dmGameObject::HInstance wide = Spawn(m_Factory, m_Collection, "/sprite/valid_sprite.goc", 1, 0, Point3(0, 0, 1), Quat::identity(), Vector3(1));
    ASSERT_NE((dmGameObject::HInstance)0, wide);
    ASSERT_EQ(dmGameObject::PROPERTY_RESULT_OK, SetHashProperty(wide, dmHashString64("sprite"), dmHashString64("material"), dmHashString64(path)));
    dmResource::Release(m_Factory, material);

    for (uint32_t id = 2; id <= 10000; ++id)
    {
        ASSERT_NE((dmGameObject::HInstance)0, Spawn(m_Factory, m_Collection, "/sprite/attribute_stride.goc", id));
    }

    // The wide quad occupies 16 slots at the narrower stride.
    DrawAndCheckIndices<uint16_t>(10000, 0, 40008);
    SetEnabled(1, 1, false);
    DrawAndCheckIndices<uint16_t>(9999, 0, 39992);
    ASSERT_TRUE(dmGameObject::Final(m_Collection));
}

// Adjacent sprites can share draw inputs while keeping different sizes and
// transforms. Alternating resources also exercise multiple draw tables.
TEST_F(SpriteTest, SharedSpriteDrawInputs)
{
    ASSERT_TRUE(dmGameObject::Init(m_Collection));
    dmGameObject::HInstance sprites[72];
    for (uint32_t i = 0; i < DM_ARRAY_SIZE(sprites); ++i)
    {
        const char* prototype = i < 4 || i % 2 == 0 ? "/sprite/textureless.goc" : "/sprite/valid_sprite.goc";
        sprites[i] = Spawn(m_Factory, m_Collection, prototype, i + 1, 0, Point3(100 + i, 0, 0), Quat::identity(), Vector3(1));
        ASSERT_NE((dmGameObject::HInstance)0, sprites[i]);
    }

    dmRender::FrustumOptions options;
    options.m_Matrix = Matrix4::orthographic(-10, 10, -10, 10, -10, 10);
    options.m_NumPlanes = dmRender::FRUSTUM_PLANES_ALL;
    ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
    DrawInlineCollection(m_GameSystem, m_Collection, &options, 1);
    ASSERT_EQ(0u, dmRender::TestGetSortedRenderListCount(m_RenderContext));

    dmGameObject::PropertyOptions property_options;
    dmGameObject::PropertyVar size(Vector3(400, 400, 0));
    for (uint32_t i = 0; i < DM_ARRAY_SIZE(sprites); i += 2)
    {
        ASSERT_EQ(dmGameObject::PROPERTY_RESULT_OK, dmGameObject::SetProperty(sprites[i], dmHashString64("sprite"),
                                                                              dmHashString64("size"), property_options, size));
    }

    ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
    DrawInlineCollection(m_GameSystem, m_Collection, &options, 1);
    ASSERT_EQ(36u, dmRender::TestGetSortedRenderListCount(m_RenderContext));
    for (uint32_t i = 0; i < DM_ARRAY_SIZE(sprites); ++i)
    {
        ASSERT_EQ((float)(100 + i), dmRender::TestGetRenderListEntry(m_RenderContext, i).m_WorldPosition.getX());
    }

    ASSERT_TRUE(dmGameObject::Final(m_Collection));
}

// The frame owns both overridden resources after the sprite releases them.
// Polygon data must still come from the captured atlas until the frame retires.
TEST_F(CapturedSpriteTest, RetainOverridesThroughDraw)
{
    ASSERT_TRUE(dmGameObject::Init(m_Collection));
    dmGameObject::HInstance go = Spawn(m_Factory, m_Collection, "/sprite/cursor.goc", dmHashString64("/go"));
    ASSERT_NE((dmGameObject::HInstance)0, go);

    const char* atlas_path = "/sprite/image_stale_animation_id_in_range.a.texturesetc";
    const char* material_path = "/sprite/material_attributes_texture_transform_valid.materialc";
    dmGameSystem::TextureSetResource* atlas;
    dmGameSystem::MaterialResource* material;
    ASSERT_EQ(dmResource::RESULT_OK, dmResource::Get(m_Factory, atlas_path, (void**)&atlas));
    ASSERT_EQ(dmResource::RESULT_OK, dmResource::Get(m_Factory, material_path, (void**)&material));

    dmhash_t sprite = dmHashString64("sprite");
    ASSERT_EQ(dmGameObject::PROPERTY_RESULT_OK, SetHashProperty(go, sprite, dmHashString64("material"), dmHashString64(material_path)));
    ASSERT_EQ(dmGameObject::PROPERTY_RESULT_OK, SetHashProperty(go, sprite, dmHashString64("image"), dmHashString64(atlas_path)));
    uint32_t atlas_refs = dmResource::GetRefCount(m_Factory, atlas);
    uint32_t material_refs = dmResource::GetRefCount(m_Factory, material);
    ASSERT_TRUE(Capture());
    ASSERT_EQ(atlas_refs + 1, dmResource::GetRefCount(m_Factory, atlas));
    ASSERT_EQ(material_refs + 1, dmResource::GetRefCount(m_Factory, material));

    dmGameObject::Delete(m_Collection, go, false);
    ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));
    ASSERT_EQ(atlas_refs, dmResource::GetRefCount(m_Factory, atlas));
    ASSERT_EQ(material_refs, dmResource::GetRefCount(m_Factory, material));
    ASSERT_TRUE(Draw());
    ASSERT_EQ(1u, dmGraphics::GetDrawCount());
    ASSERT_EQ(atlas_refs - 1, dmResource::GetRefCount(m_Factory, atlas));
    ASSERT_EQ(material_refs - 1, dmResource::GetRefCount(m_Factory, material));

    dmRender::HBufferedRenderBuffer vertices, indices;
    GetBuffers(&vertices, &indices);
    const dmGameSystemDDF::SpriteGeometry& geometry = atlas->m_TextureSet->m_Geometries[0];
    ASSERT_NE(dmGameSystemDDF::SPRITE_TRIM_MODE_OFF, geometry.m_TrimMode);
    ASSERT_EQ(geometry.m_Indices.m_Count * sizeof(uint16_t), dmGraphics::GetIndexBufferSize(dmRender::TestGetBufferedBuffer(indices, 0)));
    dmResource::Release(m_Factory, material);
    dmResource::Release(m_Factory, atlas);
}

// A change to the live slice after capture must not turn a nine-slice into a quad.
TEST_F(CapturedSpriteTest, FreezeSliceGeometry)
{
    ASSERT_TRUE(dmGameObject::Init(m_Collection));
    dmGameObject::HInstance go = Spawn(m_Factory, m_Collection, "/sprite/sprite_slice9.goc", dmHashString64("/go"));
    ASSERT_NE((dmGameObject::HInstance)0, go);
    ASSERT_TRUE(Capture());

    dmGameObject::PropertyOptions options;
    dmGameObject::PropertyVar slice(Vector4(0.0f));
    ASSERT_EQ(dmGameObject::PROPERTY_RESULT_OK, dmGameObject::SetProperty(go, dmHashString64("sprite"), dmHashString64("slice"), options, slice));
    ASSERT_TRUE(Draw());
    ASSERT_EQ(1u, dmGraphics::GetDrawCount());
    dmRender::HBufferedRenderBuffer vertices, indices;
    GetBuffers(&vertices, &indices);
    ASSERT_EQ(dmGameSystem::SLICE9_INDEX_COUNT * sizeof(uint16_t), dmGraphics::GetIndexBufferSize(dmRender::TestGetBufferedBuffer(indices, 0)));

    ASSERT_TRUE(Capture());
    ASSERT_TRUE(Draw());
    GetBuffers(&vertices, &indices);
    ASSERT_EQ(6u * sizeof(uint16_t), dmGraphics::GetIndexBufferSize(dmRender::TestGetBufferedBuffer(indices, 0)));
}

// The middle pass culls the sprite. The last pass must draw it again using
// a larger vertex layout and the same captured inputs.
TEST_F(CapturedSpriteTest, MultiplePassesWithMaterialOverride)
{
    ASSERT_TRUE(dmGameObject::Init(m_Collection));
    ASSERT_NE((dmGameObject::HInstance)0, Spawn(m_Factory, m_Collection, "/sprite/attribute_stride.goc", dmHashString64("/go")));
    dmGameSystem::MaterialResource* material;
    ASSERT_EQ(dmResource::RESULT_OK, dmResource::Get(m_Factory, "/sprite/attribute_stride_mat4.materialc", (void**)&material));

    const char* source =
        "function init(self) self.tiles = render.predicate({'tile'}) end\n"
        "function update(self)\n"
        "    render.draw(self.tiles)\n"
        "    local outside = vmath.matrix4_orthographic(5000, 5100, 5000, 5100, -10, 10)\n"
        "    render.draw(self.tiles, {frustum = outside})\n"
        "    render.enable_material('larger')\n"
        "    render.draw(self.tiles)\n"
        "    render.disable_material()\n"
        "end\n";
    dmLuaDDF::LuaSource lua_source = {};
    lua_source.m_Script.m_Data = (uint8_t*)source;
    lua_source.m_Script.m_Count = strlen(source);
    lua_source.m_Filename = "captured-sprite-passes";
    dmRender::HRenderScript script = dmRender::NewRenderScript(m_RenderContext, &lua_source);
    ASSERT_NE((dmRender::HRenderScript)0, script);
    dmRender::HRenderScriptInstance instance = dmRender::NewRenderScriptInstance(m_RenderContext, script);
    ASSERT_NE((dmRender::HRenderScriptInstance)0, instance);
    dmRender::AddRenderScriptInstanceRenderResource(instance, "larger", (uint64_t)material->m_Material, dmRender::RENDER_RESOURCE_TYPE_MATERIAL);
    ASSERT_EQ(dmRender::RENDER_SCRIPT_RESULT_OK, dmRender::InitRenderScriptInstance(instance));

    ASSERT_TRUE(Capture());
    ASSERT_EQ(dmRender::RENDER_SCRIPT_RESULT_OK, dmRender::DispatchRenderScriptInstance(instance));
    ASSERT_TRUE(dmGameSystem::SubmitRender(m_GameSystem, instance, m_UpdateContext.m_DT, 0));
    ASSERT_TRUE(dmGameSystem::PostUpdate(m_GameSystem, m_Collection));
    dmGameSystem::EndRender(m_GameSystem);
    ASSERT_EQ(2u, dmGraphics::GetDrawCount());
    ASSERT_EQ(1u, dmRender::TestGetPersistentRenderItemCount(m_RenderContext));

    dmRender::DeleteRenderScriptInstance(instance);
    dmRender::DeleteRenderScript(m_RenderContext, script);
    dmResource::Release(m_Factory, material);
}

// Visiting the same collection twice must preserve both snapshots. The next
// frame must disable the extra slot even though EndFrame ran for both captures.
TEST_F(CapturedSpriteTest, RepeatedCollectionCapture)
{
    ASSERT_TRUE(dmGameObject::Init(m_Collection));
    dmGameObject::HInstance go = Spawn(m_Factory, m_Collection, "/sprite/valid_sprite.goc", dmHashString64("/go"));
    ASSERT_NE((dmGameObject::HInstance)0, go);
    ASSERT_TRUE(Capture());

    dmGameObject::SetPosition(go, Point3(12, 0, 0));
    ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
    ASSERT_TRUE(dmGameSystem::Render(m_GameSystem, m_Collection));
    ASSERT_TRUE(Draw());
    ASSERT_EQ(2u, dmRender::TestGetSortedRenderListCount(m_RenderContext));
    ASSERT_EQ(0.0f, dmRender::TestGetPersistentRenderItem(m_RenderContext, 0).m_WorldTransform.getTranslation().getX());
    ASSERT_EQ(12.0f, dmRender::TestGetPersistentRenderItem(m_RenderContext, 1).m_WorldTransform.getTranslation().getX());

    ASSERT_TRUE(Capture());
    ASSERT_TRUE(Draw());
    ASSERT_EQ(1u, dmRender::TestGetSortedRenderListCount(m_RenderContext));
    ASSERT_FALSE(dmRender::TestGetPersistentRenderItem(m_RenderContext, 1).m_Enabled);
}

// Matching material overrides should need only one draw record, just like
// default bindings. A single override must still split the draw.
TEST_F(CapturedSpriteTest, ShareMaterialOverride)
{
    ASSERT_TRUE(dmGameObject::Init(m_Collection));
    dmGameObject::HInstance first = Spawn(m_Factory, m_Collection, "/sprite/valid_sprite.goc", dmHashString64("/first"));
    dmGameObject::HInstance second = Spawn(m_Factory, m_Collection, "/sprite/valid_sprite.goc", dmHashString64("/second"));
    ASSERT_NE((dmGameObject::HInstance)0, first);
    ASSERT_NE((dmGameObject::HInstance)0, second);

    ASSERT_TRUE(Capture());
    dmRender::RenderFrameUsage shared = CaptureUsage();
    ASSERT_TRUE(Draw());

    const char* path = "/sprite/material_local_vertexspace.materialc";
    dmGameSystem::MaterialResource* material;
    ASSERT_EQ(dmResource::RESULT_OK, dmResource::Get(m_Factory, path, (void**)&material));
    dmhash_t sprite = dmHashString64("sprite");
    dmhash_t property = dmHashString64("material");
    ASSERT_EQ(dmGameObject::PROPERTY_RESULT_OK, SetHashProperty(first, sprite, property, dmHashString64(path)));
    ASSERT_TRUE(Capture());
    dmRender::RenderFrameUsage split = CaptureUsage();
    ASSERT_TRUE(Draw());
    ASSERT_EQ(2u, dmGraphics::GetDrawCount());

    ASSERT_EQ(dmGameObject::PROPERTY_RESULT_OK, SetHashProperty(second, sprite, property, dmHashString64(path)));
    uint32_t refs = dmResource::GetRefCount(m_Factory, material);
    ASSERT_TRUE(Capture());
    dmRender::RenderFrameUsage matched = CaptureUsage();
    EXPECT_EQ(refs + 1, dmResource::GetRefCount(m_Factory, material));
    ASSERT_TRUE(Draw());
    ASSERT_EQ(refs, dmResource::GetRefCount(m_Factory, material));
    dmResource::Release(m_Factory, material);
    ASSERT_EQ(1u, dmGraphics::GetDrawCount());
    ASSERT_EQ(2u, dmRender::TestGetSortedRenderListCount(m_RenderContext));
    ASSERT_GT(split.m_PayloadBytes, matched.m_PayloadBytes);
    ASSERT_EQ(shared.m_PayloadBytes, matched.m_PayloadBytes);
}

// Interleaved A/B/A constants must copy only two values. Editing the live B
// after capture must not affect this frame or keep stale copies in the next.
TEST_F(CapturedSpriteTest, ShareCapturedConstants)
{
    ASSERT_TRUE(dmGameObject::Init(m_Collection));
    const char* path = "/sprite/material_local_vertexspace.materialc";
    dmGameSystem::MaterialResource* material;
    ASSERT_EQ(dmResource::RESULT_OK, dmResource::Get(m_Factory, path, (void**)&material));
    dmhash_t sprite = dmHashString64("sprite");
    dmhash_t name = dmHashString64("user_var1");
    dmGameObject::PropertyOptions options;
    dmGameObject::PropertyVar a(Vector4(0.25f));
    dmGameObject::PropertyVar b(Vector4(0.25f, 0.25f, 0.25f, 0.75f));
    dmGameObject::HInstance sprites[3];
    for (uint32_t i = 0; i < DM_ARRAY_SIZE(sprites); ++i)
    {
        sprites[i] = Spawn(m_Factory, m_Collection, "/sprite/valid_sprite.goc", i + 1);
        ASSERT_NE((dmGameObject::HInstance)0, sprites[i]);
        ASSERT_EQ(dmGameObject::PROPERTY_RESULT_OK, SetHashProperty(sprites[i], sprite, dmHashString64("material"), dmHashString64(path)));
        ASSERT_EQ(dmGameObject::PROPERTY_RESULT_OK, dmGameObject::SetProperty(sprites[i], sprite, name, options, i == 1 ? b : a));
    }

    ASSERT_TRUE(Capture());
    dmRender::RenderFrameUsage alternating = CaptureUsage();
    ASSERT_EQ(dmGameObject::PROPERTY_RESULT_OK, dmGameObject::SetProperty(sprites[1], sprite, name, options, a));
    ASSERT_TRUE(Draw());
    ASSERT_EQ(2u, dmGraphics::GetDrawCount());
    ASSERT_TRUE(Capture());
    dmRender::RenderFrameUsage identical = CaptureUsage();
    ASSERT_EQ(dmGameObject::PROPERTY_RESULT_OK, dmGameObject::SetProperty(sprites[0], sprite, name, options, b));
    ASSERT_TRUE(Draw());
    ASSERT_EQ(1u, dmGraphics::GetDrawCount());
    ASSERT_EQ(3u, dmRender::TestGetSortedRenderListCount(m_RenderContext));
    dmGraphics::HProgram program = dmRender::GetMaterialProgram(material->m_Material);
    dmGraphics::HUniformLocation location = dmRender::GetMaterialConstantLocation(material->m_Material, name);
    ASSERT_NE(dmGraphics::INVALID_UNIFORM_LOCATION, location);
    const char* data = (const char*)dmGraphics::TestGetPerDrawUniformData(m_GraphicsContext, program, location);
    ASSERT_NE((const char*)0, data);
    ASSERT_EQ(0.25f, ReadUnalignedFloat(data + 3 * sizeof(float)));
    dmResource::Release(m_Factory, material);
    ASSERT_GT(identical.m_CopiedBytes, 0u);
    ASSERT_EQ(2 * identical.m_CopiedBytes, alternating.m_CopiedBytes);
    ASSERT_GT(alternating.m_PayloadBytes, identical.m_PayloadBytes);
}

// Different constants must keep separate draws while sharing the same atlas
// frame, even when another texture set or frame appears between the sprites.
TEST_F(CapturedSpriteTest, ShareAnimationAcrossConstants)
{
    ASSERT_TRUE(dmGameObject::Init(m_Collection));
    const char* path = "/sprite/material_local_vertexspace.materialc";
    dmGameSystem::MaterialResource* material;
    ASSERT_EQ(dmResource::RESULT_OK, dmResource::Get(m_Factory, path, (void**)&material));
    const dmhash_t sprite = dmHashString64("sprite");
    const dmhash_t name = dmHashString64("user_var1");
    dmGameObject::PropertyOptions options;
    dmGameObject::HInstance sprites[4];
    for (uint32_t i = 0; i < DM_ARRAY_SIZE(sprites); ++i)
    {
        const char* prototype = i == 1 ? "/sprite/valid_sprite.goc" : "/sprite/cursor.goc";
        sprites[i] = Spawn(m_Factory, m_Collection, prototype, i + 1);
        ASSERT_NE((dmGameObject::HInstance)0, sprites[i]);
        ASSERT_EQ(dmGameObject::PROPERTY_RESULT_OK, SetHashProperty(sprites[i], sprite, dmHashString64("material"), dmHashString64(path)));
        dmGameObject::PropertyVar value(Vector4((float)i));
        ASSERT_EQ(dmGameObject::PROPERTY_RESULT_OK, dmGameObject::SetProperty(sprites[i], sprite, name, options, value));
    }

    dmResource::Release(m_Factory, material);
    ASSERT_EQ(dmGameObject::PROPERTY_RESULT_OK, dmGameObject::SetProperty(sprites[2], sprite, dmHashString64("cursor"), options, dmGameObject::PropertyVar(0.5)));

    ASSERT_TRUE(Capture());
    ASSERT_TRUE(Draw());
    ASSERT_EQ(4u, dmGraphics::GetDrawCount());
    void* state = GetSpriteRenderState(m_RenderContext);
    ASSERT_NE((void*)0, state);
    uint32_t first = dmGameSystem::GetSpriteRenderAnimationIndex(state, 0);
    ASSERT_NE(first, dmGameSystem::GetSpriteRenderAnimationIndex(state, 1));
    ASSERT_NE(first, dmGameSystem::GetSpriteRenderAnimationIndex(state, 2));
    ASSERT_EQ(first, dmGameSystem::GetSpriteRenderAnimationIndex(state, 3));
}

// Distinct values must survive cache eviction and draw block boundaries
// without allocating a separate frame table for every sprite.
TEST_F(CapturedSpriteTest, PackDistinctSpriteConstants)
{
    ASSERT_TRUE(dmGameObject::Init(m_Collection));
    const char* path = "/sprite/material_local_vertexspace.materialc";
    dmGameSystem::MaterialResource* material;
    ASSERT_EQ(dmResource::RESULT_OK, dmResource::Get(m_Factory, path, (void**)&material));
    const dmhash_t sprite = dmHashString64("sprite");
    const dmhash_t name = dmHashString64("user_var1");
    dmGameObject::PropertyOptions options;
    const uint32_t count = 96;
    for (uint32_t i = 0; i < count; ++i)
    {
        dmGameObject::HInstance go = Spawn(m_Factory, m_Collection, "/sprite/valid_sprite.goc", i + 1);
        ASSERT_NE((dmGameObject::HInstance)0, go);
        ASSERT_EQ(dmGameObject::PROPERTY_RESULT_OK, SetHashProperty(go, sprite, dmHashString64("material"), dmHashString64(path)));
        dmGameObject::PropertyVar value(Vector4((float)i));
        ASSERT_EQ(dmGameObject::PROPERTY_RESULT_OK, dmGameObject::SetProperty(go, sprite, name, options, value));
    }

    ASSERT_TRUE(Capture());
    dmRender::RenderFrameUsage usage = CaptureUsage();
    ASSERT_TRUE(Draw());
    dmResource::Release(m_Factory, material);
    ASSERT_EQ(count, dmRender::TestGetSortedRenderListCount(m_RenderContext));
    ASSERT_EQ(count, dmGraphics::GetDrawCount());
    ASSERT_LT(usage.m_TableCount, count / 2);
}

// A constant changed after capture must first reach the shader on the next frame.
TEST_F(CapturedSpriteTest, FreezeMaterialConstants)
{
    ASSERT_TRUE(dmGameObject::Init(m_Collection));
    dmGameObject::HInstance go = Spawn(m_Factory, m_Collection, "/sprite/valid_sprite.goc", dmHashString64("/go"));
    ASSERT_NE((dmGameObject::HInstance)0, go);

    const char* path = "/sprite/material_local_vertexspace.materialc";
    dmGameSystem::MaterialResource* material;
    ASSERT_EQ(dmResource::RESULT_OK, dmResource::Get(m_Factory, path, (void**)&material));
    dmhash_t sprite = dmHashString64("sprite");
    dmhash_t name = dmHashString64("user_var1");
    ASSERT_EQ(dmGameObject::PROPERTY_RESULT_OK, SetHashProperty(go, sprite, dmHashString64("material"), dmHashString64(path)));
    dmGraphics::HProgram program = dmRender::GetMaterialProgram(material->m_Material);
    dmGraphics::HUniformLocation location = dmRender::GetMaterialConstantLocation(material->m_Material, name);
    ASSERT_NE(dmGraphics::INVALID_UNIFORM_LOCATION, location);

    dmGameObject::PropertyOptions options;
    dmGameObject::PropertyVar first(Vector4(0.25f));
    dmGameObject::PropertyVar second(Vector4(0.75f));
    ASSERT_EQ(dmGameObject::PROPERTY_RESULT_OK, dmGameObject::SetProperty(go, sprite, name, options, first));
    ASSERT_TRUE(Capture());
    ASSERT_EQ(dmGameObject::PROPERTY_RESULT_OK, dmGameObject::SetProperty(go, sprite, name, options, second));
    ASSERT_TRUE(Draw());
    ASSERT_EQ(0.25f, ReadUnalignedFloat((const char*)dmGraphics::TestGetPerDrawUniformData(m_GraphicsContext, program, location)));

    ASSERT_TRUE(Capture());
    ASSERT_TRUE(Draw());
    ASSERT_EQ(0.75f, ReadUnalignedFloat((const char*)dmGraphics::TestGetPerDrawUniformData(m_GraphicsContext, program, location)));
    dmResource::Release(m_Factory, material);
}

// Cancelling a capture must release its single shared reference without drawing.
TEST_F(CapturedSpriteTest, CancelSharedSprite)
{
    ASSERT_TRUE(dmGameObject::Init(m_Collection));
    ASSERT_NE((dmGameObject::HInstance)0, Spawn(m_Factory, m_Collection, "/sprite/valid_sprite.goc", dmHashString64("/first")));
    ASSERT_NE((dmGameObject::HInstance)0, Spawn(m_Factory, m_Collection, "/sprite/valid_sprite.goc", dmHashString64("/second")));
    dmhash_t id = dmHashString64("/sprite/valid.spritec");
    uint32_t refs = dmResource::GetRefCount(m_Factory, id);
    ASSERT_GT(refs, 0u);
    ASSERT_TRUE(Capture());
    ASSERT_EQ(refs + 1, dmResource::GetRefCount(m_Factory, id));

    ASSERT_TRUE(dmGameSystem::PostUpdate(m_GameSystem, m_Collection));
    dmGameSystem::EndRender(m_GameSystem);
    ASSERT_EQ(refs, dmResource::GetRefCount(m_Factory, id));
    ASSERT_EQ(0u, dmRender::TestGetPersistentRenderItemCount(m_RenderContext));

    ASSERT_TRUE(Capture());
    ASSERT_TRUE(Draw());
    ASSERT_EQ(1u, dmGraphics::GetDrawCount());
}

#if defined(DM_THREADED_RENDERING) && DM_THREADED_RENDERING && defined(DM_HAS_THREADS)
// Use the test executor only on native threaded builds. The engine still consumes
// captured frames inline until platform executors are enabled.
class ThreadedSpriteTest : public CapturedSpriteTest
{
    protected:
    void SetUpGameSystem(const dmGameSystem::ContextParams& params) override
    {
        dmRender::ExecutionSelection selection;
        m_Execution = dmRender::NewRenderExecution(dmRender::EXECUTION_MODE_THREADED, true, &selection);
        ASSERT_NE((dmRender::HRenderExecution)0, m_Execution);
        const dmRender::RenderFrameLimits limits = { 4096, 16, 16 };
        m_GameSystem = dmGameSystem::NewContext(params, m_Execution, limits, dmRender::RENDER_FRAME_PREPARATION_CONSUMER);
        ASSERT_NE((dmGameSystem::HContext)0, m_GameSystem);

        m_Queue = dmGameSystem::GetComponentRenderQueue(m_GameSystem->m_ComponentRenderContext);
        ASSERT_EQ(dmRender::RENDER_FRAME_OK, dmRender::SetRenderFrameExecutorShutdown(m_Queue, Join, this));
        m_Thread = dmThread::New(Consume, 0x80000, this, "sprite-render");
    }

    static void Consume(void* data)
    {
        ThreadedSpriteTest* test = (ThreadedSpriteTest*)data;
        bool bound = dmRender::BindRenderExecutionOwner(test->m_Execution);
        assert(bound);
        (void)bound;
        for (;;)
        {
            dmRender::RenderFramePumpResult result = dmRender::PumpRenderFrameQueue(test->m_Queue, true);
            if (result == dmRender::RENDER_FRAME_PUMP_DRAINED)
            {
                break;
            }

            if (result == dmRender::RENDER_FRAME_PUMP_IDLE || result == dmRender::RENDER_FRAME_PUMP_BUSY)
            {
                dmRender::WaitForRenderFrameWork(test->m_Queue);
            }
        }

        dmRender::ReleaseRenderExecutionOwner(test->m_Execution);
    }

    static void Join(void* data)
    {
        dmThread::Join(((ThreadedSpriteTest*)data)->m_Thread);
    }

    void TearDown() override
    {
        CapturedSpriteTest::TearDown();
        dmRender::DeleteRenderExecution(m_Execution);
    }

    dmRender::HRenderExecution  m_Execution;
    dmRender::HRenderFrameQueue m_Queue;
    dmThread::Thread            m_Thread;
};

// Destroy the entire game world before publishing. The native reader must be
// able to create its renderer, draw the sprite and release it from the packet alone.
TEST_F(ThreadedSpriteTest, ConsumeAfterCollectionDeletion)
{
    ASSERT_TRUE(dmGameObject::Init(m_Collection));
    ASSERT_NE((dmGameObject::HInstance)0, Spawn(m_Factory, m_Collection, "/sprite/valid_sprite.goc", dmHashString64("/go")));
    ASSERT_TRUE(Capture());
    dmGameObject::DeleteCollection(m_Collection);
    dmGameObject::PostUpdate(m_Register);
    m_Collection = 0;

    ASSERT_TRUE(dmGameSystem::SubmitRender(m_GameSystem, 0, m_UpdateContext.m_DT, 0));
    // Wait on queue notifications so the test observes the completed draw.
    dmRender::RenderFrameQueueStatus status = dmRender::GetRenderFrameQueueStatus(m_Queue);
    while (!status.m_Consumed)
    {
        dmRender::WaitForRenderFrameProgress(m_Queue, status.m_Revision);
        status = dmRender::GetRenderFrameQueueStatus(m_Queue);
    }

    ASSERT_EQ(1u, dmGraphics::GetDrawCount());
    ASSERT_TRUE(dmGameSystem::PostUpdate(m_GameSystem, 0));
    dmGameSystem::EndRender(m_GameSystem);
    ASSERT_EQ(1u, dmRender::GetRenderFrameQueueStatus(m_Queue).m_Retired);
}
#endif

// Reusing the descriptor and releasing one registration must leave the other type's fields and animation ids intact.
TEST(ComponentPropertiesTest, IndependentRegistrations)
{
    ComponentPropertyDesc desc = DM_COMPONENT_VECTOR3("size", 0, 1);
    HComponentProperties first = GameSystemRegisterComponentProperties(1, &desc);
    desc.m_Offset = 16;
    desc.m_Flags = 2;
    HComponentProperties second = GameSystemRegisterComponentProperties(1, &desc);
    const dmhash_t y = dmHashString64("size.y");
    const ComponentProperty* property = GameSystemFindComponentProperty(first, y);
    ASSERT_NE((const ComponentProperty*)0, property);
    ASSERT_EQ(4u, property->m_Offset);
    ASSERT_EQ(1u, property->m_Flags);
    GameSystemUnregisterComponentProperties(first);

    property = GameSystemFindComponentProperty(second, dmHashString64("size.xy"));
    ASSERT_NE((const ComponentProperty*)0, property);
    ASSERT_EQ(16u, property->m_Offset);
    ASSERT_EQ(2u, property->m_Flags);
    ASSERT_EQ(y, property->m_Elements[1]);
    GameSystemUnregisterComponentProperties(second);
}

// An unknown sampler key or an array index still selects the first atlas and texture.
TEST_F(SpriteTest, SamplerReadFallback)
{
    ASSERT_TRUE(dmGameObject::Init(m_Collection));
    dmGameObject::HInstance go = Spawn(m_Factory, m_Collection, "/sprite/valid_sprite.goc", dmHashString64("/go"));
    ASSERT_NE(0, go);
    const dmhash_t sprite = dmHashString64("sprite");
    dmGameObject::PropertyOptions missing, first;
    ASSERT_TRUE(dmGameObject::AddPropertyOptionsKey(&missing, dmHashString64("absent")));
    ASSERT_TRUE(dmGameObject::AddPropertyOptionsIndex(&first, 0));
    const dmhash_t properties[] = { dmHashString64("image"), dmHashString64("texture0") };
    for (uint32_t i = 0; i < DM_ARRAY_SIZE(properties); ++i)
    {
        dmhash_t expected = GetHashProperty(go, sprite, properties[i]);
        ASSERT_EQ(expected, GetHashProperty(go, sprite, properties[i], &missing));
        ASSERT_EQ(expected, GetHashProperty(go, sprite, properties[i], &first));
    }

    ASSERT_TRUE(dmGameObject::Final(m_Collection));
}

// A rejected material must leave the default sampler mapping available for the first image override.
TEST_F(SpriteTest, FailedMaterialThenNamedImage)
{
    ASSERT_TRUE(dmGameObject::Init(m_Collection));
    dmGameObject::HInstance go = Spawn(m_Factory, m_Collection, "/sprite/image_get_set_image_by_hash_noscript.goc", dmHashString64("/go"));
    ASSERT_NE(0, go);
    const dmhash_t sprite = dmHashString64("sprite");
    const dmhash_t material = dmHashString64("material");
    const dmhash_t image = dmHashString64("image");
    const dmhash_t original = GetHashProperty(go, sprite, material);
    const char* path = "/sprite/atlas_valid_64x64.a.texturesetc";
    dmGameSystem::TextureSetResource* atlas = 0;
    ASSERT_EQ(dmResource::RESULT_OK, dmResource::Get(m_Factory, path, (void**)&atlas));
    const dmhash_t replacement = dmHashString64(path);
    ASSERT_EQ(dmGameObject::PROPERTY_RESULT_UNSUPPORTED_VALUE, SetHashProperty(go, sprite, material, replacement));
    ASSERT_EQ(original, GetHashProperty(go, sprite, material));

    dmGameObject::PropertyOptions options;
    ASSERT_TRUE(dmGameObject::AddPropertyOptionsKey(&options, dmHashString64("tex1")));
    ASSERT_EQ(dmGameObject::PROPERTY_RESULT_OK, SetHashProperty(go, sprite, image, replacement, &options));
    dmResource::Release(m_Factory, atlas);
    ASSERT_EQ(replacement, GetHashProperty(go, sprite, image, &options));
    ASSERT_NE(replacement, GetHashProperty(go, sprite, image));

    dmGameObject::PropertyOptions plain;
    ASSERT_EQ(dmGameObject::PROPERTY_RESULT_TYPE_MISMATCH, dmGameObject::SetProperty(go, sprite, material, plain, dmGameObject::PropertyVar(42.0f)));
    ASSERT_EQ(original, GetHashProperty(go, sprite, material));
    ASSERT_EQ(replacement, GetHashProperty(go, sprite, image, &options));
    ASSERT_TRUE(dmGameObject::Final(m_Collection));
}

// The auto-size guard also applies to element writes. A rejected write leaves the vector intact.
TEST_F(SpriteTest, RejectAutoSizeElements)
{
    ASSERT_TRUE(dmGameObject::Init(m_Collection));
    dmGameObject::HInstance go = Spawn(m_Factory, m_Collection, "/sprite/valid_sprite.goc", dmHashString64("/go"));
    ASSERT_NE(0, go);
    const dmhash_t sprite = dmHashString64("sprite");
    dmGameObject::PropertyOptions options;
    const dmhash_t properties[] = { dmHashString64("size.x"), dmHashString64("slice.w") };
    for (uint32_t i = 0; i < DM_ARRAY_SIZE(properties); ++i)
    {
        dmGameObject::PropertyDesc before, after;
        ASSERT_EQ(dmGameObject::PROPERTY_RESULT_OK, dmGameObject::GetProperty(go, sprite, properties[i], options, before));
        ASSERT_EQ(dmGameObject::PROPERTY_RESULT_UNSUPPORTED_OPERATION, dmGameObject::SetProperty(go, sprite, properties[i], options, dmGameObject::PropertyVar(123.0f)));
        ASSERT_EQ(dmGameObject::PROPERTY_RESULT_OK, dmGameObject::GetProperty(go, sprite, properties[i], options, after));
        ASSERT_EQ(before.m_Variant.m_Number, after.m_Variant.m_Number);
    }

    ASSERT_TRUE(dmGameObject::Final(m_Collection));
}

// A sprite with a sampler-free material should update and render without a texture set.
TEST_F(SpriteTest, TexturelessMaterial)
{
    const dmhash_t go_id = dmHashString64("/go");
    const dmhash_t sprite_id = dmHashString64("sprite");
    dmGameObject::HInstance go = Spawn(m_Factory, m_Collection, "/sprite/textureless.goc", go_id);
    ASSERT_NE(0, go);

    ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
    ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));

    PostSpritePlayAnimation(m_Collection, go_id, sprite_id, dmHashString64("anim"), 0.0f, 1.0f);
    ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
    ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));

    dmGameObject::PropertyOptions options;
    dmGameObject::PropertyVar cursor(0.5);
    ASSERT_EQ(dmGameObject::PROPERTY_RESULT_OK, dmGameObject::SetProperty(go, sprite_id, dmHashString64("cursor"), options, cursor));
    ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
    ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));

    DrawInlineCollection(m_GameSystem, m_Collection, 0, 1);
}

// Verify quad positions, pivots, UV flips and 16-bit winding for the common position/UV layout.
// Reordered attributes and local positions must use the generic writer, even with a 24-byte stride.
TEST_F(SpriteTest, QuadVertexData)
{
    ASSERT_TRUE(dmGameObject::Init(m_Collection));
    m_UpdateContext.m_DT = 0.0f;

    dmGameSystem::TextureSetResource* texture_set_resource = 0;
    ASSERT_EQ(dmResource::RESULT_OK, dmResource::Get(m_Factory, "/sprite/tile_valid.t.texturesetc", (void**)&texture_set_resource));
    dmGameSystemDDF::TextureSet* texture_set = texture_set_resource->m_TextureSet;
    uint32_t* animation_index = texture_set_resource->m_AnimationIds.Get(dmHashString64("anim"));
    ASSERT_NE((uint32_t*)0, animation_index);
    const dmGameSystemDDF::TextureSetAnimation& animation = texture_set->m_Animations[*animation_index];
    const uint32_t frame_index = texture_set->m_FrameIndices[animation.m_Start];
    dmGameSystemDDF::SpriteGeometry& geometry = texture_set->m_Geometries[frame_index];
    const float old_pivot_x = geometry.m_PivotX;
    const float old_pivot_y = geometry.m_PivotY;
    geometry.m_PivotX = 0.2f;
    geometry.m_PivotY = -0.3f;

    const dmhash_t go_id = dmHashString64("/go");
    const dmhash_t sprite_id = dmHashString64("sprite");
    dmGameObject::HInstance go = Spawn(m_Factory, m_Collection, "/sprite/valid_sprite.goc", go_id, 0,
        Point3(17.0f, -23.0f, 4.0f), Quat::rotationX(0.3f) * Quat::rotationZ(0.7f), Vector3(-1.25f, 2.5f, 1.0f));
    ASSERT_NE(0, go);
    ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
    ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));

    dmGameObject::PropertyOptions options;
    dmGameObject::PropertyDesc size;
    ASSERT_EQ(dmGameObject::PROPERTY_RESULT_OK, dmGameObject::GetProperty(go, sprite_id, dmHashString64("size"), options, size));
    const float width = size.m_Variant.m_V4[0];
    const float height = size.m_Variant.m_V4[1];
    const Matrix4& world = dmGameObject::GetWorldMatrix(go);
    const float xs[2][4] = {{-0.7f, -0.7f, 0.3f, 0.3f}, {-0.3f, -0.3f, 0.7f, 0.7f}};
    const float ys[2][4] = {{-0.2f, 0.8f, 0.8f, -0.2f}, {-0.8f, 0.2f, 0.2f, -0.8f}};
    const float* tex_coords = (const float*)texture_set->m_TexCoords.m_Data + frame_index * 8;
    const uint32_t uv_order[4][4] = {{0, 1, 2, 3}, {3, 2, 1, 0}, {1, 0, 3, 2}, {2, 3, 0, 1}};
    const uint32_t flips[] = {0, 1, 2, 3, 0};

    dmRender::HRenderContext render_context = (dmRender::HRenderContext)m_RenderContext;
    struct QuadLayout
    {
        bool m_UVFirst;
        dmGraphics::CoordinateSpace m_PositionSpace;
    };
    const QuadLayout layouts[] = {
        {false, dmGraphics::COORDINATE_SPACE_WORLD},
        {true,  dmGraphics::COORDINATE_SPACE_WORLD},
        {false, dmGraphics::COORDINATE_SPACE_LOCAL},
        {true,  dmGraphics::COORDINATE_SPACE_LOCAL},
    };
    for (uint32_t layout = 0; layout < DM_ARRAY_SIZE(layouts); ++layout)
    {
        TestShaderDesc shader("void main() {}");
        if (layouts[layout].m_UVFirst)
            shader.AddInput("texcoord0", 0, dmGraphics::ShaderDesc::SHADER_TYPE_VEC2);
        shader.AddInput("position", layouts[layout].m_UVFirst ? 1 : 0, dmGraphics::ShaderDesc::SHADER_TYPE_VEC4);
        if (!layouts[layout].m_UVFirst)
            shader.AddInput("texcoord0", 1, dmGraphics::ShaderDesc::SHADER_TYPE_VEC2);

        dmGraphics::HProgram program = dmGraphics::NewProgram(m_GraphicsContext, shader.Get(), 0, 0);
        ASSERT_NE((dmGraphics::HProgram)0, program);
        dmRender::HMaterial material = dmRender::NewMaterial(m_RenderContext, program);
        ASSERT_NE((dmRender::HMaterial)0, material);
        const Vector4 default_position(0.0f, 0.0f, 0.0f, 1.0f);
        dmGraphics::VertexAttribute position_attribute = {};
        position_attribute.m_NameHash = dmHashString64("position");
        position_attribute.m_SemanticType = dmGraphics::VertexAttribute::SEMANTIC_TYPE_POSITION;
        position_attribute.m_VectorType = dmGraphics::VertexAttribute::VECTOR_TYPE_VEC4;
        position_attribute.m_DataType = dmGraphics::VertexAttribute::TYPE_FLOAT;
        position_attribute.m_CoordinateSpace = layouts[layout].m_PositionSpace;
        position_attribute.m_StepFunction = dmGraphics::VERTEX_STEP_FUNCTION_VERTEX;
        position_attribute.m_Values.m_BinaryValues.m_Data = (uint8_t*)&default_position;
        position_attribute.m_Values.m_BinaryValues.m_Count = sizeof(default_position);
        dmRender::SetMaterialProgramAttributes(material, &position_attribute, 1);
        dmRender::TestSetMaterial(render_context, material);

        dmGraphics::HVertexDeclaration declaration = dmRender::GetVertexDeclaration(material);
        const uint32_t stride = dmGraphics::GetVertexDeclarationStride(declaration);
        const uint32_t position_offset = dmGraphics::GetVertexStreamOffset(declaration, position_attribute.m_NameHash);
        const uint32_t uv_offset = dmGraphics::GetVertexStreamOffset(declaration, dmHashString64("texcoord0"));
        ASSERT_EQ(6u * sizeof(float), stride);
        ASSERT_EQ(layouts[layout].m_UVFirst ? 2u * sizeof(float) : 0u, position_offset);
        ASSERT_EQ(layouts[layout].m_UVFirst ? 0u : 4u * sizeof(float), uv_offset);

        for (uint32_t f = 0; f < DM_ARRAY_SIZE(flips); ++f)
        {
            PostSpriteFlip(m_Collection, go_id, sprite_id, (flips[f] & 1) != 0, (flips[f] & 2) != 0);
            ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
            ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));
            DrawInlineCollection(m_GameSystem, m_Collection, 0, 1);

            dmRender::HBufferedRenderBuffer vertex_buffer = 0;
            dmRender::HBufferedRenderBuffer index_buffer = 0;
            dmGameSystem::GetSpriteRenderBuffers(GetSpriteRenderState(m_RenderContext), &vertex_buffer, &index_buffer);
            ASSERT_EQ(1u, dmRender::TestGetBufferedBufferCount(vertex_buffer));
            ASSERT_EQ(1u, dmRender::TestGetBufferedBufferCount(index_buffer));
            ASSERT_EQ(4u * stride, dmGraphics::GetVertexBufferSize(dmRender::TestGetBufferedBuffer(vertex_buffer, 0)));
            const char* vertex_data = dmGraphics::TestGetVertexBufferData(dmRender::TestGetBufferedBuffer(vertex_buffer, 0));
            uint32_t flip = flips[f] ^ animation.m_FlipHorizontal ^ (animation.m_FlipVertical << 1);
            for (uint32_t v = 0; v < 4; ++v)
            {
                const Vector4 local(xs[flips[f] & 1][v] * width, ys[(flips[f] >> 1) & 1][v] * height, 0.0f, 1.0f);
                const Vector4 expected = layouts[layout].m_PositionSpace == dmGraphics::COORDINATE_SPACE_WORLD ? world * local : local;
                const float expected_position[] = {expected.getX(), expected.getY(), expected.getZ(), expected.getW()};
                for (uint32_t c = 0; c < 4; ++c)
                    ASSERT_NEAR(expected_position[c], ReadUnalignedFloat(vertex_data + v * stride + position_offset + c * sizeof(float)), EPSILON);
                for (uint32_t c = 0; c < 2; ++c)
                    ASSERT_EQ(tex_coords[uv_order[flip][v] * 2 + c], ReadUnalignedFloat(vertex_data + v * stride + uv_offset + c * sizeof(float)));
            }

            const uint16_t expected_indices[] = {0, 3, 2, 0, 2, 1};
            ASSERT_EQ(sizeof(expected_indices), dmGraphics::GetIndexBufferSize(dmRender::TestGetBufferedBuffer(index_buffer, 0)));
            const char* index_data = dmGraphics::TestGetIndexBufferData(dmRender::TestGetBufferedBuffer(index_buffer, 0));
            ASSERT_EQ(0, memcmp(expected_indices, index_data, sizeof(expected_indices)));
        }

        dmRender::TestSetMaterial(render_context, 0);
        dmRender::DeleteMaterial(m_RenderContext, material);
        dmGraphics::DeleteProgram(m_GraphicsContext, program);
    }

    geometry.m_PivotX = old_pivot_x;
    geometry.m_PivotY = old_pivot_y;
    dmResource::Release(m_Factory, texture_set_resource);
    ASSERT_TRUE(dmGameObject::Final(m_Collection));
}

// Verify that a dynamic attribute in a batch does not overwrite subsequent sprites' material defaults.
TEST_F(SpriteTest, MixedDefaultAndDynamicVertexAttributes)
{
    ASSERT_TRUE(dmGameObject::Init(m_Collection));
    dmGameObject::HInstance sprites[3];
    for (uint32_t i = 0; i < DM_ARRAY_SIZE(sprites); ++i)
    {
        sprites[i] = Spawn(m_Factory, m_Collection, "/sprite/texture_transform_sprite.goc", i + 1, 0,
            Point3(0.0f, 0.0f, (float)i), Quat::identity(), Vector3(1.0f));
        ASSERT_NE(0, sprites[i]);
    }
    const Vector4 color(0.25f, 0.5f, 0.75f, 1.0f);
    dmGameObject::PropertyOptions options;
    dmGameObject::PropertyDesc default_color;
    ASSERT_EQ(dmGameObject::PROPERTY_RESULT_OK, dmGameObject::GetProperty(sprites[0], dmHashString64("sprite"), dmHashString64("color"), options, default_color));
    ASSERT_EQ(dmGameObject::PROPERTY_RESULT_OK, dmGameObject::SetProperty(sprites[1], dmHashString64("sprite"), dmHashString64("color"), options, dmGameObject::PropertyVar(color)));
    ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
    ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));
    DrawInlineCollection(m_GameSystem, m_Collection, 0, 1);

    dmGameSystem::MaterialResource* material_resource = 0;
    ASSERT_EQ(dmResource::RESULT_OK, dmResource::Get(m_Factory, "/sprite/material_attributes_texture_transform_valid.materialc", (void**)&material_resource));
    dmGraphics::HVertexDeclaration declaration = dmRender::GetVertexDeclaration(material_resource->m_Material);
    const uint32_t stride = dmGraphics::GetVertexDeclarationStride(declaration);
    const uint32_t position_offset = dmGraphics::GetVertexStreamOffset(declaration, dmHashString64("position"));
    const uint32_t color_offset = dmGraphics::GetVertexStreamOffset(declaration, dmHashString64("color"));
    ASSERT_NE(dmGraphics::INVALID_STREAM_OFFSET, color_offset);

    dmRender::HBufferedRenderBuffer vertex_buffer = 0;
    dmRender::HBufferedRenderBuffer index_buffer = 0;
    dmGameSystem::GetSpriteRenderBuffers(GetSpriteRenderState(m_RenderContext), &vertex_buffer, &index_buffer);
    ASSERT_EQ(12u * stride, dmGraphics::GetVertexBufferSize(dmRender::TestGetBufferedBuffer(vertex_buffer, 0)));
    const char* vertex_data = dmGraphics::TestGetVertexBufferData(dmRender::TestGetBufferedBuffer(vertex_buffer, 0));
    ASSERT_EQ(1.0f, ReadUnalignedFloat(vertex_data + 4 * stride + position_offset + 2 * sizeof(float)));
    for (uint32_t v = 0; v < 12; ++v)
    {
        const bool overridden = ReadUnalignedFloat(vertex_data + v * stride + position_offset + 2 * sizeof(float)) == 1.0f;
        const float expected[] = {color.getX(), color.getY(), color.getZ(), color.getW()};
        for (uint32_t c = 0; c < 4; ++c)
            ASSERT_EQ(overridden ? expected[c] : default_color.m_Variant.m_V4[c], ReadUnalignedFloat(vertex_data + v * stride + color_offset + c * sizeof(float)));
    }

    dmResource::Release(m_Factory, material_resource);
    ASSERT_TRUE(dmGameObject::Final(m_Collection));
}

// Test that go.delete() does not influence other sprite animations in progress
TEST_F(SpriteTest, GoDeletion)
{
    // Spawn 3 dumy game objects with one sprite in each
    dmGameObject::HInstance go1 = Spawn(m_Factory, m_Collection, "/sprite/valid_sprite.goc", dmHashString64("/go1"), 0, Point3(0, 0, 0), Quat(0, 0, 0, 1), Vector3(1, 1, 1));
    dmGameObject::HInstance go2 = Spawn(m_Factory, m_Collection, "/sprite/valid_sprite.goc", dmHashString64("/go2"), 0, Point3(0, 0, 0), Quat(0, 0, 0, 1), Vector3(1, 1, 1));
    dmGameObject::HInstance go3 = Spawn(m_Factory, m_Collection, "/sprite/valid_sprite.goc", dmHashString64("/go3"), 0, Point3(0, 0, 0), Quat(0, 0, 0, 1), Vector3(1, 1, 1));
    ASSERT_NE(0, go1);
    ASSERT_NE(0, go2);
    ASSERT_NE(0, go3);

    // Spawn one go with a script that will initiate animations on the above sprites
    dmGameObject::HInstance go_animater = Spawn(m_Factory, m_Collection, "/sprite/sprite_property_anim.goc", dmHashString64("/go_animater"), 0, Point3(0, 0, 0), Quat(0, 0, 0, 1), Vector3(1, 1, 1));
    ASSERT_NE(0, go_animater);

    // 1st iteration:
    //  - go1 animation start
    ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
    ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));

    // 2nd iteration:
    //  - go1 animation is over and removed
    //  - go2+go3 animations start
    ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
    ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));

    // 3rd iteration:
    //  - go2 animation is over and removed
    ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
    ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));

    // 4th iteration:
    //  - go3 should still be animating (not be influenced by the deletion of go1/go2)
    ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
    ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));

    ASSERT_TRUE(dmGameObject::Final(m_Collection));
}

// The renderer reuses slots as the game pool compacts. Verify that transforms,
// culling results and visibility follow the current occupants after each change.
TEST_F(SpriteTest, RetainedRenderItems)
{
    ASSERT_TRUE(dmGameObject::Init(m_Collection));
    dmGameObject::HInstance first = Spawn(m_Factory, m_Collection, "/sprite/texture_transform_sprite.goc", dmHashString64("/first"));
    dmGameObject::HInstance second = Spawn(m_Factory, m_Collection, "/sprite/texture_transform_sprite.goc", dmHashString64("/second"), 0, Point3(10, 0, 0), Quat::identity(), Vector3(1, 1, 1));
    dmGameObject::HInstance third = Spawn(m_Factory, m_Collection, "/sprite/texture_transform_sprite.goc", dmHashString64("/third"), 0, Point3(1000, 0, 0), Quat::identity(), Vector3(1, 1, 1));
    ASSERT_NE((dmGameObject::HInstance)0, first);
    ASSERT_NE((dmGameObject::HInstance)0, second);
    ASSERT_NE((dmGameObject::HInstance)0, third);
    ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
    ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));
    dmRender::FrustumOptions options;
    options.m_Matrix = Matrix4::orthographic(-128, 128, -128, 128, -10, 10);
    options.m_NumPlanes = dmRender::FRUSTUM_PLANES_ALL;
    DrawInlineCollection(m_GameSystem, m_Collection, &options, 1);
    dmRender::HRenderContext context = (dmRender::HRenderContext)m_RenderContext;
    ASSERT_EQ(3u, dmRender::TestGetPersistentRenderItemCount(context));
    ASSERT_EQ(2u, dmRender::TestGetSortedRenderListCount(context));
    uint32_t first_generation = dmRender::TestGetPersistentRenderItem(context, 0).m_Generation;
    uint32_t third_generation = dmRender::TestGetPersistentRenderItem(context, 2).m_Generation;

    dmGameObject::Delete(m_Collection, first, false);
    ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));
    ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
    DrawInlineCollection(m_GameSystem, m_Collection, &options, 1);
    ASSERT_EQ(3u, dmRender::TestGetPersistentRenderItemCount(context));
    ASSERT_EQ(1u, dmRender::TestGetSortedRenderListCount(context));
    ASSERT_EQ(1u, dmRender::TestGetSortedRenderListEntry(context, 0));
    ASSERT_EQ(first_generation, dmRender::TestGetPersistentRenderItem(context, 0).m_Generation);
    ASSERT_EQ(1000.0f, dmRender::TestGetPersistentRenderItem(context, 0).m_WorldTransform.getTranslation().getX());
    ASSERT_FALSE(dmRender::TestGetPersistentRenderItem(context, 2).m_Enabled);

    dmGameObject::HInstance replacement = Spawn(m_Factory, m_Collection, "/sprite/texture_transform_sprite.goc", dmHashString64("/replacement"));
    ASSERT_NE((dmGameObject::HInstance)0, replacement);
    ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
    ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));
    DrawInlineCollection(m_GameSystem, m_Collection, &options, 1);
    ASSERT_EQ(3u, dmRender::TestGetPersistentRenderItemCount(context));
    ASSERT_EQ(2u, dmRender::TestGetSortedRenderListCount(context));
    ASSERT_EQ(third_generation, dmRender::TestGetPersistentRenderItem(context, 2).m_Generation);
    ASSERT_EQ(0.0f, dmRender::TestGetPersistentRenderItem(context, 2).m_WorldTransform.getTranslation().getX());

    dmMessage::URL receiver;
    receiver.m_Socket = dmGameObject::GetMessageSocket(m_Collection);
    receiver.m_Path = dmHashString64("/second");
    receiver.m_Fragment = dmHashString64("sprite");
    ASSERT_EQ(dmMessage::RESULT_OK, dmMessage::Post(0, &receiver, dmGameObjectDDF::Disable::m_DDFDescriptor->m_NameHash, 0, (uintptr_t)dmGameObjectDDF::Disable::m_DDFDescriptor, 0, 0, 0));
    ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
    ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));
    DrawInlineCollection(m_GameSystem, m_Collection, &options, 1);
    ASSERT_EQ(1u, dmRender::TestGetSortedRenderListCount(context));
    ASSERT_EQ(1u, dmRender::TestGetSortedRenderListEntry(context, 0));
    ASSERT_FALSE(dmRender::TestGetPersistentRenderItem(context, 2).m_Enabled);
    ASSERT_TRUE(dmRender::TestGetPersistentRenderItem(context, 2).m_Alive);
    ASSERT_TRUE(dmGameObject::Final(m_Collection));
}

// Guards visibility refresh when sprite size changes without a transform
// change, movement against an unchanged frustum, and skipped collection draws.
TEST_F(SpriteTest, RetainedRenderItemVisibility)
{
    ASSERT_TRUE(dmGameObject::Init(m_Collection));
    dmGameObject::HInstance instance = Spawn(m_Factory, m_Collection, "/sprite/textureless.goc", dmHashString64("/retained"), 0, Point3(100, 0, 0), Quat::identity(), Vector3(1, 1, 1));
    ASSERT_NE((dmGameObject::HInstance)0, instance);
    ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
    ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));
    dmRender::FrustumOptions options;
    options.m_Matrix = Matrix4::orthographic(-10, 10, -10, 10, -10, 10);
    options.m_NumPlanes = dmRender::FRUSTUM_PLANES_ALL;
    DrawInlineCollection(m_GameSystem, m_Collection, &options, 1);
    dmRender::HRenderContext context = (dmRender::HRenderContext)m_RenderContext;
    ASSERT_EQ(1u, dmRender::TestGetPersistentRenderItemCount(context));
    ASSERT_EQ(0u, dmRender::TestGetSortedRenderListCount(context));
    Matrix4                       world_transform = dmRender::TestGetPersistentRenderItem(context, 0).m_WorldTransform;

    dmGameObject::PropertyOptions property_options;
    ASSERT_EQ(dmGameObject::PROPERTY_RESULT_OK, dmGameObject::SetProperty(instance, dmHashString64("sprite"), dmHashString64("size"), property_options, dmGameObject::PropertyVar(Vector3(200, 200, 0))));
    ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
    ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));
    DrawInlineCollection(m_GameSystem, m_Collection, &options, 1);
    ASSERT_EQ(1u, dmRender::TestGetSortedRenderListCount(context));
    Matrix4 updated_world_transform = dmRender::TestGetPersistentRenderItem(context, 0).m_WorldTransform;
    ASSERT_EQ(0, memcmp(&world_transform, &updated_world_transform, sizeof(world_transform)));

    dmRender::RenderListBegin(m_RenderContext);
    dmRender::RenderListEnd(m_RenderContext);
    ASSERT_EQ(dmRender::RESULT_OK, dmRender::DrawRenderList(m_RenderContext, 0, 0, &options, dmRender::SORT_BACK_TO_FRONT));
    ASSERT_EQ(0u, dmRender::TestGetSortedRenderListCount(context));
    ASSERT_TRUE(dmRender::TestGetPersistentRenderItem(context, 0).m_Alive);

    dmGameObject::SetPosition(instance, Point3(400, 0, 0));
    ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
    ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));
    DrawInlineCollection(m_GameSystem, m_Collection, &options, 1);
    ASSERT_EQ(0u, dmRender::TestGetSortedRenderListCount(context));
    ASSERT_EQ(400.0f, dmRender::TestGetRenderListEntry(context, 0).m_WorldPosition.getX());
    ASSERT_TRUE(dmGameObject::Final(m_Collection));
}

// Test that animation done event reaches either callback or onmessage
TEST_F(SpriteTest, FlipbookAnim)
{
    // Spawn one go with a script that will initiate animations on the above sprites
    dmGameObject::HInstance go = Spawn(m_Factory, m_Collection, "/sprite/sprite_flipbook_anim.goc", dmHashString64("/go"), 0, Point3(0, 0, 0), Quat(0, 0, 0, 1), Vector3(1, 1, 1));
    ASSERT_NE(0, go);

    lua_State* L = m_Scriptlibcontext.m_LuaState;

    WaitForTestsDone(10000, true, 0);

    lua_getglobal(L, "num_finished");
    int num_finished = lua_tointeger(L, -1);
    lua_pop(L, 1);

    lua_getglobal(L, "num_messages");
    int num_messages = lua_tointeger(L, -1);
    lua_pop(L, 1);

    ASSERT_EQ(2, num_finished);
    ASSERT_EQ(1, num_messages);

    ASSERT_TRUE(dmGameObject::Final(m_Collection));
}

TEST_F(SpriteTest, FrameCount)
{
    dmGameObject::HInstance go = Spawn(m_Factory, m_Collection, "/sprite/frame_count_sprite_frame_count.goc", dmHashString64("/go"), 0, Point3(0, 0, 0), Quat(0, 0, 0, 1), Vector3(1, 1, 1));
    ASSERT_NE(0, go);

    WaitForTestsDone(100, false, 0);

    dmGameObject::Delete(m_Collection, go, true);
    ASSERT_TRUE(dmGameObject::Final(m_Collection));
    ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
}

TEST_F(SpriteTest, GetSetSliceProperty)
{
    dmGameObject::HInstance go = Spawn(m_Factory, m_Collection, "/sprite/sprite_slice9.goc", dmHashString64("/go"), 0, Point3(0, 0, 0), Quat(0, 0, 0, 1), Vector3(1, 1, 1));
    ASSERT_NE(0, go);

    ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
    ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));

    ASSERT_TRUE(dmGameObject::Final(m_Collection));
}

// Verifies fractional sprite sizes, flipped borders and mirrored pivots use the shared grid and GUI triangle order.
TEST_F(SpriteTest, Slice9FlipGeometry)
{
    ASSERT_TRUE(dmGameObject::Init(m_Collection));

    dmGameSystem::TextureSetResource* texture_set_resource = 0;
    ASSERT_EQ(dmResource::RESULT_OK, dmResource::Get(m_Factory, "/sprite/atlas_valid.a.texturesetc", (void**)&texture_set_resource));
    dmGameSystemDDF::TextureSet* texture_set = texture_set_resource->m_TextureSet;
    uint32_t* animation_index = texture_set_resource->m_AnimationIds.Get(dmHashString64("atlas_texture_valid_png_128"));
    ASSERT_NE((uint32_t*)0, animation_index);
    const dmGameSystemDDF::TextureSetAnimation& animation = texture_set->m_Animations[*animation_index];
    dmGameSystemDDF::SpriteGeometry& geometry = texture_set->m_Geometries[texture_set->m_FrameIndices[animation.m_Start]];
    const float old_pivot_x = geometry.m_PivotX;
    const float old_pivot_y = geometry.m_PivotY;
    geometry.m_PivotX = 0.25f;
    geometry.m_PivotY = -0.125f;

    const dmhash_t go_id = dmHashString64("/go");
    const dmhash_t sprite_id = dmHashString64("sprite");
    dmGameObject::HInstance go = Spawn(m_Factory, m_Collection, "/sprite/sprite_slice9.goc", go_id, 0, Point3(0, 0, 0), Quat(0, 0, 0, 1), Vector3(1, 1, 1));
    ASSERT_NE(0, go);

    // Run script init before replacing the slice value used by its property test.
    ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
    ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));

    dmGameObject::PropertyOptions options;
    dmGameObject::PropertyVar slice(Vector4(10.0f, 20.0f, 30.0f, 40.0f));
    ASSERT_EQ(dmGameObject::PROPERTY_RESULT_OK, dmGameObject::SetProperty(go, sprite_id, dmHashString64("slice"), options, slice));
    dmGameObject::PropertyVar size(Vector3(256.5f, 128.25f, 0.0f));
    ASSERT_EQ(dmGameObject::PROPERTY_RESULT_OK, dmGameObject::SetProperty(go, sprite_id, dmHashString64("size"), options, size));
    PostSpriteFlip(m_Collection, go_id, sprite_id, true, true);

    ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
    ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));
    DrawInlineCollection(m_GameSystem, m_Collection, 0, 1);

    dmGameSystem::MaterialResource* material_resource = 0;
    ASSERT_EQ(dmResource::RESULT_OK, dmResource::Get(m_Factory, "/sprite/sprite.materialc", (void**)&material_resource));
    dmGraphics::HVertexDeclaration vertex_declaration = dmRender::GetVertexDeclaration(material_resource->m_Material, dmGraphics::VERTEX_STEP_FUNCTION_VERTEX);
    const uint32_t vertex_stride = dmGraphics::GetVertexDeclarationStride(vertex_declaration);
    const uint32_t position_offset = dmGraphics::GetVertexStreamOffset(vertex_declaration, dmHashString64("position"));
    ASSERT_NE(dmGraphics::INVALID_STREAM_OFFSET, position_offset);

    dmRender::HBufferedRenderBuffer vertex_buffer = 0;
    dmRender::HBufferedRenderBuffer index_buffer = 0;
    dmGameSystem::GetSpriteRenderBuffers(GetSpriteRenderState(m_RenderContext), &vertex_buffer, &index_buffer);
    ASSERT_NE((void*)0, vertex_buffer);
    ASSERT_EQ(1u, dmRender::TestGetBufferedBufferCount(vertex_buffer));

    const uint32_t vertex_count = 16;
    dmGraphics::HVertexBuffer vertex_buffer_handle = dmRender::TestGetBufferedBuffer(vertex_buffer, 0);
    ASSERT_EQ(vertex_count * vertex_stride, dmGraphics::GetVertexBufferSize(vertex_buffer_handle));
    const char* vertex_data = dmGraphics::TestGetVertexBufferData(vertex_buffer_handle);

    // Original margins are left=10, top=20, right=30, bottom=40. Both
    // flips move the right/bottom margins to the left/top respectively,
    // and mirror the pivot (0.25, -0.125) of the 256.5x128.25 sprite.
    const float expected_x[4] = {-64.125f, -34.125f, 182.375f, 192.375f};
    const float expected_y[4] = {-80.15625f, -60.15625f, 8.09375f, 48.09375f};
    for (uint32_t i = 0; i < vertex_count; ++i)
    {
        const char* position = vertex_data + i * vertex_stride + position_offset;
        ASSERT_NEAR(expected_x[i % 4], ReadUnalignedFloat(position), EPSILON);
        ASSERT_NEAR(expected_y[i / 4], ReadUnalignedFloat(position + sizeof(float)), EPSILON);
    }

    ASSERT_EQ(1u, dmRender::TestGetBufferedBufferCount(index_buffer));
    ASSERT_EQ(dmGameSystem::SLICE9_INDEX_COUNT * sizeof(uint16_t), dmGraphics::GetIndexBufferSize(dmRender::TestGetBufferedBuffer(index_buffer, 0)));
    const char* index_data = dmGraphics::TestGetIndexBufferData(dmRender::TestGetBufferedBuffer(index_buffer, 0));
    ASSERT_EQ(0, memcmp(dmGameSystem::GetSlice9Indices(), index_data, dmGameSystem::SLICE9_INDEX_COUNT * sizeof(uint16_t)));

    geometry.m_PivotX = old_pivot_x;
    geometry.m_PivotY = old_pivot_y;
    dmResource::Release(m_Factory, texture_set_resource);
    dmResource::Release(m_Factory, material_resource);
    ASSERT_TRUE(dmGameObject::Final(m_Collection));
}

// Verifies slice-9 combines animation and component flips for both borders and UVs.
TEST_F(SpriteTest, Slice9AnimationFlips)
{
    ASSERT_TRUE(dmGameObject::Init(m_Collection));
    m_UpdateContext.m_DT = 0.0f;

    dmGameSystem::TextureSetResource* resource = 0;
    ASSERT_EQ(dmResource::RESULT_OK, dmResource::Get(m_Factory, "/sprite/atlas_valid.a.texturesetc", (void**)&resource));
    uint32_t* animation_index = resource->m_AnimationIds.Get(dmHashString64("atlas_texture_valid_png_128"));
    ASSERT_NE((uint32_t*)0, animation_index);
    dmGameSystemDDF::TextureSet* texture_set = resource->m_TextureSet;
    dmGameSystemDDF::TextureSetAnimation& animation = texture_set->m_Animations[*animation_index];
    const uint32_t old_flip_horizontal = animation.m_FlipHorizontal;
    const uint32_t old_flip_vertical = animation.m_FlipVertical;
    const uint32_t frame = texture_set->m_FrameIndices[animation.m_Start];
    const float* tc = (const float*) texture_set->m_TexCoords.m_Data + frame * 8;

    const dmhash_t go_id = dmHashString64("/go");
    const dmhash_t sprite_id = dmHashString64("sprite");
    dmGameObject::HInstance go = Spawn(m_Factory, m_Collection, "/sprite/sprite_slice9.goc", go_id);
    ASSERT_NE(0, go);
    ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
    ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));
    dmGameObject::PropertyOptions options;
    dmGameObject::PropertyVar slice(Vector4(10, 20, 30, 40));
    ASSERT_EQ(dmGameObject::PROPERTY_RESULT_OK, dmGameObject::SetProperty(go, sprite_id, dmHashString64("slice"), options, slice));

    dmGameSystem::MaterialResource* material = 0;
    ASSERT_EQ(dmResource::RESULT_OK, dmResource::Get(m_Factory, "/sprite/sprite.materialc", (void**)&material));
    dmGraphics::HVertexDeclaration declaration = dmRender::GetVertexDeclaration(material->m_Material, dmGraphics::VERTEX_STEP_FUNCTION_VERTEX);
    const uint32_t stride = dmGraphics::GetVertexDeclarationStride(declaration);
    const uint32_t position_offset = dmGraphics::GetVertexStreamOffset(declaration, dmHashString64("position"));
    const uint32_t uv_offset = dmGraphics::GetVertexStreamOffset(declaration, dmHashString64("texcoord0"));
    ASSERT_NE(dmGraphics::INVALID_STREAM_OFFSET, position_offset);
    ASSERT_NE(dmGraphics::INVALID_STREAM_OFFSET, uv_offset);

    const float expected_x[2][4] = {{-128, -118, 98, 128}, {-128, -98, 118, 128}};
    const float expected_y[2][4] = {{-128, -88, 108, 128}, {-128, -108, 88, 128}};
    const uint32_t corner_vertices[4] = {0, 3, 12, 15};
    const uint32_t corner_uvs[4][4] = {{0, 3, 1, 2}, {3, 0, 2, 1}, {1, 2, 0, 3}, {2, 1, 3, 0}};
    for (uint32_t animation_flip = 0; animation_flip < 4; ++animation_flip)
    {
        animation.m_FlipHorizontal = (animation_flip & 1) != 0;
        animation.m_FlipVertical = (animation_flip & 2) != 0;
        for (uint32_t component_flip = 0; component_flip < 4; ++component_flip)
        {
            PostSpriteFlip(m_Collection, go_id, sprite_id, (component_flip & 1) != 0, (component_flip & 2) != 0);
            ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
            ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));
            DrawInlineCollection(m_GameSystem, m_Collection, 0, 1);
            dmRender::HBufferedRenderBuffer vertices = 0;
            dmRender::HBufferedRenderBuffer indices = 0;
            dmGameSystem::GetSpriteRenderBuffers(GetSpriteRenderState(m_RenderContext), &vertices, &indices);
            ASSERT_EQ(1u, dmRender::TestGetBufferedBufferCount(vertices));
            ASSERT_EQ(dmGameSystem::SLICE9_VERTEX_COUNT * stride, dmGraphics::GetVertexBufferSize(dmRender::TestGetBufferedBuffer(vertices, 0)));
            const char* data = dmGraphics::TestGetVertexBufferData(dmRender::TestGetBufferedBuffer(vertices, 0));
            const uint32_t flip = animation_flip ^ component_flip;
            for (uint32_t i = 0; i < dmGameSystem::SLICE9_VERTEX_COUNT; ++i)
            {
                ASSERT_NEAR(expected_x[(flip & 1) != 0][i % 4], ReadUnalignedFloat(data + i * stride + position_offset), EPSILON);
                ASSERT_NEAR(expected_y[(flip & 2) != 0][i / 4], ReadUnalignedFloat(data + i * stride + position_offset + sizeof(float)), EPSILON);
            }
            for (uint32_t i = 0; i < 4; ++i)
            {
                const char* uv = data + corner_vertices[i] * stride + uv_offset;
                ASSERT_NEAR(tc[corner_uvs[flip][i] * 2], ReadUnalignedFloat(uv), EPSILON);
                ASSERT_NEAR(tc[corner_uvs[flip][i] * 2 + 1], ReadUnalignedFloat(uv + sizeof(float)), EPSILON);
            }
        }
    }

    animation.m_FlipHorizontal = old_flip_horizontal;
    animation.m_FlipVertical = old_flip_vertical;
    dmResource::Release(m_Factory, material);
    dmResource::Release(m_Factory, resource);
    ASSERT_TRUE(dmGameObject::Final(m_Collection));
}

/*
 * Intent:
 * Verify that sprite vertex staging memory is grown using the active render
 * material's vertex stride before vertex data is generated.
 *
 * Setup:
 * Create a sprite whose component material has a scalar custom attribute,
 * then draw it through a render script that overrides the material with one
 * where the same attribute is a mat4. Confirm that the staging buffer was
 * initially sized from the smaller component-material stride.
 *
 * Expected results:
 * Rendering grows the staging buffer to fit four vertices using the larger
 * override-material stride, and the complete vertex data is uploaded without
 * writing beyond the allocated staging memory.
 */
TEST_F(SpriteTest, RenderScriptMaterialOverrideGrowsVertexBuffer)
{
    dmHashEnableReverseHash(true);

    dmRender::HRenderContext render_context_ptr = (dmRender::HRenderContext) m_RenderContext;
    dmRender::TestSetMultiBufferingRequired(render_context_ptr, 1);

    dmGameSystem::MaterialResource* mat4_material_resource = 0;
    ASSERT_EQ(dmResource::RESULT_OK, dmResource::Get(m_Factory, "/sprite/attribute_stride_mat4.materialc", (void**) &mat4_material_resource));

    const char* render_script_source =
        "function init(self)\n"
        "    self.predicate = render.predicate({\"tile\"})\n"
        "end\n"
        "function update(self)\n"
        "    render.enable_material(\"attribute_stride_mat4\")\n"
        "    render.draw(self.predicate)\n"
        "    render.disable_material()\n"
        "end\n";
    dmLuaDDF::LuaSource lua_source;
    memset(&lua_source, 0, sizeof(lua_source));
    lua_source.m_Script.m_Data = (uint8_t*) render_script_source;
    lua_source.m_Script.m_Count = strlen(render_script_source);
    lua_source.m_Bytecode.m_Data = (uint8_t*) render_script_source;
    lua_source.m_Bytecode.m_Count = strlen(render_script_source);
    lua_source.m_Bytecode64.m_Data = (uint8_t*) render_script_source;
    lua_source.m_Bytecode64.m_Count = strlen(render_script_source);
    lua_source.m_Filename = "sprite-attribute-stride-render-script";

    dmRender::HRenderScript render_script = dmRender::NewRenderScript(m_RenderContext, &lua_source);
    ASSERT_NE((dmRender::HRenderScript) 0, render_script);
    dmRender::HRenderScriptInstance render_script_instance = dmRender::NewRenderScriptInstance(m_RenderContext, render_script);
    ASSERT_NE((dmRender::HRenderScriptInstance) 0, render_script_instance);
    dmRender::AddRenderScriptInstanceRenderResource(render_script_instance, "attribute_stride_mat4", (uint64_t) mat4_material_resource->m_Material, dmRender::RENDER_RESOURCE_TYPE_MATERIAL);
    ASSERT_EQ(dmRender::RENDER_SCRIPT_RESULT_OK, dmRender::InitRenderScriptInstance(render_script_instance));

    ASSERT_TRUE(dmGameObject::Init(m_Collection));
    dmGameObject::HInstance go = Spawn(m_Factory, m_Collection, "/sprite/attribute_stride.goc", dmHashString64("/go"), 0, Point3(0, 0, 0), Quat(0, 0, 0, 1), Vector3(1, 1, 1));
    ASSERT_NE(0, go);
    ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));

    DrawInlineCollection(m_GameSystem, m_Collection, 0, 1);
    void* state = GetSpriteRenderState(m_RenderContext);
    ASSERT_NE((void*)0, state);

    const uint32_t vertex_count = 4;
    dmGraphics::HVertexDeclaration mat4_vertex_declaration = dmRender::GetVertexDeclaration(mat4_material_resource->m_Material, dmGraphics::VERTEX_STEP_FUNCTION_VERTEX);
    const uint32_t mat4_vertex_stride = dmGraphics::GetVertexDeclarationStride(mat4_vertex_declaration);
    const uint32_t required_capacity = vertex_count * mat4_vertex_stride;
    ASSERT_LT(dmGameSystem::GetSpriteVertexBufferCapacity(state), required_capacity);

    dmGraphics::BeginFrame(m_GraphicsContext);
    ASSERT_TRUE(dmGameSystem::BeginFrame(m_GameSystem));
    dmGameSystem::BeginRender(m_GameSystem, 0, m_UpdateContext.m_DT, false);
    ASSERT_TRUE(dmGameSystem::Render(m_GameSystem, m_Collection));
    ASSERT_EQ(dmRender::RENDER_SCRIPT_RESULT_OK, dmRender::DispatchRenderScriptInstance(render_script_instance));
    ASSERT_TRUE(dmGameSystem::SubmitRender(m_GameSystem, render_script_instance, m_UpdateContext.m_DT, 0));
    ASSERT_TRUE(dmGameSystem::PostUpdate(m_GameSystem, m_Collection));
    dmGameSystem::EndRender(m_GameSystem);
    ASSERT_EQ(required_capacity, dmGameSystem::GetSpriteVertexBufferCapacity(state));

    dmRender::HBufferedRenderBuffer vertex_buffer = 0;
    dmRender::HBufferedRenderBuffer index_buffer = 0;
    dmGameSystem::GetSpriteRenderBuffers(state, &vertex_buffer, &index_buffer);
    ASSERT_EQ(1u, dmRender::TestGetBufferedBufferCount(vertex_buffer));
    ASSERT_EQ(required_capacity, dmGraphics::GetVertexBufferSize(dmRender::TestGetBufferedBuffer(vertex_buffer, 0)));

    dmRender::DeleteRenderScriptInstance(render_script_instance);
    dmRender::DeleteRenderScript(m_RenderContext, render_script);
    dmResource::Release(m_Factory, mat4_material_resource);
    ASSERT_TRUE(dmGameObject::Final(m_Collection));
}

TEST_F(SpriteTest, GetSetImagesByHash)
{
    void* atlas=0;
    dmResource::Result res = dmResource::Get(m_Factory, "/sprite/atlas_valid_64x64.a.texturesetc", &atlas);
    ASSERT_EQ(dmResource::RESULT_OK, res);

    dmGameObject::HInstance go = Spawn(m_Factory, m_Collection, "/sprite/image_get_set_image_by_hash.goc", dmHashString64("/go"), 0, Point3(0, 0, 0), Quat(0, 0, 0, 1), Vector3(1, 1, 1));
    ASSERT_NE(0, go);

    ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
    ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));

    dmResource::Release(m_Factory, atlas);

    ASSERT_TRUE(dmGameObject::Final(m_Collection));
}

TEST_F(SpriteTest, SetImageThenPlayAnimationDoesNotLogErrors)
{
    dmhash_t go_id = dmHashString64("/go");
    dmhash_t sprite_comp_id = dmHashString64("sprite");
    dmhash_t image_prop_id = dmHashString64("image");
    dmhash_t animation_prop_id = dmHashString64("animation");
    dmhash_t atlas_b = dmHashString64("/sprite/atlas_valid_64x64.a.texturesetc");
    dmhash_t animation_b = dmHashString64("atlas_texture_valid_png");
    dmGameSystem::TextureSetResource* atlas_resource = 0;

    ASSERT_EQ(dmResource::RESULT_OK, dmResource::Get(m_Factory, "/sprite/atlas_valid_64x64.a.texturesetc", (void**) &atlas_resource));

    dmGameObject::HInstance go = Spawn(m_Factory, m_Collection, "/sprite/image_get_set_image_by_hash_noscript.goc", go_id, 0, Point3(0, 0, 0), Quat(0, 0, 0, 1), Vector3(1, 1, 1));
    ASSERT_NE(0, go);

    ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
    ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));

    dmGameObject::PropertyOptions tex1_options;
    ASSERT_TRUE(dmGameObject::AddPropertyOptionsKey(&tex1_options, dmHashString64("tex1")));

    {
        GamesysErrorLogCapture log_capture;

        ASSERT_EQ(dmGameObject::PROPERTY_RESULT_OK, SetHashProperty(go, sprite_comp_id, image_prop_id, atlas_b));
        ASSERT_EQ(dmGameObject::PROPERTY_RESULT_OK, SetHashProperty(go, sprite_comp_id, image_prop_id, atlas_b, &tex1_options));
        ASSERT_EQ(animation_b, GetHashProperty(go, sprite_comp_id, animation_prop_id));

        PostSpritePlayAnimation(m_Collection, go_id, sprite_comp_id, animation_b, 0.0f, 1.0f);

        ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
        ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));

        ASSERT_EQ(atlas_b, GetHashProperty(go, sprite_comp_id, image_prop_id));
        ASSERT_EQ(atlas_b, GetHashProperty(go, sprite_comp_id, image_prop_id, &tex1_options));
        ASSERT_EQ(animation_b, GetHashProperty(go, sprite_comp_id, animation_prop_id));

        ASSERT_TRUE(GamesysErrorLogCaptureEmpty(log_capture));
    }

    dmResource::Release(m_Factory, atlas_resource);
    ASSERT_TRUE(dmGameObject::Final(m_Collection));
}

TEST_F(SpriteTest, SetImageKeepsSharedAnimationWithoutLogging)
{
    dmhash_t go_id = dmHashString64("/go");
    dmhash_t sprite_comp_id = dmHashString64("sprite");
    dmhash_t image_prop_id = dmHashString64("image");
    dmhash_t animation_prop_id = dmHashString64("animation");
    dmhash_t shared_animation_id = dmHashString64("anim");
    dmhash_t new_image_id = dmHashString64("/tile/valid.t.texturesetc");
    dmGameSystem::TextureSetResource* image_resource = 0;

    ASSERT_EQ(dmResource::RESULT_OK, dmResource::Get(m_Factory, "/tile/valid.t.texturesetc", (void**) &image_resource));

    dmGameObject::HInstance go = Spawn(m_Factory, m_Collection, "/sprite/cursor.goc", go_id, 0, Point3(0, 0, 0), Quat(0, 0, 0, 1), Vector3(1, 1, 1));
    ASSERT_NE(0, go);
    ASSERT_EQ(shared_animation_id, GetHashProperty(go, sprite_comp_id, animation_prop_id));

    {
        GamesysErrorLogCapture log_capture;

        ASSERT_EQ(dmGameObject::PROPERTY_RESULT_OK, SetHashProperty(go, sprite_comp_id, image_prop_id, new_image_id));
        ASSERT_EQ(shared_animation_id, GetHashProperty(go, sprite_comp_id, animation_prop_id));

        ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
        ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));
        DrawInlineCollection(m_GameSystem, m_Collection, 0, 1);

        ASSERT_EQ(shared_animation_id, GetHashProperty(go, sprite_comp_id, animation_prop_id));
        ASSERT_TRUE(GamesysErrorLogCaptureEmpty(log_capture));
    }

    dmResource::Release(m_Factory, image_resource);
    ASSERT_TRUE(dmGameObject::Final(m_Collection));
}

TEST_F(SpriteTest, SetImageFallsBackToFirstAnimationWithoutLogging)
{
    dmhash_t go_id = dmHashString64("/go");
    dmhash_t sprite_comp_id = dmHashString64("sprite");
    dmhash_t image_prop_id = dmHashString64("image");
    dmhash_t animation_prop_id = dmHashString64("animation");
    dmhash_t old_animation_id = dmHashString64("anim_loop_pingpong");
    dmhash_t new_animation_id = dmHashString64("anim");
    dmhash_t new_image_id = dmHashString64("/tile/valid.t.texturesetc");
    dmGameSystem::TextureSetResource* image_resource = 0;

    ASSERT_EQ(dmResource::RESULT_OK, dmResource::Get(m_Factory, "/tile/valid.t.texturesetc", (void**) &image_resource));

    dmGameObject::HInstance go = Spawn(m_Factory, m_Collection, "/sprite/cursor.goc", go_id, 0, Point3(0, 0, 0), Quat(0, 0, 0, 1), Vector3(1, 1, 1));
    ASSERT_NE(0, go);

    {
        GamesysErrorLogCapture log_capture;

        PostSpritePlayAnimation(m_Collection, go_id, sprite_comp_id, old_animation_id, 0.0f, 1.0f);
        ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
        ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));
        ASSERT_EQ(old_animation_id, GetHashProperty(go, sprite_comp_id, animation_prop_id));

        ASSERT_EQ(dmGameObject::PROPERTY_RESULT_OK, SetHashProperty(go, sprite_comp_id, image_prop_id, new_image_id));
        ASSERT_EQ(new_animation_id, GetHashProperty(go, sprite_comp_id, animation_prop_id));

        ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
        ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));
        DrawInlineCollection(m_GameSystem, m_Collection, 0, 1);
        ASSERT_EQ(new_animation_id, GetHashProperty(go, sprite_comp_id, animation_prop_id));

        PostSpritePlayAnimation(m_Collection, go_id, sprite_comp_id, new_animation_id, 0.0f, 1.0f);
        ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
        ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));
        ASSERT_EQ(new_animation_id, GetHashProperty(go, sprite_comp_id, animation_prop_id));

        ASSERT_TRUE(GamesysErrorLogCaptureEmpty(log_capture));
    }

    dmResource::Release(m_Factory, image_resource);
    ASSERT_TRUE(dmGameObject::Final(m_Collection));
}

TEST_F(SpriteTest, SetImageFallsBackToFirstTrimmedAnimationWithoutLogging)
{
    dmhash_t go_id = dmHashString64("/go");
    dmhash_t sprite_comp_id = dmHashString64("sprite");
    dmhash_t image_prop_id = dmHashString64("image");
    dmhash_t animation_prop_id = dmHashString64("animation");
    dmhash_t old_animation_id = dmHashString64("anim_loop_pingpong");
    dmhash_t fallback_animation_id = dmHashString64("frame_0");
    dmhash_t new_image_id = dmHashString64("/sprite/image_stale_animation_id_in_range.a.texturesetc");
    dmGameSystem::TextureSetResource* image_resource = 0;

    ASSERT_EQ(dmResource::RESULT_OK, dmResource::Get(m_Factory, "/sprite/image_stale_animation_id_in_range.a.texturesetc", (void**) &image_resource));
    ASSERT_TRUE(image_resource->m_TextureSet->m_Animations.m_Count > 6);
    ASSERT_NE(dmGameSystemDDF::SPRITE_TRIM_MODE_OFF, image_resource->m_TextureSet->m_Geometries[0].m_TrimMode);
    ASSERT_EQ((uint32_t*)0, image_resource->m_AnimationIds.Get(old_animation_id));

    dmGameObject::HInstance go = Spawn(m_Factory, m_Collection, "/sprite/cursor.goc", go_id, 0, Point3(0, 0, 0), Quat(0, 0, 0, 1), Vector3(1, 1, 1));
    ASSERT_NE(0, go);

    void* sprite_component = GetSpriteComponent(go, sprite_comp_id);
    ASSERT_NE((void*)0, sprite_component);

    PostSpritePlayAnimation(m_Collection, go_id, sprite_comp_id, old_animation_id, 0.0f, 1.0f);
    ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
    ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));
    ASSERT_EQ(old_animation_id, GetHashProperty(go, sprite_comp_id, animation_prop_id));
    ASSERT_GT(dmGameSystem::GetSpriteComponentAnimationIndex(sprite_component), 0u);

    {
        GamesysErrorLogCapture log_capture;

        ASSERT_EQ(dmGameObject::PROPERTY_RESULT_OK, SetHashProperty(go, sprite_comp_id, image_prop_id, new_image_id));
        ASSERT_EQ(fallback_animation_id, GetHashProperty(go, sprite_comp_id, animation_prop_id));
        ASSERT_EQ(0u, dmGameSystem::GetSpriteComponentAnimationIndex(sprite_component));

        ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
        ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));
        DrawInlineCollection(m_GameSystem, m_Collection, 0, 1);

        ASSERT_EQ(fallback_animation_id, GetHashProperty(go, sprite_comp_id, animation_prop_id));
        ASSERT_EQ(0u, dmGameSystem::GetSpriteComponentAnimationIndex(sprite_component));
        ASSERT_TRUE(GamesysErrorLogCaptureEmpty(log_capture));
    }

    dmResource::Release(m_Factory, image_resource);
    ASSERT_TRUE(dmGameObject::Final(m_Collection));
}

TEST_F(SpriteTest, ScaleAffectsWorldSize)
{
    dmGameObject::HInstance go = Spawn(m_Factory, m_Collection, "/sprite/valid_sprite.goc", dmHashString64("/go"), 0, Point3(0, 0, 0), Quat(0, 0, 0, 1), Vector3(1, 1, 1));
    ASSERT_NE(0, go);

    // Let the sprite initialize
    ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
    ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));

    uint32_t component_type;
    dmGameObject::HComponent component;
    dmGameObject::HComponentWorld world;

    dmGameObject::Result res = dmGameObject::GetComponent(go, dmHashString64("sprite"), &component_type, &component, &world);
    ASSERT_EQ(dmGameObject::RESULT_OK, res);

    Vector3 world_size_before;
    dmGameSystem::GetSpriteComponentScale(component, &world_size_before);
    float sx_before = world_size_before.getX();
    float sy_before = world_size_before.getY();

    // Set a non-uniform scale
    dmGameObject::PropertyOptions opts;
    dmGameObject::PropertyVar scale_var(dmVMath::Vector3(2.0f, 3.0f, 1.0f));
    ASSERT_EQ(dmGameObject::PROPERTY_RESULT_OK, dmGameObject::SetProperty(go, dmHashString64("sprite"), dmHashString64("scale"), opts, scale_var));

    // Run an update so the transform and world_size are refreshed
    ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
    ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));

    Vector3 world_size_after;
    dmGameSystem::GetSpriteComponentScale(component, &world_size_after);
    float sx_after = world_size_after.getX();
    float sy_after = world_size_after.getY();

    // world_size should scale with the sprite's scale
    ASSERT_NEAR(sx_before * 2.0f, sx_after, 0.001f);
    ASSERT_NEAR(sy_before * 3.0f, sy_after, 0.001f);

    ASSERT_TRUE(dmGameObject::Final(m_Collection));
}

// The identity fast path must preserve scale changes on each axis and restore
// the game-object transform when the sprite returns to unit scale.
TEST_F(SpriteTest, UnitScaleTransform)
{
    ASSERT_TRUE(dmGameObject::Init(m_Collection));
    dmGameObject::HInstance instance = Spawn(m_Factory, m_Collection, "/sprite/texture_transform_sprite.goc", dmHashString64("/go"), 0, Point3(3, 4, 5), Quat::rotationZ(0.3f), Vector3(2, 3, 4));
    ASSERT_NE((dmGameObject::HInstance)0, instance);
    const Vector3 scales[] = {
        Vector3(1, 1, 1),
        Vector3(2, 1, 1),
        Vector3(1, 2, 1),
        Vector3(1, 1, 2),
        Vector3(1, 1, 1),
    };
    dmRender::HRenderContext      context = (dmRender::HRenderContext)m_RenderContext;
    dmGameObject::PropertyOptions options;
    for (uint32_t i = 0; i < DM_ARRAY_SIZE(scales); ++i)
    {
        ASSERT_EQ(dmGameObject::PROPERTY_RESULT_OK, dmGameObject::SetProperty(instance, dmHashString64("sprite"), dmHashString64("scale"), options, dmGameObject::PropertyVar(scales[i])));
        ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
        ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));
        DrawInlineCollection(m_GameSystem, m_Collection, 0, 1);
        ASSERT_EQ(1u, dmRender::TestGetPersistentRenderItemCount(context));
        Matrix4        expected = dmGameObject::GetWorldMatrix(instance) * Matrix4::scale(scales[i]);
        const Matrix4& actual = dmRender::TestGetPersistentRenderItem(context, 0).m_WorldTransform;
        for (uint32_t column = 0; column < 4; ++column)
            for (uint32_t row = 0; row < 4; ++row)
                ASSERT_NEAR(expected.getElem(column, row), actual.getElem(column, row), EPSILON);
    }
    ASSERT_TRUE(dmGameObject::Final(m_Collection));
}

// Test that animation done event reaches callback
TEST_F(ParticleFxTest, PlayAnim)
{
    // Spawn one go with a script that will initiate animations on the above sprites
    dmGameObject::HInstance go = Spawn(m_Factory, m_Collection, "/particlefx/particlefx_play.goc", dmHashString64("/go"), 0, Point3(0, 0, 0), Quat(0, 0, 0, 1), Vector3(1, 1, 1));
    ASSERT_NE(0, go);

    bool tests_done = false;
    WaitForTestsDone(100, true, &tests_done);

    if (!tests_done)
    {
        dmLogError("The playback didn't finish");
    }
    ASSERT_TRUE(tests_done);

    ASSERT_TRUE(dmGameObject::Final(m_Collection));
}

// Verify that particlefx.play() can capture and invoke an emitter callback when called from a coroutine.
// The callback must be read from the coroutine's Lua stack; reading it from the main thread's stack
// causes coroutine.resume() to fail with an unrelated value as its error object.
TEST_F(ParticleFxTest, PlayAnimFromCoroutine)
{
    dmGameObject::HInstance go = Spawn(m_Factory, m_Collection, "/particlefx/particlefx_play_from_coroutine.goc", dmHashString64("/go"), 0, Point3(0, 0, 0), Quat(0, 0, 0, 1), Vector3(1, 1, 1));
    ASSERT_NE(0, go);

    bool tests_done = false;
    WaitForTestsDone(100, true, &tests_done);

    if (!tests_done)
    {
        dmLogError("The playback didn't finish");
    }
    ASSERT_TRUE(tests_done);

    ASSERT_TRUE(dmGameObject::Final(m_Collection));
}

TEST_F(ParticleFxTest, GetSetProperties)
{
    dmGameSystem::MaterialResource *material;
    ASSERT_EQ(dmResource::RESULT_OK, dmResource::Get(m_Factory, "/particlefx/particlefx_get_set_properties.materialc", (void**) &material));

    dmGameObject::HInstance go = Spawn(m_Factory, m_Collection, "/particlefx/particlefx_get_set_properties.goc", dmHashString64("/go"), 0, Point3(0, 0, 0), Quat(0, 0, 0, 1), Vector3(1, 1, 1));
    ASSERT_NE(0, go);

    ASSERT_TRUE(dmGameObject::Final(m_Collection));
    dmResource::Release(m_Factory, material);
}

TEST_F(ParticleFxTest, PlayWithOverridesAfterComponentStorageGrowth)
{
    dmGameObject::DeleteCollections(m_Register);

    dmGameObjectDDF::ComponenTypeDesc component_types[2] = {};
    component_types[0].m_NameHash = dmHashString64("goc");
    component_types[0].m_MaxCount = 32;
    component_types[1].m_NameHash = dmHashString64("particlefxc");
    component_types[1].m_MaxCount = 1;

    dmGameObjectDDF::CollectionDesc collection_desc = {};
    collection_desc.m_Name = "particlefx_low_component_capacity";
    collection_desc.m_ComponentTypes.m_Data = component_types;
    collection_desc.m_ComponentTypes.m_Count = sizeof(component_types) / sizeof(component_types[0]);

    m_Collection = dmGameObject::NewCollection(collection_desc.m_Name, m_Factory, m_Register, m_projectOptions.m_MaxInstances, &collection_desc);
    ASSERT_NE(0, m_Collection);
    ASSERT_TRUE(dmGameObject::Init(m_Collection));

    dmGameObject::HInstance go = Spawn(m_Factory, m_Collection, "/particlefx/valid_particlefx.goc", dmHashString64("/go"), 0, Point3(0, 0, 0), Quat(0, 0, 0, 1), Vector3(1, 1, 1));
    ASSERT_NE(0, go);

    dmGameObject::PropertyOptions options;
    ASSERT_TRUE(dmGameObject::AddPropertyOptionsKey(&options, dmHashString64("emitter")));
    ASSERT_EQ(dmGameObject::PROPERTY_RESULT_OK, dmGameObject::SetProperty(go, dmHashString64("particlefx"), dmHashString64("animation"), options, dmGameObject::PropertyVar(dmHashString64("anim"))));

    dmMessage::URL receiver;
    receiver.m_Socket   = dmGameObject::GetMessageSocket(m_Collection);
    receiver.m_Path     = dmGameObject::GetIdentifier(go);
    receiver.m_Fragment = dmHashString64("particlefx");

    for (uint32_t i = 0; i < 16; ++i)
    {
        dmMessage::Post(
            0, &receiver,
            dmGameSystemDDF::PlayParticleFX::m_DDFDescriptor->m_NameHash,
            (uintptr_t)go,
            (uintptr_t)dmGameSystemDDF::PlayParticleFX::m_DDFDescriptor,
            0, 0, 0);
    }

    ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
    ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));

    ASSERT_TRUE(dmGameObject::Final(m_Collection));
}

// Verifies typed sphere bounds cull emitters independently of their render-item user data.
TEST_F(ParticleFxTest, FrustumCullsParticleEmitters)
{
    ASSERT_TRUE(dmGameObject::Init(m_Collection));

    dmGameObject::HInstance go_inside = Spawn(m_Factory, m_Collection, "/particlefx/valid_particlefx.goc", dmHashString64("/go_inside"), 0, Point3(0, 0, 0), Quat(0, 0, 0, 1), Vector3(1, 1, 1));
    dmGameObject::HInstance go_outside = Spawn(m_Factory, m_Collection, "/particlefx/valid_particlefx.goc", dmHashString64("/go_outside"), 0, Point3(1000, 1000, 0), Quat(0, 0, 0, 1), Vector3(1, 1, 1));
    ASSERT_NE(0, go_inside);
    ASSERT_NE(0, go_outside);

    dmMessage::URL receiver_inside;
    receiver_inside.m_Socket = dmGameObject::GetMessageSocket(m_Collection);
    receiver_inside.m_Path = dmGameObject::GetIdentifier(go_inside);
    receiver_inside.m_Fragment = dmHashString64("particlefx");
    dmMessage::Post(0, &receiver_inside, dmGameSystemDDF::PlayParticleFX::m_DDFDescriptor->m_NameHash, (uintptr_t)go_inside, (uintptr_t)dmGameSystemDDF::PlayParticleFX::m_DDFDescriptor, 0, 0, 0);

    dmMessage::URL receiver_outside;
    receiver_outside.m_Socket = dmGameObject::GetMessageSocket(m_Collection);
    receiver_outside.m_Path = dmGameObject::GetIdentifier(go_outside);
    receiver_outside.m_Fragment = dmHashString64("particlefx");
    dmMessage::Post(0, &receiver_outside, dmGameSystemDDF::PlayParticleFX::m_DDFDescriptor->m_NameHash, (uintptr_t)go_outside, (uintptr_t)dmGameSystemDDF::PlayParticleFX::m_DDFDescriptor, 0, 0, 0);

    ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
    ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));
    ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
    ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));

    dmRender::RenderListBegin(m_RenderContext);
    dmGameObject::Render(m_Collection);
    dmRender::RenderListEnd(m_RenderContext);

    dmRender::HRenderContext render_context_ptr = (dmRender::HRenderContext)m_RenderContext;
    void* particlefx_world = dmGameObject::GetWorld(m_Collection, dmGameObject::GetComponentTypeIndex(m_Collection, dmHashString64("particlefxc")));
    ASSERT_NE((void*)0, particlefx_world);

    uint32_t particle_dispatch = UINT32_MAX;
    for (uint32_t i = 0; i < dmRender::TestGetRenderListDispatchCount(render_context_ptr); ++i)
    {
        if (dmRender::TestGetRenderListDispatch(render_context_ptr, i).m_UserData == particlefx_world)
        {
            particle_dispatch = i;
            break;
        }
    }
    ASSERT_NE(UINT32_MAX, particle_dispatch);

    dmRender::FrustumOptions frustum_options;
    frustum_options.m_Matrix = Matrix4::orthographic(-100.0f, 100.0f, -100.0f, 100.0f, -1.0f, 1.0f);
    frustum_options.m_NumPlanes = dmRender::FRUSTUM_PLANES_SIDES;
    dmRender::DrawRenderList(m_RenderContext, 0x0, 0x0, &frustum_options, dmRender::SORT_BACK_TO_FRONT);

    uint32_t inside_count = 0;
    uint32_t outside_count = 0;
    for (uint32_t i = 0; i < dmRender::TestGetRenderListCount(render_context_ptr); ++i)
    {
        const dmRender::RenderListEntry& entry = dmRender::TestGetRenderListEntry(render_context_ptr, i);
        if (entry.m_Dispatch != particle_dispatch)
            continue;

        const bool inside_frustum = dmMath::Abs(entry.m_WorldPosition.getX()) < 500.0f;
        if (inside_frustum)
        {
            ASSERT_EQ(dmRender::VISIBILITY_FULL, entry.m_Visibility);
            inside_count++;
        }
        else
        {
            ASSERT_EQ(dmRender::VISIBILITY_NONE, entry.m_Visibility);
            outside_count++;
        }
    }

    ASSERT_GT(inside_count, 0u);
    ASSERT_GT(outside_count, 0u);

    ASSERT_TRUE(dmGameObject::Final(m_Collection));
}

TEST_F(WindowTest, MouseLock)
{
    WindowCreateParams window_params;
    WindowCreateParamsInitialize(&window_params);
    window_params.m_GraphicsApi            = WINDOW_GRAPHICS_API_NULL;

    dmHID::NewContextParams hid_params = {};
    dmHID::HContext hid_context = dmHID::NewContext(hid_params);
    dmHID::Init(hid_context);

    HWindow window = dmPlatform::NewWindow();
    dmPlatform::OpenWindow(window, window_params);
    dmHID::SetWindow(hid_context, window);

    dmGameSystem::ScriptLibContext scriptlibcontext;
    scriptlibcontext.m_Factory         = m_Factory;
    scriptlibcontext.m_Register        = m_Register;
    scriptlibcontext.m_LuaState        = dmScript::GetLuaState(m_ScriptContext);
    scriptlibcontext.m_HidContext      = hid_context;
    scriptlibcontext.m_GraphicsContext = m_GraphicsContext;
    scriptlibcontext.m_ScriptContext   = m_ScriptContext;

    dmGameSystem::InitializeScriptLibs(scriptlibcontext);

    ASSERT_TRUE(dmGameObject::Init(m_Collection));

    // Spawn the game object with the script we want to call
    dmGameObject::HInstance go = Spawn(m_Factory, m_Collection, "/window/mouse_lock.goc", dmHashString64("/mouse_lock"), 0, Point3(0, 0, 0), Quat(0, 0, 0, 1), Vector3(1, 1, 1));
    ASSERT_NE(0, go);

    ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
    ASSERT_FALSE(dmGameObject::Update(m_Collection, &m_UpdateContext));

    // cleanup
    ASSERT_TRUE(dmGameObject::Final(m_Collection));
    ASSERT_TRUE(dmGameObject::Init(m_Collection));
    ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));
    ASSERT_TRUE(dmGameObject::Final(m_Collection));

    dmGameSystem::FinalizeScriptLibs(scriptlibcontext);

    dmHID::Final(hid_context);
    dmHID::DeleteContext(hid_context);
    dmPlatform::DeleteWindow(window);
}

// Lua sees an applied resize even before the engine delivers a resize event.
TEST(ScriptWindowTest, SizeBeforeResizeEvent)
{
    WindowCreateParams params;
    WindowCreateParamsInitialize(&params);
    params.m_GraphicsApi = WINDOW_GRAPHICS_API_NULL;
    params.m_Width = 640;
    params.m_Height = 480;
    dmGameSystem::ScriptLibContext context;
    context.m_LuaState = luaL_newstate();
    luaL_openlibs(context.m_LuaState);
    context.m_Window = WindowNew();
    ASSERT_EQ(WINDOW_RESULT_OK, WindowOpen(context.m_Window, &params));
    dmGameSystem::ScriptWindowRegister(context);
    dmGameSystem::ScriptWindowOnWindowCreated(params.m_Width, params.m_Height);

    EXPECT_TRUE(RunString(context.m_LuaState,
                          "window.set_size(481, 311)\n"
                          "local w, h = window.get_size()\n"
                          "assert(w == 481 and h == 311)\n"));

    dmGameSystem::ScriptWindowFinalize(context);
    WindowClose(context.m_Window);
    WindowDelete(context.m_Window);
    lua_close(context.m_LuaState);
}

// Verifies the Lua API returns fresh, empty arrays on the null backend, with no synthetic safe-area regions.
TEST(ScriptWindowTest, ReservedAreas)
{
    dmGameSystem::ScriptLibContext scriptlibcontext;
    scriptlibcontext.m_LuaState = luaL_newstate();
    luaL_openlibs(scriptlibcontext.m_LuaState);
    scriptlibcontext.m_Window = WindowNew();
    dmGameSystem::ScriptWindowRegister(scriptlibcontext);

    EXPECT_TRUE(RunString(scriptlibcontext.m_LuaState,
        "local areas = window.get_reserved_areas()\n"
        "assert(type(areas) == 'table' and next(areas) == nil)\n"
        "areas[1] = { x = 1, y = 2, width = 3, height = 4 }\n"
        "local next_areas = window.get_reserved_areas()\n"
        "assert(areas ~= next_areas and next(next_areas) == nil)\n"));

    dmGameSystem::ScriptWindowFinalize(scriptlibcontext);
    WindowDelete(scriptlibcontext.m_Window);
    lua_close(scriptlibcontext.m_LuaState);
}

// Verifies that window.get_display_density() and window.get_display_density_scale() are registered,
// that the density is always a positive value and that the scale honours both the default 160 dpi
// reference and a caller supplied one. Guards against a backend regressing to an unknown density of
// 0, which would make the scale arithmetic unusable, and against the reference argument being
// ignored.
TEST_F(WindowTest, DisplayDensity)
{
    WindowCreateParams window_params;
    WindowCreateParamsInitialize(&window_params);
    window_params.m_GraphicsApi            = WINDOW_GRAPHICS_API_NULL;

    dmHID::NewContextParams hid_params = {};
    dmHID::HContext hid_context = dmHID::NewContext(hid_params);
    dmHID::Init(hid_context);

    HWindow window = dmPlatform::NewWindow();
    dmPlatform::OpenWindow(window, window_params);
    dmHID::SetWindow(hid_context, window);

    dmGameSystem::ScriptLibContext scriptlibcontext;
    scriptlibcontext.m_Factory         = m_Factory;
    scriptlibcontext.m_Register        = m_Register;
    scriptlibcontext.m_LuaState        = dmScript::GetLuaState(m_ScriptContext);
    scriptlibcontext.m_HidContext      = hid_context;
    scriptlibcontext.m_GraphicsContext = m_GraphicsContext;
    scriptlibcontext.m_ScriptContext   = m_ScriptContext;

    dmGameSystem::InitializeScriptLibs(scriptlibcontext);

    ASSERT_TRUE(dmGameObject::Init(m_Collection));

    // Spawn the game object with the script we want to call
    dmGameObject::HInstance go = Spawn(m_Factory, m_Collection, "/window/display_density.goc", dmHashString64("/display_density"), 0, Point3(0, 0, 0), Quat(0, 0, 0, 1), Vector3(1, 1, 1));
    ASSERT_NE(0, go);

    // The script asserts the density value domain and that a caller supplied reference density
    // normalises the returned scale as documented.
    ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));

    ASSERT_TRUE(dmGameObject::Final(m_Collection));

    dmGameSystem::FinalizeScriptLibs(scriptlibcontext);

    dmHID::Final(hid_context);
    dmHID::DeleteContext(hid_context);
    dmPlatform::DeleteWindow(window);
}

TEST_F(WindowTest, Events)
{
    dmGameSystem::ScriptLibContext scriptlibcontext;
    scriptlibcontext.m_Factory         = m_Factory;
    scriptlibcontext.m_Register        = m_Register;
    scriptlibcontext.m_LuaState        = dmScript::GetLuaState(m_ScriptContext);
    scriptlibcontext.m_GraphicsContext = m_GraphicsContext;
    scriptlibcontext.m_ScriptContext   = m_ScriptContext;

    dmGameSystem::InitializeScriptLibs(scriptlibcontext);

    ASSERT_TRUE(dmGameObject::Init(m_Collection));

    // Spawn the game object with the script we want to call
    dmGameObject::HInstance go = Spawn(m_Factory, m_Collection, "/window/window_events.goc", dmHashString64("/window_events"), 0, Point3(0, 0, 0), Quat(0, 0, 0, 1), Vector3(1, 1, 1));
    ASSERT_NE(0, go);

    ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
    ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));

    dmGameObject::AcquireInputFocus(m_Collection, go);
    dmGameObject::InputAction input_action;
    input_action.m_ActionId = dmHashString64("test_action");

    // Set test state 1
    input_action.m_Value = 1.0f;
    dmGameObject::DispatchInput(m_Collection, &input_action, 1);

    dmGameSystem::OnWindowFocus(false);

    ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
    ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));

    // Set test state 2
    input_action.m_Value = 2.0f;
    dmGameObject::DispatchInput(m_Collection, &input_action, 1);

    dmGameSystem::OnWindowFocus(true);

    ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
    ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));

    // Set test state 3
    input_action.m_Value = 3.0f;
    dmGameObject::DispatchInput(m_Collection, &input_action, 1);

    dmGameSystem::OnWindowResized(123, 456);

    ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
    ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));

    // Set test state 4
    input_action.m_Value = 4.0f;
    dmGameObject::DispatchInput(m_Collection, &input_action, 1);

    dmGameSystem::OnWindowFocus(false);

    ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
    ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));

    // Set final test state, check that all tests passed
    input_action.m_Value = 0.0f;
    dmGameObject::DispatchInput(m_Collection, &input_action, 1);

    ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
    ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));

    // cleanup
    ASSERT_TRUE(dmGameObject::Final(m_Collection));
    ASSERT_TRUE(dmGameObject::Init(m_Collection));
    ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
    ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));
    ASSERT_TRUE(dmGameObject::Final(m_Collection));

    dmGameSystem::FinalizeScriptLibs(scriptlibcontext);
}

// Verifies that a non-function window.set_listener argument is rejected without destroying the
// current callback, that nil clears the listener, and that a function replaces it.
// Guards against the use-after-free regression caused by destroying the callback before validation.
TEST_F(WindowTest, InvalidSetListenerKeepsExistingCallback)
{
    dmGameSystem::ScriptLibContext scriptlibcontext;
    scriptlibcontext.m_Factory         = m_Factory;
    scriptlibcontext.m_Register        = m_Register;
    scriptlibcontext.m_LuaState        = dmScript::GetLuaState(m_ScriptContext);
    scriptlibcontext.m_GraphicsContext = m_GraphicsContext;
    scriptlibcontext.m_ScriptContext   = m_ScriptContext;

    dmGameSystem::InitializeScriptLibs(scriptlibcontext);

    ASSERT_TRUE(dmGameObject::Init(m_Collection));

    dmGameObject::HInstance go = Spawn(m_Factory, m_Collection, "/window/window_invalid_listener.goc", dmHashString64("/window_invalid_listener"), 0, Point3(0, 0, 0), Quat(0, 0, 0, 1), Vector3(1, 1, 1));
    ASSERT_NE(0, go);

    ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
    ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));

    dmGameObject::AcquireInputFocus(m_Collection, go);

    dmGameObject::InputAction input_action;
    input_action.m_ActionId = dmHashString64("test_action");

    dmGameSystem::OnWindowResized(321, 234);

    input_action.m_Value = 1.0f;
    dmGameObject::DispatchInput(m_Collection, &input_action, 1);

    ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
    ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));

    dmGameSystem::OnWindowResized(321, 234);

    input_action.m_Value = 2.0f;
    dmGameObject::DispatchInput(m_Collection, &input_action, 1);

    ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
    ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));

    dmGameSystem::OnWindowResized(321, 234);

    input_action.m_Value = 0.0f;
    dmGameObject::DispatchInput(m_Collection, &input_action, 1);

    ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
    ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));

    ASSERT_TRUE(dmGameObject::Final(m_Collection));
    ASSERT_TRUE(dmGameObject::Init(m_Collection));
    ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
    ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));
    ASSERT_TRUE(dmGameObject::Final(m_Collection));

    dmGameSystem::FinalizeScriptLibs(scriptlibcontext);
}

/* Factory dynamic and static loading */

class FactoryBindingsTest : public ScriptBaseTest
{
    public:
    FactoryBindingsTest()
    {
        SetContentFolder("factory");
    }

};

// Factory bindings preserve Lua errors and allow the completion callback to start a second load.
TEST_F(FactoryBindingsTest, ErrorsAndLoadCallbacks)
{
    ASSERT_TRUE(dmGameObject::Init(m_Collection));
    ASSERT_NE((dmGameObject::HInstance)0, Spawn(m_Factory, m_Collection, "/factory/valid_factory.goc", dmHashString64("/target")));
    dmGameObject::HInstance cancel = Spawn(m_Factory, m_Collection, "/factory/valid_factory.goc", dmHashString64("/cancel"));
    ASSERT_NE((dmGameObject::HInstance)0, cancel);
    ASSERT_NE((dmGameObject::HInstance)0, Spawn(m_Factory, m_Collection, "/factory/factory_bindings_test.goc", dmHashString64("/caller")));

    dmGameObject::Delete(m_Collection, cancel, false);
    ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));
    WaitForTestsDone(10000, false, 0);
}

// Accessing self outside the protected callback must not trigger strict global reads or writes.
TEST_F(FactoryBindingsTest, LoadCallbackBypassesGlobalMetatable)
{
    lua_State* L = dmScript::GetLuaState(m_ScriptContext);
    ASSERT_TRUE(RunString(L, "loaded = false\n"
                          "function test_callback()\n"
                          "    local caller = msg.url()\n"
                          "    factory.load('#factory', function(self, url, success)\n"
                          "        loaded = success and msg.url() == caller\n"
                          "    end)\n"
                          "end"));
    dmGameObject::HInstance caller = dmGameObject::New(m_Collection, "/factory/test_comp.goc");
    ASSERT_NE((dmGameObject::HInstance)0, caller);
    ASSERT_EQ(dmGameObject::RESULT_OK, dmGameObject::SetIdentifier(m_Collection, caller, dmHashString64("/caller")));
    ASSERT_TRUE(dmGameObject::Init(m_Collection));

    // Update only the factory so the script's regular update does not set self.
    void* world = dmGameObject::GetWorld(m_Collection, dmGameObject::GetComponentTypeIndex(m_Collection, dmHashString64("factoryc")));
    dmGameObject::ComponentsUpdateParams params = { m_Collection, &m_UpdateContext, world, 0 };
    dmGameObject::ComponentsUpdateResult result = {};
    ASSERT_TRUE(RunString(L, "accessed = false\n"
                          "local function unexpected() accessed = true end\n"
                          "setmetatable(_G, { __index = unexpected, __newindex = unexpected })"));
    EXPECT_EQ(dmGameObject::UPDATE_RESULT_OK, dmGameSystem::CompFactoryUpdate(params, result));
    ASSERT_TRUE(RunString(L, "setmetatable(_G, nil)\n"
                          "assert(not accessed)\n"
                          "assert(loaded)"));
    dmScript::GetInstanceRaw(L);
    EXPECT_TRUE(lua_isnil(L, -1));
    lua_pop(L, 1);
}

// Deleting the caller before completion skips its callback and releases its Lua references.
TEST_F(FactoryBindingsTest, CallerDeletedBeforeLoadCompletes)
{
    ASSERT_TRUE(dmGameObject::Init(m_Collection));
    ASSERT_NE((dmGameObject::HInstance)0, Spawn(m_Factory, m_Collection, "/factory/valid_factory.goc", dmHashString64("/target")));
    lua_State* L = dmScript::GetLuaState(m_ScriptContext);
    ASSERT_TRUE(RunString(L, "function test_callback()\n"
                          "    local target = msg.url('/target#factory')\n"
                          "    local function complete() called = target end\n"
                          "    pending = setmetatable({complete}, {__mode = 'v'})\n"
                          "    factory.load(target, complete)\n"
                          "end"));
    dmGameObject::HInstance caller = Spawn(m_Factory, m_Collection, "/factory/test_comp.goc", dmHashString64("/caller"));
    ASSERT_NE((dmGameObject::HInstance)0, caller);
    dmGameObject::Delete(m_Collection, caller, false);
    ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));
    ASSERT_TRUE(RunString(L, "collectgarbage() assert(pending[1])"));

    ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
    ASSERT_TRUE(RunString(L, "collectgarbage() assert(pending[1] == nil and not called)"));
}

// A load without a callback must fail before an untracked preloader can be created.
TEST_F(FactoryBindingsTest, LoadRejectsMissingCallback)
{
    ASSERT_TRUE(dmGameObject::Init(m_Collection));
    dmMessage::URL url;
    url.m_Socket = dmGameObject::GetMessageSocket(m_Collection);
    url.m_Path = dmHashString64("/go");
    url.m_Fragment = dmHashString64("factory");
    ASSERT_NE((dmGameObject::HInstance)0, Spawn(m_Factory, m_Collection, "/factory/dynamic_factory_test.goc", url.m_Path));
    dmGameSystem::HFactoryWorld world;
    dmGameSystem::HFactoryComponent component;
    ASSERT_EQ(dmGameObject::COMPONENT_LOOKUP_OK, dmGameSystem::CompFactoryResolve(m_Collection, url, &world, &component, 0));
    ASSERT_EQ(dmGameSystem::COMP_FACTORY_STATUS_UNLOADED, dmGameSystem::CompFactoryGetStatus(world, component));

    dmGameSystem::FactoryLoadRequest request = {};
    EXPECT_EQ(dmGameSystem::COMP_FACTORY_RESULT_LOAD_ERROR, dmGameSystem::CompFactoryLoad(world, component, request));
    EXPECT_EQ(dmGameSystem::COMP_FACTORY_STATUS_UNLOADED, dmGameSystem::CompFactoryGetStatus(world, component));
}

struct FactoryLoadOnCancel
{
    dmGameSystem::HFactoryWorld     m_World;
    dmGameSystem::HFactoryComponent m_Component;
    uint32_t                        m_CallbackCount;
};

static void LoadFactoryOnCancel(void* user_data, dmGameSystem::CompFactoryResult result)
{
    FactoryLoadOnCancel* state = (FactoryLoadOnCancel*)user_data;
    ++state->m_CallbackCount;
    EXPECT_EQ(dmGameSystem::COMP_FACTORY_RESULT_LOAD_CANCELLED, result);
    if (result == dmGameSystem::COMP_FACTORY_RESULT_LOAD_CANCELLED)
    {
        dmGameSystem::FactoryLoadRequest retry = { LoadFactoryOnCancel, state };
        EXPECT_NE(dmGameSystem::COMP_FACTORY_RESULT_OK, dmGameSystem::CompFactoryLoad(state->m_World, state->m_Component, retry));
    }
}

// Cancellation uses the original callback data even if the caller reuses the request.
// A load requested from the callback must never run on the next factory in that slot.
TEST_F(FactoryBindingsTest, LoadDuringCancellation)
{
    ASSERT_TRUE(dmGameObject::Init(m_Collection));
    dmMessage::URL url;
    url.m_Socket = dmGameObject::GetMessageSocket(m_Collection);
    url.m_Path = dmHashString64("/target");
    url.m_Fragment = dmHashString64("factory");
    const char* path = "/factory/valid_factory.goc";
    dmGameObject::HInstance first = Spawn(m_Factory, m_Collection, path, url.m_Path);
    ASSERT_NE((dmGameObject::HInstance)0, first);

    FactoryLoadOnCancel state = {};
    dmGameSystem::FactoryLoadRequest request = { LoadFactoryOnCancel, &state };
    ASSERT_EQ(dmGameObject::COMPONENT_LOOKUP_OK, dmGameSystem::CompFactoryResolve(m_Collection, url, &state.m_World, &state.m_Component, 0));
    ASSERT_EQ(dmGameSystem::COMP_FACTORY_RESULT_OK, dmGameSystem::CompFactoryLoad(state.m_World, state.m_Component, request));
    FactoryLoadOnCancel other = state;
    request.m_UserData = &other;
    dmGameObject::Delete(m_Collection, first, false);
    ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));
    EXPECT_EQ(1u, state.m_CallbackCount);
    EXPECT_EQ(0u, other.m_CallbackCount);

    ASSERT_NE((dmGameObject::HInstance)0, Spawn(m_Factory, m_Collection, path, url.m_Path));
    dmGameSystem::HFactoryWorld world;
    dmGameSystem::HFactoryComponent replacement;
    ASSERT_EQ(dmGameObject::COMPONENT_LOOKUP_OK, dmGameSystem::CompFactoryResolve(m_Collection, url, &world, &replacement, 0));
    ASSERT_EQ(state.m_Component, replacement);
    EXPECT_EQ(dmGameSystem::COMP_FACTORY_STATUS_LOADED, dmGameSystem::CompFactoryGetStatus(world, replacement));
    ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
    EXPECT_EQ(1u, state.m_CallbackCount);
}

TEST_F(FactoryBindingsTest, FailedSpawnsLeaveRoomForRetry)
{
    const uint32_t capacity = 2;
    dmGameObject::HCollection collection = dmGameObject::NewCollection("factory_retry", m_Factory, m_Register, capacity, 0);
    ASSERT_TRUE(dmGameObject::Init(collection));
    dmMessage::URL url;
    url.m_Socket = dmGameObject::GetMessageSocket(collection);
    url.m_Path = dmHashString64("/go");
    url.m_Fragment = dmHashString64("factory");
    ASSERT_NE((dmGameObject::HInstance)0, Spawn(m_Factory, collection, "/factory/dynamic_factory_test.goc", url.m_Path));
    dmGameSystem::HFactoryWorld world;
    dmGameSystem::HFactoryComponent component;
    ASSERT_EQ(dmGameObject::COMPONENT_LOOKUP_OK, dmGameSystem::CompFactoryResolve(collection, url, &world, &component, 0));

    dmGameObject::HInstance spawned;
    const dmhash_t id = dmHashString64("/child");
    const Point3 position(0.0f);
    const Quat rotation = Quat::identity();
    const Vector3 scale(1.0f);
    // Either failure would exhaust the collection if each attempt kept its index.
    for (uint32_t i = 0; i < capacity; ++i)
    {
        ASSERT_EQ(dmGameSystem::COMP_FACTORY_RESULT_OK, dmGameSystem::CompFactorySetPrototype(world, component, "/factory/missing.goc"));
        EXPECT_EQ(dmGameObject::RESULT_RESOURCE_ERROR, dmGameSystem::CompFactorySpawn(world, component, collection, id, position, rotation, scale, 0, &spawned));
        ASSERT_EQ(dmGameSystem::COMP_FACTORY_RESULT_OK, dmGameSystem::CompFactorySetPrototype(world, component, "/factory/empty.goc"));
        EXPECT_EQ(dmGameObject::RESULT_IDENTIFIER_IN_USE, dmGameSystem::CompFactorySpawn(world, component, collection, url.m_Path, position, rotation, scale, 0, &spawned));
    }

    EXPECT_EQ(dmGameObject::RESULT_OK, dmGameSystem::CompFactorySpawn(world, component, collection, id, position, rotation, scale, 0, &spawned));
    EXPECT_NE((dmGameObject::HInstance)0, dmGameObject::GetInstanceFromIdentifier(collection, id));
    dmGameObject::DeleteCollection(collection);
}

TEST_P(FactoryTest, Test)
{
    const char* resource_path[] = {
            "/factory/factory_resource.goc",
            "/factory/sprite_valid.spritec",
            "/factory/tile_valid.t.texturesetc",
            "/factory/sprite_sprite.materialc",
    };
    const char* dyn_prototype_empty_resource_path[] = {
            "/factory/empty.goc",
    };
    const char* dyn_prototype_sprite_resource_path[] = {
            "/factory/dynamic_prototype_sprite.goc",
            "/factory/sprite_valid.spritec",
            "/factory/tile_valid.t.texturesetc",
            "/factory/sprite_sprite.materialc",
    };
    const char** dyn_prototype_resource_path = 0;
    uint32_t num_dyn_prototype_resources = 0;
    bool custom_prototype_has_subresources = false;
    dmHashEnableReverseHash(true);
    lua_State* L = dmScript::GetLuaState(m_ScriptContext);

    dmGameSystem::ScriptLibContext scriptlibcontext;
    scriptlibcontext.m_Factory         = m_Factory;
    scriptlibcontext.m_Register        = m_Register;
    scriptlibcontext.m_LuaState        = L;
    scriptlibcontext.m_GraphicsContext = m_GraphicsContext;
    scriptlibcontext.m_ScriptContext   = m_ScriptContext;

    dmGameSystem::InitializeScriptLibs(scriptlibcontext);
    const FactoryTestParams& param = GetParam();

    if (param.m_PrototypePath)
    {
        char buffer[256];
        dmSnPrintf(buffer, sizeof(buffer), "prototype_path = '%s'", param.m_PrototypePath);
        RunString(L, buffer);

        if (strcmp(param.m_PrototypePath, "/factory/empty.goc") == 0)
        {
            dyn_prototype_resource_path = dyn_prototype_empty_resource_path;
            num_dyn_prototype_resources = DM_ARRAY_SIZE(dyn_prototype_empty_resource_path);
        }
        else if (strcmp(param.m_PrototypePath, "/factory/dynamic_prototype_sprite.goc") == 0)
        {
            dyn_prototype_resource_path = dyn_prototype_sprite_resource_path;
            num_dyn_prototype_resources = DM_ARRAY_SIZE(dyn_prototype_sprite_resource_path);
            custom_prototype_has_subresources = true;
        }
        else
        {
            ASSERT_TRUE(false);
        }
    }

    // Conditional preload. This is essentially testing async loading vs sync loading of parent collection
    // This only affects non-dynamic factories.
    dmResource::HPreloader go_pr = 0;
    if(param.m_IsPreloaded)
    {
        go_pr = dmResource::NewPreloader(m_Factory, param.m_GOPath);
        dmResource::Result r;
        uint64_t stop_time = dmTime::GetMonotonicTime() + 30*10e6;
        while (dmTime::GetMonotonicTime() < stop_time)
        {
            r = dmResource::UpdatePreloader(go_pr, 0, 0, 16*1000);
            if (r != dmResource::RESULT_PENDING)
                break;
            dmTime::Sleep(16*1000);
        }
        ASSERT_EQ(dmResource::RESULT_OK, r);
    }

    // Spawn the game object with the script we want to call
    ASSERT_TRUE(dmGameObject::Init(m_Collection));
    dmhash_t go_hash = dmHashString64("/go");
    dmGameObject::HInstance go = Spawn(m_Factory, m_Collection, param.m_GOPath, go_hash, 0, Point3(0, 0, 0), Quat(0, 0, 0, 1), Vector3(1, 1, 1));
    ASSERT_NE(0, go);
    go = dmGameObject::GetInstanceFromIdentifier(m_Collection, go_hash);
    ASSERT_NE(0, go);
    if(go_pr)
    {
        dmResource::DeletePreloader(go_pr);
    }

    if(param.m_IsDynamic)
    {
        // validate that resources from dynamic factory is not loaded at this point. They will start loading from the script when updated below
        ASSERT_EQ(0, dmResource::GetRefCount(m_Factory, dmHashString64(resource_path[0])));
        ASSERT_EQ(0, dmResource::GetRefCount(m_Factory, dmHashString64(resource_path[1])));
        ASSERT_EQ(0, dmResource::GetRefCount(m_Factory, dmHashString64(resource_path[2])));
        ASSERT_EQ(0, dmResource::GetRefCount(m_Factory, dmHashString64(resource_path[3])));

        // --- step 1 ---
        // update until instances are created through test script (factory.load and create)
        // 1) load factory resource using factory.load
        // 2) create 2 instances (two factory.create calls)
        // Do this twice in order to ensure load/unload can be called multiple times, with and without deleting created objects
        for(uint32_t i = 0; i < 2; ++i)
        {
            for(;;)
            {
                lua_getglobal(L, "global_created");
                bool ready = !lua_isnil(L, -1);
                lua_pop(L, 1);
                if(ready)
                {
                    lua_getglobal(L, "first_instance");
                    dmhash_t first_instance = dmScript::CheckHash(L, -1);
                    lua_pop(L, 1);
                    lua_getglobal(L, "second_instance");
                    dmhash_t second_instance = dmScript::CheckHash(L, -1);
                    lua_pop(L, 1);
                    dmhash_t last_object_id = i == 0 ? second_instance : first_instance; // stacked index list in dynamic spawning
                    if (dmGameObject::GetInstanceFromIdentifier(m_Collection, last_object_id) != 0x0)
                        break;
                }
                ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
                ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));
                dmGameObject::PostUpdate(m_Register);
            }
            ASSERT_EQ(3, dmResource::GetRefCount(m_Factory, dmHashString64(resource_path[0])));
            ASSERT_EQ(1, dmResource::GetRefCount(m_Factory, dmHashString64(resource_path[1])));
            ASSERT_EQ(1, dmResource::GetRefCount(m_Factory, dmHashString64(resource_path[2])));
            ASSERT_EQ(1, dmResource::GetRefCount(m_Factory, dmHashString64(resource_path[3])));

            // --- step 2 ---
            // call factory.unload, derefencing factory reference.
            // first iteration will delete gameobjects created with factories, second will keep
            ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
            ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));
            dmGameObject::PostUpdate(m_Register);
            ASSERT_EQ(i*2, dmResource::GetRefCount(m_Factory, dmHashString64(resource_path[0])));
            ASSERT_EQ(i*1, dmResource::GetRefCount(m_Factory, dmHashString64(resource_path[1])));
            ASSERT_EQ(i*1, dmResource::GetRefCount(m_Factory, dmHashString64(resource_path[2])));
            ASSERT_EQ(i*1, dmResource::GetRefCount(m_Factory, dmHashString64(resource_path[3])));
        }

        // --- step 3 ---
        // call factory.unload again, which is ok by design (no operation)
        ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
        ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));
        dmGameObject::PostUpdate(m_Register);
        ASSERT_EQ(2, dmResource::GetRefCount(m_Factory, dmHashString64(resource_path[0])));
        ASSERT_EQ(1, dmResource::GetRefCount(m_Factory, dmHashString64(resource_path[1])));
        ASSERT_EQ(1, dmResource::GetRefCount(m_Factory, dmHashString64(resource_path[2])));
        ASSERT_EQ(1, dmResource::GetRefCount(m_Factory, dmHashString64(resource_path[3])));

        // --- step 4 ---
        // delete resources created by factory.create calls. All resource should be released
        ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
        ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));
        dmGameObject::PostUpdate(m_Register);
        ASSERT_EQ(0, dmResource::GetRefCount(m_Factory, dmHashString64(resource_path[0])));
        ASSERT_EQ(0, dmResource::GetRefCount(m_Factory, dmHashString64(resource_path[1])));
        ASSERT_EQ(0, dmResource::GetRefCount(m_Factory, dmHashString64(resource_path[2])));
        ASSERT_EQ(0, dmResource::GetRefCount(m_Factory, dmHashString64(resource_path[3])));

        // --- step 5 ---
        // recreate resources without factory.load having been called (sync load on demand)
        ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
        ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));
        dmGameObject::PostUpdate(m_Register);
        ASSERT_EQ(3, dmResource::GetRefCount(m_Factory, dmHashString64(resource_path[0])));
        ASSERT_EQ(1, dmResource::GetRefCount(m_Factory, dmHashString64(resource_path[1])));
        ASSERT_EQ(1, dmResource::GetRefCount(m_Factory, dmHashString64(resource_path[2])));
        ASSERT_EQ(1, dmResource::GetRefCount(m_Factory, dmHashString64(resource_path[3])));

        if (param.m_PrototypePath)
        {
            // --- step 6 ---
            // unload the factory after the sync create so only the live instances keep the default prototype
            ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
            ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));
            dmGameObject::PostUpdate(m_Register);
            ASSERT_EQ(2, dmResource::GetRefCount(m_Factory, dmHashString64(resource_path[0])));
            ASSERT_EQ(1, dmResource::GetRefCount(m_Factory, dmHashString64(resource_path[1])));
            ASSERT_EQ(1, dmResource::GetRefCount(m_Factory, dmHashString64(resource_path[2])));
            ASSERT_EQ(1, dmResource::GetRefCount(m_Factory, dmHashString64(resource_path[3])));

            // --- step 7 ---
            // delete the instances created in the previous step so the new prototype starts from zero refs
            ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
            ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));
            dmGameObject::PostUpdate(m_Register);
            ASSERT_EQ(0, dmResource::GetRefCount(m_Factory, dmHashString64(resource_path[0])));
            ASSERT_EQ(0, dmResource::GetRefCount(m_Factory, dmHashString64(resource_path[1])));
            ASSERT_EQ(0, dmResource::GetRefCount(m_Factory, dmHashString64(resource_path[2])));
            ASSERT_EQ(0, dmResource::GetRefCount(m_Factory, dmHashString64(resource_path[3])));

            for (uint32_t i = 0; i < num_dyn_prototype_resources; ++i)
            {
                ASSERT_EQ(0, dmResource::GetRefCount(m_Factory, dmHashString64(dyn_prototype_resource_path[i])));
            }

            // --- step 8 ---
            // set and load a custom prototype, then create two instances
            for(;;)
            {
                lua_getglobal(L, "global_created");
                bool ready = !lua_isnil(L, -1);
                lua_pop(L, 1);
                if(ready)
                {
                    lua_getglobal(L, "second_instance");
                    dmhash_t second_instance = dmScript::CheckHash(L, -1);
                    lua_pop(L, 1);
                    if (dmGameObject::GetInstanceFromIdentifier(m_Collection, second_instance) != 0x0)
                        break;
                }
                ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
                ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));
                dmGameObject::PostUpdate(m_Register);
            }

            ASSERT_EQ(3, dmResource::GetRefCount(m_Factory, dmHashString64(dyn_prototype_resource_path[0])));
            if (custom_prototype_has_subresources)
            {
                ASSERT_EQ(1, dmResource::GetRefCount(m_Factory, dmHashString64(dyn_prototype_resource_path[1])));
                ASSERT_EQ(1, dmResource::GetRefCount(m_Factory, dmHashString64(dyn_prototype_resource_path[2])));
                ASSERT_EQ(1, dmResource::GetRefCount(m_Factory, dmHashString64(dyn_prototype_resource_path[3])));
            }

            // --- step 9 ---
            // unload and reset the prototype; only the created instances should keep the resource alive
            ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
            ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));
            dmGameObject::PostUpdate(m_Register);
            ASSERT_EQ(2, dmResource::GetRefCount(m_Factory, dmHashString64(dyn_prototype_resource_path[0])));
            if (custom_prototype_has_subresources)
            {
                ASSERT_EQ(1, dmResource::GetRefCount(m_Factory, dmHashString64(dyn_prototype_resource_path[1])));
                ASSERT_EQ(1, dmResource::GetRefCount(m_Factory, dmHashString64(dyn_prototype_resource_path[2])));
                ASSERT_EQ(1, dmResource::GetRefCount(m_Factory, dmHashString64(dyn_prototype_resource_path[3])));
            }

            // --- step 10 ---
            // delete the created instances and release the custom prototype resource
            ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
            ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));
            dmGameObject::PostUpdate(m_Register);
            for (uint32_t i = 0; i < num_dyn_prototype_resources; ++i)
            {
                ASSERT_EQ(0, dmResource::GetRefCount(m_Factory, dmHashString64(dyn_prototype_resource_path[i])));
            }
        }

        // delete the root go and update so deferred deletes will be executed.
        dmGameObject::Delete(m_Collection, go, true);
        dmGameObject::Final(m_Collection);
        ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
        ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));
        dmGameObject::PostUpdate(m_Register);
        ASSERT_EQ(0, dmResource::GetRefCount(m_Factory, dmHashString64(resource_path[0])));
        ASSERT_EQ(0, dmResource::GetRefCount(m_Factory, dmHashString64(resource_path[1])));
        ASSERT_EQ(0, dmResource::GetRefCount(m_Factory, dmHashString64(resource_path[2])));
        ASSERT_EQ(0, dmResource::GetRefCount(m_Factory, dmHashString64(resource_path[3])));
    }
    else
    {
        // validate that resources from factory is loaded with the parent collection.
        ASSERT_EQ(1, dmResource::GetRefCount(m_Factory, dmHashString64(resource_path[0])));
        ASSERT_EQ(1, dmResource::GetRefCount(m_Factory, dmHashString64(resource_path[1])));
        ASSERT_EQ(1, dmResource::GetRefCount(m_Factory, dmHashString64(resource_path[2])));
        ASSERT_EQ(1, dmResource::GetRefCount(m_Factory, dmHashString64(resource_path[3])));

        // --- step 1 ---
        // call update which will create two instances (two collectionfactory.create)
        // We also call factory.load to ensure this does nothing except always invoke the loadcomplete callback (by design)
        ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
        ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));
        dmGameObject::PostUpdate(m_Register);

        // verify two instances created + one reference from factory prototype
        ASSERT_EQ(3, dmResource::GetRefCount(m_Factory, dmHashString64(resource_path[0])));
        ASSERT_EQ(1, dmResource::GetRefCount(m_Factory, dmHashString64(resource_path[1])));
        ASSERT_EQ(1, dmResource::GetRefCount(m_Factory, dmHashString64(resource_path[2])));
        ASSERT_EQ(1, dmResource::GetRefCount(m_Factory, dmHashString64(resource_path[3])));

        // --- step 2 ---
        // call factory.unload which is a no-operation for non-dynamic factories
        ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
        ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));
        dmGameObject::PostUpdate(m_Register);
        ASSERT_EQ(3, dmResource::GetRefCount(m_Factory, dmHashString64(resource_path[0])));
        ASSERT_EQ(1, dmResource::GetRefCount(m_Factory, dmHashString64(resource_path[1])));
        ASSERT_EQ(1, dmResource::GetRefCount(m_Factory, dmHashString64(resource_path[2])));
        ASSERT_EQ(1, dmResource::GetRefCount(m_Factory, dmHashString64(resource_path[3])));

        if (param.m_PrototypePath)
        {
            // --- step 3 ---
            // delete the current instances before switching to a custom prototype
            ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
            ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));
            dmGameObject::PostUpdate(m_Register);
            ASSERT_EQ(1, dmResource::GetRefCount(m_Factory, dmHashString64(resource_path[0])));
            ASSERT_EQ(1, dmResource::GetRefCount(m_Factory, dmHashString64(resource_path[1])));
            ASSERT_EQ(1, dmResource::GetRefCount(m_Factory, dmHashString64(resource_path[2])));
            ASSERT_EQ(1, dmResource::GetRefCount(m_Factory, dmHashString64(resource_path[3])));

            ASSERT_EQ(0, dmResource::GetRefCount(m_Factory, dmHashString64(dyn_prototype_resource_path[0])));
            if (custom_prototype_has_subresources)
            {
                ASSERT_EQ(1, dmResource::GetRefCount(m_Factory, dmHashString64(dyn_prototype_resource_path[1])));
                ASSERT_EQ(1, dmResource::GetRefCount(m_Factory, dmHashString64(dyn_prototype_resource_path[2])));
                ASSERT_EQ(1, dmResource::GetRefCount(m_Factory, dmHashString64(dyn_prototype_resource_path[3])));
            }
            else
            {
                for (uint32_t i = 1; i < num_dyn_prototype_resources; ++i)
                {
                    ASSERT_EQ(0, dmResource::GetRefCount(m_Factory, dmHashString64(dyn_prototype_resource_path[i])));
                }
            }

            // --- step 4 ---
            // set and load a custom prototype, then create two instances
            for (;;)
            {
                lua_getglobal(L, "global_created");
                bool ready = !lua_isnil(L, -1);
                lua_pop(L, 1);
                if (ready)
                {
                    lua_getglobal(L, "second_instance");
                    dmhash_t second_instance = dmScript::CheckHash(L, -1);
                    lua_pop(L, 1);
                    if (dmGameObject::GetInstanceFromIdentifier(m_Collection, second_instance) != 0x0)
                        break;
                }
                ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
                ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));
                dmGameObject::PostUpdate(m_Register);
            }
            ASSERT_EQ(3, dmResource::GetRefCount(m_Factory, dmHashString64(dyn_prototype_resource_path[0])));
            if (custom_prototype_has_subresources)
            {
                ASSERT_EQ(2, dmResource::GetRefCount(m_Factory, dmHashString64(dyn_prototype_resource_path[1])));
                ASSERT_EQ(1, dmResource::GetRefCount(m_Factory, dmHashString64(dyn_prototype_resource_path[2])));
                ASSERT_EQ(1, dmResource::GetRefCount(m_Factory, dmHashString64(dyn_prototype_resource_path[3])));
            }

            // --- step 5 ---
            // unload and reset the prototype; only the created instances should keep the resource alive
            ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
            ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));
            dmGameObject::PostUpdate(m_Register);
            ASSERT_EQ(2, dmResource::GetRefCount(m_Factory, dmHashString64(dyn_prototype_resource_path[0])));
            if (custom_prototype_has_subresources)
            {
                ASSERT_EQ(2, dmResource::GetRefCount(m_Factory, dmHashString64(dyn_prototype_resource_path[1])));
                ASSERT_EQ(1, dmResource::GetRefCount(m_Factory, dmHashString64(dyn_prototype_resource_path[2])));
                ASSERT_EQ(1, dmResource::GetRefCount(m_Factory, dmHashString64(dyn_prototype_resource_path[3])));
            }

            // --- step 6 ---
            // delete the created instances and release the custom prototype resource
            ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
            ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));
            dmGameObject::PostUpdate(m_Register);
            ASSERT_EQ(0, dmResource::GetRefCount(m_Factory, dmHashString64(dyn_prototype_resource_path[0])));
            if (custom_prototype_has_subresources)
            {
                ASSERT_EQ(1, dmResource::GetRefCount(m_Factory, dmHashString64(dyn_prototype_resource_path[1])));
                ASSERT_EQ(1, dmResource::GetRefCount(m_Factory, dmHashString64(dyn_prototype_resource_path[2])));
                ASSERT_EQ(1, dmResource::GetRefCount(m_Factory, dmHashString64(dyn_prototype_resource_path[3])));
            }
            else
            {
                for (uint32_t i = 1; i < num_dyn_prototype_resources; ++i)
                {
                    ASSERT_EQ(0, dmResource::GetRefCount(m_Factory, dmHashString64(dyn_prototype_resource_path[i])));
                }
            }
        }

        // Delete the root go and update so deferred deletes will be executed.
        dmGameObject::Delete(m_Collection, go, true);
        ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
        ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));
        dmGameObject::PostUpdate(m_Register);
        ASSERT_EQ(0, dmResource::GetRefCount(m_Factory, dmHashString64(resource_path[0])));
        ASSERT_EQ(0, dmResource::GetRefCount(m_Factory, dmHashString64(resource_path[1])));
        ASSERT_EQ(0, dmResource::GetRefCount(m_Factory, dmHashString64(resource_path[2])));
        ASSERT_EQ(0, dmResource::GetRefCount(m_Factory, dmHashString64(resource_path[3])));
    }

    dmGameSystem::FinalizeScriptLibs(scriptlibcontext);
}

TEST_P(FactoryTest, IdHashTest)
{
    dmHashEnableReverseHash(true);
    lua_State* L = dmScript::GetLuaState(m_ScriptContext);

    dmGameSystem::ScriptLibContext scriptlibcontext;
    scriptlibcontext.m_Factory         = m_Factory;
    scriptlibcontext.m_Register        = m_Register;
    scriptlibcontext.m_LuaState        = L;
    scriptlibcontext.m_GraphicsContext = m_GraphicsContext;
    scriptlibcontext.m_ScriptContext   = m_ScriptContext;

    dmGameSystem::InitializeScriptLibs(scriptlibcontext);

    // Spawn the game object with the script we want to call
    ASSERT_TRUE(dmGameObject::Init(m_Collection));
    dmhash_t go_hash = dmHashString64("/go");
    dmGameObject::HInstance go = Spawn(m_Factory, m_Collection, "/factory/factory_hash_test.goc", go_hash, 0, Point3(0, 0, 0), Quat(0, 0, 0, 1), Vector3(1, 1, 1));
    ASSERT_NE(0, go);
    go = dmGameObject::GetInstanceFromIdentifier(m_Collection, go_hash);
    ASSERT_NE(0, go);

    ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
    ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));
    dmGameObject::PostUpdate(m_Register);

    dmGameObject::Delete(m_Collection, go, true);
    ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
    ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));
    dmGameObject::PostUpdate(m_Register);

    dmGameSystem::FinalizeScriptLibs(scriptlibcontext);
}

TEST_P(FactoryTest, Create)
{
    lua_State* L = dmScript::GetLuaState(m_ScriptContext);

    dmGameSystem::ScriptLibContext scriptlibcontext;
    scriptlibcontext.m_Factory         = m_Factory;
    scriptlibcontext.m_Register        = m_Register;
    scriptlibcontext.m_LuaState        = L;
    scriptlibcontext.m_GraphicsContext = m_GraphicsContext;
    scriptlibcontext.m_ScriptContext   = m_ScriptContext;

    dmGameSystem::InitializeScriptLibs(scriptlibcontext);

    lua_pushnumber(L, m_projectOptions.m_MaxInstances);
    lua_setglobal(L, "max_instances");

    // Spawn the game object with the script we want to call
    ASSERT_TRUE(dmGameObject::Init(m_Collection));
    dmhash_t go_hash = dmHashString64("/go");
    dmGameObject::HInstance go = Spawn(m_Factory, m_Collection, "/factory/factory_create_test.goc", go_hash, 0, Point3(0, 0, 0), Quat(0, 0, 0, 1), Vector3(1, 1, 1));
    ASSERT_NE(0, go);

    ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
    ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));
    dmGameObject::PostUpdate(m_Register);

    dmGameObject::Delete(m_Collection, go, true);
    ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
    ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));
    dmGameObject::PostUpdate(m_Register);

    dmGameSystem::FinalizeScriptLibs(scriptlibcontext);
}

TEST_P(FactoryRecursivePrototypeTest, RecursivePrototype)
{
    lua_State* L = dmScript::GetLuaState(m_ScriptContext);

    dmGameSystem::ScriptLibContext scriptlibcontext;
    scriptlibcontext.m_Factory         = m_Factory;
    scriptlibcontext.m_Register        = m_Register;
    scriptlibcontext.m_LuaState        = L;
    scriptlibcontext.m_GraphicsContext = m_GraphicsContext;
    scriptlibcontext.m_ScriptContext   = m_ScriptContext;

    dmGameSystem::InitializeScriptLibs(scriptlibcontext);
    const FactoryTestParams& param = GetParam();

    char buffer[256];
    dmSnPrintf(buffer, sizeof(buffer), "recursive_prototype_path = '%s'", param.m_GOPath);
    RunString(L, buffer);

    dmResource::HPreloader go_pr = 0;
    if(param.m_IsPreloaded)
    {
        go_pr = dmResource::NewPreloader(m_Factory, param.m_GOPath);
        dmResource::Result r;
        uint64_t stop_time = dmTime::GetMonotonicTime() + 30*10e6;
        while (dmTime::GetMonotonicTime() < stop_time)
        {
            r = dmResource::UpdatePreloader(go_pr, 0, 0, 16*1000);
            if (r != dmResource::RESULT_PENDING)
                break;
            dmTime::Sleep(16*1000);
        }
        ASSERT_EQ(dmResource::RESULT_OK, r);
    }

    ASSERT_TRUE(dmGameObject::Init(m_Collection));
    dmhash_t go_hash = dmHashString64("/go");
    dmGameObject::HInstance go = Spawn(m_Factory, m_Collection, param.m_GOPath, go_hash, 0, Point3(0, 0, 0), Quat(0, 0, 0, 1), Vector3(1, 1, 1));
    ASSERT_NE(0, go);
    go = dmGameObject::GetInstanceFromIdentifier(m_Collection, go_hash);
    ASSERT_NE(0, go);

    if(go_pr)
    {
        dmResource::DeletePreloader(go_pr);
    }

    dmhash_t recursive_instance = 0;
    for(;;)
    {
        lua_getglobal(L, "global_recursive_created");
        bool ready = !lua_isnil(L, -1);
        lua_pop(L, 1);
        if(ready)
        {
            lua_getglobal(L, "recursive_instance");
            recursive_instance = dmScript::CheckHash(L, -1);
            lua_pop(L, 1);
            if (dmGameObject::GetInstanceFromIdentifier(m_Collection, recursive_instance) != 0x0)
                break;
        }
        ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
        ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));
        dmGameObject::PostUpdate(m_Register);
    }

    ASSERT_NE((dmhash_t)0, recursive_instance);

    ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
    ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));
    dmGameObject::PostUpdate(m_Register);

    ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
    ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));
    dmGameObject::PostUpdate(m_Register);

    ASSERT_EQ((dmGameObject::HInstance)0x0, dmGameObject::GetInstanceFromIdentifier(m_Collection, recursive_instance));

    dmGameObject::Delete(m_Collection, go, true);
    ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
    ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));
    dmGameObject::PostUpdate(m_Register);

    dmGameSystem::FinalizeScriptLibs(scriptlibcontext);
}

TEST_P(FactoryRecursivePrototypeTest, RecursivePrototypeCppCleanup)
{
    lua_State* L = dmScript::GetLuaState(m_ScriptContext);

    dmGameSystem::ScriptLibContext scriptlibcontext;
    scriptlibcontext.m_Factory         = m_Factory;
    scriptlibcontext.m_Register        = m_Register;
    scriptlibcontext.m_LuaState        = L;
    scriptlibcontext.m_GraphicsContext = m_GraphicsContext;
    scriptlibcontext.m_ScriptContext   = m_ScriptContext;

    dmGameSystem::InitializeScriptLibs(scriptlibcontext);
    const FactoryTestParams& param = GetParam();

    char buffer[256];
    dmSnPrintf(buffer, sizeof(buffer), "recursive_prototype_path = '%s'", param.m_GOPath);
    RunString(L, buffer);
    RunString(L, "recursive_cleanup_in_script = false");

    dmResource::HPreloader go_pr = 0;
    if(param.m_IsPreloaded)
    {
        go_pr = dmResource::NewPreloader(m_Factory, param.m_GOPath);
        dmResource::Result r;
        uint64_t stop_time = dmTime::GetMonotonicTime() + 30*10e6;
        while (dmTime::GetMonotonicTime() < stop_time)
        {
            r = dmResource::UpdatePreloader(go_pr, 0, 0, 16*1000);
            if (r != dmResource::RESULT_PENDING)
                break;
            dmTime::Sleep(16*1000);
        }
        ASSERT_EQ(dmResource::RESULT_OK, r);
    }

    ASSERT_TRUE(dmGameObject::Init(m_Collection));
    dmhash_t go_hash = dmHashString64("/go");
    dmGameObject::HInstance go = Spawn(m_Factory, m_Collection, param.m_GOPath, go_hash, 0, Point3(0, 0, 0), Quat(0, 0, 0, 1), Vector3(1, 1, 1));
    ASSERT_NE(0, go);
    go = dmGameObject::GetInstanceFromIdentifier(m_Collection, go_hash);
    ASSERT_NE(0, go);

    if(go_pr)
    {
        dmResource::DeletePreloader(go_pr);
    }

    dmhash_t recursive_instance = 0;
    for(;;)
    {
        lua_getglobal(L, "global_recursive_created");
        bool ready = !lua_isnil(L, -1);
        lua_pop(L, 1);
        if(ready)
        {
            lua_getglobal(L, "recursive_instance");
            recursive_instance = dmScript::CheckHash(L, -1);
            lua_pop(L, 1);
            if (dmGameObject::GetInstanceFromIdentifier(m_Collection, recursive_instance) != 0x0)
                break;
        }
        ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
        ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));
        dmGameObject::PostUpdate(m_Register);
    }

    ASSERT_NE((dmhash_t)0, recursive_instance);

    ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
    ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));
    dmGameObject::PostUpdate(m_Register);

    dmGameObject::Delete(m_Collection, go, true);
    ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
    ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));
    dmGameObject::PostUpdate(m_Register);

    ASSERT_EQ((dmGameObject::HInstance)0x0, dmGameObject::GetInstanceFromIdentifier(m_Collection, go_hash));
    ASSERT_NE((dmGameObject::HInstance)0x0, dmGameObject::GetInstanceFromIdentifier(m_Collection, recursive_instance));

    dmGameSystem::FinalizeScriptLibs(scriptlibcontext);
}

/* Collection factory dynamic and static loading */

static bool WaitForCollectionFactoryLoad(lua_State* L, dmGameObject::HCollection collection, dmGameObject::UpdateContext* update_context)
{
    // The test can run thousands of updates before the resource worker gets scheduled.
    const uint32_t timeout_seconds = 5;
    const uint64_t deadline = dmTime::GetMonotonicTime() + timeout_seconds * 1000000;
    bool tests_done = false;
    while (!tests_done)
    {
        if (dmTime::GetMonotonicTime() >= deadline)
        {
            dmLogError("Timed out after %u seconds waiting for the collection factory load callback.", timeout_seconds);
            break;
        }

        if (!dmGameObject::Update(collection, update_context) || !dmGameObject::PostUpdate(collection))
        {
            dmLogError("Failed to update the collection while waiting for the factory to load.");
            break;
        }

        lua_getglobal(L, "tests_done");
        tests_done = lua_toboolean(L, -1);
        lua_pop(L, 1);
    }

    // A fatal assertion skips TearDown and leaves the resource socket registered.
    EXPECT_TRUE(tests_done);
    return tests_done;
}

TEST_P(CollectionFactoryTest, Test)
{
    const char* resource_path[] = {
            "/collection_factory/collectionfactory_test.collectionc", // prototype resource (loaded in collection factory resource)
            "/collection_factory/collectionfactory_resource.goc", // two instances referenced in factory collection protoype
            "/collection_factory/sprite_valid.spritec", // single instance (subresource of go's)
            "/collection_factory/tile_valid.t.texturesetc", // single instance (subresource of sprite)
            "/collection_factory/sprite_sprite.materialc", // single instance (subresource of sprite)
    };
    uint32_t num_resources = DM_ARRAY_SIZE(resource_path);

    const char* dyn_prototype_resource_path[] = {
            "/collection_factory/dynamic_prototype.goc",
            "/collection_factory/dynamic_prototype.scriptc", // referenced by the goc
    };
    uint32_t num_dyn_prototype_resources = DM_ARRAY_SIZE(dyn_prototype_resource_path);

    dmHashEnableReverseHash(true);

    dmGameSystem::ScriptLibContext scriptlibcontext;
    scriptlibcontext.m_Factory         = m_Factory;
    scriptlibcontext.m_Register        = m_Register;
    scriptlibcontext.m_LuaState        = dmScript::GetLuaState(m_ScriptContext);
    scriptlibcontext.m_GraphicsContext = m_GraphicsContext;
    scriptlibcontext.m_ScriptContext   = m_ScriptContext;

    dmGameSystem::InitializeScriptLibs(scriptlibcontext);
    const CollectionFactoryTestParams& param = GetParam();

    if (param.m_PrototypePath)
    {
        lua_State* L = dmScript::GetLuaState(m_ScriptContext);
        char buffer[256];
        dmSnPrintf(buffer, sizeof(buffer), "prototype_path = '%s'", param.m_PrototypePath);
        RunString(L, buffer);
    }

    // Conditional preload. This is essentially testing async loading vs sync loading of parent collection
    // This only affects non-dynamic collection factories.
    dmResource::HPreloader go_pr = 0;
    if(param.m_IsPreloaded)
    {
        go_pr = dmResource::NewPreloader(m_Factory, param.m_GOPath);
        dmResource::Result r;
        uint64_t stop_time = dmTime::GetMonotonicTime() + 30*10e6;
        while (dmTime::GetMonotonicTime() < stop_time)
        {
            r = dmResource::UpdatePreloader(go_pr, 0, 0, 16*1000);
            if (r != dmResource::RESULT_PENDING)
                break;
            dmTime::Sleep(16*1000);
        }
        ASSERT_EQ(dmResource::RESULT_OK, r);
    }

    // Spawn the game object with the script we want to call
    ASSERT_TRUE(dmGameObject::Init(m_Collection));
    dmhash_t go_hash = dmHashString64("/go");
    dmGameObject::HInstance go = Spawn(m_Factory, m_Collection, param.m_GOPath, go_hash, 0, Point3(0, 0, 0), Quat(0, 0, 0, 1), Vector3(1, 1, 1));
    ASSERT_NE(0, go);
    go = dmGameObject::GetInstanceFromIdentifier(m_Collection, go_hash);
    ASSERT_NE(0, go);
    if(go_pr)
    {
        dmResource::DeletePreloader(go_pr);
    }

    if(param.m_IsDynamic)
    {
        // validate that resources from dynamic collection factory is not loaded at this point. They will start loading from the script when updated below
        for (uint32_t i = 0; i < num_resources; ++i) {
            ASSERT_EQ(0, dmResource::GetRefCount(m_Factory, dmHashString64(resource_path[i])));
        }

        // Do this twice in order to ensure load/unload can be called multiple times, with and without deleting created objects
        for(uint32_t i = 0; i < 2; ++i)
        {
            // state: load
            // update until instances are created through test script (collectionfactory.load and create)
            // 1) load factory resource using collectionfactory.load
            // 2) create 4 instances (two collectionfactory.create calls with a collection prototype that containes 2 references to gameobjects)
            if (!WaitForCollectionFactoryLoad(scriptlibcontext.m_LuaState, m_Collection, &m_UpdateContext))
            {
                dmGameSystem::FinalizeScriptLibs(scriptlibcontext);
                return;
            }

            ASSERT_EQ(0, dmResource::GetRefCount(m_Factory, dmHashString64(resource_path[0])));
            ASSERT_EQ(6, dmResource::GetRefCount(m_Factory, dmHashString64(resource_path[1])));
            ASSERT_EQ(1, dmResource::GetRefCount(m_Factory, dmHashString64(resource_path[2])));
            ASSERT_EQ(1, dmResource::GetRefCount(m_Factory, dmHashString64(resource_path[3])));
            ASSERT_EQ(1, dmResource::GetRefCount(m_Factory, dmHashString64(resource_path[4])));

            // state: delete
            // first iteration will delete gameobjects created with factories, second will keep
            if (i == 0)
            {
                ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
                ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));
                dmGameObject::PostUpdate(m_Register);
            }

            // state: unload
            // call collectionfactory.unload, dereferencing 2 factory references.
            ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
            ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));
            dmGameObject::PostUpdate(m_Register);
            ASSERT_EQ(i*0, dmResource::GetRefCount(m_Factory, dmHashString64(resource_path[0])));
            ASSERT_EQ(i*4, dmResource::GetRefCount(m_Factory, dmHashString64(resource_path[1])));
            ASSERT_EQ(i*1, dmResource::GetRefCount(m_Factory, dmHashString64(resource_path[2])));
            ASSERT_EQ(i*1, dmResource::GetRefCount(m_Factory, dmHashString64(resource_path[3])));
            ASSERT_EQ(i*1, dmResource::GetRefCount(m_Factory, dmHashString64(resource_path[4])));
        }

        // state: unload
        // call collectionfactory.unload again, which is ok by design (no operation)
        ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
        ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));
        dmGameObject::PostUpdate(m_Register);
        ASSERT_EQ(0, dmResource::GetRefCount(m_Factory, dmHashString64(resource_path[0])));
        ASSERT_EQ(4, dmResource::GetRefCount(m_Factory, dmHashString64(resource_path[1])));
        ASSERT_EQ(1, dmResource::GetRefCount(m_Factory, dmHashString64(resource_path[2])));
        ASSERT_EQ(1, dmResource::GetRefCount(m_Factory, dmHashString64(resource_path[3])));
        ASSERT_EQ(1, dmResource::GetRefCount(m_Factory, dmHashString64(resource_path[4])));

        // state: delete
        // delete resources created by collectionfactory.create calls. All resource should be released
        ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
        ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));
        dmGameObject::PostUpdate(m_Register);
        for (uint32_t i = 0; i < num_resources; ++i) {
            ASSERT_EQ(0, dmResource::GetRefCount(m_Factory, dmHashString64(resource_path[i])));
        }

        // state: create
        // recreate resources without collectionfactoy.load having been called (sync load on demand)
        ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
        ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));
        dmGameObject::PostUpdate(m_Register);
        ASSERT_EQ(0, dmResource::GetRefCount(m_Factory, dmHashString64(resource_path[0])));
        ASSERT_EQ(4, dmResource::GetRefCount(m_Factory, dmHashString64(resource_path[1])));
        ASSERT_EQ(1, dmResource::GetRefCount(m_Factory, dmHashString64(resource_path[2])));
        ASSERT_EQ(1, dmResource::GetRefCount(m_Factory, dmHashString64(resource_path[3])));
        ASSERT_EQ(1, dmResource::GetRefCount(m_Factory, dmHashString64(resource_path[4])));

        // state: delete
        // recreate resources without collectionfactoy.load having been called (sync load on demand)
        ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
        ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));
        dmGameObject::PostUpdate(m_Register);

        // Verify that we can unload the resources after the game objects have been deleted
        for (uint32_t i = 0; i < num_resources; ++i) {
            ASSERT_EQ(0, dmResource::GetRefCount(m_Factory, dmHashString64(resource_path[i])));
        }

        if (param.m_PrototypePath)
        {
            // verify that the dynamic prototype resource hasn't been loaded yet
            for (uint32_t i = 0; i < num_dyn_prototype_resources; ++i) {
                ASSERT_EQ(0, dmResource::GetRefCount(m_Factory, dmHashString64(dyn_prototype_resource_path[i])));
            }

            // --- state: load prototype ---
            // the default prototype is unloaded, and we've queued the new prototype to load
            if (!WaitForCollectionFactoryLoad(scriptlibcontext.m_LuaState, m_Collection, &m_UpdateContext))
            {
                dmGameSystem::FinalizeScriptLibs(scriptlibcontext);
                return;
            }

            // The factory holds the prototype resource
            ASSERT_EQ(3, dmResource::GetRefCount(m_Factory, dmHashString64(dyn_prototype_resource_path[0])));
            ASSERT_EQ(1, dmResource::GetRefCount(m_Factory, dmHashString64(dyn_prototype_resource_path[1])));

            // --- state: unload prototype ---
            // the custom prototype is unloaded
            ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
            ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));
            dmGameObject::PostUpdate(m_Register);

            // Only the game objects hold the resources now
            ASSERT_EQ(2, dmResource::GetRefCount(m_Factory, dmHashString64(dyn_prototype_resource_path[0])));
            ASSERT_EQ(1, dmResource::GetRefCount(m_Factory, dmHashString64(dyn_prototype_resource_path[1])));

            // --- state: delete game objects ---
            // the custom prototype is unloaded
            ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
            ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));
            dmGameObject::PostUpdate(m_Register);

            for (uint32_t i = 0; i < num_dyn_prototype_resources; ++i) {
                ASSERT_EQ(0, dmResource::GetRefCount(m_Factory, dmHashString64(dyn_prototype_resource_path[i])));
            }
        }

        // delete the root go and update so deferred deletes will be executed.
        dmGameObject::Delete(m_Collection, go, true);
        dmGameObject::Final(m_Collection);
        ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
        ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));
        dmGameObject::PostUpdate(m_Register);
        for (uint32_t i = 0; i < num_resources; ++i) {
            ASSERT_EQ(0, dmResource::GetRefCount(m_Factory, dmHashString64(resource_path[i])));
        }
    }
    else
    {
        // validate that resources from collection factory is loaded with the parent collection.
        ASSERT_EQ(0, dmResource::GetRefCount(m_Factory, dmHashString64(resource_path[0])));
        ASSERT_EQ(2, dmResource::GetRefCount(m_Factory, dmHashString64(resource_path[1])));
        ASSERT_EQ(1, dmResource::GetRefCount(m_Factory, dmHashString64(resource_path[2])));
        ASSERT_EQ(1, dmResource::GetRefCount(m_Factory, dmHashString64(resource_path[3])));
        ASSERT_EQ(1, dmResource::GetRefCount(m_Factory, dmHashString64(resource_path[4])));

        // --- state: load ---
        // call update which will create four instances (two collectionfactory.create calls with a collection prototype that containes two references to go)
        // We also call collectionfactory.load to ensure this does nothing except always invoke the loadcomplete callback (by design)
        ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
        ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));
        dmGameObject::PostUpdate(m_Register);

        // verify six instances created + two references from factory collection prototype
        ASSERT_EQ(0, dmResource::GetRefCount(m_Factory, dmHashString64(resource_path[0])));
        ASSERT_EQ(8, dmResource::GetRefCount(m_Factory, dmHashString64(resource_path[1])));
        ASSERT_EQ(1, dmResource::GetRefCount(m_Factory, dmHashString64(resource_path[2])));
        ASSERT_EQ(1, dmResource::GetRefCount(m_Factory, dmHashString64(resource_path[3])));
        ASSERT_EQ(1, dmResource::GetRefCount(m_Factory, dmHashString64(resource_path[4])));

        // --- state: unload ---
        // call collectionfactory.unload which is a no-operation for non-dynamic factories
        ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
        ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));
        dmGameObject::PostUpdate(m_Register);
        ASSERT_EQ(0, dmResource::GetRefCount(m_Factory, dmHashString64(resource_path[0])));
        ASSERT_EQ(8, dmResource::GetRefCount(m_Factory, dmHashString64(resource_path[1])));
        ASSERT_EQ(1, dmResource::GetRefCount(m_Factory, dmHashString64(resource_path[2])));
        ASSERT_EQ(1, dmResource::GetRefCount(m_Factory, dmHashString64(resource_path[3])));
        ASSERT_EQ(1, dmResource::GetRefCount(m_Factory, dmHashString64(resource_path[4])));

        // --- state: delete game objects ---
        ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
        ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));
        dmGameObject::PostUpdate(m_Register);

        ASSERT_EQ(0, dmResource::GetRefCount(m_Factory, dmHashString64(resource_path[0])));
        ASSERT_EQ(2, dmResource::GetRefCount(m_Factory, dmHashString64(resource_path[1])));
        ASSERT_EQ(1, dmResource::GetRefCount(m_Factory, dmHashString64(resource_path[2])));
        ASSERT_EQ(1, dmResource::GetRefCount(m_Factory, dmHashString64(resource_path[3])));
        ASSERT_EQ(1, dmResource::GetRefCount(m_Factory, dmHashString64(resource_path[4])));

        if (param.m_PrototypePath)
        {
            for (uint32_t i = 0; i < num_dyn_prototype_resources; ++i) {
                ASSERT_EQ(0, dmResource::GetRefCount(m_Factory, dmHashString64(dyn_prototype_resource_path[i])));
            }

            // --- state: load prototype ---
            // the default prototype is unloaded, and we've queued the new prototype to load
            // update until instances are created through test script (collectionfactory.load and create)
            if (!WaitForCollectionFactoryLoad(scriptlibcontext.m_LuaState, m_Collection, &m_UpdateContext))
            {
                dmGameSystem::FinalizeScriptLibs(scriptlibcontext);
                return;
            }

            ASSERT_EQ(4, dmResource::GetRefCount(m_Factory, dmHashString64(dyn_prototype_resource_path[0])));
            ASSERT_EQ(1, dmResource::GetRefCount(m_Factory, dmHashString64(dyn_prototype_resource_path[1])));

            // --- state: unload prototype ---
            // the custom prototype is unloaded
            ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
            ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));
            dmGameObject::PostUpdate(m_Register);

            ASSERT_EQ(0, dmResource::GetRefCount(m_Factory, dmHashString64(resource_path[0])));
            ASSERT_EQ(2, dmResource::GetRefCount(m_Factory, dmHashString64(resource_path[1])));
            ASSERT_EQ(1, dmResource::GetRefCount(m_Factory, dmHashString64(resource_path[2])));
            ASSERT_EQ(1, dmResource::GetRefCount(m_Factory, dmHashString64(resource_path[3])));
            ASSERT_EQ(1, dmResource::GetRefCount(m_Factory, dmHashString64(resource_path[4])));

            // --- state: delete game objects ---
            // the custom prototype is unloaded
            ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
            ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));
            dmGameObject::PostUpdate(m_Register);

            for (uint32_t i = 0; i < num_dyn_prototype_resources; ++i) {
                ASSERT_EQ(0, dmResource::GetRefCount(m_Factory, dmHashString64(dyn_prototype_resource_path[i])));
            }
        }

        // Delete the root go and update so deferred deletes will be executed.
        dmGameObject::Delete(m_Collection, go, true);
        ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
        ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));
        dmGameObject::PostUpdate(m_Register);
        for (uint32_t i = 0; i < num_resources; ++i) {
            ASSERT_EQ(0, dmResource::GetRefCount(m_Factory, dmHashString64(resource_path[i])));
        }
    }

    dmGameSystem::FinalizeScriptLibs(scriptlibcontext);
}

TEST_P(CollectionFactoryRecursivePrototypeTest, RecursivePrototype)
{
    lua_State* L = dmScript::GetLuaState(m_ScriptContext);

    dmGameSystem::ScriptLibContext scriptlibcontext;
    scriptlibcontext.m_Factory         = m_Factory;
    scriptlibcontext.m_Register        = m_Register;
    scriptlibcontext.m_LuaState        = L;
    scriptlibcontext.m_GraphicsContext = m_GraphicsContext;
    scriptlibcontext.m_ScriptContext   = m_ScriptContext;

    dmGameSystem::InitializeScriptLibs(scriptlibcontext);
    const CollectionFactoryTestParams& param = GetParam();
    const char* recursive_prototype_path = param.m_IsDynamic
        ? "/collection_factory/recursive_dynamic_collectionfactory_test.collectionc"
        : "/collection_factory/recursive_collectionfactory_test.collectionc";

    char buffer[256];
    dmSnPrintf(buffer, sizeof(buffer), "recursive_prototype_path = '%s'", recursive_prototype_path);
    RunString(L, buffer);

    dmResource::HPreloader go_pr = 0;
    if(param.m_IsPreloaded)
    {
        go_pr = dmResource::NewPreloader(m_Factory, param.m_GOPath);
        dmResource::Result r;
        uint64_t stop_time = dmTime::GetMonotonicTime() + 30*10e6;
        while (dmTime::GetMonotonicTime() < stop_time)
        {
            r = dmResource::UpdatePreloader(go_pr, 0, 0, 16*1000);
            if (r != dmResource::RESULT_PENDING)
                break;
            dmTime::Sleep(16*1000);
        }
        ASSERT_EQ(dmResource::RESULT_OK, r);
    }

    ASSERT_TRUE(dmGameObject::Init(m_Collection));
    dmhash_t go_hash = dmHashString64("/go");
    dmGameObject::HInstance go = Spawn(m_Factory, m_Collection, param.m_GOPath, go_hash, 0, Point3(0, 0, 0), Quat(0, 0, 0, 1), Vector3(1, 1, 1));
    ASSERT_NE(0, go);
    go = dmGameObject::GetInstanceFromIdentifier(m_Collection, go_hash);
    ASSERT_NE(0, go);

    if(go_pr)
    {
        dmResource::DeletePreloader(go_pr);
    }

    dmhash_t recursive_instance = 0;
    for(;;)
    {
        lua_getglobal(L, "global_recursive_created");
        bool ready = !lua_isnil(L, -1);
        lua_pop(L, 1);
        if(ready)
        {
            lua_getglobal(L, "recursive_instance");
            recursive_instance = dmScript::CheckHash(L, -1);
            lua_pop(L, 1);
            if (dmGameObject::GetInstanceFromIdentifier(m_Collection, recursive_instance) != 0x0)
                break;
        }
        ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
        ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));
        dmGameObject::PostUpdate(m_Register);
    }

    ASSERT_NE((dmhash_t)0, recursive_instance);

    ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
    ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));
    dmGameObject::PostUpdate(m_Register);

    ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
    ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));
    dmGameObject::PostUpdate(m_Register);

    ASSERT_EQ((dmGameObject::HInstance)0x0, dmGameObject::GetInstanceFromIdentifier(m_Collection, recursive_instance));

    dmGameObject::Delete(m_Collection, go, true);
    ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
    ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));
    dmGameObject::PostUpdate(m_Register);

    dmGameSystem::FinalizeScriptLibs(scriptlibcontext);
}

TEST_P(CollectionFactoryRecursivePrototypeTest, RecursivePrototypeCppCleanup)
{
    lua_State* L = dmScript::GetLuaState(m_ScriptContext);

    dmGameSystem::ScriptLibContext scriptlibcontext;
    scriptlibcontext.m_Factory         = m_Factory;
    scriptlibcontext.m_Register        = m_Register;
    scriptlibcontext.m_LuaState        = L;
    scriptlibcontext.m_GraphicsContext = m_GraphicsContext;
    scriptlibcontext.m_ScriptContext   = m_ScriptContext;

    dmGameSystem::InitializeScriptLibs(scriptlibcontext);
    const CollectionFactoryTestParams& param = GetParam();
    const char* recursive_prototype_path = param.m_IsDynamic
        ? "/collection_factory/recursive_dynamic_collectionfactory_test.collectionc"
        : "/collection_factory/recursive_collectionfactory_test.collectionc";

    char buffer[256];
    dmSnPrintf(buffer, sizeof(buffer), "recursive_prototype_path = '%s'", recursive_prototype_path);
    RunString(L, buffer);
    RunString(L, "recursive_cleanup_in_script = false");

    dmResource::HPreloader go_pr = 0;
    if(param.m_IsPreloaded)
    {
        go_pr = dmResource::NewPreloader(m_Factory, param.m_GOPath);
        dmResource::Result r;
        uint64_t stop_time = dmTime::GetMonotonicTime() + 30*10e6;
        while (dmTime::GetMonotonicTime() < stop_time)
        {
            r = dmResource::UpdatePreloader(go_pr, 0, 0, 16*1000);
            if (r != dmResource::RESULT_PENDING)
                break;
            dmTime::Sleep(16*1000);
        }
        ASSERT_EQ(dmResource::RESULT_OK, r);
    }

    ASSERT_TRUE(dmGameObject::Init(m_Collection));
    dmhash_t go_hash = dmHashString64("/go");
    dmGameObject::HInstance go = Spawn(m_Factory, m_Collection, param.m_GOPath, go_hash, 0, Point3(0, 0, 0), Quat(0, 0, 0, 1), Vector3(1, 1, 1));
    ASSERT_NE(0, go);
    go = dmGameObject::GetInstanceFromIdentifier(m_Collection, go_hash);
    ASSERT_NE(0, go);

    if(go_pr)
    {
        dmResource::DeletePreloader(go_pr);
    }

    dmhash_t recursive_instance = 0;
    for(;;)
    {
        lua_getglobal(L, "global_recursive_created");
        bool ready = !lua_isnil(L, -1);
        lua_pop(L, 1);
        if(ready)
        {
            lua_getglobal(L, "recursive_instance");
            recursive_instance = dmScript::CheckHash(L, -1);
            lua_pop(L, 1);
            if (dmGameObject::GetInstanceFromIdentifier(m_Collection, recursive_instance) != 0x0)
                break;
        }
        ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
        ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));
        dmGameObject::PostUpdate(m_Register);
    }

    ASSERT_NE((dmhash_t)0, recursive_instance);

    ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
    ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));
    dmGameObject::PostUpdate(m_Register);

    dmGameObject::Delete(m_Collection, go, true);
    ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
    ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));
    dmGameObject::PostUpdate(m_Register);

    ASSERT_EQ((dmGameObject::HInstance)0x0, dmGameObject::GetInstanceFromIdentifier(m_Collection, go_hash));
    ASSERT_NE((dmGameObject::HInstance)0x0, dmGameObject::GetInstanceFromIdentifier(m_Collection, recursive_instance));

    dmGameSystem::FinalizeScriptLibs(scriptlibcontext);
}

/* Draw Count */

TEST_P(DrawCountTest, DrawCount)
{
    const DrawCountParams& p = GetParam();
    const char* go_path = p.m_GOPath;
    const uint64_t expected_draw_count = p.m_ExpectedDrawCount;

    ASSERT_TRUE(dmGameObject::Init(m_Collection));

    // Spawn the game object with the script we want to call
    dmGameObject::HInstance go = Spawn(m_Factory, m_Collection, go_path, dmHashString64("/go"), 0, Point3(0, 0, 0), Quat(0, 0, 0, 1), Vector3(1, 1, 1));
    ASSERT_NE(0, go);

    ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));

    // Make the render list that will be used later.
    dmRender::RenderListBegin(m_RenderContext);
    dmGameObject::Render(m_Collection);

    dmRender::RenderListEnd(m_RenderContext);
    dmRender::DrawRenderList(m_RenderContext, 0x0, 0x0, 0x0, dmRender::SORT_BACK_TO_FRONT);

    ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));

    ASSERT_EQ(expected_draw_count, dmGraphics::GetDrawCount());
    dmGraphics::Flip(m_GraphicsContext);

    ASSERT_TRUE(dmGameObject::Final(m_Collection));
}

// Both script types must receive connection metadata, including when a real binding also requests raw input.
TEST_F(GamepadConnectedTest, TestGamepadConnectedInputEvent)
{
    dmGameSystem::ScriptLibContext scriptlibcontext;
    scriptlibcontext.m_Factory         = m_Factory;
    scriptlibcontext.m_Register        = m_Register;
    scriptlibcontext.m_LuaState        = dmScript::GetLuaState(m_ScriptContext);
    scriptlibcontext.m_GraphicsContext = m_GraphicsContext;
    scriptlibcontext.m_ScriptContext   = m_ScriptContext;

    dmGameSystem::InitializeScriptLibs(scriptlibcontext);

    ASSERT_TRUE(dmGameObject::Init(m_Collection));

    dmGameObject::HInstance go = Spawn(m_Factory, m_Collection, "/input/connected_event_test.goc", dmHashString64("/gamepad_connected"), 0, Point3(0, 0, 0), Quat(0, 0, 0, 1), Vector3(1, 1, 1));
    ASSERT_NE(0, go);

    ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
    ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));

    dmGameObject::AcquireInputFocus(m_Collection, go);

    dmGameObject::InputAction actions[4];
    dmGameObject::InputAction& mapped = actions[0];
    mapped.m_ActionId = dmHashString64("gamepad_connected");
    mapped.m_Source = dmHID::INPUT_SOURCE_GAMEPAD;
    mapped.m_IsGamepad = 1;
    mapped.m_GamepadConnected = 1;
    mapped.m_GamepadGuid.m_Bus = 3;
    mapped.m_GamepadGuid.m_CRC16 = 0xabcd;
    mapped.m_GamepadGuid.m_Vendor = 0x1234;
    mapped.m_GamepadGuid.m_Product = 0x5678;
    mapped.m_GamepadGuid.m_Version = 0x0102;
    mapped.m_Count = dmStrlCpy(mapped.m_Text, "null_device", sizeof(mapped.m_Text));
    mapped.m_HasText = mapped.m_Count > 0;

    dmGameObject::InputAction& unmapped = actions[1];
    unmapped = mapped;
    unmapped.m_ActionId = dmHashString64("gamepad_connected_unknown");
    unmapped.m_GamepadIndex = 1;
    unmapped.m_GamepadUnknown = 1;
    unmapped.m_GamepadGuid.m_Product = 0x5679;

    dmGameObject::InputAction& empty = actions[2];
    empty.m_ActionId = dmHashString64("gamepad_connected_0");
    empty.m_Source = dmHID::INPUT_SOURCE_GAMEPAD;
    empty.m_IsGamepad = 1;
    empty.m_GamepadConnected = 1;

    dmGameObject::InputAction& raw = actions[3];
    raw.m_ActionId = dmHashString64("gamepad_raw");
    raw.m_Source = dmHID::INPUT_SOURCE_GAMEPAD;
    raw.m_IsGamepad = 1;
    raw.m_GamepadIndex = unmapped.m_GamepadIndex;
    raw.m_GamepadUnknown = 1;
    raw.m_HasGamepadPacket = 1;
    raw.m_GamepadPacket.m_Axis[0] = 0.5f;
    const uint32_t last_button = dmHID::MAX_GAMEPAD_BUTTON_COUNT - 1;
    raw.m_GamepadPacket.m_Buttons[last_button / 32] = 1u << (last_button % 32);
    raw.m_GamepadPacket.m_Hat[0] = 2;

    ASSERT_EQ(dmGameObject::UPDATE_RESULT_OK, dmGameObject::DispatchInput(m_Collection, actions, DM_ARRAY_SIZE(actions)));

    dmInputDDF::GamepadTrigger triggers[] = {
        { dmInputDDF::GAMEPAD_CONNECTED, "gamepad_combined" },
        { dmInputDDF::GAMEPAD_RAW, "gamepad_combined" },
    };
    dmInputDDF::InputBinding input_binding = {};
    input_binding.m_GamepadTrigger.m_Data = triggers;
    input_binding.m_GamepadTrigger.m_Count = DM_ARRAY_SIZE(triggers);
    dmInput::HBinding binding = dmInput::NewBinding(m_InputContext);
    dmInput::SetBinding(binding, &input_binding);

    dmHID::HGamepad gamepad = dmHID::GetGamepad(m_HidContext, 0);
    dmHID::SetGamepadConnectivity(m_HidContext, 0, true);
    dmHID::SetGamepadAxis(gamepad, 0, 0.75f);
    dmHID::SetGamepadButton(gamepad, last_button, true);
    dmHID::Update(m_HidContext);
    dmInput::UpdateBinding(binding, m_UpdateContext.m_DT);
    ASSERT_EQ(dmGameObject::UPDATE_RESULT_OK, dmGameObject::DispatchInput(m_Collection, m_InputContext));

    dmHID::SetGamepadAxis(gamepad, 0, -0.5f);
    dmHID::SetGamepadButton(gamepad, last_button, false);
    dmHID::Update(m_HidContext);
    dmInput::UpdateBinding(binding, m_UpdateContext.m_DT);
    ASSERT_EQ(dmGameObject::UPDATE_RESULT_OK, dmGameObject::DispatchInput(m_Collection, m_InputContext));
    dmInput::DeleteBinding(binding);

    ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
    ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));

    lua_State* L = scriptlibcontext.m_LuaState;
    lua_getglobal(L, "gamepad_input_counts");
    ASSERT_TRUE(lua_istable(L, -1));
    const char* components[] = { "script", "gui" };
    for (uint32_t i = 0; i < DM_ARRAY_SIZE(components); ++i)
    {
        dmScript::PushHash(L, dmHashString64(components[i]));
        lua_gettable(L, -2);
        ASSERT_EQ((int)DM_ARRAY_SIZE(actions) + 2, lua_tointeger(L, -1));
        lua_pop(L, 1);
    }

    lua_pop(L, 1);

    // cleanup
    ASSERT_TRUE(dmGameObject::Final(m_Collection));
    ASSERT_TRUE(dmGameObject::Init(m_Collection));
    ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
    ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));
    ASSERT_TRUE(dmGameObject::Final(m_Collection));

    dmGameSystem::FinalizeScriptLibs(scriptlibcontext);
}

TEST_F(CollisionObject2DTest, WakingCollisionObjectTest)
{
    dmHashEnableReverseHash(true);
    lua_State* L = dmScript::GetLuaState(m_ScriptContext);

    dmGameSystem::ScriptLibContext scriptlibcontext;
    scriptlibcontext.m_Factory         = m_Factory;
    scriptlibcontext.m_Register        = m_Register;
    scriptlibcontext.m_LuaState        = L;
    scriptlibcontext.m_GraphicsContext = m_GraphicsContext;
    scriptlibcontext.m_ScriptContext   = m_ScriptContext;
    dmGameSystem::InitializeScriptLibs(scriptlibcontext);

    // a 'base' gameobject works as the base for other dynamic objects to stand on
    const char* path_sleepy_go = "/collision_object/sleepy_base.goc";
    dmhash_t hash_base_go = dmHashString64("/base-go");
    // place the base object so that the upper level of base is at Y = 0
    dmGameObject::HInstance base_go = Spawn(m_Factory, m_Collection, path_sleepy_go, hash_base_go, 0, Point3(50, -10, 0), Quat(0, 0, 0, 1), Vector3(1, 1, 1));
    ASSERT_NE(0, base_go);

    // two dynamic 'body' objects will get spawned and placed apart
    const char* path_body_go = "/collision_object/body.goc";
    dmhash_t hash_body1_go = dmHashString64("/body1-go");
    // place this body standing on the base with its center at (10,10)
    dmGameObject::HInstance body1_go = Spawn(m_Factory, m_Collection, path_body_go, hash_body1_go, 0, Point3(10,10, 0), Quat(0, 0, 0, 1), Vector3(1, 1, 1));
    ASSERT_NE(0, body1_go);
    dmhash_t hash_body2_go = dmHashString64("/body2-go");
    // place this body standing on the base with its center at (50,10)
    dmGameObject::HInstance body2_go = Spawn(m_Factory, m_Collection, path_body_go, hash_body2_go, 0, Point3(50,10, 0), Quat(0, 0, 0, 1), Vector3(1, 1, 1));
    ASSERT_NE(0, body2_go);


    // iterate until the lua env signals the end of the test of error occurs
    bool tests_done = false;
    while (!tests_done)
    {
        ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
        ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));

        ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
        ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));
        // check if tests are done
        lua_getglobal(L, "tests_done");
        tests_done = lua_toboolean(L, -1);
        lua_pop(L, 1);
    }

    ASSERT_TRUE(dmGameObject::Final(m_Collection));
    dmGameSystem::FinalizeScriptLibs(scriptlibcontext);
}

// Test case for collision-object properties
TEST_F(CollisionObject2DTest, PropertiesTest)
{
    dmHashEnableReverseHash(true);
    lua_State* L = dmScript::GetLuaState(m_ScriptContext);

    dmGameSystem::ScriptLibContext scriptlibcontext;
    scriptlibcontext.m_Factory         = m_Factory;
    scriptlibcontext.m_Register        = m_Register;
    scriptlibcontext.m_LuaState        = L;
    scriptlibcontext.m_GraphicsContext = m_GraphicsContext;
    scriptlibcontext.m_ScriptContext   = m_ScriptContext;
    dmGameSystem::InitializeScriptLibs(scriptlibcontext);

    // a 'base' gameobject works as the base for other dynamic objects to stand on
    const char* path_go = "/collision_object/properties.goc";
    dmhash_t hash_go = dmHashString64("/go");
    // place the base object so that the upper level of base is at Y = 0
    dmGameObject::HInstance properties_go = Spawn(m_Factory, m_Collection, path_go, hash_go, 0, Point3(0, 0, 0), Quat(0, 0, 0, 1), Vector3(1, 1, 1));
    ASSERT_NE(0, properties_go);

    // iterate until the lua env signals the end of the test of error occurs
    bool tests_done = false;
    while (!tests_done)
    {
        ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
        ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));

        // check if tests are done
        lua_getglobal(L, "tests_done");
        tests_done = lua_toboolean(L, -1);
        lua_pop(L, 1);
    }

    ASSERT_TRUE(dmGameObject::Final(m_Collection));
    dmGameSystem::FinalizeScriptLibs(scriptlibcontext);
}

TEST_F(Trigger2DTest, EventTriggerFalseTest)
{
    dmHashEnableReverseHash(true);
    lua_State* L = dmScript::GetLuaState(m_ScriptContext);

    dmGameSystem::ScriptLibContext scriptlibcontext;
    scriptlibcontext.m_Factory         = m_Factory;
    scriptlibcontext.m_Register        = m_Register;
    scriptlibcontext.m_LuaState        = L;
    scriptlibcontext.m_GraphicsContext = m_GraphicsContext;
    scriptlibcontext.m_ScriptContext   = m_ScriptContext;
    dmGameSystem::InitializeScriptLibs(scriptlibcontext);

    const char* path_trigger_go = "/collision_object/eventtrigger_false_trigger.goc";
    dmhash_t hash_trigger_go = dmHashString64("/trigger-go");
    // place this body standing on the base with its center at (20,5)
    dmGameObject::HInstance trigger_go = Spawn(m_Factory, m_Collection, path_trigger_go, hash_trigger_go, 0, Point3(30,5, 0), Quat(0, 0, 0, 1), Vector3(1, 1, 1));
    ASSERT_NE(0, trigger_go);

    const char* path_body1_go = "/collision_object/eventtrigger_false_body1.goc";
    dmhash_t hash_body1_go = dmHashString64("/body1-go");
    // place this body standing on the base with its center at (5,5)
    dmGameObject::HInstance body1_go = Spawn(m_Factory, m_Collection, path_body1_go, hash_body1_go, 0, Point3(5,5, 0), Quat(0, 0, 0, 1), Vector3(1, 1, 1));
    ASSERT_NE(0, body1_go);

    // iterate until the lua env signals the end of the test of error occurs
    bool tests_done = false;
    while (!tests_done)
    {
        ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
        ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));
        // check if tests are done
        lua_getglobal(L, "tests_done");
        tests_done = lua_toboolean(L, -1);
        lua_pop(L, 1);
    }

    ASSERT_TRUE(dmGameObject::Final(m_Collection));
    dmGameSystem::FinalizeScriptLibs(scriptlibcontext);
}

TEST_P(GroupAndMask2DTest, GroupAndMaskTest )
{
    const GroupAndMaskParams& params = GetParam();

    dmHashEnableReverseHash(true);
    lua_State* L = dmScript::GetLuaState(m_ScriptContext);

    dmGameSystem::ScriptLibContext scriptlibcontext;
    scriptlibcontext.m_Factory         = m_Factory;
    scriptlibcontext.m_Register        = m_Register;
    scriptlibcontext.m_LuaState        = L;
    scriptlibcontext.m_GraphicsContext = m_GraphicsContext;
    scriptlibcontext.m_ScriptContext   = m_ScriptContext;
    dmGameSystem::InitializeScriptLibs(scriptlibcontext);

/*
    An example actions set:

    "group body1-go#co user\n"
    "addmask body1-go#co enemy\n"
    "removemask body1-go#co default\n"
    "group body2-go#co enemy\n"
    "addmask body2-go#co user\n"
    "removemask body2-go#co default"
    ;
*/

    lua_pushstring(L, params.m_Actions); //actions);
    lua_setglobal(L, "actions");
    lua_pushboolean(L, params.m_CollisionExpected); //true);
    lua_setglobal(L, "collision_expected");

    // Note, body2 should get spawned before body1. body1 contains script code and init() function of that code is run when it's spawned thus missing body2.
    const char* path_body2_go = "/collision_object/groupmask_body2.goc";
    dmhash_t hash_body2_go = dmHashString64("/body2-go");
    // place this body standing on the base with its center at (20,5)
    dmGameObject::HInstance body2_go = Spawn(m_Factory, m_Collection, path_body2_go, hash_body2_go, 0, Point3(30,5, 0), Quat(0, 0, 0, 1), Vector3(1, 1, 1));
    ASSERT_NE(0, body2_go);

    // two dynamic 'body' objects will get spawned and placed apart
    const char* path_body1_go = "/collision_object/groupmask_body1.goc";
    dmhash_t hash_body1_go = dmHashString64("/body1-go");
    // place this body standing on the base with its center at (5,5)
    dmGameObject::HInstance body1_go = Spawn(m_Factory, m_Collection, path_body1_go, hash_body1_go, 0, Point3(5,5, 0), Quat(0, 0, 0, 1), Vector3(1, 1, 1));
    ASSERT_NE(0, body1_go);

    // iterate until the lua env signals the end of the test of error occurs
    bool tests_done = false;
    while (!tests_done)
    {
        ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
        ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));
        // check if tests are done
        lua_getglobal(L, "tests_done");
        tests_done = lua_toboolean(L, -1);
        lua_pop(L, 1);
    }

    ASSERT_TRUE(dmGameObject::Final(m_Collection));

    dmGameSystem::FinalizeScriptLibs(scriptlibcontext);
}

TEST_P(GroupAndMask3DTest, GroupAndMaskTest)
{
    const GroupAndMaskParams& params = GetParam();

    dmHashEnableReverseHash(true);
    lua_State* L = dmScript::GetLuaState(m_ScriptContext);

    dmGameSystem::ScriptLibContext scriptlibcontext;
    scriptlibcontext.m_Factory         = m_Factory;
    scriptlibcontext.m_Register        = m_Register;
    scriptlibcontext.m_LuaState        = L;
    scriptlibcontext.m_GraphicsContext = m_GraphicsContext;
    scriptlibcontext.m_ScriptContext   = m_ScriptContext;
    dmGameSystem::InitializeScriptLibs(scriptlibcontext);

/*
    An example actions set:

    "group body1-go#co user\n"
    "addmask body1-go#co enemy\n"
    "removemask body1-go#co default\n"
    "group body2-go#co enemy\n"
    "addmask body2-go#co user\n"
    "removemask body2-go#co default"
    ;
*/

    lua_pushstring(L, params.m_Actions); //actions);
    lua_setglobal(L, "actions");
    lua_pushboolean(L, params.m_CollisionExpected); //true);
    lua_setglobal(L, "collision_expected");

    // Note, body2 should get spawned before body1. body1 contains script code and init() function of that code is run when it's spawned thus missing body2.
    const char* path_body2_go = "/collision_object/groupmask_body2.goc";
    dmhash_t hash_body2_go = dmHashString64("/body2-go");
    // place this body standing on the base with its center at (20,5)
    dmGameObject::HInstance body2_go = Spawn(m_Factory, m_Collection, path_body2_go, hash_body2_go, 0, Point3(30,5, 0), Quat(0, 0, 0, 1), Vector3(1, 1, 1));
    ASSERT_NE(0, body2_go);

    // two dynamic 'body' objects will get spawned and placed apart
    const char* path_body1_go = "/collision_object/groupmask_body1.goc";
    dmhash_t hash_body1_go = dmHashString64("/body1-go");
    // place this body standing on the base with its center at (5,5)
    dmGameObject::HInstance body1_go = Spawn(m_Factory, m_Collection, path_body1_go, hash_body1_go, 0, Point3(5,5, 0), Quat(0, 0, 0, 1), Vector3(1, 1, 1));
    ASSERT_NE(0, body1_go);

    // iterate until the lua env signals the end of the test of error occurs
    bool tests_done = false;
    while (!tests_done)
    {
        ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
        ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));
        // check if tests are done
        lua_getglobal(L, "tests_done");
        tests_done = lua_toboolean(L, -1);
        lua_pop(L, 1);
    }

    ASSERT_TRUE(dmGameObject::Final(m_Collection));

    dmGameSystem::FinalizeScriptLibs(scriptlibcontext);
}

GroupAndMaskParams groupandmask_params[] = {
    {"", true}, // group1: default, mask1: default,user,enemy group2: default, mask2: default,user,enemy
    {"removemask body1-go#co default", false},
    {"removemask body2-go#co default", false},
    {"group body1-go#co user\nremovemask body1-go#co enemy\naddmask body1-go#co enemy\nremovemask body1-go#co default\nremovemask body1-go#co user\ngroup body2-go#co enemy\nremovemask body2-go#co user\naddmask body2-go#co user\nremovemask body2-go#co default", true},

};
INSTANTIATE_TEST_CASE_P(GroupAndMaskTest, GroupAndMask2DTest, jc_test_values_in(groupandmask_params));
INSTANTIATE_TEST_CASE_P(GroupAndMaskTest, GroupAndMask3DTest, jc_test_values_in(groupandmask_params));

TEST_F(VelocityThreshold2DTest, VelocityThresholdTest)
{
    dmHashEnableReverseHash(true);
    lua_State* L = dmScript::GetLuaState(m_ScriptContext);

    dmGameSystem::ScriptLibContext scriptlibcontext;
    scriptlibcontext.m_Factory         = m_Factory;
    scriptlibcontext.m_Register        = m_Register;
    scriptlibcontext.m_LuaState        = L;
    scriptlibcontext.m_GraphicsContext = m_GraphicsContext;
    scriptlibcontext.m_ScriptContext   = m_ScriptContext;
    dmGameSystem::InitializeScriptLibs(scriptlibcontext);

    // two dynamic 'body' objects will get spawned and placed apart
    const char* path_body_go = "/collision_object/body.goc";
    dmhash_t hash_body1_go = dmHashString64("/body1-go");
    // place this body standing on the base with its center at (5,5)
    dmGameObject::HInstance body1_go = Spawn(m_Factory, m_Collection, path_body_go, hash_body1_go, 0, Point3(5,5, 0), Quat(0, 0, 0, 1), Vector3(1, 1, 1));
    ASSERT_NE(0, body1_go);
    dmhash_t hash_body2_go = dmHashString64("/body2-go");
    // place this body standing on the base with its center at (20,5)
    dmGameObject::HInstance body2_go = Spawn(m_Factory, m_Collection, path_body_go, hash_body2_go, 0, Point3(30,5, 0), Quat(0, 0, 0, 1), Vector3(1, 1, 1));
    ASSERT_NE(0, body2_go);

    // a 'base' gameobject works as the base for other dynamic objects to stand on
    const char* path_sleepy_go = "/collision_object/velocity_threshold_base.goc";
    dmhash_t hash_base_go = dmHashString64("/base-go");
    // place the base object so that the upper level of base is at Y = 0
    dmGameObject::HInstance base_go = Spawn(m_Factory, m_Collection, path_sleepy_go, hash_base_go, 0, Point3(50, -10, 0), Quat(0, 0, 0, 1), Vector3(1, 1, 1));
    ASSERT_NE(0, base_go);

    // iterate until the lua env signals the end of the test of error occurs
    bool tests_done = false;
    while (!tests_done)
    {
        ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
        ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));
        // check if tests are done
        lua_getglobal(L, "tests_done");
        tests_done = lua_toboolean(L, -1);
        lua_pop(L, 1);
    }

    ASSERT_TRUE(dmGameObject::Final(m_Collection));
    dmGameSystem::FinalizeScriptLibs(scriptlibcontext);
}

TEST_F(InlineDispatchTest, DispatchBuffersTest)
{
    dmHashEnableReverseHash(true);

    dmRender::HRenderContext render_context_ptr  = (dmRender::HRenderContext) m_RenderContext;
    dmRender::TestSetMultiBufferingRequired(render_context_ptr, 1);


    void* model_world = dmGameObject::GetWorld(m_Collection, dmGameObject::GetComponentTypeIndex(m_Collection, dmHashString64("modelc")));
    ASSERT_NE((void*) 0, model_world);

    void* particlefx_world = dmGameObject::GetWorld(m_Collection, dmGameObject::GetComponentTypeIndex(m_Collection, dmHashString64("particlefxc")));
    ASSERT_NE((void*) 0, particlefx_world);

    void* tilegrid_world = dmGameObject::GetWorld(m_Collection, dmGameObject::GetComponentTypeIndex(m_Collection, dmHashString64("tilemapc")));
    ASSERT_NE((void*) 0, tilegrid_world);

    ////////////////////////////////////////////////////////////////////////////////////////////
    // Test setup
    // ----------
    // The idea of this test is to make sure that we produce the correct vertex buffers
    // when using a "multi-buffered" render approach, which should be the case for
    // non-opengl graphics adapters.
    //
    // To test this, the test .go file contains a bunch of components that support this feature.
    // We instantiate it and then dispatch a number of draw calls, which should trigger the
    // multi-buffering of the vertex and index buffers (where applicable).
    //
    // Furthermore, each component type is represented twice, with a different material per
    // instance. The two materials have different vertex formats, which we also account for
    // when producing our "expected" data for this test.
    ////////////////////////////////////////////////////////////////////////////////////////////

    ASSERT_TRUE(dmGameObject::Init(m_Collection));
    dmGameObject::HInstance go = Spawn(m_Factory, m_Collection, "/misc/dispatch_buffers_test_dispatch_buffers_test.goc", dmHashString64("/go"), 0, Point3(0, 0, 0), Quat(0, 0, 0, 1), Vector3(1, 1, 1));
    ASSERT_NE(0, go);

    // Play particlefx
    dmMessage::URL receiver;
    receiver.m_Socket   = dmGameObject::GetMessageSocket(m_Collection);
    receiver.m_Path     = dmGameObject::GetIdentifier(go);
    receiver.m_Fragment = 0;
    dmMessage::Post(
            0, &receiver,
            dmGameSystemDDF::PlayParticleFX::m_DDFDescriptor->m_NameHash,
            (uintptr_t) go,
            (uintptr_t) dmGameSystemDDF::PlayParticleFX::m_DDFDescriptor,
            0, 0, 0);

    // Update and sleep to force generation of a particle
    ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
    dmTime::Sleep(16*1000);
    ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));

    // All four passes draw the captured sprites and the unmigrated components.
    const uint8_t num_draws = 4;
    DrawInlineCollection(m_GameSystem, m_Collection, 0, num_draws);

    // Vertex format for /misc/dispatch_buffers_test_vs_format_a.vp:
    // attribute vec4 position;
    // attribute float page_index;
    struct vs_format_a
    {
        float position[3];
        float page_index;
    };

    // Vertex format for /misc/dispatch_buffers_test_vs_format_b.vp:
    // attribute vec4 position;
    // attribute vec3 my_custom_attribute;
    struct vs_format_b
    {
        float position[3];
        float my_custom_attribute[4];
    };

    const uint32_t vertex_stride_a = sizeof(vs_format_a);
    const uint32_t vertex_stride_b = sizeof(vs_format_b);

    #define SET_VTX_A(vtx, x,y,z, pi) \
        vtx.position[0] = x; \
        vtx.position[1] = y; \
        vtx.position[2] = z; \
        vtx.page_index = pi;
    #define SET_VTX_B(vtx, x,y,z, c0,c1,c2,c3) \
        vtx.position[0] = x; \
        vtx.position[1] = y; \
        vtx.position[2] = z; \
        vtx.my_custom_attribute[0] = c0; \
        vtx.my_custom_attribute[1] = c1; \
        vtx.my_custom_attribute[2] = c2; \
        vtx.my_custom_attribute[3] = c3;

    #define ASSERT_VTX_A_EQ(vtx_1, vtx_2) \
        ASSERT_NEAR(vtx_1.position[0], vtx_2.position[0], EPSILON); \
        ASSERT_NEAR(vtx_1.position[1], vtx_2.position[1], EPSILON); \
        ASSERT_NEAR(vtx_1.position[2], vtx_2.position[2], EPSILON); \
        ASSERT_NEAR(vtx_1.page_index, vtx_2.page_index, EPSILON);

    #define ASSERT_VTX_B_EQ(vtx_1, vtx_2) \
        ASSERT_NEAR(vtx_1.position[0], vtx_2.position[0], EPSILON); \
        ASSERT_NEAR(vtx_1.position[1], vtx_2.position[1], EPSILON); \
        ASSERT_NEAR(vtx_1.position[2], vtx_2.position[2], EPSILON); \
        ASSERT_NEAR(vtx_1.my_custom_attribute[0], vtx_2.my_custom_attribute[0], EPSILON); \
        ASSERT_NEAR(vtx_1.my_custom_attribute[1], vtx_2.my_custom_attribute[1], EPSILON); \
        ASSERT_NEAR(vtx_1.my_custom_attribute[2], vtx_2.my_custom_attribute[2], EPSILON); \
        ASSERT_NEAR(vtx_1.my_custom_attribute[3], vtx_2.my_custom_attribute[3], EPSILON);

    ///////////////////////////////////////
    // Sprite
    ///////////////////////////////////////
    {
        dmRender::HBufferedRenderBuffer vx_buffer;
        dmRender::HBufferedRenderBuffer ix_buffer;
        dmGameSystem::GetSpriteRenderBuffers(GetSpriteRenderState(m_RenderContext), &vx_buffer, &ix_buffer);

        ASSERT_EQ(num_draws, dmRender::TestGetBufferedBufferCount(vx_buffer));
        ASSERT_EQ(num_draws, dmRender::TestGetBufferedBufferCount(ix_buffer));

        ASSERT_EQ(dmRender::RENDER_BUFFER_TYPE_VERTEX_BUFFER, dmRender::TestGetBufferedBufferType(vx_buffer));
        ASSERT_EQ(dmRender::RENDER_BUFFER_TYPE_INDEX_BUFFER, dmRender::TestGetBufferedBufferType(ix_buffer));

        const uint32_t vertex_count   = 4;
        const uint32_t vertex_padding = vertex_stride_b - (vertex_stride_a * vertex_count) % vertex_stride_b;
        const uint32_t buffer_size    = (vertex_stride_a + vertex_stride_b) * vertex_count + vertex_padding;
        uint8_t buffer[buffer_size];

        vs_format_a* sprite_a = (vs_format_a*) &buffer[0];
        vs_format_b* sprite_b = (vs_format_b*) &buffer[vertex_stride_a * vertex_count + vertex_padding];

        const float sprite_a_w = 32.0f;
        const float sprite_a_h = 32.0f;
        const float sprite_b_w = 16.0f;
        const float sprite_b_h = 16.0f;

        // Notice: z value is 1.0f here to make the sorting stable
        SET_VTX_A(sprite_a[0], -sprite_a_w / 2.0f, -sprite_a_h / 2.0f, 1.0f, 0.0f);
        SET_VTX_A(sprite_a[1], -sprite_a_w / 2.0f,  sprite_a_h / 2.0f, 1.0f, 0.0f);
        SET_VTX_A(sprite_a[2],  sprite_a_w / 2.0f,  sprite_a_h / 2.0f, 1.0f, 0.0f);
        SET_VTX_A(sprite_a[3],  sprite_a_w / 2.0f, -sprite_a_h / 2.0f, 1.0f, 0.0f);

        SET_VTX_B(sprite_b[0], -sprite_b_w / 2.0f, -sprite_b_h / 2.0f, 0.0f, 4.0f, 3.0f, 2.0f, 1.0f);
        SET_VTX_B(sprite_b[1], -sprite_b_w / 2.0f,  sprite_b_h / 2.0f, 0.0f, 4.0f, 3.0f, 2.0f, 1.0f);
        SET_VTX_B(sprite_b[2],  sprite_b_w / 2.0f,  sprite_b_h / 2.0f, 0.0f, 4.0f, 3.0f, 2.0f, 1.0f);
        SET_VTX_B(sprite_b[3],  sprite_b_w / 2.0f, -sprite_b_h / 2.0f, 0.0f, 4.0f, 3.0f, 2.0f, 1.0f);

        for (int i = 0; i < num_draws; ++i)
        {
            // TODO: Maybe validate index buffer here as well
            dmGraphics::HVertexBuffer vx_buffer_handle = dmRender::TestGetBufferedBuffer(vx_buffer, i);
            dmGraphics::HVertexBuffer gfx_vx_buffer = (dmGraphics::HVertexBuffer) vx_buffer_handle;
            ASSERT_EQ(buffer_size, dmGraphics::GetVertexBufferSize(vx_buffer_handle));

            vs_format_a* written_sprite_a = (vs_format_a*) &dmGraphics::TestGetVertexBufferData(gfx_vx_buffer)[0];
            vs_format_b* written_sprite_b = (vs_format_b*) &dmGraphics::TestGetVertexBufferData(gfx_vx_buffer)[vertex_stride_a * vertex_count + vertex_padding];

            for (int j = 0; j < vertex_count; ++j)
            {
                ASSERT_VTX_A_EQ(sprite_a[j], written_sprite_a[j]);
                ASSERT_VTX_B_EQ(sprite_b[j], written_sprite_b[j]);
            }
        }
    }

    ///////////////////////////////////////
    // Model
    ///////////////////////////////////////
    {
        uint32_t vx_buffers_count;
        dmRender::HBufferedRenderBuffer* vx_buffers;
        dmGameSystem::GetModelWorldRenderBuffers(model_world, &vx_buffers, &vx_buffers_count);
        ASSERT_TRUE(vx_buffers_count > 0);

        dmRender::HBufferedRenderBuffer vx_buffer = vx_buffers[0];
        ASSERT_EQ(num_draws, dmRender::TestGetBufferedBufferCount(vx_buffer));
        ASSERT_EQ(dmRender::RENDER_BUFFER_TYPE_VERTEX_BUFFER, dmRender::TestGetBufferedBufferType(vx_buffer));

        const uint32_t vertex_count        = 6;
        const uint32_t buffer_write_offset = vertex_stride_a * vertex_count;
        ASSERT_TRUE(buffer_write_offset % vertex_stride_b != 0);

        const uint32_t vertex_padding = vertex_stride_b - (vertex_stride_a * vertex_count) % vertex_stride_b;
        const uint32_t buffer_size    = vertex_stride_a * vertex_count + vertex_padding + vertex_stride_b * vertex_count;

        uint8_t buffer[buffer_size];
        vs_format_a* model_a = (vs_format_a*) &buffer[0];
        vs_format_b* model_b = (vs_format_b*) &buffer[vertex_stride_a * vertex_count + vertex_padding];

        // NOTE: The z component here is different between these two components since we want to sort them in a specific order.
        float p0[] = {  1.0,  1.0 };
        float p1[] = { -1.0,  1.0 };
        float p2[] = { -1.0, -1.0 };
        float p3[] = {  1.0, -1.0 };

        SET_VTX_A(model_a[0], p2[0], p2[1], 1.0f, 0.0f);
        SET_VTX_A(model_a[1], p3[0], p3[1], 1.0f, 0.0f);
        SET_VTX_A(model_a[2], p0[0], p0[1], 1.0f, 0.0f);
        SET_VTX_A(model_a[3], p2[0], p2[1], 1.0f, 0.0f);
        SET_VTX_A(model_a[4], p0[0], p0[1], 1.0f, 0.0f);
        SET_VTX_A(model_a[5], p1[0], p1[1], 1.0f, 0.0f);

        SET_VTX_B(model_b[0], p2[0], p2[1], 0.0f, 4.0f, 3.0f, 2.0f, 1.0f);
        SET_VTX_B(model_b[1], p3[0], p3[1], 0.0f, 4.0f, 3.0f, 2.0f, 1.0f);
        SET_VTX_B(model_b[2], p0[0], p0[1], 0.0f, 4.0f, 3.0f, 2.0f, 1.0f);
        SET_VTX_B(model_b[3], p2[0], p2[1], 0.0f, 4.0f, 3.0f, 2.0f, 1.0f);
        SET_VTX_B(model_b[4], p0[0], p0[1], 0.0f, 4.0f, 3.0f, 2.0f, 1.0f);
        SET_VTX_B(model_b[5], p1[0], p1[1], 0.0f, 4.0f, 3.0f, 2.0f, 1.0f);

        for (int i = 0; i < num_draws; ++i)
        {
            // TODO: Maybe validate index buffer here as well
            dmGraphics::HVertexBuffer vx_buffer_handle = dmRender::TestGetBufferedBuffer(vx_buffer, i);
            dmGraphics::HVertexBuffer gfx_vx_buffer = (dmGraphics::HVertexBuffer) vx_buffer_handle;
            ASSERT_EQ(buffer_size, dmGraphics::GetVertexBufferSize(vx_buffer_handle));

            vs_format_a* written_model_a = (vs_format_a*) &dmGraphics::TestGetVertexBufferData(gfx_vx_buffer)[0];
            vs_format_b* written_model_b = (vs_format_b*) &dmGraphics::TestGetVertexBufferData(gfx_vx_buffer)[vertex_stride_a * vertex_count + vertex_padding];

            for (int j = 0; j < vertex_count; ++j)
            {
                ASSERT_VTX_A_EQ(model_a[j], written_model_a[j]);
                ASSERT_VTX_B_EQ(model_b[j], written_model_b[j]);
            }
        }
    }

    ///////////////////////////////////////
    // Particle
    ///////////////////////////////////////
    {
        dmRender::HBufferedRenderBuffer vx_buffer;
        dmGameSystem::GetParticleFXWorldRenderBuffers(particlefx_world, &vx_buffer);
        ASSERT_EQ(num_draws, dmRender::TestGetBufferedBufferCount(vx_buffer));
        ASSERT_EQ(dmRender::RENDER_BUFFER_TYPE_VERTEX_BUFFER, dmRender::TestGetBufferedBufferType(vx_buffer));

        const uint32_t vertex_count   = 6;
        const uint32_t vertex_padding = vertex_stride_b - (vertex_stride_a * vertex_count) % vertex_stride_b;
        const uint32_t buffer_size    = vertex_stride_a * (vertex_count + 6) + vertex_stride_b * (vertex_count + 6); // we allocate for an extra particle
        uint8_t buffer[buffer_size];

        vs_format_a* pfx_a = (vs_format_a*) &buffer[0];
        vs_format_b* pfx_b = (vs_format_b*) &buffer[vertex_stride_a * vertex_count + vertex_padding];

        const float pfx_s = 20.0f / 2.0f;

        float p0[] = { -pfx_s, -pfx_s};
        float p1[] = { -pfx_s,  pfx_s};
        float p2[] = {  pfx_s, -pfx_s};
        float p3[] = {  pfx_s,  pfx_s};

        SET_VTX_A(pfx_a[0], p0[0], p0[1], 1.0f, 0.0f);
        SET_VTX_A(pfx_a[1], p2[0], p2[1], 1.0f, 0.0f);
        SET_VTX_A(pfx_a[2], p3[0], p3[1], 1.0f, 0.0f);
        SET_VTX_A(pfx_a[3], p3[0], p3[1], 1.0f, 0.0f);
        SET_VTX_A(pfx_a[4], p1[0], p1[1], 1.0f, 0.0f);
        SET_VTX_A(pfx_a[5], p0[0], p0[1], 1.0f, 0.0f);

        SET_VTX_B(pfx_b[0], p0[0], p0[1], 0.0f, 4.0f, 3.0f, 2.0f, 1.0f);
        SET_VTX_B(pfx_b[1], p2[0], p2[1], 0.0f, 4.0f, 3.0f, 2.0f, 1.0f);
        SET_VTX_B(pfx_b[2], p3[0], p3[1], 0.0f, 4.0f, 3.0f, 2.0f, 1.0f);
        SET_VTX_B(pfx_b[3], p3[0], p3[1], 0.0f, 4.0f, 3.0f, 2.0f, 1.0f);
        SET_VTX_B(pfx_b[4], p1[0], p1[1], 0.0f, 4.0f, 3.0f, 2.0f, 1.0f);
        SET_VTX_B(pfx_b[5], p0[0], p0[1], 0.0f, 4.0f, 3.0f, 2.0f, 1.0f);

        for (int i = 0; i < num_draws; ++i)
        {
            dmGraphics::HVertexBuffer vx_buffer_handle = dmRender::TestGetBufferedBuffer(vx_buffer, i);
            dmGraphics::HVertexBuffer gfx_vx_buffer = (dmGraphics::HVertexBuffer) vx_buffer_handle;
            ASSERT_EQ(buffer_size, dmGraphics::GetVertexBufferSize(vx_buffer_handle));

            vs_format_a* written_pfx_a = (vs_format_a*) &dmGraphics::TestGetVertexBufferData(gfx_vx_buffer)[0];
            vs_format_b* written_pfx_b = (vs_format_b*) &dmGraphics::TestGetVertexBufferData(gfx_vx_buffer)[vertex_stride_a * vertex_count + vertex_padding];

            for (int j = 0; j < vertex_count; ++j)
            {
                ASSERT_VTX_A_EQ(pfx_a[j], written_pfx_a[j]);
                ASSERT_VTX_B_EQ(pfx_b[j], written_pfx_b[j]);
            }
        }
    }

    ///////////////////////////////////////
    // Tilegrid
    ///////////////////////////////////////
    {
        dmRender::HBufferedRenderBuffer vx_buffer;
        dmGameSystem::GetTileGridWorldRenderBuffers(tilegrid_world, &vx_buffer);
        ASSERT_EQ(num_draws, dmRender::TestGetBufferedBufferCount(vx_buffer));
        ASSERT_EQ(dmRender::RENDER_BUFFER_TYPE_VERTEX_BUFFER, dmRender::TestGetBufferedBufferType(vx_buffer));

        // Note: Tilegrids does not support custom vertex formats, so for the sake of this test
        //       we only care about the buffer dispatching part.
    }

    #undef SET_VTX_A
    #undef SET_VTX_B
    #undef ASSERT_VTX_A_EQ
    #undef ASSERT_VTX_B_EQ

    ASSERT_TRUE(dmGameObject::Final(m_Collection));
}

TEST_F(ParticleFxComponentTest, ParticleFXRenderScriptMaterialOverrideAttributeSizeMismatch)
{
    dmHashEnableReverseHash(true);

    dmRender::HRenderContext render_context_ptr  = (dmRender::HRenderContext) m_RenderContext;
    dmRender::TestSetMultiBufferingRequired(render_context_ptr, 1);

    void* particlefx_world = dmGameObject::GetWorld(m_Collection, dmGameObject::GetComponentTypeIndex(m_Collection, dmHashString64("particlefxc")));
    ASSERT_NE((void*) 0, particlefx_world);

    dmParticle::HPrototype particlefx_prototype = 0;
    ASSERT_EQ(dmResource::RESULT_OK, dmResource::Get(m_Factory, "/particlefx/attribute_mismatch.particlefxc", (void**) &particlefx_prototype));
    ASSERT_EQ(1u, dmParticle::GetEmitterCount(particlefx_prototype));
    ASSERT_EQ(1u, dmParticle::TestGetEmitterAttributeCount(particlefx_prototype, 0));

    dmGraphics::VertexAttribute& scalar_attribute = *dmParticle::TestGetEmitterAttribute(particlefx_prototype, 0, 0);

    // The waf test compiler does not run Bob's particlefx attribute packing/name-hash step.
    // Patch the runtime fields here, and keep the scalar backing allocation to one float
    // so ASan catches the mat4 read performed after the material override below.
    scalar_attribute.m_NameHash = dmHashString64("crash_attr");
    ASSERT_EQ((uint32_t) sizeof(float), scalar_attribute.m_Values.m_BinaryValues.m_Count);
    uint8_t* original_scalar_values = scalar_attribute.m_Values.m_BinaryValues.m_Data;
    float* scalar_value = new float(1.0f);
    scalar_attribute.m_Values.m_BinaryValues.m_Data = (uint8_t*) scalar_value;

    dmGameSystem::MaterialResource* mat4_material_resource = 0;
    ASSERT_EQ(dmResource::RESULT_OK, dmResource::Get(m_Factory, "/particlefx/attribute_mismatch_mat4.materialc", (void**) &mat4_material_resource));

    const char* render_script_source =
        "function init(self)\n"
        "    self.predicate = render.predicate({\"particle\"})\n"
        "end\n"
        "function update(self)\n"
        "    render.enable_material(\"attribute_mismatch_mat4\")\n"
        "    render.draw(self.predicate)\n"
        "    render.disable_material()\n"
        "end\n";
    dmLuaDDF::LuaSource lua_source;
    memset(&lua_source, 0, sizeof(lua_source));
    lua_source.m_Script.m_Data = (uint8_t*) render_script_source;
    lua_source.m_Script.m_Count = strlen(render_script_source);
    lua_source.m_Bytecode.m_Data = (uint8_t*) render_script_source;
    lua_source.m_Bytecode.m_Count = strlen(render_script_source);
    lua_source.m_Bytecode64.m_Data = (uint8_t*) render_script_source;
    lua_source.m_Bytecode64.m_Count = strlen(render_script_source);
    lua_source.m_Filename = "particlefx-attribute-mismatch-render-script";

    dmRender::HRenderScript render_script = dmRender::NewRenderScript(m_RenderContext, &lua_source);
    ASSERT_NE((dmRender::HRenderScript) 0, render_script);
    dmRender::HRenderScriptInstance render_script_instance = dmRender::NewRenderScriptInstance(m_RenderContext, render_script);
    ASSERT_NE((dmRender::HRenderScriptInstance) 0, render_script_instance);
    dmRender::AddRenderScriptInstanceRenderResource(render_script_instance, "attribute_mismatch_mat4", (uint64_t) mat4_material_resource->m_Material, dmRender::RENDER_RESOURCE_TYPE_MATERIAL);
    ASSERT_EQ(dmRender::RENDER_SCRIPT_RESULT_OK, dmRender::InitRenderScriptInstance(render_script_instance));

    ASSERT_TRUE(dmGameObject::Init(m_Collection));
    dmGameObject::HInstance go = Spawn(m_Factory, m_Collection, "/particlefx/attribute_mismatch.goc", dmHashString64("/go"), 0, Point3(0, 0, 0), Quat(0, 0, 0, 1), Vector3(1, 1, 1));
    ASSERT_NE(0, go);

    dmMessage::URL receiver;
    receiver.m_Socket   = dmGameObject::GetMessageSocket(m_Collection);
    receiver.m_Path     = dmGameObject::GetIdentifier(go);
    receiver.m_Fragment = 0;
    dmMessage::Post(
            0, &receiver,
            dmGameSystemDDF::PlayParticleFX::m_DDFDescriptor->m_NameHash,
            (uintptr_t) go,
            (uintptr_t) dmGameSystemDDF::PlayParticleFX::m_DDFDescriptor,
            0, 0, 0);

    ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
    dmTime::Sleep(16*1000);
    ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));

    dmRender::RenderListBegin(m_RenderContext);
    dmGameObject::Render(m_Collection);
    ASSERT_EQ(dmRender::RENDER_SCRIPT_RESULT_OK, dmRender::DispatchRenderScriptInstance(render_script_instance));
    dmRender::RenderListEnd(m_RenderContext);
    dmGraphics::BeginFrame(m_GraphicsContext);
    ASSERT_EQ(dmRender::RENDER_SCRIPT_RESULT_OK, dmRender::UpdateRenderScriptInstance(render_script_instance, m_UpdateContext.m_DT));

    dmRender::HBufferedRenderBuffer vx_buffer;
    dmGameSystem::GetParticleFXWorldRenderBuffers(particlefx_world, &vx_buffer);
    ASSERT_EQ(1u, dmRender::TestGetBufferedBufferCount(vx_buffer));

    scalar_attribute.m_Values.m_BinaryValues.m_Data = original_scalar_values;
    delete scalar_value;
    dmResource::Release(m_Factory, particlefx_prototype);
    dmRender::DeleteRenderScriptInstance(render_script_instance);
    dmRender::DeleteRenderScript(m_RenderContext, render_script);
    dmResource::Release(m_Factory, mat4_material_resource);

    ASSERT_TRUE(dmGameObject::Final(m_Collection));
}

TEST_F(MiscComponentTest, DispatchBuffersInstancingTest)
{
    dmHashEnableReverseHash(true);

    dmRender::HRenderContext render_context_ptr  = (dmRender::HRenderContext) m_RenderContext;

    dmRender::TestSetMultiBufferingRequired(render_context_ptr, 1);

    void* model_world = dmGameObject::GetWorld(m_Collection, dmGameObject::GetComponentTypeIndex(m_Collection, dmHashString64("modelc")));
    ASSERT_NE((void*) 0, model_world);

    ASSERT_TRUE(dmGameObject::Init(m_Collection));
    dmGameObject::HInstance go = Spawn(m_Factory, m_Collection, "/misc/dispatch_buffers_instancing_test_dispatch_buffers_instancing_test.goc", dmHashString64("/go"), 0, Point3(0, 0, 0), Quat(0, 0, 0, 1), Vector3(1, 1, 1));
    ASSERT_NE(0, go);

    ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));

    dmRender::RenderListBegin(m_RenderContext);
    dmGameObject::Render(m_Collection);
    dmRender::RenderListEnd(m_RenderContext);
    dmRender::DrawRenderList(m_RenderContext, 0x0, 0x0, 0x0, dmRender::SORT_BACK_TO_FRONT);

    struct vs_format_a
    {
        float position[3];
        float page_index;
    };

    struct inst_format_a
    {
        float mtx_world[16];
    };

    struct vs_format_b
    {
        float position[3];
        float my_custom_vertex_attribute[2];
    };

    struct inst_format_b
    {
        float mtx_world[16];
        float my_custom_instance_attribute[4];
    };

    const uint32_t vertex_stride_a   = sizeof(vs_format_a);
    const uint32_t vertex_stride_b   = sizeof(vs_format_b);
    const uint32_t instance_stride_a = sizeof(inst_format_a);
    const uint32_t instance_stride_b = sizeof(inst_format_b);

    /////////////////////////////////////////////
    // Model
    /////////////////////////////////////////////
    {
        dmGameSystem::MaterialResource *material_a, *material_b;
        ASSERT_EQ(dmResource::RESULT_OK, dmResource::Get(m_Factory, "/misc/dispatch_buffers_instancing_test_material_a.materialc", (void**) &material_a));
        ASSERT_EQ(dmResource::RESULT_OK, dmResource::Get(m_Factory, "/misc/dispatch_buffers_instancing_test_material_b.materialc", (void**) &material_b));

        ASSERT_NE((void*)0, material_a->m_Material);
        ASSERT_NE((void*)0, material_b->m_Material);

        dmGraphics::HVertexDeclaration vx_decl_a   = dmRender::GetVertexDeclaration(material_a->m_Material, dmGraphics::VERTEX_STEP_FUNCTION_VERTEX);
        dmGraphics::HVertexDeclaration vx_decl_b   = dmRender::GetVertexDeclaration(material_b->m_Material, dmGraphics::VERTEX_STEP_FUNCTION_VERTEX);
        dmGraphics::HVertexDeclaration inst_decl_a = dmRender::GetVertexDeclaration(material_a->m_Material, dmGraphics::VERTEX_STEP_FUNCTION_INSTANCE);
        dmGraphics::HVertexDeclaration inst_decl_b = dmRender::GetVertexDeclaration(material_b->m_Material, dmGraphics::VERTEX_STEP_FUNCTION_INSTANCE);

        ASSERT_EQ(vertex_stride_a, dmGraphics::GetVertexDeclarationStride(vx_decl_a));
        ASSERT_EQ(vertex_stride_b, dmGraphics::GetVertexDeclarationStride(vx_decl_b));

        ASSERT_EQ(instance_stride_a, dmGraphics::GetVertexDeclarationStride(inst_decl_a));
        ASSERT_EQ(instance_stride_b, dmGraphics::GetVertexDeclarationStride(inst_decl_b));

        // TODO: Ideally we should test the actual result of the dispatch here, but there are
        //       currently limitations in how the content is generated via waf_gamesys.
        //       Right now all rig scenes will be referencing a skeleton, which isn't compatible
        //       with local spaced models.

        dmResource::Release(m_Factory, material_a);
        dmResource::Release(m_Factory, material_b);
    }

    ASSERT_TRUE(dmGameObject::Final(m_Collection));
}

TEST_F(ComponentTest, GetSetCollisionShape)
{
    dmHashEnableReverseHash(true);

    dmGameObject::HInstance go_base = Spawn(m_Factory, m_Collection, "/collision_object/get_set_shape.goc", dmHashString64("/get_set_shape_go"), 0, Point3(0, 0, 0), Quat(0, 0, 0, 1), Vector3(1, 1, 1));
    ASSERT_NE(0, go_base);

    ASSERT_TRUE(dmGameObject::Final(m_Collection));
}

TEST_F(ComponentTest, GetSetErrorCollisionShape)
{
    dmHashEnableReverseHash(true);

    dmGameObject::HInstance go_base = Spawn(m_Factory, m_Collection, "/collision_object/get_set_error_shape.goc", dmHashString64("/get_set_error_shape_go"), 0, Point3(0, 0, 0), Quat(0, 0, 0, 1), Vector3(1, 1, 1));
    ASSERT_NE(0, go_base);

    ASSERT_FALSE(dmGameObject::Final(m_Collection));
}
