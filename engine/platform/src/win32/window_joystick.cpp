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
#include "joystick_packet.h"
#include "joystick_driver.h"

#include <dbt.h>
#include <dlib/array.h>
#include <dlib/dstrings.h>
#include <dlib/math.h>
#include <dlib/static_assert.h>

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
    struct Joystick
    {
        IDirectInputDevice8W* m_Direct;
        GUID                  m_Instance;
        DWORD                 m_User;
        Win32DirectControls   m_Controls;
        Win32JoystickPacket   m_Packet;
        char                  m_Name[MAX_PATH * 3 + 1];
        char                  m_Guid[33];
        uint8_t               m_Connected : 1;
        uint8_t               m_RetryIdentity : 1;
    };

    struct DirectInputFailures
    {
        GUID     m_Instance;
        uint32_t m_Count;
    };

    static struct
    {
        Joystick             m_Devices[16];
        Win32JoystickDrivers m_Drivers;
        HWND                 m_Listener;
        HDEVNOTIFY           m_Notification;
        DWORD                m_LastScan;
        DirectInputFailures  m_DirectFailures;
        uint8_t              m_DirectRetries;
        uint8_t              m_Initialized : 1;
        uint8_t              m_Rescan : 1;
    } g_Joysticks;

    DM_STATIC_ASSERT(DM_ARRAY_SIZE(g_Joysticks.m_Devices) <= sizeof(uint16_t) * 8, gamepad_slots_must_fit_pending_event_masks);

    static int FreeIndex()
    {
        for (unsigned i = 0; i < DM_ARRAY_SIZE(g_Joysticks.m_Devices); ++i)
        {
            if (!g_Joysticks.m_Devices[i].m_Connected)
            {
                return i;
            }
        }

        return -1;
    }

    static void ReleaseJoystick(Joystick& device)
    {
        if (device.m_Direct)
        {
            device.m_Direct->Unacquire();
            device.m_Direct->Release();
        }

        device = Joystick();
    }

    static void Disconnect(int slot, bool notify)
    {
        ReleaseJoystick(g_Joysticks.m_Devices[slot]);
        if (notify)
        {
            Win32NotifyGamepad(slot, WINDOW_GAMEPAD_EVENT_DISCONNECTED);
        }
    }

    static void HardwareGuid(char* guid, WORD vendor, WORD product)
    {
        dmSnPrintf(guid, 33, "03000000%02x%02x0000%02x%02x000000000000",
                   vendor & 255, vendor >> 8, product & 255, product >> 8);
    }

    static const char* XInputName(const XINPUT_CAPABILITIES& caps)
    {
        switch (caps.SubType)
        {
            case XINPUT_DEVSUBTYPE_GAMEPAD:
            {
                return (caps.Flags & XINPUT_CAPS_WIRELESS) ? "Wireless Xbox Controller" : "Xbox Controller";
            }
            case XINPUT_DEVSUBTYPE_WHEEL:
            {
                return "XInput Wheel";
            }
            case XINPUT_DEVSUBTYPE_ARCADE_STICK:
            {
                return "XInput Arcade Stick";
            }
            case XINPUT_DEVSUBTYPE_FLIGHT_STICK:
            {
                return "XInput Flight Stick";
            }
            case XINPUT_DEVSUBTYPE_DANCE_PAD:
            {
                return "XInput Dance Pad";
            }
            case XINPUT_DEVSUBTYPE_GUITAR:
            {
                return "XInput Guitar";
            }
            case XINPUT_DEVSUBTYPE_DRUM_KIT:
            {
                return "XInput Drum Kit";
            }
            default:
            {
                return "Unknown XInput Device";
            }
        }
    }

    static void SetXInputSample(Joystick& device, DWORD result, const XINPUT_STATE& state)
    {
        // Preserve raw trigger rest values. Input ignores the synthetic stick values while the sample is lost.
        device.m_Packet.m_InputLost = result != ERROR_SUCCESS;
        DecodeWin32XInput(device.m_Packet.m_InputLost ? XINPUT_GAMEPAD() : state.Gamepad, &device.m_Packet);
    }

    static bool PollDirectInput(Joystick& device)
    {
        DIJOYSTATE2 state;
        device.m_Direct->Poll();
        HRESULT hr = device.m_Direct->GetDeviceState(sizeof(state), &state);
        if (hr == DIERR_NOTACQUIRED || hr == DIERR_INPUTLOST)
        {
            device.m_Direct->Acquire();
            device.m_Direct->Poll();
            hr = device.m_Direct->GetDeviceState(sizeof(state), &state);
        }

        device.m_Packet.m_InputLost = FAILED(hr);
        if (!device.m_Packet.m_InputLost)
        {
            DecodeWin32DirectInput(state, device.m_Controls, &device.m_Packet);
        }
        // DI_NOTATTACHED is S_FALSE, so only DI_OK confirms a connection.
        else if (g_Joysticks.m_Drivers.m_Direct->GetDeviceStatus(device.m_Instance) != DI_OK)
        {
            return false;
        }
        else
        {
            // Keep the layout. A cleared axis needs the lost-input flag to distinguish it from a real midpoint.
            memset(device.m_Packet.m_Axes, 0, sizeof(device.m_Packet.m_Axes));
            memset(device.m_Packet.m_Buttons, 0, sizeof(device.m_Packet.m_Buttons));
            memset(device.m_Packet.m_Hats, 0, sizeof(device.m_Packet.m_Hats));
        }

        return true;
    }

    static void PollDevice(int slot)
    {
        Joystick& device = g_Joysticks.m_Devices[slot];
        if (device.m_Direct)
        {
            if (!PollDirectInput(device))
            {
                Disconnect(slot, true);
            }
        }
        else
        {
            XINPUT_STATE state;
            DWORD result = g_Joysticks.m_Drivers.m_State(device.m_User, &state);
            if (result == ERROR_DEVICE_NOT_CONNECTED)
            {
                Disconnect(slot, true);
            }
            else
            {
                SetXInputSample(device, result, state);
            }
        }
    }

    static void Connect(int slot)
    {
        Joystick& device = g_Joysticks.m_Devices[slot];
        device.m_Packet.m_Name = device.m_Name;
        device.m_Packet.m_Guid = device.m_Guid;
        device.m_Connected = true;
        Win32NotifyGamepad(slot, WINDOW_GAMEPAD_EVENT_CONNECTED);
    }

    static BOOL CALLBACK CollectControl(const DIDEVICEOBJECTINSTANCEW* object, void* data)
    {
        Joystick& device = *(Joystick*)data;
        Win32DirectControls& controls = device.m_Controls;
        if (object->dwType & DIDFT_AXIS)
        {
            static const GUID* axes[] = { &GUID_XAxis, &GUID_YAxis, &GUID_ZAxis, &GUID_RxAxis, &GUID_RyAxis, &GUID_RzAxis, &GUID_Slider, &GUID_Slider };
            for (uint32_t i = 0; i < DM_ARRAY_SIZE(axes); ++i)
            {
                if (!(controls.m_AxisMask & (1 << i)) && IsEqualGUID(*axes[i], object->guidType))
                {
                    DIPROPRANGE range = {};
                    range.diph.dwSize = sizeof(range);
                    range.diph.dwHeaderSize = sizeof(range.diph);
                    range.diph.dwObj = object->dwType;
                    range.diph.dwHow = DIPH_BYID;
                    range.lMin = -32768;
                    range.lMax = 32767;
                    if (SUCCEEDED(device.m_Direct->SetProperty(DIPROP_RANGE, &range.diph)))
                    {
                        controls.m_AxisMask |= 1 << i;
                    }

                    break;
                }
            }
        }
        else if ((object->dwType & DIDFT_BUTTON) && controls.m_ButtonCount < 128)
        {
            ++controls.m_ButtonCount;
        }
        else if ((object->dwType & DIDFT_POV) && controls.m_HatCount < 4)
        {
            ++controls.m_HatCount;
        }

        return DIENUM_CONTINUE;
    }

    bool Win32IsXInputDevicePath(const wchar_t* path)
    {
        // In HID#VID_...&PID_...&IG_00#serial, only the hardware ID identifies
        // the interface. A serial number can contain the same text.
        const wchar_t* hardware = wcschr(path, L'#');
        for (const wchar_t* p = hardware ? hardware + 1 : path; *p && *p != L'#'; ++p)
        {
            if (*p == L'&' && _wcsnicmp(p + 1, L"IG_", 3) == 0)
            {
                return true;
            }
        }

        // Bluetooth XInputHID devices can have an ordinary HID path without IG_.
        return Win32HasXInputHidFilter(path);
    }

    // A vendor/product pair describes a model. Filter XInput interfaces on this instance only.
    static bool UseDirectInput(IDirectInputDevice8W* device, DWORD device_type, bool& retry)
    {
        if (!g_Joysticks.m_Drivers.m_State)
        {
            return true;
        }

        DIPROPGUIDANDPATH path = {};
        path.diph.dwSize = sizeof(path);
        path.diph.dwHeaderSize = sizeof(path.diph);
        path.diph.dwHow = DIPH_DEVICE;
        HRESULT result = device->GetProperty(DIPROP_GUIDANDPATH, &path.diph);
        static const GUID xusb = { 0xec87f1e3, 0xc13b, 0x4100, { 0xb5, 0xf7, 0x8b, 0x84, 0xd5, 0x42, 0x60, 0xcb } };
        if (SUCCEEDED(result) && IsEqualGUID(path.guidClass, xusb))
        {
            return false;
        }

        if (FAILED(result) || !path.wszPath[0])
        {
            // Legacy devices and drivers without path support still work through DirectInput.
            if (!(device_type & DIDEVTYPE_HID) || result == DIERR_UNSUPPORTED || result == DIERR_OBJECTNOTFOUND || result == DIERR_INVALIDPARAM)
            {
                return true;
            }

            // The interface may still be starting. Retry before publishing a possible duplicate.
            retry = true;
            return false;
        }

        path.wszPath[DM_ARRAY_SIZE(path.wszPath) - 1] = 0;
        return !Win32IsXInputDevicePath(path.wszPath);
    }

    static bool PrepareDirectInput(const DIDEVICEINSTANCEW& instance, Joystick& device)
    {
        if (FAILED(device.m_Direct->SetDataFormat(&c_dfDIJoystick2)) ||
            FAILED(device.m_Direct->SetCooperativeLevel(g_Joysticks.m_Listener, DISCL_BACKGROUND | DISCL_NONEXCLUSIVE)) ||
            FAILED(device.m_Direct->EnumObjects(CollectControl, &device, DIDFT_AXIS | DIDFT_BUTTON | DIDFT_POV)) ||
            !WideCharToMultiByte(CP_UTF8, 0, instance.tszInstanceName, -1, device.m_Name, sizeof(device.m_Name), 0, 0))
        {
            return false;
        }

        if (memcmp(instance.guidProduct.Data4 + 2, "PIDVID", 6) == 0)
        {
            HardwareGuid(device.m_Guid, LOWORD(instance.guidProduct.Data1), HIWORD(instance.guidProduct.Data1));
            // The DirectInput view of an XUSB gamepad exposes X, Y, Z, Rx and Ry.
            device.m_Packet.m_HasCombinedTriggerAxis = device.m_Controls.m_AxisMask == 0x1f;
        }
        else
        {
            dmStrlCpy(device.m_Guid, "05000000000000000000000000000000", sizeof(device.m_Guid));
            const char* digits = "0123456789abcdef";
            for (unsigned i = 0; i < 11 && device.m_Name[i]; ++i)
            {
                uint8_t c = (uint8_t)device.m_Name[i];
                device.m_Guid[8 + i * 2] = digits[c >> 4];
                device.m_Guid[9 + i * 2] = digits[c & 15];
            }
        }

        device.m_Instance = instance.guidInstance;
        device.m_Direct->Acquire();
        // The device can disappear between enumeration and its first sample.
        return PollDirectInput(device);
    }

    // Both an opened controller and a confirmed XInput interface resolve this instance.
    static bool ResolveDirectInput(const DIDEVICEINSTANCEW& instance, int slot)
    {
        IDirectInputDevice8W* direct;
        if (FAILED(g_Joysticks.m_Drivers.m_Direct->CreateDevice(instance.guidInstance, &direct, 0)))
        {
            return false;
        }

        bool retry = false;
        if (!UseDirectInput(direct, instance.dwDevType, retry))
        {
            direct->Release();
            return !retry;
        }

        Joystick& device = g_Joysticks.m_Devices[slot];
        device.m_Direct = direct;
        if (!PrepareDirectInput(instance, device))
        {
            ReleaseJoystick(device);
            return false;
        }

        Connect(slot);
        return true;
    }

    static BOOL CALLBACK OpenDirectInput(const DIDEVICEINSTANCEW* instance, void* data)
    {
        for (unsigned i = 0; i < DM_ARRAY_SIZE(g_Joysticks.m_Devices); ++i)
        {
            const Joystick& device = g_Joysticks.m_Devices[i];
            if (device.m_Direct && IsEqualGUID(device.m_Instance, instance->guidInstance))
            {
                return DIENUM_CONTINUE;
            }
        }

        int slot = FreeIndex();
        DirectInputFailures& failed = *(DirectInputFailures*)data;
        if (slot < 0 || !ResolveDirectInput(*instance, slot))
        {
            failed.m_Instance = instance->guidInstance;
            ++failed.m_Count;
            return slot < 0 ? DIENUM_STOP : DIENUM_CONTINUE;
        }

        // Only finish early when the sole failed instance is resolved, or a failed
        // enumeration (no instance) has now opened a controller.
        const DirectInputFailures& pending = g_Joysticks.m_DirectFailures;
        if ((pending.m_Count == 1 && IsEqualGUID(pending.m_Instance, instance->guidInstance)) ||
            (pending.m_Count == 0 && g_Joysticks.m_Devices[slot].m_Direct))
        {
            g_Joysticks.m_DirectRetries = 0;
        }

        return DIENUM_CONTINUE;
    }

    void Win32JoysticksChanged()
    {
        g_Joysticks.m_Rescan = true;
    }

    static void InitJoysticks()
    {
        g_Joysticks.m_Initialized = true;

        HINSTANCE instance = GetModuleHandleW(0);
        g_Joysticks.m_Listener = CreateWindowExW(0, WIN32_WINDOW_CLASS, L"", WS_POPUP, 0, 0, 1, 1, 0, 0, instance, 0);
        if (g_Joysticks.m_Listener)
        {
            DEV_BROADCAST_DEVICEINTERFACE_W filter = {};
            filter.dbcc_size = sizeof(filter);
            filter.dbcc_devicetype = DBT_DEVTYP_DEVICEINTERFACE;
            static const GUID hid_interface = { 0x4d1e55b2, 0xf16f, 0x11cf, { 0x88, 0xcb, 0x00, 0x11, 0x11, 0x00, 0x00, 0x30 } };
            filter.dbcc_classguid = hid_interface;
            g_Joysticks.m_Notification = RegisterDeviceNotificationW(g_Joysticks.m_Listener, &filter, DEVICE_NOTIFY_WINDOW_HANDLE);
        }

        Win32OpenJoystickDrivers(instance, &g_Joysticks.m_Drivers);
        Win32JoysticksChanged();
    }

    static int FindXInputSlot(DWORD user)
    {
        for (unsigned i = 0; i < DM_ARRAY_SIZE(g_Joysticks.m_Devices); ++i)
        {
            const Joystick& device = g_Joysticks.m_Devices[i];
            if (device.m_Connected && !device.m_Direct && device.m_User == user)
            {
                return i;
            }
        }

        return FreeIndex();
    }

    static void DiscoverXInput(DWORD user, bool rescan)
    {
        int slot = FindXInputSlot(user);
        if (slot < 0)
        {
            return;
        }

        Joystick& device = g_Joysticks.m_Devices[slot];
        if (device.m_Connected && !rescan && !device.m_RetryIdentity)
        {
            return;
        }

        const Win32JoystickDrivers& drivers = g_Joysticks.m_Drivers;
        XINPUT_CAPABILITIES caps = {};
        if (drivers.m_Capabilities(user, 0, &caps) != ERROR_SUCCESS)
        {
            device.m_RetryIdentity = device.m_Connected;
            return;
        }

        // PollDevice already sampled connected users this frame.
        if (!device.m_Connected)
        {
            XINPUT_STATE state;
            DWORD result = drivers.m_State(user, &state);
            if (result == ERROR_DEVICE_NOT_CONNECTED)
            {
                return;
            }

            SetXInputSample(device, result, state);
        }

        DWORD hardware_id = 0;
        if (drivers.m_Extended)
        {
            Win32XInputCapabilities ex = {};
            if (drivers.m_Extended(1, user, 0, &ex) == ERROR_SUCCESS && ex.m_Vendor && ex.m_Product)
            {
                hardware_id = MAKELONG(ex.m_Vendor, ex.m_Product);
            }
        }

        const char* name = XInputName(caps);
        device.m_RetryIdentity = drivers.m_Extended && !hardware_id;
        if (device.m_Connected)
        {
            // Learning the ID late must not change the GUID used to choose the mapping.
            const DWORD previous_id = device.m_Packet.m_XInputHardwareId;
            bool replaced = hardware_id && previous_id && hardware_id != previous_id;
            if (!replaced && strcmp(device.m_Name, name) == 0)
            {
                if (hardware_id)
                {
                    device.m_Packet.m_XInputHardwareId = hardware_id;
                }

                return;
            }

            // The same user index can be reused between polls. Keep this frame's sample.
            device.m_Connected = false;
            Win32NotifyGamepad(slot, WINDOW_GAMEPAD_EVENT_DISCONNECTED);
        }

        device.m_User = user;
        device.m_Packet.m_XInputHardwareId = hardware_id;
        dmStrlCpy(device.m_Name, name, sizeof(device.m_Name));
        if (hardware_id)
        {
            HardwareGuid(device.m_Guid, LOWORD(hardware_id), HIWORD(hardware_id));
        }
        else
        {
            dmSnPrintf(device.m_Guid, sizeof(device.m_Guid), "78696e707574%02x000000000000000000", caps.SubType);
        }

        Connect(slot);
    }

    static void DiscoverJoysticks(bool rescan)
    {
        if (g_Joysticks.m_Drivers.m_State)
        {
            for (DWORD i = 0; i < XUSER_MAX_COUNT; ++i)
            {
                // A callback may pump another device change. Query the remaining
                // identities with fresh samples on the next poll.
                if (g_Joysticks.m_Rescan)
                {
                    return;
                }

                DiscoverXInput(i, rescan);
            }
        }

        IDirectInput8W* direct = g_Joysticks.m_Drivers.m_Direct;
        if (direct && (rescan || (g_Joysticks.m_DirectRetries && FreeIndex() >= 0)))
        {
            DirectInputFailures failed = {};
            HRESULT result = direct->EnumDevices(DI8DEVCLASS_GAMECTRL, OpenDirectInput, &failed, DIEDFL_ATTACHEDONLY);
            if (FAILED(result) || failed.m_Count)
            {
                // A partial list can omit a starting controller. Keep one more scan in reserve.
                g_Joysticks.m_DirectFailures = failed;
                g_Joysticks.m_DirectRetries = 2;
            }
            else if (g_Joysticks.m_DirectRetries)
            {
                --g_Joysticks.m_DirectRetries;
            }
        }
    }

    void Win32PollJoysticks(bool initialize, DWORD now_ms)
    {
        // A callback can pump events. Finish notifying all windows before polling again.
        if (Win32JoystickDispatch::IsActive())
        {
            return;
        }

        if (!g_Joysticks.m_Initialized)
        {
            if (!initialize)
            {
                return;
            }

            InitJoysticks();
        }

        Win32JoystickDispatch dispatch;
        const bool rescan = g_Joysticks.m_Rescan;
        g_Joysticks.m_Rescan = false;
        for (unsigned i = 0; i < DM_ARRAY_SIZE(g_Joysticks.m_Devices); ++i)
        {
            if (g_Joysticks.m_Devices[i].m_Connected)
            {
                PollDevice(i);
            }
        }

        // A device notification can arrive before XInput has a sample or a hardware ID.
        const DWORD retry_ms = 3000;
        bool retry = g_Joysticks.m_Drivers.m_State || g_Joysticks.m_DirectRetries;
        if (rescan || (retry && now_ms - g_Joysticks.m_LastScan >= retry_ms))
        {
            g_Joysticks.m_LastScan = now_ms;
            DiscoverJoysticks(rescan);
        }
    }

    void Win32ShutdownJoysticks()
    {
        for (unsigned i = 0; i < DM_ARRAY_SIZE(g_Joysticks.m_Devices); ++i)
        {
            Disconnect(i, false);
        }

        if (g_Joysticks.m_Drivers.m_Direct)
        {
            g_Joysticks.m_Drivers.m_Direct->Release();
        }

        if (g_Joysticks.m_Notification)
        {
            UnregisterDeviceNotification(g_Joysticks.m_Notification);
        }

        if (g_Joysticks.m_Listener)
        {
            DestroyWindow(g_Joysticks.m_Listener);
        }

        if (g_Joysticks.m_Drivers.m_XInput)
        {
            FreeLibrary(g_Joysticks.m_Drivers.m_XInput);
        }

        memset(&g_Joysticks, 0, sizeof(g_Joysticks));
    }

    const Win32JoystickPacket* GetWin32JoystickPacket(uint32_t index)
    {
        if (index >= DM_ARRAY_SIZE(g_Joysticks.m_Devices) || !g_Joysticks.m_Devices[index].m_Connected)
        {
            return 0;
        }

        return &g_Joysticks.m_Devices[index].m_Packet;
    }

    bool Win32JoystickPresent(int index)
    {
        if ((unsigned)index >= DM_ARRAY_SIZE(g_Joysticks.m_Devices))
        {
            return false;
        }

        if (!g_Joysticks.m_Initialized)
        {
            Win32PollJoysticks(true, GetTickCount());
        }

        // Inside a callback, queries must see the sample that triggered the event.
        if (g_Joysticks.m_Devices[index].m_Connected && !Win32JoystickDispatch::IsActive())
        {
            PollDevice(index);
        }

        return g_Joysticks.m_Devices[index].m_Connected;
    }

    const char* GetJoystickDeviceName(HWindow, uint32_t index)
    {
        return Win32JoystickPresent(index) ? g_Joysticks.m_Devices[index].m_Name : 0;
    }

    const char* GetJoystickDeviceGuid(HWindow, uint32_t index)
    {
        return Win32JoystickPresent(index) ? g_Joysticks.m_Devices[index].m_Guid : 0;
    }

    uint32_t GetJoystickAxes(HWindow, uint32_t index, float* values, uint32_t capacity)
    {
        if (!Win32JoystickPresent(index))
        {
            return 0;
        }

        const Win32JoystickPacket& packet = g_Joysticks.m_Devices[index].m_Packet;
        uint32_t count = dmMath::Min(capacity, (uint32_t)packet.m_AxisCount);
        if (count)
        {
            memcpy(values, packet.m_Axes, count * sizeof(float));
        }

        return count;
    }

    uint32_t GetJoystickHats(HWindow, uint32_t index, uint8_t* values, uint32_t capacity)
    {
        if (!Win32JoystickPresent(index))
        {
            return 0;
        }

        const Win32JoystickPacket& packet = g_Joysticks.m_Devices[index].m_Packet;
        uint32_t count = dmMath::Min(capacity, (uint32_t)packet.m_HatCount);
        if (count)
        {
            memcpy(values, packet.m_Hats, count);
        }

        return count;
    }

    uint32_t GetJoystickButtons(HWindow, uint32_t index, uint8_t* values, uint32_t capacity)
    {
        if (!Win32JoystickPresent(index))
        {
            return 0;
        }

        const Win32JoystickPacket& packet = g_Joysticks.m_Devices[index].m_Packet;
        uint32_t count = dmMath::Min(capacity, (uint32_t)packet.m_ButtonCount);
        if (count)
        {
            memcpy(values, packet.m_Buttons, count);
        }

        return count;
    }

}
