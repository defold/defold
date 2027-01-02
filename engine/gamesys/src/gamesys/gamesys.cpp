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

#include "gamesys.h"

#include "gamesys_private.h"
#include "gamesys_context_private.h"

#include <dmsdk/dlib/log.h>
#include <dlib/static_assert.h>
#include <dlib/profile.h>
#include <gameobject/gameobject.h>
#include <graphics/graphics.h>
#include <input/input.h>
#include <render/render.h>
#include <dmsdk/resource/resource.h>

#include "resources/res_collection_proxy.h"
#include "resources/res_texture.h"
#include "resources/res_shader_program.h"
#include "resources/res_model.h"
#include "resources/res_buffer.h"
#include "resources/res_mesh.h"
#include "resources/res_material.h"
#include "resources/res_compute.h"
#include "resources/res_collision_object.h"
#include "resources/res_convex_shape.h"
#include "resources/res_sound.h"
#include "resources/res_camera.h"
#include "resources/res_input_binding.h"
#include "resources/res_gamepad_map.h"
#include "resources/res_factory.h"
#include "resources/res_collection_factory.h"
#include "resources/res_render_script.h"
#include "resources/res_render_target.h"
#include "resources/res_render_prototype.h"
#include "resources/res_sprite.h"
#include "resources/res_textureset.h"
#include "resources/res_tilegrid.h"
#include "resources/res_meshset.h"
#include "resources/res_model_buffers.h"
#include "resources/res_skeleton.h"
#include "resources/res_rig_scene.h"
#include "resources/res_display_profiles.h"
#include "resources/res_label.h"
#include "resources/res_glyph_bank.h"

#include "components/comp_private.h"
#include "components/comp_collection_proxy.h"
#include "components/comp_collision_object.h"
#include "components/comp_model.h"
#include "components/comp_mesh.h"
#include "components/comp_camera.h"
#include "components/comp_factory.h"
#include "components/comp_collection_factory.h"
#include "components/comp_sprite.h"
#include "components/comp_tilegrid.h"
#include "components/comp_label.h"

DM_PROPERTY_GROUP(rmtp_Components, "Gameobject Components", 0);

namespace dmGameSystem
{
#define DEFINE_EXT_CONSTANTS(prefix, ext)              \
        const char* prefix##_EXT = ext;                \
        const dmhash_t prefix##_EXT_HASH = dmHashString64(ext);

    // Definitions (see declarations in gamesys_private.h)
    DEFINE_EXT_CONSTANTS(COLLECTION_FACTORY,   "collectionfactoryc")
    DEFINE_EXT_CONSTANTS(COLLISION_OBJECT,     "collisionobjectc")
    DEFINE_EXT_CONSTANTS(FACTORY,              "factoryc")
    DEFINE_EXT_CONSTANTS(FONT,                 "fontc")
    DEFINE_EXT_CONSTANTS(MATERIAL,             "materialc")
    DEFINE_EXT_CONSTANTS(BUFFER,               "bufferc")
    DEFINE_EXT_CONSTANTS(MODEL,                "modelc")
    DEFINE_EXT_CONSTANTS(TEXTURE,              "texturec")
    DEFINE_EXT_CONSTANTS(TEXTURE_SET,          "texturesetc")
    DEFINE_EXT_CONSTANTS(TILE_MAP,             "tilemapc")
    DEFINE_EXT_CONSTANTS(RENDER_TARGET,        "render_targetc")
    DEFINE_EXT_CONSTANTS(COLLECTION_PROXY,     "collectionproxyc")

#undef DEFINE_EXT_CONSTANTS

    const dmhash_t PROP_FONT        = dmHashString64("font");
    const dmhash_t PROP_FONTS       = dmHashString64("fonts");
    const dmhash_t PROP_IMAGE       = dmHashString64("image");
    const dmhash_t PROP_MATERIAL    = dmHashString64("material");
    const dmhash_t PROP_MATERIALS   = dmHashString64("materials");
    const dmhash_t PROP_TEXTURE[dmRender::RenderObject::MAX_TEXTURE_COUNT] = {
        dmHashString64("texture0"),
        dmHashString64("texture1"),
        dmHashString64("texture2"),
        dmHashString64("texture3"),
        dmHashString64("texture4"),
        dmHashString64("texture5"),
        dmHashString64("texture6"),
        dmHashString64("texture7"),
        dmHashString64("texture8"),
        dmHashString64("texture9"),
        dmHashString64("texture10"),
        dmHashString64("texture11"),
        dmHashString64("texture12"),
        dmHashString64("texture13"),
        dmHashString64("texture14"),
        dmHashString64("texture15"),
    };
    const dmhash_t PROP_TEXTURES    = dmHashString64("textures");
    const dmhash_t PROP_TILE_SOURCE = dmHashString64("tile_source");
    const dmhash_t PROP_ANIMATION   = dmHashString64("animation");

