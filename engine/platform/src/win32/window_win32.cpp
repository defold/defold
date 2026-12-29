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

#include "../window_desktop.h"
#include "window_win32.h"
#include "platform_context.h"
#include "../platform_window_constants.h"

#include <shellapi.h>
#include <dlib/log.h>
#include <dlib/memprofile.h>
#include <dlib/math.h>
#include <stdlib.h>
#include <new>

// Hybrid laptop drivers read these exports from the executable at startup.
extern "C"
{
    __declspec(dllexport) DWORD NvOptimusEnablement = 1;
    __declspec(dllexport) int AmdPowerXpressRequestHighPerformance = 1;
}

namespace dmPlatform
{
    const wchar_t* const WIN32_WINDOW_CLASS = L"DefoldWindow";
    Win32PlatformContext g_Win32;

    static BOOL WINAPI ConsoleControl(DWORD event)
    {
        if (event == CTRL_C_EVENT || event == CTRL_BREAK_EVENT || event == CTRL_CLOSE_EVENT)
        {
            HWND hwnd = (HWND)InterlockedCompareExchangePointer(&g_Win32.m_ConsoleWindow, 0, 0);
            return hwnd && PostMessageW(hwnd, WM_CLOSE, 0, 0);
        }

        return FALSE;
    }

    static void SelectConsoleWindow()
    {
        HWindow current = g_Win32.m_Windows;
        while (current && !current->m_Ready)
        {
            current = current->m_Next;
        }

        HWND hwnd = current ? current->m_Window : 0;
        HWND previous = (HWND)InterlockedExchangePointer(&g_Win32.m_ConsoleWindow, hwnd);
        if (!!hwnd != !!previous)
        {
            SetConsoleCtrlHandler(ConsoleControl, hwnd != 0);
        }
    }

