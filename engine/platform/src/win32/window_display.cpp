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

#include "window_win32.h"
#include "platform_context.h"

#include <dlib/hash.h>
#include <dlib/math.h>

namespace dmPlatform
{
    void Win32InitDpi()
    {
        Win32DisplayContext& display = g_Win32.m_Display;
        HMODULE user = GetModuleHandleW(L"user32.dll");
        display.m_WindowDpi = (WindowDpiFn)::GetProcAddress(user, "GetDpiForWindow");
        display.m_AdjustFrame = (AdjustFrameFn)::GetProcAddress(user, "AdjustWindowRectExForDpi");
        display.m_Scaling = LoadLibraryW(L"shcore.dll");
        if (display.m_Scaling)
        {
            display.m_MonitorDpi = (MonitorDpiFn)::GetProcAddress(display.m_Scaling, "GetDpiForMonitor");
        }

        // DPI awareness belongs to the process and survives deletion of the last window.
        if (g_Win32.m_DpiAwarenessRequested)
        {
            return;
        }

        g_Win32.m_DpiAwarenessRequested = true;
        typedef BOOL (WINAPI* SetContextFn)(HANDLE);
        SetContextFn set_context = (SetContextFn)::GetProcAddress(user, "SetProcessDpiAwarenessContext");
        if (set_context && (set_context((HANDLE)(intptr_t)-4) || GetLastError() == ERROR_ACCESS_DENIED))
        {
            return;
        }

        typedef HRESULT (WINAPI* SetAwarenessFn)(int);
        SetAwarenessFn set_awareness = display.m_Scaling ? (SetAwarenessFn)::GetProcAddress(display.m_Scaling, "SetProcessDpiAwareness") : 0;
        if (set_awareness)
        {
            set_awareness(2); // PROCESS_PER_MONITOR_DPI_AWARE
        }
        else
        {
            SetProcessDPIAware();
        }
    }

    void Win32ShutdownDisplay()
    {
        Win32DisplayContext& display = g_Win32.m_Display;
        if (display.m_Scaling)
        {
            FreeLibrary(display.m_Scaling);
        }

        display = Win32DisplayContext();
    }

    float Win32MonitorScale(HMONITOR monitor)
    {
        if (g_Win32.m_Display.m_MonitorDpi)
        {
            UINT x, y;
            return SUCCEEDED(g_Win32.m_Display.m_MonitorDpi(monitor, 0, &x, &y)) ? x / 96.0f : 0.0f;
        }

        HDC dc = GetDC(0);
        int dpi = dc ? GetDeviceCaps(dc, LOGPIXELSX) : 0;
        if (dc)
        {
            ReleaseDC(0, dc);
        }

        return dpi / 96.0f;
    }

    float Win32WindowScale(HWindow window)
    {
        if (g_Win32.m_Display.m_WindowDpi)
        {
            return g_Win32.m_Display.m_WindowDpi(window->m_Window) / 96.0f;
        }

        return Win32MonitorScale(MonitorFromWindow(window->m_Window, MONITOR_DEFAULTTONEAREST));
    }

    void Win32AdjustFrame(RECT* rect, DWORD style, DWORD ex_style, UINT dpi)
    {
        if (!g_Win32.m_Display.m_AdjustFrame || !g_Win32.m_Display.m_AdjustFrame(rect, style, FALSE, ex_style, dpi))
        {
            AdjustWindowRectEx(rect, style, FALSE, ex_style);
        }
    }

    static BOOL CALLBACK HashMonitorGeometry(HMONITOR monitor, HDC, LPRECT, LPARAM data)
    {
        Win32DisplayLayout* layout = (Win32DisplayLayout*)data;
        MONITORINFO info = { sizeof(info) };
        if (!GetMonitorInfoW(monitor, &info))
        {
            layout->m_Count = 0;
            return FALSE;
        }

        // Monitor bounds, work area and primary status determine placement. Enumeration order can vary.
        layout->m_Hash += dmHashBufferNoReverse64(&info, sizeof(info));
        ++layout->m_Count;
        return TRUE;
    }

    bool Win32UpdateDisplayLayout()
    {
        Win32DisplayLayout& previous = g_Win32.m_Display.m_Layout;
        Win32DisplayLayout current = {};
        if (!EnumDisplayMonitors(0, 0, HashMonitorGeometry, (LPARAM)&current) || !current.m_Count)
        {
            return false;
        }

        bool changed = current.m_Hash != previous.m_Hash || current.m_Count != previous.m_Count;
        previous = current;
        return changed;
    }

    static WindowPlacement::Rect ToRect(const RECT& rect)
    {
        WindowPlacement::Rect out;
        out.m_X = rect.left;
        out.m_Y = rect.top;
        out.m_Width = rect.right - rect.left;
        out.m_Height = rect.bottom - rect.top;
        return out;
    }

    static uint64_t MonitorNameHash(const WCHAR* adapter_name)
    {
        // Version-one player state hashes the UTF-8 display description, with the adapter as fallback.
        DISPLAY_DEVICEW display = { sizeof(display) };
        for (DWORD i = 0; EnumDisplayDevicesW(adapter_name, i, &display, 0); ++i)
        {
            if (display.StateFlags & DISPLAY_DEVICE_ACTIVE)
            {
                char name[512];
                if (WideCharToMultiByte(CP_UTF8, 0, display.DeviceString, -1, name, sizeof(name), 0, 0))
                {
                    return dmHashString64(name);
                }
            }
        }

        for (DWORD i = 0; EnumDisplayDevicesW(0, i, &display, 0); ++i)
        {
            if (wcscmp(display.DeviceName, adapter_name) == 0)
            {
                char name[512];
                if (WideCharToMultiByte(CP_UTF8, 0, display.DeviceString, -1, name, sizeof(name), 0, 0))
                {
                    return dmHashString64(name);
                }

                break;
            }
        }

        return 0;
    }

