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

#include <string.h>
#include <errno.h>
#include <semaphore.h>
#define JC_TEST_IMPLEMENTATION
#include <jc_test/jc_test.h>

extern "C"
{
#include <android_window_backend.h>
#include <android_util.h>
}

static int g_NativeWindow;
static int g_WindowAvailable;
static int g_WindowWidth;
static int g_WindowHeight;
static int g_WindowQueries;
static int g_ResizeCount;
static int g_QueueDuringCallback;

// Wrap only the native surface access so both native platform backends can run without an Activity.
extern "C" ANativeWindow* __wrap_dmNativeAcquireAndroidWindow(void)
{
    ++g_WindowQueries;
    return g_WindowAvailable ? (ANativeWindow*)&g_NativeWindow : 0;
}

extern "C" void __wrap_dmNativeReleaseAndroidWindow(ANativeWindow* window)
{
    (void)window;
}

extern "C" int32_t __wrap_ANativeWindow_getWidth(ANativeWindow* window)
{
    (void)window;
    return g_WindowWidth;
}

extern "C" int32_t __wrap_ANativeWindow_getHeight(ANativeWindow* window)
{
    (void)window;
    return g_WindowHeight;
}

static void OnResize(int width, int height)
{
    ASSERT_EQ(width, dmNativeWin.width);
    ASSERT_EQ(height, dmNativeWin.height);
    ASSERT_EQ(g_WindowWidth, width);
    ASSERT_EQ(g_WindowHeight, height);
    ++g_ResizeCount;
    if (g_QueueDuringCallback)
    {
        g_QueueDuringCallback = 0;
        dmNativeAndroidPlatformSetPendingResizeBecauseOfInsets();
    }
}

class AndroidInsetsTest : public jc_test_base_class
{
protected:
    void SetUp()
    {
        memset(&dmNativeWin, 0, sizeof(dmNativeWin));
        dmNativeWin.clientAPI = NATIVE_NO_API;
        g_WindowAvailable = 1;
        g_WindowWidth = 2034;
        g_WindowHeight = 1398;
        // Drain any pending event left by the previous test before installing the callback.
        dmNativeAndroidPlatformAfterFlushEvents();
        dmNativeWin.width = g_WindowWidth;
        dmNativeWin.height = g_WindowHeight;
        dmNativeWin.windowSizeCallback = OnResize;
        g_WindowQueries = 0;
        g_ResizeCount = 0;
        g_QueueDuringCallback = 0;
    }
};

// Verifies a same-size inset change refreshes Vulkan in both backends, and idle polls never query the native window.
TEST_F(AndroidInsetsTest, InsetsChangeWithoutResize)
{
    dmNativeAndroidPlatformSetPendingResizeBecauseOfInsets();
    dmNativeAndroidPlatformSetPendingResizeBecauseOfInsets();
    ASSERT_EQ(0, g_ResizeCount);
    dmNativeAndroidPlatformAfterFlushEvents();
    ASSERT_EQ(1, g_ResizeCount);
    ASSERT_EQ(1, g_WindowQueries);
    dmNativeAndroidPlatformAfterFlushEvents();
    ASSERT_EQ(1, g_ResizeCount);
    ASSERT_EQ(1, g_WindowQueries);
}

// Verifies an inset notification queued during the callback survives until the next poll.
TEST_F(AndroidInsetsTest, InsetsQueuedDuringCallback)
{
    g_QueueDuringCallback = 1;
    dmNativeAndroidPlatformSetPendingResizeBecauseOfInsets();
    dmNativeAndroidPlatformAfterFlushEvents();
    ASSERT_EQ(1, g_ResizeCount);
    dmNativeAndroidPlatformAfterFlushEvents();
    ASSERT_EQ(2, g_ResizeCount);
    dmNativeAndroidPlatformAfterFlushEvents();
    ASSERT_EQ(2, g_ResizeCount);
}

// Verifies both inset and resize events are retried when the native window is temporarily unavailable.
TEST_F(AndroidInsetsTest, RetryWithoutNativeWindow)
{
    g_WindowAvailable = 0;
    dmNativeAndroidPlatformSetPendingResizeBecauseOfInsets();
    dmNativeAndroidPlatformAfterFlushEvents();
    ASSERT_EQ(0, g_ResizeCount);
    g_WindowAvailable = 1;
    dmNativeAndroidPlatformAfterFlushEvents();
    ASSERT_EQ(1, g_ResizeCount);

    g_WindowAvailable = 0;
    dmNativeAndroidPlatformOnResize();
    dmNativeAndroidPlatformAfterFlushEvents();
    ASSERT_EQ(1, g_ResizeCount);
    g_WindowAvailable = 1;
    dmNativeAndroidPlatformAfterFlushEvents();
    ASSERT_EQ(2, g_ResizeCount);
}

