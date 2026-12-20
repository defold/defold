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

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <dlib/hash.h>
#include <dlib/math.h>
#include <dlib/sys.h>

#include "../win32/window_geometry.h"

struct TestMonitor
{
    dmPlatform::WindowPlacement::Monitor m_State;
    const char*                          m_Name;
    bool                                 m_HasContentScale;
    bool                                 m_HasWorkArea;
};

struct dmWindow
{
    dmPlatform::WindowPlacement::Data* m_Placement;
    dmPlatform::WindowPlacement::Rect  m_Rect;
    TestMonitor*                       m_Monitor;
};

static TestMonitor  g_Monitors[2];
static int          g_MonitorCount;
static int          g_Enumerations;
static bool         g_HasWindowContentScale;

// Model the Win32 geometry contract: the monitor follows the largest
// overlap, and either a move or a resize can synchronously trigger automatic
// DPI scaling. The outer origin stays fixed while frame insets change with DPI,
// shifting the client origin. No display server or event timing is involved.
static TestMonitor* MonitorForRect(const dmPlatform::WindowPlacement::Rect& rect, TestMonitor* fallback)
{
    int64_t largest_overlap = 0;
    TestMonitor* monitor = fallback;
    for (int i = 0; i < g_MonitorCount; ++i)
    {
        const dmPlatform::WindowPlacement::Rect& work = g_Monitors[i].m_State.m_WorkArea;
        int64_t width = dmMath::Max(0, dmMath::Min(rect.m_X + rect.m_Width, work.m_X + work.m_Width) - dmMath::Max(rect.m_X, work.m_X));
        int64_t height = dmMath::Max(0, dmMath::Min(rect.m_Y + rect.m_Height, work.m_Y + work.m_Height) - dmMath::Max(rect.m_Y, work.m_Y));
        if (width * height > largest_overlap)
        {
            largest_overlap = width * height;
            monitor = &g_Monitors[i];
        }
    }
    return monitor;
}

static void SetGeometry(dmWindow* window, dmPlatform::WindowPlacement::Rect rect)
{
    TestMonitor* monitor = MonitorForRect(rect, window->m_Monitor);
    rect.m_Width = (int32_t) roundf(rect.m_Width * monitor->m_State.m_ScaleX / window->m_Monitor->m_State.m_ScaleX);
    rect.m_Height = (int32_t) roundf(rect.m_Height * monitor->m_State.m_ScaleY / window->m_Monitor->m_State.m_ScaleY);
    rect.m_X += (int) (8 * monitor->m_State.m_ScaleX) - (int) (8 * window->m_Monitor->m_State.m_ScaleX);
    rect.m_Y += (int) (30 * monitor->m_State.m_ScaleY) - (int) (30 * window->m_Monitor->m_State.m_ScaleY);
    window->m_Rect = rect;
    window->m_Monitor = monitor;
}

namespace dmPlatform
{
    WindowPlacement::Data*& GetPlacementStorage(HWindow window)
    {
        return window->m_Placement;
    }

    bool NormalPlacementWindow(HWindow)
    {
        return true;
    }

    WindowPlacement::Rect Win32ClientRect(HWindow window)
    {
        return window->m_Rect;
    }

    static WindowPlacement::Monitor ReadMonitor(const TestMonitor& native)
    {
        WindowPlacement::Monitor display = native.m_State;
        if (!native.m_HasContentScale)
        {
            display.m_ScaleX = display.m_ScaleY = 0;
        }

        if (!native.m_HasWorkArea)
        {
            display.m_WorkArea.m_Width = display.m_WorkArea.m_Height = 0;
        }

        return display;
    }

    bool Win32GetMonitor(const WindowPlacement::Rect& rect, WindowPlacement::Monitor* out)
    {
        if (!g_MonitorCount)
        {
            return false;
        }

        *out = ReadMonitor(*MonitorForRect(rect, &g_Monitors[0]));
        return true;
    }

    void Win32GetDisplays(dmArray<WindowPlacement::Monitor>& displays)
    {
        ++g_Enumerations;
        displays.SetCapacity(g_MonitorCount);
        for (int i = 0; i < g_MonitorCount; ++i)
        {
            displays.Push(ReadMonitor(g_Monitors[i]));
        }
    }

