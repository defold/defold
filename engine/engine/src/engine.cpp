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

#include "engine.h"

#include "engine_private.h"

#include <dmsdk/dlib/configfile.h>
#include <dmsdk/engine/engine_event.hpp>
#include <dmsdk/dlib/jobsystem.h>
#include <dmsdk/dlib/vmath.h>
#include <dmsdk/dlib/webserver.h>
#include <dmsdk/gameobject/gameobject.h>
#include <dmsdk/gameobject/res_collection.h>
#include <dmsdk/graphics/graphics.h>
#include <dmsdk/hid/hid.h>
#include <dmsdk/render/render.h>
#include <dmsdk/resource/resource.h>
#include <dmsdk/script/script.h>

#include <sys/stat.h>

#include <stdio.h>

#include <crash/crash.h>
#include <dlib/buffer.h>
#include <dlib/dalloca.h>
#include <dlib/dlib.h>
#include <dlib/dstrings.h>
#include <dlib/hash.h>
#include <dlib/http/http_client.h>
#include <dlib/log.h>
#include <dlib/math.h>
#include <dlib/memprofile.h>
#include <dlib/path.h>
#include <dlib/profile.h>
#include <dlib/socket.h>
#include <dlib/sslsocket.h>
#include <dlib/sys.h>
#include <dlib/thread.h>
#include <dlib/time.h>
#include <graphics/graphics.h>
#include <extension/extension.h>
#include <extension/extension.hpp>
#include <gamesys/gamesys.h>
#include <gamesys/model_ddf.h>
#include <gamesys/physics_ddf.h>
#include <gameobject/gameobject.h>
#include <gameobject/component.h>
#include <gameobject/gameobject_ddf.h>
#include <gameobject/res_lua.h>
#include <gameobject/gameobject_script_util.h>
#include <hid/hid.h>
#include <sound/sound.h>
#include <render/render.h>
#include <render/render_script.h>
#include <render/render_ddf.h>
#include <profiler/profiler.h>
#include <platform/window.hpp>
#include <script/sys_ddf.h>
#include <liveupdate/liveupdate.h>

#if defined(_WIN32)
    #include <dmsdk/dlib/safe_windows.h>
    #include <timeapi.h>
#endif

#include "engine_service.h"
#include "engine_version.h"
#include "physics_debug_render.h"
#include "script/script_engine.h"

#ifdef __EMSCRIPTEN__
    #include <emscripten/emscripten.h>
#endif

#if defined(__EMSCRIPTEN__)
    #include "engine_web.h"
#endif


// Embedded resources
// Unfortunately, the draw_line et. al are used in production code
extern unsigned char DEBUG_SPC[];
extern uint32_t      DEBUG_SPC_SIZE;

#if !defined(DM_RELEASE)
    extern unsigned char BUILTINS_ARCD[];
    extern uint32_t BUILTINS_ARCD_SIZE;
    extern unsigned char BUILTINS_ARCI[];
    extern uint32_t BUILTINS_ARCI_SIZE;
    extern unsigned char BUILTINS_DMANIFEST[];
    extern uint32_t BUILTINS_DMANIFEST_SIZE;

    extern unsigned char GAME_PROJECT[];
    extern uint32_t GAME_PROJECT_SIZE;

    #include <dmsdk/gamesys/resources/res_font.h>
#endif

#if defined(__ANDROID__)
// On Android we need to notify the activity which input method to use
// before the keyboard is brought up. This choice is stored as a
// game.project config and used in dmEngine::Init(), passed along to
// the GLFW Android implementation.
#include <platform/platform_window_android.h>
#endif

#if defined(DM_PLATFORM_IOS)
#include <platform/platform_window_ios.h>
#endif

DM_PROPERTY_EXTERN(rmtp_Script);
DM_PROPERTY_U32(rmtp_LuaRefs, 0, PROFILE_PROPERTY_FRAME_RESET, "# Lua references", &rmtp_Script);

namespace dmEngine
{
#if !(defined(DM_PLATFORM_VENDOR))
#if defined(_WIN32)
    static bool g_TimerResolutionEnabled = false;
#endif

    bool PlatformInitialize()
    {
#if defined(_WIN32)
        // Improve Sleep() accuracy for engine-side frame pacing. This request is
        // held until shutdown, where every successful call is balanced.
        g_TimerResolutionEnabled = timeBeginPeriod(1) == TIMERR_NOERROR;
#endif
        return true;
    }

    void PlatformFinalize()
    {
#if defined(_WIN32)
        if (g_TimerResolutionEnabled)
        {
            timeEndPeriod(1);
            g_TimerResolutionEnabled = false;
        }
#endif
    }
#endif

    using namespace dmVMath;

#define SYSTEM_SOCKET_NAME "@system"

    // Fallback rate for throttled input polling and for swap-interval pacing
    // when presentation cannot pace the frame, such as when rendering is disabled.
    // Headless engines remain unpaced unless an explicit update frequency is set.
    // This is deliberately independent of display refresh-rate discovery, which
    // may be unavailable, stale, or ambiguous for windowed and variable-refresh output.
    static const uint32_t DEFAULT_TIMER_PACING_FREQUENCY = 60;
    // HID compares snapshots, so a short click can disappear between slow polls.
    static const uint32_t MIN_THROTTLED_POLL_FREQUENCY = 30;
    static const uint32_t FRAME_PACING_TIME_BASE = 1000000; // Microseconds per second

    dmEngineService::HEngineService g_EngineService = 0;

    bool g_EngineUpdateEnabled = true;
    bool g_EngineRenderEnabled = true;

    static ExtensionAppExitCode GetAppExitStatusFromAction(int action)
    {
        switch(action) {
        case dmEngine::RunResult::REBOOT:   return EXTENSION_APP_EXIT_CODE_REBOOT;
        case dmEngine::RunResult::EXIT:     return EXTENSION_APP_EXIT_CODE_EXIT;
        default:                            return EXTENSION_APP_EXIT_CODE_NONE;
        }
    }

    static void SetScriptContextInContextRegistry(HContextRegistry context_registry, dmScript::HContext script_context)
    {
        static const dmhash_t script_context_hash = dmHashString64(SCRIPT_CONTEXT_NAME);
        static const dmhash_t lua_context_hash = dmHashString64(LUA_CONTEXT_NAME);
        ContextRegistrySetByHash(context_registry, script_context_hash, script_context);
        ContextRegistrySetByHash(context_registry, lua_context_hash, script_context ? dmScript::GetLuaState(script_context) : 0);
    }

    static void PopulateContextRegistry(HEngine engine)
    {
        DM_MEMORY_SCOPE("Engine/ContextRegistry");
        ContextRegistrySet(engine->m_ContextRegistry, CONFIGFILE_CONTEXT_NAME, engine->m_Config);
        ContextRegistrySet(engine->m_ContextRegistry, DATASTORE_CONTEXT_NAME, engine->m_DataStore);
        dmWebServer::HServer webserver = dmEngineService::GetWebServer(engine->m_EngineService);
        ContextRegistrySet(engine->m_ContextRegistry, WEBSERVER_CONTEXT_NAME, webserver);
        ContextRegistrySet(engine->m_ContextRegistry, GAMEOBJECT_CONTEXT_NAME, engine->m_Register);
        ContextRegistrySet(engine->m_ContextRegistry, HID_CONTEXT_NAME, engine->m_HidContext);
        ContextRegistrySet(engine->m_ContextRegistry, RESOURCE_FACTORY_CONTEXT_NAME, engine->m_Factory);
        ContextRegistrySet(engine->m_ContextRegistry, GRAPHICS_CONTEXT_NAME, engine->m_GraphicsContext);
        ContextRegistrySet(engine->m_ContextRegistry, RENDER_CONTEXT_NAME, engine->m_RenderContext);
        ContextRegistrySet(engine->m_ContextRegistry, "http_cache", engine->m_HttpCache);
        ContextRegistrySet(engine->m_ContextRegistry, JOB_SYSTEM_CONTEXT_NAME, engine->m_JobThreadContext);
        ContextRegistrySet(engine->m_ContextRegistry, "gui_scriptc", engine->m_ScriptContext);
        ContextRegistrySet(engine->m_ContextRegistry, "guic", engine->m_GuiContext);
        SetScriptContextInContextRegistry(engine->m_ContextRegistry, engine->m_ScriptContext);
    }

    struct ScopedExtensionAppParams
    {
        ExtensionAppParams m_AppParams;
        ScopedExtensionAppParams(HEngine engine)
        {
            ExtensionAppParamsInitialize(&m_AppParams);
            ExtensionAppParamsSetContextRegistry(&m_AppParams, engine->m_ContextRegistry);
            m_AppParams.m_ConfigFile = engine->m_Config;
            m_AppParams.m_ExitStatus = GetAppExitStatusFromAction(engine->m_RunResult.m_Action);
        }
        ~ScopedExtensionAppParams()
        {
            ExtensionAppParamsFinalize(&m_AppParams);
        }

        operator ExtensionAppParams* ()
        {
            return &m_AppParams;
        }
    };

    struct ScopedExtensionParams
    {
        ExtensionParams m_Params;
        HEngine         m_Engine;

        ScopedExtensionParams(HEngine engine)
        : m_Engine(engine)
        {
            ExtensionParamsInitialize(&m_Params);
            ExtensionParamsSetContextRegistry(&m_Params, engine->m_ContextRegistry);
            m_Params.m_ConfigFile = engine->m_Config;
            m_Params.m_ResourceFactory = engine->m_Factory;
            SetLuaContext(engine->m_ScriptContext);
        }
        ~ScopedExtensionParams()
        {
            ExtensionParamsFinalize(&m_Params);
        }
        void SetLuaContext(dmScript::HContext script_context)
        {
            m_Params.m_L = script_context ? dmScript::GetLuaState(script_context) : 0;
            SetScriptContextInContextRegistry(m_Engine->m_ContextRegistry, script_context);
        }

        operator ExtensionParams* ()
        {
            return &m_Params;
        }
    };


    static bool IsDrawable(Engine* engine)
    {
        return engine->m_WindowDrawable;
    }

    static void UpdateGuiSafeAreaAdjust(Engine* engine, uint32_t window_width, uint32_t window_height)
    {
        HWindow window = dmGraphics::GetWindow(engine->m_GraphicsContext);
        WindowSafeArea safe_area;
        if (!dmPlatform::GetSafeArea(window, &safe_area))
        {
            safe_area.m_InsetLeft = 0;
            safe_area.m_InsetTop = 0;
            safe_area.m_InsetRight = 0;
            safe_area.m_InsetBottom = 0;
        }

        dmGui::UpdateSafeAreaAdjust(engine->m_GuiContext, (dmGui::SafeAreaMode)engine->m_GuiSafeAreaMode,
                                    window_width, window_height,
                                    safe_area.m_InsetLeft, safe_area.m_InsetTop,
                                    safe_area.m_InsetRight, safe_area.m_InsetBottom);
    }

    void FlushPendingWindowResize(HEngine engine)
    {
        if (!engine->m_HasPendingWindowResize || !engine->m_RenderContext)
            return;

        uint32_t data_size = sizeof(dmRenderDDF::WindowResized);
        uintptr_t descriptor = (uintptr_t)dmRenderDDF::WindowResized::m_DDFDescriptor;
        dmhash_t message_id = dmRenderDDF::WindowResized::m_DDFDescriptor->m_NameHash;

        dmRenderDDF::WindowResized window_resized;
        window_resized.m_Width = engine->m_PendingWindowResizeWidth;
        window_resized.m_Height = engine->m_PendingWindowResizeHeight;

        dmMessage::URL receiver;
        dmMessage::ResetURL(&receiver);
        dmMessage::Result result = dmMessage::GetSocket(dmRender::RENDER_SOCKET_NAME, &receiver.m_Socket);
        if (result != dmMessage::RESULT_OK)
        {
            dmLogError("Could not find '%s' socket.", dmRender::RENDER_SOCKET_NAME);
        }
        else
        {
            result = dmMessage::Post(0x0, &receiver, message_id, 0, descriptor, &window_resized, data_size, 0);
            if (result != dmMessage::RESULT_OK)
            {
                dmLogError("Could not send 'window_resized' to '%s' socket.", dmRender::RENDER_SOCKET_NAME);
            }
            else
            {
                engine->m_HasPendingWindowResize = false;
            }
        }
    }

    void OnWindowResize(void* user_data, uint32_t width, uint32_t height)
    {
        Engine* engine = (Engine*)user_data;
        engine->m_WindowDrawable = width != 0 && height != 0;
        // The graphics adapter may resize the window before @render exists.
        // Coalesce startup events and deliver the latest size once it is ready.
        engine->m_PendingWindowResizeWidth = width;
        engine->m_PendingWindowResizeHeight = height;
        engine->m_HasPendingWindowResize = true;
        FlushPendingWindowResize(engine);
        if (engine->m_InputContext)
        {
            dmInput::SetWindowSize(engine->m_InputContext, width, height);
        }

        if (engine->m_RenderContext)
        {
            dmRender::SetCameraWindowSize(engine->m_RenderContext, width, height);
        }

        // update gui context if it exists
        if (engine->m_GuiContext)
        {
            dmGui::SetPhysicalResolution(engine->m_GuiContext, width, height);
        }

        if (engine->m_GraphicsContext)
        {
            UpdateGuiSafeAreaAdjust(engine, width, height);
        }

        dmGameSystem::OnWindowResized(width, height);

        dmEngine::WindowEvent event = ENGINE_WINDOW_EVENT_RESIZED_INITIALIZER(engine->m_Window, width, height);
        dmExtension::BroadcastEvent(engine->m_ContextRegistry, dmEngine::EVENT_WINDOW, &event, sizeof(event));
    }

    static int OnWindowClose(void* user_data)
    {
        Engine* engine = (Engine*)user_data;
        engine->m_Alive = false;
        // Never allow closing the window here, clean up and then close manually
        return 0;
    }

    static void Dispatch(dmMessage::Message *message_object, void* user_ptr);

    static void OnWindowFocus(void* user_data, uint32_t focus)
    {
        Engine* engine = (Engine*)user_data;
        dmEngine::WindowEvent event = ENGINE_WINDOW_EVENT_INITIALIZER(engine->m_Window, focus ? dmEngine::WINDOW_EVENT_FOCUS_GAINED : dmEngine::WINDOW_EVENT_FOCUS_LOST);
        dmExtension::BroadcastEvent(engine->m_ContextRegistry, dmEngine::EVENT_WINDOW, &event, sizeof(event));

        dmGameSystem::OnWindowFocus(focus != 0);
    }

    static void OnWindowIconify(void* user_data, uint32_t iconify)
    {
        Engine* engine = (Engine*)user_data;

        // We reset the time on both events because
        // on some platforms both events will arrive when regaining focus
        engine->m_PreviousFrameTime = dmTime::GetMonotonicTime(); // we might have stalled for a long time

        dmEngine::WindowEvent event = ENGINE_WINDOW_EVENT_INITIALIZER(engine->m_Window, iconify ? dmEngine::WINDOW_EVENT_MINIMIZED : dmEngine::WINDOW_EVENT_RESTORED);
        dmExtension::BroadcastEvent(engine->m_ContextRegistry, dmEngine::EVENT_WINDOW, &event, sizeof(event));

        dmGameSystem::OnWindowIconify(iconify != 0);
    }

    // Forwards the graphics context loss and restore to extensions owning private GPU state (outside the
    // engine's asset handles): CONTEXT_LOST right after rendering was paused; CONTEXT_RESTORED at the safe
    // point where the context is usable again (see SetRenderContextEventListener).
    static void OnRenderContextEvent(void* user_data, dmRender::RenderContextEvent event_type)
    {
        Engine* engine = (Engine*)user_data;
        dmEngine::GraphicsContextEvent event;
        event.m_Type = event_type == dmRender::CONTEXT_LOST ? dmEngine::GRAPHICS_CONTEXT_EVENT_LOST
                                                            : dmEngine::GRAPHICS_CONTEXT_EVENT_RESTORED;
        dmExtension::BroadcastEvent(engine->m_ContextRegistry, dmEngine::EVENT_GRAPHICS_CONTEXT, &event, sizeof(event));
    }

