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

    static bool IsBinding(const char* value, const char* binding)
    {
        return value && dmStrCaseCmp(value, binding) == 0;
    }

    static bool IsBinding(const char* value, const char* first, const char* second)
    {
        return IsBinding(value, first) || IsBinding(value, second);
    }

    static bool IsBindingPair(const char* a, const char* b, const char* first, const char* second)
    {
        return (IsBinding(a, first) && IsBinding(b, second)) || (IsBinding(a, second) && IsBinding(b, first));
    }

    // A skipped control or an axis binding says nothing about button order.
    static bool MatchRecordedButton(const char* value, const char* first, const char* second, bool* found)
    {
        if (!value || (*value != 'b' && *value != 'B'))
        {
            return true;
        }

        *found = true;
        return IsBinding(value, first, second);
    }

    static bool IsAxisBinding(const char* value)
    {
        return value && (*value == 'a' || *value == 'A');
    }

    enum RecordedAxis
    {
        RECORDED_AXIS_ABSENT,
        RECORDED_AXIS_MATCH,
        RECORDED_AXIS_CONFLICT,
    };

    struct RecordedBinding
    {
        const char* m_Value;
        uint8_t     m_HalfAxis : 1;
        uint8_t     m_Negate : 1;
    };

    static bool IsRecordedEndpoint(const RecordedBinding& binding)
    {
        return IsBinding(binding.m_Value, "a4", "a5") && !binding.m_Negate;
    }

    // Match Bob's recordedStickAxis. Digital bindings and a reassigned
    // endpoint are neutral. Only surviving stick axes establish the order.
    static RecordedAxis GetRecordedStickAxis(const RecordedBinding& negative, const RecordedBinding& positive, const char* axis, bool endpoints)
    {
        const bool has_negative = IsAxisBinding(negative.m_Value) && !(endpoints && IsRecordedEndpoint(negative));
        const bool has_positive = IsAxisBinding(positive.m_Value) && !(endpoints && IsRecordedEndpoint(positive));
        if (!has_negative && !has_positive)
        {
            return RECORDED_AXIS_ABSENT;
        }

        if ((has_negative && !IsBinding(negative.m_Value, axis)) || (has_positive && !IsBinding(positive.m_Value, axis)))
        {
            return RECORDED_AXIS_CONFLICT;
        }

        return RECORDED_AXIS_MATCH;
    }

    static uint32_t StickAxisMask(const char* value)
    {
        if (!IsBinding(value, "a0", "a1") && !IsBinding(value, "a2", "a3"))
        {
            return 0;
        }

        return 1U << (value[1] - '0');
    }

    // Old Bob wrote SCALE for signed triggers too. A stick half starts
    // at zero, unlike a full trigger whose released value is -1.
    static uint32_t RecordedTriggerMask(const RecordedBinding& binding)
    {
        return binding.m_HalfAxis ? StickAxisMask(binding.m_Value) : 0;
    }

    // Current Bob assets already name the packet. Only the three earlier
    // formats need to recover it from the SDL row at connection time.
    static GamepadMappingLayout GetPacketLayout(const GamepadGuid& guid, GamepadMappingLayout layout, const char* mapping, bool xinput, uint32_t* half_axes)
    {
        *half_axes = 0;
        if (layout != GAMEPAD_LAYOUT_UNSPECIFIED && layout != GAMEPAD_LAYOUT_PHYSICAL && layout != GAMEPAD_LAYOUT_HID)
        {
            return layout;
        }

        bool hid_identity = false;
        if (layout == GAMEPAD_LAYOUT_UNSPECIFIED)
        {
            // Previous Bob normalized only the generic XInput gamepad.
            const uint8_t subtype = ((const uint8_t*)&guid)[6];
            const uint8_t xinput_guid[sizeof(GamepadGuid)] = { 'x', 'i', 'n', 'p', 'u', 't', subtype };
            const bool xinput_guid_match = memcmp(&guid, xinput_guid, sizeof(xinput_guid)) == 0;
            if (xinput_guid_match && subtype == 1)
            {
                return GAMEPAD_LAYOUT_XINPUT;
            }

            hid_identity = xinput_guid_match || (xinput && guid.m_DriverSignature == 'r');
        }

        const char* name = mapping ? strchr(mapping, ',') : 0;
        const char* controls = name ? strchr(name + 1, ',') : 0;
        if (!controls)
        {
            return hid_identity ? GAMEPAD_LAYOUT_XINPUT_HID : GAMEPAD_LAYOUT_DEVICE;
        }

        enum Field
        {
            A, B, LX, LY, RX, RY, LT, RT, BACK, START, LEFT_SHOULDER, RIGHT_SHOULDER,
            X, Y, LEFT_STICK, RIGHT_STICK, UP, DOWN, LEFT, RIGHT, COUNT,
            LX_POSITIVE = COUNT, LY_POSITIVE, RX_POSITIVE, RY_POSITIVE, VALUE_COUNT
        };
        static const char* names[] = { "a", "b", "leftx", "lefty", "rightx", "righty", "lefttrigger", "righttrigger",
                                       "back", "start", "leftshoulder", "rightshoulder", "x", "y", "leftstick", "rightstick",
                                       "dpup", "dpdown", "dpleft", "dpright" };
        DM_STATIC_ASSERT(DM_ARRAY_SIZE(names) == COUNT, win32_mapping_fields);
        DM_STATIC_ASSERT(LY == LX + 1 && RX == LX + 2 && RY == LX + 3 &&
                         RY_POSITIVE == LX_POSITIVE + 3, win32_mapping_stick_fields);
        // Old Bob checked these six raw sources before resolving overrides
        // and normalizing a Microsoft row. Preserve that separate format check.
        static const char* original[] = { "b0", "b1", "a0", "a1", "a3", "a4" };
        DM_STATIC_ASSERT(DM_ARRAY_SIZE(original) == RY + 1, win32_original_fields);
        uint32_t original_fields = 0;
        uint32_t centered_sticks = 0;
        bool conflicting_y_axis = false;
        bool stick_on_axis2 = false;
        bool stick_on_axis4 = false;
        bool centered_on_axis4 = false;
        bool stick_on_axis5 = false;
        bool centered_on_axis5 = false;
        bool needs_axis_layout = false;
        bool common_axes = true;
        bool only_right_stick = true;
        bool needs_button_layout = false;
        bool unsupported_button = false;
        RecordedBinding bindings[VALUE_COUNT] = {};
        char* source = strdup(controls + 1);
        char* cursor = 0;
        for (char* field = dmStrTok(source, ",", &cursor); field; field = dmStrTok(0, ",", &cursor))
        {
            char* value = ParseGamepadMappingField(field);
            if (!value)
            {
                continue;
            }

            const bool directional = *field == '+' || *field == '-';
            for (unsigned i = 0; i < COUNT; ++i)
            {
                if (dmStrCaseCmp(field + directional, names[i]) != 0)
                {
                    continue;
                }

                const char sign = (*value == '+' || *value == '-') ? *value++ : 0;
                // An inverted axis was not an exact match for old Bob.
                if (i < DM_ARRAY_SIZE(original) && !directional && IsBinding(value, original[i]))
                {
                    original_fields |= 1U << i;
                }

                const size_t length = strlen(value);
                const bool inverted = length && value[length - 1] == '~';
                if (inverted)
                {
                    value[length - 1] = 0;
                }

                RecordedBinding binding = {};
                binding.m_Value = value;
                binding.m_HalfAxis = sign != 0;
                binding.m_Negate = (sign == '-') != inverted;

                // Resolve each logical direction before inspecting its source.
                // Full axes expand first, then later fields replace one destination.
                if (i >= LX && i <= RY)
                {
                    // Pre-marker Bob selected compact destinations after
                    // inversion. Tagged recordings retain the source half.
                    const char compact = sign && layout == GAMEPAD_LAYOUT_UNSPECIFIED ? (binding.m_Negate ? '-' : '+') : sign;
                    const char direction = directional ? *field : compact;
                    if (direction != '-')
                    {
                        bindings[LX_POSITIVE + i - LX] = binding;
                    }

                    if (direction == '+')
                    {
                        break;
                    }

                    if (!direction)
                    {
                        binding.m_Negate = !binding.m_Negate;
                    }
                }

                bindings[i] = binding;
                break;
            }
        }

        if (layout == GAMEPAD_LAYOUT_UNSPECIFIED)
        {
            // Old Bob replaced every binding of a recognized Microsoft row
            // with its fixed XInput source, including both unsigned triggers.
            if (guid.m_Vendor == 0x045e && original_fields == (1U << DM_ARRAY_SIZE(original)) - 1)
            {
                free(source);
                return GAMEPAD_LAYOUT_XINPUT;
            }

            *half_axes = RecordedTriggerMask(bindings[LT]) | RecordedTriggerMask(bindings[RT]);
            if (hid_identity)
            {
                free(source);
                return GAMEPAD_LAYOUT_XINPUT_HID;
            }
        }

        // A discarded binding must not veto an otherwise usable packet.
        for (unsigned index = 0; index < VALUE_COUNT; ++index)
        {
            const unsigned i = index >= LX_POSITIVE ? LX + index - LX_POSITIVE : index;
            const char* value = bindings[index].m_Value;
            if (!value)
            {
                continue;
            }

            // The two packet layouts agree on axes 0 and 1, even for signed or inverted bindings.
            if (IsAxisBinding(value) && !IsBinding(value, "a0", "a1"))
            {
                needs_axis_layout = true;
                common_axes &= (i == LT || i == RT) && !bindings[index].m_HalfAxis && IsBinding(value, "a5");
                // A whole trigger on a4 is compatible with a recording
                // that skipped right X, even when LT and RT traded actions.
                const bool trigger_on_axis4 = (i == LT || i == RT) && !bindings[index].m_HalfAxis && IsBinding(value, "a4");
                conflicting_y_axis |= IsBinding(value, "a2", "a4") && !trigger_on_axis4;
                only_right_stick &= (i == RX || i == RY) && IsBinding(value, "a2", "a3");
            }

            if (i >= LX && i <= RY)
            {
                // Match Bob's wholeStickAxis after directional overrides.
                // Either stick can receive both signs of a physical axis.
                const RecordedBinding& positive = bindings[LX_POSITIVE + i - LX];
                if (index == i && bindings[i].m_Negate != positive.m_Negate && IsBinding(positive.m_Value, value))
                {
                    centered_sticks |= StickAxisMask(value);
                }

                stick_on_axis2 |= IsBinding(value, "a2");
                if (IsBinding(value, "a4"))
                {
                    stick_on_axis4 = true;
                    // GDC could bind LT to a single direction. Only a
                    // six-axis HID recording can use this interpretation.
                    centered_on_axis4 |= bindings[index].m_Negate;
                }

                stick_on_axis5 |= IsBinding(value, "a5");
                centered_on_axis5 |= IsBinding(value, "a5") && bindings[index].m_Negate;
            }

            if (*value == 'b' || *value == 'B')
            {
                const unsigned long button = strtoul(value + 1, 0, 10);
                if (button >= DM_ARRAY_SIZE(XINPUT_BUTTON_MAP))
                {
                    // Several SDL rows reserve a slot for Guide between Start and the stick clicks.
                    unsupported_button = true;
                }
                else
                {
                    needs_button_layout |= XINPUT_BUTTON_MAP[button] != button;
                }
            }
        }

        // One remapped SDL pair can look like HID. All supplied button groups must agree.
        bool found = false;
        const bool recorded_buttons = MatchRecordedButton(bindings[BACK].m_Value, "b4", "b5", &found) &&
                                      MatchRecordedButton(bindings[START].m_Value, "b4", "b5", &found) &&
                                      MatchRecordedButton(bindings[LEFT_STICK].m_Value, "b6", "b7", &found) &&
                                      MatchRecordedButton(bindings[RIGHT_STICK].m_Value, "b6", "b7", &found) &&
                                      MatchRecordedButton(bindings[LEFT_SHOULDER].m_Value, "b8", "b9", &found) &&
                                      MatchRecordedButton(bindings[RIGHT_SHOULDER].m_Value, "b8", "b9", &found) && found;

        // A physical fallback still needs a complete pair to identify its button order.
        const bool menu = IsBindingPair(bindings[BACK].m_Value, bindings[START].m_Value, "b4", "b5");
        const bool clicks = IsBindingPair(bindings[LEFT_STICK].m_Value, bindings[RIGHT_STICK].m_Value, "b6", "b7");
        const bool shoulders = IsBindingPair(bindings[LEFT_SHOULDER].m_Value, bindings[RIGHT_SHOULDER].m_Value, "b8", "b9");
        const bool recorded_pairs = (menu && clicks) || (menu && shoulders) || (clicks && shoulders);
        // gdc can skip individual controls. Test the axes that are actually present.
        const bool shared_z = (bindings[LT].m_HalfAxis || bindings[RT].m_HalfAxis) &&
                              (!bindings[LT].m_Value || (bindings[LT].m_HalfAxis && IsBinding(bindings[LT].m_Value, "a2"))) &&
                              (!bindings[RT].m_Value || (bindings[RT].m_HalfAxis && IsBinding(bindings[RT].m_Value, "a2")));
        const bool right = IsBinding(bindings[RT].m_Value, "a5") && !bindings[RT].m_HalfAxis;
        // Triggers can trade actions or be skipped. A lone a5 fits both
        // layouts, while a lone a4 could be a physical DirectInput stick.
        const bool full_axes = !bindings[LT].m_HalfAxis && !bindings[RT].m_HalfAxis;
        const bool complete_hid_axes = centered_sticks == 0xf && full_axes && IsBindingPair(bindings[LT].m_Value, bindings[RT].m_Value, "a4", "a5");
        const char* single_trigger = bindings[LT].m_Value && bindings[RT].m_Value ? 0 : (bindings[LT].m_Value ? bindings[LT].m_Value : bindings[RT].m_Value);
        // Old recordings can omit one stick axis or exchange a trigger
        // with a stick direction. Require a whole sixth axis and evidence
        // of HID stick order before converting a five-axis packet.
        const bool sixth_axis = right || (!bindings[LT].m_HalfAxis && IsBinding(bindings[LT].m_Value, "a5"));
        const RecordedAxis hid_x = GetRecordedStickAxis(bindings[RX], bindings[RX_POSITIVE], "a2", sixth_axis);
        const RecordedAxis hid_y = GetRecordedStickAxis(bindings[RY], bindings[RY_POSITIVE], "a3", sixth_axis);
        const bool recorded_x = hid_x == RECORDED_AXIS_MATCH && hid_y != RECORDED_AXIS_CONFLICT;
        const bool recorded_y = hid_x == RECORDED_AXIS_ABSENT && hid_y == RECORDED_AXIS_MATCH && !conflicting_y_axis;
        const bool trigger_on_z = IsBinding(bindings[LT].m_Value, "a2") || IsBinding(bindings[RT].m_Value, "a2");
        const bool sdl_triggers = full_axes && (IsBinding(single_trigger, "a2", "a5") || IsBindingPair(bindings[LT].m_Value, bindings[RT].m_Value, "a2", "a5"));

        // gdc marks both drivers as HID. For a hardware fallback the marker alone
        // cannot establish the order of buttons that move between packet layouts.
        // A complete right stick on axes 2 and 3 identifies the HID layout even
        // when an old recording swaps the axes. Axis 3 alone is ambiguous.
        const bool swapped = GetRecordedStickAxis(bindings[RX], bindings[RX_POSITIVE], "a3", false) == RECORDED_AXIS_MATCH &&
                             GetRecordedStickAxis(bindings[RY], bindings[RY_POSITIVE], "a2", false) == RECORDED_AXIS_MATCH;
        const bool right_stick = only_right_stick && (swapped || (hid_x == RECORDED_AXIS_MATCH && hid_y == RECORDED_AXIS_MATCH));
        const bool compatible = (!needs_axis_layout || right_stick) &&
                                (!needs_button_layout || (recorded_buttons && (menu || clicks || shoulders)));
        GamepadMappingLayout result = compatible ? GAMEPAD_LAYOUT_DEVICE_FALLBACK : GAMEPAD_LAYOUT_DEVICE;
        if (xinput && unsupported_button)
        {
            result = GAMEPAD_LAYOUT_DIRECTINPUT;
        }
        else if (shared_z || (layout == GAMEPAD_LAYOUT_HID && stick_on_axis4))
        {
            // The fifth axis is a stick on DirectInput and a trigger on XInput.
            result = GAMEPAD_LAYOUT_SHARED_Z;
        }
        else if (layout == GAMEPAD_LAYOUT_HID)
        {
            if (IsBinding(bindings[LT].m_Value, "a4", "a5") || IsBinding(bindings[RT].m_Value, "a4", "a5") || stick_on_axis2)
            {
                result = GAMEPAD_LAYOUT_XINPUT_HID;
            }
        }
        else if (IsBinding(bindings[LT].m_Value, "a4") && (!bindings[RT].m_Value || right) && !stick_on_axis4 && !stick_on_axis5)
        {
            // A lone a4 is also a valid physical fifth axis. Without a
            // sixth axis keep the original DirectInput indices.
            result = right ? GAMEPAD_LAYOUT_XINPUT_HID : GAMEPAD_LAYOUT_DEVICE;
        }
        else if (layout == GAMEPAD_LAYOUT_UNSPECIFIED && !unsupported_button && !centered_on_axis4 && !centered_on_axis5 &&
                 sixth_axis && !trigger_on_z && (recorded_x || recorded_y || swapped || complete_hid_axes || common_axes))
        {
            // The surviving axes identify a compatible packet, but cannot
            // establish SDL button order. Keep the indices on this device only.
            result = GAMEPAD_LAYOUT_XINPUT_HID_EXACT;
        }
        else if (sdl_triggers && !stick_on_axis2 && !stick_on_axis5)
        {
            result = recorded_buttons ? GAMEPAD_LAYOUT_SDL_HID : GAMEPAD_LAYOUT_SDL;
        }
        else if (!recorded_pairs && guid.m_DriverSignature != 'r' && (stick_on_axis4 || stick_on_axis5 || bindings[LT].m_Value || bindings[RT].m_Value))
        {
            // Other physical layouts can bind both triggers to one unsigned axis,
            // or put a trigger on the same axis as a stick.
            result = GAMEPAD_LAYOUT_DIRECTINPUT;
        }

        free(source);

        // Before driver markers, GLFW used the compiled indices on an
        // exact match. An unavailable button is harmless. A centered stick
        // on an endpoint trigger, however, would be held at rest.
        if (xinput && layout == GAMEPAD_LAYOUT_UNSPECIFIED && !stick_on_axis4 && !stick_on_axis5 &&
            (result == GAMEPAD_LAYOUT_DIRECTINPUT || result == GAMEPAD_LAYOUT_SHARED_Z))
        {
            return GAMEPAD_LAYOUT_DEVICE;
        }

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

    // Axis and button order are independent for recordings with SDL axes and HID buttons.
    template <GamepadPacketTransform MapAxes, GamepadPacketTransform MapButtons>
    static void MapPacket(GamepadPacket* packet)
    {
        MapAxes(packet);
        MapButtons(packet);
    }

    static bool ResolveXInputMapping(const GamepadGuid& guid, GamepadMappingLayout layout, const char* mapping, bool fallback, GamepadMapping* result)
    {
        uint32_t half_axes;
        const GamepadMappingLayout packet = GetPacketLayout(guid, layout, mapping, true, &half_axes);
        if (packet == GAMEPAD_LAYOUT_DIRECTINPUT || packet == GAMEPAD_LAYOUT_SHARED_Z ||
            (fallback && (packet == GAMEPAD_LAYOUT_DEVICE || packet == GAMEPAD_LAYOUT_XINPUT_HID_EXACT)))
        {
            return false;
        }

        result->m_HalfAxisMask = half_axes;
        result->m_StickLayout = GAMEPAD_STICKS_MAPPED;
        if (packet == GAMEPAD_LAYOUT_XINPUT)
        {
            result->m_Transform = MapXInputButtons;
        }
        else if (packet == GAMEPAD_LAYOUT_SDL || packet == GAMEPAD_LAYOUT_SDL_HID)
        {
            result->m_Transform = packet == GAMEPAD_LAYOUT_SDL_HID ? MapSdlAxes : MapPacket<MapSdlAxes, MapXInputButtons>;
            result->m_StickLayout = GAMEPAD_STICKS_SDL;
        }

        return true;
    }

    static void CenterDirectInputAxes(GamepadPacket* packet)
    {
        // Both integer midpoints of a signed 16-bit axis represent rest.
        // A physical split trigger can use any axis, including Ry.
        for (unsigned i = 0; i < DM_ARRAY_SIZE(packet->m_Axis); ++i)
        {
            if (dmMath::Abs(packet->m_Axis[i]) <= 1.0f / 65535.0f)
            {
                packet->m_Axis[i] = 0.0f;
            }
        }
    }

    static void SplitDirectInputTriggers(GamepadPacket* packet)
    {
        CenterDirectInputAxes(packet);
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

    static void MapHidButtons(GamepadPacket* packet)
    {
        // Only the ten buttons belong to the emulated HID packet. The
        // physical packet may have appended POV directions after them.
        const uint32_t buttons = packet->m_Buttons[0];
        memset(packet->m_Buttons, 0, sizeof(packet->m_Buttons));
        for (unsigned i = 0; i < DM_ARRAY_SIZE(XINPUT_BUTTON_MAP); ++i)
        {
            if (buttons & (1U << i))
            {
                packet->m_Buttons[0] |= 1U << XINPUT_BUTTON_MAP[i];
            }
        }
    }

    template <bool five_axes, bool physical_buttons>
    static bool ResolveDirectInputMapping(const GamepadGuid& guid, GamepadMappingLayout layout, const char* mapping, bool, GamepadMapping* result)
    {
        const GamepadMappingLayout packet = GetPacketLayout(guid, layout, mapping, false, &result->m_HalfAxisMask);
        // DirectInput always matches the hardware GUID. Both HID layouts
        // use the same conversion, including those recovered from old rows.
        const bool hid = packet == GAMEPAD_LAYOUT_XINPUT_HID || packet == GAMEPAD_LAYOUT_XINPUT_HID_EXACT;
        result->m_UsePhysicalButtons = physical_buttons && (packet == GAMEPAD_LAYOUT_XINPUT || layout == GAMEPAD_LAYOUT_XINPUT_HID ||
                                                            layout == GAMEPAD_LAYOUT_XINPUT_HID_EXACT || layout == GAMEPAD_LAYOUT_SDL_HID);
        // Exact device mappings can split a stick between two actions. Both
        // DirectInput midpoint samples must stay neutral on either half.
        if (packet == GAMEPAD_LAYOUT_DIRECTINPUT || packet == GAMEPAD_LAYOUT_SHARED_Z || packet == GAMEPAD_LAYOUT_DEVICE)
        {
            result->m_Transform = CenterDirectInputAxes;
        }

        if (!five_axes)
        {
            return true;
        }

        if (packet == GAMEPAD_LAYOUT_XINPUT)
        {
            result->m_Transform = MapDirectInputAxes;
            result->m_StickLayout = GAMEPAD_STICKS_MAPPED;
        }
        else if (hid)
        {
            result->m_Transform = MapPacket<MapDirectInputAxes, MapHidButtons>;
            result->m_StickLayout = GAMEPAD_STICKS_MAPPED;
        }
        else if (packet == GAMEPAD_LAYOUT_SHARED_Z)
        {
            result->m_StickLayout = GAMEPAD_STICKS_SDL;
        }
        else if (packet == GAMEPAD_LAYOUT_SDL || packet == GAMEPAD_LAYOUT_SDL_HID)
        {
            result->m_Transform = packet == GAMEPAD_LAYOUT_SDL_HID ? MapPacket<SplitDirectInputTriggers, MapHidButtons> : SplitDirectInputTriggers;
            result->m_StickLayout = GAMEPAD_STICKS_SDL;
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
        // Both a replacement and a driver handoff can change the packet layout.
        const dmPlatform::Win32JoystickPacket* sample = dmPlatform::GetWin32JoystickPacket(device->m_Id);
        device->m_IsXInput = sample && sample->m_IsXInput;
        device->m_HasAutomaticIdentity = false;
        device->m_Gamepad->m_GetFallbackGuid = device->m_IsXInput ? GetXInputFallbackGuid : 0;
        // A ten-button XUSB device appends POV directions at 10 and 11. Only
        // use the original Xbox layout if the device has twelve real buttons.
        const bool physical_buttons = sample && sample->m_PhysicalButtonCount >= 12;
        if (device->m_IsXInput)
        {
            device->m_Gamepad->m_ResolveMapping = ResolveXInputMapping;
        }
        else if (sample && sample->m_AxisMask == 0x1f)
        {
            // X, Y, Z, Rx and Ry describe the available axes. Only the
            // mapping can say whether Z represents a pair of triggers.
            device->m_Gamepad->m_ResolveMapping = physical_buttons ? ResolveDirectInputMapping<true, true> : ResolveDirectInputMapping<true, false>;
        }
        else
        {
            device->m_Gamepad->m_ResolveMapping = physical_buttons ? ResolveDirectInputMapping<false, true> : ResolveDirectInputMapping<false, false>;
        }

        // A connected recorder may have selected the physical layout explicitly.
        if (!device->m_Gamepad->m_Connected)
        {
            device->m_Gamepad->m_LayoutLegacy = true;
        }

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

    void UpdatePlatformGamepad(HContext context, PlatformGamepadDevice* device, uint8_t* buttons)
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

        // A one-to-one handoff keeps the HID slot connected. Select the new
        // mapping before it determines button order and stick orientation.
        if (sample->m_IsXInput != device->m_IsXInput)
        {
            ConfigurePlatformGamepad(device);
            if (gamepad->m_Connected && context->m_GamepadMappingChanged)
            {
                context->m_GamepadMappingChanged(gamepad, context->m_GamepadMappingUserdata);
            }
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
