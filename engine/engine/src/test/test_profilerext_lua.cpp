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

#include <dlib/array.h>
#include <dlib/configfile.h>
#include <dlib/dstrings.h>
#include <dlib/hash.h>
#include <dlib/log.h>
#include <dlib/memprofile.h>
#include <dlib/profile.h>
#include <dlib/thread.h>
#include <extension/extension.hpp>
#include <script/script.h>
#include <testmain/testmain.h>

#include "profiler.h"
#include "profiler_private.h"

#include <string.h>

#define JC_TEST_IMPLEMENTATION
#include <jc_test/jc_test.h>

#if defined(DM_MEMORY_SCOPES)
// Reboots must switch tracking on and off without carrying counters between projects.
TEST(ProfilerMemory, ProjectLifetime)
{
    using namespace dmMemProfile;
    ScopeStats stats[MAX_SCOPES];
    dmProfiler::InitializeMemoryProfiler(false);
    ASSERT_FALSE(AreScopesEnabled());
    // An extension can consume every remaining slot before rebooting into a tracked project.
    HScope first_extension = MemoryScopeRegister(0, "EarlyExtension");
    dmProfiler::FinalizeMemoryProfiler();
    for (int i = 0; i < 2; ++i)
    {
        dmProfiler::InitializeMemoryProfiler(true);
        ASSERT_TRUE(AreScopesEnabled());
        HScope lua_heap = RegisterScopePath("Lua/Heap");
        EXPECT_NE(0U, lua_heap);
        EXPECT_LT(lua_heap, first_extension);
        HScope script_context = RegisterScope(RegisterScope(0, "Script"), "Context");
        GetScopeStats(stats);
        ASSERT_EQ(0U, stats[lua_heap].m_TotalBytes);
        ASSERT_EQ(0U, stats[script_context].m_TotalBytes);
        dmScript::ContextParams params = {};
        dmScript::HContext context = dmScript::NewContext(params);
        GetScopeStats(stats);
        EXPECT_GT(stats[lua_heap].m_LiveBytes, 0U);
        EXPECT_GT(stats[script_context].m_LiveBytes, 0U);
        // An allocation after context creation must still belong to Unscoped.
        uint64_t before = stats[0].m_LiveBytes;
        {
            dmArray<uint8_t> unscoped;
            unscoped.SetCapacity(64);
            GetScopeStats(stats);
            EXPECT_GE(stats[0].m_LiveBytes, before + 64);
        }
        dmScript::DeleteContext(context);
        dmProfiler::FinalizeMemoryProfiler();
        ASSERT_FALSE(AreScopesEnabled());
        ASSERT_FALSE(IsEnabled());
    }
}

// A C scope can end on a surviving thread after its project has stopped tracking.
TEST(ProfilerMemory, EndScopeBetweenProjects)
{
    dmProfiler::InitializeMemoryProfiler(true);
    HMemoryScope previous = MemoryScopeBegin("PreviousProject");
    EXPECT_EQ(0u, previous);
    EXPECT_NE(0u, MemoryScopeGetCurrent());
    dmProfiler::FinalizeMemoryProfiler();
    MemoryScopeEnd(previous);

    dmProfiler::InitializeMemoryProfiler(true);
    EXPECT_EQ(previous, MemoryScopeGetCurrent());
    dmProfiler::FinalizeMemoryProfiler();
}
#endif

namespace
{
    DM_PROPERTY_U32(rmtp_CachedProfilerLabel, 0, PROFILE_PROPERTY_FRAME_RESET, "#", 0);

    class ProfilerExtLuaTest : public jc_test_base_class
    {
    public:
        void SetUp() override
        {
            SetUp("");
        }