    static void SetupComponentCreateContext(HEngine engine, dmGameObject::ComponentTypeCreateCtx& component_create_ctx, dmGameObject::ComponentTypeCreateCtxImpl& component_create_ctx_impl)
    {
        DM_MEMORY_SCOPE("Engine");
        component_create_ctx_impl.m_ContextRegistry = engine->m_ContextRegistry;
        component_create_ctx.m_Impl = &component_create_ctx_impl;
        component_create_ctx.m_Config = engine->m_Config;
        component_create_ctx.m_Script = engine->m_ScriptContext;
        component_create_ctx.m_Register = engine->m_Register;
        component_create_ctx.m_Factory = engine->m_Factory;
        component_create_ctx.m_Contexts.SetCapacity(3, 8);
        component_create_ctx.m_Contexts.Put(dmHashString64(GRAPHICS_CONTEXT_NAME), engine->m_GraphicsContext);
        component_create_ctx.m_Contexts.Put(dmHashString64(RENDER_CONTEXT_NAME), engine->m_RenderContext);
        if (engine->m_GuiContext)
        {
            component_create_ctx.m_Contexts.Put(dmHashString64("gui_scriptc"), engine->m_ScriptContext);
            component_create_ctx.m_Contexts.Put(dmHashString64("guic"), engine->m_GuiContext);
        }
    }

#if !defined(DM_RELEASE)
    static bool LoadDebugInitScripts(HEngine engine)
    {
        const char* init_script = dmConfigFile::GetString(engine->m_Config, "bootstrap.debug_init_script", 0);
        if (!init_script || init_script[0] == 0)
        {
            return true;
        }

        dmLogWarning("Using bootstrap.debug_init_script='%s'", init_script);

        const uint32_t init_script_length = (uint32_t) strlen(init_script);
        if (init_script_length >= 4096)
        {
            dmLogWarning("bootstrap.debug_init_script is too long (%u)", init_script_length);
            return false;
        }

        char* init_script_buffer = (char*) dmAlloca(init_script_length + 1);
        dmStrlCpy(init_script_buffer, init_script, init_script_length + 1);

        char* iter = 0;
        char* filename = dmStrTok(init_script_buffer, ",", &iter);
        do
        {
            if (!filename || filename[0] == 0)
            {
                continue;
            }

            dmLuaDDF::LuaModule* lua_module = 0;
            dmResource::Result r = dmGameObject::LoadLuaModule(engine->m_Factory, filename, &lua_module);
            if (r != dmResource::RESULT_OK)
            {
                dmLogWarning("Failed to load script: %s (%d)", filename, r);
                return false;
            }

            // Due to the fact that the same message can be loaded in two different ways, we have two separate call sites
            // Here, we have an already resolved filename string.
            dmGameObject::LuaLoad(engine->m_Factory, engine->m_ScriptContext, lua_module);

            dmDDF::FreeMessage(lua_module);

        } while( (filename = dmStrTok(0, ",", &iter)) );

        return true;
    }
#endif

    Stats::Stats()
    : m_FrameCount(0)
    , m_TotalTime(0.0f)
    {

    }

}

Engine::Engine(dmEngineService::HEngineService engine_service)
: m_Config(0)
, m_Window(0)
, m_Alive(true)
, m_MainCollectionResource(0)
, m_LastReloadMTime(0)
, m_MouseSensitivity(1.0f)
, m_JobThreadContext(0)
, m_DataStore(0)
, m_DataStoreJobs(0)
, m_GraphicsContext(0)
, m_RenderContext(0)
, m_GameSystem(0)
, m_ScriptContext(0x0)
, m_Factory(0x0)
, m_SystemSocket(0x0)
, m_SystemFont(0x0)
, m_HidContext(0x0)
, m_InputContext(0x0)
, m_GameInputBinding(0x0)
, m_DisplayProfiles(0x0)
, m_RenderScriptPrototype(0x0)
, m_Stats()
, m_WasIconified(true)
, m_QuitOnEsc(false)
, m_ConnectionAppMode(false)
, m_Ready(false)
, m_RunWhileIconified(false)
, m_UseHighRefreshRate(false)
, m_SwapInterval(0)
, m_EffectiveSwapInterval(~0U)
, m_PreviousFrameTime(dmTime::GetMonotonicTime())
, m_NextFrameTime(0)
, m_FramePacingFrequency(0)
, m_FrameTimeRemainder(0)
, m_PacedFrameTimeDebt(0.0f)
, m_AccumFrameTime(0.0f)
, m_UpdateFrequency(0)
, m_FixedUpdateFrequency(0)
, m_Width(960)
, m_Height(640)
, m_PendingWindowResizeWidth(0)
, m_PendingWindowResizeHeight(0)
, m_HasPendingWindowResize(false)
, m_WindowDrawable(false)
, m_ThrottleCooldownMax(0.0f)
, m_ThrottleCooldown(0.0f)
, m_ThrottleEnabled(false)
, m_RestoredFramePending(false)
{
    m_EngineService = engine_service;
    m_Register = dmGameObject::NewRegister();
    m_ResourceTypeContexts.SetCapacity(31, 64);
    m_PhysicsContextBox2D.m_Context = 0x0;
    m_PhysicsContextBox2D.m_BaseContext.m_PhysicsType = dmGameSystem::PHYSICS_ENGINE_BOX2D;
    m_PhysicsContextBox2D.m_BaseContext.m_Debug = false;
    m_PhysicsContextBullet3D.m_Context = 0x0;
    m_PhysicsContextBullet3D.m_BaseContext.m_PhysicsType = dmGameSystem::PHYSICS_ENGINE_BULLET3D;
    m_PhysicsContextBullet3D.m_BaseContext.m_Debug = false;
    m_GuiContext = 0x0;
    m_HttpCache = 0;
    m_DependenciesJsonResource = 0;
    m_DependenciesJsonSize = 0;
    m_ContextRegistry = ContextRegistryCreate();
    ContextRegistrySet(m_ContextRegistry, ENGINE_CONTEXT_NAME, this);
    dmGameObject::SetContextRegistry(m_Register, m_ContextRegistry);
}

namespace dmEngine
{

    HEngine New(dmEngineService::HEngineService engine_service)
    {
        return new Engine(engine_service);
    }

    static dmGameObject::HCollection GetMainCollection(HEngine engine)
    {
        return dmGameObject::ResCollectionGetCollection(engine->m_MainCollectionResource);
    }

    static void UpdateDataStore(HEngine engine, const char* event)
    {
        DM_PROFILE_DYN(event, 0);
        DataStoreResult result = DataStoreSchedulerEvent(engine->m_DataStore, dmHashString64(event));
        if (result != DATASTORE_RESULT_OK)
        {
            dmLogError("Failed to signal %s (%d)", event, result);
        }

        DataStoreSchedulerSync(engine->m_DataStore);
    }

    void Delete(HEngine engine)
    {
        if (engine->m_EngineService)
        {
            dmEngineService::OnEngineDelete(engine->m_EngineService);
        }

        {
            dmEngine::StateEvent event = { dmEngine::STATE_DELETE_BEGIN };
            dmExtension::BroadcastEvent(engine->m_ContextRegistry, dmEngine::EVENT_STATE, &event, sizeof(event));
        }

        // Let producers stop first, then finish callbacks before deleting their data.
        dmRender::DrainGraphicsService(engine->m_RenderContext);

        if (engine->m_MainCollectionResource)
            dmResource::Release(engine->m_Factory, engine->m_MainCollectionResource);
        dmGameObject::PostUpdate(engine->m_Register);

        dmGameObject::DeleteCollections(engine->m_Register); // Delete all collections and game objects

        // Finish deferred game-system work before resource/type teardown.
        if (engine->m_GameSystem && !dmGameSystem::Finalize(engine->m_GameSystem))
            return;

#if !defined(__EMSCRIPTEN__)
        // HTML5 uses browser HTTP. Referencing the native pool here pulls in socket support.
        dmHttpClient::ShutdownConnectionPool();
#endif

        // Reregister the types before the rest of the contexts are deleted
        if (engine->m_Factory && engine->m_ResourceTypeContexts.Size() > 0) {
            dmResource::DeregisterTypes(engine->m_Factory, &engine->m_ResourceTypeContexts);
        }

        dmGameObject::ComponentTypeCreateCtxImpl component_create_ctx_impl;
        dmGameObject::ComponentTypeCreateCtx component_create_ctx;
        SetupComponentCreateContext(engine, component_create_ctx, component_create_ctx_impl);

        dmGameObject::DestroyRegisteredComponentTypes(&component_create_ctx);

        dmGameSystem::ScriptLibContext script_lib_context;
        script_lib_context.m_Factory = engine->m_Factory;
        script_lib_context.m_Register = engine->m_Register;
        if (engine->m_ScriptContext)
        {
            script_lib_context.m_LuaState = dmScript::GetLuaState(engine->m_ScriptContext);
            dmGameSystem::FinalizeScriptLibs(script_lib_context);
            dmEngine::ScriptSysEngineFinalize(script_lib_context.m_LuaState, engine);
        }

#if !defined(__EMSCRIPTEN__)
        dmHttpClient::ReopenConnectionPool();
#endif

        dmGameObject::DeleteRegister(engine->m_Register);
        engine->m_Register = 0;
        ContextRegistrySet(engine->m_ContextRegistry, GAMEOBJECT_CONTEXT_NAME, 0);

        UnloadBootstrapContent(engine);
        // Resource teardown can queue more work after the first drain. Finish it
        // while renderer subsystems and Lua are still available.
        dmRender::DrainGraphicsService(engine->m_RenderContext);

        dmSound::Finalize();

        if (engine->m_InputContext)
        {
            dmInput::DeleteContext(engine->m_InputContext);
            engine->m_InputContext = 0;
        }

        if (engine->m_RenderContext)
        {
            dmRender::FinalizeRenderer(engine->m_RenderContext, engine->m_ScriptContext);
            ContextRegistrySet(engine->m_ContextRegistry, RENDER_CONTEXT_NAME, 0);
        }

        if (engine->m_HidContext)
        {
            dmHID::Final(engine->m_HidContext);
            dmHID::DeleteContext(engine->m_HidContext);
            engine->m_HidContext = 0;
            ContextRegistrySet(engine->m_ContextRegistry, HID_CONTEXT_NAME, 0);
        }

        if (engine->m_GuiContext)
        {
            dmGui::DeleteContext(engine->m_GuiContext, engine->m_ScriptContext);
            engine->m_GuiContext = 0;
            ContextRegistrySet(engine->m_ContextRegistry, "guic", 0);
        }

        ScopedExtensionParams extension_params(engine);
        if (engine->m_ScriptContext) {
            extension_params.SetLuaContext(engine->m_ScriptContext);
            dmExtension::Finalize(extension_params);

            // Extension cleanup may enqueue callbacks that still need Lua or the factory.
            dmRender::DrainGraphicsService(engine->m_RenderContext);

            dmScript::Finalize(engine->m_ScriptContext);
            dmScript::DeleteContext(engine->m_ScriptContext);
            engine->m_ScriptContext = 0;
            extension_params.SetLuaContext(0);
            ContextRegistrySet(engine->m_ContextRegistry, "gui_scriptc", 0);
        }

        if (engine->m_Factory)
        {
            dmRender::DrainGraphicsService(engine->m_RenderContext);
            dmResource::DeleteFactory(engine->m_Factory);
            engine->m_Factory = 0;
            ContextRegistrySet(engine->m_ContextRegistry, RESOURCE_FACTORY_CONTEXT_NAME, 0);
        }

        // Finish factory-submitted graphics cleanup before freeing gamesys callback data.
        if (engine->m_RenderContext)
        {
            dmRender::DeleteRenderContext(engine->m_RenderContext, 0);
            engine->m_RenderContext = 0;
        }

        // Resource type contexts remain alive until factory and graphics cleanup finish.
        if (engine->m_GameSystem)
        {
            dmGameSystem::DeleteContext(engine->m_GameSystem);
        }

        if (engine->m_GraphicsContext)
        {
            dmGraphics::CloseWindow(engine->m_GraphicsContext);
            dmGraphics::DeleteContext(engine->m_GraphicsContext);
            engine->m_GraphicsContext = 0;
            ContextRegistrySet(engine->m_ContextRegistry, GRAPHICS_CONTEXT_NAME, 0);
        }

        if (engine->m_Window)
        {
            dmPlatform::CloseWindow(engine->m_Window);
            dmPlatform::DeleteWindow(engine->m_Window);
            engine->m_Window = 0;
        }

        if (engine->m_SystemSocket)
            dmMessage::DeleteSocket(engine->m_SystemSocket);

        if (engine->m_PhysicsContextBox2D.m_Context)
            dmPhysics::DeleteContext2D(engine->m_PhysicsContextBox2D.m_Context);

        if (engine->m_PhysicsContextBullet3D.m_Context)
            dmPhysics::DeleteContext3D(engine->m_PhysicsContextBullet3D.m_Context);

        {
            ScopedExtensionAppParams app_params(engine);
            dmExtension::AppFinalize(app_params);
        }

#if !defined(DM_NO_HTTP_CACHE)
        if (engine->m_HttpCache)
            dmHttpCache::Close(engine->m_HttpCache);
#endif

        ContextRegistrySet(engine->m_ContextRegistry, DATASTORE_CONTEXT_NAME, 0);
        if (engine->m_DataStoreJobs)
        {
            JobSystemDestroy(engine->m_DataStoreJobs);
        }
        if (engine->m_DataStore)
        {
            DataStoreDestroy(engine->m_DataStore);
        }

        // Keep the shared job context alive through graphics and extension shutdown.
        JobSystemDestroy(engine->m_JobThreadContext);

        ContextRegistryDestroy(engine->m_ContextRegistry);
        engine->m_ContextRegistry = 0;

        dmBuffer::DeleteContext();

        if (engine->m_Config)
        {
            dmConfigFile::Delete(engine->m_Config);
        }

        free(engine->m_DependenciesJsonResource);
        engine->m_DependenciesJsonResource = 0;
        engine->m_DependenciesJsonSize = 0;

        delete engine;
        dmProfiler::FinalizeMemoryProfiler();
    }

    dmGraphics::TextureFilter ConvertMinTextureFilter(const char* filter)
    {
        if (strcmp(filter, "linear") == 0)
        {
            return dmGraphics::TEXTURE_FILTER_LINEAR;
        }
        else if (strcmp(filter, "nearest") == 0)
        {
            return dmGraphics::TEXTURE_FILTER_NEAREST;
        }
        else if (strcmp(filter, "nearest_mipmap_nearest") == 0)
        {
            return dmGraphics::TEXTURE_FILTER_NEAREST_MIPMAP_NEAREST;
        }
        else if (strcmp(filter, "nearest_mipmap_linear") == 0)
        {
            return dmGraphics::TEXTURE_FILTER_NEAREST_MIPMAP_LINEAR;
        }
        else if (strcmp(filter, "linear_mipmap_nearest") == 0)
        {
            return dmGraphics::TEXTURE_FILTER_LINEAR_MIPMAP_NEAREST;
        }
        else if (strcmp(filter, "linear_mipmap_linear") == 0)
        {
            return dmGraphics::TEXTURE_FILTER_LINEAR_MIPMAP_LINEAR;
        }
        return (dmGraphics::TextureFilter) -1;
    }

    dmGraphics::TextureFilter ConvertMagTextureFilter(const char* filter)
    {
        if (strcmp(filter, "linear") == 0)
        {
            return dmGraphics::TEXTURE_FILTER_LINEAR;
        }
        else
        {
            return dmGraphics::TEXTURE_FILTER_NEAREST;
        }
    }

