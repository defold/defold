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

#include "../script.h"
#include "../script_timer_private.h"
#include "test_script.h"

#include <testmain/testmain.h>

struct TimerTestCallback
{
    static uint32_t callback_count;
    static uint32_t cancel_count;
    static float elapsed_time;
};

static void TestCallback(dmScript::HTimerWorld timer_world, dmScript::TimerEventType event_type, dmScript::HTimer timer_handle, float time_elapsed, uintptr_t owner, uintptr_t userdata)
{
    switch (event_type)
    {
        case dmScript::TIMER_EVENT_TRIGGER_WILL_DIE:
        case dmScript::TIMER_EVENT_TRIGGER_WILL_REPEAT:
            ++TimerTestCallback::callback_count;
            TimerTestCallback::elapsed_time += time_elapsed;
            break;
        case dmScript::TIMER_EVENT_CANCELLED:
            ++TimerTestCallback::cancel_count;
            break;
        default:
            ASSERT_TRUE(false);
            break;
    }
}

static void ResetTestCallback()
{
    TimerTestCallback::callback_count = 0;
    TimerTestCallback::cancel_count = 0;
    TimerTestCallback::elapsed_time = 0.f;
}

uint32_t TimerTestCallback::callback_count = 0;
uint32_t TimerTestCallback::cancel_count = 0;
float TimerTestCallback::elapsed_time = 0.f;

class ScriptTimerTest : public dmScriptTest::ScriptTest
{
public:
    void SetUp()
    {
        dmScriptTest::ScriptTest::SetUp();
        ResetTestCallback();
    }
};

TEST_F(ScriptTimerTest, TestCreateDeleteWorld)
{
    dmScript::HTimerWorld timer_world = dmScript::NewTimerWorld();
    ASSERT_NE(0x0, (uintptr_t)timer_world);
    ASSERT_EQ(0u, GetAliveTimers(timer_world));
    dmScript::DeleteTimerWorld(timer_world);
}

TEST_F(ScriptTimerTest, TestCreateDeleteTimer)
{
    dmScript::HTimerWorld timer_world = dmScript::NewTimerWorld();
    bool cancelled = dmScript::CancelTimer(timer_world, 0);
    ASSERT_EQ(false, cancelled);
    dmScript::HTimer handle = dmScript::AddTimer(timer_world, 0.016f, false, TestCallback, 0x10, 0x0);
    ASSERT_NE(dmScript::INVALID_TIMER_HANDLE, handle);
    cancelled = dmScript::CancelTimer(timer_world, handle);
    ASSERT_EQ(true, cancelled);
    cancelled = dmScript::CancelTimer(timer_world, handle);
    ASSERT_EQ(false, cancelled);

    ASSERT_EQ(0u, GetAliveTimers(timer_world));
    dmScript::DeleteTimerWorld(timer_world);
}

TEST_F(ScriptTimerTest, TestHandleReuse)
{
    dmScript::HTimerWorld timer_world = dmScript::NewTimerWorld();
    dmScript::HTimer handle1 = dmScript::AddTimer(timer_world, 0.016f, false, TestCallback, 0x10, 0x0);
    dmScript::HTimer handle2 = dmScript::AddTimer(timer_world, 0.016f, false, TestCallback, 0x10, 0x0);
    ASSERT_NE(handle1, handle2);
    bool cancelled = dmScript::CancelTimer(timer_world, handle1);
    ASSERT_EQ(true, cancelled);
    dmScript::HTimer handle3 = dmScript::AddTimer(timer_world, 0.016f, false, TestCallback, 0x10, 0x0);
    ASSERT_NE(handle1, handle2);
    ASSERT_NE(handle1, handle3);
    cancelled = dmScript::CancelTimer(timer_world, handle2);
    ASSERT_EQ(true, cancelled);
    cancelled = dmScript::CancelTimer(timer_world, handle3);
    ASSERT_EQ(true, cancelled);
    dmScript::HTimer handle4 = dmScript::AddTimer(timer_world, 0.016f, false, TestCallback, 0x10, 0x0);
    ASSERT_NE(handle1, handle4);
    cancelled = dmScript::CancelTimer(timer_world, handle4);
    ASSERT_EQ(true, cancelled);

    ASSERT_EQ(0u, GetAliveTimers(timer_world));
    dmScript::DeleteTimerWorld(timer_world);
}

// A moved timer keeps its logical index even when that index exceeds the active count.
TEST_F(ScriptTimerTest, UpdateAfterPoolCompaction)
{
    dmScript::HTimerWorld world = dmScript::NewTimerWorld();
    dmScript::HTimer first = dmScript::AddTimer(world, 0.0f, false, TestCallback, 1, 0);
    dmScript::HTimer second = dmScript::AddTimer(world, 0.0f, false, TestCallback, 1, 0);
    dmScript::HTimer last = dmScript::AddTimer(world, 0.0f, true, TestCallback, 1, 0);
    ASSERT_TRUE(dmScript::CancelTimer(world, first));
    ASSERT_TRUE(dmScript::CancelTimer(world, second));

    dmScript::UpdateTimers(world, 0.5f);
    ASSERT_EQ(1u, TimerTestCallback::callback_count);
    ASSERT_TRUE(dmScript::CancelTimer(world, last));
    ASSERT_FALSE(dmScript::CancelTimer(world, dmScript::INVALID_TIMER_HANDLE));
    ASSERT_EQ(0u, dmScript::GetAliveTimers(world));
    dmScript::DeleteTimerWorld(world);
}

TEST_F(ScriptTimerTest, TestSameOwnerTimer)
{
    dmScript::HTimerWorld timer_world = dmScript::NewTimerWorld();

    uintptr_t owner[] =
    {
        1u
    };

    dmScript::HTimer handles[] =
    {
        dmScript::AddTimer(timer_world, 0.016f, false, TestCallback, owner[0], 0x0),
        dmScript::AddTimer(timer_world, 0.017f, false, TestCallback, owner[0], 0x0),
        dmScript::AddTimer(timer_world, 0.018f, false, TestCallback, owner[0], 0x0),
        dmScript::AddTimer(timer_world, 0.019f, false, TestCallback, owner[0], 0x0),
        dmScript::AddTimer(timer_world, 0.020f, false, TestCallback, owner[0], 0x0)
    };

    ASSERT_NE(dmScript::INVALID_TIMER_HANDLE, handles[0]);
    ASSERT_NE(dmScript::INVALID_TIMER_HANDLE, handles[1]);
    ASSERT_NE(dmScript::INVALID_TIMER_HANDLE, handles[2]);
    ASSERT_NE(dmScript::INVALID_TIMER_HANDLE, handles[3]);
    ASSERT_NE(dmScript::INVALID_TIMER_HANDLE, handles[4]);

    bool cancelled = dmScript::CancelTimer(timer_world, handles[2]);
    ASSERT_EQ(true, cancelled);

    uint32_t killCount = dmScript::KillTimers(timer_world, owner[0]);
    ASSERT_EQ(4u, killCount);

    ASSERT_EQ(0u, GetAliveTimers(timer_world));

    dmScript::DeleteTimerWorld(timer_world);
}

TEST_F(ScriptTimerTest, TestMixedOwnersTimer)
{
    dmScript::HTimerWorld timer_world = dmScript::NewTimerWorld();

    uintptr_t owner[] =
    {
        1u,
        2u
    };

    dmScript::HTimer handles[] =
    {
        dmScript::AddTimer(timer_world, 0.016f, false, TestCallback, owner[0], 0x0),
        dmScript::AddTimer(timer_world, 0.017f, false, TestCallback, owner[1], 0x0),
        dmScript::AddTimer(timer_world, 0.018f, false, TestCallback, owner[0], 0x0),
        dmScript::AddTimer(timer_world, 0.019f, false, TestCallback, owner[0], 0x0),
        dmScript::AddTimer(timer_world, 0.020f, false, TestCallback, owner[1], 0x0)
    };

    ASSERT_NE(dmScript::INVALID_TIMER_HANDLE, handles[0]);
    ASSERT_NE(dmScript::INVALID_TIMER_HANDLE, handles[1]);
    ASSERT_NE(dmScript::INVALID_TIMER_HANDLE, handles[2]);
    ASSERT_NE(dmScript::INVALID_TIMER_HANDLE, handles[3]);
    ASSERT_NE(dmScript::INVALID_TIMER_HANDLE, handles[4]);

    bool cancelled = dmScript::CancelTimer(timer_world, handles[2]);
    ASSERT_EQ(true, cancelled);

    uint32_t killCount = dmScript::KillTimers(timer_world, owner[0]);
    ASSERT_EQ(2u, killCount);

    killCount = dmScript::CancelTimer(timer_world, handles[4]);
    ASSERT_EQ(1u, killCount);

    killCount = dmScript::KillTimers(timer_world, owner[0]);
    ASSERT_EQ(0u, killCount);

    killCount = dmScript::KillTimers(timer_world, owner[1]);
    ASSERT_EQ(1u, killCount);

    ASSERT_EQ(0u, GetAliveTimers(timer_world));

    dmScript::DeleteTimerWorld(timer_world);
}