    float Win32WindowScale(HWindow window)
    {
        return g_HasWindowContentScale && window->m_Monitor->m_HasContentScale ? window->m_Monitor->m_State.m_ScaleX : 0;
    }

    bool Win32MoveClient(HWindow window, int x, int y)
    {
        WindowPlacement::Rect rect = window->m_Rect;
        rect.m_X = x;
        rect.m_Y = y;
        SetGeometry(window, rect);
        return true;
    }

    void ApplyPlacementSize(HWindow window, int width, int height)
    {
        WindowPlacement::Rect rect = window->m_Rect;
        rect.m_Width = width;
        rect.m_Height = height;
        SetGeometry(window, rect);
    }

    Win32Frame Win32FrameInsets(HWindow window)
    {
        float scale = window->m_Monitor->m_State.m_ScaleX;
        Win32Frame frame = { (int)(8 * scale), (int)(30 * scale), (int)(8 * scale), (int)(8 * scale) };
        return frame;
    }

}

static void SetStateEnvironment(const char* value)
{
#if defined(_WIN32)
    _putenv_s("DM_WINDOW_STATE", value ? value : "");
#else
    if (value)
    {
        setenv("DM_WINDOW_STATE", value, 1);
    }
    else
    {
        unsetenv("DM_WINDOW_STATE");
    }
#endif
}

class WindowPlacementDpiTest : public jc_test_base_class
{
    protected:
    char*                              m_PreviousEnvironment;
    const char*                        m_Path;
    WindowCreateParams                 m_Params;
    dmPlatform::WindowPlacement::State m_Saved;
    dmWindow                           m_Window;

    void SetUp()
    {
        const char* value = dmSys::GetEnv("DM_WINDOW_STATE");
        m_PreviousEnvironment = value ? strdup(value) : 0;
        SetStateEnvironment("test-window-placement-dpi/player-0");
        dmSys::Mkdir("test-window-placement-dpi", 0755);
        m_Path = "test-window-placement-dpi/player-0-win32.ini";
        remove(m_Path);
        remove("test-window-placement-dpi/reset-size");

        memset(g_Monitors, 0, sizeof(g_Monitors));
        g_MonitorCount = 2;
        g_HasWindowContentScale = true;
        for (uint32_t i = 0; i < 2; ++i)
        {
            g_Monitors[i].m_HasContentScale = true;
            g_Monitors[i].m_HasWorkArea = true;
            g_Monitors[i].m_Name = i == 0 ? "Primary" : "Secondary";
            dmPlatform::WindowPlacement::Monitor& monitor = g_Monitors[i].m_State;
            monitor.m_NameHash = dmHashString64(g_Monitors[i].m_Name);
            monitor.m_WorkArea.m_X = i == 0 ? 0 : -3840;
            monitor.m_WorkArea.m_Width = 3840;
            monitor.m_WorkArea.m_Height = 2120;
            monitor.m_ScaleX = monitor.m_ScaleY = i == 0 ? 2.0f : 1.5f;
        }
        memset(&m_Params, 0, sizeof(m_Params));
        m_Params.m_StorePlacement = true;
        m_Params.m_Width = 960;
        m_Params.m_Height = 640;
        memset(&m_Saved, 0, sizeof(m_Saved));
        dmPlatform::WindowPlacement::Rect rect = { -700, 100, 600, 400 };
        m_Saved.m_Rect = rect;
        m_Saved.m_Monitor = g_Monitors[1].m_State;
        m_Saved.m_ConfigWidth = m_Params.m_Width;
        m_Saved.m_ConfigHeight = m_Params.m_Height;
        m_Saved.m_HasPosition = true;
        memset(&m_Window, 0, sizeof(m_Window));
    }