    static bool IsRenderResourceDestroyOwner(void* context)
    {
        dmRender::HRenderExecution execution = dmRender::GetRenderExecution((dmRender::HRenderContext)context);
        return dmRender::IsRenderExecutionOwner(execution, dmRender::EXECUTION_OWNER_RENDER);
    }

    dmResource::Result RegisterResourceTypes(dmResource::HFactory factory, dmRender::HRenderContext render_context, dmInput::HContext input_context, PhysicsContext* physics_context, ModelContext* model_context)
    {
        dmResource::Result e;

#define REGISTER_RESOURCE_TYPE(extension, context, preload_func, create_func, post_create_func, destroy_func, recreate_func)\
    e = dmResource::RegisterType(factory, extension, context, preload_func, create_func, post_create_func, destroy_func, recreate_func);\
    if( e != dmResource::RESULT_OK )\
    {\
        dmLogFatal("Unable to register resource type: %s (%s)", extension, dmResource::ResultToString(e));\
        return e;\
    }\

        dmGraphics::HContext graphics_context = dmRender::GetGraphicsContext(render_context);

        REGISTER_RESOURCE_TYPE("convexshapec", physics_context, 0, ResConvexShapeCreate, 0, ResConvexShapeDestroy, ResConvexShapeRecreate);
        REGISTER_RESOURCE_TYPE("collisionobjectc", physics_context, 0, ResCollisionObjectCreate, 0, ResCollisionObjectDestroy, ResCollisionObjectRecreate);
        REGISTER_RESOURCE_TYPE("collectionproxyc", 0, 0, ResCollectionProxyCreate, 0, ResCollectionProxyDestroy, ResCollectionProxyRecreate);
        // particlefxc: res_particlefx.cpp
        REGISTER_RESOURCE_TYPE("texturec", graphics_context, ResTexturePreload, ResTextureCreate, ResTexturePostCreate, ResTextureDestroy, ResTextureRecreate);
        REGISTER_RESOURCE_TYPE("spc", graphics_context, ResShaderProgramPreload, ResShaderProgramCreate, 0, ResShaderProgramDestroy, ResShaderProgramRecreate);
        // fontc: res_font.cpp
        REGISTER_RESOURCE_TYPE("bufferc", graphics_context, ResBufferPreload, ResBufferCreate, 0, ResBufferDestroy, ResBufferRecreate);
        // datac: res_data.cpp
        REGISTER_RESOURCE_TYPE("meshc", graphics_context, ResMeshPreload, ResMeshCreate, 0, ResMeshDestroy, ResMeshRecreate);
        REGISTER_RESOURCE_TYPE("modelc", model_context, ResModelPreload, ResModelCreate, 0, ResModelDestroy, ResModelRecreate);
        REGISTER_RESOURCE_TYPE("modelbuffersc", graphics_context, ResModelBuffersPreload, ResModelBuffersCreate, 0, ResModelBuffersDestroy, ResModelBuffersRecreate);
        REGISTER_RESOURCE_TYPE("materialc", render_context, ResMaterialPreload, ResMaterialCreate, 0, ResMaterialDestroy, ResMaterialRecreate);
        REGISTER_RESOURCE_TYPE("computec", render_context, ResComputePreload, ResComputeCreate, 0, ResComputeDestroy, ResComputeRecreate);

        // guic: res_gui.cpp
        // gui_scriptc: res_gui_script.cpp
        REGISTER_RESOURCE_TYPE("glyph_bankc", 0, ResGlyphBankPreload, ResGlyphBankCreate, 0, ResGlyphBankDestroy, ResGlyphBankRecreate);
        REGISTER_RESOURCE_TYPE("soundc", 0, ResSoundPreload, ResSoundCreate, 0, ResSoundDestroy, ResSoundRecreate);
        REGISTER_RESOURCE_TYPE("camerac", 0, 0, ResCameraCreate, 0, ResCameraDestroy, ResCameraRecreate);
        REGISTER_RESOURCE_TYPE("input_bindingc", input_context, 0, ResInputBindingCreate, 0, ResInputBindingDestroy, ResInputBindingRecreate);
        REGISTER_RESOURCE_TYPE("gamepadsc", 0, 0, ResGamepadMapCreate, 0, ResGamepadMapDestroy, ResGamepadMapRecreate);
        REGISTER_RESOURCE_TYPE("factoryc", 0, ResFactoryPreload, ResFactoryCreate, 0, ResFactoryDestroy, ResFactoryRecreate);
        REGISTER_RESOURCE_TYPE("collectionfactoryc", 0, ResCollectionFactoryPreload, ResCollectionFactoryCreate, 0, ResCollectionFactoryDestroy, ResCollectionFactoryRecreate);
        REGISTER_RESOURCE_TYPE("labelc", 0, ResLabelPreload, ResLabelCreate, 0, ResLabelDestroy, ResLabelRecreate);
        REGISTER_RESOURCE_TYPE("render_scriptc", render_context, 0, ResRenderScriptCreate, 0, ResRenderScriptDestroy, ResRenderScriptRecreate);
        REGISTER_RESOURCE_TYPE("render_targetc", render_context, ResRenderTargetPreload, ResRenderTargetCreate, 0, ResRenderTargetDestroy, ResRenderTargetRecreate);
        REGISTER_RESOURCE_TYPE("renderc", render_context, 0, ResRenderPrototypeCreate, 0, ResRenderPrototypeDestroy, ResRenderPrototypeRecreate);
        REGISTER_RESOURCE_TYPE("spritec", 0, ResSpritePreload, ResSpriteCreate, 0, ResSpriteDestroy, ResSpriteRecreate);
        REGISTER_RESOURCE_TYPE("texturesetc", physics_context, ResTextureSetPreload, ResTextureSetCreate, 0, ResTextureSetDestroy, ResTextureSetRecreate);
        // tilemapc: res_tilegrid.cpp
        REGISTER_RESOURCE_TYPE("meshsetc", 0, ResMeshSetPreload, ResMeshSetCreate, 0, ResMeshSetDestroy, ResMeshSetRecreate);
        REGISTER_RESOURCE_TYPE("skeletonc", 0, ResSkeletonPreload, ResSkeletonCreate, 0, ResSkeletonDestroy, ResSkeletonRecreate);
        REGISTER_RESOURCE_TYPE("rigscenec", 0, ResRigScenePreload, ResRigSceneCreate, 0, ResRigSceneDestroy, ResRigSceneRecreate);
        REGISTER_RESOURCE_TYPE("display_profilesc", render_context, 0, ResDisplayProfilesCreate, 0, ResDisplayProfilesDestroy, ResDisplayProfilesRecreate);

#undef REGISTER_RESOURCE_TYPE

        // Opt the GPU-backed types into recreation after a graphics context restore
        // (render.reload_resources). Types not listed here either own no GPU objects (compute
        // programs reference their shader programs and textures as resources of their own), are
        // restored elsewhere (render targets — by RecreateGraphicsHandles, glyph caches — as text is
        // drawn), or must keep their handles unswapped (materials). Extensions opt their own types in the
        // same way from their type register functions.
#define SET_GRAPHICS_RESTORE_ORDER(extension, order)\
    {\
        HResourceType type;\
        if (ResourceGetTypeFromExtension(factory, extension, &type) == RESOURCE_RESULT_OK)\
        {\
            ResourceTypeSetGraphicsRestoreOrder(type, order);\
        }\
    }\

        SET_GRAPHICS_RESTORE_ORDER("texturec",      RESOURCE_GRAPHICS_RESTORE_ORDER_TEXTURES);
        SET_GRAPHICS_RESTORE_ORDER("spc",           RESOURCE_GRAPHICS_RESTORE_ORDER_PROGRAMS);
        SET_GRAPHICS_RESTORE_ORDER("meshc",         RESOURCE_GRAPHICS_RESTORE_ORDER_BUFFERS);
        SET_GRAPHICS_RESTORE_ORDER("modelbuffersc", RESOURCE_GRAPHICS_RESTORE_ORDER_BUFFERS);

#undef SET_GRAPHICS_RESTORE_ORDER

        // Final release clears inherited bindings on the inline render owner.
        const char* bound_types[] = { MATERIAL_EXT, "computec", RENDER_TARGET_EXT };
        for (uint32_t i = 0; i < DM_ARRAY_SIZE(bound_types); ++i)
        {
            HResourceType type;
            e = dmResource::GetTypeFromExtension(factory, bound_types[i], &type);
            if (e != dmResource::RESULT_OK)
            {
                return e;
            }

            dmResource::SetResourceDestroyOwner(type, IsRenderResourceDestroyOwner);
        }

        return e;
    }