TEST_F(ScriptTimerTest, TestTimerTriggerCountLimit)
{
    dmScript::HTimerWorld timer_world = dmScript::NewTimerWorld();

    uintptr_t owner[8] = {
        1u,
        2u,
        3u,
        4u,
        5u,
        6u,
        7u,
        8u
    };

    dmArray<dmScript::HTimer> handles;
    handles.SetCapacity(dmScript::MAX_TIMER_CAPACITY);
    handles.SetSize(dmScript::MAX_TIMER_CAPACITY);

    uint32_t timer_count = 0;

    for (; timer_count < handles.Size(); ++timer_count)
    {
        handles[timer_count] = dmScript::AddTimer(timer_world, 0.10f + timer_count, false, TestCallback, owner[timer_count % 8], 0x0);
        if (handles[timer_count] == dmScript::INVALID_TIMER_HANDLE)
        {
            break;
        }
    }

    ASSERT_LT(16u, timer_count);

    for (uint32_t i = 0; i < 8; ++i)
    {
        dmScript::KillTimers(timer_world, owner[i]);
    }

    ASSERT_EQ(0u, GetAliveTimers(timer_world));

    dmScript::DeleteTimerWorld(timer_world);
}

TEST_F(ScriptTimerTest, TestOneshotTimerCallback)
{
    dmScript::HTimerWorld timer_world = dmScript::NewTimerWorld();

    static dmScript::HTimer handle = dmScript::INVALID_TIMER_HANDLE;

    struct Callback {
        static void cb(dmScript::HTimerWorld timer_world, dmScript::TimerEventType event_type, dmScript::HTimer timer_handle, float time_elapsed, uintptr_t owner, uintptr_t userdata)
        {
            ASSERT_EQ(dmScript::TIMER_EVENT_TRIGGER_WILL_DIE, event_type);
            ASSERT_EQ(handle, timer_handle);
            ++TimerTestCallback::callback_count;
        }
    };

    handle = dmScript::AddTimer(timer_world, 2.f, false, Callback::cb, 0x10, 0x0);
    ASSERT_NE(dmScript::INVALID_TIMER_HANDLE, handle);

    dmScript::UpdateTimers(timer_world, 1.f);
    ASSERT_EQ(0u, TimerTestCallback::callback_count);
    dmScript::UpdateTimers(timer_world, 1.f);
    ASSERT_EQ(1u, TimerTestCallback::callback_count);
    dmScript::UpdateTimers(timer_world, 1.f);
    ASSERT_EQ(1u, TimerTestCallback::callback_count);
    dmScript::UpdateTimers(timer_world, 1.f);
    ASSERT_EQ(1u, TimerTestCallback::callback_count);

    ASSERT_FALSE(dmScript::CancelTimer(timer_world, handle));

    ASSERT_EQ(0u, GetAliveTimers(timer_world));

    dmScript::DeleteTimerWorld(timer_world);
}

TEST_F(ScriptTimerTest, TestRepeatTimerCallback)
{
    dmScript::HTimerWorld timer_world = dmScript::NewTimerWorld();

    static dmScript::HTimer handle = dmScript::INVALID_TIMER_HANDLE;

    struct Callback {
        static void cb(dmScript::HTimerWorld timer_world, dmScript::TimerEventType event_type, dmScript::HTimer timer_handle, float time_elapsed, uintptr_t owner, uintptr_t userdata)
        {
            ASSERT_EQ(handle, timer_handle);
            switch (event_type)
            {
                case dmScript::TIMER_EVENT_TRIGGER_WILL_DIE:
                case dmScript::TIMER_EVENT_TRIGGER_WILL_REPEAT:
                    ++TimerTestCallback::callback_count;
                    break;
                case dmScript::TIMER_EVENT_CANCELLED:
                    ++TimerTestCallback::cancel_count;
                    break;
            }
        }
    };

    handle = dmScript::AddTimer(timer_world, 2.f, true, Callback::cb, 0x10, 0x0);
    ASSERT_NE(dmScript::INVALID_TIMER_HANDLE, handle);

    dmScript::UpdateTimers(timer_world, 1.f);
    ASSERT_EQ(0u, TimerTestCallback::callback_count);
    dmScript::UpdateTimers(timer_world, 1.f);
    ASSERT_EQ(1u, TimerTestCallback::callback_count);
    dmScript::UpdateTimers(timer_world, 1.f);
    ASSERT_EQ(1u, TimerTestCallback::callback_count);
    dmScript::UpdateTimers(timer_world, 1.f);
    ASSERT_EQ(2u, TimerTestCallback::callback_count);
    dmScript::UpdateTimers(timer_world, 1.f);
    ASSERT_EQ(2u, TimerTestCallback::callback_count);

    ASSERT_TRUE(dmScript::CancelTimer(timer_world, handle));
    ASSERT_EQ(1u, TimerTestCallback::cancel_count);

    dmScript::UpdateTimers(timer_world, 1.f);
    ASSERT_EQ(2u, TimerTestCallback::callback_count);
    dmScript::UpdateTimers(timer_world, 1.f);
    ASSERT_EQ(2u, TimerTestCallback::callback_count);

    ASSERT_EQ(0u, GetAliveTimers(timer_world));

    dmScript::DeleteTimerWorld(timer_world);
}

TEST_F(ScriptTimerTest, TestUnevenRepeatTimerCallback)
{
    dmScript::HTimerWorld timer_world = dmScript::NewTimerWorld();

    static dmScript::HTimer handle = dmScript::INVALID_TIMER_HANDLE;

    struct Callback {
        static void cb(dmScript::HTimerWorld timer_world, dmScript::TimerEventType event_type, dmScript::HTimer timer_handle, float time_elapsed, uintptr_t owner, uintptr_t userdata)
        {
            ASSERT_EQ(handle, timer_handle);
            switch (event_type)
            {
                case dmScript::TIMER_EVENT_TRIGGER_WILL_DIE:
                case dmScript::TIMER_EVENT_TRIGGER_WILL_REPEAT:
                    ++TimerTestCallback::callback_count;
                    break;
                case dmScript::TIMER_EVENT_CANCELLED:
                    ++TimerTestCallback::cancel_count;
                    break;
            }
        }
    };

    handle = dmScript::AddTimer(timer_world, 1.5f, true, Callback::cb, 0x10, 0x0);
    ASSERT_NE(dmScript::INVALID_TIMER_HANDLE, handle);

    dmScript::UpdateTimers(timer_world, 1.f);
    ASSERT_EQ(0u, TimerTestCallback::callback_count);
    dmScript::UpdateTimers(timer_world, 1.f);
    ASSERT_EQ(1u, TimerTestCallback::callback_count);
    dmScript::UpdateTimers(timer_world, 1.f);
    ASSERT_EQ(2u, TimerTestCallback::callback_count);
    dmScript::UpdateTimers(timer_world, 1.f);
    ASSERT_EQ(2u, TimerTestCallback::callback_count);
    dmScript::UpdateTimers(timer_world, 4.f);   // We only trigger once per Update!
    ASSERT_EQ(3u, TimerTestCallback::callback_count);
    dmScript::UpdateTimers(timer_world, 1.f);
    ASSERT_EQ(4u, TimerTestCallback::callback_count);
    dmScript::UpdateTimers(timer_world, 2.0f);
    ASSERT_EQ(5u, TimerTestCallback::callback_count);
    dmScript::UpdateTimers(timer_world, 2.0f);
    ASSERT_EQ(6u, TimerTestCallback::callback_count);
    dmScript::UpdateTimers(timer_world, 2.0f);
    ASSERT_EQ(7u, TimerTestCallback::callback_count);
    dmScript::UpdateTimers(timer_world, 5.5f);
    ASSERT_EQ(8u, TimerTestCallback::callback_count);

    ASSERT_TRUE(dmScript::CancelTimer(timer_world, handle));
    ASSERT_EQ(1u, TimerTestCallback::cancel_count);

    dmScript::UpdateTimers(timer_world, 1.f);
    ASSERT_EQ(8u, TimerTestCallback::callback_count);
    dmScript::UpdateTimers(timer_world, 1.f);
    ASSERT_EQ(8u, TimerTestCallback::callback_count);
    dmScript::UpdateTimers(timer_world, 1.f);
    ASSERT_EQ(8u, TimerTestCallback::callback_count);

    ASSERT_EQ(0u, GetAliveTimers(timer_world));

    dmScript::DeleteTimerWorld(timer_world);
}