        void SetUp(const char* config)
        {
            m_ExtensionInitialized = false;
            m_AppInitialized = false;
            s_LogCaptureContext = this;

            dmLog::LogParams log_params;
            dmLog::LogInitialize(&log_params);
            dmLogRegisterListener(LogListener);

            dmConfigFile::Result config_result = dmConfigFile::LoadFromBuffer(config, strlen(config), 0, 0, &m_ConfigFile);
            ASSERT_EQ(dmConfigFile::RESULT_OK, config_result);

            dmScript::ContextParams script_context_params = {};
            script_context_params.m_ConfigFile = m_ConfigFile;
            m_Context = dmScript::NewContext(script_context_params);
            ASSERT_NE((dmScript::HContext) 0, m_Context);
            dmScript::Initialize(m_Context);
            m_L = dmScript::GetLuaState(m_Context);
            ASSERT_NE((lua_State*) 0, m_L);

            ExtensionAppParamsInitialize(&m_AppParams);
            m_AppParams.m_ConfigFile = m_ConfigFile;
            ASSERT_EQ(dmExtension::RESULT_OK, dmExtension::AppInitialize(&m_AppParams));

            ExtensionParamsInitialize(&m_Params);
            m_Params.m_L = m_L;
            m_Params.m_ConfigFile = m_ConfigFile;
            ASSERT_EQ(dmExtension::RESULT_OK, dmExtension::Initialize(&m_Params));
            m_ExtensionInitialized = true;
            m_AppInitialized = true;
        }

        void TearDown() override
        {
            if (m_ExtensionInitialized)
            {
                ASSERT_EQ(dmExtension::RESULT_OK, dmExtension::Finalize(&m_Params));
                m_ExtensionInitialized = false;
            }
            if (m_AppInitialized)
            {
                ASSERT_EQ(dmExtension::RESULT_OK, dmExtension::AppFinalize(&m_AppParams));
                m_AppInitialized = false;
            }

            ExtensionParamsFinalize(&m_Params);
            ExtensionAppParamsFinalize(&m_AppParams);

            dmScript::Finalize(m_Context);
            dmScript::DeleteContext(m_Context);
            dmConfigFile::Delete(m_ConfigFile);

            if (s_LogCaptureContext)
            {
                dmLogUnregisterListener(LogListener);
                dmLog::LogFinalize();
                s_LogCaptureContext = 0;
            }
        }

        bool RunString(const char* script)
        {
            if (luaL_dostring(m_L, script) != 0)
            {
                dmLogError("%s", lua_tostring(m_L, -1));
                lua_pop(m_L, 1);
                return false;
            }
            return true;
        }

        void FinalizeExtension()
        {
            ASSERT_TRUE(m_ExtensionInitialized);
            ASSERT_EQ(dmExtension::RESULT_OK, dmExtension::Finalize(&m_Params));
            m_ExtensionInitialized = false;
        }

        void ReinitializeWhileProfiling();

        char* GetLog()
        {
            if (s_LogCaptureContext)
            {
                dmLog::LogFinalize();
                s_LogCaptureContext = 0;
            }

            m_Log.SetCapacity(m_Log.Size() + 1);
            m_Log.Push('\0');
            return m_Log.Begin();
        }

        static void LogListener(LogSeverity severity, const char* domain, const char* formatted_string)
        {
            (void) severity;
            (void) domain;

            if (s_LogCaptureContext != 0)
            {
                s_LogCaptureContext->AppendToLog(formatted_string);
            }
        }

        void AppendToLog(const char* log)
        {
            uint32_t len = strlen(log);
            m_Log.SetCapacity(m_Log.Size() + len + 1);
            m_Log.PushArray(log, len);
        }

        dmScript::HContext  m_Context;
        dmConfigFile::HConfig m_ConfigFile;
        lua_State*          m_L;
        ExtensionAppParams  m_AppParams;
        ExtensionParams     m_Params;
        dmArray<char>       m_Log;
        bool                m_ExtensionInitialized;
        bool                m_AppInitialized;

        static ProfilerExtLuaTest* s_LogCaptureContext;
    };

    class ProfilerExtLuaInvalidSampleLimitTest : public ProfilerExtLuaTest
    {
    public:
        void SetUp() override
        {
            ProfilerExtLuaTest::SetUp("[profiler]\nmax_sample_count=invalid\n");
        }
    };

    class ProfilerExtCachedNameTest : public ProfilerExtLuaTest
    {
    public:
        void SetUp() override
        {
            ProfilerExtLuaTest::SetUp();
            dmHashEnableReverseHash(true);
        }

        void TearDown() override
        {
            ProfilerExtLuaTest::TearDown();
            dmHashEnableReverseHash(false);
        }
    };

