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
#include "test_window_focus.h"

#include "../window_desktop.h"
#include "../platform_app.h"
#include "../platform_window_win32.h"
#include "../platform_window_constants.h"
#include "../win32/window_win32.h"
#include <shlobj.h>
#include <locale.h>

static int CheckUTF8Arguments(int argc, char** argv)
{
    EXPECT_EQ(3, argc);
    EXPECT_STREQ("viewer.exe", argv[0]);
    EXPECT_STREQ("My \xc3\xa5 \xf0\x9f\x8e\xa8.ttf", argv[1]);
    EXPECT_STREQ("", argv[2]);
    EXPECT_EQ((char*)0, argv[argc]);
    return 17;
}

// A wide entry point must preserve argument boundaries, Unicode paths and the application's exit code.
TEST(dmPlatform, WindowsMainUsesUTF8Arguments)
{
    const wchar_t* args[] = { L"viewer.exe", L"My \u00e5 \U0001f3a8.ttf", L"" };
    char* original = _strdup(setlocale(LC_CTYPE, 0));
    char* numeric = _strdup(setlocale(LC_NUMERIC, 0));
    EXPECT_EQ(17, dmPlatform::RunWindowsMain(DM_ARRAY_SIZE(args), args, CheckUTF8Arguments));
    EXPECT_STREQ(numeric, setlocale(LC_NUMERIC, 0));
    setlocale(LC_CTYPE, original);
    free(numeric);
    free(original);
}

// A link in one client area must not change the cursor of another window or a native child.
TEST(dmPlatform, CursorShapeBelongsToWindow)
{
    WindowCreateParams params;
    WindowCreateParamsInitialize(&params);
    params.m_GraphicsApi = WINDOW_GRAPHICS_API_DIRECTX;
    params.m_Hidden = true;
    HWindow first = dmPlatform::NewWindow();
    HWindow second = dmPlatform::NewWindow();
    ASSERT_EQ(WINDOW_RESULT_OK, dmPlatform::OpenWindow(first, params));
    ASSERT_EQ(WINDOW_RESULT_OK, dmPlatform::OpenWindow(second, params));
    HWND a = dmPlatform::GetWindowsHWND(first);
    HWND b = dmPlatform::GetWindowsHWND(second);
    HCURSOR original = GetCursor();
    HCURSOR arrow = (HCURSOR)GetClassLongPtrW(a, GCLP_HCURSOR);
    HCURSOR hand = LoadCursorW(0, MAKEINTRESOURCEW(32649));
    const LPARAM client = MAKELPARAM(HTCLIENT, WM_MOUSEMOVE);

    dmPlatform::SetCursorShape(first, dmPlatform::CURSOR_SHAPE_HAND);
    SendMessageW(a, WM_SETCURSOR, (WPARAM)a, client);
    EXPECT_EQ(hand, GetCursor());
    SendMessageW(b, WM_SETCURSOR, (WPARAM)b, client);
    EXPECT_EQ(arrow, GetCursor());
    SendMessageW(a, WM_SETCURSOR, (WPARAM)a, client);
    EXPECT_EQ(hand, GetCursor());

    // Let DefWindowProc forward the request to the parent before applying the child's class cursor.
    WNDCLASSW wc = {};
    wc.lpfnWndProc = DefWindowProcW;
    wc.hInstance = GetModuleHandleW(0);
    wc.hCursor = LoadCursorW(0, MAKEINTRESOURCEW(32513)); // IDC_IBEAM
    wc.lpszClassName = L"DefoldCursorTestChild";
    ASSERT_TRUE(RegisterClassW(&wc));
    HWND child = CreateWindowExW(0, wc.lpszClassName, L"", WS_CHILD, 0, 0, 40, 20, a, 0, wc.hInstance, 0);
    EXPECT_TRUE(child != 0);
    if (child)
    {
        SendMessageW(child, WM_SETCURSOR, (WPARAM)child, client);
        EXPECT_EQ(wc.hCursor, GetCursor());
        SendMessageW(a, WM_SETCURSOR, (WPARAM)a, client);
        EXPECT_EQ(hand, GetCursor());
        DestroyWindow(child);
    }

    EXPECT_TRUE(UnregisterClassW(wc.lpszClassName, wc.hInstance));
    dmPlatform::SetCursorShape(first, dmPlatform::CURSOR_SHAPE_ARROW);
    SendMessageW(a, WM_SETCURSOR, (WPARAM)a, client);
    EXPECT_EQ(arrow, GetCursor());
    dmPlatform::DeleteWindow(second);
    dmPlatform::DeleteWindow(first);
    SetCursor(original);
}

// Explorer drops can reach elevated windows, update the locked cursor and release the shell allocation.
TEST(dmPlatform, WindowsAcceptsFileDrops)
{
    HWindow window = dmPlatform::NewWindow();
    WindowCreateParams params;
    WindowCreateParamsInitialize(&params);
    params.m_GraphicsApi = WINDOW_GRAPHICS_API_DIRECTX;
    params.m_Hidden = true;
    ASSERT_EQ(WINDOW_RESULT_OK, dmPlatform::OpenWindow(window, params));
    HWND hwnd = dmPlatform::GetWindowsHWND(window);
    EXPECT_NE(0, GetWindowLongPtrW(hwnd, GWL_EXSTYLE) & WS_EX_ACCEPTFILES);

    dmPlatform::ChangeWindowMessageFilterExFn change_filter =
        (dmPlatform::ChangeWindowMessageFilterExFn)GetProcAddress(GetModuleHandleW(L"user32.dll"), "ChangeWindowMessageFilterEx");
    if (change_filter)
    {
        const UINT messages[] = { WM_DROPFILES, WM_COPYDATA, WM_COPYGLOBALDATA };
        for (unsigned i = 0; i < DM_ARRAY_SIZE(messages); ++i)
        {
            CHANGEFILTERSTRUCT filter = { sizeof(filter) };
            EXPECT_TRUE(change_filter(hwnd, messages[i], MSGFLT_ALLOW, &filter));
            EXPECT_EQ((DWORD)MSGFLTINFO_ALREADYALLOWED_FORWND, filter.ExtStatus);
        }
    }

    dmPlatform::SetDeviceState(window, WINDOW_DEVICE_STATE_CURSOR, false);
    int32_t x, y;
    dmPlatform::GetMousePosition(window, &x, &y);
    const POINT point = { x == 23 ? 24 : 23, 41 };
    const WCHAR filename[] = L"dropped.txt\0";
    HGLOBAL drop = GlobalAlloc(GHND, sizeof(DROPFILES) + sizeof(filename));
    ASSERT_NE((HGLOBAL)0, drop);
    DROPFILES* files = (DROPFILES*)GlobalLock(drop);
    ASSERT_NE((DROPFILES*)0, files);
    files->pFiles = sizeof(DROPFILES);
    files->pt = point;
    files->fWide = TRUE;
    memcpy(files + 1, filename, sizeof(filename));
    GlobalUnlock(drop);
    SendMessageW(hwnd, WM_DROPFILES, (WPARAM)drop, 0);
    EXPECT_EQ((UINT)GMEM_INVALID_HANDLE, GlobalFlags(drop));
    dmPlatform::PollEvents(window);
    dmPlatform::GetMousePosition(window, &x, &y);
    EXPECT_EQ(point.x, x);
    EXPECT_EQ(point.y, y);

    dmPlatform::DeleteWindow(window);
}

struct InactiveDesktopCursor
{
    HDESK   m_Desktop;
    BOOL    m_HasCursor;
    int32_t m_X, m_Y;
};

static DWORD WINAPI ReadInactiveDesktopCursor(void* data)
{
    InactiveDesktopCursor* result = (InactiveDesktopCursor*)data;
    if (!SetThreadDesktop(result->m_Desktop))
    {
        return GetLastError();
    }

    dmWindow window = {};
    window.m_Window = CreateWindowExW(0, L"STATIC", L"", WS_POPUP, 320, 180, 64, 64, 0, 0, GetModuleHandleW(0), 0);
    if (!window.m_Window)
    {
        return GetLastError();
    }

    POINT cursor;
    result->m_HasCursor = GetCursorPos(&cursor);
    dmPlatform::GetMousePosition(&window, &result->m_X, &result->m_Y);
    DestroyWindow(window.m_Window);
    return ERROR_SUCCESS;
}

// Polling a window on an inactive desktop must return the client origin when Windows cannot read the pointer.
TEST(dmPlatform, WindowsInactiveDesktopMousePosition)
{
    InactiveDesktopCursor result = {};
    result.m_Desktop = CreateDesktopW(L"DefoldInactiveCursorTest", 0, 0, 0, DESKTOP_CREATEWINDOW | DESKTOP_READOBJECTS | DESKTOP_WRITEOBJECTS, 0);
    ASSERT_NE((HDESK)0, result.m_Desktop);
    HANDLE worker = CreateThread(0, 0, ReadInactiveDesktopCursor, &result, 0, 0);
    ASSERT_NE((HANDLE)0, worker);
    ASSERT_EQ(WAIT_OBJECT_0, WaitForSingleObject(worker, INFINITE));
    DWORD error;
    ASSERT_TRUE(GetExitCodeThread(worker, &error));
    CloseHandle(worker);
    CloseDesktop(result.m_Desktop);
    ASSERT_EQ((DWORD)ERROR_SUCCESS, error);
    EXPECT_FALSE(result.m_HasCursor);
    EXPECT_EQ(0, result.m_X);
    EXPECT_EQ(0, result.m_Y);
}

// Verify teardown is safe before the HWND exists.
TEST(dmPlatform, WindowsCloseUnopenedWindow)
{
    HWindow window = dmPlatform::NewWindow();
    ASSERT_NE((HWindow)0, window);
    dmPlatform::CloseWindow(window);
    ASSERT_EQ(0u, dmPlatform::GetWindowStateParam(window, WINDOW_STATE_OPENED));
    dmPlatform::DeleteWindow(window);
}

// Closing twice during graphics fallback must preserve the handle's cumulative wheel position.
TEST(dmPlatform, WindowsCloseWindowTwiceAndReopen)
{
    HWindow window = dmPlatform::NewWindow();
    ASSERT_NE((HWindow)0, window);

    WindowCreateParams params;
    WindowCreateParamsInitialize(&params);
    params.m_GraphicsApi = WINDOW_GRAPHICS_API_DIRECTX;
    params.m_Hidden = true;
    params.m_FocusOnShow = false;
    ASSERT_EQ(WINDOW_RESULT_OK, dmPlatform::OpenWindow(window, params));
    SendMessageW(dmPlatform::GetWindowsHWND(window), WM_MOUSEWHEEL, MAKEWPARAM(0, -150), 0);
    ASSERT_EQ(-1, dmPlatform::GetMouseWheel(window));
    dmPlatform::CloseWindow(window);
    dmPlatform::CloseWindow(window);
    ASSERT_EQ(0u, dmPlatform::GetWindowStateParam(window, WINDOW_STATE_OPENED));

    params.m_GraphicsApi = WINDOW_GRAPHICS_API_VULKAN;
    ASSERT_EQ(WINDOW_RESULT_OK, dmPlatform::OpenWindow(window, params));
    ASSERT_EQ(1u, dmPlatform::GetWindowStateParam(window, WINDOW_STATE_OPENED));
    ASSERT_EQ(-1, dmPlatform::GetMouseWheel(window));
    SendMessageW(dmPlatform::GetWindowsHWND(window), WM_MOUSEWHEEL, MAKEWPARAM(0, -30), 0);
    ASSERT_EQ(-2, dmPlatform::GetMouseWheel(window));
    dmPlatform::CloseWindow(window);
    dmPlatform::DeleteWindow(window);
}

