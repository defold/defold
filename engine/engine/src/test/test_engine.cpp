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

#define JC_TEST_IMPLEMENTATION
#include <jc_test/jc_test.h>
#include <string.h>

#include <dmsdk/extension/extension.h>
#include <dmsdk/gamesys/resources/res_material.h>
#include <testmain/testmain.h>
#include <dlib/testutil.h>

#include <dlib/array.h>
#include <dlib/configfile.h>
#include <dlib/http/http_client.h>
#include <dlib/thread.h>
#include <dlib/condition_variable.h>
#include <dlib/mutex.h>
#include <dlib/time.h>
#include <dlib/dstrings.h>
#include <dlib/log.h>
#include <dlib/message.h>
#include <dlib/profile.h>
#include <script/sys_ddf.h>
#include <dmsdk/script/script.h>
#include <render/render_ddf.h>
#include <render/render_graphics_service.h>
#include <render/render_private.h>
#include <platform/window.hpp>
#include <resource_private.h>
#include <extension/extension.h>
#include <gameobject/component.h>
#include <gamesys/gamesys_ddf.h>
#include <graphics/graphics_private.h>
#include <graphics/null/graphics_null_private.h>
#include <dmsdk/extension/extension.hpp>
#include <dmsdk/engine/engine_event.hpp>
#include <dmsdk/engine/extension.hpp>
#include <input/input_ddf.h>
#include <graphics_adapter.h>
#include <render/render_script.h>
#include "test_engine.h"
#include <graphics/graphics_test.hpp>
#include "../engine.h"
#include "../engine_private.h"

#if defined(DM_PLATFORM_IOS) || defined(__EMSCRIPTEN__)
#include <stdlib.h>
#endif

#if defined(__EMSCRIPTEN__)
#include <emscripten/emscripten.h>
#endif

#if (defined(__EMSCRIPTEN__) || !defined(DM_HAS_THREADS)) && defined(DM_SANITIZE_ADDRESS)
#include <sanitizer/allocator_interface.h>
#endif

extern "C" void dmExportedSymbols();

#ifndef CONTENT_ROOT
#define CONTENT_ROOT "src/test/build/default"
#endif
#define MAKE_PATH(_VAR, _NAME)  dmTestUtil::MakeHostPathf(_VAR, sizeof(_VAR), "%s%s", CONTENT_ROOT, _NAME)

typedef void (*FPreRun)(dmEngine::HEngine engine, void* context);
typedef void (*FPostRun)(dmEngine::HEngine engine, void* context);

struct DatastoreContextTest
{
    HDataStoreContext m_Store;
    DataStoreId       m_Row;
    bool              m_Enabled;
    bool              m_AppInitialize;
    bool              m_Initialize;
    bool              m_Finalize;
    bool              m_AppFinalize;
};

struct DatastoreScheduleTest
{
    HDataStoreContext m_Store;
    DataStoreId       m_Row;
    DataStoreFieldId  m_Field;
    uint32_t          m_Calls;
    uint32_t          m_PostCalls;
    uint32_t          m_StartupCalls;
    uint32_t          m_Checks;
    uint32_t          m_UnexpectedCalls;
    double            m_Observed;
    double            m_PostObserved;
    bool              m_Valid;
    bool              m_Input;
};

struct DatastoreStreamingGate
{
    dmMutex::HMutex                         m_Mutex;
    dmConditionVariable::HConditionVariable m_Condition;
    bool                                    m_Started;
    bool                                    m_Release;
    bool                                    m_Complete;
};

static DatastoreContextTest g_DatastoreContextTest;

static FPreRun  g_PreRun  = 0;
static FPostRun g_PostRun = 0;
static void*    g_TextCtx = 0;

static float    g_ExtensionTotalDT              = 0.0f;
static uint32_t g_ExtensionUpdateCount          = 0;
static bool     g_ExtensionFloatLookupSucceeded = true;

struct EngineEventObservations
{
    dmEngine::HEngine m_Engine;
    uint32_t          m_Initialized;
    uint32_t          m_Deleted;
    uint32_t          m_Finalized;
    uint32_t          m_Resized;
    uint32_t          m_Width;
    uint32_t          m_Height;
    bool              m_InitSucceeded;
    bool              m_InitializedContexts;
    bool              m_DeletedContexts;
    bool              m_DeletedBeforeFinalize;
    bool              m_CollectionAliveAtDelete;
    bool              m_WindowStateApplied;
    bool              m_PayloadValid;
    bool              m_WindowAccessorValid;
    bool              m_InputClearedAtFinalize;
    bool              m_WindowClearedAtAppFinalize;
};
static EngineEventObservations g_EngineEvents = {};
static bool g_ObserveEngineEvents = false;

struct GraphicsContextEventObservations
{
    dmEngine::GraphicsContextEventType m_Types[4];
    uint32_t                           m_Count;
    bool                               m_PayloadValid;
};
static GraphicsContextEventObservations g_GraphicsContextEvents = {};
static bool g_ObserveGraphicsContextEvents = false;

static void RecordGraphicsContextEvent(const void* data, uint32_t data_size)
{
    GraphicsContextEventObservations& events = g_GraphicsContextEvents;
    bool valid = data && data_size == sizeof(dmEngine::GraphicsContextEvent) && events.m_Count < DM_ARRAY_SIZE(events.m_Types);
    events.m_PayloadValid &= valid;
    if (valid)
    {
        events.m_Types[events.m_Count++] = ((const dmEngine::GraphicsContextEvent*)data)->m_Type;
    }
}

static void EngineEvent(dmExtension::Params* params, dmhash_t event_id, const void* data, uint32_t data_size)
{
    if (event_id == dmEngine::EVENT_GRAPHICS_CONTEXT && g_ObserveGraphicsContextEvents)
    {
        RecordGraphicsContextEvent(data, data_size);
        return;
    }
    if (!g_ObserveEngineEvents)
    {
        return;
    }
    if (event_id == dmEngine::EVENT_STATE)
    {
        bool valid = data && data_size == sizeof(dmEngine::StateEvent);
        g_EngineEvents.m_PayloadValid &= valid;
        if (!valid)
        {
            return;
        }
        const dmEngine::StateEvent* event = (const dmEngine::StateEvent*)data;
        HContextRegistry registry = dmExtension::ParamsGetContextRegistry(params);
        dmEngine::HEngine engine = (dmEngine::HEngine)ContextRegistryGet(registry, ENGINE_CONTEXT_NAME);
        g_EngineEvents.m_PayloadValid &= engine == g_EngineEvents.m_Engine;
        HWindow window = dmEngine::GetWindow(engine);
        g_EngineEvents.m_WindowAccessorValid &= window == g_EngineEvents.m_Engine->m_Window;
        if (event->m_State == dmEngine::STATE_INITIALIZED)
        {
            ++g_EngineEvents.m_Initialized;
            g_EngineEvents.m_InitializedContexts = params->m_L && params->m_ResourceFactory;
        }
        else if (event->m_State == dmEngine::STATE_DELETE_BEGIN)
        {
            ++g_EngineEvents.m_Deleted;
            g_EngineEvents.m_DeletedBeforeFinalize = g_EngineEvents.m_Finalized == 0;
            g_EngineEvents.m_DeletedContexts = params->m_L && params->m_ResourceFactory &&
                                               g_EngineEvents.m_Engine->m_RenderContext && g_EngineEvents.m_Engine->m_HidContext;
            dmhash_t collection_path;
            g_EngineEvents.m_CollectionAliveAtDelete = g_EngineEvents.m_Engine->m_MainCollectionResource &&
                                                       ResourceGetPath(params->m_ResourceFactory, g_EngineEvents.m_Engine->m_MainCollectionResource, &collection_path) == RESOURCE_RESULT_OK;
        }
    }
    else if (event_id == dmEngine::EVENT_WINDOW)
    {
        bool valid = data && data_size == sizeof(dmEngine::WindowEvent);
        g_EngineEvents.m_PayloadValid &= valid;
        if (!valid)
        {
            return;
        }
        const dmEngine::WindowEvent* resized = (const dmEngine::WindowEvent*)data;
        if (resized->m_Type != dmEngine::WINDOW_EVENT_RESIZED)
        {
            return;
        }
        HContextRegistry registry = dmExtension::ParamsGetContextRegistry(params);
        dmEngine::HEngine engine = (dmEngine::HEngine)ContextRegistryGet(registry, ENGINE_CONTEXT_NAME);
        g_EngineEvents.m_PayloadValid &= engine == g_EngineEvents.m_Engine &&
                                         resized->m_Window == g_EngineEvents.m_Engine->m_Window;
        ++g_EngineEvents.m_Resized;
        g_EngineEvents.m_Width = resized->m_Data.m_Resized.m_Width;
        g_EngineEvents.m_Height = resized->m_Data.m_Resized.m_Height;
        if (engine->m_GuiContext)
        {
            uint32_t width, height;
            dmGui::GetPhysicalResolution(engine->m_GuiContext, width, height);
            g_EngineEvents.m_WindowStateApplied &= width == resized->m_Data.m_Resized.m_Width && height == resized->m_Data.m_Resized.m_Height;
        }
    }
}

static dmExtension::Result DeltaTimeTestLifecycle(dmExtension::Params*)
{
    return dmExtension::RESULT_OK;
}

static dmExtension::Result DeltaTimeTestUpdate(dmExtension::Params* params)
{
    float dt;
    if (!dmExtension::ParamsGetFloat(params, dmExtension::PARAM_DT, &dt))
    {
        g_ExtensionFloatLookupSucceeded = false;
        return dmExtension::RESULT_INIT_ERROR;
    }

    g_ExtensionTotalDT += dt;
    ++g_ExtensionUpdateCount;
    return dmExtension::RESULT_OK;
}

static dmExtension::Result DeltaTimeTestFinalize(dmExtension::Params*)
{
    if (g_ObserveEngineEvents)
    {
        ++g_EngineEvents.m_Finalized;
        // The window can still deliver resizes after input has been torn down.
        dmEngine::HEngine engine = g_EngineEvents.m_Engine;
        g_EngineEvents.m_InputClearedAtFinalize = engine->m_InputContext == 0;
        if (g_EngineEvents.m_InitSucceeded && g_EngineEvents.m_InputClearedAtFinalize)
        {
            uint32_t width = g_EngineEvents.m_Width;
            uint32_t height = g_EngineEvents.m_Height;
            dmPlatform::SetWindowSize(engine->m_Window, 0, 0);
            dmPlatform::SetWindowSize(engine->m_Window, width, height);
        }
    }
    return dmExtension::RESULT_OK;
}

static dmExtension::Result EngineEventAppFinalize(dmExtension::AppParams* params)
{
    if (g_ObserveEngineEvents)
    {
        HContextRegistry registry = dmExtension::AppParamsGetContextRegistry(params);
        g_EngineEvents.m_PayloadValid &= ContextRegistryGet(registry, ENGINE_CONTEXT_NAME) == g_EngineEvents.m_Engine;
        g_EngineEvents.m_WindowClearedAtAppFinalize = dmEngine::GetWindow(g_EngineEvents.m_Engine) == 0;
    }
    return dmExtension::RESULT_OK;
}

static dmExtension::Result RegisterDeltaTimeTest(dmExtension::HExtension extension)
{
    dmExtension::SetAppFinalizeFn(extension, EngineEventAppFinalize);
    dmExtension::SetInitializeFn(extension, DeltaTimeTestLifecycle);
    dmExtension::SetUpdateFn(extension, DeltaTimeTestUpdate);
    dmExtension::SetFinalizeFn(extension, DeltaTimeTestFinalize);
    dmExtension::SetEventFn(extension, EngineEvent);
    return dmExtension::RESULT_OK;
}

DM_DECLARE_EXTENSION(EngineDeltaTimeTestExt, RegisterDeltaTimeTest, 0);

struct ObservedInputAction
{
    dmhash_t              m_Id;
    float                 m_Value;
    dmInput::ActionSource m_Source;
    bool                  m_Pressed;
    bool                  m_Released;
    bool                  m_Repeated;
    uint32_t              m_GamepadIndex;
    dmhash_t              m_GamepadNameHash;
    bool                  m_GamepadConnected;
    bool                  m_GamepadDisconnected;
};

struct InputObservation
{
    uint32_t            m_Calls;
    uint32_t            m_Count;
    uint32_t            m_LuaCalls;
    ObservedInputAction m_Actions[8];
};

struct InputObserverContext
{
    dmEngine::HEngine m_Engine;
    lua_State*        m_L;
    InputObservation  m_Observers[2];
    bool              m_Valid;
    bool              m_ReloadInputBinding;
    uint32_t          m_InputBindingReloads;
};
static InputObserverContext* g_InputObserver = 0;

static uint32_t InputLuaCalls(lua_State* L)
{
    lua_getglobal(L, "input_observer_lua_calls");
    uint32_t calls = (uint32_t)lua_tointeger(L, -1);
    lua_pop(L, 1);
    return calls;
}

static void CaptureInput(dmExtension::Params* params, dmhash_t id, const void* data, uint32_t size, uint32_t observer)
{
    if (id != dmEngine::EVENT_INPUT_ACTIONS || !g_InputObserver)
    {
        return;
    }
    InputObserverContext* ctx = g_InputObserver;
    bool valid = data && size == sizeof(dmEngine::InputActionsEvent);
    ctx->m_Valid &= valid;
    if (!valid)
    {
        return;
    }
    const dmEngine::InputActionsEvent* event = (const dmEngine::InputActionsEvent*)data;
    HContextRegistry registry = dmExtension::ParamsGetContextRegistry(params);
    ctx->m_Valid &= ContextRegistryGet(registry, ENGINE_CONTEXT_NAME) == ctx->m_Engine &&
                    event->m_Input == ctx->m_Engine->m_InputContext && params->m_L == ctx->m_L &&
                    params->m_ResourceFactory == ctx->m_Engine->m_Factory;
    float dt = -1.0f;
    ctx->m_Valid &= dmExtension::ParamsGetFloat(params, dmExtension::PARAM_DT, &dt) && dt == 0.0f;
    if (!event->m_Input)
    {
        return;
    }
    InputObservation& seen = ctx->m_Observers[observer];
    ++seen.m_Calls;
    seen.m_Count = 0;
    seen.m_LuaCalls = InputLuaCalls(params->m_L);
    dmInput::ActionIterator iterator = dmInput::IterateActions(event->m_Input);
    while (dmInput::ActionIterateNext(&iterator))
    {
        uint32_t i = seen.m_Count++;
        if (i >= DM_ARRAY_SIZE(seen.m_Actions))
        {
            ctx->m_Valid = false;
            continue;
        }
        seen.m_Actions[i].m_Id = dmInput::ActionGetId(&iterator);
        seen.m_Actions[i].m_Value = dmInput::ActionGetValue(&iterator);
        seen.m_Actions[i].m_Source = dmInput::ActionGetSource(&iterator);
        seen.m_Actions[i].m_Pressed = dmInput::ActionIsPressed(&iterator);
        seen.m_Actions[i].m_Released = dmInput::ActionIsReleased(&iterator);
        seen.m_Actions[i].m_Repeated = dmInput::ActionIsRepeated(&iterator);
        seen.m_Actions[i].m_GamepadIndex = UINT32_MAX;
        dmInput::ActionGetGamepadIndex(&iterator, &seen.m_Actions[i].m_GamepadIndex);
        seen.m_Actions[i].m_GamepadNameHash = dmInput::ActionGetGamepadNameHash(&iterator);
        seen.m_Actions[i].m_GamepadConnected = dmInput::ActionIsGamepadConnected(&iterator);
        seen.m_Actions[i].m_GamepadDisconnected = dmInput::ActionIsGamepadDisconnected(&iterator);
    }
    ctx->m_Valid &= !dmInput::ActionIterateNext(&iterator);
    if (ctx->m_ReloadInputBinding)
    {
        ctx->m_ReloadInputBinding = false;
        dmInputDDF::InputBinding empty = {};
        dmInput::SetBinding(ctx->m_Engine->m_GameInputBinding, &empty);
        ++ctx->m_InputBindingReloads;
    }
}

static void ObserveInputFirst(dmExtension::Params* params, dmhash_t id, const void* data, uint32_t size)
{
    CaptureInput(params, id, data, size, 0);
}

static void ObserveInputSecond(dmExtension::Params* params, dmhash_t id, const void* data, uint32_t size)
{
    CaptureInput(params, id, data, size, 1);
}

static dmExtension::Result RegisterInputFirst(dmExtension::HExtension extension)
{
    dmExtension::SetEventFn(extension, ObserveInputFirst);
    return dmExtension::RESULT_OK;
}

static dmExtension::Result RegisterInputSecond(dmExtension::HExtension extension)
{
    dmExtension::SetEventFn(extension, ObserveInputSecond);
    return dmExtension::RESULT_OK;
}

DM_DECLARE_EXTENSION(EngineInputObserverTestExt, RegisterInputFirst, 0);
DM_DECLARE_EXTENSION(EngineInputObserverSecondTestExt, RegisterInputSecond, 0);

struct AppFinalizeBroadcastObservations
{
    uint32_t m_Received;
    bool     m_ContextsCleared;
    bool     m_LiveContextsValid;
    bool     m_ReceiverFinalized;
};

static AppFinalizeBroadcastObservations g_AppFinalizeBroadcast = {};
static bool g_ObserveAppFinalizeBroadcast = false;

static void AppFinalizeBroadcastEvent(dmExtension::Params* params, dmhash_t event_id, const void*, uint32_t data_size)
{
    if (!g_ObserveAppFinalizeBroadcast || event_id != dmHashString64("test.app_finalize"))
    {
        return;
    }

    ++g_AppFinalizeBroadcast.m_Received;
    HContextRegistry registry = dmExtension::ParamsGetContextRegistry(params);
    const char* destroyed_contexts[] = {
        GAMEOBJECT_CONTEXT_NAME, RENDER_CONTEXT_NAME, HID_CONTEXT_NAME,
        "guic", SCRIPT_CONTEXT_NAME, LUA_CONTEXT_NAME, "gui_scriptc",
        RESOURCE_FACTORY_CONTEXT_NAME, GRAPHICS_CONTEXT_NAME
    };
    for (uint32_t i = 0; i < DM_ARRAY_SIZE(destroyed_contexts); ++i)
    {
        g_AppFinalizeBroadcast.m_ContextsCleared &= ContextRegistryGet(registry, destroyed_contexts[i]) == 0;
    }
    g_AppFinalizeBroadcast.m_ContextsCleared &= params->m_L == 0 && params->m_ResourceFactory == 0;

    dmEngine::HEngine engine = (dmEngine::HEngine)ContextRegistryGet(registry, ENGINE_CONTEXT_NAME);
    g_AppFinalizeBroadcast.m_LiveContextsValid &= engine != 0 && params->m_ConfigFile != 0;
    g_AppFinalizeBroadcast.m_LiveContextsValid &= engine && dmEngine::GetWindow(engine) == 0;
    g_AppFinalizeBroadcast.m_LiveContextsValid &= params->m_ConfigFile == ContextRegistryGet(registry, CONFIGFILE_CONTEXT_NAME);
    g_AppFinalizeBroadcast.m_LiveContextsValid &= data_size == 0 && !g_AppFinalizeBroadcast.m_ReceiverFinalized;
}

static dmExtension::Result AppFinalizeBroadcastReceiver(dmExtension::AppParams*)
{
    if (g_ObserveAppFinalizeBroadcast)
    {
        g_AppFinalizeBroadcast.m_ReceiverFinalized = true;
    }
    return dmExtension::RESULT_OK;
}

static dmExtension::Result AppFinalizeBroadcastSender(dmExtension::AppParams* params)
{
    if (g_ObserveAppFinalizeBroadcast)
    {
        dmExtension::BroadcastEvent(dmExtension::AppParamsGetContextRegistry(params), dmHashString64("test.app_finalize"), 0, 0);
    }
    return dmExtension::RESULT_OK;
}

static dmExtension::Result RegisterAppFinalizeBroadcastReceiver(dmExtension::HExtension extension)
{
    dmExtension::SetEventFn(extension, AppFinalizeBroadcastEvent);
    dmExtension::SetAppFinalizeFn(extension, AppFinalizeBroadcastReceiver);
    return dmExtension::RESULT_OK;
}

static dmExtension::Result RegisterAppFinalizeBroadcastSender(dmExtension::HExtension extension)
{
    dmExtension::SetAppFinalizeFn(extension, AppFinalizeBroadcastSender);
    return dmExtension::RESULT_OK;
}

DM_DECLARE_EXTENSION(EngineAppFinalizeBroadcastReceiver, RegisterAppFinalizeBroadcastReceiver, 0);
DM_DECLARE_EXTENSION(EngineAppFinalizeBroadcastSender, RegisterAppFinalizeBroadcastSender, 0);

static void TestEngineInitialize(void* _ctx)
{
    InitializeTestEngine();
}

static void TestEngienFinalize(void* _ctx)
{
    dmEngineFinalize();
}

static bool g_ExitRequested = false;
static int  g_ExitCode = 0;

static dmEngine::HEngine TestEngineCreate(int argc, char** argv)
{
    g_ExitRequested = false;

    dmEngine::HEngine engine = dmEngineCreate(argc, argv);

    if (g_PreRun)
        g_PreRun(engine, g_TextCtx);

    return engine;
}

// Destroys the engine instance after finalizing each system
static void TestEngineDestroy(dmEngine::HEngine engine)
{
    if (g_PostRun)
        g_PostRun(engine, g_TextCtx);

    dmEngineDestroy(engine);
}

static dmEngine::UpdateResult TestEngineUpdate(dmEngine::HEngine engine)
{
    if (g_ExitRequested)
    {
        return dmEngine::RESULT_EXIT;
    }
    return dmEngineUpdate(engine);
}

static void TestEngineGetResult(dmEngine::HEngine engine, int* run_action, int* exit_code, int* argc, char*** argv)
{
    dmEngineGetResult(engine, run_action, exit_code, argc, argv);

    g_ExitRequested = true;
    g_ExitCode = *exit_code;
}

#if defined(DM_PLATFORM_IOS) || defined(__EMSCRIPTEN__)
// Unit tests drive lifecycle callbacks synchronously instead of yielding to the app event loop.
static int RunTestEngineLoop(const dmEngine::RunLoopParams* params)
{
    if (params->m_AppCreate)
        params->m_AppCreate(params->m_AppCtx);

    int argc = params->m_Argc;
    char** argv = params->m_Argv;
    int allocated_argc = 0;
    char** allocated_argv = 0;
    int exit_code = 0;
    dmEngine::HEngine engine = 0;
    dmEngine::UpdateResult result = dmEngine::RESULT_OK;
    while (dmEngine::RESULT_OK == result)
    {
        if (engine == 0)
        {
            engine = params->m_EngineCreate(argc, argv);
            if (!engine)
            {
                exit_code = 1;
                break;
            }
        }

        result = params->m_EngineUpdate(engine);

        if (dmEngine::RESULT_OK != result)
        {
            int run_action = 0;
            for (int i = 0; i < allocated_argc; ++i)
            {
                free(allocated_argv[i]);
            }
            free(allocated_argv);
            allocated_argv = 0;
            allocated_argc = 0;

            params->m_EngineGetResult(engine, &run_action, &exit_code, &argc, &argv);
            if (argv != params->m_Argv)
            {
                allocated_argv = argv;
                allocated_argc = argc;
            }

            params->m_EngineDestroy(engine);
            engine = 0;

            if (dmEngine::RESULT_REBOOT == result)
            {
                result = dmEngine::RESULT_OK;
            }
        }
    }

    if (params->m_AppDestroy)
        params->m_AppDestroy(params->m_AppCtx);

    for (int i = 0; i < allocated_argc; ++i)
    {
        free(allocated_argv[i]);
    }
    free(allocated_argv);

    return exit_code;
}
#endif

static int Launch(int argc, char* argv[], FPreRun pre_run, FPostRun post_run, void* context)
{
    g_PreRun = pre_run;
    g_PostRun = post_run;
    g_TextCtx = context;

    dmEngine::RunLoopParams params;
    params.m_Argc = argc;
    params.m_Argv = argv;
    params.m_AppCtx = 0;
    params.m_AppCreate = TestEngineInitialize;
    params.m_AppDestroy = TestEngienFinalize;
    params.m_EngineCreate = (dmEngine::EngineCreate)TestEngineCreate;
    params.m_EngineDestroy = (dmEngine::EngineDestroy)TestEngineDestroy;
    params.m_EngineUpdate = (dmEngine::EngineUpdate)TestEngineUpdate;
    params.m_EngineGetResult = (dmEngine::EngineGetResult)TestEngineGetResult;
#if defined(DM_PLATFORM_IOS) || defined(__EMSCRIPTEN__)
    return RunTestEngineLoop(&params);
#else
    return dmEngine::RunLoop(&params);
#endif
}

static ExtensionResult DatastoreAppInitialize(ExtensionAppParams* params)
{
    if (!g_DatastoreContextTest.m_Enabled)
    {
        return EXTENSION_RESULT_OK;
    }

    HContextRegistry  contexts = ExtensionAppParamsGetContextRegistry(params);
    HDataStoreContext store    = (HDataStoreContext)ContextRegistryGet(contexts, DATASTORE_CONTEXT_NAME);
    g_DatastoreContextTest.m_Store = store;
    if (!store)
    {
        return EXTENSION_RESULT_INIT_ERROR;
    }

    DataStoreFieldDesc field  = { dmHashString64("health"), DATASTORE_TYPE_NUMBER };
    DataStoreTableDesc table  = { dmHashString64("context_test"), 0, 0, &field, 1, sizeof(double) };
    double             health = 100.0;
    g_DatastoreContextTest.m_AppInitialize = DataStoreTableAdd(store, &table) == DATASTORE_RESULT_OK &&
                                             DataStoreRowCreate(store, table.m_Type, 0, 1, &health, &g_DatastoreContextTest.m_Row) == DATASTORE_RESULT_OK;
    return g_DatastoreContextTest.m_AppInitialize ? EXTENSION_RESULT_OK : EXTENSION_RESULT_INIT_ERROR;
}

static bool CheckDatastoreContext(HContextRegistry contexts)
{
    HDataStoreContext store  = (HDataStoreContext)ContextRegistryGet(contexts, DATASTORE_CONTEXT_NAME);
    double            health = 0.0;
    return store && store == g_DatastoreContextTest.m_Store &&
           DataStoreFieldGetNumber(store, g_DatastoreContextTest.m_Row, dmHashString64("health"), &health) == DATASTORE_RESULT_OK && health == 100.0;
}

static ExtensionResult DatastoreInitialize(ExtensionParams* params)
{
    if (g_DatastoreContextTest.m_Enabled)
    {
        g_DatastoreContextTest.m_Initialize = CheckDatastoreContext(ExtensionParamsGetContextRegistry(params));
    }
    return EXTENSION_RESULT_OK;
}

static ExtensionResult DatastoreFinalize(ExtensionParams* params)
{
    if (g_DatastoreContextTest.m_Enabled)
    {
        g_DatastoreContextTest.m_Finalize = CheckDatastoreContext(ExtensionParamsGetContextRegistry(params));
    }
    return EXTENSION_RESULT_OK;
}

static ExtensionResult DatastoreAppFinalize(ExtensionAppParams* params)
{
    if (g_DatastoreContextTest.m_Enabled)
    {
        g_DatastoreContextTest.m_AppFinalize = CheckDatastoreContext(ExtensionAppParamsGetContextRegistry(params)) &&
                                               DataStoreTableRemove(g_DatastoreContextTest.m_Store, dmHashString64("context_test")) == DATASTORE_RESULT_OK;
    }
    return EXTENSION_RESULT_OK;
}

DM_DECLARE_EXTENSION(TestDatastoreExtension, "TestDatastore", DatastoreAppInitialize, DatastoreAppFinalize, DatastoreInitialize, 0, 0, DatastoreFinalize)

static dmResource::Result StreamingResourceCreate(const dmResource::ResourceCreateParams*)
{
    return dmResource::RESULT_OK;
}

static dmResource::Result StreamingResourceDestroy(const dmResource::ResourceDestroyParams*)
{
    return dmResource::RESULT_OK;
}

struct StreamingResourceTypesParams
{
    uint32_t    m_RegisteredTypes;
    const char* m_Config;
    bool        m_ExpectedSuccess;
};

class StreamingResourceTypesTest : public jc_test_params_class<StreamingResourceTypesParams>
{
    protected:
    void SetUp() override
    {
        const char* config = GetParam().m_Config;
        ASSERT_EQ(dmConfigFile::RESULT_OK, dmConfigFile::LoadFromBuffer(config, strlen(config), 0, 0, &m_Config));
        dmResource::NewFactoryParams params;
        m_Factory = dmResource::NewFactory(&params, ".");
        ASSERT_NE((dmResource::HFactory)0, m_Factory);
    }

    void TearDown() override
    {
        dmResource::DeleteFactory(m_Factory);
        dmConfigFile::Delete(m_Config);
    }

    dmResource::HFactory  m_Factory;
    dmConfigFile::HConfig m_Config;
};

// Streaming setup succeeds when disabled or any Ogg, WAV or Opus format is registered (#13841).
TEST_P(StreamingResourceTypesTest, Setup)
{
    const StreamingResourceTypesParams& params = GetParam();
    const char* extensions[] = { "oggc", "wavc", "opusc" };
    for (uint32_t i = 0; i < DM_ARRAY_SIZE(extensions); ++i)
    {
        if (params.m_RegisteredTypes & (1u << i))
        {
            ASSERT_EQ(dmResource::RESULT_OK, dmResource::RegisterType(m_Factory, extensions[i], 0, 0, StreamingResourceCreate, 0, StreamingResourceDestroy, 0));
        }
    }

    EXPECT_EQ(params.m_ExpectedSuccess, dmEngine::SetupStreamingResourceTypes(m_Factory, m_Config));
}

static StreamingResourceTypesParams streaming_resource_types_params[] = {
    { 0, "[sound]\nstream_enabled = 1\nstream_preload_size = 4096\n", false },
    { 1, "[sound]\nstream_enabled = 1\nstream_preload_size = 4096\n", true },
    { 2, "[sound]\nstream_enabled = 1\nstream_preload_size = 4096\n", true },
    { 3, "[sound]\nstream_enabled = 1\nstream_preload_size = 4096\n", true },
    { 4, "[sound]\nstream_enabled = 1\nstream_preload_size = 4096\n", true },
    { 5, "[sound]\nstream_enabled = 1\nstream_preload_size = 4096\n", true },
    { 6, "[sound]\nstream_enabled = 1\nstream_preload_size = 4096\n", true },
    { 7, "[sound]\nstream_enabled = 1\nstream_preload_size = 4096\n", true },
    { 7, "[sound]\nstream_enabled = 1\n", true },
    { 0, "[sound]\nstream_enabled = 0\nstream_preload_size = 4096\n", true },
    { 7, "[sound]\nstream_enabled = 0\nstream_preload_size = 4096\n", true },
    { 0, "", true },
    { 7, "", true },
};
INSTANTIATE_TEST_CASE_P(SoundStreaming, StreamingResourceTypesTest, jc_test_values_in(streaming_resource_types_params));

// Repeated New/Init lifecycles must reinstall the adapter cleared by engine finalization.
TEST_F(EngineTest, GraphicsAdapterReinstalledAfterFinalize)
{
    char project_path[256];
    const char* argv[] = {
        "test_engine",
        "--config=dmengine.unload_builtins=0",
        "--config=bootstrap.main_collection=/text_input/text_input.collectionc",
        "--config=input.game_binding=/text_input/text_input.input_bindingc",
        MAKE_PATH(project_path, "/game.projectc")
    };
    for (uint32_t i = 0; i < 2; ++i)
    {
        InitializeTestEngine();
        ASSERT_EQ(dmGraphics::ADAPTER_FAMILY_NULL, dmGraphics::GetInstalledAdapterFamily());
        dmEngine::HEngine engine = dmEngine::New(0);
        bool initialized = dmEngine::Init(engine, DM_ARRAY_SIZE(argv), (char**) argv, true);
        bool has_graphics_context = engine->m_GraphicsContext != 0;
        dmEngine::Delete(engine);
        dmEngineFinalize();

        ASSERT_TRUE(initialized);
        ASSERT_TRUE(has_graphics_context);
        ASSERT_EQ(dmGraphics::ADAPTER_FAMILY_NONE, dmGraphics::GetInstalledAdapterFamily());
    }
}

