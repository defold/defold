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

#include "mapping.h"

#include <string.h>
#include <dlib/math.h>
#include <dlib/platform.h>

static const uint16_t USB_VENDOR_NINTENDO = 0x057e;

void InvalidateCalibration(dmHID::HGamepad gamepad, void* userdata)
{
    dmHID::HGamepad* selected = (dmHID::HGamepad*)userdata;
    if (*selected == gamepad)
    {
        *selected = dmHID::INVALID_GAMEPAD_HANDLE;
    }
}

CalibrationSample AcceptSample(bool connected, const dmHID::GamepadPacket& sample, dmHID::GamepadPacket* packet)
{
    if (!connected || sample.m_GamepadDisconnected)
    {
        return SAMPLE_DISCONNECTED;
    }

    // An unavailable packet is cleared. Zero is halfway down a released XInput trigger.
    if (sample.m_InputLost)
    {
        return SAMPLE_LOST;
    }

    *packet = sample;
    return SAMPLE_READY;
}

CalibrationSample ReadSample(dmHID::HContext context, dmHID::HGamepad& gamepad, dmHID::GamepadPacket* packet)
{
    // Update polls the window and can invalidate the selected gamepad.
    // A second poll could advance the device GUID ahead of the HID packet.
    dmHID::Update(context);
    dmHID::GamepadPacket sample;
    if (!gamepad || !dmHID::GetGamepadPacket(gamepad, &sample))
    {
        return SAMPLE_DISCONNECTED;
    }

    return AcceptSample(dmHID::IsGamepadConnected(gamepad), sample, packet);
}

bool FinishRecording(Driver* driver, bool xinput, const char* guid, const char* device)
{
    if (driver->m_XInput != xinput)
    {
        return false;
    }

    // Raw Input can supply the hardware identity after the first XInput sample.
    driver->m_Guid = guid;
    driver->m_Device = device;
    return true;
}

bool IsTriggerID(uint32_t trigger_id)
{
    return trigger_id == dmInputDDF::GAMEPAD_LTRIGGER || trigger_id == dmInputDDF::GAMEPAD_RTRIGGER;
}

void RecordAxis(Driver* driver, uint32_t trigger_id, uint32_t index, float rest, float delta)
{
    // The first sample can be a light press. A trigger's travel is a property of the
    // physical control even when the user binds it to a stick direction or button.
    const bool xinput_trigger = driver->m_XInput && (index == dmHID::GAMEPAD_MAPPED_AXIS_LEFT_TRIGGER || index == dmHID::GAMEPAD_MAPPED_AXIS_RIGHT_TRIGGER);
    const bool direct_input = !driver->m_XInput && strcmp(driver->m_Platform, DM_PLATFORM_NAME_WINDOWS) == 0;
    const bool from_endpoint = (rest <= -0.5f && delta > 0.0f) || (rest >= 0.5f && delta < 0.0f);
    const bool full_range = xinput_trigger || ((direct_input || IsTriggerID(trigger_id)) && from_endpoint) || dmMath::Abs(delta) > 1.5f;

    Trigger& trigger = driver->m_Triggers[trigger_id];
    trigger.m_Skip = false;
    trigger.m_Type = dmInputDDF::GAMEPAD_TYPE_AXIS;
    trigger.m_Index = index;
    trigger.m_Modifiers[dmInputDDF::GAMEPAD_MODIFIER_SCALE] = full_range;
    trigger.m_Modifiers[dmInputDDF::GAMEPAD_MODIFIER_CLAMP] = !full_range;
    trigger.m_Modifiers[dmInputDDF::GAMEPAD_MODIFIER_NEGATE] = delta < 0.0f;
}

static const char* GetSDLPlatformName(const char* platform)
{
    if (strcmp(platform, DM_PLATFORM_NAME_WINDOWS) == 0)
    {
        return "Windows";
    }

    if (strcmp(platform, DM_PLATFORM_NAME_LINUX) == 0)
    {
        return "Linux";
    }

    if (strcmp(platform, DM_PLATFORM_NAME_MACOS) == 0)
    {
        return "Mac OS X";
    }

    if (strcmp(platform, DM_PLATFORM_NAME_ANDROID) == 0)
    {
        return "Android";
    }

    if (strcmp(platform, DM_PLATFORM_NAME_IOS) == 0)
    {
        return "iOS";
    }

    if (strcmp(platform, DM_PLATFORM_NAME_WEB) == 0)
    {
        return "Web";
    }

    if (strcmp(platform, DM_PLATFORM_NAME_XBOX) == 0)
    {
        return "Xbox";
    }

    return platform;
}

