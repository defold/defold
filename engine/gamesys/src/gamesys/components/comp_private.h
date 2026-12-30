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

#ifndef DM_GAMESYS_COMP_PRIVATE_H
#define DM_GAMESYS_COMP_PRIVATE_H

#include <dlib/hash.h>
#include <dlib/hashtable.h>
#include <gameobject/gameobject.h>
#include <dmsdk/gameobject/component.h>
#include <dmsdk/dlib/align.h>
#include <dmsdk/dlib/vmath.h>
#include <dmsdk/gamesys/property.h>
#include <dmsdk/gamesys/render_constants.h>

namespace dmGameSystem
{
    struct MaterialResource;

    // The offset is relative to the live component. Flags are component-specific
    // and apply to both the field and its elements.
    struct ComponentProperty
    {
        const dmhash_t* m_Elements;
        uint16_t        m_Offset;
        uint8_t         m_Flags;
        uint8_t         m_Count; // 1 for a number, 2 for .xy, 3 or 4 for a vector
    };

    // Register float, Vector3 and Vector4 members with offsetof.
    struct ComponentPropertyDesc
    {
        dmhash_t m_Id;
        dmhash_t m_Elements[4];
        uint16_t m_Offset;
        uint8_t  m_Flags;
        uint8_t  m_Count;
    };

#define DM_COMPONENT_VECTOR3(name, offset, flags) \
    { dmHashString64(name), { dmHashString64(name ".x"), dmHashString64(name ".y"), dmHashString64(name ".z"), dmHashString64(name ".xy") }, offset, flags, 3 }

#define DM_COMPONENT_VECTOR4(name, offset, flags) \
    { dmHashString64(name), { dmHashString64(name ".x"), dmHashString64(name ".y"), dmHashString64(name ".z"), dmHashString64(name ".w") }, offset, flags, 4 }

#define DM_COMPONENT_NUMBER(name, offset, flags) \
    { dmHashString64(name), {}, offset, flags, 1 }

    typedef dmHashTable<dmhash_t, ComponentProperty> ComponentPropertyTable;

    void RegisterComponentProperties(ComponentPropertyTable& table, const ComponentPropertyDesc* properties, uint32_t count);

    // The table borrows the static declarations for animation element ids. A vector
    // takes up to five entries including its individual elements and .xy.
    template <uint32_t N>
    struct ComponentProperties
    {
        static const uint32_t CAPACITY = 5 * N;

        uint8_t DM_ALIGNED(8)  m_Storage[ComponentPropertyTable::GetMemorySize(2 * CAPACITY, CAPACITY)];
        ComponentPropertyTable m_Table;

        explicit ComponentProperties(const ComponentPropertyDesc (&properties)[N])
        : m_Table(m_Storage, 2 * CAPACITY, CAPACITY)
        {
            RegisterComponentProperties(m_Table, properties, N);
        }

        const ComponentProperty* Get(dmhash_t id) const
        {
            return m_Table.Get(id);
        }

    };

    dmGameObject::PropertyResult GetComponentProperty(const void* component, const ComponentProperty* property, dmGameObject::PropertyDesc& out);
    dmGameObject::PropertyResult SetComponentProperty(void* component, const ComponentProperty* property, const dmGameObject::PropertyVar& value);

    // The component owns the override and the lazily allocated constants.
    dmGameObject::PropertyResult GetMaterialProperty(const dmGameObject::ComponentGetPropertyParams& params, MaterialResource* material, HComponentRenderConstants constants, dmGameObject::PropertyDesc& out);
    dmGameObject::PropertyResult SetMaterialProperty(const dmGameObject::ComponentSetPropertyParams& params, MaterialResource* default_material, MaterialResource** override_material, HComponentRenderConstants* constants);

    // Render constants
    void CopyRenderConstants(HComponentRenderConstants dst, HComponentRenderConstants src);

    // Rebuild the component's named buffer before copying it into a frame or drawing inline.
    dmRender::HNamedConstantBuffer UpdateRenderConstantsNamedBuffer(HComponentRenderConstants constants);

    // The buffer handed to the render object by EnableRenderObjectConstants. Components can write
    // constants straight to it that aren't part of the component's own render constants.
    dmRender::HNamedConstantBuffer GetRenderConstantsNamedBuffer(HComponentRenderConstants constants);
}

#endif // DM_GAMESYS_COMP_PRIVATE_H