    static dmGameObject::Result RegisterComponentTypesInternal(HContext game_system,
                                                dmResource::HFactory factory,
                                                dmGameObject::HRegister regist,
                                                dmRender::HRenderContext render_context,
                                                PhysicsContext* physics_context,
                                                SpriteContext* sprite_context,
                                                CollectionProxyContext* collection_proxy_context,
                                                FactoryContext* factory_context,
                                                CollectionFactoryContext *collectionfactory_context,
                                                ModelContext* model_context,
                                                LabelContext* label_context)
    {
        HResourceType type;
        dmGameObject::ComponentType component_type;
        dmResource::Result factory_result;
        dmGameObject::Result go_result;

#define REGISTER_COMPONENT_TYPE(extension, prio, context, new_world_func, delete_world_func, \
                                create_func, destroy_func, init_func, final_func, add_to_update_func, get_func, \
                                update_func, late_update_func, fixed_update_func, render_func, post_update_func, on_message_func, on_input_func, \
                                on_reload_func, get_property_func, set_property_func, \
                                iter_child_func, iter_property_func, \
                                set_reads_transforms, render_type) \
    factory_result = dmResource::GetTypeFromExtension(factory, extension, &type);\
    if (factory_result != dmResource::RESULT_OK)\
    {\
        dmLogWarning("Unable to get resource type for '%s' (%d)", extension, factory_result);\
        return dmGameObject::RESULT_UNKNOWN_ERROR;\
    }\
    component_type = dmGameObject::ComponentType();\
    component_type.m_Name = extension;\
    component_type.m_ResourceType = type;\
    component_type.m_Context = context;\
    component_type.m_NewWorldFunction = new_world_func;\
    component_type.m_DeleteWorldFunction = delete_world_func;\
    component_type.m_CreateFunction = create_func;\
    component_type.m_DestroyFunction = destroy_func;\
    component_type.m_InitFunction = init_func;\
    component_type.m_FinalFunction = final_func;\
    component_type.m_AddToUpdateFunction = add_to_update_func;\
    component_type.m_GetFunction = get_func;\
    component_type.m_RenderFunction = render_func;\
    component_type.m_UpdateFunction = update_func;\
    component_type.m_LateUpdateFunction = late_update_func;\
    component_type.m_FixedUpdateFunction = fixed_update_func;\
    component_type.m_PostUpdateFunction = post_update_func;\
    component_type.m_OnMessageFunction = on_message_func;\
    component_type.m_OnInputFunction = on_input_func;\
    component_type.m_OnReloadFunction = on_reload_func;\
    component_type.m_GetPropertyFunction = get_property_func;\
    component_type.m_SetPropertyFunction = set_property_func;\
    component_type.m_IterChildren = iter_child_func;\
    component_type.m_IterProperties = iter_property_func;\
    component_type.m_ReadsTransforms = set_reads_transforms;\
    component_type.m_InstanceHasUserData = (uint32_t)true;\
    component_type.m_UpdateOrderPrio = prio;\
    component_type.m_RenderTraversal = component_type.m_RenderFunction == CompCollectionProxyRender;\
    go_result = game_system ? RegisterComponentType(game_system, component_type, render_type) : dmGameObject::RegisterComponentType(regist, component_type);\
    if (go_result != dmGameObject::RESULT_OK)\
        return go_result;

