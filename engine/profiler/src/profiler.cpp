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

#include "profiler.h"

#include <dlib/array.h>
#include <dlib/dlib.h>
#include <dlib/hash.h>
#include <dlib/log.h>
#include <dlib/memprofile.h>
#include <dlib/profile.h>
#include <dlib/time.h>

#include <graphics/graphics.h>
#include <render/render.h>
#include <script/script.h>

#include "profiler_private.h"
#include "profiler_render.h"

#include <algorithm> // std::sort
#include <stdlib.h>
#include <string.h>

#include <dmsdk/dlib/vmath.h>
#include <dmsdk/extension/extension.h>

DM_PROPERTY_GROUP(rmtp_Profiler, "Profiler", 0);
DM_PROPERTY_U32(rmtp_CpuUsage, 0, PROFILE_PROPERTY_FRAME_RESET, "%% Cpu Usage", &rmtp_Profiler);

// The basic profiler visits siblings in reverse registration order.
DM_PROPERTY_GROUP(rmtp_Memory, "Memory (Kb)", 0);
#if defined(DM_MEMORY_SCOPES)
DM_PROPERTY_U32(rmtp_Tracked, 0, PROFILE_PROPERTY_FRAME_RESET, "Live allocations including Lua in Kb", &rmtp_Memory);
#endif
DM_PROPERTY_U32(rmtp_GraphicsEstimated, 0, PROFILE_PROPERTY_FRAME_RESET, "Estimated graphics storage in Kb", &rmtp_Memory);
DM_PROPERTY_U32(rmtp_Peak, 0, PROFILE_PROPERTY_FRAME_RESET, "Highest sampled platform memory usage in Kb", &rmtp_Memory);
DM_PROPERTY_U32(rmtp_Current, 0, PROFILE_PROPERTY_FRAME_RESET, "Current platform memory usage in Kb", &rmtp_Memory);
DM_PROPERTY_U32(rmtp_Lua, 0, PROFILE_PROPERTY_FRAME_RESET, "Lua heap usage in Kb", &rmtp_Current);