    bool GetProjectFile(int argc, char *argv[], char* resources_path, char* project_file, uint32_t project_file_size)
    {
        char p1[DMPATH_MAX_PATH];   // mount: game.projectc
        char p2[DMPATH_MAX_PATH];   // mount: build/default/game.projectc
        char p3[DMPATH_MAX_PATH];   // game.projectc if resource path is provided
        const char* paths[3] = { p1, p2, 0x0 };

        if (argc > 1 && argv[argc-1][0] != '-')
        {
            // only care about the last provided arg if it is a .projectc file
            const char* lastarg = argv[argc-1];
            const char* suffix = ".projectc";
            size_t arg_len = strlen(lastarg);
            size_t suffix_len = strlen(suffix);
            if ((suffix_len <= arg_len) && strcmp(lastarg + arg_len - suffix_len, suffix) == 0)
            {
                dmStrlCpy(project_file, lastarg, project_file_size);
                return true;
            }
        }

        const char* mountstr = "";
#if defined(__NX__)
        mountstr = "data:/";
#endif
        // there's no way to check for a named mount, and it will assert
        // So we'll only enter here if it's set on this platform
        if (dmSys::GetEnv("DM_HOSTFS") != 0)
            mountstr = dmSys::GetEnv("DM_HOSTFS");

        dmPath::Concat(mountstr, "game.projectc", p1, sizeof(p1));
        dmPath::Concat(mountstr, "build/default/game.projectc", p2, sizeof(p2));

        if (resources_path)
        {
            dmPath::Concat(resources_path, "game.projectc", p3, sizeof(p3));
            paths[2] = p3;
        }

        for (uint32_t i = 0; i < DM_ARRAY_SIZE(paths); ++i)
        {
            if (paths[i] && dmSys::ResourceExists(paths[i]))
            {
                dmStrlCpy(project_file, paths[i], project_file_size);
                return true;
            }
        }

        return false;
    }

    static bool LoadAndSetSslKeys(const char* ssl_keys_path)
    {
        DM_MEMORY_SCOPE("Engine");
        if (!dmSys::ResourceExists(ssl_keys_path))
        {
            return false;
        }
        uint32_t file_size;
        if (dmSys::ResourceSize(ssl_keys_path, &file_size) != dmSys::RESULT_OK)
        {
            return false;
        }
        uint8_t* ssl_keys_buf = (uint8_t*)malloc(file_size);
        uint32_t loaded_file_size = 0;
        dmSys::Result load_result = dmSys::LoadResource(ssl_keys_path, ssl_keys_buf, file_size, &loaded_file_size);
        if (load_result != dmSys::RESULT_OK)
        {
            dmLogError("Failed to read ssl_keys.pem at %s (%i)", ssl_keys_path, load_result);
            free(ssl_keys_buf);
            return false;
        }
        if (loaded_file_size != file_size)
        {
            dmLogError("Failed to load ssl_keys.pem: tried reading %d bytes, got %d bytes", file_size, loaded_file_size);
            free(ssl_keys_buf);
            return false;
        }
        dmSSLSocket::Result loadind_key_result = dmSSLSocket::SetSslPublicKeys(ssl_keys_buf, loaded_file_size);
        free(ssl_keys_buf);
        return loadind_key_result == dmSSLSocket::RESULT_OK;
    }

    /**
     * Applies the effective swap interval to the graphics context. Engine-side
     * pacing requests interval 0 to disable presentation vsync where supported.
     * @param engine [type:HEngine] engine instance
     */
    static void ApplyEffectiveSwapInterval(HEngine engine)
    {
        // An explicit update frequency is timer-paced on platforms whose engine
        // owns the application loop. Request interval 0 to avoid an additional
        // vsync wait. The backend or driver may still impose presentation waits,
        // and waiting for available GPU resources can also block the frame.
        uint32_t effective_swap_interval = UseEngineFramePacing() && engine->m_UpdateFrequency != 0 ? 0 : engine->m_SwapInterval;
        if (effective_swap_interval != engine->m_EffectiveSwapInterval)
        {
            dmGraphics::SetSwapInterval(engine->m_GraphicsContext, effective_swap_interval);
            engine->m_EffectiveSwapInterval = effective_swap_interval;
        }
    }

    /**
     * Calculates the next absolute frame deadline by adding the duration of one
     * frame at the specified frequency. Fractional microseconds are carried in
     * the remainder so repeated calls do not accumulate integer rounding drift.
     * @param deadline [type:uint64_t] absolute frame deadline in microseconds
     * @param frequency [type:uint32_t] nonzero frame frequency in hertz
     * @param remainder [type:uint32_t&] fractional remainder to update and carry between calls
     * @return deadline [type:uint64_t] next absolute frame deadline in microseconds
     */
    uint64_t AdvanceFrameDeadline(uint64_t deadline, uint32_t frequency, uint32_t& remainder)
    {
        // A microsecond clock cannot represent periods shorter than one
        // microsecond, so clamp such periods to one microsecond.
        if (frequency >= FRAME_PACING_TIME_BASE)
        {
            remainder = 0;
            return deadline + 1;
        }

        deadline += FRAME_PACING_TIME_BASE / frequency;

        uint64_t accumulated_remainder = remainder + FRAME_PACING_TIME_BASE % frequency;
        deadline += accumulated_remainder / frequency;
        remainder = (uint32_t)(accumulated_remainder % frequency);
        return deadline;
    }

    /**
     * Resets the frame pacing deadline, frequency, and fractional remainder.
     * @param engine [type:HEngine] engine instance
     */
    static void ResetFramePacing(HEngine engine)
    {
        engine->m_NextFrameTime = 0;
        engine->m_FramePacingFrequency = 0;
        engine->m_FrameTimeRemainder = 0;
    }

    static void SetSwapInterval(HEngine engine, int swap_interval)
    {
        swap_interval = dmMath::Max(0, swap_interval);
        if (engine->m_SwapInterval == (uint32_t) swap_interval)
        {
            return;
        }

        engine->m_SwapInterval = (uint32_t) swap_interval;
        // Reset only when the fallback timer may depend on the new interval. An
        // explicit update frequency does not, so preserve its deadline rather than
        // allow an immediate extra frame.
        if (engine->m_UpdateFrequency == 0)
        {
            ResetFramePacing(engine);
        }
    }

    void SetUpdateFrequency(HEngine engine, int32_t frequency)
    {
        if (frequency < 0)
        {
            dmLogWarning("Invalid update frequency %d. Falling back to variable frame rate.", frequency);
            frequency = 0;
        }

        uint32_t validated_frequency = (uint32_t) frequency;
        // Reapplying the active value must not restart the established cadence.
        if (engine->m_UpdateFrequency == validated_frequency)
        {
            return;
        }

        engine->m_UpdateFrequency = validated_frequency;

#if defined(DM_PLATFORM_IOS)
        dmPlatform::SetiOSFrameRate(engine->m_UseHighRefreshRate, validated_frequency);
#endif

        // Timing balances are measured in seconds and remain valid when the
        // frequency changes. Reset only the cadence, not elapsed time.
        uint64_t now = dmTime::GetMonotonicTime();
        ResetFramePacing(engine);
        if (validated_frequency != 0)
        {
            engine->m_FramePacingFrequency = validated_frequency;
            engine->m_NextFrameTime = AdvanceFrameDeadline(now, validated_frequency, engine->m_FrameTimeRemainder);
        }
    }

    static void LoadDependencyJson(HEngine engine)
    {
        void* resource = 0;
        uint32_t resource_size = 0;
        dmResource::Result result = dmResource::GetRaw(engine->m_Factory, "/.internal/dependencies.json", &resource, &resource_size);
        if (result == dmResource::RESULT_OK)
        {
            engine->m_DependenciesJsonResource = resource;
            engine->m_DependenciesJsonSize = resource_size;
        }
    }

    static void CrashHandlerCallback(void* ctx, char* buffer, uint32_t buffersize)
    {
        HEngine engine = (HEngine)ctx;

        if (engine->m_DependenciesJsonResource && buffersize > 0)
        {
            uint32_t dependencies_json_size = dmMath::Min(engine->m_DependenciesJsonSize, buffersize - 1);
            memcpy(buffer, engine->m_DependenciesJsonResource, dependencies_json_size);
            buffer += dependencies_json_size;
            buffersize -= dependencies_json_size;
            *buffer = 0;

            if (buffersize > 1)
            {
                *buffer++ = '\n';
                --buffersize;
                *buffer = 0;
            }
        }

        if (engine->m_ScriptContext)
        {
            dmScript::WriteLuaTraceback(dmScript::GetLuaState(engine->m_ScriptContext), "Lua Callstack:\n", buffer, buffersize);
        }
    }

    // TODO: Can this be moved from engine.cpp to res_sound_data.cpp?
    // Probably need to allow access to HConfigFile first
    bool SetupStreamingResourceTypes(dmResource::HFactory factory, dmConfigFile::HConfig config)
    {
        // Setup streaming if wanted
        int32_t sound_streaming_enabled = dmConfigFile::GetInt(config, "sound.stream_enabled", 0);
        if (sound_streaming_enabled)
        {
            // We currently use size (as opposed to time), as that doesn't require us to know anything about the sound file itself
            int32_t sound_streaming_preload_size = dmConfigFile::GetInt(config, "sound.stream_preload_size", 0);

            const char* extensions[] = { "oggc", "wavc", "opusc" };
            bool has_streaming_types = false;
            for (int i = 0; i < DM_ARRAY_SIZE(extensions); ++i)
            {
                dmResource::HResourceType type;
                dmResource::Result result = dmResource::GetTypeFromExtension(factory, extensions[i], &type);
                if (dmResource::RESULT_OK != result)
                {
                    // Sound formats can be excluded from the build through an app manifest.
                    continue;
                }

                ResourceTypeSetStreaming(type, sound_streaming_preload_size);
                has_streaming_types = true;
            }

            if (!has_streaming_types)
            {
                dmLogWarning("Sound streaming is enabled, but no supported sound resource types are registered. Include a sound format in the app manifest or disable 'sound.stream_enabled'.");
                return false;
            }
        }

        return true;
    }

    static void SetupPhysicsContextParams(dmGameSystem::PhysicsContext* physics, dmConfigFile::HConfig config)
    {
        physics->m_MaxCollisionObjectCount = dmConfigFile::GetInt(config, dmGameSystem::PHYSICS_MAX_COLLISION_OBJECTS_KEY, 128);
        physics->m_MaxCollisionCount = dmConfigFile::GetInt(config, dmGameSystem::PHYSICS_MAX_COLLISIONS_KEY, 64);
        physics->m_MaxContactPointCount = dmConfigFile::GetInt(config, dmGameSystem::PHYSICS_MAX_CONTACTS_KEY, 128);
        physics->m_UseFixedTimestep = dmConfigFile::GetInt(config, dmGameSystem::PHYSICS_USE_FIXED_TIMESTEP, 1) ? 1 : 0;
        physics->m_MaxFixedTimesteps = dmConfigFile::GetInt(config, dmGameSystem::PHYSICS_MAX_FIXED_TIMESTEPS, 2);
        physics->m_Box2DVelocityIterations = dmConfigFile::GetInt(config, dmGameSystem::BOX2D_VELOCITY_ITERATIONS, 10);
        physics->m_Box2DPositionIterations = dmConfigFile::GetInt(config, dmGameSystem::BOX2D_POSITION_ITERATIONS, 10);
        physics->m_Box2DSubStepCount = dmConfigFile::GetInt(config, dmGameSystem::BOX2D_SUB_STEP_COUNT, 4);
        // TODO: Should move inside the ifdef release? Is this usable without the debug callbacks?
        physics->m_Debug = (bool) dmConfigFile::GetInt(config, "physics.debug", 0);
    }

    static void PublishEngineState(HEngine engine)
    {
        if (engine->m_EngineService)
        {
            dmEngineService::EngineState state;
            state.m_ConnectionAppMode = engine->m_ConnectionAppMode;
            state.m_Ready = engine->m_Ready;
            state.m_FrameCount = engine->m_Stats.m_FrameCount;
            dmEngineService::SetState(engine->m_EngineService, &state);
        }
    }