// Verifies new native window dimensions are visible to the resize callback.
TEST_F(AndroidInsetsTest, ResizeUpdatesDimensionsBeforeCallback)
{
    g_WindowWidth = 1398;
    g_WindowHeight = 2034;
    dmNativeAndroidPlatformOnResize();
    dmNativeAndroidPlatformAfterFlushEvents();
    ASSERT_EQ(1, g_ResizeCount);
    ASSERT_EQ(g_WindowWidth, dmNativeWin.width);
    ASSERT_EQ(g_WindowHeight, dmNativeWin.height);
}

// Verifies recreating a Vulkan native window refreshes its insets even when its dimensions are unchanged.
TEST_F(AndroidInsetsTest, RecreatedNativeWindowRefresh)
{
    dmNativeAndroidPlatformOnInitWindow();
    dmNativeAndroidPlatformAfterFlushEvents();
    ASSERT_EQ(1, g_ResizeCount);
    dmNativeAndroidPlatformAfterFlushEvents();
    ASSERT_EQ(1, g_ResizeCount);
}

static int g_FocusEvents[128];
static int g_FocusCount;
static int g_QueueCommandDuringCallback;
static int g_FlushDuringCallback;

static void OnFocus(int focused)
{
    ASSERT_LT(g_FocusCount, (int) (sizeof(g_FocusEvents) / sizeof(g_FocusEvents[0])));
    g_FocusEvents[g_FocusCount++] = focused;
    if (g_QueueCommandDuringCallback)
    {
        g_QueueCommandDuringCallback = 0;
        dmNativeAndroidHandleCommand(0, APP_CMD_RESUME);
    }

    if (g_FlushDuringCallback == 1)
    {
        g_FlushDuringCallback = 2;
        dmNativeAndroidHandleCommand(0, APP_CMD_PAUSE);
        dmNativeAndroidFlushEvents();
        g_FlushDuringCallback = 0;
    }
    else if (g_FlushDuringCallback == 2)
    {
        g_FlushDuringCallback = 0;
        for (int i = 0; i < 3; ++i)
        {
            dmNativeAndroidHandleCommand(0, APP_CMD_PAUSE);
        }
    }
}

class AndroidAppCommandsTest : public AndroidInsetsTest
{
    protected:
    void SetUp()
    {
        AndroidInsetsTest::SetUp();
        memset(&m_App, 0, sizeof(m_App));
        m_App.window = (ANativeWindow*) &g_NativeWindow;
        dmNativeWinAndroid.app = &m_App;
        dmNativeAndroidHandleCommand(&m_App, APP_CMD_PAUSE);
        dmNativeAndroidFlushEvents();
        g_FocusCount = 0;
        g_QueueCommandDuringCallback = 0;
        g_FlushDuringCallback = 0;
        dmNativeWin.windowFocusCallback = OnFocus;
    }

    void TearDown()
    {
        dmNativeWin.windowFocusCallback = 0;
        dmNativeAndroidFlushEvents();
        dmNativeWinAndroid.app = 0;
    }

    android_app m_App;
};

// Slow startup must retain every lifecycle command beyond the old 16-command limit, in both platform backends.
TEST_F(AndroidAppCommandsTest, WindowLifecycleBurst)
{
    for (int i = 0; i < 32; ++i)
    {
        dmNativeAndroidHandleCommand(&m_App, APP_CMD_PAUSE);
        dmNativeAndroidHandleCommand(&m_App, APP_CMD_TERM_WINDOW);
        dmNativeAndroidHandleCommand(&m_App, APP_CMD_INIT_WINDOW);
        dmNativeAndroidHandleCommand(&m_App, APP_CMD_RESUME);
    }

    ASSERT_EQ(0, g_FocusCount);
    dmNativeAndroidFlushEvents();
    ASSERT_EQ(64, g_FocusCount);
    for (int i = 0; i < g_FocusCount; ++i)
    {
        ASSERT_EQ(i % 2, g_FocusEvents[i]);
    }

    dmNativeAndroidFlushEvents();
    ASSERT_EQ(64, g_FocusCount);
}

// A lifecycle callback may queue the next event without changing the snapshot currently being delivered.
TEST_F(AndroidAppCommandsTest, QueueDuringFlush)
{
    for (int i = 0; i < 32; ++i)
    {
        dmNativeAndroidHandleCommand(&m_App, APP_CMD_PAUSE);
        dmNativeAndroidHandleCommand(&m_App, APP_CMD_RESUME);
    }

    g_QueueCommandDuringCallback = 1;
    dmNativeAndroidFlushEvents();
    ASSERT_EQ(64, g_FocusCount);
    for (int i = 0; i < g_FocusCount; ++i)
    {
        ASSERT_EQ(i % 2, g_FocusEvents[i]);
    }

    dmNativeAndroidFlushEvents();
    ASSERT_EQ(65, g_FocusCount);
    ASSERT_EQ(1, g_FocusEvents[64]);
    dmNativeAndroidFlushEvents();
    ASSERT_EQ(65, g_FocusCount);
}

