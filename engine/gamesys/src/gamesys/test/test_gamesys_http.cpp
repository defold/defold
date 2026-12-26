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
#include <dlib/atomic.h>
#include <dlib/dstrings.h>
#include <dlib/http/http_server.h>
#include <dlib/mutex.h>
#include <dlib/time.h>
#include <dmsdk/dlib/http.h>
#include <dmsdk/engine/engine_event.hpp>

#include "test_gamesys.h"

static dmMutex::HMutex g_PostBarrier;
static int32_atomic_t  g_PreparingResponse;
static int32_atomic_t  g_PreparingProgress;

static const char* GetURLBeforePost(const HttpResponseInfo* response)
{
    if (g_PostBarrier)
    {
        int32_atomic_t* preparing = HttpResponseGetEvent(response) == HTTP_RESPONSE_EVENT_COMPLETE ? &g_PreparingResponse : &g_PreparingProgress;
        dmAtomicStoreRelease32(preparing, 1);
        DM_MUTEX_SCOPED_LOCK(g_PostBarrier);
    }

    return HttpResponseGetURL(response);
}

// Pause both message types during preparation without adding hooks to the engine.
#define HttpResponseGetURL GetURLBeforePost
#include "../scripts/script_http.cpp"
#undef HttpResponseGetURL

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

// Workers that started preparing a response or progress message before shutdown must discard it after shutdown.
TEST_F(ComponentTest, HTTPStopsInFlightScriptMessages)
{
    SetHttpAddress(m_Scriptlibcontext.m_LuaState);
    ASSERT_TRUE(dmGameObject::Init(m_Collection));
    dmMessage::HSocket receiver = dmGameObject::GetMessageSocket(m_Collection);
    dmAtomicStore32(&g_PreparingResponse, 0);
    dmAtomicStore32(&g_PreparingProgress, 0);
    g_PostBarrier = dmMutex::New();
    {
        DM_MUTEX_SCOPED_LOCK(g_PostBarrier);
        EXPECT_NE(0, ::Spawn(m_Factory, m_Collection, "/http/http_request.goc", dmHashString64("/http_request")));
        uint64_t deadline = dmTime::GetMonotonicTime() + 10000000;
        while ((!dmAtomicLoadAcquire32(&g_PreparingResponse) || !dmAtomicLoadAcquire32(&g_PreparingProgress)) && dmTime::GetMonotonicTime() < deadline)
        {
            dmTime::Sleep(1000);
        }

        dmEngine::StateEvent event = { dmEngine::STATE_DELETE_BEGIN };
        dmExtension::BroadcastEvent(m_ContextRegistry, dmEngine::EVENT_STATE, &event, sizeof(event));
        EXPECT_FALSE(dmMessage::HasMessages(receiver));
    }

    // Join the workers while the collection socket is still alive.
    dmGameSystem::ScriptHttpAppFinalize(&m_AppParams);
    dmMutex::Delete(g_PostBarrier);
    g_PostBarrier = 0;
    EXPECT_EQ(1, dmAtomicGet32(&g_PreparingResponse));
    EXPECT_EQ(1, dmAtomicGet32(&g_PreparingProgress));
    EXPECT_FALSE(dmMessage::HasMessages(receiver));
    ASSERT_TRUE(dmGameObject::Final(m_Collection));
}

static void RespondToLocalRequest(void*, const dmHttpServer::Request* request)
{
    dmHttpServer::Send(request, "OK", 2);
}

static HttpCallbackResult RecordLocalResponse(HttpRequest*, void* user_data, const HttpResponseInfo* response)
{
    if (HttpResponseGetEvent(response) == HTTP_RESPONSE_EVENT_COMPLETE)
    {
        int status = HttpResponseGetResult(response) == HTTP_RESULT_OK ? HttpResponseGetStatusCode(response) : 0;
        dmAtomicStoreRelease32((int32_t*)user_data, status);
    }

    return HTTP_CALLBACK_RESULT_CONTINUE;
}

// Blocking HTTP in the extension update would prevent the server on this same thread from responding.
TEST_F(ComponentTest, HTTPRequestToServerOnUpdateThread)
{
    HttpService* service = (HttpService*)ContextRegistryGet(m_ContextRegistry, HTTP_SERVICE_CONTEXT_NAME);
    ASSERT_NE((HttpService*)0, service);
    dmHttpServer::NewParams params;
    params.m_HttpResponse = RespondToLocalRequest;
    dmHttpServer::HServer server;
    ASSERT_EQ(dmHttpServer::RESULT_OK, dmHttpServer::New(&params, 0, &server));

    dmSocket::Address address;
    uint16_t          port;
    dmHttpServer::GetName(server, &address, &port);
    char url[64];
    dmSnPrintf(url, sizeof(url), "http://127.0.0.1:%u/status", port);

    int32_t           status = -1;
    HttpRequest*      request;
    HttpRequestHandle handle;
    ASSERT_EQ(HTTP_RESULT_OK, HttpNewRequest(&request));
    ASSERT_EQ(HTTP_RESULT_OK, HttpSetURL(request, url));
    ASSERT_EQ(HTTP_RESULT_OK, HttpSetTimeout(request, 5000000));
    ASSERT_EQ(HTTP_RESULT_OK, HttpSetResponseCallback(request, RecordLocalResponse, &status));
    ASSERT_EQ(HTTP_RESULT_OK, HttpPushRequest(service, request, &handle));

    uint64_t deadline = dmTime::GetMonotonicTime() + 10000000;
    while (dmAtomicLoadAcquire32(&status) == -1 && dmTime::GetMonotonicTime() < deadline)
    {
        dmExtension::Update(&m_Params, 0.0f, m_UpdateContext.m_DT);
        dmHttpServer::Update(server);
    }

    // The callback uses stack storage, so join the workers even if the deadline expired.
    dmGameSystem::ScriptHttpAppFinalize(&m_AppParams);
    dmHttpServer::Delete(server);
    EXPECT_EQ(200, dmAtomicLoadAcquire32(&status));
}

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