// The same engine-owned datastore is usable throughout the extension lifecycle, including app finalization.
TEST_F(EngineTest, DatastoreContext)
{
    memset(&g_DatastoreContextTest, 0, sizeof(g_DatastoreContextTest));
    g_DatastoreContextTest.m_Enabled = true;
    char        project_path[256];
    const char* argv[] = { "test_engine", "--config=dmengine.unload_builtins=0", "--config=engine.datastore=1", MAKE_PATH(project_path, "/game.projectc") };
    int         result = Launch(DM_ARRAY_SIZE(argv), (char**)argv, 0, 0, 0);
    g_DatastoreContextTest.m_Enabled = false;

    ASSERT_EQ(0, result);
    ASSERT_TRUE(g_DatastoreContextTest.m_AppInitialize);
    ASSERT_TRUE(g_DatastoreContextTest.m_Initialize);
    ASSERT_TRUE(g_DatastoreContextTest.m_Finalize);
    ASSERT_TRUE(g_DatastoreContextTest.m_AppFinalize);
}

static void PreRunDatastoreDisabled(dmEngine::HEngine engine, void* context)
{
    ASSERT_NE((dmEngine::HEngine)0, engine);
    EXPECT_EQ((HDataStoreContext)0, engine->m_DataStore);
    EXPECT_EQ((HJobContext)0, engine->m_DataStoreJobs);
    EXPECT_EQ((void*)0, ContextRegistryGet(engine->m_ContextRegistry, DATASTORE_CONTEXT_NAME));
}

// Default startup leaves the experimental datastore and its worker context absent.
TEST_F(EngineTest, DatastoreDisabledByDefault)
{
    char        project_path[256];
    const char* argv[] = { "test_engine", "--config=dmengine.unload_builtins=0", MAKE_PATH(project_path, "/game.projectc") };
    ASSERT_EQ(0, Launch(DM_ARRAY_SIZE(argv), (char**)argv, PreRunDatastoreDisabled, 0, 0));
}

// Disabling the datastore omits its context and workers while allowing the
// normal frame loop and extension shutdown to complete without a store.
TEST_F(EngineTest, DatastoreDisabled)
{
    char        project_path[256];
    const char* argv[] = { "test_engine", "--config=dmengine.unload_builtins=0", "--config=engine.datastore=0", MAKE_PATH(project_path, "/game.projectc") };
    ASSERT_EQ(0, Launch(DM_ARRAY_SIZE(argv), (char**)argv, PreRunDatastoreDisabled, 0, 0));
}

static void UpdateScheduledHealth(HDataStoreQuery query, uint32_t first, uint32_t num_rows, void* context)
{
    DatastoreScheduleTest* state = (DatastoreScheduleTest*)context;
    ++state->m_Calls;
    DataStoreIterator it = DataStoreQueryIterRange(query, first, num_rows);
    while (DataStoreIterNext(&it))
    {
        DataStoreRowIterator rows = DataStoreIterRows(&it);
        while (DataStoreRowIterNext(&rows))
        {
            *DataStoreRowIterGetNumberMutable(&rows, state->m_Field) += 1.0;
        }
    }
}

static void ReadScheduledHealth(HDataStoreQuery query, uint32_t first, uint32_t num_rows, void* context)
{
    DatastoreScheduleTest* state = (DatastoreScheduleTest*)context;
    DataStoreIterator      it    = DataStoreQueryIterRange(query, first, num_rows);
    while (DataStoreIterNext(&it))
    {
        DataStoreRowIterator rows = DataStoreIterRows(&it);
        while (DataStoreRowIterNext(&rows))
        {
            state->m_Observed = *DataStoreRowIterGetNumber(&rows, state->m_Field);
        }
    }
}

static void UnexpectedScheduledUpdate(HDataStoreQuery query, uint32_t first, uint32_t num_rows, void* context)
{
    ++((DatastoreScheduleTest*)context)->m_UnexpectedCalls;
}

static void ReadScheduledPostUpdate(HDataStoreQuery query, uint32_t first, uint32_t num_rows, void* context)
{
    DatastoreScheduleTest* state = (DatastoreScheduleTest*)context;
    ++state->m_PostCalls;
    state->m_Valid &= state->m_Checks == state->m_PostCalls;
    DataStoreIterator it = DataStoreQueryIterRange(query, first, num_rows);
    while (DataStoreIterNext(&it))
    {
        DataStoreRowIterator rows = DataStoreIterRows(&it);
        while (DataStoreRowIterNext(&rows))
        {
            state->m_PostObserved = *DataStoreRowIterGetNumber(&rows, state->m_Field);
        }
    }
    state->m_Valid &= state->m_PostObserved == 100.0 + 10.0 * state->m_Checks;
}

static void CountScheduledStartup(HDataStoreQuery query, uint32_t first, uint32_t num_rows, void* context)
{
    ++((DatastoreScheduleTest*)context)->m_StartupCalls;
}

static int CheckScheduledUpdate(lua_State* L)
{
    DatastoreScheduleTest* state = (DatastoreScheduleTest*)lua_touserdata(L, lua_upvalueindex(1));
    uint32_t               frame = (uint32_t)luaL_checkinteger(L, 1);
    if (frame == 0)
    {
        state->m_Input = true;
        state->m_Valid &= DataStoreFieldSetNumber(state->m_Store, state->m_Row, dmHashString64("health"), 100.0) == DATASTORE_RESULT_OK;
        return 0;
    }

    double health = 0.0;
    state->m_Valid &= DataStoreFieldGetNumber(state->m_Store, state->m_Row, dmHashString64("health"), &health) == DATASTORE_RESULT_OK;
    state->m_Valid &= state->m_Input && state->m_Calls == frame && health == 101.0 + 10.0 * (frame - 1) && state->m_Observed == health;
    state->m_Valid &= state->m_PostCalls == frame - 1 && state->m_StartupCalls == frame;
    ++state->m_Checks;
    return 0;
}

static int CheckScheduledLateUpdate(lua_State* L)
{
    DatastoreScheduleTest* state = (DatastoreScheduleTest*)lua_touserdata(L, lua_upvalueindex(1));
    uint32_t               frame = (uint32_t)luaL_checkinteger(L, 1);
    state->m_Valid &= state->m_Checks == frame && state->m_PostCalls == frame - 1;
    state->m_Valid &= DataStoreFieldSetNumber(state->m_Store, state->m_Row, dmHashString64("health"), 100.0 + 10.0 * frame) == DATASTORE_RESULT_OK;
    return 0;
}

static int32_t BlockDatastoreStreamingJob(HJobContext, HJob, void* context, void*)
{
    DatastoreStreamingGate* gate = (DatastoreStreamingGate*)context;
    DM_MUTEX_SCOPED_LOCK(gate->m_Mutex);
    gate->m_Started = true;
    dmConditionVariable::Signal(gate->m_Condition);
    while (!gate->m_Release)
    {
        dmConditionVariable::Wait(gate->m_Condition, gate->m_Mutex);
    }
    return 0;
}

static void CompleteDatastoreStreamingJob(HJobContext, HJob, JobSystemStatus status, void* context, void*, int32_t)
{
    EXPECT_EQ(JOBSYSTEM_STATUS_FINISHED, status);
    ((DatastoreStreamingGate*)context)->m_Complete = true;
}

static void TestDatastoreUpdateStages(bool threaded, bool block_streaming)
{
    InitializeTestEngine();
    dmEngine::HEngine engine = dmEngine::New(0);
    char              project_path[256];
    const char*       argv[] = {
        "test_engine",
        "--config=dmengine.unload_builtins=0",
        "--config=engine.datastore=1",
        "--config=bootstrap.main_collection=/datastore/pre_update.collectionc",
        "--config=input.game_binding=/text_input/text_input.input_bindingc",
        MAKE_PATH(project_path, "/game.projectc")
    };
    bool initialized = dmEngine::Init(engine, DM_ARRAY_SIZE(argv), (char**)argv, true);
    if (!initialized)
    {
        dmEngine::Delete(engine);
        dmEngineFinalize();
    }
    ASSERT_TRUE(initialized);

    HJobContext original_jobs = engine->m_DataStoreJobs;
    if (!threaded)
    {
        JobSystemCreateParams jobs = { "DSTest", 0 };
        engine->m_DataStoreJobs = JobSystemCreate(&jobs);
    }

    HDataStoreContext  store = engine->m_DataStore;
    DataStoreFieldDesc field = { dmHashString64("health"), DATASTORE_TYPE_NUMBER };
    DataStoreTableDesc table = { dmHashString64("scheduled_health"), 0, 0, &field, 1, sizeof(double) };
    ASSERT_EQ(DATASTORE_RESULT_OK, DataStoreTableAdd(store, &table));
    double                health = 0.0;
    DatastoreScheduleTest state = {};
    state.m_Store = store;
    state.m_Valid = true;
    ASSERT_EQ(DATASTORE_RESULT_OK, DataStoreRowCreate(store, table.m_Type, 0, 1, &health, &state.m_Row));
    DataStoreQueryDesc desc = {};
    desc.m_Items[0] = DataStoreField("health", DATASTORE_TYPE_NUMBER, DATASTORE_FIELD_MUTABLE);
    HDataStoreQuery query;
    ASSERT_EQ(DATASTORE_RESULT_OK, DataStoreQueryCreate(store, &desc, &query));
    state.m_Field = DataStoreQueryFindField(query, &desc.m_Items[0]);

    DataStoreEventDesc custom_event = { dmHashString64("test.manual_update") };
    ASSERT_EQ(DATASTORE_RESULT_OK, DataStoreEventAdd(store, &custom_event));
    DataStoreSystemDesc functions[] = {
        { dmHashString64("test.heal"), { DATASTORE_EVENT_GAMEOBJECT_PRE_UPDATE }, query, UpdateScheduledHealth, &state },
        { dmHashString64("test.read"), { dmHashString64("test.heal") }, query, ReadScheduledHealth, &state },
        { dmHashString64("test.post"), { DATASTORE_EVENT_GAMEOBJECT_POST_UPDATE, dmHashString64("test.read") }, query, ReadScheduledPostUpdate, &state },
        { dmHashString64("test.startup"), {}, query, CountScheduledStartup, &state },
        { dmHashString64("test.manual"), { dmHashString64("test.manual_update") }, query, UnexpectedScheduledUpdate, &state }
    };
    for (uint32_t i = 0; i < DM_ARRAY_SIZE(functions); ++i)
    {
        ASSERT_EQ(DATASTORE_RESULT_OK, DataStoreFunctionAdd(store, &functions[i]));
    }

    lua_State* L = dmScript::GetLuaState(engine->m_ScriptContext);
    lua_pushlightuserdata(L, &state);
    lua_pushcclosure(L, CheckScheduledUpdate, 1);
    lua_setglobal(L, "check_datastore_update");
    lua_pushlightuserdata(L, &state);
    lua_pushcclosure(L, CheckScheduledLateUpdate, 1);
    lua_setglobal(L, "check_datastore_late_update");

    DatastoreStreamingGate gate = {};
    if (block_streaming)
    {
        gate.m_Mutex = dmMutex::New();
        gate.m_Condition = dmConditionVariable::New();
        Job  job = { BlockDatastoreStreamingJob, CompleteDatastoreStreamingJob, &gate };
        HJob handle = JobSystemCreateJob(engine->m_JobThreadContext, &job);
        ASSERT_EQ(JOBSYSTEM_RESULT_OK, JobSystemPushJob(engine->m_JobThreadContext, handle));
        DM_MUTEX_SCOPED_LOCK(gate.m_Mutex);
        while (!gate.m_Started)
        {
            dmConditionVariable::Wait(gate.m_Condition, gate.m_Mutex);
        }
    }

    dmHID::AddKeyboardChar(engine->m_HidContext, 'A');
    for (uint32_t i = 0; i < 3; ++i)
    {
        dmEngine::Step(engine);
    }

    if (block_streaming)
    {
        EXPECT_FALSE(gate.m_Complete);
        EXPECT_EQ(3U, state.m_Calls);
        {
            DM_MUTEX_SCOPED_LOCK(gate.m_Mutex);
            gate.m_Release = true;
            dmConditionVariable::Signal(gate.m_Condition);
        }
        while (!gate.m_Complete)
        {
            JobSystemUpdate(engine->m_JobThreadContext, 0);
        }
        dmConditionVariable::Delete(gate.m_Condition);
        dmMutex::Delete(gate.m_Mutex);
    }

    // Successful removal also verifies the engine ended the schedule and released queries.
    for (uint32_t i = 0; i < DM_ARRAY_SIZE(functions); ++i)
    {
        ASSERT_EQ(DATASTORE_RESULT_OK, DataStoreFunctionRemove(store, functions[i].m_Name));
    }
    ASSERT_EQ(DATASTORE_RESULT_OK, DataStoreEventRemove(store, custom_event.m_Name));
    ASSERT_EQ(DATASTORE_RESULT_OK, DataStoreQueryDestroy(query));
    ASSERT_EQ(DATASTORE_RESULT_OK, DataStoreTableRemove(store, table.m_Type));
    if (!threaded)
    {
        JobSystemDestroy(engine->m_DataStoreJobs);
        engine->m_DataStoreJobs = original_jobs;
    }
    dmEngine::Delete(engine);
    dmEngineFinalize();

    ASSERT_TRUE(state.m_Valid);
    ASSERT_EQ(3U, state.m_Calls);
    ASSERT_EQ(3U, state.m_PostCalls);
    ASSERT_EQ(3U, state.m_StartupCalls);
    ASSERT_EQ(130.0, state.m_PostObserved);
    ASSERT_EQ(3U, state.m_Checks);
    ASSERT_EQ(0U, state.m_UnexpectedCalls);
}

// Input, pre-update jobs, scripts/late updates and post-update jobs run in order,
// exactly once per frame, including callbacks without event dependencies.
TEST_F(EngineTest, DatastoreUpdateStagesWithoutWorkers)
{
    TestDatastoreUpdateStages(false, false);
}

// Both worker stages finish before the next engine phase; post-update dependencies
// retain pre-update completions and custom unsignaled events cannot stall the frame.
TEST_F(EngineTest, DatastoreUpdateStagesWithWorkers)
{
    TestDatastoreUpdateStages(true, false);
}

#if defined(DM_HAS_THREADS)
// A blocked resource worker must not delay scheduled queries or component updates.
// Completion signals, rather than elapsed time, prove the queues are independent.
TEST_F(EngineTest, DatastorePreUpdateWhileStreamingBlocked)
{
    TestDatastoreUpdateStages(true, true);
}
#endif

static void PreRunTextInput(dmEngine::HEngine engine, void* context)
{
    (void) context;
    dmHID::AddKeyboardChar(engine->m_HidContext, 'A');
}

static void SetExpectedInputText(dmEngine::HEngine engine, const char* text, size_t size)
{
    lua_State* L = dmScript::GetLuaState(engine->m_ScriptContext);
    lua_pushlstring(L, text, size);
    lua_setglobal(L, "expected_input_text");
}

static void PreRunCountedTextInput(dmEngine::HEngine engine, void* context)
{
    dmGameObject::InputAction* action = (dmGameObject::InputAction*)context;
    SetExpectedInputText(engine, action->m_Text, action->m_Count);
    dmGameObject::HCollection collection = dmGameObject::ResCollectionGetCollection(engine->m_MainCollectionResource);
    ASSERT_EQ(dmGameObject::UPDATE_RESULT_OK, dmGameObject::DispatchInput(collection, action, 1));
}

static void PreRunFullKeyboardText(dmEngine::HEngine engine, void*)
{
    char text[dmHID::MAX_CHAR_COUNT];
    memset(text, 'A', sizeof(text));
    text[sizeof(text) - 2] = 'B';
    text[sizeof(text) - 1] = 'C';
    SetExpectedInputText(engine, text, sizeof(text) - 1);
    for (uint32_t i = 0; i < sizeof(text); ++i)
    {
        dmHID::AddKeyboardChar(engine->m_HidContext, text[i]);
    }
}

static int LaunchTextInput(FPreRun pre_run, void* context = 0)
{
    char project_path[256];
    const char* argv[] = {
        "test_engine",
        "--config=bootstrap.main_collection=/text_input/text_input.collectionc",
        "--config=input.game_binding=/text_input/text_input.input_bindingc",
        "--config=dmengine.unload_builtins=0",
        MAKE_PATH(project_path, "/game.projectc")
    };
    return Launch(DM_ARRAY_SIZE(argv), (char**)argv, pre_run, 0, context);
}

/*
 * TODO:
 * We should add watchdog support that exists the application after N frames or similar.
 */

TEST_F(EngineTest, TextInputActionFromHid)
{
    ASSERT_EQ(0, LaunchTextInput(PreRunTextInput));
}

// Both script types must preserve an embedded NUL and every byte of a full, unterminated native action.
TEST_F(EngineTest, TextInputActionUsesByteCount)
{
    dmGameObject::InputAction action;
    action.m_ActionId = dmHashString64("text");
    action.m_Source = dmHID::INPUT_SOURCE_TEXT;
    action.m_HasText = 1;

    const char embedded_nul[] = { 'A', '\0', 'B' };
    memcpy(action.m_Text, embedded_nul, sizeof(embedded_nul));
    action.m_Count = sizeof(embedded_nul);
    EXPECT_EQ(0, LaunchTextInput(PreRunCountedTextInput, &action));

    memset(action.m_Text, 'A', sizeof(action.m_Text));
    action.m_Text[sizeof(action.m_Text) - 1] = 'Z';
    action.m_Count = sizeof(action.m_Text);
    EXPECT_EQ(0, LaunchTextInput(PreRunCountedTextInput, &action));
}

// Both script types must receive exactly the stored text bytes when keyboard input fills the HID buffer.
TEST_F(EngineTest, TextInputActionFromFullHidBuffer)
{
    ASSERT_EQ(0, LaunchTextInput(PreRunFullKeyboardText));
}

#if defined(__EMSCRIPTEN__)
// Startup must print the console banner without browser globals, as required by Node 20 in CI.
TEST_F(EngineTest, ConsoleBannerWithoutNavigator)
{
    int navigator_removed = EM_ASM_INT({
        Module.testNavigatorDescriptor = Object.getOwnPropertyDescriptor(globalThis, 'navigator');
        delete globalThis.navigator;
        return typeof navigator === 'undefined';
    });

    char project_path[256];
    const char* argv[] = {"test_engine", "--config=html5.show_console_banner=1", "--config=bootstrap.main_collection=/text_input/text_input.collectionc", "--config=input.game_binding=/text_input/text_input.input_bindingc", "--config=dmengine.unload_builtins=0", MAKE_PATH(project_path, "/game.projectc")};
    int result = Launch(DM_ARRAY_SIZE(argv), (char**)argv, PreRunTextInput, 0, 0);

    EM_ASM({
        if (Module.testNavigatorDescriptor) {
            Object.defineProperty(globalThis, 'navigator', Module.testNavigatorDescriptor);
        }
        delete Module.testNavigatorDescriptor;
    });
    ASSERT_EQ(1, navigator_removed);
    ASSERT_EQ(0, result);
}
#endif

TEST_F(EngineTest, ProjectFail)
{
    char project_path[256];
    const char* argv[] = {"test_engine", MAKE_PATH(project_path, "/notexist.projectc")};
    ASSERT_NE(0, Launch(DM_ARRAY_SIZE(argv), (char**)argv, 0, 0, 0));

    ProfileFinalize(); // Making sure it is cleaned up
}

// Verify the development build gate selects inline startup or rejection at render-context
// creation, and both partial initialization and public engine creation clean up their contexts.
TEST_F(EngineTest, RenderExecutionBuildGateStartupCleanup)
{
#if defined(DM_THREADED_RENDERING) && DM_THREADED_RENDERING
    const bool expected_success = false;
#else
    const bool expected_success = true;
#endif
    char project_path[256];
    const char* argv[] = {
        "test_engine",
        "--config=dmengine.unload_builtins=0",
        "--config=bootstrap.main_collection=/text_input/text_input.collectionc",
        "--config=input.game_binding=/text_input/text_input.input_bindingc",
        MAKE_PATH(project_path, "/game.projectc"),
    };

    InitializeTestEngine();

    // Inspect a rejected partial initialization before Delete can clear its contexts.
    bool rejected_at_render_context = true;
    bool partial_graphics_cleaned = true;
    if (!expected_success)
    {
        dmEngine::HEngine partial = dmEngine::New(0);
        bool initialized = dmEngine::Init(partial, DM_ARRAY_SIZE(argv), (char**)argv, true);
        // Earlier startup failures must not masquerade as execution-mode rejection.
        rejected_at_render_context = !initialized && partial->m_Config && !partial->m_ConnectionAppMode && partial->m_Window &&
                                     partial->m_GraphicsContext && !partial->m_Factory && !partial->m_ScriptContext && !partial->m_RenderContext && !partial->m_GameSystem;
        dmEngine::Delete(partial);
        partial_graphics_cleaned = dmGraphics::GetInstalledContext() == 0;
    }

    // Exercise the public creation path too: it owns cleanup on initialization failure.
    dmEngine::HEngine engine = dmEngineCreate(DM_ARRAY_SIZE(argv), (char**)argv);
    bool created = engine != 0;
    dmRender::HRenderExecution execution = engine && engine->m_RenderContext ? dmRender::GetRenderExecution(engine->m_RenderContext) : 0;
    bool owns_all_roles = execution &&
        dmRender::IsRenderExecutionOwner(execution, dmRender::EXECUTION_OWNER_GAME) &&
        dmRender::IsRenderExecutionOwner(execution, dmRender::EXECUTION_OWNER_RENDER);
    bool has_game_system = engine && engine->m_GameSystem;

    if (engine)
        dmEngineDestroy(engine);

    bool graphics_cleaned = dmGraphics::GetInstalledContext() == 0;
    dmEngineFinalize();

    ASSERT_EQ(expected_success, created);
    ASSERT_TRUE(graphics_cleaned);
    ASSERT_TRUE(rejected_at_render_context);
    ASSERT_TRUE(partial_graphics_cleaned);
    if (expected_success)
    {
        ASSERT_TRUE(owns_all_roles);
        ASSERT_TRUE(has_game_system);
    }
}

// Completion state stays on the game owner; only the copied value reaches execution.
struct GraphicsServiceProbe
{
    uint32_t m_Completed;
    uint32_t m_Value;
    int32_t  m_Result;
};

static int32_t ExecuteGraphicsServiceProbe(dmGraphics::HContext graphics, void* payload, uint32_t size)
{
    EXPECT_NE((dmGraphics::HContext)0, graphics);
    EXPECT_EQ(sizeof(uint32_t), size);
    ++*(uint32_t*)payload;
    return 7;
}

static void CompleteGraphicsServiceProbe(void* context, int32_t result, const void* payload, uint32_t size)
{
    GraphicsServiceProbe* probe = (GraphicsServiceProbe*)context;
    ASSERT_EQ(sizeof(uint32_t), size);
    probe->m_Result = result;
    probe->m_Value = *(const uint32_t*)payload;
    ++probe->m_Completed;
}

static bool InitGraphicsServiceTestEngine(dmEngine::HEngine engine)
{
    char project_path[512];
    const char* argv[] = {
        "dmengine", "--config=bootstrap.main_collection=/render_script/main.collectionc",
        "--config=bootstrap.render=/render_script/default.renderc",
        "--config=dmengine.unload_builtins=0", MAKE_PATH(project_path, "/game.projectc")
    };
    return dmEngine::Init(engine, DM_ARRAY_SIZE(argv), (char**)argv, true);
}

// Set while the compatibility test runs a frame so the test extension's PreRender
// and PostRender hooks can check that Lua resource setters take effect immediately.
static lua_State* g_ResourceCompatibilityLua = 0;

static bool RunResourceCompatibilityScript(lua_State* L, const char* script)
{
    if (luaL_loadstring(L, script) != 0)
    {
        dmLogError("%s", lua_tostring(L, -1));
        lua_pop(L, 1);
        return false;
    }

    return dmScript::PCall(L, 0, 0) == 0;
}

static dmExtension::Result PreRenderMutationExtension(dmExtension::Params*)
{
    if (g_ResourceCompatibilityLua)
    {
        EXPECT_TRUE(RunResourceCompatibilityScript(g_ResourceCompatibilityLua, "require('resource_mutation.mutation').check('pre_render')"));
    }

    return dmExtension::RESULT_OK;
}

static dmExtension::Result PostRenderMutationExtension(dmExtension::Params*)
{
    if (g_ResourceCompatibilityLua)
    {
        EXPECT_TRUE(RunResourceCompatibilityScript(g_ResourceCompatibilityLua, "require('resource_mutation.mutation').check('post_render')"));
    }

    return dmExtension::RESULT_OK;
}

struct ExtensionCleanupProbe
{
    dmEngine::HEngine    m_Engine;
    GraphicsServiceProbe m_DeleteBegin;
    bool                 m_FinalizeCleanupComplete;
};

static ExtensionCleanupProbe* g_ExtensionCleanupProbe = 0;

static void EnqueueExtensionCleanup(uint32_t value, dmRender::FGraphicsTaskComplete complete, void* context)
{
    dmRender::GraphicsTask task = {};
    task.m_Execute = ExecuteGraphicsServiceProbe;
    task.m_Complete = complete;
    task.m_CompleteContext = context;
    task.m_Payload = &value;
    task.m_PayloadSize = sizeof(value);
    dmRender::HGraphicsService service = dmRender::GetGraphicsService(g_ExtensionCleanupProbe->m_Engine->m_RenderContext);
    EXPECT_EQ(dmRender::GRAPHICS_SERVICE_OK, dmRender::EnqueueGraphicsTask(service, task));
}

static void ExtensionCleanupEvent(dmExtension::Params*, dmhash_t event_id, const void* data, uint32_t)
{
    if (g_ExtensionCleanupProbe && event_id == dmEngine::EVENT_STATE &&
        ((const dmEngine::StateEvent*)data)->m_State == dmEngine::STATE_DELETE_BEGIN)
    {
        EnqueueExtensionCleanup(55, CompleteGraphicsServiceProbe, &g_ExtensionCleanupProbe->m_DeleteBegin);
    }
}

static void CompleteExtensionCleanup(void* context, int32_t result, const void*, uint32_t)
{
    ExtensionCleanupProbe* probe = (ExtensionCleanupProbe*)context;
    ASSERT_EQ(7, result);
    ASSERT_FALSE(dmRender::IsRendererInitialized(probe->m_Engine->m_RenderContext));
    ASSERT_NE((dmResource::HFactory)0, probe->m_Engine->m_Factory);
    probe->m_FinalizeCleanupComplete = true;
}

static dmExtension::Result FinalizeExtensionCleanup(dmExtension::Params* params)
{
    if (g_ExtensionCleanupProbe)
    {
        EXPECT_EQ(1u, g_ExtensionCleanupProbe->m_DeleteBegin.m_Completed);
        EXPECT_EQ((void*)0, ContextRegistryGet(dmExtension::ParamsGetContextRegistry(params), RENDER_CONTEXT_NAME));
        EnqueueExtensionCleanup(79, CompleteExtensionCleanup, g_ExtensionCleanupProbe);
    }
    return dmExtension::RESULT_OK;
}

static dmExtension::Result RegisterMutationTest(dmExtension::HExtension extension)
{
    dmExtension::SetPreRenderFn(extension, PreRenderMutationExtension);
    dmExtension::SetPostRenderFn(extension, PostRenderMutationExtension);
    dmExtension::SetEventFn(extension, ExtensionCleanupEvent);
    dmExtension::SetFinalizeFn(extension, FinalizeExtensionCleanup);
    return dmExtension::RESULT_OK;
}

DM_DECLARE_EXTENSION(EngineMutationTestExt, RegisterMutationTest, 0);

static GraphicsServiceProbe* g_GameSystemStartupProbe = 0;

static dmExtension::Result VerifyGameSystemStartup(dmExtension::Params* params)
{
    if (!g_GameSystemStartupProbe)
    {
        return dmExtension::RESULT_OK;
    }

    HContextRegistry registry = dmExtension::ParamsGetContextRegistry(params);
    dmEngine::HEngine engine = (dmEngine::HEngine)ContextRegistryGet(registry, ENGINE_CONTEXT_NAME);
    EXPECT_NE((dmGameSystem::HContext)0, engine->m_GameSystem);
    EXPECT_EQ(engine->m_RenderContext, ContextRegistryGet(registry, RENDER_CONTEXT_NAME));
    EXPECT_FALSE(dmRender::IsRendererInitialized(engine->m_RenderContext));
    EXPECT_EQ((dmInput::HContext)0, engine->m_InputContext);
    EXPECT_EQ(0u, dmGameObject::GetNumComponentTypes(engine->m_Register));

    uint32_t value = 41;
    dmRender::GraphicsTask task = {};
    task.m_Execute = ExecuteGraphicsServiceProbe;
    task.m_Complete = CompleteGraphicsServiceProbe;
    task.m_CompleteContext = g_GameSystemStartupProbe;
    task.m_Payload = &value;
    task.m_PayloadSize = sizeof(value);
    EXPECT_EQ(dmRender::GRAPHICS_SERVICE_OK, dmRender::EnqueueGraphicsTask(dmRender::GetGraphicsService(engine->m_RenderContext), task));
    EXPECT_EQ(0u, g_GameSystemStartupProbe->m_Completed);

    dmResource::RunFactoryService(engine->m_Factory);
    EXPECT_EQ(1u, g_GameSystemStartupProbe->m_Completed);
    EXPECT_EQ(42u, g_GameSystemStartupProbe->m_Value);
    return dmExtension::RESULT_OK;
}

static dmExtension::Result RegisterGameSystemStartupTest(dmExtension::HExtension extension)
{
    dmExtension::SetInitializeFn(extension, VerifyGameSystemStartup);
    return dmExtension::RESULT_OK;
}

DM_DECLARE_EXTENSION(GameSystemStartupTestExt, RegisterGameSystemStartupTest, 0);

#if defined(DM_HAS_THREADS)
// Carries factory hooks to a loader worker; joining the worker makes its result visible.
struct FactoryGraphicsHookProbe
{
    dmResource::HFactory m_Factory;
};

static void ServiceFactoryOnWorker(void* context)
{
    FactoryGraphicsHookProbe* probe = (FactoryGraphicsHookProbe*)context;
    dmResource::RunFactoryService(probe->m_Factory);
}

#endif

static void StartupRenderDispatch(const dmRender::RenderListDispatchParams&)
{
}

