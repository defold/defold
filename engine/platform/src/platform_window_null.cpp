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

#include <dlib/memprofile.h>
#include <dlib/array.h>
#include <dlib/log.h>

#include "window_desktop.h"
#include "window.hpp"
#include "platform_window_constants.h"
#include "platform_app.h"

#if defined(ANDROID)
#include "platform_window_android.h"
#endif

struct dmWindow
{
    dmPlatform::WindowWillCloseCallback m_WillCloseCallback;

    WindowCreateParams m_CreateParams;
    uint32_t           m_WindowWidth;
    uint32_t           m_WindowHeight;
    uint32_t           m_ResizeGeneration;
    uint32_t           m_WindowOpened : 1;
    uint32_t           m_StateCursor : 1;
    uint32_t           m_StateCursorLock : 1;
    uint32_t           m_StateCursorAccelerometer : 1;
    uint32_t           m_StateKeyboard            : 3;
};

namespace dmPlatform
{
#if !defined(DM_PLATFORM_VENDOR)
    bool GetWindowClientSize(HWindow window, uint32_t* width, uint32_t* height)
    {
        if (!window->m_WindowOpened)
        {
            return false;
        }
        *width = window->m_WindowWidth;
        *height = window->m_WindowHeight;
        return true;
    }

    bool IsWindowResizeSupported(HWindow window)
    {
        return window->m_WindowOpened && !window->m_CreateParams.m_Fullscreen;
    }

    NativeWindowId GetNativeWindowId(HWindow)
    {
        NativeWindowId identity = {};
        return identity;
    }
#endif

    HWindow NewWindow()
    {
        DM_MEMORY_SCOPE("Platform/Window");
        dmWindow* wnd = new dmWindow();
        memset(wnd, 0, sizeof(dmWindow));
        return wnd;
    }

    void DeleteWindow(HWindow window)
    {
        window->m_WillCloseCallback.Run();
        delete window;
    }

    WindowResult OpenWindow(HWindow window, const WindowCreateParams& params)
    {
        if (window->m_WindowOpened)
        {
            return WINDOW_RESULT_WINDOW_ALREADY_OPENED;
        }

        window->m_CreateParams = params;
        window->m_WindowOpened = 1;
        window->m_WindowWidth  = params.m_Width;
        window->m_WindowHeight = params.m_Height;

        return WINDOW_RESULT_OK;
    }

#if defined(DM_PLATFORM_MACOS) || defined(DM_PLATFORM_WINDOWS) || defined(DM_PLATFORM_LINUX)
    void SetWindowWillCloseCallback(HWindow window, WindowWillCloseCallback callback)
    {
        window->m_WillCloseCallback = callback;
    }

#endif

    void CloseWindow(HWindow window)
    {
        window->m_WillCloseCallback.Run();
        window->m_WindowOpened = 0;
        window->m_WindowWidth  = 0;
        window->m_WindowHeight = 0;
    }

#if defined(DM_PLATFORM_MACOS) || defined(DM_PLATFORM_WINDOWS) || defined(DM_PLATFORM_LINUX)
    void RequestClose(HWindow window)
    {
        if (window->m_WindowOpened)
        {
            TriggerCloseCallback(window);
        }
    }

#endif

    uint32_t GetWindowWidth(HWindow window)
    {
        return window->m_WindowWidth;
    }

    uint32_t GetWindowHeight(HWindow window)
    {
        return window->m_WindowHeight;
    }

    uint32_t GetWindowResizeGeneration(HWindow window)
    {
        return window->m_ResizeGeneration;
    }

    bool GetSafeArea(HWindow window, WindowSafeArea* out)
    {
        const uint32_t width = GetWindowWidth(window);
        const uint32_t height = GetWindowHeight(window);

        out->m_X = 0;
        out->m_Y = 0;
        out->m_Width = width;
        out->m_Height = height;
        out->m_InsetLeft = 0;
        out->m_InsetTop = 0;
        out->m_InsetRight = 0;
        out->m_InsetBottom = 0;

        return true;
    }