// A DPI-unaware caller must get the same physical display density as a per-monitor-aware caller.
TEST(dmPlatform, WindowsDisplayDensityAcrossDpiContexts)
{
    typedef HANDLE (WINAPI* SetThreadDpiContextFn)(HANDLE);
    SetThreadDpiContextFn set_context = (SetThreadDpiContextFn)GetProcAddress(GetModuleHandleW(L"user32.dll"), "SetThreadDpiAwarenessContext");
    if (!set_context)
    {
        SKIP();
    }

    HWindow window = dmPlatform::NewWindow();
    WindowCreateParams params;
    WindowCreateParamsInitialize(&params);
    params.m_GraphicsApi = WINDOW_GRAPHICS_API_DIRECTX;
    params.m_Hidden = true;
    ASSERT_EQ(WINDOW_RESULT_OK, dmPlatform::OpenWindow(window, params));

    MONITORINFOEXW info = {};
    info.cbSize = sizeof(info);
    ASSERT_TRUE(GetMonitorInfoW(MonitorFromWindow(dmPlatform::GetWindowsHWND(window), MONITOR_DEFAULTTOPRIMARY), &info));
    DEVMODEW mode = {};
    mode.dmSize = sizeof(mode);
    ASSERT_TRUE(EnumDisplaySettingsW(info.szDevice, ENUM_CURRENT_SETTINGS, &mode));
    HDC dc = CreateDCW(L"DISPLAY", info.szDevice, 0, 0);
    ASSERT_NE((HDC)0, dc);
    const float expected = dmPlatform::CalculateDisplayDensity(GetDeviceCaps(dc, HORZSIZE), (float)mode.dmPelsWidth);
    DeleteDC(dc);
    EXPECT_EQ(expected, dmPlatform::GetDisplayDensity(window));

    HANDLE previous = set_context((HANDLE)(intptr_t)-1); // DPI_AWARENESS_CONTEXT_UNAWARE
    ASSERT_NE((HANDLE)0, previous);
    const float unaware_density = dmPlatform::GetDisplayDensity(window);
    set_context(previous);
    EXPECT_EQ(expected, unaware_density);
    dmPlatform::DeleteWindow(window);
}

struct ResizeAction
{
    HWindow                   m_Window;
    const WindowCreateParams* m_ReopenParams;
    uint32_t                  m_Callbacks;
};

static void CloseOnResize(void* data, uint32_t, uint32_t)
{
    ResizeAction* action = (ResizeAction*)data;
    if (!action->m_Window || ++action->m_Callbacks != 1)
    {
        return;
    }

    if (action->m_ReopenParams)
    {
        dmPlatform::CloseWindow(action->m_Window);
        ASSERT_EQ(WINDOW_RESULT_OK, dmPlatform::OpenWindow(action->m_Window, *action->m_ReopenParams));
    }
    else
    {
        dmPlatform::DeleteWindow(action->m_Window);
        action->m_Window = 0;
    }
}

// A fullscreen display change can replace its HWND from the resize callback while Win32 is processing the message.
TEST(dmPlatform, WindowsDisplayChangeCanReopenWindow)
{
    WindowCreateParams replacement;
    WindowCreateParamsInitialize(&replacement);
    replacement.m_GraphicsApi = WINDOW_GRAPHICS_API_DIRECTX;
    replacement.m_Hidden = true;
    WindowCreateParams fullscreen = replacement;
    fullscreen.m_Fullscreen = true;
    ResizeAction action = { 0, &replacement, 0 };
    fullscreen.m_ResizeCallback = CloseOnResize;
    fullscreen.m_ResizeCallbackUserData = &action;

    HWindow window = dmPlatform::NewWindow();
    ASSERT_NE((HWindow)0, window);
    ASSERT_EQ(WINDOW_RESULT_OK, dmPlatform::OpenWindow(window, fullscreen));
    HWND original = dmPlatform::GetWindowsHWND(window);
    ASSERT_TRUE(SetWindowPos(original, 0, 0, 0, 64, 64, SWP_NOMOVE | SWP_NOACTIVATE | SWP_NOZORDER));
    action.m_Window = window;
    EXPECT_EQ((LRESULT)0, SendMessageW(original, WM_DISPLAYCHANGE, 32, 0));
    EXPECT_EQ(1u, action.m_Callbacks);
    EXPECT_FALSE(IsWindow(original));
    EXPECT_TRUE(IsWindow(dmPlatform::GetWindowsHWND(window)));
    dmPlatform::DeleteWindow(window);
}

// A synchronous resize may delete the window or reopen the same handle without notifying the replacement.
TEST(dmPlatform, WindowsResizeCallbackCanDeleteOrReopenWindow)
{
    WindowCreateParams params;
    WindowCreateParamsInitialize(&params);
    params.m_GraphicsApi = WINDOW_GRAPHICS_API_DIRECTX;
    params.m_Hidden = true;
    params.m_ResizeCallback = CloseOnResize;
    for (int reopen = 0; reopen <= 1; ++reopen)
    {
        ResizeAction action = { dmPlatform::NewWindow(), reopen ? &params : 0, 0 };
        ASSERT_NE((HWindow)0, action.m_Window);
        params.m_ResizeCallbackUserData = &action;
        ASSERT_EQ(WINDOW_RESULT_OK, dmPlatform::OpenWindow(action.m_Window, params));
        HWND original = dmPlatform::GetWindowsHWND(action.m_Window);
        const uint32_t width = dmPlatform::GetWindowWidth(action.m_Window) + 1;
        dmPlatform::SetWindowSize(action.m_Window, width, dmPlatform::GetWindowHeight(action.m_Window));
        EXPECT_FALSE(IsWindow(original));
        EXPECT_EQ(1u, action.m_Callbacks);
        if (reopen)
        {
            EXPECT_TRUE(IsWindow(dmPlatform::GetWindowsHWND(action.m_Window)));
            dmPlatform::DeleteWindow(action.m_Window);
        }
    }
}

static void CountFocus(void* data, uint32_t focused)
{
    ++((unsigned*)data)[focused];
}

static void ReopenOnFocus(void* data, uint32_t focused)
{
    if (focused)
    {
        HWindow window = (HWindow)data;
        dmPlatform::CloseWindow(window);
        WindowCreateParams replacement;
        WindowCreateParamsInitialize(&replacement);
        replacement.m_GraphicsApi = WINDOW_GRAPHICS_API_DIRECTX;
        replacement.m_Hidden = true;
        ASSERT_EQ(WINDOW_RESULT_OK, dmPlatform::OpenWindow(window, replacement));
    }
}

// A focus callback can replace the window during ShowWindow. The hidden replacement must keep its initial focus state.
TEST(dmPlatform, WindowsShowPreservesHiddenReplacement)
{
    HWindow window = dmPlatform::NewWindow();
    ASSERT_NE((HWindow)0, window);
    WindowCreateParams params;
    WindowCreateParamsInitialize(&params);
    params.m_GraphicsApi = WINDOW_GRAPHICS_API_DIRECTX;
    params.m_Hidden = true;
    params.m_FocusCallback = ReopenOnFocus;
    params.m_FocusCallbackUserData = window;
    ASSERT_EQ(WINDOW_RESULT_OK, dmPlatform::OpenWindow(window, params));
    dmPlatform::PollEvents(window);
    HWND original = dmPlatform::GetWindowsHWND(window);
    dmPlatform::ShowWindow(window);
    HWND replacement = dmPlatform::GetWindowsHWND(window);
    EXPECT_NE(original, replacement);
    EXPECT_TRUE(IsWindow(replacement));
    EXPECT_FALSE(IsWindowVisible(replacement));
    EXPECT_NE(replacement, GetFocus());
    dmPlatform::DeleteWindow(window);
}

// Polling only the main window must deliver secondary focus and recenter its locked cursor.
TEST(dmPlatform, WindowsPollSecondaryWindow)
{
    HWindow main = dmPlatform::NewWindow();
    HWindow second = dmPlatform::NewWindow();
    WindowCreateParams params;
    WindowCreateParamsInitialize(&params);
    params.m_GraphicsApi = WINDOW_GRAPHICS_API_DIRECTX;
    ASSERT_EQ(WINDOW_RESULT_OK, dmPlatform::OpenWindow(main, params));
    unsigned events[2] = {};
    params.m_FocusCallback = CountFocus;
    params.m_FocusCallbackUserData = events;
    ASSERT_EQ(WINDOW_RESULT_OK, dmPlatform::OpenWindow(second, params));
    dmPlatform::ShowWindow(second);
    HWND hwnd = dmPlatform::GetWindowsHWND(second);
    SetFocus(hwnd);
    EXPECT_EQ(0u, events[1]);
    dmPlatform::PollEvents(main);
    EXPECT_EQ(1u, events[1]);

    dmPlatform::SetDeviceState(second, WINDOW_DEVICE_STATE_CURSOR, false);
    RECT client;
    GetClientRect(hwnd, &client);
    POINT center = { client.right / 2, client.bottom / 2 };
    POINT screen = center;
    ClientToScreen(hwnd, &screen);
    BOOL cursor_available = SetCursorPos(screen.x + 10, screen.y);
    SendMessageW(hwnd, WM_MOUSEMOVE, 0, MAKELPARAM(center.x + 10, center.y));
    dmPlatform::PollEvents(main);
    POINT actual = {};
    // Inactive desktops cannot move or read the cursor; the focus assertions above still run.
    if (cursor_available && GetCursorPos(&actual))
    {
        EXPECT_EQ(screen.x, actual.x);
        EXPECT_EQ(screen.y, actual.y);
    }

    dmPlatform::DeleteWindow(second);
    dmPlatform::DeleteWindow(main);
}

// Both live and deferred focus-loss callbacks must see the held inputs even after Win32 releases mouse capture.
TEST(dmPlatform, WindowsFocusLossReportsPressedInput)
{
    HWindow window = dmPlatform::NewWindow();
    WindowCreateParams params;
    WindowCreateParamsInitialize(&params);
    params.m_GraphicsApi = WINDOW_GRAPHICS_API_DIRECTX;
    params.m_FocusCallback = dmWindowTest::FocusLossInput::Record;
    for (int poll_first = 0; poll_first <= 1; ++poll_first)
    {
        dmWindowTest::FocusLossInput observed = { window, 0, 0, 0 };
        params.m_FocusCallbackUserData = &observed;
        ASSERT_EQ(WINDOW_RESULT_OK, dmPlatform::OpenWindow(window, params));
        dmPlatform::ShowWindow(window);
        HWND hwnd = dmPlatform::GetWindowsHWND(window);
        SetFocus(hwnd);
        ASSERT_EQ(hwnd, GetFocus());
        if (poll_first)
        {
            dmPlatform::PollEvents(window);
        }

        SendMessageW(hwnd, WM_KEYDOWN, 'A', 0x001e0001);
        SendMessageW(hwnd, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(10, 10));
        SetFocus(0);
        EXPECT_EQ(poll_first, observed.m_Losses);
        EXPECT_EQ(0, dmPlatform::GetKey(window, dmPlatform::PLATFORM_KEY_A));
        EXPECT_EQ(0, dmPlatform::GetMouseButton(window, 0));
        dmPlatform::PollEvents(window);
        EXPECT_EQ(1, observed.m_Losses);
        EXPECT_EQ(1, observed.m_Key);
        EXPECT_EQ(1, observed.m_Button);
        dmPlatform::CloseWindow(window);
    }

    dmPlatform::DeleteWindow(window);
}