// Verify gamesys creation connects loading hooks without scripting/input/physics,
// and cleanup before Initialize leaves loading progress available to the factory.
// Neither loading nor frame-queue service hooks execute work while the context is lost.
TEST_F(EngineTest, GraphicsServiceBeforeRendererSetup)
{
    // This test creates graphics directly, without the engine's adapter setup.
    ASSERT_EQ(dmGraphics::RESULT_OK, dmGraphics::InstallAdapter(dmGraphics::ADAPTER_FAMILY_NULL));
    WindowCreateParams window_params;
    WindowCreateParamsInitialize(&window_params);
    window_params.m_Width = 16;
    window_params.m_Height = 16;
    HWindow window = dmPlatform::NewWindow();
    ASSERT_EQ(WINDOW_RESULT_OK, dmPlatform::OpenWindow(window, window_params));
    dmGraphics::ContextParams graphics_params;
    graphics_params.m_Window = window;
    graphics_params.m_Width = 16;
    graphics_params.m_Height = 16;
    dmGraphics::HContext graphics = dmGraphics::NewContext(graphics_params);
    ASSERT_NE((dmGraphics::HContext)0, graphics);

    dmRender::RenderContextParams render_params;
    dmRender::HRenderContext render = dmRender::NewRenderContext(graphics, render_params, dmRender::EXECUTION_MODE_INLINE, false);
    ASSERT_NE((dmRender::HRenderContext)0, render);
    ASSERT_FALSE(dmRender::IsRendererInitialized(render));
    dmMessage::HSocket socket;
    ASSERT_EQ(dmMessage::RESULT_OK, dmMessage::GetSocket(dmRender::RENDER_SOCKET_NAME, &socket));
    dmRender::HRenderItemDispatch dispatch = dmRender::RegisterRenderListDispatch(render, StartupRenderDispatch, 0, 0);
    ASSERT_NE(0u, dispatch);
    dmRender::HRenderItem item = dmRender::NewRenderItem(render, dispatch, 0);
    ASSERT_TRUE(dmRender::Enable(render, item, true));

    dmRender::HGraphicsService service = dmRender::GetGraphicsService(render);
    dmResource::NewFactoryParams factory_params;
    factory_params.m_Flags = RESOURCE_FACTORY_FLAGS_EMPTY;
    dmResource::HFactory factory = dmResource::NewFactory(&factory_params, ".");
    ASSERT_NE((dmResource::HFactory)0, factory);
    dmGameObject::HRegister component_register = dmGameObject::NewRegister();
    dmGameSystem::ContextParams gamesys_params;
    gamesys_params.m_Factory = factory;
    gamesys_params.m_Register = component_register;
    gamesys_params.m_RenderContext = render;
    dmGameSystem::HContext gamesys = dmGameSystem::NewContext(gamesys_params);
    ASSERT_NE((dmGameSystem::HContext)0, gamesys);
    ASSERT_EQ(0u, dmGameObject::GetNumComponentTypes(component_register));

    GraphicsServiceProbe probe = {};
    uint32_t value = 31;
    dmRender::GraphicsTask task = {};
    task.m_Execute = ExecuteGraphicsServiceProbe;
    task.m_Complete = CompleteGraphicsServiceProbe;
    task.m_CompleteContext = &probe;
    task.m_Payload = &value;
    task.m_PayloadSize = sizeof(value);
    ASSERT_EQ(dmRender::GRAPHICS_SERVICE_OK, dmRender::EnqueueGraphicsTask(service, task));
    value = 51;
    ASSERT_EQ(0u, probe.m_Completed);
#if defined(DM_HAS_THREADS)
    // Loader hooks on a worker must not execute graphics or deliver game callbacks.
    FactoryGraphicsHookProbe worker;
    worker.m_Factory = factory;
    dmThread::Thread thread = dmThread::New(ServiceFactoryOnWorker, 0x80000, &worker, "factory-service-test");
    dmThread::Join(thread);
    ASSERT_EQ(0u, probe.m_Completed);
#endif
    dmRender::OnContextEvent(render, dmRender::CONTEXT_LOST);
    dmResource::RunFactoryService(factory);
    ASSERT_TRUE(dmGameSystem::PostUpdate(gamesys, 0));
    ASSERT_EQ((uint64_t)0, dmRender::GetGraphicsServiceStatus(service).m_Executed);
    ASSERT_EQ(1u, probe.m_Completed);
    ASSERT_EQ(dmRender::GRAPHICS_SERVICE_CONTEXT_LOST, probe.m_Result);

    dmRender::OnContextEvent(render, dmRender::CONTEXT_RESTORED);
    ASSERT_TRUE(dmRender::IsRenderPaused(render));
    probe.m_Completed = 0;
    value = 31;
    ASSERT_EQ(dmRender::GRAPHICS_SERVICE_OK, dmRender::EnqueueGraphicsTask(service, task));
    value = 51;
    ASSERT_TRUE(dmGameSystem::PostUpdate(gamesys, 0));
    ASSERT_EQ((uint64_t)1, dmRender::GetGraphicsServiceStatus(service).m_Executed);
    ASSERT_EQ(0u, probe.m_Completed);
    dmResource::RunFactoryService(factory);
    ASSERT_EQ(1u, probe.m_Completed);
    ASSERT_EQ(7, probe.m_Result);
    ASSERT_EQ(32u, probe.m_Value);

    // No drawing state was ever created. Finalization must still drain requests,
    // while leaving the service usable for subsequent resource destruction.
    ASSERT_EQ(dmRender::GRAPHICS_SERVICE_OK, dmRender::EnqueueGraphicsTask(service, task));
    ASSERT_TRUE(dmGameSystem::Finalize(gamesys));
    ASSERT_EQ(2u, probe.m_Completed);
    dmRender::FinalizeRenderer(render, 0);
    ASSERT_EQ(2u, probe.m_Completed);
    ASSERT_EQ(dmMessage::RESULT_OK, dmMessage::GetSocket(dmRender::RENDER_SOCKET_NAME, &socket));
    ASSERT_TRUE(dmRender::DeleteRenderItem(render, item));
    // Leave the registration for context deletion to clean up, even without Lua.
    ASSERT_FALSE(dmRender::GetGraphicsServiceStatus(service).m_Stopping);
    ASSERT_EQ(dmRender::GRAPHICS_SERVICE_OK, dmRender::EnqueueGraphicsTask(service, task));
    dmResource::RunFactoryService(factory);
    ASSERT_EQ(3u, probe.m_Completed);
    dmGameObject::DeleteRegister(component_register);
    dmResource::DeleteFactory(factory);

    ASSERT_EQ(dmRender::GRAPHICS_SERVICE_OK, dmRender::EnqueueGraphicsTask(service, task));
    ASSERT_EQ(dmRender::RESULT_OK, dmRender::DeleteRenderContext(render, 0));
    ASSERT_EQ(4u, probe.m_Completed);
    ASSERT_EQ(52u, probe.m_Value);
    ASSERT_NE(dmMessage::RESULT_OK, dmMessage::GetSocket(dmRender::RENDER_SOCKET_NAME, &socket));
    ASSERT_EQ(graphics, dmGraphics::GetInstalledContext());
    dmGameSystem::DeleteContext(gamesys);
    dmGraphics::CloseWindow(graphics);
    dmGraphics::DeleteContext(graphics);
    dmPlatform::CloseWindow(window);
    dmPlatform::DeleteWindow(window);
    dmGraphics::Finalize();
}

// Verify engine startup creates gamesys and installs loading progress before
// extension Initialize, without moving built-in type registration earlier.
TEST_F(EngineTest, GameSystemReadyBeforeExtensions)
{
#if defined(DM_THREADED_RENDERING) && DM_THREADED_RENDERING
    SKIP(); // The development gate rejects startup before gamesys is created.
#endif
    InitializeTestEngine();
    dmEngine::HEngine engine = dmEngine::New(0);
    GraphicsServiceProbe probe = {};
    g_GameSystemStartupProbe = &probe;
    bool initialized = InitGraphicsServiceTestEngine(engine);
    g_GameSystemStartupProbe = 0;

    dmEngine::Delete(engine);
    bool graphics_cleaned = dmGraphics::GetInstalledContext() == 0;
    dmEngineFinalize();

    ASSERT_TRUE(initialized);
    ASSERT_EQ(1u, probe.m_Completed);
    ASSERT_EQ(42u, probe.m_Value);
    ASSERT_TRUE(graphics_cleaned);
    ASSERT_EQ(dmGraphics::ADAPTER_FAMILY_NONE, dmGraphics::GetInstalledAdapterFamily());
}

// Failure between render-context creation and Lua initialization must drain accepted
// work and delete the early context without finalizing drawing state that never existed.
TEST_F(EngineTest, EarlyRenderContextStartupCleanup)
{
#if defined(DM_THREADED_RENDERING) && DM_THREADED_RENDERING
    SKIP(); // The development gate rejects startup before a render context is created.
#endif
    InitializeTestEngine();
    dmEngine::HEngine engine = dmEngine::New(0);
    char project_path[512];
    const char* argv[] = {
        "dmengine", "--config=resource.uri=unsupported://render-startup-test",
        "--config=dmengine.unload_builtins=0", MAKE_PATH(project_path, "/game.projectc")
    };
    ASSERT_FALSE(dmEngine::Init(engine, DM_ARRAY_SIZE(argv), (char**)argv, true));
    ASSERT_NE((dmRender::HRenderContext)0, engine->m_RenderContext);
    ASSERT_FALSE(dmRender::IsRendererInitialized(engine->m_RenderContext));
    ASSERT_EQ((dmResource::HFactory)0, engine->m_Factory);
    ASSERT_EQ((dmScript::HContext)0, engine->m_ScriptContext);
    ASSERT_EQ((dmGameSystem::HContext)0, engine->m_GameSystem);

    GraphicsServiceProbe probe = {};
    uint32_t value = 17;
    dmRender::GraphicsTask task = {};
    task.m_Execute = ExecuteGraphicsServiceProbe;
    task.m_Complete = CompleteGraphicsServiceProbe;
    task.m_CompleteContext = &probe;
    task.m_Payload = &value;
    task.m_PayloadSize = sizeof(value);
    ASSERT_EQ(dmRender::GRAPHICS_SERVICE_OK, dmRender::EnqueueGraphicsTask(dmRender::GetGraphicsService(engine->m_RenderContext), task));

    dmEngine::Delete(engine);
    ASSERT_EQ(1u, probe.m_Completed);
    ASSERT_EQ(18u, probe.m_Value);
    ASSERT_EQ((dmGraphics::HContext)0, dmGraphics::GetInstalledContext());
    dmEngineFinalize();
}

// Verify service progress without simulation/presentation, and completion before engine teardown removes callback owners.
TEST_F(EngineTest, GraphicsServiceWithoutRenderFrames)
{
#if defined(DM_THREADED_RENDERING) && DM_THREADED_RENDERING
    SKIP(); // The development gate rejects production threaded startup.
#endif
    InitializeTestEngine();
    dmEngine::HEngine engine = dmEngine::New(0);
    ASSERT_TRUE(InitGraphicsServiceTestEngine(engine));
    dmRender::HGraphicsService service = dmRender::GetGraphicsService(engine->m_RenderContext);
    ASSERT_EQ(dmRender::GetRenderExecution(engine->m_RenderContext), dmRender::GetGraphicsServiceExecution(service));
    dmRender::SetRenderPause(engine->m_RenderContext, 1);

    GraphicsServiceProbe probe = {};
    uint32_t value = 41;
    dmRender::GraphicsTask task = {};
    task.m_Execute = ExecuteGraphicsServiceProbe;
    task.m_Complete = CompleteGraphicsServiceProbe;
    task.m_CompleteContext = &probe;
    task.m_Payload = &value;
    task.m_PayloadSize = sizeof(value);
    ASSERT_EQ(dmRender::GRAPHICS_SERVICE_OK, dmRender::EnqueueGraphicsTask(service, task));
    value = 99;
    ASSERT_EQ(0u, probe.m_Completed);

    uint32_t initial_frames = dmGraphics::TestGetBeginFrameCount(engine->m_GraphicsContext);
    uint32_t initial_flips = dmGraphics::TestGetFlipCount(engine->m_GraphicsContext);
    dmEngine::StepFrames(engine, 1.0f / 60.0f, 0);
    ASSERT_EQ(1u, probe.m_Completed);
    ASSERT_EQ(42u, probe.m_Value);
    ASSERT_EQ(initial_frames, dmGraphics::TestGetBeginFrameCount(engine->m_GraphicsContext));
    ASSERT_EQ(initial_flips, dmGraphics::TestGetFlipCount(engine->m_GraphicsContext));

    ASSERT_EQ(dmRender::GRAPHICS_SERVICE_OK, dmRender::EnqueueGraphicsTask(service, task));
    dmEngine::Delete(engine);
    ASSERT_EQ(2u, probe.m_Completed);
    ASSERT_EQ(100u, probe.m_Value);
    dmEngineFinalize();
}

// Stops a recurring producer on DELETE_BEGIN while keeping callback data alive until deletion returns.
struct GraphicsShutdownProbe
{
    dmRender::HGraphicsService m_Service;
    uint32_t                   m_Completed;
    uint8_t                    m_Stop : 1;
};

static GraphicsShutdownProbe* g_GraphicsShutdownProbe;

static void GraphicsShutdownEvent(dmExtension::Params*, dmhash_t event_id, const void* data, uint32_t)
{
    if (g_GraphicsShutdownProbe && event_id == dmEngine::EVENT_STATE &&
        ((const dmEngine::StateEvent*)data)->m_State == dmEngine::STATE_DELETE_BEGIN)
    {
        g_GraphicsShutdownProbe->m_Stop = true;
    }
}

static dmExtension::Result RegisterGraphicsShutdownTest(dmExtension::HExtension extension)
{
    dmExtension::SetEventFn(extension, GraphicsShutdownEvent);
    return dmExtension::RESULT_OK;
}

DM_DECLARE_EXTENSION(GraphicsShutdownTestExt, RegisterGraphicsShutdownTest, 0);

static void CompleteRecurringGraphics(void* context, int32_t result, const void* payload, uint32_t size)
{
    GraphicsShutdownProbe* probe = (GraphicsShutdownProbe*)context;
    EXPECT_EQ(7, result);
    ++probe->m_Completed;
    // Cap the chain so the old ordering fails the assertion rather than hanging.
    if (!probe->m_Stop && probe->m_Completed < 16)
    {
        dmRender::GraphicsTask task = {};
        task.m_Execute = ExecuteGraphicsServiceProbe;
        task.m_Complete = CompleteRecurringGraphics;
        task.m_CompleteContext = probe;
        task.m_Payload = payload;
        task.m_PayloadSize = size;
        EXPECT_EQ(dmRender::GRAPHICS_SERVICE_OK, dmRender::EnqueueGraphicsTask(probe->m_Service, task));
    }
}

// Shutdown notifies recurring producers before draining, so callbacks cannot postpone DELETE_BEGIN forever.
TEST_F(EngineTest, GraphicsShutdownStopsProducersBeforeDraining)
{
#if defined(DM_THREADED_RENDERING) && DM_THREADED_RENDERING
    SKIP(); // Production threaded startup is still gated.
#endif
    InitializeTestEngine();
    dmEngine::HEngine engine = dmEngine::New(0);
    ASSERT_TRUE(InitGraphicsServiceTestEngine(engine));
    GraphicsShutdownProbe probe = {};
    probe.m_Service = dmRender::GetGraphicsService(engine->m_RenderContext);
    g_GraphicsShutdownProbe = &probe;
    uint32_t value = 1;
    dmRender::GraphicsTask task = {};
    task.m_Execute = ExecuteGraphicsServiceProbe;
    task.m_Complete = CompleteRecurringGraphics;
    task.m_CompleteContext = &probe;
    task.m_Payload = &value;
    task.m_PayloadSize = sizeof(value);
    ASSERT_EQ(dmRender::GRAPHICS_SERVICE_OK, dmRender::EnqueueGraphicsTask(probe.m_Service, task));
    dmEngine::Delete(engine);
    g_GraphicsShutdownProbe = 0;
    ASSERT_TRUE(probe.m_Stop);
    ASSERT_EQ(1u, probe.m_Completed);
    dmEngineFinalize();
}

// Verify gamesys owns/configures the shared component/resource contexts, including cleanup after late startup failure.
TEST_F(EngineTest, GameSystemContextStartupCleanup)
{
#if defined(DM_THREADED_RENDERING) && DM_THREADED_RENDERING
    return; // The development gate rejects startup before gamesys is created.
#endif
    for (uint32_t attempt = 0; attempt < 2; ++attempt)
    {
        char project_path[256];
        const char* argv[] = {
            "test_engine",
            "--config=dmengine.unload_builtins=0",
            attempt == 0 ? "--config=bootstrap.main_collection=/text_input/text_input.collectionc" :
                           "--config=bootstrap.main_collection=/missing_gamesys_test.collectionc",
            "--config=input.game_binding=/text_input/text_input.input_bindingc",
            "--config=sprite.max_count=73",
            "--config=model.max_count=91",
            "--config=model.max_bone_matrix_texture_width=512",
            MAKE_PATH(project_path, "/game.projectc"),
        };

        InitializeTestEngine();
        dmEngine::HEngine engine = dmEngine::New(0);
        bool initialized = dmEngine::Init(engine, DM_ARRAY_SIZE(argv), (char**)argv, true);
        bool configured = false;
        HResourceType sprite_type = 0;
        HResourceType model_type = 0;
        if (engine->m_GameSystem &&
            dmResource::GetTypeFromExtension(engine->m_Factory, "spritec", &sprite_type) == dmResource::RESULT_OK &&
            dmResource::GetTypeFromExtension(engine->m_Factory, "modelc", &model_type) == dmResource::RESULT_OK)
        {
            dmGameObject::ComponentType* sprite = dmGameObject::FindComponentType(engine->m_Register, sprite_type, 0);
            dmGameObject::ComponentType* model = dmGameObject::FindComponentType(engine->m_Register, model_type, 0);
            if (sprite && model)
            {
                dmGameSystem::SpriteContext* sprite_context = (dmGameSystem::SpriteContext*)sprite->m_Context;
                dmGameSystem::ModelContext* model_context = (dmGameSystem::ModelContext*)model->m_Context;
                configured = sprite_context->m_MaxSpriteCount == 73 && model_context->m_MaxModelCount == 91 &&
                    model_context->m_MaxBoneMatrixTextureWidth == 512 &&
                    model_context->m_RenderContext == engine->m_RenderContext &&
                    model_context == ResourceTypeGetContext(model_type);
            }
        }

        dmEngine::Delete(engine);
        bool graphics_cleaned = dmGraphics::GetInstalledContext() == 0;
        dmEngineFinalize();

        ASSERT_EQ(attempt == 0, initialized);
        ASSERT_TRUE(configured);
        ASSERT_TRUE(graphics_cleaned);
    }
}

TEST_F(EngineTest, NonProjectLastArgumentDoesNotOverrideProjectFile)
{
    char resources_path[256];
    MAKE_PATH(resources_path, "/");

    const char* argv[] = {"test_engine", "foo", "notaprojectfile"};
    char project_file[256];
    ASSERT_TRUE(dmEngine::GetProjectFile(DM_ARRAY_SIZE(argv), (char**)argv, resources_path, project_file, sizeof(project_file)));

    char expected_project_file[256];
    MAKE_PATH(expected_project_file, "/game.projectc");
    ASSERT_STREQ(expected_project_file, project_file);
}

TEST_F(EngineTest, MissingProjectLastArgumentOverridesProjectFile)
{
    char resources_path[256];
    MAKE_PATH(resources_path, "/");

    char missing_project_file[256];
    MAKE_PATH(missing_project_file, "/notexist.projectc");
    const char* argv[] = {"test_engine", missing_project_file};
    char project_file[256];
    ASSERT_TRUE(dmEngine::GetProjectFile(DM_ARRAY_SIZE(argv), (char**)argv, resources_path, project_file, sizeof(project_file)));
    ASSERT_STREQ(missing_project_file, project_file);
}

static void PostRunFrameCount(dmEngine::HEngine engine, void* ctx)
{
    dmEngine::Stats stats;
    dmEngine::GetStats(engine, stats);
    *((uint32_t*) ctx) = stats.m_FrameCount;
}

static void PostRunGetStats(dmEngine::HEngine engine, void* stats)
{
    dmEngine::GetStats(engine, *((dmEngine::Stats*)stats));
}

TEST_F(EngineTest, Project)
{
    uint32_t frame_count = 0;
    char project_path[256];
    const char* argv[] = {"test_engine", "--config=dmengine.unload_builtins=0", MAKE_PATH(project_path, "/game.projectc")};
    ASSERT_EQ(0, Launch(DM_ARRAY_SIZE(argv), (char**)argv, 0, PostRunFrameCount, &frame_count));
    ASSERT_GT(frame_count, 5u);
}

#if (defined(__EMSCRIPTEN__) || !defined(DM_HAS_THREADS)) && defined(DM_SANITIZE_ADDRESS)
// Shutdown must release the shared job context on each engine restart.
TEST_F(EngineTest, JobContextReleasedOnShutdown)
{
    InitializeTestEngine();
    dmEngine::HEngine engine = dmEngine::New(0);
    ASSERT_EQ((HJobContext) 0, engine->m_JobThreadContext);

    char project_path[512];
    const char* argv[] = {"dmengine", "--config=dmengine.unload_builtins=0", MAKE_PATH(project_path, "/game.projectc")};
    ASSERT_TRUE(dmEngine::Init(engine, DM_ARRAY_SIZE(argv), (char**) argv, true));
    HJobContext job_context = engine->m_JobThreadContext;
    ASSERT_TRUE(__sanitizer_get_ownership(job_context));

    dmEngine::Delete(engine);
    int job_context_owned = __sanitizer_get_ownership(job_context);
    dmEngineFinalize();
    ASSERT_EQ(0, job_context_owned);
}
#endif

TEST_F(EngineTest, SharedLuaState)
{
    uint32_t frame_count = 0;
    char project_path[256];
    const char* argv[] = {"test_engine", "--config=dmengine.unload_builtins=0", "--config=factory.max_count=1024", "--config=sprite.max_count=1024", MAKE_PATH(project_path, "/game.projectc")};
    ASSERT_EQ(0, Launch(DM_ARRAY_SIZE(argv), (char**)argv, 0, PostRunFrameCount, &frame_count));
    ASSERT_GT(frame_count, 5u);
}

TEST_F(EngineTest, ArchiveNotFound)
{
    uint32_t frame_count = 0;
    char project_path[256];
    const char* argv[] = {"test_engine", "--config=resource.uri=arc:not_found.arc", MAKE_PATH(project_path, "/game.projectc")};
    Launch(DM_ARRAY_SIZE(argv), (char**)argv, 0, PostRunFrameCount, &frame_count);
}

TEST_F(EngineTest, GuiRenderCrash)
{
    uint32_t frame_count = 0;
    char project_path[256];
    const char* argv[] = {"test_engine", "--config=bootstrap.main_collection=/gui_render_crash/gui_render_crash.collectionc", "--config=dmengine.unload_builtins=0", MAKE_PATH(project_path, "/game.projectc")};
    ASSERT_EQ(0, Launch(DM_ARRAY_SIZE(argv), (char**)argv, 0, PostRunFrameCount, &frame_count));
    ASSERT_GT(frame_count, 5u);
}

TEST_F(EngineTest, GuiMaterialScriptFunctions)
{
    uint32_t frame_count = 0;
    char project_path[256];
    const char* argv[] = {"test_engine", "--config=bootstrap.main_collection=/gui/material_script_functions.collectionc", "--config=dmengine.unload_builtins=0", MAKE_PATH(project_path, "/game.projectc")};
    ASSERT_EQ(0, Launch(DM_ARRAY_SIZE(argv), (char**)argv, 0, PostRunFrameCount, &frame_count));
    ASSERT_EQ(frame_count, 1u);
}

TEST_F(EngineTest, CrossScriptMessaging)
{
    uint32_t frame_count = 0;
    char project_path[256];
    // see cross_script_messaging.ini and look for cross_script_messaging.ini in wscript
    const char* argv[] = {"test_engine", "--config=bootstrap.main_collection=/cross_script_messaging/main.collectionc", "--config=bootstrap.render=/cross_script_messaging/default.renderc", "--config=dmengine.unload_builtins=0", MAKE_PATH(project_path, "/game.projectc")};
    ASSERT_EQ(0, Launch(DM_ARRAY_SIZE(argv), (char**)argv, 0, PostRunFrameCount, &frame_count));
    ASSERT_EQ(frame_count, 1u);
}

TEST_F(EngineTest, RenderScript)
{
    uint32_t frame_count = 0;
    char project_path[256];
    // see render_script.ini and look for render_script.ini in wscript
    const char* argv[] = { "test_engine", "--config=bootstrap.main_collection=/render_script/main.collectionc", "--config=bootstrap.render=/render_script/default.renderc", "--config=dmengine.unload_builtins=0", MAKE_PATH(project_path, "/game.projectc") };
    ASSERT_EQ(0, Launch(DM_ARRAY_SIZE(argv), (char**)argv, 0, PostRunFrameCount, &frame_count));
    ASSERT_EQ(frame_count, 1u);
}

struct InlineGraphicsProbe
{
    dmGraphics::HContext m_Graphics;
    uint32_t             m_Calls;
    uint32_t             m_ActiveFrameCalls;
};

// Model a Lua-exposed extension that issues graphics work directly from render update.
static int DrawFromRenderScript(lua_State* L)
{
    InlineGraphicsProbe* probe = (InlineGraphicsProbe*)lua_touserdata(L, lua_upvalueindex(1));
    dmGraphics::NullContext* graphics = (dmGraphics::NullContext*)probe->m_Graphics;
    ++probe->m_Calls;
    if (graphics->m_BeginFrameCount == graphics->m_FlipCount + 1)
    {
        ++probe->m_ActiveFrameCalls;
    }
    dmGraphics::Clear(probe->m_Graphics, dmGraphics::BUFFER_TYPE_COLOR0_BIT, 17, 0, 0, 255, 1.0f, 0);
    return 0;
}

// Verify inline Lua graphics calls run inside exactly one graphics frame, including recording failure and recovery.
TEST_F(EngineTest, RenderScriptGraphicsFrameBoundary)
{
    InitializeTestEngine();
    dmEngine::HEngine engine = dmEngine::New(0);
    char project_path[512];
    const char* argv[] = {
        "dmengine",
        "--config=bootstrap.main_collection=/render_script/main.collectionc",
        "--config=bootstrap.render=/render_script/default.renderc",
        "--config=dmengine.unload_builtins=0",
        MAKE_PATH(project_path, "/game.projectc")
    };
    ASSERT_TRUE(dmEngine::Init(engine, DM_ARRAY_SIZE(argv), (char**)argv, true));

    InlineGraphicsProbe probe = {};
    probe.m_Graphics = engine->m_GraphicsContext;
    lua_State* L = dmScript::GetLuaState(dmRender::GetScriptContext(engine->m_RenderContext));
    lua_pushlightuserdata(L, &probe);
    lua_pushcclosure(L, DrawFromRenderScript, 1);
    lua_setglobal(L, "draw_from_extension");

    const char* script =
        "function update(self)\n"
        "    self.frame = (self.frame or 0) + 1\n"
        "    draw_from_extension()\n"
        "    render.clear({[graphics.BUFFER_TYPE_COLOR0_BIT] = vmath.vector4(0, 1, 0, 1)})\n"
        "    if self.frame == 2 then error('intentional recording failure') end\n"
        "end\n";
    dmLuaDDF::LuaSource source = {};
    source.m_Script.m_Data = (uint8_t*)script;
    source.m_Script.m_Count = strlen(script);
    source.m_Bytecode.m_Data = (uint8_t*)script;
    source.m_Bytecode.m_Count = strlen(script);
    source.m_Bytecode64.m_Data = (uint8_t*)script;
    source.m_Bytecode64.m_Count = strlen(script);
    source.m_Filename = "graphics-frame-boundary";
    ASSERT_TRUE(dmRender::ReloadRenderScript(engine->m_RenderContext, engine->m_RenderScriptPrototype->m_Script, &source));

    dmGraphics::NullContext* graphics = (dmGraphics::NullContext*)engine->m_GraphicsContext;
    // Engine startup presents its own clear frames before the first simulation step.
    const uint32_t initial_frames = graphics->m_BeginFrameCount;
    ASSERT_EQ(initial_frames, graphics->m_FlipCount);
    for (uint32_t i = 0; i < 3; ++i)
    {
        dmEngine::Step(engine);
        ASSERT_EQ(i + 1, probe.m_Calls);
        ASSERT_EQ(i + 1, probe.m_ActiveFrameCalls);
        ASSERT_EQ(initial_frames + i + 1, graphics->m_BeginFrameCount);
        ASSERT_EQ(initial_frames + i + 1, graphics->m_FlipCount);
        // Failed recording drops the queued clear, but not the extension's immediate call.
        const uint32_t expected_color = i == 1 ? 0x110000ffu : 0x00ff00ffu;
        ASSERT_EQ(expected_color, ((uint32_t*)graphics->m_MainFrameBuffer.m_ColorBuffer[0])[0]);
    }

    dmEngine::Delete(engine);
    dmEngineFinalize();
}

// Verify Lua setters remain synchronous throughout legacy inline rendering, including
// render scripts, extension hooks and final/message callbacks dispatched by PostUpdate.
TEST_F(EngineTest, LegacyInlineResourceMutationCompatibility)
{
#if defined(DM_THREADED_RENDERING) && DM_THREADED_RENDERING
    // Production threaded startup remains disabled until component migration.
    SKIP();
#endif
    InitializeTestEngine();
    dmEngine::HEngine engine = dmEngine::New(0);
    char project_path[512];
    const char* argv[] = {
        "dmengine", "--config=bootstrap.main_collection=/resource_mutation/main.collectionc",
        "--config=bootstrap.render=/resource_mutation/default.renderc",
        "--config=dmengine.unload_builtins=0", MAKE_PATH(project_path, "/game.projectc")
    };
    ASSERT_TRUE(dmEngine::Init(engine, DM_ARRAY_SIZE(argv), (char**)argv, true));
    g_ResourceCompatibilityLua = dmScript::GetLuaState(engine->m_ScriptContext);
    dmEngine::StepFrames(engine, 1.0f / 60.0f, 1);
    lua_State* L = g_ResourceCompatibilityLua;
    g_ResourceCompatibilityLua = 0;

    ASSERT_TRUE(engine->m_Alive);
    ASSERT_TRUE(RunResourceCompatibilityScript(L, "require('resource_mutation.mutation').verify()"));
    // enable_material recorded the override before Lua replaced its data. Replay
    // must bind the live override and expose the replacement's material tags.
    dmGameSystem::MaterialResource* material = 0;
    ASSERT_EQ(dmResource::RESULT_OK, dmResource::Get(engine->m_Factory, "/gui/material_script_functions_a.materialc", (void**)&material));
    ASSERT_EQ(material->m_Material, dmRender::GetContextMaterial(engine->m_RenderContext));
    dmRender::MaterialTagList tags;
    dmRender::GetMaterialTagList(engine->m_RenderContext, dmRender::GetMaterialTagListKey(material->m_Material), &tags);
    ASSERT_EQ(1u, tags.m_Count);
    ASSERT_EQ(dmHashString64("material_b"), tags.m_Tags[0]);
    dmResource::Release(engine->m_Factory, material);
    dmGraphics::NullContext* graphics = (dmGraphics::NullContext*)engine->m_GraphicsContext;
    ASSERT_EQ(graphics->m_BeginFrameCount, graphics->m_FlipCount);

    dmEngine::Delete(engine);
    dmEngineFinalize();
}

// Cleanup queued at DELETE_BEGIN must complete before extension finalization.
// The graphics service must still accept cleanup from the finalizer itself.
TEST_F(EngineTest, GraphicsServiceDrainsExtensionCleanup)
{
#if defined(DM_THREADED_RENDERING) && DM_THREADED_RENDERING
    SKIP();
#endif
    InitializeTestEngine();
    dmEngine::HEngine engine = dmEngine::New(0);
    ASSERT_TRUE(InitGraphicsServiceTestEngine(engine));
    ExtensionCleanupProbe probe = {};
    probe.m_Engine = engine;
    g_ExtensionCleanupProbe = &probe;
    dmEngine::Delete(engine);
    g_ExtensionCleanupProbe = 0;

    ASSERT_EQ(56u, probe.m_DeleteBegin.m_Value);
    ASSERT_TRUE(probe.m_FinalizeCleanupComplete);
    ASSERT_EQ((dmGraphics::HContext)0, dmGraphics::GetInstalledContext());
    dmEngineFinalize();
}

static uint32_t g_DepthStencilWarnings;

static void CountDepthStencilWarnings(LogSeverity severity, const char* domain, const char* message)
{
    if (severity == LOG_SEVERITY_WARNING && strstr(message, "graphics.depth_stencil_enable"))
    {
        ++g_DepthStencilWarnings;
    }
}

