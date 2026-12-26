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

#include <stdint.h>
#define JC_TEST_IMPLEMENTATION
#include <jc_test/jc_test.h>

#include <dlib/condition_variable.h>
#include <dlib/configfile.h>
#include <dlib/dlib.h>
#include <dlib/log.h>
#include <dlib/socket.h>
#include <extension/extension.hpp>

#if defined(_WIN32)
#include <dmsdk/dlib/safe_windows.h>
#else
#include <pthread.h>
#endif

// Inspect retained allocations without adding a production API for the tests.
#include "../basic/profiler_basic.cpp"

struct CapturedSamples
{
    uint32_t m_Count;
    bool     m_Valid;
};

static void CaptureSample(void* ctx, const char* thread_name, dmProfiler::HSample sample)
{
    CapturedSamples* captured = (CapturedSamples*)ctx;
    ++captured->m_Count;
    captured->m_Valid = captured->m_Valid && strcmp(thread_name, "ShortLived") == 0 && strcmp(dmProfiler::SampleGetName(sample), "thread_scope") == 0;
}

static void IgnoreSample(void*, const char*, dmProfiler::HSample)
{
}

static uintptr_t GetCurrentThreadIdentity()
{
#if defined(_WIN32)
    // GetCurrentThread returns the same pseudo handle value on every thread.
    return (uintptr_t)::GetCurrentThreadId();
#else
    return (uintptr_t)dmThread::GetCurrentThread();
#endif
}

struct LogStartupContext
{
    dmMutex::HMutex                         m_Mutex;
    dmConditionVariable::HConditionVariable m_Changed;
    uintptr_t                               m_LogThreadId;
    bool                                    m_FirstMessageDispatched;
    bool                                    m_ContinueDispatch;
    bool                                    m_SecondMessageDispatched;
};

static LogStartupContext* g_LogStartupContext = 0;

static void LogStartupListener(LogSeverity, const char*, const char* text)
{
    LogStartupContext* context = g_LogStartupContext;
    if (strstr(text, "profiler startup first"))
    {
        DM_MUTEX_SCOPED_LOCK(context->m_Mutex);
        context->m_LogThreadId = GetCurrentThreadIdentity();
        context->m_FirstMessageDispatched = true;
        dmConditionVariable::Signal(context->m_Changed);
        while (!context->m_ContinueDispatch)
        {
            dmConditionVariable::Wait(context->m_Changed, context->m_Mutex);
        }
    }
    else if (strstr(text, "profiler startup second"))
    {
        DM_MUTEX_SCOPED_LOCK(context->m_Mutex);
        context->m_SecondMessageDispatched = true;
        dmConditionVariable::Signal(context->m_Changed);
    }
}

// Verifies that a log dispatch opened before ProfilerBasic registration can
// finish after app initialization, guarding against an unmatched scope end.
TEST(ProfilerBasic, LogDispatchSpansAppInitialization)
{
    if (!dLib::FeaturesSupported(DM_FEATURE_BIT_SOCKET_SERVER_TCP | DM_FEATURE_BIT_THREADS))
    {
        SKIP();
    }

    ProfilerBasic();
    ProfileInitialize();
    dmSocket::Initialize();

    dmLog::LogParams log_params = {};
    dmLog::LogInitialize(&log_params);

    const char config_data[] = "[profiler]\n";
    dmConfigFile::HConfig config = 0;
    dmConfigFile::Result config_result = dmConfigFile::LoadFromBuffer(config_data, sizeof(config_data) - 1, 0, 0, &config);
    ASSERT_EQ(dmConfigFile::RESULT_OK, config_result);

    LogStartupContext context = {};
    context.m_Mutex = dmMutex::New();
    context.m_Changed = dmConditionVariable::New();
    g_LogStartupContext = &context;
    dmLogRegisterListener(LogStartupListener);

    dmExtension::AppParams app_params;
    ExtensionAppParamsInitialize(&app_params);
    app_params.m_ConfigFile = config;

    uintptr_t main_thread_id = GetCurrentThreadIdentity();
    dmLogInfo("profiler startup first");
    {
        DM_MUTEX_SCOPED_LOCK(context.m_Mutex);
        while (!context.m_FirstMessageDispatched)
        {
            dmConditionVariable::Wait(context.m_Changed, context.m_Mutex);
        }
    }

    dmExtension::Result app_result = dmExtension::AppInitialize(&app_params);
    bool backend_registered = g_ProfileContext != 0;
    // InternalDispatch has already detached the first batch. This message
    // proves that its scope ended before we tear down the logger.
    dmLogInfo("profiler startup second");
    {
        DM_MUTEX_SCOPED_LOCK(context.m_Mutex);
        context.m_ContinueDispatch = true;
        dmConditionVariable::Signal(context.m_Changed);
        while (!context.m_SecondMessageDispatched)
        {
            dmConditionVariable::Wait(context.m_Changed, context.m_Mutex);
        }
    }

    dmLogUnregisterListener(LogStartupListener);
    g_LogStartupContext = 0;
    dmLog::LogFinalize();
    ProfileFinalize();
    app_params.m_ExitStatus = EXTENSION_APP_EXIT_CODE_EXIT;
    dmExtension::Result finalize_result = dmExtension::AppFinalize(&app_params);
    ExtensionAppParamsFinalize(&app_params);
    dmConfigFile::Delete(config);
    dmConditionVariable::Delete(context.m_Changed);
    dmMutex::Delete(context.m_Mutex);
    dmSocket::Finalize();

    ASSERT_NE(main_thread_id, context.m_LogThreadId);
    ASSERT_EQ(dmExtension::RESULT_OK, app_result);
    ASSERT_TRUE(backend_registered);
    ASSERT_EQ(dmExtension::RESULT_OK, finalize_result);
}

