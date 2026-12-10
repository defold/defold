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

#ifndef DM_SCRIPT_INSTANCE_H
#define DM_SCRIPT_INSTANCE_H

#include <dlib/message.h>

namespace dmScript
{
    extern const char SCRIPT_INSTANCE_NAME_GAMEOBJECT[];
    extern const char SCRIPT_INSTANCE_NAME_GUI[];
    extern const char SCRIPT_INSTANCE_NAME_RENDER[];

    extern const uint32_t SCRIPT_INSTANCE_TYPE_GAMEOBJECT;
    extern const uint32_t SCRIPT_INSTANCE_TYPE_GUI;
    extern const uint32_t SCRIPT_INSTANCE_TYPE_RENDER;

    // Common first member of native script instances.
    struct ScriptInstance
    {
        uint32_t       m_Type; // Hash of the registered userdata type name.
        // A zero socket indicates an unset URL.
        dmMessage::URL m_URL;
    };

    // The returned URL belongs to the instance and is valid for its lifetime.
    inline const dmMessage::URL& GetURL(const ScriptInstance* instance)
    {
        return instance->m_URL;
    }

    // Copies the sender URL into the instance.
    inline void SetURL(ScriptInstance* instance, const dmMessage::URL& url)
    {
        instance->m_URL = url;
    }

    // Leave an unset URL for the owning component to populate at init.
    inline void RefreshURLSocket(ScriptInstance* instance, dmMessage::HSocket socket)
    {
        if (instance->m_URL.m_Socket)
        {
            instance->m_URL.m_Socket = socket;
        }
    }

}

#endif // DM_SCRIPT_INSTANCE_H
