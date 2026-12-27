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
#include "platform_context.h"
#include "../joystick_filter.h"

#include <dlib/array.h>
#include <dlib/dstrings.h>
#include <dlib/math.h>
#include <dlib/static_assert.h>

namespace dmPlatform
{
    // Spend retries on timer ticks only. A device may be absent from an otherwise successful scan.
    const uint8_t ENUMERATION_RETRIES = 2;
    const uint8_t OPEN_RETRIES = 3;

    DM_STATIC_ASSERT(DM_ARRAY_SIZE(g_Win32.m_Joysticks.m_Devices) <= sizeof(uint16_t) * 8, gamepad_slots_must_fit_pending_event_masks);

    static int32_t FreeIndex()
    {
        const Win32JoystickContext& joysticks = g_Win32.m_Joysticks;
        for (unsigned i = 0; i < DM_ARRAY_SIZE(joysticks.m_Devices); ++i)
        {
            if (!joysticks.m_Devices[i].m_Connected)
            {
                return i;
            }
        }

        return -1;
    }

    static void ReleaseJoystick(Win32Joystick& device)
    {
        if (device.m_Direct)
        {
            device.m_Direct->Unacquire();
            device.m_Direct->Release();
        }

        device = Win32Joystick();
    }

    static void Disconnect(int32_t slot, bool notify)
    {
        ReleaseJoystick(g_Win32.m_Joysticks.m_Devices[slot]);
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

    static void SetXInputSample(Win32Joystick& device, DWORD result, const XINPUT_STATE& state)
    {
        // Preserve raw trigger rest values. Input ignores the synthetic stick values while the sample is lost.
        device.m_Packet.m_InputLost = result != ERROR_SUCCESS;
        DecodeWin32XInput(device.m_Packet.m_InputLost ? XINPUT_GAMEPAD() : state.Gamepad, &device.m_Packet);
    }

    static bool PollDirectInput(Win32Joystick& device)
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
        // The status query itself can fail. Only DI_NOTATTACHED confirms removal.
        else if (g_Win32.m_Joysticks.m_Drivers.m_Direct->GetDeviceStatus(device.m_Instance) == DI_NOTATTACHED)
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

    // A connected user can own a matching HID path before its extended ID is available.
    static bool IsPossibleXInputAlias(const Win32Joystick& device, DWORD product)
    {
        return device.m_Connected && !device.m_Direct &&
               (!product || !device.m_Packet.m_XInputHardwareId || device.m_Packet.m_XInputHardwareId == product);
    }

    static void PollDevice(int32_t slot)
    {
        Win32JoystickContext& joysticks = g_Win32.m_Joysticks;
        Win32Joystick& device = joysticks.m_Devices[slot];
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
            DWORD result = joysticks.m_Drivers.m_State(device.m_User, &state);
            if (result == ERROR_DEVICE_NOT_CONNECTED)
            {
                // An unplugged pad can stay in DirectInput after its XInput
                // user leaves. Keep its interface reserved until the list shrinks.
                for (unsigned i = 0; i < joysticks.m_PathlessModelCount; ++i)
                {
                    Win32PathlessModel& model = joysticks.m_PathlessModels[i];
                    if (model.m_RetiringAliases < model.m_KnownAliases && IsPossibleXInputAlias(device, model.m_Product))
                    {
                        ++model.m_RetiringAliases;
                    }
                }

                if (joysticks.m_DeferredPathless || joysticks.m_PathlessModelCount)
                {
                    Win32JoysticksChanged(false);
                }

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
        Win32Joystick& device = g_Win32.m_Joysticks.m_Devices[slot];
        device.m_Packet.m_Name = device.m_Name;
        device.m_Packet.m_Guid = device.m_Guid;
        device.m_Connected = true;
        Win32NotifyGamepad(slot, WINDOW_GAMEPAD_EVENT_CONNECTED);
    }

    static BOOL CALLBACK CollectControl(const DIDEVICEOBJECTINSTANCEW* object, void* data)
    {
        Win32Joystick& device = *(Win32Joystick*)data;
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
        if (!g_Win32.m_Joysticks.m_Drivers.m_State)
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
            return JOYSTICK_INTERFACE_XUSB;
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

    static bool HasVendorProductId(const GUID& guid)
    {
        return memcmp(guid.Data4 + 2, "PIDVID", 6) == 0;
    }

    static bool PrepareDirectInput(const DIDEVICEINSTANCEW& instance, Win32Joystick& device)
    {
        if (FAILED(device.m_Direct->SetDataFormat(&c_dfDIJoystick2)) ||
            FAILED(device.m_Direct->SetCooperativeLevel(g_Win32.m_Joysticks.m_Listener, DISCL_BACKGROUND | DISCL_NONEXCLUSIVE)) ||
            FAILED(device.m_Direct->EnumObjects(CollectControl, &device, DIDFT_AXIS | DIDFT_BUTTON | DIDFT_POV)) ||
            !WideCharToMultiByte(CP_UTF8, 0, instance.tszInstanceName, -1, device.m_Name, sizeof(device.m_Name), 0, 0))
        {
            return false;
        }

        // Keep the device layout available even if the first poll loses input.
        device.m_Packet.m_PhysicalButtonCount = device.m_Controls.m_ButtonCount;
        device.m_Packet.m_AxisMask = device.m_Controls.m_AxisMask;
        if (HasVendorProductId(instance.guidProduct))
        {
            device.m_HidProduct = instance.guidProduct.Data1;
            HardwareGuid(device.m_Guid, LOWORD(device.m_HidProduct), HIWORD(device.m_HidProduct));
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
        uint8_t               m_WaitForType : 1;
        uint8_t               m_RetryLimit;
    };

    enum XInputAlias
    {
        XINPUT_ALIAS_NONE,
        XINPUT_ALIAS_TENTATIVE,
        XINPUT_ALIAS_MATCHED,
    };

    enum RawInputProbe
    {
        RAW_INPUT_UNCHECKED,
        RAW_INPUT_AVAILABLE,
        RAW_INPUT_FAILED,
    };

    // User masks belong to one discovery pass. An unidentified user can
    // account for an interface, but must not be assigned to several models.
    struct ModelPlayers
    {
        uint32_t m_DirectCount;
        uint8_t  m_Identified;
        uint8_t  m_Paired;
        uint8_t  m_Established;
        uint8_t  m_Tentative;
        uint8_t  m_Ready;
        uint8_t  m_Unidentified;
    };

    struct DirectInputModel
    {
        DWORD                   m_Product;
        uint32_t                m_Total;
        uint32_t                m_XInput;
        uint32_t                m_Xusb;
        uint16_t                m_Provisional;
        uint16_t                m_Enumerated;
        uint32_t                m_PathlessCount;
        ModelPlayers            m_Players;
        uint16_t                m_Resolved;
        uint8_t                 m_ResolvedXusb;
        Win32RawInputInterfaces m_Raw;
        Win32PathlessModel      m_Observed;
        uint8_t                 m_RawProbe : 2;
        uint8_t                 m_Incomplete : 1;
        uint8_t                 m_PathPending : 1;
        uint8_t                 m_ConfirmAlias : 1;
    };

    struct DirectInputScan
    {
        dmArray<DirectInputModel>   m_Models;
        dmArray<PendingDirectInput> m_Pending;
        dmArray<Win32Joystick>      m_Prepared;
        DWORD                       m_Products[XUSER_MAX_COUNT];
        uint32_t                    m_DeferredSeen;
        uint8_t                     m_Unassigned;
        uint8_t                     m_NewUsers;
        uint8_t                     m_FreeSlots;
        uint8_t                     m_Overflow : 1;
        uint8_t                     m_DeviceChange : 1;
        uint8_t                     m_RetryDue : 1;
        uint8_t                     m_Complete : 1;
    };

    static const Win32PathlessModel* FindPathlessModel(DWORD product)
    {
        const Win32JoystickContext& joysticks = g_Win32.m_Joysticks;
        for (unsigned i = 0; i < joysticks.m_PathlessModelCount; ++i)
        {
            if (joysticks.m_PathlessModels[i].m_Product == product)
            {
                return &joysticks.m_PathlessModels[i];
            }
        }

        return 0;
    }

    static DirectInputModel* FindDirectInputModel(DirectInputScan& scan, DWORD product)
    {
        for (unsigned i = 0; i < scan.m_Models.Size(); ++i)
        {
            if (scan.m_Models[i].m_Product == product)
            {
                return &scan.m_Models[i];
            }
        }

        return 0;
    }

    static DirectInputModel& GetDirectInputModel(DirectInputScan& scan, DWORD product)
    {
        DirectInputModel* existing = FindDirectInputModel(scan, product);
        if (existing)
        {
            return *existing;
        }

        DirectInputModel model = {};
        model.m_Product = product;
        const Win32PathlessModel* observed = FindPathlessModel(product);
        if (observed)
        {
            model.m_Observed = *observed;
        }

        if (scan.m_Models.Full())
        {
            scan.m_Models.OffsetCapacity(4);
        }

        scan.m_Models.Push(model);
        return scan.m_Models.Back();
    }

    static uint8_t ConnectDirectInput(const DIDEVICEINSTANCEW& instance, IDirectInputDevice8W* direct, int32_t slot)
    {
        Win32Joystick& device = g_Win32.m_Joysticks.m_Devices[slot];
        device.m_Direct = direct;
        if (!PrepareDirectInput(instance, device))
        {
            ReleaseJoystick(device);
            return OPEN_RETRIES;
        }

        Connect(slot);
        return 0;
    }

    static bool RecordDeferredInstance(DirectInputScan& scan, const GUID& instance)
    {
        const Win32JoystickContext& joysticks = g_Win32.m_Joysticks;
        for (unsigned i = 0; i < joysticks.m_DeferredInstanceCount; ++i)
        {
            const Win32DeferredInstance& deferred = joysticks.m_DeferredInstances[i];
            if (IsEqualGUID(deferred.m_Guid, instance))
            {
                DM_STATIC_ASSERT(DM_ARRAY_SIZE(joysticks.m_DeferredInstances) <= 32, deferred_mask_capacity);
                scan.m_DeferredSeen |= 1U << i;
                return deferred.m_WaitForType;
            }
        }

        return false;
    }

    static void SetDirectInputRetry(DirectInputScan& scan, const GUID& instance, uint8_t limit, bool restart)
    {
        Win32JoystickContext& joysticks = g_Win32.m_Joysticks;
        for (unsigned i = 0; i < joysticks.m_RetryCount; ++i)
        {
            Win32DirectInputRetry& retry = joysticks.m_DirectRetries[i];
            if (IsEqualGUID(retry.m_Instance, instance))
            {
                if (limit)
                {
                    // A device can return with the same instance GUID on its last scheduled retry.
                    if (restart)
                    {
                        retry.m_Attempts = 0;
                    }

                    retry.m_Limit = limit;
                }
                else
                {
                    retry = joysticks.m_DirectRetries[--joysticks.m_RetryCount];
                }

                return;
            }
        }

        if (limit)
        {
            if (joysticks.m_RetryCount == DM_ARRAY_SIZE(joysticks.m_DirectRetries))
            {
                scan.m_Overflow = true;
                return;
            }

            Win32DirectInputRetry& retry = joysticks.m_DirectRetries[joysticks.m_RetryCount++];
            retry.m_Instance = instance;
            retry.m_Attempts = 0;
            retry.m_Limit = limit;
        }
    }

    // Wait until all handles are classified before connecting players.
    static void CollectDirectInput(DirectInputScan& scan, DirectInputModel& model, const DIDEVICEINSTANCEW& instance, bool was_waiting)
    {
        IDirectInputDevice8W* direct;
        if (FAILED(g_Win32.m_Joysticks.m_Drivers.m_Direct->CreateDevice(instance.guidInstance, &direct, 0)))
        {
            model.m_Incomplete = true;
            SetDirectInputRetry(scan, instance.guidInstance, OPEN_RETRIES, scan.m_DeviceChange);
            return;
        }

        Win32JoystickInterface type = GetJoystickInterface(direct, instance.dwDevType);
        if (type == JOYSTICK_INTERFACE_XINPUT || type == JOYSTICK_INTERFACE_XUSB)
        {
            direct->Release();
            ++model.m_XInput;
            model.m_Xusb += type == JOYSTICK_INTERFACE_XUSB;
            SetDirectInputRetry(scan, instance.guidInstance, 0, false);
            return;
        }

        if (type == JOYSTICK_INTERFACE_DIRECTINPUT ||
            (type == JOYSTICK_INTERFACE_PATHLESS && !HasVendorProductId(instance.guidProduct)))
        {
            // Reserve capacity only after setup succeeds. The next instance
            // can still use the last slot if this device fails to open.
            Win32Joystick device = {};
            device.m_Direct = direct;
            if (!PrepareDirectInput(instance, device))
            {
                ReleaseJoystick(device);
                model.m_Incomplete = true;
                SetDirectInputRetry(scan, instance.guidInstance, OPEN_RETRIES, scan.m_DeviceChange);
                return;
            }

            if (scan.m_Prepared.Full())
            {
                scan.m_Prepared.OffsetCapacity(4);
            }

            scan.m_Prepared.Push(device);
            ++model.m_Players.m_DirectCount;
            --scan.m_FreeSlots;
            SetDirectInputRetry(scan, instance.guidInstance, 0, false);
            return;
        }

        if (scan.m_Pending.Full())
        {
            scan.m_Pending.OffsetCapacity(4);
        }

        // Keep the handle until all interfaces and users have been counted. A
        // connection callback can otherwise change the list during enumeration.
        PendingDirectInput pending;
        pending.m_Direct = direct;
        pending.m_Instance = instance;
        pending.m_WaitForType = type == JOYSTICK_INTERFACE_STARTING || type == JOYSTICK_INTERFACE_UNKNOWN;
        if (pending.m_WaitForType)
        {
            // A starting path or a failed HID filter lookup can hide an XInput alias.
            model.m_Incomplete = true;
            pending.m_RetryLimit = type == JOYSTICK_INTERFACE_STARTING ? OPEN_RETRIES : ENUMERATION_RETRIES;
        }
        else
        {
            ++model.m_PathlessCount;
            const bool resumed = !scan.m_DeviceChange && !scan.m_RetryDue && was_waiting;
            pending.m_RetryLimit = resumed ? 0 : ENUMERATION_RETRIES;
        }

        scan.m_Pending.Push(pending);
    }

    static BOOL CALLBACK OpenDirectInput(const DIDEVICEINSTANCEW* instance, void* data)
    {
        const DWORD product = instance->guidProduct.Data1;
        if (HasVendorProductId(instance->guidProduct) && ShouldIgnoreJoystick(LOWORD(product), HIWORD(product)))
        {
            return DIENUM_CONTINUE;
        }

        Win32JoystickContext& joysticks = g_Win32.m_Joysticks;
        DirectInputScan& scan = *(DirectInputScan*)data;
        DirectInputModel& model = GetDirectInputModel(scan, product);
        ++model.m_Total;
        const bool was_waiting = RecordDeferredInstance(scan, instance->guidInstance);
        for (unsigned i = 0; i < DM_ARRAY_SIZE(joysticks.m_Devices); ++i)
        {
            const Win32Joystick& device = joysticks.m_Devices[i];
            if (device.m_Direct && IsEqualGUID(device.m_Instance, instance->guidInstance))
            {
                model.m_Enumerated |= 1U << i;
                return DIENUM_CONTINUE;
            }
        }

        if (!scan.m_FreeSlots)
        {
            // Keep counting other models. A confirmed alias can free a slot for this pad.
            model.m_Incomplete = true;
            // Reserve a scan for the next free slot even during a burst of device changes.
            if (!joysticks.m_EnumerationRetries)
            {
                joysticks.m_EnumerationRetries = 1;
            }

            return DIENUM_CONTINUE;
        }

        CollectDirectInput(scan, model, *instance, was_waiting);
        return DIENUM_CONTINUE;
    }

    // Allow one more lookup if the last scheduled check was inconclusive.
    // A persistently unavailable driver must not keep discovery running forever.
    static void RetryInterfaceLookup(Win32Joystick& device)
    {
        if (!device.m_InterfaceRetries && !device.m_RetriedLookup)
        {
            device.m_InterfaceRetries = 1;
            device.m_RetriedLookup = true;
        }
    }

    static bool InterfacesChanged(const DirectInputModel& model)
    {
        // Identifying one path can account for the last direct interface without
        // changing either count. A failed path lookup is not a classification.
        return !model.m_Observed.m_HasRaw ||
               (!model.m_PathPending && (model.m_Observed.m_PathPending || model.m_Provisional != model.m_Observed.m_Provisional)) ||
               model.m_Raw.m_XInput != model.m_Observed.m_Raw.m_XInput ||
               model.m_Raw.m_DirectInput != model.m_Observed.m_Raw.m_DirectInput;
    }

    // Resolve every slot of a model against one Raw Input list per scan.
    // Retry an unavailable list on the next poll.
    static bool ProbeRawInterfaces(DirectInputModel& model)
    {
        if (model.m_RawProbe == RAW_INPUT_UNCHECKED)
        {
            model.m_RawProbe = Win32GetRawInputInterfaces(model.m_Product, &model.m_Raw) ? RAW_INPUT_AVAILABLE : RAW_INPUT_FAILED;
        }

        return model.m_RawProbe == RAW_INPUT_AVAILABLE;
    }

    static unsigned CountBits(uint32_t bits)
    {
        unsigned count = 0;
        for (; bits; bits &= bits - 1)
        {
            ++count;
        }

        return count;
    }

    static void CheckRawInterfaces(const DirectInputScan& scan, DirectInputModel& model)
    {
        Win32JoystickContext& joysticks = g_Win32.m_Joysticks;
        Win32RawInputInterfaces& raw = model.m_Raw;
        const bool available = ProbeRawInterfaces(model);

        const ModelPlayers& players = model.m_Players;
        const unsigned connected = CountBits(players.m_Established | players.m_Tentative);
        const unsigned users = connected + CountBits(players.m_Ready);
        const bool unknown_user = players.m_Unidentified != 0;
        // Some legacy HID drivers do not expose a Raw Input collection at all.
        const bool legacy = !users && !unknown_user && !raw.m_XInput && !raw.m_DirectInput;
        // A live path still accounts for its own Raw Input record when
        // EnumDevices omits it. Only listed aliases count against that list.
        const uint32_t identified = model.m_XInput + CountBits(model.m_Resolved);
        const uint32_t enumerated = model.m_XInput + CountBits(model.m_Resolved & model.m_Enumerated);
        const bool accounted = users <= identified && raw.m_XInput <= identified &&
                               raw.m_DirectInput + enumerated >= model.m_Total;
        model.m_Observed.m_CanOpen = available && (legacy || accounted);

        // A known HID alias already accounts for one Raw Input record. Only XUSB
        // interfaces can lack that record, and a matching user must account for each gap.
        const uint32_t aliases = identified + model.m_PathlessCount;
        const uint32_t xusb = model.m_Xusb + model.m_ResolvedXusb;
        const bool all_aliases = (raw.m_XInput >= aliases || (raw.m_XInput + xusb >= aliases && connected >= aliases)) &&
                                 model.m_Total >= raw.m_DirectInput + aliases;
        // The two lists can temporarily omit different devices. A missing known
        // alias cannot be reassigned to the remaining DirectInput player.
        const bool changed = available && InterfacesChanged(model);
        const bool lost_direct = raw.m_DirectInput < model.m_Observed.m_Raw.m_DirectInput;
        const bool partial = !available || model.m_Incomplete || ((model.m_Provisional | model.m_Resolved) & ~model.m_Enumerated) ||
                             model.m_Total < raw.m_XInput + raw.m_DirectInput ||
                             (all_aliases && raw.m_XInput <= model.m_Observed.m_KnownHidAliases);
        // Failed queries and successful empty lists both have zero counts.
        model.m_Observed.m_HasRaw = available;
        model.m_Observed.m_Provisional = model.m_Provisional;
        model.m_Observed.m_PathPending = model.m_PathPending;
        if (available)
        {
            // Cache even an inconclusive list. Extra collections can persist indefinitely.
            model.m_Observed.m_Raw = raw;
        }

        // HID aliases require a Raw Input record. XUSB counts as a separate
        // player but may have no record. Keep both counts across short scans.
        const uint32_t hid = model.m_XInput - model.m_Xusb;
        if (!partial && !unknown_user && users <= identified)
        {
            if (model.m_XInput < model.m_Observed.m_KnownAliases)
            {
                const uint32_t removed = model.m_Observed.m_KnownAliases - model.m_XInput;
                model.m_Observed.m_RetiringAliases -= dmMath::Min(removed, model.m_Observed.m_RetiringAliases);
            }

            model.m_Observed.m_KnownHidAliases = hid;
            model.m_Observed.m_KnownAliases = model.m_XInput;
        }
        else
        {
            model.m_Observed.m_KnownHidAliases = dmMath::Max(model.m_Observed.m_KnownHidAliases, hid);
            model.m_Observed.m_KnownAliases = dmMath::Max(model.m_Observed.m_KnownAliases, model.m_XInput);
        }

        for (unsigned i = 0; i < DM_ARRAY_SIZE(joysticks.m_Devices); ++i)
        {
            if (!(model.m_Provisional & (1U << i)))
            {
                continue;
            }

            Win32Joystick& device = joysticks.m_Devices[i];
            if (!scan.m_Complete || (partial && changed))
            {
                // A late change has its own recovery budget, even after a startup failure.
                device.m_InterfaceRetries = ENUMERATION_RETRIES;
                device.m_RetriedLookup = false;
            }
            else if (partial)
            {
                RetryInterfaceLookup(device);
            }
            else if (all_aliases && lost_direct)
            {
                // Wait for a device notification or the next discovery tick. A new
                // user can then reuse the slot if the filter change is confirmed.
                model.m_ConfirmAlias = true;
                device.m_InterfaceRetries = 1;
            }
        }

        if (scan.m_Complete && !partial && all_aliases && !lost_direct)
        {
            model.m_Resolved |= model.m_Provisional;
        }
    }

    static void UpdateDeferredInstances(DirectInputScan& scan)
    {
        Win32JoystickContext& joysticks = g_Win32.m_Joysticks;
        if (scan.m_Complete)
        {
            // A successful list may omit a deferred instance even when a same-model
            // alias replaces it. Budget retries for that list independently of open
            // attempts. Forgetting the old snapshot below bounds retries on unplug.
            for (unsigned i = 0; i < joysticks.m_DeferredInstanceCount; ++i)
            {
                if (!(scan.m_DeferredSeen & (1U << i)))
                {
                    SetDirectInputRetry(scan, joysticks.m_DeferredInstances[i].m_Guid, ENUMERATION_RETRIES, true);
                }
            }

            joysticks.m_DeferredPathless = false;
            joysticks.m_DeferredInstanceCount = 0;
            joysticks.m_PathlessModelCount = 0;
        }
    }

    static void ConnectPreparedDevices(DirectInputScan& scan)
    {
        Win32JoystickContext& joysticks = g_Win32.m_Joysticks;
        for (unsigned i = 0; i < scan.m_Prepared.Size(); ++i)
        {
            Win32Joystick& device = scan.m_Prepared[i];
            const int32_t slot = FreeIndex();
            if (slot < 0 || joysticks.m_Rescan)
            {
                ReleaseJoystick(device);
                joysticks.m_EnumerationRetries = ENUMERATION_RETRIES;
                continue;
            }

            // Connect binds the name and GUID to their final storage.
            joysticks.m_Devices[slot] = device;
            Connect(slot);
        }
    }

    static void OpenPendingDevices(DirectInputScan& scan)
    {
        Win32JoystickContext& joysticks = g_Win32.m_Joysticks;
        for (unsigned i = 0; i < scan.m_Pending.Size(); ++i)
        {
            const PendingDirectInput& pending = scan.m_Pending[i];
            DirectInputModel& model = GetDirectInputModel(scan, pending.m_Instance.guidProduct.Data1);

            int32_t slot = FreeIndex();
            const bool unresolved = pending.m_WaitForType || !model.m_Observed.m_CanOpen;
            if (unresolved || slot < 0 || joysticks.m_Rescan)
            {
                joysticks.m_DeferredPathless |= !pending.m_WaitForType;
                // Even a lone HID path can become readable without any change to the Raw Input list.
                // Probe unresolved instances after startup retries, leaving slot availability to the normal scan.
                if (scan.m_Complete && unresolved && joysticks.m_DeferredInstanceCount < DM_ARRAY_SIZE(joysticks.m_DeferredInstances))
                {
                    Win32DeferredInstance& deferred = joysticks.m_DeferredInstances[joysticks.m_DeferredInstanceCount++];
                    deferred.m_Guid = pending.m_Instance.guidInstance;
                    deferred.m_WaitForType = pending.m_WaitForType;
                }

                SetDirectInputRetry(scan, pending.m_Instance.guidInstance, pending.m_RetryLimit, scan.m_DeviceChange);
                pending.m_Direct->Release();
                continue;
            }

            uint8_t limit = ConnectDirectInput(pending.m_Instance, pending.m_Direct, slot);
            if (!limit && !scan.m_DeviceChange && !scan.m_RetryDue)
            {
                // A timer probe unblocked this pad after startup. Do not restart the
                // enumeration budget. New XInput users recheck all active HID paths.
                joysticks.m_Devices[slot].m_InterfaceRetries = 0;
            }

            SetDirectInputRetry(scan, pending.m_Instance.guidInstance, limit, scan.m_DeviceChange);
        }
    }

    static bool DirectInputPending()
    {
        const Win32JoystickContext& joysticks = g_Win32.m_Joysticks;
        return joysticks.m_EnumerationRetries || joysticks.m_RetryCount;
    }

    static void ScanDirectInput(DirectInputScan& scan)
    {
        Win32JoystickContext& joysticks = g_Win32.m_Joysticks;
        // XInput gets first choice of vacant slots. Deferred users may
        // already be served by a DirectInput slot of the same model.
        for (unsigned i = 0; i < DM_ARRAY_SIZE(joysticks.m_Devices); ++i)
        {
            scan.m_FreeSlots += !joysticks.m_Devices[i].m_Connected;
        }

        for (unsigned i = 0; i < XUSER_MAX_COUNT && scan.m_FreeSlots; ++i)
        {
            if ((scan.m_NewUsers & (1U << i)) && !FindPathlessModel(scan.m_Products[i]))
            {
                --scan.m_FreeSlots;
            }
        }

        if (scan.m_RetryDue)
        {
            if (joysticks.m_EnumerationRetries)
            {
                --joysticks.m_EnumerationRetries;
            }

            for (unsigned i = 0; i < joysticks.m_RetryCount; ++i)
            {
                Win32DirectInputRetry& retry = joysticks.m_DirectRetries[i];
                // Allow an extra open attempt only while the device is still enumerated.
                retry.m_Limit = 0;
                ++retry.m_Attempts;
            }
        }

        scan.m_Complete = true;
        if (FAILED(joysticks.m_Drivers.m_Direct->EnumDevices(DI8DEVCLASS_GAMECTRL, OpenDirectInput, &scan, DIEDFL_ATTACHEDONLY)))
        {
            scan.m_Complete = false;
            // Recovering one instance cannot prove that the entire list is available.
            joysticks.m_EnumerationRetries = ENUMERATION_RETRIES;
        }

        UpdateDeferredInstances(scan);
    }

    static void FinishDirectInput(DirectInputScan& scan)
    {
        Win32JoystickContext& joysticks = g_Win32.m_Joysticks;
        OpenPendingDevices(scan);

        // Keep expired, still-present entries until the last retry so two failures cannot restart one another.
        bool pending = false;
        for (unsigned i = joysticks.m_RetryCount; i > 0; --i)
        {
            Win32DirectInputRetry& retry = joysticks.m_DirectRetries[i - 1];
            if (retry.m_Attempts < (retry.m_Limit ? retry.m_Limit : ENUMERATION_RETRIES))
            {
                pending = true;
            }
            else if (!retry.m_Limit)
            {
                retry = joysticks.m_DirectRetries[--joysticks.m_RetryCount];
            }
        }

        if (scan.m_Overflow && joysticks.m_RetryCount < DM_ARRAY_SIZE(joysticks.m_DirectRetries))
        {
            joysticks.m_EnumerationRetries = ENUMERATION_RETRIES;
        }

        if (!pending)
        {
            joysticks.m_RetryCount = 0;
        }
    }

    void Win32JoysticksChanged(bool arrival)
    {
        Win32JoystickContext& joysticks = g_Win32.m_Joysticks;
        joysticks.m_Rescan = true;
        joysticks.m_Arrival |= arrival;
    }

    static void InitJoysticks()
    {
        Win32JoystickContext& joysticks = g_Win32.m_Joysticks;
        joysticks.m_Initialized = true;

        HINSTANCE instance = GetModuleHandleW(0);
        joysticks.m_Listener = CreateWindowExW(0, WIN32_WINDOW_CLASS, L"", WS_POPUP, 0, 0, 1, 1, 0, 0, instance, 0);
        if (joysticks.m_Listener)
        {
            DEV_BROADCAST_DEVICEINTERFACE_W filter = {};
            filter.dbcc_size = sizeof(filter);
            filter.dbcc_devicetype = DBT_DEVTYP_DEVICEINTERFACE;
            static const GUID hid_interface = { 0x4d1e55b2, 0xf16f, 0x11cf, { 0x88, 0xcb, 0x00, 0x11, 0x11, 0x00, 0x00, 0x30 } };
            filter.dbcc_classguid = hid_interface;
            joysticks.m_Notification = RegisterDeviceNotificationW(joysticks.m_Listener, &filter, DEVICE_NOTIFY_WINDOW_HANDLE);
        }

        Win32OpenJoystickDrivers(instance, &joysticks.m_Drivers);
        Win32JoysticksChanged(false);
    }

    static int32_t FindXInputSlot(DWORD user)
    {
        const Win32JoystickContext& joysticks = g_Win32.m_Joysticks;
        for (unsigned i = 0; i < DM_ARRAY_SIZE(joysticks.m_Devices); ++i)
        {
            const Win32Joystick& device = joysticks.m_Devices[i];
            if (device.m_Connected && !device.m_Direct && device.m_User == user)
            {
                return i;
            }
        }

        return -1;
    }

    static uint32_t ActiveXInputUsers(DWORD product)
    {
        const Win32JoystickContext& joysticks = g_Win32.m_Joysticks;
        uint32_t count = 0;
        for (unsigned i = 0; i < DM_ARRAY_SIZE(joysticks.m_Devices); ++i)
        {
            count += IsPossibleXInputAlias(joysticks.m_Devices[i], product);
        }

        return count;
    }

    // Raw Input counts can stay constant when DirectInput starts returning individual HID paths.
    // Probe only the deferred instances. Let the normal scan assign slots and filter aliases.
    static bool DeferredPathResolved(const Win32JoystickContext& joysticks)
    {
        for (unsigned i = 0; i < joysticks.m_DeferredInstanceCount; ++i)
        {
            const Win32DeferredInstance& deferred = joysticks.m_DeferredInstances[i];
            IDirectInputDevice8W* direct;
            if (FAILED(joysticks.m_Drivers.m_Direct->CreateDevice(deferred.m_Guid, &direct, 0)))
            {
                continue;
            }

            Win32JoystickInterface type = GetJoystickInterface(direct, DIDEVTYPE_HID);
            direct->Release();
            // A driver may report an unsupported path after a transient failure.
            // Run the Raw Input checks once when that becomes known.
            if ((deferred.m_WaitForType && type == JOYSTICK_INTERFACE_PATHLESS) ||
                type == JOYSTICK_INTERFACE_DIRECTINPUT || type == JOYSTICK_INTERFACE_XINPUT || type == JOYSTICK_INTERFACE_XUSB)
            {
                return true;
            }
        }

        return false;
    }

    // A Bluetooth filter may load after the first successful path query. Only a
    // confirmed alias can retire an active slot. Retry failed lookups on the timer.
    static bool RecheckHidInterfaces(DirectInputScan& scan)
    {
        Win32JoystickContext& joysticks = g_Win32.m_Joysticks;
        const bool new_user = scan.m_Unassigned != 0;
        bool scan_pathless = false;
        for (unsigned i = 0; i < DM_ARRAY_SIZE(joysticks.m_Devices); ++i)
        {
            Win32Joystick& device = joysticks.m_Devices[i];
            // Check every path for a new user. A deferred user can return on every
            // tick, so only a device notification should restart the scan budget.
            const bool retry = scan.m_DeviceChange || device.m_InterfaceRetries;
            if (!device.m_IsHid || (!retry && !new_user && !ActiveXInputUsers(device.m_HidProduct)))
            {
                continue;
            }

            Win32JoystickInterface type = GetJoystickInterface(device.m_Direct, DIDEVTYPE_HID);
            if (type == JOYSTICK_INTERFACE_PATHLESS && device.m_HidProduct)
            {
                DirectInputModel& model = GetDirectInputModel(scan, device.m_HidProduct);
                model.m_Provisional |= 1U << i;
                ++model.m_PathlessCount;
                scan_pathless |= retry || !model.m_Observed.m_Product;
            }

            if (scan.m_DeviceChange)
            {
                device.m_InterfaceRetries = ENUMERATION_RETRIES;
                device.m_RetriedLookup = false;
            }
            else if (device.m_InterfaceRetries)
            {
                --device.m_InterfaceRetries;
            }

            if (type == JOYSTICK_INTERFACE_XINPUT || type == JOYSTICK_INTERFACE_XUSB)
            {
                DirectInputModel& model = GetDirectInputModel(scan, device.m_HidProduct);
                model.m_Resolved |= 1U << i;
                model.m_ResolvedXusb += type == JOYSTICK_INTERFACE_XUSB;
                scan_pathless |= joysticks.m_DeferredPathless;
            }
            else if (type == JOYSTICK_INTERFACE_UNKNOWN || type == JOYSTICK_INTERFACE_STARTING)
            {
                // This device could account for a Raw Input alias of the same model.
                if (device.m_HidProduct)
                {
                    DirectInputModel& model = GetDirectInputModel(scan, device.m_HidProduct);
                    model.m_Incomplete = true;
                    model.m_PathPending = true;
                }

                RetryInterfaceLookup(device);
            }
        }

        // Probe every deferred model before deciding whether to enumerate. When
        // several recover together, the same scan can reuse all their results.
        if (!scan.m_DeviceChange && !scan_pathless)
        {
            for (unsigned i = 0; i < joysticks.m_PathlessModelCount; ++i)
            {
                const Win32PathlessModel& observed = joysticks.m_PathlessModels[i];
                // Even without an XInput user, a failed or partial list can still be hiding a pad.
                if (new_user || !observed.m_CanOpen || ActiveXInputUsers(observed.m_Product))
                {
                    DirectInputModel& model = GetDirectInputModel(scan, observed.m_Product);
                    scan_pathless |= ProbeRawInterfaces(model) && InterfacesChanged(model);
                }
            }

            if (!scan_pathless && !DirectInputPending())
            {
                scan_pathless = DeferredPathResolved(joysticks);
            }
        }

        // A new user can expose an XUSB interface without changing Raw Input.
        // Resolve all available slots before handing them out in user order.
        for (unsigned i = 0; !scan_pathless && i < XUSER_MAX_COUNT; ++i)
        {
            if (scan.m_NewUsers & (1U << i))
            {
                const DWORD product = scan.m_Products[i];
                const bool possible = product ? FindPathlessModel(product) != 0 : joysticks.m_PathlessModelCount != 0;
                scan_pathless = possible && FreeIndex() >= 0;
            }
        }

        return scan_pathless;
    }

    struct JoystickHandoff
    {
        uint16_t m_Release;
        uint8_t  m_Defer;
        uint8_t  m_Recheck;
        uint8_t  m_Matched;
        DWORD    m_MatchedProducts[XUSER_MAX_COUNT];
        int8_t   m_UserForSlot[DM_ARRAY_SIZE(g_Win32.m_Joysticks.m_Devices)];
    };

    static void MatchUsers(JoystickHandoff& plan, uint8_t users, DWORD product)
    {
        plan.m_Matched |= users;
        for (unsigned i = 0; i < XUSER_MAX_COUNT; ++i)
        {
            if (users & (1U << i))
            {
                plan.m_MatchedProducts[i] = product;
            }
        }
    }

    // Give an exact match the first claim on an interface previously
    // assigned to a user whose hardware ID was unavailable.
    static void PreferIdentifiedUsers(const DirectInputScan& scan, JoystickHandoff& plan)
    {
        for (unsigned i = 0; i < XUSER_MAX_COUNT; ++i)
        {
            const DWORD product = plan.m_MatchedProducts[i];
            if (!product || scan.m_Products[i])
            {
                continue;
            }

            for (unsigned user = 0; user < XUSER_MAX_COUNT; ++user)
            {
                if (scan.m_Products[user] == product && !(plan.m_Matched & (1U << user)))
                {
                    plan.m_Matched &= ~(1U << i);
                    plan.m_MatchedProducts[i] = 0;
                    MatchUsers(plan, 1U << user, product);
                    break;
                }
            }
        }
    }

    static void CollectPlayers(DirectInputScan& scan, JoystickHandoff& plan)
    {
        const Win32JoystickContext& joysticks = g_Win32.m_Joysticks;
        uint8_t active = 0;
        uint8_t tentative = 0;
        for (unsigned i = 0; i < DM_ARRAY_SIZE(joysticks.m_Devices); ++i)
        {
            const Win32Joystick& device = joysticks.m_Devices[i];
            if (device.m_Direct)
            {
                DirectInputModel* model = FindDirectInputModel(scan, device.m_HidProduct);
                if (model)
                {
                    ++model->m_Players.m_DirectCount;
                }
            }
            else if (device.m_Connected)
            {
                const uint8_t bit = 1U << device.m_User;
                scan.m_Products[device.m_User] = device.m_Packet.m_XInputHardwareId;
                active |= bit;
                if (device.m_XInputAlias == XINPUT_ALIAS_TENTATIVE)
                {
                    tentative |= bit;
                }
                else if (device.m_XInputAlias == XINPUT_ALIAS_MATCHED)
                {
                    MatchUsers(plan, bit, device.m_HidProduct);
                }
            }
        }

        PreferIdentifiedUsers(scan, plan);
        uint8_t unclaimed = (active | scan.m_Unassigned) & ~plan.m_Matched;
        uint8_t unknown = 0;
        for (unsigned user = 0; user < XUSER_MAX_COUNT; ++user)
        {
            const DWORD product = scan.m_Products[user];
            const uint8_t bit = 1U << user;
            if (!product)
            {
                unknown |= bit & unclaimed;
                continue;
            }

            DirectInputModel* model = FindDirectInputModel(scan, product);
            if (model)
            {
                model->m_Players.m_Identified |= bit;
                if (model->m_Resolved || model->m_Provisional || model->m_XInput)
                {
                    unclaimed &= ~bit;
                }
            }
        }

        // Without PIDVID, a DirectInput GUID can only use an otherwise
        // unclaimed user. Other models require an exact or unknown ID.
        for (unsigned i = 0; i < scan.m_Models.Size(); ++i)
        {
            DirectInputModel& model = scan.m_Models[i];
            ModelPlayers& players = model.m_Players;
            if (!model.m_Product)
            {
                players.m_Identified = unclaimed & ~unknown;
            }

            players.m_Unidentified = unknown;
            players.m_Ready = players.m_Identified & scan.m_Unassigned;
            players.m_Tentative = players.m_Identified & tentative;
            players.m_Established = players.m_Identified & active & ~tentative;
            players.m_Paired = players.m_Identified & plan.m_Matched;
        }
    }

    static unsigned KnownAliasCount(const DirectInputModel& model)
    {
        // The interface of an established player may be absent from a
        // short list, or the pathless inventory may already be gone.
        const unsigned known = model.m_Observed.m_KnownAliases - model.m_Observed.m_RetiringAliases;
        return dmMath::Max(known, CountBits(model.m_Players.m_Paired));
    }

    // Take at most count users in XInput index order.
    static uint8_t FirstUsers(uint8_t users, unsigned count)
    {
        const uint8_t all = users;
        while (users && count)
        {
            users &= users - 1;
            --count;
        }

        return all & ~users;
    }

    static unsigned MissingUsers(const DirectInputModel& model)
    {
        if (!model.m_Resolved)
        {
            return 0;
        }

        const unsigned needed = CountBits(model.m_Resolved) + KnownAliasCount(model);
        const unsigned users = CountBits(model.m_Players.m_Identified);
        return needed > users ? needed - users : 0;
    }

    // One readable HID path cannot identify which of two users owns it.
    // Keep serving all the original slots while their assignment is ambiguous.
    static bool CanTransfer(const DirectInputModel& model, uint16_t slots, unsigned users)
    {
        const ModelPlayers& players = model.m_Players;
        const Win32PathlessModel& observed = model.m_Observed;
        const Win32RawInputInterfaces& raw = observed.m_Raw;
        const unsigned available = KnownAliasCount(model);
        const unsigned count = CountBits(slots);
        if (users < count + available)
        {
            return false;
        }

        const unsigned listed = raw.m_DirectInput + raw.m_XInput;
        if (count > 1 && players.m_Tentative)
        {
            // An early user may already be a duplicate. Withdraw that slot
            // first so all users can be assigned together on the next poll.
            return false;
        }

        if (!(model.m_Provisional & ~slots))
        {
            return true;
        }

        const unsigned connected = CountBits(players.m_Established | players.m_Tentative);
        // An XUSB device can be identified directly without a Raw Input record.
        const unsigned accounted = listed + model.m_ResolvedXusb;
        const bool short_list = raw.m_DirectInput && accounted < players.m_DirectCount && connected <= available;
        return accounted && !short_list && raw.m_XInput <= count + observed.m_KnownAliases && users == count + available;
    }

    static void TransferSlots(DirectInputModel& model, uint16_t slots, uint8_t ready, JoystickHandoff& plan)
    {
        const unsigned count = CountBits(slots);
        Win32PathlessModel& observed = model.m_Observed;
        plan.m_Release |= slots;
        observed.m_Provisional &= ~slots;
        observed.m_KnownAliases = dmMath::Max(observed.m_KnownAliases, model.m_XInput + count);
        const unsigned hid = model.m_XInput - model.m_Xusb + count - model.m_ResolvedXusb;
        observed.m_KnownHidAliases = dmMath::Max(observed.m_KnownHidAliases, hid);

        // Each released handle accounts for exactly one user. An earlier
        // arrival may already have its own slot, even without a hardware ID.
        if (CountBits(ready) != count)
        {
            const ModelPlayers& players = model.m_Players;
            const uint8_t known = FirstUsers(players.m_Identified & ~players.m_Paired, count);
            const uint8_t unknown = FirstUsers(players.m_Unidentified & ~plan.m_Matched, count - CountBits(known));
            MatchUsers(plan, known | unknown, model.m_Product);
            return;
        }

        // All replacements are new users. Give them the original slots in
        // index order before any other player has a chance to take one.
        MatchUsers(plan, ready, model.m_Product);
        unsigned user = 0;
        for (unsigned slot = 0; slot < DM_ARRAY_SIZE(plan.m_UserForSlot); ++slot)
        {
            if (slots & (1U << slot))
            {
                while (!(ready & (1U << user)))
                {
                    ++user;
                }

                plan.m_UserForSlot[slot] = user++;
            }
        }
    }

    static void PlanHandoff(const DirectInputScan& scan, DirectInputModel& model, unsigned unmatched, JoystickHandoff& plan)
    {
        const ModelPlayers& players = model.m_Players;
        const Win32PathlessModel& observed = model.m_Observed;
        const Win32RawInputInterfaces& raw = observed.m_Raw;
        const uint16_t slots = model.m_Resolved;
        const unsigned users = CountBits(players.m_Identified);
        const unsigned available = KnownAliasCount(model);

        if (model.m_ConfirmAlias)
        {
            plan.m_Defer |= players.m_Ready;
            return;
        }

        if (slots)
        {
            // Drivers without hardware IDs can still cover all confirmed
            // aliases. Count the shortfall across models before using them.
            const unsigned missing = MissingUsers(model);
            const uint8_t unknown = players.m_Unidentified & scan.m_Unassigned;
            const bool covered = missing && CountBits(players.m_Unidentified) >= unmatched;
            if (CanTransfer(model, slots, users + (covered ? missing : 0)))
            {
                // With several possible owners, leave anonymous users in
                // XInput order. A single user can only replace one slot.
                const uint8_t ready = (players.m_Ready & ~plan.m_Matched) | (covered && missing == unmatched ? unknown : 0);
                TransferSlots(model, slots, ready, plan);
                return;
            }

            if (missing)
            {
                plan.m_Defer |= unknown;
            }

            // Users already paired on earlier scans are not candidates for
            // these slots. Keep only the remaining group on DirectInput.
            const uint8_t unpaired = players.m_Identified & ~players.m_Paired;
            if (available == CountBits(players.m_Paired) && CountBits(unpaired) <= CountBits(slots))
            {
                plan.m_Defer |= (players.m_Ready | players.m_Tentative) & unpaired;
                return;
            }
        }

        const unsigned direct = players.m_DirectCount;
        if (direct < 2)
        {
            return;
        }

        const unsigned listed = raw.m_DirectInput + raw.m_XInput;
        const uint8_t waiting = players.m_Ready & ~scan.m_NewUsers;
        uint8_t candidates = players.m_Tentative | (players.m_Ready & scan.m_NewUsers);
        if (!observed.m_HasRaw || !raw.m_XInput || listed < direct)
        {
            // Allow possible additional players through until the inventory
            // is complete. A deferred alias stays on its DirectInput slot.
            plan.m_Recheck |= candidates;
            plan.m_Defer |= waiting;
            return;
        }

        unsigned claimed = CountBits(players.m_Established | players.m_Unidentified);
        if (model.m_PathPending)
        {
            plan.m_Recheck |= players.m_Tentative;
            claimed += CountBits(players.m_Tentative);
            candidates &= ~players.m_Tentative;
        }

        // New arrivals have first claim on identified interfaces. Hold
        // only enough of the rest to cover the missing ordinary records.
        const unsigned accounted = raw.m_DirectInput + CountBits(waiting);
        if (raw.m_DirectInput && listed <= direct + observed.m_KnownAliases && direct > accounted)
        {
            const unsigned spare = available > claimed ? available - claimed : 0;
            const uint8_t remaining = candidates & ~FirstUsers(candidates, spare);
            const uint8_t defer = FirstUsers(remaining, direct - accounted);
            plan.m_Defer |= defer;
            candidates &= ~defer;
        }

        // A waiting player can switch once all ordinary records are present
        // or an identified interface is still available after the new arrivals.
        if (direct > raw.m_DirectInput)
        {
            claimed += CountBits(candidates);
            const unsigned spare = available > claimed && raw.m_XInput <= observed.m_KnownAliases ? available - claimed : 0;
            plan.m_Defer |= waiting & ~FirstUsers(waiting, spare);
        }
    }

    static void PlanHandoffs(DirectInputScan& scan, bool enumerated, JoystickHandoff& plan)
    {
        Win32JoystickContext& joysticks = g_Win32.m_Joysticks;
        memset(plan.m_UserForSlot, -1, sizeof(plan.m_UserForSlot));
        CollectPlayers(scan, plan);
        unsigned unmatched = 0;
        for (unsigned i = 0; i < scan.m_Models.Size(); ++i)
        {
            DirectInputModel& model = scan.m_Models[i];
            if (enumerated && (model.m_PathlessCount || model.m_RawProbe == RAW_INPUT_AVAILABLE))
            {
                CheckRawInterfaces(scan, model);
            }

            unmatched += MissingUsers(model);
        }

        for (unsigned i = 0; i < scan.m_Models.Size(); ++i)
        {
            DirectInputModel& model = scan.m_Models[i];
            if (model.m_Provisional || model.m_Resolved)
            {
                PlanHandoff(scan, model, unmatched, plan);
            }

            if (scan.m_Complete && (model.m_PathlessCount || (model.m_Incomplete && model.m_Observed.m_Product)) &&
                joysticks.m_PathlessModelCount < DM_ARRAY_SIZE(joysticks.m_PathlessModels))
            {
                model.m_Observed.m_Product = model.m_Product;
                joysticks.m_PathlessModels[joysticks.m_PathlessModelCount++] = model.m_Observed;
            }
        }
    }

    struct XInputSample
    {
        XINPUT_CAPABILITIES m_Caps;
        XINPUT_STATE        m_State;
        DWORD               m_Result;
        DWORD               m_Product;
        DWORD               m_User;
        int32_t             m_Slot;
    };

    static bool ReadXInput(DWORD user, DirectInputScan& scan, XInputSample& sample)
    {
        Win32JoystickContext& joysticks = g_Win32.m_Joysticks;
        const int32_t slot = FindXInputSlot(user);
        if (slot >= 0 && !scan.m_DeviceChange && !joysticks.m_Devices[slot].m_RetryIdentity)
        {
            return false;
        }

        const Win32JoystickDrivers& drivers = joysticks.m_Drivers;
        DWORD& deferred = joysticks.m_DeferredXInputProducts[user];
        const DWORD capabilities = drivers.m_Capabilities(user, 0, &sample.m_Caps);
        if (capabilities != ERROR_SUCCESS)
        {
            if (capabilities == ERROR_DEVICE_NOT_CONNECTED)
            {
                deferred = 0;
            }

            if (slot >= 0)
            {
                joysticks.m_Devices[slot].m_RetryIdentity = true;
            }

            return false;
        }

        // PollDevice already sampled connected users this frame.
        if (slot < 0)
        {
            sample.m_Result = drivers.m_State(user, &sample.m_State);
            if (sample.m_Result == ERROR_DEVICE_NOT_CONNECTED)
            {
                deferred = 0;
                return false;
            }
        }

        sample.m_User = user;
        sample.m_Slot = slot;
        if (drivers.m_Extended)
        {
            Win32XInputCapabilities ex = {};
            if (drivers.m_Extended(1, user, 0, &ex) == ERROR_SUCCESS && ex.m_Vendor && ex.m_Product)
            {
                sample.m_Product = MAKELONG(ex.m_Vendor, ex.m_Product);
                if (sample.m_Product != deferred)
                {
                    deferred = 0;
                }
            }
        }

        if (slot < 0)
        {
            scan.m_Unassigned |= 1U << user;
            scan.m_Products[user] = sample.m_Product ? sample.m_Product : deferred;
            if (!deferred)
            {
                DM_STATIC_ASSERT(XUSER_MAX_COUNT <= 8, xinput_user_mask_capacity);
                scan.m_NewUsers |= 1U << user;
            }
        }

        return true;
    }

    static void ApplyXInput(const XInputSample& sample, int32_t slot, DirectInputScan& scan)
    {
        Win32JoystickContext& joysticks = g_Win32.m_Joysticks;
        const DWORD user = sample.m_User;
        const DWORD hardware_id = sample.m_Product;
        Win32Joystick& device = joysticks.m_Devices[slot];
        const char* name = XInputName(sample.m_Caps);
        device.m_RetryIdentity = joysticks.m_Drivers.m_Extended && !hardware_id;
        if (device.m_Connected)
        {
            // Learning the ID late must not change the GUID used to choose the mapping.
            const DWORD previous_id = device.m_Packet.m_XInputHardwareId;
            const bool changed = hardware_id && hardware_id != previous_id;
            if (changed)
            {
                // Keep a provisional handoff only if the new ID agrees.
                if (device.m_XInputAlias != XINPUT_ALIAS_MATCHED || previous_id || (device.m_HidProduct && device.m_HidProduct != hardware_id))
                {
                    device.m_XInputAlias = XINPUT_ALIAS_TENTATIVE;
                    device.m_HidProduct = 0;
                }

                scan.m_DeviceChange = true;
            }

            if (!(changed && previous_id) && strcmp(device.m_Name, name) == 0)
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
            dmSnPrintf(device.m_Guid, sizeof(device.m_Guid), "78696e707574%02x000000000000000000", sample.m_Caps.SubType);
        }

        Connect(slot);
    }

    static void SetXInputAlias(Win32Joystick& device, DWORD user, const JoystickHandoff& plan)
    {
        const uint8_t bit = 1U << user;
        device.m_HidProduct = plan.m_MatchedProducts[user];
        device.m_XInputAlias = (plan.m_Recheck & bit) ? XINPUT_ALIAS_TENTATIVE : XINPUT_ALIAS_NONE;
        if (plan.m_Matched & bit)
        {
            device.m_XInputAlias = XINPUT_ALIAS_MATCHED;
        }
    }

    static void ConnectXInput(const XInputSample& sample, int32_t slot, DirectInputScan& scan, const JoystickHandoff& plan)
    {
        Win32JoystickContext& joysticks = g_Win32.m_Joysticks;
        const uint8_t bit = 1U << sample.m_User;
        scan.m_Unassigned &= ~bit;
        joysticks.m_DeferredXInputProducts[sample.m_User] = 0;
        Win32Joystick& device = joysticks.m_Devices[slot];
        SetXInputAlias(device, sample.m_User, plan);
        SetXInputSample(device, sample.m_Result, sample.m_State);
        ApplyXInput(sample, slot, scan);
    }

    static void ApplyHandoffs(DirectInputScan& scan, const JoystickHandoff& plan, const XInputSample* samples)
    {
        Win32JoystickContext& joysticks = g_Win32.m_Joysticks;
        // Transfer each player's slot before assigning vacant slots to newcomers.
        for (unsigned i = 0; i < DM_ARRAY_SIZE(joysticks.m_Devices) && !joysticks.m_Rescan; ++i)
        {
            Win32Joystick& device = joysticks.m_Devices[i];
            if (plan.m_Release & (1U << i))
            {
                Disconnect(i, true);
                const int user = plan.m_UserForSlot[i];
                if (user >= 0 && !joysticks.m_Rescan)
                {
                    ConnectXInput(samples[user], i, scan, plan);
                }
            }
            else if (device.m_Connected && !device.m_Direct)
            {
                const uint8_t bit = 1U << device.m_User;
                SetXInputAlias(device, device.m_User, plan);
                if (plan.m_Defer & bit)
                {
                    joysticks.m_DeferredXInputProducts[device.m_User] = device.m_Packet.m_XInputHardwareId;
                    Disconnect(i, true);
                }
            }
        }

        for (unsigned user = 0; user < XUSER_MAX_COUNT && !joysticks.m_Rescan; ++user)
        {
            const uint8_t bit = 1U << user;
            if (!(scan.m_Unassigned & bit))
            {
                continue;
            }

            if (plan.m_Defer & bit)
            {
                joysticks.m_DeferredXInputProducts[user] = scan.m_Products[user];
                continue;
            }

            const int32_t slot = FreeIndex();
            if (slot >= 0)
            {
                ConnectXInput(samples[user], slot, scan, plan);
            }
        }
    }

    static void DiscoverJoysticks(bool rescan, bool retry_due)
    {
        Win32JoystickContext& joysticks = g_Win32.m_Joysticks;
        DirectInputScan scan = {};
        scan.m_RetryDue = retry_due;
        scan.m_DeviceChange = rescan;
        XInputSample samples[XUSER_MAX_COUNT] = {};
        bool recheck = false;
        if (joysticks.m_Drivers.m_State)
        {
            uint8_t sampled = 0;
            for (DWORD i = 0; i < XUSER_MAX_COUNT; ++i)
            {
                if (ReadXInput(i, scan, samples[i]))
                {
                    sampled |= 1U << i;
                }
            }

            // Refresh identities before matching either driver. A callback can
            // pump a device change and invalidate all remaining samples.
            for (DWORD i = 0; i < XUSER_MAX_COUNT && !joysticks.m_Rescan; ++i)
            {
                if ((sampled & (1U << i)) && samples[i].m_Slot >= 0)
                {
                    ApplyXInput(samples[i], samples[i].m_Slot, scan);
                }
            }

            if (joysticks.m_Rescan)
            {
                return;
            }

            recheck = RecheckHidInterfaces(scan);
        }

        const bool enumerate = joysticks.m_Drivers.m_Direct && (recheck || scan.m_DeviceChange || (DirectInputPending() && FreeIndex() >= 0));
        if (enumerate)
        {
            ScanDirectInput(scan);
        }

        JoystickHandoff plan = {};
        PlanHandoffs(scan, enumerate, plan);
        // Preserve the established order. New ordinary interfaces discovered
        // while checking live HID slots precede new users. At startup XInput
        // gets the first slots, as in the original Windows backend.
        if (recheck)
        {
            ConnectPreparedDevices(scan);
        }

        ApplyHandoffs(scan, plan, samples);
        if (enumerate)
        {
            if (!recheck)
            {
                ConnectPreparedDevices(scan);
            }

            FinishDirectInput(scan);
        }
    }

    void Win32PollJoysticks(bool initialize, DWORD now_ms)
    {
        Win32JoystickContext& joysticks = g_Win32.m_Joysticks;
        // A callback can pump events. Finish notifying all windows before polling again.
        if (Win32JoystickDispatch::IsActive())
        {
            return;
        }

        if (!joysticks.m_Initialized)
        {
            if (!initialize)
            {
                return;
            }

            InitJoysticks();
        }

        Win32JoystickDispatch dispatch;
        const bool rescan = joysticks.m_Rescan;
        const bool arrival = joysticks.m_Arrival;
        joysticks.m_Rescan = false;
        joysticks.m_Arrival = false;
        for (unsigned i = 0; i < DM_ARRAY_SIZE(joysticks.m_Devices); ++i)
        {
            if (joysticks.m_Devices[i].m_Connected)
            {
                PollDevice(i);
            }
        }

        // A device notification can arrive before XInput has a sample or a hardware ID.
        const DWORD retry_ms = 3000;
        const bool pending = DirectInputPending();
        const bool elapsed = now_ms - joysticks.m_LastScan >= retry_ms;
        if (rescan || (elapsed && (joysticks.m_Drivers.m_State || pending)))
        {
            // A burst of device changes must neither spend nor postpone timed retries.
            if (!pending || elapsed)
            {
                joysticks.m_LastScan = now_ms;
            }

            // The first list after an arrival can succeed before the pad is ready.
            // An older deadline can fall on this frame or the next. Keep it and a later check.
            if (arrival && joysticks.m_Drivers.m_Direct)
            {
                joysticks.m_EnumerationRetries = pending ? ENUMERATION_RETRIES : 1;
            }

            DiscoverJoysticks(rescan, pending && elapsed);
        }
    }

    void Win32ShutdownJoysticks()
    {
        Win32JoystickContext& joysticks = g_Win32.m_Joysticks;
        for (unsigned i = 0; i < DM_ARRAY_SIZE(joysticks.m_Devices); ++i)
        {
            Disconnect(i, false);
        }

        if (joysticks.m_Drivers.m_Direct)
        {
            joysticks.m_Drivers.m_Direct->Release();
        }

        if (joysticks.m_Notification)
        {
            UnregisterDeviceNotification(joysticks.m_Notification);
        }

        if (joysticks.m_Listener)
        {
            DestroyWindow(joysticks.m_Listener);
        }

        if (joysticks.m_Drivers.m_XInput)
        {
            FreeLibrary(joysticks.m_Drivers.m_XInput);
        }

        if (joysticks.m_Drivers.m_Hid)
        {
            FreeLibrary(joysticks.m_Drivers.m_Hid);
        }

        memset(&joysticks, 0, sizeof(joysticks));
    }

    const Win32JoystickPacket* GetWin32JoystickPacket(uint32_t index)
    {
        const Win32JoystickContext& joysticks = g_Win32.m_Joysticks;
        if (index >= DM_ARRAY_SIZE(joysticks.m_Devices) || !joysticks.m_Devices[index].m_Connected)
        {
            return 0;
        }

        return &joysticks.m_Devices[index].m_Packet;
    }

    bool Win32JoystickPresent(int index)
    {
        Win32JoystickContext& joysticks = g_Win32.m_Joysticks;
        if ((unsigned)index >= DM_ARRAY_SIZE(joysticks.m_Devices))
        {
            return false;
        }

        if (!joysticks.m_Initialized)
        {
            Win32PollJoysticks(true, GetTickCount());
        }

        // Inside a callback, queries must see the sample that triggered the event.
        if (joysticks.m_Devices[index].m_Connected && !Win32JoystickDispatch::IsActive())
        {
            PollDevice(index);
        }

        return joysticks.m_Devices[index].m_Connected;
    }

    const char* GetJoystickDeviceName(HWindow, uint32_t index)
    {
        return Win32JoystickPresent(index) ? g_Win32.m_Joysticks.m_Devices[index].m_Name : 0;
    }

    const char* GetJoystickDeviceGuid(HWindow, uint32_t index)
    {
        return Win32JoystickPresent(index) ? g_Win32.m_Joysticks.m_Devices[index].m_Guid : 0;
    }

    uint32_t GetJoystickAxes(HWindow, uint32_t index, float* values, uint32_t capacity)
    {
        if (!Win32JoystickPresent(index))
        {
            return 0;
        }

        const Win32JoystickPacket& packet = g_Win32.m_Joysticks.m_Devices[index].m_Packet;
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

        const Win32JoystickPacket& packet = g_Win32.m_Joysticks.m_Devices[index].m_Packet;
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

        const Win32JoystickPacket& packet = g_Win32.m_Joysticks.m_Devices[index].m_Packet;
        uint32_t count = dmMath::Min(capacity, (uint32_t)packet.m_ButtonCount);
        if (count)
        {
            memcpy(values, packet.m_Buttons, count);
        }

        return count;
    }

}