static void ProfileScopes(void* arg)
{
    ProfileResult* result = (ProfileResult*)arg;
    uint64_t name_hash = 0;
    *result = ProfileScopeBegin("thread_scope", &name_hash);
    if (*result == PROFILE_RESULT_OK)
    {
        *result = ProfileScopeEnd("thread_scope", name_hash);
    }
}

static void ProfileThread(void* arg)
{
    ProfileResult* result = (ProfileResult*)arg;
    *result = ProfileThreadEntered("ShortLived");
    if (*result == PROFILE_RESULT_OK)
    {
        ProfileScopes(arg);
    }
}

static void NameThread(void* arg)
{
    *(ProfileResult*)arg = ProfileSetThreadName("NameOnly");
}

class ProfilerBasicTest : public jc_test_base_class
{
    public:
    void SetUp()
    {
        ProfileInitialize();
        ProfileRegisterProfiler(g_ProfilerName, &g_Listener, SetPropertyU32Batch);
        m_Samples.m_Count = 0;
        m_Samples.m_Valid = true;
        dmProfiler::SetSampleTreeCallback(&m_Samples, CaptureSample);
    }

    void TearDown()
    {
        dmProfiler::SetSampleTreeCallback(0, 0);
        if (ProfileIsInitialized())
        {
            ProfileFinalize();
        }
        ProfileUnregisterProfiler(g_ProfilerName);
    }

    CapturedSamples m_Samples;
};

// Runtime counters must be visible immediately and reset to their defaults after the frame.
TEST_F(ProfilerBasicTest, PropertyBatch)
{
    const uint32_t count = PROFILER_MAX_NUM_PROPERTIES > 335 ? 335 : 200;
    ProfilePropertyU32 properties[count];
    for (uint32_t i = 0; i < count; ++i)
    {
        properties[i].m_Idx = ProfileCreatePropertyU32("Counter", "Kb", 7, PROFILE_PROPERTY_FRAME_RESET, 0);
        ASSERT_NE((ProfileIdx)PROFILE_PROPERTY_INVALID_IDX, properties[i].m_Idx);
        properties[i].m_Value = i;
    }

    HProfile frame = ProfileFrameBegin();
    ProfilePropertySetU32Batch(properties, count);
    for (uint32_t i = 0; i < count; ++i)
    {
        PropertyData* data = GetPropertyDataFromIdx(properties[i].m_Idx);
        ASSERT_TRUE(data->m_Used);
        ASSERT_EQ(i, data->m_Value.m_U32);
    }

    ASSERT_EQ(PROFILE_RESULT_OK, ProfileFrameEnd(frame));
    for (uint32_t i = 0; i < count; ++i)
    {
        PropertyData* data = GetPropertyDataFromIdx(properties[i].m_Idx);
        ASSERT_FALSE(data->m_Used);
        ASSERT_EQ(7U, data->m_Value.m_U32);
    }
}

