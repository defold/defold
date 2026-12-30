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

#ifndef DM_GAMESYS_COMP_LABEL_H
#define DM_GAMESYS_COMP_LABEL_H

#include <gameobject/component.h>
#include <dmsdk/font/text_layout.h>
#include <font/text_curve.hpp>

namespace dmRender
{
    struct TextMetrics;
}

namespace dmGameSystem
{
    struct ComponentRenderType;
    struct LabelContext;

    /** Set the callbacks that capture label data and submit it to the text renderer. */
    void GetLabelRenderType(const LabelContext& context, ComponentRenderType* type);

    dmGameObject::CreateResult CompLabelNewWorld(const dmGameObject::ComponentNewWorldParams& params);

    dmGameObject::CreateResult CompLabelDeleteWorld(const dmGameObject::ComponentDeleteWorldParams& params);

    dmGameObject::CreateResult CompLabelCreate(const dmGameObject::ComponentCreateParams& params);

    dmGameObject::CreateResult CompLabelDestroy(const dmGameObject::ComponentDestroyParams& params);

    dmGameObject::CreateResult CompLabelAddToUpdate(const dmGameObject::ComponentAddToUpdateParams& params);

    void*                       CompLabelGetComponent(const dmGameObject::ComponentGetParams& params);

    dmGameObject::UpdateResult CompLabelUpdate(const dmGameObject::ComponentsUpdateParams& params, dmGameObject::ComponentsUpdateResult& update_result);

    dmGameObject::UpdateResult CompLabelLateUpdate(const dmGameObject::ComponentsUpdateParams& params, dmGameObject::ComponentsUpdateResult& update_result);

    dmGameObject::UpdateResult   CompLabelOnMessage(const dmGameObject::ComponentOnMessageParams& params);

    dmGameObject::InputResult    CompLabelOnInput(const dmGameObject::ComponentOnInputParams& params);

    void                         CompLabelOnReload(const dmGameObject::ComponentOnReloadParams& params);

    dmGameObject::PropertyResult CompLabelGetProperty(const dmGameObject::ComponentGetPropertyParams& params, dmGameObject::PropertyDesc& out_value);

    dmGameObject::PropertyResult CompLabelSetProperty(const dmGameObject::ComponentSetPropertyParams& params);

    // For scripting
    struct LabelComponent;

    const char*      CompLabelGetText(const LabelComponent* component);
    HTextLayout      CompLabelGetTextLayout(LabelComponent* component);
    // Retains the supplied curve and releases the previous mapping. Null clears it.
    void             CompLabelSetCurve(LabelComponent* component, HFontTextCurve curve);

    // Resolves the object's lower-left corner after arc/curve mapping, before component scale and rotation.
    // The layout and its object are borrowed from the caller; this does not prepare or replace the layout.
    uint8_t          CompLabelGetLayoutObjectPosition(const LabelComponent* component, HTextLayout layout, const TextLayoutObject* object, dmVMath::Point3* position);

    dmVMath::Matrix4 CompLabelLocalTransform(const dmVMath::Point3& position, const dmVMath::Quat& rotation, const dmVMath::Vector3& scale, const dmVMath::Vector3& size, uint32_t pivot);

    void             CompLabelIterProperties(dmGameObject::SceneNodePropertyIterator* pit, dmGameObject::SceneNode* node);

    // For testing
    void CompLabelGetTextMetrics(const LabelComponent* component, dmRender::TextMetrics& metrics);
} // namespace dmGameSystem

#endif // DM_GAMESYS_COMP_LABEL_H
