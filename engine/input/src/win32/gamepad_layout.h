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

#ifndef DM_INPUT_GAMEPAD_LAYOUT_WIN32_H
#define DM_INPUT_GAMEPAD_LAYOUT_WIN32_H

#include <stdlib.h>
#include <string.h>

#include <dlib/dstrings.h>
#include <dlib/hash.h>
#include "../input_private.h"

namespace dmInput
{
    // Bob used to normalize certain Windows rows without saving that decision. Replay
    // its source checks once while loading an old asset, independently of assigned buttons.
    static void ReadPreviousGamepadLayout(GamepadConfig* config, const char* mapping)
    {
        static const uint8_t xinput_guid[sizeof(dmHID::GamepadGuid)] = { 'x', 'i', 'n', 'p', 'u', 't', 1 };
        if (memcmp(&config->m_Guid, xinput_guid, sizeof(xinput_guid)) == 0)
        {
            config->m_Layout = dmInputDDF::GAMEPAD_LAYOUT_XINPUT;
            return;
        }

        GamepadInput& left = config->m_Inputs[dmInputDDF::GAMEPAD_LTRIGGER];
        GamepadInput& right = config->m_Inputs[dmInputDDF::GAMEPAD_RTRIGGER];
        const bool shared_z = left.m_Index == 2 && right.m_Index == 2 && left.m_Scale && right.m_Scale;
        const bool microsoft = config->m_Guid.m_Vendor == 0x045e;
        const char* controls = strchr(mapping + dmHID::MAX_GAMEPAD_GUID_LENGTH + 1, ',');
        if (!controls || (!microsoft && !shared_z))
        {
            return;
        }

        static const char* names[] = { "a", "b", "leftx", "lefty", "rightx", "righty" };
        static const char* values[] = { "b0", "b1", "a0", "a1", "a3", "a4" };
        uint32_t found = 0;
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
            if (*value == '+' || *value == '-')
            {
                ++value;
                if (shared_z && dmStrCaseCmp(value, "a2") == 0)
                {
                    GamepadInput* trigger = 0;
                    if (dmStrCaseCmp(field, "lefttrigger") == 0)
                    {
                        trigger = &left;
                    }
                    else if (dmStrCaseCmp(field, "righttrigger") == 0)
                    {
                        trigger = &right;
                    }

                    if (trigger)
                    {
                        trigger->m_Clamp = 1;
                        trigger->m_Scale = 0;
                    }
                }
            }

            for (uint32_t i = 0; i < DM_ARRAY_SIZE(names); ++i)
            {
                if (dmStrCaseCmp(field, names[i]) == 0 && dmStrCaseCmp(value, values[i]) == 0)
                {
                    found |= 1U << i;
                }
            }
        }

        free(source);
        if (microsoft && found == (1U << DM_ARRAY_SIZE(names)) - 1)
        {
            config->m_Layout = dmInputDDF::GAMEPAD_LAYOUT_XINPUT;
        }
    }

    // A custom SDL row can share its GUID and most of its controls with the shipped
    // DirectInput row. Only the exact original row is safe to skip for XInput users.
    static bool IsBuiltInWindowsMapping(const char* mapping)
    {
        static const uint64_t mappings[] = {
#include <input/win32_gamepad_mappings.inc>
        };
        uint64_t hash = dmHashBufferNoReverse64(mapping, (uint32_t)strlen(mapping));
        uint32_t first = 0;
        uint32_t last = DM_ARRAY_SIZE(mappings);
        while (first < last)
        {
            uint32_t mid = first + (last - first) / 2;
            if (mappings[mid] < hash)
            {
                first = mid + 1;
            }
            else
            {
                last = mid;
            }
        }

        return first < DM_ARRAY_SIZE(mappings) && mappings[first] == hash;
    }

    static void SetWindowsGamepadLayout(GamepadConfig* config, const char* mapping)
    {
        if (config->m_Layout == dmInputDDF::GAMEPAD_LAYOUT_UNSPECIFIED)
        {
            ReadPreviousGamepadLayout(config, mapping);
        }

        if (config->m_Layout == dmInputDDF::GAMEPAD_LAYOUT_UNSPECIFIED || config->m_Layout == dmInputDDF::GAMEPAD_LAYOUT_PHYSICAL)
        {
            config->m_DirectInputOnly = IsBuiltInWindowsMapping(mapping);
        }
    }

}

#endif