static int HexCharToInt(char c)
{
    if (c >= '0' && c <= '9')
    {
        return c - '0';
    }

    if (c >= 'a' && c <= 'f')
    {
        return c - 'a' + 10;
    }

    if (c >= 'A' && c <= 'F')
    {
        return c - 'A' + 10;
    }

    return -1;
}

static bool GetGuidUint16LE(const char* guid, uint32_t byte_offset, uint16_t* value)
{
    if (guid == 0x0 || value == 0x0)
    {
        return false;
    }

    const uint32_t char_offset = byte_offset * 2;
    int b0_hi = HexCharToInt(guid[char_offset + 0]);
    int b0_lo = HexCharToInt(guid[char_offset + 1]);
    int b1_hi = HexCharToInt(guid[char_offset + 2]);
    int b1_lo = HexCharToInt(guid[char_offset + 3]);
    if (b0_hi < 0 || b0_lo < 0 || b1_hi < 0 || b1_lo < 0)
    {
        return false;
    }

    uint8_t b0 = (uint8_t)((b0_hi << 4) | b0_lo);
    uint8_t b1 = (uint8_t)((b1_hi << 4) | b1_lo);
    *value = (uint16_t)(b0 | (b1 << 8));
    return true;
}

static bool IsNintendoController(const Driver* driver)
{
    uint16_t vendor = 0;
    if (!GetGuidUint16LE(driver->m_Guid, 4, &vendor))
    {
        return false;
    }

    return vendor == USB_VENDOR_NINTENDO;
}

static void DumpSDLDeviceName(FILE* out, const char* device_name)
{
    for (const char* c = device_name; *c != '\0'; ++c)
    {
        fputc(*c == ',' ? ' ' : *c, out);
    }
}

static void DumpSDLBinding(FILE* out, const char* input_name, const Trigger& trigger, const char* direction)
{
    if (trigger.m_Skip)
    {
        return;
    }

    fprintf(out, ",%s%s:", direction, input_name);
    switch (trigger.m_Type)
    {
        case dmInputDDF::GAMEPAD_TYPE_BUTTON:
        {
            fprintf(out, "b%u", trigger.m_Index);
            break;
        }
        case dmInputDDF::GAMEPAD_TYPE_HAT:
        {
            fprintf(out, "h%u.%u", trigger.m_Index, trigger.m_HatMask);
            break;
        }
        case dmInputDDF::GAMEPAD_TYPE_AXIS:
        {
            bool negate = trigger.m_Modifiers[dmInputDDF::GAMEPAD_MODIFIER_NEGATE];
            bool clamp  = trigger.m_Modifiers[dmInputDDF::GAMEPAD_MODIFIER_CLAMP];
            if (clamp)
            {
                fprintf(out, "%ca%u", negate ? '-' : '+', trigger.m_Index);
            }
            else
            {
                fprintf(out, "a%u%s", trigger.m_Index, negate ? "~" : "");
            }

            break;
        }
        default:
        {
            break;
        }
    }
}

static bool IsFullAxisPair(const Trigger& negative_trigger, const Trigger& positive_trigger, bool* inverted)
{
    if (negative_trigger.m_Type != dmInputDDF::GAMEPAD_TYPE_AXIS ||
        positive_trigger.m_Type != dmInputDDF::GAMEPAD_TYPE_AXIS ||
        negative_trigger.m_Index != positive_trigger.m_Index ||
        !negative_trigger.m_Modifiers[dmInputDDF::GAMEPAD_MODIFIER_CLAMP] ||
        !positive_trigger.m_Modifiers[dmInputDDF::GAMEPAD_MODIFIER_CLAMP] ||
        negative_trigger.m_Modifiers[dmInputDDF::GAMEPAD_MODIFIER_SCALE] ||
        positive_trigger.m_Modifiers[dmInputDDF::GAMEPAD_MODIFIER_SCALE])
    {
        return false;
    }

    const bool negative_negate = negative_trigger.m_Modifiers[dmInputDDF::GAMEPAD_MODIFIER_NEGATE];
    const bool positive_negate = positive_trigger.m_Modifiers[dmInputDDF::GAMEPAD_MODIFIER_NEGATE];
    if (negative_negate == positive_negate)
    {
        return false;
    }

    *inverted = !negative_negate && positive_negate;
    return true;
}

