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

#import <AppKit/AppKit.h>
#include <unistd.h>

#include "../platform_window_osx.h"
#include "test_window_placement_fixture.h"

namespace dmWindowTest
{
    const char* Backend()
    {
        return "cocoa";
    }

    WindowsGraphicsApi GraphicsApi()
    {
        return WINDOW_GRAPHICS_API_VULKAN;
    }

    void CheckNativeWindowId(HWindow , dmPlatform::NativeWindowId identity)
    {
        ASSERT_EQ(dmPlatform::NATIVE_WINDOW_TYPE_COCOA, identity.m_Type);
        // Resolve the ID through WindowServer to catch accidentally exposing an NSWindow pointer.
        ASSERT_LE(identity.m_Id, (uint64_t)UINT32_MAX);
        CFArrayRef windows = CGWindowListCopyWindowInfo(kCGWindowListOptionIncludingWindow, (CGWindowID)identity.m_Id);
        ASSERT_NE((CFArrayRef)0, windows);
        ASSERT_EQ((CFIndex)1, CFArrayGetCount(windows));
        CFDictionaryRef info = (CFDictionaryRef)CFArrayGetValueAtIndex(windows, 0);
        CFNumberRef owner = (CFNumberRef)CFDictionaryGetValue(info, kCGWindowOwnerPID);
        ASSERT_NE((CFNumberRef)0, owner);
        int pid = 0;
        ASSERT_TRUE(CFNumberGetValue(owner, kCFNumberIntType, &pid));
        CFRelease(windows);
        ASSERT_EQ(getpid(), pid);
    }

    void Position(HWindow handle, int* x, int* y)
    {
        NSWindow* window = dmPlatform::GetOSXNSWindow(handle);
        NSRect rect = [window contentRectForFrameRect:window.frame];
        *x = NSMinX(rect);
        *y = NSMaxY([NSScreen screens].firstObject.frame) - NSMaxY(rect);
    }

    void ClientSize(HWindow handle, int* width, int* height)
    {
        NSView* view = dmPlatform::GetOSXNSView(handle);
        *width = NSWidth(view.bounds);
        *height = NSHeight(view.bounds);
    }

    void DrawableSize(HWindow handle, int* width, int* height)
    {
        NSView* view = dmPlatform::GetOSXNSView(handle);
        NSRect bounds = [view convertRectToBacking:view.bounds];
        *width = NSWidth(bounds);
        *height = NSHeight(bounds);
    }

    void SendFocusEvent(HWindow handle, bool focused)
    {
        NSWindow* window = dmPlatform::GetOSXNSWindow(handle);
        if (focused)
        {
            [window.delegate windowDidBecomeKey:[NSNotification notificationWithName:NSWindowDidBecomeKeyNotification object:window]];
        }
        else
        {
            [window.delegate windowDidResignKey:[NSNotification notificationWithName:NSWindowDidResignKeyNotification object:window]];
        }
    }

    int MonitorCount()
    {
        return (int)[NSScreen screens].count;
    }

    void WorkArea(int index, int* x, int* y, int* width, int* height)
    {
        NSArray<NSScreen*>* screens = [NSScreen screens];
        NSRect work = screens[index].visibleFrame;
        *x = NSMinX(work);
        *y = NSMaxY(screens.firstObject.frame) - NSMaxY(work);
        *width = NSWidth(work);
        *height = NSHeight(work);
    }

}

static void ReopenHiddenOnFocus(void* data, uint32_t focused)
{
    if (focused)
    {
        HWindow window = (HWindow)data;
        dmPlatform::CloseWindow(window);
        WindowCreateParams replacement;
        WindowCreateParamsInitialize(&replacement);
        replacement.m_GraphicsApi = WINDOW_GRAPHICS_API_VULKAN;
        replacement.m_Hidden = true;
        replacement.m_StorePlacement = true;
        ASSERT_EQ(WINDOW_RESULT_OK, dmPlatform::OpenWindow(window, replacement));
    }
}

// A Cocoa focus callback can reopen the handle during ShowWindow. The hidden replacement must not save its placement.
TEST_F(WindowPlacementTest, CocoaShowPreservesHiddenReplacement)
{
    // Activate the app first so showing the next window delivers focus synchronously.
    m_Params.m_StorePlacement = false;
    m_Params.m_FocusOnShow = true;
    m_Params.m_Hidden = false;
    ASSERT_EQ(WINDOW_RESULT_OK, dmPlatform::OpenWindow(m_Window, m_Params));
    uint64_t deadline = dmTime::GetMonotonicTime() + 3000000;
    while (!dmPlatform::GetWindowStateParam(m_Window, WINDOW_STATE_ACTIVE) && dmTime::GetMonotonicTime() < deadline)
    {
        dmPlatform::PollEvents(m_Window);
    }

    ASSERT_TRUE(dmPlatform::GetWindowStateParam(m_Window, WINDOW_STATE_ACTIVE));
    dmPlatform::CloseWindow(m_Window);

    m_Params.m_StorePlacement = true;
    m_Params.m_Hidden = true;
    m_Params.m_FocusCallback = ReopenHiddenOnFocus;
    m_Params.m_FocusCallbackUserData = m_Window;
    ASSERT_EQ(WINDOW_RESULT_OK, dmPlatform::OpenWindow(m_Window, m_Params));
    dmPlatform::PollEvents(m_Window);
    uint64_t original = dmPlatform::GetNativeWindowId(m_Window).m_Id;
    dmPlatform::ShowWindow(m_Window);
    ASSERT_NE(original, dmPlatform::GetNativeWindowId(m_Window).m_Id);
    DestroyWindow();
    EXPECT_FALSE(dmSys::Exists(m_Path));
}

// A fullscreen launch must fill the display holding the saved player frame and restore that frame on Control-Command-F.
TEST_F(WindowPlacementTest, CocoaFullscreenOnRestoredDisplay)
{
    if (dmWindowTest::MonitorCount() < 2)
    {
        SKIP();
    }

    m_Params.m_FocusOnShow = true;
    OpenAndShow();
    int x, y, width, height;
    dmWindowTest::WorkArea(1, &x, &y, &width, &height);
    dmPlatform::SetWindowSize(m_Window, 321, 215);
    SetPosition(x + (width - 321) / 2, y + (height - 215) / 2);
    DestroyWindow();

    dmPlatform::WindowPlacement::State saved;
    ASSERT_EQ(dmPlatform::WindowPlacement::LOAD_OK, dmPlatform::WindowPlacement::Load(m_Path, &saved));
    m_Params.m_Fullscreen = true;
    Recreate();
    dmWindowTest::ExitFullscreenOnDisplay(m_Window, 1);
    dmWindowTest::Position(m_Window, &x, &y);
    dmWindowTest::ClientSize(m_Window, &width, &height);
    EXPECT_EQ(saved.m_Rect.m_X, x);
    EXPECT_EQ(saved.m_Rect.m_Y, y);
    EXPECT_EQ(saved.m_Rect.m_Width, width);
    EXPECT_EQ(saved.m_Rect.m_Height, height);
}
