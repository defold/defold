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

#ifndef DM_HID_GAMEPAD_DRIVER_PLATFORM_H
#define DM_HID_GAMEPAD_DRIVER_PLATFORM_H

#include "hid_native_private.h"

namespace dmHID
{
    // One entry per platform slot, reset before reporting each new connection.
    struct PlatformGamepadDevice
    {
        int      m_Id;
        Gamepad* m_Gamepad;
#if defined(DM_PLATFORM_WINDOWS)
        GamepadGuid m_AutomaticGuid;
        char        m_AutomaticName[MAX_GAMEPAD_NAME_LENGTH];
        bool        m_IsXInput;
        bool        m_HasAutomaticIdentity;
        bool        m_HasDatabaseMapping;
#elif defined(ANDROID)
        AndroidGamepadMapping m_AndroidMapping;
#endif
    };

    void        ConfigurePlatformGamepad(PlatformGamepadDevice* device);
    void        UpdatePlatformGamepad(HContext context, PlatformGamepadDevice* device, uint8_t* buttons);
    const char* GetPlatformGamepadName(HContext context, PlatformGamepadDevice* device);
    bool        GetPlatformGamepadGuid(HContext context, PlatformGamepadDevice* device, GamepadGuid* guid);
    uint32_t    GetPlatformGamepadMappingSupport(HContext context, PlatformGamepadDevice* device);
    void        SetPlatformGamepadMapping(HContext context, PlatformGamepadDevice* device, const char* mapping);
}

#endif