TEST_F(ScriptTimerTest, TestUnevenShortRepeatTimerCallback)
{
    dmScript::HTimerWorld timer_world = dmScript::NewTimerWorld();

    static dmScript::HTimer handle = dmScript::INVALID_TIMER_HANDLE;

    struct Callback {
        static void cb(dmScript::HTimerWorld timer_world, dmScript::TimerEventType event_type, dmScript::HTimer timer_handle, float time_elapsed, uintptr_t owner, uintptr_t userdata)
        {
            ASSERT_EQ(handle, timer_handle);
            switch (event_type)
            {
                case dmScript::TIMER_EVENT_TRIGGER_WILL_DIE:
                case dmScript::TIMER_EVENT_TRIGGER_WILL_REPEAT:
                    ++TimerTestCallback::callback_count;
                    break;
                case dmScript::TIMER_EVENT_CANCELLED:
                    ++TimerTestCallback::cancel_count;
                    break;
            }
            TimerTestCallback::elapsed_time += time_elapsed;
        }
    };
    handle = dmScript::AddTimer(timer_world, 0.5f, true, Callback::cb, 0x10, 0x0);
    ASSERT_NE(dmScript::INVALID_TIMER_HANDLE, handle);

    dmScript::UpdateTimers(timer_world, 1.f);
    ASSERT_EQ(1u, TimerTestCallback::callback_count);
    ASSERT_EQ(1.f, TimerTestCallback::elapsed_time);

    dmScript::UpdateTimers(timer_world, 0.5f);
    ASSERT_EQ(2u, TimerTestCallback::callback_count);
    ASSERT_EQ(1.5f, TimerTestCallback::elapsed_time);

    bool cancelled = dmScript::CancelTimer(timer_world, handle);
    ASSERT_TRUE(cancelled);
    ASSERT_EQ(1u, TimerTestCallback::cancel_count);

    ASSERT_EQ(0u, GetAliveTimers(timer_world));

    dmScript::DeleteTimerWorld(timer_world);
}

TEST_F(ScriptTimerTest, TestRepeatTimerCancelInCallback)
{
    dmScript::HTimerWorld timer_world = dmScript::NewTimerWorld();

    static dmScript::HTimer handle = dmScript::INVALID_TIMER_HANDLE;

    struct Callback {
        static void cb(dmScript::HTimerWorld timer_world, dmScript::TimerEventType event_type, dmScript::HTimer timer_handle, float time_elapsed, uintptr_t owner, uintptr_t userdata)
        {
            ASSERT_EQ(handle, timer_handle);

            ASSERT_NE(dmScript::TIMER_EVENT_TRIGGER_WILL_DIE, event_type);

            switch (event_type)
            {
                case dmScript::TIMER_EVENT_TRIGGER_WILL_DIE:
                case dmScript::TIMER_EVENT_TRIGGER_WILL_REPEAT:
                    {
                        ASSERT_NE(2u, TimerTestCallback::callback_count);
                        ++TimerTestCallback::callback_count;
                        if (TimerTestCallback::callback_count == 2u)
                        {
                            bool cancelled = dmScript::CancelTimer(timer_world, timer_handle);
                            ASSERT_EQ(true, cancelled);
                        }
                        else
                        {
                            ASSERT_GT(2u, TimerTestCallback::callback_count);
                        }
                    }
                    break;
                case dmScript::TIMER_EVENT_CANCELLED:
                    ++TimerTestCallback::cancel_count;
                    break;
            }
        }
    };

    handle = dmScript::AddTimer(timer_world, 2.f, true, Callback::cb, 0x10, 0x0);
    ASSERT_NE(dmScript::INVALID_TIMER_HANDLE, handle);

    dmScript::UpdateTimers(timer_world, 1.f);
    ASSERT_EQ(0u, TimerTestCallback::callback_count);
    dmScript::UpdateTimers(timer_world, 1.f);
    ASSERT_EQ(1u, TimerTestCallback::callback_count);
    dmScript::UpdateTimers(timer_world, 1.f);
    ASSERT_EQ(1u, TimerTestCallback::callback_count);
    dmScript::UpdateTimers(timer_world, 1.f);
    ASSERT_EQ(2u, TimerTestCallback::callback_count);
    bool cancelled = dmScript::CancelTimer(timer_world, handle);
    ASSERT_EQ(false, cancelled);
    ASSERT_EQ(1u, TimerTestCallback::cancel_count);

    dmScript::UpdateTimers(timer_world, 1.f);
    ASSERT_EQ(2u, TimerTestCallback::callback_count);
    dmScript::UpdateTimers(timer_world, 1.f);
    ASSERT_EQ(2u, TimerTestCallback::callback_count);
    dmScript::UpdateTimers(timer_world, 1.f);
    ASSERT_EQ(2u, TimerTestCallback::callback_count);

    ASSERT_EQ(0u, GetAliveTimers(timer_world));

    dmScript::DeleteTimerWorld(timer_world);
}

TEST_F(ScriptTimerTest, TestOneshotTimerCancelInCallback)
{
    dmScript::HTimerWorld timer_world = dmScript::NewTimerWorld();

    static dmScript::HTimer handle = dmScript::INVALID_TIMER_HANDLE;

    struct Callback {
        static void cb(dmScript::HTimerWorld timer_world, dmScript::TimerEventType event_type, dmScript::HTimer timer_handle, float time_elapsed, uintptr_t owner, uintptr_t userdata)
        {
            ASSERT_EQ(handle, timer_handle);

            ASSERT_NE(dmScript::TIMER_EVENT_TRIGGER_WILL_REPEAT, event_type);
            switch (event_type)
            {
                case dmScript::TIMER_EVENT_TRIGGER_WILL_DIE:
                case dmScript::TIMER_EVENT_TRIGGER_WILL_REPEAT:
                    ASSERT_EQ(0u, TimerTestCallback::callback_count);
                    ++TimerTestCallback::callback_count;
                    ASSERT_TRUE(dmScript::CancelTimer(timer_world, timer_handle));
                    break;
                case dmScript::TIMER_EVENT_CANCELLED:
                    ASSERT_EQ(0u, TimerTestCallback::cancel_count);
                    ++TimerTestCallback::cancel_count;
                    break;
            }
        }
    };

    handle = dmScript::AddTimer(timer_world, 2.f, false, Callback::cb, 0x10, 0x0);
    ASSERT_NE(dmScript::INVALID_TIMER_HANDLE, handle);

    dmScript::UpdateTimers(timer_world, 1.f);
    ASSERT_EQ(0u, TimerTestCallback::callback_count);
    ASSERT_EQ(0u, TimerTestCallback::cancel_count);
    dmScript::UpdateTimers(timer_world, 1.f);
    ASSERT_EQ(1u, TimerTestCallback::callback_count);
    ASSERT_EQ(1u, TimerTestCallback::cancel_count);
    bool cancelled = dmScript::CancelTimer(timer_world, handle);
    ASSERT_EQ(false, cancelled);
    ASSERT_EQ(1u, TimerTestCallback::cancel_count);
    dmScript::UpdateTimers(timer_world, 1.f);
    ASSERT_EQ(TimerTestCallback::callback_count, 1u);
    dmScript::UpdateTimers(timer_world, 1.f);
    ASSERT_EQ(TimerTestCallback::callback_count, 1u);

    ASSERT_EQ(GetAliveTimers(timer_world), 0u);

    dmScript::DeleteTimerWorld(timer_world);
}