        /*
         * About update priority. Component types below have priority evenly spaced with increments by 100
         *
         */

        REGISTER_COMPONENT_TYPE("collectionproxyc", 100, collection_proxy_context,
                &CompCollectionProxyNewWorld, &CompCollectionProxyDeleteWorld,
                &CompCollectionProxyCreate, &CompCollectionProxyDestroy, 0, &CompCollectionProxyFinal, &CompCollectionProxyAddToUpdate, 0,
                &CompCollectionProxyUpdate, 0, 0, &CompCollectionProxyRender, &CompCollectionProxyPostUpdate, &CompCollectionProxyOnMessage, &CompCollectionProxyOnInput,
                0, 0, 0,
                &CompCollectionProxyIterChildren, 0,
                0, 0);

        // See gameobject_comp.cpp for these two component types:
        // Priority 200 is reserved for scriptc (read+write transforms)
        // Priority 250 is reserved for animc (read+write transforms)

        // prio: 300  comp_gui.cpp

        physics_context->m_ContextRegistry = dmGameObject::GetContextRegistry(regist);
        REGISTER_COMPONENT_TYPE("collisionobjectc", 400, physics_context,
                &CompCollisionObjectNewWorld, &CompCollisionObjectDeleteWorld,
                &CompCollisionObjectCreate, &CompCollisionObjectDestroy, 0, &CompCollisionObjectFinal, &CompCollisionObjectAddToUpdate, CompCollisionObjectGetComponent,
                &CompCollisionObjectUpdate, 0, CompCollisionObjectFixedUpdate, 0, &CompCollisionObjectPostUpdate, &CompCollisionObjectOnMessage, 0,
                &CompCollisionObjectOnReload, CompCollisionObjectGetProperty, CompCollisionObjectSetProperty,
                0, CompCollisionIterProperties,
                1, 0);

