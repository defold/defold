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

#ifndef DM_GAMESYS_FACTORY_H
#define DM_GAMESYS_FACTORY_H

#include <gameobject/component.h>
#include <gameobject/gameobject.h>
#include <dmsdk/gamesys/components/comp_factory.h>

namespace dmGameSystem
{
    dmGameObject::CreateResult      CompFactoryNewWorld(const dmGameObject::ComponentNewWorldParams& params);
    dmGameObject::CreateResult      CompFactoryDeleteWorld(const dmGameObject::ComponentDeleteWorldParams& params);
    dmGameObject::CreateResult      CompFactoryCreate(const dmGameObject::ComponentCreateParams& params);
    dmGameObject::CreateResult      CompFactoryDestroy(const dmGameObject::ComponentDestroyParams& params);
    dmGameObject::CreateResult      CompFactoryAddToUpdate(const dmGameObject::ComponentAddToUpdateParams& params);
    dmGameObject::UpdateResult      CompFactoryUpdate(const dmGameObject::ComponentsUpdateParams& params, dmGameObject::ComponentsUpdateResult& update_result);
    dmGameObject::UpdateResult      CompFactoryOnMessage(const dmGameObject::ComponentOnMessageParams& params);
    dmGameObject::PropertyResult    CompFactoryGetProperty(const dmGameObject::ComponentGetPropertyParams& params, dmGameObject::PropertyDesc& out_value);
    void*                           CompFactoryGetComponent(const dmGameObject::ComponentGetParams& params);

    enum CompFactoryResult
    {
        COMP_FACTORY_RESULT_OK,
        COMP_FACTORY_RESULT_LOAD_ERROR,
        COMP_FACTORY_RESULT_LOAD_CANCELLED,
        COMP_FACTORY_RESULT_UNLOAD_WHILE_LOADING,
        COMP_FACTORY_RESULT_STATIC_PROTOTYPE,
        COMP_FACTORY_RESULT_PROTOTYPE_WHILE_LOADING,
        COMP_FACTORY_RESULT_INVALID_PROTOTYPE_EXT,
        COMP_FACTORY_RESULT_PROTOTYPE_LOAD_ERROR,
    };

    struct FactoryLoadRequest
    {
        // Required. The component uses the callback to identify a pending load.
        void  (*m_Callback)(void* user_data, CompFactoryResult result);
        void* m_UserData;
    };

    dmGameObject::ComponentLookupResult CompFactoryResolve(dmGameObject::HCollection collection, const dmMessage::URL& receiver,
                                                           HFactoryWorld* out_world, HFactoryComponent* out_component, const char** out_actual_type);
    // On success the component copies the request. The caller keeps the user data alive until the callback runs.
    // Destruction reports LOAD_CANCELLED and rejects new loads. A failed start does not invoke the callback.
    CompFactoryResult CompFactoryLoad(HFactoryWorld world, HFactoryComponent component, const FactoryLoadRequest& request);
    CompFactoryResult CompFactoryUnload(HFactoryWorld world, HFactoryComponent component);
    // A null path restores the prototype from the factory resource.
    CompFactoryResult CompFactorySetPrototype(HFactoryWorld world, HFactoryComponent component, const char* path);

}

#endif
