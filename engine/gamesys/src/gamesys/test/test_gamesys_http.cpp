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

#include <test_script.h>
#include <dlib/dstrings.h>
#include <dlib/time.h>
#include <dmsdk/dlib/http.h>
#include <dmsdk/engine/engine_event.hpp>

#include "test_gamesys.h"

using namespace dmVMath;

static int g_HttpPort = 9001;
static char g_HttpAddress[128] = "localhost";

#define DEFAULT_URL "__default_url"

static void SetHttpAddress(lua_State* L)
{
    char buf[128];
    dmSnPrintf(buf, sizeof(buf), "IP='%s'\n", g_HttpAddress);
    dmScriptTest::RunString(L, buf);
    dmSnPrintf(buf, sizeof(buf), "PORT=%d\n", g_HttpPort);
    dmScriptTest::RunString(L, buf);
    dmSnPrintf(buf, sizeof(buf), "ADDRESS='http://%s:%d'\n", g_HttpAddress, g_HttpPort);
    dmScriptTest::RunString(L, buf);
}

// A reboot must stop HTTP submissions before the engine closes the connection pool.
TEST_F(ComponentTest, HTTPStopsOnEngineDelete)
{
    HttpService* service = (HttpService*)ContextRegistryGet(m_ContextRegistry, HTTP_SERVICE_CONTEXT_NAME);
    ASSERT_NE((HttpService*)0, service);
    dmEngine::StateEvent event = { dmEngine::STATE_DELETE_BEGIN };
    dmExtension::BroadcastEvent(m_ContextRegistry, dmEngine::EVENT_STATE, &event, sizeof(event));

    HttpRequest*      request;
    HttpRequestHandle handle;
    ASSERT_EQ(HTTP_RESULT_OK, HttpNewRequest(&request));
    ASSERT_EQ(HTTP_RESULT_OK, HttpSetURL(request, "http://127.0.0.1/"));
    ASSERT_EQ(HTTP_RESULT_IO_ERROR, HttpPushRequest(service, request, &handle));
    ASSERT_EQ(HTTP_REQUEST_HANDLE_INVALID, handle);
    HttpDeleteRequest(request);
}

#if defined(DM_DISABLE_THREADS)
// A pending Lua request must not post a response to a collection during teardown.
TEST_F(ComponentTest, QueuedScriptRequestOnShutdown)
{
    SetHttpAddress(m_Scriptlibcontext.m_LuaState);
    ASSERT_TRUE(dmGameObject::Init(m_Collection));
    ASSERT_NE(0, ::Spawn(m_Factory, m_Collection, "/http/http_request.goc", dmHashString64("/http_request")));

    dmMessage::HSocket receiver = dmGameObject::GetMessageSocket(m_Collection);
    ASSERT_FALSE(dmMessage::HasMessages(receiver));

    dmEngine::StateEvent event = { dmEngine::STATE_DELETE_BEGIN };
    dmExtension::BroadcastEvent(m_ContextRegistry, dmEngine::EVENT_STATE, &event, sizeof(event));
    ASSERT_EQ(dmExtension::RESULT_OK, dmExtension::Update(&m_Params, 0.0f, m_UpdateContext.m_DT));

    ASSERT_FALSE(dmMessage::HasMessages(receiver));
    ASSERT_TRUE(dmGameObject::Final(m_Collection));
}
#endif

TEST_F(ComponentTest, HTTPRequest)
{
    lua_State* L = m_Scriptlibcontext.m_LuaState;

    dmMessage::URL m_DefaultURL;
    ASSERT_EQ(dmMessage::RESULT_OK, dmMessage::NewSocket("default_socket", &m_DefaultURL.m_Socket));
    m_DefaultURL.m_Path = dmHashString64("default_path");
    m_DefaultURL.m_Fragment = dmHashString64("default_fragment");
    dmScript::PushURL(m_Scriptlibcontext.m_LuaState, m_DefaultURL);
    lua_setglobal(L, DEFAULT_URL);

    SetHttpAddress(L);

    ASSERT_NE((void*)0, ContextRegistryGet(m_ContextRegistry, "http_service"));

    ASSERT_TRUE(dmGameObject::Init(m_Collection));

    dmGameObject::HInstance go = ::Spawn(m_Factory, m_Collection, "/http/http_request.goc", dmHashString64("/http_request"), 0, Point3(0, 0, 0), Quat(0, 0, 0, 1), Vector3(1, 1, 1));
    ASSERT_NE(0, go);

    // Upper bound, not a wait: the loop exits as soon as the script reports done, so a
    // generous budget costs nothing on a fast host. One second is not enough for the 8
    // requests once a real device is doing the round trips (measured ~2s on an emulator).
    uint64_t stop_time = dmTime::GetMonotonicTime() + 5*1e6; // 5 seconds
    bool tests_done = false;
    while (dmTime::GetMonotonicTime() < stop_time && !tests_done)
    {
        ASSERT_EQ(dmExtension::RESULT_OK, dmExtension::Update(&m_Params, 0.0f, m_UpdateContext.m_DT));
        ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));

        // check if tests are done
        lua_getglobal(L, "tests_done");
        tests_done = lua_toboolean(L, -1);
        lua_pop(L, 1);

        dmTime::Sleep(30*1000);
    }

    ASSERT_TRUE(tests_done);
    ASSERT_TRUE(dmGameObject::Final(m_Collection));
    dmMessage::DeleteSocket(m_DefaultURL.m_Socket);
}

extern "C" void dmExportedSymbols();

int main(int argc, char **argv)
{
    dmExportedSymbols();
    TestMainPlatformInit();

    dmLog::LogParams params;
    dmLog::LogInitialize(&params);
    dmHashEnableReverseHash(true);
    // // Enable message descriptor translation when sending messages
    dmDDF::RegisterAllTypes();

    if(argc > 1)
    {
        char path[512];
        dmTestUtil::MakeHostPath(path, sizeof(path), argv[1]);

        dmConfigFile::HConfig config;
        if( dmConfigFile::Load(path, argc, (const char**)argv, &config) != dmConfigFile::RESULT_OK )
        {
            dmLogError("Could not read config file '%s'", argv[1]);
            return 1;
        }
        dmTestUtil::GetSocketsFromConfig(config, &g_HttpPort, 0, 0);
        if (!dmTestUtil::GetIpFromConfig(config, g_HttpAddress, sizeof(g_HttpAddress))) {
            dmLogError("Failed to get server ip!");
        } else {
            dmLogInfo("Server ip: %s:%d", g_HttpAddress, g_HttpPort);
        }

        dmConfigFile::Delete(config);
    }
    else
    {
        dmLogError("No config file specified!");
        return 1;
    }

    jc_test_init(&argc, argv);
    int result = jc_test_run_all();
    dmLog::LogFinalize();
    return result;
}
