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

#ifndef DM_PLATFORM_WINDOW_LINUX_H
#define DM_PLATFORM_WINDOW_LINUX_H

#include <X11/Xlib.h>
#include <GL/glx.h>

#include "window.hpp"

namespace dmPlatform
{
    // The device owns the strings and arrays until the next poll or raw joystick query.
    struct LinuxJoystickPacket
    {
        const char*    m_Name;
        const char*    m_Guid;
        const float*   m_Axes;
        const uint8_t* m_Hats;
        const uint8_t* m_Buttons;
        uint32_t       m_AxisCount;
        uint32_t       m_HatCount;
        uint32_t       m_ButtonCount;
    };

    LinuxJoystickPacket GetLinuxJoystickPacket(uint32_t index);

    Window     GetX11Window(HWindow window);
    GLXContext GetX11GLXContext(HWindow window);
}

#endif // DM_PLATFORM_WINDOW_LINUX_H