// The built-in script draws without a warning and leaves the one-time warning for explicit depth or stencil requests.
TEST_F(EngineTest, DepthStencilDisabled)
{
    InitializeTestEngine();
    g_DepthStencilWarnings = 0;
    dmLogRegisterListener(CountDepthStencilWarnings);
    dmEngine::HEngine engine = dmEngine::New(0);
    char project_path[512];
    const char* argv[] = {
        "dmengine",
        "--config=bootstrap.main_collection=/render_script/main.collectionc",
        "--config=dmengine.unload_builtins=0",
        "--config=graphics.depth_stencil_enable=0",
        "--config=render.clear_color_green=1",
        "--config=render.clear_color_alpha=1",
        MAKE_PATH(project_path, "/game.projectc")
    };
    ASSERT_TRUE(dmEngine::Init(engine, DM_ARRAY_SIZE(argv), (char**)argv, true));
    dmGraphics::NullContext* graphics = (dmGraphics::NullContext*)engine->m_GraphicsContext;
    ASSERT_EQ((void*)0, graphics->m_MainFrameBuffer.m_DepthBuffer);
    ASSERT_EQ((void*)0, graphics->m_MainFrameBuffer.m_StencilBuffer);
    const uint32_t initial_frames = graphics->m_FlipCount;
    for (uint32_t i = 0; i < 2; ++i)
    {
        dmGraphics::Clear(engine->m_GraphicsContext, dmGraphics::BUFFER_TYPE_COLOR0_BIT, 255, 0, 0, 255, 1.0f, 0);
        dmEngine::Step(engine);
        ASSERT_EQ(0x00ff00ffu, ((const uint32_t*)graphics->m_MainFrameBuffer.m_ColorBuffer[0])[0]);
    }

    ASSERT_EQ(initial_frames + 2, graphics->m_FlipCount);
    EXPECT_FALSE(graphics->m_BaseContext.m_DepthStencilWarningIssued);
    dmGraphics::Clear(engine->m_GraphicsContext, dmGraphics::BUFFER_TYPE_STENCIL_BIT, 0, 0, 0, 0, 1.0f, 0);
    dmGraphics::EnableState(engine->m_GraphicsContext, dmGraphics::STATE_DEPTH_TEST);
    dmEngine::Delete(engine);
    dmEngineFinalize();
    dmLogUnregisterListener(CountDepthStencilWarnings);
    ASSERT_EQ(1u, g_DepthStencilWarnings);
}

struct WindowResizeMessages
{
    uint32_t m_Count;
    uint32_t m_Width;
    uint32_t m_Height;
};

extern uint64_t g_Flipped;

static bool g_StartWithZeroSizeWindow = false;
static bool g_ResizeToZeroOnBeginFrame = false;
static uint32_t g_ZeroSizeClears = 0;
static uint32_t g_ZeroSizeViewports = 0;
static dmGraphics::NewContextFn g_NewNullContext;
static dmGraphics::BeginFrameFn g_BeginNullFrame;
static dmGraphics::ClearFn g_ClearNullContext;
static dmGraphics::SetViewportFn g_SetNullViewport;
static dmGraphics::GraphicsAdapterRegisterFunctionsCb g_RegisterNullFunctions;

static dmGraphics::HContext NewTestGraphicsContext(const dmGraphics::ContextParams& params)
{
    if (g_StartWithZeroSizeWindow)
    {
        dmPlatform::SetWindowSize(params.m_Window, 0, 0);
    }

    return g_NewNullContext(params);
}

static void BeginTestGraphicsFrame(dmGraphics::HContext context)
{
    if (g_ResizeToZeroOnBeginFrame)
    {
        g_ResizeToZeroOnBeginFrame = false;
        dmPlatform::SetWindowSize(dmGraphics::GetWindow(context), 0, 0);
    }

    g_BeginNullFrame(context);
}

static void ClearTestGraphicsContext(dmGraphics::HContext context, uint32_t flags, uint8_t red, uint8_t green, uint8_t blue, uint8_t alpha, float depth, uint32_t stencil)
{
    if (dmGraphics::GetWindowWidth(context) == 0 || dmGraphics::GetWindowHeight(context) == 0)
    {
        ++g_ZeroSizeClears;
        return;
    }

    g_ClearNullContext(context, flags, red, green, blue, alpha, depth, stencil);
}

static void SetTestGraphicsViewport(dmGraphics::HContext context, int32_t x, int32_t y, int32_t width, int32_t height)
{
    if (dmGraphics::GetWindowWidth(context) == 0 || dmGraphics::GetWindowHeight(context) == 0)
    {
        ++g_ZeroSizeViewports;
    }

    g_SetNullViewport(context, x, y, width, height);
}

static dmGraphics::GraphicsAdapterFunctionTable RegisterTestGraphicsFunctions()
{
    dmGraphics::GraphicsAdapterFunctionTable functions = g_RegisterNullFunctions();
    g_NewNullContext = functions.m_NewContext;
    g_BeginNullFrame = functions.m_BeginFrame;
    g_ClearNullContext = functions.m_Clear;
    g_SetNullViewport = functions.m_SetViewport;
    functions.m_NewContext = NewTestGraphicsContext;
    functions.m_BeginFrame = BeginTestGraphicsFrame;
    functions.m_Clear = ClearTestGraphicsContext;
    functions.m_SetViewport = SetTestGraphicsViewport;
    return functions;
}

static void CollectWindowResize(dmMessage::Message* message, void* user_data)
{
    if (message->m_Id != dmRenderDDF::WindowResized::m_DDFDescriptor->m_NameHash)
        return;

    WindowResizeMessages* messages = (WindowResizeMessages*) user_data;
    dmRenderDDF::WindowResized* resized = (dmRenderDDF::WindowResized*) message->m_Data;
    ++messages->m_Count;
    messages->m_Width = resized->m_Width;
    messages->m_Height = resized->m_Height;
}

// Coalesce early resize events and deliver the latest size once @render exists.
TEST_F(EngineTest, WindowResizeBeforeRenderContext)
{
    InitializeTestEngine();
    dmEngine::HEngine engine = dmEngine::New(0);
    dmEngine::OnWindowResize(engine, 64, 32);
    dmEngine::OnWindowResize(engine, 128, 96);
    ASSERT_TRUE(engine->m_HasPendingWindowResize);
    ASSERT_EQ(128u, engine->m_PendingWindowResizeWidth);
    ASSERT_EQ(96u, engine->m_PendingWindowResizeHeight);

    char project_path[512];
    MAKE_PATH(project_path, "/game.projectc");
    const char* argv[] = {"dmengine", "--config=dmengine.unload_builtins=0", project_path};
    ASSERT_TRUE(dmEngine::Init(engine, DM_ARRAY_SIZE(argv), (char**) argv, true));
    ASSERT_FALSE(engine->m_HasPendingWindowResize);

    dmMessage::HSocket socket;
    ASSERT_EQ(dmMessage::RESULT_OK, dmMessage::GetSocket(dmRender::RENDER_SOCKET_NAME, &socket));
    WindowResizeMessages messages = {};
    dmMessage::Dispatch(socket, CollectWindowResize, &messages);
    ASSERT_EQ(1u, messages.m_Count);
    ASSERT_EQ(engine->m_PendingWindowResizeWidth, messages.m_Width);
    ASSERT_EQ(engine->m_PendingWindowResizeHeight, messages.m_Height);

    dmEngine::FlushPendingWindowResize(engine);
    ASSERT_EQ(0u, dmMessage::Dispatch(socket, CollectWindowResize, &messages));
    dmEngine::OnWindowResize(engine, 256, 192);
    dmMessage::Dispatch(socket, CollectWindowResize, &messages);
    ASSERT_EQ(2u, messages.m_Count);
    ASSERT_EQ(256u, messages.m_Width);
    ASSERT_EQ(192u, messages.m_Height);

    dmEngine::Delete(engine);
    dmEngineFinalize();
}

// A resize discovered by the first BeginFrame must skip startup drawing and still balance the frame lifecycle.
TEST_F(EngineTest, ZeroSizeDuringStartupBeginFrame)
{
    InitializeTestEngine();
    dmEngine::HEngine engine = dmEngine::New(0);
    char project_path[512];
    MAKE_PATH(project_path, "/game.projectc");
    const char* argv[] = { "dmengine", "--config=dmengine.unload_builtins=0", project_path };
    g_ResizeToZeroOnBeginFrame = true;
    g_ZeroSizeClears = 0;
    g_ZeroSizeViewports = 0;
    bool initialized = dmEngine::Init(engine, DM_ARRAY_SIZE(argv), (char**) argv, true);
    g_ResizeToZeroOnBeginFrame = false;
    EXPECT_TRUE(initialized);
    EXPECT_EQ(0u, g_ZeroSizeClears);
    EXPECT_EQ(0u, g_ZeroSizeViewports);
    EXPECT_EQ(1u, dmGraphics::TestGetBeginFrameCount(engine->m_GraphicsContext));
    EXPECT_EQ(1u, dmGraphics::TestGetFlipCount(engine->m_GraphicsContext));
    EXPECT_EQ(0u, dmGraphics::GetWindowWidth(engine->m_GraphicsContext));
    EXPECT_EQ(0u, dmGraphics::GetWindowHeight(engine->m_GraphicsContext));
    dmPlatform::SetWindowSize(engine->m_Window, 128, 96);
    dmEngine::StepFrames(engine, 0.0f, 1);
    EXPECT_EQ(2u, dmGraphics::TestGetBeginFrameCount(engine->m_GraphicsContext));
    EXPECT_EQ(2u, dmGraphics::TestGetFlipCount(engine->m_GraphicsContext));
    dmEngine::Delete(engine);
    dmEngineFinalize();
}

// Starting with a zero-size surface must initialize GUI, input and cameras without rendering, then recover normally.
TEST_F(EngineTest, ZeroSizeInitialWindow)
{
    InitializeTestEngine();
    dmEngine::HEngine engine = dmEngine::New(0);
    char project_path[512];
    MAKE_PATH(project_path, "/game.projectc");
    const char* argv[] = { "dmengine", "--config=dmengine.unload_builtins=0", "--config=display.width=640", "--config=display.height=480", project_path };
    g_StartWithZeroSizeWindow = true;
    g_Flipped = 0;
    bool initialized = dmEngine::Init(engine, DM_ARRAY_SIZE(argv), (char**) argv, true);
    g_StartWithZeroSizeWindow = false;
    ASSERT_TRUE(initialized);
    ASSERT_EQ(0u, g_Flipped);
    ASSERT_EQ(0u, dmGraphics::GetWindowWidth(engine->m_GraphicsContext));
    ASSERT_EQ(0u, dmGraphics::GetWindowHeight(engine->m_GraphicsContext));
    uint32_t width, height;
    dmGui::GetPhysicalResolution(engine->m_GuiContext, width, height);
    ASSERT_EQ(640u, width);
    ASSERT_EQ(480u, height);

    dmGui::NewSceneParams scene_params;
    scene_params.m_MaxNodes = 2;
    dmGui::HScene scene = dmGui::NewScene(engine->m_GuiContext, &scene_params);
    dmGui::HNode parent = dmGui::NewNode(scene, dmVMath::Point3(10, 20, 0), dmVMath::Vector3(20, 20, 0), dmGui::NODE_TYPE_BOX, 0);
    dmGui::HNode child = dmGui::NewNode(scene, dmVMath::Point3(40, 50, 0), dmVMath::Vector3(10, 10, 0), dmGui::NODE_TYPE_BOX, 0);
    ASSERT_EQ(dmGui::RESULT_OK, dmGui::SetNodeParent(scene, child, parent, true));
    dmVMath::Point3 position = dmGui::GetNodePosition(scene, child);
    ASSERT_NEAR(30.0f, position.getX(), 0.0001f);
    ASSERT_NEAR(30.0f, position.getY(), 0.0001f);

    dmInputDDF::MouseTrigger trigger = {};
    trigger.m_Input = dmInputDDF::MOUSE_BUTTON_1;
    trigger.m_Action = "pointer";
    dmInputDDF::InputBinding binding = {};
    binding.m_MouseTrigger.m_Data = &trigger;
    binding.m_MouseTrigger.m_Count = 1;
    dmInput::SetBinding(engine->m_GameInputBinding, &binding);
    dmHID::HMouse mouse = dmHID::GetMouse(engine->m_HidContext, 0);
    dmHID::SetMousePosition(mouse, 15, 20);
    dmHID::SetMouseButton(mouse, dmHID::MOUSE_BUTTON_LEFT, true);
    dmEngine::StepFrames(engine, 0.0f, 1);
    ASSERT_EQ(0u, g_Flipped);
    bool found_pointer = false;
    dmInput::ActionIterator iterator = dmInput::IterateActions(engine->m_InputContext);
    while (dmInput::ActionIterateNext(&iterator))
    {
        const dmInput::InputAction& action = *dmInput::GetInputAction(&iterator);
        if (action.m_ActionId == dmHashString64("pointer"))
        {
            found_pointer = true;
            ASSERT_NEAR(15.5f, action.m_Position.m_X, 0.0001f);
            ASSERT_NEAR(459.5f, action.m_Position.m_Y, 0.0001f);
            ASSERT_EQ(15, action.m_Position.m_ScreenX);
            ASSERT_EQ(459, action.m_Position.m_ScreenY);
        }
    }

    ASSERT_TRUE(found_pointer);

    dmRender::HRenderCamera camera = dmRender::NewRenderCamera(engine->m_RenderContext);
    dmRender::RenderCameraData data = {};
    data.m_Viewport = dmVMath::Vector4(0.0f, 0.0f, 1.0f, 1.0f);
    data.m_AutoAspectRatio = true;
    data.m_Fov = 0.75f;
    data.m_NearZ = 0.1f;
    data.m_FarZ = 100.0f;
    dmRender::SetRenderCameraData(engine->m_RenderContext, camera, &data);
    position = dmVMath::Point3(0.0f, 0.0f, 0.0f);
    dmVMath::Quat rotation = dmVMath::Quat::identity();
    dmRender::UpdateRenderCamera(engine->m_RenderContext, camera, &position, &rotation);
    dmVMath::Vector3 screen;
    ASSERT_EQ(dmRender::RESULT_OK, dmRender::CameraWorldToScreen(engine->m_RenderContext, camera, dmVMath::Vector3(0, 0, -1), &screen));
    ASSERT_NEAR(320.0f, screen.getX(), 0.0001f);
    ASSERT_NEAR(240.0f, screen.getY(), 0.0001f);
    dmRender::DeleteRenderCamera(engine->m_RenderContext, camera);

    // Record a resize without cameras, followed by minimization, before creating another camera.
    dmGraphics::ResizeWindow(engine->m_GraphicsContext, 800, 600);
    dmGraphics::ResizeWindow(engine->m_GraphicsContext, 0, 0);
    camera = dmRender::NewRenderCamera(engine->m_RenderContext);
    dmRender::SetRenderCameraData(engine->m_RenderContext, camera, &data);
    dmRender::UpdateRenderCamera(engine->m_RenderContext, camera, &position, &rotation);
    ASSERT_EQ(dmRender::RESULT_OK, dmRender::CameraWorldToScreen(engine->m_RenderContext, camera, dmVMath::Vector3(0, 0, -1), &screen));
    ASSERT_NEAR(400.0f, screen.getX(), 0.0001f);
    ASSERT_NEAR(300.0f, screen.getY(), 0.0001f);
    dmRender::DeleteRenderCamera(engine->m_RenderContext, camera);

    dmGraphics::ResizeWindow(engine->m_GraphicsContext, 640, 480);
    dmEngine::StepFrames(engine, 0.0f, 1);
    ASSERT_EQ(1u, g_Flipped);
    dmGui::DeleteScene(scene);
    dmEngine::Delete(engine);
    dmEngineFinalize();
}

// Zero-size resize events remain observable without corrupting geometry or rendering, and valid resizes recover.
TEST_F(EngineTest, ZeroSizeWindowResize)
{
    InitializeTestEngine();
    dmEngine::HEngine engine = dmEngine::New(0);
    dmEngine::OnWindowResize(engine, 128, 96);
    dmEngine::OnWindowResize(engine, 0, 0);
    ASSERT_EQ(0u, engine->m_PendingWindowResizeWidth);
    ASSERT_EQ(0u, engine->m_PendingWindowResizeHeight);

    char project_path[512];
    MAKE_PATH(project_path, "/game.projectc");
    const char* argv[] = { "dmengine", "--config=dmengine.unload_builtins=0", project_path };
    ASSERT_TRUE(dmEngine::Init(engine, DM_ARRAY_SIZE(argv), (char**) argv, true));
    dmMessage::HSocket socket;
    ASSERT_EQ(dmMessage::RESULT_OK, dmMessage::GetSocket(dmRender::RENDER_SOCKET_NAME, &socket));
    WindowResizeMessages messages = {};
    dmMessage::Dispatch(socket, CollectWindowResize, &messages);

    dmPlatform::SetWindowSize(engine->m_Window, 128, 96);
    dmMessage::Dispatch(socket, CollectWindowResize, &messages);
    dmInputDDF::MouseTrigger mouse_trigger = {};
    mouse_trigger.m_Input = dmInputDDF::MOUSE_BUTTON_1;
    mouse_trigger.m_Action = "pointer";
    dmInputDDF::TouchTrigger touch_trigger = {};
    touch_trigger.m_Input = dmInputDDF::TOUCH_MULTI;
    touch_trigger.m_Action = "touches";
    dmInputDDF::InputBinding binding = {};
    binding.m_MouseTrigger.m_Data = &mouse_trigger;
    binding.m_MouseTrigger.m_Count = 1;
    binding.m_TouchTrigger.m_Data = &touch_trigger;
    binding.m_TouchTrigger.m_Count = 1;
    dmInput::SetBinding(engine->m_GameInputBinding, &binding);
    dmHID::Update(engine->m_HidContext);
    dmHID::HMouse mouse = dmHID::GetMouse(engine->m_HidContext, 0);
    dmHID::SetMouseButton(mouse, dmHID::MOUSE_BUTTON_LEFT, true);
    const uint32_t sizes[][2] = { { 0, 0 }, { 256, 0 }, { 0, 192 } };
    for (uint32_t i = 0; i < DM_ARRAY_SIZE(sizes); ++i)
    {
        dmPlatform::SetWindowSize(engine->m_Window, sizes[i][0], sizes[i][1]);
        dmMessage::Dispatch(socket, CollectWindowResize, &messages);
        ASSERT_EQ(sizes[i][0], messages.m_Width);
        ASSERT_EQ(sizes[i][1], messages.m_Height);
        ASSERT_EQ(sizes[i][0], dmGraphics::GetWindowWidth(engine->m_GraphicsContext));
        ASSERT_EQ(sizes[i][1], dmGraphics::GetWindowHeight(engine->m_GraphicsContext));
        uint32_t input_width = 128;
        uint32_t input_height = 96;
        uint32_t width, height;
        dmGui::GetPhysicalResolution(engine->m_GuiContext, width, height);
        ASSERT_EQ(input_width, width);
        ASSERT_EQ(input_height, height);

        g_Flipped = 0;
        bool released = i + 1 == DM_ARRAY_SIZE(sizes);
        dmHID::SetMouseButton(mouse, dmHID::MOUSE_BUTTON_LEFT, !released);
        dmHID::SetMousePosition(mouse, 10 + i, 20 + i);
        dmHID::ClearTouches(dmHID::GetTouchDevice(engine->m_HidContext, 0));
        dmHID::Phase phase = i == 0 ? dmHID::PHASE_BEGAN : dmHID::PHASE_MOVED;
        if (released)
        {
            phase = dmHID::PHASE_ENDED;
        }

        dmHID::AddTouch(dmHID::GetTouchDevice(engine->m_HidContext, 0), 30 + i, 40 + i, 1, phase);
        dmEngine::StepFrames(engine, 0.0f, 1);
        ASSERT_EQ(0u, g_Flipped);
        bool found_pointer = false;
        bool found_touch = false;
        dmInput::ActionIterator iterator = dmInput::IterateActions(engine->m_InputContext);
        while (dmInput::ActionIterateNext(&iterator))
        {
            const dmInput::InputAction& action = *dmInput::GetInputAction(&iterator);
            if (action.m_ActionId == dmHashString64("pointer"))
            {
                found_pointer = true;
                ASSERT_NEAR((10.5f + i) * engine->m_Width / input_width, action.m_Position.m_X, 0.0001f);
                ASSERT_NEAR(engine->m_Height - (20.5f + i) * engine->m_Height / input_height, action.m_Position.m_Y, 0.0001f);
                ASSERT_EQ((int32_t) input_height - 1 - (int32_t) (20 + i), action.m_Position.m_ScreenY);
                ASSERT_EQ(released, action.m_Released);
            }

            if (action.m_ActionId == dmHashString64("touches"))
            {
                found_touch = true;
                ASSERT_EQ(1u, action.m_Count);
                const dmHID::Touch& touch = action.m_Touch[0];
                ASSERT_EQ((int32_t) ((30.5f + i) * engine->m_Width / input_width), touch.m_X);
                ASSERT_EQ((int32_t) (engine->m_Height - (40.5f + i) * engine->m_Height / input_height), touch.m_Y);
                ASSERT_EQ((int32_t) input_height - 1 - (int32_t) (40 + i), touch.m_ScreenY);
                ASSERT_EQ(released, action.m_Released);
            }
        }

        ASSERT_TRUE(found_pointer);
        ASSERT_TRUE(found_touch);
    }

    dmPlatform::SetWindowSize(engine->m_Window, 256, 192);
    g_Flipped = 0;
    dmEngine::StepFrames(engine, 0.0f, 1);
    ASSERT_EQ(1u, g_Flipped);

    dmMessage::URL receiver;
    dmMessage::ResetURL(&receiver);
    receiver.m_Socket = socket;
    dmRenderDDF::Resize resize = {};
    dmhash_t resize_id = dmRenderDDF::Resize::m_DDFDescriptor->m_NameHash;
    uintptr_t descriptor = (uintptr_t) dmRenderDDF::Resize::m_DDFDescriptor;
    ASSERT_EQ(dmMessage::RESULT_OK, dmMessage::Post(0, &receiver, resize_id, 0, descriptor, &resize, sizeof(resize), 0));
    g_Flipped = 0;
    dmEngine::StepFrames(engine, 0.0f, 1);
    ASSERT_EQ(0u, dmGraphics::GetWindowWidth(engine->m_GraphicsContext));
    ASSERT_EQ(0u, dmGraphics::GetWindowHeight(engine->m_GraphicsContext));
    ASSERT_EQ(0u, g_Flipped);

    // The notification posted while handling resize belongs to the next dispatch.
    messages.m_Count = 0;
    dmMessage::Dispatch(socket, CollectWindowResize, &messages);
    ASSERT_EQ(1u, messages.m_Count);
    ASSERT_EQ(0u, messages.m_Width);
    ASSERT_EQ(0u, messages.m_Height);

    resize.m_Width = 320;
    resize.m_Height = 240;
    ASSERT_EQ(dmMessage::RESULT_OK, dmMessage::Post(0, &receiver, resize_id, 0, descriptor, &resize, sizeof(resize), 0));
    dmEngine::StepFrames(engine, 0.0f, 1);
    ASSERT_EQ(320u, dmGraphics::GetWindowWidth(engine->m_GraphicsContext));
    ASSERT_EQ(240u, dmGraphics::GetWindowHeight(engine->m_GraphicsContext));
    dmEngine::StepFrames(engine, 0.0f, 1);
    ASSERT_EQ(1u, g_Flipped);
    dmEngine::Delete(engine);
    dmEngineFinalize();
}

// Mouse and touch releases outside a small window must retain their unclamped coordinates.
TEST_F(EngineTest, OutOfBoundsPointerRelease)
{
    InitializeTestEngine();
    dmEngine::HEngine engine = dmEngine::New(0);
    char project_path[512];
    MAKE_PATH(project_path, "/game.projectc");
    const char* argv[] = { "dmengine", "--config=dmengine.unload_builtins=0", "--config=display.width=960", "--config=display.height=640", project_path };
    ASSERT_TRUE(dmEngine::Init(engine, DM_ARRAY_SIZE(argv), (char**) argv, true));
    dmPlatform::SetWindowSize(engine->m_Window, 10, 10);
    dmInputDDF::MouseTrigger mouse_trigger = {};
    mouse_trigger.m_Input = dmInputDDF::MOUSE_BUTTON_1;
    mouse_trigger.m_Action = "pointer";
    dmInputDDF::TouchTrigger touch_trigger = {};
    touch_trigger.m_Input = dmInputDDF::TOUCH_MULTI;
    touch_trigger.m_Action = "touches";
    dmInputDDF::InputBinding binding = {};
    binding.m_MouseTrigger.m_Data = &mouse_trigger;
    binding.m_MouseTrigger.m_Count = 1;
    binding.m_TouchTrigger.m_Data = &touch_trigger;
    binding.m_TouchTrigger.m_Count = 1;
    dmInput::SetBinding(engine->m_GameInputBinding, &binding);
    dmHID::Update(engine->m_HidContext);
    dmHID::HMouse mouse = dmHID::GetMouse(engine->m_HidContext, 0);
    dmHID::HTouchDevice touch_device = dmHID::GetTouchDevice(engine->m_HidContext, 0);
    dmHID::SetMousePosition(mouse, 5, 5);
    dmHID::SetMouseButton(mouse, dmHID::MOUSE_BUTTON_LEFT, true);
    dmHID::AddTouch(touch_device, 5, 5, 1, dmHID::PHASE_BEGAN);
    dmEngine::StepFrames(engine, 0.0f, 1);

    dmHID::SetMousePosition(mouse, 15, 12);
    dmHID::SetMouseButton(mouse, dmHID::MOUSE_BUTTON_LEFT, false);
    dmHID::ClearTouches(touch_device);
    dmHID::AddTouch(touch_device, 15, 12, 1, dmHID::PHASE_ENDED);
    dmEngine::StepFrames(engine, 0.0f, 1);
    bool found_pointer = false;
    bool found_touch = false;
    dmInput::ActionIterator iterator = dmInput::IterateActions(engine->m_InputContext);
    while (dmInput::ActionIterateNext(&iterator))
    {
        const dmInput::InputAction& action = *dmInput::GetInputAction(&iterator);
        if (action.m_ActionId == dmHashString64("pointer"))
        {
            found_pointer = true;
            ASSERT_TRUE(action.m_Released);
            ASSERT_NEAR(1488.0f, action.m_Position.m_X, 0.0001f);
            ASSERT_NEAR(-160.0f, action.m_Position.m_Y, 0.0001f);
            ASSERT_EQ(15, action.m_Position.m_ScreenX);
            ASSERT_EQ(-3, action.m_Position.m_ScreenY);
        }
        else if (action.m_ActionId == dmHashString64("touches"))
        {
            found_touch = true;
            ASSERT_EQ(1u, action.m_Count);
            const dmHID::Touch& touch = action.m_Touch[0];
            ASSERT_EQ(dmHID::PHASE_ENDED, touch.m_Phase);
            ASSERT_EQ(1488, touch.m_X);
            ASSERT_EQ(-160, touch.m_Y);
            ASSERT_EQ(15, touch.m_ScreenX);
            ASSERT_EQ(-3, touch.m_ScreenY);
        }
    }

    ASSERT_TRUE(found_pointer);
    ASSERT_TRUE(found_touch);
    dmEngine::Delete(engine);
    dmEngineFinalize();
}

enum BuiltinCameraProjectionSetup
{
    CAMERA_FROM_DEFAULT,
    CAMERA_FROM_PENDING_FIXED,
    CAMERA_FROM_RENDERED_FIXED,
    CAMERA_FROM_STRETCH_THEN_FIXED,
    CAMERA_FROM_RESIZED_FIXED,
    CAMERA_FROM_RESTORED_FIXED,
};

class BuiltinCameraProjectionTest : public EngineParamsTest<BuiltinCameraProjectionSetup>
{
};

// Selecting camera projection before a camera exists must preserve rendering and adopt a later camera projection.
TEST_P(BuiltinCameraProjectionTest, WaitsForCameraProjection)
{
    char project_path[512];
    const char* argv[] = {
        "dmengine", "--config=dmengine.unload_builtins=0",
        "--config=bootstrap.main_collection=/render_script/main.collectionc",
        "--config=bootstrap.render=/builtins/render/default.renderc",
        "--config=display.width=640", "--config=display.height=480",
        MAKE_PATH(project_path, "/game.projectc")
    };
    ASSERT_TRUE(dmEngine::Init(m_Engine, DM_ARRAY_SIZE(argv), (char**)argv, true));
    dmRender::HRenderScriptInstance instance = m_Engine->m_RenderScriptPrototype->m_Instance;
    dmPlatform::SetWindowSize(m_Engine->m_Window, 128, 96);
    dmMessage::URL receiver;
    dmMessage::ResetURL(&receiver);
    ASSERT_EQ(dmMessage::RESULT_OK, dmMessage::GetSocket(dmRender::RENDER_SOCKET_NAME, &receiver.m_Socket));

    dmVMath::Matrix4 fallback = dmVMath::Matrix4::orthographic(0, 640, 0, 480, -1, 1);
    if (GetParam() == CAMERA_FROM_STRETCH_THEN_FIXED)
    {
        ASSERT_EQ(dmRender::RENDER_SCRIPT_RESULT_OK, dmRender::DispatchRenderScriptInstance(instance));
        ASSERT_EQ(dmRender::RENDER_SCRIPT_RESULT_OK, dmRender::UpdateRenderScriptInstance(instance, 0.0f));
    }

    if (GetParam() != CAMERA_FROM_DEFAULT)
    {
        ASSERT_EQ(dmMessage::RESULT_OK, dmMessage::Post(0, &receiver, dmHashString64("use_fixed_projection"), 0, 0, 0, 0, 0));
        bool resize = GetParam() == CAMERA_FROM_RESIZED_FIXED || GetParam() == CAMERA_FROM_RESTORED_FIXED;
        if (GetParam() == CAMERA_FROM_RENDERED_FIXED || resize)
        {
            ASSERT_EQ(dmRender::RENDER_SCRIPT_RESULT_OK, dmRender::DispatchRenderScriptInstance(instance));
            ASSERT_EQ(dmRender::RENDER_SCRIPT_RESULT_OK, dmRender::UpdateRenderScriptInstance(instance, 0.0f));
        }

        if (GetParam() == CAMERA_FROM_RESTORED_FIXED)
        {
            dmPlatform::SetWindowSize(m_Engine->m_Window, 0, 0);
            dmEngine::StepFrames(m_Engine, 0.0f, 1);
        }

        if (resize)
        {
            dmPlatform::SetWindowSize(m_Engine->m_Window, 256, 96);
        }

        float half_width = resize ? 128.0f : 64.0f;
        fallback = dmVMath::Matrix4::orthographic(320 - half_width, 320 + half_width, 192, 288, -1, 1);
    }

    ASSERT_EQ(dmMessage::RESULT_OK, dmMessage::Post(0, &receiver, dmHashString64("use_camera_projection"), 0, 0, 0, 0, 0));
    dmGameSystemDDF::SetViewProjection message = {};
    message.m_View = dmVMath::Matrix4::identity();
    message.m_Projection = dmVMath::Matrix4::perspective(0.75f, 1.5f, 0.1f, 100.0f);
    for (uint32_t frame = 0; frame < 4; ++frame)
    {
        if (frame == 2)
        {
            dmDDF::Descriptor* descriptor = dmGameSystemDDF::SetViewProjection::m_DDFDescriptor;
            ASSERT_EQ(dmMessage::RESULT_OK, dmMessage::Post(0, &receiver, descriptor->m_NameHash, 0, (uintptr_t)descriptor, &message, sizeof(message), 0));
        }

        ASSERT_EQ(dmRender::RENDER_SCRIPT_RESULT_OK, dmRender::DispatchRenderScriptInstance(instance));
        dmRender::RenderScriptResult result = dmRender::UpdateRenderScriptInstance(instance, 0.0f);
        EXPECT_EQ(dmRender::RENDER_SCRIPT_RESULT_OK, result);
        if (result != dmRender::RENDER_SCRIPT_RESULT_OK)
        {
            return;
        }

        bool has_projection = false;
        dmVMath::Matrix4 actual = dmVMath::Matrix4::identity();
        // The world projection is recorded before the GUI projection.
        for (uint32_t i = 0; i < instance->m_CommandBuffer.Size(); ++i)
        {
            const dmRender::Command& command = instance->m_CommandBuffer[i];
            if (command.m_Type == dmRender::COMMAND_TYPE_SET_PROJECTION)
            {
                actual = *(const dmVMath::Matrix4*)command.m_Operands[0];
                has_projection = true;
                break;
            }
        }

        EXPECT_TRUE(has_projection);
        if (!has_projection)
        {
            return;
        }

        const dmVMath::Matrix4& expected = frame < 2 ? fallback : message.m_Projection;
        for (uint32_t row = 0; row < 4; ++row)
        {
            for (uint32_t col = 0; col < 4; ++col)
            {
                EXPECT_NEAR(expected.getElem(row, col), actual.getElem(row, col), 0.00001f);
            }
        }
    }
}