    void Restore()
    {
        dmPlatform::DeleteWindowPlacement(&m_Window);
        // Each launch starts at the project size on the primary monitor.
        dmPlatform::WindowPlacement::Rect rect = { 100, 100, (int32_t) (m_Params.m_Width * g_Monitors[0].m_State.m_ScaleX),
                                                   (int32_t) (m_Params.m_Height * g_Monitors[0].m_State.m_ScaleY) };
        m_Window.m_Rect = rect;
        m_Window.m_Monitor = &g_Monitors[0];
        dmPlatform::InitWindowPlacement(&m_Window, m_Params);
        ASSERT_TRUE(dmPlatform::RestoreWindowPlacement(&m_Window));
        dmPlatform::WindowPlacementShown(&m_Window);
        dmPlatform::UpdateWindowPlacement(&m_Window, true);
    }

    void CheckRestarts(int x, int y, int width, int height)
    {
        ASSERT_TRUE(dmPlatform::WindowPlacement::Save(m_Path, m_Saved));
        for (uint32_t i = 0; i < 5; ++i)
        {
            Restore();
            ASSERT_EQ(width, m_Window.m_Rect.m_Width);
            ASSERT_EQ(height, m_Window.m_Rect.m_Height);
            ASSERT_EQ(x, m_Window.m_Rect.m_X);
            ASSERT_EQ(y, m_Window.m_Rect.m_Y);
            dmPlatform::WindowPlacement::State saved;
            ASSERT_EQ(dmPlatform::WindowPlacement::LOAD_OK, dmPlatform::WindowPlacement::Load(m_Path, &saved));
            ASSERT_EQ(width, saved.m_Rect.m_Width);
            ASSERT_EQ(height, saved.m_Rect.m_Height);
            ASSERT_EQ(x, saved.m_Rect.m_X);
            ASSERT_EQ(y, saved.m_Rect.m_Y);
        }
    }

    void TearDown()
    {
        dmPlatform::DeleteWindowPlacement(&m_Window);
        remove(m_Path);
        remove("test-window-placement-dpi/reset-size");
        dmSys::Rmdir("test-window-placement-dpi");
        SetStateEnvironment(m_PreviousEnvironment);
        free(m_PreviousEnvironment);
    }
};

// Only restoring a saved display needs a full enumeration. Capture and clamping use the client rectangle.
TEST_F(WindowPlacementDpiTest, EnumerateDisplaysOnlyForRestore)
{
    ASSERT_TRUE(dmPlatform::WindowPlacement::Save(m_Path, m_Saved));
    g_Enumerations = 0;
    Restore();
    ASSERT_EQ(1, g_Enumerations);
    m_Window.m_Rect.m_X = -400;
    dmPlatform::WindowPlacement::State state = {};
    ASSERT_TRUE(dmPlatform::ReadPlacementGeometry(&m_Window, &state, false));
    EXPECT_EQ(g_Monitors[1].m_State.m_NameHash, state.m_Monitor.m_NameHash);
    dmPlatform::ClampWindowPlacement(&m_Window);
    EXPECT_EQ(1, g_Enumerations);
}

// Verifies the native backend can reopen a version-one state file written by the GLFW player.
TEST_F(WindowPlacementDpiTest, LegacyWin32State)
{
    FILE* file = fopen(m_Path, "wb");
    ASSERT_NE((FILE*)0, file);
    fputs("[window]\nversion = 1\nwidth = 600\nheight = 400\nconfig_width = 960\nconfig_height = 640\n"
          "reset_token = \nhas_position = 1\nx = 3140\ny = 100\n"
          "[monitor]\nname_hash = e1c240af47dffd79\nx = -3840\ny = 0\nwidth = 3840\nheight = 2120\n"
          "scale_x = 1.500000\nscale_y = 1.500000\n", file);
    ASSERT_EQ(0, fclose(file));
    Restore();
    ASSERT_EQ(-700, m_Window.m_Rect.m_X);
    ASSERT_EQ(100, m_Window.m_Rect.m_Y);
    ASSERT_EQ(600, m_Window.m_Rect.m_Width);
    ASSERT_EQ(400, m_Window.m_Rect.m_Height);
}

