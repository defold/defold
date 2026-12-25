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
#include "test_window_placement_fixture.h"

#if defined(_WIN32) || defined(__MACH__)
struct FocusRecorder
{
    dmArray<int>* m_Events;
    int           m_Id;
};

static void RecordFocus(void* data, uint32_t focused)
{
    FocusRecorder* recorder = (FocusRecorder*)data;
    if (recorder->m_Events->Full())
    {
        recorder->m_Events->OffsetCapacity(8);
    }

    recorder->m_Events->Push(focused ? recorder->m_Id : -recorder->m_Id);
}

struct WindowFocus : public jc_test_base_class
{
    dmArray<int>  m_Events;
    FocusRecorder m_Recorders[3];
    HWindow       m_First, m_Second;

    void SetUp()
    {
        for (int i = 0; i < 3; ++i)
        {
            m_Recorders[i].m_Events = &m_Events;
            m_Recorders[i].m_Id = i + 1;
        }

        m_First = WindowNew();
        m_Second = WindowNew();
    }

    void TearDown()
    {
        WindowDelete(m_Second);
        WindowDelete(m_First);
    }

    void Open(HWindow window, FWindowFocusCallback callback, void* data)
    {
        WindowCreateParams params;
        WindowCreateParamsInitialize(&params);
        params.m_GraphicsApi = dmWindowTest::GraphicsApi();
        params.m_Hidden = true;
        params.m_FocusCallback = callback;
        params.m_FocusCallbackUserData = data;
        ASSERT_EQ(WINDOW_RESULT_OK, WindowOpen(window, &params));
    }

    static void ReopenSecondOnFocus(void* data, uint32_t focused)
    {
        WindowFocus* test = (WindowFocus*)data;
        RecordFocus(&test->m_Recorders[0], focused);
        if (focused)
        {
            WindowClose(test->m_Second);
            test->Open(test->m_Second, RecordFocus, &test->m_Recorders[2]);
            dmWindowTest::SendFocusEvent(test->m_Second, true);
            WindowPollEvents(test->m_Second);
            EXPECT_EQ(1u, test->m_Events.Size());
        }
    }

};

// Focus transfers must keep their native order when both windows are new and when just one has polled.
TEST_F(WindowFocus, StartupEventOrder)
{
    Open(m_First, RecordFocus, &m_Recorders[0]);
    Open(m_Second, RecordFocus, &m_Recorders[1]);
    dmWindowTest::SendFocusEvent(m_First, true);
    dmWindowTest::SendFocusEvent(m_First, false);
    dmWindowTest::SendFocusEvent(m_Second, true);
    dmWindowTest::SendFocusEvent(m_Second, false);
    dmWindowTest::SendFocusEvent(m_First, true);
    EXPECT_EQ(0u, m_Events.Size());
    WindowPollEvents(m_First);
    const int startup[] = { 1, -1, 2, -2, 1 };
    ASSERT_EQ(5u, m_Events.Size());
    EXPECT_ARRAY_EQ_LEN(startup, m_Events.Begin(), m_Events.Size());

    WindowClose(m_Second);
    Open(m_Second, RecordFocus, &m_Recorders[1]);
    m_Events.SetSize(0);
    dmWindowTest::SendFocusEvent(m_First, false);
    dmWindowTest::SendFocusEvent(m_Second, true);
    dmWindowTest::SendFocusEvent(m_Second, false);
    dmWindowTest::SendFocusEvent(m_First, true);
    EXPECT_EQ(1u, m_Events.Size());
    WindowPollEvents(m_First);
    const int reopened[] = { -1, 2, -2, 1 };
    ASSERT_EQ(4u, m_Events.Size());
    EXPECT_ARRAY_EQ_LEN(reopened, m_Events.Begin(), m_Events.Size());
}