    ProfilerExtLuaTest* ProfilerExtLuaTest::s_LogCaptureContext = 0;

    static void CheckSampleNameHashes(void* ctx, const char* thread_name, dmProfiler::HSample sample)
    {
        const char* name = dmProfiler::SampleGetName(sample);
        ASSERT_EQ(dmHashBufferNoReverse32(name, strlen(name)), dmProfiler::SampleGetNameHash(sample));
        ++*(uint32_t*)ctx;

        dmProfiler::SampleIterator iter;
        dmProfiler::SampleIterateChildren(sample, &iter);
        while (dmProfiler::SampleIterateNext(&iter))
        {
            CheckSampleNameHashes(ctx, thread_name, iter.m_Sample);
        }
    }

    static void ProfileOnWorkerThread(void* arg)
    {
        uint32_t* completed_frames = (uint32_t*) arg;
        uint64_t name_hash = 0;
        for (uint32_t i = 0; i < 128; ++i)
        {
            HProfile frame = ProfileFrameBegin();
            if (ProfileScopeBegin("worker_scope", &name_hash) != PROFILE_RESULT_OK)
                return;
            if (ProfileScopeEnd("worker_scope", name_hash) != PROFILE_RESULT_OK)
                return;
            if (ProfileFrameEnd(frame) != PROFILE_RESULT_OK)
                return;
            ++*completed_frames;
        }
    }
}

void ProfilerExtLuaTest::ReinitializeWhileProfiling()
{
    for (uint32_t i = 0; i < 16; ++i)
    {
        FinalizeExtension();
        m_AppParams.m_ExitStatus = EXTENSION_APP_EXIT_CODE_REBOOT;
        ASSERT_EQ(dmExtension::RESULT_OK, dmExtension::AppFinalize(&m_AppParams));
        m_AppInitialized = false;
        ASSERT_TRUE(ProfileIsInitialized());

        // A reboot keeps the profiler and log thread alive. A fresh worker also
        // allocates its sample pool while app initialization updates the limit.
        uint32_t completed_frames = 0;
        dmThread::Thread thread = dmThread::New(ProfileOnWorkerThread, 0x80000, &completed_frames, "profiler_test");
        m_AppParams.m_ExitStatus = EXTENSION_APP_EXIT_CODE_NONE;
        dmExtension::Result app_result = dmExtension::AppInitialize(&m_AppParams);
        m_AppInitialized = app_result == dmExtension::RESULT_OK;
        dmExtension::Result extension_result = dmExtension::Initialize(&m_Params);
        m_ExtensionInitialized = extension_result == dmExtension::RESULT_OK;
        bool script_result = RunString(
            "profiler.enable(false)\n"
            "profiler.enable(true)\n"
            "profiler.scope_begin(\"after_reinitialize\")\n"
            "profiler.scope_end()\n");
        dmThread::Join(thread);

        ASSERT_EQ(dmExtension::RESULT_OK, app_result);
        ASSERT_EQ(dmExtension::RESULT_OK, extension_result);
        ASSERT_TRUE(script_result);
        ASSERT_EQ(128u, completed_frames);
    }
}

// Verify that app reinitialization and profiler.enable() changes are safe while
// a worker collects samples and property frames. Every worker must finish all
// frames, and ThreadSanitizer must report no races on the sample limit or the
// sample/property callback pointers and their contexts.
TEST_F(ProfilerExtLuaTest, AppReinitializeWhileProfiling)
{
    if (!dmThread::PlatformHasThreadSupport())
    {
        SKIP();
    }

    ReinitializeWhileProfiling();
}

// Verify that an invalid sample limit logs a warning and app reinitialization
// completes while a worker collects samples. Reading config under the backend
// lock would invert the lock order when logging re-enters the profiler.
TEST_F(ProfilerExtLuaInvalidSampleLimitTest, AppReinitializeWhileProfiling)
{
    if (!dmThread::PlatformHasThreadSupport())
    {
        SKIP();
    }

    ReinitializeWhileProfiling();
    ASSERT_NE((char*) 0, strstr(GetLog(), "Unable to convert 'invalid' to int"));
}

