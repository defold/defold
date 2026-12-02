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

#ifndef DM_PLATFORM_WINDOW_CPP_H
#define DM_PLATFORM_WINDOW_CPP_H

#include <dlib/array.h>

#include "window.h"

namespace dmPlatform
{
    enum NativeWindowType
    {
        NATIVE_WINDOW_TYPE_NONE,
        NATIVE_WINDOW_TYPE_WIN32,
        NATIVE_WINDOW_TYPE_COCOA,
        NATIVE_WINDOW_TYPE_X11,
    };

    struct NativeWindowId
    {
        NativeWindowType m_Type;
        uint64_t         m_Id;
    };

    // The graphics adapter can finish using the drawable before native teardown.
    struct WindowGraphicsCloseCallback
    {
        void  (*m_Callback)(void*);
        void* m_UserData;

        void Run()
        {
            WindowGraphicsCloseCallback callback = *this;
            *this = {};
            if (callback.m_Callback)
            {
                callback.m_Callback(callback.m_UserData);
            }
        }

    };

#if defined(DM_PLATFORM_MACOS) || defined(DM_PLATFORM_WINDOWS) || defined(DM_PLATFORM_LINUX)
    void SetWindowGraphicsCloseCallback(HWindow window, WindowGraphicsCloseCallback callback);
#else
    inline void SetWindowGraphicsCloseCallback(HWindow, WindowGraphicsCloseCallback)
    {
    }

#endif

    struct WindowPressedInput
    {
        uint8_t m_Keys[349], m_Buttons[8];
    };

    struct WindowFocusState
    {
        const WindowPressedInput* m_ReportedInput = 0;
        bool                      m_Focused, m_DispatchEnabled;

        ~WindowFocusState();
    };

    inline const WindowPressedInput& ReportedWindowInput(const WindowFocusState& state, const WindowPressedInput& current)
    {
        return state.m_ReportedInput ? *state.m_ReportedInput : current;
    }

    void WindowFocusChanged(WindowFocusState& state, const WindowCreateParams& params, bool focused, const WindowPressedInput& input);
    void DispatchPendingWindowFocus();
    void NotifyWindowResize(HWindow window, const WindowCreateParams& params, uint32_t& resize_count);

    HWindow        NewWindow();
    // Release the handle and any native window it still owns.
    void           DeleteWindow(HWindow window);
    WindowResult   OpenWindow(HWindow window, const WindowCreateParams& params);
    // Close the native window. The handle can be opened again.
    void           CloseWindow(HWindow window);
#if defined(DM_PLATFORM_MACOS) || defined(DM_PLATFORM_WINDOWS) || defined(DM_PLATFORM_LINUX)
    // Deliver a desktop close request. The application can defer teardown until after the frame.
    void           RequestClose(HWindow window);
#endif

    void           ShowWindow(HWindow window);
    void           IconifyWindow(HWindow window);
    void           PollEvents(HWindow window);

    uint32_t       GetWindowWidth(HWindow window);
    uint32_t       GetWindowHeight(HWindow window);
    // Actual client dimensions in SetWindowSize units; never inferred from display scale.
    // Backends without separate client metrics fall back to their existing window width/height.
    bool           GetWindowClientSize(HWindow window, uint32_t* width, uint32_t* height);
    bool           IsWindowResizeSupported(HWindow window);
    // Borrowed OS identifier for tools in the same desktop session: HWND, CGWindowID, or X11 Window.
    // Call on the window owner thread. Valid only while the native window exists; IDs may be reused.
    // Null, closed, and unsupported windows (including Wayland) return NONE with ID zero.
    NativeWindowId GetNativeWindowId(HWindow window);
    uint32_t       GetWindowStateParam(HWindow window, WindowState state);
    float          GetDisplayScaleFactor(HWindow window);
    // Logical density in dots per inch, as reported by the backend. 96 when the platform cannot
    // report one.
    float          GetDisplayDensity(HWindow window);
    // Density of a display with the given physical width and framebuffer width. Shared by the
    // backends and by the tests, which cannot create a display.
    float          CalculateDisplayDensity(int32_t physical_width_mm, float pixel_width);
    uintptr_t      GetProcAddress(HWindow window, const char* proc_name);

    int32_t        GetKey(HWindow window, int32_t code);
    int32_t        GetMouseButton(HWindow window, int32_t button);
    int32_t        GetMouseWheel(HWindow window);
    void           GetMousePosition(HWindow window, int32_t* x, int32_t* y);
    bool           IsMouseLeftButtonFromTouch(HWindow window);
    bool           IsMousePositionFromTouch(HWindow window);
    uint32_t       GetTouchData(HWindow window, WindowTouchData* touch_data, uint32_t touch_data_count);
    bool           GetAcceleration(HWindow window, float* x, float* y, float* z);
    bool           GetSafeArea(HWindow window, WindowSafeArea* out);
    uint32_t       GetReservedAreas(HWindow window, const WindowReservedArea** areas);
    void           GetReservedAreas(HWindow window, dmArray<WindowReservedArea>& areas);

    // Native rectangles use a top-left origin. Clip before rounding so a region
    // outside the view cannot become a one-pixel occlusion along its edge.
    bool           ConvertReservedArea(double left, double top, double right, double bottom,
                                       double view_width, double view_height,
                                       uint32_t window_width, uint32_t window_height, WindowReservedArea* out);

    const char*    GetJoystickDeviceName(HWindow window, uint32_t joystick_index);
    const char*    GetJoystickDeviceGuid(HWindow window, uint32_t joystick_index);
    uint32_t       GetJoystickAxes(HWindow window, uint32_t joystick_index, float* values, uint32_t values_capacity);
    uint32_t       GetJoystickHats(HWindow window, uint32_t joystick_index, uint8_t* values, uint32_t values_capacity);
    uint32_t       GetJoystickButtons(HWindow window, uint32_t joystick_index, uint8_t* values, uint32_t values_capacity);

    void           SetDeviceState(HWindow window, WindowDeviceState state, bool op1);
    void           SetDeviceState(HWindow window, WindowDeviceState state, bool op1, bool op2);
    bool           GetDeviceState(HWindow window, WindowDeviceState state);
    bool           GetDeviceState(HWindow window, WindowDeviceState state, int32_t op1);

    void           SetWindowTitle(HWindow window, const char* title);
    void           SetWindowSize(HWindow window, uint32_t width, uint32_t height);
    void           SetWindowPosition(HWindow window, int32_t x, int32_t y);
    void           SetSwapInterval(HWindow window, uint32_t swap_interval);
    void           SetKeyboardCharCallback(HWindow window, FWindowAddKeyboardCharCallback cb, void* user_data);
    void           SetKeyboardMarkedTextCallback(HWindow window, FWindowSetMarkedTextCallback cb, void* user_data);
    void           SetKeyboardDeviceChangedCallback(HWindow window, FWindowDeviceChangedCallback cb, void* user_data);
    void           SetGamepadEventCallback(HWindow window, FWindowGamepadEventCallback cb, void* user_data);

    void           HideWindow(HWindow window);
    void           SwapBuffers(HWindow window);
    void*          AcquireAuxContext(HWindow window);
    void           UnacquireAuxContext(HWindow window, void* aux_context);

    int32_t        TriggerCloseCallback(HWindow window);
}

#endif // DM_PLATFORM_WINDOW_CPP_H
