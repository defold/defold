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

#include "window.hpp"

#include <math.h>
#include <string.h>

#if defined(DM_PLATFORM_MACOS)
#include <jc/ringbuffer.h>
#endif

namespace dmPlatform
{
    void WindowMouseButtons::Set(int32_t button, bool down)
    {
        if ((unsigned)button >= BUTTON_COUNT || down == m_Down[button])
        {
            return;
        }

        m_Down[button] = down;
        // Changes alternate, so a count and the latest state preserve their order.
        // Keep up to a double click. On overflow discard a pair to preserve the final state.
        const uint8_t max_pending = 4;
        uint8_t& pending = m_Pending[button];
        if (pending == max_pending)
        {
            pending -= 2;
        }

        ++pending;
    }

    bool WindowMouseButtons::Consume(int32_t button, bool polled_down)
    {
        if ((unsigned)button >= BUTTON_COUNT)
        {
            return false;
        }

        uint8_t& pending = m_Pending[button];
        if (polled_down != m_Down[button])
        {
            // Touch emulation can change the polled state without a mouse event.
            m_Down[button] = polled_down;
            pending = 0;
        }

        if (pending)
        {
            --pending;
        }

        // An odd number of remaining changes puts this sample opposite the latest state.
        return (pending & 1) ? !polled_down : polled_down;
    }

    void NotifyWindowResize(HWindow window, const WindowCreateParams& params, uint32_t& resize_count)
    {
        if (params.m_ResizeCallback)
        {
            ++resize_count;
            params.m_ResizeCallback(params.m_ResizeCallbackUserData, GetWindowWidth(window), GetWindowHeight(window));
        }
    }

#if defined(DM_PLATFORM_MACOS)
    struct WindowFocusEvent
    {
        WindowFocusState*    m_State;
        FWindowFocusCallback m_Callback;
        void*                m_UserData;
        WindowPressedInput   m_Input;
        bool                 m_Focused;
    };

    // Focus transfers span windows, but each native event thread has its own delivery order.
    static thread_local jc::RingBuffer<WindowFocusEvent> g_PendingFocus;
    static thread_local WindowFocusEvent* g_ReportingFocus;

    WindowFocusState::~WindowFocusState()
    {
        if (g_ReportingFocus && g_ReportingFocus->m_State == this)
        {
            g_ReportingFocus->m_State = 0;
        }

        for (uint32_t i = g_PendingFocus.Size(); i > 0; --i)
        {
            if (g_PendingFocus[i - 1].m_State == this)
            {
                g_PendingFocus.Erase(i - 1);
            }
        }
    }

    void DispatchPendingWindowFocus()
    {
        if (g_ReportingFocus)
        {
            return;
        }

        while (!g_PendingFocus.Empty() && g_PendingFocus[0].m_State->m_DispatchEnabled)
        {
            // A callback may enqueue more events, close either window or poll again.
            WindowFocusEvent event = g_PendingFocus.Pop();
            g_ReportingFocus = &event;
            event.m_State->m_ReportedInput = &event.m_Input;
            event.m_Callback(event.m_UserData, event.m_Focused);
            if (event.m_State)
            {
                event.m_State->m_ReportedInput = 0;
            }

            g_ReportingFocus = 0;
        }
    }

    void WindowFocusChanged(WindowFocusState& state, const WindowCreateParams& params, bool focused, const WindowPressedInput& input)
    {
        if (params.m_FocusCallback && state.m_Focused != focused)
        {
            state.m_Focused = focused;
            if (state.m_DispatchEnabled && g_PendingFocus.Empty() && !g_ReportingFocus)
            {
                params.m_FocusCallback(params.m_FocusCallbackUserData, focused);
                return;
            }

            // Deliver startup callbacks after graphics initialization, with the input visible at the transition.
            if (g_PendingFocus.Full())
            {
                g_PendingFocus.OffsetCapacity(4);
            }

            WindowFocusEvent event = { &state, params.m_FocusCallback, params.m_FocusCallbackUserData, input, focused };
            g_PendingFocus.Push(event);
        }
    }

#endif