// Verifies cached 64-bit and uncached scope IDs resolve to the 32-bit name
// hashes used for profiler labels.
TEST_F(ProfilerExtLuaTest, SampleNameHashesMatchLabels)
{
    ASSERT_TRUE(RunString("profiler.enable(true)"));
    ASSERT_EQ(PROFILE_RESULT_OK, ProfileSetThreadName("Main"));

    uint32_t samples_checked = 0;
    uint64_t cached_scope_hash = 0;
    HProfile frame = ProfileFrameBegin();
    dmProfiler::SetSampleTreeCallback(&samples_checked, CheckSampleNameHashes);
    ASSERT_EQ(PROFILE_RESULT_OK, ProfileScopeBegin("cached_scope", &cached_scope_hash));
    ASSERT_EQ(PROFILE_RESULT_OK, ProfileScopeBegin("uncached_scope", 0));
    ASSERT_EQ(PROFILE_RESULT_OK, ProfileScopeEnd("uncached_scope", 0));
    ASSERT_EQ(PROFILE_RESULT_OK, ProfileScopeEnd("cached_scope", cached_scope_hash));
    dmProfiler::SetSampleTreeCallback(0, 0);
    ASSERT_EQ(PROFILE_RESULT_OK, ProfileFrameEnd(frame));
    ASSERT_EQ(2u, samples_checked);
}

// Verifies cached sample and property labels recover after reverse hashing is
// enabled following collection and after their reverse entries are erased.
TEST_F(ProfilerExtCachedNameTest, CachedHashesPreserveProfilerLabels)
{
    ASSERT_TRUE(RunString("profiler.enable(true)"));
    ASSERT_EQ(PROFILE_RESULT_OK, ProfileSetThreadName("Main"));

    const char* sample_name = "cached_profiler_scope";
    const char* property_name = "rmtp_CachedProfilerLabel";
    uint32_t sample_hash = dmHashBufferNoReverse32(sample_name, strlen(sample_name));
    uint32_t property_hash = dmHashBufferNoReverse32(property_name, strlen(property_name));
    uint64_t cached_scope_hash = 0;

    dmHashEnableReverseHash(false);
    for (uint32_t i = 0; i < 4; ++i)
    {
        if (i == 1)
        {
            dmHashEnableReverseHash(true);
        }
        HProfile frame = ProfileFrameBegin();
        ASSERT_EQ(PROFILE_RESULT_OK, ProfileScopeBegin(sample_name, &cached_scope_hash));
        DM_PROPERTY_SET_U32(rmtp_CachedProfilerLabel, i);
        ASSERT_EQ(PROFILE_RESULT_OK, ProfileScopeEnd(sample_name, cached_scope_hash));
        ASSERT_EQ(PROFILE_RESULT_OK, ProfileFrameEnd(frame));

        if (i == 0)
        {
            ASSERT_EQ((const void*)0, dmHashReverse32(sample_hash, 0));
            ASSERT_EQ((const void*)0, dmHashReverse32(property_hash, 0));
        }
        else
        {
            ASSERT_STREQ(sample_name, dmHashReverseSafe32(sample_hash));
            ASSERT_STREQ(property_name, dmHashReverseSafe32(property_hash));
            dmHashReverseErase32(sample_hash);
            dmHashReverseErase32(property_hash);
        }
    }
}

TEST_F(ProfilerExtLuaTest, ScopeEndWithoutBeginRaisesLuaError)
{
    ASSERT_TRUE(RunString(
        "local ok, err = pcall(function() profiler.scope_end() end)\n"
        "assert(not ok)\n"
        "assert(string.find(err, \"profiler.scope_end() called without a matching profiler.scope_begin()\", 1, true))\n"));
}

TEST_F(ProfilerExtLuaTest, UnclosedScopesAreAutoClosedOnPreRender)
{
    ASSERT_TRUE(RunString(
        "profiler.scope_begin(\"outer\")\n"
        "profiler.scope_begin(\"inner\")\n"));

    dmExtension::PreRender(&m_Params);

    ASSERT_TRUE(RunString(
        "local ok, err = pcall(function() profiler.scope_end() end)\n"
        "assert(not ok)\n"
        "assert(string.find(err, \"profiler.scope_end() called without a matching profiler.scope_begin()\", 1, true))\n"));

    char* log = GetLog();
    ASSERT_NE((char*) 0, strstr(log, "Lua profiler scope 'inner' was not closed before the end of the frame. Auto-closing it."));
    ASSERT_NE((char*) 0, strstr(log, "Lua profiler scope 'outer' was not closed before the end of the frame. Auto-closing it."));
}

