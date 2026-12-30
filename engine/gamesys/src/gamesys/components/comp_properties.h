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

typedef struct ComponentProperty
{
    const struct ComponentProperty* m_Next;
    dmhash_t                        m_Id;
    const struct ComponentProperty* m_Elements;
    uint16_t                        m_Offset;
    uint8_t                         m_Flags;
    uint8_t                         m_Count;
} ComponentProperty;

typedef struct ComponentPropertyTable
{
    const ComponentProperty** m_Buckets;
    uint32_t                  m_BucketCount;
} ComponentPropertyTable;

// Register once per type. Provide five entries per field (the field, its vector
// elements and .xy) and a non-empty bucket array. The caller owns both arrays
// for the lifetime of the table. Descriptors are only used during registration.
ComponentPropertyTable GameSystemRegisterComponentProperties(uint32_t count, const ComponentPropertyDesc* descs, ComponentProperty* entries,
                                                             uint32_t bucket_count, const ComponentProperty** buckets);

// Reserve two buckets per possible name. In C, call this in the type's setup function.
#define DM_REGISTER_COMPONENT_PROPERTIES(name, descs) \
    enum { name##_COUNT = sizeof(descs) / sizeof((descs)[0]), name##_CAPACITY = 5 * name##_COUNT }; \
    static ComponentProperty name##_ENTRIES[name##_CAPACITY]; \
    static const ComponentProperty* name##_BUCKETS[2 * name##_CAPACITY]; \
    const ComponentPropertyTable name = GameSystemRegisterComponentProperties(name##_COUNT, descs, name##_ENTRIES, 2 * name##_CAPACITY, name##_BUCKETS)

static inline const ComponentProperty* GameSystemFindComponentProperty(const ComponentPropertyTable* table, dmhash_t id)
{
    const ComponentProperty* property = table->m_Buckets[id % table->m_BucketCount];
    while (property && property->m_Id != id)
    {
        property = property->m_Next;
    }

    return property;
}

#ifdef __cplusplus
}
#endif

#endif // DM_GAMESYS_COMP_PROPERTIES_H
