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

#if defined(_WIN32)
#include <winsock2.h>
#endif

#define JC_TEST_IMPLEMENTATION
#include <jc_test/jc_test.h>

#include <string.h>

#include <dlib/atomic.h>
#include <dlib/condition_variable.h>
#include <dlib/configfile.h>
#include <dlib/dstrings.h>
#include <dlib/memprofile.h>
#include <dlib/mutex.h>
#include <dlib/profile.h>
#include <dlib/socket.h>
#include <dlib/thread.h>
#include <extension.hpp>

#include "remotery/lib/Remotery.h"

extern "C" void ProfilerRemotery();

static const int TEST_PORT = 17899;

// Returns true if the server closed the connection before the receive timeout
static bool SendPlainHttpRequest(int port)
{
    dmSocket::Socket socket;
    if (dmSocket::New(dmSocket::DOMAIN_IPV4, dmSocket::TYPE_STREAM, dmSocket::PROTOCOL_TCP, &socket) != dmSocket::RESULT_OK)
        return false;

    bool closed = false;
    dmSocket::SetReceiveTimeout(socket, 5 * 1000000);
    if (dmSocket::Connect(socket, dmSocket::AddressFromIPString("127.0.0.1"), port) == dmSocket::RESULT_OK)
    {
        const char request[] = "GET / HTTP/1.1\r\nHost: 127.0.0.1\r\n\r\n";
        int sent = 0;
        dmSocket::Send(socket, request, sizeof(request) - 1, &sent);

        char buffer[256];
        for (;;)
        {
            int received = 0;
            dmSocket::Result r = dmSocket::Receive(socket, buffer, sizeof(buffer), &received);
            if (r == dmSocket::RESULT_OK && received > 0)
                continue;
            closed = r == dmSocket::RESULT_OK || r == dmSocket::RESULT_CONNRESET;
            break;
        }
    }

    dmSocket::Delete(socket);
    return closed;
}

// Verifies the server closes a connection that fails the WebSocket handshake, guarding against leaking the accepted socket.
TEST(ProfilerRemotery, RejectedHandshakeClosesConnection)
{
    rmtSettings* settings = rmt_Settings();
    settings->port = TEST_PORT;
    settings->reuse_open_port = RMT_TRUE;
    settings->limit_connections_to_localhost = RMT_TRUE;
    settings->enableThreadSampler = RMT_FALSE;

    Remotery* remotery = 0;
    ASSERT_EQ(RMT_ERROR_NONE, rmt_CreateGlobalInstance(&remotery));

    ASSERT_TRUE(SendPlainHttpRequest(TEST_PORT));

    rmt_DestroyGlobalInstance(remotery);
}

class ProfilerRemoteryLifecycleTest : public jc_test_base_class
{
public:
    dmSocket::Socket m_BlockingSocket;
    dmExtension::AppParams m_Params;
    rmtSettings m_Settings;
    int32_atomic_t m_AllocationCount;

    static void* Allocate(void* context, rmtU32 size)
    {
        ProfilerRemoteryLifecycleTest* self = (ProfilerRemoteryLifecycleTest*)context;
        void* ptr = self->m_Settings.malloc(self->m_Settings.mm_context, size);
        if (ptr)
        {
            dmAtomicIncrement32(&self->m_AllocationCount);
        }
        return ptr;
    }

    static void* Reallocate(void* context, void* ptr, rmtU32 size)
    {
        ProfilerRemoteryLifecycleTest* self = (ProfilerRemoteryLifecycleTest*)context;
        void* new_ptr = self->m_Settings.realloc(self->m_Settings.mm_context, ptr, size);
        if (!ptr && new_ptr)
        {
            dmAtomicIncrement32(&self->m_AllocationCount);
        }
        return new_ptr;
    }

    static void Free(void* context, void* ptr)
    {
        ProfilerRemoteryLifecycleTest* self = (ProfilerRemoteryLifecycleTest*)context;
        if (ptr)
        {
            dmAtomicDecrement32(&self->m_AllocationCount);
        }
        self->m_Settings.free(self->m_Settings.mm_context, ptr);
    }

    void SetUp()
    {
        m_BlockingSocket = dmSocket::INVALID_SOCKET_HANDLE;
        m_Settings = *rmt_Settings();
        m_AllocationCount = 0;
        rmt_Settings()->malloc = Allocate;
        rmt_Settings()->realloc = Reallocate;
        rmt_Settings()->free = Free;
        rmt_Settings()->mm_context = this;
        ExtensionAppParamsInitialize(&m_Params);
        ProfileInitialize();
    }