// Capture loss before a modal focus change must leave held buttons visible to the focus callback.
TEST(dmPlatform, WindowsCaptureLossBeforeFocusCallback)
{
    HWindow window = dmPlatform::NewWindow();
    ASSERT_NE((HWindow)0, window);
    WindowCreateParams params;
    WindowCreateParamsInitialize(&params);
    params.m_GraphicsApi = WINDOW_GRAPHICS_API_DIRECTX;
    params.m_FocusCallback = dmWindowTest::FocusLossInput::Record;
    for (int poll_first = 0; poll_first <= 1; ++poll_first)
    {
        dmWindowTest::FocusLossInput observed = { window, 0, 0, 0 };
        params.m_FocusCallbackUserData = &observed;
        ASSERT_EQ(WINDOW_RESULT_OK, dmPlatform::OpenWindow(window, params));
        dmPlatform::ShowWindow(window);
        HWND hwnd = dmPlatform::GetWindowsHWND(window);
        SetFocus(hwnd);
        ASSERT_EQ(hwnd, GetFocus());
        if (poll_first)
        {
            dmPlatform::PollEvents(window);
        }

        SendMessageW(hwnd, WM_KEYDOWN, 'A', 0x001e0001);
        SendMessageW(hwnd, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(10, 10));
        ASSERT_EQ(hwnd, GetCapture());
        ASSERT_TRUE(ReleaseCapture());
        EXPECT_EQ(1, dmPlatform::GetMouseButton(window, 0));
        SetFocus(0);
        dmPlatform::PollEvents(window);
        EXPECT_EQ(1, observed.m_Losses);
        EXPECT_EQ(1, observed.m_Key);
        EXPECT_EQ(1, observed.m_Button);
        EXPECT_EQ(0, dmPlatform::GetMouseButton(window, 0));
        dmPlatform::CloseWindow(window);
    }

    dmPlatform::DeleteWindow(window);
}

static LRESULT CALLBACK CloseOnCaptureChange(HWND hwnd, UINT message, WPARAM wp, LPARAM lp)
{
    if (message == WM_CAPTURECHANGED && lp)
    {
        SendMessageW((HWND)lp, WM_CLOSE, 0, 0);
    }

    return DefWindowProcW(hwnd, message, wp, lp);
}

static int ReopenOnClose(void* data)
{
    HWindow window = (HWindow)data;
    WindowCreateParams params;
    WindowCreateParamsInitialize(&params);
    params.m_GraphicsApi = WINDOW_GRAPHICS_API_DIRECTX;
    params.m_Hidden = true;
    dmPlatform::CloseWindow(window);
    EXPECT_EQ(WINDOW_RESULT_OK, dmPlatform::OpenWindow(window, params));
    return 0;
}

// The previous capture owner can reopen the game during SetCapture. Its replacement must start with no click.
TEST(dmPlatform, WindowsCaptureChangeCanReopenWindow)
{
    HWindow window = dmPlatform::NewWindow();
    WindowCreateParams params;
    WindowCreateParamsInitialize(&params);
    params.m_GraphicsApi = WINDOW_GRAPHICS_API_DIRECTX;
    params.m_Hidden = true;
    params.m_CloseCallback = ReopenOnClose;
    params.m_CloseCallbackUserData = window;
    ASSERT_EQ(WINDOW_RESULT_OK, dmPlatform::OpenWindow(window, params));
    HWND original = dmPlatform::GetWindowsHWND(window);
    HWND helper = CreateWindowW(L"STATIC", L"", WS_POPUP, 0, 0, 1, 1, 0, 0, GetModuleHandleW(0), 0);
    ASSERT_NE((HWND)0, helper);
    LONG_PTR previous = SetWindowLongPtrW(helper, GWLP_WNDPROC, (LONG_PTR)CloseOnCaptureChange);
    ASSERT_NE((LONG_PTR)0, previous);
    SetCapture(helper);
    ASSERT_EQ(helper, GetCapture());
    SendMessageW(original, WM_LBUTTONDOWN, MK_LBUTTON, 0);
    EXPECT_FALSE(IsWindow(original));
    EXPECT_TRUE(IsWindow(dmPlatform::GetWindowsHWND(window)));
    EXPECT_EQ(0, dmPlatform::GetMouseButton(window, dmPlatform::PLATFORM_MOUSE_BUTTON_LEFT));
    SetWindowLongPtrW(helper, GWLP_WNDPROC, previous);
    DestroyWindow(helper);
    dmPlatform::DeleteWindow(window);
}

static LRESULT CALLBACK ReopenOnCaptureRelease(HWND hwnd, UINT message, WPARAM wp, LPARAM lp)
{
    WNDPROC original = (WNDPROC)GetClassLongPtrW(hwnd, GCLP_WNDPROC);
    if (message == WM_CAPTURECHANGED && !lp)
    {
        HWindow window = (HWindow)GetWindowLongPtrW(hwnd, GWLP_USERDATA);
        SetWindowLongPtrW(hwnd, GWLP_WNDPROC, (LONG_PTR)original);
        dmPlatform::RequestClose(window);
        // Model a separate capture loss on the new HWND before the first focus handler returns.
        SendMessageW(dmPlatform::GetWindowsHWND(window), WM_CAPTURECHANGED, 0, 0);
        return 0;
    }

    return CallWindowProcW(original, hwnd, message, wp, lp);
}

// Releasing a drag during focus loss must leave the reopened window's pending button reset intact.
TEST(dmPlatform, WindowsFocusLossCanReopenOnCaptureRelease)
{
    HWindow window = dmPlatform::NewWindow();
    WindowCreateParams params;
    WindowCreateParamsInitialize(&params);
    params.m_GraphicsApi = WINDOW_GRAPHICS_API_DIRECTX;
    params.m_Hidden = true;
    params.m_CloseCallback = ReopenOnClose;
    params.m_CloseCallbackUserData = window;
    ASSERT_EQ(WINDOW_RESULT_OK, dmPlatform::OpenWindow(window, params));
    HWND original = dmPlatform::GetWindowsHWND(window);
    SendMessageW(original, WM_LBUTTONDOWN, MK_LBUTTON, 0);
    ASSERT_EQ(original, GetCapture());
    ASSERT_NE((LONG_PTR)0, SetWindowLongPtrW(original, GWLP_WNDPROC, (LONG_PTR)ReopenOnCaptureRelease));
    SendMessageW(original, WM_KILLFOCUS, 0, 0);
    EXPECT_FALSE(IsWindow(original));
    EXPECT_TRUE(IsWindow(dmPlatform::GetWindowsHWND(window)));
    EXPECT_TRUE(window->m_PendingButtonReset);
    dmPlatform::DeleteWindow(window);
}

// Capture loss without a focus change must clear stale held buttons by the end of the poll.
TEST(dmPlatform, WindowsCaptureLossClearsButtons)
{
    HWindow window = dmPlatform::NewWindow();
    ASSERT_NE((HWindow)0, window);
    WindowCreateParams params;
    WindowCreateParamsInitialize(&params);
    params.m_GraphicsApi = WINDOW_GRAPHICS_API_DIRECTX;
    ASSERT_EQ(WINDOW_RESULT_OK, dmPlatform::OpenWindow(window, params));
    dmPlatform::ShowWindow(window);
    HWND hwnd = dmPlatform::GetWindowsHWND(window);
    SetFocus(hwnd);
    dmPlatform::PollEvents(window);
    SendMessageW(hwnd, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(10, 10));
    ASSERT_EQ(hwnd, GetCapture());
    ASSERT_TRUE(ReleaseCapture());
    EXPECT_EQ(1, dmPlatform::GetMouseButton(window, 0));
    dmPlatform::PollEvents(window);
    EXPECT_EQ(0, dmPlatform::GetMouseButton(window, 0));

    SendMessageW(hwnd, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(10, 10));
    ASSERT_TRUE(ReleaseCapture());
    SendMessageW(hwnd, WM_RBUTTONDOWN, MK_RBUTTON, MAKELPARAM(10, 10));
    EXPECT_EQ(0, dmPlatform::GetMouseButton(window, 0));
    EXPECT_EQ(1, dmPlatform::GetMouseButton(window, 1));
    SendMessageW(hwnd, WM_RBUTTONUP, 0, MAKELPARAM(10, 10));
    dmPlatform::DeleteWindow(window);
}

// Returning capture from a native child must preserve a held drag and discard changes handled by the child.
TEST(dmPlatform, WindowsCaptureReturnDuringDrag)
{
    HWindow window = dmPlatform::NewWindow();
    WindowCreateParams params;
    WindowCreateParamsInitialize(&params);
    params.m_GraphicsApi = WINDOW_GRAPHICS_API_DIRECTX;
    ASSERT_EQ(WINDOW_RESULT_OK, dmPlatform::OpenWindow(window, params));
    dmPlatform::ShowWindow(window);
    HWND hwnd = dmPlatform::GetWindowsHWND(window);
    HWND child = CreateWindowW(L"STATIC", L"", WS_CHILD, 0, 0, 40, 20, hwnd, 0, GetModuleHandleW(0), 0);
    ASSERT_NE((HWND)0, child);
    SetFocus(hwnd);
    dmPlatform::PollEvents(window);

    SendMessageW(hwnd, WM_LBUTTONDOWN, MK_LBUTTON, 0);
    ASSERT_EQ(hwnd, SetCapture(child));
    ASSERT_EQ(child, SetCapture(hwnd));
    ASSERT_TRUE(PostMessageW(hwnd, WM_RBUTTONDOWN, MK_LBUTTON | MK_RBUTTON, 0));
    ASSERT_TRUE(PostMessageW(hwnd, WM_RBUTTONUP, MK_LBUTTON, 0));
    dmPlatform::PollEvents(window);
    EXPECT_EQ(hwnd, GetCapture());
    EXPECT_EQ(1, dmPlatform::GetMouseButton(window, dmPlatform::PLATFORM_MOUSE_BUTTON_LEFT));
    EXPECT_EQ(0, dmPlatform::GetMouseButton(window, dmPlatform::PLATFORM_MOUSE_BUTTON_RIGHT));

    // The child receives the left release and the first side-button press. The game receives the other release.
    BYTE saved[256], state[256];
    ASSERT_TRUE(GetKeyboardState(saved));
    memcpy(state, saved, sizeof(state));
    state[VK_XBUTTON2] = 0x80;
    ASSERT_TRUE(SetKeyboardState(state));
    SendMessageW(hwnd, WM_XBUTTONDOWN, MAKEWPARAM(MK_LBUTTON | MK_XBUTTON2, XBUTTON2), 0);
    ASSERT_EQ(hwnd, SetCapture(child));
    SendMessageW(child, WM_LBUTTONUP, MK_XBUTTON2, 0);
    SendMessageW(child, WM_XBUTTONDOWN, MAKEWPARAM(MK_XBUTTON1 | MK_XBUTTON2, XBUTTON1), 0);
    ASSERT_EQ(child, SetCapture(hwnd));
    dmPlatform::PollEvents(window);
    state[VK_XBUTTON2] = 0;
    ASSERT_TRUE(SetKeyboardState(state));
    ASSERT_TRUE(PostMessageW(hwnd, WM_XBUTTONUP, MAKEWPARAM(MK_XBUTTON1, XBUTTON2), 0));
    dmPlatform::PollEvents(window);
    EXPECT_EQ((HWND)0, GetCapture());
    EXPECT_EQ(0, dmPlatform::GetMouseButton(window, dmPlatform::PLATFORM_MOUSE_BUTTON_LEFT));
    EXPECT_EQ(0, dmPlatform::GetMouseButton(window, dmPlatform::PLATFORM_MOUSE_BUTTON_4));
    EXPECT_EQ(0, dmPlatform::GetMouseButton(window, dmPlatform::PLATFORM_MOUSE_BUTTON_5));
    EXPECT_TRUE(SetKeyboardState(saved));
    dmPlatform::DeleteWindow(window);
}

