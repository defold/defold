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

#include <platform/window.hpp>
#include <platform/platform_window_constants.h>

namespace dmHID
{
    static int PLATFORM_JOYSTICKS[MAX_GAMEPAD_COUNT] =
    {
        dmPlatform::PLATFORM_JOYSTICK_1,
        dmPlatform::PLATFORM_JOYSTICK_2,
        dmPlatform::PLATFORM_JOYSTICK_3,
        dmPlatform::PLATFORM_JOYSTICK_4,
        dmPlatform::PLATFORM_JOYSTICK_5,
        dmPlatform::PLATFORM_JOYSTICK_6,
        dmPlatform::PLATFORM_JOYSTICK_7,
        dmPlatform::PLATFORM_JOYSTICK_8,
        dmPlatform::PLATFORM_JOYSTICK_9,
        dmPlatform::PLATFORM_JOYSTICK_10,
        dmPlatform::PLATFORM_JOYSTICK_11,
        dmPlatform::PLATFORM_JOYSTICK_12,
        dmPlatform::PLATFORM_JOYSTICK_13,
        dmPlatform::PLATFORM_JOYSTICK_14,
        dmPlatform::PLATFORM_JOYSTICK_15,
        dmPlatform::PLATFORM_JOYSTICK_16
    };

    void ConfigurePlatformGamepad(PlatformGamepadDevice*)
    {
    }

    void UpdatePlatformGamepad(HContext context, PlatformGamepadDevice* device, uint8_t* buttons)
    {
        Gamepad* gamepad = device->m_Gamepad;
        int platform_joystick = PLATFORM_JOYSTICKS[device->m_Id];
#if defined(ANDROID)
        UpdateAndroidGamepad(context->m_Window, platform_joystick, gamepad, &device->m_AndroidMapping, buttons);
#else
        GamepadPacket& packet = gamepad->m_Packet;
        gamepad->m_AxisCount   = dmPlatform::GetJoystickAxes(context->m_Window, platform_joystick, packet.m_Axis, MAX_GAMEPAD_AXIS_COUNT);
        gamepad->m_HatCount    = dmPlatform::GetJoystickHats(context->m_Window, platform_joystick, packet.m_Hat, MAX_GAMEPAD_HAT_COUNT);
        gamepad->m_ButtonCount = dmPlatform::GetJoystickButtons(context->m_Window, platform_joystick, buttons, MAX_GAMEPAD_BUTTON_COUNT);
#endif
    }

    const char* GetPlatformGamepadName(HContext context, PlatformGamepadDevice* device)
    {
        return dmPlatform::GetJoystickDeviceName(context->m_Window, device->m_Id);
    }

    bool GetPlatformGamepadGuid(HContext context, PlatformGamepadDevice* device, GamepadGuid* guid)
    {
        const char* value = dmPlatform::GetJoystickDeviceGuid(context->m_Window, device->m_Id);
        return value && ParseGamepadGuid(value, guid);
    }

    uint32_t GetPlatformGamepadMappingSupport(HContext context, PlatformGamepadDevice* device)
    {
#if defined(ANDROID)
        return GetAndroidGamepadMappingSupport(context->m_Window, PLATFORM_JOYSTICKS[device->m_Id]);
#else
        return GAMEPAD_MAPPING_SUPPORT_NONE;
#endif
    }

    void SetPlatformGamepadMapping(HContext context, PlatformGamepadDevice* device, const char* mapping)
    {
#if defined(ANDROID)
        SetAndroidGamepadMapping(context->m_Window, PLATFORM_JOYSTICKS[device->m_Id], device->m_Gamepad, &device->m_AndroidMapping, mapping);
#endif
    }

}