// A helper window must keep its requested frame and preserve the player's saved placement under the same prefix.
TEST_F(WindowPlacementDpiTest, OptOutPreservesPlayerPlacement)
{
    ASSERT_TRUE(dmPlatform::WindowPlacement::Save(m_Path, m_Saved));
    uint8_t before[1024], after[1024];
    uint32_t before_size, after_size;
    ASSERT_EQ(dmSys::RESULT_OK, dmSys::LoadResource(m_Path, before, sizeof(before), &before_size));

    m_Params.m_StorePlacement = false;
    const dmPlatform::WindowPlacement::Rect requested = { 100, 100, 960, 640 };
    m_Window.m_Rect = requested;
    m_Window.m_Monitor = &g_Monitors[0];
    dmPlatform::InitWindowPlacement(&m_Window, m_Params);
    EXPECT_FALSE(dmPlatform::RestoreWindowPlacement(&m_Window));
    EXPECT_EQ(requested.m_X, m_Window.m_Rect.m_X);
    EXPECT_EQ(requested.m_Y, m_Window.m_Rect.m_Y);
    EXPECT_EQ(requested.m_Width, m_Window.m_Rect.m_Width);
    EXPECT_EQ(requested.m_Height, m_Window.m_Rect.m_Height);
    dmPlatform::WindowPlacementShown(&m_Window);
    dmPlatform::Win32MoveClient(&m_Window, 170, 190);
    dmPlatform::ApplyPlacementSize(&m_Window, 333, 222);
    dmPlatform::WindowPlacementChanged(&m_Window);
    dmPlatform::UpdateWindowPlacement(&m_Window, true);
    dmPlatform::DeleteWindowPlacement(&m_Window);
    ASSERT_EQ(dmSys::RESULT_OK, dmSys::LoadResource(m_Path, after, sizeof(after), &after_size));
    ASSERT_EQ(before_size, after_size);
    ASSERT_ARRAY_EQ_LEN(before, after, before_size);

    m_Params.m_StorePlacement = true;
    Restore();
    EXPECT_EQ(&g_Monitors[1], m_Window.m_Monitor);
    EXPECT_EQ(m_Saved.m_Rect.m_X, m_Window.m_Rect.m_X);
    EXPECT_EQ(m_Saved.m_Rect.m_Y, m_Window.m_Rect.m_Y);
    EXPECT_EQ(m_Saved.m_Rect.m_Width, m_Window.m_Rect.m_Width);
    EXPECT_EQ(m_Saved.m_Rect.m_Height, m_Window.m_Rect.m_Height);
}

// Verifies a resize-triggered DPI transition cannot shrink saved dimensions on every launch.
TEST_F(WindowPlacementDpiTest, SmallerWindowOnSecondaryMonitor)
{
    CheckRestarts(-700, 100, 600, 400);
}

// Verifies clamping onto a monitor after its work area shrinks cannot rescale the restored size.
TEST_F(WindowPlacementDpiTest, DpiChangeDuringClamping)
{
    m_Saved.m_Monitor.m_WorkArea.m_Width = 7680;
    m_Saved.m_Rect.m_X = 1160;
    CheckRestarts(-612, 100, 600, 400);
}

// Verifies a real change in the saved monitor's DPI is applied once across repeated launches.
TEST_F(WindowPlacementDpiTest, ChangedMonitorDpi)
{
    m_Saved.m_Monitor.m_ScaleX = m_Saved.m_Monitor.m_ScaleY = 1.25f;
    CheckRestarts(-732, 120, 720, 480);
}

// Verifies larger saved windows retain their dimensions when moving to the secondary monitor.
TEST_F(WindowPlacementDpiTest, LargerWindowOnSecondaryMonitor)
{
    m_Saved.m_Rect.m_X = -2600;
    m_Saved.m_Rect.m_Width = 2400;
    m_Saved.m_Rect.m_Height = 1600;
    CheckRestarts(-2600, 100, 2400, 1600);
}

// Verifies restoring between monitors with equal DPI does not alter the saved size.
TEST_F(WindowPlacementDpiTest, EqualMonitorDpi)
{
    g_Monitors[1].m_State.m_ScaleX = g_Monitors[1].m_State.m_ScaleY = 2.0f;
    m_Saved.m_Monitor = g_Monitors[1].m_State;
    CheckRestarts(-700, 100, 600, 400);
}