// A drag survives capture by a child, an owned popup or an unowned helper until the final button-up.
TEST(dmPlatform, WindowsCaptureHeldAcrossPoll)
{
    HWindow window = dmPlatform::NewWindow();
    WindowCreateParams params;
    WindowCreateParamsInitialize(&params);
    params.m_GraphicsApi = WINDOW_GRAPHICS_API_DIRECTX;
    ASSERT_EQ(WINDOW_RESULT_OK, dmPlatform::OpenWindow(window, params));
    dmPlatform::ShowWindow(window);
    HWND hwnd = dmPlatform::GetWindowsHWND(window);
    SetFocus(hwnd);
    dmPlatform::PollEvents(window);

    BYTE saved[256], state[256];
    ASSERT_TRUE(GetKeyboardState(saved));
    memcpy(state, saved, sizeof(state));
    int left_key = GetSystemMetrics(SM_SWAPBUTTON) ? VK_RBUTTON : VK_LBUTTON;
    struct CaptureTarget
    {
        DWORD m_Style;
        HWND  m_Parent;
    };
    const CaptureTarget targets[] = { { WS_CHILD, hwnd }, { WS_POPUP, hwnd }, { WS_POPUP, 0 } };
    for (unsigned i = 0; i < DM_ARRAY_SIZE(targets); ++i)
    {
        HWND target = CreateWindowExW(WS_EX_NOACTIVATE, L"STATIC", L"", targets[i].m_Style, 0, 0, 40, 20, targets[i].m_Parent, 0, GetModuleHandleW(0), 0);
        ASSERT_NE((HWND)0, target);
        state[left_key] = 0x80;
        ASSERT_TRUE(SetKeyboardState(state));
        SendMessageW(hwnd, WM_LBUTTONDOWN, MK_LBUTTON, 0);
        ASSERT_EQ(hwnd, SetCapture(target));
        dmPlatform::PollEvents(window);
        EXPECT_EQ(hwnd, GetFocus());
        EXPECT_EQ(target, GetCapture());
        EXPECT_EQ(1, dmPlatform::GetMouseButton(window, dmPlatform::PLATFORM_MOUSE_BUTTON_LEFT));

        ASSERT_EQ(target, SetCapture(hwnd));
        SendMessageW(hwnd, WM_MOUSEMOVE, MK_LBUTTON, 0);
        dmPlatform::PollEvents(window);
        EXPECT_EQ(1, dmPlatform::GetMouseButton(window, dmPlatform::PLATFORM_MOUSE_BUTTON_LEFT));

        state[left_key] = 0;
        ASSERT_TRUE(SetKeyboardState(state));
        SendMessageW(hwnd, WM_LBUTTONUP, 0, 0);
        dmPlatform::PollEvents(window);
        EXPECT_EQ(0, dmPlatform::GetMouseButton(window, dmPlatform::PLATFORM_MOUSE_BUTTON_LEFT));
        EXPECT_EQ((HWND)0, GetCapture());
        DestroyWindow(target);
    }

    EXPECT_TRUE(SetKeyboardState(saved));
    dmPlatform::DeleteWindow(window);
}

// Polling must discard a release handled by a child even when that child keeps capture.
TEST(dmPlatform, WindowsCaptureReleaseInChildAcrossPoll)
{
    HWindow window = dmPlatform::NewWindow();
    WindowCreateParams params;
    WindowCreateParamsInitialize(&params);
    params.m_GraphicsApi = WINDOW_GRAPHICS_API_DIRECTX;
    ASSERT_EQ(WINDOW_RESULT_OK, dmPlatform::OpenWindow(window, params));
    dmPlatform::ShowWindow(window);
    HWND hwnd = dmPlatform::GetWindowsHWND(window);
    HWND child = CreateWindowW(L"STATIC", L"", WS_CHILD, 0, 0, 40, 20, hwnd, 0, GetModuleHandleW(0), 0);
    ASSERT_NE((HWND)0, child);
    SetFocus(hwnd);
    dmPlatform::PollEvents(window);

    BYTE saved[256], state[256];
    ASSERT_TRUE(GetKeyboardState(saved));
    memcpy(state, saved, sizeof(state));
    int left_key = GetSystemMetrics(SM_SWAPBUTTON) ? VK_RBUTTON : VK_LBUTTON;
    state[left_key] = 0x80;
    ASSERT_TRUE(SetKeyboardState(state));
    SendMessageW(hwnd, WM_LBUTTONDOWN, MK_LBUTTON, 0);
    ASSERT_EQ(hwnd, SetCapture(child));
    SendMessageW(child, WM_LBUTTONUP, 0, 0);
    state[left_key] = 0;
    ASSERT_TRUE(SetKeyboardState(state));
    dmPlatform::PollEvents(window);
    EXPECT_EQ(child, GetCapture());
    EXPECT_EQ(0, dmPlatform::GetMouseButton(window, dmPlatform::PLATFORM_MOUSE_BUTTON_LEFT));

    EXPECT_TRUE(SetKeyboardState(saved));
    dmPlatform::DeleteWindow(window);
}

// Returning capture without another button message must retain a held drag or clear a child-handled release.
TEST(dmPlatform, WindowsCaptureReturnWithoutButtonMessage)
{
    HWindow window = dmPlatform::NewWindow();
    WindowCreateParams params;
    WindowCreateParamsInitialize(&params);
    params.m_GraphicsApi = WINDOW_GRAPHICS_API_DIRECTX;
    ASSERT_EQ(WINDOW_RESULT_OK, dmPlatform::OpenWindow(window, params));
    dmPlatform::ShowWindow(window);
    HWND hwnd = dmPlatform::GetWindowsHWND(window);
    HWND child = CreateWindowW(L"STATIC", L"", WS_CHILD, 0, 0, 40, 20, hwnd, 0, GetModuleHandleW(0), 0);
    ASSERT_NE((HWND)0, child);
    SetFocus(hwnd);
    dmPlatform::PollEvents(window);

    BYTE saved[256], state[256];
    ASSERT_TRUE(GetKeyboardState(saved));
    memcpy(state, saved, sizeof(state));
    int left_key = GetSystemMetrics(SM_SWAPBUTTON) ? VK_RBUTTON : VK_LBUTTON;
    state[left_key] = 0x80;
    ASSERT_TRUE(SetKeyboardState(state));
    SendMessageW(hwnd, WM_LBUTTONDOWN, MK_LBUTTON, 0);
    ASSERT_EQ(hwnd, SetCapture(child));
    ASSERT_EQ(child, SetCapture(hwnd));
    dmPlatform::PollEvents(window);
    EXPECT_EQ(hwnd, GetCapture());
    EXPECT_EQ(1, dmPlatform::GetMouseButton(window, dmPlatform::PLATFORM_MOUSE_BUTTON_LEFT));

    ASSERT_EQ(hwnd, SetCapture(child));
    SendMessageW(child, WM_LBUTTONUP, 0, 0);
    state[left_key] = 0;
    ASSERT_TRUE(SetKeyboardState(state));
    ASSERT_EQ(child, SetCapture(hwnd));
    dmPlatform::PollEvents(window);
    EXPECT_EQ(hwnd, GetCapture());
    EXPECT_EQ(0, dmPlatform::GetMouseButton(window, dmPlatform::PLATFORM_MOUSE_BUTTON_LEFT));
    EXPECT_TRUE(SetKeyboardState(saved));
    ASSERT_TRUE(ReleaseCapture());
    dmPlatform::DeleteWindow(window);
}

// Polling must leave capture acquired by native code alone after the game's button capture ends.
TEST(dmPlatform, WindowsNativeCaptureSurvivesButtonReset)
{
    HWindow window = dmPlatform::NewWindow();
    WindowCreateParams params;
    WindowCreateParamsInitialize(&params);
    params.m_GraphicsApi = WINDOW_GRAPHICS_API_DIRECTX;
    ASSERT_EQ(WINDOW_RESULT_OK, dmPlatform::OpenWindow(window, params));
    dmPlatform::ShowWindow(window);
    HWND hwnd = dmPlatform::GetWindowsHWND(window);
    HWND child = CreateWindowW(L"STATIC", L"", WS_CHILD, 0, 0, 40, 20, hwnd, 0, GetModuleHandleW(0), 0);
    ASSERT_NE((HWND)0, child);
    SetFocus(hwnd);
    dmPlatform::PollEvents(window);

    SendMessageW(hwnd, WM_LBUTTONDOWN, MK_LBUTTON, 0);
    SendMessageW(hwnd, WM_LBUTTONUP, 0, 0);
    ASSERT_EQ((HWND)0, GetCapture());
    ASSERT_EQ((HWND)0, SetCapture(hwnd));
    dmPlatform::PollEvents(window);
    EXPECT_EQ(hwnd, GetCapture());
    EXPECT_EQ(0, dmPlatform::GetMouseButton(window, dmPlatform::PLATFORM_MOUSE_BUTTON_LEFT));

    ASSERT_EQ(hwnd, SetCapture(child));
    ASSERT_EQ(child, SetCapture(hwnd));
    dmPlatform::PollEvents(window);
    EXPECT_EQ(hwnd, GetCapture());
    EXPECT_EQ(0, dmPlatform::GetMouseButton(window, dmPlatform::PLATFORM_MOUSE_BUTTON_LEFT));
    ASSERT_TRUE(ReleaseCapture());

    BYTE saved[256], state[256];
    ASSERT_TRUE(GetKeyboardState(saved));
    memcpy(state, saved, sizeof(state));
    int left_key = GetSystemMetrics(SM_SWAPBUTTON) ? VK_RBUTTON : VK_LBUTTON;
    state[left_key] = 0x80;
    ASSERT_TRUE(SetKeyboardState(state));
    SendMessageW(hwnd, WM_LBUTTONDOWN, MK_LBUTTON, 0);
    ASSERT_EQ(hwnd, SetCapture(child));
    SendMessageW(child, WM_LBUTTONUP, 0, 0);
    state[left_key] = 0;
    ASSERT_TRUE(SetKeyboardState(state));
    dmPlatform::PollEvents(window);
    EXPECT_EQ(0, dmPlatform::GetMouseButton(window, dmPlatform::PLATFORM_MOUSE_BUTTON_LEFT));
    ASSERT_TRUE(ReleaseCapture());
    ASSERT_EQ((HWND)0, SetCapture(hwnd));
    dmPlatform::PollEvents(window);
    EXPECT_EQ(hwnd, GetCapture());
    ASSERT_TRUE(ReleaseCapture());

    // The game window can already be captured by native code before its button events.
    ASSERT_EQ((HWND)0, SetCapture(hwnd));
    state[left_key] = 0x80;
    ASSERT_TRUE(SetKeyboardState(state));
    SendMessageW(hwnd, WM_LBUTTONDOWN, MK_LBUTTON, 0);
    state[left_key] = 0;
    ASSERT_TRUE(SetKeyboardState(state));
    SendMessageW(hwnd, WM_LBUTTONUP, 0, 0);
    EXPECT_EQ(hwnd, GetCapture());
    EXPECT_EQ(0, dmPlatform::GetMouseButton(window, dmPlatform::PLATFORM_MOUSE_BUTTON_LEFT));

    state[left_key] = 0x80;
    ASSERT_TRUE(SetKeyboardState(state));
    SendMessageW(hwnd, WM_LBUTTONDOWN, MK_LBUTTON, 0);
    ASSERT_EQ(hwnd, SetCapture(child));
    SendMessageW(child, WM_LBUTTONUP, 0, 0);
    state[left_key] = 0;
    ASSERT_TRUE(SetKeyboardState(state));
    ASSERT_EQ(child, SetCapture(hwnd));
    dmPlatform::PollEvents(window);
    EXPECT_EQ(hwnd, GetCapture());
    EXPECT_EQ(0, dmPlatform::GetMouseButton(window, dmPlatform::PLATFORM_MOUSE_BUTTON_LEFT));
    EXPECT_TRUE(SetKeyboardState(saved));
    ASSERT_TRUE(ReleaseCapture());
    dmPlatform::DeleteWindow(window);
}

