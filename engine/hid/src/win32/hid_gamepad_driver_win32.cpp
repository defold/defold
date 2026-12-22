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

#include <stdlib.h>
#include <string.h>
#include <platform/platform_window_win32.h>
#include <dlib/dstrings.h>
#include <dlib/math.h>
#include <dlib/static_assert.h>

namespace dmHID
{
    // Convert a button index from the Windows XInput packet to the stable HID packet.
    static const uint8_t XINPUT_BUTTON_MAP[] = {
        GAMEPAD_MAPPED_BUTTON_A, GAMEPAD_MAPPED_BUTTON_B, GAMEPAD_MAPPED_BUTTON_X, GAMEPAD_MAPPED_BUTTON_Y,
        GAMEPAD_MAPPED_BUTTON_LEFT_SHOULDER, GAMEPAD_MAPPED_BUTTON_RIGHT_SHOULDER,
        GAMEPAD_MAPPED_BUTTON_BACK, GAMEPAD_MAPPED_BUTTON_START,
        GAMEPAD_MAPPED_BUTTON_LEFT_THUMB, GAMEPAD_MAPPED_BUTTON_RIGHT_THUMB,
    };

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

    enum WindowsAxes
    {
        AXES_PHYSICAL,
        AXES_SHARED_Z,
        AXES_SDL,
        AXES_HID,
        AXES_NORMALIZED,
        AXES_INCOMPATIBLE,
    };

    struct WindowsMapping
    {
        WindowsAxes m_Axes;
        bool        m_RecordedButtons;
        bool        m_UnsupportedButton;
    };

    static bool IsBinding(const char* value, const char* binding)
    {
        return value && dmStrCaseCmp(value, binding) == 0;
    }

    static bool IsBinding(const char* value, const char* first, const char* second)
    {
        return IsBinding(value, first) || IsBinding(value, second);
    }