const BuiltinCameraProjectionSetup builtin_camera_projection_params[] = {
    CAMERA_FROM_DEFAULT,
    CAMERA_FROM_PENDING_FIXED,
    CAMERA_FROM_RENDERED_FIXED,
    CAMERA_FROM_STRETCH_THEN_FIXED,
    CAMERA_FROM_RESIZED_FIXED,
    CAMERA_FROM_RESTORED_FIXED,
};
INSTANTIATE_TEST_CASE_P(BuiltinCameraProjection, BuiltinCameraProjectionTest, jc_test_values_in(builtin_camera_projection_params));

class ZeroSizeProjectionTest : public jc_test_params_class<const char*>
{
};

// Projection messages received at zero size must take effect when the same window dimensions return.
TEST_P(ZeroSizeProjectionTest, ZeroSizeProjectionMessage)
{
    InitializeTestEngine();
    dmEngine::HEngine engine = dmEngine::New(0);
    char project_path[512];
    MAKE_PATH(project_path, "/game.projectc");
    const char* argv[] = { "dmengine", "--config=dmengine.unload_builtins=0", "--config=bootstrap.render=/builtins/render/default.renderc", project_path };
    ASSERT_TRUE(dmEngine::Init(engine, DM_ARRAY_SIZE(argv), (char**) argv, true));
    dmRender::HRenderScriptInstance instance = engine->m_RenderScriptPrototype->m_Instance;
    dmPlatform::SetWindowSize(engine->m_Window, 128, 96);
    ASSERT_EQ(dmRender::RENDER_SCRIPT_RESULT_OK, dmRender::DispatchRenderScriptInstance(instance));

    dmMessage::URL receiver;
    dmMessage::ResetURL(&receiver);
    ASSERT_EQ(dmMessage::RESULT_OK, dmMessage::GetSocket(dmRender::RENDER_SOCKET_NAME, &receiver.m_Socket));
    dmPlatform::SetWindowSize(engine->m_Window, 0, 0);
    ASSERT_EQ(dmMessage::RESULT_OK, dmMessage::Post(0, &receiver, dmHashString64(GetParam()), 0, 0, 0, 0, 0));
    dmEngine::StepFrames(engine, 0.0f, 1);

    dmPlatform::SetWindowSize(engine->m_Window, 128, 96);
    ASSERT_EQ(dmRender::RENDER_SCRIPT_RESULT_OK, dmRender::DispatchRenderScriptInstance(instance));
    dmRender::RenderScriptResult result = dmRender::UpdateRenderScriptInstance(instance, 0.0f);

    float zoom = 1.0f;
    if (strcmp(GetParam(), "use_fixed_fit_projection") == 0)
    {
        zoom = dmMath::Min(128.0f / engine->m_Width, 96.0f / engine->m_Height);
    }

    float width = 128.0f / zoom;
    float height = 96.0f / zoom;
    float left = (engine->m_Width - width) * 0.5f;
    float bottom = (engine->m_Height - height) * 0.5f;
    dmVMath::Matrix4 expected = dmVMath::Matrix4::orthographic(left, left + width, bottom, bottom + height, -1, 1);

    dmVMath::Matrix4 actual = dmVMath::Matrix4::identity();
    bool has_projection = false;
    if (result == dmRender::RENDER_SCRIPT_RESULT_OK)
    {
        lua_State* L = instance->m_RenderContext->m_Recording.m_RenderScriptContext.m_LuaState;
        int top = lua_gettop(L);
        lua_rawgeti(L, LUA_REGISTRYINDEX, instance->m_RenderScriptDataReference);
        lua_getfield(L, -1, "state");
        lua_getfield(L, -1, "main_camera");
        lua_getfield(L, -1, "proj");
        has_projection = dmScript::IsMatrix4(L, -1);
        if (has_projection)
        {
            actual = *dmScript::CheckMatrix4(L, -1);
        }

        lua_settop(L, top);
    }

    dmEngine::Delete(engine);
    dmEngineFinalize();

    ASSERT_EQ(dmRender::RENDER_SCRIPT_RESULT_OK, result);
    ASSERT_TRUE(has_projection);
    for (uint32_t row = 0; row < 4; ++row)
    {
        for (uint32_t col = 0; col < 4; ++col)
        {
            ASSERT_NEAR(expected.getElem(row, col), actual.getElem(row, col), 0.00001f);
        }
    }
}

const char* zero_size_projection_modes[] = { "use_fixed_projection", "use_fixed_fit_projection" };
INSTANTIATE_TEST_CASE_P(ZeroSizeProjection, ZeroSizeProjectionTest, jc_test_values_in(zero_size_projection_modes));

// Debug lines and text must remain frame-local while zero-size windows skip rendering.
TEST_F(EngineTest, ZeroSizeDrawBufferCleanup)
{
    InitializeTestEngine();
    dmEngine::HEngine engine = dmEngine::New(0);
    char project_path[512];
    MAKE_PATH(project_path, "/game.projectc");
    const char* argv[] = { "dmengine", "--config=dmengine.unload_builtins=0", project_path };
    ASSERT_TRUE(dmEngine::Init(engine, DM_ARRAY_SIZE(argv), (char**) argv, true));
    dmRender::ClearRenderObjects(engine->m_RenderContext);
    dmPlatform::SetWindowSize(engine->m_Window, 0, 0);
    dmMessage::URL receiver;
    dmMessage::ResetURL(&receiver);
    ASSERT_EQ(dmMessage::RESULT_OK, dmMessage::GetSocket(dmRender::RENDER_SOCKET_NAME, &receiver.m_Socket));
    dmRenderDDF::DrawLine line = {};
    line.m_StartPoint = dmVMath::Point3(0, 0, 0);
    line.m_EndPoint = dmVMath::Point3(1, 1, 0);
    line.m_Color = dmVMath::Vector4(1, 1, 1, 1);
    struct
    {
        dmRenderDDF::DrawDebugText m_Message;
        char                       m_Text[5];
    } text;
    text.m_Message.m_Position = dmVMath::Point3(0, 0, 0);
    text.m_Message.m_Color = dmVMath::Vector4(1, 1, 1, 1);
    text.m_Message.m_Text = (const char*) ((uintptr_t) text.m_Text - (uintptr_t) &text);
    dmStrlCpy(text.m_Text, "test", sizeof(text.m_Text));

    uint32_t vertices[3], entries[3], bytes[3];
    for (uint32_t frame = 0; frame < DM_ARRAY_SIZE(vertices); ++frame)
    {
        ASSERT_EQ(dmMessage::RESULT_OK, dmMessage::Post(0, &receiver, dmRenderDDF::DrawLine::m_DDFDescriptor->m_NameHash, 0, (uintptr_t) dmRenderDDF::DrawLine::m_DDFDescriptor, &line, sizeof(line), 0));
        ASSERT_EQ(dmMessage::RESULT_OK, dmMessage::Post(0, &receiver, dmRenderDDF::DrawDebugText::m_DDFDescriptor->m_NameHash, 0, (uintptr_t) dmRenderDDF::DrawDebugText::m_DDFDescriptor, &text, sizeof(text), 0));
        dmEngine::StepFrames(engine, 0.0f, 1);
        vertices[frame] = engine->m_RenderContext->m_DebugRenderer.m_TypeData[dmRender::DEBUG_RENDER_TYPE_LINE_3D].m_RenderObject.m_VertexCount;
        entries[frame] = engine->m_RenderContext->m_TextContext.m_TextEntries.Size();
        bytes[frame] = engine->m_RenderContext->m_TextContext.m_TextBuffer.Size();
    }

    dmPlatform::SetWindowSize(engine->m_Window, 128, 96);
    g_Flipped = 0;
    dmEngine::StepFrames(engine, 0.0f, 1);
    uint32_t flipped = g_Flipped;
    dmEngine::Delete(engine);
    dmEngineFinalize();

    for (uint32_t frame = 0; frame < DM_ARRAY_SIZE(vertices); ++frame)
    {
        ASSERT_EQ(0u, vertices[frame]);
        ASSERT_EQ(0u, entries[frame]);
        ASSERT_EQ(0u, bytes[frame]);
    }

    ASSERT_EQ(1u, flipped);
}

// A render callback that invalidates the window must discard its commands and recover on the next valid frame.
TEST_F(EngineTest, ZeroSizeResizeDuringRender)
{
    InitializeTestEngine();
    dmEngine::HEngine engine = dmEngine::New(0);
    char project_path[512];
    MAKE_PATH(project_path, "/game.projectc");
    const char* argv[] = { "dmengine", "--config=dmengine.unload_builtins=0", project_path };
    ASSERT_TRUE(dmEngine::Init(engine, DM_ARRAY_SIZE(argv), (char**) argv, true));
    dmPlatform::SetWindowSize(engine->m_Window, 128, 96);
    dmRender::HRenderScriptInstance instance = engine->m_RenderScriptPrototype->m_Instance;
    dmRender::HRenderScript script = instance->m_RenderScript;
    lua_State* L = instance->m_RenderContext->m_Recording.m_RenderScriptContext.m_LuaState;
    const char* source =
        "return function(self)\n"
        "    window.set_size(0, 0)\n"
        "    render.set_view(vmath.matrix4_translation(vmath.vector3(7, 9, 0)))\n"
        "    render.set_projection(vmath.matrix4())\n"
        "end";
    ASSERT_EQ(0, luaL_loadstring(L, source));
    ASSERT_EQ(0, lua_pcall(L, 0, 1, 0));
    int callback = dmScript::Ref(L, LUA_REGISTRYINDEX);
    int original = script->m_FunctionReferences[dmRender::RENDER_SCRIPT_FUNCTION_UPDATE];
    script->m_FunctionReferences[dmRender::RENDER_SCRIPT_FUNCTION_UPDATE] = callback;
    dmVMath::Matrix4 previous_view = dmRender::GetViewMatrix(engine->m_RenderContext);
    uint32_t begin_count = dmGraphics::TestGetBeginFrameCount(engine->m_GraphicsContext);
    uint32_t flip_count = dmGraphics::TestGetFlipCount(engine->m_GraphicsContext);
    dmEngine::StepFrames(engine, 0.0f, 1);
    ASSERT_EQ(begin_count + 1, dmGraphics::TestGetBeginFrameCount(engine->m_GraphicsContext));
    ASSERT_EQ(flip_count + 1, dmGraphics::TestGetFlipCount(engine->m_GraphicsContext));
    const dmVMath::Matrix4& current_view = dmRender::GetViewMatrix(engine->m_RenderContext);
    for (uint32_t row = 0; row < 4; ++row)
    {
        for (uint32_t col = 0; col < 4; ++col)
        {
            ASSERT_EQ(previous_view.getElem(row, col), current_view.getElem(row, col));
        }
    }

    uint32_t command_count = instance->m_CommandBuffer.Size();
    uint32_t width = dmGraphics::GetWindowWidth(engine->m_GraphicsContext);
    uint32_t height = dmGraphics::GetWindowHeight(engine->m_GraphicsContext);
    script->m_FunctionReferences[dmRender::RENDER_SCRIPT_FUNCTION_UPDATE] = original;
    dmScript::Unref(L, LUA_REGISTRYINDEX, callback);
    dmPlatform::SetWindowSize(engine->m_Window, 128, 96);
    g_Flipped = 0;
    dmEngine::StepFrames(engine, 0.0f, 1);
    uint32_t flipped = g_Flipped;
    dmEngine::Delete(engine);
    dmEngineFinalize();
    ASSERT_EQ(0u, width);
    ASSERT_EQ(0u, height);
    ASSERT_EQ(0u, command_count);
    ASSERT_EQ(1u, flipped);
}

// A render timer that resizes to zero must skip Lua update and still finish the opened graphics frame.
TEST_F(EngineTest, ZeroSizeResizeFromRenderTimer)
{
    InitializeTestEngine();
    dmEngine::HEngine engine = dmEngine::New(0);
    char project_path[512];
    MAKE_PATH(project_path, "/game.projectc");
    const char* argv[] = { "dmengine", "--config=dmengine.unload_builtins=0", project_path };
    ASSERT_TRUE(dmEngine::Init(engine, DM_ARRAY_SIZE(argv), (char**) argv, true));
    dmRender::HRenderScriptInstance instance = engine->m_RenderScriptPrototype->m_Instance;
    dmRender::HRenderScript script = instance->m_RenderScript;
    lua_State* L = instance->m_RenderContext->m_Recording.m_RenderScriptContext.m_LuaState;
    const char* source =
        "return function(self)\n"
        "    self.zero_size_updates = (self.zero_size_updates or 0) + 1\n"
        "    timer.delay(0, false, function() window.set_size(0, 0) end)\n"
        "end";
    ASSERT_EQ(0, luaL_loadstring(L, source));
    ASSERT_EQ(0, lua_pcall(L, 0, 1, 0));
    int callback = dmScript::Ref(L, LUA_REGISTRYINDEX);
    int original = script->m_FunctionReferences[dmRender::RENDER_SCRIPT_FUNCTION_UPDATE];
    script->m_FunctionReferences[dmRender::RENDER_SCRIPT_FUNCTION_UPDATE] = callback;
    uint32_t begin_count = dmGraphics::TestGetBeginFrameCount(engine->m_GraphicsContext);
    uint32_t flip_count = dmGraphics::TestGetFlipCount(engine->m_GraphicsContext);
    dmEngine::StepFrames(engine, 1.0f / 60.0f, 1);
    dmEngine::StepFrames(engine, 1.0f / 60.0f, 1);
    uint32_t width = dmGraphics::GetWindowWidth(engine->m_GraphicsContext);
    uint32_t height = dmGraphics::GetWindowHeight(engine->m_GraphicsContext);
    uint32_t begun = dmGraphics::TestGetBeginFrameCount(engine->m_GraphicsContext) - begin_count;
    uint32_t flipped = dmGraphics::TestGetFlipCount(engine->m_GraphicsContext) - flip_count;
    lua_rawgeti(L, LUA_REGISTRYINDEX, instance->m_RenderScriptDataReference);
    lua_getfield(L, -1, "zero_size_updates");
    uint32_t updates = (uint32_t) lua_tointeger(L, -1);
    lua_pop(L, 2);
    script->m_FunctionReferences[dmRender::RENDER_SCRIPT_FUNCTION_UPDATE] = original;
    dmScript::Unref(L, LUA_REGISTRYINDEX, callback);
    dmPlatform::SetWindowSize(engine->m_Window, 128, 96);
    dmEngine::StepFrames(engine, 1.0f / 60.0f, 1);
    dmEngine::Delete(engine);
    dmEngineFinalize();
    ASSERT_EQ(0u, width);
    ASSERT_EQ(0u, height);
    ASSERT_EQ(1u, updates);
    ASSERT_EQ(2u, begun);
    ASSERT_EQ(begun, flipped);
}

// A timer restoring a surface that BeginFrame could not acquire must wait until the next frame to draw.
TEST_F(EngineTest, ZeroSizeBeginFrameTimerRestoration)
{
    InitializeTestEngine();
    dmEngine::HEngine engine = dmEngine::New(0);
    char project_path[512];
    MAKE_PATH(project_path, "/game.projectc");
    const char* argv[] = { "dmengine", "--config=dmengine.unload_builtins=0", project_path };
    ASSERT_TRUE(dmEngine::Init(engine, DM_ARRAY_SIZE(argv), (char**) argv, true));
    dmRender::HRenderScriptInstance instance = engine->m_RenderScriptPrototype->m_Instance;
    dmRender::HRenderScript script = instance->m_RenderScript;
    lua_State* L = instance->m_RenderContext->m_Recording.m_RenderScriptContext.m_LuaState;
    const char* source =
        "return function(self)\n"
        "    self.updates = (self.updates or 0) + 1\n"
        "    if self.updates == 1 then\n"
        "        timer.delay(0, false, function()\n"
        "            window.set_size(128, 96)\n"
        "            render.set_view(vmath.matrix4_translation(vmath.vector3(9, 0, 0)))\n"
        "        end)\n"
        "    end\n"
        "end";
    ASSERT_EQ(0, luaL_loadstring(L, source));
    ASSERT_EQ(0, lua_pcall(L, 0, 1, 0));
    int callback = dmScript::Ref(L, LUA_REGISTRYINDEX);
    int original = script->m_FunctionReferences[dmRender::RENDER_SCRIPT_FUNCTION_UPDATE];
    script->m_FunctionReferences[dmRender::RENDER_SCRIPT_FUNCTION_UPDATE] = callback;
    dmEngine::StepFrames(engine, 0.125f, 1);
    float previous_view = dmRender::GetViewMatrix(engine->m_RenderContext).getTranslation().getX();
    uint32_t begin_count = dmGraphics::TestGetBeginFrameCount(engine->m_GraphicsContext);
    uint32_t flip_count = dmGraphics::TestGetFlipCount(engine->m_GraphicsContext);
    g_ResizeToZeroOnBeginFrame = true;
    dmEngine::StepFrames(engine, 0.125f, 1);
    EXPECT_FALSE(g_ResizeToZeroOnBeginFrame);
    g_ResizeToZeroOnBeginFrame = false;
    EXPECT_EQ(128u, dmGraphics::GetWindowWidth(engine->m_GraphicsContext));
    EXPECT_EQ(96u, dmGraphics::GetWindowHeight(engine->m_GraphicsContext));
    EXPECT_EQ(previous_view, dmRender::GetViewMatrix(engine->m_RenderContext).getTranslation().getX());
    EXPECT_EQ(begin_count + 1, dmGraphics::TestGetBeginFrameCount(engine->m_GraphicsContext));
    EXPECT_EQ(flip_count + 1, dmGraphics::TestGetFlipCount(engine->m_GraphicsContext));
    lua_rawgeti(L, LUA_REGISTRYINDEX, instance->m_RenderScriptDataReference);
    lua_getfield(L, -1, "updates");
    EXPECT_EQ(1, lua_tointeger(L, -1));
    lua_pop(L, 2);
    dmEngine::StepFrames(engine, 0.125f, 1);
    EXPECT_EQ(begin_count + 2, dmGraphics::TestGetBeginFrameCount(engine->m_GraphicsContext));
    EXPECT_EQ(flip_count + 2, dmGraphics::TestGetFlipCount(engine->m_GraphicsContext));
    lua_rawgeti(L, LUA_REGISTRYINDEX, instance->m_RenderScriptDataReference);
    lua_getfield(L, -1, "updates");
    EXPECT_EQ(2, lua_tointeger(L, -1));
    lua_pop(L, 2);
    script->m_FunctionReferences[dmRender::RENDER_SCRIPT_FUNCTION_UPDATE] = original;
    dmScript::Unref(L, LUA_REGISTRYINDEX, callback);
    dmEngine::Delete(engine);
    dmEngineFinalize();
}

// Render timers must advance once per simulation frame while drawing is suspended, including a timer-driven restoration.
TEST_F(EngineTest, ZeroSizeRenderTimerRestoresWindow)
{
    InitializeTestEngine();
    dmEngine::HEngine engine = dmEngine::New(0);
    char project_path[512];
    MAKE_PATH(project_path, "/game.projectc");
    const char* argv[] = { "dmengine", "--config=dmengine.unload_builtins=0", project_path };
    ASSERT_TRUE(dmEngine::Init(engine, DM_ARRAY_SIZE(argv), (char**) argv, true));
    dmRender::HRenderCamera camera = dmRender::NewRenderCamera(engine->m_RenderContext);
    dmRender::HRenderScriptInstance instance = engine->m_RenderScriptPrototype->m_Instance;
    dmRender::HRenderScript script = instance->m_RenderScript;
    lua_State* L = instance->m_RenderContext->m_Recording.m_RenderScriptContext.m_LuaState;
    const char* source =
        "return function(self)\n"
        "    self.updates = (self.updates or 0) + 1\n"
        "    if self.updates == 1 then\n"
        "        self.timer = timer.delay(0, true, function(self, handle, elapsed)\n"
        "            self.ticks = (self.ticks or 0) + 1\n"
        "            self.elapsed = (self.elapsed or 0) + elapsed\n"
        "            render.set_camera(camera.get_cameras()[1], {use_frustum = true})\n"
        "            render.set_view(vmath.matrix4_translation(vmath.vector3(9, 0, 0)))\n"
        "            if self.ticks == 2 then window.set_size(128, 96) end\n"
        "        end)\n"
        "        window.set_size(0, 0)\n"
        "    else\n"
        "        timer.cancel(self.timer)\n"
        "        render.set_camera()\n"
        "    end\n"
        "end";
    ASSERT_EQ(0, luaL_loadstring(L, source));
    ASSERT_EQ(0, lua_pcall(L, 0, 1, 0));
    int callback = dmScript::Ref(L, LUA_REGISTRYINDEX);
    int original = script->m_FunctionReferences[dmRender::RENDER_SCRIPT_FUNCTION_UPDATE];
    script->m_FunctionReferences[dmRender::RENDER_SCRIPT_FUNCTION_UPDATE] = callback;
    uint32_t begin_count = dmGraphics::TestGetBeginFrameCount(engine->m_GraphicsContext);
    uint32_t flip_count = dmGraphics::TestGetFlipCount(engine->m_GraphicsContext);
    float previous_view = dmRender::GetViewMatrix(engine->m_RenderContext).getTranslation().getX();
    dmEngine::StepFrames(engine, 0.125f, 1);
    for (uint32_t frame = 0; frame < 2; ++frame)
    {
        dmEngine::StepFrames(engine, 0.125f, 1);
        EXPECT_EQ(begin_count + 1, dmGraphics::TestGetBeginFrameCount(engine->m_GraphicsContext));
        EXPECT_EQ(flip_count + 1, dmGraphics::TestGetFlipCount(engine->m_GraphicsContext));
        EXPECT_EQ(previous_view, dmRender::GetViewMatrix(engine->m_RenderContext).getTranslation().getX());
        EXPECT_EQ((dmRender::HRenderCamera)0, instance->m_SelectedRenderCamera);
        EXPECT_FALSE(instance->m_SelectedCameraUseFrustum);
        EXPECT_EQ(0u, instance->m_CommandBuffer.Size());
        if (instance->m_ScratchFrame)
        {
            EXPECT_EQ(0u, dmRender::GetRenderFrameUsage(instance->m_ScratchFrame).m_TableCount);
        }
    }

    EXPECT_EQ(128u, dmGraphics::GetWindowWidth(engine->m_GraphicsContext));
    EXPECT_EQ(96u, dmGraphics::GetWindowHeight(engine->m_GraphicsContext));
    lua_rawgeti(L, LUA_REGISTRYINDEX, instance->m_RenderScriptDataReference);
    lua_getfield(L, -1, "updates");
    EXPECT_EQ(1, lua_tointeger(L, -1));
    lua_pop(L, 2);
    dmEngine::StepFrames(engine, 0.125f, 1);
    EXPECT_EQ(begin_count + 2, dmGraphics::TestGetBeginFrameCount(engine->m_GraphicsContext));
    EXPECT_EQ(flip_count + 2, dmGraphics::TestGetFlipCount(engine->m_GraphicsContext));
    lua_rawgeti(L, LUA_REGISTRYINDEX, instance->m_RenderScriptDataReference);
    lua_getfield(L, -1, "updates");
    EXPECT_EQ(2, lua_tointeger(L, -1));
    lua_pop(L, 1);
    lua_getfield(L, -1, "ticks");
    EXPECT_EQ(3, lua_tointeger(L, -1));
    lua_pop(L, 1);
    lua_getfield(L, -1, "elapsed");
    EXPECT_EQ(0.375f, (float)lua_tonumber(L, -1));
    lua_pop(L, 2);
    script->m_FunctionReferences[dmRender::RENDER_SCRIPT_FUNCTION_UPDATE] = original;
    dmScript::Unref(L, LUA_REGISTRYINDEX, callback);
    dmRender::DeleteRenderCamera(engine->m_RenderContext, camera);
    dmEngine::Delete(engine);
    dmEngineFinalize();
}

class ZeroSizeRenderSuspensionTest : public EngineParamsTest<bool>
{
};

// Zero-size resizes must respect render suspension and resume timers only after rendering is explicitly enabled again.
TEST_P(ZeroSizeRenderSuspensionTest, PreservesSuspension)
{
    char project_path[512];
    MAKE_PATH(project_path, "/game.projectc");
    const char* argv[] = { "dmengine", "--config=dmengine.unload_builtins=0", project_path };
    ASSERT_TRUE(dmEngine::Init(m_Engine, DM_ARRAY_SIZE(argv), (char**) argv, true));
    dmRender::HRenderScriptInstance instance = m_Engine->m_RenderScriptPrototype->m_Instance;
    dmRender::HRenderScript script = instance->m_RenderScript;
    lua_State* L = instance->m_RenderContext->m_Recording.m_RenderScriptContext.m_LuaState;
    const char* source =
        "return function(self)\n"
        "    self.updates = (self.updates or 0) + 1\n"
        "    if not self.timer then\n"
        "        self.ticks = 0\n"
        "        self.timer = timer.delay(0, true, function(self) self.ticks = self.ticks + 1 end)\n"
        "    end\n"
        "end";
    ASSERT_EQ(0, luaL_loadstring(L, source));
    ASSERT_EQ(0, lua_pcall(L, 0, 1, 0));
    int callback = dmScript::Ref(L, LUA_REGISTRYINDEX);
    int original = script->m_FunctionReferences[dmRender::RENDER_SCRIPT_FUNCTION_UPDATE];
    script->m_FunctionReferences[dmRender::RENDER_SCRIPT_FUNCTION_UPDATE] = callback;
    dmEngine::StepFrames(m_Engine, 0.125f, 1);
    if (GetParam())
    {
        dmRender::SetRenderPause(m_Engine->m_RenderContext, 1);
    }
    else
    {
        dmEngine::SetRenderEnabled(false);
    }

    // Stay suspended through zero and restoration, then resume first at zero and finally at a drawable size.
    const uint32_t sizes[][2] = { { 128, 96 }, { 0, 0 }, { 128, 96 }, { 0, 0 }, { 128, 96 } };
    for (uint32_t phase = 0; phase < DM_ARRAY_SIZE(sizes); ++phase)
    {
        dmPlatform::SetWindowSize(m_Engine->m_Window, sizes[phase][0], sizes[phase][1]);
        if (phase == 3)
        {
            dmEngine::SetRenderEnabled(true);
            dmRender::SetRenderPause(m_Engine->m_RenderContext, 0);
        }

        dmEngine::StepFrames(m_Engine, 0.125f, phase < 3 ? 2 : 1);
        lua_rawgeti(L, LUA_REGISTRYINDEX, instance->m_RenderScriptDataReference);
        lua_getfield(L, -1, "ticks");
        EXPECT_EQ(phase < 3 ? 0 : (int) phase - 2, lua_tointeger(L, -1));
        lua_pop(L, 1);
        lua_getfield(L, -1, "updates");
        EXPECT_EQ(phase == 4 ? 2 : 1, lua_tointeger(L, -1));
        lua_pop(L, 2);
    }

    dmEngine::SetRenderEnabled(true);
    dmRender::SetRenderPause(m_Engine->m_RenderContext, 0);
    script->m_FunctionReferences[dmRender::RENDER_SCRIPT_FUNCTION_UPDATE] = original;
    dmScript::Unref(L, LUA_REGISTRYINDEX, callback);
}

const bool zero_size_render_suspension_modes[] = { false, true };
INSTANTIATE_TEST_CASE_P(ZeroSizeRenderSuspension, ZeroSizeRenderSuspensionTest, jc_test_values_in(zero_size_render_suspension_modes));

class ZeroSizeCameraSelectionTest : public EngineParamsTest<bool>
{
};

// Cancelling a frame must roll back camera selection and frustum use for engine submission and synchronous updates.
TEST_P(ZeroSizeCameraSelectionTest, CancelledSelection)
{
    char project_path[512];
    MAKE_PATH(project_path, "/game.projectc");
    const char* argv[] = { "dmengine", "--config=dmengine.unload_builtins=0", project_path };
    bool initialized = dmEngine::Init(m_Engine, DM_ARRAY_SIZE(argv), (char**) argv, true);
    EXPECT_TRUE(initialized);
    if (!initialized)
    {
        return;
    }

    dmRender::HRenderContext context = m_Engine->m_RenderContext;
    dmRender::HRenderCamera camera = dmRender::NewRenderCamera(context);
    dmRender::RenderCameraData data = {};
    data.m_Viewport = dmVMath::Vector4(0.0f, 0.0f, 1.0f, 1.0f);
    data.m_Fov = 0.75f;
    data.m_NearZ = 0.1f;
    data.m_FarZ = 100.0f;
    data.m_AspectRatio = 1.0f;
    dmRender::SetRenderCameraData(context, camera, &data);
    dmVMath::Point3 position(7, 0, 0);
    dmVMath::Quat rotation = dmVMath::Quat::identity();
    dmRender::UpdateRenderCamera(context, camera, &position, &rotation);
    dmRender::HRenderScriptInstance instance = m_Engine->m_RenderScriptPrototype->m_Instance;
    dmRender::HRenderScript script = instance->m_RenderScript;
    lua_State* L = instance->m_RenderContext->m_Recording.m_RenderScriptContext.m_LuaState;
    const char* source =
        "return function(self)\n"
        "    self.attempt = (self.attempt or 0) + 1\n"
        "    render.set_view(vmath.matrix4())\n"
        "    if self.attempt == 1 or self.attempt == 5 then\n"
        "        render.set_camera(camera.get_cameras()[1], {use_frustum = true})\n"
        "    elseif self.attempt == 2 or self.attempt == 4 then\n"
        "        render.set_camera()\n"
        "    end\n"
        "    if self.attempt == 2 or self.attempt == 5 then window.set_size(0, 0) end\n"
        "    render.draw(render.predicate({'tag'}))\n"
        "end";
    EXPECT_EQ(0, luaL_loadstring(L, source));
    EXPECT_EQ(0, lua_pcall(L, 0, 1, 0));
    int callback = dmScript::Ref(L, LUA_REGISTRYINDEX);
    int original = script->m_FunctionReferences[dmRender::RENDER_SCRIPT_FUNCTION_UPDATE];
    script->m_FunctionReferences[dmRender::RENDER_SCRIPT_FUNCTION_UPDATE] = callback;
    for (uint32_t attempt = 1; attempt <= 6; ++attempt)
    {
        dmPlatform::SetWindowSize(m_Engine->m_Window, 128, 96);
        if (GetParam())
        {
            EXPECT_EQ(dmRender::RENDER_SCRIPT_RESULT_OK, dmRender::UpdateRenderScriptInstance(instance, 0.0f));
        }
        else
        {
            dmEngine::StepFrames(m_Engine, 0.0f, 1);
        }

        const bool selected = attempt <= 3;
        EXPECT_EQ(selected ? camera : (dmRender::HRenderCamera)0, instance->m_SelectedRenderCamera);
        EXPECT_EQ(selected, instance->m_SelectedCameraUseFrustum != 0);
        EXPECT_EQ(selected ? -7.0f : 0.0f, dmRender::GetViewMatrix(context).getTranslation().getX());
    }

    script->m_FunctionReferences[dmRender::RENDER_SCRIPT_FUNCTION_UPDATE] = original;
    dmScript::Unref(L, LUA_REGISTRYINDEX, callback);
    dmRender::DeleteRenderCamera(context, camera);
}

const bool zero_size_camera_selection_synchronous[] = { false, true };
INSTANTIATE_TEST_CASE_P(ZeroSizeCameraSelection, ZeroSizeCameraSelectionTest, jc_test_values_in(zero_size_camera_selection_synchronous));

