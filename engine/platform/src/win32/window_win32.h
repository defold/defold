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

#ifndef DM_NATIVE_WINDOW_WIN32_H
#define DM_NATIVE_WINDOW_WIN32_H

#include "../platform_window_win32.h"
#include "window_geometry.h"
#include "../window_egl.h"

#ifndef WM_DPICHANGED
#define WM_DPICHANGED 0x02E0
#endif

// The Windows SDK hides the per-window filter declarations at the engine's minimum WINVER.
#ifndef MSGFLT_ALLOW
#define MSGFLT_ALLOW 1
#define MSGFLTINFO_ALREADYALLOWED_FORWND 1
typedef struct tagCHANGEFILTERSTRUCT
{
    DWORD cbSize;
    DWORD ExtStatus;
} CHANGEFILTERSTRUCT;
#endif

#ifndef WM_COPYGLOBALDATA
#define WM_COPYGLOBALDATA 0x0049
#endif

struct Win32InputCallbacks
{
    FWindowAddKeyboardCharCallback m_Char;
    void*                          m_CharData;
    FWindowSetMarkedTextCallback   m_Marked;
    void*                          m_MarkedData;
    FWindowGamepadEventCallback    m_Gamepad;
    void*                          m_GamepadData;
    uint16_t                       m_PendingGamepadDisconnects;
    uint16_t                       m_PendingGamepadConnects;
};

struct dmWindow
{
    WindowCreateParams                  m_Params;
    Win32InputCallbacks                 m_Callbacks;
    dmPlatform::WindowFocusState        m_Focus;
    double                              m_Wheel;
    HWND                                m_Window;
    HWND                                m_AuxWindow;
    HDC                                 m_DC;
    HDC                                 m_AuxDC;
    HGLRC                               m_Context;
    HGLRC                               m_AuxContext;
    WindowEGL*                          m_EGL;
    HCURSOR                             m_ClientCursor;
    HCURSOR                             m_HiddenCursor;
    BOOL(WINAPI * m_SwapInterval)(int);
    dmPlatform::WindowWillCloseCallback m_WillCloseCallback;
    WindowPlacement*                    m_Placement;
    HWindow                             m_Next;
    POINT                               m_SavedCursor;
    POINT                               m_VirtualCursor;
    POINT                               m_LastCursor;
    DWORD                               m_EventThread;
    uint32_t                            m_Width;
    uint32_t                            m_Height;
    uint32_t                            m_Samples;
    uint32_t                            m_ResizeCallbackCount;
    uint32_t                            m_ResizeGeneration;
    float                               m_Scale;
    float                               m_LastResizeScale;
    uint16_t                            m_HighSurrogate;
    dmPlatform::WindowPressedInput      m_Input;
    uint8_t                             m_Ready : 1;
    uint8_t                             m_InCloseRequest : 1;
    uint8_t                             m_Iconified : 1;
    uint8_t                             m_CursorLocked : 1;
    uint8_t                             m_CursorCaptured : 1;
    uint8_t                             m_CaptionAction : 1;
    uint8_t                             m_InModalLoop : 1;
    uint8_t                             m_DeletePending : 1;
    uint8_t                             m_PendingButtonReset : 1;
    uint8_t                             m_CapturedForButtons : 1;
};

namespace dmPlatform
{
    typedef BOOL (WINAPI* ChangeWindowMessageFilterExFn)(HWND, UINT, DWORD, CHANGEFILTERSTRUCT*);

    struct Win32JoystickDispatch
    {
        Win32JoystickDispatch();
        ~Win32JoystickDispatch();
        static bool IsActive();
    };

    extern const wchar_t* const WIN32_WINDOW_CLASS;
    float     Win32MonitorScale(HMONITOR monitor);
    void      Win32InitDpi();
    bool      Win32UpdateDisplayLayout();
    void      Win32AdjustFrame(RECT* rect, DWORD style, DWORD ex_style, UINT dpi);
    bool      Win32HandleInput(HWindow window, UINT message, WPARAM wp, LPARAM lp, LRESULT* result);
    // Returns whether the original HWND still exists after notifying the marked-text listener.
    bool      Win32DispatchImeText(HWindow window, char* composition, char* committed);
    void      Win32UpdateCursor(HWindow window, bool focused);
    void      Win32CenterCursor(HWindow window);
    void      Win32JoysticksChanged();
    void      Win32PollJoysticks(bool initialize, DWORD now_ms);
    void      Win32ShutdownJoysticks();
    void      Win32NotifyGamepad(int index, WindowGamepadEvent event);
    bool      Win32JoystickPresent(int index);

    enum
    {
        WGL_DRAW_TO_WINDOW_ARB                    = 0x2001,
        WGL_SUPPORT_OPENGL_ARB                    = 0x2010,
        WGL_DOUBLE_BUFFER_ARB                     = 0x2011,
        WGL_PIXEL_TYPE_ARB                        = 0x2013,
        WGL_COLOR_BITS_ARB                        = 0x2014,
        WGL_ALPHA_BITS_ARB                        = 0x201B,
        WGL_DEPTH_BITS_ARB                        = 0x2022,
        WGL_STENCIL_BITS_ARB                      = 0x2023,
        WGL_TYPE_RGBA_ARB                         = 0x202B,
        WGL_SAMPLE_BUFFERS_ARB                    = 0x2041,
        WGL_SAMPLES_ARB                           = 0x2042
    };

    struct WglFunctions
    {
        BOOL(WINAPI * m_ChooseFormat)(HDC, const int*, const FLOAT*, UINT, int*, UINT*);
        BOOL(WINAPI * m_GetFormat)(HDC, int, int, UINT, const int*, int*);
        HGLRC(WINAPI * m_CreateContext)(HDC, HGLRC, const int*);
    };

    int       Win32ChoosePixelFormat(HDC dc, const WglFunctions& wgl, int format_count, const WindowCreateParams& params, uint32_t* samples);
    bool      Win32OpenGLCreate(HWindow window);
    void      Win32OpenGLDestroy(HWindow window);
}
#endif