namespace dmProfiler
{

/*# Profiler API documentation
 *
 * Functions for getting profiling data in runtime.
 * More detailed [profiling](https://www.defold.com/manuals/profiling/) and [debugging](http://www.defold.com/manuals/debugging/) information available in the manuals.
 *
 * @document
 * @name Profiler
 * @namespace profiler
 * @language Lua
 */

/*# Profiler modes
 * @enum
 * @name profiler.MODE
 * @member profiler.MODE_PAUSE pause on the currently displayed frame
 * @member profiler.MODE_RECORD record incoming frames to the recording buffer
 * @member profiler.MODE_RUN continuously show the latest frame
 * @member profiler.MODE_SHOW_PEAK_FRAME pause on the displayed frame, replacing it when a slower frame arrives
 */

/*# Profiler view modes
 * @enum
 * @name profiler.VIEW_MODE
 * @member profiler.VIEW_MODE_FULL show all profiler details
 * @member profiler.VIEW_MODE_MINIMIZED show only the header with FPS, frame times, draw calls, available memory readings when enabled, and profiler mode
 */

static uint32_t g_ProfilerPort = 0; // 0 means use the default port of the current library
static bool g_ProfilerEnabled = false;
static bool g_TrackCpuUsage = false;
static bool g_TrackDetailedMemory = false;
static bool g_HasGraphicsMemory = false;
static uint32_t g_PeakMemoryKb = 0;
static dmProfileRender::HRenderProfile gRenderProfile = 0;
static uint32_t gUpdateFrequency = 60;

static dmProfileRender::ProfilerFrame*  g_ProfilerCurrentFrame = 0;
static uint64_t                         g_ProfilerFrameStart = 0;
static dmMutex::HMutex                  g_ProfilerMutex = 0;
static dmHashTable64<int>               g_ProfilerThreadSortOrder;
static bool                             g_ProfilerDumpNextFrame = false;

#if !defined(NDEBUG) && !defined(DM_PROFILE_NULL)
static void AddFrameProperty(dmArray<ProfilePropertyU32>& batch, ProfileIdx idx, uint32_t value)
{
    if (idx != PROFILE_PROPERTY_INVALID_IDX)
    {
        ProfilePropertyU32 property = { idx, value };
        batch.Push(property);
    }
}

#if defined(DM_MEMORY_SCOPES)
static void UpdateTrackedMemory(dmArray<ProfilePropertyU32>& batch)
{
    using namespace dmMemProfile;
    static_assert(PROFILER_MAX_NUM_PROPERTIES >= 256 + MAX_SCOPES, "Insufficient profiler slots for memory scopes");
    // Property ids and scope names survive reboots. Publish new rows on the
    // profiler thread, even when the scope first ran on a worker.
    static ProfileIdx scopes[MAX_SCOPES];
    static uint32_t registered = 0;
    static const HScope lua_heap = RegisterScopePath("Lua/Heap");

    uint64_t live_bytes[MAX_SCOPES];
    uint32_t count = GetScopeLiveBytes(live_bytes);
    for (; registered < count; ++registered)
    {
        // Publish the combined Lua heaps once, under Current. Their bytes
        // still contribute to Tracked and the full path stays in OpenAPI.
        if (lua_heap && registered == lua_heap)
        {
            scopes[registered] = *rmtp_Lua_p;
            continue;
        }

        HScope parent = GetScopeParent(registered);
        ProfileIdx parent_idx = parent ? scopes[parent] : *rmtp_Tracked_p;
        scopes[registered] = parent_idx == PROFILE_PROPERTY_INVALID_IDX ? PROFILE_PROPERTY_INVALID_IDX :
                             ProfileCreatePropertyU32(GetScopeLabel(registered), "Live Kb", 0, PROFILE_PROPERTY_FRAME_RESET, parent_idx);
    }

    uint64_t bytes = 0;
    for (uint32_t i = 0; i < count; ++i)
    {
        bytes += live_bytes[i];
        // All properties share a finite budget. The total and HTTP snapshot
        // still include scopes that did not fit in the property tree.
        AddFrameProperty(batch, scopes[i], (uint32_t)(live_bytes[i] / 1024));
    }

    AddFrameProperty(batch, *rmtp_Tracked_p, (uint32_t)(bytes / 1024));
}

#endif

static void UpdateGraphicsMemory(dmArray<ProfilePropertyU32>& batch)
{
    dmGraphics::MemoryStats stats;
    g_HasGraphicsMemory = dmGraphics::GetMemoryStats(&stats, 0, 0);
    if (!g_HasGraphicsMemory || *rmtp_GraphicsEstimated_p == PROFILE_PROPERTY_INVALID_IDX)
    {
        return;
    }

    static const char* names[] = { "Textures", "Render Targets", "Vertex Buffers", "Index Buffers", "Uniform Buffers", "Storage Buffers" };
    static_assert(sizeof(names) / sizeof(names[0]) == dmGraphics::MEMORY_TYPE_COUNT, "Missing graphics memory property");
    static ProfileIdx properties[dmGraphics::MEMORY_TYPE_COUNT];
    static bool registered = false;
    if (!registered)
    {
        for (int i = dmGraphics::MEMORY_TYPE_COUNT - 1; i >= 0; --i)
        {
            properties[i] = ProfileCreatePropertyU32(names[i], "Estimated Kb", 0, PROFILE_PROPERTY_FRAME_RESET, *rmtp_GraphicsEstimated_p);
        }
        registered = true;
    }

    AddFrameProperty(batch, *rmtp_GraphicsEstimated_p, (uint32_t)(stats.GetTotalBytes() / 1024));
    for (uint32_t i = 0; i < dmGraphics::MEMORY_TYPE_COUNT; ++i)
    {
        AddFrameProperty(batch, properties[i], (uint32_t)(stats.m_Bytes[i] / 1024));
    }
}

// Sample once for all property listeners, independently of the in-game overlay.
void UpdateFrameProperties(lua_State* L)
{
    // CPU, Current, Peak, Graphics and Tracked, plus the graphics breakdown and heap rows (including Lua).
    ProfilePropertyU32 storage[5 + dmGraphics::MEMORY_TYPE_COUNT + dmMemProfile::MAX_SCOPES];
    dmArray<ProfilePropertyU32> batch(storage, 0, DM_ARRAY_SIZE(storage));
    AddFrameProperty(batch, *rmtp_CpuUsage_p, (uint32_t)(dmProfilerExt::GetCpuUsage() * 100.0));

    uint64_t memory_usage = g_TrackDetailedMemory ? dmProfilerExt::GetDetailedMemoryUsage() : dmProfilerExt::GetMemoryUsage();
    uint32_t current_kb = (uint32_t)(memory_usage / 1024);
    if (current_kb > g_PeakMemoryKb)
    {
        g_PeakMemoryKb = current_kb;
    }

    AddFrameProperty(batch, *rmtp_Current_p, current_kb);
    AddFrameProperty(batch, *rmtp_Peak_p, g_PeakMemoryKb);

    if (g_TrackDetailedMemory)
    {
        UpdateGraphicsMemory(batch);
    }

#if defined(DM_MEMORY_SCOPES)
    if (g_TrackDetailedMemory && dmMemProfile::AreScopesEnabled())
    {
        UpdateTrackedMemory(batch); // Includes the combined Lua heaps.
    }
    else
#endif
    {
        AddFrameProperty(batch, *rmtp_Lua_p, L ? dmScript::GetLuaGCCount(L) : 0);
    }

    ProfilePropertySetU32Batch(batch.Begin(), batch.Size());
}

#endif

void InitializeMemoryProfiler(bool enabled)
{
    g_TrackDetailedMemory = enabled;
    dmGraphics::SetMemoryTrackingEnabled(enabled && dLib::IsDebugMode());
#if defined(DM_MEMORY_SCOPES)
    // The registry survives reboots. Extensions can fill it even in a project with tracking off.
    dmMemProfile::RegisterScopePath("Lua/Heap");
    if (enabled)
    {
        dmMemProfile::Initialize();
        // The overlay callback can first run after the first frame's scope snapshot.
        dmMemProfile::RegisterScopePath("Profiler/Overlay");
    }
#endif
}

void FinalizeMemoryProfiler()
{
#if !defined(NDEBUG) && !defined(DM_PROFILE_NULL)
    // Listeners can outlive the project. Let the next project publish only its available counters.
    if (g_TrackDetailedMemory && *rmtp_Memory_p != PROFILE_PROPERTY_INVALID_IDX)
    {
        DM_PROPERTY_RESET(rmtp_Memory);
    }

#endif
    g_TrackDetailedMemory = false;
    g_HasGraphicsMemory = false;
    dmGraphics::SetMemoryTrackingEnabled(false);
    dmMemProfile::Finalize();
}

struct LuaProfilerScope
{
    uint64_t    m_NameHash;
    uint32_t    m_NameOffset;
};

struct LuaProfilerScopeState
{
    lua_State*                   m_L;
    bool                         m_IsMainThread;
    dmArray<LuaProfilerScope>    m_Scopes;
    dmArray<char>                m_Names;
    LuaProfilerScopeState*       m_Next;
};

static LuaProfilerScopeState*            g_LuaProfilerScopeStates = 0;

static void SampleTreeCallback(void* _ctx, const char* thread_name, dmProfiler::HSample root);
static void PropertyTreeCallback(void* _ctx, dmProfiler::HProperty root);
static ExtensionResult PreRenderProfiler(dmExtension::Params* params);

static void DeleteProfilerUI()
{
    if (gRenderProfile)
    {
        dmProfileRender::DeleteRenderProfile(gRenderProfile);
        gRenderProfile = 0;
    }
}

static LuaProfilerScopeState* FindLuaProfilerScopeState(lua_State* L)
{
    for (LuaProfilerScopeState* state = g_LuaProfilerScopeStates; state != 0; state = state->m_Next)
    {
        if (state->m_L == L)
        {
            return state;
        }
    }
    return 0;
}

static LuaProfilerScopeState* GetOrCreateLuaProfilerScopeState(lua_State* L)
{
    LuaProfilerScopeState* state = FindLuaProfilerScopeState(L);
    if (state != 0)
    {
        return state;
    }

    state = new LuaProfilerScopeState;
    state->m_L = L;
    state->m_IsMainThread = L == dmScript::GetMainThread(L);
    state->m_Scopes.SetCapacity(4);
    state->m_Names.SetCapacity(64);
    state->m_Next = g_LuaProfilerScopeStates;
    g_LuaProfilerScopeStates = state;
    return state;
}

static void DeleteLuaProfilerScopeState(LuaProfilerScopeState* delete_state)
{
    LuaProfilerScopeState** state_ptr = &g_LuaProfilerScopeStates;
    while (*state_ptr != 0)
    {
        LuaProfilerScopeState* state = *state_ptr;
        if (state == delete_state)
        {
            *state_ptr = state->m_Next;
            delete state;
            return;
        }
        state_ptr = &state->m_Next;
    }
}

static void DeleteLuaProfilerScopeStates()
{
    while (g_LuaProfilerScopeStates != 0)
    {
        DeleteLuaProfilerScopeState(g_LuaProfilerScopeStates);
    }
}

static bool ShouldRetainLuaProfilerScopeState(LuaProfilerScopeState* state)
{
    return !state->m_Scopes.Empty() || state->m_IsMainThread;
}

static void DeleteEmptyLuaProfilerScopeStates()
{
    LuaProfilerScopeState** state_ptr = &g_LuaProfilerScopeStates;
    while (*state_ptr != 0)
    {
        LuaProfilerScopeState* state = *state_ptr;
        if (!ShouldRetainLuaProfilerScopeState(state))
        {
            *state_ptr = state->m_Next;
            delete state;
        }
        else
        {
            state_ptr = &state->m_Next;
        }
    }
}

template <typename T>
static void EnsureLuaProfilerCapacity(dmArray<T>* array, uint32_t additional_count, uint32_t min_capacity)
{
    if (array->Remaining() >= additional_count)
    {
        return;
    }

    uint32_t new_capacity = array->Capacity() == 0 ? min_capacity : array->Capacity() * 2;
    uint32_t required_capacity = array->Size() + additional_count;
    if (new_capacity < required_capacity)
    {
        new_capacity = required_capacity;
    }

    array->SetCapacity(new_capacity);
}

static const char* GetLuaProfilerScopeName(LuaProfilerScopeState* state, const LuaProfilerScope* scope)
{
    return state->m_Names.Begin() + scope->m_NameOffset;
}

static void PushLuaProfilerScope(lua_State* L, const char* name, uint32_t name_length)
{
    LuaProfilerScopeState* state = GetOrCreateLuaProfilerScopeState(L);
    EnsureLuaProfilerCapacity(&state->m_Scopes, 1, 4);
    EnsureLuaProfilerCapacity(&state->m_Names, name_length + 1, 64);

    LuaProfilerScope scope;
    scope.m_NameOffset = state->m_Names.Size();
    uint64_t name_hash = 0;
    ProfileResult result = ProfileScopeBegin(name, &name_hash);
    scope.m_NameHash = name_hash;

    if (result == PROFILE_RESULT_OUT_OF_SAMPLES)
    {
        dmLogWarning("Lua profiler scope '%s' exceeded the profiler sample limit for the current thread/frame. Additional Lua profiler scopes will be dropped until the stack unwinds.", name);
    }

    uint32_t name_size = name_length + 1;
    uint32_t names_size = state->m_Names.Size();
    state->m_Names.SetSize(names_size + name_size);
    memcpy(state->m_Names.Begin() + scope.m_NameOffset, name, name_length);
    state->m_Names[scope.m_NameOffset + name_length] = 0;
    state->m_Scopes.Push(scope);
}

static LuaProfilerScopeState* PopLuaProfilerScope(lua_State* L, LuaProfilerScope* out_scope)
{
    LuaProfilerScopeState* state = FindLuaProfilerScopeState(L);
    if (state == 0 || state->m_Scopes.Empty())
    {
        return 0;
    }

    *out_scope = state->m_Scopes.Back();
    state->m_Scopes.Pop();
    return state;
}

static void AutoCloseLuaProfilerScopes()
{
    for (LuaProfilerScopeState* state = g_LuaProfilerScopeStates; state != 0; state = state->m_Next)
    {
        LuaProfilerScope scope = {0};
        while (!state->m_Scopes.Empty())
        {
            scope = state->m_Scopes.Back();
            state->m_Scopes.Pop();
            const char* name = GetLuaProfilerScopeName(state, &scope);
            dmLogError("Lua profiler scope '%s' was not closed before the end of the frame. Auto-closing it.", name);
            ProfileScopeEnd(name, scope.m_NameHash);
            state->m_Names.SetSize(scope.m_NameOffset);
        }
    }

    DeleteEmptyLuaProfilerScopeStates();
}

void SetUpdateFrequency(uint32_t update_frequency)
{
    gUpdateFrequency = update_frequency;
}

void SetEnabled(bool enabled)
{
    if(g_ProfilerEnabled == enabled)
        return;
    g_ProfilerEnabled = enabled;

    if (enabled)
    {
        dmProfiler::SetSampleTreeCallback(g_ProfilerCurrentFrame, SampleTreeCallback);
        dmProfiler::SetPropertyTreeCallback(g_ProfilerCurrentFrame, PropertyTreeCallback);
    }
    else
    {
        dmProfiler::SetSampleTreeCallback(0, 0);
        dmProfiler::SetPropertyTreeCallback(0, 0);
    }
}

void ToggleProfiler()
{
    if (gRenderProfile)
    {
        DeleteProfilerUI();
    }
    else
    {
        DM_MEMORY_SCOPE("Profiler/Overlay");
        gRenderProfile = dmProfileRender::NewRenderProfile(gUpdateFrequency);
    }
}

struct ThreadSortPred
{
    dmHashTable64<int>* m_SortOrder;
    ThreadSortPred(dmHashTable64<int>* sort_order) : m_SortOrder(sort_order) {}