// Reopening another handle inside a focus callback must discard its old events, even during a nested poll.
TEST_F(WindowFocus, ReopenDuringStartupCallback)
{
    Open(m_First, ReopenSecondOnFocus, this);
    Open(m_Second, RecordFocus, &m_Recorders[1]);
    dmWindowTest::SendFocusEvent(m_First, true);
    dmWindowTest::SendFocusEvent(m_Second, true);
    dmWindowTest::SendFocusEvent(m_Second, false);
    dmWindowTest::SendFocusEvent(m_First, false);
    WindowPollEvents(m_First);
    const int expected[] = { 1, -1, 3 };
    ASSERT_EQ(3u, m_Events.Size());
    EXPECT_ARRAY_EQ_LEN(expected, m_Events.Begin(), m_Events.Size());
}

#endif

// An initially visible window must save the resized client frame with either focus policy.
TEST_F(WindowPlacementTest, InitialShowSavesPlacement)
{
    m_Params.m_Hidden = false;
    for (int focus = 0; focus <= 1; ++focus)
    {
        m_Params.m_FocusOnShow = focus;
        ASSERT_EQ(WINDOW_RESULT_OK, WindowOpen(m_Window, &m_Params));
        int width = 410 + focus;
        int height = 315 + focus;
        dmPlatform::SetWindowSize(m_Window, width, height);
        WindowClose(m_Window);
        dmPlatform::WindowPlacement::State saved;
        ASSERT_EQ(dmPlatform::WindowPlacement::LOAD_OK, dmPlatform::WindowPlacement::Load(m_Path, &saved));
        EXPECT_EQ(width, saved.m_Rect.m_Width);
        EXPECT_EQ(height, saved.m_Rect.m_Height);
    }
}

// Desktop windows must reject the null graphics API and remain usable for a later Vulkan open.
TEST_F(WindowPlacementTest, RejectsNullGraphicsApi)
{
    ASSERT_EQ(WINDOW_RESULT_OK, dmPlatform::OpenWindow(m_Window, m_Params));
    dmPlatform::CloseWindow(m_Window);
    m_Params.m_GraphicsApi = WINDOW_GRAPHICS_API_NULL;
    ASSERT_EQ(WINDOW_RESULT_WINDOW_OPEN_ERROR, dmPlatform::OpenWindow(m_Window, m_Params));
    ASSERT_EQ(0u, dmPlatform::GetWindowStateParam(m_Window, WINDOW_STATE_OPENED));
    ASSERT_EQ(dmPlatform::NATIVE_WINDOW_TYPE_NONE, dmPlatform::GetNativeWindowId(m_Window).m_Type);
    dmPlatform::CloseWindow(m_Window);
    m_Params.m_GraphicsApi = WINDOW_GRAPHICS_API_VULKAN;
    ASSERT_EQ(WINDOW_RESULT_OK, dmPlatform::OpenWindow(m_Window, m_Params));
}

// A windowed drawable needs both dimensions. Failed opens must leave the handle usable for a retry.
TEST_F(WindowPlacementTest, RejectsZeroWindowedDimensions)
{
    m_Params.m_Width = 0;
    ASSERT_EQ(WINDOW_RESULT_WINDOW_OPEN_ERROR, dmPlatform::OpenWindow(m_Window, m_Params));
    ASSERT_EQ(0u, dmPlatform::GetWindowStateParam(m_Window, WINDOW_STATE_OPENED));
    dmPlatform::CloseWindow(m_Window);

    m_Params.m_Width = 400;
    m_Params.m_Height = 0;
    ASSERT_EQ(WINDOW_RESULT_WINDOW_OPEN_ERROR, dmPlatform::OpenWindow(m_Window, m_Params));
    ASSERT_EQ(0u, dmPlatform::GetWindowStateParam(m_Window, WINDOW_STATE_OPENED));
    dmPlatform::CloseWindow(m_Window);

    m_Params.m_Height = 300;
    ASSERT_EQ(WINDOW_RESULT_OK, dmPlatform::OpenWindow(m_Window, m_Params));
}