    /*
     The game.projectc is located using the following scheme:

     A.
      1. If an argument is specified load the game.project from specified file
     B.
      1. Look for game.project (relative path)
      2. Look for build/default/game.projectc (relative path)
      3. Look for dmSys::GetResourcePath()/game.project
      4. Load first game.project-file found. If none is
         found start the built-in connect application

      The content-root is set to the directory name of
      the project if not overridden in project-file
      (resource.uri)
    */
    bool Init(HEngine engine, int argc, char* argv[], bool allow_graphics_fallback)
    {
        engine->m_Ready = false;
        if (engine->m_EngineService)
        {
            dmEngineService::OnEngineInit(engine->m_EngineService);
        }
        bool bootstrap_initialized = false;
#if defined(DM_PLATFORM_VENDOR)
        dmLogInfo("Defold Engine %s (%.7s, %.7s)", dmEngineVersion::VERSION, dmEngineVersion::VERSION_SHA1, dmEngineVersion::PRIVATE_VERSION_SHA1);
#else
        dmLogInfo("Defold Engine %s (%.7s)", dmEngineVersion::VERSION, dmEngineVersion::VERSION_SHA1);
#endif

        dmCrash::SetExtraInfoCallback(CrashHandlerCallback, engine);

        dmSys::EngineInfoParam engine_info;
        engine_info.m_Platform = dmEngineVersion::PLATFORM;
        engine_info.m_Version = dmEngineVersion::VERSION;
        engine_info.m_VersionSHA1 = dmEngineVersion::VERSION_SHA1;
        engine_info.m_IsDebug = dLib::IsDebugMode();
        dmSys::SetEngineInfo(engine_info);

        char* qoe_s = dmSys::GetEnv("DM_QUIT_ON_ESC");
        engine->m_QuitOnEsc = ((qoe_s != 0x0) && (qoe_s[0] == '1'));

        char project_file[DMPATH_MAX_PATH] = "";
        char project_file_uri[DMPATH_MAX_PATH] = "";
        char project_file_folder[DMPATH_MAX_PATH] = ".";
        bool loaded_ok = false;

        char resources_path[DMPATH_MAX_PATH];
        dmSys::GetResourcesPath(argc, argv, resources_path, sizeof(resources_path));

        if (GetProjectFile(argc, argv, resources_path, project_file, sizeof(project_file)))
        {
            dmConfigFile::Result cr = dmConfigFile::Load(project_file, argc, (const char**) argv, &engine->m_Config);
            if (cr != dmConfigFile::RESULT_OK)
            {
                if (!engine->m_ConnectionAppMode)
                {
                    dmLogFatal("Unable to load project file: '%s' (%d)", project_file, cr);
                    return false;
                }
                dmLogError("Unable to load project file: '%s' (%d)", project_file, cr);
            }
            else
            {
                loaded_ok = true;
                dmPath::Dirname(project_file, project_file_folder, sizeof(project_file_folder));
                dmStrlCpy(project_file_uri, project_file_folder, sizeof(project_file_uri));

                char tmp[DMPATH_MAX_PATH];
                dmStrlCpy(tmp, project_file_folder, sizeof(tmp));
                if (project_file_folder[0])
                {
                    dmStrlCat(tmp, "/game.dmanifest", sizeof(tmp));
                }
                else
                {
                    dmStrlCat(tmp, "game.dmanifest", sizeof(tmp));
                }
                if (dmSys::ResourceExists(tmp))
                {
                    dmStrlCpy(project_file_uri, "archive:", sizeof(project_file_uri));
                    dmStrlCat(project_file_uri, tmp, sizeof(project_file_uri));
                }
            }
        }

        if( !loaded_ok )
        {
#if defined(DM_RELEASE)
            dmLogFatal("Unable to load project");
            return false;
#else
            dmConfigFile::Result cr = dmConfigFile::LoadFromBuffer((const char*) GAME_PROJECT, GAME_PROJECT_SIZE, argc, (const char**) argv, &engine->m_Config);
            if (cr != dmConfigFile::RESULT_OK)
            {
                dmLogFatal("Unable to load builtin connect project");
                return false;
            }
            engine->m_ConnectionAppMode = true;
#endif
        }

        dmProfiler::InitializeMemoryProfiler(dmConfigFile::GetInt(engine->m_Config, "profiler.track_detailed_memory", 0) == 1);
        PublishEngineState(engine);

        // Set minimum log level
        int32_t minimum_log_level = dmConfigFile::GetInt(engine->m_Config, "project.minimum_log_level", LOG_SEVERITY_INFO);
        dmLogSetLevel((LogSeverity)minimum_log_level);

        // Try loading SSL keys
        char engine_ssl_keys_path[DMPATH_MAX_PATH];
        dmPath::Concat(resources_path, "/ssl_keys.pem", engine_ssl_keys_path, sizeof(engine_ssl_keys_path));
        char editor_ssl_keys_path[DMPATH_MAX_PATH];
        const char* custom_ssl_certificate = dmConfigFile::GetString(engine->m_Config, "network.ssl_certificates", 0);
        if (custom_ssl_certificate != 0)
        {
            dmPath::Concat(project_file_folder, custom_ssl_certificate, editor_ssl_keys_path, sizeof(editor_ssl_keys_path));
        }

        const char* paths[] = {engine_ssl_keys_path, custom_ssl_certificate != 0 ? editor_ssl_keys_path : 0};
        for (uint32_t i = 0; i < DM_ARRAY_SIZE(paths); ++i)
        {
            if (paths[i] && LoadAndSetSslKeys(paths[i]))
            {
                dmLogInfo("SSL verification enabled");
                break;
            }
        }

        // Set HTML5 console banner "MadeWithDefold"
        #if defined(__EMSCRIPTEN__)
        if (1 == dmConfigFile::GetInt(engine->m_Config, "html5.show_console_banner", 1))
        {
            EM_ASM({
                if (typeof navigator !== 'undefined' && navigator.userAgent.toLowerCase().indexOf('chrome') > -1) {
                    console.log("%c    %c    Made with Defold    %c    %c    https://www.defold.com",
                        "background: #fd6623; padding:5px 0; border: 5px;",
                        "background: #272c31; color: #fafafa; padding:5px 0;",
                        "background: #39a3e4; padding:5px 0;",
                        "background: #ffffff; color: #000000; padding:5px 0;"
                    );
                }
                else {
                    console.log("Made with Defold -=[ https://www.defold.com ]=-");
                }
            });
        }
        #endif

        // Catch engine specific arguments
        bool verify_graphics_calls = dLib::IsDebugMode();

        // The default is 1, and the only way to know if the property is manually set, is if it's 0
        // since the values are always written to the project file
        if (0 == dmConfigFile::GetInt(engine->m_Config, "graphics.verify_graphics_calls", 1))
            verify_graphics_calls = false;

        bool use_validation_layers = false;
        const char verify_graphics_calls_arg[] = "--verify-graphics-calls=";
        const char validation_layers_support_arg[] = "--use-validation-layers";
        const char verbose_long[] = "--verbose";
        const char verbose_short[] = "-v";
        for (int i = 0; i < argc; ++i)
        {
            const char* arg = argv[i];
            if (strncmp(verify_graphics_calls_arg, arg, sizeof(verify_graphics_calls_arg)-1) == 0)
            {
                const char* eq = strchr(arg, '=');
                if (strncmp("true", eq+1, sizeof("true")-1) == 0) {
                    verify_graphics_calls = true;
                } else if (strncmp("false", eq+1, sizeof("false")-1) == 0) {
                    verify_graphics_calls = false;
                } else {
                    dmLogWarning("Invalid value used for %s%s.", verify_graphics_calls_arg, eq);
                }
            }
            else if (strncmp(validation_layers_support_arg, arg, sizeof(validation_layers_support_arg)-1) == 0)
            {
                use_validation_layers = true;
            }
            else if (strncmp(verbose_long, arg, sizeof(verbose_long)-1) == 0 ||
                     strncmp(verbose_short, arg, sizeof(verbose_short)-1) == 0)
            {
                dmLogSetLevel(LOG_SEVERITY_DEBUG);
            }
        }

        dmBuffer::NewContext();

        dmHID::NewContextParams new_hid_params = dmHID::NewContextParams();

        // Accelerometer
        int32_t use_accelerometer = dmConfigFile::GetInt(engine->m_Config, "input.use_accelerometer", 0);
        new_hid_params.m_IgnoreAcceleration = use_accelerometer ? 0 : 1;

#if defined(__EMSCRIPTEN__)
        // DEF-2450 Reverse scroll direction for firefox browser
        dmSys::SystemInfo info;
        dmSys::GetSystemInfo(&info);
        if (info.m_UserAgent != 0x0)
        {
            const char* str_firefox = "firefox";
            new_hid_params.m_FlipScrollDirection = (strcasestr(info.m_UserAgent, str_firefox) != NULL) ? 1 : 0;
        }
#endif
        engine->m_HidContext = dmHID::NewContext(new_hid_params);

        engine->m_HttpCache = 0;
#if !defined(DM_NO_HTTP_CACHE)
        int http_cache_enabled = dmConfigFile::GetInt(engine->m_Config, "network.http_cache_enabled", 1);
        if (http_cache_enabled)
        {
            char path[1024];
            dmHttpCache::NewParams cache_params;
            dmSys::Result sys_result = dmSys::GetApplicationSupportPath(DMSYS_APPLICATION_NAME, path, sizeof(path));
            if (sys_result == dmSys::RESULT_OK)
            {
                dmStrlCat(path, "/http-cache", sizeof(path));
                cache_params.m_Path = path;
                dmHttpCache::Result cache_r = dmHttpCache::Open(&cache_params, &engine->m_HttpCache);
                if (cache_r != dmHttpCache::RESULT_OK)
                {
                    dmLogWarning("Unable to open http cache (%d)", cache_r);
                }
            }
            else
            {
                dmLogWarning("Unable to locate application support path for \"%s\": (%d)", DMSYS_APPLICATION_NAME, sys_result);
            }
        }
#endif

        JobSystemCreateParams job_thread_create_param;
        job_thread_create_param.m_ThreadNamePrefix  = "DefoldJob";
        job_thread_create_param.m_ThreadCount       = 1;
        engine->m_JobThreadContext                  = JobSystemCreate(&job_thread_create_param);

        if (dmConfigFile::GetInt(engine->m_Config, "engine.datastore", 0))
        {
            engine->m_DataStore = DataStoreCreate(0);
        }
        if (engine->m_DataStore)
        {
            DataStoreEventDesc event = { DATASTORE_EVENT_GAMEOBJECT_PRE_UPDATE };
            DataStoreEventAdd(engine->m_DataStore, &event);
            event = { DATASTORE_EVENT_GAMEOBJECT_POST_UPDATE, { DATASTORE_EVENT_GAMEOBJECT_PRE_UPDATE } };
            DataStoreEventAdd(engine->m_DataStore, &event);

            // Frame-critical queries must not wait behind resource streaming jobs.
            JobSystemCreateParams datastore_jobs = { "Datastore", 2 };
            engine->m_DataStoreJobs = JobSystemCreate(&datastore_jobs);
        }

        PopulateContextRegistry(engine);

        ScopedExtensionAppParams app_params(engine);
        dmExtension::Result er = dmExtension::AppInitialize(app_params);
        if (er != dmExtension::RESULT_OK) {
            dmLogFatal("Failed to initialize extensions (%d)", er);
            return false;
        }

        int instance_index = 0;
#if !defined(DM_RELEASE)
        instance_index = dmConfigFile::GetInt(engine->m_Config, "project.instance_index", 0);
#endif
        int write_log = dmConfigFile::GetInt(engine->m_Config, "project.write_log", 0); // Deprecated
        int write_log_file = dmConfigFile::GetInt(engine->m_Config, "project.write_log_file", 0);
        // for backward compatibility if write_log_file is 0, but write_log is 1
        write_log_file = write_log_file == 0 ? write_log : write_log_file;
        // 0 - no logs, 1 - debug only, 2 - always
        if ((write_log_file == 2) || (write_log_file == 1 && dLib::IsDebugMode()))
        {
            uint32_t count = 0;
            char* log_paths[3];

            char log_file_name[32] = "log.txt";
            if (instance_index > 0)
            {
                dmSnPrintf(log_file_name, sizeof(log_file_name), "instance_%d_log.txt", instance_index);
            }

            const char* log_dir = dmConfigFile::GetString(engine->m_Config, "project.log_dir", NULL);
            char log_config_path[DMPATH_MAX_PATH];
            if (log_dir != NULL)
            {
                dmPath::Concat(log_dir, log_file_name, log_config_path, sizeof(log_config_path));
                log_paths[count] = log_config_path;
                count++;
            }

            char sys_path[DMPATH_MAX_PATH];
            char main_log_path[DMPATH_MAX_PATH];
            if (dmSys::GetLogPath(sys_path, sizeof(sys_path)) == dmSys::RESULT_OK)
            {
                dmPath::Concat(sys_path, log_file_name, main_log_path, sizeof(main_log_path));
                log_paths[count] = main_log_path;
                count++;
            }

            char application_support_path[DMPATH_MAX_PATH];
            char application_support_log_path[DMPATH_MAX_PATH];
            const char* logs_dir = dmConfigFile::GetString(engine->m_Config, "project.title_as_file_name", "defoldlogs");
            if (dmSys::GetApplicationSupportPath(logs_dir, application_support_path, sizeof(application_support_path)) == dmSys::RESULT_OK)
            {
                dmPath::Concat(application_support_path, log_file_name, application_support_log_path, sizeof(application_support_log_path));
                log_paths[count] = application_support_log_path;
                count++;
            }
            for (uint32_t i = 0; i < count; ++i)
            {
                if (dmLog::SetLogFile(log_paths[i]))
                {
                    break;
                }
            }
        }

        const char* update_order = dmConfigFile::GetString(engine->m_Config, "gameobject.update_order", 0);

        // This scope is mainly here to make sure the "Main" scope is created first
        DM_PROFILE("Init");

        char window_title[512];
        const char* project_title = dmConfigFile::GetString(engine->m_Config, "project.title", "TestTitle");
#if !defined(DM_RELEASE)
        if (instance_index)
        {
            dmSnPrintf(window_title, sizeof(window_title), "%s - %d", project_title, instance_index);
        }
#endif

        float clear_color_red = dmConfigFile::GetFloat(engine->m_Config, "render.clear_color_red", 0.0);
        float clear_color_green = dmConfigFile::GetFloat(engine->m_Config, "render.clear_color_green", 0.0);
        float clear_color_blue = dmConfigFile::GetFloat(engine->m_Config, "render.clear_color_blue", 0.0);
        float clear_color_alpha = dmConfigFile::GetFloat(engine->m_Config, "render.clear_color_alpha", 0.0);
        uint32_t clear_color = ((uint32_t)(clear_color_red * 255.0) & 0x000000ff)
                             | (((uint32_t)(clear_color_green * 255.0) & 0x000000ff) << 8)
                             | (((uint32_t)(clear_color_blue * 255.0) & 0x000000ff) << 16)
                             | (((uint32_t)(clear_color_alpha * 255.0) & 0x000000ff) << 24);
        engine->m_ClearColor = clear_color;

        // Platform
        engine->m_Width = dmConfigFile::GetInt(engine->m_Config, "display.width", 960);
        engine->m_Height = dmConfigFile::GetInt(engine->m_Config, "display.height", 640);

        WindowCreateParams window_params;
        WindowCreateParamsInitialize(&window_params);
        window_params.m_ResizeCallback          = OnWindowResize;
        window_params.m_ResizeCallbackUserData  = engine;
        window_params.m_CloseCallback           = OnWindowClose;
        window_params.m_CloseCallbackUserData   = engine;
        window_params.m_FocusCallback           = OnWindowFocus;
        window_params.m_FocusCallbackUserData   = engine;
        window_params.m_IconifyCallback         = OnWindowIconify;
        window_params.m_IconifyCallbackUserData = engine;
        window_params.m_Width                   = engine->m_Width;
        window_params.m_Height                  = engine->m_Height;
        window_params.m_DisableDepthStencil     = dmConfigFile::GetInt(engine->m_Config, "graphics.depth_stencil_enable", 1) == 0;
        window_params.m_Samples                 = dmConfigFile::GetInt(engine->m_Config, "display.samples", 0);
        window_params.m_Title                   = instance_index ? window_title : project_title;
        window_params.m_Fullscreen              = (bool) dmConfigFile::GetInt(engine->m_Config, "display.fullscreen", 0);
        window_params.m_HighDPI                 = (bool) dmConfigFile::GetInt(engine->m_Config, "display.high_dpi", 0);
        window_params.m_FocusOnShow             = (bool) dmConfigFile::GetInt(engine->m_Config, "display.focus_on_show", 1);
        window_params.m_Hidden                  = true; // Show the player after bootstrap content and display profiles are ready.
        window_params.m_StorePlacement          = true;
        window_params.m_BackgroundColor         = clear_color;
#if defined(__EMSCRIPTEN__)
        window_params.m_ContextAlphabits        = dmConfigFile::GetInt(engine->m_Config, "html5.transparent_graphics_context", 0) == 0 ? 0 : 8;
#else
        window_params.m_ContextAlphabits        = 8;
#endif

        if (IsGraphicsAdapterInstalled(WINDOW_GRAPHICS_API_OPENGL))
        {
            window_params.m_GraphicsApiVersionHint   = (uint8_t) dmConfigFile::GetInt(engine->m_Config, "graphics.opengl_version_hint", 33);
            window_params.m_OpenGLUseCoreProfileHint = (bool) dmConfigFile::GetInt(engine->m_Config, "graphics.opengl_core_profile_hint", 1);
        }

#if defined(__EMSCRIPTEN__)
        window_params.m_GraphicsApiVersionHint = (uint8_t) dmConfigFile::GetInt(engine->m_Config, "graphics.webgl_version_hint", 2);
#endif

        engine->m_Window = dmPlatform::NewWindow();

        bool setting_vsync     = dmConfigFile::GetInt(engine->m_Config, "display.vsync", true); // Deprecated
        uint32_t swap_interval = dmConfigFile::GetInt(engine->m_Config, "display.swap_interval", 1);
        if (!setting_vsync)
        {
            swap_interval = 0;
        }

        dmGraphics::ContextParams graphics_context_params;
        graphics_context_params.m_DefaultTextureMinFilter = ConvertMinTextureFilter(dmConfigFile::GetString(engine->m_Config, "graphics.default_texture_min_filter", "linear"));
        graphics_context_params.m_DefaultTextureMagFilter = ConvertMagTextureFilter(dmConfigFile::GetString(engine->m_Config, "graphics.default_texture_mag_filter", "linear"));
        graphics_context_params.m_VerifyGraphicsCalls     = verify_graphics_calls;
        graphics_context_params.m_UseValidationLayers     = use_validation_layers || dmConfigFile::GetInt(engine->m_Config, "graphics.use_validationlayers", 0) != 0;
        graphics_context_params.m_GraphicsMemorySize      = dmConfigFile::GetInt(engine->m_Config, "graphics.memory_size", 0) * 1024*1024; // MB -> bytes
        graphics_context_params.m_DisableDepthStencil     = window_params.m_DisableDepthStencil;
        graphics_context_params.m_Window                  = engine->m_Window;
        graphics_context_params.m_Width                   = engine->m_Width;
        graphics_context_params.m_Height                  = engine->m_Height;
        graphics_context_params.m_PrintDeviceInfo         = dmConfigFile::GetInt(engine->m_Config, "display.display_device_info", 0);
        graphics_context_params.m_JobContext              = engine->m_JobThreadContext;
        graphics_context_params.m_SwapInterval            = swap_interval;

        if (IsGraphicsAdapterInstalled(WINDOW_GRAPHICS_API_VULKAN))
        {
            graphics_context_params.m_GraphicsApiVersionMajorHint = dmConfigFile::GetInt(engine->m_Config, "graphics.vulkan_version_major", 1);
            graphics_context_params.m_GraphicsApiVersionMinorHint = dmConfigFile::GetInt(engine->m_Config, "graphics.vulkan_version_minor", 0);
        }

        engine->m_GraphicsContext = InitializeGraphics(engine->m_Window, window_params, graphics_context_params, allow_graphics_fallback);
        if (engine->m_GraphicsContext == 0x0)
        {
            dmLogFatal("Unable to create the graphics context.");
            return false;
        }

#if defined(DM_PLATFORM_IOS)
        dmPlatform::SetiOSHomeIndicatorMode(dmConfigFile::GetString(engine->m_Config, "ios.home_indicator_mode", "deferred"));
        // Reset the rate a previous engine instance may have requested before a reboot
        engine->m_UseHighRefreshRate = dmConfigFile::GetInt(engine->m_Config, "ios.use_high_refresh_rate", 0) != 0;
        dmPlatform::SetiOSFrameRate(engine->m_UseHighRefreshRate, 0);
#endif

        SetSwapInterval(engine, swap_interval);

        uint32_t physical_dpi = dmGraphics::GetDisplayDpi(engine->m_GraphicsContext);
        uint32_t physical_width = dmGraphics::GetWindowWidth(engine->m_GraphicsContext);
        uint32_t physical_height = dmGraphics::GetWindowHeight(engine->m_GraphicsContext);
        engine->m_WindowDrawable = physical_width != 0 && physical_height != 0;

#if defined(__MACH__) || defined(__linux__) || defined(_WIN32)
        engine->m_RunWhileIconified = dmConfigFile::GetInt(engine->m_Config, "engine.run_while_iconified", 0);
#endif

        // Establish the core context and graphics service before loading or extension setup.
        // Lua, text and debug rendering are initialized once the script context exists.
        dmRender::RenderContextParams render_params;
        render_params.m_MaxRenderTypes    = 16;
        render_params.m_MaxInstances      = (uint32_t) dmConfigFile::GetInt(engine->m_Config, "graphics.max_draw_calls", 1024);
        render_params.m_MaxRenderTargets  = 32;
        render_params.m_MaxCharacters     = (uint32_t) dmConfigFile::GetInt(engine->m_Config, "graphics.max_characters", 2048 * 4);
        render_params.m_MaxBatches        = (uint32_t) dmConfigFile::GetInt(engine->m_Config, "graphics.max_font_batches", 128);
        render_params.m_VectorFontBands   = (uint32_t) dmConfigFile::GetInt(engine->m_Config, "render.vector_font_bands", 8);
        render_params.m_CommandBufferSize = (uint32_t) dmConfigFile::GetInt(engine->m_Config, "graphics.max_render_commands", 1024);
        render_params.m_GpuDrivenInstancingEnabled = dmConfigFile::GetInt(engine->m_Config, "render.gpu_driven_instancing", 1) != 0;

#if !defined(DM_RELEASE)
        render_params.m_ShaderProgramDesc     = ::DEBUG_SPC;
        render_params.m_ShaderProgramDescSize = ::DEBUG_SPC_SIZE;
        render_params.m_MaxDebugVertexCount   = (uint32_t) dmConfigFile::GetInt(engine->m_Config, "graphics.max_debug_vertices", 10000);
#else
        render_params.m_MaxDebugVertexCount = 0;
#endif

        engine->m_RenderContext = dmRender::NewRenderContext(engine->m_GraphicsContext, render_params, dmRender::EXECUTION_MODE_INLINE, engine->m_RunWhileIconified);
        if (!engine->m_RenderContext)
        {
            return false;
        }

        engine->m_FixedUpdateFrequency = dmConfigFile::GetInt(engine->m_Config, "engine.fixed_update_frequency", 60);
        engine->m_MaxTimeStep = dmConfigFile::GetFloat(engine->m_Config, "engine.max_time_step", 1.0f / 30);
        dmGameSystem::OnWindowCreated(physical_width, physical_height);

        const uint32_t max_resources = dmConfigFile::GetInt(engine->m_Config, dmResource::MAX_RESOURCES_KEY, 1024);
        dmResource::NewFactoryParams params;
        params.m_MaxResources = max_resources;
        params.m_Flags = 0;
        params.m_HttpCache = engine->m_HttpCache;
        params.m_JobThreadContext = engine->m_JobThreadContext;

        if (dLib::IsDebugMode())
        {
            params.m_Flags = RESOURCE_FACTORY_FLAGS_RELOAD_SUPPORT;
        }

        if (dmConfigFile::GetInt(engine->m_Config, "resource.profile", 0))
        {
            params.m_Flags |= RESOURCE_FACTORY_FLAGS_PROFILE;
        }

#if !defined(DM_RELEASE)
        params.m_ArchiveIndex.m_Data = (const void*) BUILTINS_ARCI;
        params.m_ArchiveIndex.m_Size = BUILTINS_ARCI_SIZE;
        params.m_ArchiveData.m_Data = (const void*) BUILTINS_ARCD;
        params.m_ArchiveData.m_Size = BUILTINS_ARCD_SIZE;
        params.m_ArchiveManifest.m_Data = (const void*) BUILTINS_DMANIFEST;
        params.m_ArchiveManifest.m_Size = BUILTINS_DMANIFEST_SIZE;
#endif

        const char* resource_uri = dmConfigFile::GetString(engine->m_Config, "resource.uri", project_file_uri);
        dmLogInfo("Loading data from: %s", resource_uri);
        engine->m_Factory = dmResource::NewFactory(&params, resource_uri);
        if (!engine->m_Factory)
        {
            return false;
        }

        // Let loading and extensions service graphics before the other systems exist.
        dmGameSystem::ContextParams gamesys_params;
        gamesys_params.m_Factory = engine->m_Factory;
        gamesys_params.m_Register = engine->m_Register;
        gamesys_params.m_RenderContext = engine->m_RenderContext;
        // Exercise captured components inline during migration. Starting a render
        // thread is a separate choice and requires a platform executor.
#if defined(DM_THREADED_RENDERING) && DM_THREADED_RENDERING
        const dmRender::RenderFramePreparation preparation = dmRender::RENDER_FRAME_PREPARATION_CONSUMER;
#else
        const dmRender::RenderFramePreparation preparation = dmRender::RENDER_FRAME_PREPARATION_LEGACY;
#endif
        engine->m_GameSystem = dmGameSystem::NewContext(gamesys_params, preparation);
        if (!engine->m_GameSystem)
        {
            return false;
        }

        LoadDependencyJson(engine);

        dmScript::ClearLuaRefCount(); // Reset the debug counter to 0

        dmArray<dmScript::HContext>& module_script_contexts = engine->m_ModuleContext.m_ScriptContexts;

        dmScript::ContextParams script_params = {};
        script_params.m_Factory         = engine->m_Factory;
        script_params.m_ConfigFile      = engine->m_Config;
        script_params.m_GraphicsContext = engine->m_GraphicsContext;

        PopulateContextRegistry(engine);

        ScopedExtensionParams extension_params(engine);

        engine->m_ScriptContext = dmScript::NewContext(script_params);
        dmScript::Initialize(engine->m_ScriptContext);
        PopulateContextRegistry(engine);
        extension_params.SetLuaContext(engine->m_ScriptContext);
        dmExtension::Initialize(extension_params);

        {
            DM_MEMORY_SCOPE("Engine");
            module_script_contexts.SetCapacity(1);
            module_script_contexts.Push(engine->m_ScriptContext);
        }

        dmSound::InitializeParams sound_params;
        sound_params.m_OutputDevice = "default";
#if !defined(DM_HAS_THREADS)
        sound_params.m_UseThread = false;
#else
        sound_params.m_UseThread = dmConfigFile::GetInt(engine->m_Config, "sound.use_thread", 1) != 0;
#endif
        dmSound::Result soundInit = dmSound::Initialize(engine->m_Config, &sound_params);
        if (dmSound::RESULT_OK == soundInit) {
            dmLogInfo("Initialised sound device '%s'", sound_params.m_OutputDevice);
        } else {
            dmLogWarning("Failed to initialize sound system.");
        }

        int max_instance_count = dmConfigFile::GetInt(engine->m_Config, dmGameObject::COLLECTION_MAX_INSTANCES_KEY, dmGameObject::DEFAULT_MAX_COLLECTION_CAPACITY);
        dmGameObject::Result go_result = dmGameObject::SetCollectionDefaultCapacity(engine->m_Register, max_instance_count);
        if(go_result != dmGameObject::RESULT_OK)
        {
            dmLogFatal("Failed to set '%s' %d for collections (%d)", dmGameObject::COLLECTION_MAX_INSTANCES_KEY, max_instance_count, go_result);
            return false;
        }

        dmGameObject::SetInputStackDefaultCapacity(engine->m_Register, dmConfigFile::GetInt(engine->m_Config, dmGameObject::COLLECTION_MAX_INPUT_STACK_ENTRIES_KEY, dmGameObject::DEFAULT_MAX_INPUT_STACK_CAPACITY));

        render_params.m_ScriptContext = engine->m_ScriptContext;
        dmRender::InitializeRenderer(engine->m_RenderContext, render_params);
        dmRender::SetRenderContextEventListener(engine->m_RenderContext, OnRenderContextEvent, engine);
        FlushPendingWindowResize(engine);
        PopulateContextRegistry(engine);

        dmGameObject::Initialize(engine->m_Register, engine->m_ScriptContext);

        dmInput::NewContextParams input_params;
        input_params.m_HidContext = engine->m_HidContext;
        input_params.m_RepeatDelay = dmConfigFile::GetFloat(engine->m_Config, "input.repeat_delay", 0.5f);
        input_params.m_RepeatInterval = dmConfigFile::GetFloat(engine->m_Config, "input.repeat_interval", 0.2f);
        input_params.m_GamepadDeadZone = dmConfigFile::GetFloat(engine->m_Config, "input.gamepad_deadzone", 0.2f);
        engine->m_InputContext = dmInput::NewContext(input_params);
        dmInput::SetWindowSize(engine->m_InputContext, dmGraphics::GetWindowWidth(engine->m_GraphicsContext), dmGraphics::GetWindowHeight(engine->m_GraphicsContext));

        dmHID::SetGamepadConnectivityCallback(engine->m_HidContext, dmInput::GamepadConnectivityCallback, engine->m_InputContext);

        // JG: Q - Can we create the graphics context before HID and pass in the context to the Hid insteaD?
        dmHID::SetWindow(engine->m_HidContext, dmGraphics::GetWindow(engine->m_GraphicsContext));

        // Any connected devices are registered here.
        dmHID::Init(engine->m_HidContext);

        if (use_accelerometer)
        {
            dmHID::EnableAccelerometer(engine->m_HidContext); // Creates and enables the accelerometer
        }

        dmMessage::Result mr = dmMessage::NewSocket(SYSTEM_SOCKET_NAME, &engine->m_SystemSocket);
        if (mr != dmMessage::RESULT_OK)
        {
            dmLogFatal("Unable to create system socket: %s (%d)", SYSTEM_SOCKET_NAME, mr);
            return false;
        }

        // rig.max_instance_count is deprecated in favour of component specific max count values.
        if (dmConfigFile::GetInt(engine->m_Config, "rig.max_instance_count", -1) != -1)
        {
            dmLogWarning("`rig.max_instance_count` deprecated. Use component specific counters.");
        }

        const char* safe_area_mode = dmConfigFile::GetString(engine->m_Config, "gui.safe_area_mode", "none");
        engine->m_GuiSafeAreaMode = (uint8_t)dmGui::ParseSafeAreaMode(safe_area_mode);

        dmGui::NewContextParams gui_params;
        gui_params.m_ScriptContext = engine->m_ScriptContext;
        gui_params.m_HidContext = engine->m_HidContext;

        // If an extension changes window size at extensions initialization phase, engine should read that.
        physical_width = dmGraphics::GetWindowWidth(engine->m_GraphicsContext);
        physical_height = dmGraphics::GetWindowHeight(engine->m_GraphicsContext);

        gui_params.m_PhysicalWidth = physical_width;
        gui_params.m_PhysicalHeight = physical_height;
        gui_params.m_DefaultProjectWidth = engine->m_Width;
        gui_params.m_DefaultProjectHeight = engine->m_Height;
        gui_params.m_Dpi = physical_dpi;

        engine->m_GuiContext = dmGui::NewContext(&gui_params);
        PopulateContextRegistry(engine);

        UpdateGuiSafeAreaAdjust(engine, physical_width, physical_height);

        dmPhysics::NewContextParams physics_params;
        physics_params.m_Config = engine->m_Config;
        physics_params.m_WorldCount = dmConfigFile::GetInt(engine->m_Config, "physics.world_count", 4);
        const char* physics_type = dmConfigFile::GetString(engine->m_Config, "physics.type", "2D");
        physics_params.m_Gravity.setX(dmConfigFile::GetFloat(engine->m_Config, "physics.gravity_x", 0.0f));
        physics_params.m_Gravity.setY(dmConfigFile::GetFloat(engine->m_Config, "physics.gravity_y", -10.0f));
        physics_params.m_Gravity.setZ(dmConfigFile::GetFloat(engine->m_Config, "physics.gravity_z", 0.0f));
        physics_params.m_Scale = dmConfigFile::GetFloat(engine->m_Config, "physics.scale", 1.0f);
        physics_params.m_RayCastLimit2D = dmConfigFile::GetInt(engine->m_Config, "physics.ray_cast_limit_2d", 64);
        physics_params.m_RayCastLimit3D = dmConfigFile::GetInt(engine->m_Config, "physics.ray_cast_limit_3d", 128);
        physics_params.m_TriggerOverlapCapacity = dmConfigFile::GetInt(engine->m_Config, "physics.trigger_overlap_capacity", 16);
        physics_params.m_VelocityThreshold = dmConfigFile::GetFloat(engine->m_Config, "physics.velocity_threshold", 1.0f);
        if (physics_params.m_Scale < dmPhysics::MIN_SCALE || physics_params.m_Scale > dmPhysics::MAX_SCALE)
        {
            dmLogWarning("Physics scale must be in the range %.2f - %.2f and has been clamped.", dmPhysics::MIN_SCALE, dmPhysics::MAX_SCALE);
            if (physics_params.m_Scale < dmPhysics::MIN_SCALE)
                physics_params.m_Scale = dmPhysics::MIN_SCALE;
            if (physics_params.m_Scale > dmPhysics::MAX_SCALE)
                physics_params.m_Scale = dmPhysics::MAX_SCALE;
        }
        physics_params.m_ContactImpulseLimit = dmConfigFile::GetFloat(engine->m_Config, "physics.contact_impulse_limit", 0.0f);
        physics_params.m_AllowDynamicTransforms = dmConfigFile::GetInt(engine->m_Config, "physics.allow_dynamic_transforms", 1) ? 1 : 0;

        dmGameSystem::PhysicsContext* physics_context = 0;

        if (dmStrCaseCmp(physics_type, "3D") == 0)
        {
            engine->m_PhysicsContextBullet3D.m_Context = dmPhysics::NewContext3D(physics_params);
            SetupPhysicsContextParams(&engine->m_PhysicsContextBullet3D.m_BaseContext, engine->m_Config);
            physics_context = &engine->m_PhysicsContextBullet3D.m_BaseContext;
        }
        else if (dmStrCaseCmp(physics_type, "2D") == 0)
        {
            engine->m_PhysicsContextBox2D.m_Context = dmPhysics::NewContext2D(physics_params);
            SetupPhysicsContextParams(&engine->m_PhysicsContextBox2D.m_BaseContext, engine->m_Config);
            physics_context = &engine->m_PhysicsContextBox2D.m_BaseContext;
        }
        else
        {
            dmLogWarning("Unsupported physics type '%s'. Defaults to 2D", physics_type);
            engine->m_PhysicsContextBox2D.m_Context = dmPhysics::NewContext2D(physics_params);
            SetupPhysicsContextParams(&engine->m_PhysicsContextBox2D.m_BaseContext, engine->m_Config);
        }

#if !defined(DM_RELEASE)
        dmPhysics::DebugCallbacks debug_callbacks;
        debug_callbacks.m_UserData = engine->m_RenderContext;
        debug_callbacks.m_DrawLines = PhysicsDebugRender::DrawLines;
        debug_callbacks.m_DrawTriangles = PhysicsDebugRender::DrawTriangles;
        debug_callbacks.m_Alpha = dmConfigFile::GetFloat(engine->m_Config, "physics.debug_alpha", 0.9f);
        debug_callbacks.m_Scale = physics_params.m_Scale;
        debug_callbacks.m_InvScale = 1.0f / physics_params.m_Scale;
        debug_callbacks.m_DebugScale = dmConfigFile::GetFloat(engine->m_Config, "physics.debug_scale", 30.0f);

        if (engine->m_PhysicsContextBox2D.m_Context)
        {
            dmPhysics::SetDebugCallbacks2D(engine->m_PhysicsContextBox2D.m_Context, debug_callbacks);
        }
        if (engine->m_PhysicsContextBullet3D.m_Context)
        {
            dmPhysics::SetDebugCallbacks3D(engine->m_PhysicsContextBullet3D.m_Context, debug_callbacks);
        }
#endif

        dmGameObject::ComponentTypeCreateCtxImpl component_create_ctx_impl;
        dmGameObject::ComponentTypeCreateCtx component_create_ctx;
        SetupComponentCreateContext(engine, component_create_ctx, component_create_ctx_impl);

        dmResource::Result fact_result;
        dmGameSystem::ScriptLibContext script_lib_context;

        // Variables need to be declared up here due to the goto's
        bool has_host_mount = dmSys::GetEnv("DM_HOSTFS") != 0;

        engine->m_ResourceTypeContexts.Put(dmHashString64("goc"), engine->m_Register);
        engine->m_ResourceTypeContexts.Put(dmHashString64("collectionc"), engine->m_Register);
        engine->m_ResourceTypeContexts.Put(dmHashString64("luac"), &engine->m_ModuleContext);
        engine->m_ResourceTypeContexts.Put(dmHashString64("scriptc"), engine->m_ScriptContext);
        if (engine->m_GuiContext)
        {
            engine->m_ResourceTypeContexts.Put(dmHashString64("gui_scriptc"), engine->m_ScriptContext);
            engine->m_ResourceTypeContexts.Put(dmHashString64("guic"), engine->m_GuiContext);
        }
        engine->m_ResourceTypeContexts.Put(dmHashString64("fontc"), engine->m_RenderContext);
        engine->m_ResourceTypeContexts.Put(dmHashString64("lightc"), engine->m_RenderContext);
        engine->m_ResourceTypeContexts.Put(dmHashString64("tilemapc"), &engine->m_PhysicsContextBox2D);

        fact_result = dmResource::RegisterTypes(engine->m_Factory, &engine->m_ResourceTypeContexts);
        if (fact_result != dmResource::RESULT_OK)
            goto bail;

        {
            dmGameSystem::InitializeParams params;
            params.m_Config = engine->m_Config;
            params.m_ScriptContext = engine->m_ScriptContext;
            params.m_InputContext = engine->m_InputContext;
            params.m_PhysicsContext = physics_context;
            if (!dmGameSystem::Initialize(engine->m_GameSystem, params))
            {
                goto bail;
            }
        }

        // register the component extensions

        go_result = dmGameObject::CreateRegisteredComponentTypes(&component_create_ctx);
        if (go_result != dmGameObject::RESULT_OK)
            goto bail;

        if (!LoadBootstrapContent(engine, engine->m_Config))
        {
            dmLogError("Unable to load bootstrap data.");
            goto bail;
        }

#if !defined(DM_RELEASE)
        if (!LoadDebugInitScripts(engine))
        {
            return false;
        }
#endif

        dmGui::SetDisplayProfiles(engine->m_GuiContext, engine->m_DisplayProfiles);

        dmPlatform::ShowWindow(engine->m_Window);

        // clear it a couple of times, due to initialization of extensions might stall the updates
        for (int i = 0; i < 3 && IsDrawable(engine); ++i)
        {
            dmGraphics::BeginFrame(engine->m_GraphicsContext);
            // BeginFrame can discover a canvas resize before acquiring the backbuffer.
            if (IsDrawable(engine))
            {
                dmGraphics::SetViewport(engine->m_GraphicsContext, 0, 0, dmGraphics::GetWindowWidth(engine->m_GraphicsContext), dmGraphics::GetWindowHeight(engine->m_GraphicsContext));
                dmGraphics::Clear(engine->m_GraphicsContext, dmGraphics::BUFFER_TYPE_COLOR0_BIT,
                                  (float)((engine->m_ClearColor >> 0) & 0xFF),
                                  (float)((engine->m_ClearColor >> 8) & 0xFF),
                                  (float)((engine->m_ClearColor >> 16) & 0xFF),
                                  (float)((engine->m_ClearColor >> 24) & 0xFF),
                                  1.0f, 0);
            }

            dmGraphics::Flip(engine->m_GraphicsContext);
        }

        if (engine->m_RenderScriptPrototype) {
            dmRender::RenderScriptResult script_result = InitRenderScriptInstance(engine->m_RenderScriptPrototype->m_Instance);
            if (script_result != dmRender::RENDER_SCRIPT_RESULT_OK) {
                dmLogFatal("Render script could not be initialized.");
                goto bail;
            }
        }

        script_lib_context.m_Factory         = engine->m_Factory;
        script_lib_context.m_Register        = engine->m_Register;
        script_lib_context.m_HidContext      = engine->m_HidContext;
        script_lib_context.m_GraphicsContext = engine->m_GraphicsContext;
        script_lib_context.m_JobContext      = engine->m_JobThreadContext;
        script_lib_context.m_ConfigFile      = engine->m_Config;
        script_lib_context.m_Window          = engine->m_Window;

        script_lib_context.m_ScriptContext = engine->m_ScriptContext;
        script_lib_context.m_LuaState = dmScript::GetLuaState(engine->m_ScriptContext);
        if (!dmGameSystem::InitializeScriptLibs(script_lib_context))
        {
            goto bail;
        }
        dmEngine::ScriptSysEngineInitialize(script_lib_context.m_LuaState, engine);

        // setup streaming for resource types, before we load the first collection
        SetupStreamingResourceTypes(engine->m_Factory, engine->m_Config);

        fact_result = dmResource::Get(engine->m_Factory, dmConfigFile::GetString(engine->m_Config, "bootstrap.main_collection", "/logic/main.collectionc"), (void**)&engine->m_MainCollectionResource);
        if (fact_result != dmResource::RESULT_OK)
        {
            dmLogFatal("Could not load main collection '%s' (%d).", dmConfigFile::GetString(engine->m_Config, "bootstrap.main_collection", "/logic/main.collectionc"), fact_result);
            goto bail;
        }
        bootstrap_initialized = dmGameObject::Init(GetMainCollection(engine));

        engine->m_LastReloadMTime = 0;

#if defined(__NX__)
        // there's no way to check for a named mount, and it will assert
        // So we'll only enter here if it's set on this platform
        if (has_host_mount)
#endif
        {
            const char* mountstr = has_host_mount ? "host:/" : "";
            char path[512];
            dmSnPrintf(path, sizeof(path), "%sbuild/default/content/reload", mountstr);
            dmSys::StatInfo file_stat;
            if (dmSys::RESULT_OK == dmSys::Stat(path, &file_stat))
            {
                engine->m_LastReloadMTime = file_stat.m_ModifiedTime;
            }
        }

        // Tbh, I have never heard of this feature of reordering the component types being utilized.
        // I vote for removing it. /MAWE
        if (update_order)
        {
            DM_MEMORY_SCOPE("Engine");
            char* tmp = strdup(update_order);
            char* s, *last;
            s = dmStrTok(tmp, ",", &last);
            uint16_t prio = 0;
            while (s)
            {
                HResourceType type;
                fact_result = dmResource::GetTypeFromExtension(engine->m_Factory, s, &type);
                if (fact_result == dmResource::RESULT_OK)
                {
                    dmGameObject::SetUpdateOrderPrio(engine->m_Register, type, prio++);
                }
                else
                {
                    dmLogError("Unknown resource-type extension for update_order: %s", s);
                }
                s = dmStrTok(0, ",", &last);
            }
            free(tmp);
        }
        dmGameObject::SortComponentTypes(engine->m_Register);

#if defined(__ANDROID__)
        {
            const char* input_method = dmConfigFile::GetString(engine->m_Config, "android.input_method", "KeyEvent");

            bool use_hidden_inputfield = false;
            if (!strcmp(input_method, "HiddenInputField"))
            {
                use_hidden_inputfield = true;
            }
            else if (strcmp(input_method, "KeyEvent") && strcmp(input_method, "KeyEvents"))
            {
                dmLogWarning("Unknown Android input method [%s], defaulting to key events", input_method);
            }

            dmPlatform::SetAndroidInputMethod(use_hidden_inputfield);
        }
        {
            bool immersive_mode = dmConfigFile::GetInt(engine->m_Config, "android.immersive_mode", 0) != 0;
            bool display_cutout = dmConfigFile::GetInt(engine->m_Config, "android.display_cutout", 1) != 0;

            dmPlatform::SetAndroidFullscreenParameters(immersive_mode, display_cutout);
        }
#endif

        if (engine->m_EngineService)
        {
            dmEngineService::InitProfiler(engine->m_EngineService, engine->m_Factory, engine->m_Register);
        }

        {
            dmEngine::StateEvent event = { dmEngine::STATE_INITIALIZED };
            dmExtension::BroadcastEvent(engine->m_ContextRegistry, dmEngine::EVENT_STATE, &event, sizeof(event));
        }

        // Establish the elapsed-time origin and first pacing deadline only after
        // initialization has completed, so startup work cannot expire the first
        // deadline before the application loop begins.
        engine->m_PreviousFrameTime = dmTime::GetMonotonicTime();
        SetUpdateFrequency(engine, dmConfigFile::GetInt(engine->m_Config, "display.update_frequency", 0));

        engine->m_Ready = bootstrap_initialized && !engine->m_ConnectionAppMode;
        PublishEngineState(engine);
        return true;

bail:
        return false;
    }