TEST_F(ScriptTimerTest, TestTriggerTimerInCallback)
{
    dmScript::HTimerWorld timer_world = dmScript::NewTimerWorld();

    static dmScript::HTimer outer_handle = dmScript::INVALID_TIMER_HANDLE;
    static dmScript::HTimer inner_handle = dmScript::INVALID_TIMER_HANDLE;
    static dmScript::HTimer inner2_handle = dmScript::INVALID_TIMER_HANDLE;

    struct Callback {
        static void cb(dmScript::HTimerWorld timer_world, dmScript::TimerEventType event_type, dmScript::HTimer timer_handle, float time_elapsed, uintptr_t owner, uintptr_t userdata)
        {
            switch (event_type)
            {
                case dmScript::TIMER_EVENT_TRIGGER_WILL_DIE:
                case dmScript::TIMER_EVENT_TRIGGER_WILL_REPEAT:
                    ++TimerTestCallback::callback_count;
                    {
                        if (TimerTestCallback::callback_count < 2u)
                        {
                            ASSERT_EQ(outer_handle, timer_handle);
                            outer_handle = dmScript::AddTimer(timer_world, 2.f, false, Callback::cb, owner, 0x0);
                            ASSERT_NE(dmScript::INVALID_TIMER_HANDLE, outer_handle);
                        }
                        else if (TimerTestCallback::callback_count == 2u)
                        {
                            ASSERT_EQ(outer_handle, timer_handle);
                            inner_handle = dmScript::AddTimer(timer_world, 0.f, false, Callback::cb, owner, 0x0);
                            ASSERT_NE(dmScript::INVALID_TIMER_HANDLE, inner_handle);
                        }
                        else if (TimerTestCallback::callback_count == 3u)
                        {
                            ASSERT_EQ(inner_handle, timer_handle);
                            inner2_handle = dmScript::AddTimer(timer_world, 1.f, false, Callback::cb, owner, 0x0);
                            ASSERT_NE(dmScript::INVALID_TIMER_HANDLE, inner2_handle);
                        }
                    }
                    break;
                case dmScript::TIMER_EVENT_CANCELLED:
                    ++TimerTestCallback::cancel_count;
                    break;
            }
        }
    };

    outer_handle = dmScript::AddTimer(timer_world, 2.f, false, Callback::cb, 0x10, 0x0);
    ASSERT_NE(dmScript::INVALID_TIMER_HANDLE, outer_handle);

    dmScript::UpdateTimers(timer_world, 1.f);
    ASSERT_EQ(0u, TimerTestCallback::callback_count);
    dmScript::UpdateTimers(timer_world, 1.f);
    ASSERT_EQ(1u, TimerTestCallback::callback_count);
    dmScript::UpdateTimers(timer_world, 1.f);
    ASSERT_EQ(1u, TimerTestCallback::callback_count);
    dmScript::UpdateTimers(timer_world, 1.f);
    ASSERT_EQ(2u, TimerTestCallback::callback_count);

    bool cancelled = dmScript::CancelTimer(timer_world, outer_handle);
    ASSERT_EQ(false, cancelled);
    ASSERT_EQ(0u, TimerTestCallback::cancel_count);

    dmScript::UpdateTimers(timer_world, 0.00001f);
    ASSERT_EQ(3u, TimerTestCallback::callback_count);

    cancelled = dmScript::CancelTimer(timer_world, inner_handle);
    ASSERT_EQ(false, cancelled);
    ASSERT_EQ(0u, TimerTestCallback::cancel_count);

    dmScript::UpdateTimers(timer_world, 1.f);
    ASSERT_EQ(4u, TimerTestCallback::callback_count);

    cancelled = dmScript::CancelTimer(timer_world, inner2_handle);
    ASSERT_EQ(false, cancelled);
    ASSERT_EQ(0u, TimerTestCallback::cancel_count);

    dmScript::UpdateTimers(timer_world, 1.f);
    ASSERT_EQ(4u, TimerTestCallback::callback_count);

    ASSERT_EQ(0u, GetAliveTimers(timer_world));

    dmScript::DeleteTimerWorld(timer_world);
}

static void ShortRepeatTimerCallback(dmScript::HTimerWorld timer_world, dmScript::TimerEventType event_type, dmScript::HTimer timer_handle, float time_elapsed, uintptr_t owner, uintptr_t userdata)
{
    switch (event_type)
    {
        case dmScript::TIMER_EVENT_TRIGGER_WILL_REPEAT:
        case dmScript::TIMER_EVENT_TRIGGER_WILL_DIE:
            ++TimerTestCallback::callback_count;
            break;
        case dmScript::TIMER_EVENT_CANCELLED:
            ++TimerTestCallback::cancel_count;
            break;
    }
}

TEST_F(ScriptTimerTest, TestShortRepeatTimerCallback)
{
    dmScript::HTimerWorld timer_world = dmScript::NewTimerWorld();

    static dmScript::HTimer handle = dmScript::INVALID_TIMER_HANDLE;

    handle = dmScript::AddTimer(timer_world, 0.1f, true, ShortRepeatTimerCallback, 0x10, 0x0);
    ASSERT_NE(dmScript::INVALID_TIMER_HANDLE, handle);

    dmScript::UpdateTimers(timer_world, 1.f);
    ASSERT_EQ(1u, TimerTestCallback::callback_count);
    dmScript::UpdateTimers(timer_world, 1.f);
    ASSERT_EQ(2u, TimerTestCallback::callback_count);
    dmScript::UpdateTimers(timer_world, 1.f);
    ASSERT_EQ(3u, TimerTestCallback::callback_count);
    dmScript::UpdateTimers(timer_world, 1.f);
    ASSERT_EQ(4u, TimerTestCallback::callback_count);
    bool cancelled = dmScript::CancelTimer(timer_world, handle);
    ASSERT_EQ(true, cancelled);
    ASSERT_EQ(1u, TimerTestCallback::cancel_count);

    dmScript::UpdateTimers(timer_world, 1.f);
    ASSERT_EQ(4u, TimerTestCallback::callback_count);
    dmScript::UpdateTimers(timer_world, 1.f);
    ASSERT_EQ(4u, TimerTestCallback::callback_count);

    ASSERT_EQ(0u, GetAliveTimers(timer_world));

    dmScript::DeleteTimerWorld(timer_world);
}

static void ReplaceOwnerTimers(dmScript::HTimerWorld world, dmScript::TimerEventType, dmScript::HTimer, float, uintptr_t owner, uintptr_t)
{
    ASSERT_NE(dmScript::INVALID_TIMER_HANDLE, dmScript::AddTimer(world, 0.0f, false, TestCallback, 2, 0));
    ASSERT_EQ(1u, dmScript::KillTimers(world, owner));
}

// Killing an owner during a callback must preserve the update snapshot when a lower slot is reused.
TEST_F(ScriptTimerTest, KillTimersPreservesPendingUpdates)
{
    dmScript::HTimerWorld world = dmScript::NewTimerWorld();
    dmScript::HTimer first = dmScript::AddTimer(world, 0.0f, false, TestCallback, 1, 0);
    dmScript::HTimer current = dmScript::AddTimer(world, 0.0f, true, ReplaceOwnerTimers, 1, 0);
    dmScript::HTimer pending = dmScript::AddTimer(world, 0.0f, false, TestCallback, 2, 0);
    ASSERT_TRUE(dmScript::CancelTimer(world, first));

    dmScript::UpdateTimers(world, 0.5f);
    ASSERT_EQ(1u, TimerTestCallback::callback_count);
    ASSERT_FALSE(dmScript::CancelTimer(world, current));
    ASSERT_FALSE(dmScript::CancelTimer(world, pending));
    ASSERT_EQ(1u, dmScript::GetAliveTimers(world));

    dmScript::UpdateTimers(world, 0.5f);
    ASSERT_EQ(2u, TimerTestCallback::callback_count);
    ASSERT_EQ(0u, dmScript::GetAliveTimers(world));
    dmScript::DeleteTimerWorld(world);
}

