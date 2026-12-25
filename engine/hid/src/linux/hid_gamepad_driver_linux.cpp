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

#include <platform/platform_window_linux.h>
#include <dlib/math.h>
#include <dlib/static_assert.h>
#include <string.h>

namespace dmHID
{
    void ConfigurePlatformGamepad(PlatformGamepadDevice*)
    {
    }

    void UpdatePlatformGamepad(HContext, PlatformGamepadDevice* device, uint8_t* buttons)
    {
        Gamepad* gamepad = device->m_Gamepad;
        GamepadPacket& packet = gamepad->m_Packet;
        // A disconnected or smaller device does not overwrite the old controls.
        memset(packet.m_Axis, 0, sizeof(packet.m_Axis));
        memset(packet.m_Hat, 0, sizeof(packet.m_Hat));
        // PollEvents drained evdev. The raw getters would each read a different point in time.
        const dmPlatform::LinuxJoystickPacket sample = dmPlatform::GetLinuxJoystickPacket(device->m_Id);
        gamepad->m_AxisCount = dmMath::Min(sample.m_AxisCount, MAX_GAMEPAD_AXIS_COUNT);
        gamepad->m_HatCount = dmMath::Min(sample.m_HatCount, MAX_GAMEPAD_HAT_COUNT);
        gamepad->m_ButtonCount = dmMath::Min(sample.m_ButtonCount, MAX_GAMEPAD_BUTTON_COUNT);
        if (sample.m_Axes)
        {
            memcpy(packet.m_Axis, sample.m_Axes, gamepad->m_AxisCount * sizeof(float));
            memcpy(packet.m_Hat, sample.m_Hats, gamepad->m_HatCount);
            memcpy(buttons, sample.m_Buttons, gamepad->m_ButtonCount);
        }

        if (gamepad->m_LayoutLegacy)
        {
            // Legacy mappings use positive Y for up on both sticks.
            float* axis = gamepad->m_Packet.m_Axis;
            if (gamepad->m_AxisCount > 1)
            {
                axis[1] *= -1.0f;
            }

            if (gamepad->m_AxisCount > 3)
            {
                axis[3] *= -1.0f;
            }

            if (gamepad->m_HatCount)
            {
                // The appended hat buttons can be truncated when physical buttons fill the packet.
                const uint32_t first = 6;
                DM_STATIC_ASSERT(first + MAX_GAMEPAD_HAT_COUNT * 2 <= MAX_GAMEPAD_AXIS_COUNT, legacy_hat_axes_must_fit);
                for (uint32_t i = 0; i < gamepad->m_HatCount; ++i)
                {
                    const uint8_t hat = gamepad->m_Packet.m_Hat[i];
                    axis[first + 2 * i] = ((hat & 2) != 0) - ((hat & 8) != 0); // Right - left
                    axis[first + 2 * i + 1] = ((hat & 1) != 0) - ((hat & 4) != 0); // Up - down
                }

                gamepad->m_AxisCount = dmMath::Max((uint32_t)gamepad->m_AxisCount, first + gamepad->m_HatCount * 2);
            }
        }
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

    uint32_t GetPlatformGamepadMappingSupport(HContext, PlatformGamepadDevice*)
    {
        return GAMEPAD_MAPPING_SUPPORT_NONE;
    }

    void SetPlatformGamepadMapping(HContext, PlatformGamepadDevice*, const char*)
    {
    }

}