    void GetReservedAreas(HWindow window, dmArray<WindowReservedArea>& areas)
    {
        areas.SetSize(0);
    }

    uint32_t GetReservedAreas(HWindow window, const WindowReservedArea** areas)
    {
        *areas = 0;
        return 0;
    }

    uint32_t GetWindowStateParam(HWindow window, WindowState state)
    {
        switch(state)
        {
            case WINDOW_STATE_OPENED: return window->m_WindowOpened;
            case WINDOW_STATE_FSAA_SAMPLES: return window->m_CreateParams.m_Samples;
            default:break;
        }

        return 0;
    }

    float GetDisplayScaleFactor(HWindow window)
    {
        return 1.0f;
    }

#if !defined(DM_PLATFORM_VENDOR)
    float GetDisplayDensity(HWindow window)
    {
        // There is no display to query in the headless backend, so report the CSS reference density.
        // Reporting a nominal value instead of 0 keeps the density a total function: callers can
        // scale with it without special casing, and the value is the one a desktop driver that
        // reports no physical size also produces.
        return 96.0f;
    }
#endif

    uintptr_t GetProcAddress(HWindow window, const char* proc_name)
    {
        return 0;
    }

    int32_t GetKey(HWindow window, int32_t code)
    {
        return 0;
    }

    int32_t GetMouseButton(HWindow window, int32_t button)
    {
        return 0;
    }

    int32_t GetMouseWheel(HWindow window)
    {
        return 0;
    }

    bool IsMouseLeftButtonFromTouch(HWindow window)
    {
        return false;
    }

    bool IsMousePositionFromTouch(HWindow window)
    {
        return false;
    }

    void GetMousePosition(HWindow window, int32_t* x, int32_t* y)
    {
        if (x) *x = 0;
        if (y) *y = 0;
    }

    uint32_t GetTouchData(HWindow window, WindowTouchData* touch_data, uint32_t touch_data_count)
    {
        return 0;
    }

    bool GetAcceleration(HWindow window, float* x, float* y, float* z)
    {
        if (x) *x = 0.0f;
        if (y) *y = 0.0f;
        if (z) *z = 0.0f;
        return false;
    }

    const char* GetJoystickDeviceName(HWindow window, uint32_t joystick_index)
    {
        return 0;
    }

    const char* GetJoystickDeviceGuid(HWindow window, uint32_t joystick_index)
    {
        return 0;
    }

    uint32_t GetJoystickAxes(HWindow window, uint32_t joystick_index, float* values, uint32_t values_capacity)
    {
        return 0;
    }

    uint32_t GetJoystickHats(HWindow window, uint32_t joystick_index, uint8_t* values, uint32_t values_capacity)
    {
        return 0;
    }

    uint32_t GetJoystickButtons(HWindow window, uint32_t joystick_index, uint8_t* values, uint32_t values_capacity)
    {
        return 0;
    }

    void SetWindowTitle(HWindow window, const char* title)
    {}

    void SetWindowSize(HWindow window, uint32_t width, uint32_t height)
    {
        if (window->m_WindowWidth != width || window->m_WindowHeight != height)
        {
            ++window->m_ResizeGeneration;
        }

        window->m_WindowWidth  = width;
        window->m_WindowHeight = height;

        if (window->m_CreateParams.m_ResizeCallback)
        {
            window->m_CreateParams.m_ResizeCallback(window->m_CreateParams.m_ResizeCallbackUserData, width, height);
        }
    }

    void SetWindowPosition(HWindow window, int32_t x, int32_t y)
    {}

    void ShowWindow(HWindow window)
    {}

    void HideWindow(HWindow window)
    {}

    void SetSwapInterval(HWindow window, uint32_t swap_interval)
    {}

    void IconifyWindow(HWindow window)
    {}

    void PollEvents(HWindow window)
    {}

    void SwapBuffers(HWindow window)
    {}

    void SetDeviceState(HWindow window, WindowDeviceState state, bool op1)
    {
        SetDeviceState(window, state, op1, false);
    }