TEST_F(ScriptTimerTest, TestKillTimers)
{
    dmScript::HTimerWorld timer_world = dmScript::NewTimerWorld();

    dmScript::HTimer handles[5];

    for (uint32_t i = 0; i < 5; ++i)
    {
        handles[i] = dmScript::AddTimer(timer_world, 1.0f, true, TestCallback, 0x10, 0x0);
        ASSERT_NE(dmScript::INVALID_TIMER_HANDLE, handles[i]);
    }

    dmScript::UpdateTimers(timer_world, 1.f);
    ASSERT_EQ(5u, TimerTestCallback::callback_count);
    ASSERT_EQ(0u, TimerTestCallback::cancel_count);

    dmScript::UpdateTimers(timer_world, 1.f);
    ASSERT_EQ(10u, TimerTestCallback::callback_count);
    ASSERT_EQ(0u, TimerTestCallback::cancel_count);

    dmScript::UpdateTimers(timer_world, 1.f);
    ASSERT_EQ(15u, TimerTestCallback::callback_count);
    ASSERT_EQ(0u, TimerTestCallback::cancel_count);

    uint32_t kill_count = dmScript::KillTimers(timer_world, 0x10);
    ASSERT_EQ(5u, kill_count);
    ASSERT_EQ(0u, TimerTestCallback::cancel_count);
    ASSERT_EQ(0u, GetAliveTimers(timer_world));

    dmScript::UpdateTimers(timer_world, 1.f);
    ASSERT_EQ(15u, TimerTestCallback::callback_count);
    ASSERT_EQ(0u, TimerTestCallback::cancel_count);

    kill_count = dmScript::KillTimers(timer_world, 0x10);
    ASSERT_EQ(0u, kill_count);

    ASSERT_EQ(0u, GetAliveTimers(timer_world));

    dmScript::DeleteTimerWorld(timer_world);
}

static dmScript::HTimer cb_callback_handle = dmScript::INVALID_TIMER_HANDLE;
static uint32_t cb_callback_counter = 0u;
static float cb_elapsed_time = 0.0f;

static int CallbackCounter(lua_State* L)
{
    int top = lua_gettop(L);
    const int handle = luaL_checkint(L, 1);
    const double dt = luaL_checknumber(L, 2);
    cb_callback_handle = (dmScript::HTimer)handle;
    cb_elapsed_time += dt;
    ++cb_callback_counter;
    assert(top == lua_gettop(L));
    return 0;
}

static const luaL_reg Module_methods[] = {
    { "callback_counter", CallbackCounter},
    { 0, 0 }
};

static void LuaInit(lua_State* L) {
    int top = lua_gettop(L);

    luaL_register(L, "test", Module_methods);

    lua_pop(L, 1);
    assert(top == lua_gettop(L));
}

struct ScriptInstance
{
    int m_InstanceReference;
    int m_ContextTableReference;
    int m_UniqueScriptId;
};

static int ScriptGetInstanceContextTableRef(lua_State* L)
{
    DM_LUA_STACK_CHECK(L, 1);
    const int self_index = 1;

    ScriptInstance* i = (ScriptInstance*)lua_touserdata(L, self_index);
    if (i != 0x0 && i->m_ContextTableReference != LUA_NOREF)
    {
        lua_pushnumber(L, i->m_ContextTableReference);
    }
    else
    {
        lua_pushnil(L);
    }

    return 1;
}

static int ScriptInstanceIsValid(lua_State* L)
{
    ScriptInstance* i = (ScriptInstance*)lua_touserdata(L, 1);
    lua_pushboolean(L, i != 0x0 && i->m_ContextTableReference != LUA_NOREF);
    return 1;
}

static int ScriptScriptGetUniqueScriptId(lua_State* L)
{
    ScriptInstance* inst = (ScriptInstance*)lua_touserdata(L, 1);
    lua_pushinteger(L, (lua_Integer)inst->m_UniqueScriptId);
    return 1;
}

static const luaL_reg ScriptInstance_methods[] =
{
    {0,0}
};

static const luaL_reg ScriptInstance_meta[] =
{
    {dmScript::META_TABLE_IS_VALID,                 ScriptInstanceIsValid},
    {dmScript::META_GET_INSTANCE_CONTEXT_TABLE_REF, ScriptGetInstanceContextTableRef},
    {dmScript::META_GET_UNIQUE_SCRIPT_ID,           ScriptScriptGetUniqueScriptId},
    {0, 0}
};

static void CreateScriptInstance(lua_State* L, const char* type)
{
    ScriptInstance* i = (ScriptInstance *)lua_newuserdata(L, sizeof(ScriptInstance));
    i->m_InstanceReference = dmScript::Ref( L, LUA_REGISTRYINDEX );

    lua_newtable(L);
    i->m_ContextTableReference = dmScript::Ref( L, LUA_REGISTRYINDEX );
    i->m_UniqueScriptId = dmScript::GenerateUniqueScriptId();

    lua_rawgeti(L, LUA_REGISTRYINDEX, i->m_InstanceReference);
    luaL_getmetatable(L, type);
    lua_setmetatable(L, -2);
}

static void DeleteScriptInstance(lua_State* L)
{
    ScriptInstance* i = (ScriptInstance *)lua_touserdata(L, -1);
    dmScript::Unref(L, LUA_REGISTRYINDEX, i->m_InstanceReference);
    dmScript::Unref(L, LUA_REGISTRYINDEX, i->m_ContextTableReference);
}

TEST_F(ScriptTimerTest, TestLuaOneshot)
{
    int top = lua_gettop(L);
    LuaInit(L);

    dmScript::HScriptWorld script_world = dmScript::NewScriptWorld(m_Context);

    const char pre_script[] =
        "local function cb(self, handle, elapsed_time)\n"
        "    print(\"Timer: \"..tostring(handle)..\", Elapsed: \"..tostring(elapsed_time))\n"
        "    test.callback_counter(handle, elapsed_time)\n"
        "end\n"
        "\n"
        "handle = timer.delay(1, false, cb)\n"
        "assert(handle ~= timer.INVALID_TIMER_HANDLE)\n"
        "\n";

    const char post_script[] =
        "local cancelled = timer.cancel(handle)\n"
        "assert(cancelled == false)\n";

    cb_callback_counter = 0u;
    cb_elapsed_time = 0.0f;

    const char* SCRIPTINSTANCE = "TestScriptInstance";

    dmScript::RegisterUserType(L, SCRIPTINSTANCE, ScriptInstance_methods, ScriptInstance_meta);

    CreateScriptInstance(L, SCRIPTINSTANCE);
    dmScript::SetInstance(L);

    ASSERT_TRUE(dmScript::IsInstanceValid(L));
    dmScript::InitializeInstance(script_world);

    ASSERT_TRUE(RunString(L, pre_script));
    ASSERT_EQ(top, lua_gettop(L));

    dmScript::UpdateScriptWorld(script_world, 1.0f);

    ASSERT_NE(dmScript::INVALID_TIMER_HANDLE, cb_callback_handle);
    ASSERT_EQ(1u, cb_callback_counter);
    ASSERT_EQ(1.0f, cb_elapsed_time);

    dmScript::UpdateScriptWorld(script_world, 1.0f);
    ASSERT_EQ(1u, cb_callback_counter);
    ASSERT_EQ(1.0f, cb_elapsed_time);

    ASSERT_TRUE(RunString(L, post_script));
    ASSERT_EQ(top, lua_gettop(L));

    FinalizeInstance(script_world);

    dmScript::GetInstance(L);
    DeleteScriptInstance(L);

    lua_pushnil(L);
    dmScript::SetInstance(L);

    dmScript::DeleteScriptWorld(script_world);
}

