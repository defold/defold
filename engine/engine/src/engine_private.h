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

#ifndef DM_ENGINE_PRIVATE_H
#define DM_ENGINE_PRIVATE_H

#include <stdint.h>

#include <dmsdk/datastore/datastore.h>
#include <dmsdk/dlib/configfile.h>
#include <dmsdk/gameobject/res_collection.h>
#include <dlib/hashtable.h>
#include <dlib/jobsystem.h>
#include <dlib/message.h>
#include <dlib/context_registry.h>
#include <dlib/http/http_cache.h>

#include <resource/resource.h>

#include <graphics/graphics.h>
#include <platform/window.hpp>
#include <render/render.h>

#include <hid/hid.h>
#include <input/input.h>

#include <gameobject/gameobject.h>

#include <gui/gui.h>

#include <gamesys/gamesys.h>

#include "engine.h"
#include "engine_service.h"
#include "engine.h"
#include <engine/engine_ddf.h>

namespace dmGameSystem
{
    struct FontResource;
}

namespace dmEngine
{
    const uint32_t MAX_RUN_RESULT_ARGS = 32;
    struct RunResult
    {
        RunResult()
        {
            memset(this, 0, sizeof(*this));
        }

        //`RunResult::EXIT` value (as `run_action` in `AppDelegate.m` `ShutdownEngine()`)
        // compares with dmPlatform::APP_RUN_EXIT, that's why `RunResult` should have the same values as `dmPlatform::AppRunAction`
        enum Action
        {
            NONE,
            EXIT = -1,
            REBOOT = 1,
        };

        void Free()
        {
            for (uint32_t i = 0; i < MAX_RUN_RESULT_ARGS; ++i)
            {
                if (m_Argv[i])
                {
                    free(m_Argv[i]);
                }
            }
        }

        int     m_Argc;
        char*   m_Argv[MAX_RUN_RESULT_ARGS];
        int32_t m_ExitCode;
        Action  m_Action;
    };

    struct Stats
    {
        Stats();

        uint32_t m_FrameCount;
        float    m_TotalTime;   // Total running time of the game
    };

}

struct Engine
{
    Engine(dmEngineService::HEngineService engine_service);
    dmEngineService::HEngineService             m_EngineService;
    dmConfigFile::HConfig                       m_Config;
    HWindow                                     m_Window;

    dmEngine::RunResult                         m_RunResult;
    bool                                        m_Alive;

    dmGameObject::HRegister                     m_Register;
    dmGameObject::CollectionResource*           m_MainCollectionResource;
    dmHashTable64<void*>                        m_ResourceTypeContexts;

    uint32_t                                    m_LastReloadMTime;

    float                                       m_MouseSensitivity;

    HJobContext                                 m_JobThreadContext;
    HDataStoreContext                           m_DataStore;
    HJobContext                                 m_DataStoreJobs;
    dmGraphics::HContext                        m_GraphicsContext;
    dmRender::HRenderContext                    m_RenderContext;
    dmGameSystem::HContext                      m_GameSystem;
    dmGameSystem::PhysicsContextBox2D           m_PhysicsContextBox2D;
    dmGameSystem::PhysicsContextBullet3D        m_PhysicsContextBullet3D;
    dmScript::HContext                          m_ScriptContext;
    dmResource::HFactory                        m_Factory;
    dmGui::HContext                             m_GuiContext;
    dmMessage::HSocket                          m_SystemSocket;
    dmGameObject::ModuleContext                 m_ModuleContext;

    dmGameSystem::FontResource*                 m_SystemFont;
    dmHID::HContext                             m_HidContext;
    dmInput::HContext                           m_InputContext;
    dmInput::HBinding                           m_GameInputBinding;
    dmRender::HDisplayProfiles                  m_DisplayProfiles;
    dmHttpCache::HCache                         m_HttpCache;
    HContextRegistry                            m_ContextRegistry;

    dmGameSystem::RenderScriptPrototype*        m_RenderScriptPrototype;

