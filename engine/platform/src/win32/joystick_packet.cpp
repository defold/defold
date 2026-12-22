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

#include "joystick_packet.h"
#include <dlib/array.h>

namespace dmPlatform
{
    enum HatDirection
    {
        HAT_UP         = 1 << 0,
        HAT_RIGHT      = 1 << 1,
        HAT_DOWN       = 1 << 2,
        HAT_LEFT       = 1 << 3,
        HAT_VERTICAL   = HAT_UP | HAT_DOWN,
        HAT_HORIZONTAL = HAT_LEFT | HAT_RIGHT,
    };

    // Normalize [-32768, 32767] to [-1, 1]. The half step puts -1 and 0 equally far from center.
    static float SignedAxis(LONG value)
    {
        return ((float)value + 0.5f) / 32767.5f;
    }

    static void AppendHat(Win32JoystickPacket* packet, uint8_t mask)
    {
        packet->m_Hats[packet->m_HatCount++] = mask;
        for (uint32_t direction = 0; direction < 4; ++direction)
        {
            packet->m_Buttons[packet->m_ButtonCount++] = (mask >> direction) & 1;
        }
    }

    void DecodeWin32XInput(const XINPUT_GAMEPAD& state, Win32JoystickPacket* packet)
    {
        packet->m_IsXInput = true;
        packet->m_AxisCount = 6;
        packet->m_Axes[0] = SignedAxis(state.sThumbLX);
        packet->m_Axes[1] = -SignedAxis(state.sThumbLY);
        packet->m_Axes[2] = SignedAxis(state.sThumbRX);
        packet->m_Axes[3] = -SignedAxis(state.sThumbRY);
        packet->m_Axes[4] = state.bLeftTrigger / 127.5f - 1.0f;
        packet->m_Axes[5] = state.bRightTrigger / 127.5f - 1.0f;

        static const WORD buttons[] = {
            XINPUT_GAMEPAD_A,
            XINPUT_GAMEPAD_B,
            XINPUT_GAMEPAD_X,
            XINPUT_GAMEPAD_Y,
            XINPUT_GAMEPAD_LEFT_SHOULDER,
            XINPUT_GAMEPAD_RIGHT_SHOULDER,
            XINPUT_GAMEPAD_BACK,
            XINPUT_GAMEPAD_START,
            XINPUT_GAMEPAD_LEFT_THUMB,
            XINPUT_GAMEPAD_RIGHT_THUMB,
        };
        packet->m_ButtonCount = DM_ARRAY_SIZE(buttons);
        for (uint32_t i = 0; i < packet->m_ButtonCount; ++i)
        {
            packet->m_Buttons[i] = (state.wButtons & buttons[i]) != 0;
        }

        uint8_t mask = 0;
        if (state.wButtons & XINPUT_GAMEPAD_DPAD_UP)
        {
            mask |= HAT_UP;
        }

        if (state.wButtons & XINPUT_GAMEPAD_DPAD_RIGHT)
        {
            mask |= HAT_RIGHT;
        }

        if (state.wButtons & XINPUT_GAMEPAD_DPAD_DOWN)
        {
            mask |= HAT_DOWN;
        }

        if (state.wButtons & XINPUT_GAMEPAD_DPAD_LEFT)
        {
            mask |= HAT_LEFT;
        }

        // Opposite directions on the same axis cancel each other.
        if ((mask & HAT_VERTICAL) == HAT_VERTICAL)
        {
            mask &= ~HAT_VERTICAL;
        }

        if ((mask & HAT_HORIZONTAL) == HAT_HORIZONTAL)
        {
            mask &= ~HAT_HORIZONTAL;
        }

        packet->m_HatCount = 0;
        AppendHat(packet, mask);
    }

    void DecodeWin32DirectInput(const DIJOYSTATE2& state, const Win32DirectControls& controls, Win32JoystickPacket* packet)
    {
        packet->m_IsXInput = false;
        const LONG axes[] = { state.lX, state.lY, state.lZ, state.lRx, state.lRy, state.lRz, state.rglSlider[0], state.rglSlider[1] };
        packet->m_AxisCount = 0;
        for (uint32_t i = 0; i < DM_ARRAY_SIZE(axes); ++i)
        {
            if (controls.m_AxisMask & (1 << i))
            {
                packet->m_Axes[packet->m_AxisCount++] = SignedAxis(axes[i]);
            }
        }

        packet->m_ButtonCount = controls.m_ButtonCount;
        for (uint32_t i = 0; i < packet->m_ButtonCount; ++i)
        {
            packet->m_Buttons[i] = (state.rgbButtons[i] & 0x80) != 0;
        }

        static const uint8_t directions[] = {
            HAT_UP,
            HAT_UP | HAT_RIGHT,
            HAT_RIGHT,
            HAT_RIGHT | HAT_DOWN,
            HAT_DOWN,
            HAT_DOWN | HAT_LEFT,
            HAT_LEFT,
            HAT_LEFT | HAT_UP,
        };
        packet->m_HatCount = 0;
        for (uint32_t i = 0; i < controls.m_HatCount; ++i)
        {
            // DirectInput reports clockwise hundredths of a degree. Each step is 45 degrees.
            // A centered POV has a low word of 0xffff, outside the eight directions.
            uint32_t direction = LOWORD(state.rgdwPOV[i]) / 4500;
            AppendHat(packet, direction < DM_ARRAY_SIZE(directions) ? directions[direction] : 0);
        }
    }

}