static void RecordFocusEvent(void* data, uint32_t focused)
{
    ((dmArray<uint32_t>*)data)->Push(focused);
}

// Losing focus before the first poll must deliver the gain and loss in order after graphics startup.
TEST(dmPlatform, WindowsFocusLostBeforeFirstPoll)
{
    HWindow window = dmPlatform::NewWindow();
    WindowCreateParams params;
    WindowCreateParamsInitialize(&params);
    params.m_GraphicsApi = WINDOW_GRAPHICS_API_DIRECTX;
    dmArray<uint32_t> events;
    events.SetCapacity(4);
    params.m_FocusCallbackUserData = &events;
    params.m_FocusCallback = RecordFocusEvent;
    ASSERT_EQ(WINDOW_RESULT_OK, dmPlatform::OpenWindow(window, params));
    dmPlatform::ShowWindow(window);
    HWND hwnd = dmPlatform::GetWindowsHWND(window);
    SetFocus(hwnd);
    ASSERT_EQ(hwnd, GetFocus());
    SetFocus(0);
    ASSERT_EQ(0u, events.Size());
    dmPlatform::PollEvents(window);
    ASSERT_EQ(2u, events.Size());
    EXPECT_EQ(1u, events[0]);
    EXPECT_EQ(0u, events[1]);
    dmPlatform::DeleteWindow(window);
}

static void CheckNativeReshow(HWND hwnd)
{
    ::ShowWindow(hwnd, SW_SHOW);
    EXPECT_TRUE(IsWindowVisible(hwnd));
    EXPECT_FALSE(IsIconic(hwnd));
    EXPECT_FALSE(IsZoomed(hwnd));
}

// Hidden and initially visible opens must both defer startup focus until the first poll.
TEST(dmPlatform, WindowsStartupVisibilityAndFocus)
{
    HWindow window = dmPlatform::NewWindow();
    ASSERT_NE((HWindow)0, window);
    WindowCreateParams params;
    WindowCreateParamsInitialize(&params);
    params.m_GraphicsApi = WINDOW_GRAPHICS_API_DIRECTX;
    params.m_FocusCallback = CountFocus;
    for (int cycle = 0; cycle < 2; ++cycle)
    {
        unsigned events[2] = {};
        params.m_Hidden = cycle == 0;
        params.m_FocusCallbackUserData = events;
        ASSERT_EQ(WINDOW_RESULT_OK, dmPlatform::OpenWindow(window, params));
        HWND hwnd = dmPlatform::GetWindowsHWND(window);
        if (params.m_Hidden)
        {
            ASSERT_FALSE(IsWindowVisible(hwnd));
            dmPlatform::ShowWindow(window);
        }

        ASSERT_TRUE(IsWindowVisible(hwnd));
        ASSERT_EQ(0u, events[1]);
        dmPlatform::PollEvents(window);
        dmPlatform::PollEvents(window);
        ASSERT_EQ(0u, events[0]);
        SetFocus(hwnd);
        ASSERT_EQ(hwnd, GetFocus());
        ASSERT_EQ(1u, events[1]);
        SetFocus(0);
        ASSERT_EQ(1u, events[0]);
        CheckNativeReshow(hwnd);
        dmPlatform::CloseWindow(window);
    }

    dmPlatform::DeleteWindow(window);
}

// An initially visible window must honor focus-on-show without an extra show call.
TEST(dmPlatform, WindowsStartupWithoutFocus)
{
    HWindow window = dmPlatform::NewWindow();
    unsigned events[2] = {};
    WindowCreateParams params;
    WindowCreateParamsInitialize(&params);
    params.m_GraphicsApi = WINDOW_GRAPHICS_API_DIRECTX;
    params.m_FocusOnShow = false;
    params.m_FocusCallback = CountFocus;
    params.m_FocusCallbackUserData = events;
    ASSERT_EQ(WINDOW_RESULT_OK, dmPlatform::OpenWindow(window, params));
    HWND hwnd = dmPlatform::GetWindowsHWND(window);
    dmPlatform::PollEvents(window);
    EXPECT_TRUE(IsWindowVisible(hwnd));
    EXPECT_NE(hwnd, GetFocus());
    EXPECT_EQ(0u, events[0]);
    EXPECT_EQ(0u, events[1]);
    CheckNativeReshow(hwnd);
    dmPlatform::DeleteWindow(window);
}

// A launcher's show command must be consumed before a later native show on the visible game window.
TEST(dmPlatform, WindowsProcessStartupShowCommands)
{
    WCHAR executable[32768];
    DWORD length = GetModuleFileNameW(0, executable, ARRAYSIZE(executable));
    ASSERT_GT(length, 0u);
    ASSERT_LT(length, ARRAYSIZE(executable));

    const WORD show_commands[] = { SW_HIDE, SW_SHOWMINIMIZED, SW_SHOWMAXIMIZED };
    for (WORD show_command : show_commands)
    {
        WCHAR commands[][128] = {
            L"test_platform_win32 --test-filter dmPlatform.WindowsStartupVisibilityAndFocus",
            L"test_platform_win32 --test-filter dmPlatform.WindowsStartupWithoutFocus",
        };
        STARTUPINFOW startup = { sizeof(startup) };
        startup.dwFlags = STARTF_USESHOWWINDOW;
        startup.wShowWindow = show_command;
        for (unsigned i = 0; i < ARRAYSIZE(commands); ++i)
        {
            PROCESS_INFORMATION process = {};
            ASSERT_TRUE(CreateProcessW(executable, commands[i], 0, 0, FALSE, 0, 0, 0, &startup, &process));
            CloseHandle(process.hThread);
            EXPECT_EQ((DWORD)WAIT_OBJECT_0, WaitForSingleObject(process.hProcess, INFINITE));
            DWORD exit_code = 0;
            EXPECT_TRUE(GetExitCodeProcess(process.hProcess, &exit_code));
            CloseHandle(process.hProcess);
            EXPECT_EQ(0u, exit_code);
        }
    }
}

// Re-showing a covered game with focus on show disabled must raise it while the cover keeps keyboard focus.
TEST(dmPlatform, WindowsShowWithoutFocusRaisesWindow)
{
    HWindow window = dmPlatform::NewWindow();
    WindowCreateParams params;
    WindowCreateParamsInitialize(&params);
    params.m_GraphicsApi = WINDOW_GRAPHICS_API_DIRECTX;
    params.m_FocusOnShow = false;
    ASSERT_EQ(WINDOW_RESULT_OK, dmPlatform::OpenWindow(window, params));
    dmPlatform::ShowWindow(window);
    HWND hwnd = dmPlatform::GetWindowsHWND(window);
    HWND cover = CreateWindowExW(WS_EX_TOOLWINDOW, L"STATIC", L"", WS_POPUP | WS_VISIBLE,
                                 0, 0, 64, 64, 0, 0, GetModuleHandleW(0), 0);
    ASSERT_NE((HWND)0, cover);
    SetActiveWindow(cover);
    SetFocus(cover);
    ASSERT_EQ(cover, GetFocus());

    for (int hide = 0; hide <= 1; ++hide)
    {
        if (hide)
        {
            dmPlatform::HideWindow(window);
        }

        ASSERT_TRUE(SetWindowPos(hwnd, cover, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE));
        dmPlatform::ShowWindow(window);
        HWND above = GetWindow(cover, GW_HWNDPREV);
        while (above && above != hwnd)
        {
            above = GetWindow(above, GW_HWNDPREV);
        }

        EXPECT_EQ(hwnd, above);
        EXPECT_TRUE(IsWindowVisible(hwnd));
        EXPECT_EQ(cover, GetFocus());
    }

    DestroyWindow(cover);
    dmPlatform::DeleteWindow(window);
}

// Showing an already-visible player should take keyboard focus from a child only when focus on show is enabled.
TEST(dmPlatform, WindowsShowWithFocusedChild)
{
    HWindow window = dmPlatform::NewWindow();
    ASSERT_NE((HWindow)0, window);
    WindowCreateParams params;
    WindowCreateParamsInitialize(&params);
    params.m_GraphicsApi = WINDOW_GRAPHICS_API_DIRECTX;
    for (int focus_on_show = 0; focus_on_show <= 1; ++focus_on_show)
    {
        params.m_FocusOnShow = focus_on_show;
        ASSERT_EQ(WINDOW_RESULT_OK, dmPlatform::OpenWindow(window, params));
        dmPlatform::ShowWindow(window);
        HWND hwnd = dmPlatform::GetWindowsHWND(window);
        HWND child = CreateWindowW(L"EDIT", L"", WS_CHILD | WS_VISIBLE, 0, 0, 40, 20, hwnd, 0, GetModuleHandleW(0), 0);
        ASSERT_NE((HWND)0, child);
        SetFocus(child);
        ASSERT_EQ(child, GetFocus());

        dmPlatform::ShowWindow(window);
        EXPECT_EQ(focus_on_show ? hwnd : child, GetFocus());
        dmPlatform::CloseWindow(window);
    }

    dmPlatform::DeleteWindow(window);
}