    // Read the source once when selecting a GUID row. Previous Bob builds
    // normalized some rows without storing that decision in the asset.
    static WindowsMapping ReadWindowsMapping(const GamepadGuid& guid, GamepadMappingLayout layout, const char* mapping)
    {
        WindowsMapping result = {};
        static const uint8_t xinput_guid[sizeof(GamepadGuid)] = { 'x', 'i', 'n', 'p', 'u', 't', 1 };
        if (layout == GAMEPAD_LAYOUT_XINPUT ||
            (layout == GAMEPAD_LAYOUT_UNSPECIFIED && memcmp(&guid, xinput_guid, sizeof(xinput_guid)) == 0))
        {
            result.m_Axes = AXES_NORMALIZED;
            return result;
        }

        const char* controls = strchr(mapping + MAX_GAMEPAD_GUID_LENGTH + 1, ',');
        if (!controls)
        {
            return result;
        }

        enum Field
        {
            A, B, LX, LY, RX, RY, LT, RT, BACK, START, LEFT_SHOULDER, RIGHT_SHOULDER,
            X, Y, LEFT_STICK, RIGHT_STICK, UP, DOWN, LEFT, RIGHT, COUNT
        };
        static const char* names[] = { "a", "b", "leftx", "lefty", "rightx", "righty", "lefttrigger", "righttrigger",
                                       "back", "start", "leftshoulder", "rightshoulder", "x", "y", "leftstick", "rightstick",
                                       "dpup", "dpdown", "dpleft", "dpright" };
        DM_STATIC_ASSERT(DM_ARRAY_SIZE(names) == COUNT, win32_mapping_fields);
        // Old Bob checked these six sources before normalizing a Microsoft row.
        static const char* original[] = { "b0", "b1", "a0", "a1", "a3", "a4" };
        DM_STATIC_ASSERT(DM_ARRAY_SIZE(original) == RY + 1, win32_original_fields);
        uint32_t original_fields = 0;
        bool stick_on_axis2 = false;
        bool stick_on_axis4 = false;
        bool stick_on_axis5 = false;
        const char* values[COUNT] = {};
        bool half[COUNT] = {};
        char* source = strdup(controls + 1);
        char* cursor = 0;
        for (char* field = dmStrTok(source, ",", &cursor); field; field = dmStrTok(0, ",", &cursor))
        {
            char* value = strchr(field, ':');
            if (!value)
            {
                continue;
            }

            *value++ = 0;
            dmStrTrim(field, strlen(field) + 1, field);
            dmStrTrim(value, strlen(value) + 1, value);
            const bool directional = *field == '+' || *field == '-';
            for (unsigned i = 0; i < COUNT; ++i)
            {
                if (dmStrCaseCmp(field + directional, names[i]) != 0)
                {
                    continue;
                }

                half[i] = *value == '+' || *value == '-';
                value += half[i];
                // An inverted axis was not an exact match for old Bob.
                if (i < DM_ARRAY_SIZE(original) && !directional && IsBinding(value, original[i]))
                {
                    original_fields |= 1U << i;
                }

                // Inversion and direction are already in the compiled modifiers.
                size_t length = strlen(value);
                if (length && value[length - 1] == '~')
                {
                    value[length - 1] = 0;
                }

                values[i] = value;
                if (i >= LX && i <= RY)
                {
                    stick_on_axis2 |= IsBinding(value, "a2");
                    stick_on_axis4 |= IsBinding(value, "a4");
                    stick_on_axis5 |= IsBinding(value, "a5");
                }

                if ((*value == 'b' || *value == 'B') && strtoul(value + 1, 0, 10) >= DM_ARRAY_SIZE(XINPUT_BUTTON_MAP))
                {
                    // Several SDL rows reserve a slot for Guide between Start and the stick clicks.
                    result.m_UnsupportedButton = true;
                }

                break;
            }
        }

        // Old gdc recordings predate defold:hid. A single reassigned button
        // does not change the order of the rest of the packet.
        const bool menu = IsBinding(values[BACK], "b4", "b5") && IsBinding(values[START], "b4", "b5");
        const bool shoulders = IsBinding(values[LEFT_SHOULDER], "b8", "b9") && IsBinding(values[RIGHT_SHOULDER], "b8", "b9");
        result.m_RecordedButtons = layout == GAMEPAD_LAYOUT_HID || menu || shoulders;
        // gdc can skip individual controls. Test the axes that are actually present.
        const bool shared_z = (half[LT] || half[RT]) &&
                              (!values[LT] || (half[LT] && IsBinding(values[LT], "a2"))) &&
                              (!values[RT] || (half[RT] && IsBinding(values[RT], "a2")));
        const bool left = IsBinding(values[LT], "a2") && !half[LT];
        const bool right = IsBinding(values[RT], "a5") && !half[RT];
        if (layout == GAMEPAD_LAYOUT_UNSPECIFIED && guid.m_Vendor == 0x045e && original_fields == (1U << DM_ARRAY_SIZE(original)) - 1)
        {
            result.m_Axes = AXES_NORMALIZED;
        }
        else if (shared_z || (layout == GAMEPAD_LAYOUT_HID && stick_on_axis4))
        {
            // The fifth axis is a stick on DirectInput and a trigger on XInput.
            result.m_Axes = AXES_SHARED_Z;
        }
        else if (layout == GAMEPAD_LAYOUT_HID)
        {
            if (IsBinding(values[LT], "a4", "a5") || IsBinding(values[RT], "a4", "a5") || stick_on_axis2)
            {
                result.m_Axes = AXES_HID;
            }
        }
        else if (IsBinding(values[LT], "a4") && (!values[RT] || right) && !stick_on_axis4 && !stick_on_axis5)
        {
            result.m_Axes = AXES_HID;
        }
        else if ((left || right) && (!values[LT] || left) && (!values[RT] || right) && !stick_on_axis2 && !stick_on_axis5)
        {
            // SDL puts LT before the right stick. A trigger-only row has no stick entries to inspect.
            result.m_Axes = AXES_SDL;
        }
        else if (!result.m_RecordedButtons && guid.m_DriverSignature != 'r' && (stick_on_axis4 || stick_on_axis5 || values[LT] || values[RT]))
        {
            // Other physical layouts can bind both triggers to one unsigned axis,
            // or put a trigger on the same axis as a stick.
            result.m_Axes = AXES_INCOMPATIBLE;
        }

        free(source);
        return result;
    }

    static void MapXInputButtons(GamepadPacket* packet)
    {
        // The raw packet stays in HID order for gdc and GAMEPAD_RAW.
        const uint32_t buttons = packet->m_Buttons[0];
        packet->m_Buttons[0] &= ~((1U << DM_ARRAY_SIZE(XINPUT_BUTTON_MAP)) - 1);
        for (unsigned i = 0; i < DM_ARRAY_SIZE(XINPUT_BUTTON_MAP); ++i)
        {
            if (buttons & (1U << XINPUT_BUTTON_MAP[i]))
            {
                packet->m_Buttons[0] |= 1U << i;
            }
        }
    }

    static void MapSdlAxes(GamepadPacket* packet)
    {
        // Defold orders RX, RY, LT. An unconverted SDL row expects LT, RX, RY.
        const float left_trigger = packet->m_Axis[GAMEPAD_MAPPED_AXIS_LEFT_TRIGGER];
        packet->m_Axis[4] = packet->m_Axis[GAMEPAD_MAPPED_AXIS_RIGHT_Y];
        packet->m_Axis[3] = packet->m_Axis[GAMEPAD_MAPPED_AXIS_RIGHT_X];
        packet->m_Axis[2] = left_trigger;
    }

    static void MapSdlPacket(GamepadPacket* packet)
    {
        MapSdlAxes(packet);
        MapXInputButtons(packet);
    }

