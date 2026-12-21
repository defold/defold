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

        dmPlatform::Win32JoystickIdentity identity = {};
        if (!dmPlatform::Win32GetRawInputIdentity(guid.m_Vendor, guid.m_Product, &identity))
        {
            return false;
        }

        uint16_t crc = 0;
        if (identity.m_Manufacturer[0])
        {
            crc = UpdateCRC16(crc, identity.m_Manufacturer);
            crc = UpdateCRC16(crc, " ");
        }

        crc = UpdateCRC16(crc, identity.m_ProductName);

        device->m_AutomaticGuid = guid;
        device->m_AutomaticGuid.m_CRC16 = crc;
        device->m_AutomaticGuid.m_Version = identity.m_Version;
        device->m_AutomaticGuid.m_DriverSignature = 'r';
        device->m_AutomaticGuid.m_DriverData = 0;
        CopyAutomaticGamepadName(identity.m_ProductName, device->m_AutomaticName);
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
        device->m_Gamepad->m_LayoutLegacy = true;
        ClearWin32GamepadControls(device);
    }

    static void RemapGamepadButtons(PlatformGamepadDevice* device, const uint8_t* buttons, uint8_t* buttons_remapped)
    {
        Gamepad* gamepad = device->m_Gamepad;
        uint32_t hats_button_count = gamepad->m_HatCount * 4;
        if (!gamepad->m_LayoutLegacy)
        {
            if (device->m_IsXInput)
            {
                // Both gdc and GAMEPAD_RAW always see the same order, independent of the selected mapping.
                for (uint32_t i = 0; i < DM_ARRAY_SIZE(XINPUT_BUTTON_MAP); ++i)
                {
                    buttons_remapped[XINPUT_BUTTON_MAP[i]] = buttons[i];
                }

                // The appended hat directions must not overlap Guide and Capture.
                gamepad->m_ButtonCount = GAMEPAD_MAPPED_BUTTON_COUNT;
            }
            else
            {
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
            return GAMEPAD_MAPPING_SUPPORT_AUTOMATIC | GAMEPAD_MAPPING_SUPPORT_XINPUT;
        }

        const dmPlatform::Win32JoystickPacket* sample = dmPlatform::GetWin32JoystickPacket(device->m_Id);
        return sample && sample->m_HasCombinedTriggerAxis ? GAMEPAD_MAPPING_SUPPORT_COMBINED_TRIGGERS : GAMEPAD_MAPPING_SUPPORT_NONE;
    }

    void SetPlatformGamepadMapping(HContext, PlatformGamepadDevice*, const char*)
    {
    }

}
