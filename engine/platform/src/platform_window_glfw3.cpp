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

#include <assert.h>
#include <string.h>

#include "window_desktop.h"
#include "window.hpp"
#include "platform_window_constants.h"
#include "platform_window_glfw3.h"
#include "platform_window_glfw3_private.h"
#include "platform_window_opengl.h"

#include <glfw/glfw3.h>

#include <dlib/memprofile.h>
#include <dlib/platform.h>
#include <dlib/array.h>
#include <dlib/log.h>
#include <dlib/math.h>

namespace dmPlatform
{
    static struct PlatformContext
    {
        dmArray<HWindow>            m_PendingCloseRequests;
        HWindow                     m_GamepadCallbackWindow;
        FWindowGamepadEventCallback m_GamepadEventCallback;
        void*                      m_GamepadEventCallbackUserData;
        uint32_t                    m_WindowCount;
    } g_GLFW3Context;

    static void UpdateMouseScale(HWindow window)
    {
        if (window->m_Width > 0 && window->m_Height > 0 && window->m_WidthScreen > 0 && window->m_HeightScreen > 0)
        {
            window->m_MouseScaleX = (float) window->m_Width / (float) window->m_WidthScreen;
            window->m_MouseScaleY = (float) window->m_Height / (float) window->m_HeightScreen;
        }
    }

    static void UpdateWindowSize(HWindow window)
    {
        int width = window->m_Width;
        int height = window->m_Height;
        glfwGetFramebufferSize(window->m_Window, &window->m_Width, &window->m_Height);
        glfwGetWindowSize(window->m_Window, &window->m_WidthScreen, &window->m_HeightScreen);
        UpdateMouseScale(window);
        if (width != window->m_Width || height != window->m_Height)
        {
            ++window->m_ResizeGeneration;
        }
    }

    static void OnError(int error, const char* description)
    {
        if (error == GLFW_PLATFORM_ERROR && !strcmp(description, "Win32: Failed to query monitor DPI"))
        {
            // Display activation/disconnection can briefly make DPI unavailable.
            // Placement ignores the failed query and retries once it is usable.
            dmLogDebug("GLFW: %s", description);
            return;
        }
        dmLogError("GLFW Error: %s", description);
    }

    static void OnMonitor(GLFWmonitor*, int)
    {
        WindowPlacementMonitorsChanged();
    }

    static void OnWindowResize(GLFWwindow* glfw_window, int width, int height)
    {
        HWindow window = (HWindow) glfwGetWindowUserPointer(glfw_window);
        UpdateWindowSize(window);
        WindowPlacementChanged(window);

        if (window->m_ResizeCallback != 0x0)
        {
            window->m_ResizeCallback(window->m_ResizeCallbackUserData, window->m_Width, window->m_Height);
        }
    }

    static void CancelCloseRequest(HWindow window)
    {
        if (window->m_CloseRequestValid)
        {
            *window->m_CloseRequestValid = false;
            window->m_CloseRequestValid = 0;
        }

        for (uint32_t i = 0; i < g_GLFW3Context.m_PendingCloseRequests.Size(); ++i)
        {
            if (g_GLFW3Context.m_PendingCloseRequests[i] == window)
            {
                g_GLFW3Context.m_PendingCloseRequests[i] = 0;
            }
        }
    }

    void SetCursorShape(HWindow window, CursorShape shape)
    {
        if (!window || !window->m_Window)
        {
            return;
        }

        if (shape == CURSOR_SHAPE_HAND && !window->m_HandCursor)
        {
            window->m_HandCursor = glfwCreateStandardCursor(GLFW_HAND_CURSOR);
        }

        glfwSetCursor(window->m_Window, shape == CURSOR_SHAPE_HAND ? window->m_HandCursor : 0);
    }

    void SetClipboardText(HWindow window, const char* text, uint32_t length)
    {
        if (!window || !window->m_Window || !text || length == UINT32_MAX)
        {
            return;
        }

        dmArray<char> value;
        value.SetCapacity(length + 1);
        memcpy(value.Begin(), text, length);
        value.Begin()[length] = 0;
        glfwSetClipboardString(window->m_Window, value.Begin());
    }

    void RequestClose(HWindow window)
    {
        if (!window->m_Window || window->m_CloseRequestValid)
        {
            return;
        }

        CancelCloseRequest(window);
        // Closing or deleting the original window invalidates this request, even if its handle is reused.
        bool valid = true;
        window->m_CloseRequestValid = &valid;
        glfwSetWindowShouldClose(window->m_Window, GLFW_FALSE);
        UpdateWindowPlacement(window, true);
        const bool accepted = valid && TriggerCloseCallback(window);
        if (valid)
        {
            window->m_CloseRequestValid = 0;
            if (accepted)
            {
                CloseWindow(window);
            }
        }
    }

