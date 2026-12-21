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

#include "hid_gamepad_driver_platform.h"
#include "hid_native_private.h"

#include <string.h>
#include <platform/platform_window_win32.h>
#include <dlib/dstrings.h>
#include <dlib/math.h>
#include <dlib/static_assert.h>

namespace dmHID
{
    typedef BOOLEAN (WINAPI* HidDGetStringFn)(HANDLE device, PVOID buffer, ULONG buffer_length);

    static struct Win32GamepadDriverContext
    {
        HidDGetStringFn m_HidDGetManufacturerString;
        HidDGetStringFn m_HidDGetProductString;
        uint8_t         m_HidFunctionsResolved : 1;
    } g_Win32GamepadDriverContext;

    static uint16_t CRC16ForByte(uint8_t value)
    {
        uint16_t crc = value;
        for (uint32_t i = 0; i < 8; ++i)
        {
            crc = (uint16_t) ((crc & 1) ? (crc >> 1) ^ 0xa001 : crc >> 1);
        }

        return crc;
    }

    static uint16_t UpdateCRC16(uint16_t crc, const char* string)
    {
        while (string && *string)
        {
            crc = (uint16_t) (CRC16ForByte((uint8_t) crc ^ (uint8_t) *string++) ^ (crc >> 8));
        }

        return crc;
    }

    static void CopyAutomaticGamepadName(const char* product_name, char name[MAX_GAMEPAD_NAME_LENGTH])
    {
        static const char* prefix = "Controller (";
        const size_t prefix_length = strlen(prefix);
        const size_t product_length = strlen(product_name);
        if (product_length > prefix_length &&
            strncmp(product_name, prefix, prefix_length) == 0 &&
            product_name[product_length - 1] == ')')
        {
            dmSnPrintf(name, MAX_GAMEPAD_NAME_LENGTH, "%.*s",
                       (int) (product_length - prefix_length - 1), product_name + prefix_length);
            return;
        }

        dmStrlCpy(name, product_name, MAX_GAMEPAD_NAME_LENGTH);
    }

    static bool ConvertWideStringToUTF8(const wchar_t* source, char* destination, uint32_t destination_size)
    {
        if (!source || !source[0] || destination_size == 0)
        {
            return false;
        }

        return WideCharToMultiByte(CP_UTF8, 0, source, -1, destination, destination_size, 0, 0) > 0;
    }

    static void ResolveHidFunctions()
    {
        Win32GamepadDriverContext& driver = g_Win32GamepadDriverContext;
        if (driver.m_HidFunctionsResolved)
        {
            return;
        }

        driver.m_HidFunctionsResolved = true;
        HMODULE hid_module = LoadLibraryW(L"hid.dll");
        if (!hid_module)
        {
            return;
        }

        driver.m_HidDGetManufacturerString = (HidDGetStringFn) GetProcAddress(hid_module, "HidD_GetManufacturerString");
        driver.m_HidDGetProductString = (HidDGetStringFn) GetProcAddress(hid_module, "HidD_GetProductString");
    }

    static bool GetRawInputDeviceIdentity(uint16_t vendor, uint16_t product, uint16_t* version,
                                          char manufacturer[128], char product_name[MAX_GAMEPAD_NAME_LENGTH])
    {
        ResolveHidFunctions();
        const Win32GamepadDriverContext& driver = g_Win32GamepadDriverContext;
        if (!driver.m_HidDGetManufacturerString || !driver.m_HidDGetProductString)
        {
            return false;
        }

        UINT device_count = 0;
        if (GetRawInputDeviceList(0, &device_count, sizeof(RAWINPUTDEVICELIST)) == (UINT) -1 || device_count == 0)
        {
            return false;
        }

        RAWINPUTDEVICELIST* devices = new RAWINPUTDEVICELIST[device_count];
        // The list can shrink between calls. device_count is the capacity on success.
        UINT count = GetRawInputDeviceList(devices, &device_count, sizeof(RAWINPUTDEVICELIST));
        if (count == (UINT) -1)
        {
            delete[] devices;
            return false;
        }

        bool found = false;
        for (UINT i = 0; i < count && !found; ++i)
        {
            if (devices[i].dwType != RIM_TYPEHID)
            {
                continue;
            }

            RID_DEVICE_INFO device_info = {};
            device_info.cbSize = sizeof(device_info);
            UINT info_size = sizeof(device_info);
            if (GetRawInputDeviceInfoW(devices[i].hDevice, RIDI_DEVICEINFO, &device_info, &info_size) == (UINT) -1 ||
                device_info.hid.dwVendorId != vendor || device_info.hid.dwProductId != product ||
                device_info.hid.usUsagePage != 0x01 || device_info.hid.usUsage != 0x05)
            {
                continue;
            }

            wchar_t device_path[1024];
            UINT path_size = sizeof(device_path) / sizeof(device_path[0]);
            if (GetRawInputDeviceInfoW(devices[i].hDevice, RIDI_DEVICENAME, device_path, &path_size) == (UINT) -1 ||
                !dmPlatform::Win32IsXInputDevicePath(device_path))
            {
                continue;
            }

            HANDLE device = CreateFileW(device_path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
                                        0, OPEN_EXISTING, 0, 0);
            if (device == INVALID_HANDLE_VALUE)
            {
                continue;
            }

            wchar_t wide_string[128] = {};
            if (driver.m_HidDGetManufacturerString(device, wide_string, sizeof(wide_string)))
            {
                ConvertWideStringToUTF8(wide_string, manufacturer, 128);
            }

            wide_string[0] = 0;
            if (driver.m_HidDGetProductString(device, wide_string, sizeof(wide_string)))
            {
                ConvertWideStringToUTF8(wide_string, product_name, MAX_GAMEPAD_NAME_LENGTH);
            }

            CloseHandle(device);
            *version = (uint16_t) device_info.hid.dwVersionNumber;
            found = product_name[0] != 0;
        }

        delete[] devices;
        return found;
    }