// Native IDs are stable while the window exists and unavailable before opening or after closing it.
TEST_F(WindowPlacementTest, NativeWindowIdentity)
{
    dmPlatform::NativeWindowId identity = dmPlatform::GetNativeWindowId(m_Window);
    ASSERT_EQ(dmPlatform::NATIVE_WINDOW_TYPE_NONE, identity.m_Type);
    ASSERT_EQ(0U, identity.m_Id);
    identity = dmPlatform::GetNativeWindowId(0);
    ASSERT_EQ(dmPlatform::NATIVE_WINDOW_TYPE_NONE, identity.m_Type);
    ASSERT_EQ(0U, identity.m_Id);
    OpenAndShow();
    identity = dmPlatform::GetNativeWindowId(m_Window);
    ASSERT_EQ(identity.m_Type != dmPlatform::NATIVE_WINDOW_TYPE_NONE, identity.m_Id != 0);
    dmWindowTest::CheckNativeWindowId(m_Window, identity);
    dmPlatform::SetWindowSize(m_Window, 501, 351);
    dmPlatform::PollEvents(m_Window);
    dmPlatform::NativeWindowId resized = dmPlatform::GetNativeWindowId(m_Window);
    ASSERT_EQ(identity.m_Type, resized.m_Type);
    ASSERT_EQ(identity.m_Id, resized.m_Id);
    dmPlatform::CloseWindow(m_Window);
    identity = dmPlatform::GetNativeWindowId(m_Window);
    ASSERT_EQ(dmPlatform::NATIVE_WINDOW_TYPE_NONE, identity.m_Type);
    ASSERT_EQ(0U, identity.m_Id);
}

// Client metrics must use native setter units, independently of high-DPI drawable dimensions.
TEST_F(WindowPlacementTest, ClientAndDrawableMetrics)
{
    m_Params.m_HighDPI = true;
    OpenAndShow();
    ASSERT_TRUE(dmPlatform::IsWindowResizeSupported(m_Window));
    dmPlatform::SetWindowSize(m_Window, 501, 351);
    uint64_t deadline = dmTime::GetMonotonicTime() + 5000000;
    int client_width, client_height, drawable_width, drawable_height;
    uint32_t width, height;
    for (;;)
    {
        dmPlatform::PollEvents(m_Window);
        dmWindowTest::ClientSize(m_Window, &client_width, &client_height);
        ASSERT_TRUE(dmPlatform::GetWindowClientSize(m_Window, &width, &height));
        if ((client_width == 501 && client_height == 351 && width == 501 && height == 351) || dmTime::GetMonotonicTime() >= deadline)
        {
            break;
        }
    }

    dmWindowTest::DrawableSize(m_Window, &drawable_width, &drawable_height);
    ASSERT_EQ((uint32_t)client_width, width);
    ASSERT_EQ((uint32_t)client_height, height);
    ASSERT_EQ(501U, width);
    ASSERT_EQ(351U, height);
    ASSERT_EQ((uint32_t)drawable_width, dmPlatform::GetWindowWidth(m_Window));
    ASSERT_EQ((uint32_t)drawable_height, dmPlatform::GetWindowHeight(m_Window));
}

// An explicit resize reports drawable pixels once, including when the client already has the requested size.
TEST_F(WindowPlacementTest, ExplicitResizeCallback)
{
    ResizeEvents& events = m_ResizeEvents;
    events.m_Count = 0;
    m_Params.m_HighDPI = true;
    m_Params.m_ResizeCallback = OnResize;
    m_Params.m_ResizeCallbackUserData = &events;
    OpenAndShow();
    uint32_t width, height;
    ASSERT_TRUE(dmPlatform::GetWindowClientSize(m_Window, &width, &height));
    events.m_Count = 0;
    const uint32_t generation = dmPlatform::GetWindowResizeGeneration(m_Window);
    WindowSetSize(m_Window, width + 17, height + 11);
    const uint64_t deadline = dmTime::GetMonotonicTime() + 5000000;
    while (!events.m_Count && dmTime::GetMonotonicTime() < deadline)
    {
        dmPlatform::PollEvents(m_Window);
    }

    ASSERT_EQ(1u, events.m_Count);
    const uint32_t resized = dmPlatform::GetWindowResizeGeneration(m_Window);
    EXPECT_NE(generation, resized);
    EXPECT_EQ(WindowGetWidth(m_Window), events.m_Width);
    EXPECT_EQ(WindowGetHeight(m_Window), events.m_Height);

    ASSERT_TRUE(dmPlatform::GetWindowClientSize(m_Window, &width, &height));
    WindowSetSize(m_Window, width, height);
    ASSERT_EQ(2u, events.m_Count);
    EXPECT_EQ(WindowGetWidth(m_Window), events.m_Width);
    EXPECT_EQ(WindowGetHeight(m_Window), events.m_Height);
    dmPlatform::PollEvents(m_Window);
    EXPECT_EQ(2u, events.m_Count);
    EXPECT_EQ(resized, dmPlatform::GetWindowResizeGeneration(m_Window));
}