    dmEngine::Stats                             m_Stats;

    bool                                        m_WasIconified;
    bool                                        m_QuitOnEsc;
    bool                                        m_ConnectionAppMode;        //!< If the app was started on a device, listening for connections
    bool                                        m_Ready;                    //!< Engine and bootstrap initialization succeeded for a real project
    bool                                        m_RunWhileIconified;
    bool                                        m_UseHighRefreshRate;       // iOS: allow display link rates above 60 Hz
    uint32_t                                    m_SwapInterval;             // Swap interval requested by the application
    uint32_t                                    m_EffectiveSwapInterval;    // Swap interval currently applied to the graphics context
    uint64_t                                    m_PreviousFrameTime;        // Used to calculate dt
    uint64_t                                    m_NextFrameTime;            // Next engine-frame pacing deadline
    uint32_t                                    m_FramePacingFrequency;     // Frequency used to calculate m_NextFrameTime
    uint32_t                                    m_FrameTimeRemainder;       // Fractional microsecond remainder carried between deadlines
    float                                       m_PacedFrameTimeDebt;       // Signed accounted-elapsed-versus-simulated time balance, preserved across pacing modes
    float                                       m_AccumFrameTime;           // Remainder when frame pacing is controlled by the platform
    uint32_t                                    m_UpdateFrequency;
    uint32_t                                    m_FixedUpdateFrequency;
    uint32_t                                    m_Width;
    uint32_t                                    m_Height;
    uint32_t                                    m_ClearColor;
    uint32_t                                    m_PendingWindowResizeWidth;
    uint32_t                                    m_PendingWindowResizeHeight;
    bool                                        m_HasPendingWindowResize;
    bool                                        m_WindowDrawable;
    float                                       m_MaxTimeStep;

    float                                       m_ThrottleCooldownMax;
    float                                       m_ThrottleCooldown;
    bool                                        m_ThrottleEnabled;
    bool                                        m_RestoredFramePending; // The graphics resources were reloaded, but nothing was drawn since

    void*                                       m_DependenciesJsonResource;
    uint32_t                                    m_DependenciesJsonSize;
    uint8_t                                     m_GuiSafeAreaMode;
};

namespace dmEngine
{


    HEngine New(dmEngineService::HEngineService engine_service);
    void Delete(HEngine engine);
    bool GetProjectFile(int argc, char *argv[], char* resources_path, char* project_file, uint32_t project_file_size);
    bool Init(HEngine engine, int argc, char *argv[], bool allow_graphics_fallback);
    // Returns false only when streaming is enabled and no supported sound formats are registered.
    bool SetupStreamingResourceTypes(dmResource::HFactory factory, dmConfigFile::HConfig config);
    void OnWindowResize(void* user_data, uint32_t width, uint32_t height);
    void FlushPendingWindowResize(HEngine engine);
    void Step(HEngine engine);

    // Check whether an adapter is registered, regardless of runtime support or current selection.
    bool IsGraphicsAdapterInstalled(WindowsGraphicsApi graphics_api);

    // Open the window and create its context using the installed adapter. Automatic
    // selection retries the remaining registered adapters in priority order.
    // Window params carry the OpenGL hints, and context params carry the Vulkan hints.
    dmGraphics::HContext InitializeGraphics(HWindow window, const WindowCreateParams& window_params,
                                            const dmGraphics::ContextParams& context_params, bool allow_fallback);

    void ReloadResources(HEngine engine, const char* extension);
    bool LoadBootstrapContent(HEngine engine, HConfigFile config);
    void UnloadBootstrapContent(HEngine engine);

    /** Enables automatic disabling of update+render. Wakes up on input, for a period of time
     * @name SetEngineThrottle
     * @param engine [type: HEngine]
     * @param enabled [type: bool] true to skip updates, false to reenable updates (default = false)
     * @param cooldown [type: float] cooldown in seconds. 0 = single frame update+render
     */
    void SetEngineThrottle(HEngine engine, bool enabled, float cooldown);