    static bool GetPacketGuid(PlatformGamepadDevice* device, GamepadGuid* guid)
    {
        const dmPlatform::Win32JoystickPacket* sample = dmPlatform::GetWin32JoystickPacket(device->m_Id);
        if (sample && sample->m_XInputHardwareId)
        {
            // Report late hardware IDs to HID without changing the active binding.
            *guid = GamepadGuid();
            guid->m_Bus = 0x0003; // SDL USB bus, matching the native hardware GUID.
            guid->m_Vendor = LOWORD(sample->m_XInputHardwareId);
            guid->m_Product = HIWORD(sample->m_XInputHardwareId);
            return true;
        }

        return sample && ParseGamepadGuid(sample->m_Guid, guid);
    }

    // Keep the SDL RawInput GUID for diagnostics when XInput supplies the live packet.
    static bool EnsureAutomaticXInputIdentity(PlatformGamepadDevice* device)
    {
        if (device->m_HasAutomaticIdentity)
        {
            return true;
        }

        if (!device->m_IsXInput)
        {
            return false;
        }

        GamepadGuid guid = {};
        if (!GetPacketGuid(device, &guid) || guid.m_Vendor == 0 || guid.m_Product == 0)
        {
            return false;
        }

        char manufacturer[128] = {};
        char product_name[MAX_GAMEPAD_NAME_LENGTH] = {};
        uint16_t version = guid.m_Version;
        if (!GetRawInputDeviceIdentity(guid.m_Vendor, guid.m_Product, &version, manufacturer, product_name))
        {
            return false;
        }

        uint16_t crc = 0;
        if (manufacturer[0])
        {
            crc = UpdateCRC16(crc, manufacturer);
            crc = UpdateCRC16(crc, " ");
        }

        crc = UpdateCRC16(crc, product_name);

        device->m_AutomaticGuid = guid;
        device->m_AutomaticGuid.m_CRC16 = crc;
        device->m_AutomaticGuid.m_Version = version;
        device->m_AutomaticGuid.m_DriverSignature = 'r';
        device->m_AutomaticGuid.m_DriverData = 0;
        CopyAutomaticGamepadName(product_name, device->m_AutomaticName);
        device->m_HasAutomaticIdentity = true;
        return true;
    }

    static void ClearWin32GamepadControls(PlatformGamepadDevice* device)
    {
        Gamepad* gamepad = device->m_Gamepad;
        gamepad->m_AxisCount = 0;
        gamepad->m_HatCount = 0;
        gamepad->m_ButtonCount = 0;
        GamepadPacket& packet = gamepad->m_Packet;
        packet.m_InputLost = false;
        memset(packet.m_Axis, 0, sizeof(packet.m_Axis));
        if (device->m_IsXInput)
        {
            // Both XInput layouts map a released trigger from -1 to zero.
            packet.m_Axis[GAMEPAD_MAPPED_AXIS_LEFT_TRIGGER] = -1.0f;
            packet.m_Axis[GAMEPAD_MAPPED_AXIS_RIGHT_TRIGGER] = -1.0f;
        }

        memset(packet.m_Hat, 0, sizeof(packet.m_Hat));
        memset(packet.m_Buttons, 0, sizeof(packet.m_Buttons));
    }

    void ConfigurePlatformGamepad(PlatformGamepadDevice* device)
    {
        // A reused slot may switch drivers. Reset it before the connection callback selects a mapping.
        const dmPlatform::Win32JoystickPacket* sample = dmPlatform::GetWin32JoystickPacket(device->m_Id);
        device->m_IsXInput = sample && sample->m_IsXInput;
        device->m_HasAutomaticIdentity = false;
        device->m_UseNativeButtons = false;
        device->m_Gamepad->m_LayoutLegacy = true;
        ClearWin32GamepadControls(device);
    }

