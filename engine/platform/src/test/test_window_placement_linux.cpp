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

#include "test_window_placement_fixture.h"
#include "../linux/window_linux.h"
#include <X11/Xatom.h>
#include <X11/extensions/Xrandr.h>

namespace dmWindowTest
{
    const char* Backend()
    {
        return dmPlatform::LinuxActiveWindow()->m_Ops->m_Name;
    }

    WindowsGraphicsApi GraphicsApi()
    {
        return WINDOW_GRAPHICS_API_VULKAN;
    }

    void CheckNativeWindowId(HWindow window, dmPlatform::NativeWindowId identity)
    {
        ASSERT_EQ(window->m_X11 ? dmPlatform::NATIVE_WINDOW_TYPE_X11 : dmPlatform::NATIVE_WINDOW_TYPE_NONE, identity.m_Type);
        ASSERT_EQ((uint64_t)window->m_Xid, identity.m_Id);
    }

    void Position(HWindow w, int* x, int* y)
    {
        Window child;
        XTranslateCoordinates(w->m_Display, w->m_Xid, DefaultRootWindow(w->m_Display), 0, 0, x, y, &child);
    }

    void ClientSize(HWindow w, int* width, int* height)
    {
        if (w->m_Xid)
        {
            XWindowAttributes attrs;
            XGetWindowAttributes(w->m_Display, w->m_Xid, &attrs);
            *width = attrs.width;
            *height = attrs.height;
        }
        else
        {
            *width = w->m_Width;
            *height = w->m_Height;
        }
    }

    void DrawableSize(HWindow w, int* width, int* height)
    {
        if (w->m_Xid)
        {
            ClientSize(w, width, height);
        }
        else
        {
            *width = w->m_PixelWidth;
            *height = w->m_PixelHeight;
        }
    }

    int MonitorCount()
    {
        HWindow w = dmPlatform::LinuxActiveWindow();
        // The test counts monitors after connecting to the display and before opening its first window.
        if (!w->m_X11)
        {
            return 1;
        }

        dmArray<dmPlatform::WindowPlacement::Monitor> monitors;
        dmPlatform::X11Monitors(w, monitors);
        return monitors.Size();
    }

    void WorkArea(int index, int* x, int* y, int* width, int* height)
    {
        dmArray<dmPlatform::WindowPlacement::Monitor> monitors;
        dmPlatform::X11Monitors(dmPlatform::LinuxActiveWindow(), monitors);
        const dmPlatform::WindowPlacement::Rect& area = monitors[index].m_WorkArea;
        *x = area.m_X;
        *y = area.m_Y;
        *width = area.m_Width;
        *height = area.m_Height;
    }

}

// On a private X server, RandR metadata must preserve a partial offscreen position until the work area changes.
TEST_F(WindowPlacementTest, X11ClampOnlyOnLayoutChange)
{
    if (!getenv("DM_TEST_X11_NO_WM") || !m_Window->m_X11)
    {
        SKIP();
    }

    OpenAndShow();
    SetPosition(-70, 80);
    Display* display = m_Window->m_Display;
    Window root = DefaultRootWindow(display);
    int opcode, event_base, error_base;
    ASSERT_TRUE(XQueryExtension(display, "RANDR", &opcode, &event_base, &error_base));
    XEvent event = {};
    event.xany.type = event_base + RRNotify;
    event.xany.display = display;
    event.xany.window = root;
    ((XRRNotifyEvent*)&event)->subtype = RRNotify_OutputProperty;
    XPutBackEvent(display, &event);
    dmPlatform::PollEvents(m_Window);
    dmPlatform::UpdateWindowPlacement(m_Window, true);
    int x, y;
    dmWindowTest::Position(m_Window, &x, &y);
    EXPECT_EQ(-70, x);
    EXPECT_EQ(80, y);

    Atom work_area = XInternAtom(display, "_NET_WORKAREA", False);
    int screen = DefaultScreen(display);
    unsigned long bounds[] = { 24, 0, (unsigned long)DisplayWidth(display, screen) - 24, (unsigned long)DisplayHeight(display, screen) };
    XChangeProperty(display, root, work_area, XA_CARDINAL, 32, PropModeReplace, (unsigned char*)bounds, 4);
    XSync(display, False);
    dmPlatform::PollEvents(m_Window);
    dmPlatform::UpdateWindowPlacement(m_Window, true);
    dmWindowTest::Position(m_Window, &x, &y);
    EXPECT_EQ(24, x);
    EXPECT_EQ(80, y);
    XDeleteProperty(display, root, work_area);
}