// Verifies automatic thread names and completed sample delivery before each
// worker's pool and name are reclaimed, guarding against the growth in #13704.
TEST_F(ProfilerBasicTest, ReclaimsExitedThreads)
{
    uint64_t main_name_hash = 0;
    ASSERT_EQ(PROFILE_RESULT_OK, ProfileScopeBegin("main_scope", &main_name_hash));
    uint32_t thread_count = g_ProfileContext->m_ThreadData.Size();
    uint32_t name_count = g_ProfileContext->m_ThreadNames.Size();
    for (uint32_t i = 0; i < 32; ++i)
    {
        ProfileResult result = PROFILE_RESULT_NOT_INITIALIZED;
        dmThread::Thread thread = dmThread::New(ProfileScopes, 0x80000, &result, "ShortLived");
        dmThread::Join(thread);

        ASSERT_EQ(PROFILE_RESULT_OK, result);
        ASSERT_EQ(thread_count, g_ProfileContext->m_ThreadData.Size());
        ASSERT_EQ(name_count, g_ProfileContext->m_ThreadNames.Size());
    }
    ASSERT_EQ(32u, m_Samples.m_Count);
    ASSERT_TRUE(m_Samples.m_Valid);
    dmProfiler::SetSampleTreeCallback(0, 0);
    ASSERT_EQ(PROFILE_RESULT_OK, ProfileScopeEnd("main_scope", main_name_hash));
}

// Verifies that naming a thread without opening a scope does not retain its
// name after exit, guarding against cleanup being tied only to sample allocation.
TEST_F(ProfilerBasicTest, ReclaimsNamedThreadsWithoutSamples)
{
    uint32_t thread_count = g_ProfileContext->m_ThreadData.Size();
    uint32_t name_count = g_ProfileContext->m_ThreadNames.Size();
    ProfileResult result = PROFILE_RESULT_NOT_INITIALIZED;
    dmThread::Thread thread = dmThread::New(NameThread, 0x80000, &result, "name_only");
    dmThread::Join(thread);

    ASSERT_EQ(PROFILE_RESULT_OK, result);
    ASSERT_EQ(thread_count, g_ProfileContext->m_ThreadData.Size());
    ASSERT_EQ(name_count, g_ProfileContext->m_ThreadNames.Size());
    ASSERT_EQ(0u, m_Samples.m_Count);
}

#if defined(_WIN32)
static DWORD WINAPI NativeProfileThread(void* arg)
{
    ProfileThread(arg);
    ProfileThreadExited();
    return 0;
}
#else
static void* NativeProfileThread(void* arg)
{
    ProfileThread(arg);
    ProfileThreadExited();
    return 0;
}
#endif

// Verifies explicit cleanup for threads created outside dmThread, guarding
// against native extension threads retaining profiler pools and names.
TEST_F(ProfilerBasicTest, ExternalThreadsUseExplicitLifecycle)
{
    uint32_t thread_count = g_ProfileContext->m_ThreadData.Size();
    uint32_t name_count = g_ProfileContext->m_ThreadNames.Size();
    ProfileResult result = PROFILE_RESULT_NOT_INITIALIZED;
#if defined(_WIN32)
    HANDLE thread = CreateThread(0, 0, NativeProfileThread, &result, 0, 0);
    ASSERT_NE((HANDLE)0, thread);
    ASSERT_EQ((DWORD)WAIT_OBJECT_0, WaitForSingleObject(thread, INFINITE));
    ASSERT_TRUE(CloseHandle(thread));
#else
    pthread_t thread;
    ASSERT_EQ(0, pthread_create(&thread, 0, NativeProfileThread, &result));
    ASSERT_EQ(0, pthread_join(thread, 0));
#endif
    ASSERT_EQ(PROFILE_RESULT_OK, result);
    ASSERT_EQ(thread_count, g_ProfileContext->m_ThreadData.Size());
    ASSERT_EQ(name_count, g_ProfileContext->m_ThreadNames.Size());
    ASSERT_EQ(1u, m_Samples.m_Count);
    ASSERT_TRUE(m_Samples.m_Valid);
}

struct WaitingThreadContext
{
    dmMutex::HMutex                         m_Mutex;
    dmConditionVariable::HConditionVariable m_Changed;
    ProfileResult                           m_Result;
    bool                                    m_Ready;
    bool                                    m_Exit;
    bool                                    m_ProfileAfterWait;
};