    static void OnWindowClose(GLFWwindow* glfw_window)
    {
        // GLFW forbids destroying a window from inside its native event callback.
        if (g_GLFW3Context.m_PendingCloseRequests.Full())
        {
            g_GLFW3Context.m_PendingCloseRequests.OffsetCapacity(4);
        }

        g_GLFW3Context.m_PendingCloseRequests.Push((HWindow) glfwGetWindowUserPointer(glfw_window));
    }

    static void OnWindowPosition(GLFWwindow* glfw_window, int, int)
    {
        WindowPlacementChanged((HWindow) glfwGetWindowUserPointer(glfw_window));
    }

    static void OnWindowFocus(GLFWwindow* glfw_window, int focus)
    {
        HWindow window = (HWindow) glfwGetWindowUserPointer(glfw_window);
        if (window->m_FullscreenWindowed)
        {
            SetWindowedFullscreenFocusNative(window, focus != 0);
        }
        if (window->m_FocusCallback != 0x0)
        {
            window->m_FocusCallback(window->m_FocusCallbackUserData, focus);
        }
    }

    static void OnWindowIconify(GLFWwindow* glfw_window, int iconify)
    {
        HWindow window = (HWindow) glfwGetWindowUserPointer(glfw_window);
        if (window->m_IconifyCallback != 0x0)
        {
            window->m_IconifyCallback(window->m_IconifyCallbackUserData, iconify);
        }
    }

    static void OnAddCharacterCallback(GLFWwindow* glfw_window, unsigned int chr)
    {
        HWindow window = (HWindow) glfwGetWindowUserPointer(glfw_window);
        if (window->m_AddKeyboarCharCallBack)
        {
            window->m_AddKeyboarCharCallBack(window->m_AddKeyboarCharCallBackUserData, chr);
        }
    }

    static void OnMarkedTextCallback(GLFWwindow* glfw_window, char* text)
    {
        HWindow window = (HWindow) glfwGetWindowUserPointer(glfw_window);
        if (window->m_SetMarkedTextCallback)
        {
            window->m_SetMarkedTextCallback(window->m_SetMarkedTextCallbackUserData, text);
        }
    }

    static void OnContentScaleCallback(GLFWwindow* glfw_window, float xscale, float yscale)
    {
        HWindow window = (HWindow) glfwGetWindowUserPointer(glfw_window);
        if (xscale > 0.0f && yscale > 0.0f)
        {
            window->m_XScale = xscale;
            window->m_YScale = yscale;
        }

        int width, height;
        glfwGetWindowSize(glfw_window, &width, &height);
        OnWindowResize(glfw_window, width, height);
    }

    static void OnMouseScroll(GLFWwindow* glfw_window, double xoffset, double yoffset)
    {
        HWindow window = (HWindow) glfwGetWindowUserPointer(glfw_window);
        window->m_MouseScrollX += xoffset;
        window->m_MouseScrollY += yoffset;
    }

    static void OnJoystick(int id, int event)
    {
        if (g_GLFW3Context.m_GamepadEventCallback)
        {
            WindowGamepadEvent gp_evt = WINDOW_GAMEPAD_EVENT_UNSUPPORTED;
            switch(event)
            {
                case GLFW_CONNECTED:
                    gp_evt = WINDOW_GAMEPAD_EVENT_CONNECTED;
                    break;
                case GLFW_DISCONNECTED:
                    gp_evt = WINDOW_GAMEPAD_EVENT_DISCONNECTED;
                    break;
                default:break;
            }

            g_GLFW3Context.m_GamepadEventCallback(g_GLFW3Context.m_GamepadEventCallbackUserData, id, gp_evt);
        }
    }

    bool InitGLFW()
    {
        glfwSetErrorCallback(OnError);

    #ifdef __MACH__
        glfwInitHint(GLFW_COCOA_CHDIR_RESOURCES, GLFW_FALSE);
    #endif

    #if defined(__linux__) && !defined(ANDROID)
        glfwInitHint(GLFW_PLATFORM, GLFW_PLATFORM_X11);
        if (glfwInit() == GL_FALSE)
        {
            glfwInitHint(GLFW_PLATFORM, GLFW_PLATFORM_WAYLAND);
            if (glfwInit() == GL_FALSE)
            {
                dmLogError("Could not initialize glfw.");
                return false;
            }
        }
    #else
        if (glfwInit() == GL_FALSE)
        {
            dmLogError("Could not initialize glfw.");
            return false;
        }
    #endif

        return true;
    }