// Polling inside a lifecycle callback must keep outer events intact while the producer queues more commands.
TEST_F(AndroidAppCommandsTest, NestedFlush)
{
    for (int i = 0; i < 2; ++i)
    {
        dmNativeAndroidHandleCommand(&m_App, APP_CMD_PAUSE);
        dmNativeAndroidHandleCommand(&m_App, APP_CMD_RESUME);
    }

    g_FlushDuringCallback = 1;
    dmNativeAndroidFlushEvents();
    ASSERT_EQ(5, g_FocusCount);
    ASSERT_EQ(0, g_FocusEvents[0]);
    ASSERT_EQ(0, g_FocusEvents[1]);
    ASSERT_EQ(1, g_FocusEvents[2]);
    ASSERT_EQ(0, g_FocusEvents[3]);
    ASSERT_EQ(1, g_FocusEvents[4]);
    dmNativeAndroidFlushEvents();
    ASSERT_EQ(8, g_FocusCount);
    for (int i = 5; i < g_FocusCount; ++i)
    {
        ASSERT_EQ(0, g_FocusEvents[i]);
    }
}

static sem_t g_WaitEntered;
static int g_WaitCount;
static int g_TimedWaitCount;
static int g_SpuriousWakeup;
static int g_FakeTimeout;
static int g_WaitLockHeld;
static int g_WaitResult;
static struct timespec g_WaitDeadline;

extern "C" uint32_t g_EventLock;
extern "C" int __real_pthread_cond_wait(pthread_cond_t* condition, pthread_mutex_t* mutex);
extern "C" int __real_pthread_cond_timedwait(pthread_cond_t* condition, pthread_mutex_t* mutex, const struct timespec* deadline);
extern "C" int __real_clock_gettime(clockid_t clock, struct timespec* time);

extern "C" int __wrap_pthread_cond_wait(pthread_cond_t* condition, pthread_mutex_t* mutex)
{
    ++g_WaitCount;
    g_WaitLockHeld |= g_EventLock | dmNativeWinAndroid.m_RenderLock;
    if (g_SpuriousWakeup)
    {
        g_SpuriousWakeup = 0;
        return 0;
    }

    sem_post(&g_WaitEntered);
    g_WaitResult = __real_pthread_cond_wait(condition, mutex);
    return g_WaitResult;
}

extern "C" int __wrap_pthread_cond_timedwait(pthread_cond_t* condition, pthread_mutex_t* mutex, const struct timespec* deadline)
{
    ++g_TimedWaitCount;
    g_WaitLockHeld |= g_EventLock | dmNativeWinAndroid.m_RenderLock;
    g_WaitDeadline = *deadline;
    if (g_FakeTimeout)
    {
        return ETIMEDOUT;
    }

    sem_post(&g_WaitEntered);
    g_WaitResult = __real_pthread_cond_timedwait(condition, mutex, deadline);
    return g_WaitResult;
}

extern "C" int __wrap_clock_gettime(clockid_t clock, struct timespec* time)
{
    if (g_FakeTimeout && clock == CLOCK_MONOTONIC)
    {
        time->tv_sec = 100;
        time->tv_nsec = 900000000;
        return 0;
    }

    return __real_clock_gettime(clock, time);
}

extern "C" void __wrap_dmNativeAndroidPlatformDestroyWindow(void)
{
    // These queue tests have no Activity or EGL context to destroy.
}

static void* WaitForEvents(void* arg)
{
    (void)arg;
    dmNativeAndroidWaitEvents();
    return 0;
}

class AndroidAppCommandWaitTest : public AndroidAppCommandsTest
{
    protected:
    void SetUp()
    {
        AndroidAppCommandsTest::SetUp();
        dmNativeWin.opened = 1;
        dmNativeWinAndroid.should_recreate_surface = 0;
        dmNativeWinAndroid.egl_bad_alloc_retry_count = 0;
        g_WaitCount = g_TimedWaitCount = g_SpuriousWakeup = g_FakeTimeout = g_WaitLockHeld = g_WaitResult = 0;
        ASSERT_EQ(0, sem_init(&g_WaitEntered, 0, 0));
    }

    void TearDown()
    {
        g_FakeTimeout = 0;
        dmNativeWinAndroid.should_recreate_surface = 0;
        dmNativeWinAndroid.egl_bad_alloc_retry_count = 0;
        ASSERT_EQ(0, sem_destroy(&g_WaitEntered));
        AndroidAppCommandsTest::TearDown();
    }

