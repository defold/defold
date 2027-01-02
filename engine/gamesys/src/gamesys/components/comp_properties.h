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

#ifndef DM_GAMESYS_COMP_PROPERTIES_H
#define DM_GAMESYS_COMP_PROPERTIES_H

#include <stddef.h>
#include <dmsdk/dlib/hash.h>

#ifdef __cplusplus
extern "C" {
#endif

// The offset is relative to the live component. Flags are component-specific
// and apply to both the field and its elements.
typedef struct ComponentPropertyDesc
{
    const char* m_Name;
    uint16_t    m_Offset;
    uint8_t     m_Flags;
    uint8_t     m_Count; // 1 for a number, 3 or 4 for a vector
} ComponentPropertyDesc;

#define DM_COMPONENT_NUMBER(name, offset, flags) { name, offset, flags, 1 }
#define DM_COMPONENT_VECTOR3(name, offset, flags) { name, offset, flags, 3 }
#define DM_COMPONENT_VECTOR4(name, offset, flags) { name, offset, flags, 4 }

typedef struct ComponentProperties* HComponentProperties;

typedef struct ComponentProperty
{
    const dmhash_t* m_Elements;
    uint16_t        m_Offset;
    uint8_t         m_Flags;
    uint8_t         m_Count;
} ComponentProperty;

// Register once per component type. The descriptors are only needed during this
// call. The caller owns the returned handle, or gets null if allocation fails.
HComponentProperties GameSystemRegisterComponentProperties(uint32_t count, const ComponentPropertyDesc* descs);

// Releases the table and invalidates all borrowed entries.
void GameSystemUnregisterComponentProperties(HComponentProperties properties);

// Returns a borrowed entry valid until the table is unregistered, or null on a miss.
const ComponentProperty* GameSystemFindComponentProperty(HComponentProperties properties, dmhash_t id);

#ifdef __cplusplus
}
#endif

#endif // DM_GAMESYS_COMP_PROPERTIES_H