// Verifies close captures the actual geometry and X11 restoration preserves the requested position.
TEST_F(WindowPlacementTest, RecreateRestoresActualGeometry)
{
    OpenAndShow();
    dmPlatform::SetWindowSize(m_Window, 501, 351);
    SetPosition(170, 190);
    dmPlatform::WindowPlacement::Rect expected;
    dmWindowTest::ClientSize(m_Window, &expected.m_Width, &expected.m_Height);
    if (strcmp(dmWindowTest::Backend(), "wayland") != 0)
    {
        dmWindowTest::Position(m_Window, &expected.m_X, &expected.m_Y);
    }

    Recreate();
    int width, height;
    dmWindowTest::ClientSize(m_Window, &width, &height);
    ASSERT_EQ(expected.m_Width, width);
    ASSERT_EQ(expected.m_Height, height);
    if (strcmp(dmWindowTest::Backend(), "wayland") != 0)
    {
        int x, y;
        dmWindowTest::Position(m_Window, &x, &y);
        ASSERT_EQ(expected.m_X, x);
        ASSERT_EQ(expected.m_Y, y);
    }
    // Repeat to detect cumulative scaling during creation.
    Recreate();
    dmWindowTest::ClientSize(m_Window, &width, &height);
    ASSERT_EQ(expected.m_Width, width);
    ASSERT_EQ(expected.m_Height, height);
}

// A secondary window opened first and closed last must neither restore nor overwrite the player's placement.
TEST_F(WindowPlacementTest, SecondaryWindowPreservesPlayerPlacement)
{
    OpenAndShow();
    int initial_width, initial_height;
    dmWindowTest::ClientSize(m_Window, &initial_width, &initial_height);
    dmPlatform::SetWindowSize(m_Window, 501, 351);
    DestroyWindow();

    WindowCreateParams secondary_params;
    WindowCreateParamsInitialize(&secondary_params);
    secondary_params.m_GraphicsApi = m_Params.m_GraphicsApi;
    secondary_params.m_Width = m_Params.m_Width;
    secondary_params.m_Height = m_Params.m_Height;
    secondary_params.m_FocusOnShow = false;
    secondary_params.m_Title = "";
    HWindow secondary = WindowNew();
    ASSERT_TRUE(secondary);
    ASSERT_EQ(WINDOW_RESULT_OK, WindowOpen(secondary, &secondary_params));
    WindowShow(secondary);
    EXPECT_FALSE(dmPlatform::GetWindowPlacementPath(secondary));
    int width, height;
    dmWindowTest::ClientSize(secondary, &width, &height);
    EXPECT_EQ(initial_width, width);
    EXPECT_EQ(initial_height, height);

    Recreate();
    WindowSetSize(secondary, 620, 420);
    DestroyWindow();
    WindowDelete(secondary);
    Recreate();
    dmWindowTest::ClientSize(m_Window, &width, &height);
    EXPECT_EQ(501, width);
    EXPECT_EQ(351, height);
}