    void TearDown()
    {
        if (ProfileIsInitialized())
            ProfileFinalize();
        m_Params.m_ExitStatus = EXTENSION_APP_EXIT_CODE_EXIT;
        dmExtension::AppFinalize(&m_Params);
        if (m_Params.m_ConfigFile)
            dmConfigFile::Delete(m_Params.m_ConfigFile);
        ExtensionAppParamsFinalize(&m_Params);
        if (m_BlockingSocket != dmSocket::INVALID_SOCKET_HANDLE)
            dmSocket::Delete(m_BlockingSocket);
        *rmt_Settings() = m_Settings;
        ASSERT_EQ(0, dmAtomicGet32(&m_AllocationCount));
    }
};

// Verifies that a port conflict leaves Remotery disabled across reboots without
// leaking allocations or corrupting the registry, and that a new app lifecycle can start it (#13602).
TEST_F(ProfilerRemoteryLifecycleTest, RebootAfterFailedInitialization)
{
    ASSERT_EQ(dmSocket::RESULT_OK, dmSocket::New(dmSocket::DOMAIN_IPV4, dmSocket::TYPE_STREAM, dmSocket::PROTOCOL_TCP, &m_BlockingSocket));
#if defined(_WIN32)
    // Prevent Remotery's SO_REUSEADDR from sharing the occupied port on Windows.
    const int exclusive_address = 1;
    ASSERT_EQ(0, setsockopt((SOCKET)m_BlockingSocket, SOL_SOCKET, SO_EXCLUSIVEADDRUSE, (const char*)&exclusive_address, sizeof(exclusive_address)));
#endif
    dmSocket::Address address = dmSocket::AddressFromIPString("127.0.0.1");
    ASSERT_EQ(dmSocket::RESULT_OK, dmSocket::Bind(m_BlockingSocket, address, 0));
    ASSERT_EQ(dmSocket::RESULT_OK, dmSocket::Listen(m_BlockingSocket, 1));
    uint16_t port = 0;
    ASSERT_EQ(dmSocket::RESULT_OK, dmSocket::GetName(m_BlockingSocket, &address, &port));

    char config[128];
    dmSnPrintf(config, sizeof(config), "[profiler]\nremotery_port = %u\n", (unsigned int)port);
    ASSERT_EQ(dmConfigFile::RESULT_OK, dmConfigFile::LoadFromBuffer(config, strlen(config), 0, 0, &m_Params.m_ConfigFile));
    ASSERT_EQ(dmExtension::RESULT_OK, dmExtension::AppInitialize(&m_Params));
    ASSERT_EQ((Remotery*)0, rmt_GetGlobalInstance());
    ASSERT_EQ(0, dmAtomicGet32(&m_AllocationCount));
    ASSERT_TRUE(rmt_Settings()->malloc == Allocate);
    ASSERT_TRUE(rmt_Settings()->realloc == Reallocate);

    for (uint32_t i = 0; i < 2; ++i)
    {
        m_Params.m_ExitStatus = EXTENSION_APP_EXIT_CODE_REBOOT;
        ASSERT_EQ(dmExtension::RESULT_OK, dmExtension::AppFinalize(&m_Params));
        m_Params.m_ExitStatus = EXTENSION_APP_EXIT_CODE_NONE;
        ASSERT_EQ(dmExtension::RESULT_OK, dmExtension::AppInitialize(&m_Params));
        ASSERT_EQ((Remotery*)0, rmt_GetGlobalInstance());
        ASSERT_EQ(PROFILE_RESULT_OK, ProfileSetThreadName("Reboot"));
        ASSERT_EQ(PROFILE_RESULT_OK, ProfileFrameEnd(ProfileFrameBegin()));
    }

    ProfileFinalize();
    m_Params.m_ExitStatus = EXTENSION_APP_EXIT_CODE_EXIT;
    ASSERT_EQ(dmExtension::RESULT_OK, dmExtension::AppFinalize(&m_Params));
    dmSocket::Delete(m_BlockingSocket);
    m_BlockingSocket = dmSocket::INVALID_SOCKET_HANDLE;

    ProfileInitialize();
    // Final exit must have removed the old listener, including its stored name.
    ASSERT_EQ((Remotery*)0, rmt_GetGlobalInstance());
    m_Params.m_ExitStatus = EXTENSION_APP_EXIT_CODE_NONE;
    ASSERT_EQ(dmExtension::RESULT_OK, dmExtension::AppInitialize(&m_Params));
    Remotery* remotery = rmt_GetGlobalInstance();
    ASSERT_NE((Remotery*)0, remotery);

    m_Params.m_ExitStatus = EXTENSION_APP_EXIT_CODE_REBOOT;
    ASSERT_EQ(dmExtension::RESULT_OK, dmExtension::AppFinalize(&m_Params));
    m_Params.m_ExitStatus = EXTENSION_APP_EXIT_CODE_NONE;
    ASSERT_EQ(dmExtension::RESULT_OK, dmExtension::AppInitialize(&m_Params));
    ASSERT_EQ(remotery, rmt_GetGlobalInstance());
    ASSERT_EQ(PROFILE_RESULT_OK, ProfileSetThreadName("RebootWithRemotery"));
}