    void SetDeviceState(HWindow window, WindowDeviceState state, bool op1, bool op2)
    {
        switch(state)
        {
            case WINDOW_DEVICE_STATE_CURSOR:
                window->m_StateCursor = op1;
                window->m_StateCursorLock = !op1;
                break;
            case WINDOW_DEVICE_STATE_CURSOR_LOCK:
                // We don't distinguish between locked state and visible state on the null implementation
                break;
            case WINDOW_DEVICE_STATE_ACCELEROMETER:
                window->m_StateCursorAccelerometer = op1;
                break;
            case WINDOW_DEVICE_STATE_KEYBOARD_DEFAULT:
                window->m_StateKeyboard = op1 ? 1 : 0;
                break;
            case WINDOW_DEVICE_STATE_KEYBOARD_NUMBER_PAD:
                window->m_StateKeyboard = op1 ? 2 : 0;
                break;
            case WINDOW_DEVICE_STATE_KEYBOARD_EMAIL:
                window->m_StateKeyboard = op1 ? 3 : 0;
                break;
            case WINDOW_DEVICE_STATE_KEYBOARD_PASSWORD:
                window->m_StateKeyboard = op1 ? 4 : 0;
                break;
            default:
                dmLogWarning("Unable to set device state (%d), unknown state.", (int) state);
                break;
        }
    }

    bool GetDeviceState(HWindow window, WindowDeviceState state)
    {
        switch(state)
        {
            case WINDOW_DEVICE_STATE_CURSOR:              return window->m_StateCursor;
            case WINDOW_DEVICE_STATE_CURSOR_LOCK:         return window->m_StateCursorLock;
            case WINDOW_DEVICE_STATE_ACCELEROMETER:       return window->m_StateCursorAccelerometer;
            case WINDOW_DEVICE_STATE_KEYBOARD_DEFAULT:    return window->m_StateKeyboard == 1;
            case WINDOW_DEVICE_STATE_KEYBOARD_NUMBER_PAD: return window->m_StateKeyboard == 2;
            case WINDOW_DEVICE_STATE_KEYBOARD_EMAIL:      return window->m_StateKeyboard == 3;
            case WINDOW_DEVICE_STATE_KEYBOARD_PASSWORD:   return window->m_StateKeyboard == 4;
            default:
                dmLogWarning("Unable to set device state (%d), unknown state.", (int) state);
                break;
        }
        return false;
    }

    bool GetDeviceState(HWindow window, WindowDeviceState state, int32_t op1)
    {
        return GetDeviceState(window, state);
    }

    void SetKeyboardCharCallback(HWindow window, FWindowAddKeyboardCharCallback cb, void* user_data)
    {
    }

    void SetKeyboardMarkedTextCallback(HWindow window, FWindowSetMarkedTextCallback cb, void* user_data)
    {
    }

    void SetKeyboardDeviceChangedCallback(HWindow window, FWindowDeviceChangedCallback cb, void* user_data)
    {
    }

    void SetGamepadEventCallback(HWindow window, FWindowGamepadEventCallback cb, void* user_data)
    {
    }

    void* AcquireAuxContext(HWindow window)
    {
        return 0;
    }

    void UnacquireAuxContext(HWindow window, void* aux_context)
    {
    }

    int32_t TriggerCloseCallback(HWindow window)
    {
        if (window->m_CreateParams.m_CloseCallback)
        {
            return window->m_CreateParams.m_CloseCallback(window->m_CreateParams.m_CloseCallbackUserData);
        }
        return 0;
    }

#if defined(ANDROID)
    int32_t AndroidVerifySurface(HWindow window)
    {
        (void) window;
        return 0;
    }

    void AndroidBeginFrame(HWindow window)
    {
        (void) window;
    }

    void AndroidEndFrame(HWindow window)
    {
        (void) window;
    }

    EGLContext GetAndroidEGLContext()
    {
        return EGL_NO_CONTEXT;
    }

    EGLSurface GetAndroidEGLSurface()
    {
        return EGL_NO_SURFACE;
    }

    JavaVM* GetAndroidJavaVM()
    {
        return 0;
    }

