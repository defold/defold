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

#ifndef DM_WINDOW_LINUX_PRIVATE_H
#define DM_WINDOW_LINUX_PRIVATE_H

#include "../platform_window_linux.h"
#include "../window_placement.h"
#include "../window_state.h"
#include <pthread.h>

struct wl_display;
struct wl_surface;
struct LinuxGL;
struct LinuxX11;
struct LinuxWayland;
struct LinuxWindowOps;

struct dmWindow
{
    const LinuxWindowOps*               m_Ops;
    HWindow                             m_Next;
    pthread_t                           m_EventThread;
    Display*                            m_Display;
    ::Window                            m_Xid;
    wl_display*                         m_WlDisplay;
    wl_surface*                         m_Surface;
    LinuxX11*                           m_X11;
    LinuxWayland*                       m_Wayland;
    LinuxGL*                            m_GL;
    dmPlatform::WindowPlacement::Data*  m_Placement;
    dmPlatform::WindowWillCloseCallback m_WillCloseCallback;
    WindowCreateParams                  m_Params;
    FWindowAddKeyboardCharCallback      m_Char;
    void*                               m_CharData;
    double                              m_MouseX;
    double                              m_MouseY;
    double                              m_Wheel;
    int                                 m_Width;
    int                                 m_Height;
    int                                 m_PixelWidth;
    int                                 m_PixelHeight;
    int                                 m_RefreshRate;
    uint32_t                            m_ResizeCallbackCount;
    uint32_t                            m_DispatchDepth;
    uint32_t                            m_OpenGeneration;
    uint32_t                            m_ResizeGeneration;
    float                               m_Scale;
    float                               m_Density;
    unsigned char                       m_Keys[349];
    unsigned char                       m_Buttons[8];
    uint8_t                             m_Open : 1;
    uint8_t                             m_Shown : 1;
    uint8_t                             m_Focused : 1;
    uint8_t                             m_Iconified : 1;
    uint8_t                             m_Maximized : 1;
    uint8_t                             m_Locked : 1;
    uint8_t                             m_LinkCursor : 1;
    uint8_t                             m_PendingRestoreResize : 1;
    uint8_t                             m_DeletePending : 1;
    uint8_t                             m_RequestingClose : 1;
    uint8_t                             m_Closing : 1;
};

struct LinuxWindowOps
{
    const char* m_Name;
    bool        (*m_Open)(HWindow);
    void        (*m_Close)(HWindow);
    void        (*m_Disconnect)(HWindow);
    void        (*m_Poll)(HWindow);
    bool        (*m_Show)(HWindow, bool);
    void        (*m_Iconify)(HWindow);
    void        (*m_Title)(HWindow, const char*);
    void        (*m_Size)(HWindow, int, int);
    void        (*m_SetCursor)(HWindow);
    void        (*m_SetClipboard)(HWindow, const char*, unsigned);
};

namespace dmPlatform
{
    bool    LinuxConnectX11(HWindow window);
    bool    LinuxConnectWayland(HWindow window);
    float   WaylandGetDisplayDensity(const LinuxWayland* wl);
    HWindow LinuxFirstWindow();
    HWindow LinuxActiveWindow();
    void    LinuxEndWindowDispatch(HWindow window);
    void    LinuxSetDrawableSize(HWindow window, int width, int height);
    void    LinuxUpdateSize(HWindow window, int width, int height, float scale);
    void    LinuxFocus(HWindow window, bool focused);
    void    LinuxIconify(HWindow window, bool iconified);
    void    LinuxText(HWindow window, const char* text, size_t length);
    int     LinuxKeyCode(unsigned evdev_code);
    void    LinuxPollJoysticks();
    void    LinuxCloseJoysticks();

    uint32_t& X11EGLUsers(HWindow window);
    void     X11RequestWindowSize(HWindow window, int width, int height);
    void     X11BeginErrorTrap(Display* display, int* error);
    void     X11EndErrorTrap(Display* display);
    void     X11SetPosition(HWindow window, int x, int y);
    void     X11GetPosition(HWindow window, int* x, int* y);
    bool     X11QueryPointer(HWindow window, int* x, int* y);
    void     X11ReadKeymap(Display* display, int16_t* keys);
    unsigned X11LookupCharacter(XKeyEvent* event);
    void     X11Monitors(HWindow window, dmArray<WindowPlacement::Monitor>& monitors);
    void     X11FrameExtents(HWindow window, int* left, int* top, int* right, int* bottom);
    void     X11FlushPlacement(HWindow window);
    bool     LinuxPrepareGL(HWindow window, VisualID* visual);
    bool     LinuxOpenGL(HWindow window);
    void     LinuxCloseGL(HWindow window);
    void     LinuxResizeGL(HWindow window);
    int  LinuxGLState(HWindow window, WindowState state);
}

#endif