// Verifies repeated launches preserve size and position on secondary monitors, including mixed DPI.
TEST_F(WindowPlacementTest, RecreateRestoresSecondaryMonitorGeometry)
{
    if (!strcmp(dmWindowTest::Backend(), "wayland"))
    {
        SKIP();
    }

    int count = dmWindowTest::MonitorCount();
    if (count < 2)
    {
        SKIP();
    }
    m_Params.m_Width = 1200;
    m_Params.m_Height = 800;
    OpenAndShow();
    for (int i = 1; i < count; ++i)
    {
        int x, y, width, height;
        dmWindowTest::WorkArea(i, &x, &y, &width, &height);
        // Establish the target DPI before arranging a smaller window near its
        // bottom-right corner. At this position, the larger startup window can
        // overlap a different monitor until the saved size is applied.
        dmPlatform::SetWindowSize(m_Window, 401, 301);
        dmPlatform::SetWindowPosition(m_Window, x + width / 2 - 200, y + height / 2 - 150);
        dmPlatform::PollEvents(m_Window);
        dmPlatform::SetWindowSize(m_Window, 401, 301);
        SetPosition(x + width - 465, y + height - 365);
        int expected_x, expected_y, expected_width, expected_height;
        dmWindowTest::Position(m_Window, &expected_x, &expected_y);
        dmWindowTest::ClientSize(m_Window, &expected_width, &expected_height);
        for (int restart = 0; restart < 5; ++restart)
        {
            Recreate();
            int actual_x, actual_y, actual_width, actual_height;
            dmWindowTest::Position(m_Window, &actual_x, &actual_y);
            dmWindowTest::ClientSize(m_Window, &actual_width, &actual_height);
            ASSERT_EQ(expected_width, actual_width);
            ASSERT_EQ(expected_height, actual_height);
            ASSERT_EQ(expected_x, actual_x);
            ASSERT_EQ(expected_y, actual_y);
        }
    }
}

// Verifies reset requests are observed while running, and survive closing before the next poll.
TEST_F(WindowPlacementTest, ResetSize)
{
    OpenAndShow();
    dmPlatform::SetWindowSize(m_Window, 501, 351);
    dmPlatform::UpdateWindowPlacement(m_Window, true);
    FILE* file = fopen("test-window-placement/reset-size", "wb");
    ASSERT_NE((FILE*)0, file);
    fputs("deadbeef-1234", file);
    fclose(file);
    dmPlatform::UpdateWindowPlacement(m_Window, true);
    dmPlatform::WindowPlacement::State state;
    ASSERT_EQ(dmPlatform::WindowPlacement::LOAD_OK, dmPlatform::WindowPlacement::Load(m_Path, &state));
    ASSERT_EQ(400, state.m_Rect.m_Width);
    ASSERT_EQ(300, state.m_Rect.m_Height);
    ASSERT_STREQ("deadbeef-1234", state.m_ResetToken);
    Recreate();
    int width, height;
    dmWindowTest::ClientSize(m_Window, &width, &height);
    ASSERT_EQ(400, width);
    ASSERT_EQ(300, height);
}

struct ResetResizeAction
{
    HWindow                   m_Window;
    const WindowCreateParams* m_Replacement;
    const char*               m_Path;
    WindowResult              m_Result;
    bool                      m_Armed;
};

static void ReopenAfterPlacementReset(void* data, uint32_t, uint32_t)
{
    ResetResizeAction* action = (ResetResizeAction*)data;
    if (action->m_Armed)
    {
        action->m_Armed = false;
        dmPlatform::WindowPlacement::State saved;
        ASSERT_EQ(dmPlatform::WindowPlacement::LOAD_OK, dmPlatform::WindowPlacement::Load(action->m_Path, &saved));
        ASSERT_STREQ("deadbeef-1234", saved.m_ResetToken);
        dmPlatform::CloseWindow(action->m_Window);
        action->m_Result = dmPlatform::OpenWindow(action->m_Window, *action->m_Replacement);
    }
}

