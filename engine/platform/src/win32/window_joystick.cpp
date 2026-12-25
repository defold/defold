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
                // A missing user may have been the only reason to defer a pathless controller.
                if (joysticks.m_DeferredPathless)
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
        bool                  m_Starting;
        bool                  m_Resumed;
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
        Win32RawInputInterfaces m_Raw;
        Win32PathlessModel      m_Observed;
        uint8_t                 m_ProbedRaw : 1;
        uint8_t                 m_Incomplete : 1;
        uint8_t                 m_PathPending : 1;
    };

    struct DirectInputScan
    {
        dmArray<DirectInputModel>   m_Models;
        dmArray<PendingDirectInput> m_Pending;
        uint32_t                    m_DeferredSeen;
        uint8_t                     m_Overflow : 1;
        uint8_t                     m_DeviceChange : 1;
        uint8_t                     m_RetryDue : 1;
        uint8_t                     m_Complete : 1;
        uint8_t                     m_Scanned : 1;
        uint8_t                     m_InterfacesChecked : 1;
        uint8_t                     m_ConfirmAlias : 1;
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
        const Win32JoystickContext& joysticks = g_Win32.m_Joysticks;
        for (unsigned i = 0; i < joysticks.m_PathlessModelCount; ++i)
        {
            if (joysticks.m_PathlessModels[i].m_Product == product)
            {
                model.m_Observed = joysticks.m_PathlessModels[i];
                break;
            }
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
                return deferred.m_Starting;
            }
        }

        return false;
    }

    // When the HID path is unavailable, wait until we know which aliases have already been filtered.
    static uint8_t ResolveDirectInput(DirectInputScan& scan, DirectInputModel& model, const DIDEVICEINSTANCEW& instance, int32_t slot, bool was_starting)
    {
        IDirectInputDevice8W* direct;
        if (FAILED(g_Win32.m_Joysticks.m_Drivers.m_Direct->CreateDevice(instance.guidInstance, &direct, 0)))
        {
            model.m_Incomplete = true;
            return OPEN_RETRIES;
        }

        Win32JoystickInterface type = GetJoystickInterface(direct, instance.dwDevType);
        if (type == JOYSTICK_INTERFACE_DIRECTINPUT ||
            (type == JOYSTICK_INTERFACE_PATHLESS && !HasVendorProductId(instance.guidProduct)))
        {
            return ConnectDirectInput(instance, direct, slot);
        }

        if (type == JOYSTICK_INTERFACE_PATHLESS || type == JOYSTICK_INTERFACE_STARTING)
        {
            if (scan.m_Pending.Full())
            {
                scan.m_Pending.OffsetCapacity(1);
            }

            PendingDirectInput pending;
            pending.m_Direct = direct;
            pending.m_Instance = instance;
            pending.m_Starting = type == JOYSTICK_INTERFACE_STARTING;
            // An instance that finished starting after the last retry has already used its scan budget.
            pending.m_Resumed = !pending.m_Starting && !scan.m_DeviceChange && !scan.m_RetryDue && was_starting;
            scan.m_Pending.Push(pending);
            if (pending.m_Starting)
            {
                // Keep the instance for a later path probe, but it cannot be opened using Raw Input counts.
                model.m_Incomplete = true;
                return OPEN_RETRIES;
            }

            ++model.m_PathlessCount;
            return pending.m_Resumed ? 0 : ENUMERATION_RETRIES;
        }

        direct->Release();
        if (type == JOYSTICK_INTERFACE_XINPUT || type == JOYSTICK_INTERFACE_XUSB)
        {
            ++model.m_XInput;
            model.m_Xusb += type == JOYSTICK_INTERFACE_XUSB;
            return 0;
        }

        model.m_Incomplete = true;
        return ENUMERATION_RETRIES;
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
        const bool was_starting = RecordDeferredInstance(scan, instance->guidInstance);
        for (unsigned i = 0; i < DM_ARRAY_SIZE(joysticks.m_Devices); ++i)
        {
            const Win32Joystick& device = joysticks.m_Devices[i];
            if (device.m_Direct && IsEqualGUID(device.m_Instance, instance->guidInstance))
            {
                model.m_Enumerated |= 1U << i;
                return DIENUM_CONTINUE;
            }
        }

        int32_t slot = FreeIndex();
        if (slot < 0)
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

        uint8_t limit = ResolveDirectInput(scan, model, *instance, slot, was_starting);
        SetDirectInputRetry(scan, instance->guidInstance, limit, scan.m_DeviceChange);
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

    static void CheckRawInterfaces(DirectInputScan& scan, DirectInputModel& model)
    {
        Win32JoystickContext& joysticks = g_Win32.m_Joysticks;
        Win32RawInputInterfaces& raw = model.m_Raw;
        const bool available = model.m_ProbedRaw || Win32GetRawInputInterfaces(model.m_Product, &raw);

        // A confirmed XUSB interface may have no Raw Input counterpart. Never assign
        // an unaccounted XInput interface to a particular DirectInput instance.
        uint32_t users = 0;
        bool unknown_user = false;
        for (unsigned i = 0; i < DM_ARRAY_SIZE(joysticks.m_Devices); ++i)
        {
            const Win32Joystick& device = joysticks.m_Devices[i];
            if (device.m_Connected && !device.m_Direct)
            {
                users += device.m_Packet.m_XInputHardwareId == model.m_Product;
                unknown_user |= device.m_Packet.m_XInputHardwareId == 0;
            }
        }

        // Some legacy HID drivers do not expose a Raw Input collection at all.
        const bool legacy = !users && !unknown_user && !raw.m_XInput && !raw.m_DirectInput;
        const bool accounted = users <= model.m_XInput && raw.m_XInput <= model.m_XInput &&
                               raw.m_DirectInput >= model.m_Total - model.m_XInput;
        model.m_Observed.m_CanOpen = available && (legacy || accounted);

        // A known HID alias already accounts for one Raw Input record. Only XUSB
        // interfaces can lack that record, and a matching user must account for each gap.
        const uint32_t aliases = model.m_XInput + model.m_PathlessCount;
        const bool all_aliases = (raw.m_XInput >= aliases || (raw.m_XInput + model.m_Xusb >= aliases && users >= aliases)) &&
                                 model.m_Total >= raw.m_DirectInput + aliases;
        // The two lists can temporarily omit different devices. A missing known
        // alias cannot be reassigned to the remaining DirectInput player.
        const bool changed = available && InterfacesChanged(model);
        const bool lost_direct = raw.m_DirectInput < model.m_Observed.m_Raw.m_DirectInput;
        const bool partial = !available || model.m_Incomplete || (model.m_Provisional & ~model.m_Enumerated) ||
                             model.m_Total < raw.m_XInput + raw.m_DirectInput ||
                             (all_aliases && raw.m_XInput <= model.m_Observed.m_KnownAliases);
        // Failed queries and successful empty lists both have zero counts.
        model.m_Observed.m_HasRaw = available;
        if (available)
        {
            // Cache even an inconclusive list. Extra collections can persist indefinitely.
            model.m_Observed.m_Raw = raw;
            model.m_Observed.m_Provisional = model.m_Provisional;
            model.m_Observed.m_PathPending = model.m_PathPending;
        }

        // An identified HID path is conclusive even if Raw Input failed.
        // Forget it only when a complete scan accounts for the remaining users.
        const uint32_t known = model.m_XInput - model.m_Xusb;
        if (known > model.m_Observed.m_KnownAliases || (!partial && !unknown_user && users <= model.m_XInput))
        {
            model.m_Observed.m_KnownAliases = known;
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
                scan.m_ConfirmAlias = true;
                device.m_InterfaceRetries = 1;
            }
            else if (all_aliases)
            {
                model.m_Observed.m_Provisional &= ~(1U << i);
                Disconnect(i, true);
            }
        }
    }

    static void ResolvePendingDevices(DirectInputScan& scan)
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

        for (unsigned i = 0; i < scan.m_Models.Size(); ++i)
        {
            DirectInputModel& model = scan.m_Models[i];
            // Save a successful timer probe even if the device could not be opened this time.
            // Its bounded open retries must not restart on the same Raw Input list.
            if (model.m_PathlessCount || model.m_ProbedRaw)
            {
                CheckRawInterfaces(scan, model);
            }

            if (scan.m_Complete && (model.m_PathlessCount || (model.m_Incomplete && model.m_Observed.m_Product)) &&
                joysticks.m_PathlessModelCount < DM_ARRAY_SIZE(joysticks.m_PathlessModels))
            {
                model.m_Observed.m_Product = model.m_Product;
                joysticks.m_PathlessModels[joysticks.m_PathlessModelCount++] = model.m_Observed;
            }
        }

        for (unsigned i = 0; i < scan.m_Pending.Size(); ++i)
        {
            const PendingDirectInput& pending = scan.m_Pending[i];
            DirectInputModel& model = GetDirectInputModel(scan, pending.m_Instance.guidProduct.Data1);

            int32_t slot = FreeIndex();
            const bool unresolved = pending.m_Starting || !model.m_Observed.m_CanOpen;
            if (unresolved || slot < 0)
            {
                joysticks.m_DeferredPathless |= !pending.m_Starting;
                // Even a lone HID path can become readable without any change to the Raw Input list.
                // Probe unresolved instances after startup retries, leaving slot availability to the normal scan.
                if (scan.m_Complete && unresolved && joysticks.m_DeferredInstanceCount < DM_ARRAY_SIZE(joysticks.m_DeferredInstances))
                {
                    Win32DeferredInstance& deferred = joysticks.m_DeferredInstances[joysticks.m_DeferredInstanceCount++];
                    deferred.m_Guid = pending.m_Instance.guidInstance;
                    deferred.m_Starting = pending.m_Starting;
                }

                pending.m_Direct->Release();
                continue;
            }

            uint8_t limit = ConnectDirectInput(pending.m_Instance, pending.m_Direct, slot);
            if (!limit && (model.m_ProbedRaw || pending.m_Resumed) && !scan.m_RetryDue)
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
        scan.m_Scanned = true;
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

        ResolvePendingDevices(scan);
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

    static bool HasPossibleXInputAlias(DWORD product)
    {
        const Win32JoystickContext& joysticks = g_Win32.m_Joysticks;
        for (unsigned i = 0; i < DM_ARRAY_SIZE(joysticks.m_Devices); ++i)
        {
            const Win32Joystick& device = joysticks.m_Devices[i];
            if (device.m_Connected && !device.m_Direct &&
                (!product || !device.m_Packet.m_XInputHardwareId || device.m_Packet.m_XInputHardwareId == product))
            {
                return true;
            }
        }

        return false;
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
            // A driver can finish starting without supporting a path. Run the
            // Raw Input checks once when that becomes known for this instance.
            if ((deferred.m_Starting && type == JOYSTICK_INTERFACE_PATHLESS) ||
                type == JOYSTICK_INTERFACE_DIRECTINPUT || type == JOYSTICK_INTERFACE_XINPUT || type == JOYSTICK_INTERFACE_XUSB)
            {
                return true;
            }
        }

        return false;
    }

    // A Bluetooth filter may load after the first successful path query. Only a
    // confirmed alias can retire an active slot. Retry failed lookups on the timer.
    static void RecheckHidInterfaces(DirectInputScan& scan, bool all)
    {
        Win32JoystickContext& joysticks = g_Win32.m_Joysticks;
        scan.m_InterfacesChecked = true;
        bool scan_pathless = false;
        for (unsigned i = 0; i < DM_ARRAY_SIZE(joysticks.m_Devices); ++i)
        {
            Win32Joystick& device = joysticks.m_Devices[i];
            // Keep checking possible duplicates on the discovery timer, even after startup retries.
            const bool retry = all || device.m_InterfaceRetries;
            if (!device.m_IsHid || (!retry && !HasPossibleXInputAlias(device.m_HidProduct)))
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

            if (all)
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
                scan_pathless |= joysticks.m_DeferredPathless;
                Disconnect(i, true);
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
        if (!all && !scan_pathless)
        {
            for (unsigned i = 0; i < joysticks.m_PathlessModelCount; ++i)
            {
                const Win32PathlessModel& observed = joysticks.m_PathlessModels[i];
                // Even without an XInput user, a failed or partial list can still be hiding a pad.
                if (!observed.m_CanOpen || HasPossibleXInputAlias(observed.m_Product))
                {
                    DirectInputModel& model = GetDirectInputModel(scan, observed.m_Product);
                    model.m_ProbedRaw = Win32GetRawInputInterfaces(observed.m_Product, &model.m_Raw);
                    scan_pathless |= model.m_ProbedRaw && InterfacesChanged(model);
                }
            }

            if (!scan_pathless && !DirectInputPending())
            {
                scan_pathless = DeferredPathResolved(joysticks);
            }
        }

        // Resolve provisional slots before assigning player indices to newly ready users.
        if (scan_pathless)
        {
            ScanDirectInput(scan);
        }
    }

    static void DiscoverXInput(DWORD user, DirectInputScan& scan)
    {
        Win32JoystickContext& joysticks = g_Win32.m_Joysticks;
        const bool rescan = scan.m_DeviceChange;
        int32_t slot = FindXInputSlot(user);
        if (slot >= 0 && !rescan && !joysticks.m_Devices[slot].m_RetryIdentity)
        {
            return;
        }

        const Win32JoystickDrivers& drivers = joysticks.m_Drivers;
        XINPUT_CAPABILITIES caps = {};
        if (drivers.m_Capabilities(user, 0, &caps) != ERROR_SUCCESS)
        {
            if (slot >= 0)
            {
                joysticks.m_Devices[slot].m_RetryIdentity = true;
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
            if (slot < 0 || joysticks.m_Rescan || scan.m_ConfirmAlias)
            {
                return;
            }

            SetXInputSample(joysticks.m_Devices[slot], result, state);
        }

        Win32Joystick& device = joysticks.m_Devices[slot];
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
            const bool changed = hardware_id && hardware_id != previous_id;
            if (changed)
            {
                // A new ID may identify a duplicate or unblock a different pathless pad.
                // A scan already performed for a new user used the old identity.
                if (scan.m_Scanned)
                {
                    Win32JoysticksChanged(false);
                }
                else
                {
                    scan.m_DeviceChange = true;
                }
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
            dmSnPrintf(device.m_Guid, sizeof(device.m_Guid), "78696e707574%02x000000000000000000", caps.SubType);
        }

        Connect(slot);
    }

    static void DiscoverJoysticks(bool rescan, bool retry_due)
    {
        Win32JoystickContext& joysticks = g_Win32.m_Joysticks;
        DirectInputScan scan = {};
        scan.m_RetryDue = retry_due;
        scan.m_DeviceChange = rescan;
        if (joysticks.m_Drivers.m_State)
        {
            for (DWORD i = 0; i < XUSER_MAX_COUNT; ++i)
            {
                // A callback may pump another device change. Query the remaining
                // identities with fresh samples on the next poll.
                if (joysticks.m_Rescan)
                {
                    return;
                }

                DiscoverXInput(i, scan);
            }

            if (!scan.m_InterfacesChecked)
            {
                RecheckHidInterfaces(scan, scan.m_DeviceChange);
            }
        }

        if (!scan.m_Scanned && joysticks.m_Drivers.m_Direct && (scan.m_DeviceChange || (DirectInputPending() && FreeIndex() >= 0)))
        {
            ScanDirectInput(scan);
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