static void WaitingThread(void* arg)
{
    WaitingThreadContext* context = (WaitingThreadContext*)arg;
    ProfileThread(&context->m_Result);
    {
        DM_MUTEX_SCOPED_LOCK(context->m_Mutex);
        context->m_Ready = true;
        dmConditionVariable::Signal(context->m_Changed);
        while (!context->m_Exit)
        {
            dmConditionVariable::Wait(context->m_Changed, context->m_Mutex);
        }
    }
    if (context->m_ProfileAfterWait)
    {
        ProfileThread(&context->m_Result);
    }
}

// Verifies that the proxy's exit notification after profiler shutdown safely
// skips already-released data, guarding against access to the destroyed context.
TEST_F(ProfilerBasicTest, ThreadExitsAfterProfilerShutdown)
{
    WaitingThreadContext context = {};
    context.m_Mutex = dmMutex::New();
    context.m_Changed = dmConditionVariable::New();
    dmThread::Thread thread = dmThread::New(WaitingThread, 0x80000, &context, "waiting_profiler");
    {
        DM_MUTEX_SCOPED_LOCK(context.m_Mutex);
        while (!context.m_Ready)
        {
            dmConditionVariable::Wait(context.m_Changed, context.m_Mutex);
        }
    }

    ProfileFinalize();
    {
        DM_MUTEX_SCOPED_LOCK(context.m_Mutex);
        context.m_Exit = true;
        dmConditionVariable::Signal(context.m_Changed);
    }
    dmThread::Join(thread);
    dmConditionVariable::Delete(context.m_Changed);
    dmMutex::Delete(context.m_Mutex);

    ASSERT_EQ(PROFILE_RESULT_OK, context.m_Result);
    ASSERT_EQ((ProfileContext*)0, g_ProfileContext);
    ASSERT_EQ(1u, m_Samples.m_Count);
    ASSERT_TRUE(m_Samples.m_Valid);
}

// Verifies that a thread can register fresh samples after profiler restart and
// reclaim only its current records on exit, guarding against stale TLS state.
TEST_F(ProfilerBasicTest, ThreadSurvivesProfilerRestart)
{
    WaitingThreadContext context = {};
    context.m_Mutex = dmMutex::New();
    context.m_Changed = dmConditionVariable::New();
    context.m_ProfileAfterWait = true;
    dmThread::Thread thread = dmThread::New(WaitingThread, 0x80000, &context, "restarting_profiler");
    {
        DM_MUTEX_SCOPED_LOCK(context.m_Mutex);
        while (!context.m_Ready)
        {
            dmConditionVariable::Wait(context.m_Changed, context.m_Mutex);
        }
    }

    ProfileFinalize();
    ProfileInitialize();
    uint32_t thread_count = g_ProfileContext->m_ThreadData.Size();
    uint32_t name_count = g_ProfileContext->m_ThreadNames.Size();
    {
        DM_MUTEX_SCOPED_LOCK(context.m_Mutex);
        context.m_Exit = true;
        dmConditionVariable::Signal(context.m_Changed);
    }
    dmThread::Join(thread);
    dmConditionVariable::Delete(context.m_Changed);
    dmMutex::Delete(context.m_Mutex);

    ASSERT_EQ(PROFILE_RESULT_OK, context.m_Result);
    ASSERT_EQ(thread_count, g_ProfileContext->m_ThreadData.Size());
    ASSERT_EQ(name_count, g_ProfileContext->m_ThreadNames.Size());
    ASSERT_EQ(2u, m_Samples.m_Count);
    ASSERT_TRUE(m_Samples.m_Valid);
}

class ProfilerBasicMemoryTest : public ProfilerBasicTest
{
    public:
    void SetUp()
    {
        ProfilerBasicTest::SetUp();
        m_PreviousLimit = g_MaxSampleCount;
        g_MaxSampleCount = 4096;
        dmProfiler::SetSampleTreeCallback(0, IgnoreSample);
    }

    void TearDown()
    {
        g_MaxSampleCount = m_PreviousLimit;
        ProfilerBasicTest::TearDown();
    }

    ThreadData* GetThreadData()
    {
        return GetOrCreateThreadData(g_ProfileContext, GetThreadId());
    }

    uint32_t m_PreviousLimit;
};