static const char* g_DeprecatedEngineContextNames[] = {
    "dmEngine::GetConfigFile is deprecated.",
    "dmEngine::GetWebServer is deprecated.",
    "dmEngine::GetGameObjectRegister is deprecated.",
    "dmEngine::GetHIDContext is deprecated.",
};
static uint32_t g_DeprecatedEngineContextWarnings[4];

static void CaptureDeprecatedEngineContextWarning(LogSeverity severity, const char*, const char* message)
{
    if (severity != LOG_SEVERITY_WARNING)
    {
        return;
    }
    for (uint32_t i = 0; i < DM_ARRAY_SIZE(g_DeprecatedEngineContextNames); ++i)
    {
        if (strstr(message, g_DeprecatedEngineContextNames[i]))
        {
            ++g_DeprecatedEngineContextWarnings[i];
        }
    }
}

#if defined(__clang__)
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
#elif defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wdeprecated-declarations"
#elif defined(_MSC_VER)
#pragma warning(push)
#pragma warning(disable:4996)
#endif

// Deprecated helpers preserve context identity and warn once per helper across repeated calls.
TEST(dmEngine, DeprecatedContextAccessors)
{
    int contexts[4] = { 1, 2, 3, 4 };
    HContextRegistry registry = ContextRegistryCreate();
    ContextRegistrySet(registry, CONFIGFILE_CONTEXT_NAME, &contexts[0]);
    ContextRegistrySet(registry, WEBSERVER_CONTEXT_NAME, &contexts[1]);
    ContextRegistrySet(registry, GAMEOBJECT_CONTEXT_NAME, &contexts[2]);
    ContextRegistrySet(registry, HID_CONTEXT_NAME, &contexts[3]);
    dmExtension::AppParams params;
    dmExtension::AppParamsInitialize(&params);
    ExtensionAppParamsSetContextRegistry(&params, registry);

    memset(g_DeprecatedEngineContextWarnings, 0, sizeof(g_DeprecatedEngineContextWarnings));
    LogSeverity level = dmLogGetLevel();
    dmLogSetLevel(LOG_SEVERITY_WARNING);
    dmLog::LogParams log_params;
    dmLog::LogInitialize(&log_params);
    dmLogRegisterListener(CaptureDeprecatedEngineContextWarning);
    bool contexts_valid = true;
    for (uint32_t i = 0; i < 2; ++i)
    {
        contexts_valid &= dmEngine::GetConfigFile(&params) == (dmConfigFile::HConfig)&contexts[0];
        contexts_valid &= dmEngine::GetWebServer(&params) == (dmWebServer::HServer)&contexts[1];
        contexts_valid &= dmEngine::GetGameObjectRegister(&params) == (dmGameObject::HRegister)&contexts[2];
        contexts_valid &= dmEngine::GetHIDContext(&params) == (dmHID::HContext)&contexts[3];
    }
    dmLog::LogFinalize();
    dmLogUnregisterListener(CaptureDeprecatedEngineContextWarning);
    dmLogSetLevel(level);
    dmExtension::AppParamsFinalize(&params);
    ContextRegistryDestroy(registry);

    ASSERT_TRUE(contexts_valid);
    for (uint32_t i = 0; i < DM_ARRAY_SIZE(g_DeprecatedEngineContextWarnings); ++i)
    {
        ASSERT_EQ(1u, g_DeprecatedEngineContextWarnings[i]);
    }
}

#if defined(__clang__)
#pragma clang diagnostic pop
#elif defined(__GNUC__)
#pragma GCC diagnostic pop
#elif defined(_MSC_VER)
#pragma warning(pop)
#endif

// App and update parameters share the engine registry before initialization; standalone and missing entries are supported.
TEST_F(EngineTest, ExtensionEngineContext)
{
    InitializeTestEngine();
    dmEngine::HEngine engine = dmEngine::New(0);
    dmExtension::Params params;
    dmExtension::ParamsInitialize(&params);
    dmExtension::AppParams app_params;
    dmExtension::AppParamsInitialize(&app_params);
    bool standalone = dmExtension::ParamsGetContextRegistry(&params) == 0 &&
                      dmExtension::AppParamsGetContextRegistry(&app_params) == 0;
    HContextRegistry empty = ContextRegistryCreate();
    ExtensionParamsSetContextRegistry(&params, empty);
    ExtensionAppParamsSetContextRegistry(&app_params, empty);
    bool missing = dmExtension::ParamsGetContextRegistry(&params) == empty &&
                   dmExtension::AppParamsGetContextRegistry(&app_params) == empty &&
                   ContextRegistryGet(empty, ENGINE_CONTEXT_NAME) == 0;
    ExtensionParamsSetContextRegistry(&params, engine->m_ContextRegistry);
    ExtensionAppParamsSetContextRegistry(&app_params, engine->m_ContextRegistry);
    HContextRegistry registry = dmExtension::ParamsGetContextRegistry(&params);
    bool source = registry == engine->m_ContextRegistry && dmExtension::AppParamsGetContextRegistry(&app_params) == registry &&
                  ContextRegistryGet(registry, ENGINE_CONTEXT_NAME) == engine &&
                  ContextRegistryGetByHash(registry, dmHashString64(ENGINE_CONTEXT_NAME)) == engine;
    dmExtension::AppParamsFinalize(&app_params);
    dmExtension::ParamsFinalize(&params);
    ContextRegistryDestroy(empty);
    dmEngine::Delete(engine);
    dmEngineFinalize();
    ASSERT_TRUE(standalone);
    ASSERT_TRUE(missing);
    ASSERT_TRUE(source);
}

static EngineEventObservations RunEngineEventCycle(bool fail_initialization)
{
    InitializeTestEngine();
    memset(&g_EngineEvents, 0, sizeof(g_EngineEvents));
    g_EngineEvents.m_PayloadValid = true;
    g_EngineEvents.m_WindowStateApplied = true;
    g_EngineEvents.m_Engine = dmEngine::New(0);
    g_EngineEvents.m_WindowAccessorValid = dmEngine::GetWindow(g_EngineEvents.m_Engine) == 0;
    g_ObserveEngineEvents = true;

    char project_path[512];
    MAKE_PATH(project_path, "/game.projectc");
    const char* argv[] = {
        "dmengine", "--config=dmengine.unload_builtins=0", project_path, "--config=bootstrap.main_collection=/missing_event_test.collectionc"
    };
    g_EngineEvents.m_InitSucceeded = dmEngine::Init(g_EngineEvents.m_Engine, fail_initialization ? DM_ARRAY_SIZE(argv) : DM_ARRAY_SIZE(argv) - 1, (char**)argv, true);
    if (g_EngineEvents.m_InitSucceeded)
    {
        g_EngineEvents.m_Resized = 0;
        dmEngine::OnWindowResize(g_EngineEvents.m_Engine, 321, 123);
    }
    dmEngine::Delete(g_EngineEvents.m_Engine);
    dmEngineFinalize();
    g_ObserveEngineEvents = false;
    g_EngineEvents.m_Engine = 0;
    return g_EngineEvents;
}

// Observers independently iterate the current ordered view before Lua consumption, including held/released and empty updates.
TEST_F(EngineTest, InputObserversBeforeFocusedDispatch)
{
    InitializeTestEngine();
    dmEngine::HEngine engine = dmEngine::New(0);
    char project_path[512];
    MAKE_PATH(project_path, "/game.projectc");
    const char* argv[] = {
        "dmengine",
        "--config=dmengine.unload_builtins=0",
        "--config=display.update_frequency=0",
        "--config=input.repeat_delay=0",
        "--config=input.repeat_interval=1",
        "--config=bootstrap.main_collection=/input_observer/input_observer.collectionc",
        "--config=input.game_binding=/input_observer/input_observer.input_bindingc",
        project_path
    };

    bool initialized = dmEngine::Init(engine, DM_ARRAY_SIZE(argv), (char**)argv, true);
    InputObserverContext ctx = {};
    InputObservation observations[5][2];
    uint32_t lua_calls[5] = {};
    ctx.m_Engine = engine;
    if (initialized)
    {
        ctx.m_L = dmScript::GetLuaState(engine->m_ScriptContext);
        ctx.m_Valid = true;
        g_InputObserver = &ctx;

        // The null HID backend preserves injected key state across polling.
        dmHID::HKeyboard keyboard = dmHID::GetKeyboard(engine->m_HidContext, 0);
        for (uint32_t frame = 0; frame < DM_ARRAY_SIZE(observations); ++frame)
        {
            dmHID::SetKey(keyboard, dmHID::KEY_UP, frame == 1 || frame == 2);
            if (frame == 1)
            {
                dmHID::AddKeyboardChar(engine->m_HidContext, 'A');
            }

            dmEngine::Step(engine);
            dmInput::ActionIterator outside = dmInput::IterateActions(engine->m_InputContext);
            uint32_t outside_count = 0;
            while (dmInput::ActionIterateNext(&outside))
            {
                ++outside_count;
            }
            ctx.m_Valid &= outside_count == ctx.m_Observers[0].m_Count;
            for (uint32_t observer = 0; observer < DM_ARRAY_SIZE(ctx.m_Observers); ++observer)
            {
                observations[frame][observer] = ctx.m_Observers[observer];
            }
            lua_calls[frame] = InputLuaCalls(ctx.m_L);
        }
    }

    dmEngine::Delete(engine);
    dmEngineFinalize();

    g_InputObserver = 0;

    ASSERT_TRUE(initialized);
    ASSERT_TRUE(ctx.m_Valid);
    const uint32_t counts[] = { 0, 2, 1, 1, 0 };
    const uint32_t before_lua[] = { 0, 0, 2, 3, 4 };
    const uint32_t after_lua[] = { 0, 2, 3, 4, 4 };
    for (uint32_t frame = 0; frame < DM_ARRAY_SIZE(observations); ++frame)
    {
        ASSERT_EQ(after_lua[frame], lua_calls[frame]);
        for (uint32_t observer = 0; observer < DM_ARRAY_SIZE(ctx.m_Observers); ++observer)
        {
            const InputObservation& seen = observations[frame][observer];
            ASSERT_EQ(frame + 1, seen.m_Calls);
            ASSERT_EQ(counts[frame], seen.m_Count);
            ASSERT_EQ(before_lua[frame], seen.m_LuaCalls);
            if (counts[frame])
            {
                ASSERT_EQ(dmHashString64("up"), seen.m_Actions[0].m_Id);
                ASSERT_EQ(dmInput::ACTION_SOURCE_KEYBOARD, seen.m_Actions[0].m_Source);
                ASSERT_EQ(frame != 3 ? 1.0f : 0.0f, seen.m_Actions[0].m_Value);
                ASSERT_EQ(frame == 1, seen.m_Actions[0].m_Pressed != 0);
                ASSERT_EQ(frame == 2, seen.m_Actions[0].m_Repeated != 0);
                ASSERT_EQ(frame == 3, seen.m_Actions[0].m_Released != 0);
            }
            if (frame == 1)
            {
                ASSERT_EQ(dmHashString64("text"), seen.m_Actions[1].m_Id);
                ASSERT_EQ(dmInput::ACTION_SOURCE_TEXT, seen.m_Actions[1].m_Source);
            }
        }
    }
    ASSERT_EQ(5u, ctx.m_Observers[0].m_Calls);
    ASSERT_EQ(5u, ctx.m_Observers[1].m_Calls);
}

// Gamepad metadata survives disconnect/reconnect and a binding reload between observers.
TEST_F(EngineTest, GamepadActionMetadata)
{
    InitializeTestEngine();
    dmEngine::HEngine engine = dmEngine::New(0);
    char project_path[512];
    MAKE_PATH(project_path, "/game.projectc");
    const char* argv[] = {
        "dmengine",
        "--config=dmengine.unload_builtins=0",
        "--config=display.update_frequency=0",
        "--config=bootstrap.main_collection=/input_observer/input_observer.collectionc",
        "--config=input.game_binding=/input_observer/input_observer.input_bindingc",
        project_path
    };
    bool initialized = dmEngine::Init(engine, DM_ARRAY_SIZE(argv), (char**)argv, true);
    InputObserverContext ctx = {};
    InputObservation observations[7][2];
    const dmhash_t gamepad_name_hash = dmHashString64("null_device");
    if (initialized)
    {
        ctx.m_Engine = engine;
        ctx.m_L = dmScript::GetLuaState(engine->m_ScriptContext);
        ctx.m_Valid = true;
        g_InputObserver = &ctx;
        for (uint32_t frame = 0; frame < DM_ARRAY_SIZE(observations); ++frame)
        {
            if (frame == 1 || frame == 4)
            {
                dmHID::SetGamepadConnectivity(engine->m_HidContext, 0, true);
            }
            else if (frame == 3 || frame == 5)
            {
                dmHID::SetGamepadConnectivity(engine->m_HidContext, 0, false);
            }
            ctx.m_ReloadInputBinding = frame == 5;
            dmEngine::Step(engine);
            for (uint32_t observer = 0; observer < DM_ARRAY_SIZE(ctx.m_Observers); ++observer)
            {
                observations[frame][observer] = ctx.m_Observers[observer];
            }
        }
    }
    dmEngine::Delete(engine);
    dmEngineFinalize();
    g_InputObserver = 0;

    ASSERT_TRUE(initialized);
    ASSERT_TRUE(ctx.m_Valid);
    const uint32_t counts[] = { 0, 1, 0, 1, 1, 1, 0 };
    ASSERT_EQ(1u, ctx.m_InputBindingReloads);
    for (uint32_t frame = 0; frame < DM_ARRAY_SIZE(observations); ++frame)
    {
        for (uint32_t observer = 0; observer < DM_ARRAY_SIZE(ctx.m_Observers); ++observer)
        {
            const InputObservation& seen = observations[frame][observer];
            ASSERT_EQ(frame + 1, seen.m_Calls);
            ASSERT_EQ(counts[frame], seen.m_Count);
            if (counts[frame])
            {
                const ObservedInputAction& action = seen.m_Actions[0];
                bool connected = frame == 1 || frame == 4;
                ASSERT_EQ(dmHashString64(connected ? "connected" : "disconnected"), action.m_Id);
                ASSERT_EQ(dmInput::ACTION_SOURCE_GAMEPAD, action.m_Source);
                ASSERT_EQ(0u, action.m_GamepadIndex);
                ASSERT_EQ(connected, action.m_GamepadConnected);
                ASSERT_EQ(!connected, action.m_GamepadDisconnected);
                ASSERT_EQ(gamepad_name_hash, action.m_GamepadNameHash);
            }
        }
    }
}

// A step that exits before binding resolution must not publish a synthetic empty input batch.
TEST_F(EngineTest, SkippedInputResolutionHasNoEvent)
{
    InitializeTestEngine();
    dmEngine::HEngine engine = dmEngine::New(0);
    char project_path[512];
    MAKE_PATH(project_path, "/game.projectc");
    const char* argv[] = {
        "dmengine", "--config=dmengine.unload_builtins=0",
        "--config=bootstrap.main_collection=/input_observer/input_observer.collectionc", project_path
    };
    bool initialized = dmEngine::Init(engine, DM_ARRAY_SIZE(argv), (char**)argv, true);
    InputObserverContext ctx = {};
    if (initialized)
    {
        ctx.m_Engine = engine;
        ctx.m_L = dmScript::GetLuaState(engine->m_ScriptContext);
        ctx.m_Valid = true;
        g_InputObserver = &ctx;
        engine->m_QuitOnEsc = true;
        dmHID::SetKey(dmHID::GetKeyboard(engine->m_HidContext, 0), dmHID::KEY_ESC, true);
        dmEngine::Step(engine);
    }
    dmEngine::Delete(engine);
    dmEngineFinalize();
    g_InputObserver = 0;
    ASSERT_TRUE(initialized);
    ASSERT_EQ(0u, ctx.m_Observers[0].m_Calls);
    ASSERT_EQ(0u, ctx.m_Observers[1].m_Calls);
}

// Lifecycle handles expose the engine-owned window across startup, events and restarts.
TEST_F(EngineTest, GenericLifecycleEventsBeforeTeardown)
{
    for (uint32_t run = 0; run < 2; ++run)
    {
        EngineEventObservations events = RunEngineEventCycle(false);
        ASSERT_TRUE(events.m_InitSucceeded);
        ASSERT_EQ(1u, events.m_Initialized);
        ASSERT_EQ(1u, events.m_Deleted);
        ASSERT_EQ(1u, events.m_Finalized);
        ASSERT_TRUE(events.m_InitializedContexts);
        ASSERT_TRUE(events.m_DeletedContexts);
        ASSERT_TRUE(events.m_DeletedBeforeFinalize);
        ASSERT_TRUE(events.m_CollectionAliveAtDelete);
        ASSERT_TRUE(events.m_WindowStateApplied);
        ASSERT_TRUE(events.m_PayloadValid);
        ASSERT_TRUE(events.m_WindowAccessorValid);
        ASSERT_TRUE(events.m_InputClearedAtFinalize);
        ASSERT_TRUE(events.m_WindowClearedAtAppFinalize);
        ASSERT_EQ(3u, events.m_Resized);
        ASSERT_EQ(321u, events.m_Width);
        ASSERT_EQ(123u, events.m_Height);
    }
}

// Failed bootstrap initialization still emits generic engine-delete while the initialized systems remain alive.
TEST_F(EngineTest, GenericEngineDeleteAfterInitializationFailure)
{
    EngineEventObservations events = RunEngineEventCycle(true);
    ASSERT_FALSE(events.m_InitSucceeded);
    ASSERT_EQ(0u, events.m_Initialized);
    ASSERT_EQ(1u, events.m_Deleted);
    ASSERT_TRUE(events.m_DeletedBeforeFinalize);
    ASSERT_TRUE(events.m_DeletedContexts);
    ASSERT_TRUE(events.m_PayloadValid);
    ASSERT_TRUE(events.m_WindowAccessorValid);
    ASSERT_TRUE(events.m_WindowClearedAtAppFinalize);
}

// On native platforms dmEngine::Delete() leaves the job system running, and each one holds a TLS key. Android has 128 keys
// per process, which the engines created by this executable come close to.
static void DeleteTestEngine(dmEngine::HEngine engine)
{
#if defined(DM_HAS_THREADS) && !defined(__EMSCRIPTEN__)
    HJobContext jobs = engine->m_JobThreadContext;
    dmEngine::Delete(engine);
    JobSystemDestroy(jobs);
#else
    dmEngine::Delete(engine);
#endif
}

// A graphics context loss detected by the graphics adapter must reach extensions as a lost event, and the
// start of the resource reload as a restored event. Guards the engine forwarding of the render context events.
TEST_F(EngineTest, GraphicsContextEvents)
{
    InitializeTestEngine();
    dmEngine::HEngine engine = dmEngine::New(0);
    char project_path[512];
    MAKE_PATH(project_path, "/game.projectc");
    const char* argv[] = { "dmengine", "--config=dmengine.unload_builtins=0", project_path };
    bool initialized = dmEngine::Init(engine, DM_ARRAY_SIZE(argv), (char**)argv, true);

    memset(&g_GraphicsContextEvents, 0, sizeof(g_GraphicsContextEvents));
    g_GraphicsContextEvents.m_PayloadValid = true;
    uint32_t count_after_loss = 0;
    uint32_t count_after_platform_restore = 0;
    if (initialized)
    {
        g_ObserveGraphicsContextEvents = true;

        dmGraphics::NullContext* graphics = (dmGraphics::NullContext*)engine->m_GraphicsContext;
        graphics->m_PendingContextEvent = dmGraphics::CONTEXT_EVENT_LOST;
        dmEngine::Step(engine);
        count_after_loss = g_GraphicsContextEvents.m_Count;
        // The builtin render script starts the reload on the restore
        graphics->m_PendingContextEvent = dmGraphics::CONTEXT_EVENT_RESTORED;
        dmEngine::Step(engine);
        count_after_platform_restore = g_GraphicsContextEvents.m_Count;
        g_ObserveGraphicsContextEvents = false;
    }
    GraphicsContextEventObservations events = g_GraphicsContextEvents;
    DeleteTestEngine(engine);
    dmEngineFinalize();

    ASSERT_TRUE(initialized);
    ASSERT_TRUE(events.m_PayloadValid);
    ASSERT_EQ(1u, count_after_loss);
    ASSERT_EQ(dmEngine::GRAPHICS_CONTEXT_EVENT_LOST, events.m_Types[0]);
    ASSERT_EQ(2u, count_after_platform_restore);
    ASSERT_EQ(2u, events.m_Count);
    ASSERT_EQ(dmEngine::GRAPHICS_CONTEXT_EVENT_RESTORED, events.m_Types[1]);
}

static bool InitBuiltinRenderScriptTestEngine(dmEngine::HEngine engine)
{
    char project_path[512];
    MAKE_PATH(project_path, "/game.projectc");
    const char* argv[] = { "dmengine", "--config=dmengine.unload_builtins=0", project_path };
    return dmEngine::Init(engine, DM_ARRAY_SIZE(argv), (char**)argv, true);
}

static void StepWhileRenderPaused(dmEngine::HEngine engine)
{
    for (uint32_t i = 0; i < 100 && dmRender::IsRenderPaused(engine->m_RenderContext); ++i)
    {
        dmEngine::Step(engine);
    }
}

// The debug renderer program (draw_line, physics debug) is created from shader data embedded in the engine, not
// from a resource, so the resource reload doesn't visit it. Verifies that the reload restores it. Guards against
// debug geometry losing its shader after a context restore.
TEST_F(EngineTest, DebugRendererProgramRestored)
{
    InitializeTestEngine();
    dmEngine::HEngine engine = dmEngine::New(0);
    bool initialized = InitBuiltinRenderScriptTestEngine(engine);

    bool has_program = false;
    bool stale_after_loss = false;
    bool valid_after_reload = false;
    if (initialized)
    {
        dmRender::HMaterial material = engine->m_RenderContext->m_DebugRenderer.m_TypeData[0].m_RenderObject.m_Material;
        dmGraphics::NullProgram* program = material ? (dmGraphics::NullProgram*) dmRender::GetMaterialProgram(material) : 0;
        has_program = program != 0;
        if (has_program)
        {
            dmGraphics::NullContext* graphics = (dmGraphics::NullContext*)engine->m_GraphicsContext;
            graphics->m_PendingContextEvent = dmGraphics::CONTEXT_EVENT_LOST;
            dmEngine::Step(engine);
            stale_after_loss = program->m_GpuGeneration != graphics->m_GpuGeneration;

            // The builtin render script starts the reload on the restore
            graphics->m_PendingContextEvent = dmGraphics::CONTEXT_EVENT_RESTORED;
            dmEngine::Step(engine);
            valid_after_reload = program->m_GpuGeneration == graphics->m_GpuGeneration;
        }
    }
    DeleteTestEngine(engine);
    dmEngineFinalize();

    ASSERT_TRUE(initialized);
    ASSERT_TRUE(has_program);
    ASSERT_TRUE(stale_after_loss);
    ASSERT_TRUE(valid_after_reload);
}

// The builtin render script handles the context events. Verifies that a game using it resumes rendering after
// a context loss and restore. Guards against the builtin render script leaving rendering paused for good,
// since nothing recreated the resources.
TEST_F(EngineTest, DefaultRenderScriptResumesAfterRestore)
{
    InitializeTestEngine();
    dmEngine::HEngine engine = dmEngine::New(0);
    bool initialized = InitBuiltinRenderScriptTestEngine(engine);

    bool paused_while_lost = false;
    bool resumed = false;
    if (initialized)
    {
        dmGraphics::NullContext* graphics = (dmGraphics::NullContext*)engine->m_GraphicsContext;
        graphics->m_PendingContextEvent = dmGraphics::CONTEXT_EVENT_LOST;
        dmEngine::Step(engine);
        dmEngine::Step(engine);
        paused_while_lost = dmRender::IsRenderPaused(engine->m_RenderContext);

        graphics->m_PendingContextEvent = dmGraphics::CONTEXT_EVENT_RESTORED;
        StepWhileRenderPaused(engine);
        resumed = !dmRender::IsRenderPaused(engine->m_RenderContext);
    }
    DeleteTestEngine(engine);
    dmEngineFinalize();

    ASSERT_TRUE(initialized);
    ASSERT_TRUE(paused_while_lost);
    ASSERT_TRUE(resumed);
}

static void GetThrottledFrameCounts(dmEngine::HEngine engine, uint32_t steps, uint32_t* updates, uint32_t* draws)
{
    dmEngine::StepFrames(engine, 1.0f / 60.0f, steps);
    *updates = engine->m_Stats.m_FrameCount;
    *draws = ((dmGraphics::NullContext*)engine->m_GraphicsContext)->m_FlipCount;
}

// A throttled engine skips frames until there is input. Verifies that after a context restore it still draws, also when
// that isn't possible until later, and that it is idle before and after that. Guards against a blank window until the
// player's next input, and against a context loss or a frame that can't be drawn keeping the engine awake.
TEST_F(EngineTest, ThrottledEngineDrawsAfterRestore)
{
    enum { DRAWABLE, RENDERING_DISABLED, ZERO_SIZE, ICONIFIED, CONDITION_COUNT };
    for (uint32_t condition = 0; condition < CONDITION_COUNT; ++condition)
    {
        InitializeTestEngine();
        dmEngine::HEngine engine = dmEngine::New(0);
        bool initialized = InitBuiltinRenderScriptTestEngine(engine);

        bool resumed = false;
        uint32_t updates[6] = {};
        uint32_t draws[6] = {};
        if (initialized)
        {
            dmGraphics::NullContext* graphics = (dmGraphics::NullContext*)engine->m_GraphicsContext;
            const uint32_t width = dmPlatform::GetWindowWidth(engine->m_Window);
            const uint32_t height = dmPlatform::GetWindowHeight(engine->m_Window);
            engine->m_RunWhileIconified = true;
            dmEngine::Step(engine);
            dmEngine::SetEngineThrottle(engine, true, 0.0f);
            GetThrottledFrameCounts(engine, 5, &updates[0], &draws[0]);

            graphics->m_PendingContextEvent = dmGraphics::CONTEXT_EVENT_LOST;
            GetThrottledFrameCounts(engine, 5, &updates[1], &draws[1]);

            if (condition == RENDERING_DISABLED)
                dmEngine::SetRenderEnabled(false);
            else if (condition == ZERO_SIZE)
                dmPlatform::SetWindowSize(engine->m_Window, 0, 0);
            else if (condition == ICONIFIED)
                dmGraphics::IconifyWindow(engine->m_GraphicsContext);
            graphics->m_PendingContextEvent = dmGraphics::CONTEXT_EVENT_RESTORED;
            StepWhileRenderPaused(engine);
            resumed = !dmRender::IsRenderPaused(engine->m_RenderContext);
            GetThrottledFrameCounts(engine, 5, &updates[2], &draws[2]);
            GetThrottledFrameCounts(engine, 5, &updates[3], &draws[3]);

            if (condition == RENDERING_DISABLED)
                dmEngine::SetRenderEnabled(true);
            else if (condition == ZERO_SIZE)
                dmPlatform::SetWindowSize(engine->m_Window, width, height);
            else if (condition == ICONIFIED)
                dmPlatform::ShowWindow(engine->m_Window);
            GetThrottledFrameCounts(engine, 5, &updates[4], &draws[4]);
            GetThrottledFrameCounts(engine, 5, &updates[5], &draws[5]);
        }
        dmEngine::SetRenderEnabled(true);
        DeleteTestEngine(engine);
        dmEngineFinalize();

        ASSERT_TRUE(initialized);
        ASSERT_TRUE(resumed);
        for (uint32_t i = 0; i < DM_ARRAY_SIZE(updates); i += 2)
        {
            ASSERT_EQ(updates[i], updates[i + 1]);
            ASSERT_EQ(draws[i], draws[i + 1]);
        }
        const uint32_t drawn = condition == DRAWABLE ? 2 : 4;
        ASSERT_EQ(updates[1], updates[drawn - 1]);
        ASSERT_LT(draws[1], draws[drawn]);
        ASSERT_EQ(draws[drawn], draws[5]);
    }
}

// On iOS the app is killed for GPU work in the background. Verifies that a render.reload_resources() reload
// doesn't advance while the window is iconified, and finishes once the window is shown again. Guards against
// a pending reload keeping full frames and GPU uploads running in the background.
TEST_F(EngineTest, ResourceReloadWaitsWhileIconified)
{
    InitializeTestEngine();
    dmEngine::HEngine engine = dmEngine::New(0);
    bool initialized = InitBuiltinRenderScriptTestEngine(engine);

    bool started = false;
    bool paused_while_iconified = false;
    bool resumed_when_shown = false;
    if (initialized)
    {
        started = dmRender::StartResourceReload(engine->m_RenderContext, 0, 0);
        dmGraphics::IconifyWindow(engine->m_GraphicsContext);
        dmEngine::Step(engine);
        dmEngine::Step(engine);
        paused_while_iconified = dmRender::IsRenderPaused(engine->m_RenderContext);

        dmPlatform::ShowWindow(engine->m_Window);
        StepWhileRenderPaused(engine);
        resumed_when_shown = !dmRender::IsRenderPaused(engine->m_RenderContext);
    }
    DeleteTestEngine(engine);
    dmEngineFinalize();

    ASSERT_TRUE(initialized);
    ASSERT_TRUE(started);
    ASSERT_TRUE(paused_while_iconified);
    ASSERT_TRUE(resumed_when_shown);
}

// A lost context can be restored while the window is hidden, and the builtin render script then starts the
// reload. Verifies that the restore is still handled while the window is iconified, that it doesn't recreate GPU
// objects until the window is shown, and that the reload finishes then. Guards against the restore running the
// reload in the background, where iOS kills the app for GPU work.
TEST_F(EngineTest, ContextRestoreWhileIconifiedWaitsForShow)
{
    InitializeTestEngine();
    dmEngine::HEngine engine = dmEngine::New(0);
    bool initialized = InitBuiltinRenderScriptTestEngine(engine);

    bool has_program = false;
    bool lost = false;
    bool stale_while_iconified = false;
    bool paused_while_iconified = false;
    bool valid_when_shown = false;
    bool resumed_when_shown = false;
    if (initialized)
    {
        dmRender::HMaterial material = engine->m_RenderContext->m_DebugRenderer.m_TypeData[0].m_RenderObject.m_Material;
        dmGraphics::NullProgram* program = material ? (dmGraphics::NullProgram*) dmRender::GetMaterialProgram(material) : 0;
        has_program = program != 0;
        if (has_program)
        {
            dmGraphics::NullContext* graphics = (dmGraphics::NullContext*)engine->m_GraphicsContext;
            graphics->m_PendingContextEvent = dmGraphics::CONTEXT_EVENT_LOST;
            dmEngine::Step(engine);
            lost = program->m_GpuGeneration != graphics->m_GpuGeneration;

            dmGraphics::IconifyWindow(engine->m_GraphicsContext);
            dmEngine::Step(engine);

            graphics->m_PendingContextEvent = dmGraphics::CONTEXT_EVENT_RESTORED;
            dmEngine::Step(engine);
            dmEngine::Step(engine);
            stale_while_iconified = program->m_GpuGeneration != graphics->m_GpuGeneration;
            paused_while_iconified = dmRender::IsRenderPaused(engine->m_RenderContext);

            dmPlatform::ShowWindow(engine->m_Window);
            StepWhileRenderPaused(engine);
            valid_when_shown = program->m_GpuGeneration == graphics->m_GpuGeneration;
            resumed_when_shown = !dmRender::IsRenderPaused(engine->m_RenderContext);
        }
    }
    DeleteTestEngine(engine);
    dmEngineFinalize();

    ASSERT_TRUE(initialized);
    ASSERT_TRUE(has_program);
    ASSERT_TRUE(lost);
    ASSERT_TRUE(stale_while_iconified);
    ASSERT_TRUE(paused_while_iconified);
    ASSERT_TRUE(valid_when_shown);
    ASSERT_TRUE(resumed_when_shown);
}