    static void RemapGamepadButtons(PlatformGamepadDevice* device, const uint8_t* buttons, uint8_t* buttons_remapped)
    {
        Gamepad* gamepad = device->m_Gamepad;
        uint32_t hats_button_count = gamepad->m_HatCount * 4;
        if (!gamepad->m_LayoutLegacy)
        {
            if (device->m_IsXInput && !device->m_UseNativeButtons)
            {
                // The Windows backend reports face buttons, shoulders, back, start, then stick clicks.
                // Automatic mappings use the SDL order declared by GamepadMappedButton.
                buttons_remapped[GAMEPAD_MAPPED_BUTTON_A]              = buttons[0];
                buttons_remapped[GAMEPAD_MAPPED_BUTTON_B]              = buttons[1];
                buttons_remapped[GAMEPAD_MAPPED_BUTTON_X]              = buttons[2];
                buttons_remapped[GAMEPAD_MAPPED_BUTTON_Y]              = buttons[3];
                buttons_remapped[GAMEPAD_MAPPED_BUTTON_BACK]           = buttons[6];
                buttons_remapped[GAMEPAD_MAPPED_BUTTON_START]          = buttons[7];
                buttons_remapped[GAMEPAD_MAPPED_BUTTON_LEFT_THUMB]     = buttons[8];
                buttons_remapped[GAMEPAD_MAPPED_BUTTON_RIGHT_THUMB]    = buttons[9];
                buttons_remapped[GAMEPAD_MAPPED_BUTTON_LEFT_SHOULDER]  = buttons[4];
                buttons_remapped[GAMEPAD_MAPPED_BUTTON_RIGHT_SHOULDER] = buttons[5];

                // The ten XInput buttons are followed by hat directions. Leave Guide and Capture clear.
                gamepad->m_ButtonCount = GAMEPAD_MAPPED_BUTTON_COUNT;
            }
            else
            {
                if (device->m_IsXInput)
                {
                    // Database mappings read the D-pad from the hat. Appended directions overlap Guide at b10.
                    gamepad->m_ButtonCount -= hats_button_count;
                }

                memcpy(buttons_remapped, buttons, gamepad->m_ButtonCount);
            }

            return;
        }

        // Legacy Windows bindings reserve four buttons per hat before the physical buttons.
        DM_STATIC_ASSERT(MAX_GAMEPAD_HAT_COUNT * 4 <= MAX_GAMEPAD_BUTTON_COUNT, legacy_hat_buttons_must_fit);
        uint8_t* buttons_remapped_start = buttons_remapped + hats_button_count;

        if (device->m_IsXInput)
        {
            // Legacy bindings read button i from bit i of XINPUT_GAMEPAD::wButtons.
            gamepad->m_ButtonCount = 16;

            // DecodeWin32XInput packs ten buttons first, then appends the four D-pad directions.
            //
            // wButtons flag                 Mask     Packet index   Legacy index
            // XINPUT_GAMEPAD_DPAD_UP        0x0001       10              0
            // XINPUT_GAMEPAD_DPAD_DOWN      0x0002       12              1
            // XINPUT_GAMEPAD_DPAD_LEFT      0x0004       13              2
            // XINPUT_GAMEPAD_DPAD_RIGHT     0x0008       11              3
            // XINPUT_GAMEPAD_START          0x0010        7              4
            // XINPUT_GAMEPAD_BACK           0x0020        6              5
            // XINPUT_GAMEPAD_LEFT_THUMB     0x0040        8              6
            // XINPUT_GAMEPAD_RIGHT_THUMB    0x0080        9              7
            // XINPUT_GAMEPAD_LEFT_SHOULDER  0x0100        4              8
            // XINPUT_GAMEPAD_RIGHT_SHOULDER 0x0200        5              9
            // Reserved                      0x0400        -             10
            // Reserved                      0x0800        -             11
            // XINPUT_GAMEPAD_A              0x1000        0             12
            // XINPUT_GAMEPAD_B              0x2000        1             13
            // XINPUT_GAMEPAD_X              0x4000        2             14
            // XINPUT_GAMEPAD_Y              0x8000        3             15
            //
            // The hat loop below fills legacy indices 0 through 3. buttons_remapped_start
            // points at legacy index 4, so Start (packet index 7) goes at offset 0.

            buttons_remapped_start[0]  = buttons[7];
            buttons_remapped_start[1]  = buttons[6];
            buttons_remapped_start[2]  = buttons[8];
            buttons_remapped_start[3]  = buttons[9];
            buttons_remapped_start[4]  = buttons[4];
            buttons_remapped_start[5]  = buttons[5];
            // Offsets 6 and 7 correspond to the two reserved bits.
            buttons_remapped_start[8]  = buttons[0];
            buttons_remapped_start[9]  = buttons[1];
            buttons_remapped_start[10] = buttons[2];
            buttons_remapped_start[11] = buttons[3];
        }
        else
        {
            // The count includes the hat buttons and is already limited to the HID packet capacity.
            uint32_t physical_count = gamepad->m_ButtonCount - hats_button_count;
            memcpy(buttons_remapped_start, buttons, physical_count);
        }

        // Appended directions may have been truncated. Read the original mask in legacy order.
        for (uint32_t i = 0; i < gamepad->m_HatCount; ++i)
        {
            uint8_t hat = gamepad->m_Packet.m_Hat[i];
            uint32_t hat_base = i * 4;
            buttons_remapped[hat_base + 0] = (hat & 1) != 0; // Up
            buttons_remapped[hat_base + 1] = (hat & 4) != 0; // Down
            buttons_remapped[hat_base + 2] = (hat & 8) != 0; // Left
            buttons_remapped[hat_base + 3] = (hat & 2) != 0; // Right
        }
    }