// Verifies restoring onto a higher-DPI secondary monitor cannot grow the saved size on each launch.
TEST_F(WindowPlacementDpiTest, HigherDpiSecondaryMonitor)
{
    g_Monitors[0].m_State.m_ScaleX = g_Monitors[0].m_State.m_ScaleY = 1.5f;
    g_Monitors[1].m_State.m_ScaleX = g_Monitors[1].m_State.m_ScaleY = 2.0f;
    m_Saved.m_Monitor = g_Monitors[1].m_State;
    CheckRestarts(-700, 100, 600, 400);
}

// Verifies a larger window frame at 225% DPI cannot move the saved position on each launch.
TEST_F(WindowPlacementDpiTest, HighDpiSecondaryMonitorPosition)
{
    g_Monitors[0].m_State.m_ScaleX = g_Monitors[0].m_State.m_ScaleY = 1.0f;
    g_Monitors[1].m_State.m_ScaleX = g_Monitors[1].m_State.m_ScaleY = 2.25f;
    m_Saved.m_Monitor = g_Monitors[1].m_State;
    m_Saved.m_Rect.m_X = -2600;
    m_Saved.m_Rect.m_Y = 300;
    CheckRestarts(-2600, 300, 600, 400);
}

// Verifies position correction uses the target DPI's frame insets when clamping to the work area.
TEST_F(WindowPlacementDpiTest, HighDpiPositionClampedToWorkArea)
{
    g_Monitors[0].m_State.m_ScaleX = g_Monitors[0].m_State.m_ScaleY = 1.0f;
    g_Monitors[1].m_State.m_ScaleX = g_Monitors[1].m_State.m_ScaleY = 2.25f;
    m_Saved.m_Monitor = g_Monitors[1].m_State;
    m_Saved.m_Rect.m_X = -3832;
    m_Saved.m_Rect.m_Y = 30;
    CheckRestarts(-3822, 67, 600, 400);
}

// Verifies resetting the saved size still corrects position drift when the window frame changes DPI.
TEST_F(WindowPlacementDpiTest, HighDpiPositionAfterSizeReset)
{
    g_Monitors[0].m_State.m_ScaleX = g_Monitors[0].m_State.m_ScaleY = 1.0f;
    g_Monitors[1].m_State.m_ScaleX = g_Monitors[1].m_State.m_ScaleY = 2.25f;
    m_Saved.m_Monitor = g_Monitors[1].m_State;
    m_Saved.m_Rect.m_X = -2600;
    m_Saved.m_Rect.m_Y = 300;
    FILE* file = fopen("test-window-placement-dpi/reset-size", "wb");
    ASSERT_NE((FILE*) 0, file);
    fputs("deadbeef-1234", file);
    fclose(file);
    CheckRestarts(-2600, 300, 2160, 1440);
}

// The first clamp can enlarge a reset window at the DPI boundary. Its frame must fit on every launch.
TEST_F(WindowPlacementDpiTest, ResetNearDpiBoundary)
{
    g_Monitors[0].m_State.m_ScaleX = g_Monitors[0].m_State.m_ScaleY = 1.0f;
    m_Saved.m_Rect.m_X = -400;
    m_Saved.m_Rect.m_Width = 300;
    m_Saved.m_Rect.m_Height = 200;
    FILE* file = fopen("test-window-placement-dpi/reset-size", "wb");
    ASSERT_NE((FILE*)0, file);
    fputs("deadbeef-1234", file);
    fclose(file);
    CheckRestarts(-1452, 100, 1440, 960);
}

// Verifies the primary-monitor restore path retains the saved size.
TEST_F(WindowPlacementDpiTest, PrimaryMonitor)
{
    m_Saved.m_Rect.m_X = 100;
    m_Saved.m_Monitor = g_Monitors[0].m_State;
    CheckRestarts(100, 100, 600, 400);
}

// Verifies an unavailable saved monitor restores onto the primary monitor at its DPI.
TEST_F(WindowPlacementDpiTest, DisconnectedMonitor)
{
    g_MonitorCount = 1;
    CheckRestarts(3024, 133, 800, 533);
}

