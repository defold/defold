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
        DWORD                 m_HidProduct;
        Win32DirectControls   m_Controls;
        Win32JoystickPacket   m_Packet;
        char                  m_Name[MAX_PATH * 3 + 1];
        char                  m_Guid[33];
        uint8_t               m_Connected : 1;
        uint8_t               m_RetryIdentity : 1;
        uint8_t               m_IsHid : 1;
        uint8_t               m_InterfaceRetries : 2;
    };

    // Spend retries on timer ticks only. A device may be absent from an otherwise successful scan.
    const uint8_t ENUMERATION_RETRIES = 2;
    const uint8_t OPEN_RETRIES = 3;

    struct DirectInputRetry
    {
        GUID    m_Instance;
        uint8_t m_Attempts;
        uint8_t m_Limit;
    };

    static struct
    {
        Joystick             m_Devices[16];
        Win32JoystickDrivers m_Drivers;
        HWND                 m_Listener;
        HDEVNOTIFY           m_Notification;
        DWORD                m_LastScan;
        DirectInputRetry     m_DirectRetries[16];
        uint8_t              m_RetryCount;
        uint8_t              m_EnumerationRetries;
        uint8_t              m_Initialized : 1;
        uint8_t              m_Rescan : 1;
    } g_Joysticks;

    DM_STATIC_ASSERT(DM_ARRAY_SIZE(g_Joysticks.m_Devices) <= sizeof(uint16_t) * 8, gamepad_slots_must_fit_pending_event_masks);

    static int32_t FreeIndex()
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

    static void Disconnect(int32_t slot, bool notify)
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

    static void PollDevice(int32_t slot)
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

    static void Connect(int32_t slot)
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

    bool Win32IsXInputHardwarePath(const wchar_t* path)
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

        return false;
    }

    Win32JoystickInterface Win32GetJoystickInterfaceType(const wchar_t* path)
    {
        if (Win32IsXInputHardwarePath(path))
        {
            return JOYSTICK_INTERFACE_XINPUT;
        }

        // Bluetooth XInputHID devices can have an ordinary HID path without IG_.
        return Win32GetHidInterfaceType(path);
    }

    // A vendor/product pair describes a model. Filter XInput interfaces on this instance only.
    static Win32JoystickInterface GetJoystickInterface(IDirectInputDevice8W* device, DWORD device_type)
    {
        if (!g_Joysticks.m_Drivers.m_State)
        {
            return JOYSTICK_INTERFACE_DIRECTINPUT;
        }

        DIPROPGUIDANDPATH path = {};
        path.diph.dwSize = sizeof(path);
        path.diph.dwHeaderSize = sizeof(path.diph);
        path.diph.dwHow = DIPH_DEVICE;
        HRESULT result = device->GetProperty(DIPROP_GUIDANDPATH, &path.diph);
        static const GUID xusb = { 0xec87f1e3, 0xc13b, 0x4100, { 0xb5, 0xf7, 0x8b, 0x84, 0xd5, 0x42, 0x60, 0xcb } };
        if (SUCCEEDED(result) && IsEqualGUID(path.guidClass, xusb))
        {
            return JOYSTICK_INTERFACE_XINPUT;
        }

        if (FAILED(result) || !path.wszPath[0])
        {
            if (!(device_type & DIDEVTYPE_HID))
            {
                return JOYSTICK_INTERFACE_DIRECTINPUT;
            }

            // Some HID drivers reject this property. Keep their classification provisional.
            if (result == DIERR_UNSUPPORTED || result == DIERR_OBJECTNOTFOUND || result == DIERR_INVALIDPARAM)
            {
                return JOYSTICK_INTERFACE_PATHLESS;
            }

            // The interface may still be starting. Retry before publishing a possible duplicate.
            return JOYSTICK_INTERFACE_STARTING;
        }

        path.wszPath[DM_ARRAY_SIZE(path.wszPath) - 1] = 0;
        return Win32GetJoystickInterfaceType(path.wszPath);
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
            device.m_HidProduct = instance.guidProduct.Data1;
            HardwareGuid(device.m_Guid, LOWORD(device.m_HidProduct), HIWORD(device.m_HidProduct));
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
        device.m_IsHid = (instance.dwDevType & DIDEVTYPE_HID) != 0;
        device.m_InterfaceRetries = ENUMERATION_RETRIES;
        device.m_Direct->Acquire();
        // The device can disappear between enumeration and its first sample.
        return PollDirectInput(device);
    }

    struct PendingDirectInput
    {
        IDirectInputDevice8W* m_Direct;
        DIDEVICEINSTANCEW     m_Instance;
    };

    struct DirectInputModel
    {
        DWORD    m_Product;
        uint32_t m_Total;
        uint32_t m_XInput;
        uint16_t m_Provisional;
        uint8_t  m_HasPathless : 1;
        uint8_t  m_Incomplete : 1;
        uint8_t  m_CanOpen : 1;
    };

    struct DirectInputScan
    {
        dmArray<DirectInputModel>   m_Models;
        dmArray<PendingDirectInput> m_Pathless;
        uint8_t                     m_Overflow : 1;
        uint8_t                     m_DeviceChange : 1;
        uint8_t                     m_RetryDue : 1;
        uint8_t                     m_Complete : 1;
        uint8_t                     m_Scanned : 1;
        uint8_t                     m_InterfacesChecked : 1;
    };

    static DirectInputModel& GetDirectInputModel(DirectInputScan& scan, DWORD product)
    {
        for (unsigned i = 0; i < scan.m_Models.Size(); ++i)
        {
            if (scan.m_Models[i].m_Product == product)
            {
                return scan.m_Models[i];
            }
        }

        DirectInputModel model = {};
        model.m_Product = product;
        if (scan.m_Models.Full())
        {
            scan.m_Models.OffsetCapacity(4);
        }

        scan.m_Models.Push(model);
        return scan.m_Models.Back();
    }

    static uint8_t ConnectDirectInput(const DIDEVICEINSTANCEW& instance, IDirectInputDevice8W* direct, int32_t slot)
    {
        Joystick& device = g_Joysticks.m_Devices[slot];
        device.m_Direct = direct;
        if (!PrepareDirectInput(instance, device))
        {
            ReleaseJoystick(device);
            return OPEN_RETRIES;
        }

        Connect(slot);
        return 0;
    }

    // When the HID path is unavailable, wait until we know which aliases have already been filtered.
    static uint8_t ResolveDirectInput(DirectInputScan& scan, DirectInputModel& model, const DIDEVICEINSTANCEW& instance, int32_t slot)
    {
        IDirectInputDevice8W* direct;
        if (FAILED(g_Joysticks.m_Drivers.m_Direct->CreateDevice(instance.guidInstance, &direct, 0)))
        {
            model.m_Incomplete = true;
            return OPEN_RETRIES;
        }

        Win32JoystickInterface type = GetJoystickInterface(direct, instance.dwDevType);
        if (type == JOYSTICK_INTERFACE_DIRECTINPUT ||
            (type == JOYSTICK_INTERFACE_PATHLESS && memcmp(instance.guidProduct.Data4 + 2, "PIDVID", 6) != 0))
        {
            return ConnectDirectInput(instance, direct, slot);
        }

        if (type == JOYSTICK_INTERFACE_PATHLESS)
        {
            if (scan.m_Pathless.Full())
            {
                scan.m_Pathless.OffsetCapacity(1);
            }

            PendingDirectInput pending;
            pending.m_Direct = direct;
            pending.m_Instance = instance;
            scan.m_Pathless.Push(pending);
            model.m_HasPathless = true;
            return ENUMERATION_RETRIES;
        }

        direct->Release();
        if (type == JOYSTICK_INTERFACE_XINPUT)
        {
            ++model.m_XInput;
            return 0;
        }

        model.m_Incomplete = true;
        return type == JOYSTICK_INTERFACE_STARTING ? OPEN_RETRIES : ENUMERATION_RETRIES;
    }

    static void SetDirectInputRetry(DirectInputScan& scan, const GUID& instance, uint8_t limit)
    {
        for (unsigned i = 0; i < g_Joysticks.m_RetryCount; ++i)
        {
            DirectInputRetry& retry = g_Joysticks.m_DirectRetries[i];
            if (IsEqualGUID(retry.m_Instance, instance))
            {
                if (limit)
                {
                    // A device can return with the same instance GUID on its last scheduled retry.
                    if (scan.m_DeviceChange)
                    {
                        retry.m_Attempts = 0;
                    }

                    retry.m_Limit = limit;
                }
                else
                {
                    retry = g_Joysticks.m_DirectRetries[--g_Joysticks.m_RetryCount];
                }

                return;
            }
        }

        if (limit)
        {
            if (g_Joysticks.m_RetryCount == DM_ARRAY_SIZE(g_Joysticks.m_DirectRetries))
            {
                scan.m_Overflow = true;
                return;
            }

            DirectInputRetry& retry = g_Joysticks.m_DirectRetries[g_Joysticks.m_RetryCount++];
            retry.m_Instance = instance;
            retry.m_Attempts = 0;
            retry.m_Limit = limit;
        }
    }

    static BOOL CALLBACK OpenDirectInput(const DIDEVICEINSTANCEW* instance, void* data)
    {
        DirectInputScan& scan = *(DirectInputScan*)data;
        DirectInputModel& model = GetDirectInputModel(scan, instance->guidProduct.Data1);
        ++model.m_Total;
        for (unsigned i = 0; i < DM_ARRAY_SIZE(g_Joysticks.m_Devices); ++i)
        {
            const Joystick& device = g_Joysticks.m_Devices[i];
            if (device.m_Direct && IsEqualGUID(device.m_Instance, instance->guidInstance))
            {
                return DIENUM_CONTINUE;
            }
        }

        int32_t slot = FreeIndex();
        if (slot < 0)
        {
            scan.m_Complete = false;
            // Reserve a scan for the next free slot even during a burst of device changes.
            if (!g_Joysticks.m_EnumerationRetries)
            {
                g_Joysticks.m_EnumerationRetries = 1;
            }

            return DIENUM_STOP;
        }

        uint8_t limit = ResolveDirectInput(scan, model, *instance, slot);
        SetDirectInputRetry(scan, instance->guidInstance, limit);
        return DIENUM_CONTINUE;
    }

    static void CheckRawInterfaces(DirectInputModel& model, bool complete)
    {
        Win32RawInputInterfaces raw;
        if (!Win32GetRawInputInterfaces(model.m_Product, &raw))
        {
            return;
        }

        // A confirmed XUSB interface may have no Raw Input counterpart. Never assign
        // an unaccounted XInput interface to a particular DirectInput instance.
        uint32_t users = 0;
        bool unknown_user = false;
        for (unsigned i = 0; i < DM_ARRAY_SIZE(g_Joysticks.m_Devices); ++i)
        {
            const Joystick& device = g_Joysticks.m_Devices[i];
            if (device.m_Connected && !device.m_Direct)
            {
                users += device.m_Packet.m_XInputHardwareId == model.m_Product;
                unknown_user |= device.m_Packet.m_XInputHardwareId == 0;
            }
        }

        // Some legacy HID drivers do not expose a Raw Input collection at all.
        const bool legacy = !users && !unknown_user && !raw.m_XInput && !raw.m_DirectInput;
        model.m_CanOpen = legacy || (users <= model.m_XInput && raw.m_XInput <= model.m_XInput &&
                                     raw.m_DirectInput >= model.m_Total - model.m_XInput);

        // An earlier partial list may have exposed only another controller's Raw Input handle.
        // Reconsider open devices with the same evidence as new ones, never by handle or order.
        if (complete && !model.m_Incomplete && !model.m_CanOpen && raw.m_XInput &&
            model.m_Total >= raw.m_XInput + raw.m_DirectInput)
        {
            for (unsigned i = 0; i < DM_ARRAY_SIZE(g_Joysticks.m_Devices); ++i)
            {
                if (model.m_Provisional & (1U << i))
                {
                    Disconnect(i, true);
                }
            }
        }
    }

    static void OpenPathlessDevices(DirectInputScan& scan)
    {
        for (unsigned i = 0; i < scan.m_Models.Size(); ++i)
        {
            DirectInputModel& model = scan.m_Models[i];
            if (model.m_Provisional || model.m_HasPathless)
            {
                CheckRawInterfaces(model, scan.m_Complete);
            }
        }

        for (unsigned i = 0; i < scan.m_Pathless.Size(); ++i)
        {
            const PendingDirectInput& pending = scan.m_Pathless[i];
            DirectInputModel& model = GetDirectInputModel(scan, pending.m_Instance.guidProduct.Data1);

            int32_t slot = FreeIndex();
            if (slot < 0 || !model.m_CanOpen)
            {
                pending.m_Direct->Release();
                continue;
            }

            uint8_t limit = ConnectDirectInput(pending.m_Instance, pending.m_Direct, slot);
            SetDirectInputRetry(scan, pending.m_Instance.guidInstance, limit);
        }
    }

    static bool DirectInputPending()
    {
        return g_Joysticks.m_EnumerationRetries || g_Joysticks.m_RetryCount;
    }

    static void ScanDirectInput(DirectInputScan& scan)
    {
        scan.m_Scanned = true;
        if (scan.m_RetryDue)
        {
            if (g_Joysticks.m_EnumerationRetries)
            {
                --g_Joysticks.m_EnumerationRetries;
            }

            for (unsigned i = 0; i < g_Joysticks.m_RetryCount; ++i)
            {
                DirectInputRetry& retry = g_Joysticks.m_DirectRetries[i];
                // Allow an extra open attempt only while the device is still enumerated.
                retry.m_Limit = 0;
                ++retry.m_Attempts;
            }
        }

        scan.m_Complete = true;
        if (FAILED(g_Joysticks.m_Drivers.m_Direct->EnumDevices(DI8DEVCLASS_GAMECTRL, OpenDirectInput, &scan, DIEDFL_ATTACHEDONLY)))
        {
            scan.m_Complete = false;
            // Recovering one instance cannot prove that the entire list is available.
            g_Joysticks.m_EnumerationRetries = ENUMERATION_RETRIES;
        }

        OpenPathlessDevices(scan);
        // Keep expired, still-present entries until the last retry so two failures cannot restart one another.
        bool pending = false;
        for (unsigned i = g_Joysticks.m_RetryCount; i > 0; --i)
        {
            DirectInputRetry& retry = g_Joysticks.m_DirectRetries[i - 1];
            if (retry.m_Attempts < (retry.m_Limit ? retry.m_Limit : ENUMERATION_RETRIES))
            {
                pending = true;
            }
            else if (!retry.m_Limit)
            {
                retry = g_Joysticks.m_DirectRetries[--g_Joysticks.m_RetryCount];
            }
        }

        if (scan.m_Overflow && g_Joysticks.m_RetryCount < DM_ARRAY_SIZE(g_Joysticks.m_DirectRetries))
        {
            g_Joysticks.m_EnumerationRetries = ENUMERATION_RETRIES;
        }

        if (!pending)
        {
            g_Joysticks.m_RetryCount = 0;
        }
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

    static int32_t FindXInputSlot(DWORD user)
    {
        for (unsigned i = 0; i < DM_ARRAY_SIZE(g_Joysticks.m_Devices); ++i)
        {
            const Joystick& device = g_Joysticks.m_Devices[i];
            if (device.m_Connected && !device.m_Direct && device.m_User == user)
            {
                return i;
            }
        }

        return -1;
    }

    // A Bluetooth filter may load after the first successful path query. Only a
    // confirmed alias can retire an active slot. Retry failed lookups on the timer.
    static void RecheckHidInterfaces(DirectInputScan& scan, bool all)
    {
        scan.m_InterfacesChecked = true;
        for (unsigned i = 0; i < DM_ARRAY_SIZE(g_Joysticks.m_Devices); ++i)
        {
            Joystick& device = g_Joysticks.m_Devices[i];
            if (!device.m_IsHid || (!all && !device.m_InterfaceRetries))
            {
                continue;
            }

            Win32JoystickInterface type = GetJoystickInterface(device.m_Direct, DIDEVTYPE_HID);
            if (type == JOYSTICK_INTERFACE_PATHLESS && device.m_HidProduct)
            {
                GetDirectInputModel(scan, device.m_HidProduct).m_Provisional |= 1U << i;
            }

            device.m_InterfaceRetries = all ? ENUMERATION_RETRIES : device.m_InterfaceRetries - 1;
            if (type == JOYSTICK_INTERFACE_XINPUT)
            {
                Disconnect(i, true);
            }
        }

        // Resolve provisional slots before assigning player indices to newly ready users.
        if (scan.m_Models.Size())
        {
            ScanDirectInput(scan);
        }
    }

    static void DiscoverXInput(DWORD user, DirectInputScan& scan)
    {
        const bool rescan = scan.m_DeviceChange;
        int32_t slot = FindXInputSlot(user);
        if (slot >= 0 && !rescan && !g_Joysticks.m_Devices[slot].m_RetryIdentity)
        {
            return;
        }

        const Win32JoystickDrivers& drivers = g_Joysticks.m_Drivers;
        XINPUT_CAPABILITIES caps = {};
        if (drivers.m_Capabilities(user, 0, &caps) != ERROR_SUCCESS)
        {
            if (slot >= 0)
            {
                g_Joysticks.m_Devices[slot].m_RetryIdentity = true;
            }

            return;
        }

        // PollDevice already sampled connected users this frame.
        if (slot < 0)
        {
            XINPUT_STATE state;
            DWORD result = drivers.m_State(user, &state);
            if (result == ERROR_DEVICE_NOT_CONNECTED)
            {
                return;
            }

            if (!scan.m_InterfacesChecked)
            {
                // A user can become ready without a new WM_DEVICECHANGE. Retire a confirmed
                // alias before choosing a slot so that player index can be reused.
                RecheckHidInterfaces(scan, true);
            }

            slot = FreeIndex();
            if (slot < 0 || g_Joysticks.m_Rescan)
            {
                return;
            }

            SetXInputSample(g_Joysticks.m_Devices[slot], result, state);
        }

        Joystick& device = g_Joysticks.m_Devices[slot];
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

    static void DiscoverJoysticks(bool rescan, bool retry_due)
    {
        DirectInputScan scan = {};
        scan.m_RetryDue = retry_due;
        scan.m_DeviceChange = rescan;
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

                DiscoverXInput(i, scan);
            }

            if (!scan.m_InterfacesChecked)
            {
                RecheckHidInterfaces(scan, rescan);
            }
        }

        if (!scan.m_Scanned && g_Joysticks.m_Drivers.m_Direct && (rescan || (DirectInputPending() && FreeIndex() >= 0)))
        {
            ScanDirectInput(scan);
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
        const bool pending = DirectInputPending();
        const bool elapsed = now_ms - g_Joysticks.m_LastScan >= retry_ms;
        if (rescan || (elapsed && (g_Joysticks.m_Drivers.m_State || pending)))
        {
            // A burst of device changes must neither spend nor postpone timed retries.
            if (!pending || elapsed)
            {
                g_Joysticks.m_LastScan = now_ms;
            }

            DiscoverJoysticks(rescan, pending && elapsed);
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
