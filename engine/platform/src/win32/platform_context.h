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

#ifndef DM_WIN32_PLATFORM_CONTEXT_H
#define DM_WIN32_PLATFORM_CONTEXT_H

#include "joystick_driver.h"
#include <dbt.h>

namespace dmPlatform
{
    typedef UINT    (WINAPI* WindowDpiFn)(HWND);
    typedef HRESULT (WINAPI* MonitorDpiFn)(HMONITOR, int, UINT*, UINT*);
    typedef BOOL    (WINAPI* AdjustFrameFn)(LPRECT, DWORD, BOOL, DWORD, UINT);

    struct Win32DisplayLayout
    {
        uint64_t m_Hash;
        uint32_t m_Count;
    };

    struct Win32DisplayContext
    {
        HMODULE            m_Scaling;
        WindowDpiFn        m_WindowDpi;
        MonitorDpiFn       m_MonitorDpi;
        AdjustFrameFn      m_AdjustFrame;
        Win32DisplayLayout m_Layout;
    };

    struct Win32Joystick
    {
        IDirectInputDevice8W*   m_Direct;
        GUID                    m_Instance;
        DWORD                   m_User;
        DWORD                   m_HidProduct; // DirectInput model, including the one matched to an XInput user
        Win32DirectControls     m_Controls;
        Win32JoystickPacket     m_Packet;
        char                    m_Name[MAX_PATH * 3 + 1];
        char                    m_Guid[33];
        uint8_t                 m_Connected : 1;
        uint8_t                 m_RetryIdentity : 1;
        uint8_t                 m_XInputAlias : 2;
        uint8_t                 m_IsHid : 1;
        uint8_t                 m_InterfaceRetries : 2;
        uint8_t                 m_RetriedLookup : 1;
    };

    struct Win32DirectInputRetry
    {
        GUID    m_Instance;
        uint8_t m_Attempts;
        uint8_t m_Limit;
    };

    struct Win32DeferredInstance
    {
        GUID    m_Guid;
        uint8_t m_WaitForType : 1;
    };

    // A model can still be waiting for a Bluetooth filter with no open DirectInput slots.
    struct Win32PathlessModel
    {
        DWORD                   m_Product;
        Win32RawInputInterfaces m_Raw;
        uint32_t                m_KnownAliases;
        uint32_t                m_KnownHidAliases;
        uint32_t                m_RetiringAliases;
        uint16_t                m_Provisional;
        uint8_t                 m_HasRaw : 1;
        uint8_t                 m_PathPending : 1;
        uint8_t                 m_CanOpen : 1;
        uint8_t                 m_AllAliases : 1;
    };

    struct Win32JoystickContext
    {
        Win32Joystick             m_Devices[16];
        Win32JoystickDrivers      m_Drivers;
        HWND                      m_Listener;
        HDEVNOTIFY                m_Notification;
        DWORD                     m_LastScan;
        DWORD                     m_DeferredXInputProducts[XUSER_MAX_COUNT];
        Win32DirectInputRetry     m_DirectRetries[16];
        Win32PathlessModel        m_PathlessModels[16];
        Win32DeferredInstance     m_DeferredInstances[16];
        uint8_t                   m_DeferredXInputUsers; // A user can be deferred before its product ID is available.
        uint8_t                   m_DeferredInstanceCount;
        uint8_t                   m_PathlessModelCount;
        uint8_t                   m_RetryCount;
        uint8_t                   m_EnumerationRetries;
        uint8_t                   m_Initialized : 1;
        uint8_t                   m_Rescan : 1;
        uint8_t                   m_Arrival : 1;
        uint8_t                   m_DeferredPathless : 1;
        uint8_t                   m_FilteredHid : 1; // A Bluetooth filter may lose its last possible XInput owner.
    };

    // Window callbacks and the hidden device listener share the lifetime of the window list.
    struct Win32PlatformContext
    {
        Win32DisplayContext  m_Display;
        Win32JoystickContext m_Joysticks;
        HWindow              m_Windows;
        void* volatile       m_ConsoleWindow;
        uint32_t             m_JoystickDispatchDepth;
        uint8_t              m_WindowDeletePending : 1;
        uint8_t              m_DpiAwarenessRequested : 1;
    };

    extern Win32PlatformContext g_Win32;

    void Win32InitDpi();
    void Win32ShutdownDisplay();
    void Win32ShutdownJoysticks();
}

#endif