    static void FitFullscreenWindow(HWND hwnd)
    {
        MONITORINFO monitor = { sizeof(monitor) };
        if (GetMonitorInfoW(MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST), &monitor))
        {
            const RECT& bounds = monitor.rcMonitor;
            SetWindowPos(hwnd, 0, bounds.left, bounds.top, bounds.right - bounds.left, bounds.bottom - bounds.top, SWP_NOACTIVATE | SWP_NOZORDER);
        }
    }

    static void UpdateSize(HWindow window, bool notify)
    {
        RECT rect = {};
        GetClientRect(window->m_Window, &rect);
        const bool drawable_changed = window->m_Width != (uint32_t)rect.right || window->m_Height != (uint32_t)rect.bottom;
        const bool changed = drawable_changed || window->m_LastResizeScale != window->m_Scale;
        if (drawable_changed)
        {
            ++window->m_ResizeGeneration;
        }

        window->m_Width = rect.right;
        window->m_Height = rect.bottom;
        window->m_LastResizeScale = window->m_Scale;
        WindowPlacementChanged(window);
        if (changed && notify && window->m_Ready && !DeferWindowPlacementResize(window, window->m_ResizeCallbackCount))
        {
            NotifyWindowResize(window, window->m_Params, window->m_ResizeCallbackCount);
        }
    }

    // A window that borrowed capture may have received releases for buttons pressed in the game.
    static void ReconcileCapturedButtons(HWindow window)
    {
        const bool swapped = GetSystemMetrics(SM_SWAPBUTTON) != 0;
        const int keys[] = { swapped ? VK_RBUTTON : VK_LBUTTON, swapped ? VK_LBUTTON : VK_RBUTTON,
                             VK_MBUTTON, VK_XBUTTON1, VK_XBUTTON2 };
        for (unsigned i = 0; i < DM_ARRAY_SIZE(keys); ++i)
        {
            if (!(GetKeyState(keys[i]) & 0x8000))
            {
                window->m_Input.m_Buttons[i] = 0;
            }
        }

        for (unsigned i = 0; i < DM_ARRAY_SIZE(window->m_Input.m_Buttons); ++i)
        {
            if (window->m_Input.m_Buttons[i])
            {
                return;
            }
        }

        window->m_CapturedForButtons = false;
    }

    static LRESULT CALLBACK WindowProc(HWND hwnd, UINT message, WPARAM wp, LPARAM lp)
    {
        HWindow window = (HWindow)GetWindowLongPtrW(hwnd, GWLP_USERDATA);
        if (message == WM_NCCREATE)
        {
            window = (HWindow)((CREATESTRUCTW*)lp)->lpCreateParams;
            if (window)
            {
                window->m_Window = hwnd;
                SetWindowLongPtrW(hwnd, GWLP_USERDATA, (LONG_PTR)window);
                if (!window->m_Params.m_Fullscreen)
                {
                    // Per-monitor v1 window frames must opt in during WM_NCCREATE.
                    typedef BOOL (WINAPI* EnableNonClientDpiScalingFn)(HWND);
                    EnableNonClientDpiScalingFn enable_scaling =
                        (EnableNonClientDpiScalingFn)::GetProcAddress(GetModuleHandleW(L"user32.dll"), "EnableNonClientDpiScaling");
                    if (enable_scaling)
                    {
                        enable_scaling(hwnd);
                    }
                }
            }
        }

        if (message == WM_DEVICECHANGE)
        {
            Win32JoysticksChanged(wp == DBT_DEVICEARRIVAL);
        }

        if (!window)
        {
            return DefWindowProcW(hwnd, message, wp, lp);
        }

        switch (message)
        {
            case WM_DROPFILES:
            {
                // Extensions can handle the drop before forwarding messages to this window procedure.
                HDROP drop = (HDROP)wp;
                if (window->m_CursorLocked)
                {
                    DragQueryPoint(drop, &window->m_VirtualCursor);
                }

                DragFinish(drop);
                return 0;
            }
            case WM_CLOSE:
            {
                // A modal dialog in the close callback can dispatch another WM_CLOSE.
                if (!window->m_Ready || window->m_InCloseRequest)
                {
                    return 0;
                }

                window->m_InCloseRequest = true;
                UpdateWindowPlacement(window, true);
                const bool accepted = TriggerCloseCallback(window);
                // Closing or reopening the window from the callback cancels the original request.
                if ((HWindow)GetWindowLongPtrW(hwnd, GWLP_USERDATA) != window || !window->m_InCloseRequest)
                {
                    return 0;
                }

                if (accepted)
                {
                    // Acceptance destroys the HWND before message dispatch returns. The player
                    // vetoes this request to finish the frame and shut down graphics first.
                    CloseWindow(window);
                }
                else
                {
                    window->m_InCloseRequest = false;
                }

                return 0;
            }
            case WM_SIZE:
            {
                bool minimized = wp == SIZE_MINIMIZED;
                bool changed = minimized != window->m_Iconified;
                window->m_Iconified = minimized;
                Win32CenterCursor(window);
                if (changed && window->m_Ready && window->m_Params.m_IconifyCallback)
                {
                    window->m_Params.m_IconifyCallback(window->m_Params.m_IconifyCallbackUserData, minimized);
                    if ((HWindow)GetWindowLongPtrW(hwnd, GWLP_USERDATA) != window)
                    {
                        return 0;
                    }
                }

                // Display changes skip minimized windows. Fit the restored HWND before reporting its size.
                if (changed && !window->m_Iconified && window->m_Ready && window->m_Params.m_Fullscreen)
                {
                    FitFullscreenWindow(hwnd);
                    if ((HWindow)GetWindowLongPtrW(hwnd, GWLP_USERDATA) != window)
                    {
                        return 0;
                    }
                }

                UpdateSize(window, true);
                return 0;
            }
            case WM_MOVE:
            {
                Win32CenterCursor(window);
                WindowPlacementChanged(window);
                return 0;
            }
            case WM_DPICHANGED:
            {
                window->m_Scale = HIWORD(wp) / 96.0f;
                RECT rect = *(RECT*)lp;
                if (window->m_Params.m_Fullscreen)
                {
                    MONITORINFO info = { sizeof(info) };
                    if (GetMonitorInfoW(MonitorFromRect(&rect, MONITOR_DEFAULTTONEAREST), &info))
                    {
                        rect = info.rcMonitor;
                    }
                }

                SetWindowPos(hwnd, 0, rect.left, rect.top, rect.right - rect.left, rect.bottom - rect.top, SWP_NOACTIVATE | SWP_NOZORDER);
                // WM_SIZE handles a simultaneous pixel resize. A scale-only change still needs a callback.
                if ((HWindow)GetWindowLongPtrW(hwnd, GWLP_USERDATA) == window && window->m_LastResizeScale != window->m_Scale)
                {
                    UpdateSize(window, true);
                }

                return 0;
            }
            case WM_DISPLAYCHANGE:
            {
                if (window->m_Ready && window->m_Params.m_Fullscreen && !IsIconic(hwnd))
                {
                    FitFullscreenWindow(hwnd);
                }

                if (Win32UpdateDisplayLayout())
                {
                    WindowPlacementMonitorsChanged();
                }

                // The fullscreen resize can close the HWND while SetWindowPos is delivering WM_SIZE.
                if ((HWindow)GetWindowLongPtrW(hwnd, GWLP_USERDATA) != window)
                {
                    return 0;
                }

                break;
            }
            case WM_SETTINGCHANGE:
            {
                if (wp == SPI_SETWORKAREA)
                {
                    Win32UpdateDisplayLayout();
                    WindowPlacementMonitorsChanged();
                }

                break;
            }
            case WM_ACTIVATE:
            {
                if (LOWORD(wp) == WA_INACTIVE)
                {
                    Win32UpdateCursor(window, false);
                }

                break;
            }
            case WM_SETFOCUS:
            case WM_KILLFOCUS:
            {
                const bool focused = message == WM_SETFOCUS;
                Win32UpdateCursor(window, focused || IsChild(hwnd, (HWND)wp));
                if (window->m_Ready)
                {
                    WindowFocusChanged(window->m_Focus, window->m_Params, focused, window->m_Input);
                    if ((HWindow)GetWindowLongPtrW(hwnd, GWLP_USERDATA) != window)
                    {
                        return 0;
                    }
                }

                if (!focused)
                {
                    HWND capture = GetCapture();
                    if (window->m_PendingButtonReset && capture == hwnd)
                    {
                        // Native code can recapture this HWND before the next poll.
                        ReconcileCapturedButtons(window);
                    }

                    window->m_CaptionAction = false;
                    memset(&window->m_Input, 0, sizeof(window->m_Input));
                    window->m_HighSurrogate = 0;
                    if (window->m_CapturedForButtons && capture == hwnd)
                    {
                        ReleaseCapture();
                        // WM_CAPTURECHANGED can close the window or reopen its handle.
                        if ((HWindow)GetWindowLongPtrW(hwnd, GWLP_USERDATA) != window)
                        {
                            return 0;
                        }
                    }

                    window->m_PendingButtonReset = false;
                    window->m_CapturedForButtons = false;
                }

                break;
            }
            case WM_ERASEBKGND:
            {
                return 1;
            }
        }

        LRESULT result = 0;
        if (window->m_Ready && Win32HandleInput(window, message, wp, lp, &result))
        {
            return result;
        }

        return DefWindowProcW(hwnd, message, wp, lp);
    }

    static bool InitPlatform()
    {
        Win32InitDpi();
        Win32UpdateDisplayLayout();
        WNDCLASSEXW wc = { sizeof(wc) };
        wc.style = CS_OWNDC | CS_HREDRAW | CS_VREDRAW;
        wc.lpfnWndProc = WindowProc;
        wc.hInstance = GetModuleHandleW(0);
        wc.hCursor = LoadCursorW(0, MAKEINTRESOURCEW(32512)); // IDC_ARROW
        wc.hIcon = (HICON)LoadImageW(wc.hInstance, MAKEINTRESOURCEW(100), IMAGE_ICON, 0, 0, LR_DEFAULTSIZE | LR_SHARED);
        wc.hIconSm = wc.hIcon;
        wc.lpszClassName = WIN32_WINDOW_CLASS;
        if (!RegisterClassExW(&wc))
        {
            dmLogError("Failed to register the Windows window class (%lu).", GetLastError());
            Win32ShutdownDisplay();
            return false;
        }

        return true;
    }

    static void ShutdownPlatform()
    {
        Win32ShutdownJoysticks();
        UnregisterClassW(WIN32_WINDOW_CLASS, GetModuleHandleW(0));
        Win32ShutdownDisplay();
    }

    HWindow NewWindow()
    {
        DM_MEMORY_SCOPE("Platform/Window");
        if (!g_Win32.m_Windows && !InitPlatform())
        {
            return 0;
        }

        HWindow window = new dmWindow();
        window->m_Next = g_Win32.m_Windows;
        g_Win32.m_Windows = window;
        return window;
    }

    void DeleteWindow(HWindow window)
    {
        CloseWindow(window);
        if (Win32JoystickDispatch::IsActive())
        {
            // A closed window stops receiving events. Keep its list node and the drivers alive until dispatch ends.
            window->m_DeletePending = true;
            g_Win32.m_WindowDeletePending = true;
            return;
        }

        HWindow* link = &g_Win32.m_Windows;
        while (*link != window)
        {
            link = &(*link)->m_Next;
        }

        *link = window->m_Next;
        delete window;
        if (!g_Win32.m_Windows)
        {
            ShutdownPlatform();
        }
    }

    Win32JoystickDispatch::Win32JoystickDispatch()
    {
        ++g_Win32.m_JoystickDispatchDepth;
    }

    bool Win32JoystickDispatch::IsActive()
    {
        return g_Win32.m_JoystickDispatchDepth != 0;
    }

    Win32JoystickDispatch::~Win32JoystickDispatch()
    {
        if (--g_Win32.m_JoystickDispatchDepth || !g_Win32.m_WindowDeletePending)
        {
            return;
        }

        g_Win32.m_WindowDeletePending = false;
        HWindow window = g_Win32.m_Windows;
        while (window)
        {
            HWindow next = window->m_Next;
            if (window->m_DeletePending)
            {
                DeleteWindow(window);
            }

            window = next;
        }
    }

    void SetWindowTitle(HWindow window, const char* title)
    {
        int count = MultiByteToWideChar(CP_UTF8, 0, title, -1, 0, 0);
        dmArray<WCHAR> wide;
        wide.SetCapacity(count);
        if (count && MultiByteToWideChar(CP_UTF8, 0, title, -1, wide.Begin(), count))
        {
            SetWindowTextW(window->m_Window, wide.Begin());
        }
    }

    static void DispatchPendingGamepads(HWindow window, uint16_t& slots, WindowGamepadEvent event)
    {
        // Clear each bit before calling out. A callback can close or reopen the window again.
        for (unsigned index = 0; index < sizeof(slots) * 8 && slots && window->m_Ready; ++index)
        {
            const uint16_t bit = 1u << index;
            if (slots & bit)
            {
                slots &= ~bit;
                window->m_Callbacks.m_Gamepad(window->m_Callbacks.m_GamepadData, index, event);
            }
        }
    }

    WindowResult OpenWindow(HWindow window, const WindowCreateParams& params)
    {
        DM_MEMORY_SCOPE("Platform/Window");
        if (window->m_Window)
        {
            return WINDOW_RESULT_WINDOW_ALREADY_OPENED;
        }

        if (!params.m_Fullscreen && (params.m_Width == 0 || params.m_Height == 0))
        {
            return WINDOW_RESULT_WINDOW_OPEN_ERROR;
        }

        if (params.m_GraphicsApi != WINDOW_GRAPHICS_API_OPENGL && params.m_GraphicsApi != WINDOW_GRAPHICS_API_OPENGLES &&
            params.m_GraphicsApi != WINDOW_GRAPHICS_API_VULKAN && params.m_GraphicsApi != WINDOW_GRAPHICS_API_DIRECTX &&
            params.m_GraphicsApi != WINDOW_GRAPHICS_API_WEBGPU)
        {
            return WINDOW_RESULT_WINDOW_OPEN_ERROR;
        }

        window->m_Params = params;
        window->m_Samples = params.m_Samples;
        POINT origin = {};
        HMONITOR primary = MonitorFromPoint(origin, MONITOR_DEFAULTTOPRIMARY);
        MONITORINFO info = { sizeof(info) };
        if (!GetMonitorInfoW(primary, &info))
        {
            return WINDOW_RESULT_WINDOW_OPEN_ERROR;
        }

        float scale = Win32MonitorScale(primary);
        window->m_Scale = scale > 0 ? scale : 1.0f;
        DWORD style = WS_CLIPCHILDREN | WS_CLIPSIBLINGS |
                      (params.m_Fullscreen ? (WS_POPUP | WS_SYSMENU | WS_MINIMIZEBOX) : WS_OVERLAPPEDWINDOW);
        RECT rect = info.rcMonitor;
        if (!params.m_Fullscreen)
        {
            int width = (int)(params.m_Width * window->m_Scale + 0.5f);
            int height = (int)(params.m_Height * window->m_Scale + 0.5f);
            rect.left = (info.rcWork.left + info.rcWork.right - width) / 2;
            rect.top = (info.rcWork.top + info.rcWork.bottom - height) / 2;
            rect.right = rect.left + width;
            rect.bottom = rect.top + height;
            Win32AdjustFrame(&rect, style, WS_EX_APPWINDOW, (UINT)(window->m_Scale * 96 + 0.5f));
            // Keep the title bar accessible when the centered client leaves too little room for its frame.
            OffsetRect(&rect, dmMath::Max(0L, info.rcWork.left - rect.left), dmMath::Max(0L, info.rcWork.top - rect.top));
        }

        HWND hwnd = CreateWindowExW(WS_EX_APPWINDOW, WIN32_WINDOW_CLASS, L"", style, rect.left, rect.top,
                                    rect.right - rect.left, rect.bottom - rect.top, 0, 0, GetModuleHandleW(0), window);
        if (!hwnd)
        {
            window->m_Window = 0;
            dmLogError("Failed to create the Windows window (%lu).", GetLastError());
            return WINDOW_RESULT_WINDOW_OPEN_ERROR;
        }

        // Consume the process startup show command while the game window is still hidden.
        ::ShowWindow(hwnd, SW_HIDE);
        // Explorer also transfers the drop handle and its data when dropping files onto an elevated window.
        ChangeWindowMessageFilterExFn change_filter = (ChangeWindowMessageFilterExFn)::GetProcAddress(GetModuleHandleW(L"user32.dll"), "ChangeWindowMessageFilterEx");
        if (change_filter)
        {
            change_filter(hwnd, WM_DROPFILES, MSGFLT_ALLOW, 0);
            change_filter(hwnd, WM_COPYDATA, MSGFLT_ALLOW, 0);
            change_filter(hwnd, WM_COPYGLOBALDATA, MSGFLT_ALLOW, 0);
        }

        DragAcceptFiles(hwnd, TRUE);

        // WM_GETICON queries the HWND directly, even when the class supplies a fallback icon.
        HICON icon = (HICON)GetClassLongPtrW(hwnd, GCLP_HICON);
        if (icon)
        {
            SendMessageW(hwnd, WM_SETICON, ICON_BIG, (LPARAM)icon);
            SendMessageW(hwnd, WM_SETICON, ICON_SMALL, (LPARAM)GetClassLongPtrW(hwnd, GCLP_HICONSM));
        }

        SetWindowTitle(window, params.m_Title ? params.m_Title : "");
        if (params.m_GraphicsApi == WINDOW_GRAPHICS_API_OPENGL && !Win32OpenGLCreate(window))
        {
            CloseWindow(window);
            return WINDOW_RESULT_WINDOW_OPEN_ERROR;
        }

        if (params.m_GraphicsApi == WINDOW_GRAPHICS_API_OPENGLES)
        {
            window->m_EGL = EGLCreateWindow(hwnd, params, &window->m_Samples);
            if (!window->m_EGL)
            {
                CloseWindow(window);
                return WINDOW_RESULT_WINDOW_OPEN_ERROR;
            }
        }

        SetSwapInterval(window, 1);
        InitWindowPlacement(window, params);
        RestoreWindowPlacement(window);
        UpdateSize(window, false);
        window->m_EventThread = GetCurrentThreadId();
        window->m_Ready = true;
        if (!params.m_Hidden)
        {
            ShowWindow(window);
            // Showing the HWND can synchronously close it or reopen the handle.
            if ((HWindow)GetWindowLongPtrW(hwnd, GWLP_USERDATA) != window)
            {
                return WINDOW_RESULT_OK;
            }
        }

        if (window->m_Callbacks.m_Gamepad)
        {
            Win32PollJoysticks(true, GetTickCount());
            if ((HWindow)GetWindowLongPtrW(hwnd, GWLP_USERDATA) == window)
            {
                // Another window may have polled while this one was closed. Release old mappings before reusing a slot.
                Win32JoystickDispatch dispatch;
                DispatchPendingGamepads(window, window->m_Callbacks.m_PendingGamepadDisconnects, WINDOW_GAMEPAD_EVENT_DISCONNECTED);
                DispatchPendingGamepads(window, window->m_Callbacks.m_PendingGamepadConnects, WINDOW_GAMEPAD_EVENT_CONNECTED);
            }
        }

        SelectConsoleWindow();
        return WINDOW_RESULT_OK;
    }

    void SetWindowWillCloseCallback(HWindow window, WindowWillCloseCallback callback)
    {
        window->m_WillCloseCallback = callback;
    }

    void RequestClose(HWindow window)
    {
        if (window->m_Ready)
        {
            SendMessageW(window->m_Window, WM_CLOSE, 0, 0);
        }
    }

    void CloseWindow(HWindow window)
    {
        if (!window->m_Window)
        {
            return;
        }

        UpdateWindowPlacement(window, true);
        window->m_Ready = false;
        window->m_WillCloseCallback.Run();

        SelectConsoleWindow();
        Win32UpdateCursor(window, false);
        DeleteWindowPlacement(window);
        Win32OpenGLDestroy(window);
        EGLDestroyWindow(window->m_EGL);
        SetWindowLongPtrW(window->m_Window, GWLP_USERDATA, 0);
        DestroyWindow(window->m_Window);
        if (window->m_HiddenCursor)
        {
            DestroyCursor(window->m_HiddenCursor);
        }

        Win32InputCallbacks callbacks = window->m_Callbacks;
        HWindow next = window->m_Next;
        double wheel = window->m_Wheel;
        window->~dmWindow();
        new (window) dmWindow();
        window->m_Callbacks = callbacks;
        window->m_Next = next;
        window->m_Wheel = wheel;
    }

    void ShowWindow(HWindow window)
    {
        HWND hwnd = window->m_Window;
        const bool focus = window->m_Params.m_FocusOnShow;
        // Show and activate together, even when the launcher specified SW_HIDE.
        UINT flags = SWP_SHOWWINDOW | SWP_NOMOVE | SWP_NOSIZE;
        if (!focus)
        {
            flags |= SWP_NOACTIVATE;
        }

        SetWindowPos(hwnd, HWND_TOP, 0, 0, 0, 0, flags);
        // Each activation call can synchronously invoke a callback that closes or replaces the HWND.
        if (focus && (HWindow)GetWindowLongPtrW(hwnd, GWLP_USERDATA) == window)
        {
            const bool foreground = GetForegroundWindow() == hwnd || SetForegroundWindow(hwnd);
            // A background window can still reclaim its thread's keyboard focus from its own child.
            if ((HWindow)GetWindowLongPtrW(hwnd, GWLP_USERDATA) == window && (foreground || IsChild(hwnd, GetFocus())))
            {
                SetFocus(hwnd);
            }
        }

        if ((HWindow)GetWindowLongPtrW(hwnd, GWLP_USERDATA) == window)
        {
            WindowPlacementShown(window);
        }
    }

    void HideWindow(HWindow window)
    {
        ::ShowWindow(window->m_Window, SW_HIDE);
    }

    void IconifyWindow(HWindow window)
    {
        ::ShowWindow(window->m_Window, SW_MINIMIZE);
    }

    void PollEvents(HWindow)
    {
        DWORD thread = GetCurrentThreadId();
        struct PendingResize
        {
            HWindow  m_Handle;
            HWND     m_Window;
            uint32_t m_ResizeCount;
        };
        dmArray<PendingResize> pending_resizes;
        for (HWindow current = g_Win32.m_Windows; current; current = current->m_Next)
        {
            if (!current->m_Ready || current->m_EventThread != thread)
            {
                continue;
            }

            current->m_Focus.m_DispatchEnabled = true;
            if (TakeWindowPlacementResize(current, current->m_ResizeCallbackCount))
            {
                if (pending_resizes.Full())
                {
                    pending_resizes.OffsetCapacity(4);
                }

                PendingResize item = { current, current->m_Window, current->m_ResizeCallbackCount };
                pending_resizes.Push(item);
            }
        }

        DispatchPendingWindowFocus();

        // A deferred callback can close its own window or another one in the same poll.
        for (uint32_t i = 0; i < pending_resizes.Size(); ++i)
        {
            const PendingResize& item = pending_resizes[i];
            HWindow current = item.m_Handle;
            if ((HWindow)GetWindowLongPtrW(item.m_Window, GWLP_USERDATA) == current && current->m_ResizeCallbackCount == item.m_ResizeCount)
            {
                NotifyWindowResize(current, current->m_Params, current->m_ResizeCallbackCount);
            }
        }

        MSG msg;
        while (PeekMessageW(&msg, 0, 0, 0, PM_REMOVE))
        {
            if (msg.message == WM_QUIT)
            {
                for (HWindow current = g_Win32.m_Windows; current; current = current->m_Next)
                {
                    if (current->m_Ready && current->m_EventThread == thread)
                    {
                        PostMessageW(current->m_Window, WM_CLOSE, 0, 0);
                    }
                }

                continue;
            }

            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }

        // Windows can consume key-up for overlapping Shift keys and the Win+V shortcut.
        HWND focus = GetFocus();
        for (HWindow current = g_Win32.m_Windows; focus && current; current = current->m_Next)
        {
            if (current->m_Window == focus)
            {
                const int modifiers[][2] = {
                    { VK_LSHIFT, PLATFORM_KEY_LSHIFT }, { VK_RSHIFT, PLATFORM_KEY_RSHIFT },
                    { VK_LWIN, PLATFORM_KEY_LSUPER }, { VK_RWIN, PLATFORM_KEY_RSUPER }
                };
                for (unsigned i = 0; i < sizeof(modifiers) / sizeof(modifiers[0]); ++i)
                {
                    if (current->m_Input.m_Keys[modifiers[i][1]] && !(GetKeyState(modifiers[i][0]) & 0x8000))
                    {
                        current->m_Input.m_Keys[modifiers[i][1]] = 0;
                    }
                }

                break;
            }
        }

        // A native child can gain or lose focus without sending a focus message to the game window.
        HWND focus_root = GetAncestor(focus, GA_ROOT);
        HWindow cursor_owner = 0;
        bool poll_gamepads = false;
        for (HWindow current = g_Win32.m_Windows; current; current = current->m_Next)
        {
            if (current->m_Ready && current->m_EventThread == thread)
            {
                if (current->m_PendingButtonReset)
                {
                    HWND capture = GetCapture();
                    // GetParent follows both child windows and the owners of popups.
                    HWND ancestor = capture;
                    while (ancestor && ancestor != current->m_Window)
                    {
                        ancestor = GetParent(ancestor);
                    }

                    // An unowned helper can borrow capture on this thread while the game keeps focus.
                    if (ancestor || (capture && focus_root == current->m_Window))
                    {
                        ReconcileCapturedButtons(current);
                        if (capture == current->m_Window)
                        {
                            // No further button message may arrive after the child returns capture.
                            // Native code may have acquired capture again, so leave it intact.
                            current->m_PendingButtonReset = false;
                        }
                    }
                    else
                    {
                        memset(current->m_Input.m_Buttons, 0, sizeof(current->m_Input.m_Buttons));
                        current->m_PendingButtonReset = false;
                        current->m_CapturedForButtons = false;
                    }
                }

                UpdateWindowPlacement(current, false);
                if (current->m_Window == focus_root && current->m_CursorLocked)
                {
                    cursor_owner = current;
                }
                else if (current->m_CursorCaptured)
                {
                    Win32UpdateCursor(current, false);
                }

                poll_gamepads |= current->m_Callbacks.m_Gamepad != 0;
            }
        }

        if (cursor_owner)
        {
            Win32UpdateCursor(cursor_owner, true);
            Win32CenterCursor(cursor_owner);
        }

        Win32PollJoysticks(poll_gamepads, GetTickCount());
    }

    void SetWindowSize(HWindow window, uint32_t width, uint32_t height)
    {
        const HWND hwnd = window->m_Window;
        const uint32_t count = window->m_ResizeCallbackCount;
        WindowPlacementSizeRequested(window);
        ApplyPlacementSize(window, width, height);
        // SetWindowPos can synchronously deliver a resize callback that closes or replaces the HWND.
        if ((HWindow)GetWindowLongPtrW(hwnd, GWLP_USERDATA) != window)
        {
            return;
        }

        ClampWindowPlacement(window);
        if ((HWindow)GetWindowLongPtrW(hwnd, GWLP_USERDATA) == window && window->m_Ready && window->m_ResizeCallbackCount == count)
        {
            NotifyWindowResize(window, window->m_Params, window->m_ResizeCallbackCount);
        }
    }

    void SetWindowPosition(HWindow window, int32_t x, int32_t y)
    {
        Win32MoveClient(window, x, y);
    }

    uint32_t GetWindowWidth(HWindow window)
    {
        return window->m_Width;
    }

    uint32_t GetWindowHeight(HWindow window)
    {
        return window->m_Height;
    }

    uint32_t GetWindowResizeGeneration(HWindow window)
    {
        return window->m_ResizeGeneration;
    }

    bool GetWindowClientSize(HWindow window, uint32_t* width, uint32_t* height)
    {
        if (!window->m_Ready)
        {
            return false;
        }

        *width = window->m_Width;
        *height = window->m_Height;
        return true;
    }

    bool IsWindowResizeSupported(HWindow window)
    {
        return window->m_Ready && !window->m_Params.m_Fullscreen;
    }

    float GetDisplayScaleFactor(HWindow window)
    {
        return window->m_Scale;
    }

    HWND GetWindowsHWND(HWindow window)
    {
        return window ? window->m_Window : 0;
    }

    HGLRC GetWindowsHGLRC(HWindow window)
    {
        return window ? window->m_Context : 0;
    }

    NativeWindowId GetNativeWindowId(HWindow window)
    {
        NativeWindowId id = {};
        if (window && window->m_Ready)
        {
            id.m_Type = NATIVE_WINDOW_TYPE_WIN32;
            id.m_Id = (uintptr_t)window->m_Window;
        }

        return id;
    }

    uint32_t GetWindowStateParam(HWindow window, WindowState state)
    {
        switch (state)
        {
            case WINDOW_STATE_OPENED:
            {
                return window->m_Ready;
            }
            case WINDOW_STATE_ACTIVE:
            {
                return window->m_Window && GetForegroundWindow() == window->m_Window;
            }
            case WINDOW_STATE_ICONIFIED:
            {
                return window->m_Window && IsIconic(window->m_Window);
            }
            case WINDOW_STATE_HIGH_DPI:
            {
                return window->m_Params.m_HighDPI;
            }
            case WINDOW_STATE_SAMPLE_COUNT:
            {
                return window->m_Samples;
            }
            case WINDOW_STATE_FSAA_SAMPLES:
            {
                return window->m_Params.m_Samples;
            }
            case WINDOW_STATE_REFRESH_RATE:
            {
                MONITORINFOEXW monitor = {};
                monitor.cbSize = sizeof(monitor);
                DEVMODEW mode = {};
                mode.dmSize = sizeof(mode);
                if (GetMonitorInfoW(MonitorFromWindow(window->m_Window, MONITOR_DEFAULTTONEAREST), &monitor) &&
                    EnumDisplaySettingsW(monitor.szDevice, ENUM_CURRENT_SETTINGS, &mode))
                {
                    return mode.dmDisplayFrequency > 1 ? mode.dmDisplayFrequency : 0;
                }

                return 0;
            }
            case WINDOW_STATE_AUX_CONTEXT:
            {
                return window->m_AuxContext != 0 || EGLHasAuxContext(window->m_EGL);
            }
            default:
            {
                break;
            }
        }

        if (window->m_EGL)
        {
            return EGLGetConfigParam(window->m_EGL, state);
        }

        PIXELFORMATDESCRIPTOR format = {};
        if (window->m_DC)
        {
            DescribePixelFormat(window->m_DC, GetPixelFormat(window->m_DC), sizeof(format), &format);
        }

        switch (state)
        {
            case WINDOW_STATE_RED_BITS:
            {
                return format.cRedBits;
            }
            case WINDOW_STATE_GREEN_BITS:
            {
                return format.cGreenBits;
            }
            case WINDOW_STATE_BLUE_BITS:
            {
                return format.cBlueBits;
            }
            case WINDOW_STATE_ALPHA_BITS:
            {
                return format.cAlphaBits;
            }
            case WINDOW_STATE_DEPTH_BITS:
            {
                return format.cDepthBits;
            }
            case WINDOW_STATE_STENCIL_BITS:
            {
                return format.cStencilBits;
            }
            case WINDOW_STATE_ACCUM_RED_BITS:
            {
                return format.cAccumRedBits;
            }
            case WINDOW_STATE_ACCUM_GREEN_BITS:
            {
                return format.cAccumGreenBits;
            }
            case WINDOW_STATE_ACCUM_BLUE_BITS:
            {
                return format.cAccumBlueBits;
            }
            case WINDOW_STATE_ACCUM_ALPHA_BITS:
            {
                return format.cAccumAlphaBits;
            }
            case WINDOW_STATE_AUX_BUFFERS:
            {
                return format.cAuxBuffers;
            }
            case WINDOW_STATE_STEREO:
            {
                return (format.dwFlags & PFD_STEREO) != 0;
            }
            case WINDOW_STATE_ACCELERATED:
            {
                return window->m_Context && !(format.dwFlags & PFD_GENERIC_FORMAT);
            }
            default:
            {
                return 0;
            }
        }
    }

    bool GetSafeArea(HWindow window, WindowSafeArea* area)
    {
        memset(area, 0, sizeof(*area));
        area->m_Width = window->m_Width;
        area->m_Height = window->m_Height;
        return true;
    }

    uint32_t GetReservedAreas(HWindow, const WindowReservedArea** areas)
    {
        *areas = 0;
        return 0;
    }

    void GetReservedAreas(HWindow, dmArray<WindowReservedArea>& areas)
    {
        areas.SetSize(0);
    }

    uint32_t GetTouchData(HWindow, WindowTouchData*, uint32_t)
    {
        return 0;
    }

    bool IsMouseLeftButtonFromTouch(HWindow)
    {
        return false;
    }

    bool IsMousePositionFromTouch(HWindow)
    {
        return false;
    }

    bool GetAcceleration(HWindow, float*, float*, float*)
    {
        return false;
    }

    int32_t TriggerCloseCallback(HWindow window)
    {
        return window->m_Params.m_CloseCallback ? window->m_Params.m_CloseCallback(window->m_Params.m_CloseCallbackUserData) : 1;
    }

    void Win32NotifyGamepad(int index, WindowGamepadEvent event)
    {
        // A device query can report a disconnect outside the normal joystick poll.
        Win32JoystickDispatch dispatch;
        for (HWindow window = g_Win32.m_Windows; window; window = window->m_Next)
        {
            Win32InputCallbacks& callbacks = window->m_Callbacks;
            if (!callbacks.m_Gamepad)
            {
                continue;
            }

            if (window->m_Ready && !callbacks.m_PendingGamepadDisconnects && !callbacks.m_PendingGamepadConnects)
            {
                callbacks.m_Gamepad(callbacks.m_GamepadData, index, event);
                continue;
            }

            // Fold changes while closed and during the first poll on reopen. A short-lived arrival cancels out.
            const uint16_t bit = 1u << index;
            if (event == WINDOW_GAMEPAD_EVENT_CONNECTED)
            {
                callbacks.m_PendingGamepadConnects |= bit;
            }
            else if (callbacks.m_PendingGamepadConnects & bit)
            {
                callbacks.m_PendingGamepadConnects &= ~bit;
            }
            else
            {
                callbacks.m_PendingGamepadDisconnects |= bit;
            }
        }
    }

}