    void SetEngineThrottle(HEngine engine, bool enable, float cooldown)
    {
        engine->m_ThrottleEnabled = enable;
        if (enable)
        {
            engine->m_ThrottleCooldownMax = cooldown;
            engine->m_ThrottleCooldown = 0;
        }
    }

    void SetUpdateEnabled(bool enabled)
    {
        g_EngineUpdateEnabled = enabled;
    }

    void SetRenderEnabled(bool enabled)
    {
        g_EngineRenderEnabled = enabled;
    }

    HWindow GetWindow(HEngine engine)
    {
        return engine->m_Window;
    }

    uint16_t GetHttpPort(HEngine engine)
    {
        if (engine->m_EngineService)
        {
            return dmEngineService::GetPort(engine->m_EngineService);
        }
        return 0;
    }

    static void Exit(HEngine engine, int32_t code)
    {
        engine->m_Alive = false;
        engine->m_RunResult.m_ExitCode = code;
        engine->m_RunResult.m_Action = dmEngine::RunResult::EXIT;
    }

    // A zero cooldown still allows one update before throttling starts.
    static bool IsFrameThrottled(HEngine engine)
    {
        return engine->m_ThrottleEnabled && engine->m_ThrottleCooldown > engine->m_ThrottleCooldownMax;
    }