    static bool ResolveXInputMapping(const GamepadGuid& guid, GamepadMappingLayout layout, const char* mapping, GamepadMapping* result)
    {
        WindowsMapping source = ReadWindowsMapping(guid, layout, mapping);
        if (source.m_UnsupportedButton)
        {
            return false;
        }

        if (source.m_Axes == AXES_NORMALIZED)
        {
            result->m_Transform = MapXInputButtons;
        }
        else if (source.m_Axes == AXES_SHARED_Z || source.m_Axes == AXES_INCOMPATIBLE)
        {
            // A recording of a shared Z axis cannot represent two simultaneous triggers.
            return false;
        }
        else if (source.m_Axes == AXES_SDL)
        {
            result->m_Transform = source.m_RecordedButtons ? MapSdlAxes : MapSdlPacket;
        }

        return true;
    }

    static void CenterDirectInputZ(GamepadPacket* packet)
    {
        // Both integer midpoints of the signed 16-bit range mean released.
        if (dmMath::Abs(packet->m_Axis[2]) <= 1.0f / 65535.0f)
        {
            packet->m_Axis[2] = 0.0f;
        }
    }

    static void SplitDirectInputTriggers(GamepadPacket* packet)
    {
        CenterDirectInputZ(packet);
        const float z = packet->m_Axis[2];
        packet->m_Axis[2] = z > 0.0f ? 2.0f * z - 1.0f : -1.0f;
        packet->m_Axis[5] = z < 0.0f ? -2.0f * z - 1.0f : -1.0f;
    }

    static void MapDirectInputAxes(GamepadPacket* packet)
    {
        SplitDirectInputTriggers(packet);
        const float left_trigger = packet->m_Axis[2];
        packet->m_Axis[GAMEPAD_MAPPED_AXIS_RIGHT_X] = packet->m_Axis[3];
        packet->m_Axis[GAMEPAD_MAPPED_AXIS_RIGHT_Y] = packet->m_Axis[4];
        packet->m_Axis[GAMEPAD_MAPPED_AXIS_LEFT_TRIGGER] = left_trigger;
    }

    static void MapDirectInputRecording(GamepadPacket* packet)
    {
        MapDirectInputAxes(packet);
        // Reverse the XInput button permutation for a six-axis HID recording.
        const uint32_t buttons = packet->m_Buttons[0];
        packet->m_Buttons[0] &= ~((1U << DM_ARRAY_SIZE(XINPUT_BUTTON_MAP)) - 1);
        for (unsigned i = 0; i < DM_ARRAY_SIZE(XINPUT_BUTTON_MAP); ++i)
        {
            if (buttons & (1U << i))
            {
                packet->m_Buttons[0] |= 1U << XINPUT_BUTTON_MAP[i];
            }
        }
    }

    static bool ResolveCombinedTriggerMapping(const GamepadGuid& guid, GamepadMappingLayout layout, const char* mapping, GamepadMapping* result)
    {
        WindowsMapping source = ReadWindowsMapping(guid, layout, mapping);
        if (source.m_Axes == AXES_NORMALIZED)
        {
            result->m_Transform = MapDirectInputAxes;
        }
        else if (source.m_Axes == AXES_HID)
        {
            result->m_Transform = MapDirectInputRecording;
        }
        else if (source.m_Axes == AXES_SHARED_Z)
        {
            result->m_Transform = CenterDirectInputZ;
            // Previous Bob used full-range scaling for both signed halves.
            result->m_HalfAxisMask = 1U << 2;
        }
        else if (source.m_Axes == AXES_SDL)
        {
            result->m_Transform = SplitDirectInputTriggers;
        }

        return true;
    }

    static bool GetXInputFallbackGuid(const GamepadGuid& guid, GamepadGuid* fallback)
    {
        if (guid.m_DriverSignature != 'r')
        {
            return false;
        }

        *fallback = GamepadGuid();
        fallback->m_Bus = guid.m_Bus;
        fallback->m_Vendor = guid.m_Vendor;
        fallback->m_Product = guid.m_Product;
        return true;
    }

    void ConfigurePlatformGamepad(PlatformGamepadDevice* device)
    {
        // A reused slot may switch drivers. Reset it before the connection callback selects a mapping.
        const dmPlatform::Win32JoystickPacket* sample = dmPlatform::GetWin32JoystickPacket(device->m_Id);
        device->m_IsXInput = sample && sample->m_IsXInput;
        device->m_HasAutomaticIdentity = false;
        device->m_Gamepad->m_GetFallbackGuid = device->m_IsXInput ? GetXInputFallbackGuid : 0;
        device->m_Gamepad->m_ResolveMapping = device->m_IsXInput ? ResolveXInputMapping : 0;
        if (sample && sample->m_HasCombinedTriggerAxis)
        {
            device->m_Gamepad->m_ResolveMapping = ResolveCombinedTriggerMapping;
        }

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
        return device->m_IsXInput ? GAMEPAD_MAPPING_SUPPORT_AUTOMATIC : GAMEPAD_MAPPING_SUPPORT_NONE;
    }

    void SetPlatformGamepadMapping(HContext, PlatformGamepadDevice*, const char*)
    {
    }

}