        REGISTER_COMPONENT_TYPE("camerac", 500, render_context,
                &CompCameraNewWorld, &CompCameraDeleteWorld,
                &CompCameraCreate, &CompCameraDestroy, 0, 0, &CompCameraAddToUpdate, CompCameraGetComponent,
                0, &CompCameraLateUpdate, 0, 0, 0, &CompCameraOnMessage, 0,
                &CompCameraOnReload, CompCameraGetProperty, CompCameraSetProperty,
                0, 0,
                1, 0);

        REGISTER_COMPONENT_TYPE("modelc", 700, model_context,
                CompModelNewWorld, CompModelDeleteWorld,
                CompModelCreate, CompModelDestroy, 0, 0, CompModelAddToUpdate, CompModelGetComponent,
                CompModelUpdate, CompModelLateUpdate, 0, CompModelRender, 0, CompModelOnMessage, 0,
                0, CompModelGetProperty, CompModelSetProperty,
                0, CompModelIterProperties,
                0, 0);

        // prio: 725  comp_mesh.cpp

        // prio: 800  comp_particlefx.cpp

        REGISTER_COMPONENT_TYPE("factoryc", 900, factory_context,
                CompFactoryNewWorld, CompFactoryDeleteWorld,
                CompFactoryCreate, CompFactoryDestroy, 0, 0, CompFactoryAddToUpdate, CompFactoryGetComponent,
                CompFactoryUpdate, 0, 0, 0, 0, CompFactoryOnMessage, 0,
                0, CompFactoryGetProperty, 0,
                0, 0,
                0, 0);

        REGISTER_COMPONENT_TYPE("collectionfactoryc", 950, collectionfactory_context,
                CompCollectionFactoryNewWorld, CompCollectionFactoryDeleteWorld,
                CompCollectionFactoryCreate, CompCollectionFactoryDestroy, 0, 0, CompCollectionFactoryAddToUpdate, 0,
                CompCollectionFactoryUpdate, 0, 0, 0, 0, 0, 0,
                0, CompCollectionFactoryGetProperty, 0,
                0, 0,
                0, 0);

        // prio: 1000 comp_light.cpp

        ComponentRenderType sprite_render_type;
        GetSpriteRenderType(*sprite_context, &sprite_render_type);
        REGISTER_COMPONENT_TYPE("spritec", 1100, sprite_context,
                CompSpriteNewWorld, CompSpriteDeleteWorld,
                CompSpriteCreate, CompSpriteDestroy, 0, 0, CompSpriteAddToUpdate, CompSpriteGetComponent,
                CompSpriteUpdate, 0, 0, 0, 0, CompSpriteOnMessage, 0,
                CompSpriteOnReload, CompSpriteGetProperty, CompSpriteSetProperty,
                0, CompSpriteIterProperties,
                1, &sprite_render_type);

        // prio: 1200  comp_tilegrid.cpp

        REGISTER_COMPONENT_TYPE("labelc", 1400, label_context,
                CompLabelNewWorld, CompLabelDeleteWorld,
                CompLabelCreate, CompLabelDestroy, 0, 0, CompLabelAddToUpdate, CompLabelGetComponent,
                CompLabelUpdate, CompLabelLateUpdate, 0, CompLabelRender, 0, CompLabelOnMessage, CompLabelOnInput,
                CompLabelOnReload, CompLabelGetProperty, CompLabelSetProperty,
                0, CompLabelIterProperties,
                1, 0);