TEST_F(ScriptTimerTest, TestLuaRepeating)
{
    int top = lua_gettop(L);
    LuaInit(L);

    dmScript::HScriptWorld script_world = dmScript::NewScriptWorld(m_Context);

    const char pre_script[] =
        "local function cb(self, handle, elapsed_time)\n"
        "    print(\"Timer: \"..tostring(handle)..\", Elapsed: \"..tostring(elapsed_time))\n"
        "    test.callback_counter(handle, elapsed_time)\n"
        "end\n"
        "\n"
        "handle = timer.delay(0.5, true, cb)\n"
        "\n";

    const char post_script[] =
        "local cancelled = timer.cancel(handle)\n"
        "if cancelled == false then\n"
        "    print(\"ERROR\")"  // Would be nicer if we could force the lua execution to return an error here!
        "end";

    cb_callback_counter = 0u;
    cb_elapsed_time = 0.0f;

    const char* SCRIPTINSTANCE = "TestScriptInstance";
    dmScript::RegisterUserType(L, SCRIPTINSTANCE, ScriptInstance_methods, ScriptInstance_meta);

    CreateScriptInstance(L, SCRIPTINSTANCE);
    dmScript::SetInstance(L);

    ASSERT_TRUE(dmScript::IsInstanceValid(L));
    dmScript::InitializeInstance(script_world);

    ASSERT_TRUE(RunString(L, pre_script));
    ASSERT_EQ(top, lua_gettop(L));

    dmScript::UpdateScriptWorld(script_world, 1.0f);

    ASSERT_NE(dmScript::INVALID_TIMER_HANDLE, cb_callback_handle);
    ASSERT_EQ(1u, cb_callback_counter);
    ASSERT_EQ(1.0f, cb_elapsed_time);

    dmScript::UpdateScriptWorld(script_world, 0.5f);
    ASSERT_EQ(2u, cb_callback_counter);
    ASSERT_EQ(1.5f, cb_elapsed_time);

    ASSERT_TRUE(RunString(L, post_script));
    ASSERT_EQ(top, lua_gettop(L));

    FinalizeInstance(script_world);

    dmScript::GetInstance(L);
    DeleteScriptInstance(L);

    lua_pushnil(L);
    dmScript::SetInstance(L);

    dmScript::DeleteScriptWorld(script_world);
}

TEST_F(ScriptTimerTest, TestLuaTimerGetInfo)
{
    int top = lua_gettop(L);
    LuaInit(L);

    dmScript::HScriptWorld script_world = dmScript::NewScriptWorld(m_Context);

    const char pre_script[] =
        "handle_1 = timer.delay(1, true, function() end)\n"
        "handle_2 = timer.delay(2, false, function() end)\n";
    //0
    const char check_1[] =
        "local data1 = timer.get_info(handle_1)\n"
        "assert(data1.delay == 1)\n"
        "assert(data1.time_remaining == 1)\n"
        "assert(data1.repeating == true)\n"
        "data1.delay = -1\n"
        "local fresh = timer.get_info(handle_1)\n"
        "assert(fresh ~= data1 and fresh.delay == 1)\n"

        "local data2 = timer.get_info(handle_2)\n"
        "assert(data2.delay == 2)\n"
        "assert(data2.time_remaining == 2)\n"
        "assert(data2.repeating == false)\n";
    //0.5
    const char check_2[] =
        "local data1 = timer.get_info(handle_1)\n"
        "assert(data1.delay == 1)\n"
        "assert(data1.time_remaining == 0.5)\n"
        "assert(data1.repeating == true)\n"
        "local data2 = timer.get_info(handle_2)\n"
        "assert(data2.delay == 2)\n"
        "assert(data2.time_remaining == 1.5)\n"
        "assert(data2.repeating == false)\n";
    //1
     const char check_3[] =
        "local data1 = timer.get_info(handle_1)\n"
        "assert(data1.delay == 1)\n"
        "assert(data1.time_remaining == 1)\n"
        "assert(data1.repeating == true)\n"
        "local data2 = timer.get_info(handle_2)\n"
        "assert(data2.delay == 2)\n"
        "assert(data2.time_remaining == 1)\n"
        "assert(data2.repeating == false)\n";
    //2
    const char check_4[] =
        "local data1 = timer.get_info(handle_1)\n"
        "assert(data1.delay == 1)\n"
        "assert(data1.time_remaining == 1)\n"
        "assert(data1.repeating == true)\n"
        "local data2 = timer.get_info(handle_2)\n"
        "assert(data2 == nil)\n";
    const char* SCRIPTINSTANCE = "TestScriptInstance";
    dmScript::RegisterUserType(L, SCRIPTINSTANCE, ScriptInstance_methods, ScriptInstance_meta);

    CreateScriptInstance(L, SCRIPTINSTANCE);
    dmScript::SetInstance(L);

    ASSERT_TRUE(dmScript::IsInstanceValid(L));
    dmScript::InitializeInstance(script_world);

    ASSERT_TRUE(RunString(L, pre_script));
    ASSERT_EQ(top, lua_gettop(L));

    ASSERT_TRUE(RunString(L, check_1));
    ASSERT_EQ(top, lua_gettop(L));

    dmScript::UpdateScriptWorld(script_world, 0.5f);
    ASSERT_TRUE(RunString(L, check_2));
    ASSERT_EQ(top, lua_gettop(L));

    dmScript::UpdateScriptWorld(script_world, 0.5f);
    ASSERT_TRUE(RunString(L, check_3));
    ASSERT_EQ(top, lua_gettop(L));

    dmScript::UpdateScriptWorld(script_world, 1.0f);
    ASSERT_TRUE(RunString(L, check_4));
    ASSERT_EQ(top, lua_gettop(L));

    // Test getting info on a cancelled timer
    const char check_get_info_cancelled[] =
        "handle_1 = timer.delay(1, true, function() end)\n"
        "local data1 = timer.get_info(handle_1)\n"
        "assert(data1 ~= nil)\n"
        "timer.cancel(handle_1)\n"
        "handle_2 = timer.delay(1, true, function() end)\n"
        "local data2 = timer.get_info(handle_1)\n"
        "assert(data2 == nil)\n";

    ASSERT_TRUE(RunString(L, check_get_info_cancelled));
    ASSERT_EQ(top, lua_gettop(L));

    FinalizeInstance(script_world);

    dmScript::GetInstance(L);
    DeleteScriptInstance(L);

    lua_pushnil(L);
    dmScript::SetInstance(L);

    dmScript::DeleteScriptWorld(script_world);
}

// Repro for https://github.com/defold/defold/issues/12436:
// a repeating Lua timer cancels itself from inside its own callback, forces
// GC/allocation pressure, and immediately starts a new repeating timer. This
// exercises callback lifetime while the outer InvokeCallback is still unwinding.
TEST_F(ScriptTimerTest, TestLuaRepeatingCancelRestartInCallback)
{
    int top = lua_gettop(L);
    LuaInit(L);
    int ref_count = dmScript::GetLuaRefCount();

    dmScript::HScriptWorld script_world = dmScript::NewScriptWorld(m_Context);

    const char pre_script[] =
    "handle = nil\n"
    "local callback\n"
    "local function gc_pressure()\n"
    "    collectgarbage(\"collect\")\n"
    "    local garbage = {}\n"
    "    local vector4 = vmath and vmath.vector4\n"
    "    for i = 1, 4096 do\n"
    "        if vector4 then\n"
    "            garbage[#garbage + 1] = vector4(i, i, i, i)\n"
    "        end\n"
    "        garbage[#garbage + 1] = { i, tostring(i), tostring({}) }\n"
    "    end\n"
    "    return garbage\n"
    "end\n"
    "callback = function(self, timer_handle, elapsed_time)\n"
    "    test.callback_counter(timer_handle, elapsed_time)\n"
    "    assert(timer.cancel(timer_handle))\n"
    "    _G.__timer_restart_gc_pressure = gc_pressure()\n"
    "    handle = timer.delay(0, true, callback)\n"
    "    assert(handle ~= timer.INVALID_TIMER_HANDLE)\n"
    "end\n"
    "handle = timer.delay(0, true, callback)\n"
    "assert(handle ~= timer.INVALID_TIMER_HANDLE)\n";

    const char post_script[] =
    "assert(timer.cancel(handle))\n"
    "handle = nil\n"
    "_G.__timer_restart_gc_pressure = nil\n"
    "collectgarbage(\"collect\")\n";

    cb_callback_counter = 0u;
    cb_elapsed_time = 0.0f;

    const char* SCRIPTINSTANCE = "TestScriptInstance";

    dmScript::RegisterUserType(L, SCRIPTINSTANCE, ScriptInstance_methods, ScriptInstance_meta);

    CreateScriptInstance(L, SCRIPTINSTANCE);
    dmScript::SetInstance(L);

    ASSERT_TRUE(dmScript::IsInstanceValid(L));
    dmScript::InitializeInstance(script_world);

    ASSERT_TRUE(RunString(L, pre_script));
    ASSERT_EQ(top, lua_gettop(L));

    for (uint32_t i = 0; i < 4; ++i)
    {
        dmScript::UpdateScriptWorld(script_world, 1.0f);
    }
    ASSERT_EQ(4u, cb_callback_counter);
    ASSERT_EQ(4.0f, cb_elapsed_time);

    ASSERT_TRUE(RunString(L, post_script));
    ASSERT_EQ(top, lua_gettop(L));

    FinalizeInstance(script_world);

    dmScript::GetInstance(L);
    DeleteScriptInstance(L);

    lua_pushnil(L);
    dmScript::SetInstance(L);

    dmScript::DeleteScriptWorld(script_world);
    ASSERT_EQ(ref_count, dmScript::GetLuaRefCount());
}

