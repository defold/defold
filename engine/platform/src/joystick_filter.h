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

// The device list below is adapted from SDL's initial_blacklist_devices.
// https://github.com/libsdl-org/SDL/blob/21fc76ca9a89ba898af7e73838098d1155523954/src/joystick/SDL_joystick.c#L360-L480
/*
  Simple DirectMedia Layer
  Copyright (C) 1997-2026 Sam Lantinga <slouken@libsdl.org>

  This software is provided 'as-is', without any express or implied
  warranty.  In no event will the authors be held liable for any damages
  arising from the use of this software.

  Permission is granted to anyone to use this software for any purpose,
  including commercial applications, and to alter it and redistribute it
  freely, subject to the following restrictions:

  1. The origin of this software must not be misrepresented; you must not
     claim that you wrote the original software. If you use this software
     in a product, an acknowledgment in the product documentation would be
     appreciated but is not required.
  2. Altered source versions must be plainly marked as such, and must not be
     misrepresented as being the original software.
  3. This notice may not be removed or altered from any source distribution.
*/

#ifndef DM_PLATFORM_JOYSTICK_FILTER_H
#define DM_PLATFORM_JOYSTICK_FILTER_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
namespace dmPlatform
{
#endif
    // Some peripherals advertise joystick interfaces that cannot supply gamepad input.
    static inline bool ShouldIgnoreJoystick(uint32_t vendor, uint32_t product)
    {
        static const uint16_t devices[][2] = {
            { 0x045e, 0x009d }, // Microsoft Wireless Desktop
            { 0x045e, 0x00b0 }, // Microsoft Digital Media Pro Keyboard
            { 0x045e, 0x00b4 }, // Microsoft Digital Media Keyboard
            { 0x045e, 0x0730 }, // Microsoft Digital Media Keyboard 3000
            { 0x045e, 0x0745 }, // Microsoft 2.4 GHz Transceiver
            { 0x045e, 0x0748 }, // Microsoft SideWinder Transceiver
            { 0x045e, 0x0750 }, // Microsoft Wired Keyboard 600
            { 0x045e, 0x0768 }, // Microsoft SideWinder X4
            { 0x045e, 0x0773 }, // Microsoft Arc Touch Mouse Transceiver
            { 0x045e, 0x07a5 }, // Microsoft Sculpt Ergonomic Keyboard
            { 0x045e, 0x07b2 }, // Microsoft Wireless Keyboard 800
            { 0x045e, 0x0800 }, // Microsoft Nano Transceiver
            { 0x046d, 0xc30a }, // Logitech iTouch
            { 0x04d9, 0xa0df }, // Tek Syndicate Mouse
            { 0x056a, 0x0010 }, // Wacom Graphire ET-0405
            { 0x056a, 0x0011 }, // Wacom Graphire2 ET-0405A
            { 0x056a, 0x0012 }, // Wacom Graphire2 ET-0507A
            { 0x056a, 0x0013 }, // Wacom Graphire3 CTE-430
            { 0x056a, 0x0014 }, // Wacom Graphire3 CTE-630
            { 0x056a, 0x0015 }, // Wacom Graphire4 CTE-440
            { 0x056a, 0x0016 }, // Wacom Graphire4 CTE-640
            { 0x056a, 0x0017 }, // Wacom Bamboo Fun CTE-450
            { 0x056a, 0x0018 }, // Wacom Bamboo Fun CTE-650
            { 0x056a, 0x0019 }, // Wacom Bamboo One
            { 0x056a, 0x00d1 }, // Wacom Bamboo Pen and Touch
            { 0x056a, 0x030e }, // Wacom Intuos Pen
            { 0x09da, 0x054f }, // A4Tech G7 750
            { 0x09da, 0x1410 }, // Bloody AL9
            { 0x09da, 0x3043 }, // Bloody R8A
            { 0x09da, 0x31b5 }, // Bloody TL80
            { 0x09da, 0x3997 }, // Bloody RT7
            { 0x09da, 0x3f8b }, // Bloody V8
            { 0x09da, 0x51f4 }, // Modecom MC-5006
            { 0x09da, 0x5589 }, // A4Tech TL9
            { 0x09da, 0x7b22 }, // Bloody V5
            { 0x09da, 0x7f2d }, // Bloody R3
            { 0x09da, 0x8090 }, // A4Tech X-718BK
            { 0x09da, 0x9033 }, // A4Tech X7 X-705K
            { 0x09da, 0x9066 }, // Sharkoon Fireglider
            { 0x09da, 0x9090 }, // A4Tech XL-730K, XL-750BK and XL-755BK
            { 0x09da, 0x90c0 }, // A4Tech X7 G800V
            { 0x09da, 0xf012 }, // Bloody V7
            { 0x09da, 0xf32a }, // Bloody B540
            { 0x09da, 0xf613 }, // Bloody V2
            { 0x09da, 0xf624 }, // Bloody B120
            { 0x1b1c, 0x1b3c }, // Corsair Harpoon RGB
            { 0x1d57, 0xad03 }, // T3 Air Mouse
            { 0x1e7d, 0x2e4a }, // Roccat Tyon
            { 0x20a0, 0x422d }, // Winkeyless.kr keyboard
            { 0x2516, 0x001f }, // Cooler Master Storm Mizar
            { 0x2516, 0x0028 }, // Cooler Master Storm Alcor
            { 0x04d9, 0x8008 }, // Anne Pro II
            { 0x04d9, 0x8009 }, // Anne Pro II
            { 0x04d9, 0xa292 }, // Anne Pro II
            { 0x04d9, 0xa293 }, // Anne Pro II
            { 0x04f2, 0xa13c }, // HP Deluxe Webcam
            { 0x1532, 0x0266 }, // Razer Huntsman V2 Analog
            { 0x1532, 0x0282 }, // Razer Huntsman Mini Analog
            { 0x256c, 0x006d }, // Huion GS1331
            { 0x256c, 0x006e }, // Huion Kamvas Pro 22
            { 0x26ce, 0x01a2 }, // ASRock LED Controller
            { 0x3297, 0x1969 }, // Moonlander MK1
            { 0x3434, 0x0121 }, // Keychron Q3
            { 0x3434, 0x0163 }, // Keychron Q6
            { 0x3434, 0x0211 }, // Keychron K1 Pro
            { 0x3434, 0x02a0 }, // Keychron K10 Pro
            { 0x3434, 0x0353 }, // Keychron V5
            { 0x3434, 0xd030 }, // Keychron Link

            // ASUS ROG Pugio II and its wireless receiver each expose five gamepads (#14148).
            { 0x0b05, 0x1906 },
            { 0x0b05, 0x1908 },
        };

        for (unsigned i = 0; i < sizeof(devices) / sizeof(devices[0]); ++i)
        {
            if (devices[i][0] == vendor && devices[i][1] == product)
            {
                return true;
            }
        }

        return false;
    }

#ifdef __cplusplus
}
#endif

#endif // DM_PLATFORM_JOYSTICK_FILTER_H