    bool ConvertReservedArea(double left, double top, double right, double bottom,
                             double view_width, double view_height,
                             uint32_t window_width, uint32_t window_height, WindowReservedArea* out)
    {
        if (view_width <= 0.0 || view_height <= 0.0 || window_width == 0 || window_height == 0)
            return false;

        left = fmax(0.0, left);
        top = fmax(0.0, top);
        right = fmin(view_width, right);
        bottom = fmin(view_height, bottom);
        if (right <= left || bottom <= top)
            return false;

        const double scale_x = window_width / view_width;
        const double scale_y = window_height / view_height;
        const int32_t x = (int32_t)floor(left * scale_x);
        const int32_t y = (int32_t)floor(top * scale_y);
        const int32_t max_x = (int32_t)fmin(window_width, ceil(right * scale_x));
        const int32_t max_y = (int32_t)fmin(window_height, ceil(bottom * scale_y));
        out->m_X = x;
        out->m_Y = (int32_t)window_height - max_y;
        out->m_Width = max_x - x;
        out->m_Height = max_y - y;
        return true;
    }

#if defined(DM_PLATFORM_VENDOR)
    bool ConsumeMouseButton(HWindow window, int32_t button)
    {
        return GetMouseButton(window, button);
    }

    // Vendor backends can omit the query and use the reference display density.
    float GetDisplayDensity(HWindow window)
    {
        return 96.0f;
    }

    // Vendor backends without separate client metrics use their existing window dimensions.
    bool GetWindowClientSize(HWindow window, uint32_t* width, uint32_t* height)
    {
        if (!GetWindowStateParam(window, WINDOW_STATE_OPENED))
        {
            return false;
        }
        *width = GetWindowWidth(window);
        *height = GetWindowHeight(window);
        return true;
    }

    bool IsWindowResizeSupported(HWindow)
    {
        return false;
    }

    NativeWindowId GetNativeWindowId(HWindow)
    {
        NativeWindowId identity = {};
        return identity;
    }
#endif

    float CalculateDisplayDensity(int32_t physical_width_mm, float pixel_width)
    {
        // A driver that reports no physical size leaves nothing to divide by, and the CSS reference
        // density is the closest documented value in that case.
        if (physical_width_mm <= 0 || pixel_width <= 0.0f)
        {
            return 96.0f;
        }

        // One inch is 25.4 millimetres, so the density is the number of pixels in an inch of panel.
        return pixel_width * 25.4f / (float) physical_width_mm;
    }
}