    jobject GetAndroidActivity()
    {
        return 0;
    }

    android_app* GetAndroidApp()
    {
        return 0;
    }

    ANativeWindow* AcquireAndroidWindow()
    {
        return 0;
    }

    ANativeWindow* WaitForAndroidWindow()
    {
        return 0;
    }

    bool IsAndroidWindowCurrent(ANativeWindow* window)
    {
        (void) window;
        return false;
    }

    void ReleaseAndroidWindow(ANativeWindow* window)
    {
        (void) window;
    }

    bool GetSafeAreaAndroid(HWindow window, WindowSafeArea* out)
    {
        return GetSafeArea(window, out);
    }

    void SetAndroidInputMethod(bool use_hidden_inputfield)
    {
        (void) use_hidden_inputfield;
    }

    void SetAndroidFullscreenParameters(bool immersive_mode, bool display_cutout)
    {
        (void) immersive_mode;
        (void) display_cutout;
    }

    AndroidJoystickResult ReadAndroidJoystick(uint32_t joystick_index, bool legacy, AndroidJoystickInput* input)
    {
        (void) joystick_index;
        (void) legacy;
        (void) input;
        return ANDROID_JOYSTICK_DISCONNECTED;
    }

    bool HandleAndroidJoystickDisconnect(uint32_t joystick_index, bool connected, bool connect_pending)
    {
        (void) joystick_index;
        (void) connected;
        (void) connect_pending;
        return false;
    }

    void SetAndroidJoystickLayoutLegacy(uint32_t joystick_index, bool legacy)
    {
        (void) joystick_index;
        (void) legacy;
    }

    void InitializeAndroidJoystickAxes(uint32_t joystick_index, const float* axes, uint32_t num_axes)
    {
        (void) joystick_index;
        (void) axes;
        (void) num_axes;
    }
#endif

#if defined(DM_PLATFORM_IOS)
    void SetiOSHomeIndicatorMode(const char* mode)
    {
        (void) mode;
    }

    void SetiOSFrameRate(bool use_high_refresh_rate, uint32_t frequency)
    {
        (void) use_high_refresh_rate;
        (void) frequency;
    }

    void RegisteriOSApplicationDelegate(void* delegate)
    {
        (void) delegate;
    }

    void UnregisteriOSApplicationDelegate(void* delegate)
    {
        (void) delegate;
    }

    void RegisteriOSSceneDelegate(void* delegate)
    {
        (void) delegate;
    }

    void UnregisteriOSSceneDelegate(void* delegate)
    {
        (void) delegate;
    }
#endif