// A one-shot Lua timer cancels itself from inside its own callback, forces
// GC/allocation pressure, and immediately starts another one-shot timer. This verifies
// that one-shot completion and explicit cancellation defer Lua callback destruction
// until the outer InvokeCallback has unwound.
TEST_F(ScriptTimerTest, TestLuaOneshotCancelRestartInCallback)
{
    int top = lua_gettop(L);
    LuaInit(L);

    dmScript::HScriptWorld script_world = dmScript::NewScriptWorld(m_Context);

    const char pre_script[] =
    "handle = nil\n"
    "local callback\n"
    "local function gc_pressure()\n"
    "    collectgarbage(\"collect\")\n"
    "    local garbage = {}\n"
    "    local vector4 = vmath and vmath.vector4\n"
    "    for i = 1, 4096 do\n"
    "        if vector4 then\n"
    "            garbage[#garbage + 1] = vector4(i, i, i, i)\n"
    "        end\n"
    "        garbage[#garbage + 1] = { i, tostring(i), tostring({}) }\n"
    "    end\n"
    "    return garbage\n"
    "end\n"
    "callback = function(self, timer_handle, elapsed_time)\n"
    "    test.callback_counter(timer_handle, elapsed_time)\n"
    "    assert(timer.cancel(timer_handle))\n"
    "    _G.__timer_oneshot_gc_pressure = gc_pressure()\n"
    "    handle = timer.delay(0, false, callback)\n"
    "    assert(handle ~= timer.INVALID_TIMER_HANDLE)\n"
    "end\n"
    "handle = timer.delay(0, false, callback)\n"
    "assert(handle ~= timer.INVALID_TIMER_HANDLE)\n";

    const char post_script[] =
    "assert(timer.cancel(handle))\n"
    "handle = nil\n"
    "_G.__timer_oneshot_gc_pressure = nil\n"
    "collectgarbage(\"collect\")\n";

    cb_callback_handle = dmScript::INVALID_TIMER_HANDLE;
    cb_callback_counter = 0u;
    cb_elapsed_time = 0.0f;

    const char* SCRIPTINSTANCE = "TestScriptInstance";

    dmScript::RegisterUserType(L, SCRIPTINSTANCE, ScriptInstance_methods, ScriptInstance_meta);

    CreateScriptInstance(L, SCRIPTINSTANCE);
    dmScript::SetInstance(L);

    ASSERT_TRUE(dmScript::IsInstanceValid(L));
    dmScript::InitializeInstance(script_world);

    ASSERT_TRUE(RunString(L, pre_script));
    ASSERT_EQ(top, lua_gettop(L));

    for (uint32_t i = 0; i < 4; ++i)
    {
        dmScript::UpdateScriptWorld(script_world, 1.0f);
    }
    ASSERT_NE(dmScript::INVALID_TIMER_HANDLE, cb_callback_handle);
    ASSERT_EQ(4u, cb_callback_counter);
    ASSERT_EQ(4.0f, cb_elapsed_time);

    ASSERT_TRUE(RunString(L, post_script));
    ASSERT_EQ(top, lua_gettop(L));

    FinalizeInstance(script_world);

    dmScript::GetInstance(L);
    DeleteScriptInstance(L);

    lua_pushnil(L);
    dmScript::SetInstance(L);

    dmScript::DeleteScriptWorld(script_world);
}

// timer.trigger() invokes a Lua timer callback outside the timer update pass. The
// callback cancels its own timer and pressures GC, verifying that the timer becomes
// logically dead immediately while FreeTimer() is deferred until timer.trigger()
// finishes unwinding.
TEST_F(ScriptTimerTest, TestLuaTriggerCancelInCallback)
{
    int top = lua_gettop(L);
    LuaInit(L);
    int ref_count = dmScript::GetLuaRefCount();

    dmScript::HScriptWorld script_world = dmScript::NewScriptWorld(m_Context);

    const char trigger_script[] =
    "handle = nil\n"
    "local function gc_pressure()\n"
    "    collectgarbage(\"collect\")\n"
    "    local garbage = {}\n"
    "    local vector4 = vmath and vmath.vector4\n"
    "    for i = 1, 4096 do\n"
    "        if vector4 then\n"
    "            garbage[#garbage + 1] = vector4(i, i, i, i)\n"
    "        end\n"
    "        garbage[#garbage + 1] = { i, tostring(i), tostring({}) }\n"
    "    end\n"
    "    return garbage\n"
    "end\n"
    "local function callback(self, timer_handle, elapsed_time)\n"
    "    test.callback_counter(timer_handle, elapsed_time)\n"
    "    assert(timer.cancel(timer_handle))\n"
    "    assert(timer.get_info(timer_handle) == nil)\n"
    "    assert(not timer.trigger(timer_handle))\n"
    "    _G.__timer_trigger_gc_pressure = gc_pressure()\n"
    "end\n"
    "handle = timer.delay(10, true, callback)\n"
    "assert(handle ~= timer.INVALID_TIMER_HANDLE)\n"
    "assert(timer.trigger(handle))\n"
    "assert(not timer.cancel(handle))\n"
    "handle = nil\n"
    "_G.__timer_trigger_gc_pressure = nil\n"
    "collectgarbage(\"collect\")\n";

    cb_callback_handle = dmScript::INVALID_TIMER_HANDLE;
    cb_callback_counter = 0u;
    cb_elapsed_time = 0.0f;

    const char* SCRIPTINSTANCE = "TestScriptInstance";

    dmScript::RegisterUserType(L, SCRIPTINSTANCE, ScriptInstance_methods, ScriptInstance_meta);

    CreateScriptInstance(L, SCRIPTINSTANCE);
    dmScript::SetInstance(L);

    ASSERT_TRUE(dmScript::IsInstanceValid(L));
    dmScript::InitializeInstance(script_world);

    ASSERT_TRUE(RunString(L, trigger_script));
    ASSERT_EQ(top, lua_gettop(L));
    ASSERT_NE(dmScript::INVALID_TIMER_HANDLE, cb_callback_handle);
    ASSERT_EQ(1u, cb_callback_counter);
    ASSERT_EQ(0.0f, cb_elapsed_time);

    dmScript::UpdateScriptWorld(script_world, 10.0f);
    ASSERT_EQ(1u, cb_callback_counter);
    ASSERT_EQ(0.0f, cb_elapsed_time);

    FinalizeInstance(script_world);

    dmScript::GetInstance(L);
    DeleteScriptInstance(L);

    lua_pushnil(L);
    dmScript::SetInstance(L);

    dmScript::DeleteScriptWorld(script_world);
    ASSERT_EQ(ref_count, dmScript::GetLuaRefCount());
}

