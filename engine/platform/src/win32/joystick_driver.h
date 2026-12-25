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

#ifndef DM_WIN32_JOYSTICK_DRIVER_H
#define DM_WIN32_JOYSTICK_DRIVER_H

#include "joystick_packet.h"
#include <dlib/array.h>

// The Windows SDK hides these runtime capability values at the engine's minimum WINVER.
#ifndef XINPUT_DEVSUBTYPE_WHEEL
#define XINPUT_DEVSUBTYPE_WHEEL 0x02
#define XINPUT_DEVSUBTYPE_ARCADE_STICK 0x03
#define XINPUT_DEVSUBTYPE_FLIGHT_STICK 0x04
#define XINPUT_DEVSUBTYPE_DANCE_PAD 0x05
#define XINPUT_DEVSUBTYPE_GUITAR 0x06
#define XINPUT_DEVSUBTYPE_DRUM_KIT 0x08
#define XINPUT_CAPS_WIRELESS 0x0002
#endif

namespace dmPlatform
{
    struct Win32XInputCapabilities
    {
        XINPUT_CAPABILITIES m_Capabilities;
        WORD                m_Vendor;
        WORD                m_Product;
        WORD                m_Version;
        WORD                m_Reserved;
        DWORD               m_Reserved2;
    };

    typedef BOOLEAN (WINAPI* HidDGetStringFn)(HANDLE device, PVOID buffer, ULONG buffer_length);

    struct Win32JoystickDrivers
    {
        IDirectInput8W* m_Direct;
        HMODULE         m_XInput;
        HMODULE         m_Hid;
        HidDGetStringFn m_HidDGetManufacturerString;
        HidDGetStringFn m_HidDGetProductString;
        DWORD(WINAPI * m_State)(DWORD, XINPUT_STATE*);
        DWORD(WINAPI * m_Capabilities)(DWORD, DWORD, XINPUT_CAPABILITIES*);
        DWORD(WINAPI * m_Extended)(DWORD, DWORD, DWORD, Win32XInputCapabilities*);
        uint8_t m_HidFunctionsResolved : 1;
    };

    enum Win32JoystickInterface
    {
        JOYSTICK_INTERFACE_DIRECTINPUT,
        JOYSTICK_INTERFACE_XINPUT,
        JOYSTICK_INTERFACE_XUSB,
        JOYSTICK_INTERFACE_UNKNOWN,
        JOYSTICK_INTERFACE_STARTING,
        JOYSTICK_INTERFACE_PATHLESS,
    };

    struct Win32RawInputInterfaces
    {
        uint32_t m_XInput;
        uint32_t m_DirectInput;
    };

    typedef UINT (WINAPI* Win32GetRawInputListFn)(RAWINPUTDEVICELIST*, UINT*, UINT);

    static inline bool Win32GetRawInputDevices(dmArray<RAWINPUTDEVICELIST>& devices, Win32GetRawInputListFn get_list)
    {
        devices.SetSize(0);
        UINT capacity = 0;
        if (get_list(0, &capacity, sizeof(RAWINPUTDEVICELIST)) == (UINT) -1)
        {
            return false;
        }

        if (!capacity)
        {
            return true;
        }

        devices.SetCapacity(capacity);
        // The list can shrink between calls. Only the return value gives the number written.
        UINT count = get_list(devices.Begin(), &capacity, sizeof(RAWINPUTDEVICELIST));
        if (count == (UINT) -1)
        {
            return false;
        }

        devices.SetSize(count);
        return true;
    }

    Win32JoystickInterface Win32GetJoystickInterfaceType(const wchar_t* path);
    Win32JoystickInterface Win32GetHidInterfaceType(const wchar_t* path);
    bool Win32GetRawInputInterfaces(DWORD product, Win32RawInputInterfaces* interfaces);
    bool Win32IsXInputHardwarePath(const wchar_t* path);
    void Win32OpenJoystickDrivers(HINSTANCE instance, Win32JoystickDrivers* drivers);
}
#endif