// Verifies that app finalization releases Remotery before the profiler frontend,
// guarding against leaked samples and a live worker after listener removal.
TEST_F(ProfilerRemoteryLifecycleTest, AppFinalizeBeforeProfileFinalize)
{
    const char config[] = "[profiler]\n";
    ASSERT_EQ(dmConfigFile::RESULT_OK, dmConfigFile::LoadFromBuffer(config, sizeof(config) - 1, 0, 0, &m_Params.m_ConfigFile));
    ASSERT_EQ(dmExtension::RESULT_OK, dmExtension::AppInitialize(&m_Params));
    ASSERT_NE((Remotery*)0, rmt_GetGlobalInstance());

    m_Params.m_ExitStatus = EXTENSION_APP_EXIT_CODE_EXIT;
    ASSERT_EQ(dmExtension::RESULT_OK, dmExtension::AppFinalize(&m_Params));
    ASSERT_EQ((Remotery*)0, rmt_GetGlobalInstance());
    ASSERT_EQ(0, dmAtomicGet32(&m_AllocationCount));
    ASSERT_TRUE(rmt_Settings()->malloc == Allocate);
    ASSERT_TRUE(rmt_Settings()->realloc == Reallocate);
}

#if defined(DM_MEMORY_SCOPES)
static void AllocateOnWorker(void* arg)
{
    DM_MEMORY_SCOPE("Worker");
    rmtSettings* settings = rmt_Settings();
    *(void**)arg = settings->realloc(settings->mm_context, 0, 256);
}

// A listener created before tracking starts must charge both allocator callbacks to the same owner.
TEST_F(ProfilerRemoteryLifecycleTest, SingleMemoryScope)
{
    rmtSettings* settings = rmt_Settings();
    settings->port = 0;
    settings->limit_connections_to_localhost = RMT_TRUE;
    const char config[] = "[profiler]\n";
    ASSERT_EQ(dmConfigFile::RESULT_OK, dmConfigFile::LoadFromBuffer(config, sizeof(config) - 1, 0, 0, &m_Params.m_ConfigFile));
    ASSERT_EQ(dmExtension::RESULT_OK, dmExtension::AppInitialize(&m_Params));
    ASSERT_NE((Remotery*)0, rmt_GetGlobalInstance());

    dmMemProfile::Initialize();
    dmMemProfile::ScopeStats stats[dmMemProfile::MAX_SCOPES];
    const HMemoryScope owner = MemoryScopeRegister(MemoryScopeRegister(0, "Profiler"), "Remotery");
    const HMemoryScope caller = MemoryScopeRegister(0, "Caller");
    void* first;
    void* second = 0;
    {
        DM_MEMORY_SCOPE("Caller");
        first = settings->malloc(settings->mm_context, 128);
        EXPECT_EQ(caller, MemoryScopeGetCurrent());
    }

    dmThread::Thread worker = dmThread::New(AllocateOnWorker, 0x80000, &second, "rmt_alloc");
    dmThread::Join(worker);
    uint32_t count = dmMemProfile::GetScopeStats(stats);
    EXPECT_GE(stats[owner].m_LiveBytes, 384u);
    for (uint32_t i = 1; i < count; ++i)
    {
        if (strcmp(dmMemProfile::GetScopeLabel(i), "Remotery") == 0)
        {
            EXPECT_EQ(owner, i);
        }
    }

    settings->free(settings->mm_context, first);
    settings->free(settings->mm_context, second);
    dmMemProfile::Finalize();
}
#endif

#if !defined(NDEBUG) && !defined(DM_PROFILE_NULL)
struct MemorySnapshot
{
    uint32_t     m_Current;
    uint32_t     m_Lua;
    rmtProperty* m_Tracked;
    rmtProperty* m_Graphics;
};

static rmtProperty* FindChild(rmtProperty* parent, const char* name)
{
    for (rmtProperty* child = parent ? parent->firstChild : 0; child; child = child->nextSibling)
    {
        if (strcmp(child->name, name) == 0)
        {
            return child;
        }
    }

    return 0;
}