    HWindow NewWindow()
    {
        DM_MEMORY_SCOPE("Platform/Window");
        if (!InitGLFW())
        {
            return 0;
        }

        dmWindow* wnd = new dmWindow;
        memset(wnd, 0, sizeof(dmWindow));
        wnd->m_MouseScaleX = 1.0f;
        wnd->m_MouseScaleY = 1.0f;
        glfwSetMonitorCallback(OnMonitor);

        ++g_GLFW3Context.m_WindowCount;
        return wnd;
    }

    void DeleteWindow(HWindow window)
    {
        SetGamepadEventCallback(window, 0, 0);
        CloseWindow(window);
        delete window;
        if (--g_GLFW3Context.m_WindowCount == 0)
        {
            glfwTerminate();
            g_GLFW3Context.m_PendingCloseRequests.SetCapacity(0);
        }
    }

    GLFWwindow* GetGLFWWindow(HWindow window)
    {
        return window->m_Window;
    }

    int32_t OpenGLGetDefaultFramebufferId()
    {
        return 0;
    }

    static WindowModeParams GetWindowModeParams(const WindowCreateParams& params)
    {
        WindowModeParams mode_params = {};
        mode_params.m_Width  = (int) params.m_Width;
        mode_params.m_Height = (int) params.m_Height;

        if (!params.m_Fullscreen)
        {
            return mode_params;
        }

        GLFWmonitor* monitor = glfwGetPrimaryMonitor();
        if (!monitor)
        {
            dmLogWarning("Unable to create fullscreen window: primary monitor not found. Falling back to windowed mode.");
            return mode_params;
        }

        const GLFWvidmode* mode = glfwGetVideoMode(monitor);
        if (!mode)
        {
            dmLogWarning("Unable to create fullscreen window: current video mode not found. Falling back to windowed mode.");
            return mode_params;
        }

        glfwWindowHint(GLFW_RED_BITS,     mode->redBits);
        glfwWindowHint(GLFW_GREEN_BITS,   mode->greenBits);
        glfwWindowHint(GLFW_BLUE_BITS,    mode->blueBits);
        glfwWindowHint(GLFW_REFRESH_RATE, mode->refreshRate);
        SetFullscreenWindowModeParamsNative(monitor, mode, &mode_params);
        return mode_params;
    }

    static WindowResult OpenWindowOpenGL(dmWindow* wnd, const WindowCreateParams& params)
    {
        if (params.m_DisableDepthStencil)
        {
            glfwWindowHint(GLFW_DEPTH_BITS, 0);
            glfwWindowHint(GLFW_STENCIL_BITS, 0);
        }

        glfwWindowHint(GLFW_SAMPLES, params.m_Samples);
        WindowModeParams mode_params = GetWindowModeParams(params);

        if (params.m_GraphicsApi == WINDOW_GRAPHICS_API_OPENGLES)
        {
            glfwWindowHint(GLFW_CLIENT_API, GLFW_OPENGL_ES_API);
            glfwWindowHint(GLFW_CONTEXT_CREATION_API, GLFW_EGL_CONTEXT_API);
            glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR, 2);
            glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, 0);

            wnd->m_Window = glfwCreateWindow(mode_params.m_Width, mode_params.m_Height, params.m_Title, mode_params.m_Monitor, NULL);
        }
        else
        {
            uint32_t major = 3, minor = 3;
            if (!OpenGLGetVersion(params.m_GraphicsApiVersionHint, &major, &minor))
            {
                dmLogWarning("OpenGL version hint %d is not supported. Using default version (%d.%d)",
                    params.m_GraphicsApiVersionHint, major, minor);
            }

            bool use_highest_version = major == 0 && minor == 0;
            if (!use_highest_version)
            {
                glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR, major);
                glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, minor);
            }

            if (params.m_OpenGLUseCoreProfileHint)
            {
                if (CanSetOpenGLCoreProfileHintNative(use_highest_version))
                {
                    glfwWindowHint(GLFW_OPENGL_PROFILE, GLFW_OPENGL_CORE_PROFILE);
                    glfwWindowHint(GLFW_OPENGL_FORWARD_COMPAT, GL_TRUE);
                }
            }

            wnd->m_Window = glfwCreateWindow(mode_params.m_Width, mode_params.m_Height, params.m_Title, mode_params.m_Monitor, NULL);
        }

        if (!wnd->m_Window)
        {
            return WINDOW_RESULT_WINDOW_OPEN_ERROR;
        }

        if (mode_params.m_WindowedFullscreen)
        {
            glfwSetWindowPos(wnd->m_Window, mode_params.m_X, mode_params.m_Y);
            wnd->m_FullscreenWindowed = 1;
        }

        wnd->m_SwapIntervalSupported = 1;