TEST_F(ProfilerExtLuaTest, CoroutineScopesAreAutoClosedOnPreRender)
{
    ASSERT_TRUE(RunString(
        "co = coroutine.create(function()\n"
        "    profiler.scope_begin(\"coroutine_outer\")\n"
        "    profiler.scope_begin(\"coroutine_inner\")\n"
        "    coroutine.yield()\n"
        "    return \"coroutine_resumed\"\n"
        "end)\n"
        "assert(coroutine.resume(co))\n"));

    lua_getglobal(m_L, "co");
    lua_State* coroutine_state = lua_tothread(m_L, -1);
    ASSERT_NE((lua_State*) 0, coroutine_state);
    ASSERT_NE(m_L, coroutine_state);
    ASSERT_EQ(m_L, dmScript::GetMainThread(coroutine_state));
    lua_pop(m_L, 1);

    dmExtension::PreRender(&m_Params);

    ASSERT_TRUE(RunString(
        "local ok, value = coroutine.resume(co)\n"
        "assert(ok)\n"
        "assert(value == \"coroutine_resumed\")\n"
        "assert(coroutine.status(co) == \"dead\")\n"
        "co = nil\n"));

    char* log = GetLog();
    ASSERT_NE((char*) 0, strstr(log, "Lua profiler scope 'coroutine_inner' was not closed before the end of the frame. Auto-closing it."));
    ASSERT_NE((char*) 0, strstr(log, "Lua profiler scope 'coroutine_outer' was not closed before the end of the frame. Auto-closing it."));
}

TEST_F(ProfilerExtLuaTest, CoroutineScopesAreAutoClosedOnFinalize)
{
    ASSERT_TRUE(RunString(
        "co = coroutine.create(function()\n"
        "    profiler.scope_begin(\"coroutine_finalize\")\n"
        "end)\n"
        "assert(coroutine.resume(co))\n"));

    FinalizeExtension();
    ASSERT_TRUE(RunString(
        "co = nil\n"));

    char* log = GetLog();
    ASSERT_NE((char*) 0, strstr(log, "Lua profiler scope 'coroutine_finalize' was not closed before the end of the frame. Auto-closing it."));
}

TEST_F(ProfilerExtLuaTest, ExcessiveUniqueScopesDoNotHangProfiler)
{
    ASSERT_TRUE(RunString(
        "profiler.scope_begin(\"overflow_root\")\n"
        "for i = 1, 4200 do\n"
        "    profiler.scope_begin(\"overflow_child_\" .. i)\n"
        "    profiler.scope_end()\n"
        "end\n"
        "profiler.scope_end()\n"
        "profiler.scope_begin(\"after_overflow\")\n"
        "profiler.scope_end()\n"));

    char* log = GetLog();
    ASSERT_NE((char*) 0, strstr(log, "Lua profiler scope 'overflow_child_"));
    ASSERT_NE((char*) 0, strstr(log, "exceeded the profiler sample limit"));
}

TEST_F(ProfilerExtLuaTest, GarbageCollectedCoroutineScopeStateIsReleasedOnPreRender)
{
    ASSERT_TRUE(RunString(
        "weak_threads = setmetatable({}, { __mode = \"v\" })\n"
        "do\n"
        "    local co = coroutine.create(function()\n"
        "        profiler.scope_begin(\"coroutine_gc\")\n"
        "    end)\n"
        "    assert(coroutine.resume(co))\n"
        "    assert(coroutine.status(co) == \"dead\")\n"
        "    weak_threads[1] = co\n"
        "    co = nil\n"
        "end\n"
        "collectgarbage(\"collect\")\n"
        "collectgarbage(\"collect\")\n"
        "assert(weak_threads[1] == nil)\n"
        "local scratch = {}\n"
        "for i = 1, 2048 do\n"
        "    scratch[i] = string.rep(tostring(i), 32)\n"
        "end\n"));

    // The profiler tracks coroutine scope state via a raw lua_State*.
    // The coroutine can already be GC'd here, but PreRender() must still
    // be able to auto-close and remove the stale non-main-thread state.
    dmExtension::PreRender(&m_Params);

    ASSERT_TRUE(RunString(
        "weak_threads = nil\n"));

    char* log = GetLog();
    ASSERT_NE((char*) 0, strstr(log, "Lua profiler scope 'coroutine_gc' was not closed before the end of the frame. Auto-closing it."));

}