// Child focus releases an active game drag and preserves native capture even before the next poll.
TEST(dmPlatform, WindowsMouseCaptureOnChildFocus)
{
    HWindow window = dmPlatform::NewWindow();
    WindowCreateParams params;
    WindowCreateParamsInitialize(&params);
    params.m_GraphicsApi = WINDOW_GRAPHICS_API_DIRECTX;
    ASSERT_EQ(WINDOW_RESULT_OK, dmPlatform::OpenWindow(window, params));
    dmPlatform::ShowWindow(window);
    HWND hwnd = dmPlatform::GetWindowsHWND(window);
    HWND child = CreateWindowW(L"EDIT", L"", WS_CHILD | WS_VISIBLE, 0, 0, 40, 20, hwnd, 0, GetModuleHandleW(0), 0);
    ASSERT_NE((HWND)0, child);
    SetFocus(hwnd);
    dmPlatform::PollEvents(window);

    SendMessageW(hwnd, WM_LBUTTONDOWN, MK_LBUTTON, 0);
    ASSERT_EQ(hwnd, GetCapture());
    ASSERT_EQ(hwnd, SetFocus(child));
    EXPECT_EQ((HWND)0, GetCapture());
    EXPECT_EQ(0, dmPlatform::GetMouseButton(window, dmPlatform::PLATFORM_MOUSE_BUTTON_LEFT));

    ASSERT_EQ(child, SetFocus(hwnd));
    ASSERT_EQ((HWND)0, SetCapture(hwnd));
    ASSERT_EQ(hwnd, SetFocus(child));
    EXPECT_EQ(hwnd, GetCapture());
    dmPlatform::PollEvents(window);
    EXPECT_EQ(hwnd, GetCapture());

    ASSERT_TRUE(ReleaseCapture());
    BYTE saved[256], state[256];
    ASSERT_TRUE(GetKeyboardState(saved));
    memcpy(state, saved, sizeof(state));
    int left_key = GetSystemMetrics(SM_SWAPBUTTON) ? VK_RBUTTON : VK_LBUTTON;
    for (int released_in_child = 0; released_in_child <= 1; ++released_in_child)
    {
        ASSERT_EQ(child, SetFocus(hwnd));
        state[left_key] = 0x80;
        ASSERT_TRUE(SetKeyboardState(state));
        SendMessageW(hwnd, WM_LBUTTONDOWN, MK_LBUTTON, 0);
        ASSERT_EQ(hwnd, SetCapture(child));
        if (released_in_child)
        {
            state[left_key] = 0;
            ASSERT_TRUE(SetKeyboardState(state));
            SendMessageW(child, WM_LBUTTONUP, 0, 0);
            ReleaseCapture();
        }

        ASSERT_EQ(released_in_child ? (HWND)0 : child, SetCapture(hwnd));
        ASSERT_EQ(hwnd, SetFocus(child));
        HWND expected = released_in_child ? hwnd : 0;
        EXPECT_EQ(expected, GetCapture());
        EXPECT_EQ(0, dmPlatform::GetMouseButton(window, dmPlatform::PLATFORM_MOUSE_BUTTON_LEFT));
        dmPlatform::PollEvents(window);
        EXPECT_EQ(expected, GetCapture());
    }

    ReleaseCapture();
    EXPECT_TRUE(SetKeyboardState(saved));
    dmPlatform::DeleteWindow(window);
}

// A focused native child shares the game's cursor lock, including when focus leaves or returns directly to the child.
TEST(dmPlatform, WindowsCursorLockWithFocusedChild)
{
    HWindow window = dmPlatform::NewWindow();
    WindowCreateParams params;
    WindowCreateParamsInitialize(&params);
    params.m_GraphicsApi = WINDOW_GRAPHICS_API_DIRECTX;
    ASSERT_EQ(WINDOW_RESULT_OK, dmPlatform::OpenWindow(window, params));
    dmPlatform::ShowWindow(window);
    HWND hwnd = dmPlatform::GetWindowsHWND(window);
    HWND child = CreateWindowW(L"EDIT", L"", WS_CHILD | WS_VISIBLE, 0, 0, 40, 20, hwnd, 0, GetModuleHandleW(0), 0);
    ASSERT_TRUE(child);
    SetFocus(child);
    ASSERT_EQ(child, GetFocus());
    dmPlatform::SetDeviceState(window, WINDOW_DEVICE_STATE_CURSOR, false);
    RECT client, clip;
    GetClientRect(hwnd, &client);
    MapWindowPoints(hwnd, 0, (POINT*)&client, 2);
    GetClipCursor(&clip);
    EXPECT_TRUE(EqualRect(&client, &clip));
    SetFocus(hwnd);
    SetFocus(child);
    EXPECT_TRUE(window->m_CursorCaptured);
    SetFocus(0);
    dmPlatform::PollEvents(window);
    EXPECT_FALSE(window->m_CursorCaptured);
    GetClipCursor(&clip);
    EXPECT_FALSE(EqualRect(&client, &clip));
    SetFocus(child);
    dmPlatform::PollEvents(window);
    GetClipCursor(&clip);
    EXPECT_TRUE(EqualRect(&client, &clip));
    dmPlatform::DeleteWindow(window);
}

struct RestoreFocusState
{
    HWindow m_Window;
    int     m_Iconified;
};

static void ReadIconifiedOnFocusGain(void* data, uint32_t focused)
{
    RestoreFocusState* state = (RestoreFocusState*)data;
    if (focused && state->m_Iconified < 0)
    {
        state->m_Iconified = (int)WindowGetStateParam(state->m_Window, WINDOW_STATE_ICONIFIED);
    }
}

// A restored window must report its live state during focus gain, before Win32 sends WM_SIZE.
TEST(dmPlatform, WindowsRestoredStateDuringFocusGain)
{
    RestoreFocusState state = { dmPlatform::NewWindow(), -1 };
    WindowCreateParams params;
    WindowCreateParamsInitialize(&params);
    params.m_GraphicsApi = WINDOW_GRAPHICS_API_DIRECTX;
    params.m_FocusCallback = ReadIconifiedOnFocusGain;
    params.m_FocusCallbackUserData = &state;
    ASSERT_EQ(WINDOW_RESULT_OK, dmPlatform::OpenWindow(state.m_Window, params));
    dmPlatform::ShowWindow(state.m_Window);
    HWND hwnd = dmPlatform::GetWindowsHWND(state.m_Window);
    SetFocus(hwnd);
    dmPlatform::PollEvents(state.m_Window);

    dmPlatform::IconifyWindow(state.m_Window);
    EXPECT_EQ(1u, WindowGetStateParam(state.m_Window, WINDOW_STATE_ICONIFIED));
    state.m_Iconified = -1;
    ::ShowWindow(hwnd, SW_RESTORE);
    EXPECT_EQ(0, state.m_Iconified);

    dmPlatform::DeleteWindow(state.m_Window);
}

enum WindowSizeEvent
{
    WINDOW_MINIMIZED, WINDOW_RESTORED, WINDOW_RESIZED
};

static void RecordIconifyEvent(void* data, uint32_t minimized)
{
    ((dmArray<WindowSizeEvent>*)data)->Push(minimized ? WINDOW_MINIMIZED : WINDOW_RESTORED);
}

static void RecordResizeEvent(void* data, uint32_t, uint32_t)
{
    ((dmArray<WindowSizeEvent>*)data)->Push(WINDOW_RESIZED);
}

// Minimize and restore must each reach listeners before their corresponding resize.
TEST(dmPlatform, WindowsMinimizeRestoreCallbackOrder)
{
    dmArray<WindowSizeEvent> events;
    events.SetCapacity(8);
    WindowCreateParams params;
    WindowCreateParamsInitialize(&params);
    params.m_GraphicsApi = WINDOW_GRAPHICS_API_DIRECTX;
    params.m_ResizeCallbackUserData = params.m_IconifyCallbackUserData = &events;
    params.m_IconifyCallback = RecordIconifyEvent;
    params.m_ResizeCallback = RecordResizeEvent;
    HWindow window = dmPlatform::NewWindow();
    ASSERT_EQ(WINDOW_RESULT_OK, dmPlatform::OpenWindow(window, params));
    dmPlatform::ShowWindow(window);
    dmPlatform::PollEvents(window);
    events.SetSize(0);

    dmPlatform::IconifyWindow(window);
    ::ShowWindow(dmPlatform::GetWindowsHWND(window), SW_RESTORE);
    ASSERT_EQ(4u, events.Size());
    EXPECT_EQ(WINDOW_MINIMIZED, events[0]);
    EXPECT_EQ(WINDOW_RESIZED, events[1]);
    EXPECT_EQ(WINDOW_RESTORED, events[2]);
    EXPECT_EQ(WINDOW_RESIZED, events[3]);
    dmPlatform::DeleteWindow(window);
}

// Native clients and the taskbar must find both executable icons before the game starts polling.
TEST(dmPlatform, WindowsClassIconsBeforePolling)
{
    HWindow window = dmPlatform::NewWindow();
    ASSERT_NE((HWindow) 0, window);

    WindowCreateParams params;
    WindowCreateParamsInitialize(&params);
    params.m_GraphicsApi = WINDOW_GRAPHICS_API_DIRECTX;
    params.m_Hidden = true;
    params.m_FocusOnShow = false;
    ASSERT_EQ(WINDOW_RESULT_OK, dmPlatform::OpenWindow(window, params));

    HWND hwnd = dmPlatform::GetWindowsHWND(window);
    // Process DPI awareness affects the size of the default icon.
    HINSTANCE instance = (HINSTANCE) GetWindowLongPtrW(hwnd, GWLP_HINSTANCE);
    HICON icon = (HICON) LoadImageW(instance, MAKEINTRESOURCEW(100),
                                    IMAGE_ICON, 0, 0, LR_DEFAULTSIZE | LR_SHARED);
    ASSERT_NE((HICON) 0, icon);
    ASSERT_EQ((ULONG_PTR) icon, GetClassLongPtrW(hwnd, GCLP_HICON));
    ASSERT_EQ((ULONG_PTR) icon, GetClassLongPtrW(hwnd, GCLP_HICONSM));
    EXPECT_EQ(icon, (HICON)SendMessageW(hwnd, WM_GETICON, ICON_BIG, 0));
    EXPECT_EQ(icon, (HICON)SendMessageW(hwnd, WM_GETICON, ICON_SMALL, 0));

    dmPlatform::CloseWindow(window);
    dmPlatform::DeleteWindow(window);
}

struct WindowCallbacks
{
    uint32_t m_CloseCount, m_CharCount, m_Codepoint, m_EmptyMarked;
    bool     m_CloseAllowed;
};

static int CloseRequested(void* data)
{
    WindowCallbacks* callbacks = (WindowCallbacks*)data;
    ++callbacks->m_CloseCount;
    return callbacks->m_CloseAllowed;
}

static void CharInput(void* data, int value)
{
    WindowCallbacks* callbacks = (WindowCallbacks*)data;
    ++callbacks->m_CharCount;
    callbacks->m_Codepoint = value;
}

static void MarkedInput(void* data, char* text)
{
    WindowCallbacks* callbacks = (WindowCallbacks*)data;
    if (!*text)
    {
        ++callbacks->m_EmptyMarked;
    }
}

struct NestedClose
{
    HWindow  m_Window;
    uint32_t m_Calls;
};

static int VetoFirstClose(void* data)
{
    NestedClose* close = (NestedClose*)data;
    if (++close->m_Calls == 1)
    {
        EXPECT_TRUE(PostMessageW(dmPlatform::GetWindowsHWND(close->m_Window), WM_CLOSE, 0, 0));
        dmPlatform::PollEvents(close->m_Window);
        return 0;
    }

    return 1;
}