    void WakeWithCommand(int cmd)
    {
        pthread_t thread;
        ASSERT_EQ(0, pthread_create(&thread, 0, WaitForEvents, 0));
        int result;
        do
        {
            result = sem_wait(&g_WaitEntered);
        } while (result == -1 && errno == EINTR);

        dmNativeAndroidHandleCommand(&m_App, cmd);
        ASSERT_EQ(0, pthread_join(thread, 0));
        ASSERT_EQ(0, result);
        ASSERT_EQ(0, g_WaitLockHeld);
        ASSERT_EQ(0, g_WaitResult);
    }

};

// An event queued before sleeping must be consumed immediately rather than lose its notification.
TEST_F(AndroidAppCommandWaitTest, CommandBeforeWait)
{
    dmNativeAndroidHandleCommand(&m_App, APP_CMD_RESUME);
    dmNativeAndroidWaitEvents();
    ASSERT_EQ(0, g_WaitCount);
    ASSERT_EQ(0, g_TimedWaitCount);
    ASSERT_EQ(0, g_FocusCount);
    dmNativeAndroidFlushEvents();
    ASSERT_EQ(1, g_FocusCount);
}

// A lifecycle command must wake an indefinite wait without holding the render or event spinlock.
TEST_F(AndroidAppCommandWaitTest, CommandDuringWait)
{
    WakeWithCommand(APP_CMD_RESUME);
    ASSERT_EQ(1, g_WaitCount);
    ASSERT_EQ(0, g_TimedWaitCount);
    ASSERT_EQ(0, g_FocusCount);
    dmNativeAndroidFlushEvents();
    ASSERT_EQ(1, g_FocusCount);
}

// A spurious wakeup must recheck the queue and sleep until an actual command is available.
TEST_F(AndroidAppCommandWaitTest, SpuriousWakeup)
{
    g_SpuriousWakeup = 1;
    WakeWithCommand(APP_CMD_RESUME);
    ASSERT_EQ(2, g_WaitCount);
    ASSERT_EQ(0, g_TimedWaitCount);
}

// Activity destruction must wake startup even though no replacement surface will be created.
TEST_F(AndroidAppCommandWaitTest, DestroyDuringWait)
{
    WakeWithCommand(APP_CMD_DESTROY);
    ASSERT_EQ(0, dmNativeWin.opened);
    ASSERT_EQ(1, g_WaitCount);
}

// A window already closed before waiting must return without sleeping.
TEST_F(AndroidAppCommandWaitTest, ClosedBeforeWait)
{
    dmNativeWin.opened = 0;
    dmNativeAndroidWaitEvents();
    ASSERT_EQ(0, g_WaitCount);
    ASSERT_EQ(0, g_TimedWaitCount);
}

// Deferred EGL creation without a native window must await INIT_WINDOW instead of repeatedly retrying.
TEST_F(AndroidAppCommandWaitTest, RecoveryWithoutNativeWindow)
{
    dmNativeWinAndroid.should_recreate_surface = 1;
    g_WindowAvailable = 0;
    WakeWithCommand(APP_CMD_RESUME);
    ASSERT_EQ(1, g_WaitCount);
    ASSERT_EQ(0, g_TimedWaitCount);
}

#if !defined(DM_PLATFORM_NO_OPENGL)
// Transient EGL failure must schedule another attempt even if no lifecycle command arrives.
TEST_F(AndroidAppCommandWaitTest, RecoveryDeadline)
{
    dmNativeWinAndroid.should_recreate_surface = 1;
    g_FakeTimeout = 1;
    dmNativeAndroidWaitEvents();
    ASSERT_EQ(0, g_WaitCount);
    ASSERT_EQ(1, g_TimedWaitCount);
    ASSERT_EQ(100, g_WaitDeadline.tv_sec);
    ASSERT_EQ(950000000, g_WaitDeadline.tv_nsec);
    ASSERT_EQ(0, g_WaitLockHeld);

    dmNativeWinAndroid.egl_bad_alloc_retry_count = 8;
    dmNativeAndroidWaitEvents();
    ASSERT_EQ(2, g_TimedWaitCount);
    ASSERT_EQ(101, g_WaitDeadline.tv_sec);
    ASSERT_EQ(700000000, g_WaitDeadline.tv_nsec);
}

// Lifecycle delivery must interrupt EGL backoff so termination and resume are handled immediately.
TEST_F(AndroidAppCommandWaitTest, CommandInterruptsRecovery)
{
    dmNativeWinAndroid.should_recreate_surface = 1;
    dmNativeWinAndroid.egl_bad_alloc_retry_count = 8;
    WakeWithCommand(APP_CMD_RESUME);
    ASSERT_EQ(0, g_WaitCount);
    ASSERT_EQ(1, g_TimedWaitCount);
}
#endif

int main(int argc, char** argv)
{
    jc_test_init(&argc, argv);
    return jc_test_run_all();
}