struct ContextEventRecorder
{
    dmRender::RenderContextEventListener m_Forward;
    void*                                m_ForwardUserData;
    char                                 m_Sequence[16];
    uint32_t                             m_Length;
    dmRender::HRenderContext             m_RenderContext;
    uint32_t                             m_VersionAtRestore;
};
static ContextEventRecorder g_ContextEventRecorder;

static void RecordContextEvent(void* user_data, dmRender::RenderContextEvent event_type)
{
    ContextEventRecorder* recorder = &g_ContextEventRecorder;
    if (recorder->m_Length < sizeof(recorder->m_Sequence) - 1)
    {
        recorder->m_Sequence[recorder->m_Length++] = event_type == dmRender::CONTEXT_LOST ? 'L' : 'R';
    }
    if (event_type == dmRender::CONTEXT_RESTORED)
    {
        recorder->m_VersionAtRestore = dmRender::GetGraphicsContextVersion(recorder->m_RenderContext);
    }
    recorder->m_Forward(recorder->m_ForwardUserData, event_type);
}

// A context can be lost again before the reload of its restore began, here twice while the window is hidden, and
// a game can reload the resources without a loss. Verifies that the engine and the extensions get the lost and
// restored events alternately, and that the reload cancelled by the second loss leaks no Lua references. Guards
// against extensions seeing two losses in a row, or a restore of a context that wasn't lost, which would make them
// recreate GPU objects that are still alive. The graphics context version follows the restored events, and is
// already new when a listener gets one.
TEST_F(EngineTest, ContextEventsAlternateOverRepeatedLoss)
{
    InitializeTestEngine();
    dmEngine::HEngine engine = dmEngine::New(0);
    bool initialized = InitBuiltinRenderScriptTestEngine(engine);

    int refs_before = 0;
    int refs_after = 0;
    uint32_t version_before = 0;
    uint32_t version_after = 0;
    bool resumed_when_shown = false;
    memset(&g_ContextEventRecorder, 0, sizeof(g_ContextEventRecorder));
    if (initialized)
    {
        dmGraphics::NullContext* graphics = (dmGraphics::NullContext*)engine->m_GraphicsContext;
        g_ContextEventRecorder.m_Forward         = engine->m_RenderContext->m_ContextEventListener;
        g_ContextEventRecorder.m_ForwardUserData = engine->m_RenderContext->m_ContextEventListenerUserData;
        g_ContextEventRecorder.m_RenderContext   = engine->m_RenderContext;
        dmRender::SetRenderContextEventListener(engine->m_RenderContext, RecordContextEvent, 0);
        version_before = dmRender::GetGraphicsContextVersion(engine->m_RenderContext);

        dmEngine::Step(engine);
        refs_before = dmScript::GetLuaRefCount();
        dmGraphics::IconifyWindow(engine->m_GraphicsContext);
        for (int cycle = 0; cycle < 2; ++cycle)
        {
            graphics->m_PendingContextEvent = dmGraphics::CONTEXT_EVENT_LOST;
            dmEngine::Step(engine);
            graphics->m_PendingContextEvent = dmGraphics::CONTEXT_EVENT_RESTORED;
            dmEngine::Step(engine);
        }
        dmPlatform::ShowWindow(engine->m_Window);
        StepWhileRenderPaused(engine);
        resumed_when_shown = !dmRender::IsRenderPaused(engine->m_RenderContext);

        dmRender::StartResourceReload(engine->m_RenderContext, 0, 0);
        StepWhileRenderPaused(engine);
        refs_after = dmScript::GetLuaRefCount();
        version_after = dmRender::GetGraphicsContextVersion(engine->m_RenderContext);
        dmRender::SetRenderContextEventListener(engine->m_RenderContext, g_ContextEventRecorder.m_Forward, g_ContextEventRecorder.m_ForwardUserData);
    }
    DeleteTestEngine(engine);
    dmEngineFinalize();

    ASSERT_TRUE(initialized);
    ASSERT_TRUE(resumed_when_shown);
    ASSERT_STREQ("LR", g_ContextEventRecorder.m_Sequence);
    ASSERT_EQ(refs_before, refs_after);
    ASSERT_EQ(version_before + 1, version_after);
    ASSERT_EQ(version_after, g_ContextEventRecorder.m_VersionAtRestore);
}

// Nothing is rendered while the graphics context is lost. Verifies that the render script still receives
// its messages in those frames. Guards against draw_debug_text messages piling up during the loss and
// overflowing the text buffer in the first frame after the restore.
TEST_F(EngineTest, RenderScriptMessagesDispatchedWhileContextLost)
{
    InitializeTestEngine();
    dmEngine::HEngine engine = dmEngine::New(0);
    char project_path[512];
    MAKE_PATH(project_path, "/game.projectc");
    const char* argv[] = { "dmengine", "--config=dmengine.unload_builtins=0", project_path };
    bool initialized = dmEngine::Init(engine, DM_ARRAY_SIZE(argv), (char**)argv, true);

    bool paused = false;
    bool queued = false;
    bool pending_after_step = true;
    dmMessage::URL receiver;
    dmMessage::ResetURL(&receiver);
    if (initialized && dmMessage::GetSocket(dmRender::RENDER_SOCKET_NAME, &receiver.m_Socket) == dmMessage::RESULT_OK)
    {
        dmGraphics::NullContext* graphics = (dmGraphics::NullContext*)engine->m_GraphicsContext;
        graphics->m_PendingContextEvent = dmGraphics::CONTEXT_EVENT_LOST;
        dmEngine::Step(engine);
        paused = dmRender::IsRenderPaused(engine->m_RenderContext);

        dmMessage::URL sender;
        dmMessage::ResetURL(&sender);
        queued = dmMessage::Post(&sender, &receiver, dmHashString64("test_message"), 0, 0, 0, 0, 0) == dmMessage::RESULT_OK;
        dmEngine::Step(engine);
        pending_after_step = dmMessage::HasMessages(receiver.m_Socket);
    }
    DeleteTestEngine(engine);
    dmEngineFinalize();

    ASSERT_TRUE(initialized);
    ASSERT_TRUE(paused);
    ASSERT_TRUE(queued);
    ASSERT_FALSE(pending_after_step);
}

// Broadcasts during AppFinalize must not expose freed engine contexts after success or initialization failure.
TEST_F(EngineTest, AppFinalizeBroadcastContexts)
{
    for (uint32_t fail_initialization = 0; fail_initialization < 2; ++fail_initialization)
    {
        memset(&g_AppFinalizeBroadcast, 0, sizeof(g_AppFinalizeBroadcast));
        g_AppFinalizeBroadcast.m_ContextsCleared = true;
        g_AppFinalizeBroadcast.m_LiveContextsValid = true;
        g_ObserveAppFinalizeBroadcast = true;
        EngineEventObservations events = RunEngineEventCycle(fail_initialization != 0);
        g_ObserveAppFinalizeBroadcast = false;

        ASSERT_EQ(fail_initialization == 0, events.m_InitSucceeded);
        ASSERT_EQ(1u, g_AppFinalizeBroadcast.m_Received);
        ASSERT_TRUE(g_AppFinalizeBroadcast.m_ContextsCleared);
        ASSERT_TRUE(g_AppFinalizeBroadcast.m_LiveContextsValid);
        ASSERT_TRUE(g_AppFinalizeBroadcast.m_ReceiverFinalized);
    }
}

// Extension and engine time must agree after every update, including when delta time is zero.
TEST_F(EngineTest, ExtensionDeltaTime)
{
    InitializeTestEngine();
    dmEngine::HEngine engine = dmEngine::New(0);

    char project_path[512];
    MAKE_PATH(project_path, "/game.projectc");
    const char* argv[] = {
        "dmengine",
        "--config=dmengine.unload_builtins=0",
        "--config=display.update_frequency=0",
        project_path
    };

    ASSERT_TRUE(dmEngine::Init(engine, DM_ARRAY_SIZE(argv), (char**)argv, true));
    g_ExtensionTotalDT = 0.0f;
    g_ExtensionUpdateCount = 0;
    g_ExtensionFloatLookupSucceeded = true;

    dmEngine::Stats engine_stats[3];
    dmEngine::Stats extension_stats[DM_ARRAY_SIZE(engine_stats)];
    for (uint32_t i = 0; i < DM_ARRAY_SIZE(engine_stats); ++i)
    {
        dmEngine::Step(engine);
        dmEngine::GetStats(engine, engine_stats[i]);
        extension_stats[i].m_FrameCount = g_ExtensionUpdateCount;
        extension_stats[i].m_TotalTime = g_ExtensionTotalDT;
    }

    dmEngine::Delete(engine);
    dmEngineFinalize();

    ASSERT_TRUE(g_ExtensionFloatLookupSucceeded);
    for (uint32_t i = 0; i < DM_ARRAY_SIZE(engine_stats); ++i)
    {
        ASSERT_EQ(i + 1, extension_stats[i].m_FrameCount);
        ASSERT_EQ(engine_stats[i].m_FrameCount, extension_stats[i].m_FrameCount);
        ASSERT_EQ(engine_stats[i].m_TotalTime, extension_stats[i].m_TotalTime);
    }
}

TEST_F(EngineTest, SetEngineThrottle)
{
    InitializeTestEngine();

    dmEngine::HEngine engine = dmEngine::New(0);

    char project_path[512];
    MAKE_PATH(project_path, "/game.projectc");
    const char* argv[] = {
        "dmengine",
        "--config=dmengine.unload_builtins=0",
        project_path
    };

    ASSERT_TRUE(dmEngine::Init(engine, DM_ARRAY_SIZE(argv), (char**)argv, true));

    dmEngine::Stats stats;
    dmEngine::GetStats(engine, stats);
    ASSERT_EQ(0u, stats.m_FrameCount);

    dmEngine::Step(engine);
    dmEngine::GetStats(engine, stats);
    ASSERT_EQ(1u, stats.m_FrameCount);

    dmEngine::Step(engine);
    dmEngine::GetStats(engine, stats);
    ASSERT_EQ(2u, stats.m_FrameCount);

    dmEngine::SetEngineThrottle(engine, true, 0.0f);

    dmEngine::Step(engine);
    dmEngine::GetStats(engine, stats);
    ASSERT_EQ(3u, stats.m_FrameCount);

    dmEngine::Step(engine);
    dmEngine::GetStats(engine, stats);
    ASSERT_EQ(3u, stats.m_FrameCount);

    // An explicit update frequency still takes precedence over the idle polling minimum.
    if (dmEngine::UseEngineFramePacing())
    {
        dmEngine::SetUpdateFrequency(engine, 15);
        dmEngine::Step(engine);
        EXPECT_EQ(15u, engine->m_FramePacingFrequency);
        dmEngine::SetUpdateFrequency(engine, 0);
    }

    dmEngine::SetEngineThrottle(engine, false, 0.0f);

    dmEngine::Step(engine);
    dmEngine::GetStats(engine, stats);
    ASSERT_EQ(4u, stats.m_FrameCount);

    dmEngine::Delete(engine);
    dmEngineFinalize();
}

struct ThrottlePacingParams
{
    const char* m_SwapIntervalConfig;
    bool        m_CanVsync;
    uint32_t    m_ActiveFrequency;
    uint32_t    m_IdleFrequency;
};

typedef EngineParamsTest<ThrottlePacingParams> ThrottlePacingTest;

// Verify that throttled input polling stays at or above 30 Hz even at large
// swap intervals, and that waking the game restores its active pacing.
TEST_P(ThrottlePacingTest, IdleUntilInput)
{
    const ThrottlePacingParams& params = GetParam();
    char project_path[512];
    const char* argv[] = {
        "dmengine",
        "--config=display.update_frequency=0",
        params.m_SwapIntervalConfig,
        "--config=dmengine.unload_builtins=0",
        MAKE_PATH(project_path, "/game.projectc")
    };
    ASSERT_TRUE(dmEngine::Init(m_Engine, DM_ARRAY_SIZE(argv), (char**)argv, true));

    // Prime the null HID backend, then step exactly to the cooldown boundary.
    dmEngine::StepFrames(m_Engine, m_DT, 1);
    dmEngine::SetEngineThrottle(m_Engine, true, m_DT);
    dmEngine::StepFrames(m_Engine, m_DT, 1);
    EXPECT_EQ(params.m_ActiveFrequency, dmEngine::CalcVariableFramePacingFrequency(m_Engine, params.m_CanVsync));

    dmEngine::StepFrames(m_Engine, m_DT, 1);
    EXPECT_EQ(params.m_IdleFrequency, dmEngine::CalcVariableFramePacingFrequency(m_Engine, params.m_CanVsync));
    uint32_t frames = m_Engine->m_Stats.m_FrameCount;
    dmEngine::StepFrames(m_Engine, m_DT, 1);
    EXPECT_EQ(frames, m_Engine->m_Stats.m_FrameCount);

    dmHID::SetKey(dmHID::GetKeyboard(m_Engine->m_HidContext, 0), dmHID::KEY_UP, true);
    dmEngine::StepFrames(m_Engine, m_DT, 1);
    EXPECT_EQ(frames + 1, m_Engine->m_Stats.m_FrameCount);
    EXPECT_EQ(params.m_ActiveFrequency, dmEngine::CalcVariableFramePacingFrequency(m_Engine, params.m_CanVsync));

    // Disabling throttling must also restore active pacing after another idle period.
    dmEngine::StepFrames(m_Engine, m_DT, 2);
    EXPECT_EQ(params.m_IdleFrequency, dmEngine::CalcVariableFramePacingFrequency(m_Engine, params.m_CanVsync));
    dmEngine::SetEngineThrottle(m_Engine, false, 0.0f);
    EXPECT_EQ(params.m_ActiveFrequency, dmEngine::CalcVariableFramePacingFrequency(m_Engine, params.m_CanVsync));
}

static ThrottlePacingParams throttle_pacing_params[] = {
    { "--config=display.swap_interval=1", true, 0, 60 },
    { "--config=display.swap_interval=2", true, 0, 30 },
    { "--config=display.swap_interval=3", true, 0, 30 },
    { "--config=display.swap_interval=4", true, 0, 30 },
    { "--config=display.swap_interval=4", false, 15, 30 },
    { "--config=display.swap_interval=0", true, 0, 60 },
    { "--config=display.swap_interval=0", false, 0, 60 },
};
INSTANTIATE_TEST_CASE_P(VariableRate, ThrottlePacingTest, jc_test_values_in(throttle_pacing_params));

TEST_F(EngineTest, FramePacingWithoutRendering)
{
    // Verify that disabling rendering does not disable timer pacing for a fixed
    // update frequency.
    if (!dmEngine::UseEngineFramePacing())
        SKIP();

    InitializeTestEngine();

    dmEngine::HEngine engine = dmEngine::New(0);

    char project_path[512];
    MAKE_PATH(project_path, "/game.projectc");
    // Keep slow runners from exercising missed-deadline catch-up in this test.
    const char* argv[] = {
        "dmengine",
        "--config=display.update_frequency=100",
        "--config=engine.max_time_step=0.01",
        "--config=dmengine.unload_builtins=0",
        project_path
    };

    bool initialized = dmEngine::Init(engine, DM_ARRAY_SIZE(argv), (char**)argv, true);
    uint64_t elapsed = 0;
    uint64_t previous_frame_time = 0;
    uint64_t first_frame_deadline = 0;
    float accounted_time = 0.0f;
    dmEngine::Stats stats;
    memset(&stats, 0, sizeof(stats));

    if (initialized)
    {
        previous_frame_time = engine->m_PreviousFrameTime;
        first_frame_deadline = engine->m_NextFrameTime;
        dmEngine::SetRenderEnabled(false);

        uint64_t start = dmTime::GetMonotonicTime();
        for (uint32_t i = 0; i < 4; ++i)
        {
            uint64_t previous_time = engine->m_PreviousFrameTime;
            dmEngine::Step(engine);
            float elapsed_dt = (float)((engine->m_PreviousFrameTime - previous_time) / 1000000.0);
            accounted_time += dmMath::Min(elapsed_dt, 0.01f);
        }
        elapsed = dmTime::GetMonotonicTime() - start;
        dmEngine::GetStats(engine, stats);

        dmEngine::SetRenderEnabled(true);
    }

    dmEngine::Delete(engine);
    dmEngineFinalize();

    ASSERT_TRUE(initialized);
    ASSERT_GE(first_frame_deadline, previous_frame_time + 10000);
    ASSERT_EQ(4u, stats.m_FrameCount);
    // Oversleep is hitch-clamped in this test. A subsequent shorter interval
    // must not advance more simulation time than the clamped elapsed total.
    ASSERT_NEAR(accounted_time, stats.m_TotalTime, 0.000001f);
    ASSERT_GE(elapsed, 20000u);
}

TEST_F(EngineTest, FramePacingPreservesMissedDeadlineTime)
{
    // Verify that timer-paced frames retain simulation time when work takes
    // longer than the requested frame period.
    if (!dmEngine::UseEngineFramePacing())
        SKIP();

    InitializeTestEngine();

    dmEngine::HEngine engine = dmEngine::New(0);

    char project_path[512];
    MAKE_PATH(project_path, "/game.projectc");
    const char* argv[] = {
        "dmengine",
        "--config=display.update_frequency=100",
        "--config=dmengine.unload_builtins=0",
        project_path
    };

    bool initialized = dmEngine::Init(engine, DM_ARRAY_SIZE(argv), (char**)argv, true);
    dmEngine::Stats stats;
    memset(&stats, 0, sizeof(stats));

    if (initialized)
    {
        dmEngine::SetRenderEnabled(false);

        dmEngine::Step(engine);
        dmTime::Sleep(25000);
        dmEngine::Step(engine);
        dmTime::Sleep(25000);
        dmEngine::Step(engine);
        dmEngine::GetStats(engine, stats);

        dmEngine::SetRenderEnabled(true);
    }

    dmEngine::Delete(engine);
    dmEngineFinalize();

    ASSERT_TRUE(initialized);
    ASSERT_EQ(3u, stats.m_FrameCount);
    ASSERT_GT(stats.m_TotalTime, 0.040f);
}

TEST_F(EngineTest, FramePacingPreservesSignedTimeBalance)
{
    // Alternating slow and fast frames must not discard time already advanced
    // by a previous catch-up correction.
    const float fixed_dt = 1.0f / 60.0f;
    const float max_time_step = 1.0f / 30.0f;
    const float frame_times[] = { 0.032f, 0.006f, 0.032f };
    const uint32_t frame_count = 300;

    float elapsed_time = 0.0f;
    float simulation_time = 0.0f;
    float frame_time_balance = 0.0f;

    for (uint32_t i = 0; i < frame_count; ++i)
    {
        float frame_dt = frame_times[i % DM_ARRAY_SIZE(frame_times)];
        elapsed_time += frame_dt;
        simulation_time += dmEngine::CalcPacedTimeStep(frame_dt, fixed_dt, max_time_step, frame_time_balance);
    }

    ASSERT_NEAR(7.0f, elapsed_time, 0.0001f);
    ASSERT_NEAR(elapsed_time, simulation_time + frame_time_balance, 0.0001f);
    // The threshold may retain up to one fixed step of positive lag, but this
    // sequence must not leave the simulation ahead of elapsed wall-clock time.
    ASSERT_GE(frame_time_balance, -0.0001f);
    ASSERT_LE(frame_time_balance, fixed_dt + 0.0001f);
}

TEST_F(EngineTest, LowFrameCapDoesNotAccumulateFalseTimeCredit)
{
    // A requested interval longer than max_time_step is intentional, not a
    // hitch. It must remain in the elapsed-time accounting so switching back to
    // variable updates can resume immediately.
    const float fixed_dt = 1.0f / 10.0f;
    const float max_time_step = 1.0f / 30.0f;
    const uint32_t frame_count = 50;

    float simulation_time = 0.0f;
    float frame_time_balance = 0.0f;
    for (uint32_t i = 0; i < frame_count; ++i)
    {
        simulation_time += dmEngine::CalcPacedTimeStep(fixed_dt, fixed_dt, max_time_step, frame_time_balance);
    }

    ASSERT_NEAR(5.0f, simulation_time, 0.00001f);
    ASSERT_NEAR(0.0f, frame_time_balance, 0.000001f);
}

TEST_F(EngineTest, ClampedPacedFramesDoNotAccumulateTimeCredit)
{
    const float max_time_step = 1.0f / 30.0f;
    const uint32_t frequencies[] = { 10, 30 };
    for (uint32_t frequency_index = 0; frequency_index < DM_ARRAY_SIZE(frequencies); ++frequency_index)
    {
        const float fixed_dt = 1.0f / frequencies[frequency_index];
        // These intervals arise when a late frame is followed by a fast frame
        // that reaches the next absolute deadline: 150/50 ms or 34/32.667 ms.
        const float late_dt = frequencies[frequency_index] == 10 ? 0.150f : 0.034f;
        const float frame_times[] = { late_dt, 2.0f * fixed_dt - late_dt };
        float balance = 0.0f;
        double simulation_time = 0.0;
        double accounted_time = 0.0;
        for (uint32_t i = 0; i < 300; ++i)
        {
            float frame_dt = frame_times[i % DM_ARRAY_SIZE(frame_times)];
            float step_dt = dmEngine::CalcPacedTimeStep(frame_dt, fixed_dt, max_time_step, balance);
            simulation_time += step_dt;
            accounted_time += dmMath::Min(frame_dt, dmMath::Max(max_time_step, fixed_dt));
            ASSERT_GE(step_dt, 0.0f);
            ASSERT_LE(step_dt, dmMath::Max(max_time_step, fixed_dt));
            ASSERT_NEAR(accounted_time, simulation_time + balance, 0.00001);
            ASSERT_GE(balance, -0.000001f);
        }
        ASSERT_NEAR(0.0f, balance, 0.000001f);
    }
}

TEST_F(EngineTest, PacedTimeCreditLargerThanStepIsRepaidGradually)
{
    // Credit carried across a frequency increase may exceed the new interval.
    // Preserve the balance while repaying it without producing negative dt.
    float balance = -0.05f;
    for (uint32_t i = 0; i < 5; ++i)
    {
        float step_dt = dmEngine::CalcPacedTimeStep(0.01f, 0.01f, 1.0f / 30.0f, balance);
        ASSERT_NEAR(0.0f, step_dt, 0.000001f);
    }
    ASSERT_NEAR(0.0f, balance, 0.000001f);
    ASSERT_NEAR(0.01f, dmEngine::CalcPacedTimeStep(0.01f, 0.01f, 1.0f / 30.0f, balance), 0.000001f);
}

TEST_F(EngineTest, LowFrequencyCallbacksAdvanceFullInterval)
{
    // A platform callback slowed to the update frequency (e.g. an iOS display
    // link) arrives after fixed_dt, which can exceed max_time_step. Each
    // callback must run one full step so game time keeps up with wall time.
    const float max_time_step = 1.0f / 30.0f;
    const uint32_t frequencies[] = { 10, 15, 20, 24, 30, 60, 120 };
    for (uint32_t frequency_index = 0; frequency_index < DM_ARRAY_SIZE(frequencies); ++frequency_index)
    {
        const float fixed_dt = 1.0f / frequencies[frequency_index];
        const uint32_t frame_count = frequencies[frequency_index] * 5;
        float accum_frame_time = 0.0f;
        double simulation_time = 0.0;
        for (uint32_t i = 0; i < frame_count; ++i)
        {
            uint32_t num_steps = 0;
            float step_dt = dmEngine::CalcCallbackTimeStep(fixed_dt, fixed_dt, max_time_step, 1, accum_frame_time, num_steps);
            ASSERT_EQ(1u, num_steps);
            ASSERT_NEAR(fixed_dt, step_dt, 0.000001f);
            simulation_time += step_dt;
        }
        ASSERT_NEAR(5.0, simulation_time, 0.0001);
    }
}

TEST_F(EngineTest, CallbackHitchIsClamped)
{
    const float max_time_step = 1.0f / 30.0f;

    // Above 1/max_time_step, a hitch is limited to max_time_step as before.
    float accum_frame_time = 0.0f;
    uint32_t num_steps = 0;
    float step_dt = dmEngine::CalcCallbackTimeStep(1.0f, 1.0f / 60.0f, max_time_step, 1, accum_frame_time, num_steps);
    ASSERT_EQ(1u, num_steps);
    ASSERT_NEAR(max_time_step, step_dt, 0.000001f);
    ASSERT_NEAR(0.0f, accum_frame_time, 0.000001f);

    // Below it, a hitch is limited to one requested interval.
    accum_frame_time = 0.0f;
    step_dt = dmEngine::CalcCallbackTimeStep(1.0f, 1.0f / 15.0f, max_time_step, 1, accum_frame_time, num_steps);
    ASSERT_EQ(1u, num_steps);
    ASSERT_NEAR(1.0f / 15.0f, step_dt, 0.000001f);
    ASSERT_NEAR(0.0f, accum_frame_time, 0.000001f);

    // With two allowed intervals, a hitch is still a single step.
    accum_frame_time = 0.0f;
    step_dt = dmEngine::CalcCallbackTimeStep(1.0f, 1.0f / 15.0f, max_time_step, 2, accum_frame_time, num_steps);
    ASSERT_EQ(1u, num_steps);
    ASSERT_NEAR(2.0f / 15.0f, step_dt, 0.000001f);
    ASSERT_NEAR(0.0f, accum_frame_time, 0.000001f);
}

TEST_F(EngineTest, AlternatingCallbackIntervalsKeepGameTime)
{
    // iOS approximates a 24 Hz display link by alternating 30 Hz and 20 Hz
    // intervals. Allowing two requested intervals keeps game time in step with
    // elapsed time, without running more than one step per callback.
    const float fixed_dt = 1.0f / 24.0f;
    const float max_time_step = 1.0f / 30.0f;
    const float frame_times[] = { 1.0f / 30.0f, 1.0f / 20.0f };
    float accum_frame_time = 0.0f;
    double elapsed_time = 0.0;
    double simulation_time = 0.0;
    for (uint32_t i = 0; i < 1200; ++i)
    {
        float frame_dt = frame_times[i % DM_ARRAY_SIZE(frame_times)];
        uint32_t num_steps = 0;
        float step_dt = dmEngine::CalcCallbackTimeStep(frame_dt, fixed_dt, max_time_step, 2, accum_frame_time, num_steps);
        ASSERT_LE(num_steps, 1u);
        elapsed_time += frame_dt;
        if (num_steps)
            simulation_time += step_dt;
    }
    ASSERT_NEAR(50.0, elapsed_time, 0.001);
    ASSERT_NEAR(elapsed_time, simulation_time + accum_frame_time, 0.001);
}

TEST_F(EngineTest, FastCallbacksAccumulateLowFrequencySteps)
{
    // A 60 Hz callback with a 15 Hz update frequency runs a step on every
    // fourth callback.
    const float fixed_dt = 1.0f / 15.0f;
    float accum_frame_time = 0.0f;
    uint32_t total_steps = 0;
    for (uint32_t i = 0; i < 60; ++i)
    {
        uint32_t num_steps = 0;
        float step_dt = dmEngine::CalcCallbackTimeStep(1.0f / 60.0f, fixed_dt, 1.0f / 30.0f, 1, accum_frame_time, num_steps);
        ASSERT_LE(num_steps, 1u);
        ASSERT_NEAR(fixed_dt, step_dt, 0.000001f);
        total_steps += num_steps;
    }
    // Float accumulation may leave the last step one callback short.
    ASSERT_GE(total_steps, 14u);
    ASSERT_LE(total_steps, 15u);
}

TEST_F(EngineTest, LowFrameCapToVariableUpdateResumesImmediately)
{
    if (!dmEngine::UseEngineFramePacing())
        SKIP();

    InitializeTestEngine();

    dmEngine::HEngine engine = dmEngine::New(0);

    char project_path[512];
    MAKE_PATH(project_path, "/game.projectc");
    const char* argv[] = {
        "dmengine",
        "--config=display.update_frequency=10",
        "--config=dmengine.unload_builtins=0",
        project_path
    };

    bool initialized = dmEngine::Init(engine, DM_ARRAY_SIZE(argv), (char**)argv, true);
    bool disable_posted = false;
    float balance_before_variable_frame = 0.0f;
    float variable_step = 0.0f;

    if (initialized)
    {
        dmEngine::SetRenderEnabled(false);

        // Run several low-frequency frames, then disable pacing during the last
        // paced frame just as sys.set_update_frequency(0) does.
        for (uint32_t i = 0; i < 3; ++i)
        {
            dmEngine::Step(engine);
        }

        // Exercise repeated clamped/short intervals deterministically, without
        // depending on OS sleep jitter or spending 30 seconds in the test.
        // The old accounting leaves roughly -7.5 seconds of credit here.
        const float frame_times[] = { 0.150f, 0.050f };
        for (uint32_t i = 0; i < 300; ++i)
        {
            dmEngine::CalcPacedTimeStep(frame_times[i % DM_ARRAY_SIZE(frame_times)],
                0.1f, engine->m_MaxTimeStep, engine->m_PacedFrameTimeDebt);
        }

        dmMessage::URL receiver = {};
        receiver.m_Socket = engine->m_SystemSocket;

        dmSystemDDF::SetUpdateFrequency disable_message;
        disable_message.m_Frequency = 0;
        disable_posted = dmMessage::PostDDF(&disable_message, 0, &receiver, 0, 0, 0) == dmMessage::RESULT_OK;
        dmEngine::Step(engine);
        balance_before_variable_frame = engine->m_PacedFrameTimeDebt;

        dmTime::Sleep(25000);
        dmEngine::Stats stats_before;
        dmEngine::GetStats(engine, stats_before);
        dmEngine::Step(engine);
        dmEngine::Stats stats_after;
        dmEngine::GetStats(engine, stats_after);
        variable_step = stats_after.m_TotalTime - stats_before.m_TotalTime;

        dmEngine::SetRenderEnabled(true);
    }

    dmEngine::Delete(engine);
    dmEngineFinalize();

    ASSERT_TRUE(initialized);
    ASSERT_TRUE(disable_posted);
    // Timer jitter may leave a small signed balance, but it must not grow by
    // fixed_dt - max_time_step on every low-frequency frame.
    ASSERT_GT(balance_before_variable_frame, -1.0f / 30.0f);
    ASSERT_GT(variable_step, 0.0f);
}

TEST_F(EngineTest, UpdateFrequencyChangePreservesTimeBalance)
{
    // Verify that changing and then disabling a fixed update frequency neither
    // clears pending simulation time nor strands it in the fixed-rate pacer.
    if (!dmEngine::UseEngineFramePacing())
        SKIP();

    InitializeTestEngine();

    dmEngine::HEngine engine = dmEngine::New(0);

    char project_path[512];
    MAKE_PATH(project_path, "/game.projectc");
    const char* argv[] = {
        "dmengine",
        "--config=display.update_frequency=100",
        "--config=dmengine.unload_builtins=0",
        project_path
    };

    bool initialized = dmEngine::Init(engine, DM_ARRAY_SIZE(argv), (char**)argv, true);
    bool change_posted = false;
    bool disable_posted = false;
    float balance_after_change = 0.0f;
    float balance_before_variable_frame = 0.0f;
    float balance_after_variable_frame = 0.0f;
    float variable_step = 0.0f;
    uint32_t final_update_frequency = ~0U;

    if (initialized)
    {
        dmEngine::SetRenderEnabled(false);

        // The correction applied before message dispatch is bounded by
        // max_time_step, leaving enough balance to test the setter itself.
        engine->m_PacedFrameTimeDebt = 1.0f;

        dmMessage::URL receiver = {};
        receiver.m_Socket = engine->m_SystemSocket;

        dmSystemDDF::SetUpdateFrequency change_message;
        change_message.m_Frequency = 50;
        change_posted = dmMessage::PostDDF(&change_message, 0, &receiver, 0, 0, 0) == dmMessage::RESULT_OK;
        dmEngine::Step(engine);
        balance_after_change = engine->m_PacedFrameTimeDebt;

        dmSystemDDF::SetUpdateFrequency disable_message;
        disable_message.m_Frequency = 0;
        disable_posted = dmMessage::PostDDF(&disable_message, 0, &receiver, 0, 0, 0) == dmMessage::RESULT_OK;
        dmEngine::Step(engine);
        balance_before_variable_frame = engine->m_PacedFrameTimeDebt;

        dmEngine::Stats stats_before;
        dmEngine::GetStats(engine, stats_before);
        dmEngine::Step(engine);
        dmEngine::Stats stats_after;
        dmEngine::GetStats(engine, stats_after);

        variable_step = stats_after.m_TotalTime - stats_before.m_TotalTime;
        balance_after_variable_frame = engine->m_PacedFrameTimeDebt;
        final_update_frequency = engine->m_UpdateFrequency;

        dmEngine::SetRenderEnabled(true);
    }

    dmEngine::Delete(engine);
    dmEngineFinalize();

    ASSERT_TRUE(initialized);
    ASSERT_TRUE(change_posted);
    ASSERT_TRUE(disable_posted);
    ASSERT_EQ(0u, final_update_frequency);
    ASSERT_GT(balance_after_change, 0.9f);
    ASSERT_GT(balance_before_variable_frame, 0.9f);
    ASSERT_NEAR(1.0f / 30.0f, variable_step, 0.000001f);
    ASSERT_LT(balance_after_variable_frame, balance_before_variable_frame);
}

