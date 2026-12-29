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

    static void SetXInputSample(Win32JoystickPacket& packet, DWORD result, const XINPUT_STATE& state)
    {
        // Preserve raw trigger rest values. Input ignores the synthetic stick values while the sample is lost.
        packet.m_InputLost = result != ERROR_SUCCESS;
        DecodeWin32XInput(packet.m_InputLost ? XINPUT_GAMEPAD() : state.Gamepad, &packet);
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
                SetXInputSample(device.m_Packet, result, state);
            }
        }
    }

    static void Connect(int32_t slot, bool notify)
    {
        Win32Joystick& device = g_Win32.m_Joysticks.m_Devices[slot];
        device.m_Packet.m_Name = device.m_Name;
        device.m_Packet.m_Guid = device.m_Guid;
        device.m_Connected = true;
        if (notify)
        {
            Win32NotifyGamepad(slot, WINDOW_GAMEPAD_EVENT_CONNECTED);
        }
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

    static Win32JoystickInterface ClassifyJoystickPath(const wchar_t* path, bool check_filter, bool* filtered)
    {
        if (Win32IsXInputHardwarePath(path))
        {
            return JOYSTICK_INTERFACE_XINPUT;
        }

        // Bluetooth XInputHID devices can have an ordinary HID path without IG_.
        const Win32JoystickInterface type = check_filter ? Win32GetHidInterfaceType(path) : JOYSTICK_INTERFACE_DIRECTINPUT;
        if (filtered)
        {
            *filtered = type == JOYSTICK_INTERFACE_XINPUT;
        }

        return type;
    }

    Win32JoystickInterface Win32GetJoystickInterfaceType(const wchar_t* path)
    {
        return ClassifyJoystickPath(path, true, 0);
    }

    // A vendor/product pair describes a model. Filter XInput interfaces on this instance only.
    static Win32JoystickInterface GetJoystickInterface(IDirectInputDevice8W* device, DWORD device_type, bool check_filter, bool* filtered)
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
        return ClassifyJoystickPath(path.wszPath, check_filter, filtered);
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

    enum PendingJoystickAction
    {
        PENDING_JOYSTICK_RETRY,
        PENDING_JOYSTICK_OPEN,
        PENDING_JOYSTICK_ALIAS,
    };

    struct PendingDirectInput
    {
        IDirectInputDevice8W* m_Direct;
        DIDEVICEINSTANCEW     m_Instance;
        uint8_t               m_WaitForType : 1;
        uint8_t               m_XInputAlias : 1;
        uint8_t               m_Action : 2;
        uint8_t               m_RetryLimit;
    };

    enum XInputAlias
    {
        XINPUT_ALIAS_NONE,
        XINPUT_ALIAS_TENTATIVE,
        XINPUT_ALIAS_MATCHED,
        XINPUT_ALIAS_FILTERED, // The live DirectInput path already reported its filter.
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
        uint8_t  m_Users;    // Reported hardware ID or a previous handoff to this model.
        uint8_t  m_Paired;   // Users that have already taken over a DirectInput slot.
        uint8_t  m_Reserved; // Users whose own instance GUID was enumerated this scan.
        uint8_t  m_Established;
        uint8_t  m_Unassigned;
        uint8_t  m_HasOrdinaryHid : 1;
        uint8_t  m_HasReadablePlayer : 1;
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
        uint16_t                    m_ReplacedSlots;   // Users whose previous identity no longer owns the slot.
        uint16_t                    m_UnreadableSlots; // DirectInput slot mask, independent of interface identity.
        uint8_t                     m_Present;    // Connected and newly discovered XInput users.
        uint8_t                     m_Identified; // Users with a hardware ID, excluding inferred matches.
        uint8_t                     m_Unassigned;
        uint8_t                     m_Unidentified;
        uint8_t                     m_Tentative;
        uint8_t                     m_UnreadableUsers;
        uint8_t                     m_NewUsers;
        uint8_t                     m_FreeSlots;
        uint8_t                     m_PreparedHid;
        uint8_t                     m_Overflow : 1;
        uint8_t                     m_DeviceChange : 1;
        uint8_t                     m_RetryDue : 1;
        uint8_t                     m_Complete : 1;
        uint8_t                     m_Startup : 1;
        uint8_t                     m_HasOrdinaryHid : 1;
        uint8_t                     m_FilteredHid : 1;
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

    // A Bluetooth filter says the driver supports XInput. A user must still be able
    // to belong to this model. Hardware markers and XUSB classes remain definitive.
    static bool CanMatchXInput(const DirectInputScan& scan, DWORD product)
    {
        for (unsigned user = 0; user < XUSER_MAX_COUNT; ++user)
        {
            if (!scan.m_Products[user] || scan.m_Products[user] == product)
            {
                return true;
            }
        }

        return !product;
    }

    // Only validated handles enter the assignment pass. The caller transfers
    // ownership here even when setup fails.
    static bool PrepareJoystick(DirectInputScan& scan, const DIDEVICEINSTANCEW& instance, IDirectInputDevice8W* direct)
    {
        Win32Joystick device = {};
        device.m_Direct = direct;
        if (!PrepareDirectInput(instance, device))
        {
            ReleaseJoystick(device);
            return false;
        }

        if (scan.m_Prepared.Full())
        {
            scan.m_Prepared.OffsetCapacity(4);
        }

        scan.m_Prepared.Push(device);
        return true;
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
    static void CollectDirectInput(DirectInputScan& scan, DirectInputModel& model, const DIDEVICEINSTANCEW& instance, bool was_waiting, uint8_t owner)
    {
        IDirectInputDevice8W* direct;
        if (FAILED(g_Win32.m_Joysticks.m_Drivers.m_Direct->CreateDevice(instance.guidInstance, &direct, 0)))
        {
            model.m_Incomplete = true;
            SetDirectInputRetry(scan, instance.guidInstance, OPEN_RETRIES, scan.m_DeviceChange);
            return;
        }

        const DWORD product = HasVendorProductId(instance.guidProduct) ? model.m_Product : 0;
        bool filtered = false;
        Win32JoystickInterface type = GetJoystickInterface(direct, instance.dwDevType, CanMatchXInput(scan, product), &filtered);
        scan.m_FilteredHid |= filtered && product;
        const bool alias = type == JOYSTICK_INTERFACE_XINPUT || type == JOYSTICK_INTERFACE_XUSB;
        if (alias)
        {
            ++model.m_XInput;
            model.m_Xusb += type == JOYSTICK_INTERFACE_XUSB;
            if (owner)
            {
                model.m_Players.m_Reserved |= owner;
                direct->Release();
                SetDirectInputRetry(scan, instance.guidInstance, 0, false);
                return;
            }
        }

        if (type == JOYSTICK_INTERFACE_DIRECTINPUT ||
            (type == JOYSTICK_INTERFACE_PATHLESS && !HasVendorProductId(instance.guidProduct)))
        {
            // Reserve capacity only after setup succeeds. The next instance
            // can still use the last slot if this device fails to open.
            if (!PrepareJoystick(scan, instance, direct))
            {
                model.m_Incomplete = true;
                SetDirectInputRetry(scan, instance.guidInstance, OPEN_RETRIES, scan.m_DeviceChange);
                return;
            }

            const Win32Joystick& device = scan.m_Prepared.Back();
            scan.m_PreparedHid += device.m_IsHid;
            // At startup XInput has first choice. During hotplug a new
            // HID handle can already be waiting for its own filter.
            model.m_Players.m_HasOrdinaryHid |= device.m_IsHid && !scan.m_Startup;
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
        pending.m_Action = PENDING_JOYSTICK_RETRY;
        pending.m_Instance = instance;
        pending.m_XInputAlias = alias;
        pending.m_WaitForType = type == JOYSTICK_INTERFACE_STARTING || type == JOYSTICK_INTERFACE_UNKNOWN;
        if (alias)
        {
            // A new instance can join a group of live pads before we know
            // which XInput user is new. Keep its GUID until the group is counted.
            pending.m_RetryLimit = OPEN_RETRIES;
        }
        else if (pending.m_WaitForType)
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
        uint8_t owner = 0;
        for (unsigned i = 0; i < DM_ARRAY_SIZE(joysticks.m_Devices); ++i)
        {
            const Win32Joystick& device = joysticks.m_Devices[i];
            if (!device.m_Connected || (scan.m_ReplacedSlots & (1U << i)) || !IsEqualGUID(device.m_Instance, instance->guidInstance))
            {
                continue;
            }

            if (device.m_Direct)
            {
                model.m_Enumerated |= 1U << i;
                return DIENUM_CONTINUE;
            }

            // Recheck the interface type before reserving this instance.
            owner = 1U << device.m_User;
            break;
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

        CollectDirectInput(scan, model, *instance, was_waiting, owner);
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
        const unsigned connected = CountBits(players.m_Users & ~players.m_Unassigned);
        const unsigned users = CountBits(players.m_Users);
        const bool unknown_user = scan.m_Unidentified != 0;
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

        // XUSB interfaces may lack a Raw Input record. Preserve the last
        // counts on short scans. When both lists agree, a formerly pending
        // alias now open on DirectInput must not also reserve an XInput user.
        const uint32_t hid = model.m_XInput - model.m_Xusb;
        const uint32_t confirmed = all_aliases ? aliases : identified;
        const bool complete = raw.m_XInput == confirmed && raw.m_DirectInput + confirmed == model.m_Total;
        if (!partial && users <= confirmed && (!unknown_user || complete))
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

        model.m_Observed.m_AllAliases = scan.m_Complete && !partial && all_aliases && !lost_direct;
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
            joysticks.m_FilteredHid = scan.m_FilteredHid;
            joysticks.m_DeferredInstanceCount = 0;
            joysticks.m_PathlessModelCount = 0;
        }
    }

    static uint8_t PreparePendingDevices(DirectInputScan& scan)
    {
        Win32JoystickContext& joysticks = g_Win32.m_Joysticks;
        uint8_t unavailable = 0;
        uint8_t available = 0;
        for (unsigned i = 0; i < scan.m_Pending.Size(); ++i)
        {
            const PendingDirectInput& pending = scan.m_Pending[i];
            const bool alias = pending.m_XInputAlias;
            if (pending.m_Action == PENDING_JOYSTICK_ALIAS)
            {
                pending.m_Direct->Release();
                SetDirectInputRetry(scan, pending.m_Instance.guidInstance, 0, false);
                continue;
            }

            const bool unresolved = pending.m_Action == PENDING_JOYSTICK_RETRY;
            if (unresolved || scan.m_Prepared.Size() == DM_ARRAY_SIZE(joysticks.m_Devices) || joysticks.m_Rescan)
            {
                joysticks.m_DeferredPathless |= !pending.m_WaitForType && !alias;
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

            const bool ready = PrepareJoystick(scan, pending.m_Instance, pending.m_Direct);
            if (scan.m_Startup && alias)
            {
                // A failed fallback cannot justify deferring the only user for
                // this interface. Other models keep their own reservations.
                const DirectInputModel& model = *FindDirectInputModel(scan, pending.m_Instance.guidProduct.Data1);
                const uint8_t candidates = model.m_Players.m_Users | scan.m_Unidentified;
                if (ready)
                {
                    available |= candidates;
                }
                else if (model.m_XInput == 1 && CountBits(candidates) == 1)
                {
                    unavailable |= candidates;
                }
            }

            if (ready && !scan.m_DeviceChange && !scan.m_RetryDue)
            {
                // A timer probe unblocked this pad after startup. Do not restart the enumeration budget.
                scan.m_Prepared.Back().m_InterfaceRetries = 0;
            }

            SetDirectInputRetry(scan, pending.m_Instance.guidInstance, ready ? 0 : OPEN_RETRIES, scan.m_DeviceChange);
        }
        return unavailable & ~available;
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
            scan.m_FreeSlots += !joysticks.m_Devices[i].m_Connected || (scan.m_ReplacedSlots & (1U << i));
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
        // Persist observations only after all interface and user decisions.
        for (unsigned i = 0; i < scan.m_Models.Size(); ++i)
        {
            DirectInputModel& model = scan.m_Models[i];
            if (scan.m_Complete && (model.m_PathlessCount || (model.m_Incomplete && model.m_Observed.m_Product)) &&
                joysticks.m_PathlessModelCount < DM_ARRAY_SIZE(joysticks.m_PathlessModels))
            {
                model.m_Observed.m_Product = model.m_Product;
                joysticks.m_PathlessModels[joysticks.m_PathlessModelCount++] = model.m_Observed;
            }
        }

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

            Win32JoystickInterface type = GetJoystickInterface(direct, DIDEVTYPE_HID, true, 0);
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
        bool lost_alias = false;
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

            if (device.m_Packet.m_InputLost)
            {
                scan.m_UnreadableSlots |= 1U << i;
            }

            Win32JoystickInterface type = GetJoystickInterface(device.m_Direct, DIDEVTYPE_HID, CanMatchXInput(scan, device.m_HidProduct), 0);
            if (type == JOYSTICK_INTERFACE_PATHLESS && device.m_HidProduct)
            {
                DirectInputModel& model = GetDirectInputModel(scan, device.m_HidProduct);
                model.m_Provisional |= 1U << i;
                ++model.m_PathlessCount;
                scan_pathless |= retry || !model.m_Observed.m_Product;
                lost_alias |= device.m_Packet.m_InputLost && model.m_Observed.m_AllAliases;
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
                lost_alias |= device.m_Packet.m_InputLost;
                // A timer sees only live handles. Include filtered interfaces
                // when a user arrives or a tentative user's filter appears.
                // A filter that stays visible does not restart enumeration.
                scan_pathless |= scan.m_NewUsers || (scan.m_Tentative && device.m_XInputAlias != XINPUT_ALIAS_FILTERED);
                device.m_XInputAlias = XINPUT_ALIAS_FILTERED;
            }
            else if (type == JOYSTICK_INTERFACE_DIRECTINPUT || type == JOYSTICK_INTERFACE_PATHLESS)
            {
                device.m_XInputAlias = XINPUT_ALIAS_NONE;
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

        // A lost alias needs a current inventory before a handoff. In a mixed
        // pathless group, only a new path or a changed inventory can identify it.
        const bool recover = lost_alias && !scan.m_UnreadableUsers && scan.m_Unassigned;
        return scan_pathless || recover;
    }

    struct JoystickHandoff
    {
        uint16_t m_Release;
        uint16_t m_Continuous;
        uint8_t  m_Defer;
        uint8_t  m_Recheck;
        uint8_t  m_Matched;
        uint8_t  m_ClaimedUsers;
        uint8_t  m_Reservations;
        GUID     m_InstanceForUser[XUSER_MAX_COUNT];
        DWORD    m_MatchedProducts[XUSER_MAX_COUNT];
        uint16_t m_SlotForUser[XUSER_MAX_COUNT];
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

    // Only a fresh inventory with a single filtered interface can
    // distinguish an ID correction from another player of this model.
    static void PreferIdentifiedUsers(DirectInputScan& scan, JoystickHandoff& plan)
    {
        for (unsigned i = 0; i < XUSER_MAX_COUNT; ++i)
        {
            const DWORD product = plan.m_MatchedProducts[i];
            if (!product || scan.m_Products[i])
            {
                continue;
            }

            const DirectInputModel* model = FindDirectInputModel(scan, product);
            if (!model || model->m_Incomplete || model->m_Players.m_DirectCount || model->m_Total != 1 || model->m_XInput != 1)
            {
                continue;
            }

            // Neither user number nor detection order can distinguish
            // two controllers with the same product ID.
            uint8_t replacements = 0;
            uint8_t previous = 0;
            for (unsigned user = 0; user < XUSER_MAX_COUNT; ++user)
            {
                if (scan.m_Products[user] == product && !(plan.m_Matched & (1U << user)))
                {
                    replacements |= 1U << user;
                }

                if (plan.m_MatchedProducts[user] == product)
                {
                    previous |= 1U << user;
                }
            }

            if (CountBits(previous) == 1 && CountBits(replacements) == 1)
            {
                scan.m_Tentative |= previous;
                plan.m_Matched &= ~previous;
                plan.m_MatchedProducts[i] = 0;
                MatchUsers(plan, replacements, product);
            }
        }
    }

    // Collect active XInput users before probing the HID paths. A tentative
    // user is already playable, but its own interface may have been filtered.
    static void CollectXInputUsers(DirectInputScan& scan, JoystickHandoff& plan)
    {
        const Win32JoystickContext& joysticks = g_Win32.m_Joysticks;
        scan.m_Present = scan.m_Unassigned;
        for (unsigned i = 0; i < DM_ARRAY_SIZE(joysticks.m_Devices); ++i)
        {
            const Win32Joystick& device = joysticks.m_Devices[i];
            if (!device.m_Connected || device.m_Direct || (scan.m_ReplacedSlots & (1U << i)))
            {
                continue;
            }

            const uint8_t bit = 1U << device.m_User;
            scan.m_Products[device.m_User] = device.m_Packet.m_XInputHardwareId;
            scan.m_Present |= bit;
            if (device.m_Packet.m_InputLost)
            {
                scan.m_UnreadableUsers |= bit;
            }

            if (device.m_XInputAlias == XINPUT_ALIAS_TENTATIVE)
            {
                scan.m_Tentative |= bit;
            }
            else if (device.m_XInputAlias == XINPUT_ALIAS_MATCHED)
            {
                MatchUsers(plan, bit, device.m_HidProduct);
            }
        }

        for (unsigned user = 0; user < XUSER_MAX_COUNT; ++user)
        {
            if (scan.m_Products[user])
            {
                scan.m_Identified |= 1U << user;
            }
        }
    }

    static void CollectPlayers(DirectInputScan& scan, bool enumerated, JoystickHandoff& plan)
    {
        const Win32JoystickContext& joysticks = g_Win32.m_Joysticks;
        for (unsigned i = 0; i < DM_ARRAY_SIZE(joysticks.m_Devices); ++i)
        {
            const Win32Joystick& device = joysticks.m_Devices[i];
            if (device.m_Direct)
            {
                DirectInputModel& model = GetDirectInputModel(scan, device.m_HidProduct);
                ++model.m_Players.m_DirectCount;
                if (device.m_IsHid && !((model.m_Resolved | model.m_Provisional) & (1U << i)))
                {
                    model.m_Players.m_HasOrdinaryHid = true;
                    model.m_Players.m_HasReadablePlayer |= !device.m_Packet.m_InputLost;
                }
            }
        }

        if (scan.m_Complete)
        {
            PreferIdentifiedUsers(scan, plan);
        }

        const uint8_t active = scan.m_Present & ~scan.m_Unassigned;
        uint8_t unclaimed = scan.m_Present & ~plan.m_Matched;
        uint8_t anonymous = 0;
        for (unsigned user = 0; user < XUSER_MAX_COUNT; ++user)
        {
            const uint8_t bit = 1U << user;
            // A completed handoff accounts for one player even when the
            // extended capabilities never supply a vendor and product ID.
            const DWORD product = scan.m_Products[user] ? scan.m_Products[user] : plan.m_MatchedProducts[user];
            if (!product)
            {
                anonymous |= bit & scan.m_Present;
                continue;
            }

            DirectInputModel* model = FindDirectInputModel(scan, product);
            if (model)
            {
                model->m_Players.m_Users |= bit;
                if (model->m_Resolved || model->m_Provisional || model->m_XInput)
                {
                    unclaimed &= ~bit;
                }
            }
        }

        scan.m_Unidentified = anonymous & unclaimed;

        // A user can precede the filter on a live HID device. Only users
        // without an ID can still belong to a different model.
        uint8_t pending = scan.m_Unassigned | scan.m_Tentative;
        unsigned spare = 0;
        // Without PIDVID, a DirectInput GUID can only use an otherwise
        // unclaimed user. Other models require an exact or unknown ID.
        for (unsigned i = 0; i < scan.m_Models.Size(); ++i)
        {
            DirectInputModel& model = scan.m_Models[i];
            ModelPlayers& players = model.m_Players;
            if (!model.m_Product)
            {
                players.m_Users = unclaimed & ~scan.m_Unidentified;
            }

            players.m_Unassigned = players.m_Users & scan.m_Unassigned;
            players.m_Established = players.m_Users & active & ~scan.m_Tentative;
            players.m_Paired = players.m_Users & plan.m_Matched;
            scan.m_HasOrdinaryHid |= players.m_HasOrdinaryHid;

            // Count established matches before offering spare interfaces to anonymous users.
            const unsigned users = CountBits(players.m_Users);
            if (!players.m_HasOrdinaryHid && model.m_XInput >= users)
            {
                spare += model.m_XInput - users;
                pending &= ~players.m_Users;
            }

            if (enumerated && (model.m_PathlessCount || model.m_RawProbe == RAW_INPUT_AVAILABLE))
            {
                CheckRawInterfaces(scan, model);
            }

            // The first valid XInput sample may arrive on a later timer tick,
            // without a new enumeration. Only reuse the same verified group.
            if (model.m_Observed.m_AllAliases && model.m_Observed.m_Provisional == model.m_Provisional)
            {
                // Count each confirmed pathless instance once. Provisional
                // handles already own slots, the others are pending opens.
                model.m_Resolved |= model.m_Provisional;
                model.m_XInput += model.m_PathlessCount - CountBits(model.m_Provisional);
            }
        }

        if (!scan.m_HasOrdinaryHid)
        {
            pending = spare < CountBits(scan.m_Unidentified) ? pending & scan.m_Unidentified : 0;
        }

        plan.m_Recheck |= pending;
    }

    static unsigned KnownAliasCount(const DirectInputModel& model)
    {
        // The interface of an established player may be absent from a
        // short list, or the pathless inventory may already be gone.
        const unsigned known = model.m_Observed.m_KnownAliases - model.m_Observed.m_RetiringAliases;
        return dmMath::Max(known, CountBits(model.m_Players.m_Paired));
    }

    // A mixed Raw Input list identifies an alias among the live handles,
    // but cannot say which one. Include that user in the scan-wide count
    // before any other model releases its DirectInput slot.
    static bool HasMixedRawInput(const DirectInputModel& model)
    {
        const Win32PathlessModel& observed = model.m_Observed;
        const Win32RawInputInterfaces& raw = observed.m_Raw;
        return model.m_Provisional && observed.m_HasRaw && raw.m_DirectInput &&
               raw.m_DirectInput < model.m_Players.m_DirectCount && raw.m_XInput > observed.m_KnownHidAliases;
    }

    static unsigned MissingUsers(const DirectInputModel& model)
    {
        // Until Raw Input confirms a changed list, its users must not
        // be assigned to an unrelated controller.
        if (model.m_ConfirmAlias)
        {
            return model.m_PathlessCount;
        }

        const ModelPlayers& players = model.m_Players;
        const unsigned known = CountBits(players.m_Users);
        unsigned needed = players.m_DirectCount + model.m_XInput;
        if (model.m_Resolved)
        {
            // The first filter may appear before its neighbors. Include
            // the entire live group unless Raw Input identifies a subset.
            const unsigned slots = model.m_Provisional ? CountBits(model.m_Resolved) : players.m_DirectCount;
            needed = slots + dmMath::Max(model.m_XInput, KnownAliasCount(model));
        }
        else if (HasMixedRawInput(model))
        {
            needed = model.m_Observed.m_Raw.m_XInput;
        }
        else if (!players.m_HasOrdinaryHid || needed < 2)
        {
            return 0;
        }

        return needed > known ? needed - known : 0;
    }

    // A pathless handle can already be a confirmed alias. Raw Input tells
    // us which handles are aliases without identifying their XInput users.
    static uint16_t UnresolvedSlots(const DirectInputModel& model)
    {
        return model.m_Provisional & ~model.m_Resolved;
    }

    // A model identifies a group, never the order of its players. Short Raw
    // Input lists cannot establish whether a pathless handle is a duplicate.
    static bool CanTransfer(const DirectInputModel& model, unsigned users)
    {
        const unsigned available = KnownAliasCount(model);
        if (users <= available)
        {
            return false;
        }

        if (!UnresolvedSlots(model))
        {
            return true;
        }

        const ModelPlayers& players = model.m_Players;
        const Win32PathlessModel& observed = model.m_Observed;
        const Win32RawInputInterfaces& raw = observed.m_Raw;
        const unsigned connected = CountBits(players.m_Users & ~players.m_Unassigned);
        // An XUSB device can be identified directly without a Raw Input record.
        const unsigned accounted = raw.m_DirectInput + raw.m_XInput + model.m_ResolvedXusb;
        const bool short_list = raw.m_DirectInput && accounted < players.m_DirectCount && connected <= available;
        return accounted && !short_list && raw.m_XInput <= 1 + observed.m_KnownAliases && users == 1 + available;
    }

    // A one-to-one assignment can still be provisional. Without matching
    // hardware IDs another unmarked player could own the user. The handoff
    // decision already accounts for the other handles of this model.
    static bool CanPreservePlayer(const DirectInputScan& scan, const DirectInputModel& model, unsigned user)
    {
        if (model.m_Product && scan.m_Products[user] == model.m_Product)
        {
            return true;
        }

        if (scan.m_HasOrdinaryHid)
        {
            return false;
        }

        for (unsigned i = 0; i < scan.m_Models.Size(); ++i)
        {
            const DirectInputModel& other = scan.m_Models[i];
            if (other.m_Product != model.m_Product && UnresolvedSlots(other))
            {
                return false;
            }
        }

        return true;
    }

    // Coverage lets us retire duplicate handles. Only one new user and one
    // slot establish an individual assignment, regardless of enumeration order.
    static void ReleaseAliases(const DirectInputScan& scan, DirectInputModel& model, uint8_t users, JoystickHandoff& plan)
    {
        Win32PathlessModel& observed = model.m_Observed;
        plan.m_Release |= model.m_Resolved;
        plan.m_ClaimedUsers |= users;
        observed.m_Provisional &= ~model.m_Resolved;
        const unsigned count = CountBits(model.m_Resolved);
        observed.m_KnownAliases = dmMath::Max(observed.m_KnownAliases, model.m_XInput + count);
        const unsigned hid = model.m_XInput - model.m_Xusb + count - model.m_ResolvedXusb;
        observed.m_KnownHidAliases = dmMath::Max(observed.m_KnownHidAliases, hid);

        // Counts can cover a pathless group without identifying which user
        // owned a live slot. Only a resolved device path can exclude its peers.
        if ((model.m_Resolved & model.m_Provisional) && (model.m_Players.m_Users & ~users))
        {
            return;
        }

        // An established user can explain a duplicate without changing
        // its original assignment or claiming the duplicate's model.
        if (count != 1 || CountBits(users) != 1 || !(users & (scan.m_Unassigned | scan.m_Tentative)))
        {
            return;
        }

        MatchUsers(plan, users, model.m_Product);
        if (!(users & scan.m_Unassigned))
        {
            return;
        }

        for (unsigned user = 0; user < XUSER_MAX_COUNT; ++user)
        {
            if (users & (1U << user))
            {
                plan.m_SlotForUser[user] = model.m_Resolved;
                if (CanPreservePlayer(scan, model, user))
                {
                    plan.m_Continuous |= model.m_Resolved;
                }

                break;
            }
        }
    }

    struct HandoffCandidates
    {
        unsigned m_Interfaces;
        uint8_t  m_Users;
    };

    // A stored instance and a completed handoff can describe the same pad.
    // Remove both sides of each pairing before considering another player.
    static HandoffCandidates GetHandoffCandidates(const DirectInputModel& model)
    {
        const ModelPlayers& players = model.m_Players;
        const uint8_t paired = players.m_Paired | players.m_Reserved;
        const unsigned count = CountBits(paired);
        HandoffCandidates remaining;
        remaining.m_Interfaces = model.m_XInput > count ? model.m_XInput - count : 0;
        remaining.m_Users = players.m_Users & ~paired;
        return remaining;
    }

    // Resolve confirmed interfaces before estimating duplicates from the Raw Input counts.
    static bool PlanResolvedHandoff(const DirectInputScan& scan, DirectInputModel& model, unsigned unmatched, JoystickHandoff& plan)
    {
        const ModelPlayers& players = model.m_Players;
        const unsigned slots = CountBits(model.m_Resolved);
        const unsigned available = KnownAliasCount(model);
        const unsigned missing = MissingUsers(model);
        const HandoffCandidates remaining = GetHandoffCandidates(model);

        const uint8_t pending_users = scan.m_Unassigned | scan.m_Tentative;
        const uint8_t waiting = scan.m_Unassigned & ~scan.m_NewUsers;
        const unsigned separate = remaining.m_Interfaces;
        const unsigned interfaces = slots + separate;
        const uint8_t unknown = (missing || separate) ? scan.m_Unidentified & ~plan.m_Matched : 0;
        const uint8_t owners = remaining.m_Users | unknown;
        const uint8_t pending = owners & pending_users;
        const uint8_t established = owners & ~pending_users;

        const bool accounted = available == CountBits(players.m_Paired);
        const unsigned candidates = CountBits(owners);
        const bool competing = unmatched > missing;
        const unsigned active = CountBits(established);

        // Establish coverage before protecting the current assignment. A
        // connected handle can lose input even after a successful reacquire.
        // Never split an indistinguishable group or spend an anonymous user twice.
        const bool covered = candidates >= interfaces && !(owners & scan.m_UnreadableUsers);
        const bool serving = active && (!competing || !(established & unknown));
        const bool lost = (scan.m_UnreadableSlots & model.m_Resolved) != 0;
        const bool replace = lost && !model.m_Incomplete && candidates == interfaces && !(competing && unknown);
        if (covered && (serving || replace) && CanTransfer(model, CountBits(players.m_Users | unknown)))
        {
            ReleaseAliases(scan, model, owners, plan);
            return true;
        }

        // A complete set of waiting users can stay with the original slots.
        // Leave newly arrived players free to claim their own interfaces.
        if (slots > 1 && !missing && CountBits(waiting & pending) == slots)
        {
            plan.m_Defer |= waiting & pending;
            return true;
        }

        // Raw Input can isolate a pathless neighbor. Other handles with a
        // readable path can still be waiting for their own filters.
        const unsigned paths = players.m_DirectCount - CountBits(model.m_Provisional);
        const bool ambiguous = players.m_DirectCount > 1 && (paths > 1 || candidates > 1);
        const bool staggered = accounted && ambiguous && (candidates <= players.m_DirectCount || competing);
        const bool incomplete = model.m_Provisional && (missing || !model.m_Observed.m_AllAliases);
        // A waiting anonymous user can belong to another live pad whose
        // filter has not appeared yet, regardless of how this alias was found.
        const bool waiting_for_id = !UnresolvedSlots(model) && !players.m_Users && CountBits(unknown) == 1 && (unknown & waiting);

        // A separate interface may still need the same user. A partial
        // list or an unreadable sample cannot replace a working handle.
        const bool separate_user = separate && (candidates < interfaces || (separate > active && (remaining.m_Users || competing)));
        const bool unresolved = (missing && (competing || waiting_for_id)) || (!active && incomplete && candidates > slots);
        if (slots > 1 || staggered || separate_user || unresolved || (owners & scan.m_UnreadableUsers))
        {
            plan.m_Defer |= pending;
            return true;
        }

        const unsigned users = CountBits(players.m_Users) + dmMath::Min(missing, CountBits(unknown));
        if (CanTransfer(model, users))
        {
            ReleaseAliases(scan, model, owners, plan);
            return true;
        }

        plan.m_Defer |= unknown & scan.m_Unassigned;
        if (model.m_Observed.m_AllAliases || (accounted && CountBits(remaining.m_Users) <= slots))
        {
            plan.m_Defer |= pending;
            return true;
        }

        return false;
    }

    static void PlanHandoff(const DirectInputScan& scan, DirectInputModel& model, unsigned unmatched, JoystickHandoff& plan)
    {
        const ModelPlayers& players = model.m_Players;
        if (model.m_ConfirmAlias)
        {
            plan.m_Defer |= players.m_Unassigned | (scan.m_Unidentified & scan.m_Unassigned);
            return;
        }

        if (model.m_Resolved && PlanResolvedHandoff(scan, model, unmatched, plan))
        {
            return;
        }

        const unsigned direct = players.m_DirectCount;
        if (direct < 2)
        {
            return;
        }

        const Win32PathlessModel& observed = model.m_Observed;
        const Win32RawInputInterfaces& raw = observed.m_Raw;
        const unsigned available = KnownAliasCount(model);
        const unsigned listed = raw.m_DirectInput + raw.m_XInput;
        // Only consider unclaimed users once confirmed interfaces are covered.
        const uint8_t unknown = scan.m_Unidentified & ~plan.m_Matched;
        // An exact user can arrive after an anonymous one was deferred.
        // Re-evaluate the whole group before giving priority to waiting users.
        const bool identified = raw.m_XInput && raw.m_XInput <= CountBits(players.m_Users);
        const bool mixed = HasMixedRawInput(model);
        const uint8_t anonymous = (unmatched && !mixed) || identified ? 0 : unknown & (scan.m_Unassigned | scan.m_Tentative);
        const uint8_t eligible = players.m_Users | anonymous;
        const uint8_t waiting = eligible & scan.m_Unassigned & ~scan.m_NewUsers;
        const uint8_t tentative = eligible & scan.m_Tentative;
        uint8_t candidates = tentative | (eligible & scan.m_NewUsers);
        if (!observed.m_HasRaw || !raw.m_XInput || listed < direct)
        {
            // Allow possible additional players through until the inventory
            // is complete. A deferred alias stays on its DirectInput slot.
            plan.m_Recheck |= candidates;
            plan.m_Defer |= waiting;
            return;
        }

        unsigned claimed = CountBits(players.m_Established | (unknown & ~anonymous));
        if (model.m_PathPending)
        {
            plan.m_Recheck |= tentative;
            claimed += CountBits(tentative);
            candidates &= ~tentative;
        }

        // Raw Input counts identify a group, not individual users. If a
        // candidate could belong to a live handle, keep the whole ambiguous
        // group on DirectInput instead of choosing an owner by user number.
        const unsigned accounted = raw.m_DirectInput + CountBits(waiting);
        if (raw.m_DirectInput && listed <= direct + observed.m_KnownAliases && direct > accounted)
        {
            const unsigned spare = available > claimed ? available - claimed : 0;
            if (CountBits(candidates) > spare)
            {
                plan.m_Defer |= candidates;
                candidates = 0;
            }
        }

        // A waiting player can switch once all ordinary records are present
        // or an identified interface is still available after the new arrivals.
        if (direct > raw.m_DirectInput)
        {
            claimed += CountBits(candidates);
            const unsigned spare = available > claimed && raw.m_XInput <= observed.m_KnownAliases ? available - claimed : 0;
            if (CountBits(waiting) > spare)
            {
                plan.m_Defer |= waiting;
            }
        }
    }

    // The Raw Input and DirectInput lists must agree before the pathless
    // interfaces can participate in a handoff. A matching count of known
    // aliases leaves the other handles on DirectInput.
    static bool CountAliasInterfaces(const DirectInputModel& model, unsigned live, unsigned identified, unsigned& aliases)
    {
        if (model.m_Incomplete || ((model.m_Resolved | model.m_Provisional) & ~model.m_Enumerated))
        {
            return false;
        }

        aliases = model.m_XInput + live;
        if (!model.m_PathlessCount || model.m_Observed.m_AllAliases)
        {
            return true;
        }

        const Win32RawInputInterfaces& raw = model.m_Raw;
        if (model.m_RawProbe != RAW_INPUT_AVAILABLE || raw.m_DirectInput + raw.m_XInput != model.m_Total)
        {
            return false;
        }

        if (raw.m_XInput == aliases)
        {
            return true;
        }

        // If only some pathless interfaces are aliases, we cannot choose their
        // handles. We can still exclude this model from competition for an
        // anonymous user when hardware IDs cover every alias. Keep its slots.
        const unsigned possible = aliases + model.m_PathlessCount;
        const bool mixed = raw.m_XInput > aliases && raw.m_XInput < possible;
        const bool covered = mixed && !live && identified == raw.m_XInput;
        const bool all_pending = !model.m_Provisional && raw.m_XInput == possible;
        if (!covered && !all_pending)
        {
            return false;
        }

        aliases = raw.m_XInput;
        return true;
    }

    // A hardware ID identifies a model, not an individual player. First
    // account for identified users, then consider the remaining interfaces
    // together. A previous guess is not a hardware ID.
    static uint16_t CoveredAliases(DirectInputScan& scan, JoystickHandoff& plan)
    {
        if (!scan.m_Complete || scan.m_UnreadableUsers || scan.m_Startup)
        {
            return 0;
        }

        bool overlap = false;
        bool all_aliases = true;
        bool multiple_models = false;
        bool separate = false;
        bool unclaimed_interface = false;
        uint16_t mixed_slots = 0;
        uint16_t duplicates = 0;
        uint16_t release = 0;
        uint16_t anonymous = 0;
        DWORD anonymous_product = 0;
        unsigned anonymous_needed = 0;
        bool one_product = true;
        unsigned interfaces = 0;
        uint8_t users = scan.m_Unidentified;
        for (unsigned i = 0; i < scan.m_Models.Size(); ++i)
        {
            const DirectInputModel& model = scan.m_Models[i];
            const ModelPlayers& players = model.m_Players;
            const unsigned live = CountBits(model.m_Resolved);
            const unsigned known = CountBits(players.m_Users & scan.m_Identified);
            unsigned aliases;
            if (!CountAliasInterfaces(model, live, known, aliases) || known > aliases)
            {
                return 0;
            }

            // An ordinary DirectInput neighbor never needs an XInput user.
            // Fully identified groups can make their own handoff decisions.
            if (known < aliases)
            {
                // A separate interface can still need one of the same
                // anonymous users, even if its model has no live handles.
                anonymous |= model.m_Resolved;
                unclaimed_interface |= aliases > live;
                one_product &= model.m_Product && (!anonymous_product || anonymous_product == model.m_Product);
                anonymous_product = model.m_Product;
                anonymous_needed += aliases - known;
            }

            if (model.m_Resolved & scan.m_UnreadableSlots)
            {
                release |= model.m_Resolved;
            }

            if (players.m_Users & ~scan.m_Unassigned)
            {
                duplicates |= model.m_Resolved;
            }

            separate |= aliases > live;
            if (model.m_Total > aliases)
            {
                mixed_slots |= model.m_Resolved;
            }

            all_aliases &= model.m_Total == aliases;
            overlap |= model.m_PathlessCount || (model.m_Resolved && players.m_Paired);
            users |= players.m_Users;
            multiple_models |= interfaces && aliases;
            interfaces += aliases;
        }

        if (interfaces != CountBits(users))
        {
            return 0;
        }

        const uint8_t active = users & ~scan.m_Unassigned;
        // A separate filter has no live slot. When models compete for
        // users, keeping a duplicate beside an ordinary HID can block
        // the only user available to that filter. Release only aliases.
        if (multiple_models && separate)
        {
            release |= mixed_slots;

            // A newly identified user can account for the separate filter that
            // kept an anonymous user active. A tentative user could still
            // belong to an unmarked handle, so keep its working slot.
            const uint8_t established = active & scan.m_Unidentified & ~scan.m_Tentative;
            if (established && (users & scan.m_Identified))
            {
                release |= anonymous;
            }
        }

        // Reconcile active duplicates across the inventory when anonymous
        // users span models or some users already have a known model.
        const bool shared_users = unclaimed_interface || !one_product || (multiple_models && (active & scan.m_Identified));
        if ((all_aliases || shared_users) && active && (overlap || (active & ~plan.m_Matched)))
        {
            // An identified player can only duplicate an interface of its
            // own model. Other models can keep their working handles.
            release |= duplicates;
            if (unclaimed_interface || (active & ~scan.m_Identified))
            {
                release |= anonymous;
            }
        }

        // Only models sharing anonymous users need to recover together.
        const uint16_t covered = (anonymous & release) ? anonymous | release : release;
        const bool waiting = !(scan.m_Unidentified & scan.m_NewUsers);
        if (one_product && anonymous_product && !(anonymous & ~covered) &&
            ((covered & anonymous) || waiting) && CountBits(scan.m_Unidentified) == anonymous_needed)
        {
            // Attribute users only after every retained alias of this model
            // is covered. Separate interfaces can establish the same model
            // without releasing a live handle for users already waiting.
            // Fresh anonymous arrivals keep their provisional path.
            // No instance order is inferred.
            const uint8_t allocated = scan.m_Unidentified;
            DirectInputModel& model = *FindDirectInputModel(scan, anonymous_product);
            model.m_Players.m_Users |= allocated;
            model.m_Players.m_Unassigned |= allocated & scan.m_Unassigned;
            model.m_Players.m_Established |= allocated & ~(scan.m_Unassigned | scan.m_Tentative);
            scan.m_Unidentified &= ~allocated;
            plan.m_Recheck &= ~allocated;
            if (all_aliases && (covered & anonymous))
            {
                // An ordinary HID can still acquire its own filter. Only
                // retain the group if every interface was accounted for.
                MatchUsers(plan, allocated, anonymous_product);
            }
        }

        return covered;
    }

    static void PlanHandoffs(DirectInputScan& scan, JoystickHandoff& plan, bool timer_scan)
    {
        unsigned unmatched = 0;
        unsigned interfaces = 0;
        uint8_t users = scan.m_Unidentified;
        bool separate = scan.m_Complete;
        for (unsigned i = 0; i < scan.m_Models.Size(); ++i)
        {
            const DirectInputModel& model = scan.m_Models[i];
            interfaces += model.m_XInput;
            users |= model.m_Players.m_Users;
            separate &= !model.m_Incomplete && !model.m_Resolved && !model.m_Provisional &&
                        model.m_XInput >= CountBits(model.m_Players.m_Users);
        }

        // An early user and filter can belong to different models. Count
        // all separate filters together before deferring a new user beside
        // an ordinary HID. No live DirectInput slot changes hands here.
        const bool complete = separate && (users & ~scan.m_Unassigned) && interfaces == CountBits(users);
        const uint16_t covered = CoveredAliases(scan, plan);
        for (unsigned i = 0; i < scan.m_Models.Size(); ++i)
        {
            unmatched += MissingUsers(scan.m_Models[i]);
        }

        // A late hardware ID can request enumeration during a timer scan.
        // Only a new user can wait for its filter. Replacements keep this frame's sample.
        const bool single_arrival = timer_scan && !scan.m_ReplacedSlots && CountBits(scan.m_NewUsers) == 1;
        for (unsigned i = 0; i < scan.m_Models.Size(); ++i)
        {
            DirectInputModel& model = scan.m_Models[i];
            const ModelPlayers& players = model.m_Players;
            const HandoffCandidates remaining = GetHandoffCandidates(model);
            // With several unmarked HID handles at startup, the only visible
            // filter can belong to a different player than the first user.
            // Keep the physical instances together when capacity allows it.
            if (scan.m_Startup && scan.m_FreeSlots && scan.m_PreparedHid > 1 && model.m_XInput >= CountBits(scan.m_Unassigned))
            {
                plan.m_Defer |= scan.m_Unidentified;
                if (players.m_DirectCount > 1)
                {
                    plan.m_Defer |= players.m_Unassigned;
                }
            }
            else if (covered & model.m_Resolved)
            {
                const unsigned aliases = CountBits(model.m_Resolved) + remaining.m_Interfaces;
                const uint8_t owners = remaining.m_Users | (CountBits(remaining.m_Users) < aliases ? scan.m_Unidentified : 0);
                ReleaseAliases(scan, model, owners, plan);
            }
            else if (covered && model.m_Resolved && !model.m_XInput && CountBits(players.m_Unassigned) == CountBits(model.m_Resolved))
            {
                // All of this group's users are known. Do not defer anonymous
                // users already accounted for by a different group.
                plan.m_Defer |= players.m_Unassigned;
            }
            else if (model.m_Provisional || model.m_Resolved)
            {
                PlanHandoff(scan, model, unmatched, plan);
            }
            else if (single_arrival && players.m_HasReadablePlayer && players.m_DirectCount == 1 &&
                     !remaining.m_Interfaces && remaining.m_Users == scan.m_NewUsers)
            {
                // A timer can see the user one tick before the Bluetooth filter.
                // Ignore other paired pads and recheck only the new user once.
                plan.m_Defer |= scan.m_NewUsers & scan.m_Identified;
            }
            else if (!complete && scan.m_HasOrdinaryHid && model.m_XInput > CountBits(players.m_Reserved))
            {
                const uint8_t known = players.m_HasOrdinaryHid ? players.m_Users : 0;
                plan.m_Defer |= (known | (scan.m_Unidentified & plan.m_Recheck)) & scan.m_Unassigned;
            }

            // An incomplete group can include an anonymous user that
            // is waiting on a different model. Keep its known users too.
            if (!covered && unmatched && !players.m_Established && model.m_XInput > CountBits(players.m_Users))
            {
                plan.m_Defer |= players.m_Unassigned;
            }
        }
    }

    // Make pending opens and reservations part of the same ownership decision.
    // No interface may consume a user whose replacement is still deferred.
    static void PlanPendingDevices(DirectInputScan& scan, JoystickHandoff& plan)
    {
        // A tentative user may already be represented by a live slot.
        const uint8_t reservable = scan.m_Present & ~(plan.m_Matched | scan.m_Tentative);
        const uint8_t identified = scan.m_Identified | plan.m_Matched;
        bool competing = !scan.m_Prepared.Empty() || scan.m_HasOrdinaryHid;
        for (unsigned i = 0; i < scan.m_Models.Size(); ++i)
        {
            const DirectInputModel& model = scan.m_Models[i];
            competing |= ((model.m_Provisional | model.m_Resolved) & ~plan.m_Release) != 0;
        }

        // Releasing a covered group commits its readable users to XInput.
        // Another model cannot defer those same replacements afterward.
        plan.m_Defer &= ~plan.m_ClaimedUsers;
        for (unsigned i = 0; i < scan.m_Pending.Size(); ++i)
        {
            PendingDirectInput& pending = scan.m_Pending[i];
            const DirectInputModel& model = *FindDirectInputModel(scan, pending.m_Instance.guidProduct.Data1);
            const ModelPlayers& players = model.m_Players;
            const uint8_t users = (players.m_Users | scan.m_Unidentified) & ~players.m_Reserved;
            const uint8_t serving = users & scan.m_Present & ~plan.m_Defer;
            const bool alias = pending.m_XInputAlias || (!pending.m_WaitForType && model.m_Observed.m_AllAliases);
            pending.m_XInputAlias = alias;
            if (alias && (serving || !(users & plan.m_Defer) || model.m_Observed.m_RetiringAliases))
            {
                pending.m_Action = PENDING_JOYSTICK_ALIAS;
                const bool single = scan.m_Pending.Size() == 1 && !competing;
                const bool known = (serving & players.m_Users & identified) != 0;
                const bool ordinary = players.m_HasOrdinaryHid || (scan.m_Startup && players.m_DirectCount);
                const bool unique = CountBits(serving) == 1 && (serving & reservable) &&
                                    model.m_XInput == CountBits(players.m_Reserved) + 1;
                if (unique && !model.m_Provisional && !ordinary && (known || single))
                {
                    for (unsigned user = 0; user < XUSER_MAX_COUNT; ++user)
                    {
                        if (serving & (1U << user))
                        {
                            MatchUsers(plan, 1U << user, model.m_Product);
                            plan.m_InstanceForUser[user] = pending.m_Instance.guidInstance;
                            plan.m_Reservations |= 1U << user;
                        }
                    }
                }
            }
            else
            {
                // In a complete mixed Raw Input inventory, unclaimed instances
                // can serve the deferred group on DirectInput without guessing
                // which anonymous user belongs to the ordinary interface.
                const bool mixed = model.m_RawProbe == RAW_INPUT_AVAILABLE && model.m_Raw.m_DirectInput && model.m_Raw.m_XInput;
                const bool complete = scan.m_Complete && !model.m_Incomplete &&
                                      model.m_Total == model.m_Raw.m_DirectInput + model.m_Raw.m_XInput;
                const bool retained = mixed && complete && (users & plan.m_Defer) && !serving;
                if (!pending.m_WaitForType && (alias || model.m_Observed.m_CanOpen || retained))
                {
                    pending.m_Action = PENDING_JOYSTICK_OPEN;
                }
            }
        }
    }

    struct XInputSample
    {
        XINPUT_CAPABILITIES m_Caps;
        Win32JoystickPacket m_Packet;
        DWORD               m_Product;
        DWORD               m_User;
        int32_t             m_Slot;
    };

    static void ReadXInput(DWORD user, DirectInputScan& scan, XInputSample& sample)
    {
        Win32JoystickContext& joysticks = g_Win32.m_Joysticks;
        const int32_t slot = FindXInputSlot(user);
        if (slot >= 0 && !scan.m_DeviceChange && !joysticks.m_Devices[slot].m_RetryIdentity)
        {
            return;
        }

        const Win32JoystickDrivers& drivers = joysticks.m_Drivers;
        const uint8_t bit = 1U << user;
        const DWORD capabilities = drivers.m_Capabilities(user, 0, &sample.m_Caps);
        if (capabilities != ERROR_SUCCESS)
        {
            if (capabilities == ERROR_DEVICE_NOT_CONNECTED)
            {
                joysticks.m_DeferredXInputUsers &= ~bit;
            }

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
            const DWORD result = drivers.m_State(user, &state);
            if (result == ERROR_DEVICE_NOT_CONNECTED)
            {
                joysticks.m_DeferredXInputUsers &= ~bit;
                return;
            }

            SetXInputSample(sample.m_Packet, result, state);
        }

        sample.m_User = user;
        sample.m_Slot = slot;
        if (drivers.m_Extended)
        {
            Win32XInputCapabilities ex = {};
            if (drivers.m_Extended(1, user, 0, &ex) == ERROR_SUCCESS && ex.m_Vendor && ex.m_Product)
            {
                sample.m_Product = MAKELONG(ex.m_Vendor, ex.m_Product);
            }
        }

        if (slot >= 0)
        {
            Win32Joystick& device = joysticks.m_Devices[slot];
            const DWORD hardware_id = device.m_Packet.m_XInputHardwareId;
            // Windows can reuse a user index between polls. A subtype change
            // also requires reconnecting when the hardware ID is unavailable.
            const bool replaced = sample.m_Product && hardware_id && sample.m_Product != hardware_id;
            if (!replaced && strcmp(device.m_Name, XInputName(sample.m_Caps)) == 0)
            {
                device.m_RetryIdentity = drivers.m_Extended && !sample.m_Product;
                if (sample.m_Product && !hardware_id)
                {
                    // A late ID can disprove a provisional match. Keep the GUID and mapping chosen at connection.
                    if (device.m_XInputAlias != XINPUT_ALIAS_MATCHED || (device.m_HidProduct && device.m_HidProduct != sample.m_Product))
                    {
                        device.m_XInputAlias = XINPUT_ALIAS_TENTATIVE;
                        device.m_HidProduct = 0;
                        device.m_Instance = GUID();
                    }

                    device.m_Packet.m_XInputHardwareId = sample.m_Product;
                    scan.m_DeviceChange = true;
                }

                return;
            }

            // Ignore the old identity during assignment. Keep its slot and this
            // frame's sample until the replacement has a destination.
            scan.m_ReplacedSlots |= 1U << slot;
            sample.m_Packet = device.m_Packet;
        }

        DM_STATIC_ASSERT(XUSER_MAX_COUNT <= 8, xinput_user_mask_capacity);
        const DWORD previous = joysticks.m_DeferredXInputProducts[user];
        const bool waiting = (joysticks.m_DeferredXInputUsers & bit) && (!sample.m_Product || sample.m_Product == previous);
        scan.m_Unassigned |= bit;
        scan.m_Products[user] = waiting ? previous : sample.m_Product;
        if (!waiting)
        {
            scan.m_NewUsers |= bit;
        }

        if (sample.m_Packet.m_InputLost)
        {
            scan.m_UnreadableUsers |= bit;
        }
    }

    static void SetXInputAlias(Win32Joystick& device, DWORD user, const JoystickHandoff& plan)
    {
        const uint8_t bit = 1U << user;
        if (plan.m_Reservations & bit)
        {
            device.m_Instance = plan.m_InstanceForUser[user];
        }

        device.m_HidProduct = plan.m_MatchedProducts[user];
        device.m_XInputAlias = (plan.m_Recheck & bit) ? XINPUT_ALIAS_TENTATIVE : XINPUT_ALIAS_NONE;
        if (plan.m_Matched & bit)
        {
            device.m_XInputAlias = XINPUT_ALIAS_MATCHED;
        }
    }

    static void ConnectXInput(const XInputSample& sample, int32_t slot, const JoystickHandoff& plan, bool notify)
    {
        Win32JoystickContext& joysticks = g_Win32.m_Joysticks;
        const uint8_t bit = 1U << sample.m_User;
        joysticks.m_DeferredXInputUsers &= ~bit;
        Win32Joystick& device = joysticks.m_Devices[slot];
        SetXInputAlias(device, sample.m_User, plan);
        device.m_Packet = sample.m_Packet;
        device.m_RetryIdentity = joysticks.m_Drivers.m_Extended && !sample.m_Product;
        device.m_User = sample.m_User;
        device.m_Packet.m_XInputHardwareId = sample.m_Product;
        dmStrlCpy(device.m_Name, XInputName(sample.m_Caps), sizeof(device.m_Name));
        if (sample.m_Product)
        {
            HardwareGuid(device.m_Guid, LOWORD(sample.m_Product), HIWORD(sample.m_Product));
        }
        else
        {
            dmSnPrintf(device.m_Guid, sizeof(device.m_Guid), "78696e707574%02x000000000000000000", sample.m_Caps.SubType);
        }

        Connect(slot, notify);
    }

    enum JoystickAction
    {
        SLOT_KEEP,
        SLOT_DISCONNECT,
        SLOT_CHANGE_DRIVER,
        SLOT_REPLACE,
        SLOT_CONNECT_XINPUT,
        SLOT_CONNECT_DIRECTINPUT,
    };

    struct JoystickTransition
    {
        JoystickAction m_Action;
        unsigned       m_Source; // XInput user or index in m_Prepared.
    };

    static void AssignFreeSlot(JoystickTransition* slots, uint16_t& occupied, JoystickAction action, unsigned source)
    {
        for (unsigned i = 0; i < DM_ARRAY_SIZE(g_Win32.m_Joysticks.m_Devices); ++i)
        {
            if (!(occupied & (1U << i)))
            {
                occupied |= 1U << i;
                slots[i] = { action, source };
                return;
            }
        }
    }

    // Decide the final owner of every slot from the same snapshot. A handoff
    // takes priority over reuse of the previous owner's XInput user index.
    static void AssignSlots(const Win32JoystickContext& joysticks, const DirectInputScan& scan, const JoystickHandoff& plan,
                            const XInputSample* samples, unsigned ordinary, bool recheck, JoystickTransition* slots)
    {
        uint16_t occupied = 0;
        uint16_t released = 0;
        for (unsigned i = 0; i < DM_ARRAY_SIZE(joysticks.m_Devices); ++i)
        {
            const Win32Joystick& device = joysticks.m_Devices[i];
            if (!device.m_Connected)
            {
                continue;
            }

            const uint16_t bit = 1U << i;
            if (scan.m_ReplacedSlots & bit)
            {
                slots[i].m_Action = SLOT_DISCONNECT;
                continue;
            }

            occupied |= bit;
            if ((plan.m_Release & bit) || (!device.m_Direct && (plan.m_Defer & (1U << device.m_User))))
            {
                slots[i].m_Action = SLOT_DISCONNECT;
                released |= bit;
            }
        }

        uint8_t newcomers = scan.m_Unassigned & ~plan.m_Defer;
        for (unsigned user = 0; user < XUSER_MAX_COUNT; ++user)
        {
            const uint16_t transfer = plan.m_SlotForUser[user];
            if (transfer)
            {
                for (unsigned i = 0; i < DM_ARRAY_SIZE(joysticks.m_Devices); ++i)
                {
                    if (transfer & (1U << i))
                    {
                        slots[i] = { (plan.m_Continuous & transfer) ? SLOT_CHANGE_DRIVER : SLOT_REPLACE, user };
                        break;
                    }
                }

                released &= ~transfer;
                newcomers &= ~(1U << user);
            }
            else if ((newcomers & (1U << user)) && samples[user].m_Slot >= 0)
            {
                const int32_t slot = samples[user].m_Slot;
                slots[slot] = { SLOT_REPLACE, user };
                occupied |= 1U << slot;
                newcomers &= ~(1U << user);
            }
        }

        // Ordinary handles found during a recheck cannot use slots awaiting a disconnect.
        const unsigned before = recheck ? ordinary : 0;
        for (unsigned i = 0; i < before; ++i)
        {
            AssignFreeSlot(slots, occupied, SLOT_CONNECT_DIRECTINPUT, i);
        }

        occupied &= ~released;
        for (unsigned user = 0; user < XUSER_MAX_COUNT; ++user)
        {
            if (newcomers & (1U << user))
            {
                AssignFreeSlot(slots, occupied, SLOT_CONNECT_XINPUT, user);
            }
        }

        // At startup a validated fallback gets first choice over ordinary handles.
        const unsigned first = scan.m_Startup && plan.m_Defer ? ordinary : before;
        for (unsigned i = first; i < scan.m_Prepared.Size(); ++i)
        {
            AssignFreeSlot(slots, occupied, SLOT_CONNECT_DIRECTINPUT, i);
        }

        for (unsigned i = before; i < first; ++i)
        {
            AssignFreeSlot(slots, occupied, SLOT_CONNECT_DIRECTINPUT, i);
        }
    }

    static void ApplySlots(DirectInputScan& scan, const JoystickHandoff& plan, const JoystickTransition* slots, const XInputSample* samples)
    {
        Win32JoystickContext& joysticks = g_Win32.m_Joysticks;
        for (unsigned user = 0; user < XUSER_MAX_COUNT; ++user)
        {
            if (plan.m_Defer & (1U << user))
            {
                joysticks.m_DeferredXInputUsers |= 1U << user;
                joysticks.m_DeferredXInputProducts[user] = scan.m_Products[user];
            }
        }

        // Retire stale identities and publish silent driver changes before a
        // callback can see this frame's sample together with the old GUID.
        uint16_t disconnected = 0;
        for (unsigned i = 0; i < DM_ARRAY_SIZE(joysticks.m_Devices); ++i)
        {
            Win32Joystick& device = joysticks.m_Devices[i];
            if (!device.m_Connected)
            {
                continue;
            }

            const JoystickTransition& slot = slots[i];
            if (slot.m_Action == SLOT_KEEP)
            {
                if (!device.m_Direct)
                {
                    SetXInputAlias(device, device.m_User, plan);
                }

                continue;
            }

            const GUID instance = device.m_Direct ? device.m_Instance : GUID();
            Disconnect(i, false);
            if (slot.m_Action == SLOT_CHANGE_DRIVER || slot.m_Action == SLOT_REPLACE)
            {
                device.m_Instance = instance;
            }

            if (slot.m_Action == SLOT_CHANGE_DRIVER)
            {
                ConnectXInput(samples[slot.m_Source], i, plan, false);
            }
            else
            {
                disconnected |= 1U << i;
            }
        }

        // A callback can queue another scan. Confirmed replacements still get
        // their first sample, with a disconnect before each new connection.
        for (unsigned i = 0; i < DM_ARRAY_SIZE(joysticks.m_Devices); ++i)
        {
            if (disconnected & (1U << i))
            {
                Win32NotifyGamepad(i, WINDOW_GAMEPAD_EVENT_DISCONNECTED);
                if (slots[i].m_Action == SLOT_REPLACE)
                {
                    ConnectXInput(samples[slots[i].m_Source], i, plan, true);
                }
            }
        }

        // Only unrelated arrivals can wait for a fresh scan.
        for (unsigned i = 0; i < DM_ARRAY_SIZE(joysticks.m_Devices) && !joysticks.m_Rescan; ++i)
        {
            const JoystickTransition& slot = slots[i];
            if (slot.m_Action == SLOT_CONNECT_XINPUT)
            {
                ConnectXInput(samples[slot.m_Source], i, plan, true);
            }
            else if (slot.m_Action == SLOT_CONNECT_DIRECTINPUT)
            {
                Win32Joystick& prepared = scan.m_Prepared[slot.m_Source];
                joysticks.m_Devices[i] = prepared;
                prepared.m_Direct = 0;
                Connect(i, true);
            }
        }

        for (unsigned i = 0; i < scan.m_Prepared.Size(); ++i)
        {
            if (scan.m_Prepared[i].m_Direct)
            {
                ReleaseJoystick(scan.m_Prepared[i]);
                joysticks.m_EnumerationRetries = ENUMERATION_RETRIES;
            }
        }
    }

    static void DiscoverJoysticks(bool rescan, bool retry_due, bool startup)
    {
        Win32JoystickContext& joysticks = g_Win32.m_Joysticks;
        DirectInputScan scan = {};
        scan.m_Startup = startup;
        scan.m_RetryDue = retry_due;
        scan.m_DeviceChange = rescan;
        XInputSample samples[XUSER_MAX_COUNT] = {};
        JoystickHandoff plan = {};
        bool recheck = false;
        if (joysticks.m_Drivers.m_State)
        {
            for (DWORD i = 0; i < XUSER_MAX_COUNT; ++i)
            {
                ReadXInput(i, scan, samples[i]);
            }

            if (joysticks.m_Rescan)
            {
                return;
            }

            scan.m_DeviceChange |= scan.m_ReplacedSlots != 0;
            CollectXInputUsers(scan, plan);
            recheck = RecheckHidInterfaces(scan);
        }

        // Filtered instances have no live handle to probe. A timer-only arrival
        // can rule out the last possible owner. Give XInput its usual first choice.
        const bool capacity_changed = joysticks.m_FilteredHid && scan.m_NewUsers && scan.m_Identified == (1U << XUSER_MAX_COUNT) - 1;
        const bool enumerate = joysticks.m_Drivers.m_Direct &&
                               (recheck || capacity_changed || scan.m_DeviceChange || (DirectInputPending() && FreeIndex() >= 0));
        if (enumerate)
        {
            ScanDirectInput(scan);
        }

        CollectPlayers(scan, enumerate, plan);
        PlanHandoffs(scan, plan, !rescan);

        // A failed enumeration cannot justify taking a working user
        // offline. Keep new users eligible for the scheduled retry.
        if (enumerate && !scan.m_Complete)
        {
            plan.m_Defer &= scan.m_Unassigned;
        }

        PlanPendingDevices(scan, plan);
        const unsigned ordinary = scan.m_Prepared.Size();
        const uint8_t failed_fallbacks = PreparePendingDevices(scan);
        plan.m_Defer &= ~failed_fallbacks;
        JoystickTransition slots[DM_ARRAY_SIZE(joysticks.m_Devices)] = {};
        AssignSlots(joysticks, scan, plan, samples, ordinary, recheck, slots);
        ApplySlots(scan, plan, slots, samples);
        if (enumerate)
        {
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

        const bool startup = !joysticks.m_Initialized;
        if (startup)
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

            DiscoverJoysticks(rescan, pending && elapsed, startup);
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