// Verifies lazy entry, repeated exit and re-entry on an existing thread,
// guarding against eager sample pools, stale tokens and double cleanup.
TEST_F(ProfilerBasicTest, ExplicitThreadLifecycle)
{
    dmProfiler::SetSampleTreeCallback(0, IgnoreSample);
    ASSERT_EQ(PROFILE_RESULT_OK, ProfileThreadEntered("ExplicitThread"));
    int32_t thread_id = GetThreadId();
    ASSERT_STREQ("ExplicitThread", GetThreadNameNoLock(thread_id));
    ASSERT_EQ(0u, g_ProfileContext->m_ThreadData.Size());

    uint64_t name_hash = 0;
    ASSERT_EQ(PROFILE_RESULT_OK, ProfileScopeBegin("explicit_scope", &name_hash));
    ASSERT_EQ(PROFILE_RESULT_OK, ProfileScopeEnd("explicit_scope", name_hash));
    ASSERT_EQ(1u, g_ProfileContext->m_ThreadData.Size());
    ASSERT_EQ(PROFILE_RESULT_OK, ProfileThreadExited());
    ASSERT_EQ((void*)0, dmThread::GetTlsValue(g_TlsKey));
    ASSERT_EQ(0u, g_ProfileContext->m_ThreadData.Size());
    ASSERT_EQ(0u, g_ProfileContext->m_ThreadNames.Size());
    ASSERT_EQ(PROFILE_RESULT_OK, ProfileThreadExited());

    ASSERT_EQ(PROFILE_RESULT_OK, ProfileThreadEntered("ReenteredThread"));
    ASSERT_STREQ("ReenteredThread", GetThreadNameNoLock(GetThreadId()));
    ASSERT_EQ(0u, g_ProfileContext->m_ThreadData.Size());
    ASSERT_EQ(PROFILE_RESULT_OK, ProfileScopeBegin("explicit_scope", &name_hash));
    ASSERT_EQ(PROFILE_RESULT_OK, ProfileScopeEnd("explicit_scope", name_hash));
    ASSERT_EQ(PROFILE_RESULT_OK, ProfileThreadExited());
    ASSERT_EQ(0u, g_ProfileContext->m_ThreadData.Size());
    ASSERT_EQ(0u, g_ProfileContext->m_ThreadNames.Size());
}

// Verifies that disabled capture allocates no sample pages or names and that
// enabling capture inside a skipped tree starts recording at the next root.
TEST_F(ProfilerBasicTest, EnablingCaptureWaitsForNextRoot)
{
    dmProfiler::SetSampleTreeCallback(0, 0);
    ASSERT_EQ(PROFILE_RESULT_OK, ProfileThreadEntered("ShortLived"));
    uint64_t root_hash = 0;
    uint64_t child_hash = 0;
    ASSERT_EQ(PROFILE_RESULT_OK, ProfileScopeBegin("skipped_root", &root_hash));
    ASSERT_EQ(PROFILE_RESULT_OK, ProfileScopeBegin("skipped_child", &child_hash));
    dmProfiler::SetSampleTreeCallback(&m_Samples, CaptureSample);
    ASSERT_EQ(PROFILE_RESULT_OK, ProfileScopeEnd("skipped_child", child_hash));
    ASSERT_EQ(PROFILE_RESULT_OK, ProfileScopeBegin("skipped_child", &child_hash));
    ASSERT_EQ(PROFILE_RESULT_OK, ProfileScopeEnd("skipped_child", child_hash));
    ASSERT_EQ(PROFILE_RESULT_OK, ProfileScopeEnd("skipped_root", root_hash));

    ThreadData* td = GetOrCreateThreadData(g_ProfileContext, GetThreadId());
    ASSERT_TRUE(td->m_SamplePages.Empty());
    ASSERT_TRUE(g_ProfileContext->m_Names.Empty());
    ASSERT_EQ(0u, m_Samples.m_Count);

    ProfileResult result = PROFILE_RESULT_NOT_INITIALIZED;
    ProfileScopes(&result);
    ASSERT_EQ(PROFILE_RESULT_OK, result);
    ASSERT_EQ(1u, m_Samples.m_Count);
    ASSERT_TRUE(m_Samples.m_Valid);
}