extern "C"
{
    void WindowCreateParamsInitialize(WindowCreateParams* params)
    {
        if (!params)
        {
            return;
        }

        memset(params, 0, sizeof(*params));
        params->m_Width       = 640;
        params->m_Height      = 480;
        params->m_Samples     = 1;
        params->m_Title       = "Defold Application";
        params->m_FocusOnShow = 1;
    }

    HWindow WindowNew(void)
    {
        return dmPlatform::NewWindow();
    }

    WindowResult WindowOpen(HWindow window, const WindowCreateParams* params)
    {
        if (!params)
        {
            return WINDOW_RESULT_WINDOW_OPEN_ERROR;
        }

        return dmPlatform::OpenWindow(window, *params);
    }

    void WindowShow(HWindow window)
    {
        dmPlatform::ShowWindow(window);
    }

    void WindowIconify(HWindow window)
    {
        dmPlatform::IconifyWindow(window);
    }

    uint32_t WindowGetWidth(HWindow window)
    {
        return dmPlatform::GetWindowWidth(window);
    }

    uint32_t WindowGetHeight(HWindow window)
    {
        return dmPlatform::GetWindowHeight(window);
    }

    uint32_t WindowGetStateParam(HWindow window, WindowState state)
    {
        return dmPlatform::GetWindowStateParam(window, state);
    }

    float WindowGetDisplayScaleFactor(HWindow window)
    {
        return dmPlatform::GetDisplayScaleFactor(window);
    }

    float WindowGetDisplayDensity(HWindow window)
    {
        return dmPlatform::GetDisplayDensity(window);
    }

    void WindowSetSize(HWindow window, uint32_t width, uint32_t height)
    {
        dmPlatform::SetWindowSize(window, width, height);
    }

    void WindowClose(HWindow window)
    {
        dmPlatform::CloseWindow(window);
    }

    void WindowDelete(HWindow window)
    {
        dmPlatform::DeleteWindow(window);
    }

    void WindowPollEvents(HWindow window)
    {
        dmPlatform::PollEvents(window);
    }

    uintptr_t WindowGetProcAddress(HWindow window, const char* proc_name)
    {
        return dmPlatform::GetProcAddress(window, proc_name);
    }

    int32_t WindowGetKey(HWindow window, int32_t code)
    {
        return dmPlatform::GetKey(window, code);
    }

    int32_t WindowGetMouseButton(HWindow window, int32_t button)
    {
        return dmPlatform::GetMouseButton(window, button);
    }

    int32_t WindowGetMouseWheel(HWindow window)
    {
        return dmPlatform::GetMouseWheel(window);
    }

    void WindowGetMousePosition(HWindow window, int32_t* x, int32_t* y)
    {
        dmPlatform::GetMousePosition(window, x, y);
    }

    uint32_t WindowGetTouchData(HWindow window, WindowTouchData* touch_data, uint32_t touch_data_count)
    {
        return dmPlatform::GetTouchData(window, touch_data, touch_data_count);
    }

    bool WindowGetAcceleration(HWindow window, float* x, float* y, float* z)
    {
        return dmPlatform::GetAcceleration(window, x, y, z);
    }

    bool WindowGetSafeArea(HWindow window, WindowSafeArea* out)
    {
        return dmPlatform::GetSafeArea(window, out);
    }

    uint32_t WindowGetReservedAreas(HWindow window, const WindowReservedArea** areas)
    {
        return dmPlatform::GetReservedAreas(window, areas);
    }

    const char* WindowGetJoystickDeviceName(HWindow window, uint32_t joystick_index)
    {
        return dmPlatform::GetJoystickDeviceName(window, joystick_index);
    }

    const char* WindowGetJoystickDeviceGuid(HWindow window, uint32_t joystick_index)
    {
        return dmPlatform::GetJoystickDeviceGuid(window, joystick_index);
    }

    uint32_t WindowGetJoystickAxes(HWindow window, uint32_t joystick_index, float* values, uint32_t values_capacity)
    {
        return dmPlatform::GetJoystickAxes(window, joystick_index, values, values_capacity);
    }

    uint32_t WindowGetJoystickHats(HWindow window, uint32_t joystick_index, uint8_t* values, uint32_t values_capacity)
    {
        return dmPlatform::GetJoystickHats(window, joystick_index, values, values_capacity);
    }

    uint32_t WindowGetJoystickButtons(HWindow window, uint32_t joystick_index, uint8_t* values, uint32_t values_capacity)
    {
        return dmPlatform::GetJoystickButtons(window, joystick_index, values, values_capacity);
    }

    void WindowSetDeviceState(HWindow window, WindowDeviceState state, bool op1, bool op2)
    {
        dmPlatform::SetDeviceState(window, state, op1, op2);
    }

    bool WindowGetDeviceState(HWindow window, WindowDeviceState state, int32_t op1)
    {
        return dmPlatform::GetDeviceState(window, state, op1);
    }

    void WindowSetWindowTitle(HWindow window, const char* title)
    {
        dmPlatform::SetWindowTitle(window, title);
    }

    void WindowSetWindowPosition(HWindow window, int32_t x, int32_t y)
    {
        dmPlatform::SetWindowPosition(window, x, y);
    }

    void WindowSetSwapInterval(HWindow window, uint32_t swap_interval)
    {
        dmPlatform::SetSwapInterval(window, swap_interval);
    }

    void WindowSetKeyboardCharCallback(HWindow window, FWindowAddKeyboardCharCallback cb, void* user_data)
    {
        dmPlatform::SetKeyboardCharCallback(window, cb, user_data);
    }

    void WindowSetKeyboardMarkedTextCallback(HWindow window, FWindowSetMarkedTextCallback cb, void* user_data)
    {
        dmPlatform::SetKeyboardMarkedTextCallback(window, cb, user_data);
    }

    void WindowSetKeyboardDeviceChangedCallback(HWindow window, FWindowDeviceChangedCallback cb, void* user_data)
    {
        dmPlatform::SetKeyboardDeviceChangedCallback(window, cb, user_data);
    }

    void WindowSetGamepadEventCallback(HWindow window, FWindowGamepadEventCallback cb, void* user_data)
    {
        dmPlatform::SetGamepadEventCallback(window, cb, user_data);
    }

    void WindowHide(HWindow window)
    {
        dmPlatform::HideWindow(window);
    }

    void WindowSwapBuffers(HWindow window)
    {
        dmPlatform::SwapBuffers(window);
    }

    void* WindowAcquireAuxContext(HWindow window)
    {
        return dmPlatform::AcquireAuxContext(window);
    }

    void WindowUnacquireAuxContext(HWindow window, void* aux_context)
    {
        dmPlatform::UnacquireAuxContext(window, aux_context);
    }

    int32_t WindowTriggerCloseCallback(HWindow window)
    {
        return dmPlatform::TriggerCloseCallback(window);
    }
}