    static bool ReadMonitor(HMONITOR monitor, WindowPlacement::Monitor* out, bool* primary)
    {
        MONITORINFOEXW info = {};
        info.cbSize = sizeof(info);
        if (!GetMonitorInfoW(monitor, &info))
        {
            return false;
        }

        out->m_WorkArea = ToRect(info.rcWork);
        out->m_NameHash = MonitorNameHash(info.szDevice);
        out->m_ScaleX = out->m_ScaleY = Win32MonitorScale(monitor);
        *primary = (info.dwFlags & MONITORINFOF_PRIMARY) != 0;
        return true;
    }

    bool Win32GetMonitor(const WindowPlacement::Rect& client, WindowPlacement::Monitor* out)
    {
        RECT rect;
        rect.left = client.m_X;
        rect.top = client.m_Y;
        rect.right = client.m_X + client.m_Width;
        rect.bottom = client.m_Y + client.m_Height;
        bool primary;
        return ReadMonitor(MonitorFromRect(&rect, MONITOR_DEFAULTTOPRIMARY), out, &primary);
    }

    static BOOL CALLBACK CollectDisplay(HMONITOR monitor, HDC, LPRECT, LPARAM data)
    {
        WindowPlacement::Monitor display = {};
        bool primary;
        if (ReadMonitor(monitor, &display, &primary))
        {
            dmArray<WindowPlacement::Monitor>& displays = *(dmArray<WindowPlacement::Monitor>*)data;
            if (displays.Full())
            {
                displays.OffsetCapacity(4);
            }

            displays.Push(display);
            if (primary)
            {
                displays.Back() = displays[0];
                displays[0] = display;
            }
        }

        return TRUE;
    }

    void Win32GetDisplays(dmArray<WindowPlacement::Monitor>& displays)
    {
        EnumDisplayMonitors(0, 0, CollectDisplay, (LPARAM)&displays);
    }

    WindowPlacement::Rect Win32ClientRect(HWindow window)
    {
        RECT rect = {};
        GetClientRect(window->m_Window, &rect);
        POINT point = {};
        ClientToScreen(window->m_Window, &point);
        WindowPlacement::Rect result = { point.x, point.y, rect.right, rect.bottom };
        return result;
    }

    Win32Frame Win32FrameInsets(HWindow window)
    {
        RECT frame = {};
        GetWindowRect(window->m_Window, &frame);
        WindowPlacement::Rect client = Win32ClientRect(window);
        Win32Frame insets;
        insets.m_Left = client.m_X - frame.left;
        insets.m_Top = client.m_Y - frame.top;
        insets.m_Right = frame.right - client.m_X - client.m_Width;
        insets.m_Bottom = frame.bottom - client.m_Y - client.m_Height;
        return insets;
    }

    bool Win32MoveClient(HWindow window, int x, int y)
    {
        const HWND hwnd = window->m_Window;
        Win32Frame frame = Win32FrameInsets(window);
        SetWindowPos(hwnd, 0, x - frame.m_Left, y - frame.m_Top, 0, 0, SWP_NOACTIVATE | SWP_NOZORDER | SWP_NOSIZE);
        return (HWindow)GetWindowLongPtrW(hwnd, GWLP_USERDATA) == window;
    }

    void ApplyPlacementSize(HWindow window, int width, int height)
    {
        RECT rect = { 0, 0, width, height };
        Win32AdjustFrame(&rect, (DWORD)GetWindowLongPtrW(window->m_Window, GWL_STYLE),
                         (DWORD)GetWindowLongPtrW(window->m_Window, GWL_EXSTYLE), (UINT)(window->m_Scale * 96.0f + 0.5f));
        SetWindowPos(window->m_Window, 0, 0, 0, rect.right - rect.left, rect.bottom - rect.top, SWP_NOACTIVATE | SWP_NOZORDER | SWP_NOMOVE);
    }

    bool NormalPlacementWindow(HWindow window)
    {
        return window->m_Window && !window->m_Params.m_Fullscreen && !IsIconic(window->m_Window) && !IsZoomed(window->m_Window);
    }

    WindowPlacement::Data*& GetPlacementStorage(HWindow window)
    {
        return window->m_Placement;
    }

    float GetDisplayDensity(HWindow window)
    {
        MONITORINFOEXW info = {};
        info.cbSize = sizeof(info);
        DEVMODEW mode = {};
        mode.dmSize = sizeof(mode);
        // The display mode gives physical pixels even when Windows virtualizes the caller's monitor bounds.
        if (!GetMonitorInfoW(MonitorFromWindow(window->m_Window, MONITOR_DEFAULTTOPRIMARY), &info) ||
            !EnumDisplaySettingsW(info.szDevice, ENUM_CURRENT_SETTINGS, &mode))
        {
            return 96.0f;
        }

        HDC dc = CreateDCW(L"DISPLAY", info.szDevice, 0, 0);
        if (!dc)
        {
            return 96.0f;
        }

        int mm = GetDeviceCaps(dc, HORZSIZE);
        DeleteDC(dc);
        return CalculateDisplayDensity(mm, (float)mode.dmPelsWidth);
    }

}