static dmProfiler::HProperty FindChildProperty(dmProfiler::HProperty parent, const char* name)
{
    dmProfiler::PropertyIterator it;
    dmProfiler::PropertyIterateChildren(parent, &it);
    while (dmProfiler::PropertyIterateNext(&it))
    {
        if (strcmp(dmProfiler::PropertyGetName(it.m_Property), name) == 0)
        {
            return it.m_Property;
        }
    }

    return 0;
}

struct MemorySummary
{
    uint32_t m_Current;
    uint32_t m_Peak;
    uint32_t m_Lua;
};

static void ReadMemorySummary(void* ctx, dmProfiler::HProperty root)
{
    using namespace dmProfiler;
    HProperty memory = FindChildProperty(root, "rmtp_Memory");
    ASSERT_NE((HProperty)0, memory);
    ASSERT_EQ(PROFILE_PROPERTY_TYPE_GROUP, PropertyGetType(memory));
    HProperty current = FindChildProperty(memory, "rmtp_Current");
    HProperty peak = FindChildProperty(memory, "rmtp_Peak");
    ASSERT_NE((HProperty)0, current);
    ASSERT_NE((HProperty)0, peak);
    HProperty lua = FindChildProperty(current, "rmtp_Lua");
    ASSERT_NE((HProperty)0, lua);
    MemorySummary* summary = (MemorySummary*)ctx;
    summary->m_Current = PropertyGetValue(current).m_U32;
    summary->m_Peak = PropertyGetValue(peak).m_U32;
    summary->m_Lua = PropertyGetValue(lua).m_U32;
}

// Hiding either section must leave the platform peak and Lua summary available without allocation hooks.
TEST_F(ProfilerExtLuaTest, MemorySummaryWithoutScopes)
{
    ASSERT_FALSE(dmMemProfile::AreScopesEnabled());
    ASSERT_TRUE(RunString(
                    "profiler.enable_ui(true)\n"
                    "profiler.set_ui_memory_visible(false)\n"
                    "profiler.set_ui_properties_visible(false)\n"
                    "assert(not pcall(profiler.set_ui_memory_visible, 1))\n"
                    "assert(not pcall(profiler.set_ui_properties_visible, 'yes'))\n"));
    MemorySummary summary = {};
    dmProfiler::SetPropertyTreeCallback(&summary, ReadMemorySummary);
    uint32_t peak = 0;
    for (uint32_t i = 0; i < 2; ++i)
    {
        HProfile frame = ProfileFrameBegin();
        // Standalone tests have no Android app for the platform profiler update.
        dmProfiler::UpdateFrameProperties(m_L);
        ASSERT_EQ(PROFILE_RESULT_OK, ProfileFrameEnd(frame));
        peak = summary.m_Current > peak ? summary.m_Current : peak;
        ASSERT_EQ(peak, summary.m_Peak);
        ASSERT_GT(summary.m_Lua, 0U);
        ASSERT_EQ(dmScript::GetLuaGCCount(m_L), summary.m_Lua);
    }

    dmProfiler::SetPropertyTreeCallback(0, 0);
    ASSERT_FALSE(dmMemProfile::AreScopesEnabled());
}