static void CaptureMemory(void* context, rmtProperty* root)
{
    MemorySnapshot* snapshot = (MemorySnapshot*)context;
    rmtProperty* memory = FindChild(FindChild(root, "Root"), "rmtp_Memory");
    rmtProperty* current = FindChild(memory, "rmtp_Current");
    rmtProperty* lua = FindChild(current, "rmtp_Lua");
    snapshot->m_Tracked = FindChild(memory, "rmtp_Tracked");
    snapshot->m_Graphics = FindChild(memory, "rmtp_GraphicsEstimated");
    if (lua)
    {
        snapshot->m_Current = current->value.U32;
        snapshot->m_Lua = lua->value.U32;
    }
}

// Remotery must snapshot a numeric parent and its late-registered child before resetting either value.
// Debug stays last across late registrations and a project reset hides unpublished subtrees.
TEST_F(ProfilerRemoteryLifecycleTest, MemoryProperties)
{
    ProfileIdx memory = ProfileRegisterPropertyGroup("rmtp_Memory", "Memory (Kb)", 0);
    ProfileIdx current = ProfileCreatePropertyU32("rmtp_Current", "Kb", 0, PROFILE_PROPERTY_FRAME_RESET, memory);

    rmt_Settings()->port = 0;
    rmt_Settings()->limit_connections_to_localhost = RMT_TRUE;
    const char config[] = "[profiler]\n";
    ASSERT_EQ(dmConfigFile::RESULT_OK, dmConfigFile::LoadFromBuffer(config, sizeof(config) - 1, 0, 0, &m_Params.m_ConfigFile));
    ASSERT_EQ(dmExtension::RESULT_OK, dmExtension::AppInitialize(&m_Params));
    ASSERT_NE((Remotery*)0, rmt_GetGlobalInstance());

    MemorySnapshot snapshot = {};
    rmt_Settings()->snapshot_callback = CaptureMemory;
    rmt_Settings()->snapshot_context = &snapshot;
    ProfileIdx lua = ProfileCreatePropertyU32("rmtp_Lua", "Kb", 0, PROFILE_PROPERTY_FRAME_RESET, current);
    ProfileIdx heap = ProfileCreatePropertyU32("rmtp_Tracked", "Kb", 0, PROFILE_PROPERTY_FRAME_RESET, memory);
    ProfileIdx debug = ProfileCreatePropertyU32("Debug", "Kb", 0, PROFILE_PROPERTY_FRAME_RESET, heap);
    ProfileIdx scope = ProfileCreatePropertyU32("Scope", "Kb", 0, PROFILE_PROPERTY_FRAME_RESET, heap);
    ProfileIdx graphics = ProfileCreatePropertyU32("rmtp_GraphicsEstimated", "Kb", 0, PROFILE_PROPERTY_FRAME_RESET, memory);
    ProfileIdx textures = ProfileCreatePropertyU32("Textures", "Kb", 0, PROFILE_PROPERTY_FRAME_RESET, graphics);
    const ProfilePropertyU32 properties[] = { { current, 4096 }, { lua, 128 } };
    const ProfilePropertyU32 details[] = { { debug, 0 }, { scope, 512 }, { heap, 640 }, { graphics, 256 }, { textures, 256 } };
    ProfilePropertySetU32Batch(properties, 2);
    ProfilePropertySetU32Batch(details, DM_ARRAY_SIZE(details));
    ASSERT_EQ(PROFILE_RESULT_OK, ProfileFrameEnd(ProfileFrameBegin()));
    ASSERT_EQ(4096u, snapshot.m_Current);
    ASSERT_EQ(128u, snapshot.m_Lua);
    ASSERT_NE((rmtProperty*)0, snapshot.m_Tracked);
    ASSERT_STREQ("Debug", snapshot.m_Tracked->lastChild->name);

    ProfileIdx late = ProfileCreatePropertyU32("Late", "Kb", 0, PROFILE_PROPERTY_FRAME_RESET, heap);
    ProfilePropertySetU32(late, 12);
    ASSERT_EQ(PROFILE_RESULT_OK, ProfileFrameEnd(ProfileFrameBegin()));
    ASSERT_EQ(0u, snapshot.m_Current);
    ASSERT_EQ(0u, snapshot.m_Lua);
    ASSERT_NE((rmtProperty*)0, FindChild(snapshot.m_Tracked, "Scope"));
    ASSERT_NE((rmtProperty*)0, FindChild(snapshot.m_Tracked, "Late"));
    ASSERT_STREQ("Debug", snapshot.m_Tracked->lastChild->name);
    ASSERT_NE((rmtProperty*)0, FindChild(snapshot.m_Graphics, "Textures"));

    m_Params.m_ExitStatus = EXTENSION_APP_EXIT_CODE_REBOOT;
    ASSERT_EQ(dmExtension::RESULT_OK, dmExtension::AppFinalize(&m_Params));
    ProfilePropertyReset(memory);
    m_Params.m_ExitStatus = EXTENSION_APP_EXIT_CODE_NONE;
    ASSERT_EQ(dmExtension::RESULT_OK, dmExtension::AppInitialize(&m_Params));
    ProfilePropertySetU32Batch(properties, 2);
    ASSERT_EQ(PROFILE_RESULT_OK, ProfileFrameEnd(ProfileFrameBegin()));
    ASSERT_EQ(4096u, snapshot.m_Current);
    ASSERT_EQ(128u, snapshot.m_Lua);
    EXPECT_EQ((rmtProperty*)0, snapshot.m_Tracked);
    EXPECT_EQ((rmtProperty*)0, snapshot.m_Graphics);

    ProfilePropertySetU32Batch(details, DM_ARRAY_SIZE(details));
    ASSERT_EQ(PROFILE_RESULT_OK, ProfileFrameEnd(ProfileFrameBegin()));
    ASSERT_NE((rmtProperty*)0, FindChild(snapshot.m_Tracked, "Scope"));
    ASSERT_STREQ("Debug", snapshot.m_Tracked->lastChild->name);
    ASSERT_NE((rmtProperty*)0, FindChild(snapshot.m_Graphics, "Textures"));
}
#endif