// A close dispatched inside a modal loop must respect the pending veto and allow a later independent request.
TEST(dmPlatform, WindowsNestedCloseRespectsVeto)
{
    NestedClose close = { dmPlatform::NewWindow(), 0 };
    ASSERT_TRUE(close.m_Window);
    WindowCreateParams params;
    WindowCreateParamsInitialize(&params);
    params.m_GraphicsApi = WINDOW_GRAPHICS_API_DIRECTX;
    params.m_Hidden = true;
    params.m_CloseCallback = VetoFirstClose;
    params.m_CloseCallbackUserData = &close;
    ASSERT_EQ(WINDOW_RESULT_OK, dmPlatform::OpenWindow(close.m_Window, params));
    HWND hwnd = dmPlatform::GetWindowsHWND(close.m_Window);
    SendMessageW(hwnd, WM_CLOSE, 0, 0);
    EXPECT_EQ(1U, close.m_Calls);
    EXPECT_TRUE(IsWindow(hwnd));

    SendMessageW(hwnd, WM_CLOSE, 0, 0);
    EXPECT_EQ(2U, close.m_Calls);
    EXPECT_FALSE(IsWindow(hwnd));
    dmPlatform::DeleteWindow(close.m_Window);
}

// Verifies a close veto preserves the HWND and a closed or failed window can reopen with another renderer.
TEST(dmPlatform, WindowsCloseAndReopen)
{
    HWindow window = dmPlatform::NewWindow();
    ASSERT_NE((HWindow)0, window);
    WindowCreateParams params;
    WindowCreateParamsInitialize(&params);
    WindowCallbacks events = {};
    params.m_Hidden = true;
    params.m_CloseCallback = CloseRequested;
    params.m_CloseCallbackUserData = &events;
    params.m_GraphicsApi = WINDOW_GRAPHICS_API_METAL;
    ASSERT_EQ(WINDOW_RESULT_WINDOW_OPEN_ERROR, dmPlatform::OpenWindow(window, params));
    dmPlatform::CloseWindow(window);
    ASSERT_EQ(0u, dmPlatform::GetWindowStateParam(window, WINDOW_STATE_OPENED));
    params.m_GraphicsApi = WINDOW_GRAPHICS_API_DIRECTX;
    ASSERT_EQ(WINDOW_RESULT_OK, dmPlatform::OpenWindow(window, params));
    HWND hwnd = dmPlatform::GetWindowsHWND(window);
    ASSERT_FALSE(IsWindowVisible(hwnd));
    ASSERT_EQ((uintptr_t)hwnd, dmPlatform::GetNativeWindowId(window).m_Id);
    ASSERT_EQ((HGLRC)0, dmPlatform::GetWindowsHGLRC(window));
    ASSERT_EQ((uintptr_t)0, dmPlatform::GetProcAddress(window, "glGetString"));
    SendMessageW(hwnd, WM_CLOSE, 0, 0);
    ASSERT_EQ(1U, events.m_CloseCount);
    ASSERT_TRUE(IsWindow(hwnd));
    events.m_CloseAllowed = true;
    PostMessageW(hwnd, WM_CLOSE, 0, 0);
    dmPlatform::PollEvents(window);
    ASSERT_EQ(2U, events.m_CloseCount);
    ASSERT_FALSE(IsWindow(hwnd));
    ASSERT_EQ((uintptr_t)0, dmPlatform::GetNativeWindowId(window).m_Id);
    params.m_GraphicsApi = WINDOW_GRAPHICS_API_VULKAN;
    ASSERT_EQ(WINDOW_RESULT_OK, dmPlatform::OpenWindow(window, params));
    ASSERT_EQ((HGLRC)0, dmPlatform::GetWindowsHGLRC(window));
    ASSERT_FALSE(dmPlatform::GetWindowStateParam(window, WINDOW_STATE_AUX_CONTEXT));
    dmPlatform::DeleteWindow(window);
}

// Verifies scan-code modifiers, UTF-16 input, composition end, wheel accumulation and focus cleanup through the HWND.
TEST(dmPlatform, WindowsInputMessages)
{
    HWindow window = dmPlatform::NewWindow();
    ASSERT_NE((HWindow)0, window);
    WindowCreateParams params;
    WindowCreateParamsInitialize(&params);
    params.m_Hidden = true;
    params.m_GraphicsApi = WINDOW_GRAPHICS_API_DIRECTX;
    WindowCallbacks events = {};
    dmPlatform::SetKeyboardCharCallback(window, CharInput, &events);
    dmPlatform::SetKeyboardMarkedTextCallback(window, MarkedInput, &events);
    ASSERT_EQ(WINDOW_RESULT_OK, dmPlatform::OpenWindow(window, params));
    HWND hwnd = dmPlatform::GetWindowsHWND(window);
    SendMessageW(hwnd, WM_KEYDOWN, VK_CONTROL, 0x011d0001);
    ASSERT_EQ(1, dmPlatform::GetKey(window, dmPlatform::PLATFORM_KEY_RCTRL));
    ASSERT_EQ(0, dmPlatform::GetKey(window, dmPlatform::PLATFORM_KEY_LCTRL));
    SendMessageW(hwnd, WM_KEYDOWN, VK_CANCEL, 0x01460001);
    ASSERT_EQ(1, dmPlatform::GetKey(window, dmPlatform::PLATFORM_KEY_PAUSE));
    ASSERT_EQ(0, dmPlatform::GetKey(window, dmPlatform::PLATFORM_KEY_SCROLL_LOCK));
    SendMessageW(hwnd, WM_KEYUP, VK_CANCEL, 0xc1460001);
    ASSERT_EQ(0, dmPlatform::GetKey(window, dmPlatform::PLATFORM_KEY_PAUSE));
    SendMessageW(hwnd, WM_KEYDOWN, VK_SHIFT, 0x00360001);
    ASSERT_EQ(1, dmPlatform::GetKey(window, dmPlatform::PLATFORM_KEY_RSHIFT));
    SendMessageW(hwnd, WM_KEYUP, VK_SHIFT, 0xc1360001);
    ASSERT_EQ(0, dmPlatform::GetKey(window, dmPlatform::PLATFORM_KEY_RSHIFT));
    SendMessageW(hwnd, WM_KEYDOWN, VK_SHIFT, 0x01360001);
    ASSERT_EQ(1, dmPlatform::GetKey(window, dmPlatform::PLATFORM_KEY_RSHIFT));
    ASSERT_EQ(0, dmPlatform::GetKey(window, dmPlatform::PLATFORM_KEY_LSHIFT));
    SendMessageW(hwnd, WM_KEYDOWN, VK_PROCESSKEY, 0x00390001);
    ASSERT_EQ(0, dmPlatform::GetKey(window, dmPlatform::PLATFORM_KEY_SPACE));
    SendMessageW(hwnd, WM_KEYDOWN, VK_SPACE, 0x00390001);
    SendMessageW(hwnd, WM_KEYUP, VK_PROCESSKEY, 0xc0390001);
    ASSERT_EQ(1, dmPlatform::GetKey(window, dmPlatform::PLATFORM_KEY_SPACE));
    SendMessageW(hwnd, WM_KEYUP, VK_SPACE, 0xc0390001);
    SendMessageW(hwnd, WM_CHAR, 0xd83d, 0);
    ASSERT_EQ(0U, events.m_CharCount);
    SendMessageW(hwnd, WM_CHAR, 0xde03, 0);
    ASSERT_EQ(1U, events.m_CharCount);
    ASSERT_EQ(0x1f603U, events.m_Codepoint);
    SendMessageW(hwnd, WM_IME_ENDCOMPOSITION, 0, 0);
    ASSERT_EQ(1U, events.m_EmptyMarked);
    SendMessageW(hwnd, WM_MOUSEWHEEL, MAKEWPARAM(0, 30), 0);
    ASSERT_EQ(0, dmPlatform::GetMouseWheel(window));
    SendMessageW(hwnd, WM_MOUSEWHEEL, MAKEWPARAM(0, 90), 0);
    ASSERT_EQ(1, dmPlatform::GetMouseWheel(window));
    SendMessageW(hwnd, WM_XBUTTONDOWN, MAKEWPARAM(0, XBUTTON2), 0);
    ASSERT_EQ(1, dmPlatform::GetMouseButton(window, 4));
    SendMessageW(hwnd, WM_KILLFOCUS, 0, 0);
    ASSERT_EQ(0, dmPlatform::GetMouseButton(window, 4));
    ASSERT_EQ(0, dmPlatform::GetKey(window, dmPlatform::PLATFORM_KEY_RCTRL));
    ASSERT_EQ(0, dmPlatform::GetKey(window, dmPlatform::PLATFORM_KEY_RSHIFT));
    dmPlatform::DeleteWindow(window);
}

struct MarkedTextAction
{
    HWindow  m_Window;
    uint32_t m_Calls;
    bool     m_Delete;
};

static void StopMarkedText(void* data, char* text)
{
    MarkedTextAction* action = (MarkedTextAction*)data;
    ++action->m_Calls;
    EXPECT_STREQ("composing", text);
    if (action->m_Delete)
    {
        dmPlatform::DeleteWindow(action->m_Window);
        action->m_Window = 0;
    }
    else
    {
        dmPlatform::SetKeyboardMarkedTextCallback(action->m_Window, 0, 0);
    }
}

// The first IME notification can remove its listener or delete the window before the committed text is delivered.
TEST(dmPlatform, WindowsImeCallbackCanUnregisterOrDeleteWindow)
{
    WindowCreateParams params;
    WindowCreateParamsInitialize(&params);
    params.m_GraphicsApi = WINDOW_GRAPHICS_API_DIRECTX;
    params.m_Hidden = true;
    for (int remove_window = 0; remove_window < 2; ++remove_window)
    {
        MarkedTextAction action = { dmPlatform::NewWindow(), 0, remove_window != 0 };
        ASSERT_EQ(WINDOW_RESULT_OK, dmPlatform::OpenWindow(action.m_Window, params));
        dmPlatform::SetKeyboardMarkedTextCallback(action.m_Window, StopMarkedText, &action);
        char composition[] = "composing", committed[] = "committed";
        EXPECT_EQ(!action.m_Delete, dmPlatform::Win32DispatchImeText(action.m_Window, composition, committed));
        EXPECT_EQ(1u, action.m_Calls);
        if (action.m_Window)
        {
            dmPlatform::DeleteWindow(action.m_Window);
        }
    }
}

// A second mouse press must preserve the first button and keep capture until the last release.
TEST(dmPlatform, WindowsMouseButtonChord)
{
    HWindow window = dmPlatform::NewWindow();
    WindowCreateParams params;
    WindowCreateParamsInitialize(&params);
    params.m_GraphicsApi = WINDOW_GRAPHICS_API_DIRECTX;
    ASSERT_EQ(WINDOW_RESULT_OK, dmPlatform::OpenWindow(window, params));
    dmPlatform::ShowWindow(window);
    HWND hwnd = dmPlatform::GetWindowsHWND(window);
    SendMessageW(hwnd, WM_LBUTTONDOWN, MK_LBUTTON, 0);
    SendMessageW(hwnd, WM_RBUTTONDOWN, MK_LBUTTON | MK_RBUTTON, 0);
    EXPECT_EQ(1, dmPlatform::GetMouseButton(window, dmPlatform::PLATFORM_MOUSE_BUTTON_LEFT));
    EXPECT_EQ(1, dmPlatform::GetMouseButton(window, dmPlatform::PLATFORM_MOUSE_BUTTON_RIGHT));
    SendMessageW(hwnd, WM_RBUTTONUP, MK_LBUTTON, 0);
    EXPECT_EQ(hwnd, GetCapture());
    EXPECT_EQ(1, dmPlatform::GetMouseButton(window, dmPlatform::PLATFORM_MOUSE_BUTTON_LEFT));
    EXPECT_EQ(0, dmPlatform::GetMouseButton(window, dmPlatform::PLATFORM_MOUSE_BUTTON_RIGHT));
    SendMessageW(hwnd, WM_LBUTTONUP, 0, 0);
    EXPECT_EQ((HWND)0, GetCapture());
    EXPECT_EQ(0, dmPlatform::GetMouseButton(window, dmPlatform::PLATFORM_MOUSE_BUTTON_LEFT));
    dmPlatform::DeleteWindow(window);
}

