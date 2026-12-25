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

#include <dlib/atomic.h>
#include <dlib/buffer.h>
#include <dlib/configfile.h>
#include <dlib/context_registry.h>
#include <dlib/memprofile.h>
#include <dlib/socket.h>
#include <dlib/mutex.h>
#include <dlib/thread.h>
#include <dlib/webserver.h>
#include <dmsdk/engine/engine_event.hpp>
#include <extension/extension.h>
#include <extension/extension.hpp>
#include "screenshot_test_graphics.h"
#include <script/script.h>
#include <resource/resource.h>
#include <gamesys/gamesys.h>
#include <gamesys/resources/res_render_target.h>
#include <gamesys/scripts/script_buffer.h>
#include <screenshot/screenshot_service.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

extern "C" void ResourceProviderFile();
extern "C" void Screenshot();
extern "C" void ScriptScreenshot();
extern "C" void ScreenshotService();

static dmExtension::Params g_Params;
static dmWebServer::HServer g_Server;
static lua_State* g_L;
static bool g_Quit;
static bool g_UpdatesPaused;
static bool g_Valid = true;
static int g_InstanceContext;
// Start mid-run to distinguish the engine's frame count from the number of capture requests.
static uint32_t g_CompletedFrames = 40;
static int32_atomic_t g_FailPngAllocation;

namespace dmScreenshot
{
    void* AllocatePngBuffer(size_t size)
    {
#if defined(DM_MEMORY_SCOPES)
        // The encoder runs outside the extension callbacks on its own thread.
        if (strcmp(dmMemProfile::GetScopeName(MemoryScopeGetCurrent()), "Extension/Screenshot") != 0)
        {
            fprintf(stderr, "PNG allocation lost its screenshot scope.\n");
            return 0;
        }

#endif
        return dmAtomicStore32(&g_FailPngAllocation, 0) ? 0 : malloc(size);
    }

}

// Only the capture worker uses these thread functions in the test host.
// Holding the gate makes its PNG depend on shutdown joining the worker.
namespace dmScreenshotTestThread
{
    static dmMutex::HMutex       g_Gate;
    static dmThread::ThreadStart g_Start;

    static void RunHeldWorker(void* job)
    {
        dmMutex::Lock(g_Gate);
        dmMutex::Unlock(g_Gate);
        g_Start(job);
    }

    dmThread::Thread New(dmThread::ThreadStart start, uint32_t stack_size, void* job, const char* name)
    {
        if (g_Gate)
        {
            g_Start = start;
            start = RunHeldWorker;
        }

        return dmThread::New(start, stack_size, job, name);
    }

    void Join(dmThread::Thread thread)
    {
        if (g_Gate)
        {
            dmMutex::Unlock(g_Gate);
        }

        dmThread::Join(thread);
        if (g_Gate)
        {
            dmMutex::Delete(g_Gate);
            g_Gate = 0;
        }
    }

#if defined(_WIN32)
    void Detach(dmThread::Thread thread)
    {
        dmThread::Detach(thread);
    }

#endif
}

static void SendLuaResult(dmWebServer::Request* request, const char* function)
{
    lua_getglobal(g_L, function);
    if (lua_pcall(g_L, 0, 1, 0))
    {
        dmWebServer::SetStatusCode(request, 500);
    }

    size_t size;
    const char* value = lua_tolstring(g_L, -1, &size);
    dmWebServer::Send(request, value, (uint32_t)size);
    lua_pop(g_L, 1);
}