    /** Enables or disables the "update" part of the engine loop (Lua, scripting etc).
     * @note If disabled, it will also skip rendering, as there is nothing new to render.
     * @name SetUpdateEnabled
     * @param enabled [type: bool] true to skip updates, false to reenable updates (default = true)
     */
    void SetUpdateEnabled(bool enabled);

    /** Enables or disables the "render" part of the engine loop
     * @name SetRenderEnabled
     * @param enabled [type: bool] true to skip rendering, false to reenable rendering (default = true)
     */
    void SetRenderEnabled(bool enabled);

    // Creates and initializes the engine. Returns the engine instance
    typedef HEngine (*EngineCreate)(int argc, char** argv);
    // Destroys the engine instance after finalizing each system
    typedef void (*EngineDestroy)(HEngine engine);
    // Steps the engine 1 tick
    typedef dmEngine::UpdateResult (*EngineUpdate)(HEngine engine);
    // Called before the destroy function
    typedef void (*EngineGetResult)(HEngine engine, int* run_action, int* exit_code, int* argc, char*** argv);

    struct RunLoopParams
    {
        int     m_Argc;
        char**  m_Argv;

        void*   m_AppCtx;
        void    (*m_AppCreate)(void* ctx);
        void    (*m_AppDestroy)(void* ctx);

        EngineCreate        m_EngineCreate;
        EngineDestroy       m_EngineDestroy;
        EngineUpdate        m_EngineUpdate;
        EngineGetResult     m_EngineGetResult;
    };

    /**
     * Check whether Step() may use the engine-side frame pacer. Platform-owned
     * callback loops perform their scheduling externally.
     * @return true if Step() may apply engine-side frame pacing
     */
    bool UseEngineFramePacing();

    // Applies a requested update frequency. Exposed for deterministic unit testing
    // without advancing the frame pacer or depending on wall-clock deadlines.
    void SetUpdateFrequency(HEngine engine, int32_t frequency);

    // Selects the fallback timer rate for variable-rate graphical engines.
    // Returns zero when presentation paces the frame or the loop is uncapped.
    uint32_t CalcVariableFramePacingFrequency(HEngine engine, bool can_vsync);

    // Advances a deadline by one rational frame period without accumulating
    // integer microsecond rounding error. Exposed here for unit testing.
    uint64_t AdvanceFrameDeadline(uint64_t deadline, uint32_t frequency, uint32_t& remainder);

    // Calculates a timer-paced simulation step. The balance tracks elapsed time
    // capped at max(max_time_step, fixed_dt), minus simulated time; excess hitch
    // time is discarded. Positive balance below fixed_dt is retained. Catch-up
    // adds at most max(0, max_time_step - fixed_dt); negative balance shortens the
    // step without allowing negative dt. Exposed for deterministic unit testing.
    float CalcPacedTimeStep(float frame_dt, float fixed_dt, float max_time_step, float& frame_time_balance);

    // Calculates the simulation step for a platform-paced callback. Elapsed time
    // is capped at max(max_time_step, max_frame_intervals * fixed_dt) and
    // accumulated; callbacks that arrive faster than fixed_dt run no step until
    // a full step has accumulated. Exposed for deterministic unit testing.
    float CalcCallbackTimeStep(float frame_dt, float fixed_dt, float max_time_step, uint32_t max_frame_intervals, float& accum_frame_time, uint32_t& num_steps);

    // Executes the scheduled steps and polls the service even when none run.
    // Kept separate from clock-based pacing for deterministic unit testing.
    void StepFrames(HEngine engine, float step_dt, uint32_t num_steps);

    /**
     *
     */
    int RunLoop(const RunLoopParams* params);

    // For unit testing
    void GetStats(HEngine engine, Stats& stats);

    bool PlatformInitialize();
    void PlatformFinalize();
}

#endif // DM_ENGINE_PRIVATE_H