    // Return true if the frame should be skipped
    static bool UpdateFrameThrottle(HEngine engine, float dt, bool has_input)
    {
        if (!g_EngineUpdateEnabled) // override from external call (e.g. HTML5)
        {
            return true;
        }

        if (!engine->m_ThrottleEnabled)
        {
            return false;
        }

        // We have new input, so reset the cooldown
        if (has_input)
        {
            engine->m_ThrottleCooldown = 0;
            return false;
        }

        bool skip = IsFrameThrottled(engine);
        engine->m_ThrottleCooldown += dt;

        return skip;
    }

    static void StepFrame(HEngine engine, float dt, bool& service_updated)
    {
        dmProfiler::SetUpdateFrequency((uint32_t)(1.0f / dt));

        if (dmGraphics::GetWindowStateParam(engine->m_GraphicsContext, WINDOW_STATE_ICONIFIED))
        {
            if (!engine->m_WasIconified)
            {
                engine->m_WasIconified = true;

                if (!engine->m_RunWhileIconified)
                {
                    dmSound::Pause(true);
                }
            }

            if (!engine->m_RunWhileIconified) {
                // NOTE: Polling the event queue is crucial on iOS for life-cycle management
                // NOTE: Also running graphics on iOS while transitioning is not permitted and will crash the application
                dmHID::Update(engine->m_HidContext);
                // A restore of a lost context is still handled, but the resource reload it queues waits until the
                // window is shown again, since it uploads to the GPU
                dmRender::UpdateContextEvents(engine->m_RenderContext);
                dmTime::Sleep(1000 * 100);
                return;
            }
        }
        else
        {
            if (engine->m_WasIconified)
            {
                engine->m_WasIconified = false;

                dmSound::Pause(false);
            }
        }

        HProfile profile = dmProfiler::BeginFrame();
        {
            DM_PROFILE("Frame");

            // Forward context events detected by the graphics adapter and drive any in-flight
            // render.reload_resources() recreation. Both must run every frame even while rendering is
            // paused (a WebGPU device is restored from here, and the reload un-pauses rendering).
            dmRender::UpdateContextEvents(engine->m_RenderContext);
            const bool was_render_paused = dmRender::IsRenderPaused(engine->m_RenderContext);
            dmRender::UpdateResourceReload(engine->m_RenderContext, dt);
            if (was_render_paused && !dmRender::IsRenderPaused(engine->m_RenderContext))
            {
                engine->m_RestoredFramePending = true;
            }

            bool do_render = g_EngineRenderEnabled && !dmRender::IsRenderPaused(engine->m_RenderContext);
            bool frame_rendered = false;
            bool frame_begun = false;

            {
                DM_PROFILE("Sim");

                bool has_input = false;
                {
                    DM_PROFILE("Hid");
                    has_input = dmHID::Update(engine->m_HidContext);
                }

                // The restored frame is drawn as soon as it can be, without waiting for input
                bool wake = engine->m_RestoredFramePending && do_render && IsDrawable(engine) &&
                            !dmGraphics::GetWindowStateParam(engine->m_GraphicsContext, WINDOW_STATE_ICONIFIED);

                // Check if we should skip this frame
                if (UpdateFrameThrottle(engine, dt, has_input || wake))
                {
                    dmProfiler::EndFrame(profile);
                    return;
                }

                if (!engine->m_RunWhileIconified) {
                    if (dmGraphics::GetWindowStateParam(engine->m_GraphicsContext, WINDOW_STATE_ICONIFIED))
                    {
                        // NOTE: This is a bit ugly but os event are polled in dmHID::Update and an iOS application
                        // might have entered background at this point and OpenGL calls are not permitted and will
                        // crash the application
                        dmProfiler::EndFrame(profile);
                        return;
                    }
                }

                if (!dmGameSystem::BeginFrame(engine->m_GameSystem))
                {
                    Exit(engine, 1);
                    ProfileFrameEnd(profile);
                    return;
                }
#if defined(DM_HAS_THREADS)
                uint64_t jobthread_max_time_us = 0;
#else
                // Dictates max time the job thread may take.
                // Note that it will always process at least one item if available
                uint64_t jobthread_max_time_us = 3 * 1000;
#endif
                JobSystemUpdate(engine->m_JobThreadContext, jobthread_max_time_us);

                {
                    DM_PROFILE("Resource");
                    dmResource::UpdateFactory(engine->m_Factory); // Process Reload event
                }

                ScopedExtensionParams extension_params(engine);
                {
                    DM_PROFILE("Extension");

                    // Script context updates
                    dmGameSystem::ScriptLibContext script_lib_context;
                    script_lib_context.m_Factory  = engine->m_Factory;
                    script_lib_context.m_Register = engine->m_Register;

                    script_lib_context.m_LuaState = dmScript::GetLuaState(engine->m_ScriptContext);
                    dmGameSystem::UpdateScriptLibs(script_lib_context);
                    dmScript::Update(engine->m_ScriptContext);
                    extension_params.SetLuaContext(engine->m_ScriptContext);
                    dmExtension::Update(extension_params, engine->m_Stats.m_TotalTime + dt, dt);
                }

                bool esc_pressed = false;
                if (engine->m_QuitOnEsc)
                {
                    dmHID::KeyboardPacket keybdata;
                    dmHID::HKeyboard keyboard = dmHID::GetKeyboard(engine->m_HidContext, 0);
                    dmHID::GetKeyboardPacket(keyboard, &keybdata);
                    esc_pressed = dmHID::GetKey(&keybdata, dmHID::KEY_ESC);
                }

                if (esc_pressed || !dmGraphics::GetWindowStateParam(engine->m_GraphicsContext, WINDOW_STATE_OPENED))
                {
                    Exit(engine, 0);
                    ProfileFrameEnd(profile);
                    return;
                }

                dmInput::Update(engine->m_InputContext);
                dmInput::WindowMetrics window_metrics = {
                    engine->m_Width,
                    engine->m_Height,
                    dmGraphics::GetWindowWidth(engine->m_GraphicsContext),
                    dmGraphics::GetWindowHeight(engine->m_GraphicsContext)
                };
                dmInput::UpdateBinding(engine->m_GameInputBinding, dt, &window_metrics);

                dmEngine::InputActionsEvent event = { engine->m_InputContext };
                dmExtension::BroadcastEvent(engine->m_ContextRegistry, dmEngine::EVENT_INPUT_ACTIONS, &event, sizeof(event));
                dmGameObject::DispatchInput(GetMainCollection(engine), engine->m_InputContext);

                bool datastore_schedule = false;
                if (engine->m_DataStore)
                {
                    DataStoreResult result = DataStoreSchedulerBegin(engine->m_DataStore, engine->m_DataStoreJobs);
                    datastore_schedule = result == DATASTORE_RESULT_OK;
                    if (datastore_schedule)
                    {
                        UpdateDataStore(engine, "engine.gameobject.pre_update");
                    }
                    else
                    {
                        dmLogError("Failed to begin datastore schedule (%d)", result);
                    }
                }

                dmGameObject::UpdateContext update_context;
                update_context.m_TimeScale = 1.0f;
                update_context.m_DT = dt;
                update_context.m_FixedUpdateFrequency = engine->m_FixedUpdateFrequency;
                update_context.m_AccumFrameTime = engine->m_AccumFrameTime;
                dmGameObject::Update(GetMainCollection(engine), &update_context);

                if (datastore_schedule)
                {
                    UpdateDataStore(engine, "engine.gameobject.post_update");
                    DataStoreSchedulerEnd(engine->m_DataStore);
                }

                dmSound::Update();

                bool window_size_valid = IsDrawable(engine);
                if (do_render && !window_size_valid && engine->m_RenderScriptPrototype)
                {
                    dmRender::HRenderScriptInstance script = engine->m_RenderScriptPrototype->m_Instance;
                    dmRender::DispatchRenderScriptInstance(script);
                    dmRender::UpdateRenderScriptTimers(script, dt);
                }

                do_render = do_render && window_size_valid;

                // Don't render while iconified
                if (!dmGraphics::GetWindowStateParam(engine->m_GraphicsContext, WINDOW_STATE_ICONIFIED) && do_render)
                {
                    frame_rendered = true;
                    if (engine->m_EngineService)
                        dmEngineService::BeginFrame(engine->m_EngineService);

                    dmGameSystem::BeginRender(engine->m_GameSystem, engine->m_Stats.m_TotalTime + dt, dt, true);

                    // Call pre render functions for extensions, if available.
                    // We do it here before we render rest of the frame
                    // if any extension wants to render on under of the game.
                    ScopedExtensionParams ext_params(engine);
                    dmExtension::PreRender(ext_params);

                    // Gamesys prepares legacy lists here, after PreRender. Extension
                    // graphics calls remain inline-only until their separate migration.
                    bool captured = dmGameSystem::Render(engine->m_GameSystem, GetMainCollection(engine));

                    // Make sure we dispatch messages to the render script
                    // since it could have some "draw_text" messages waiting.
                    if (engine->m_RenderScriptPrototype)
                    {
                        dmRender::DispatchRenderScriptInstance(engine->m_RenderScriptPrototype->m_Instance);
                    }

                    dmRender::HRenderScriptInstance script = engine->m_RenderScriptPrototype ? engine->m_RenderScriptPrototype->m_Instance : 0;
                    // Inline extensions can issue graphics calls from render-script update.
                    // Begin before recording, even on failure, to keep BeginFrame/Flip balanced.
                    // The threaded executor begins graphics on its consumer instead.
                    // Resize messages can invalidate the surface before the graphics frame begins.
                    do_render = IsDrawable(engine);
                    if (do_render)
                    {
                        dmGraphics::BeginFrame(engine->m_GraphicsContext);
                        frame_begun = true;
                        do_render = IsDrawable(engine);
                    }

                    if (do_render && captured)
                    {
                        dmGameSystem::SubmitRender(engine->m_GameSystem, script, dt, engine->m_ClearColor);
                    }
                    else if (!do_render && script)
                    {
                        dmRender::UpdateRenderScriptTimers(script, dt);
                    }
                }
                else if (engine->m_RenderScriptPrototype && dmRender::IsRenderPaused(engine->m_RenderContext))
                {
                    // Keep delivering messages while the graphics context is lost, so that they don't pile up
                    // until the restore and overflow the text buffer in its first frame. Draw messages are dropped.
                    dmRender::DispatchRenderScriptInstance(engine->m_RenderScriptPrototype->m_Instance);
                }

                if (!dmGameSystem::PostUpdate(engine->m_GameSystem, GetMainCollection(engine)))
                {
                    Exit(engine, 1);
                }

                if (do_render || frame_rendered || !window_size_valid)
                {
                    dmGameSystem::EndRender(engine->m_GameSystem);
                }

                dmMessage::Dispatch(engine->m_SystemSocket, Dispatch, engine);
            } // Sim

            DM_PROPERTY_SET_U32(rmtp_LuaRefs, dmScript::GetLuaRefCount());

            if (dLib::IsDebugMode())
            {
                // We had buffering problems with the output when running the engine inside the editor
                // Flushing stdout/stderr solves this problem.
                fflush(stdout);
                fflush(stderr);
            }

            if (engine->m_EngineService)
            {
                PublishEngineState(engine);
                dmEngineService::Update(engine->m_EngineService, profile);
                service_updated = true;
            }

            do_render = do_render && frame_begun && IsDrawable(engine);
            if (do_render)
            {
                engine->m_RestoredFramePending = false;
#if !defined(DM_RELEASE)
                dmProfiler::RenderProfiler(profile, engine->m_GraphicsContext, engine->m_RenderContext, ResFontGetHandle(engine->m_SystemFont));
#endif
                // Call post render functions for extensions, if available.
                // We do it here at the end of the frame (before swap buffers/flip)
                // in case any extension wants to render just before the Flip().
                // Don't do this while iconified
                if (!dmGraphics::GetWindowStateParam(engine->m_GraphicsContext, WINDOW_STATE_ICONIFIED))
                {
                    ScopedExtensionParams ext_params(engine);
                    dmExtension::PostRender(ext_params);
                }
            }

            if (frame_rendered)
            {
                // A resize can invalidate the surface before or after BeginFrame.
                dmGameSystem::PresentFrame(engine->m_GameSystem, frame_begun);
            }

            if (engine->m_EngineService && frame_rendered)
            {
                dmEngineService::EndFrame(engine->m_EngineService);
            }
        }
        dmProfiler::EndFrame(profile);

        ++engine->m_Stats.m_FrameCount;
        engine->m_Stats.m_TotalTime += dt;
    }