// Verifies that disabling capture lets an open tree unwind, suppresses its
// delivery, and skips collection for later root scopes.
TEST_F(ProfilerBasicTest, DisablingCaptureLetsActiveTreeUnwind)
{
    uint64_t root_hash = 0;
    uint64_t child_hash = 0;
    ASSERT_EQ(PROFILE_RESULT_OK, ProfileScopeBegin("recorded_root", &root_hash));
    dmProfiler::SetSampleTreeCallback(0, 0);
    ASSERT_EQ(PROFILE_RESULT_OK, ProfileScopeBegin("recorded_child", &child_hash));
    ThreadData* td = GetOrCreateThreadData(g_ProfileContext, GetThreadId());
    ASSERT_EQ(2u, td->m_SampleCount);
    ASSERT_EQ(PROFILE_RESULT_OK, ProfileScopeEnd("recorded_child", child_hash));
    ASSERT_EQ(PROFILE_RESULT_OK, ProfileScopeEnd("recorded_root", root_hash));
    ASSERT_EQ(0u, m_Samples.m_Count);

    uint64_t skipped_hash = 0;
    ASSERT_EQ(PROFILE_RESULT_OK, ProfileScopeBegin("skipped_root", &skipped_hash));
    ASSERT_EQ(0u, td->m_SampleCount);
    ASSERT_EQ(PROFILE_RESULT_OK, ProfileScopeEnd("skipped_root", skipped_hash));
    ASSERT_EQ(&td->m_Root, td->m_CurrentSample);
}

#if defined(DM_MEMORY_SCOPES)
// Growing the sample tree in an extension must leave its memory with the Basic profiler.
TEST_F(ProfilerBasicMemoryTest, SamplePageOwner)
{
    dmMemProfile::Initialize();
    const HMemoryScope owner = MemoryScopeRegister(MemoryScopeRegister(0, "Profiler"), "Basic");
    const HMemoryScope caller = MemoryScopeRegister(0, "Caller");
    {
        DM_MEMORY_SCOPE("Caller");
        uint64_t name_hash = 0;
        EXPECT_EQ(PROFILE_RESULT_OK, ProfileScopeBegin("sample", &name_hash));
        EXPECT_EQ(PROFILE_RESULT_OK, ProfileScopeEnd("sample", name_hash));
        EXPECT_EQ(caller, MemoryScopeGetCurrent());
    }

    dmMemProfile::ScopeStats stats[dmMemProfile::MAX_SCOPES];
    uint32_t count = dmMemProfile::GetScopeStats(stats);
    EXPECT_GE(stats[owner].m_LiveBytes, g_SamplePageSize * sizeof(Sample));
    for (uint32_t i = 1; i < count; ++i)
    {
        EXPECT_STRNE("Caller/Profiler", dmMemProfile::GetScopeName(i));
    }

    dmMemProfile::Finalize();
}
#endif

// Verifies that small trees allocate and reuse one sample page, guarding against
// reserving the full configured sample limit for every lightly used thread.
TEST_F(ProfilerBasicMemoryTest, SmallTreesReuseOnePage)
{
    ThreadData* td = GetThreadData();
    ASSERT_EQ(0u, td->m_SamplePages.Size());
    uint64_t name_hash = 0;
    ASSERT_EQ(PROFILE_RESULT_OK, ProfileScopeBegin("small_tree", &name_hash));
    ASSERT_EQ(1u, td->m_SamplePages.Size());
    ASSERT_EQ(1u, td->m_SampleCount);
    Sample* page = td->m_SamplePages[0];
    ASSERT_EQ(PROFILE_RESULT_OK, ProfileScopeEnd("small_tree", name_hash));
    ASSERT_EQ(0u, td->m_SampleCount);

    ASSERT_EQ(PROFILE_RESULT_OK, ProfileScopeBegin("small_tree", &name_hash));
    ASSERT_EQ(1u, td->m_SamplePages.Size());
    ASSERT_EQ(page, td->m_SamplePages[0]);
    ASSERT_EQ(1u, td->m_CurrentSample->m_CallCount);
    ASSERT_EQ(PROFILE_RESULT_OK, ProfileScopeEnd("small_tree", name_hash));
}