// A resize listener can replace its window after a placement reset without interrupting the save or changing the replacement.
TEST_F(WindowPlacementTest, ResizeCallbackReopensAfterReset)
{
    WindowCreateParams replacement = m_Params;
    ResetResizeAction action = { m_Window, &replacement, m_Path, WINDOW_RESULT_WINDOW_OPEN_ERROR, false };
    m_Params.m_ResizeCallback = ReopenAfterPlacementReset;
    m_Params.m_ResizeCallbackUserData = &action;
    OpenAndShow();
    dmPlatform::SetWindowSize(m_Window, 501, 351);
    dmPlatform::UpdateWindowPlacement(m_Window, true);
    dmPlatform::PollEvents(m_Window);

    FILE* file = fopen("test-window-placement/reset-size", "wb");
    ASSERT_NE((FILE*)0, file);
    fputs("deadbeef-1234", file);
    fclose(file);
    action.m_Armed = true;
    dmPlatform::UpdateWindowPlacement(m_Window, true);
    EXPECT_TRUE(action.m_Armed);
    uint64_t deadline = dmTime::GetMonotonicTime() + 5000000;
    while (action.m_Armed && dmTime::GetMonotonicTime() < deadline)
    {
        dmPlatform::PollEvents(m_Window);
    }

    EXPECT_EQ(WINDOW_RESULT_OK, action.m_Result);
}

// Verifies the editor's HTTP resize and a later preset cannot be undone by a delayed reset check.
TEST_F(WindowPlacementTest, ResetDoesNotOverrideExplicitSize)
{
    OpenAndShow();
    dmPlatform::SetWindowSize(m_Window, 501, 351);
    dmPlatform::UpdateWindowPlacement(m_Window, true);
    FILE* file = fopen("test-window-placement/reset-size", "wb");
    ASSERT_NE((FILE*)0, file);
    fputs("deadbeef-1234", file);
    fclose(file);
    // This is the same setter used by the HTTP resize message. Its requested
    // dimensions can differ from the project dimensions cached at launch.
    dmPlatform::SetWindowSize(m_Window, 620, 420);
    dmPlatform::UpdateWindowPlacement(m_Window, true);
    dmPlatform::WindowPlacement::State state;
    ASSERT_EQ(dmPlatform::WindowPlacement::LOAD_OK, dmPlatform::WindowPlacement::Load(m_Path, &state));
    ASSERT_EQ(620, state.m_Rect.m_Width);
    ASSERT_EQ(420, state.m_Rect.m_Height);
    ASSERT_STREQ("deadbeef-1234", state.m_ResetToken);

    // A second reset followed immediately by a new preset must also respect
    // the newer explicit size, even before any window event polling occurs.
    file = fopen("test-window-placement/reset-size", "wb");
    ASSERT_NE((FILE*)0, file);
    fputs("deadbeef-5678", file);
    fclose(file);
    dmPlatform::SetWindowSize(m_Window, 720, 480);
    Recreate();
    int width, height;
    dmWindowTest::ClientSize(m_Window, &width, &height);
    ASSERT_EQ(720, width);
    ASSERT_EQ(480, height);
}

// Verifies hidden renderer initialization cannot acknowledge a reset before the player is shown.
TEST_F(WindowPlacementTest, ResetDuringStartup)
{
#if defined(_WIN32)
    // The player bootstraps hidden and requests focus on its first explicit show.
    m_Params.m_FocusOnShow = true;
#endif
    OpenAndShow();
    dmPlatform::SetWindowSize(m_Window, 501, 351);
    DestroyWindow();
    m_Window = dmPlatform::NewWindow();
    ASSERT_NE((HWindow)0, m_Window);
    ASSERT_EQ(WINDOW_RESULT_OK, dmPlatform::OpenWindow(m_Window, m_Params));
    FILE* file = fopen("test-window-placement/reset-size", "wb");
    ASSERT_NE((FILE*)0, file);
    fputs("deadbeef-1234", file);
    fclose(file);
    dmPlatform::SetWindowSize(m_Window, 501, 351);
    dmPlatform::ShowWindow(m_Window);
    dmPlatform::UpdateWindowPlacement(m_Window, true);
    int width, height;
    dmWindowTest::ClientSize(m_Window, &width, &height);
    ASSERT_EQ(400, width);
    ASSERT_EQ(300, height);
}