static void TestHandler(void*, dmWebServer::Request* request)
{
    const char* path = request->m_Resource;
    if (!strcmp(path, "/test/frame"))
    {
        dmExtension::PostRender(&g_Params);
        ++g_CompletedFrames;
    }
    else if (!strcmp(path, "/test/pause-updates"))
    {
        g_UpdatesPaused = true;
    }
    else if (!strcmp(path, "/test/resume-updates"))
    {
        g_UpdatesPaused = false;
    }
    else if (!strcmp(path, "/test/skip-frames"))
    {
        // Simulate engine frames without post-render callbacks while rendering is paused.
        g_CompletedFrames += 1000;
    }
    else if (!strcmp(path, "/test/unsupported"))
    {
        dmScreenshotTest::SetReadback(false, false);
    }
    else if (!strcmp(path, "/test/read-failure"))
    {
        dmScreenshotTest::SetReadback(true, true);
    }
    else if (!strcmp(path, "/test/fail-png-allocation"))
    {
        dmAtomicStore32(&g_FailPngAllocation, 1);
    }
    else if (!strcmp(path, "/test/ready"))
    {
        g_Valid = true;
        dmScreenshotTest::SetReadback(true, false);
        dmScreenshotTest::SetTargetColor(true, dmGraphics::TEXTURE_FORMAT_RGBA, dmGraphics::TEXTURE_USAGE_FLAG_SAMPLE);
    }
    else if (!strcmp(path, "/test/no-color"))
    {
        dmScreenshotTest::SetTargetColor(false, dmGraphics::TEXTURE_FORMAT_RGBA, 0);
    }
    else if (!strcmp(path, "/test/float-color"))
    {
        dmScreenshotTest::SetTargetColor(true, dmGraphics::TEXTURE_FORMAT_RGBA16F, dmGraphics::TEXTURE_USAGE_FLAG_SAMPLE);
    }
    else if (!strcmp(path, "/test/memoryless-color"))
    {
        dmScreenshotTest::SetTargetColor(true, dmGraphics::TEXTURE_FORMAT_RGBA, dmGraphics::TEXTURE_USAGE_FLAG_MEMORYLESS);
    }
    else if (!strcmp(path, "/test/bgra-color"))
    {
        dmScreenshotTest::SetTargetColor(true, dmGraphics::TEXTURE_FORMAT_BGRA8U, dmGraphics::TEXTURE_USAGE_FLAG_SAMPLE);
    }
    else if (!strcmp(path, "/test/lua-start"))
    {
        SendLuaResult(request, "start_capture");
    }
    else if (!strcmp(path, "/test/lua-raw"))
    {
        SendLuaResult(request, "start_raw");
    }
    else if (!strcmp(path, "/test/lua-target"))
    {
        SendLuaResult(request, "start_target");
    }
    else if (!strcmp(path, "/test/lua-scaled"))
    {
        SendLuaResult(request, "start_scaled");
    }
    else if (!strcmp(path, "/test/lua-exact"))
    {
        SendLuaResult(request, "start_exact");
    }
    else if (!strcmp(path, "/test/lua-frame"))
    {
        SendLuaResult(request, "capture_frame");
    }
    else if (!strcmp(path, "/test/lua-bytes"))
    {
        SendLuaResult(request, "capture_bytes");
    }
    else if (!strcmp(path, "/test/resize"))
    {
        dmScreenshotTest::ResizeTarget(7, 2, false);
    }
    else if (!strcmp(path, "/test/large-target"))
    {
        dmScreenshotTest::ResizeTarget(2048, 1024, false);
    }
    else if (!strcmp(path, "/test/noisy-target"))
    {
        // A 217-byte scanline puts a filter byte at the end of the first stored Deflate block.
        dmScreenshotTest::ResizeTarget(54, 700, true);
    }
    else if (!strcmp(path, "/test/resize-limit"))
    {
        dmScreenshotTest::ResizeTarget(16384, 1, false);
    }
    else if (!strcmp(path, "/test/above-resize-limit"))
    {
        dmScreenshotTest::ResizeTarget(1, 16385, false);
    }
    else if (!strcmp(path, "/test/delete-target"))
    {
        dmScreenshotTest::DeleteTarget();
    }
    else if (!strcmp(path, "/test/lua-state"))
    {
        SendLuaResult(request, "capture_state");
    }
    else if (!strcmp(path, "/test/lua-invalid"))
    {
        g_Valid = false;
        // Let extensions observe deletion before the next request, without rendering a frame.
        dmExtension::Update(&g_Params, 0.0f, 0.0f);
    }
    else if (!strcmp(path, "/test/lua-bad-path"))
    {
        SendLuaResult(request, "start_bad_path");
    }
    else if (!strcmp(path, "/test/paths"))
    {
        dmArray<char> paths;
        dmWebServer::GetOpenAPIPaths(g_Server, &paths);
        dmWebServer::Send(request, paths.Begin(), paths.Size() - 1);
    }
    else if (!strcmp(path, "/test/quit"))
    {
        g_Quit = true;
    }
    else if (!strcmp(path, "/test/hold-encoder"))
    {
        dmScreenshotTestThread::g_Gate = dmMutex::New();
        dmMutex::Lock(dmScreenshotTestThread::g_Gate);
    }
    else
    {
        dmWebServer::SetStatusCode(request, 404);
    }
}

