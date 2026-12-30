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

#include <dlib/array.h>
#include <dlib/hash.h>
#include <dlib/hashtable.h>
#include <gameobject/gameobject.h>
#include <dmsdk/gameobject/component.h>
#include <dmsdk/dlib/vmath.h>
#include <dmsdk/gamesys/property.h>
#include <dmsdk/gamesys/render_constants.h>
#include "comp_properties.h"

struct ComponentProperties
{
    dmHashTable64<ComponentProperty> m_Table;
    dmArray<dmhash_t>                m_Elements;
};

namespace dmGameSystem
{
    struct MaterialResource;

    // Built-in component types own their registrations for the life of the module.
    struct ComponentPropertyRegistration
    {
        HComponentProperties m_Handle;

        ~ComponentPropertyRegistration()
        {
            GameSystemUnregisterComponentProperties(m_Handle);
        }

    };

    inline const ComponentProperty* FindComponentProperty(HComponentProperties properties, dmhash_t id)
    {
        return properties ? properties->m_Table.Get(id) : 0;
    }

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