    uint32_t CalcVariableFramePacingFrequency(HEngine engine, bool can_vsync)
    {
        // Throttling skips Flip(). Pace input polling even if active frames
        // normally run uncapped with a swap interval of zero.
        bool throttled = IsFrameThrottled(engine);
        if (!throttled && (can_vsync || engine->m_SwapInterval == 0))
        {
            return 0;
        }

        uint32_t interval = dmMath::Max(1U, engine->m_SwapInterval);
        uint32_t min_frequency = throttled ? MIN_THROTTLED_POLL_FREQUENCY : 1U;
        return dmMath::Max(min_frequency, DEFAULT_TIMER_PACING_FREQUENCY / interval);
    }

    /**
     * Selects the frequency used by the engine-side frame pacer. An explicit
     * update frequency set via SetUpdateFrequency() always wins. With a
     * variable update frequency, Flip() normally provides the wait through
     * vsync. Headless engines with a variable update frequency remain unpaced so
     * they can run as fast as possible. When rendering is disabled or throttled
     * on a graphical backend, the engine uses its fallback timer policy adjusted
     * by the requested swap interval instead of relying on platform refresh-rate
     * discovery.
     * @return The timer-pacing frequency, or 0 when the engine timer is not needed
     */
    static uint32_t GetFramePacingFrequency(HEngine engine)
    {
        if (engine->m_UpdateFrequency != 0)
        {
            return engine->m_UpdateFrequency;
        }

        dmGraphics::AdapterFamily adapter_family = dmGraphics::GetInstalledAdapterFamily();
        if (adapter_family == dmGraphics::ADAPTER_FAMILY_NULL ||
            adapter_family == dmGraphics::ADAPTER_FAMILY_NONE)
        {
            return 0;
        }

        bool do_render = g_EngineRenderEnabled && !dmRender::IsRenderPaused(engine->m_RenderContext) && IsDrawable(engine);
        bool supports_vsync = dmGraphics::IsContextFeatureSupported(engine->m_GraphicsContext, dmGraphics::CONTEXT_FEATURE_VSYNC);
        // StepFrame sleeps while minimized unless simulation continues without Flip().
        bool running_iconified = engine->m_RunWhileIconified && dmGraphics::GetWindowStateParam(engine->m_GraphicsContext, WINDOW_STATE_ICONIFIED);
        return CalcVariableFramePacingFrequency(engine, do_render && supports_vsync && !running_iconified);
    }

    /**
     * Apply engine-side pacing against the next absolute frame deadline. This
     * function returns immediately if timer pacing is disabled, and only sleeps
     * when the active deadline is still in the future.
     * @return true when the engine timer owns pacing, and false otherwise
     */
    static bool PaceFrame(HEngine engine)
    {
        uint32_t pacing_frequency = GetFramePacingFrequency(engine);
        if (pacing_frequency == 0)
        {
            ResetFramePacing(engine);
            return false;
        }

        uint64_t now = dmTime::GetMonotonicTime();

        if (engine->m_NextFrameTime == 0 || engine->m_FramePacingFrequency != pacing_frequency)
        {
            engine->m_NextFrameTime = now;
            engine->m_FramePacingFrequency = pacing_frequency;
            engine->m_FrameTimeRemainder = 0;
        }

        while (now < engine->m_NextFrameTime)
        {
            dmTime::Sleep((uint32_t)(engine->m_NextFrameTime - now));
            now = dmTime::GetMonotonicTime();
        }

        engine->m_NextFrameTime = AdvanceFrameDeadline(engine->m_NextFrameTime, pacing_frequency, engine->m_FrameTimeRemainder);
        if (engine->m_NextFrameTime <= now)
        {
            // Do not run several frames back-to-back when a deadline was missed.
            engine->m_NextFrameTime = now;
            engine->m_FrameTimeRemainder = 0;
            engine->m_NextFrameTime = AdvanceFrameDeadline(engine->m_NextFrameTime, pacing_frequency, engine->m_FrameTimeRemainder);
        }
        return true;
    }

    /**
     * Calculates the simulation step for a timer-paced frame. The signed balance
     * tracks accounted elapsed time minus simulated time, not raw wall time.
     * Elapsed time is capped at max(max_time_step, fixed_dt); any excess is
     * discarded permanently. The fixed interval is allowed to exceed
     * max_time_step when the application intentionally requests a low frame cap.
     * Positive balance below one fixed step is retained. At or above that
     * threshold, catch-up adds at most max(0, max_time_step - fixed_dt).
     * Negative balance shortens the step, down to zero, and any remaining credit
     * is retained for subsequent frames. Neither correction changes the pacer's
     * deadlines or adds extra update/render passes.
     * @param frame_dt [type:float] elapsed time for the current frame in seconds
     * @param fixed_dt [type:float] requested fixed simulation step in seconds
     * @param max_time_step [type:float] hitch limit in seconds; an intentional longer fixed interval takes precedence
     * @param frame_time_balance [type:float&] accounted-elapsed-minus-simulated time balance to update
     * @return step_dt [type:float] simulation step for the current frame
     */
    float CalcPacedTimeStep(float frame_dt, float fixed_dt, float max_time_step, float& frame_time_balance)
    {
        float step_dt = fixed_dt;

        frame_dt = dmMath::Min(frame_dt, dmMath::Max(max_time_step, fixed_dt));

        // Keep a signed balance so a short frame can offset a previous catch-up
        // correction instead of allowing that elapsed time to be counted twice.
        frame_time_balance += frame_dt - fixed_dt;
        if (frame_time_balance >= fixed_dt)
        {
            float max_correction = dmMath::Max(0.0f, max_time_step - fixed_dt);
            float correction = dmMath::Min(frame_time_balance, max_correction);
            step_dt += correction;
            frame_time_balance -= correction;
        }
        else if (frame_time_balance < 0.0f)
        {
            // A clamped slow frame can be followed by a short interval while the
            // pacer returns to its deadline. Do not advance a full fixed step
            // when that would simulate more time than we have accounted for.
            // Repay credit here; retaining it indefinitely would freeze variable
            // updates when the application later disables the frame cap.
            float correction = dmMath::Min(-frame_time_balance, step_dt);
            step_dt -= correction;
            frame_time_balance += correction;
        }

        return step_dt;
    }

    float CalcCallbackTimeStep(float frame_dt, float fixed_dt, float max_time_step, uint32_t max_frame_intervals, float& accum_frame_time, uint32_t& num_steps)
    {
        // Never allow for large hitches. As with timer pacing, a requested
        // interval longer than max_time_step is intentional, e.g. a display
        // link running at a low update frequency.
        frame_dt = dmMath::Min(frame_dt, dmMath::Max(max_time_step, max_frame_intervals * fixed_dt));

        // We don't allow having a higher framerate than the platform callback
        // rate since update and render are currently coupled together and
        // Flip() would otherwise be called more than once per callback.
        // E.g. if fixed_dt == 1/120 and frame_dt == 1/60.
        if (fixed_dt < frame_dt)
        {
            fixed_dt = frame_dt;
        }

        // Platform-owned loops may call Step more frequently than the requested
        // fixed update rate. Accumulate their elapsed time so early callbacks run
        // no update, while retaining any fractional time for the next callback.
        accum_frame_time += frame_dt;

        float num_steps_f = accum_frame_time / fixed_dt;

        num_steps = (uint32_t)num_steps_f;

        accum_frame_time = accum_frame_time - num_steps * fixed_dt;
        return fixed_dt;
    }

    static void CalcTimeStep(HEngine engine, bool frame_was_paced, float& step_dt, uint32_t& num_steps)
    {
        uint64_t time = dmTime::GetMonotonicTime();
        uint64_t frame_time = time - engine->m_PreviousFrameTime; // The actual time between two engine frames
        engine->m_PreviousFrameTime = time;

        float frame_dt = (float)(frame_time / 1000000.0);

        // Variable frame rate
        if (engine->m_UpdateFrequency == 0)
        {
            // Never allow for large hitches.
            frame_dt = dmMath::Min(frame_dt, engine->m_MaxTimeStep);

            // A frequency change may leave time that was not simulated by the
            // previous pacing mode. Apply as much as the maximum time step
            // permits and retain the rest for later frames.
            engine->m_PacedFrameTimeDebt += engine->m_AccumFrameTime + frame_dt;
            engine->m_AccumFrameTime = 0.0f;

            step_dt = dmMath::Clamp(engine->m_PacedFrameTimeDebt, 0.0f, engine->m_MaxTimeStep);
            engine->m_PacedFrameTimeDebt -= step_dt;
            // Variable-rate Step() performs one engine pass even when the
            // monotonic clock has not advanced since the previous call.
            num_steps = 1;
            return;
        }

        // Fixed frame rate
        float fixed_dt = 1.0f / (float)engine->m_UpdateFrequency;

        if (frame_was_paced)
        {
            // The timer controls cadence independently of the simulation step.
            // Prefer a fixed step, shortening it to repay credit or enlarging it
            // to catch up with accounted elapsed time. Hitch-clamped time is
            // discarded, so accumulated dt need not match raw wall-clock time.
            // Update and render remain coupled and run once per engine frame.
            step_dt = CalcPacedTimeStep(frame_dt, fixed_dt, engine->m_MaxTimeStep, engine->m_PacedFrameTimeDebt);
            num_steps = 1;

            engine->m_AccumFrameTime = 0.0f;
        }
        else
        {
            // Only set on iOS. A display link can only fire at rates the display
            // supports, and iOS approximates other rates by alternating
            // neighbouring intervals, e.g. 33.3 and 50 ms for 24 Hz. Allow two
            // requested intervals so that rounding is not discarded as a hitch.
            uint32_t max_frame_intervals = engine->m_UseHighRefreshRate ? 2 : 1;
            step_dt = CalcCallbackTimeStep(frame_dt, fixed_dt, engine->m_MaxTimeStep, max_frame_intervals, engine->m_AccumFrameTime, num_steps);
        }
    }