static int GetInstanceContext(lua_State* L)
{
    lua_pushinteger(L, g_InstanceContext);
    return 1;
}

static int GetInstanceId(lua_State* L)
{
    // IsCallbackValid checks the script ID before SetupCallback checks instance validity.
    lua_pushinteger(L, g_Valid ? 1 : 0);
    return 1;
}

static int IsInstanceValid(lua_State* L)
{
    lua_pushboolean(L, g_Valid);
    return 1;
}

static dmResource::Result CreateTarget(const ResourceCreateParams* params)
{
    dmGameSystem::RenderTargetResource* resource = new dmGameSystem::RenderTargetResource();
    resource->m_RenderTarget = dmScreenshotTest::GetTarget();
    ResourceDescriptorSetResource(params->m_Resource, resource);
    return dmResource::RESULT_OK;
}

static dmResource::Result DestroyTarget(const ResourceDestroyParams* params)
{
    delete (dmGameSystem::RenderTargetResource*)ResourceDescriptorGetResource(params->m_Resource);
    return dmResource::RESULT_OK;
}

int main(int argc, char** argv)
{
    if (argc != 2)
    {
        return 1;
    }

    if (!dmScreenshotTest::OpenGraphics())
    {
        return 2;
    }

    ResourceProviderFile();
    dmResource::NewFactoryParams factory_params;
    dmResource::HFactory factory = dmResource::NewFactory(&factory_params, ".");
    void* target_resource;
    char data = 0;
    if (!factory || dmResource::RegisterType(factory, "render_targetc", 0, 0, CreateTarget, 0, DestroyTarget, 0) != dmResource::RESULT_OK ||
        ResourceCreateResource(factory, "/scene.render_targetc", &data, sizeof(data), &target_resource) != RESOURCE_RESULT_OK)
    {
        return 2;
    }

    dmBuffer::NewContext();
    dmConfigFile::HConfig config;
    dmConfigFile::LoadFromBuffer("", 0, 0, 0, &config);
    dmScript::ContextParams script_params = {};
    script_params.m_ConfigFile = config;
    dmScript::HContext script = dmScript::NewContext(script_params);
    dmScript::Initialize(script);
    g_L = dmScript::GetLuaState(script);
    dmGameSystem::ScriptLibContext script_lib_context;
    script_lib_context.m_LuaState = g_L;
    script_lib_context.m_Factory = factory;
    dmGameSystem::ScriptBufferRegister(script_lib_context);
    lua_pushnumber(g_L, dmScreenshotTest::GetTarget());
    lua_setglobal(g_L, "target");
    const luaL_Reg methods[] = { { 0, 0 } };
    const luaL_Reg meta[] = {
        { dmScript::META_GET_INSTANCE_CONTEXT_TABLE_REF, GetInstanceContext },
        { dmScript::META_GET_UNIQUE_SCRIPT_ID, GetInstanceId },
        { dmScript::META_TABLE_IS_VALID, IsInstanceValid },
        { 0, 0 }
    };
    dmScript::RegisterUserType(g_L, "ScreenshotTestScript", methods, meta);
    lua_newtable(g_L);
    g_InstanceContext = dmScript::Ref(g_L, LUA_REGISTRYINDEX);
    lua_newuserdata(g_L, 1);
    luaL_getmetatable(g_L, "ScreenshotTestScript");
    lua_setmetatable(g_L, -2);
    lua_pushvalue(g_L, -1);
    lua_setglobal(g_L, "expected_self");
    dmScript::SetInstance(g_L);
    lua_newtable(g_L);
    lua_pushboolean(g_L, 1);
    lua_setfield(g_L, -2, "marker");
    lua_setglobal(g_L, "recorder");

    dmSocket::Initialize();
    dmWebServer::NewParams server_params;
    server_params.m_Port = 0;
    if (dmWebServer::New(&server_params, &g_Server) != dmWebServer::RESULT_OK || !dmScreenshot::RegisterService(g_Server, "."))
    {
        return 3;
    }

    dmWebServer::HandlerParams handler = {};
    handler.m_Handler = TestHandler;
    dmWebServer::AddHandler(g_Server, "/test", &handler);

#if defined(DM_MEMORY_SCOPES)
    dmMemProfile::Initialize();
#endif
    Screenshot();
    ScriptScreenshot();
    ScreenshotService();
    dmExtension::AppParams app_params;
    ExtensionAppParamsInitialize(&app_params);
    ExtensionParamsInitialize(&g_Params);
    HContextRegistry registry = ContextRegistryCreate();
    ContextRegistrySet(registry, ENGINE_CONTEXT_NAME, &g_CompletedFrames);
    ContextRegistrySet(registry, WEBSERVER_CONTEXT_NAME, g_Server);
    ContextRegistrySet(registry, RESOURCE_FACTORY_CONTEXT_NAME, factory);
    ExtensionAppParamsSetContextRegistry(&app_params, registry);
    ExtensionParamsSetContextRegistry(&g_Params, registry);
    g_Params.m_L = g_L;
    if (dmExtension::AppInitialize(&app_params) != dmExtension::RESULT_OK || dmExtension::Initialize(&g_Params) != dmExtension::RESULT_OK)
    {
        return 4;
    }

    if (luaL_dofile(g_L, argv[1]))
    {
        fprintf(stderr, "%s\n", lua_tostring(g_L, -1));
        return 5;
    }

    dmSocket::Address address;
    uint16_t port;
    dmWebServer::GetName(g_Server, &address, &port);
    printf("SCREENSHOT_PORT=%u\n", port);
    fflush(stdout);
    while (!g_Quit)
    {
        dmWebServer::Update(g_Server);
        if (!g_UpdatesPaused)
        {
            dmExtension::Update(&g_Params, 0.0f, 0.0f);
        }
    }

    dmExtension::PostRender(&g_Params);
    dmEngine::StateEvent event = { dmEngine::STATE_DELETE_BEGIN };
    dmExtension::BroadcastEvent(registry, dmEngine::EVENT_STATE, &event, sizeof(event));
    if (dmScreenshotTestThread::g_Gate)
    {
        fprintf(stderr, "Shutdown returned before joining the screenshot worker.\n");
        return 6;
    }

    dmExtension::Finalize(&g_Params);
    dmExtension::AppFinalize(&app_params);
#if defined(DM_MEMORY_SCOPES)
    // The Lua and HTTP registrations must share the capture extension's scope.
    dmMemProfile::ScopeStats stats[dmMemProfile::MAX_SCOPES];
    uint32_t count = dmMemProfile::GetScopeStats(stats);
    for (uint32_t i = 1; i < count; ++i)
    {
        const char* name = dmMemProfile::GetScopeName(i);
        if (strcmp(name, "Extension/ScriptScreenshot") == 0 || strcmp(name, "Extension/ScreenshotService") == 0)
        {
            fprintf(stderr, "Unexpected screenshot owner %s\n", name);
            return 7;
        }
    }

    dmMemProfile::Finalize();
#endif
    ExtensionParamsFinalize(&g_Params);
    ExtensionAppParamsFinalize(&app_params);
    ContextRegistryDestroy(registry);
    dmWebServer::Delete(g_Server);
    dmSocket::Finalize();
    lua_pushnil(g_L);
    dmScript::SetInstance(g_L);
    dmScript::Unref(g_L, LUA_REGISTRYINDEX, g_InstanceContext);
    dmScript::Finalize(script);
    dmScript::DeleteContext(script);
    dmConfigFile::Delete(config);
    dmBuffer::DeleteContext();
    ResourceRelease(factory, target_resource);
    dmResource::DeleteFactory(factory);
    dmScreenshotTest::CloseGraphics();
    return 0;
}