// Cancelling a Lua timer from normal Lua code, outside both UpdateTimers and any
// timer callback, should free the timer immediately, make get_info() return nil,
// make a second cancel return false, and prevent later updates from invoking it.
TEST_F(ScriptTimerTest, TestLuaCancelOutsideUpdate)
{
    int top = lua_gettop(L);
    LuaInit(L);
    int ref_count = dmScript::GetLuaRefCount();

    dmScript::HScriptWorld script_world = dmScript::NewScriptWorld(m_Context);

    const char cancel_script[] =
    "handle = timer.delay(1, false, function(self, timer_handle, elapsed_time)\n"
    "    test.callback_counter(timer_handle, elapsed_time)\n"
    "end)\n"
    "assert(handle ~= timer.INVALID_TIMER_HANDLE)\n"
    "assert(timer.get_info(handle) ~= nil)\n"
    "assert(timer.cancel(handle))\n"
    "assert(timer.get_info(handle) == nil)\n"
    "assert(not timer.cancel(handle))\n"
    "handle = nil\n"
    "collectgarbage(\"collect\")\n";

    cb_callback_handle = dmScript::INVALID_TIMER_HANDLE;
    cb_callback_counter = 0u;
    cb_elapsed_time = 0.0f;

    const char* SCRIPTINSTANCE = "TestScriptInstance";

    dmScript::RegisterUserType(L, SCRIPTINSTANCE, ScriptInstance_methods, ScriptInstance_meta);

    CreateScriptInstance(L, SCRIPTINSTANCE);
    dmScript::SetInstance(L);

    ASSERT_TRUE(dmScript::IsInstanceValid(L));
    dmScript::InitializeInstance(script_world);

    ASSERT_TRUE(RunString(L, cancel_script));
    ASSERT_EQ(top, lua_gettop(L));
    ASSERT_EQ(dmScript::INVALID_TIMER_HANDLE, cb_callback_handle);
    ASSERT_EQ(0u, cb_callback_counter);
    ASSERT_EQ(0.0f, cb_elapsed_time);

    dmScript::UpdateScriptWorld(script_world, 2.0f);
    ASSERT_EQ(0u, cb_callback_counter);
    ASSERT_EQ(0.0f, cb_elapsed_time);

    FinalizeInstance(script_world);

    dmScript::GetInstance(L);
    DeleteScriptInstance(L);

    lua_pushnil(L);
    dmScript::SetInstance(L);

    dmScript::DeleteScriptWorld(script_world);
    ASSERT_EQ(ref_count, dmScript::GetLuaRefCount());
}

// Finalizing a script instance removes all live Lua timers through KillTimers().
// KillTimers() must destroy the timer-owned Lua callbacks without delivering
// cancelled callbacks, and later script-world updates must not invoke them.
TEST_F(ScriptTimerTest, TestLuaFinalizeKillsLiveTimers)
{
    int top = lua_gettop(L);
    LuaInit(L);
    int ref_count = dmScript::GetLuaRefCount();

    dmScript::HScriptWorld script_world = dmScript::NewScriptWorld(m_Context);

    const char pre_script[] =
    "local function callback(self, timer_handle, elapsed_time)\n"
    "    test.callback_counter(timer_handle, elapsed_time)\n"
    "end\n"
    "handle_1 = timer.delay(0, true, callback)\n"
    "handle_2 = timer.delay(1, false, callback)\n"
    "handle_3 = timer.delay(2, true, callback)\n"
    "assert(handle_1 ~= timer.INVALID_TIMER_HANDLE)\n"
    "assert(handle_2 ~= timer.INVALID_TIMER_HANDLE)\n"
    "assert(handle_3 ~= timer.INVALID_TIMER_HANDLE)\n"
    "assert(timer.get_info(handle_1) ~= nil)\n"
    "assert(timer.get_info(handle_2) ~= nil)\n"
    "assert(timer.get_info(handle_3) ~= nil)\n";

    cb_callback_handle = dmScript::INVALID_TIMER_HANDLE;
    cb_callback_counter = 0u;
    cb_elapsed_time = 0.0f;

    const char* SCRIPTINSTANCE = "TestScriptInstance";

    dmScript::RegisterUserType(L, SCRIPTINSTANCE, ScriptInstance_methods, ScriptInstance_meta);

    CreateScriptInstance(L, SCRIPTINSTANCE);
    dmScript::SetInstance(L);

    ASSERT_TRUE(dmScript::IsInstanceValid(L));
    dmScript::InitializeInstance(script_world);

    ASSERT_TRUE(RunString(L, pre_script));
    ASSERT_EQ(top, lua_gettop(L));
    ASSERT_EQ(dmScript::INVALID_TIMER_HANDLE, cb_callback_handle);
    ASSERT_EQ(0u, cb_callback_counter);
    ASSERT_EQ(0.0f, cb_elapsed_time);

    FinalizeInstance(script_world);

    dmScript::UpdateScriptWorld(script_world, 10.0f);
    ASSERT_EQ(dmScript::INVALID_TIMER_HANDLE, cb_callback_handle);
    ASSERT_EQ(0u, cb_callback_counter);
    ASSERT_EQ(0.0f, cb_elapsed_time);

    dmScript::GetInstance(L);
    DeleteScriptInstance(L);

    lua_pushnil(L);
    dmScript::SetInstance(L);

    dmScript::DeleteScriptWorld(script_world);
    ASSERT_EQ(ref_count, dmScript::GetLuaRefCount());
}

TEST_F(ScriptTimerTest, TestLuaStress)
{
    int top = lua_gettop(L);
    LuaInit(L);

    dmScript::HScriptWorld script_world = dmScript::NewScriptWorld(m_Context);

    // from https://github.com/defold/defold/issues/9491#issuecomment-2385551265
    const char pre_script[] =
    "local function boo()\n"
    "    local t = timer.delay(0, false,\n"
    "                         function(self, handle, elapsed_time)\n"
    "                             test.callback_counter(handle, elapsed_time)\n"
    "                             local i = 0\n"
    "                             while i < 8 do\n"
    "                                 boo()\n"
    "                                 i = i + 1\n"
    "                             end\n"
    "                         end)\n"
    "    if t == timer.INVALID_TIMER_HANDLE then\n"
    "        return\n"
    "    end\n"
    "end\n"
    "boo()\n";

    const char post_script[] = "";

    cb_callback_counter = 0u;
    cb_elapsed_time = 0.0f;

    const char* SCRIPTINSTANCE = "TestScriptInstance";

    dmScript::RegisterUserType(L, SCRIPTINSTANCE, ScriptInstance_methods, ScriptInstance_meta);

    CreateScriptInstance(L, SCRIPTINSTANCE);
    dmScript::SetInstance(L);

    ASSERT_TRUE(dmScript::IsInstanceValid(L));
    dmScript::InitializeInstance(script_world);

    ASSERT_TRUE(RunString(L, pre_script));
    ASSERT_EQ(top, lua_gettop(L));

    dmScript::UpdateScriptWorld(script_world, 1.0f);
    ASSERT_EQ(1u, cb_callback_counter);
    ASSERT_EQ(1.0f, cb_elapsed_time);

    dmScript::UpdateScriptWorld(script_world, 1.0f);
    ASSERT_EQ(9u, cb_callback_counter);
    ASSERT_EQ(9.0f, cb_elapsed_time);

    dmScript::UpdateScriptWorld(script_world, 1.0f);
    ASSERT_EQ(73u, cb_callback_counter);
    ASSERT_EQ(73.0f, cb_elapsed_time);

    dmScript::UpdateScriptWorld(script_world, 1.0f);
    ASSERT_EQ(585u, cb_callback_counter);
    ASSERT_EQ(585.0f, cb_elapsed_time);

    ASSERT_TRUE(RunString(L, post_script));
    ASSERT_EQ(top, lua_gettop(L));

    FinalizeInstance(script_world);

    dmScript::GetInstance(L);
    DeleteScriptInstance(L);

    lua_pushnil(L);
    dmScript::SetInstance(L);

    dmScript::DeleteScriptWorld(script_world);
}

extern "C" void dmExportedSymbols();

int main(int argc, char **argv)
{
    dmExportedSymbols();
    TestMainPlatformInit();
    jc_test_init(&argc, argv);
    return jc_test_run_all();
}