// Verifies pointer stability, sibling order and repeated-scope aggregation across
// page-directory growth, guarding against moved samples or broken child links.
TEST_F(ProfilerBasicMemoryTest, WideTreePreservesOrderAndAggregation)
{
    uint64_t root_hash = 0;
    ASSERT_EQ(PROFILE_RESULT_OK, ProfileScopeBegin("wide_tree", &root_hash));
    ThreadData* td = GetThreadData();
    Sample* root = td->m_CurrentSample;
    Sample* first_child = 0;
    const uint32_t child_count = g_SamplePageSize * 4 + 17;
    for (uint32_t i = 0; i < child_count; ++i)
    {
        char name[32];
        snprintf(name, sizeof(name), "child_%u", i);
        uint64_t name_hash = 0;
        for (uint32_t call = 0; call < 2; ++call)
        {
            ASSERT_EQ(PROFILE_RESULT_OK, ProfileScopeBegin(name, &name_hash));
            if (i == 0)
            {
                first_child = td->m_CurrentSample;
            }
            ASSERT_EQ(PROFILE_RESULT_OK, ProfileScopeEnd(name, name_hash));
        }
    }
    ASSERT_EQ(root, td->m_CurrentSample);
    ASSERT_EQ(first_child, root->m_FirstChild);
    ASSERT_EQ(child_count + 1, td->m_SampleCount);
    ASSERT_EQ(5u, td->m_SamplePages.Size());

    dmProfiler::SampleIterator iter;
    dmProfiler::SampleIterateChildren(root, &iter);
    for (uint32_t i = 0; i < child_count; ++i)
    {
        ASSERT_TRUE(dmProfiler::SampleIterateNext(&iter));
        char name[32];
        snprintf(name, sizeof(name), "child_%u", i);
        ASSERT_STREQ(name, dmProfiler::SampleGetName(iter.m_Sample));
        ASSERT_EQ(2u, dmProfiler::SampleGetCallCount(iter.m_Sample));
    }
    ASSERT_FALSE(dmProfiler::SampleIterateNext(&iter));
    ASSERT_EQ(PROFILE_RESULT_OK, ProfileScopeEnd("wide_tree", root_hash));
    ASSERT_EQ(0u, td->m_SampleCount);
}

// Verifies that wide sibling lookups keep identical names separate by parent and
// never return samples from a previous tree after its pages are reused.
TEST_F(ProfilerBasicMemoryTest, WideSiblingLookupRespectsParentAndTreeLifetime)
{
    const uint32_t child_count = g_ChildIndexThreshold + 4;
    const char* parent_names[] = { "first", "second" };
    uint64_t root_hash = 0;
    uint64_t parent_hashes[] = { 0, 0 };
    uint64_t child_hashes[child_count] = {};
    for (uint32_t tree = 0; tree < 2; ++tree)
    {
        ASSERT_EQ(PROFILE_RESULT_OK, ProfileScopeBegin("tree", &root_hash));
        ThreadData* td = GetThreadData();
        for (uint32_t parent = 0; parent < 2; ++parent)
        {
            ASSERT_EQ(PROFILE_RESULT_OK, ProfileScopeBegin(parent_names[parent], &parent_hashes[parent]));
            Sample* parent_sample = td->m_CurrentSample;
            bool reverse = parent != tree;
            for (uint32_t call = 0; call < 2; ++call)
            {
                for (uint32_t i = 0; i < child_count; ++i)
                {
                    uint32_t child = reverse ? child_count - i - 1 : i;
                    char name[32];
                    snprintf(name, sizeof(name), "shared_child_%u", child);
                    ASSERT_EQ(PROFILE_RESULT_OK, ProfileScopeBegin(name, &child_hashes[child]));
                    ASSERT_EQ(PROFILE_RESULT_OK, ProfileScopeEnd(name, child_hashes[child]));
                }
            }

            ASSERT_NE((Sample*)0, parent_sample->m_LastIndexedChild);
            dmProfiler::SampleIterator iter;
            dmProfiler::SampleIterateChildren(parent_sample, &iter);
            for (uint32_t i = 0; i < child_count; ++i)
            {
                ASSERT_TRUE(dmProfiler::SampleIterateNext(&iter));
                char name[32];
                snprintf(name, sizeof(name), "shared_child_%u", reverse ? child_count - i - 1 : i);
                ASSERT_STREQ(name, dmProfiler::SampleGetName(iter.m_Sample));
                ASSERT_EQ(2u, dmProfiler::SampleGetCallCount(iter.m_Sample));
            }

            ASSERT_FALSE(dmProfiler::SampleIterateNext(&iter));
            ASSERT_EQ(PROFILE_RESULT_OK, ProfileScopeEnd(parent_names[parent], parent_hashes[parent]));
        }

        ASSERT_EQ(PROFILE_RESULT_OK, ProfileScopeEnd("tree", root_hash));
    }
}