TEST_F(EngineTest, HeadlessVariableUpdateRunsUnpaced)
{
    // Verify that a headless variable-rate engine does not enable timer pacing,
    // even when a presentation swap interval is requested.
    if (!dmEngine::UseEngineFramePacing())
        SKIP();

    InitializeTestEngine();

    dmEngine::HEngine engine = dmEngine::New(0);

    char project_path[512];
    MAKE_PATH(project_path, "/game.projectc");
    const char* argv[] = {
        "dmengine",
        "--config=display.update_frequency=0",
        "--config=display.swap_interval=1",
        "--config=dmengine.unload_builtins=0",
        project_path
    };

    bool initialized = dmEngine::Init(engine, DM_ARRAY_SIZE(argv), (char**)argv, true);
    uint32_t pacing_frequency = 0;
    dmEngine::Stats stats;
    memset(&stats, 0, sizeof(stats));

    if (initialized)
    {
        for (uint32_t i = 0; i < 4; ++i)
        {
            dmEngine::Step(engine);
        }
        dmEngine::GetStats(engine, stats);
        pacing_frequency = engine->m_FramePacingFrequency;
    }

    dmEngine::Delete(engine);
    dmEngineFinalize();

    ASSERT_TRUE(initialized);
    ASSERT_EQ(4u, stats.m_FrameCount);
    ASSERT_EQ(0u, pacing_frequency);
}

TEST_F(EngineTest, NegativeUpdateFrequencyUsesVariableRate)
{
    // Verify that negative configuration and runtime frequencies select variable
    // rate pacing instead of wrapping to a large unsigned frequency.
    InitializeTestEngine();

    dmEngine::HEngine engine = dmEngine::New(0);

    char project_path[512];
    MAKE_PATH(project_path, "/game.projectc");
    const char* argv[] = {
        "dmengine",
        "--config=display.update_frequency=-1",
        "--config=dmengine.unload_builtins=0",
        project_path
    };

    bool initialized = dmEngine::Init(engine, DM_ARRAY_SIZE(argv), (char**)argv, true);
    bool posted = false;
    uint32_t configured_update_frequency = ~0U;
    uint32_t configured_pacing_frequency = ~0U;
    uint32_t runtime_update_frequency = ~0U;
    uint32_t runtime_pacing_frequency = ~0U;
    if (initialized)
    {
        configured_update_frequency = engine->m_UpdateFrequency;
        configured_pacing_frequency = engine->m_FramePacingFrequency;

        dmMessage::URL receiver = {};
        receiver.m_Socket = engine->m_SystemSocket;
        dmSystemDDF::SetUpdateFrequency message;
        message.m_Frequency = -1;
        posted = dmMessage::PostDDF(&message, 0, &receiver, 0, 0, 0) == dmMessage::RESULT_OK;

        dmEngine::Step(engine);
        runtime_update_frequency = engine->m_UpdateFrequency;
        runtime_pacing_frequency = engine->m_FramePacingFrequency;
    }

    dmEngine::Delete(engine);
    dmEngineFinalize();

    ASSERT_TRUE(initialized);
    ASSERT_TRUE(posted);
    ASSERT_EQ(0u, configured_update_frequency);
    ASSERT_EQ(0u, configured_pacing_frequency);
    ASSERT_EQ(0u, runtime_update_frequency);
    ASSERT_EQ(0u, runtime_pacing_frequency);
}

TEST_F(EngineTest, FramePacingWithRenderingAndNoPresenter)
{
    // With no presenter, verify that a fixed update frequency uses timer pacing,
    // applies a swap interval of 0, and retains the requested interval.
    if (!dmEngine::UseEngineFramePacing())
        SKIP();

    InitializeTestEngine();

    dmEngine::HEngine engine = dmEngine::New(0);

    char project_path[512];
    MAKE_PATH(project_path, "/game.projectc");
    const char* argv[] = {
        "dmengine",
        "--config=display.update_frequency=100",
        "--config=display.swap_interval=1",
        "--config=dmengine.unload_builtins=0",
        project_path
    };

    bool initialized = dmEngine::Init(engine, DM_ARRAY_SIZE(argv), (char**)argv, true);
    uint64_t elapsed = 0;
    uint32_t requested_swap_interval = 0;
    uint32_t effective_swap_interval = ~0U;
    dmEngine::Stats stats;
    memset(&stats, 0, sizeof(stats));

    if (initialized)
    {
        uint64_t start = dmTime::GetMonotonicTime();
        for (uint32_t i = 0; i < 20; ++i)
        {
            dmEngine::Step(engine);
        }
        elapsed = dmTime::GetMonotonicTime() - start;
        dmEngine::GetStats(engine, stats);
        requested_swap_interval = engine->m_SwapInterval;
        effective_swap_interval = engine->m_EffectiveSwapInterval;
    }

    dmEngine::Delete(engine);
    dmEngineFinalize();

    ASSERT_TRUE(initialized);
    ASSERT_EQ(20u, stats.m_FrameCount);
    ASSERT_EQ(1u, requested_swap_interval);
    ASSERT_EQ(0u, effective_swap_interval);
    ASSERT_GE(elapsed, 150000u);
}

TEST_F(EngineTest, SwapIntervalChangePreservesFramePacingDeadline)
{
    // Verify that a runtime swap-interval change leaves the active fixed-frequency
    // pacer running with an advancing deadline.
    if (!dmEngine::UseEngineFramePacing())
        SKIP();

    InitializeTestEngine();

    dmEngine::HEngine engine = dmEngine::New(0);

    char project_path[512];
    MAKE_PATH(project_path, "/game.projectc");
    const char* argv[] = {
        "dmengine",
        "--config=display.update_frequency=100",
        "--config=dmengine.unload_builtins=0",
        project_path
    };

    bool initialized = dmEngine::Init(engine, DM_ARRAY_SIZE(argv), (char**)argv, true);
    bool posted = false;
    uint64_t deadline_before = 0;
    uint64_t deadline_after = 0;
    uint32_t pacing_frequency = 0;

    if (initialized)
    {
        dmEngine::Step(engine);
        deadline_before = engine->m_NextFrameTime;

        dmMessage::URL receiver = {};
        receiver.m_Socket = engine->m_SystemSocket;
        dmSystemDDF::SetVsync message;
        message.m_SwapInterval = 0;
        posted = dmMessage::PostDDF(&message, 0, &receiver, 0, 0, 0) == dmMessage::RESULT_OK;

        // The message is handled during StepFrame, after this frame's deadline advances.
        dmEngine::Step(engine);
        deadline_after = engine->m_NextFrameTime;
        pacing_frequency = engine->m_FramePacingFrequency;
    }

    dmEngine::Delete(engine);
    dmEngineFinalize();

    ASSERT_TRUE(initialized);
    ASSERT_TRUE(posted);
    ASSERT_NE(0u, deadline_before);
    ASSERT_GT(deadline_after, deadline_before);
    ASSERT_EQ(100u, pacing_frequency);
}

TEST_F(EngineTest, RepeatedUpdateFrequencyPreservesFramePacingDeadline)
{
    // Verify that setting the active frequency again preserves the exact next
    // deadline and fractional-period remainder. Call the setter directly: Step()
    // may legitimately reset both if a slow runner misses the next deadline.

    InitializeTestEngine();

    dmEngine::HEngine engine = dmEngine::New(0);

    char project_path[512];
    MAKE_PATH(project_path, "/game.projectc");
    const char* argv[] = {
        "dmengine",
        "--config=display.update_frequency=7",
        "--config=dmengine.unload_builtins=0",
        project_path
    };

    bool initialized = dmEngine::Init(engine, DM_ARRAY_SIZE(argv), (char**)argv, true);
    uint64_t expected_deadline = 0;
    uint64_t deadline_after = 0;
    uint32_t expected_remainder = 0;
    uint32_t remainder_after = 0;

    if (initialized)
    {
        // Use an expired deadline and a carried remainder different from the
        // first period's remainder, so either kind of reset is observable.
        engine->m_NextFrameTime = 1;
        engine->m_FrameTimeRemainder = 6;
        expected_deadline = engine->m_NextFrameTime;
        expected_remainder = engine->m_FrameTimeRemainder;

        dmEngine::SetUpdateFrequency(engine, 7);
        deadline_after = engine->m_NextFrameTime;
        remainder_after = engine->m_FrameTimeRemainder;
    }

    dmEngine::Delete(engine);
    dmEngineFinalize();

    ASSERT_TRUE(initialized);
    ASSERT_NE(0u, expected_deadline);
    ASSERT_NE(0u, expected_remainder);
    ASSERT_EQ(expected_deadline, deadline_after);
    ASSERT_EQ(expected_remainder, remainder_after);
}

TEST_F(EngineTest, FramePacingDeadlineDoesNotAccumulateRoundingError)
{
    // Verify that fractional frame periods total exactly one second after 60
    // periods at 60 Hz and 144 periods at 144 Hz.
    const uint64_t start = 1234567;

    // Advance one second at 60 Hz, whose period is not a whole number of
    // microseconds.
    uint64_t deadline_60hz = start;
    uint32_t remainder_60hz = 0;
    for (uint32_t i = 0; i < 60; ++i)
    {
        deadline_60hz = dmEngine::AdvanceFrameDeadline(deadline_60hz, 60, remainder_60hz);
    }

    // Repeat at a higher non-integral frequency to exercise a different
    // fractional remainder pattern.
    uint64_t deadline_144hz = start;
    uint32_t remainder_144hz = 0;
    for (uint32_t i = 0; i < 144; ++i)
    {
        deadline_144hz = dmEngine::AdvanceFrameDeadline(deadline_144hz, 144, remainder_144hz);
    }

    // The carried remainders must add up to exactly one second without drift.
    ASSERT_EQ(start + 1000000, deadline_60hz);
    ASSERT_EQ(0u, remainder_60hz);
    ASSERT_EQ(start + 1000000, deadline_144hz);
    ASSERT_EQ(0u, remainder_144hz);
}

TEST_F(EngineTest, CameraAqcuireFocus)
{
    uint32_t frame_count = 0;
    char project_path[256];
    // see camera_acquire_input_focus.ini and look for camera_acquire_input_focus.ini in wscript
    const char* argv[] = {"test_engine", "--config=bootstrap.main_collection=/camera/camera_acquire_input_focus.collectionc", "--config=bootstrap.render=/camera/camera_acquire_input_focus.renderc", "--config=dmengine.unload_builtins=0", MAKE_PATH(project_path, "/game.projectc")};
    ASSERT_EQ(0, Launch(DM_ARRAY_SIZE(argv), (char**)argv, 0, PostRunFrameCount, &frame_count));
    ASSERT_EQ(frame_count, 1u);
}

struct HttpTestContext
{
    HttpTestContext()
    {
        memset(this, 0, sizeof(*this));
    }
    const char*      m_Script;
    uint32_t         m_Port;
    dmThread::Thread m_Thread;
    int              m_PreCount;
};

int g_PostExitResult = -1;
void HttpPostThread(void* params)
{
    HttpTestContext* http_ctx = (HttpTestContext*) params;
    char cmd[256];
    dmSnPrintf(cmd, sizeof(cmd), "python src/test/%s %d", http_ctx->m_Script, http_ctx->m_Port);
#if !defined(DM_NO_SYSTEM_FUNCTION)
    g_PostExitResult = system(cmd);
#endif
}

static void PreRunHttpPort(dmEngine::HEngine engine, void* ctx)
{
    HttpTestContext* http_ctx = (HttpTestContext*) ctx;
    if (http_ctx->m_PreCount == 0)
    {
        // Only for first callback in order to avoid loops when testing reboot
        http_ctx->m_Port = dmEngine::GetHttpPort(engine);
        http_ctx->m_Thread = dmThread::New(HttpPostThread, 0x8000, http_ctx, "post");
    }
    http_ctx->m_PreCount++;
}

// VENDOR: Until we can reboot properly within the unit test
// ANDROID: Until we can the http tests are fixed
#if !(defined(DM_PLATFORM_VENDOR) || \
      defined(DM_NO_SYSTEM_FUNCTION) || \
      defined(ANDROID))
TEST_F(EngineTest, HttpPost)
{
    char project_path[256];
    const char* argv[] = {"test_engine", "--config=bootstrap.main_collection=/http_post/http_post.collectionc", "--config=dmengine.unload_builtins=0", MAKE_PATH(project_path, "/game.projectc")};
    HttpTestContext ctx;
    ctx.m_Script = "post_exit.py";

    ASSERT_EQ(6, Launch(DM_ARRAY_SIZE(argv), (char**)argv, PreRunHttpPort, 0, &ctx));
    dmThread::Join(ctx.m_Thread);
    ASSERT_EQ(0, g_PostExitResult);
}

TEST_F(EngineTest, Reboot)
{
    char project_path[256];
    char project_config[512];
    MAKE_PATH(project_path, "/game.projectc");
    dmSnPrintf(project_config, sizeof(project_config), "--config=test.project=%s", project_path);
    const char* argv[] = {"test_engine", "--config=bootstrap.main_collection=/reboot/start.collectionc", "--config=dmengine.unload_builtins=0", project_config, project_path};
    ASSERT_EQ(7, Launch(DM_ARRAY_SIZE(argv), (char**)argv, 0, 0, 0));
}

TEST_F(EngineTest, RebootWithPendingAsyncBufferLoad)
{
    char project_path[256];
    char project_config[512];
    MAKE_PATH(project_path, "/game.projectc");
    dmSnPrintf(project_config, sizeof(project_config), "--config=test.project=%s", project_path);
    const char* argv[] = {"test_engine", "--config=bootstrap.main_collection=/reboot_load_buffer_async/start.collectionc", "--config=test.reboot_load_buffer_async_phase=first", "--config=dmengine.unload_builtins=0", project_config, project_path};
    ASSERT_EQ(7, Launch(DM_ARRAY_SIZE(argv), (char**)argv, 0, 0, 0));
}

TEST_F(EngineTest, ConnectionReboot)
{
    const char* argv[] = {"test_engine", "--config=dmengine.unload_builtins=0"};
    HttpTestContext ctx;
    ctx.m_Script = "post_reboot.py";

    ASSERT_EQ(0, Launch(DM_ARRAY_SIZE(argv), (char**)argv, PreRunHttpPort, 0, &ctx));
    dmThread::Join(ctx.m_Thread);
    ASSERT_EQ(0, g_PostExitResult);
}
#endif

TEST_F(EngineTest, DEF_841)
{
    // DEF-841: do not attempt to fire Lua animation end callbacks using deleted ScriptInstances as targets.
    // See first.script for test details.
    char project_path[256];
    const char* argv[] = {"test_engine", "--config=bootstrap.main_collection=/def-841/def-841.collectionc", "--config=dmengine.unload_builtins=0", MAKE_PATH(project_path, "/game.projectc")};
    ASSERT_EQ(0, Launch(DM_ARRAY_SIZE(argv), (char**)argv, 0, 0, 0));
}

TEST_F(EngineTest, DEF_1077)
{
    // DEF-1077: Crash triggered by gui scene containing a fully filled pie node with rectangular bounds that precisely fills up the remaining
    //           capacity in the vertex buffer, fails to allocate memory.
    char project_path[256];
    const char* argv[] = {"test_engine", "--config=bootstrap.main_collection=/def-1077/def-1077.collectionc", "--config=dmengine.unload_builtins=0", MAKE_PATH(project_path, "/game.projectc")};
    ASSERT_EQ(0, Launch(DM_ARRAY_SIZE(argv), (char**)argv, 0, 0, 0));
}

TEST_F(EngineTest, DEF_1480)
{
    // DEF-1480: Crash when too many collection proxies were loaded (crashed during cleanup)
    char project_path[256];
    const char* argv[] = {"test_engine", "--config=bootstrap.main_collection=/def-1480/main.collectionc", "--config=collection_proxy.max_count=8", "--config=dmengine.unload_builtins=0", MAKE_PATH(project_path, "/game.projectc")};
    ASSERT_EQ(0, Launch(DM_ARRAY_SIZE(argv), (char**)argv, 0, 0, 0));
}

TEST_F(EngineTest, DEF_3086)
{
    // DEF-3086: Loading two collectionproxies asnyc with same texture might leak memory.
    char project_path[256];
    const char* argv[] = {"test_engine", "--config=bootstrap.main_collection=/def-3086/main.collectionc", "--config=dmengine.unload_builtins=0", MAKE_PATH(project_path, "/game.projectc")};
    ASSERT_EQ(0, Launch(DM_ARRAY_SIZE(argv), (char**)argv, 0, 0, 0));
}

TEST_F(EngineTest, DEF_3575)
{
    char project_path[256];
    const char* argv[] = {"test_engine", "--config=bootstrap.main_collection=/def-3575/def-3575.collectionc", "--config=dmengine.unload_builtins=0", MAKE_PATH(project_path, "/game.projectc")};
    ASSERT_EQ(0, Launch(DM_ARRAY_SIZE(argv), (char**)argv, 0, 0, 0));
}

TEST_F(EngineTest, BufferResources)
{
    char project_path[256];
    const char* argv[] = {"test_engine", "--config=bootstrap.main_collection=/buffer/buffer_resources.collectionc", "--config=dmengine.unload_builtins=0", MAKE_PATH(project_path, "/game.projectc")};
    ASSERT_EQ(0, Launch(DM_ARRAY_SIZE(argv), (char**)argv, 0, 0, 0));
}

// #if !(defined(DM_PLATFORM_VENDOR)) // until we've added support for it
// TEST_F(EngineTest, MemCpuProfiler)
// {
//     #ifndef DM_SANITIZE_ADDRESS
//         // DEF-3677
//         // DE 20181217
//         // When ASAN is enabled the amount of memory used (resident_size) actually increases after
//         // the test collection is loaded. This is likley caused by the OS shuffling memory around
//         // when ASAN is enabled since it add some overhead. Workaround is to disable this test.
//         // Tried adding a big OGG file to the test data set but still the same result. The difference
//         // between amount of allocated memory is over 20Mb less than before loading when ASAN is enabled.
//         const char* argv[] = {"test_engine", "--config=bootstrap.main_collection=/profiler/profiler.collectionc", "--config=dmengine.unload_builtins=0", CONTENT_ROOT "/game.projectc"};
//         ASSERT_EQ(0, Launch(DM_ARRAY_SIZE(argv), (char**)argv, 0, 0, 0));
//     #endif
// }
// #endif

// Verify that project.dependencies config entry is stripped during build.
TEST_F(EngineTest, ProjectDependency)
{
    char project_path[256];
    const char* argv1[] = {"test_engine", "--config=bootstrap.main_collection=/project_conf/project_conf.collectionc", "--config=dmengine.unload_builtins=0", MAKE_PATH(project_path, "/game.projectc")};
    ASSERT_EQ(0, Launch(DM_ARRAY_SIZE(argv1), (char**)argv1, 0, 0, 0));
}

// Verify that the engine runs the init script at startup
TEST_F(EngineTest, RunScript)
{
    char project_path[256];
    // Regular game.project bootstrap.debug_init_script entry
    const char* argv1[] = {"test_engine", "--config=dmengine.unload_builtins=0", "--config=bootstrap.main_collection=/init_script/game.collectionc", MAKE_PATH(project_path, "/game.projectc")};
    ASSERT_EQ(0, Launch(DM_ARRAY_SIZE(argv1), (char**)argv1, 0, 0, 0));

    // Command line property
    // Two files in the same property "file1,file2"
    const char* argv2[] = {"test_engine", "--config=dmengine.unload_builtins=0", "--config=bootstrap.debug_init_script=/init_script/init.luac,/init_script/init1.luac", "--config=bootstrap.main_collection=/init_script/game1.collectionc", MAKE_PATH(project_path, "/game.projectc")};
    ASSERT_EQ(0, Launch(DM_ARRAY_SIZE(argv2), (char**)argv2, 0, 0, 0));

    // Command line property
    // An init script that all it does is post an exit
    const char* argv3[] = {"test_engine", "--config=bootstrap.debug_init_script=/init_script/init2.luac", "--config=dmengine.unload_builtins=0", "--config=bootstrap.main_collection=/init_script/game2.collectionc", MAKE_PATH(project_path, "/game.projectc")};
    ASSERT_EQ(0, Launch(DM_ARRAY_SIZE(argv3), (char**)argv3, 0, 0, 0));

    // Trying a non existing file
    const char* argv4[] = {"test_engine", "--config=bootstrap.debug_init_script=/init_script/doesnt_exist.luac", "--config=dmengine.unload_builtins=0", "--config=bootstrap.main_collection=/init_script/game2.collectionc", MAKE_PATH(project_path, "/game.projectc")};
    ASSERT_NE(0, Launch(DM_ARRAY_SIZE(argv4), (char**)argv4, 0, 0, 0));
}

// VENDOR: Until we support connections
// ANDROID: Until we can the http tests are fixed
#if !(defined(DM_PLATFORM_VENDOR) || \
      defined(DM_NO_SYSTEM_FUNCTION) || \
      defined(ANDROID))
TEST_F(EngineTest, ConnectionRunScript)
{
    char project_path[256];
    const char* argv[] = {"test_engine", "--config=dmengine.unload_builtins=0", "--config=bootstrap.main_collection=/init_script/game_connection.collectionc", MAKE_PATH(project_path, "/game.projectc")};
    HttpTestContext ctx;
    ctx.m_Script = "post_runscript.py";

    ASSERT_EQ(42, Launch(DM_ARRAY_SIZE(argv), (char**)argv, PreRunHttpPort, 0, &ctx));
    dmThread::Join(ctx.m_Thread);
    ASSERT_EQ(0, g_PostExitResult);
}
#endif

/* Draw Count */

TEST_P(DrawCountTest, DrawCount)
{
    const DrawCountParams& p = GetParam();
    char project_path[512];
    MAKE_PATH(project_path, p.m_ProjectPath);

    const char* argv[] = {"dmengine", "--config=dmengine.unload_builtins=0", "--config=display.update_frequency=0", "--config=bootstrap.main_collection=/render/drawcall.collectionc", project_path};

    ASSERT_TRUE(dmEngine::Init(m_Engine, DM_ARRAY_SIZE(argv), (char**)argv, true));

    for( int i = 0; i < p.m_NumSkipFrames; ++i )
    {
        dmEngine::Step(m_Engine);
    }

    dmEngine::Step(m_Engine);

#ifdef DM_PLATFORM_WINDOWS
    // TODO:
    // For whatever reason, CI occasionally fails this test because
    // draw count is 1 and not 2. Until we have time to dig deeper into why,
    // we will do this workaround for now.
    ASSERT_NE(0, dmGraphics::GetDrawCount());
#else
    ASSERT_EQ(p.m_ExpectedDrawCount, dmGraphics::GetDrawCount());
#endif
}

DrawCountParams draw_count_params[] =
{
#ifdef DM_PHYSICS_BOX2D_V3
    {"/game.projectc", 3, 2},    // 1 draw call for sprite, 1 for debug physics
#else
    {"/game.projectc", 3, 3},    // 1 draw call for sprite, 2 for debug physics
#endif
};
INSTANTIATE_TEST_CASE_P(DrawCount, DrawCountTest, jc_test_values_in(draw_count_params));

TEST_F(EngineTest, ISSUE_4775)
{
    char project_path[256];
    const char* argv[] = {"test_engine", "--config=bootstrap.main_collection=/issue-4775/issue-4775.collectionc", "--config=dmengine.unload_builtins=0", MAKE_PATH(project_path, "/game.projectc")};
    ASSERT_EQ(0, Launch(DM_ARRAY_SIZE(argv), (char**)argv, 0, 0, 0));
}

TEST_F(EngineTest, ISSUE_6597)
{
    char project_path[256];
    const char* argv[] = {"test_engine", "--config=bootstrap.main_collection=/issue-6597/issue-6597.collectionc", "--config=dmengine.unload_builtins=0", "--config=factory.max_count=2", MAKE_PATH(project_path, "/game.projectc")};
    ASSERT_EQ(0, Launch(DM_ARRAY_SIZE(argv), (char**)argv, 0, 0, 0));
}

TEST_F(EngineTest, ISSUE_8672_timer)
{
    char project_path[256];
    const char* argv[] = {"test_engine", "--config=bootstrap.main_collection=/issue-8672/issue-8672.collectionc", "--config=dmengine.unload_builtins=0", MAKE_PATH(project_path, "/game.projectc")};
    ASSERT_EQ(0, Launch(DM_ARRAY_SIZE(argv), (char**)argv, 0, 0, 0));
}

TEST_F(EngineTest, ISSUE_10119)
{
    char project_path[256];
    const char* argv[] = {"test_engine", "--config=bootstrap.main_collection=/issue-10119/issue-10119.collectionc", MAKE_PATH(project_path, "/game.projectc")};
    ASSERT_EQ(0, Launch(DM_ARRAY_SIZE(argv), (char**)argv, 0, 0, 0));
}

TEST_F(EngineTest, ISSUE_10323)
{
    char project_path[256];
    const char* argv[] = {"test_engine", "--config=bootstrap.main_collection=/issue-10323/issue-10323.collectionc", MAKE_PATH(project_path, "/game.projectc")};
    ASSERT_EQ(0, Launch(DM_ARRAY_SIZE(argv), (char**)argv, 0, 0, 0));
}

TEST_F(EngineTest, ISSUE_12362)
{
    char project_path[256];
    const char* argv[] = {"test_engine", "--config=bootstrap.main_collection=/issue-12362/issue-12362.collectionc", "--config=network.http_cache_enabled=0", "--config=dmengine.unload_builtins=0", MAKE_PATH(project_path, "/game.projectc")};
    ASSERT_EQ(0, Launch(DM_ARRAY_SIZE(argv), (char**)argv, 0, 0, 0));
}

// Reproduces Sentry issue 7087016600 using only project resources and Lua APIs.
TEST_F(EngineTest, LuaModuleHashCollision)
{
    char project_path[256];
    const char* argv[] = {"test_engine", "--config=bootstrap.main_collection=/issue-12785/main.collectionc", "--config=dmengine.unload_builtins=0", MAKE_PATH(project_path, "/game.projectc")};
    ASSERT_EQ(0, Launch(DM_ARRAY_SIZE(argv), (char**)argv, 0, 0, 0));
}

// The collection proxy contains a script that fails during regular update and a sprite
// that is rendered without frustum culling. Rendering still runs after the script error,
// so the proxy collection's late update must run and allocate the sprite vertex buffer.
// Without that late update, ASan reports a heap-buffer-overflow in sprite rendering.
TEST_F(EngineTest, ISSUE_12703)
{
    char project_path[256];
    const char* argv[] = {"test_engine", "--config=bootstrap.main_collection=/issue-12703/issue-12703.collectionc", "--config=bootstrap.render=/issue-12703/issue-12703.renderc", "--config=dmengine.unload_builtins=0", MAKE_PATH(project_path, "/game.projectc")};
    ASSERT_EQ(0, Launch(DM_ARRAY_SIZE(argv), (char**)argv, 0, 0, 0));
}

TEST_F(EngineTest, ModelComponent)
{
    char project_path[256];
    const char* argv[] = {"test_engine", "--config=bootstrap.main_collection=/model/main.collectionc", "--config=dmengine.unload_builtins=0", MAKE_PATH(project_path, "/game.projectc")};
    ASSERT_EQ(0, Launch(DM_ARRAY_SIZE(argv), (char**)argv, 0, 0, 0));
}

TEST_F(EngineTest, LateUpdate)
{
    char project_path[256];
    const char* argv[] = {"test_engine", "--config=bootstrap.main_collection=/late_update/late_update.collectionc", "--config=dmengine.unload_builtins=0", MAKE_PATH(project_path, "/game.projectc")};
    ASSERT_EQ(0, Launch(DM_ARRAY_SIZE(argv), (char**)argv, 0, 0, 0));
}

// Adding new test make sure it's linked in main.collection in a collection proxy
// if you need custom render etc see for cross_script_messaging.ini in this file


// TEST_F(EngineTest, FixedUpdateFrequency2D)
// {
//     dmEngine::Stats stats;
//     const char* argv[] = {"test_engine",
//     "--config=bootstrap.main_collection=/fixed_update/fixed_update.collectionc",
//     "--config=display.update_frequency=60", // Hz
//     "--config=engine.fixed_update_frequency=30", // Hz
//     "--config=test.max_time=0.2",
//     "--config=physics.type=2D",
//     "--config=physics.use_fixed_timestep=1",
//     "--config=dmengine.unload_builtins=0", CONTENT_ROOT "/game.projectc"};
//     ASSERT_EQ(0, Launch(DM_ARRAY_SIZE(argv), (char**)argv, 0, PostRunGetStats, &stats));
//     ASSERT_EQ(12u, stats.m_FrameCount);
//     ASSERT_NEAR(stats.m_TotalTime, 0.2f, 0.01f);
// }

/* JG: Disabled for now since it keeps failing on CI
TEST_F(EngineTest, FixedUpdateFrequency3D)
{
    dmEngine::Stats stats;
    const char* argv[] = {"test_engine",
    "--config=bootstrap.main_collection=/fixed_update/fixed_update.collectionc",
    "--config=display.update_frequency=60", // Hz
    "--config=engine.fixed_update_frequency=60", // Hz
    "--config=test.max_time=0.20",
    "--config=physics.type=3D",
    "--config=physics.use_fixed_timestep=1",
    "--config=dmengine.unload_builtins=0", CONTENT_ROOT "/game.projectc"};
    ASSERT_EQ(0, Launch(DM_ARRAY_SIZE(argv), (char**)argv, 0, PostRunGetStats, &stats));
    ASSERT_EQ(12u, stats.m_FrameCount);
    ASSERT_NEAR(stats.m_TotalTime, 0.2f, 0.02f);
}
*/

int main(int argc, char **argv)
{
#if defined(_WIN32)
    dmLog::CloseConsoleWindow();
#endif
    dmExportedSymbols();
    TestDatastoreExtension();
    EngineDeltaTimeTestExt();
    EngineInputObserverTestExt();
    EngineInputObserverSecondTestExt();
    EngineAppFinalizeBroadcastReceiver();
    EngineAppFinalizeBroadcastSender();
    GameSystemStartupTestExt();
    GraphicsShutdownTestExt();
    EngineMutationTestExt();
    TestMainPlatformInit();

    ProfileInitialize();
    dmDDF::RegisterAllTypes();
    jc_test_init(&argc, argv);
    dmHashEnableReverseHash(true);
    for (uint32_t i = 0; i < dmGraphics::GetRegisteredAdaptersCount(); ++i)
    {
        dmGraphics::HGraphicsAdapter adapter = dmGraphics::GetRegisteredAdapter(i);
        if (dmGraphics::GetAdapterFamily(adapter) == dmGraphics::ADAPTER_FAMILY_NULL)
        {
            g_RegisterNullFunctions = adapter->m_RegisterCb;
            adapter->m_RegisterCb = RegisterTestGraphicsFunctions;
            break;
        }
    }

    int ret = jc_test_run_all();
    ProfileFinalize();
    return ret;
}