    bool operator()(dmProfileRender::ProfilerThread* a, dmProfileRender::ProfilerThread* b) const
    {
        int* p_order_a = m_SortOrder->Get(a->m_NameHash);
        int* p_order_b = m_SortOrder->Get(b->m_NameHash);
        int order_a = p_order_a ? *p_order_a : -1;
        int order_b = p_order_b ? *p_order_b : -1;
        return order_a < order_b;
    }
};


HProfile BeginFrame()
{
    // RenderProfiler sees the previous Step's samples. This boundary ends its
    // interval, including frame pacing but excluding work in the new Step.
    if (g_ProfilerCurrentFrame)
    {
        g_ProfilerFrameStart = dmTime::GetMonotonicTime();
    }

    return ProfileFrameBegin();
}

ProfileResult EndFrame(HProfile profile)
{
    if (g_ProfilerCurrentFrame)
    {
        DM_MUTEX_SCOPED_LOCK(g_ProfilerMutex);
        g_ProfilerCurrentFrame->m_Properties.SetSize(0);
    }
    return ProfileFrameEnd(profile);
}

void RenderProfiler(HProfile profile, dmGraphics::HContext graphics_context, dmRender::HRenderContext render_context, dmRender::HFontMap system_font_map)
{
    if(gRenderProfile && g_ProfilerCurrentFrame)
    {
        DM_MEMORY_SCOPE("Profiler/Overlay");
        DM_PROFILE("RenderProfiler");

        {
            DM_MUTEX_SCOPED_LOCK(g_ProfilerMutex);

            // Make sure the main thread is at the front so it's picked by default
            std::sort(g_ProfilerCurrentFrame->m_Threads.Begin(), g_ProfilerCurrentFrame->m_Threads.End(), ThreadSortPred(&g_ProfilerThreadSortOrder));

            dmProfileRender::UpdateRenderProfile(gRenderProfile, g_ProfilerCurrentFrame, g_ProfilerFrameStart);
        }

        // Enable alpha blending
        dmGraphics::PipelineState ps_before = dmGraphics::GetPipelineState(graphics_context);
        dmGraphics::EnableState(graphics_context, dmGraphics::STATE_BLEND);
        dmGraphics::SetBlendFunc(graphics_context, dmGraphics::BLEND_FACTOR_ONE, dmGraphics::BLEND_FACTOR_ONE_MINUS_SRC_ALPHA);

        dmRender::RenderListBegin(render_context);
        dmProfileRender::Draw(gRenderProfile, render_context, system_font_map);
        dmRender::RenderListEnd(render_context);
        dmRender::SetViewMatrix(render_context, dmVMath::Matrix4::identity());
        dmRender::SetProjectionMatrix(render_context, dmVMath::Matrix4::orthographic(0.0f, dmGraphics::GetWindowWidth(graphics_context), 0.0f, dmGraphics::GetWindowHeight(graphics_context), 1.0f, -1.0f));
        dmRender::DrawRenderList(render_context, 0, 0, 0, dmRender::SORT_BACK_TO_FRONT);
        dmRender::ClearRenderObjects(render_context);
        dmProfileRender::ClearTransientTextLayouts(gRenderProfile);

        // Restore blend state
        if (!ps_before.m_BlendEnabled)
        {
            dmGraphics::DisableState(graphics_context, dmGraphics::STATE_BLEND);
        }
        dmGraphics::SetBlendFunc(graphics_context, (dmGraphics::BlendFactor) ps_before.m_BlendSrcFactor, (dmGraphics::BlendFactor) ps_before.m_BlendDstFactor);
    }

    dmProfileRender::ProfilerFrame* dump_frame = 0;
    if (g_ProfilerCurrentFrame)
    {
        DM_MUTEX_SCOPED_LOCK(g_ProfilerMutex);

        if (g_ProfilerDumpNextFrame)
            dump_frame = dmProfileRender::DuplicateProfilerFrame(g_ProfilerCurrentFrame);
        g_ProfilerDumpNextFrame = false;
    }

    if (dump_frame)
    {
        dmProfileRender::DumpFrame(dump_frame);
        dmProfileRender::DeleteProfilerFrame(dump_frame);
    }
}

/*# get current detailed memory usage for app reported by the platform
 * Get the detailed amount of memory used by the application in bytes, as reported by the platform.
 *
 * The values are gathered from internal OS functions which correspond to the following;
 *
 * OS                                | Value
 * ----------------------------------|------------------
 * [icon:ios] iOS<br/>[icon:macos] MacOS<br/>[icon:android]<br/>Android<br/>[icon:linux] Linux | [Resident memory](https://en.wikipedia.org/wiki/Resident_set_size)
 * [icon:windows] Windows            | [Working set](https://en.wikipedia.org/wiki/Working_set)
 * [icon:html5] HTML5                | Allocated bytes reported by `mallinfo().uordblks`
 *
 * @name profiler.get_memory_usage
 * @return bytes [type:number] used by the application
 * @examples
 *
 * Get memory usage before and after loading a collection:
 *
 * ```lua
 * print(profiler.get_memory_usage())
 * msg.post("#collectionproxy", "load")
 * ...
 * print(profiler.get_memory_usage()) -- will report a higher number than the initial call
 * ```
 */
static int MemoryUsage(lua_State* L)
{
    DM_LUA_STACK_CHECK(L, 1);
    lua_pushnumber(L, dmProfilerExt::GetDetailedMemoryUsage());
    return 1;
}

/*# get current CPU usage for app reported by OS
 * Get the percent of CPU usage by the application, as reported by the OS.
 *
 * [icon:attention] This function is not available on [icon:html5] HTML5.
 *
 * For some platforms ([icon:android] Android, [icon:linux] Linux and [icon:windows] Windows), this information is only available
 * by default in the debug version of the engine. It can be enabled in release version as well
 * by checking `track_cpu` under `profiler` in the `game.project` file.
 * (This means that the engine will sample the CPU usage in intervalls during execution even in release mode.)
 *
 * @name profiler.get_cpu_usage
 * @return percent [type:number] of CPU used by the application
 */
static int CPUUsage(lua_State* L)
{
    DM_LUA_STACK_CHECK(L, 1);
    lua_pushnumber(L, dmProfilerExt::GetCpuUsage());
    return 1;
}


static int GetLuaRefCount(lua_State* L)
{
    DM_LUA_STACK_CHECK(L, 1);
    lua_pushnumber(L, dmScript::GetLuaRefCount());
    return 1;
}

/*# enables or disables the in-game profiler data collection
 *
 * The profiler is a real-time tool that shows the numbers of milliseconds spent
 * in each scope per frame as well as counters. The profiler is very useful for
 * tracking down performance and resource problems.
 *
 * @name profiler.enable
 * @param enabled [type:boolean] true to enable, false to disable
 *
 * @examples
 * ```lua
 * -- Show the profiler UI
 * profiler.enable(true)
 * ```
 */
static int EnableProfiler(lua_State* L)
{
    DM_LUA_STACK_CHECK(L, 0);

    if (!lua_isboolean(L, 1))
    {
        return DM_LUA_ERROR("Invalid parameter, expected a boolean but got a %s", lua_typename(L, lua_type(L, 1)))
    }

    dmProfiler::SetEnabled(lua_toboolean(L, 1));
    return 0;
}

/*# enables or disables the on-screen profiler ui
 * Creates and shows or hides and destroys the on-sceen profiler ui
 *
 * The profiler shows counters and the time spent in each scope per frame.
 * The header reports frames per second (FPS) averaged over half-second intervals.
 * Frame and Max show the current and peak sample durations in milliseconds.
 * These durations can exclude time spent waiting between frames.
 *
 * @name profiler.enable_ui
 * @param enabled [type:boolean] true to enable, false to disable
 *
 * @examples
 * ```lua
 * -- Show the profiler UI
 * profiler.enable_ui(true)
 * ```
 */
static int EnableProfilerUI(lua_State* L)
{
    DM_LUA_STACK_CHECK(L, 0);

    if (!lua_isboolean(L, 1))
    {
        return DM_LUA_ERROR("Invalid parameter, expected a boolean but got a %s", lua_typename(L, lua_type(L, 1)))
    }

    bool enabled = lua_toboolean(L, 1);

    if (enabled && !gRenderProfile)
    {
        DM_MEMORY_SCOPE("Profiler/Overlay");
        gRenderProfile = dmProfileRender::NewRenderProfile(gUpdateFrequency);
    }
    else if (!enabled)
    {
        DeleteProfilerUI();
    }

    return 0;
}

/*# sets the the on-screen profiler ui mode
 * Set the on-screen profile mode - run, pause, record or show peak frame
 *
 * @name profiler.set_ui_mode
 * @param mode [type:profiler.MODE] the mode to set the ui profiler in
 *
 * To stop recording, switch to a different mode such as `MODE_PAUSE` or `MODE_RUN`.
 * You can also use the `view_recorded_frame` function to display a recorded frame. Doing so stops the recording as well.
 *
 * Every time you switch to recording mode the recording buffer is cleared.
 *
 * @examples
 * ```lua
 * function start_recording()
 *      profiler.set_ui_mode(profiler.MODE_RECORD)
 * end
 *
 * function stop_recording()
 *      profiler.set_ui_mode(profiler.MODE_PAUSE)
 * end
 * ```
 */
static int SetProfileUIMode(lua_State* L)
{
    DM_LUA_STACK_CHECK(L, 0);

    if (!gRenderProfile)
    {
        return 0;
    }

    uint32_t mode = luaL_checknumber(L, 1);

    dmProfileRender::SetMode(gRenderProfile, (dmProfileRender::ProfilerMode)mode);

    return 0;
}

/*# sets the the on-screen profiler ui view mode
 * Set the on-screen profile view mode - minimized or expanded
 *
 * @name profiler.set_ui_view_mode
 * @param mode [type:profiler.VIEW_MODE] the view mode to set the ui profiler in
 *
 * @examples
 * ```lua
 * -- Minimize the profiler view
 * profiler.set_ui_view_mode(profiler.VIEW_MODE_MINIMIZED)
 * ```
 */
static int SetProfilerUIViewMode(lua_State* L)
{
    DM_LUA_STACK_CHECK(L, 0);

    if (!gRenderProfile)
    {
        return 0;
    }

    uint32_t mode = luaL_checknumber(L, 1);

    dmProfileRender::SetViewMode(gRenderProfile, (dmProfileRender::ProfilerViewMode)mode);

    return 0;
}

/*# show or hide memory in the on-screen profiler
 * The Memory section and the memory readings in the minimized header are visible by default.
 * This also applies to recorded frames.
 * The setting leaves allocation tracking and other profiler reports unchanged.
 *
 * @name profiler.set_ui_memory_visible
 * @param visible [type:boolean] whether to show the Memory section
 * @examples
 * ```lua
 * profiler.enable_ui(true)
 * profiler.set_ui_memory_visible(false)
 * ```
 */
static int SetProfileUIMemoryVisible(lua_State* L)
{
    DM_LUA_STACK_CHECK(L, 0);
    luaL_checktype(L, 1, LUA_TBOOLEAN);
    if (gRenderProfile)
    {
        dmProfileRender::SetMemoryVisible(gRenderProfile, lua_toboolean(L, 1));
    }
    return 0;
}

/*# show or hide properties in the on-screen profiler
 * The Properties section is visible by default. Hiding it leaves Memory and
 * the frame header visible. This also applies to recorded frames.
 *
 * @name profiler.set_ui_properties_visible
 * @param visible [type:boolean] whether to show the Properties section
 * @examples
 * ```lua
 * profiler.enable_ui(true)
 * profiler.set_ui_properties_visible(false)
 * ```
 */
static int SetProfileUIPropertiesVisible(lua_State* L)
{
    DM_LUA_STACK_CHECK(L, 0);
    luaL_checktype(L, 1, LUA_TBOOLEAN);
    if (gRenderProfile)
    {
        dmProfileRender::SetPropertiesVisible(gRenderProfile, lua_toboolean(L, 1));
    }
    return 0;
}

/*# Shows or hides the vsync wait time in the on-screen profiler ui
 * Shows or hides the time the engine waits for vsync in the on-screen profiler
 *
 * Each frame the engine waits for vsync and depending on your vsync settings and how much time
 * your game logic takes this time can dwarf the time in the game logic making it hard to
 * see details in the on-screen profiler graph and lists.
 *
 * The FPS counter includes the time spent waiting between frames regardless of this setting.
 *
 * This setting also effects the display of recorded frames but does not affect the actual
 * recorded frames so it is possible to toggle this on and off when viewing recorded frames.
 *
 * By default the vsync wait times is displayed in the profiler.
 *
 * @name profiler.set_ui_vsync_wait_visible
 * @param visible [type:boolean] true to include it in the display, false to hide it.
 *
 * @examples
 * ```lua
 * -- Exclude frame wait time form the profiler ui
 * profiler.set_ui_vsync_wait_visible(false)
 * ```
 */
static int SetProfileUIVSyncWaitVisible(lua_State* L)
{
    DM_LUA_STACK_CHECK(L, 0);

    if (!gRenderProfile)
    {
        return 0;
    }

    if (!lua_isboolean(L, 1))
    {
        return DM_LUA_ERROR("Invalid parameter, expected a boolean but got a %s", lua_typename(L, lua_type(L, 1)))
    }

    bool visible = lua_toboolean(L, 1);

    dmProfileRender::SetWaitTime(gRenderProfile, visible);

    return 0;
}

/*# get the number of recorded frames in the on-screen profiler ui
 * Get the number of recorded frames in the on-screen profiler ui recording buffer
 *
 * @name profiler.recorded_frame_count
 * @return frame_count [type:number] the number of recorded frames, zero if on-screen profiler is disabled
 *
 * @examples
 * ```lua
 * -- Show the last recorded frame
 * local recorded_frame_count = profiler.recorded_frame_count()
 * profiler.view_recorded_frame(recorded_frame_count)
 * ```
 */
static int ProfilerUIRecordedFrameCount(lua_State* L)
{
    DM_LUA_STACK_CHECK(L, 1);

    if (!gRenderProfile)
    {
        lua_pushnumber(L, 0);
    }
    else
    {
        int frame_count = dmProfileRender::GetRecordedFrameCount(gRenderProfile);
        lua_pushnumber(L, frame_count);
    }

    return 1;
}

/*# displays a previously recorded frame in the on-screen profiler ui
 * Pauses and displays a frame from the recording buffer in the on-screen profiler ui
 *
 * The frame to show can either be an absolute frame or a relative frame to the current frame.
 *
 * @name profiler.view_recorded_frame
 * @param frame_index [type:{ distance:integer }|{ frame:integer }] a table where you specify one of the following parameters:
 *
 * - `distance` The offset from the currently displayed frame (this is truncated between zero and the number of recorded frames)
 * - `frame` The frame index in the recording buffer (1 is first recorded frame)
 *
 * @examples
 * ```lua
 * -- Go back one frame
 * profiler.view_recorded_frame({distance = -1})
 * ```
 */
static int ProfilerUIViewRecordedFrame(lua_State* L)
{
    DM_LUA_STACK_CHECK(L, 0);

    if (!gRenderProfile)
    {
        return 0;
    }

    luaL_checktype(L, 1, LUA_TTABLE);

    lua_getfield(L, -1, "distance");
    int distance = lua_isnil(L, -1) ? 0 : luaL_checkinteger(L, -1);
    lua_pop(L, 1);

    lua_getfield(L, -1, "frame");
    int frame = lua_isnil(L, -1) ? -1 : luaL_checkinteger(L, -1);
    lua_pop(L, 1);

    if (distance != 0)
    {
        dmProfileRender::AdjustShownFrame(gRenderProfile, distance);
    }
    else if (frame != -1)
    {
        int recorded_frame_count = dmProfileRender::GetRecordedFrameCount(gRenderProfile);
        if (recorded_frame_count == 0)
        {
            return DM_LUA_ERROR("The profiler recording buffer is empty");
        }
        if (frame < 1 || frame > recorded_frame_count)
        {
            return DM_LUA_ERROR("Frame index is out of range, valid range is %d to %d", 1, recorded_frame_count);
        }
        dmProfileRender::ShowRecordedFrame(gRenderProfile, frame - 1);
    }
    else
    {
        return DM_LUA_ERROR("'distance' or 'frame' must be given in properties table");
    }
    return 0;
}

/*# send a text to the connected profiler
 * Send a text to the connected profiler
 *
 * @name profiler.log_text
 * @param text [type:string] the string to send to the connected profiler
 *
 * @examples
 * ```lua
 * profiler.log_text("Event: " .. name)
 * ```
 */
static int ProfilerLogText(lua_State* L)
{
    DM_LUA_STACK_CHECK(L, 0);

    const char* text = luaL_checkstring(L, 1);
    if (!text)
    {
        return DM_LUA_ERROR("Expected string as second argument");
    }

    ProfileLogText("%s", text);
    return 0;
}

/*# logs the current frame to the console
 * logs the current frame to the console
 *
 * @name profiler.dump_frame
 *
 * @examples
 * ```lua
 * profiler.dump_frame()
 * ```
 */
static int ProfilerDumpFrame(lua_State* L)
{
    DM_LUA_STACK_CHECK(L, 0);
    // Schedule the next frame for output to console log
    g_ProfilerDumpNextFrame = true;
    return 0;
}


/*# start a profile scope
 *
 * Starts a profile scope.
 * @note Must be correctly matched with a corresponding call to `profiler.scope_end()` in the same frame.
 * Any scopes left open at the end of the frame are reported as errors and auto-closed.
 *
 * @name profiler.scope_begin
 * @param name [type:string] The name of the scope
 *
 * @examples
 * ```lua
 * -- Go back one frame
 * profiler.scope_begin("test_function")
 *   test_function()
 * profiler.scope_end()
 * ```
 */
static int ProfilerScopeBegin(lua_State* L)
{
    DM_LUA_STACK_CHECK(L, 0);

    size_t len;
    const char* name = luaL_checklstring(L, 1, &len);
    if (!name)
    {
        return DM_LUA_ERROR("Expected string as second argument");
    }
    if (!len)
    {
        return DM_LUA_ERROR("Expected non-empty string");
    }

    PushLuaProfilerScope(L, name, len);
    return 0;
}

/*# end the current profile scope
 *
 * End the current profile scope.
 * @note Calling this without a matching `profiler.scope_begin()` raises a Lua error.
 * @name profiler.scope_end
 *
 */
static int ProfilerScopeEnd(lua_State* L)
{
    DM_LUA_STACK_CHECK(L, 0);
    LuaProfilerScope scope = {0};
    LuaProfilerScopeState* state = PopLuaProfilerScope(L, &scope);
    if (state == 0)
    {
        return DM_LUA_ERROR("profiler.scope_end() called without a matching profiler.scope_begin()");
    }

    const char* name = GetLuaProfilerScopeName(state, &scope);
    ProfileScopeEnd(name, scope.m_NameHash);
    state->m_Names.SetSize(scope.m_NameOffset);
    if (state->m_Scopes.Empty() && !state->m_IsMainThread)
    {
        DeleteLuaProfilerScopeState(state);
    }
    return 0;
}




////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////

static inline uint32_t MakeColorFromHash(uint32_t hash)
{
    // Borrowed from Remotery.c

    // Hash integer line position to full hue
    float h = (float)hash / (float)0xFFFFFFFF;
    float r = dmMath::Clamp(fabsf(fmodf(h * 6 + 0, 6) - 3) - 1, 0.0f, 1.0f);
    float g = dmMath::Clamp(fabsf(fmodf(h * 6 + 4, 6) - 3) - 1, 0.0f, 1.0f);
    float b = dmMath::Clamp(fabsf(fmodf(h * 6 + 2, 6) - 3) - 1, 0.0f, 1.0f);

    // Cubic smooth
    r = r * r * (3 - 2 * r);
    g = g * g * (3 - 2 * g);
    b = b * b * (3 - 2 * b);

    // Lerp to HSV lightness a little
    float k = 0.4;
    r = r * k + (1 - k);
    g = g * k + (1 - k);
    b = b * k + (1 - k);

    uint8_t br = (uint8_t)255*dmMath::Clamp(r, 0.0f, 1.0f);
    uint8_t bg = (uint8_t)255*dmMath::Clamp(g, 0.0f, 1.0f);
    uint8_t bb = (uint8_t)255*dmMath::Clamp(b, 0.0f, 1.0f);
    uint8_t ba = 0xFF;

    return (ba<<24) | (br << 16) | (bg << 8) | (bb << 0);
}

static void ProcessSample(dmProfileRender::ProfilerThread* thread, int indent, dmProfiler::HSample sample, bool reverse_enabled)
{
    dmProfileRender::ProfilerSample out;

    out.m_StartTime = dmProfiler::SampleGetStart(sample);
    out.m_Time = dmProfiler::SampleGetTime(sample);
    out.m_SelfTime = dmProfiler::SampleGetSelfTime(sample);
    out.m_Count = dmProfiler::SampleGetCallCount(sample);
    out.m_Color = dmProfiler::SampleGetColor(sample);
    out.m_Indent = (uint8_t)indent;
    out.m_NameHash = dmProfiler::SampleGetNameHash(sample);
    // The profiler renderer resolves labels through the reverse hash table.
    if (reverse_enabled && dmHashReverse32(out.m_NameHash, 0) == 0)
    {
        const char* name = dmProfiler::SampleGetName(sample);
        out.m_NameHash = dmHashString32(name ? name : "<empty_sample_name>");
    }
    if (!out.m_Color)
        out.m_Color = MakeColorFromHash(out.m_NameHash);

    if (thread->m_Samples.Full())
        thread->m_Samples.OffsetCapacity(32);
    thread->m_Samples.Push(out);
}

static void TraverseSampleTree(dmProfileRender::ProfilerThread* thread, int indent, dmProfiler::HSample sample, bool reverse_enabled)
{
    ProcessSample(thread, indent, sample, reverse_enabled);

    dmProfiler::SampleIterator iter;
    dmProfiler::SampleIterateChildren(sample, &iter);
    while (dmProfiler::SampleIterateNext(&iter))
    {
        TraverseSampleTree(thread, indent + 1, iter.m_Sample, reverse_enabled);
    }
}

static void SampleTreeCallback(void* _ctx, const char* thread_name, dmProfiler::HSample root)
{
    if (g_ProfilerCurrentFrame == 0) // Possibly in the process of shutting down
        return;

    // TODO: Make a better selection scheme, letting the user step through the threads one by one
    bool valid = strcmp(thread_name, "Main") == 0 || strcmp(thread_name, "sound") == 0;
    if (!valid)
    {
        return;
    }

    DM_MUTEX_SCOPED_LOCK(g_ProfilerMutex);

    DM_MEMORY_SCOPE("Profiler/Overlay");
    dmProfileRender::ProfilerFrame* frame = (dmProfileRender::ProfilerFrame*)_ctx;
    frame->m_Time = dmTime::GetMonotonicTime();

    // Prune old profiler threads
    dmProfileRender::PruneProfilerThreads(frame, frame->m_Time - 150000);

    uint32_t name_hash = dmHashString32(thread_name);
    dmProfileRender::ProfilerThread* thread = dmProfileRender::FindOrCreateProfilerThread(frame, name_hash);
    dmProfileRender::ClearProfilerThreadSamples(thread);

    thread->m_Time = frame->m_Time;

    thread->m_SamplesTotalTime = dmProfiler::SampleGetTime(root);

    //printf("Thread: %s\n", thread_name);
    const bool reverse_enabled = dmHashIsReverseHashEnabled();
    TraverseSampleTree(thread, 0, root, reverse_enabled);
}

////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////


static void TraversePropertyTree(dmProfileRender::ProfilerFrame* frame, int indent, dmProfiler::HProperty property, bool reverse_enabled, bool memory)
{
    if (memory && indent == 1)
    {
        const char* name = PropertyGetName(property);
        if ((!g_TrackDetailedMemory && strcmp(name, "rmtp_Tracked") == 0) ||
            (!g_HasGraphicsMemory && strcmp(name, "rmtp_GraphicsEstimated") == 0))
        {
            return;
        }
    }

    uint32_t name_hash = dmProfiler::PropertyGetNameHash(property);
    if (reverse_enabled && dmHashReverse32(name_hash, 0) == 0)
    {
        const char* name = dmProfiler::PropertyGetName(property);
        name_hash = dmHashString32(name ? name : "<empty_property_name>");
    }

    ProfilePropertyType type = dmProfiler::PropertyGetType(property);
    ProfilePropertyValue value = dmProfiler::PropertyGetValue(property);

    uint32_t index = frame->m_Properties.Size();
    dmProfileRender::AddProperty(frame, name_hash, type, value, indent, memory);

    dmProfiler::PropertyIterator iter;
    dmProfiler::PropertyIterateChildren(property, &iter);
    while (dmProfiler::PropertyIterateNext(&iter))
    {
        TraversePropertyTree(frame, indent + 1, iter.m_Property, reverse_enabled, memory);
    }

    // Keep the small in-game overlay readable. Parents with no exclusive Kb
    // still label their children, and the complete counters remain available.
    if (!memory || indent < 2)
    {
        return;
    }

    dmProfileRender::ProfilerProperty& row = frame->m_Properties[index];
    if (row.m_Type == PROFILE_PROPERTY_TYPE_U32 && !row.m_Value.m_U32)
    {
        if (frame->m_Properties.Size() > index + 1)
        {
            row.m_Type = PROFILE_PROPERTY_TYPE_GROUP;
        }
        else if (indent > 2 || (strcmp(PropertyGetName(property), "Unscoped") != 0 && strcmp(PropertyGetName(property), "rmtp_Lua") != 0))
        {
            frame->m_Properties.Pop();
        }
    }
}

static void PropertyTreeCallback(void* _ctx, dmProfiler::HProperty root)
{
    if (g_ProfilerCurrentFrame == 0) // Possibly in the process of shutting down
        return;

    DM_MUTEX_SCOPED_LOCK(g_ProfilerMutex);

    DM_MEMORY_SCOPE("Profiler/Overlay");
    const bool reverse_enabled = dmHashIsReverseHashEnabled();
    dmProfiler::PropertyIterator iter;
    dmProfiler::PropertyIterateChildren(root, &iter);
    while (dmProfiler::PropertyIterateNext(&iter))
    {
        const char* name = dmProfiler::PropertyGetName(iter.m_Property);
        bool memory = name && strcmp(name, "rmtp_Memory") == 0;
        TraversePropertyTree(g_ProfilerCurrentFrame, 0, iter.m_Property, reverse_enabled, memory);
    }
}

////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////

static dmExtension::Result InitializeProfiler(dmExtension::Params* params)
{
    // Should CPU sample tracking be run each step?
    // This is enabled by default in debug, but can be turned on in release via project config.
    dmProfiler::g_TrackCpuUsage = dLib::IsDebugMode();
    if (dmConfigFile::GetInt(params->m_ConfigFile, "profiler.track_cpu", 0) == 1)
    {
        dmProfiler::g_TrackCpuUsage = true;
    }

    static const luaL_reg Module_methods[] =
    {
        {"get_memory_usage",            MemoryUsage},
        {"get_cpu_usage",               CPUUsage},
        {"get_lua_ref_count",           GetLuaRefCount},
        {"enable",                      EnableProfiler},
        {"enable_ui",                   EnableProfilerUI},
        {"set_ui_mode",                 SetProfileUIMode},
        {"set_ui_view_mode",            SetProfilerUIViewMode},
        {"set_ui_memory_visible",       SetProfileUIMemoryVisible},
        {"set_ui_properties_visible",   SetProfileUIPropertiesVisible},
        {"set_ui_vsync_wait_visible",   SetProfileUIVSyncWaitVisible},
        {"recorded_frame_count",        ProfilerUIRecordedFrameCount},
        {"view_recorded_frame",         ProfilerUIViewRecordedFrame},
        {"log_text",                    ProfilerLogText},
        {"dump_frame",                  ProfilerDumpFrame},

        {"scope_begin",                 ProfilerScopeBegin},
        {"scope_end",                   ProfilerScopeEnd},

        {0, 0}
    };

    luaL_register(params->m_L, "profiler", Module_methods);

    lua_pushnumber(params->m_L, (lua_Number) dmProfileRender::PROFILER_MODE_RUN);
    lua_setfield(params->m_L, -2, "MODE_RUN");
    lua_pushnumber(params->m_L, (lua_Number) dmProfileRender::PROFILER_MODE_PAUSE);
    lua_setfield(params->m_L, -2, "MODE_PAUSE");
    lua_pushnumber(params->m_L, (lua_Number) dmProfileRender::PROFILER_MODE_SHOW_PEAK_FRAME);
    lua_setfield(params->m_L, -2, "MODE_SHOW_PEAK_FRAME");
    lua_pushnumber(params->m_L, (lua_Number) dmProfileRender::PROFILER_MODE_RECORD);
    lua_setfield(params->m_L, -2, "MODE_RECORD");

    lua_pushnumber(params->m_L, (lua_Number) dmProfileRender::PROFILER_VIEW_MODE_FULL);
    lua_setfield(params->m_L, -2, "VIEW_MODE_FULL");
    lua_pushnumber(params->m_L, (lua_Number) dmProfileRender::PROFILER_VIEW_MODE_MINIMIZED);
    lua_setfield(params->m_L, -2, "VIEW_MODE_MINIMIZED");

    lua_pop(params->m_L, 1);

    return dmExtension::RESULT_OK;
}

static dmExtension::Result UpdateProfiler(dmExtension::Params* params)
{
    if (g_TrackCpuUsage)
    {
        dmProfilerExt::SampleCpuUsage();
    }

#if !defined(NDEBUG) && !defined(DM_PROFILE_NULL)
    if (dLib::IsDebugMode())
    {
        UpdateFrameProperties(params->m_L);
    }

#else
    (void)params;
#endif

    dmProfilerExt::UpdatePlatformProfiler();

    return dmExtension::RESULT_OK;
}

static ExtensionResult PreRenderProfiler(dmExtension::Params* params)
{
    (void) params;
    AutoCloseLuaProfilerScopes();
    return EXTENSION_RESULT_OK;
}

static dmExtension::Result FinalizeProfiler(dmExtension::Params* params)
{
    AutoCloseLuaProfilerScopes();
    DeleteLuaProfilerScopeStates();
    DeleteProfilerUI();
    return dmExtension::RESULT_OK;
}

static dmExtension::Result AppInitializeProfiler(dmExtension::AppParams* params)
{
    DM_MEMORY_SCOPE("Profiler/Overlay");
    // Note that the callback might come from a different thread!
    g_ProfilerMutex = dmMutex::New();

    g_ProfilerPort = dmConfigFile::GetInt(params->m_ConfigFile, "profiler.port", 0);
    g_PeakMemoryKb = 0;

    g_ProfilerCurrentFrame = new dmProfileRender::ProfilerFrame;
    dmProfiler::SetEnabled(dmConfigFile::GetInt(params->m_ConfigFile, "profiler.enabled", 1) != 0);

    if (!ProfileIsInitialized())
    {
        ProfileInitialize();
    }

    if (!ProfileIsInitialized()) // We might use the null implementation
    {
        delete g_ProfilerCurrentFrame;
        g_ProfilerCurrentFrame = 0;
        dmMutex::Delete(g_ProfilerMutex);
        g_ProfilerMutex = 0;
        return dmExtension::RESULT_OK;
    }

    g_ProfilerThreadSortOrder.SetCapacity(7, 8);
    g_ProfilerThreadSortOrder.Put(dmHashString64("Main"), 0);
    g_ProfilerThreadSortOrder.Put(dmHashString64("sound"), 1);
    g_ProfilerThreadSortOrder.Put(dmHashString64("liveupdate"), 2);

    dmExtension::RegisterCallback(dmExtension::CALLBACK_PRE_RENDER, PreRenderProfiler);

    return dmExtension::RESULT_OK;
}

static dmExtension::Result AppFinalizeProfiler(dmExtension::AppParams* params)
{
    if (!ProfileIsInitialized()) // We might use the null implementation
    {
        return dmExtension::RESULT_OK;
    }

    dmProfiler::SetEnabled(false);
    // The profiler UI is process-static, so app-finalize must also tear it
    // down to avoid carrying prepared text layouts across engine reboots.
    DeleteProfilerUI();

    if (dmExtension::AppParamsGetAppExitCode(params) == dmExtension::APP_EXIT_CODE_EXIT)
    {
        ProfileFinalize();
    }

    if (g_ProfilerCurrentFrame)
    {
        DM_MUTEX_SCOPED_LOCK(g_ProfilerMutex);
        DeleteProfilerFrame(g_ProfilerCurrentFrame);
        g_ProfilerCurrentFrame = 0;
    }
    dmMutex::Delete(g_ProfilerMutex);
    g_ProfilerMutex = 0;
    DeleteLuaProfilerScopeStates();

    return dmExtension::RESULT_OK;
}

} // dmProfiler

static dmExtension::Result RegisterExtension(dmExtension::HExtension extension)
{
    dmExtension::SetAppInitializeFn(extension, dmProfiler::AppInitializeProfiler);
    dmExtension::SetAppFinalizeFn(extension, dmProfiler::AppFinalizeProfiler);
    dmExtension::SetInitializeFn(extension, dmProfiler::InitializeProfiler);
    dmExtension::SetUpdateFn(extension, dmProfiler::UpdateProfiler);
    dmExtension::SetFinalizeFn(extension, dmProfiler::FinalizeProfiler);
    return dmExtension::RESULT_OK;
}

DM_DECLARE_EXTENSION(ProfilerExt, RegisterExtension, 0)