    void Step(HEngine engine)
    {
        engine->m_Alive = true;
        engine->m_RunResult.m_ExitCode = 0;
        engine->m_RunResult.m_Action = dmEngine::RunResult::NONE;

        float step_dt;      // The dt for each step (the game frame)
        uint32_t num_steps; // Number of times to loop over the StepFrame function

        // Pace before calculating dt so the wait is included in frame_time.
        // This remains effective even when StepFrame skips rendering and Flip().
        bool frame_was_paced = false;
        // Choose at the frame boundary whether PaceFrame's timer or Flip's
        // presentation vsync will wait for the next frame. Runtime setting changes
        // made during StepFrame only update the requested state, so the current
        // frame keeps the pacing request selected at its start. This avoids
        // enabling presentation vsync halfway through a timer-paced frame;
        // actual presentation waits still depend on the backend and driver.
        // Platform-owned loops still apply their requested swap interval here even
        // though they do not use the engine-side timer.
        ApplyEffectiveSwapInterval(engine);
        if (dmEngine::UseEngineFramePacing())
        {
            frame_was_paced = PaceFrame(engine);
        }
        CalcTimeStep(engine, frame_was_paced, step_dt, num_steps);

        StepFrames(engine, step_dt, num_steps);
    }

    void StepFrames(HEngine engine, float step_dt, uint32_t num_steps)
    {
        bool service_updated = false;
        for (uint32_t i = 0; i < num_steps; ++i)
        {
            DM_PROFILE("Step");
            // We currently cannot separate the update from the render,
            // since some of the update is done in the render updates (e.g. sprite transforms)
            StepFrame(engine, step_dt, service_updated);

            if (!engine->m_Alive)
            {
                break;
            }
        }

        // Progress graphics requests and game callbacks even when no frame was rendered.
        dmRender::UpdateGraphicsService(engine->m_RenderContext);

        // Throttling, iconification and callback pacing can skip every simulation
        // step. Keep the owning-thread service responsive without rendering or a profile.
        if (!service_updated && engine->m_EngineService && engine->m_Alive &&
            engine->m_RunResult.m_Action == dmEngine::RunResult::NONE)
        {
            PublishEngineState(engine);
            dmEngineService::Update(engine->m_EngineService, 0);
        }
    }

    static int IsRunning(void* context)
    {
        HEngine engine = (HEngine)context;
        return engine->m_Alive;
    }

    static void Reboot(HEngine engine, dmSystemDDF::Reboot* reboot)
    {
        DM_MEMORY_SCOPE("Engine");
        engine->m_RunResult.Free();
        memset(engine->m_RunResult.m_Argv, 0, sizeof(engine->m_RunResult.m_Argv));

        int argc = 0;
        engine->m_RunResult.m_Argv[argc++] = strdup("dmengine");

        // This value should match the count in dmSystemDDF::Reboot
        const int ARG_COUNT = 8;
        const char* args[ARG_COUNT] =
        {
            reboot->m_Arg1,
            reboot->m_Arg2,
            reboot->m_Arg3,
            reboot->m_Arg4,
            reboot->m_Arg5,
            reboot->m_Arg6,
            reboot->m_Arg7,
            reboot->m_Arg8,
        };

        for (int i = 0; i < ARG_COUNT; ++i)
        {
            const char* arg = args[i];
            if (arg == 0 || arg[0] == '\0')
            {
                break;
            }

            // NOTE: +1 here, see above
            engine->m_RunResult.m_Argv[i + 1] = strdup(arg);
            argc++;
        }

        engine->m_RunResult.m_Argc = argc;

        engine->m_Alive = false;
        engine->m_RunResult.m_Action = dmEngine::RunResult::REBOOT;
    }

    static void Dispatch(dmMessage::Message* message, void* user_ptr)
    {
        Engine* self = (Engine*) user_ptr;

        if (message->m_Descriptor != 0)
        {
            dmDDF::Descriptor* descriptor = (dmDDF::Descriptor*)message->m_Descriptor;

            dmDDF::ResolvePointers(descriptor, message->m_Data);

            if (descriptor == dmSystemDDF::Exit::m_DDFDescriptor)
            {
                dmSystemDDF::Exit* ddf = (dmSystemDDF::Exit*) message->m_Data;
                dmEngine::Exit(self, ddf->m_Code);
            }
            else if (descriptor == dmSystemDDF::Reboot::m_DDFDescriptor)
            {
                dmSystemDDF::Reboot* reboot = (dmSystemDDF::Reboot*) message->m_Data;
                dmEngine::Reboot(self, reboot);
            }
            else if (descriptor == dmSystemDDF::ToggleProfile::m_DDFDescriptor) // "toogle_profile"
            {
                dmProfiler::ToggleProfiler();
            }
            else if (descriptor == dmSystemDDF::TogglePhysicsDebug::m_DDFDescriptor) // "toggle_physics"
            {
                if(dLib::IsDebugMode())
                {
                    self->m_PhysicsContextBox2D.m_BaseContext.m_Debug = !self->m_PhysicsContextBox2D.m_BaseContext.m_Debug;
                    self->m_PhysicsContextBullet3D.m_BaseContext.m_Debug = !self->m_PhysicsContextBullet3D.m_BaseContext.m_Debug;
                }
            }
            else if (descriptor == dmSystemDDF::SetUpdateFrequency::m_DDFDescriptor) // "set_update_frequency"
            {
                dmSystemDDF::SetUpdateFrequency* m = (dmSystemDDF::SetUpdateFrequency*) message->m_Data;
                SetUpdateFrequency(self, m->m_Frequency);
            }
            else if (descriptor == dmEngineDDF::HideApp::m_DDFDescriptor) // "hide_app"
            {
                dmGraphics::IconifyWindow(self->m_GraphicsContext);
            }
            else if (descriptor == dmSystemDDF::SetVsync::m_DDFDescriptor) // "set_vsync"
            {
                dmSystemDDF::SetVsync* m = (dmSystemDDF::SetVsync*) message->m_Data;
                SetSwapInterval(self, m->m_SwapInterval);
            }
            else if (descriptor == dmEngineDDF::RunScript::m_DDFDescriptor) // "run_script"
            {
                dmEngineDDF::RunScript* run_script = (dmEngineDDF::RunScript*) message->m_Data;

                dmResource::HFactory factory = self->m_Factory;
                dmGameObject::LuaLoad(factory, self->m_ScriptContext, &run_script->m_Module);
            }
            else if (descriptor == dmSystemDDF::ResumeRendering::m_DDFDescriptor)
            {
                dmRender::SetRenderPause(self->m_RenderContext, 0u);
            }
            else
            {
                const dmMessage::URL* sender = &message->m_Sender;
                const char* socket_name = dmMessage::GetSocketName(sender->m_Socket);
                const char* path_name = dmHashReverseSafe64(sender->m_Path);
                const char* fragment_name = dmHashReverseSafe64(sender->m_Fragment);
                dmLogError("Unknown system message '%s' sent to socket '%s' from %s:%s#%s.",
                           descriptor->m_Name, SYSTEM_SOCKET_NAME, socket_name, path_name, fragment_name);
            }
        }
        else
        {
            const dmMessage::URL* sender = &message->m_Sender;
            const char* socket_name = dmMessage::GetSocketName(sender->m_Socket);
            const char* path_name = dmHashReverseSafe64(sender->m_Path);
            const char* fragment_name = dmHashReverseSafe64(sender->m_Fragment);

            dmLogError("Only system messages can be sent to the '%s' socket. Message sent from: %s:%s#%s",
                       SYSTEM_SOCKET_NAME, socket_name, path_name, fragment_name);
        }
    }

    bool LoadBootstrapContent(HEngine engine, dmConfigFile::HConfig config)
    {
        dmResource::Result fact_error;
#if !defined(DM_RELEASE)
        const char* system_font_map = "/builtins/fonts/debug/always_on_top.fontc";
        fact_error = dmResource::Get(engine->m_Factory, system_font_map, (void**) &engine->m_SystemFont);
        if (fact_error != dmResource::RESULT_OK)
        {
            dmLogFatal("Could not load system font map '%s'.", system_font_map);
            return false;
        }
        dmRender::SetSystemFontMap(engine->m_RenderContext, ResFontGetHandle(engine->m_SystemFont));
#endif
        // The system font is currently the only resource we need from the connection app
        // After this point, the rest of the resources should be loaded the ordinary way
        if (!engine->m_ConnectionAppMode)
        {
            // Keep the builtins archive mounted by default: resources loaded from it (e.g. the
            // system font materials/shaders) must stay re-readable by hash so they can be recreated
            // after a lost graphics context (render.reload_resources). Set to 1 to reclaim the memory
            // if context loss recovery of builtin resources is not a concern.
            int unload = dmConfigFile::GetInt(engine->m_Config, "dmengine.unload_builtins", 0);
            if (unload)
            {
                dmResource::ReleaseBuiltinsArchive(engine->m_Factory);
            }
        }

        const char* gamepads = dmConfigFile::GetString(config, "input.gamepads", 0);
        if (gamepads && gamepads[0] != '\0')
        {
            dmInputDDF::GamepadMapsRuntime* gamepad_maps_ddf;
            fact_error = dmResource::Get(engine->m_Factory, gamepads, (void**)&gamepad_maps_ddf);
            if (fact_error != dmResource::RESULT_OK)
            {
                dmLogFatal("Could not load gamepads '%s' (%d).", gamepads, fact_error);
                return false;
            }
            dmInput::RegisterGamepads(engine->m_InputContext, gamepad_maps_ddf);
            dmResource::Release(engine->m_Factory, gamepad_maps_ddf);
        }

        const char* game_input_binding = dmConfigFile::GetString(config, "input.game_binding", "/input/game.input_bindingc");
        fact_error = dmResource::Get(engine->m_Factory, game_input_binding, (void**)&engine->m_GameInputBinding);
        if (fact_error != dmResource::RESULT_OK)
        {
            dmLogFatal("Could not load input binding '%s' (%d).", game_input_binding, fact_error);
            return false;
        }

        const char* render_path = dmConfigFile::GetString(config, "bootstrap.render", "/builtins/render/default.renderc");
        fact_error = dmResource::Get(engine->m_Factory, render_path, (void**)&engine->m_RenderScriptPrototype);
        if (fact_error != dmResource::RESULT_OK)
        {
            dmLogFatal("Could not load render '%s' (%d).", render_path, fact_error);
            return false;
        }

        const char* display_profiles_path = dmConfigFile::GetString(config, "display.display_profiles", "/builtins/render/default.display_profilesc");
        fact_error = dmResource::Get(engine->m_Factory, display_profiles_path, (void**)&engine->m_DisplayProfiles);
        if (fact_error != dmResource::RESULT_OK)
        {
            dmLogFatal("Could not load display profiles '%s' (%d).", display_profiles_path, fact_error);
            return false;
        }

        return true;
    }

    void UnloadBootstrapContent(HEngine engine)
    {
        if (engine->m_RenderScriptPrototype)
            dmResource::Release(engine->m_Factory, engine->m_RenderScriptPrototype);
        if (engine->m_SystemFont)
            dmResource::Release(engine->m_Factory, engine->m_SystemFont);
        if (engine->m_GameInputBinding)
            dmResource::Release(engine->m_Factory, engine->m_GameInputBinding);
        if (engine->m_DisplayProfiles)
            dmResource::Release(engine->m_Factory, engine->m_DisplayProfiles);
    }

    uint32_t GetFrameCount(HEngine engine)
    {
        return engine->m_Stats.m_FrameCount;
    }

    void GetStats(HEngine engine, Stats& stats)
    {
        stats = engine->m_Stats;
    }
}

extern "C" HWindow EngineGetWindow(HEngine engine)
{
    return dmEngine::GetWindow(engine);
}

void dmEngineInitialize()
{
#if defined(_WIN32)
    dmLog::CloseConsoleWindow();
#endif

#if DM_RELEASE
    dLib::SetDebugMode(false);
#endif

    ProfileInitialize();

#if defined(__EMSCRIPTEN__)
    dmEngineSetUpdateEnabled(1);
    dmEngineSetRenderEnabled(1);
#endif

    if (!dmEngine::PlatformInitialize())
    {
        dmLogError("Failed to initialize engine for target platform.");
        return;
    }

    dmThread::SetThreadName(dmThread::GetCurrentThread(), "engine_main");

    dmHashEnableReverseHash(dLib::IsDebugMode());

    dmCrash::Init(dmEngineVersion::VERSION, dmEngineVersion::VERSION_SHA1);
    dmDDF::RegisterAllTypes();
    dmSocket::Initialize();
    dmSSLSocket::Initialize();
    dmLog::LogParams params;
    dmLog::LogInitialize(&params);

    if (dLib::FeaturesSupported(DM_FEATURE_BIT_SOCKET_SERVER_TCP | DM_FEATURE_BIT_SOCKET_SERVER_UDP))
    {
        uint16_t engine_port = dmEngineService::GetServicePort(8001);
        dmEngine::g_EngineService = dmEngineService::New(engine_port);
    }
}

void dmEngineFinalize()
{
    if (dmEngine::g_EngineService)
    {
        dmEngineService::Delete(dmEngine::g_EngineService);
    }
    dmGraphics::Finalize();
    dmLog::LogFinalize();
    dmSSLSocket::Finalize();
    dmSocket::Finalize();

    dmEngine::PlatformFinalize();

    ProfileFinalize();
}

const char* ParseArgOneOperand(const char* arg_str, int argc, char *argv[])
{
    for (int i = 0; i < argc; ++i)
    {
        const char* arg = argv[i];
        if (strncmp(arg_str, arg, sizeof(arg_str)-1) == 0)
        {
            const char* res = strchr(arg, '=');
            if (res)
            {
                return res + 1;
            }
        }
    }

    return 0;
}


dmEngine::HEngine dmEngineCreate(int argc, char *argv[])
{
    const char* arg_adapter_name = ParseArgOneOperand("--graphics-adapter", argc, argv);

    dmGraphics::Result result;
    if (arg_adapter_name)
    {
        result = dmGraphics::InstallAdapter(dmGraphics::GetAdapterFamily(arg_adapter_name));
    }
    else
    {
        result = dmGraphics::InstallAdapter();
    }

    if (result != dmGraphics::RESULT_OK)
    {
        dmLogError("Failed to install graphics adapter '%s': %s", arg_adapter_name ? arg_adapter_name : "automatic",
                   result == dmGraphics::RESULT_ADAPTER_UNSUPPORTED ? "RESULT_ADAPTER_UNSUPPORTED" : "RESULT_ADAPTER_UNAVAILABLE");
        return 0;
    }

    dmEngine::HEngine engine = dmEngine::New(dmEngine::g_EngineService);
    bool initialized = dmEngine::Init(engine, argc, argv, arg_adapter_name == 0);

    if (!initialized)
    {
        // Leave cleaning up of engine service to the finalize call
        dmEngine::Delete(engine);
        return 0;
    }

    return engine;
}

void dmEngineDestroy(dmEngine::HEngine engine)
{
    engine->m_RunResult.Free();
    dmEngine::Delete(engine);
}

static dmEngine::UpdateResult GetAppResultFromAction(int action)
{
    switch(action) {
    case dmEngine::RunResult::REBOOT:   return dmEngine::RESULT_REBOOT;
    case dmEngine::RunResult::EXIT:     return dmEngine::RESULT_EXIT;
    default:                            return dmEngine::RESULT_OK;
    }
}

dmEngine::UpdateResult dmEngineUpdate(dmEngine::HEngine engine)
{
    if (dmEngine::IsRunning(engine))
    {
        dmEngine::Step(engine);
    }
    else {
        if (engine->m_RunResult.m_Action == dmEngine::RunResult::NONE)
            return dmEngine::RESULT_EXIT;
    }

    return GetAppResultFromAction(engine->m_RunResult.m_Action);
}

void dmEngineGetResult(dmEngine::HEngine engine, int* run_action, int* exit_code, int* argc, char*** argv)
{
    if (run_action)
        *run_action = (int)GetAppResultFromAction(engine->m_RunResult.m_Action);
    if (exit_code)
        *exit_code = engine->m_RunResult.m_ExitCode;

    int _argc = engine->m_RunResult.m_Argc;
    if (argc)
        *argc = _argc;

    if (argv)
    {
        *argv = (char**)malloc(sizeof(char*) * _argc);

        for (int i = 0; i < _argc; ++i)
        {
            (*argv)[i] = strdup(engine->m_RunResult.m_Argv[i]);
        }
    }
}