        #undef REGISTER_COMPONENT_TYPE

        return go_result;
    }

    dmGameObject::Result RegisterComponentTypes(dmResource::HFactory factory,
                                                dmGameObject::HRegister regist,
                                                dmRender::HRenderContext render_context,
                                                PhysicsContext* physics_context,
                                                SpriteContext* sprite_context,
                                                CollectionProxyContext* collection_proxy_context,
                                                FactoryContext* factory_context,
                                                CollectionFactoryContext* collectionfactory_context,
                                                ModelContext* model_context,
                                                LabelContext* label_context)
    {
        // Existing isolated component tests supply their own type contexts.
        return RegisterComponentTypesInternal(0, factory, regist, render_context, physics_context,
            sprite_context, collection_proxy_context, factory_context, collectionfactory_context, model_context, label_context);
    }

    bool Initialize(HContext context, const InitializeParams& init_params)
    {
        const ContextParams& params = context->m_Params;
        dmConfigFile::HConfig config = init_params.m_Config;
        context->m_SpriteContext.m_RenderContext = params.m_RenderContext;
        context->m_SpriteContext.m_Factory = params.m_Factory;
        context->m_SpriteContext.m_MaxSpriteCount = dmConfigFile::GetInt(config, "sprite.max_count", 128);
        context->m_SpriteContext.m_Subpixels = dmConfigFile::GetInt(config, "sprite.subpixels", 1);

        context->m_ModelContext.m_RenderContext = params.m_RenderContext;
        context->m_ModelContext.m_Factory = params.m_Factory;
        context->m_ModelContext.m_MaxModelCount = dmConfigFile::GetInt(config, "model.max_count", 128);
        context->m_ModelContext.m_MaxBoneMatrixTextureWidth = (uint16_t)dmConfigFile::GetInt(config, "model.max_bone_matrix_texture_width", 1024);
        context->m_ModelContext.m_MaxBoneMatrixTextureHeight = (uint16_t)dmConfigFile::GetInt(config, "model.max_bone_matrix_texture_height", 1024);

        context->m_LabelContext.m_RenderContext = params.m_RenderContext;
        context->m_LabelContext.m_MaxLabelCount = dmConfigFile::GetInt(config, "label.max_count", 64);
        context->m_LabelContext.m_Subpixels = dmConfigFile::GetInt(config, "label.subpixels", 1);

        context->m_CollectionProxyContext.m_Factory = params.m_Factory;
        context->m_CollectionProxyContext.m_MaxCollectionProxyCount = dmConfigFile::GetInt(config, COLLECTION_PROXY_MAX_COUNT_KEY, 8);

        context->m_FactoryContext.m_Factory = params.m_Factory;
        context->m_FactoryContext.m_ScriptContext = init_params.m_ScriptContext;
        context->m_FactoryContext.m_MaxFactoryCount = dmConfigFile::GetInt(config, FACTORY_MAX_COUNT_KEY, 128);

        context->m_CollectionFactoryContext.m_Factory = params.m_Factory;
        context->m_CollectionFactoryContext.m_ScriptContext = init_params.m_ScriptContext;
        context->m_CollectionFactoryContext.m_MaxCollectionFactoryCount = dmConfigFile::GetInt(config, COLLECTION_FACTORY_MAX_COUNT_KEY, 128);

        dmResource::Result resource_result = RegisterResourceTypes(params.m_Factory, params.m_RenderContext,
            init_params.m_InputContext, init_params.m_PhysicsContext, &context->m_ModelContext);
        if (resource_result != dmResource::RESULT_OK)
            return false;

        dmGameObject::Result component_result = RegisterComponentTypesInternal(context, params.m_Factory,
            params.m_Register, params.m_RenderContext, init_params.m_PhysicsContext, &context->m_SpriteContext,
            &context->m_CollectionProxyContext, &context->m_FactoryContext, &context->m_CollectionFactoryContext,
            &context->m_ModelContext, &context->m_LabelContext);
        if (component_result != dmGameObject::RESULT_OK)
        {
            dmLogError("Unable to register game-system components (%d)", component_result);
            return false;
        }
        return true;
    }
}