static void DumpSDLStickAxis(FILE* out, const char* name, const Trigger& negative, const Trigger& positive)
{
    bool inverted = false;
    if (!negative.m_Skip && !positive.m_Skip && IsFullAxisPair(negative, positive, &inverted))
    {
        fprintf(out, ",%s:a%u%s", name, negative.m_Index, inverted ? "~" : "");
        return;
    }

    // SDL treats an unsigned stick name as both directions, even for a single binding.
    DumpSDLBinding(out, name, negative, "-");
    DumpSDLBinding(out, name, positive, "+");
}

void DumpSDLEntry(FILE* out, const Driver* driver)
{
    fprintf(out, "%s,", driver->m_Guid);
    DumpSDLDeviceName(out, driver->m_Device);

    const bool nintendo = IsNintendoController(driver);
    const Trigger* triggers = driver->m_Triggers;
    DumpSDLBinding(out, "a", triggers[dmInputDDF::GAMEPAD_RPAD_DOWN], "");
    DumpSDLBinding(out, "b", triggers[dmInputDDF::GAMEPAD_RPAD_RIGHT], "");
    DumpSDLBinding(out, nintendo ? "y" : "x", triggers[dmInputDDF::GAMEPAD_RPAD_LEFT], "");
    DumpSDLBinding(out, nintendo ? "x" : "y", triggers[dmInputDDF::GAMEPAD_RPAD_UP], "");
    DumpSDLBinding(out, "back", triggers[dmInputDDF::GAMEPAD_BACK], "");
    DumpSDLBinding(out, "guide", triggers[dmInputDDF::GAMEPAD_GUIDE], "");
    DumpSDLBinding(out, "start", triggers[dmInputDDF::GAMEPAD_START], "");
    DumpSDLBinding(out, "leftstick", triggers[dmInputDDF::GAMEPAD_LSTICK_CLICK], "");
    DumpSDLBinding(out, "rightstick", triggers[dmInputDDF::GAMEPAD_RSTICK_CLICK], "");
    DumpSDLBinding(out, "leftshoulder", triggers[dmInputDDF::GAMEPAD_LSHOULDER], "");
    DumpSDLBinding(out, "rightshoulder", triggers[dmInputDDF::GAMEPAD_RSHOULDER], "");
    DumpSDLBinding(out, "dpup", triggers[dmInputDDF::GAMEPAD_LPAD_UP], "");
    DumpSDLBinding(out, "dpdown", triggers[dmInputDDF::GAMEPAD_LPAD_DOWN], "");
    DumpSDLBinding(out, "dpleft", triggers[dmInputDDF::GAMEPAD_LPAD_LEFT], "");
    DumpSDLBinding(out, "dpright", triggers[dmInputDDF::GAMEPAD_LPAD_RIGHT], "");
    DumpSDLStickAxis(out, "leftx", triggers[dmInputDDF::GAMEPAD_LSTICK_LEFT], triggers[dmInputDDF::GAMEPAD_LSTICK_RIGHT]);
    DumpSDLStickAxis(out, "lefty", triggers[dmInputDDF::GAMEPAD_LSTICK_UP], triggers[dmInputDDF::GAMEPAD_LSTICK_DOWN]);
    DumpSDLStickAxis(out, "rightx", triggers[dmInputDDF::GAMEPAD_RSTICK_LEFT], triggers[dmInputDDF::GAMEPAD_RSTICK_RIGHT]);
    DumpSDLStickAxis(out, "righty", triggers[dmInputDDF::GAMEPAD_RSTICK_UP], triggers[dmInputDDF::GAMEPAD_RSTICK_DOWN]);
    DumpSDLBinding(out, "lefttrigger", triggers[dmInputDDF::GAMEPAD_LTRIGGER], "");
    DumpSDLBinding(out, "righttrigger", triggers[dmInputDDF::GAMEPAD_RTRIGGER], "");

    if (strcmp(driver->m_Platform, DM_PLATFORM_NAME_WINDOWS) == 0)
    {
        // Both drivers can report the same GUID but their packet indices differ.
        fprintf(out, ",defold:%s", driver->m_XInput ? "xinput-hid" : "directinput");
    }

    fprintf(out, ",platform:%s,\n", GetSDLPlatformName(driver->m_Platform));
}