// Verifies a reset made with no player running preserves position but discards the saved size.
TEST_F(WindowPlacementTest, ResetWhileStopped)
{
    OpenAndShow();
    int default_width, default_height;
    dmWindowTest::ClientSize(m_Window, &default_width, &default_height);
    dmPlatform::SetWindowSize(m_Window, 501, 351);
    SetPosition(170, 190);
    DestroyWindow();
    dmPlatform::WindowPlacement::State saved;
    ASSERT_EQ(dmPlatform::WindowPlacement::LOAD_OK, dmPlatform::WindowPlacement::Load(m_Path, &saved));
    FILE* file = fopen("test-window-placement/reset-size", "wb");
    ASSERT_NE((FILE*)0, file);
    fputs("deadbeef-5678", file);
    fclose(file);
    Recreate();
    int width, height;
    dmWindowTest::ClientSize(m_Window, &width, &height);
    ASSERT_EQ(default_width, width);
    ASSERT_EQ(default_height, height);
    if (saved.m_HasPosition)
    {
        int x, y;
        dmWindowTest::Position(m_Window, &x, &y);
        ASSERT_EQ(saved.m_Rect.m_X, x);
        ASSERT_EQ(saved.m_Rect.m_Y, y);
    }
}

// Verifies startup failure before ShowWindow cannot replace valid geometry with a transient size.
TEST_F(WindowPlacementTest, HiddenWindowPreservesState)
{
    OpenAndShow();
    dmPlatform::SetWindowSize(m_Window, 501, 351);
    DestroyWindow();
    m_Window = dmPlatform::NewWindow();
    ASSERT_NE((HWindow)0, m_Window);
    ASSERT_EQ(WINDOW_RESULT_OK, dmPlatform::OpenWindow(m_Window, m_Params));
    dmPlatform::SetWindowSize(m_Window, 123, 234);
    dmPlatform::PollEvents(m_Window);
    DestroyWindow();
    dmPlatform::WindowPlacement::State saved;
    ASSERT_EQ(dmPlatform::WindowPlacement::LOAD_OK, dmPlatform::WindowPlacement::Load(m_Path, &saved));
    ASSERT_EQ(501, saved.m_Rect.m_Width);
    ASSERT_EQ(351, saved.m_Rect.m_Height);
}

// Verifies a fullscreen reboot never overwrites the last normal rectangle.
TEST_F(WindowPlacementTest, FullscreenPreservesNormalGeometry)
{
    OpenAndShow();
    dmPlatform::SetWindowSize(m_Window, 501, 351);
    m_Params.m_Fullscreen = true;
    Recreate();
    dmPlatform::UpdateWindowPlacement(m_Window, true);
    dmPlatform::WindowPlacement::State state;
    ASSERT_EQ(dmPlatform::WindowPlacement::LOAD_OK, dmPlatform::WindowPlacement::Load(m_Path, &state));
    ASSERT_EQ(501, state.m_Rect.m_Width);
    ASSERT_EQ(351, state.m_Rect.m_Height);
    m_Params.m_Fullscreen = false;
    Recreate();
    int width, height;
    dmWindowTest::ClientSize(m_Window, &width, &height);
    ASSERT_EQ(501, width);
    ASSERT_EQ(351, height);
}

// Verifies standalone launches do not initialize or write the new persistence mechanism.
TEST_F(WindowPlacementTest, Disabled)
{
    SetStateEnvironment(0);
    OpenAndShow();
    dmPlatform::SetWindowSize(m_Window, 501, 351);
    dmPlatform::UpdateWindowPlacement(m_Window, true);
    ASSERT_FALSE(dmSys::Exists(m_Path));
}

// Verifies newer state versions survive both startup and shutdown without being overwritten.
TEST_F(WindowPlacementTest, FutureVersion)
{
    FILE* file = fopen(m_Path, "wb");
    ASSERT_NE((FILE*)0, file);
    fputs("[window]\nversion = 2\n", file);
    fclose(file);
    OpenAndShow();
    Recreate();
    dmPlatform::WindowPlacement::State state;
    ASSERT_EQ(dmPlatform::WindowPlacement::LOAD_UNSUPPORTED_VERSION, dmPlatform::WindowPlacement::Load(m_Path, &state));
}

int main(int argc, char** argv)
{
    jc_test_init(&argc, argv);
    return jc_test_run_all();
}