// Independent Ctrl and Right Alt transitions survive different timestamps or an intervening mouse message.
TEST(dmPlatform, WindowsSeparateCtrlAndRightAlt)
{
    HWindow window = dmPlatform::NewWindow();
    WindowCreateParams params;
    WindowCreateParamsInitialize(&params);
    params.m_Hidden = true;
    params.m_GraphicsApi = WINDOW_GRAPHICS_API_DIRECTX;
    ASSERT_EQ(WINDOW_RESULT_OK, dmPlatform::OpenWindow(window, params));
    HWND hwnd = dmPlatform::GetWindowsHWND(window);
    for (int pressed = 1; pressed >= 0; --pressed)
    {
        UINT message = pressed ? WM_KEYDOWN : WM_KEYUP;
        LPARAM released = pressed ? 0 : (LPARAM)0xc0000000;
        ASSERT_TRUE(PostMessageW(hwnd, message, VK_CONTROL, released | 0x001d0001));
        MSG ctrl, tick;
        ASSERT_TRUE(PeekMessageW(&ctrl, hwnd, message, message, PM_NOREMOVE));
        UINT_PTR timer = SetTimer(hwnd, 1, USER_TIMER_MINIMUM, 0);
        ASSERT_NE((UINT_PTR)0, timer);
        do
        {
            ASSERT_GT(GetMessageW(&tick, hwnd, WM_TIMER, WM_TIMER), 0);
        } while (tick.time == ctrl.time);

        KillTimer(hwnd, timer);
        ASSERT_TRUE(PostMessageW(hwnd, message, VK_MENU, released | 0x01380001));
        dmPlatform::PollEvents(window);
        EXPECT_EQ(pressed, dmPlatform::GetKey(window, dmPlatform::PLATFORM_KEY_LCTRL));
        EXPECT_EQ(pressed, dmPlatform::GetKey(window, dmPlatform::PLATFORM_KEY_RALT));
    }

    SendMessageW(hwnd, WM_KEYDOWN, VK_CONTROL, 0x001d0001);
    SendMessageW(hwnd, WM_KEYDOWN, VK_MENU, 0x01380001);
    ASSERT_EQ(1, dmPlatform::GetKey(window, dmPlatform::PLATFORM_KEY_LCTRL));
    ASSERT_TRUE(PostMessageW(hwnd, WM_MOUSEMOVE, 0, 0));
    ASSERT_TRUE(PostMessageW(hwnd, WM_KEYUP, VK_MENU, 0xc1380001));
    // Give the synchronous Ctrl release the queued Alt release's message time.
    MSG alt;
    ASSERT_TRUE(PeekMessageW(&alt, hwnd, WM_KEYUP, WM_KEYUP, PM_NOREMOVE));
    ASSERT_EQ(alt.time, (DWORD)GetMessageTime());
    SendMessageW(hwnd, WM_KEYUP, VK_CONTROL, 0xc01d0001);
    dmPlatform::PollEvents(window);
    EXPECT_EQ(0, dmPlatform::GetKey(window, dmPlatform::PLATFORM_KEY_LCTRL));
    EXPECT_EQ(0, dmPlatform::GetKey(window, dmPlatform::PLATFORM_KEY_RALT));

    dmPlatform::DeleteWindow(window);
}

// Alt+Space must reach the game without entering the modal system menu. Alt+F4 must still reach Windows.
TEST(dmPlatform, WindowsKeyboardMenu)
{
    dmWindow window = {};
    LRESULT result = 0;
    EXPECT_FALSE(dmPlatform::Win32HandleInput(&window, WM_SYSKEYDOWN, VK_SPACE, 0x20390001, &result));
    EXPECT_TRUE(dmPlatform::GetKey(&window, dmPlatform::PLATFORM_KEY_SPACE));
    EXPECT_TRUE(dmPlatform::Win32HandleInput(&window, WM_SYSCHAR, ' ', 0x20390001, &result));
    EXPECT_TRUE(dmPlatform::Win32HandleInput(&window, WM_SYSCOMMAND, SC_KEYMENU, ' ', &result));
    EXPECT_FALSE(dmPlatform::Win32HandleInput(&window, WM_SYSKEYDOWN, VK_F4, 0x203e0001, &result));
    EXPECT_FALSE(dmPlatform::Win32HandleInput(&window, WM_SYSCOMMAND, SC_CLOSE, 0, &result));
}

// Activating a locked window through a caption button must leave the pointer free until the click completes.
TEST(dmPlatform, WindowsCaptionActivationDefersCursorCapture)
{
    HWindow window = dmPlatform::NewWindow();
    WindowCreateParams params;
    WindowCreateParamsInitialize(&params);
    params.m_GraphicsApi = WINDOW_GRAPHICS_API_DIRECTX;
    ASSERT_EQ(WINDOW_RESULT_OK, dmPlatform::OpenWindow(window, params));
    dmPlatform::ShowWindow(window);
    HWND hwnd = window->m_Window;
    SetFocus(0);
    dmPlatform::SetDeviceState(window, WINDOW_DEVICE_STATE_CURSOR, false);
    SendMessageW(hwnd, WM_MOUSEACTIVATE, (WPARAM)hwnd, MAKELPARAM(HTCLOSE, WM_LBUTTONDOWN));
    SetFocus(hwnd);
    EXPECT_FALSE(window->m_CursorCaptured);
    SendMessageW(hwnd, WM_CAPTURECHANGED, 0, 0);
    EXPECT_TRUE(window->m_CursorCaptured);
    dmPlatform::DeleteWindow(window);
}

struct ShiftKeysAtCharacter
{
    HWindow m_Window;
    int     m_Left, m_Right;
};

static void ReadShiftKeysAtCharacter(void* data, int)
{
    ShiftKeysAtCharacter* keys = (ShiftKeysAtCharacter*)data;
    keys->m_Left = dmPlatform::GetKey(keys->m_Window, dmPlatform::PLATFORM_KEY_LSHIFT);
    keys->m_Right = dmPlatform::GetKey(keys->m_Window, dmPlatform::PLATFORM_KEY_RSHIFT);
}

// A character callback after overlapping Shift presses must see the released keys and any Shift still held.
TEST(dmPlatform, WindowsShiftReleaseBeforeCharCallback)
{
    HWindow window = dmPlatform::NewWindow();
    WindowCreateParams params;
    WindowCreateParamsInitialize(&params);
    params.m_GraphicsApi = WINDOW_GRAPHICS_API_DIRECTX;
    params.m_Hidden = true;
    ASSERT_EQ(WINDOW_RESULT_OK, dmPlatform::OpenWindow(window, params));
    HWND hwnd = dmPlatform::GetWindowsHWND(window);
    ShiftKeysAtCharacter keys = { window, -1, -1 };
    dmPlatform::SetKeyboardCharCallback(window, ReadShiftKeysAtCharacter, &keys);

    BYTE saved[256], state[256];
    ASSERT_TRUE(GetKeyboardState(saved));
    memcpy(state, saved, sizeof(state));
    for (int left_held = 0; left_held <= 1; ++left_held)
    {
        state[VK_SHIFT] = state[VK_LSHIFT] = left_held ? 0x80 : 0;
        state[VK_RSHIFT] = 0;
        EXPECT_TRUE(SetKeyboardState(state));
        EXPECT_TRUE(PostMessageW(hwnd, WM_KEYDOWN, VK_SHIFT, 0x002a0001));
        EXPECT_TRUE(PostMessageW(hwnd, WM_KEYDOWN, VK_SHIFT, 0x00360001));
        EXPECT_TRUE(PostMessageW(hwnd, WM_KEYUP, VK_SHIFT, 0xc0360001));
        EXPECT_TRUE(PostMessageW(hwnd, WM_CHAR, 'x', 0));
        dmPlatform::PollEvents(window);
        EXPECT_EQ(left_held, keys.m_Left);
        EXPECT_EQ(0, keys.m_Right);
    }

    EXPECT_TRUE(SetKeyboardState(saved));
    dmPlatform::DeleteWindow(window);
}

// Polling must reconcile missing key-up events from overlapping Shifts and Win+V while preserving held modifiers.
TEST(dmPlatform, WindowsMissingModifierReleases)
{
    HWindow window = dmPlatform::NewWindow();
    WindowCreateParams params;
    WindowCreateParamsInitialize(&params);
    params.m_GraphicsApi = WINDOW_GRAPHICS_API_DIRECTX;
    ASSERT_EQ(WINDOW_RESULT_OK, dmPlatform::OpenWindow(window, params));
    dmPlatform::ShowWindow(window);
    HWND hwnd = dmPlatform::GetWindowsHWND(window);
    SetFocus(hwnd);
    ASSERT_EQ(hwnd, GetFocus());
    dmPlatform::PollEvents(window);

    BYTE saved[256], state[256];
    ASSERT_TRUE(GetKeyboardState(saved));
    memcpy(state, saved, sizeof(state));
    state[VK_SHIFT] = state[VK_RSHIFT] = 0x80;
    state[VK_LSHIFT] = 0;
    state[VK_LWIN] = 0;
    state[VK_RWIN] = 0x80;
    SendMessageW(hwnd, WM_KEYDOWN, VK_SHIFT, 0x002a0001);
    SendMessageW(hwnd, WM_KEYDOWN, VK_SHIFT, 0x00360001);
    SendMessageW(hwnd, WM_KEYDOWN, VK_LWIN, 0x015b0001);
    SendMessageW(hwnd, WM_KEYDOWN, VK_RWIN, 0x015c0001);
    ASSERT_TRUE(SetKeyboardState(state));
    dmPlatform::PollEvents(window);
    EXPECT_EQ(0, dmPlatform::GetKey(window, dmPlatform::PLATFORM_KEY_LSHIFT));
    EXPECT_EQ(1, dmPlatform::GetKey(window, dmPlatform::PLATFORM_KEY_RSHIFT));
    EXPECT_EQ(0, dmPlatform::GetKey(window, dmPlatform::PLATFORM_KEY_LSUPER));
    EXPECT_EQ(1, dmPlatform::GetKey(window, dmPlatform::PLATFORM_KEY_RSUPER));
    state[VK_SHIFT] = state[VK_RSHIFT] = 0;
    state[VK_RWIN] = 0;
    ASSERT_TRUE(SetKeyboardState(state));
    dmPlatform::PollEvents(window);
    EXPECT_EQ(0, dmPlatform::GetKey(window, dmPlatform::PLATFORM_KEY_RSHIFT));
    EXPECT_EQ(0, dmPlatform::GetKey(window, dmPlatform::PLATFORM_KEY_RSUPER));
    SetKeyboardState(saved);
    dmPlatform::DeleteWindow(window);
}

int main(int argc, char** argv)
{
    jc_test_init(&argc, argv);
    return jc_test_run_all();
}