// Verifies falling back from the reporter's 225% screen to the 100% primary scales the saved geometry once.
TEST_F(WindowPlacementDpiTest, DisconnectedHighDpiMonitor)
{
    g_Monitors[0].m_State.m_ScaleX = g_Monitors[0].m_State.m_ScaleY = 1.0f;
    g_Monitors[1].m_State.m_ScaleX = g_Monitors[1].m_State.m_ScaleY = 2.25f;
    m_Saved.m_Monitor = g_Monitors[1].m_State;
    m_Saved.m_Rect.m_X = -2600;
    m_Saved.m_Rect.m_Y = 300;
    g_MonitorCount = 1;
    CheckRestarts(551, 133, 267, 178);
}

// Verifies a monitor still enumerated during activation is skipped if its DPI query fails.
TEST_F(WindowPlacementDpiTest, MonitorDpiUnavailable)
{
    g_Monitors[1].m_HasContentScale = false;
    CheckRestarts(3024, 133, 800, 533);
}

// Verifies a monitor without a usable work area cannot strand the restored window off-screen.
TEST_F(WindowPlacementDpiTest, MonitorWorkAreaUnavailable)
{
    g_Monitors[1].m_HasWorkArea = false;
    CheckRestarts(3024, 133, 800, 533);
}

// Verifies failed DPI queries preserve the last good state and capture resumes when DPI is available.
TEST_F(WindowPlacementDpiTest, WindowDpiUnavailableDuringCapture)
{
    ASSERT_TRUE(dmPlatform::WindowPlacement::Save(m_Path, m_Saved));
    Restore();
    m_Window.m_Rect.m_Width = 720;
    g_HasWindowContentScale = false;
    dmPlatform::UpdateWindowPlacement(&m_Window, true);
    dmPlatform::WindowPlacement::State saved;
    ASSERT_EQ(dmPlatform::WindowPlacement::LOAD_OK, dmPlatform::WindowPlacement::Load(m_Path, &saved));
    ASSERT_EQ(600, saved.m_Rect.m_Width);
    ASSERT_EQ(1.5f, saved.m_Monitor.m_ScaleX);
    g_HasWindowContentScale = true;
    dmPlatform::UpdateWindowPlacement(&m_Window, true);
    ASSERT_EQ(dmPlatform::WindowPlacement::LOAD_OK, dmPlatform::WindowPlacement::Load(m_Path, &saved));
    ASSERT_EQ(720, saved.m_Rect.m_Width);
}

// Verifies a transient failure on every monitor does not replace saved geometry with invalid values.
TEST_F(WindowPlacementDpiTest, NoMonitorDpiAvailable)
{
    ASSERT_TRUE(dmPlatform::WindowPlacement::Save(m_Path, m_Saved));
    dmPlatform::WindowPlacement::Rect rect = { 100, 100, 1920, 1280 };
    m_Window.m_Rect = rect;
    m_Window.m_Monitor = &g_Monitors[0];
    g_Monitors[0].m_HasContentScale = g_Monitors[1].m_HasContentScale = false;
    dmPlatform::InitWindowPlacement(&m_Window, m_Params);
    ASSERT_FALSE(dmPlatform::RestoreWindowPlacement(&m_Window));
    dmPlatform::WindowPlacementShown(&m_Window);
    dmPlatform::UpdateWindowPlacement(&m_Window, true);
    dmPlatform::WindowPlacement::State saved;
    ASSERT_EQ(dmPlatform::WindowPlacement::LOAD_OK, dmPlatform::WindowPlacement::Load(m_Path, &saved));
    ASSERT_EQ(m_Saved.m_Rect.m_Width, saved.m_Rect.m_Width);
    ASSERT_EQ(m_Saved.m_Rect.m_X, saved.m_Rect.m_X);
    ASSERT_EQ(m_Saved.m_Monitor.m_ScaleX, saved.m_Monitor.m_ScaleX);
}