    void UpdatePlatformGamepad(HContext, PlatformGamepadDevice* device, uint8_t* buttons)
    {
        Gamepad* gamepad = device->m_Gamepad;
        GamepadPacket& packet = gamepad->m_Packet;
        // PollEvents sampled each device. A second read could disconnect it between the hat and button queries.
        const dmPlatform::Win32JoystickPacket* sample = dmPlatform::GetWin32JoystickPacket(device->m_Id);
        if (!sample || sample->m_ButtonCount < sample->m_HatCount * 4)
        {
            // Preserve the connection events until the application consumes the packet.
            ClearWin32GamepadControls(device);
            return;
        }

        DM_STATIC_ASSERT(sizeof(packet.m_Axis) >= sizeof(sample->m_Axes), win32_axes_must_fit);
        DM_STATIC_ASSERT(sizeof(packet.m_Hat) >= sizeof(sample->m_Hats), win32_hats_must_fit);
        packet.m_InputLost = sample->m_InputLost;
        gamepad->m_AxisCount = sample->m_AxisCount;
        gamepad->m_HatCount = sample->m_HatCount;
        gamepad->m_ButtonCount = dmMath::Min((uint32_t)sample->m_ButtonCount, MAX_GAMEPAD_BUTTON_COUNT);
        memcpy(packet.m_Axis, sample->m_Axes, sizeof(sample->m_Axes));
        memcpy(packet.m_Hat, sample->m_Hats, sizeof(sample->m_Hats));
        RemapGamepadButtons(device, sample->m_Buttons, buttons);
        if (gamepad->m_LayoutLegacy && device->m_IsXInput)
        {
            // Legacy XInput bindings use positive Y for up on both sticks.
            packet.m_Axis[1] *= -1.0f;
            packet.m_Axis[3] *= -1.0f;
        }
    }

    const char* GetPlatformGamepadName(HContext, PlatformGamepadDevice* device)
    {
        if (EnsureAutomaticXInputIdentity(device))
        {
            return device->m_AutomaticName;
        }

        const dmPlatform::Win32JoystickPacket* sample = dmPlatform::GetWin32JoystickPacket(device->m_Id);
        return sample ? sample->m_Name : 0;
    }

    bool GetPlatformGamepadGuid(HContext, PlatformGamepadDevice* device, GamepadGuid* guid)
    {
        if (EnsureAutomaticXInputIdentity(device))
        {
            *guid = device->m_AutomaticGuid;
            return true;
        }

        return GetPacketGuid(device, guid);
    }

    uint32_t GetPlatformGamepadMappingSupport(HContext, PlatformGamepadDevice* device)
    {
        if (device->m_IsXInput)
        {
            return GAMEPAD_MAPPING_SUPPORT_AUTOMATIC | GAMEPAD_MAPPING_SUPPORT_SELECTABLE_BUTTON_ORDER;
        }

        const dmPlatform::Win32JoystickPacket* sample = dmPlatform::GetWin32JoystickPacket(device->m_Id);
        return sample && sample->m_HasCombinedTriggerAxis ? GAMEPAD_MAPPING_SUPPORT_COMBINED_TRIGGERS : GAMEPAD_MAPPING_SUPPORT_NONE;
    }

    void SetPlatformGamepadMapping(HContext, PlatformGamepadDevice* device, const char* mapping)
    {
        // Input requests the automatic order for gdc recordings, even when they have a hardware GUID.
        device->m_UseNativeButtons = mapping && mapping[0];
    }

}