    const int PLATFORM_KEY_START           = 0;
    const int PLATFORM_JOYSTICK_LAST       = 0;
    const int PLATFORM_KEY_ESC             = 1;
    const int PLATFORM_KEY_F1              = 2;
    const int PLATFORM_KEY_F2              = 3;
    const int PLATFORM_KEY_F3              = 4;
    const int PLATFORM_KEY_F4              = 5;
    const int PLATFORM_KEY_F5              = 6;
    const int PLATFORM_KEY_F6              = 7;
    const int PLATFORM_KEY_F7              = 8;
    const int PLATFORM_KEY_F8              = 9;
    const int PLATFORM_KEY_F9              = 10;
    const int PLATFORM_KEY_F10             = 11;
    const int PLATFORM_KEY_F11             = 12;
    const int PLATFORM_KEY_F12             = 13;
    const int PLATFORM_KEY_UP              = 14;
    const int PLATFORM_KEY_DOWN            = 15;
    const int PLATFORM_KEY_LEFT            = 16;
    const int PLATFORM_KEY_RIGHT           = 17;
    const int PLATFORM_KEY_LSHIFT          = 18;
    const int PLATFORM_KEY_RSHIFT          = 19;
    const int PLATFORM_KEY_LCTRL           = 20;
    const int PLATFORM_KEY_RCTRL           = 21;
    const int PLATFORM_KEY_LALT            = 22;
    const int PLATFORM_KEY_RALT            = 23;
    const int PLATFORM_KEY_TAB             = 24;
    const int PLATFORM_KEY_ENTER           = 25;
    const int PLATFORM_KEY_BACKSPACE       = 26;
    const int PLATFORM_KEY_INSERT          = 27;
    const int PLATFORM_KEY_DEL             = 28;
    const int PLATFORM_KEY_PAGEUP          = 29;
    const int PLATFORM_KEY_PAGEDOWN        = 30;
    const int PLATFORM_KEY_HOME            = 31;
    const int PLATFORM_KEY_END             = 32;
    const int PLATFORM_KEY_KP_0            = 33;
    const int PLATFORM_KEY_KP_1            = 34;
    const int PLATFORM_KEY_KP_2            = 35;
    const int PLATFORM_KEY_KP_3            = 36;
    const int PLATFORM_KEY_KP_4            = 37;
    const int PLATFORM_KEY_KP_5            = 38;
    const int PLATFORM_KEY_KP_6            = 39;
    const int PLATFORM_KEY_KP_7            = 40;
    const int PLATFORM_KEY_KP_8            = 41;
    const int PLATFORM_KEY_KP_9            = 42;
    const int PLATFORM_KEY_KP_DIVIDE       = 43;
    const int PLATFORM_KEY_KP_MULTIPLY     = 44;
    const int PLATFORM_KEY_KP_SUBTRACT     = 45;
    const int PLATFORM_KEY_KP_ADD          = 46;
    const int PLATFORM_KEY_KP_DECIMAL      = 47;
    const int PLATFORM_KEY_KP_EQUAL        = 48;
    const int PLATFORM_KEY_KP_ENTER        = 49;
    const int PLATFORM_KEY_KP_NUM_LOCK     = 50;
    const int PLATFORM_KEY_CAPS_LOCK       = 51;
    const int PLATFORM_KEY_SCROLL_LOCK     = 52;
    const int PLATFORM_KEY_PAUSE           = 53;
    const int PLATFORM_KEY_LSUPER          = 54;
    const int PLATFORM_KEY_RSUPER          = 55;
    const int PLATFORM_KEY_MENU            = 56;
    const int PLATFORM_KEY_BACK            = 57;

    const int PLATFORM_MOUSE_BUTTON_LEFT   = 0;
    const int PLATFORM_MOUSE_BUTTON_RIGHT  = 1;
    const int PLATFORM_MOUSE_BUTTON_MIDDLE = 2;
    const int PLATFORM_MOUSE_BUTTON_1      = 0;
    const int PLATFORM_MOUSE_BUTTON_2      = 1;
    const int PLATFORM_MOUSE_BUTTON_3      = 2;
    const int PLATFORM_MOUSE_BUTTON_4      = 3;
    const int PLATFORM_MOUSE_BUTTON_5      = 4;
    const int PLATFORM_MOUSE_BUTTON_6      = 5;
    const int PLATFORM_MOUSE_BUTTON_7      = 6;
    const int PLATFORM_MOUSE_BUTTON_8      = 7;

    const int PLATFORM_JOYSTICK_1          = 0;
    const int PLATFORM_JOYSTICK_2          = 1;
    const int PLATFORM_JOYSTICK_3          = 2;
    const int PLATFORM_JOYSTICK_4          = 3;
    const int PLATFORM_JOYSTICK_5          = 4;
    const int PLATFORM_JOYSTICK_6          = 5;
    const int PLATFORM_JOYSTICK_7          = 6;
    const int PLATFORM_JOYSTICK_8          = 7;
    const int PLATFORM_JOYSTICK_9          = 8;
    const int PLATFORM_JOYSTICK_10         = 9;
    const int PLATFORM_JOYSTICK_11         = 10;
    const int PLATFORM_JOYSTICK_12         = 11;
    const int PLATFORM_JOYSTICK_13         = 12;
    const int PLATFORM_JOYSTICK_14         = 13;
    const int PLATFORM_JOYSTICK_15         = 14;
    const int PLATFORM_JOYSTICK_16         = 15;
}