// An X11 placement save must capture pending resizes without calling application code during close.
TEST_F(WindowPlacementTest, X11SavePendingResizeWithoutCallback)
{
    if (!m_Window->m_X11)
    {
        SKIP();
    }

    m_ResizeEvents.m_Count = 0;
    m_Params.m_ResizeCallback = OnResize;
    m_Params.m_ResizeCallbackUserData = &m_ResizeEvents;
    ASSERT_EQ(WINDOW_RESULT_OK, dmPlatform::OpenWindow(m_Window, m_Params));
    XSetWindowAttributes attributes = {};
    attributes.override_redirect = True;
    XChangeWindowAttributes(m_Window->m_Display, m_Window->m_Xid, CWOverrideRedirect, &attributes);
    dmPlatform::ShowWindow(m_Window);
    XSync(m_Window->m_Display, False);
    dmPlatform::PollEvents(m_Window);
    m_ResizeEvents.m_Count = 0;

    dmPlatform::SetWindowSize(m_Window, 501, 351);
    dmPlatform::UpdateWindowPlacement(m_Window, true);
    EXPECT_EQ(0u, m_ResizeEvents.m_Count);
    dmPlatform::WindowPlacement::State saved;
    ASSERT_EQ(dmPlatform::WindowPlacement::LOAD_OK, dmPlatform::WindowPlacement::Load(m_Path, &saved));
    EXPECT_EQ(501, saved.m_Rect.m_Width);
    EXPECT_EQ(351, saved.m_Rect.m_Height);
    dmPlatform::PollEvents(m_Window);
    EXPECT_EQ(1u, m_ResizeEvents.m_Count);

    dmPlatform::SetWindowSize(m_Window, 517, 363);
    dmPlatform::CloseWindow(m_Window);
    EXPECT_EQ(1u, m_ResizeEvents.m_Count);
    ASSERT_EQ(dmPlatform::WindowPlacement::LOAD_OK, dmPlatform::WindowPlacement::Load(m_Path, &saved));
    EXPECT_EQ(517, saved.m_Rect.m_Width);
    EXPECT_EQ(363, saved.m_Rect.m_Height);
}

static bool SaveResizedPlacement(const char* path, const WindowCreateParams& params)
{
    dmPlatform::WindowPlacement::State saved = {};
    saved.m_ConfigWidth = params.m_Width;
    saved.m_ConfigHeight = params.m_Height;
    saved.m_Rect = { 0, 0, 501, 351 };
    saved.m_Monitor.m_WorkArea = { 0, 0, 1280, 1024 };
    saved.m_Monitor.m_ScaleX = saved.m_Monitor.m_ScaleY = 1;
    return dmPlatform::WindowPlacement::Save(path, saved);
}

// Restored drawable dimensions are available during startup, but resize callbacks require an initialized renderer.
TEST_F(WindowPlacementTest, DeferredRestoreResize)
{
    ASSERT_TRUE(SaveResizedPlacement(m_Path, m_Params));
    m_Params.m_ResizeCallback = OnResize;
    m_Params.m_ResizeCallbackUserData = &m_ResizeEvents;
    m_ResizeEvents.m_Count = 0;
    ASSERT_EQ(WINDOW_RESULT_OK, dmPlatform::OpenWindow(m_Window, m_Params));
    uint32_t width, height;
    ASSERT_TRUE(dmPlatform::GetWindowClientSize(m_Window, &width, &height));
    EXPECT_EQ(501u, width);
    EXPECT_EQ(351u, height);
    EXPECT_EQ(0u, m_ResizeEvents.m_Count);
    dmPlatform::PollEvents(m_Window);
    EXPECT_EQ(1u, m_ResizeEvents.m_Count);
    EXPECT_EQ(WindowGetWidth(m_Window), m_ResizeEvents.m_Width);
    EXPECT_EQ(WindowGetHeight(m_Window), m_ResizeEvents.m_Height);
    dmPlatform::PollEvents(m_Window);
    EXPECT_EQ(1u, m_ResizeEvents.m_Count);

    dmPlatform::CloseWindow(m_Window);
    m_ResizeEvents.m_Count = 0;
    ASSERT_EQ(WINDOW_RESULT_OK, dmPlatform::OpenWindow(m_Window, m_Params));
    WindowSetSize(m_Window, 480, 320);
    dmPlatform::PollEvents(m_Window);
    EXPECT_EQ(1u, m_ResizeEvents.m_Count);
    EXPECT_EQ(WindowGetWidth(m_Window), m_ResizeEvents.m_Width);
}

struct WindowsToDelete
{
    HWindow m_Current;
    HWindow m_Next;
};

static void DeleteOnResize(void* data, uint32_t, uint32_t)
{
    WindowsToDelete* windows = (WindowsToDelete*)data;
    dmPlatform::DeleteWindow(windows->m_Current);
    dmPlatform::DeleteWindow(windows->m_Next);
    windows->m_Current = windows->m_Next = 0;
}

// Deleting both the dispatching window and its successor must still deliver the surviving window's restore event.
TEST_F(WindowPlacementTest, DeleteWindowsDuringRestoreResize)
{
    ASSERT_TRUE(SaveResizedPlacement(m_Path, m_Params));
    m_ResizeEvents.m_Count = 0;
    m_Params.m_ResizeCallback = OnResize;
    m_Params.m_ResizeCallbackUserData = &m_ResizeEvents;
    ASSERT_EQ(WINDOW_RESULT_OK, dmPlatform::OpenWindow(m_Window, m_Params));

    WindowsToDelete windows;
    windows.m_Next = dmPlatform::NewWindow();
    ASSERT_NE((HWindow)0, windows.m_Next);
    ASSERT_EQ(WINDOW_RESULT_OK, dmPlatform::OpenWindow(windows.m_Next, m_Params));
    windows.m_Current = dmPlatform::NewWindow();
    ASSERT_NE((HWindow)0, windows.m_Current);
    m_Params.m_ResizeCallback = DeleteOnResize;
    m_Params.m_ResizeCallbackUserData = &windows;
    ASSERT_EQ(WINDOW_RESULT_OK, dmPlatform::OpenWindow(windows.m_Current, m_Params));

    dmPlatform::PollEvents(windows.m_Current);
    EXPECT_EQ((HWindow)0, windows.m_Current);
    EXPECT_EQ(m_Window, dmPlatform::LinuxActiveWindow());
    EXPECT_EQ(1u, m_ResizeEvents.m_Count);
    dmPlatform::PollEvents(m_Window);
    EXPECT_EQ(1u, m_ResizeEvents.m_Count);
}