#if defined(DM_PLATFORM_MACOS)
        SetOpenGLWindowColorSpaceNative(wnd);
#endif

        glfwMakeContextCurrent(wnd->m_Window);

        // Create aux context
        glfwWindowHint(GLFW_VISIBLE, GLFW_FALSE);

        // Note: We can't create a 0x0 window
        wnd->m_AuxWindow = glfwCreateWindow(1, 1, "aux_window", NULL, wnd->m_Window);

        return WINDOW_RESULT_OK;
    }

    static WindowResult OpenWindowNoApi(dmWindow* wnd, const WindowCreateParams& params)
    {
        glfwWindowHint(GLFW_CLIENT_API, GLFW_NO_API);
        glfwWindowHint(GLFW_SAMPLES, params.m_Samples);

        WindowModeParams mode_params = GetWindowModeParams(params);

        wnd->m_Window = glfwCreateWindow(mode_params.m_Width, mode_params.m_Height, params.m_Title, mode_params.m_Monitor, NULL);

        if (!wnd->m_Window)
        {
            return WINDOW_RESULT_WINDOW_OPEN_ERROR;
        }

        if (mode_params.m_WindowedFullscreen)
        {
            glfwSetWindowPos(wnd->m_Window, mode_params.m_X, mode_params.m_Y);
            wnd->m_FullscreenWindowed = 1;
        }

        return WINDOW_RESULT_OK;
    }

    WindowResult OpenWindow(HWindow window, const WindowCreateParams& params)
    {
        DM_MEMORY_SCOPE("Platform/Window");
        if (window->m_WindowOpened)
        {
            return WINDOW_RESULT_WINDOW_ALREADY_OPENED;
        }

        // A reboot doesn't shut down GLFW, so we reset all window hints here to defaults first.
        glfwDefaultWindowHints();

        InitWindowPlacement(window, params);
        // Preserve standalone Cocoa behavior. Editor launches use project-scoped
        // state instead of the window title, which may be shared by projects.
        if (!window->m_Placement)
            glfwWindowHintString(GLFW_COCOA_FRAME_NAME, params.m_Title);
        glfwWindowHint(GLFW_VISIBLE, GLFW_FALSE);
        glfwWindowHint(GLFW_FOCUSED, GLFW_FALSE);
        glfwWindowHint(GLFW_FOCUS_ON_SHOW, params.m_FocusOnShow ? GLFW_TRUE : GLFW_FALSE);
        glfwWindowHint(GLFW_SCALE_TO_MONITOR, GLFW_TRUE);
        window->m_FullscreenWindowed = 0;

        WindowResult res = WINDOW_RESULT_WINDOW_OPEN_ERROR;

        switch(params.m_GraphicsApi)
        {
            case WINDOW_GRAPHICS_API_OPENGL:
            case WINDOW_GRAPHICS_API_OPENGLES:
                res = OpenWindowOpenGL(window, params);
                break;
            case WINDOW_GRAPHICS_API_DIRECTX:
            case WINDOW_GRAPHICS_API_VULKAN:
            case WINDOW_GRAPHICS_API_METAL:
            case WINDOW_GRAPHICS_API_WEBGPU:
                res = OpenWindowNoApi(window, params);
                break;
            case WINDOW_GRAPHICS_API_NULL:
            {
                // The null adapter requires the headless window backend.
                return WINDOW_RESULT_WINDOW_OPEN_ERROR;
            }
            default: assert(0);
        }

        if (res == WINDOW_RESULT_OK)
        {
            if (!window->m_Placement && !params.m_Hidden && params.m_FocusOnShow)
            {
                FocusWindowNative(window);
            }

            SetWindowsIconNative(window);

            const bool windowed = glfwGetWindowMonitor(window->m_Window) == NULL && !window->m_FullscreenWindowed;

            if (!params.m_Hidden && params.m_FocusOnShow && window->m_FullscreenWindowed)
            {
                SetWindowedFullscreenFocusNative(window, true);
            }

            if (windowed)
            {
                SetWindowedSizeFromSettingsNative(window, params.m_Width, params.m_Height);
            }

            glfwGetWindowContentScale(window->m_Window, &window->m_XScale, &window->m_YScale);
            if (!(window->m_XScale > 0.0f && window->m_YScale > 0.0f))
            {
                window->m_XScale = window->m_YScale = 1.0f;
            }
            glfwSetWindowUserPointer(window->m_Window, (void*) window);
            glfwSetWindowSizeCallback(window->m_Window, OnWindowResize);
            glfwSetWindowPosCallback(window->m_Window, OnWindowPosition);
            glfwSetWindowCloseCallback(window->m_Window, OnWindowClose);
            glfwSetWindowFocusCallback(window->m_Window, OnWindowFocus);
            glfwSetWindowIconifyCallback(window->m_Window, OnWindowIconify);
            glfwSetScrollCallback(window->m_Window, OnMouseScroll);
            glfwSetCharCallback(window->m_Window, OnAddCharacterCallback);
            glfwSetMarkedTextCallback(window->m_Window, OnMarkedTextCallback);
            glfwSetWindowContentScaleCallback(window->m_Window, OnContentScaleCallback);

            glfwSetJoystickCallback(OnJoystick);

            UpdateWindowSize(window);

            SetSwapInterval(window, 1);

            if (windowed && !RestoreWindowPlacement(window))
            {
                CenterWindowNative(window, glfwGetPrimaryMonitor());
            }
            UpdateWindowSize(window);

            if (window->m_Placement && !params.m_Hidden && params.m_FocusOnShow)
            {
                FocusWindowNative(window);
            }

            // glfwSetWindowBackgroundColor does not exist in GLFW3, but we could potentially
            // set glfwWindowHint(GLFW_TRANSPARENT_FRAMEBUFFER, GLFW_TRUE); to get a transparent framebuffer
            // glfwSetWindowBackgroundColor(params.m_BackgroundColor);

            window->m_ResizeCallback          = params.m_ResizeCallback;
            window->m_ResizeCallbackUserData  = params.m_ResizeCallbackUserData;
            window->m_CloseCallback           = params.m_CloseCallback;
            window->m_CloseCallbackUserData   = params.m_CloseCallbackUserData;
            window->m_FocusCallback           = params.m_FocusCallback;
            window->m_FocusCallbackUserData   = params.m_FocusCallbackUserData;
            window->m_IconifyCallback         = params.m_IconifyCallback;
            window->m_IconifyCallbackUserData = params.m_IconifyCallbackUserData;
            window->m_HighDPI                 = params.m_HighDPI;
            window->m_Samples                 = params.m_Samples;
            window->m_WindowOpened            = 1;

            InstallWindowCloseHandlerNative(window);
        }

        return res;
    }

    uintptr_t GetProcAddress(HWindow window, const char* proc_name)
    {
        return (uintptr_t) glfwGetProcAddress(proc_name);
    }

    void SetWindowWillCloseCallback(HWindow window, WindowWillCloseCallback callback)
    {
        window->m_WillCloseCallback = callback;
    }

    void CloseWindow(HWindow window)
    {
        CancelCloseRequest(window);
        UpdateWindowPlacement(window, true);
        DeleteWindowPlacement(window);
        if (window->m_Window)
        {
            window->m_WillCloseCallback.Run();
            UninstallWindowCloseHandlerNative(window);
            glfwDestroyWindow(window->m_Window);
        }

        if (window->m_AuxWindow)
        {
            glfwDestroyWindow(window->m_AuxWindow);
        }

        if (window->m_HandCursor)
        {
            glfwDestroyCursor(window->m_HandCursor);
            window->m_HandCursor = 0;
        }

        window->m_Window = 0;
        window->m_AuxWindow = 0;
        window->m_WindowOpened = 0;
    }

    void PollEvents(HWindow window)
    {
        glfwPollEvents();
        UpdateWindowPlacement(window, false);
        for (uint32_t i = 0; i < g_GLFW3Context.m_PendingCloseRequests.Size(); ++i)
        {
            if (g_GLFW3Context.m_PendingCloseRequests[i])
            {
                RequestClose(g_GLFW3Context.m_PendingCloseRequests[i]);
            }
        }

        g_GLFW3Context.m_PendingCloseRequests.SetSize(0);
    }

    void ShowWindow(HWindow window)
    {
        glfwShowWindow(window->m_Window);
        WindowPlacementShown(window);
    }

    void HideWindow(HWindow window)
    {
        glfwHideWindow(window->m_Window);
    }

    void SwapBuffers(HWindow window)
    {
        glfwSwapBuffers(window->m_Window);
    }

    void IconifyWindow(HWindow window)
    {
        glfwIconifyWindow(window->m_Window);
    }

    uint32_t GetWindowWidth(HWindow window)
    {
        return (uint32_t) window->m_Width;
    }
    uint32_t GetWindowHeight(HWindow window)
    {
        return (uint32_t) window->m_Height;
    }

    uint32_t GetWindowResizeGeneration(HWindow window)
    {
        return window->m_ResizeGeneration;
    }

    bool GetWindowClientSize(HWindow window, uint32_t* width, uint32_t* height)
    {
        if (!window->m_WindowOpened)
        {
            return false;
        }
        *width = (uint32_t) window->m_WidthScreen;
        *height = (uint32_t) window->m_HeightScreen;
        return true;
    }

    bool IsWindowResizeSupported(HWindow window)
    {
        return window->m_WindowOpened && !window->m_FullscreenWindowed && glfwGetWindowMonitor(window->m_Window) == 0;
    }

    static void SetSafeAreaFull(HWindow window, WindowSafeArea* out)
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
    }

    bool GetSafeArea(HWindow window, WindowSafeArea* out)
    {
        SetSafeAreaFull(window, out);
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

    void SetSwapInterval(HWindow window, uint32_t swap_interval)
    {
        if (window->m_SwapIntervalSupported)
        {
            glfwSwapInterval(swap_interval);
        }
    }

    void SetWindowTitle(HWindow window, const char* title)
    {
        glfwSetWindowTitle(window->m_Window, title);
    }

    void SetWindowSize(HWindow window, uint32_t width, uint32_t height)
    {
        WindowPlacementSizeRequested(window);
        glfwSetWindowSize(window->m_Window, (int) width, (int) height);
        ClampWindowPlacement(window);
        UpdateWindowSize(window);

        // The callback is not called from glfw when the size is set manually
        if (window->m_ResizeCallback)
        {
            window->m_ResizeCallback(window->m_ResizeCallbackUserData, window->m_Width, window->m_Height);
        }
    }

    void SetWindowPosition(HWindow window, int32_t x, int32_t y)
    {
        glfwSetWindowPos(window->m_Window, x, y);
        WindowPlacementChanged(window);
    }

    float GetDisplayScaleFactor(HWindow window)
    {
        return dmMath::Max(window->m_XScale, window->m_YScale);
    }

    static GLFWmonitor* MonitorContainingWindow(GLFWwindow* glfw_window)
    {
        GLFWmonitor* monitor = glfwGetWindowMonitor(glfw_window);
        if (monitor)
        {
            return monitor;
        }

        // glfwGetWindowMonitor() only reports a monitor for full screen windows and returns null for
        // every windowed window, so a windowed window is matched against the monitor it overlaps the
        // most. Falling back to the primary monitor would report the density of the wrong display
        // once the window is moved to a secondary monitor.
        //
        // Wayland has no global window coordinates: glfwGetWindowPos() leaves the values untouched
        // and reports GLFW_PLATFORM_ERROR, so the overlap would be computed around the origin and
        // would log an error on every query. The window state code treats the same platform as
        // having no position, so there is nothing to match against and the primary monitor is used.
        if (glfwGetPlatform() == GLFW_PLATFORM_WAYLAND)
        {
            return glfwGetPrimaryMonitor();
        }

        int window_x = 0;
        int window_y = 0;
        int window_width = 0;
        int window_height = 0;
        glfwGetWindowPos(glfw_window, &window_x, &window_y);
        glfwGetWindowSize(glfw_window, &window_width, &window_height);

        int monitor_count = 0;
        GLFWmonitor** monitors = glfwGetMonitors(&monitor_count);
        GLFWmonitor* best = glfwGetPrimaryMonitor();
        int64_t largest_overlap = 0;

        for (int i = 0; i < monitor_count; ++i)
        {
            int monitor_x = 0;
            int monitor_y = 0;
            glfwGetMonitorPos(monitors[i], &monitor_x, &monitor_y);
            const GLFWvidmode* video_mode = glfwGetVideoMode(monitors[i]);
            if (!video_mode)
            {
                continue;
            }

            int64_t overlap_width = dmMath::Min(window_x + window_width, monitor_x + video_mode->width) - dmMath::Max(window_x, monitor_x);
            int64_t overlap_height = dmMath::Min(window_y + window_height, monitor_y + video_mode->height) - dmMath::Max(window_y, monitor_y);
            overlap_width = dmMath::Max((int64_t) 0, overlap_width);
            overlap_height = dmMath::Max((int64_t) 0, overlap_height);

            int64_t overlap = overlap_width * overlap_height;
            if (overlap > largest_overlap)
            {
                largest_overlap = overlap;
                best = monitors[i];
            }
        }

        return best;
    }

    float GetDisplayDensity(HWindow window)
    {
        GLFWmonitor* monitor = MonitorContainingWindow(window->m_Window);
        if (!monitor)
        {
            return 96.0f;
        }

        int32_t width_mm = 0;
        int32_t height_mm = 0;
        glfwGetMonitorPhysicalSize(monitor, &width_mm, &height_mm);

        const GLFWvidmode* video_mode = glfwGetVideoMode(monitor);
        if (!video_mode)
        {
            return 96.0f;
        }

        // glfwGetVideoMode() reports the mode in screen coordinates. On a display with a content
        // scale above 1 the framebuffer is larger than that, and the density has to be computed from
        // the framebuffer pixels: a Retina display would otherwise report half its density, and a
        // caller deriving a scale from it would get half the multiplier it needs.
        float scale_x = 1.0f;
        float scale_y = 1.0f;
        glfwGetMonitorContentScale(monitor, &scale_x, &scale_y);
        const float pixel_width = (float) video_mode->width * dmMath::Max(scale_x, scale_y);

        return CalculateDisplayDensity(width_mm, pixel_width);
    }

    void* AcquireAuxContext(HWindow window)
    {
        glfwMakeContextCurrent(window->m_AuxWindow);
        return (void*) window->m_AuxWindow;
    }

    void UnacquireAuxContext(HWindow window, void* aux_context)
    {
        glfwMakeContextCurrent(0);
    }

    static int WindowStateToGLFW(WindowState state)
    {
        switch(state)
        {
            case WINDOW_STATE_ACTIVE:           return GLFW_FOCUSED;
            case WINDOW_STATE_ICONIFIED:        return GLFW_ICONIFIED;
            case WINDOW_STATE_RED_BITS:         return GLFW_RED_BITS;
            case WINDOW_STATE_GREEN_BITS:       return GLFW_GREEN_BITS;
            case WINDOW_STATE_BLUE_BITS:        return GLFW_BLUE_BITS;
            case WINDOW_STATE_ALPHA_BITS:       return GLFW_ALPHA_BITS;
            case WINDOW_STATE_DEPTH_BITS:       return GLFW_DEPTH_BITS;
            case WINDOW_STATE_STENCIL_BITS:     return GLFW_STENCIL_BITS;
            case WINDOW_STATE_REFRESH_RATE:     return GLFW_REFRESH_RATE;
            case WINDOW_STATE_ACCUM_RED_BITS:   return GLFW_ACCUM_RED_BITS;
            case WINDOW_STATE_ACCUM_GREEN_BITS: return GLFW_ACCUM_GREEN_BITS;
            case WINDOW_STATE_ACCUM_BLUE_BITS:  return GLFW_ACCUM_BLUE_BITS;
            case WINDOW_STATE_ACCUM_ALPHA_BITS: return GLFW_ACCUM_ALPHA_BITS;
            case WINDOW_STATE_AUX_BUFFERS:      return GLFW_AUX_BUFFERS;
            case WINDOW_STATE_STEREO:           return GLFW_STEREO;
            case WINDOW_STATE_FSAA_SAMPLES:     return GLFW_SAMPLES;
            default:break;
        }
        return -1;
    }

    uint32_t GetWindowStateParam(HWindow window, WindowState state)
    {
        switch(state)
        {
            case WINDOW_STATE_OPENED:       return window->m_WindowOpened;
            case WINDOW_STATE_SAMPLE_COUNT: return window->m_Samples;
            case WINDOW_STATE_HIGH_DPI:     return window->m_HighDPI;
            case WINDOW_STATE_AUX_CONTEXT:  return window->m_AuxWindow ? 1 : 0;
            default: break;
        }

        return glfwGetWindowAttrib(window->m_Window, WindowStateToGLFW(state));
    }

    uint32_t GetTouchData(HWindow window, WindowTouchData* touch_data, uint32_t touch_data_count)
    {
        return 0;
    }

    bool GetAcceleration(HWindow window, float* x, float* y, float* z)
    {
        return false;
    }

    int32_t GetKey(HWindow window, int32_t code)
    {
        if (code < 0 || code > GLFW_KEY_LAST)
        {
            return 0;
        }
        return glfwGetKey(window->m_Window, code);
    }

    int32_t GetMouseWheel(HWindow window)
    {
        return (int32_t) round(window->m_MouseScrollY);
    }

    int32_t GetMouseButton(HWindow window, int32_t button)
    {
        return glfwGetMouseButton(window->m_Window, button);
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
        double xpos, ypos;
        glfwGetCursorPos(window->m_Window, &xpos, &ypos);

        // We have to account for a window scaling factor here because
        // when we output input actions we do a similar scaling (see engine.cpp -> GOActionCallback)
        // And it seems like GLFW3 has changed the coordinate system into "screen coordinates"
        // instead of pixel coordinates.
        UpdateMouseScale(window);

        *x = (int32_t) (xpos * window->m_MouseScaleX);
        *y = (int32_t) (ypos * window->m_MouseScaleY);
    }

    bool GetDeviceState(HWindow window, WindowDeviceState state, int32_t op1)
    {
        switch(state)
        {
            case WINDOW_DEVICE_STATE_CURSOR_LOCK:      return glfwGetInputMode(window->m_Window, GLFW_CURSOR) != GLFW_CURSOR_NORMAL;
            case WINDOW_DEVICE_STATE_JOYSTICK_PRESENT: return glfwJoystickPresent(op1);
            default:break;
        }
        assert(0 && "Not supported.");
        return false;
    }

    const char* GetJoystickDeviceName(HWindow window, uint32_t joystick_index)
    {
        return glfwGetJoystickName((int) joystick_index);
    }

    const char* GetJoystickDeviceGuid(HWindow window, uint32_t joystick_index)
    {
        const char* glfw_guid = glfwGetJoystickGUID((int) joystick_index);
#if defined(_WIN32)
        const char* native_guid = GetJoystickDeviceGuidNative(window, joystick_index, glfw_guid);
        if (native_guid)
        {
            return native_guid;
        }
#endif
        return glfw_guid;
    }

    uint32_t GetJoystickAxes(HWindow window, uint32_t joystick_index, float* values, uint32_t values_capacity)
    {
        int32_t count = 0;
        const float* axes_values = glfwGetJoystickAxes(joystick_index, &count);

        count = dmMath::Min(count, (int32_t) values_capacity);
        if (count > 0)
        {
            memcpy(values, axes_values, sizeof(float) * count);
        }
        return count;
    }

    uint32_t GetJoystickHats(HWindow window, uint32_t joystick_index, uint8_t* values, uint32_t values_capacity)
    {
        int32_t count = 0;
        const unsigned char* hats_values = glfwGetJoystickHats(joystick_index, &count);

        count = dmMath::Min(count, (int32_t) values_capacity);
        if (count > 0)
        {
            memcpy(values, hats_values, sizeof(uint8_t) * count);
        }
        return count;
    }

    uint32_t GetJoystickButtons(HWindow window, uint32_t joystick_index, uint8_t* values, uint32_t values_capacity)
    {
        int32_t count = 0;
        const unsigned char* buttons_values = glfwGetJoystickButtons(joystick_index, &count);

        count = dmMath::Min(count, (int32_t) values_capacity);
        if (count > 0)
        {
            memcpy(values, buttons_values, sizeof(uint8_t) * count);
        }
        return count;
    }

    bool GetDeviceState(HWindow window, WindowDeviceState state)
    {
        return GetDeviceState(window, state, 0);
    }

    void SetDeviceState(HWindow window, WindowDeviceState state, bool op1)
    {
        SetDeviceState(window, state, op1, false);
    }

    void SetDeviceState(HWindow window, WindowDeviceState state, bool op1, bool op2)
    {
        if (state == WINDOW_DEVICE_STATE_CURSOR)
        {
            if (op1)
            {
                glfwSetInputMode(window->m_Window, GLFW_CURSOR, GLFW_CURSOR_NORMAL);
            }
            else
            {
                glfwSetInputMode(window->m_Window, GLFW_CURSOR, GLFW_CURSOR_HIDDEN);
                glfwSetInputMode(window->m_Window, GLFW_CURSOR, GLFW_CURSOR_DISABLED);
            }
        }
    }

    void SetKeyboardCharCallback(HWindow window, FWindowAddKeyboardCharCallback cb, void* user_data)
    {
        window->m_AddKeyboarCharCallBack         = cb;
        window->m_AddKeyboarCharCallBackUserData = user_data;
    }

    void SetKeyboardMarkedTextCallback(HWindow window, FWindowSetMarkedTextCallback cb, void* user_data)
    {
        window->m_SetMarkedTextCallback         = cb;
        window->m_SetMarkedTextCallbackUserData = user_data;
    }

    void SetKeyboardDeviceChangedCallback(HWindow window, FWindowDeviceChangedCallback cb, void* user_data)
    {
        window->m_DeviceChangedCallback         = cb;
        window->m_DeviceChangedCallbackUserData = user_data;
    }

    void SetGamepadEventCallback(HWindow window, FWindowGamepadEventCallback cb, void* user_data)
    {
        if (!cb && g_GLFW3Context.m_GamepadCallbackWindow != window)
        {
            return;
        }

        g_GLFW3Context.m_GamepadCallbackWindow        = cb ? window : 0;
        g_GLFW3Context.m_GamepadEventCallback         = cb;
        g_GLFW3Context.m_GamepadEventCallbackUserData = cb ? user_data : 0;
    }

    int32_t TriggerCloseCallback(HWindow window)
    {
        if (window->m_CloseCallback)
        {
            return window->m_CloseCallback(window->m_CloseCallbackUserData);
        }

        return 1;
    }
}