struct WorkerScopes
{
    dmMutex::HMutex                         m_Mutex;
    dmConditionVariable::HConditionVariable m_Changed;
    bool                                    m_Ready;
    bool                                    m_Finalized;
};

static void WaitInProfileScope(void* arg)
{
    WorkerScopes* worker = (WorkerScopes*)arg;
    ProfileScopeBegin("Worker", 0);
    ProfileScopeBegin("CompletedChild", 0);
    ProfileScopeEnd("CompletedChild", 0);
    ProfileScopeBegin("Waiting", 0);
    {
        DM_MUTEX_SCOPED_LOCK(worker->m_Mutex);
        worker->m_Ready = true;
        dmConditionVariable::Signal(worker->m_Changed);
        while (!worker->m_Finalized)
        {
            dmConditionVariable::Wait(worker->m_Changed, worker->m_Mutex);
        }
    }
    ProfileScopeEnd("Waiting", 0);
    ProfileScopeEnd("Worker", 0);
}

// A worker can finish its nested scopes after app exit releases the samples still attached to its tree.
TEST_F(ProfilerRemoteryLifecycleTest, AppFinalizeWithOpenWorkerScopes)
{
    rmt_Settings()->port = 0;
    rmt_Settings()->limit_connections_to_localhost = RMT_TRUE;
    const char config[] = "[profiler]\n";
    ASSERT_EQ(dmConfigFile::RESULT_OK, dmConfigFile::LoadFromBuffer(config, sizeof(config) - 1, 0, 0, &m_Params.m_ConfigFile));
    ASSERT_EQ(dmExtension::RESULT_OK, dmExtension::AppInitialize(&m_Params));
    ASSERT_NE((Remotery*)0, rmt_GetGlobalInstance());

    WorkerScopes worker = { dmMutex::New(), dmConditionVariable::New(), false, false };
    dmThread::Thread thread = dmThread::New(WaitInProfileScope, 0x80000, &worker, "profile_worker");
    dmExtension::Result result;
    {
        DM_MUTEX_SCOPED_LOCK(worker.m_Mutex);
        while (!worker.m_Ready)
        {
            dmConditionVariable::Wait(worker.m_Changed, worker.m_Mutex);
        }

        m_Params.m_ExitStatus = EXTENSION_APP_EXIT_CODE_EXIT;
        result = dmExtension::AppFinalize(&m_Params);
        worker.m_Finalized = true;
        dmConditionVariable::Signal(worker.m_Changed);
    }
    dmThread::Join(thread);
    dmConditionVariable::Delete(worker.m_Changed);
    dmMutex::Delete(worker.m_Mutex);

    ASSERT_EQ(dmExtension::RESULT_OK, result);
    ASSERT_EQ((Remotery*)0, rmt_GetGlobalInstance());
    ASSERT_EQ(0, dmAtomicGet32(&m_AllocationCount));
}

int main(int argc, char **argv)
{
    ProfilerRemotery();
    dmSocket::Initialize();
    jc_test_init(&argc, argv);
    int result = jc_test_run_all();
    dmSocket::Finalize();
    return result;
}