// Verifies disconnecting the current monitor moves a running player into the primary work area.
TEST_F(WindowPlacementDpiTest, DisconnectMonitorWhileRunning)
{
    ASSERT_TRUE(dmPlatform::WindowPlacement::Save(m_Path, m_Saved));
    Restore();
    g_MonitorCount = 1;
    dmPlatform::WindowPlacementMonitorsChanged();
    dmPlatform::UpdateWindowPlacement(&m_Window, true);
    ASSERT_EQ(&g_Monitors[0], m_Window.m_Monitor);
    const dmPlatform::WindowPlacement::Rect rect = m_Window.m_Rect;
    ASSERT_EQ(800, rect.m_Width);
    ASSERT_EQ(533, rect.m_Height);
    ASSERT_GE(rect.m_X, 16);
    ASSERT_GE(rect.m_Y, 60);
    ASSERT_LE(rect.m_X + rect.m_Width + 16, 3840);
    ASSERT_LE(rect.m_Y + rect.m_Height + 16, 2120);
    Restore();
    ASSERT_EQ(rect.m_X, m_Window.m_Rect.m_X);
    ASSERT_EQ(rect.m_Y, m_Window.m_Rect.m_Y);
    ASSERT_EQ(rect.m_Width, m_Window.m_Rect.m_Width);
    ASSERT_EQ(rect.m_Height, m_Window.m_Rect.m_Height);
}

// Verifies missing display data during disconnection is retried without discarding the saved state.
TEST_F(WindowPlacementDpiTest, DisconnectWithUnavailableWorkArea)
{
    ASSERT_TRUE(dmPlatform::WindowPlacement::Save(m_Path, m_Saved));
    Restore();
    g_MonitorCount = 1;
    g_Monitors[0].m_HasWorkArea = false;
    dmPlatform::WindowPlacementMonitorsChanged();
    dmPlatform::UpdateWindowPlacement(&m_Window, true);
    dmPlatform::WindowPlacement::State saved;
    ASSERT_EQ(dmPlatform::WindowPlacement::LOAD_OK, dmPlatform::WindowPlacement::Load(m_Path, &saved));
    ASSERT_EQ(m_Saved.m_Rect.m_X, saved.m_Rect.m_X);
    g_Monitors[0].m_HasWorkArea = true;
    dmPlatform::UpdateWindowPlacement(&m_Window, true);
    ASSERT_EQ(&g_Monitors[0], m_Window.m_Monitor);
    ASSERT_EQ(dmPlatform::WindowPlacement::LOAD_OK, dmPlatform::WindowPlacement::Load(m_Path, &saved));
    ASSERT_EQ(g_Monitors[0].m_State.m_NameHash, saved.m_Monitor.m_NameHash);
}

// Verifies a temporary empty monitor list preserves geometry until a display reconnects.
TEST_F(WindowPlacementDpiTest, DisconnectAllMonitors)
{
    ASSERT_TRUE(dmPlatform::WindowPlacement::Save(m_Path, m_Saved));
    Restore();
    g_MonitorCount = 0;
    dmPlatform::WindowPlacementMonitorsChanged();
    dmPlatform::UpdateWindowPlacement(&m_Window, true);
    dmPlatform::WindowPlacement::State saved;
    ASSERT_EQ(dmPlatform::WindowPlacement::LOAD_OK, dmPlatform::WindowPlacement::Load(m_Path, &saved));
    ASSERT_EQ(m_Saved.m_Rect.m_X, saved.m_Rect.m_X);
    ASSERT_EQ(m_Saved.m_Rect.m_Width, saved.m_Rect.m_Width);
    g_MonitorCount = 1;
    dmPlatform::WindowPlacementMonitorsChanged();
    dmPlatform::UpdateWindowPlacement(&m_Window, true);
    ASSERT_EQ(&g_Monitors[0], m_Window.m_Monitor);
    ASSERT_EQ(dmPlatform::WindowPlacement::LOAD_OK, dmPlatform::WindowPlacement::Load(m_Path, &saved));
    ASSERT_EQ(g_Monitors[0].m_State.m_NameHash, saved.m_Monitor.m_NameHash);
}

// Verifies a reset still restores the project dimensions at the target DPI, ignoring the saved size.
TEST_F(WindowPlacementDpiTest, ResetSize)
{
    FILE* file = fopen("test-window-placement-dpi/reset-size", "wb");
    ASSERT_NE((FILE*) 0, file);
    fputs("deadbeef-1234", file);
    fclose(file);
    CheckRestarts(-1932, 100, 1440, 960);
}

int main(int argc, char** argv)
{
    jc_test_init(&argc, argv);
    return jc_test_run_all();
}