#if defined(DM_MEMORY_SCOPES)
static void CheckMemoryProperties(void* ctx, dmProfiler::HProperty root)
{
    using namespace dmProfiler;
    using namespace dmMemProfile;
    HProperty memory = FindChildProperty(root, "rmtp_Memory");
    ASSERT_NE((HProperty)0, memory);
    HProperty group = FindChildProperty(memory, "rmtp_Tracked");
    ASSERT_NE((HProperty)0, group);
    PropertyIterator iter;
    PropertyIterateChildren(group, &iter);
    HProperty last = 0;
    while (PropertyIterateNext(&iter))
    {
        last = iter.m_Property;
    }

    ASSERT_NE((HProperty)0, last);
    ASSERT_STREQ("Debug", PropertyGetName(last));
    ASSERT_NE((HProperty)0, FindChildProperty(last, "ReverseHash"));
    HProperty current = FindChildProperty(memory, "rmtp_Current");
    ASSERT_NE((HProperty)0, current);
    HProperty lua = FindChildProperty(current, "rmtp_Lua");
    ASSERT_NE((HProperty)0, lua);
    const HScope lua_heap = RegisterScope(RegisterScope(0, "Lua"), "Heap");
    uint32_t sum = 0;
    ScopeStats stats[MAX_SCOPES];
    HProperty rows[MAX_SCOPES];
    uint32_t count = GetScopeStats(stats);
    for (uint32_t i = 0; i < count; ++i)
    {
        HScope parent = GetScopeParent(i);
        rows[i] = i == lua_heap ? lua : FindChildProperty(parent ? rows[parent] : group, GetScopeLabel(i));
        ASSERT_NE((HProperty)0, rows[i]);
        ASSERT_EQ(PROFILE_PROPERTY_TYPE_U32, PropertyGetType(rows[i]));
        sum += PropertyGetValue(rows[i]).m_U32;
    }

    ASSERT_GE(PropertyGetValue(group).m_U32, sum);
    ASSERT_LT(PropertyGetValue(group).m_U32, sum + count);
    ASSERT_EQ((HProperty)0, FindChildProperty(rows[GetScopeParent(lua_heap)], "Heap"));
    *(uint32_t*)ctx = PropertyGetValue(lua).m_U32;
}

// The basic profiler must follow frees and keep Debug last as new scopes appear.
TEST_F(ProfilerExtLuaTest, LiveMemoryProperties)
{
    dmProfiler::InitializeMemoryProfiler(true);
    MemoryScopeRegister(MemoryScopeRegister(0, "Debug"), "ReverseHash");
    dmMemProfile::Heap heap = {};
    heap.m_Scope = dmMemProfile::RegisterScope(dmMemProfile::RegisterScope(0, "Lua"), "Heap");
    dmMemProfile::RecordHeapResize(&heap, 0, 4096);
    uint32_t lua_kib = ~0U;
    dmProfiler::SetPropertyTreeCallback(&lua_kib, CheckMemoryProperties);
    HProfile frame = ProfileFrameBegin();
    dmProfiler::UpdateFrameProperties(m_L);
    ASSERT_EQ(PROFILE_RESULT_OK, ProfileFrameEnd(frame));
    ASSERT_EQ(4U, lua_kib);

    dmMemProfile::ReleaseHeap(&heap);
    // Games can register more scopes than the original 256 property slots.
    // CheckMemoryProperties must find even the last child on the next frame.
    HMemoryScope parent = MemoryScopeRegister(0, "Late");
    for (uint32_t i = 0; i < 320; ++i)
    {
        char name[32];
        dmSnPrintf(name, sizeof(name), "Scope%u", i);
        heap.m_Scope = MemoryScopeRegister(parent, name);
        ASSERT_NE(0U, heap.m_Scope);
    }

    dmMemProfile::RecordHeapResize(&heap, 0, 2048);
    frame = ProfileFrameBegin();
    dmProfiler::UpdateFrameProperties(m_L);
    ASSERT_EQ(PROFILE_RESULT_OK, ProfileFrameEnd(frame));
    ASSERT_EQ(0U, lua_kib);
    dmMemProfile::ReleaseHeap(&heap);
    dmProfiler::SetPropertyTreeCallback(0, 0);
    dmProfiler::FinalizeMemoryProfiler();
}
#endif

extern "C" void dmExportedSymbols();

int main(int argc, char **argv)
{
    dmExportedSymbols();
    TestMainPlatformInit();
    jc_test_init(&argc, argv);
    return jc_test_run_all();
}