// Verifies that parent links remain valid across page growth and all nested
// scopes close normally, guarding against corruption of the active scope stack.
TEST_F(ProfilerBasicMemoryTest, NestedScopesCrossPages)
{
    const uint32_t depth = g_SamplePageSize * 2 + 17;
    uint64_t name_hash = 0;
    for (uint32_t i = 0; i < depth; ++i)
    {
        ASSERT_EQ(PROFILE_RESULT_OK, ProfileScopeBegin("nested", &name_hash));
    }
    ThreadData* td = GetThreadData();
    ASSERT_EQ(3u, td->m_SamplePages.Size());
    Sample* sample = td->m_CurrentSample;
    for (uint32_t i = 0; i < depth; ++i)
    {
        ASSERT_NE(&td->m_Root, sample);
        sample = sample->m_Parent;
    }
    ASSERT_EQ(&td->m_Root, sample);
    for (uint32_t i = 0; i < depth; ++i)
    {
        ASSERT_EQ(PROFILE_RESULT_OK, ProfileScopeEnd("nested", name_hash));
    }
    ASSERT_EQ(&td->m_Root, td->m_CurrentSample);
    ASSERT_EQ(0u, td->m_SampleCount);
    ASSERT_EQ(0u, td->m_SkippedScopeDepth);
}

// Verifies a partial final page and balanced overflow while retaining the
// thread's original limit when the default changes during pool growth.
TEST_F(ProfilerBasicMemoryTest, PreservesLimitAndOverflowAcrossPages)
{
    const uint32_t limit = g_SamplePageSize + 3;
    g_MaxSampleCount = limit;
    uint64_t name_hash = 0;
    ASSERT_EQ(PROFILE_RESULT_OK, ProfileScopeBegin("limited", &name_hash));
    ThreadData* td = GetThreadData();
    g_MaxSampleCount = 1;
    for (uint32_t i = 1; i < limit; ++i)
    {
        ASSERT_EQ(PROFILE_RESULT_OK, ProfileScopeBegin("limited", &name_hash));
    }
    ASSERT_EQ(limit, td->m_MaxSampleCount);
    ASSERT_EQ(limit, td->m_SampleCount);
    ASSERT_EQ(2u, td->m_SamplePages.Size());
    Sample* current = td->m_CurrentSample;
    ASSERT_EQ(PROFILE_RESULT_OUT_OF_SAMPLES, ProfileScopeBegin("limited", &name_hash));
    ASSERT_EQ(PROFILE_RESULT_OUT_OF_SAMPLES, ProfileScopeBegin("limited", &name_hash));
    ASSERT_EQ(PROFILE_RESULT_OK, ProfileScopeEnd("limited", name_hash));
    ASSERT_EQ(PROFILE_RESULT_OK, ProfileScopeEnd("limited", name_hash));
    ASSERT_EQ(current, td->m_CurrentSample);
    ASSERT_EQ(0u, td->m_SkippedScopeDepth);
    for (uint32_t i = 0; i < limit; ++i)
    {
        ASSERT_EQ(PROFILE_RESULT_OK, ProfileScopeEnd("limited", name_hash));
    }
    ASSERT_EQ(0u, td->m_SampleCount);
    ASSERT_EQ(PROFILE_RESULT_OK, ProfileScopeBegin("limited", &name_hash));
    ASSERT_EQ(PROFILE_RESULT_OK, ProfileScopeEnd("limited", name_hash));
    ASSERT_EQ(2u, td->m_SamplePages.Size());
}

// Verifies the existing zero-limit behavior without allocating sample pages,
// guarding against rounding the configured maximum up to a whole page.
TEST_F(ProfilerBasicMemoryTest, ZeroLimitDoesNotAllocate)
{
    g_MaxSampleCount = 0;
    uint64_t name_hash = 0;
    ASSERT_EQ(PROFILE_RESULT_OUT_OF_SAMPLES, ProfileScopeBegin("disabled", &name_hash));
    ThreadData* td = GetThreadData();
    ASSERT_EQ(0u, td->m_SamplePages.Size());
    ASSERT_EQ(PROFILE_RESULT_OK, ProfileScopeEnd("disabled", name_hash));
    ASSERT_EQ(0u, td->m_SkippedScopeDepth);
}

int main(int argc, char** argv)
{
    jc_test_init(&argc, argv);
    return jc_test_run_all();
}
