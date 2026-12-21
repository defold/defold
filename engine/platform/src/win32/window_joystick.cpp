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
        DWORD                 m_LastHardwareId;
        uint32_t              m_PendingXInput;
        Win32DirectControls   m_Controls;
        Win32JoystickPacket   m_Packet;
        char                  m_Name[MAX_PATH * 3 + 1];
        char                  m_Guid[33];
        uint8_t               m_Connected : 1;
        uint8_t               m_RetryIdentity : 1;
    };

    struct DirectInputAlias
    {
        GUID     m_Instance;
        DWORD    m_Product;
        uint32_t m_PendingInterfaces;
        uint32_t m_PendingUsers;
        bool     m_Confirmed;
    };

    static struct
    {
        Joystick             m_Devices[16];
        DirectInputAlias     m_Aliases[XUSER_MAX_COUNT];
        Win32JoystickDrivers m_Drivers;
        HWND                 m_Listener;
        HDEVNOTIFY           m_Notification;
        DWORD                m_LastXInputScan;
        uint8_t              m_Initialized : 1;
        uint8_t              m_Rescan : 1;
        uint8_t              m_RetryDirect : 1;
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

    static bool PrepareDirectInput(const DIDEVICEINSTANCEW& instance, Joystick& device)
    {
        if (FAILED(g_Joysticks.m_Drivers.m_Direct->CreateDevice(instance.guidInstance, &device.m_Direct, 0)))
        {
            return false;
        }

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
        device.m_LastHardwareId = instance.guidProduct.Data1;
        device.m_Direct->Acquire();
        // The device can disappear between enumeration and its first sample.
        return PollDirectInput(device);
    }

    static void OpenDirectInput(const DIDEVICEINSTANCEW& instance)
    {
        int slot = FreeIndex();
        if (slot < 0)
        {
            return;
        }

        Joystick& device = g_Joysticks.m_Devices[slot];
        if (PrepareDirectInput(instance, device))
        {
            Connect(slot);
        }
        else
        {
            ReleaseJoystick(device);
            g_Joysticks.m_RetryDirect = true;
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

    enum RawInputProduct
    {
        RAW_INPUT_UNKNOWN,
        RAW_INPUT_DIRECT,
        RAW_INPUT_XINPUT
    };

    struct RawInputDevice
    {
        DWORD           m_Product;
        RawInputProduct m_Type;
    };

    // Use one view of the hardware throughout a scan, even if a device arrives mid-enumeration.
    static void ReadRawInput(dmArray<RawInputDevice>& products)
    {
        const Win32JoystickDrivers& drivers = g_Joysticks.m_Drivers;
        UINT capacity = 0;
        if (drivers.m_GetRawInputDeviceList(0, &capacity, sizeof(RAWINPUTDEVICELIST)) != 0 || !capacity)
        {
            return;
        }

        // Windows updates capacity if another device arrives between calls.
        dmArray<RAWINPUTDEVICELIST> devices;
        UINT count;
        do
        {
            devices.SetCapacity(capacity);
            count = drivers.m_GetRawInputDeviceList(devices.Begin(), &capacity, sizeof(RAWINPUTDEVICELIST));
        } while (count == (UINT)-1 && GetLastError() == ERROR_INSUFFICIENT_BUFFER && capacity > devices.Capacity());

        if (count == (UINT)-1)
        {
            return;
        }

        devices.SetSize(count);
        products.SetCapacity(count);
        for (unsigned i = 0; i < count; ++i)
        {
            const RAWINPUTDEVICELIST& device = devices[i];
            RID_DEVICE_INFO info = { sizeof(info) };
            UINT size = sizeof(info);
            if (device.dwType != RIM_TYPEHID || drivers.m_GetRawInputDeviceInfo(device.hDevice, RIDI_DEVICEINFO, &info, &size) == (UINT)-1)
            {
                continue;
            }

            wchar_t path[1024] = {};
            size = DM_ARRAY_SIZE(path);
            if (drivers.m_GetRawInputDeviceInfo(device.hDevice, RIDI_DEVICENAME, path, &size) != (UINT)-1 && path[0])
            {
                RawInputDevice product;
                product.m_Product = MAKELONG(info.hid.dwVendorId, info.hid.dwProductId);
                product.m_Type = wcsstr(path, L"IG_") ? RAW_INPUT_XINPUT : RAW_INPUT_DIRECT;
                products.Push(product);
            }
        }
    }

    static bool IsPending(const DirectInputAlias& alias)
    {
        return alias.m_PendingInterfaces || alias.m_PendingUsers;
    }

    static RawInputProduct GetRawInputProduct(const dmArray<RawInputDevice>& products, DWORD product)
    {
        RawInputProduct result = RAW_INPUT_UNKNOWN;
        for (unsigned i = 0; i < products.Size(); ++i)
        {
            if (products[i].m_Product == product)
            {
                if (products[i].m_Type == RAW_INPUT_XINPUT)
                {
                    return RAW_INPUT_XINPUT;
                }

                result = RAW_INPUT_DIRECT;
            }
        }

        // A failed handover can outlast the Raw Input list. Keep matching the
        // whole pending group until it has a usable replacement or a new identity.
        if (result == RAW_INPUT_UNKNOWN)
        {
            for (DWORD i = 0; i < XUSER_MAX_COUNT; ++i)
            {
                const DirectInputAlias& alias = g_Joysticks.m_Aliases[i];
                if (IsPending(alias) && alias.m_Product == product)
                {
                    return RAW_INPUT_XINPUT;
                }
            }
        }

        return result;
    }

    struct XInputUser
    {
        const DIDEVICEINSTANCEW* m_Filtered;
        const char*              m_Name;
        XINPUT_STATE             m_State;
        uint32_t                 m_StateResult;
        uint32_t                 m_HardwareId;
        uint32_t                 m_FallbackProduct;
        uint32_t                 m_PendingInterfaces;
        uint32_t                 m_PendingUsers;
        int32_t                  m_Slot;
        int32_t                  m_DirectSlot;
        uint8_t                  m_SubType;
        uint8_t                  m_Deferred : 1;
        uint8_t                  m_IdentityUnsupported : 1;
        uint8_t                  m_ConfirmedAlias : 1;
    };

    static void QueryXInput(DWORD user, bool rescan, XInputUser& input)
    {
        input.m_Slot = -1;
        input.m_DirectSlot = -1;
        for (unsigned i = 0; i < DM_ARRAY_SIZE(g_Joysticks.m_Devices); ++i)
        {
            const Joystick& existing = g_Joysticks.m_Devices[i];
            if (existing.m_Connected && !existing.m_Direct && existing.m_User == user)
            {
                input.m_Slot = i;
                input.m_StateResult = existing.m_Packet.m_InputLost ? ERROR_NOT_READY : ERROR_SUCCESS;
                if (!rescan && !existing.m_RetryIdentity)
                {
                    input.m_Name = existing.m_Name;
                    input.m_HardwareId = existing.m_LastHardwareId;
                    return;
                }

                break;
            }
        }

        XINPUT_CAPABILITIES caps = {};
        if (g_Joysticks.m_Drivers.m_Capabilities(user, 0, &caps) != ERROR_SUCCESS)
        {
            if (input.m_Slot >= 0)
            {
                g_Joysticks.m_Devices[input.m_Slot].m_RetryIdentity = true;
            }

            return;
        }

        if (input.m_Slot < 0)
        {
            // Read each new user once before deciding whether any DirectInput slots can be retired.
            input.m_StateResult = g_Joysticks.m_Drivers.m_State(user, &input.m_State);
        }

        input.m_Name = XInputName(caps);
        input.m_SubType = caps.SubType;
        if (g_Joysticks.m_Drivers.m_Extended)
        {
            Win32XInputCapabilities ex = {};
            DWORD result = g_Joysticks.m_Drivers.m_Extended(1, user, 0, &ex);
            input.m_IdentityUnsupported = result == ERROR_NOT_SUPPORTED;
            if (result == ERROR_SUCCESS && ex.m_Vendor && ex.m_Product)
            {
                input.m_HardwareId = MAKELONG(ex.m_Vendor, ex.m_Product);
            }
        }
    }

    static BOOL CALLBACK CollectDirectInput(const DIDEVICEINSTANCEW* instance, void* data)
    {
        for (unsigned i = 0; i < DM_ARRAY_SIZE(g_Joysticks.m_Devices); ++i)
        {
            const Joystick& device = g_Joysticks.m_Devices[i];
            if (device.m_Direct && IsEqualGUID(device.m_Instance, instance->guidInstance))
            {
                return DIENUM_CONTINUE;
            }
        }

        // Even at capacity a new instance may be the second interface of a connected pad.
        dmArray<DIDEVICEINSTANCEW>& devices = *(dmArray<DIDEVICEINSTANCEW>*)data;
        if (devices.Full())
        {
            devices.OffsetCapacity(XUSER_MAX_COUNT);
        }

        devices.Push(*instance);
        return DIENUM_CONTINUE;
    }

    static const DirectInputAlias* FindFilteredAlias(const GUID& instance)
    {
        for (DWORD i = 0; i < XUSER_MAX_COUNT; ++i)
        {
            const DirectInputAlias& alias = g_Joysticks.m_Aliases[i];
            if (alias.m_Product && IsEqualGUID(alias.m_Instance, instance))
            {
                return &alias;
            }
        }

        return 0;
    }

    // A failed query must not make an existing user a candidate for a different model.
    static DWORD KnownProduct(const XInputUser& input)
    {
        if (!input.m_HardwareId && input.m_Slot >= 0)
        {
            return g_Joysticks.m_Devices[input.m_Slot].m_LastHardwareId;
        }

        return input.m_HardwareId;
    }

    // Prefer a product match, then an already connected user without an ID.
    static XInputUser* FindFilteredOwner(XInputUser* users, DWORD product, bool connected_only)
    {
        XInputUser* fallback = 0;
        for (DWORD i = 0; i < XUSER_MAX_COUNT; ++i)
        {
            XInputUser& input = users[i];
            if (input.m_Filtered || input.m_DirectSlot >= 0 || (input.m_Slot < 0 && (connected_only || !input.m_Name)))
            {
                continue;
            }

            DWORD id = KnownProduct(input);
            if (id && id != product)
            {
                continue;
            }

            if (id && input.m_Slot >= 0)
            {
                return &input;
            }

            if (!fallback || (!fallback->m_HardwareId && (id || input.m_Slot >= 0)))
            {
                fallback = &input;
            }
        }

        return fallback;
    }

    static bool CanMatch(const XInputUser& input, DWORD product)
    {
        DWORD id = KnownProduct(input);
        return input.m_Name && !input.m_Filtered && (!id || id == product);
    }

    static uint32_t CountActiveDirectInput(DWORD product)
    {
        uint32_t count = 0;
        for (unsigned i = 0; i < DM_ARRAY_SIZE(g_Joysticks.m_Devices); ++i)
        {
            const Joystick& device = g_Joysticks.m_Devices[i];
            if (device.m_Direct && device.m_LastHardwareId == product)
            {
                ++count;
            }
        }

        return count;
    }

    static uint32_t CountInterfaces(const dmArray<DIDEVICEINSTANCEW>& devices, DWORD product, bool paired_only)
    {
        uint32_t count = 0;
        for (unsigned i = 0; i < devices.Size(); ++i)
        {
            if (devices[i].guidProduct.Data1 == product && (!paired_only || FindFilteredAlias(devices[i].guidInstance)))
            {
                ++count;
            }
        }

        return count;
    }

    // Raw Input can see a second pad before its DirectInput interface is enumerated.
    static uint32_t CountRawInputPaths(const dmArray<RawInputDevice>& products, DWORD product, RawInputProduct type)
    {
        uint32_t count = 0;
        for (unsigned i = 0; i < products.Size(); ++i)
        {
            if (products[i].m_Product == product && products[i].m_Type == type)
            {
                ++count;
            }
        }

        return count;
    }

    static bool WaitingForXInputUser(DWORD product)
    {
        for (DWORD i = 0; i < XUSER_MAX_COUNT; ++i)
        {
            const DirectInputAlias& alias = g_Joysticks.m_Aliases[i];
            if (alias.m_Product == product && alias.m_Confirmed && alias.m_PendingUsers)
            {
                return true;
            }
        }

        return false;
    }

    // A temporarily shorter Raw Input list cannot confirm a guess made between identical users.
    static uint32_t ExpectedInterfaces(const XInputUser* users, const dmArray<RawInputDevice>& products, DWORD product)
    {
        uint32_t live = 0;
        uint32_t expected = CountRawInputPaths(products, product, RAW_INPUT_XINPUT);
        for (DWORD i = 0; i < XUSER_MAX_COUNT; ++i)
        {
            const DirectInputAlias& alias = g_Joysticks.m_Aliases[i];
            if (alias.m_Product == product)
            {
                expected = dmMath::Max(expected, alias.m_PendingInterfaces);
            }

            if (users[i].m_Slot >= 0 && KnownProduct(users[i]) == product)
            {
                ++live;
            }
        }

        return dmMath::Max(live, expected);
    }

    static void SaveFilteredAlias(const XInputUser* users, DWORD user, const dmArray<DIDEVICEINSTANCEW>& devices, const dmArray<RawInputDevice>& products)
    {
        const DIDEVICEINSTANCEW& device = *users[user].m_Filtered;
        DWORD product = device.guidProduct.Data1;
        DirectInputAlias& alias = g_Joysticks.m_Aliases[user];
        alias.m_Instance = device.guidInstance;
        alias.m_Product = product;
        uint32_t active = CountActiveDirectInput(product);
        uint32_t interfaces = CountInterfaces(devices, product, false) + active;
        uint32_t paired = 0;
        uint32_t live = 0;
        uint32_t assigned = 0;
        for (DWORD i = 0; i < XUSER_MAX_COUNT; ++i)
        {
            // Enumeration skipped open devices. Include those retired by PublishXInput during this scan.
            if (users[i].m_DirectSlot >= 0 && g_Joysticks.m_Aliases[i].m_Product == product)
            {
                ++interfaces;
                ++paired;
            }
            else if (users[i].m_Filtered && users[i].m_Filtered->guidProduct.Data1 == product && users[i].m_Slot >= 0 && !users[i].m_Deferred)
            {
                ++paired;
            }

            if (users[i].m_Slot >= 0)
            {
                ++live;
                if (users[i].m_DirectSlot >= 0 || users[i].m_Filtered || KnownProduct(users[i]))
                {
                    ++assigned;
                }
            }
        }

        uint32_t expected = dmMath::Max(users[user].m_PendingInterfaces, ExpectedInterfaces(users, products, product));
        alias.m_PendingInterfaces = interfaces < expected ? expected : 0;
        // A missing user cannot confirm a guess between unidentified pads. Count users
        // separately because a late interface can belong to a different model.
        uint32_t candidates = dmMath::Max(live, users[user].m_PendingUsers);
        alias.m_PendingUsers = !users[user].m_ConfirmedAlias && assigned < candidates ? candidates : 0;

        // The first XInput user and DirectInput interface can belong to opposite
        // controllers. A shorter Raw Input list cannot settle that ambiguity.
        if (users[user].m_ConfirmedAlias && paired == 1 && !active)
        {
            uint32_t paths = CountRawInputPaths(products, product, RAW_INPUT_XINPUT);
            uint32_t pending = dmMath::Max(users[user].m_PendingUsers, paths);
            if (pending > 1 && !CountRawInputPaths(products, product, RAW_INPUT_DIRECT))
            {
                alias.m_PendingUsers = pending;
                // A missing path may still identify a DirectInput-only pad.
                g_Joysticks.m_RetryDirect |= interfaces > 1 && paths < interfaces;
            }
        }

        // The XInput timer already checks for new users. Retry DirectInput only
        // for missing interfaces or unresolved matches.
        alias.m_Confirmed = users[user].m_ConfirmedAlias || !IsPending(alias);
        g_Joysticks.m_RetryDirect |= alias.m_PendingInterfaces || (!alias.m_Confirmed && alias.m_PendingUsers);
    }

    static void MatchFilteredDevices(XInputUser* users, const dmArray<DIDEVICEINSTANCEW>& devices, const dmArray<RawInputDevice>& products)
    {
        // Reserve live aliases before considering a new interface of the same model.
        for (unsigned pass = 0; pass < 2; ++pass)
        {
            for (unsigned i = 0; i < devices.Size(); ++i)
            {
                const DIDEVICEINSTANCEW& device = devices[i];
                DWORD product = device.guidProduct.Data1;
                const DirectInputAlias* previous = FindFilteredAlias(device.guidInstance);
                bool paired = previous != 0;
                if (paired != (pass == 0) || (!paired && GetRawInputProduct(products, product) != RAW_INPUT_XINPUT))
                {
                    continue;
                }

                // A new sample could belong to the working pad, even if an old
                // alias survived its owner. Let MatchActiveDevices decide.
                bool active = CountActiveDirectInput(product) != 0;
                // A new user's product ID alone cannot displace a live, confirmed pairing.
                bool connected_only = active;
                if (previous && previous->m_Confirmed && previous->m_Product == product)
                {
                    const XInputUser& current = users[previous - g_Joysticks.m_Aliases];
                    // The previous owner may already hold another interface of this model.
                    DWORD id = KnownProduct(current);
                    connected_only |= current.m_Slot >= 0 && (!id || id == product);
                }

                XInputUser* owner = FindFilteredOwner(users, product, connected_only);
                if (!owner)
                {
                    continue;
                }

                const DirectInputAlias& alias = g_Joysticks.m_Aliases[owner - users];
                if (active && (!paired || alias.m_Product != product))
                {
                    continue;
                }

                owner->m_Filtered = &device;
                if (previous && previous->m_Product == product)
                {
                    // Enumeration can reorder the interfaces of identical controllers.
                    // Keep the confirmed group and follow provisional matches across users.
                    owner->m_PendingUsers = previous->m_PendingUsers;
                    owner->m_ConfirmedAlias = owner->m_Slot >= 0 && alias.m_Product == product && alias.m_Confirmed && previous->m_Confirmed;
                    // A missing Raw Input list cannot cancel a retry for an additional interface.
                    if (owner->m_ConfirmedAlias && previous->m_PendingInterfaces && !CountRawInputPaths(products, product, RAW_INPUT_XINPUT))
                    {
                        owner->m_PendingInterfaces = previous->m_PendingInterfaces;
                    }
                }
            }
        }

        for (DWORD i = 0; i < XUSER_MAX_COUNT; ++i)
        {
            XInputUser& input = users[i];
            if (!input.m_Filtered)
            {
                continue;
            }

            DWORD product = input.m_Filtered->guidProduct.Data1;
            uint32_t ready = 0;
            for (DWORD j = 0; j < XUSER_MAX_COUNT; ++j)
            {
                const XInputUser& user = users[j];
                if (input.m_Slot < 0 && user.m_Slot < 0 && CanMatch(user, product))
                {
                    // Another user could own this interface. Resolve the active slots first.
                    input.m_Filtered = 0;
                    break;
                }

                if (user.m_Filtered && user.m_Filtered->guidProduct.Data1 == product &&
                    (user.m_Slot >= 0 || user.m_StateResult == ERROR_SUCCESS))
                {
                    ++ready;
                }
            }

            // An XInput slot can predate the first successful enumeration.
            // Only confirmed pairs can exclude new interfaces from their group.
            uint32_t count = CountInterfaces(devices, product, input.m_ConfirmedAlias);
            if (!input.m_ConfirmedAlias)
            {
                uint32_t expected = ExpectedInterfaces(users, products, product);
                if (input.m_Slot >= 0 && count < expected && CountActiveDirectInput(product) == 0)
                {
                    // A provisional interface can move to another user while the group is incomplete.
                    input.m_PendingInterfaces = expected;
                    continue;
                }

                count = dmMath::Max(count, expected);
            }

            input.m_Deferred = input.m_Filtered && count > 1 && ready < count;
            if (input.m_Deferred && input.m_Slot >= 0)
            {
                input.m_FallbackProduct = product;
            }
        }
    }

    struct UnpairedPaths
    {
        uint32_t m_Matching;
        uint32_t m_Total;
    };

    // A Raw Input path can appear before its DirectInput interface. Reserve one path
    // per filtered interface, and one for each ready user of another known model.
    static UnpairedPaths CountUnpairedPaths(const XInputUser* users, const dmArray<RawInputDevice>& products, DWORD product)
    {
        UnpairedPaths paths = {};
        uint32_t paired = 0;
        for (unsigned i = 0; i < products.Size(); ++i)
        {
            if (products[i].m_Type != RAW_INPUT_XINPUT)
            {
                continue;
            }

            DWORD user = 0;
            for (; user < XUSER_MAX_COUNT; ++user)
            {
                const XInputUser& input = users[user];
                DWORD reserved = input.m_Filtered ? input.m_Filtered->guidProduct.Data1 : 0;
                if (!input.m_Filtered && products[i].m_Product != product && input.m_Name && input.m_StateResult == ERROR_SUCCESS)
                {
                    reserved = KnownProduct(input);
                }

                if (reserved && reserved == products[i].m_Product && !(paired & (1u << user)))
                {
                    paired |= 1u << user;
                    break;
                }
            }

            if (user == XUSER_MAX_COUNT)
            {
                ++paths.m_Total;
                if (products[i].m_Product == product)
                {
                    ++paths.m_Matching;
                }
            }
        }

        return paths;
    }

    // A group of indistinguishable controllers must switch together. Until then
    // keep the DirectInput slots working and do not publish their XInput duplicates.
    static void MatchActiveDevices(XInputUser* users, const dmArray<DIDEVICEINSTANCEW>& devices, const dmArray<RawInputDevice>& products)
    {
        // Without hardware IDs, even an unreadable new interface could belong
        // to an existing user instead of the slot we are about to replace.
        bool missing_path = false;
        for (unsigned i = 0; i < devices.Size(); ++i)
        {
            missing_path |= !FindFilteredAlias(devices[i].guidInstance) && GetRawInputProduct(products, devices[i].guidProduct.Data1) == RAW_INPUT_UNKNOWN;
        }

        uint32_t candidates = 0;
        uint32_t deferred = 0;
        DWORD ambiguous[XUSER_MAX_COUNT] = {};
        for (unsigned i = 0; i < DM_ARRAY_SIZE(g_Joysticks.m_Devices); ++i)
        {
            Joystick& device = g_Joysticks.m_Devices[i];
            if (!device.m_Direct)
            {
                continue;
            }

            uint32_t previous = device.m_PendingXInput;
            device.m_PendingXInput = 0;
            DWORD product = device.m_LastHardwareId;
            RawInputProduct type = GetRawInputProduct(products, product);
            if (type == RAW_INPUT_DIRECT)
            {
                continue;
            }

            bool ready = type == RAW_INPUT_XINPUT;
            uint32_t group = 0;
            uint32_t group_size = 0;
            uint32_t known = 0;
            uint32_t identified = 0;
            XInputUser* owner = 0;
            bool unsupported = true;
            XInputUser* unidentified = 0;
            uint32_t interfaces = CountActiveDirectInput(product) + CountInterfaces(devices, product, false);
            for (DWORD j = 0; j < XUSER_MAX_COUNT; ++j)
            {
                XInputUser& input = users[j];
                if (input.m_Filtered && input.m_Filtered->guidProduct.Data1 == product)
                {
                    --interfaces;
                }

                if (CanMatch(input, product))
                {
                    unsupported &= input.m_IdentityUnsupported;
                    group |= 1u << j;
                    ++group_size;
                    if (KnownProduct(input))
                    {
                        ++known;
                        identified |= 1u << j;
                    }

                    ready &= input.m_StateResult == ERROR_SUCCESS;
                    if (!owner && input.m_DirectSlot < 0 && (input.m_HardwareId || (!g_Joysticks.m_Drivers.m_Extended && !missing_path)))
                    {
                        owner = &input;
                    }
                    else if (!input.m_HardwareId && input.m_DirectSlot < 0)
                    {
                        unidentified = &input;
                    }
                }
            }

            // A product ID identifies a model, so every matching path needs a user.
            // Users without IDs can fill the gap only if they cover all remaining paths.
            const UnpairedPaths paths = CountUnpairedPaths(users, products, product);
            if (interfaces > 1 && type == RAW_INPUT_XINPUT)
            {
                // Only retire an unidentified user if this group accounts
                // for every remaining path.
                bool complete = !missing_path && paths.m_Matching == paths.m_Total && paths.m_Matching >= interfaces;
                uint32_t matches = complete ? group : identified;
                for (DWORD j = 0; j < XUSER_MAX_COUNT; ++j)
                {
                    if (matches & (1u << j))
                    {
                        ambiguous[j] = product;
                    }
                }
            }

            ready &= paths.m_Matching >= interfaces && (known >= paths.m_Matching || group_size >= paths.m_Total);
            // Once known users have taken their slots, an unidentified user can
            // complete the group only if all remaining paths belong to this model.
            bool all_paths_matched = !missing_path && group_size == paths.m_Matching && group_size == paths.m_Total;
            if (!owner && known && all_paths_matched)
            {
                owner = unidentified;
            }

            // Some drivers export the optional query but never support it. Require the same
            // complete group on two consecutive scans before switching without hardware IDs.
            if (ready && unsupported && all_paths_matched && group_size == interfaces)
            {
                device.m_PendingXInput = group;
                if (previous == group)
                {
                    owner = unidentified;
                }
            }

            candidates |= group;
            if (owner && ready)
            {
                owner->m_DirectSlot = i;
            }
            else
            {
                deferred |= group;
            }
        }

        // A new user waiting for its optional ID could own any unresolved slot.
        if (deferred && g_Joysticks.m_Drivers.m_Extended)
        {
            for (DWORD i = 0; i < XUSER_MAX_COUNT; ++i)
            {
                if (users[i].m_Name && users[i].m_Slot < 0 && !users[i].m_HardwareId)
                {
                    deferred = candidates;
                    break;
                }
            }
        }

        for (DWORD i = 0; i < XUSER_MAX_COUNT; ++i)
        {
            if (deferred & (1u << i))
            {
                XInputUser& input = users[i];
                input.m_DirectSlot = -1;
                // Retire an existing user only when DirectInput can supply the group.
                input.m_Deferred = input.m_Slot < 0 || ambiguous[i] != 0;
                if (input.m_Slot >= 0)
                {
                    input.m_FallbackProduct = ambiguous[i];
                }
            }
        }
    }

    static void PublishXInput(DWORD user, XInputUser& input)
    {
        int slot = input.m_Slot;
        if (input.m_Deferred || !input.m_Name || (slot < 0 && input.m_StateResult == ERROR_DEVICE_NOT_CONNECTED))
        {
            return;
        }

        if (input.m_DirectSlot >= 0)
        {
            const Joystick& direct = g_Joysticks.m_Devices[input.m_DirectSlot];
            DirectInputAlias& alias = g_Joysticks.m_Aliases[user];
            alias = DirectInputAlias();
            alias.m_Instance = direct.m_Instance;
            alias.m_Product = direct.m_LastHardwareId;
            alias.m_Confirmed = true;
            Disconnect(input.m_DirectSlot, true);
            if (slot < 0)
            {
                slot = input.m_DirectSlot;
            }
        }

        if (slot < 0)
        {
            slot = FreeIndex();
            if (slot < 0)
            {
                return;
            }
        }

        Joystick& device = g_Joysticks.m_Devices[slot];
        device.m_RetryIdentity = g_Joysticks.m_Drivers.m_Extended && !input.m_HardwareId;
        if (!device.m_Connected)
        {
            SetXInputSample(device, input.m_StateResult, input.m_State);
        }
        else
        {
            // Learning the ID late must not change the GUID used to choose the mapping.
            bool replaced = input.m_HardwareId && device.m_LastHardwareId && input.m_HardwareId != device.m_LastHardwareId;
            if (!replaced && strcmp(device.m_Name, input.m_Name) == 0)
            {
                if (input.m_HardwareId)
                {
                    device.m_LastHardwareId = input.m_HardwareId;
                }

                return;
            }

            device.m_Connected = false;
            Win32NotifyGamepad(slot, WINDOW_GAMEPAD_EVENT_DISCONNECTED);
        }

        device.m_User = user;
        device.m_LastHardwareId = input.m_HardwareId;
        dmStrlCpy(device.m_Name, input.m_Name, sizeof(device.m_Name));
        if (input.m_HardwareId)
        {
            HardwareGuid(device.m_Guid, LOWORD(input.m_HardwareId), HIWORD(input.m_HardwareId));
        }
        else
        {
            dmSnPrintf(device.m_Guid, sizeof(device.m_Guid), "78696e707574%02x000000000000000000", input.m_SubType);
        }

        Connect(slot);
        input.m_Slot = slot;
    }

    static bool HasFallback(const XInputUser* users, DWORD count, DWORD product)
    {
        for (DWORD i = 0; i < count; ++i)
        {
            if (users[i].m_FallbackProduct == product)
            {
                return true;
            }
        }

        return false;
    }

    // Keep the live XInput samples until every replacement has a slot and a readable packet.
    static bool SwitchToDirectInput(XInputUser* users, const dmArray<DIDEVICEINSTANCEW>& devices, DWORD product)
    {
        uint32_t slots = 0;
        for (unsigned i = 0; i < DM_ARRAY_SIZE(g_Joysticks.m_Devices); ++i)
        {
            const Joystick& device = g_Joysticks.m_Devices[i];
            if (device.m_Direct && device.m_LastHardwareId == product && device.m_Packet.m_InputLost)
            {
                return false;
            }

            if (!device.m_Connected || (!device.m_Direct && users[device.m_User].m_FallbackProduct == product))
            {
                ++slots;
            }
        }

        dmArray<Joystick> pending;
        pending.SetCapacity(dmMath::Min(slots, devices.Size()));
        for (unsigned i = 0; i < devices.Size(); ++i)
        {
            const DIDEVICEINSTANCEW& instance = devices[i];
            if (instance.guidProduct.Data1 != product || FindFilteredAlias(instance.guidInstance))
            {
                continue;
            }

            if (!pending.Full())
            {
                pending.Push(Joystick());
                Joystick& device = pending[pending.Size() - 1];
                if (PrepareDirectInput(instance, device) && !device.m_Packet.m_InputLost)
                {
                    continue;
                }
            }

            for (unsigned j = 0; j < pending.Size(); ++j)
            {
                ReleaseJoystick(pending[j]);
            }

            return false;
        }

        for (DWORD i = 0; i < XUSER_MAX_COUNT; ++i)
        {
            if (users[i].m_FallbackProduct == product)
            {
                Disconnect(users[i].m_Slot, true);
                users[i].m_Slot = -1;
            }
        }

        // The slots counted above are now free. Connect binds the packet to its final name and GUID.
        for (unsigned i = 0; i < pending.Size(); ++i)
        {
            int slot = FreeIndex();
            g_Joysticks.m_Devices[slot] = pending[i];
            Connect(slot);
        }

        return true;
    }

    // Gather both APIs before assigning slots. DirectInput enumeration order and
    // XInput user numbers are independent, even for pads of the same model.
    static void DiscoverJoysticks(bool rescan, bool active_direct)
    {
        XInputUser users[XUSER_MAX_COUNT] = {};
        bool scan_direct = rescan || g_Joysticks.m_RetryDirect;
        bool check_interfaces = false;

        if (g_Joysticks.m_Drivers.m_State)
        {
            for (DWORD i = 0; i < XUSER_MAX_COUNT; ++i)
            {
                XInputUser& input = users[i];
                QueryXInput(i, rescan, input);
                DWORD product = g_Joysticks.m_Aliases[i].m_Product;
                if (product && (input.m_Slot < 0 || (input.m_HardwareId && input.m_HardwareId != product)))
                {
                    // A removed or replaced user may have released a DirectInput instance.
                    scan_direct = true;
                    product = 0;
                }

                // Once paired, timer polls only need to read the XInput state.
                if (!product && input.m_Name && input.m_StateResult != ERROR_DEVICE_NOT_CONNECTED && (active_direct || input.m_Slot < 0))
                {
                    check_interfaces = true;
                }
            }
        }

        dmArray<DIDEVICEINSTANCEW> devices;
        dmArray<RawInputDevice> products;
        IDirectInput8W* direct = g_Joysticks.m_Drivers.m_Direct;
        bool scan = direct && (scan_direct || check_interfaces);
        bool enumerated = scan && SUCCEEDED(direct->EnumDevices(DI8DEVCLASS_GAMECTRL, CollectDirectInput, &devices, DIEDFL_ATTACHEDONLY));
        // A failed enumeration need not be followed by another device notification.
        g_Joysticks.m_RetryDirect = scan && !enumerated;
        if (enumerated && g_Joysticks.m_Drivers.m_State && (devices.Size() || active_direct))
        {
            ReadRawInput(products);
            MatchFilteredDevices(users, devices, products);
        }

        if (active_direct && g_Joysticks.m_Drivers.m_State)
        {
            // With no complete enumeration, all interfaces remain unconfirmed.
            MatchActiveDevices(users, devices, products);
        }

        if (enumerated)
        {
            for (DWORD i = 0; i < XUSER_MAX_COUNT; ++i)
            {
                DirectInputAlias& alias = g_Joysticks.m_Aliases[i];
                // An empty enumeration cannot settle a pending match. A provisional
                // interface may still belong to another live user of this model.
                if (IsPending(alias) && !users[i].m_Deferred && CountInterfaces(devices, alias.m_Product, false) == 0)
                {
                    bool same_user = users[i].m_Slot >= 0 && (!users[i].m_HardwareId || users[i].m_HardwareId == alias.m_Product);
                    if (same_user || (!alias.m_Confirmed && FindFilteredOwner(users, alias.m_Product, true)))
                    {
                        g_Joysticks.m_RetryDirect = true;
                        continue;
                    }
                }

                alias = DirectInputAlias();
            }
        }

        for (DWORD i = 0; i < XUSER_MAX_COUNT; ++i)
        {
            PublishXInput(i, users[i]);
        }

        if (!enumerated)
        {
            return;
        }

        for (DWORD i = 0; i < XUSER_MAX_COUNT; ++i)
        {
            if (users[i].m_Filtered && users[i].m_Slot >= 0 && !users[i].m_Deferred)
            {
                SaveFilteredAlias(users, i, devices, products);
            }
        }

        for (DWORD i = 0; i < XUSER_MAX_COUNT; ++i)
        {
            DWORD product = users[i].m_FallbackProduct;
            if (product && !HasFallback(users, i, product) && !SwitchToDirectInput(users, devices, product))
            {
                // Keep the group recognizable even if the next Raw Input query fails.
                g_Joysticks.m_RetryDirect = true;
                for (DWORD j = i; j < XUSER_MAX_COUNT; ++j)
                {
                    if (users[j].m_FallbackProduct == product)
                    {
                        // We kept the XInput slot, but its controller may have changed since the last poll.
                        users[j].m_Deferred = false;
                        PublishXInput(j, users[j]);
                        DirectInputAlias& alias = g_Joysticks.m_Aliases[j];
                        alias.m_Product = product;
                        alias.m_PendingInterfaces = CountInterfaces(devices, product, false) + CountActiveDirectInput(product);
                    }
                }
            }
        }

        for (unsigned i = 0; i < devices.Size(); ++i)
        {
            const DIDEVICEINSTANCEW& device = devices[i];
            DWORD product = device.guidProduct.Data1;
            if (FindFilteredAlias(device.guidInstance) || (product && HasFallback(users, XUSER_MAX_COUNT, product)))
            {
                continue;
            }

            if (WaitingForXInputUser(product))
            {
                continue;
            }

            if (GetRawInputProduct(products, product) == RAW_INPUT_XINPUT)
            {
                // A handover can resolve ambiguous ownership after the first pass.
                XInputUser* owner = FindFilteredOwner(users, product, true);
                if (owner)
                {
                    owner->m_Filtered = &device;
                    SaveFilteredAlias(users, (DWORD)(owner - users), devices, products);
                }
                else if (CountActiveDirectInput(product) || CountInterfaces(devices, product, false) > 1 || CountRawInputPaths(products, product, RAW_INPUT_XINPUT) > 1)
                {
                    // Keep the new pad usable until the group can switch together.
                    OpenDirectInput(device);
                }
            }
            else if (scan_direct)
            {
                OpenDirectInput(device);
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

        bool active_direct = false;
        for (unsigned i = 0; i < DM_ARRAY_SIZE(g_Joysticks.m_Devices); ++i)
        {
            if (g_Joysticks.m_Devices[i].m_Connected)
            {
                PollDevice(i);
                active_direct |= g_Joysticks.m_Devices[i].m_Direct != 0;
            }
        }

        // A device notification can arrive before XInput has a sample or a hardware ID.
        const bool rescan = g_Joysticks.m_Rescan;
        const DWORD retry_ms = 3000;
        bool retry = g_Joysticks.m_Drivers.m_State || g_Joysticks.m_RetryDirect;
        if (rescan || (retry && now_ms - g_Joysticks.m_LastXInputScan >= retry_ms))
        {
            Win32JoystickDispatch dispatch;
            g_Joysticks.m_Rescan = false;
            g_Joysticks.m_LastXInputScan = now_ms;
            DiscoverJoysticks(rescan, active_direct);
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
