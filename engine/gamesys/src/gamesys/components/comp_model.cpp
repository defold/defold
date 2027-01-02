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

#include "comp_model.h"

#include <string.h>
#include <float.h>
#include <math.h>

#include <dlib/array.h>
#include <dlib/hash.h>
#include <dlib/log.h>
#include <dlib/memprofile.h>
#include <dlib/message.h>
#include <dlib/profile.h>
#include <dlib/dstrings.h>
#include <dlib/object_pool.h>
#include <dlib/math.h>
#include <dmsdk/dlib/vmath.h>
#include <graphics/graphics.h>
#include <rig/rig.h>
#include <render/render.h>
#include <gameobject/gameobject_ddf.h>
#include <gameobject/gameobject_props.h>

#include "../gamesys.h"
#include "../gamesys_private.h"
#include "../resources/res_animationset.h"
#include "../resources/res_material.h"
#include "../resources/res_meshset.h"
#include "../resources/res_model.h"
#include "../resources/res_model_buffers.h"
#include "../resources/res_rig_scene.h"
#include "../resources/res_skeleton.h"
#include "../resources/res_texture.h"
#include "comp_private.h"

#include <gamesys/gamesys_ddf.h>
#include <gamesys/model_ddf.h>
#include <dmsdk/gamesys/render_constants.h>
#include <dmsdk/resource/resource.h>

DM_PROPERTY_EXTERN(rmtp_Components);
DM_PROPERTY_U32(rmtp_Model, 0, PROFILE_PROPERTY_FRAME_RESET, "# components", &rmtp_Components);
DM_PROPERTY_U32(rmtp_ModelIndexCount, 0, PROFILE_PROPERTY_FRAME_RESET, "# indices", &rmtp_Model);
DM_PROPERTY_U32(rmtp_ModelVertexCount, 0, PROFILE_PROPERTY_FRAME_RESET, "# vertices", &rmtp_Model);
DM_PROPERTY_U32(rmtp_ModelVertexSize, 0, PROFILE_PROPERTY_FRAME_RESET, "size of vertices in bytes", &rmtp_Model);

namespace dmGameSystem
{
    using namespace dmVMath;
    using namespace dmGameSystemDDF;

    static const char* MODEL_MAX_COUNT_KEY = "model.max_count";

    static const uint16_t ATTRIBUTE_RENDER_DATA_INDEX_UNUSED   = 0xffff;
    static const uint8_t ATTRIBUTE_RENDER_DATA_MAX_FRAME_TICKS = 30;

    struct ModelInstanceData
    {
        dmVMath::Matrix4 m_WorldTransform;
        dmVMath::Matrix4 m_NormalTransform;
    };

    struct ModelSkinnedInstanceData
    {
        ModelInstanceData m_InstanceData;
        dmVMath::Vector4  m_AnimationData;
    };

    struct MeshAttributeRenderData
    {
        dmGraphics::HVertexBuffer      m_VertexBuffer;
        dmGraphics::HVertexDeclaration m_VertexDeclaration;
        dmGraphics::HVertexDeclaration m_InstanceVertexDeclaration;
        dmRender::HMaterial            m_Material;          // Material this was set up for; re-setup when effective material changes
        uint32_t                       m_VertexLayoutVersion;
        uint16_t                       m_RenderItemIndex;   // Index into ModelComponent::m_RenderItems this data belongs to
        uint8_t                        m_LastUsedFrame;      // Last frame (ModelWorld::m_CurrentFrameTick) this entry was used
        uint8_t                        m_Initialized   : 1;
    };

    struct MeshRenderItem
    {
        dmVMath::Matrix4            m_World;
        struct ModelComponent*      m_Component;
        ModelResourceBuffers*       m_Buffers;
        dmRigDDF::Model*            m_Model;    // Used for world space materials
        dmRigDDF::Mesh*             m_Mesh;     // Used for world space materials
        dmGraphics::HTexture        m_MorphTargetTexture;
        dmhash_t                    m_MorphModelId;
        HComponentRenderConstants   m_RenderConstants; // Used for PBR properties, will be null if PBR data not needed.
        dmRender::HRenderItem       m_RenderItem;
        uint32_t                    m_InstanceRenderHash;
        uint32_t                    m_BoneIndex;
        uint32_t                    m_MaterialIndex;
        uint16_t                    m_AttributeRenderDataIndex;
        uint16_t                    m_DynamicVertexAttributeIndex;
        uint8_t                     m_LocalTransformIsIdentity : 1;
        uint8_t                     m_PerInstanceCustomAttributes  : 1;
        uint8_t                     m_DynamicVertexAttributesDirty : 1;
        uint8_t                     m_Enabled                      : 1;
    };

    struct ModelAnimationCallbacks
    {
        dmRig::HAnimationLayer         m_Layer;
        // Invoked for keyframe and completion events on this animation layer.
        FModelAnimationCallback        m_Callback;
        // Invoked after completion, or when replaced, cancelled, reloaded, or destroyed.
        FModelAnimationCallbackDestroy m_DestroyCallback;
        void*                          m_Context;
    };

    struct ModelComponent
    {
        // Keep the fields scanned by CompModelUpdate and UpdateTransforms together.
        dmArray<MeshAttributeRenderData>     m_MeshAttributeRenderDatas;
        dmArray<MeshRenderItem>              m_RenderItems;

        dmGameObject::HInstance              m_Instance;
        HComponentRenderConstants            m_RenderConstants;
        ModelResource*                       m_Resource;
        dmRig::HRigInstance                  m_RigInstance;
        MaterialResource*                    m_Material; // Override material

        uint8_t                              m_Enabled : 1;
        uint8_t                              m_DoRender : 1;
        uint8_t                              m_AddedToUpdate : 1;
        uint8_t                              m_ReHash : 1;
        uint8_t                              m_RequiresBindPoseCaching : 1;
        uint8_t                              m_BlendWeightsOverrideActive : 1;
        uint8_t                              m_TransformIsIdentity : 1;
        uint8_t                              m_RenderItemsDirty : 1;

        dmTransform::Transform               m_Transform;
        /// Node instances corresponding to the bones
        dmArray<dmGameObject::HInstance>     m_NodeInstances;
        /// Script morph weights - applied in ApplyMorphWeights.
        dmArray<float>                       m_BlendWeightsOverride;
        dmArray<ModelAnimationCallbacks>     m_AnimationCallbacks;
        ModelAnimationChannel*               m_Channel;
        uint16_t                             m_ComponentIndex;
        TextureResource*                     m_Textures[dmRender::RenderObject::MAX_TEXTURE_COUNT];
    };

    struct ModelAnimationChannel
    {
        dmhash_t                         m_Name;
        uint32_t                         m_Followers;
        dmRig::HRigInstance              m_RigInstance;
        SkeletonResource*                m_Skeleton;
        AnimationSetResource*            m_AnimationSet;
        dmArray<dmRig::RigBone>          m_BindPose;
        dmArray<ModelAnimationCallbacks> m_AnimationCallbacks;
    };

    struct ModelSkinnedAnimationData
    {
        dmGraphics::HTexture             m_BindPoseCacheTexture;
        // We use an intermediate buffer here to copy the bind poses to before uploading to texture.
        // This means that we have both a buffer for the matrices in dmRig as well as here.
        // A potential improvement here would be to just allocate this buffer in comp_model and pass
        // a pointer to dmRig instead.
        dmArray<dmVMath::Vector4>        m_BindPoseCacheBuffer;
        uint16_t                         m_BindPoseCacheTextureMaxWidth;
        uint16_t                         m_BindPoseCacheTextureMaxHeight;
    };

    struct ModelWorld
    {
        dmRender::HRenderContext         m_RenderContext;
        dmRender::HRenderItemDispatch    m_RenderDispatch;
        dmObjectPool<ModelComponent*>    m_Components;
        dmArray<dmRender::RenderObject>  m_RenderObjects;
        DynamicAttributePool             m_DynamicVertexAttributePool;
        dmGraphics::HVertexDeclaration   m_VertexDeclaration;
        dmGraphics::HVertexDeclaration   m_VertexDeclarationSkinned;
        dmGraphics::HVertexDeclaration   m_InstanceVertexDeclaration;
        dmGraphics::HVertexDeclaration   m_InstanceVertexDeclarationSkinned;
        dmArray<uint8_t>                 m_InstanceBufferDataLocalSpace;
        dmRender::HBufferedRenderBuffer  m_InstanceBufferLocalSpace;
        dmRender::HBufferedRenderBuffer* m_VertexBuffers;
        dmArray<uint8_t>*                m_VertexBufferData;
        uint32_t*                        m_VertexBufferDispatchCounts;
        uint32_t                         m_InstanceBufferDispatchCount;
        // Temporary scratch array for instances, only used during the creation phase of components
        dmArray<dmGameObject::HInstance> m_ScratchInstances;
        dmArray<HComponentRenderConstants> m_ScratchConstantBuffers;
        dmArray<dmVMath::Vector4>        m_ScratchMorphWeightsConstants;
        dmRig::HRigContext               m_RigContext;
        ModelSkinnedAnimationData        m_SkinnedAnimationData;

        dmResource::HFactory                  m_Factory;
        dmHashTable64<ModelAnimationChannel*> m_Channels;

        uint32_t                         m_MaxElementsVertices;
        uint32_t                         m_MaxBatchIndex;
        uint32_t                         m_VertexBufferIndex;
        uint32_t                         m_VertexBufferVertexCount;
        uint32_t                         m_ScratchConstantBuffersCount;
        // For profiling data:
        uint32_t                         m_StatisticsVertexCount;
        uint32_t                         m_StatisticsVertexDataSize;
        uint8_t                          m_CurrentFrameTick;
        // Test data:
        uint8_t                          m_RenderBatchLocalVSInstancedCount;
        uint8_t                          m_RenderBatchLocalVSUninstancedCount;
        uint8_t                          m_RenderBatchWorldVSCount;
    };

    static const uint32_t VERTEX_BUFFER_MAX_BATCHES = 16;     // Maximum CPU-generated vertex buffers per draw
    static const uint8_t VX_DECL_BASE_BUFFER        = 0;
    static const uint8_t VX_DECL_INSTANCE_BUFFER    = 1;
    static const uint8_t VX_DECL_CUSTOM_BUFFER      = 2;

    static const dmhash_t PROP_SKIN          = dmHashString64("skin");
    static const dmhash_t PROP_CURSOR        = dmHashString64("cursor");
    static const dmhash_t PROP_PLAYBACK_RATE = dmHashString64("playback_rate");

    static void ResourceReloadedCallback(const dmResource::ResourceReloadedParams* params);
    static void DestroyComponent(ModelWorld* world, uint32_t index);
    static void RenderListDispatch(const dmRender::RenderListDispatchParams& params);

    dmGameObject::CreateResult CompModelNewWorld(const dmGameObject::ComponentNewWorldParams& params)
    {
        ModelContext* context = (ModelContext*)params.m_Context;
        dmRender::HRenderContext render_context = context->m_RenderContext;
        ModelWorld* world = new ModelWorld();
        world->m_Factory = context->m_Factory;
        world->m_RenderContext = render_context;
        world->m_RenderDispatch = 0;
        uint32_t comp_count = dmMath::Min(params.m_MaxComponentInstances, context->m_MaxModelCount);

        dmRig::NewContextParams rig_params = {0};
        rig_params.m_MaxRigInstanceCount = comp_count;
        dmRig::Result rr = dmRig::NewContext(rig_params, &world->m_RigContext);
        if (rr != dmRig::RESULT_OK)
        {
            dmLogFatal("Unable to create model rig context: %d", rr);
            return dmGameObject::CREATE_RESULT_UNKNOWN_ERROR;
        }

        dmGraphics::HContext graphics_context = dmRender::GetGraphicsContext(render_context);

        uint32_t max_texture_size = dmGraphics::GetMaxTextureSize(graphics_context);
        world->m_SkinnedAnimationData.m_BindPoseCacheTextureMaxWidth = dmMath::Min(max_texture_size, (uint32_t) context->m_MaxBoneMatrixTextureWidth);
        world->m_SkinnedAnimationData.m_BindPoseCacheTextureMaxHeight = dmMath::Min(max_texture_size, (uint32_t) context->m_MaxBoneMatrixTextureHeight);

        world->m_Components.SetCapacity(comp_count);
        world->m_RenderObjects.SetCapacity(comp_count);
        // position, normal, tangent, color, texcoord0, texcoord1 * sizeof(float)
        DM_STATIC_ASSERT( sizeof(dmRig::RigModelVertex) == ((3+3+4+4+2+2)*4), Invalid_Struct_Size);

        dmGraphics::HVertexStreamDeclaration stream_declaration_vertex = dmGraphics::NewVertexStreamDeclaration(graphics_context);
        dmGraphics::AddVertexStream(stream_declaration_vertex, "position",  3, dmGraphics::TYPE_FLOAT, false);
        dmGraphics::AddVertexStream(stream_declaration_vertex, "normal",    3, dmGraphics::TYPE_FLOAT, false);
        dmGraphics::AddVertexStream(stream_declaration_vertex, "tangent",   4, dmGraphics::TYPE_FLOAT, false);
        dmGraphics::AddVertexStream(stream_declaration_vertex, "color",     4, dmGraphics::TYPE_FLOAT, false);
        dmGraphics::AddVertexStream(stream_declaration_vertex, "texcoord0", 2, dmGraphics::TYPE_FLOAT, false);
        dmGraphics::AddVertexStream(stream_declaration_vertex, "texcoord1", 2, dmGraphics::TYPE_FLOAT, false);
        world->m_VertexDeclaration = dmGraphics::NewVertexDeclaration(graphics_context, stream_declaration_vertex);

        dmGraphics::AddVertexStream(stream_declaration_vertex, "bone_weights", 4, dmGraphics::TYPE_FLOAT, false);
        dmGraphics::AddVertexStream(stream_declaration_vertex, "bone_indices", 4, dmGraphics::TYPE_FLOAT, false);
        world->m_VertexDeclarationSkinned = dmGraphics::NewVertexDeclaration(graphics_context, stream_declaration_vertex);

        dmGraphics::HVertexStreamDeclaration stream_declaration_instance = dmGraphics::NewVertexStreamDeclaration(graphics_context, dmGraphics::VERTEX_STEP_FUNCTION_INSTANCE);
        dmGraphics::AddVertexStream(stream_declaration_instance, "mtx_world",  16, dmGraphics::TYPE_FLOAT, false);
        dmGraphics::AddVertexStream(stream_declaration_instance, "mtx_normal", 16, dmGraphics::TYPE_FLOAT, false);
        world->m_InstanceVertexDeclaration = dmGraphics::NewVertexDeclaration(graphics_context, stream_declaration_instance);

        dmGraphics::AddVertexStream(stream_declaration_instance, "animation_data", 4, dmGraphics::TYPE_FLOAT, false);
        world->m_InstanceVertexDeclarationSkinned = dmGraphics::NewVertexDeclaration(graphics_context, stream_declaration_instance);

        world->m_MaxElementsVertices       = dmGraphics::GetMaxElementsVertices(graphics_context);
        world->m_MaxBatchIndex             = 0;
        world->m_InstanceBufferLocalSpace  = dmRender::NewBufferedRenderBuffer(context->m_RenderContext, dmRender::RENDER_BUFFER_TYPE_VERTEX_BUFFER);
        world->m_InstanceBufferDispatchCount = 0;

        dmGraphics::TextureCreationParams tp;
        world->m_SkinnedAnimationData.m_BindPoseCacheTexture = dmGraphics::NewTexture(graphics_context, tp);

        const uint8_t default_texture_data[4] = {};
        dmGraphics::TextureParams default_texture_params;
        default_texture_params.m_Width  = 1;
        default_texture_params.m_Height = 1;
        default_texture_params.m_Depth  = 1;
        default_texture_params.m_Data   = default_texture_data;
        default_texture_params.m_Format = dmGraphics::TEXTURE_FORMAT_RGBA;
        dmGraphics::SetTexture(graphics_context, world->m_SkinnedAnimationData.m_BindPoseCacheTexture, default_texture_params);

        world->m_CurrentFrameTick           = 0;
        world->m_VertexBuffers              = new dmRender::HBufferedRenderBuffer[VERTEX_BUFFER_MAX_BATCHES];
        world->m_VertexBufferData           = new dmArray<uint8_t>[VERTEX_BUFFER_MAX_BATCHES];
        world->m_VertexBufferDispatchCounts = new uint32_t[VERTEX_BUFFER_MAX_BATCHES];

        for(uint32_t i = 0; i < VERTEX_BUFFER_MAX_BATCHES; ++i)
        {
            world->m_VertexBuffers[i] = dmRender::NewBufferedRenderBuffer(context->m_RenderContext, dmRender::RENDER_BUFFER_TYPE_VERTEX_BUFFER);
            world->m_VertexBufferDispatchCounts[i] = 0;
        }

        dmGraphics::DeleteVertexStreamDeclaration(stream_declaration_vertex);
        dmGraphics::DeleteVertexStreamDeclaration(stream_declaration_instance);

        InitializeMaterialAttributeInfos(world->m_DynamicVertexAttributePool, 8);

        *params.m_World = world;

        dmResource::RegisterResourceReloadedCallback(context->m_Factory, ResourceReloadedCallback, world);

        return dmGameObject::CREATE_RESULT_OK;
    }

    static void ReleaseMeshAttributeRenderData(MeshAttributeRenderData* rd)
    {
        if (rd->m_VertexBuffer)
        {
            dmGraphics::DeleteVertexBuffer(rd->m_VertexBuffer);
            rd->m_VertexBuffer = 0;
        }
        if (rd->m_VertexDeclaration)
        {
            dmGraphics::DeleteVertexDeclaration(rd->m_VertexDeclaration);
            rd->m_VertexDeclaration = 0;
        }
        if (rd->m_InstanceVertexDeclaration)
        {
            dmGraphics::DeleteVertexDeclaration(rd->m_InstanceVertexDeclaration);
            rd->m_InstanceVertexDeclaration = 0;
        }
        rd->m_Material        = 0;
        rd->m_RenderItemIndex = 0;
        rd->m_LastUsedFrame   = 0;
        rd->m_Initialized     = false;
    }

    static uint8_t GetFrameTickAge(uint8_t current_tick, uint8_t last_used_tick)
    {
        // m_CurrentFrameTick uses the range 0..254. 0xFF is reserved as a
        // sentinel for recently enabled render items.
        return current_tick >= last_used_tick
            ? current_tick - last_used_tick
            : current_tick + (0xFF - last_used_tick);
    }

    dmGameObject::CreateResult CompModelDeleteWorld(const dmGameObject::ComponentDeleteWorldParams& params)
    {
        ModelContext* context = (ModelContext*)params.m_Context;
        ModelWorld* world = (ModelWorld*)params.m_World;
        if (world->m_RenderDispatch != 0)
            dmRender::UnregisterRenderListDispatch(context->m_RenderContext, world->m_RenderDispatch);
        dmGraphics::HContext graphics_context = dmRender::GetGraphicsContext(context->m_RenderContext);
        dmGraphics::DeleteVertexDeclaration(world->m_VertexDeclaration);
        dmGraphics::DeleteVertexDeclaration(world->m_VertexDeclarationSkinned);
        dmGraphics::DeleteVertexDeclaration(world->m_InstanceVertexDeclaration);
        dmGraphics::DeleteVertexDeclaration(world->m_InstanceVertexDeclarationSkinned);

        for(uint32_t i = 0; i < VERTEX_BUFFER_MAX_BATCHES; ++i)
        {
            dmRender::DeleteBufferedRenderBuffer(context->m_RenderContext, world->m_VertexBuffers[i]);
        }

        dmRender::DeleteBufferedRenderBuffer(context->m_RenderContext, world->m_InstanceBufferLocalSpace);

        for (int i = 0; i < world->m_ScratchConstantBuffers.Size(); ++i)
        {
            if (world->m_ScratchConstantBuffers[i])
            {
                DestroyRenderConstants(world->m_ScratchConstantBuffers[i]);
            }
        }

        dmResource::UnregisterResourceReloadedCallback(((ModelContext*)params.m_Context)->m_Factory, ResourceReloadedCallback, world);

        dmRig::DeleteContext(world->m_RigContext);

        if (world->m_SkinnedAnimationData.m_BindPoseCacheTexture)
            dmGraphics::DeleteTexture(graphics_context, world->m_SkinnedAnimationData.m_BindPoseCacheTexture);

        DestroyMaterialAttributeInfos(world->m_DynamicVertexAttributePool);

        delete [] world->m_VertexBufferData;
        delete [] world->m_VertexBufferDispatchCounts;
        delete [] world->m_VertexBuffers;

        delete world;

        return dmGameObject::CREATE_RESULT_OK;
    }

    static void ClearAnimationCallbacks(dmArray<ModelAnimationCallbacks>& callbacks)
    {
        for (uint32_t i = 0; i < callbacks.Size(); ++i)
        {
            ModelAnimationCallbacks& callback = callbacks[i];
            if (callback.m_DestroyCallback)
            {
                callback.m_DestroyCallback(callback.m_Context);
            }
        }

        callbacks.SetSize(0);
    }

    static void CompModelEventCallback(dmRig::RigEventType event_type, void* event_data, void* user_data1, void* user_data2)
    {
        dmArray<ModelAnimationCallbacks>& callbacks = *(dmArray<ModelAnimationCallbacks>*)user_data1;
        dmRig::HAnimationLayer layer = event_type == dmRig::RIG_EVENT_TYPE_COMPLETED ?
                                       ((dmRig::RigCompletedEventData*)event_data)->m_Layer :
                                       ((dmRig::RigKeyframeEventData*)event_data)->m_Layer;

        for (uint32_t i = 0; i < callbacks.Size(); ++i)
        {
            ModelAnimationCallbacks callback = callbacks[i];
            if (callback.m_Layer != layer)
            {
                continue;
            }
            // Detach before invoking Lua: it may start another animation on this layer.
            if (event_type == dmRig::RIG_EVENT_TYPE_COMPLETED)
            {
                callbacks.EraseSwap(i);
            }
            if (callback.m_Callback)
            {
                callback.m_Callback(callback.m_Context, event_type, event_data);
            }
            if (event_type == dmRig::RIG_EVENT_TYPE_COMPLETED && callback.m_DestroyCallback)
            {
                callback.m_DestroyCallback(callback.m_Context);
            }
            return;
        }
    }

    static void CompModelPoseCallback(void* user_data1, void* user_data2)
    {
        ModelComponent* component = (ModelComponent*)user_data1;

        // Include instance transform in the GO instance reflecting the root bone
        dmArray<dmRig::BonePose>& pose = *dmRig::GetPose(component->m_RigInstance);

        if (!pose.Empty()) {
            uint32_t bone_count = pose.Size();
            dmArray<dmTransform::Transform> transforms;
            transforms.SetCapacity(bone_count);
            transforms.SetSize(bone_count);
            for (uint32_t i = 0; i < bone_count; ++i)
            {
                transforms[i] = pose[i].m_Local;
            }

            dmGameObject::SetBoneTransforms(component->m_NodeInstances[0], component->m_Transform, transforms.Begin(), transforms.Size());
        }
    }

    static inline bool IsRenderItemSkinned(ModelComponent* component, const MeshRenderItem* render_item)
    {
        return component->m_RigInstance && render_item->m_Buffers->m_RigModelVertexFormat == RIG_MODEL_VERTEX_FORMAT_SKINNED;
    }

    static bool IsIdentityTransform(const dmTransform::Transform& transform)
    {
        static const dmTransform::Transform identity(Vector3(0.0f), Quat::identity(), 1.0f);
        // Other identity representations safely use the full transform path.
        return memcmp(&transform, &identity, sizeof(transform)) == 0;
    }

    static inline dmGraphics::CoordinateSpace GetRenderMaterialCoordinateSpace(dmRender::HMaterial material)
    {
        return dmRender::GetMaterialVertexSpace(material) == dmRenderDDF::MaterialDesc::VERTEX_SPACE_LOCAL ? dmGraphics::COORDINATE_SPACE_LOCAL : dmGraphics::COORDINATE_SPACE_WORLD;
    }

    static inline bool IsDefaultStream(dmhash_t name_hash, dmGraphics::VertexAttribute::SemanticType semantic_type, dmGraphics::VertexStepFunction step_function)
    {
        if (step_function == dmGraphics::VERTEX_STEP_FUNCTION_VERTEX)
        {
            switch(semantic_type)
            {
                case dmGraphics::VertexAttribute::SEMANTIC_TYPE_POSITION:
                    return name_hash == dmRender::VERTEX_STREAM_POSITION;
                case dmGraphics::VertexAttribute::SEMANTIC_TYPE_NORMAL:
                    return name_hash == dmRender::VERTEX_STREAM_NORMAL;
                case dmGraphics::VertexAttribute::SEMANTIC_TYPE_TANGENT:
                    return name_hash == dmRender::VERTEX_STREAM_TANGENT;
                case dmGraphics::VertexAttribute::SEMANTIC_TYPE_COLOR:
                    return name_hash == dmRender::VERTEX_STREAM_COLOR;
                case dmGraphics::VertexAttribute::SEMANTIC_TYPE_TEXCOORD:
                    return name_hash == dmRender::VERTEX_STREAM_TEXCOORD0 ||
                           name_hash == dmRender::VERTEX_STREAM_TEXCOORD1;
                case dmGraphics::VertexAttribute::SEMANTIC_TYPE_BONE_WEIGHTS:
                    return name_hash == dmRender::VERTEX_STREAM_BONE_WEIGHTS;
                case dmGraphics::VertexAttribute::SEMANTIC_TYPE_BONE_INDICES:
                    return name_hash == dmRender::VERTEX_STREAM_BONE_INDICES;
                default:break;
            }
        }
        else if (step_function == dmGraphics::VERTEX_STEP_FUNCTION_INSTANCE)
        {
            switch(semantic_type)
            {
                case dmGraphics::VertexAttribute::SEMANTIC_TYPE_WORLD_MATRIX:
                    return name_hash == dmRender::VERTEX_STREAM_WORLD_MATRIX;
                case dmGraphics::VertexAttribute::SEMANTIC_TYPE_NORMAL_MATRIX:
                    return name_hash == dmRender::VERTEX_STREAM_NORMAL_MATRIX;
                case dmGraphics::VertexAttribute::SEMANTIC_TYPE_MORPH_TARGET_WEIGHTS:
                    return name_hash == dmRender::VERTEX_STREAM_MORPH_TARGET_WEIGHTS;
                case dmGraphics::VertexAttribute::SEMANTIC_TYPE_BONE_WEIGHTS:
                    return name_hash == dmRender::VERTEX_STREAM_BONE_WEIGHTS;
                case dmGraphics::VertexAttribute::SEMANTIC_TYPE_BONE_INDICES:
                    return name_hash == dmRender::VERTEX_STREAM_BONE_INDICES;
                default:break;
            }

            return name_hash == dmRender::VERTEX_STREAM_ANIMATION_DATA;
        }
        return false;
    }

    static inline MaterialResource* GetMaterialResource(const ModelComponent* component, const ModelResource* resource, uint32_t index) {
        // TODO: Add support for setting material on different indices
        return component->m_Material ? component->m_Material : resource->m_Materials[index].m_Material;
    }

    static inline dmRender::HMaterial GetComponentMaterial(const ModelComponent* component, const ModelResource* resource, uint32_t index) {
        return GetMaterialResource(component, resource, index)->m_Material;
    }

    static inline dmRender::HMaterial GetRenderMaterial(dmRender::HMaterial context_material, const ModelComponent* component, const ModelResource* resource, uint32_t index) {
        return context_material ? context_material : GetComponentMaterial(component, resource, index);
    }

    static TextureResource* GetTextureFromSamplerNameHash(const MaterialInfo* material_info, const MaterialResource* material, uint32_t material_texture_index, dmhash_t sampler_name_hash)
    {
        // Material is the actual selected material (may be overridden at runtime)

        // If the model has textures, let's find the one associated with the sampler name
        for (uint32_t i = 0; i < material_info->m_TexturesCount; ++i)
        {
            if (material_info->m_Textures[i].m_SamplerNameHash == sampler_name_hash)
                return material_info->m_Textures[i].m_Texture;
        }

        // If it is contains materials, use that
        if (material_texture_index < material->m_NumTextures)
            return material->m_Textures[material_texture_index];

        return 0;
    }

    // A bit legacy, as we don't want to set textures based on index anymore, but sampler names.
    static TextureResource* GetTextureResource(const ModelComponent* component, uint32_t material_index, uint32_t material_texture_index)
    {
        MaterialResource* material = GetMaterialResource(component, component->m_Resource, material_index);
        MaterialInfo* material_info = &component->m_Resource->m_Materials[material_index];

        TextureResource* texture_res = component->m_Textures[material_texture_index]; // Check if it's overridden
        if (!texture_res && material_texture_index < material_info->m_TexturesCount)
        {
            texture_res = material_info->m_Textures[material_texture_index].m_Texture; // Check if the model has a texture
        }
        if (!texture_res && material_texture_index < material->m_NumTextures)
        {
            texture_res = material->m_Textures[material_texture_index]; // Check if the material has a texture
        }
        return texture_res;
    }

    static void FillTextures(dmRender::RenderObject* ro, const ModelComponent* component, uint32_t material_index)
    {
        MaterialResource* material = GetMaterialResource(component, component->m_Resource, material_index);

        for (uint32_t i = 0; i < dmRender::RenderObject::MAX_TEXTURE_COUNT; ++i)
        {
            TextureResource* texture_res = component->m_Textures[i];
            if (!texture_res)
            {
                texture_res = GetTextureFromSamplerNameHash(&component->m_Resource->m_Materials[material_index], material, i, material->m_SamplerNames[i]);
            }

            ro->m_Textures[i] = texture_res ? texture_res->m_Texture : 0;
        }
    }

    static void HashMaterial(HashState32* state, const dmGameSystem::MaterialResource* material)
    {
        dmHashUpdateBuffer32(state, &material->m_Material, sizeof(material->m_Material));
        dmHashUpdateBuffer32(state, material->m_Textures, sizeof(dmGameSystem::TextureResource*)*material->m_NumTextures);
    }

    static void GetRenderItemMorphWeights(const ModelComponent* component, const MeshRenderItem* render_item, const float** weights_out, uint32_t* weights_count_out)
    {
        uint32_t wcount = 0;
        const float* w = 0;
        if (component->m_BlendWeightsOverrideActive && component->m_BlendWeightsOverride.Size() > 0)
        {
            w = component->m_BlendWeightsOverride.Begin();
            wcount = component->m_BlendWeightsOverride.Size();
        }
        else if (component->m_RigInstance)
        {
            w = dmRig::GetMorphWeights(component->m_RigInstance, render_item->m_MorphModelId, &wcount);
        }

        // Fallback to base weights (written DDF data)
        if (!w || wcount == 0)
        {
            const dmRigDDF::Mesh* mesh = render_item->m_Mesh;
            w = mesh->m_MorphBaseWeights.m_Data;
            wcount = mesh->m_MorphBaseWeights.m_Count;
        }

        *weights_out = w;
        *weights_count_out = wcount;
    }

    static void HashRenderItem(HashState32* state, ModelWorld* world, ModelComponent* component, const MeshRenderItem& item)
    {
        MaterialResource* material_res =  GetMaterialResource(component, component->m_Resource, item.m_MaterialIndex);
        dmRender::HMaterial material = material_res->m_Material;
        dmGraphics::HVertexDeclaration instance_vx_decl = dmRender::GetVertexDeclaration(material, dmGraphics::VERTEX_STEP_FUNCTION_INSTANCE);

        // A draw can supply only one immutable PBR material, including when a render
        // script selects a PBR shader for a model whose normal shader has no PBR block.
        // Model-owned metadata can differ while matching values still share geometry.
        const dmRigDDF::MeshSet* mesh_set = component->m_Resource->m_RigScene->m_MeshSetRes->m_MeshSet;
        uint64_t material_hash = item.m_MaterialIndex < mesh_set->m_Materials.m_Count ? mesh_set->m_Materials[item.m_MaterialIndex].m_Materialhash : 0;
        dmHashUpdateBuffer32(state, &material_hash, sizeof(material_hash));
        dmHashUpdateBuffer32(state, &item.m_MaterialIndex, sizeof(item.m_MaterialIndex));

        // Include material textures in the hash
        MaterialInfo* material_info = &component->m_Resource->m_Materials[item.m_MaterialIndex];
        dmHashUpdateBuffer32(state, material_info->m_Textures, sizeof(dmGameSystem::MaterialTextureInfo) * material_info->m_TexturesCount);

        // Local space + instancing
        if (dmRender::GetMaterialVertexSpace(material) == dmRenderDDF::MaterialDesc::VERTEX_SPACE_LOCAL && instance_vx_decl)
        {
            // Metadata belongs to each model; the shared range identifies its geometry.
            dmHashUpdateBuffer32(state, &item.m_Buffers, sizeof(item.m_Buffers));

            if (item.m_MorphTargetTexture)
            {
                dmHashUpdateBuffer32(state, &item.m_MorphTargetTexture, sizeof(item.m_MorphTargetTexture));

                // Uniform morph weights are render constants, so they still need to split
                // instanced batches. Materials using the morph-target weight instance
                // attribute carry the weights in the instance stream instead.
                // Note: Render script material overrides are not part of this hash. If an
                // override material changes morph weights from an instance attribute to a
                // uniform, instances with different weights can still share a batch.
                if (!dmRender::GetMaterialHasMorphTargetWeightsAttribute(material))
                {
                    const float* weights;
                    uint32_t weights_count;
                    GetRenderItemMorphWeights(component, &item, &weights, &weights_count);
                    dmHashUpdateBuffer32(state, weights, sizeof(float) * weights_count);
                }
            }

            // If we use an override material, we don't need to hash the override values
            if (component->m_Material && component->m_Material->m_Material == material)
            {
                return;
            }

            dmGraphics::VertexAttributeInfos material_infos;
            FillMaterialAttributeInfos(material, instance_vx_decl, &material_infos);

            dmGraphics::VertexAttributeInfos* attribute_infos = GetScratchVertexAttributeInfos(material_infos.m_NumInfos);
            FillAttributeInfos(&world->m_DynamicVertexAttributePool,
                        item.m_DynamicVertexAttributeIndex,
                        material_info->m_Attributes,
                        material_info->m_AttributeCount,
                        &material_infos,
                        attribute_infos,
                        GetRenderMaterialCoordinateSpace(material));

            for (int i = 0; i < attribute_infos->m_NumInfos; ++i)
            {
                const dmGraphics::VertexAttributeInfo& attr = attribute_infos->m_Infos[i];
                // We can skip hashing instance attribute values since the data can be shared
                // between all meshes in a regular draw call.
                if (attr.m_StepFunction == dmGraphics::VERTEX_STEP_FUNCTION_INSTANCE)
                {
                    continue;
                }
                uint32_t value_byte_size = dmGraphics::VectorTypeToElementCount(attr.m_VectorType) * dmGraphics::DataTypeToByteWidth(attr.m_DataType);
                dmHashUpdateBuffer32(state, attr.m_ValuePtr, value_byte_size);
            }

        }
        else
        {
            HashMaterial(state, material_info->m_Material);
        }
    }

    // Vertex matrices and morph weights depend on the individual instance.
    static bool CanShareVertexData(dmRender::HMaterial material)
    {
        dmGraphics::VertexAttributeInfoMetadata metadata;
        dmRender::GetMaterialProgramAttributeMetadata(material, &metadata);
        const uint32_t per_instance = dmGraphics::SEMANTIC_FLAG_WORLD_MATRIX | dmGraphics::SEMANTIC_FLAG_NORMAL_MATRIX |
                                      dmGraphics::SEMANTIC_FLAG_MORPH_TARGET_WEIGHTS;
        return (metadata.m_SemanticFlags[dmGraphics::VERTEX_STEP_FUNCTION_VERTEX] & per_instance) == 0;
    }

    // DrawElementsIndirect requires an index buffer, and each draw binds the same
    // mesh vertex data for every instance. Moving transforms are fine; skinning,
    // morph targets, and dynamic vertex attributes are not handled by this path.
    // The material must use per-instance transforms, not vertex-step
    // world/normal/morph attributes or per-draw world constants.
    static bool CanRenderGpuIndirect(MeshRenderItem* item, dmRender::HMaterial material)
    {
        return item->m_Buffers->m_IndexBuffer && !item->m_MorphTargetTexture && !IsRenderItemSkinned(item->m_Component, item) &&
               item->m_DynamicVertexAttributeIndex == INVALID_DYNAMIC_ATTRIBUTE_INDEX &&
               CanShareVertexData(material) && dmRender::CanUseGpuInstanceMaterial(material);
    }

    static void SetRenderItemMaterial(ModelWorld* world, MeshRenderItem* render_item, dmRender::HMaterial material)
    {
        dmRender::SetMaterial(world->m_RenderContext, render_item->m_RenderItem, material);
        // Group instanced models without depth sorting; geometry generation remains
        // a component decision, including render-script material overrides.
        dmGraphics::HVertexDeclaration instance_declaration = 0;
        if (dmRender::GetMaterialVertexSpace(material) == dmRenderDDF::MaterialDesc::VERTEX_SPACE_LOCAL)
        {
            instance_declaration = dmRender::GetVertexDeclaration(material, dmGraphics::VERTEX_STEP_FUNCTION_INSTANCE);
        }

        dmRender::SetOrder(world->m_RenderContext, render_item->m_RenderItem,
                           instance_declaration ? dmRender::RENDER_ORDER_BEFORE_WORLD : dmRender::RENDER_ORDER_WORLD, 0);
        if (dmRender::IsGpuIndirectSupported(world->m_RenderContext))
        {
            bool eligible = instance_declaration && CanRenderGpuIndirect(render_item, material);
            dmRender::SetRenderItemGpuDriven(world->m_RenderContext, render_item->m_RenderItem, eligible);
        }
    }

    static void ReHash(ModelWorld* world, ModelComponent* component)
    {
        // material, textures and render constants
        HashState32 state;
        bool reverse = false;
        dmHashInit32(&state, reverse);

        // The unused slots should be 0
        // Note: In the future, we want the textures so be set on a per-material basis
        dmHashUpdateBuffer32(&state, component->m_Textures, sizeof(component->m_Textures));

        if (component->m_Material)
        {
            HashMaterial(&state, component->m_Material);
        }

        if (component->m_RenderConstants)
        {
            dmGameSystem::HashRenderConstants(component->m_RenderConstants, &state);
        }

        for (int i = 0; i < component->m_RenderItems.Size(); ++i)
        {
            HashState32 state_clone;
            dmHashClone32(&state_clone, &state, false);
            HashRenderItem(&state_clone, world, component, component->m_RenderItems[i]);
            component->m_RenderItems[i].m_InstanceRenderHash = dmHashFinal32(&state_clone);
            dmRender::SetBatchKey(world->m_RenderContext, component->m_RenderItems[i].m_RenderItem, component->m_RenderItems[i].m_InstanceRenderHash);
            SetRenderItemMaterial(world, &component->m_RenderItems[i], GetComponentMaterial(component, component->m_Resource, component->m_RenderItems[i].m_MaterialIndex));
        }

        component->m_ReHash = 0;
    }

    static void TrimGOBones(ModelComponent* component, uint32_t bone_count)
    {
        while (component->m_NodeInstances.Size() > bone_count)
        {
            if (component->m_NodeInstances.Back())
            {
                dmGameObject::Delete(dmGameObject::GetCollection(component->m_Instance), component->m_NodeInstances.Back(), false);
            }

            component->m_NodeInstances.Pop();
        }
    }

    static void RemapGOBones(ModelWorld* world, ModelComponent* component, const dmRigDDF::Skeleton* previous)
    {
        dmArray<dmGameObject::HInstance>& nodes = component->m_NodeInstances;
        if (nodes.Empty())
        {
            return;
        }

        SkeletonResource* resource = component->m_Resource->m_RigScene->m_SkeletonRes;
        dmArray<dmGameObject::HInstance>& reordered = world->m_ScratchInstances;
        reordered.EnsureSize(resource->m_Skeleton->m_Bones.m_Count);
        if (!reordered.Empty())
        {
            memset(reordered.Begin(), 0, reordered.Size() * sizeof(dmGameObject::HInstance));
        }

        // Unlink the old hierarchy before rebuilding it. A former child may now be its parent's ancestor.
        for (uint32_t i = 0; i < nodes.Size(); ++i)
        {
            dmGameObject::SetParent(nodes[i], 0);
            const uint32_t* index = resource->m_BoneIndices.Get(previous->m_Bones[i].m_Id);
            if (index)
            {
                reordered[*index] = nodes[i];
            }
            else
            {
                dmGameObject::Delete(dmGameObject::GetCollection(component->m_Instance), nodes[i], false);
            }
        }

        nodes.Swap(reordered);
    }

    static bool CreateGOBones(ModelComponent* component)
    {
        dmGameObject::HInstance instance = component->m_Instance;
        dmGameObject::HCollection collection = dmGameObject::GetCollection(instance);

        SkeletonResource* resource = component->m_Resource->m_RigScene->m_SkeletonRes;
        const dmRigDDF::Skeleton* skeleton = resource && component->m_Resource->m_Model->m_CreateGoBones ? resource->m_Skeleton : 0;
        uint32_t bone_count = skeleton ? skeleton->m_Bones.m_Count : 0;
        TrimGOBones(component, bone_count);

        // When reloading, we want to preserve the existing instances.
        // We need to be able to dynamically add objects on reloading since we can mix mesh, skeleton, animations. We could possibly delete all and recreate all,
        // but except for performance it would also need double the instance count (which is preallocated) since we're using deferred deletes, which would not reflect the actual max instance need.
        uint32_t prev_bone_count = component->m_NodeInstances.Size();
        component->m_NodeInstances.EnsureSize(bone_count);
        if (bone_count > prev_bone_count)
        {
            memset(component->m_NodeInstances.Begin() + prev_bone_count, 0, (bone_count - prev_bone_count) * sizeof(dmGameObject::HInstance));
        }
        for (uint32_t i = 0; i < bone_count; ++i)
        {
            dmGameObject::HInstance bone_inst = component->m_NodeInstances[i];
            if (!bone_inst)
            {
                bone_inst = dmGameObject::New(collection, 0x0);
                if (bone_inst == 0x0) {
                    return false;
                }

                uint32_t index = dmGameObject::AcquireInstanceIndex(collection);
                if (index == dmGameObject::INVALID_INSTANCE_POOL_INDEX)
                {
                    dmGameObject::Delete(collection, bone_inst, false);
                    return false;
                }
                dmGameObject::AssignInstanceIndex(index, bone_inst);
                dmhash_t id = dmGameObject::CreateInstanceId();
                dmGameObject::Result result = dmGameObject::SetIdentifier(collection, bone_inst, id);
                if (dmGameObject::RESULT_OK != result)
                {
                    dmGameObject::Delete(collection, bone_inst, false);
                    return false;
                }
                dmGameObject::SetBone(bone_inst, true);
                component->m_NodeInstances[i] = bone_inst;
            }

            dmTransform::Transform transform;
            transform.SetIdentity(); // TODO: Get the first frame of the playing animation?
            if (i == 0)
            {
                transform = dmTransform::Mul(component->m_Transform, transform);
            }
            dmGameObject::SetPosition(bone_inst, Point3(transform.GetTranslation()));
            dmGameObject::SetRotation(bone_inst, transform.GetRotation());
            dmGameObject::SetScale(bone_inst, transform.GetScale());
        }
        // Set parents in reverse to account for child-prepending
        for (uint32_t i = 0; i < bone_count; ++i)
        {
            uint32_t index = bone_count - 1 - i;
            dmGameObject::HInstance inst = component->m_NodeInstances[index];
            dmGameObject::HInstance parent = instance;
            if (index > 0)
            {
                parent = component->m_NodeInstances[skeleton->m_Bones[index].m_Parent];
            }
            dmGameObject::SetParent(inst, parent);
        }

        return true;
    }

    static bool HasCustomVertexAttributes(dmRender::HMaterial material)
    {
        const dmGraphics::VertexAttributeInfo* attributes = 0;
        uint32_t attribute_count = 0;
        dmRender::GetMaterialProgramAttributes(material, &attributes, &attribute_count);
        for (int i = 0; i < attribute_count; ++i)
        {
            const dmGraphics::VertexAttributeInfo& attr = attributes[i];
            // The native instance declaration stores a mat4 normal matrix.
            if (attr.m_StepFunction == dmGraphics::VERTEX_STEP_FUNCTION_INSTANCE &&
                attr.m_SemanticType == dmGraphics::VertexAttribute::SEMANTIC_TYPE_NORMAL_MATRIX &&
                attr.m_VectorType == dmGraphics::VertexAttribute::VECTOR_TYPE_MAT3)
                return true;
            if (!IsDefaultStream(attr.m_NameHash, attr.m_SemanticType, attr.m_StepFunction))
            {
                return true;
            }
        }
        return false;
    }

    static void CreateCustomVertexDeclaration(
        dmGraphics::HContext graphics_context,
        const dmGraphics::HVertexDeclaration& vx_decl_in,
        const dmGraphics::VertexAttributeInfos& material_infos,
        const dmGraphics::VertexAttributeInfos* attribute_infos,
        uint32_t vertex_count,
        dmGraphics::HVertexDeclaration* vx_decl_out,
        dmGraphics::HVertexBuffer* vx_buffer_out,
        dmGraphics::VertexStepFunction step_function)
    {
        dmGraphics::HVertexStreamDeclaration stream_declaration = dmGraphics::NewVertexStreamDeclaration(graphics_context, step_function);
        bool has_matching_step_function = false;
        for (int i = 0; i < material_infos.m_NumInfos; ++i)
        {
            const dmGraphics::VertexAttributeInfo& attr          = attribute_infos->m_Infos[i];
            const dmGraphics::VertexAttributeInfo& attr_material = material_infos.m_Infos[i];

            if (attr.m_StepFunction != step_function)
                continue;

            // We can only have a single declaration for an instance buffer, so we need to include
            // all the instanced attributes in the declaration.
            if (step_function == dmGraphics::VERTEX_STEP_FUNCTION_INSTANCE || !IsDefaultStream(attr.m_NameHash, attr_material.m_SemanticType, step_function))
            {
                assert(attr.m_NameHash == attr_material.m_NameHash);
                dmGraphics::AddVertexStream(stream_declaration,
                    attr.m_NameHash,
                    dmGraphics::VectorTypeToElementCount(attr_material.m_VectorType), // Need the material attribute here to get the _actual_ element count
                    dmGraphics::GetGraphicsType(attr.m_DataType),
                    attr.m_Normalize);

                has_matching_step_function = true;
            }
        }

        if (has_matching_step_function)
        {
            *vx_decl_out = dmGraphics::NewVertexDeclaration(graphics_context, stream_declaration);
        }
        dmGraphics::DeleteVertexStreamDeclaration(stream_declaration);
    }

    static const dmGraphics::VertexAttributeInfo* FindAttribute(const dmGraphics::VertexAttributeInfos* attribute_infos, dmGraphics::VertexStepFunction step_function, dmGraphics::VertexAttribute::SemanticType semantic_type)
    {
        for (uint32_t i = 0; i < attribute_infos->m_NumInfos; ++i)
        {
            const dmGraphics::VertexAttributeInfo& attr = attribute_infos->m_Infos[i];
            if (attr.m_StepFunction == step_function && attr.m_SemanticType == semantic_type)
            {
                return &attr;
            }
        }
        return 0;
    }

    static void FillMorphWeightsFloatSlots(const float* weights, uint32_t weight_count, float* out, uint32_t slot_count)
    {
        for (uint32_t i = 0; i < slot_count; ++i)
        {
            out[i] = i < weight_count ? weights[i] : 0.0f;
        }
    }

    static uint8_t* WriteMeshAttributes(ModelWorld* world, dmRender::HRenderContext render_context, MeshRenderItem* render_item, dmGraphics::VertexStepFunction step_function, dmGraphics::VertexAttributeInfos* attribute_infos, uint8_t* write_ptr, uint32_t vertex_count)
    {
        const uint32_t mesh_semantics = dmGraphics::SEMANTIC_FLAG_POSITION | dmGraphics::SEMANTIC_FLAG_NORMAL |
                                        dmGraphics::SEMANTIC_FLAG_TANGENT | dmGraphics::SEMANTIC_FLAG_COLOR | dmGraphics::SEMANTIC_FLAG_TEXCOORD;
        if ((attribute_infos->m_SemanticFlags[step_function] & render_item->m_Buffers->m_SemanticFlags & mesh_semantics) && !render_item->m_Mesh->m_Positions.m_Count)
        {
            dmResource::Result result = LoadModelMeshData(dmGameObject::GetFactory(render_item->m_Component->m_Instance), render_item->m_Buffers, render_item->m_Mesh);
            if (result != dmResource::RESULT_OK)
            {
                dmLogError("Unable to load model CPU geometry (%s)", dmResource::ResultToString(result));
            }
        }

        dmVMath::Matrix4 normal_matrix;
        if (attribute_infos->m_SemanticFlags[step_function] & dmGraphics::SEMANTIC_FLAG_NORMAL_MATRIX)
        {
            normal_matrix = dmRender::GetNormalMatrix(render_context, render_item->m_World);
        }

        const float* world_matrix_channels[]         = { (float*) &render_item->m_World };
        const float* normal_matrix_channels[]        = { (float*) &normal_matrix };
        const float* texture_transform_2d_channels[] = { dmRig::TEXTURE_TRANSFORM_2D_IDENTITY };
        const float* morph_target_weights_channels[] = { 0 };
        dmGraphics::VertexAttribute::VectorType morph_target_weights_vector_type = dmGraphics::VertexAttribute::VECTOR_TYPE_VEC4;

    #define UNPACK_ATTRIBUTE_PTR(name) \
        (render_item->m_Mesh->name.m_Count ? render_item->m_Mesh->name.m_Data : 0)
        const float* uv_channels[]            = { UNPACK_ATTRIBUTE_PTR(m_Texcoord0), UNPACK_ATTRIBUTE_PTR(m_Texcoord1), };
        const float* color_channels[]         = { UNPACK_ATTRIBUTE_PTR(m_Colors) };
        const float* position_channels[]      = { UNPACK_ATTRIBUTE_PTR(m_Positions) };
        const float* normal_channels[]        = { UNPACK_ATTRIBUTE_PTR(m_Normals) };
        const float* tangent_channels[]       = { UNPACK_ATTRIBUTE_PTR(m_Tangents) };
    #undef UNPACK_ATTRIBUTE_PTR

        uint32_t uv_channels_count = (uv_channels[0] ? 1 : 0) + (uv_channels[1] ? 1 : 0);

        const dmGraphics::VertexAttributeInfo* morph_attribute = FindAttribute(attribute_infos, step_function, dmGraphics::VertexAttribute::SEMANTIC_TYPE_MORPH_TARGET_WEIGHTS);
        if (morph_attribute)
        {
            morph_target_weights_vector_type = morph_attribute->m_VectorType;
            const uint32_t weight_capacity = dmGraphics::VectorTypeToElementCount(morph_target_weights_vector_type);
            const uint32_t vec4_slots      = (weight_capacity + 3) / 4;
            const float* weights           = 0;
            uint32_t weights_count         = 0;

            GetRenderItemMorphWeights(render_item->m_Component, render_item, &weights, &weights_count);

            // Apply at most this mesh's own morph-target count; extra weights are ignored (set_blend_weights docs).
            weights_count = dmMath::Min(weights_count, render_item->m_Mesh->m_MorphTargetCount);

            dmArray<dmVMath::Vector4>& scratch = world->m_ScratchMorphWeightsConstants;
            scratch.EnsureSize(vec4_slots);
            FillMorphWeightsFloatSlots(weights, weights_count, (float*) scratch.Begin(), weight_capacity);
            morph_target_weights_channels[0] = (float*) scratch.Begin();

            const uint32_t mesh_morph_count = render_item->m_Mesh->m_MorphTargetCount;
            if (mesh_morph_count > weight_capacity)
            {
                dmLogOnceError("Model mesh has %u morph targets; material instance attribute `morph_targets_weights` has room for %u weight(s). Increase the attribute vector type. Extra weights are ignored.",
                    mesh_morph_count, weight_capacity);
            }
        }

        dmGraphics::WriteAttributeParams params = {};
        dmRig::SetMeshWriteAttributeParams(&params,
            attribute_infos,
            step_function,
            world_matrix_channels,
            normal_matrix_channels,
            0, // World space positions are not supported by local space materials
            position_channels,
            normal_channels,
            tangent_channels,
            color_channels,
            texture_transform_2d_channels,
            morph_target_weights_channels,
            morph_target_weights_vector_type,
            uv_channels,
            uv_channels_count);

        return dmGraphics::WriteAttributes(write_ptr, 0, vertex_count, params);
    }

    static void SetMeshAttributeRenderData(ModelWorld* world, ModelComponent* component, dmRender::HRenderContext render_context, const dmGraphics::VertexAttributeInfos* material_infos, const dmGraphics::VertexAttributeInfos* attribute_infos, MeshRenderItem* render_item, dmGraphics::VertexAttribute* model_attributes, uint32_t model_attribute_count, MeshAttributeRenderData* rd)
    {
        dmGraphics::HContext graphics_context = dmRender::GetGraphicsContext(render_context);

        // Build a custom scratch vertex that contains potential custom vertex attribute data
        dmGraphics::VertexAttributeInfos* non_default_attribute = GetScratchVertexAttributeInfos(material_infos->m_NumInfos);
        non_default_attribute->m_VertexStride = 0;
        non_default_attribute->m_NumInfos     = 0;
        non_default_attribute->m_SemanticFlags[dmGraphics::VERTEX_STEP_FUNCTION_VERTEX] = 0;
        non_default_attribute->m_SemanticFlags[dmGraphics::VERTEX_STEP_FUNCTION_INSTANCE] = 0;

        for (int i = 0; i < material_infos->m_NumInfos; ++i)
        {
            const dmGraphics::VertexAttributeInfo& attr_material = material_infos->m_Infos[i];
            const dmGraphics::VertexAttributeInfo& attr_model    = attribute_infos->m_Infos[i];

            if (attr_material.m_StepFunction != dmGraphics::VERTEX_STEP_FUNCTION_VERTEX)
                continue;

            // We should only include the custom vertex attributes here
            if (!IsDefaultStream(attr_model.m_NameHash, attr_material.m_SemanticType, attr_material.m_StepFunction))
            {
                uint32_t value_byte_size = dmGraphics::VectorTypeToElementCount(attr_model.m_VectorType) * dmGraphics::DataTypeToByteWidth(attr_model.m_DataType);
                uint32_t attribute_index = non_default_attribute->m_NumInfos++;

                dmGraphics::VertexAttributeInfo* writable_attribute_info = (dmGraphics::VertexAttributeInfo*) &non_default_attribute->m_Infos[attribute_index];
                *writable_attribute_info              = attr_model;
                writable_attribute_info->m_VectorType = attr_material.m_VectorType;

                non_default_attribute->m_VertexStride += value_byte_size;
                non_default_attribute->m_SemanticFlags[dmGraphics::VERTEX_STEP_FUNCTION_VERTEX] |= 1u << attr_model.m_SemanticType;
            }
        }

        // Instance-only layouts reuse the mesh's existing vertex buffer.
        if (non_default_attribute->m_NumInfos == 0)
        {
            render_item->m_DynamicVertexAttributesDirty = 0;
            return;
        }

        uint32_t vertex_count     = render_item->m_Buffers->m_VertexCount;
        uint32_t vertex_data_size = non_default_attribute->m_VertexStride * vertex_count;
        void* attribute_data      = malloc(vertex_data_size);
        uint8_t* vertex_write_ptr = (uint8_t*) attribute_data;

        vertex_write_ptr = WriteMeshAttributes(world, render_context, render_item, dmGraphics::VERTEX_STEP_FUNCTION_VERTEX, non_default_attribute, vertex_write_ptr, vertex_count);

        if (rd->m_VertexBuffer)
        {
            dmGraphics::SetVertexBufferData(rd->m_VertexBuffer, vertex_data_size, attribute_data, dmGraphics::BUFFER_USAGE_DYNAMIC_DRAW);
        }
        else
        {
            rd->m_VertexBuffer = dmGraphics::NewVertexBuffer(graphics_context, vertex_data_size, attribute_data, dmGraphics::BUFFER_USAGE_DYNAMIC_DRAW);
        }

        free(attribute_data);

        render_item->m_DynamicVertexAttributesDirty = 0;
    }

    static void SetMeshAttributeRenderData(ModelWorld* world, ModelComponent* component, dmRender::HRenderContext render_context, dmRender::HMaterial material, MeshRenderItem* render_item, dmGraphics::VertexAttribute* model_attributes, uint32_t model_attribute_count, MeshAttributeRenderData* rd)
    {
        dmGraphics::HVertexDeclaration vx_decl_vert = dmRender::GetVertexDeclaration(material, dmGraphics::VERTEX_STEP_FUNCTION_VERTEX);

        dmGraphics::VertexAttributeInfos material_infos;
        FillMaterialAttributeInfos(material, vx_decl_vert, &material_infos);

        dmGraphics::VertexAttributeInfos* attribute_infos = GetScratchVertexAttributeInfos(material_infos.m_NumInfos);
        FillAttributeInfos(&world->m_DynamicVertexAttributePool,
                    render_item->m_DynamicVertexAttributeIndex,
                    model_attributes,
                    model_attribute_count,
                    &material_infos,
                    attribute_infos,
                    GetRenderMaterialCoordinateSpace(material));

        SetMeshAttributeRenderData(world, component, render_context, &material_infos, attribute_infos, render_item, model_attributes, model_attribute_count, rd);
    }

    static void SetupMeshAttributeRenderData(ModelWorld* world, ModelComponent* component, dmRender::HRenderContext render_context, dmRender::HMaterial material, MeshRenderItem* render_item, dmGraphics::VertexAttribute* model_attributes, uint32_t model_attribute_count, MeshAttributeRenderData* rd)
    {
        dmGraphics::HContext graphics_context       = dmRender::GetGraphicsContext(render_context);
        dmGraphics::HVertexDeclaration vx_decl_vert = dmRender::GetVertexDeclaration(material, dmGraphics::VERTEX_STEP_FUNCTION_VERTEX);
        dmGraphics::HVertexDeclaration vx_decl_inst = dmRender::GetVertexDeclaration(material, dmGraphics::VERTEX_STEP_FUNCTION_INSTANCE);

        dmGraphics::VertexAttributeInfos material_infos;
        FillMaterialAttributeInfos(material, vx_decl_vert, &material_infos);

        dmGraphics::VertexAttributeInfos* attribute_infos = GetScratchVertexAttributeInfos(material_infos.m_NumInfos);
        FillAttributeInfos(&world->m_DynamicVertexAttributePool,
                    render_item->m_DynamicVertexAttributeIndex,
                    model_attributes,
                    model_attribute_count,
                    &material_infos,
                    attribute_infos,
                    GetRenderMaterialCoordinateSpace(material));

        // Do we need a custom instance declaration?
        if (vx_decl_inst)
        {
            CreateCustomVertexDeclaration(graphics_context, vx_decl_inst, material_infos, attribute_infos, 0, &rd->m_InstanceVertexDeclaration, 0, dmGraphics::VERTEX_STEP_FUNCTION_INSTANCE);
        }

        // Do we need a custom vertex declaration?
        if (vx_decl_vert)
        {
            CreateCustomVertexDeclaration(graphics_context, vx_decl_vert, material_infos, attribute_infos, render_item->m_Buffers->m_VertexCount, &rd->m_VertexDeclaration, &rd->m_VertexBuffer, dmGraphics::VERTEX_STEP_FUNCTION_VERTEX);
            SetMeshAttributeRenderData(world, component, render_context, &material_infos, attribute_infos, render_item, model_attributes, model_attribute_count, rd);
        }

        rd->m_Material     = material;
        rd->m_Initialized  = true;

        uint32_t render_item_index = (uint32_t)(render_item - component->m_RenderItems.Begin());
        rd->m_RenderItemIndex = (uint16_t) render_item_index;
    }

    static MeshAttributeRenderData* GetOrCreateMeshAttributeRenderDataForMaterial(ModelWorld* world,
        ModelComponent* component,
        MeshRenderItem* render_item,
        dmRender::HRenderContext render_context,
        dmRender::HMaterial render_material,
        dmGraphics::VertexAttribute* model_attributes,
        uint32_t model_attribute_count,
        MeshAttributeRenderData* attribute_rd)
    {
        uint32_t render_item_index = (uint32_t)(render_item - component->m_RenderItems.Begin());

        uint32_t layout_version = dmRender::GetMaterialVertexLayoutVersion(render_material);

        // Fast path: current entry already matches this render item and material
        if (attribute_rd && attribute_rd->m_Initialized &&
            attribute_rd->m_Material == render_material &&
            attribute_rd->m_VertexLayoutVersion == layout_version &&
            attribute_rd->m_RenderItemIndex == render_item_index)
        {
            attribute_rd->m_LastUsedFrame = world->m_CurrentFrameTick;
            return attribute_rd;
        }

        // Look for an existing entry for this render item + material combination,
        // and remember a released slot that can be reused on a cache miss.
        MeshAttributeRenderData* free_rd = 0x0;
        for (uint32_t i = 0; i < component->m_MeshAttributeRenderDatas.Size(); ++i)
        {
            MeshAttributeRenderData* rd = &component->m_MeshAttributeRenderDatas[i];
            if (!rd->m_Initialized)
            {
                if (!free_rd)
                {
                    free_rd = rd;
                }
                continue;
            }
            if (rd->m_Material == render_material &&
                rd->m_RenderItemIndex == render_item_index)
            {
                if (rd->m_VertexLayoutVersion == layout_version)
                {
                    rd->m_LastUsedFrame = world->m_CurrentFrameTick;
                    return rd;
                }

                // Rebuild this override in its own slot instead of growing the cache on each reload.
                ReleaseMeshAttributeRenderData(rd);
                free_rd = rd;
                break;
            }
        }

        // If we have an uninitialized primary slot for this render item, reuse it
        MeshAttributeRenderData* rd = 0x0;
        if (attribute_rd && !attribute_rd->m_Initialized)
        {
            rd = attribute_rd;
        }
        else if (free_rd)
        {
            rd = free_rd;
        }
        else
        {
            // Otherwise, allocate a new slot in the component pool
            uint32_t new_index = component->m_MeshAttributeRenderDatas.Size();
            component->m_MeshAttributeRenderDatas.OffsetCapacity(1);
            component->m_MeshAttributeRenderDatas.SetSize(component->m_MeshAttributeRenderDatas.Capacity());

            rd = &component->m_MeshAttributeRenderDatas[new_index];
            memset(rd, 0, sizeof(MeshAttributeRenderData));
        }

        // Initialize the backing storage
        SetupMeshAttributeRenderData(world, component,
            render_context,
            render_material,
            render_item,
            model_attributes,
            model_attribute_count,
            rd);

        rd->m_VertexLayoutVersion = layout_version;
        rd->m_LastUsedFrame = world->m_CurrentFrameTick;

        return rd;
    }

    static void SetupRequiresBindPoseCaching(ModelComponent* component)
    {
        if (!component->m_RigInstance)
        {
            return;
        }

        component->m_RequiresBindPoseCaching = false;

        uint32_t render_item_count = component->m_RenderItems.Size();
        for (uint32_t j = 0; j < render_item_count; ++j)
        {
            const MeshRenderItem& render_item = component->m_RenderItems[j];
            if (!render_item.m_Enabled)
            {
                continue;
            }
            if (render_item.m_Buffers->m_RigModelVertexFormat == RIG_MODEL_VERTEX_FORMAT_SKINNED)
            {
                component->m_RequiresBindPoseCaching = true;
                return;
            }
        }
    }

    static void SetupRenderItems(ModelWorld* world, ModelComponent* component, ModelResource* resource)
    {
        // Retire registrations before a reload can move or replace their user data.
        for (uint32_t i = 0; i < component->m_RenderItems.Size(); ++i)
        {
            dmRender::DeleteRenderItem(world->m_RenderContext, component->m_RenderItems[i].m_RenderItem);
            if (component->m_RenderItems[i].m_RenderConstants)
            {
                dmGameSystem::DestroyRenderConstants(component->m_RenderItems[i].m_RenderConstants);
            }
            FreeMaterialAttribute(world->m_DynamicVertexAttributePool, component->m_RenderItems[i].m_DynamicVertexAttributeIndex);
        }
        for (uint32_t i = 0; i < component->m_MeshAttributeRenderDatas.Size(); ++i)
        {
            ReleaseMeshAttributeRenderData(&component->m_MeshAttributeRenderDatas[i]);
        }
        component->m_RenderItems.SetCapacity(resource->m_Meshes.Size());
        component->m_RenderItems.SetSize(0);

        uint32_t num_custom_attributes = 0;

        dmHashTable64<uint32_t>* bone_id_to_indices = 0;
        if (resource->m_RigScene->m_SkeletonRes)
            bone_id_to_indices = &resource->m_RigScene->m_SkeletonRes->m_BoneIndices;

        for (uint32_t i = 0; i < resource->m_Meshes.Size(); ++i)
        {
            MeshRenderItem item;
            item.m_World = Matrix4::identity();
            item.m_RenderItem = 0;
            item.m_Buffers = resource->m_Meshes[i].m_Buffers;
            item.m_Component = component;
            item.m_Model = resource->m_Meshes[i].m_Model;
            item.m_LocalTransformIsIdentity = IsIdentityTransform(item.m_Model->m_Local);
            item.m_Mesh = resource->m_Meshes[i].m_Mesh;
            item.m_MorphTargetTexture = resource->m_Meshes[i].m_MorphTargetTexture ? resource->m_Meshes[i].m_MorphTargetTexture->m_Texture : 0;
            item.m_MorphModelId = resource->m_Meshes[i].m_MorphModelId;
            item.m_RenderConstants = 0;
            item.m_MaterialIndex = resource->m_Meshes[i].m_Mesh->m_MaterialIndex;
            item.m_Enabled = 1;
            item.m_BoneIndex = dmRig::INVALID_BONE_INDEX;
            item.m_AttributeRenderDataIndex = ATTRIBUTE_RENDER_DATA_INDEX_UNUSED;
            item.m_DynamicVertexAttributeIndex = INVALID_DYNAMIC_ATTRIBUTE_INDEX;
            item.m_InstanceRenderHash = 0;

            // Only rigid meshes need the bone pose here. Skinned meshes apply it in the vertex shader.
            if (item.m_Model->m_BoneId && bone_id_to_indices && item.m_Buffers->m_RigModelVertexFormat == RIG_MODEL_VERTEX_FORMAT_STATIC)
            {
                uint32_t* idx = bone_id_to_indices->Get(item.m_Model->m_BoneId);
                if (idx)
                {
                    item.m_BoneIndex = *idx;
                }
            }

            dmRender::HMaterial material = GetComponentMaterial(component, component->m_Resource, item.m_MaterialIndex);

            if (HasCustomVertexAttributes(material))
            {
                item.m_AttributeRenderDataIndex = num_custom_attributes;
                num_custom_attributes++;
            }

            component->m_RenderItems.Push(item);
            MeshRenderItem& render_item = component->m_RenderItems[i];
            render_item.m_RenderItem = dmRender::NewRenderItem(world->m_RenderContext, world->m_RenderDispatch, (uintptr_t)&render_item);
            dmRender::SetBoundingOBB(world->m_RenderContext, render_item.m_RenderItem, render_item.m_Mesh->m_AabbMin, render_item.m_Mesh->m_AabbMax);
            SetRenderItemMaterial(world, &render_item, material);
            dmRender::Enable(world->m_RenderContext, render_item.m_RenderItem, component->m_DoRender && render_item.m_Enabled);
        }
        component->m_RenderItemsDirty = 1;

        SetupRequiresBindPoseCaching(component);

        component->m_MeshAttributeRenderDatas.SetCapacity(num_custom_attributes);
        component->m_MeshAttributeRenderDatas.SetSize(num_custom_attributes);
        if (!component->m_MeshAttributeRenderDatas.Empty())
            memset(component->m_MeshAttributeRenderDatas.Begin(), 0, component->m_MeshAttributeRenderDatas.Size() * sizeof(MeshAttributeRenderData));
    }

    static dmGameObject::CreateResult SetupRigInstance(dmRig::HRigContext rig_context, ModelComponent* component, RigSceneResource* rig_resource, dmhash_t animation)
    {
        dmRig::InstanceCreateParams create_params = {0};

        if (component->m_Resource->m_Model->m_CreateGoBones)
        {
            create_params.m_PoseCallback = CompModelPoseCallback;
            create_params.m_PoseCBUserData1 = component;
            create_params.m_PoseCBUserData2 = 0;
        }
        create_params.m_EventCallback = CompModelEventCallback;
        create_params.m_EventCBUserData1 = &component->m_AnimationCallbacks;
        create_params.m_EventCBUserData2 = 0;

        create_params.m_BindPose = &rig_resource->m_BindPose;
        create_params.m_Skeleton = rig_resource->m_SkeletonRes == 0x0 ? 0x0 : rig_resource->m_SkeletonRes->m_Skeleton;
        if (create_params.m_Skeleton)
        {
            create_params.m_BoneIndices = rig_resource->m_SkeletonRes == 0x0 ? 0x0 : &rig_resource->m_SkeletonRes->m_BoneIndices;
        }
        else if (rig_resource->m_AnimationSetRes)
        {
            dmLogWarning("Model has animations but no skeleton set. Only morph target animations will be used.");
        }
        create_params.m_AnimationSet = rig_resource->m_AnimationSetRes == 0x0 ? 0x0 : rig_resource->m_AnimationSetRes->m_AnimationSet;
        create_params.m_MeshSet      = rig_resource->m_MeshSetRes->m_MeshSet;

        // Let's choose the first model for the animation
        create_params.m_ModelId          = 0; // Let's use all models
        create_params.m_DefaultAnimation = animation;

        dmRig::Result res = dmRig::InstanceCreate(rig_context, create_params, &component->m_RigInstance);
        if (res != dmRig::RESULT_OK) {
            dmLogError("Failed to create a rig instance needed by model: %d.", res);
            if (res == dmRig::RESULT_ERROR_BUFFER_FULL) {
                dmLogError("Try increasing the model.max_count value in game.project");
                return dmGameObject::CREATE_RESULT_TOO_MANY_COMPONENTS;
            }
            return dmGameObject::CREATE_RESULT_UNKNOWN_ERROR;
        }

        dmRig::SetEnabled(component->m_RigInstance, component->m_Enabled);
        return dmGameObject::CREATE_RESULT_OK;
    }

    dmGameObject::CreateResult CompModelCreate(const dmGameObject::ComponentCreateParams& params)
    {
        ModelWorld* world = (ModelWorld*)params.m_World;

        if (world->m_Components.Full())
        {
            ShowFullBufferError("Model", MODEL_MAX_COUNT_KEY, world->m_Components.Capacity());
            return dmGameObject::CREATE_RESULT_TOO_MANY_COMPONENTS;
        }
        uint32_t index = world->m_Components.Alloc();
        ModelComponent* component = new ModelComponent;
        memset(component, 0, sizeof(ModelComponent));
        world->m_Components.Set(index, component);
        component->m_Instance = params.m_Instance;
        component->m_ComponentIndex = params.m_ComponentIndex;
        component->m_Transform = dmTransform::Transform(Vector3(params.m_Position), params.m_Rotation, 1.0f);
        component->m_TransformIsIdentity = IsIdentityTransform(component->m_Transform);
        ModelResource* resource = (ModelResource*)params.m_Resource;
        component->m_Resource = resource;

        component->m_Enabled = 1;
        component->m_DoRender = 0;
        component->m_RenderConstants = 0;

        // Create GO<->bone representation
        // We need to make sure that bone GOs are created before we start the default animation.
        if (component->m_Resource->m_Model->m_CreateGoBones)
        {
            if (!CreateGOBones(component))
            {
                dmLogError("Failed to create game objects for bones in model. Consider increasing collection max instances (collection.max_instances).");
                DestroyComponent(world, index);
                return dmGameObject::CREATE_RESULT_UNKNOWN_ERROR;
            }
        }

        // Create rig instance
        component->m_RigInstance = 0;

        dmGameObject::CreateResult res = SetupRigInstance(world->m_RigContext, component, resource->m_RigScene, dmHashString64(resource->m_Model->m_DefaultAnimation));
        if (res != dmGameObject::CREATE_RESULT_OK)
        {
            DestroyComponent(world, index);
            return res;
        }

        if (world->m_RenderDispatch == 0)
        {
            world->m_RenderDispatch = dmRender::RegisterRenderListDispatch(world->m_RenderContext, RenderListDispatch, 0, world);
            if (world->m_RenderDispatch == 0)
            {
                DestroyComponent(world, index);
                return dmGameObject::CREATE_RESULT_UNKNOWN_ERROR;
            }
        }
        SetupRenderItems(world, component, resource);

        component->m_ReHash = 1;

        *params.m_UserData = (uintptr_t)index;
        return dmGameObject::CREATE_RESULT_OK;
    }

    void* CompModelGetComponent(const dmGameObject::ComponentGetParams& params)
    {
        ModelWorld* world = (ModelWorld*)params.m_World;
        return (void*)world->m_Components.Get(params.m_UserData);
    }

    static void DestroyChannel(HModelWorld world, ModelAnimationChannel* channel)
    {
        ClearAnimationCallbacks(channel->m_AnimationCallbacks);
        dmRig::DeletePoseSource(world->m_RigContext, channel->m_RigInstance);
        dmResource::Release(world->m_Factory, channel->m_Skeleton);
        dmResource::Release(world->m_Factory, channel->m_AnimationSet);
        delete channel;
    }

    static void ReleaseChannel(ModelWorld* world, ModelAnimationChannel* channel)
    {
        if (channel && --channel->m_Followers == 0)
        {
            world->m_Channels.Erase(channel->m_Name);
            DestroyChannel(world, channel);
        }
    }

    static void DestroyModelRig(ModelWorld* world, ModelComponent* component)
    {
        ClearAnimationCallbacks(component->m_AnimationCallbacks);
        if (component->m_RigInstance)
        {
            // Destroy the follower directly. Only a surviving model needs a copy of the shared pose.
            dmRig::InstanceDestroy(world->m_RigContext, component->m_RigInstance);
            component->m_RigInstance = 0;
            ReleaseChannel(world, component->m_Channel);
            component->m_Channel = 0;
        }
    }

    static void DestroyComponent(ModelWorld* world, uint32_t index)
    {
        ModelComponent* component = world->m_Components.Get(index);
        DestroyModelRig(world, component);

        TrimGOBones(component, 0);

        for (uint32_t i = 0; i < component->m_MeshAttributeRenderDatas.Size(); ++i)
        {
            MeshAttributeRenderData& rd = component->m_MeshAttributeRenderDatas[i];
            ReleaseMeshAttributeRenderData(&rd);
        }

        if (component->m_RenderConstants){
            dmGameSystem::DestroyRenderConstants(component->m_RenderConstants);
        }

        for (int i = 0; i < component->m_RenderItems.Size(); ++i)
        {
            dmRender::DeleteRenderItem(world->m_RenderContext, component->m_RenderItems[i].m_RenderItem);
            if (component->m_RenderItems[i].m_RenderConstants)
            {
                dmGameSystem::DestroyRenderConstants(component->m_RenderItems[i].m_RenderConstants);
            }

            FreeMaterialAttribute(world->m_DynamicVertexAttributePool, component->m_RenderItems[i].m_DynamicVertexAttributeIndex);
        }

        delete component;
        world->m_Components.Free(index, true);
    }

    dmGameObject::CreateResult CompModelDestroy(const dmGameObject::ComponentDestroyParams& params)
    {
        ModelWorld* world = (ModelWorld*)params.m_World;
        uint32_t index = *params.m_UserData;
        ModelComponent* component = world->m_Components.Get(index);
        dmResource::HFactory factory = dmGameObject::GetFactory(params.m_Instance);
        if (component->m_Material)
        {
            dmResource::Release(factory, component->m_Material);
        }
        for (uint32_t i = 0; i < dmRender::RenderObject::MAX_TEXTURE_COUNT; ++i)
        {
            if (component->m_Textures[i])
            {
                dmResource::Release(factory, component->m_Textures[i]);
            }
        }
        DestroyComponent(world, index);
        return dmGameObject::CREATE_RESULT_OK;
    }

    #if 0
    static void PrintVertexDeclarations(dmGraphics::HVertexDeclaration* vertex_declarations, uint32_t count)
    {
        for (int i = 0; i < count; ++i)
        {
            dmLogInfo("Vertex Declaration %d:", i);

            if (vertex_declarations[i])
            {
                for (int j = 0; j < vertex_declarations[i]->m_StreamCount; ++j)
                {
                    dmLogInfo("  Stream %d:", j);
                    dmLogInfo("    Hash %llu", vertex_declarations[i]->m_Streams[j].m_NameHash);
                    dmLogInfo("    Name %s", dmHashReverseSafe64(vertex_declarations[i]->m_Streams[j].m_NameHash));
                }
            }
        }
    }
    #endif

    static void FillMorphWeightsVector4Slots(const float* weights, uint32_t weight_count, dmVMath::Vector4* out, uint32_t num_vec4_slots)
    {
        for (uint32_t s = 0; s < num_vec4_slots; ++s)
        {
            const uint32_t base = s * 4;
            out[s].setX(base + 0 < weight_count ? weights[base + 0] : 0.0f);
            out[s].setY(base + 1 < weight_count ? weights[base + 1] : 0.0f);
            out[s].setZ(base + 2 < weight_count ? weights[base + 2] : 0.0f);
            out[s].setW(base + 3 < weight_count ? weights[base + 3] : 0.0f);
        }
    }

    static inline bool MorphTargetsNeedShaderData(const MeshRenderItem* render_item, dmRender::HMaterial material)
    {
        return render_item->m_Mesh->m_MorphTargetCount > 0 && dmRender::GetMaterialHasMorphTargetsSampler(material);
    }

    static inline bool MorphTargetsNeedUniformWeights(const MeshRenderItem* render_item, dmRender::HMaterial material)
    {
        return MorphTargetsNeedShaderData(render_item, material) && !dmRender::GetMaterialHasMorphTargetWeightsAttribute(material);
    }

    static void ApplyMorphWeights(ModelWorld* world, dmRender::RenderObject* ro, dmRender::HMaterial material,
                                  ModelComponent* component, const MeshRenderItem* render_item)
    {
        if (!MorphTargetsNeedUniformWeights(render_item, material))
        {
            return;
        }

        dmRender::HConstant mw_constant = 0;
        uint32_t shader_vec4_slots = 1;
        if (dmRender::GetMaterialProgramConstant(material, dmRender::CONSTANT_MORPH_TARGETS_WEIGHTS, mw_constant))
        {
            dmRender::GetConstantValues(mw_constant, &shader_vec4_slots);
            if (shader_vec4_slots == 0)
            {
                shader_vec4_slots = 1;
            }
        }

        const uint32_t mesh_morph_count = render_item->m_Mesh->m_MorphTargetCount;
        const uint32_t max_weights_in_shader = shader_vec4_slots * 4;
        if (mesh_morph_count > max_weights_in_shader)
        {
            dmLogOnceError("Model mesh has %u morph targets; material uniform `morph_targets_weights` has %u vec4 slot(s) (%u weights). Increase the array size in the vertex shader. Extra weights are ignored.",
                mesh_morph_count, shader_vec4_slots, max_weights_in_shader);
        }

        if (!ro->m_ConstantBuffer)
        {
            return;
        }

        uint32_t weights_count = 0;
        const float* weights = 0;
        GetRenderItemMorphWeights(component, render_item, &weights, &weights_count);

        // Apply at most this mesh's own morph-target count; extra weights are ignored (set_blend_weights docs).
        weights_count = dmMath::Min(weights_count, mesh_morph_count);

        dmArray<dmVMath::Vector4>& scratch = world->m_ScratchMorphWeightsConstants;
        scratch.EnsureSize(shader_vec4_slots);
        FillMorphWeightsVector4Slots(weights, weights_count, scratch.Begin(), shader_vec4_slots);

        dmRender::SetNamedConstant(ro->m_ConstantBuffer, dmRender::CONSTANT_MORPH_TARGETS_WEIGHTS, scratch.Begin(), shader_vec4_slots);
    }

    static inline dmGraphics::HVertexDeclaration GetBaseVertexDeclaration(ModelWorld* world, dmRender::HMaterial material, bool has_skin_data)
    {
        return has_skin_data ? world->m_VertexDeclarationSkinned : world->m_VertexDeclaration;
    }

    static inline dmGraphics::HVertexDeclaration GetBaseInstanceDeclaration(ModelWorld* world, dmRender::HMaterial material, bool has_skin_data)
    {
        return has_skin_data && dmRender::GetMaterialHasSkinnedAttributes(material) ? world->m_InstanceVertexDeclarationSkinned : world->m_InstanceVertexDeclaration;
    }

    static HComponentRenderConstants GetScratchConstantBuffer(ModelWorld* world)
    {
        if (world->m_ScratchConstantBuffers.Size() == world->m_ScratchConstantBuffersCount)
        {
            world->m_ScratchConstantBuffers.OffsetCapacity(8);
            uint32_t size_now = world->m_ScratchConstantBuffers.Size();
            world->m_ScratchConstantBuffers.SetSize(world->m_ScratchConstantBuffers.Capacity());
            memset(&world->m_ScratchConstantBuffers[size_now], 0, sizeof(HComponentRenderConstants) * 8);
        }

        HComponentRenderConstants constants = world->m_ScratchConstantBuffers[world->m_ScratchConstantBuffersCount];
        if (constants == 0)
        {
            world->m_ScratchConstantBuffers[world->m_ScratchConstantBuffersCount] = dmGameSystem::CreateRenderConstants();
            constants = world->m_ScratchConstantBuffers[world->m_ScratchConstantBuffersCount];
        }

        world->m_ScratchConstantBuffersCount++;
        return constants;
    }

    static void BindModelTexture(dmRender::RenderObject* ro, dmRender::HMaterial material, dmhash_t sampler, dmGraphics::HTexture texture)
    {
        if (texture)
        {
            uint32_t unit = dmRender::GetMaterialSamplerUnit(material, sampler);
            if (unit < dmRender::RenderObject::MAX_TEXTURE_COUNT)
                ro->m_Textures[unit] = texture;
        }
    }

    static void BindModelTextures(ModelWorld* world, dmRender::HMaterial material, dmRender::RenderObject* ro, const MeshRenderItem* item)
    {
        if (IsRenderItemSkinned(item->m_Component, item))
            BindModelTexture(ro, material, dmRender::SAMPLER_POSE_MATRIX_CACHE, world->m_SkinnedAnimationData.m_BindPoseCacheTexture);
        BindModelTexture(ro, material, dmRender::SAMPLER_MORPH_TARGETS, item->m_MorphTargetTexture);
    }

    static dmVMath::Vector4 GetModelAnimationData(ModelWorld* world, ModelComponent* component, dmGraphics::HContext graphics_context)
    {
        if (component->m_Resource->m_RigScene->m_SkeletonRes &&
            dmRig::HasPoseMatrixCacheAnimatedPose(component->m_RigInstance) &&
            dmRig::GetPoseMatrixCacheDataOffset(world->m_RigContext, component->m_RigInstance) != dmRig::INVALID_POSE_MATRIX_CACHE_ENTRY)
        {
            // Three vectors per matrix; the fourth is always 0,0,0,1.
            uint32_t cache_offset = 3 * dmRig::GetPoseMatrixCacheDataOffset(world->m_RigContext, component->m_RigInstance);
            dmGraphics::TextureInfo texture_info = dmGraphics::GetTextureInfo(graphics_context, world->m_SkinnedAnimationData.m_BindPoseCacheTexture);
            return dmVMath::Vector4((float)cache_offset, (float)GetBoneCount(component->m_RigInstance),
                (float)texture_info.m_Width, (float)texture_info.m_Height);
        }
        return dmVMath::Vector4(0.0f);
    }

    static bool ApplyPBRMaterial(dmGraphics::HContext graphics_context, ModelComponent* component, MeshRenderItem* render_item,
                                 dmRender::HMaterial material, HComponentRenderConstants* constants, dmRender::RenderObject* ro)
    {
        dmRenderDDF::MaterialDesc::PbrParameters parameters;
        dmRender::GetMaterialPBRParameters(material, &parameters);
        if (parameters.m_HasFixedLayout && dmGraphics::IsContextFeatureSupported(graphics_context, dmGraphics::CONTEXT_FEATURE_UNIFORM_BUFFER))
        {
            return SetModelMaterialBuffer(graphics_context, component->m_Resource, material, render_item->m_MaterialIndex, ro);
        }

        // Legacy path - no uniform buffers are supported
        if (FillPBRConstants(component->m_Resource, &render_item->m_RenderConstants, material, render_item->m_MaterialIndex))
        {
            CopyRenderConstants(render_item->m_RenderConstants, *constants);
            *constants = render_item->m_RenderConstants;
        }
        return true;
    }

    static uint32_t GetMeshBufferSize(const ModelResourceBuffers* buffers)
    {
        uint32_t stride = buffers->m_RigModelVertexFormat == RIG_MODEL_VERTEX_FORMAT_SKINNED ? sizeof(dmRig::RigModelSkinnedVertex) : sizeof(dmRig::RigModelVertex);
        return buffers->m_VertexCount * stride + buffers->m_IndexCount * (buffers->m_IndexBufferElementType == dmGraphics::TYPE_UNSIGNED_INT ? 4 : 2);
    }

    static void RenderBatchLocalVSInstanced(ModelWorld* world, dmRender::HRenderContext render_context,
                                            dmRender::HMaterial render_context_material, uint32_t material_index,
                                            ModelComponent* component, dmRender::RenderListEntry* buf, uint32_t* begin, uint32_t* end, dmGraphics::HVertexDeclaration inst_decl)
    {
        DM_PROFILE("VSInstanced");

        MeshRenderItem* render_item = (MeshRenderItem*)buf[*begin].m_UserData;
        const bool      gpu_driven = dmRender::IsRenderItemGpuDriven(render_context, render_item->m_RenderItem);
        if (!gpu_driven && dmRender::GetBufferIndex(render_context, world->m_InstanceBufferLocalSpace) < world->m_InstanceBufferDispatchCount)
        {
            dmRender::AddRenderBuffer(render_context, world->m_InstanceBufferLocalSpace);
        }

        uint32_t instance_count               = end - begin;
        uint32_t instance_stride              = dmGraphics::GetVertexDeclarationStride(inst_decl);
        MeshAttributeRenderData* attribute_rd = 0;
        dmRender::HMaterial render_material   = GetRenderMaterial(render_context_material, component, component->m_Resource, material_index);
        dmGraphics::HContext graphics_context = dmRender::GetGraphicsContext(render_context);

        const bool render_material_has_morph_target_weights_attribute = dmRender::GetMaterialHasMorphTargetWeightsAttribute(render_material);
        // Cache ownership can differ across instances after a material override.
        // Reserve and pack one instance layout for the whole batch.
        const bool use_attribute_render_data = HasCustomVertexAttributes(render_material) ||
        render_material_has_morph_target_weights_attribute || render_item->m_AttributeRenderDataIndex != ATTRIBUTE_RENDER_DATA_INDEX_UNUSED;
        uint32_t required_instance_buffer_memory = instance_count * instance_stride;

        if (!use_attribute_render_data)
        {
            if (IsRenderItemSkinned(component, render_item))
            {
                required_instance_buffer_memory = instance_count * sizeof(ModelSkinnedInstanceData);
            }
            else
            {
                required_instance_buffer_memory = instance_count * sizeof(ModelInstanceData);
            }
        }

        if (!gpu_driven && world->m_InstanceBufferDataLocalSpace.Remaining() < required_instance_buffer_memory)
        {
            DM_MEMORY_SCOPE("Render/ModelInstances");
            world->m_InstanceBufferDataLocalSpace.OffsetCapacity(required_instance_buffer_memory - world->m_InstanceBufferDataLocalSpace.Remaining());
        }

        bool has_skin_data = render_item->m_Buffers->m_RigModelVertexFormat == RIG_MODEL_VERTEX_FORMAT_SKINNED;

        dmGraphics::HVertexDeclaration vx_decl_base = GetBaseVertexDeclaration(world, render_material, has_skin_data);
        dmGraphics::HVertexDeclaration inst_decl_base = GetBaseInstanceDeclaration(world, render_material, has_skin_data);

        uint8_t* instance_write_ptr = world->m_InstanceBufferDataLocalSpace.End();

        world->m_RenderObjects.SetSize(world->m_RenderObjects.Size()+1);
        dmRender::RenderObject& ro = world->m_RenderObjects.Back();

        ro.Init();
        ro.m_Material                                     = GetComponentMaterial(component, component->m_Resource, material_index);
        ro.m_PrimitiveType                                = dmGraphics::PRIMITIVE_TRIANGLES;
        ro.m_VertexStart                                  = render_item->m_Buffers->m_IndexBufferOffset;
        ro.m_VertexCount                                  = render_item->m_Buffers->m_IndexCount;
        ro.m_IndexBuffer                                  = render_item->m_Buffers->m_IndexBuffer;              // May be 0
        ro.m_IndexType                                    = render_item->m_Buffers->m_IndexBufferElementType;
        ro.m_InstanceCount                                = instance_count;
        ro.m_VertexDeclarations[VX_DECL_BASE_BUFFER]      = vx_decl_base;
        ro.m_VertexBuffers[VX_DECL_BASE_BUFFER]           = render_item->m_Buffers->m_VertexBuffer;
        ro.m_VertexBufferOffsets[VX_DECL_BASE_BUFFER]     = render_item->m_Buffers->m_VertexBufferOffset;
        ro.m_WorldTransform                               = render_item->m_World;
        ro.m_VertexDeclarations[VX_DECL_INSTANCE_BUFFER]  = inst_decl_base;
        ro.m_VertexBuffers[VX_DECL_INSTANCE_BUFFER]       = (dmGraphics::HVertexBuffer) dmRender::GetBuffer(render_context, world->m_InstanceBufferLocalSpace);
        ro.m_VertexBufferOffsets[VX_DECL_INSTANCE_BUFFER] = world->m_InstanceBufferDataLocalSpace.Size();

        dmGraphics::VertexAttributeInfos material_infos;
        dmGraphics::VertexAttributeInfos* attribute_infos = 0;
        FillMaterialAttributeInfos(render_material, inst_decl, &material_infos);
        dmRender::InstanceTransformLayout transform_layout;
        int32_t animation_offset;
        const bool use_transform_layout = dmRender::GetMaterialInstanceTransformLayout(render_material, &transform_layout, &animation_offset);
        const bool share_batch_vertex_data = use_transform_layout && CanShareVertexData(render_material);

        uint8_t animation_attribute_index = dmRender::INVALID_MATERIAL_ATTRIBUTE_INDEX;
        if (!use_transform_layout)
        {
            animation_attribute_index = dmRender::GetMaterialAttributeIndex(render_material, dmRender::VERTEX_STREAM_ANIMATION_DATA);
            if (animation_attribute_index != dmRender::INVALID_MATERIAL_ATTRIBUTE_INDEX &&
                material_infos.m_Infos[animation_attribute_index].m_StepFunction != dmGraphics::VERTEX_STEP_FUNCTION_INSTANCE)
            {
                animation_attribute_index = dmRender::INVALID_MATERIAL_ATTRIBUTE_INDEX;
            }
        }

        FillTextures(&ro, component, material_index);

        MeshAttributeRenderData  shared_attribute_data;
        bool                     has_shared_attribute_data = false;
        bool                     shared_attributes_bound = false;

        // GPU instancing shares the immutable vertex data; prepare it once.
        uint32_t* prepare_end = gpu_driven ? begin + 1 : end;
        for (uint32_t* i = begin; i != prepare_end; i++)
        {
            MeshRenderItem* instance_render_item = (MeshRenderItem*)buf[*i].m_UserData;
            ModelComponent* instance_component = instance_render_item->m_Component;

            if (use_attribute_render_data)
            {
                // Immutable vertex attributes match within this batch. Only the matrices vary per instance.
                const bool share_vertex_data = share_batch_vertex_data &&
                instance_component->m_Resource == component->m_Resource &&
                instance_render_item->m_Mesh == render_item->m_Mesh &&
                instance_render_item->m_DynamicVertexAttributeIndex == INVALID_DYNAMIC_ATTRIBUTE_INDEX;
                if (share_vertex_data && has_shared_attribute_data)
                {
                    attribute_rd = &shared_attribute_data;
                }
                else
                {
                    // The overridden material from the render script might be setup with custom vertex attributes,
                    // while the component material might not. In this case, we need to setup the attribute render data
                    // specifically for the render material.
                    if (instance_render_item->m_AttributeRenderDataIndex == ATTRIBUTE_RENDER_DATA_INDEX_UNUSED)
                    {
                        instance_render_item->m_AttributeRenderDataIndex = instance_component->m_MeshAttributeRenderDatas.Size();
                        instance_component->m_MeshAttributeRenderDatas.OffsetCapacity(1);
                        instance_component->m_MeshAttributeRenderDatas.SetSize(instance_component->m_MeshAttributeRenderDatas.Capacity());
                        memset(&instance_component->m_MeshAttributeRenderDatas[instance_render_item->m_AttributeRenderDataIndex], 0, sizeof(MeshAttributeRenderData));
                    }

                    attribute_rd = &instance_component->m_MeshAttributeRenderDatas[instance_render_item->m_AttributeRenderDataIndex];

                    // Reuse or create attribute render data for this render item + material combination
                    attribute_rd = GetOrCreateMeshAttributeRenderDataForMaterial(world,
                                                                                 instance_component,
                                                                                 instance_render_item,
                                                                                 render_context,
                                                                                 render_material,
                                                                                 instance_component->m_Resource->m_Materials[material_index].m_Attributes,
                                                                                 instance_component->m_Resource->m_Materials[material_index].m_AttributeCount,
                                                                                 attribute_rd);

                    if (!use_transform_layout || instance_render_item->m_DynamicVertexAttributesDirty)
                    {
                        FillMaterialAttributeInfos(render_material, attribute_rd->m_InstanceVertexDeclaration, &material_infos);

                        if (attribute_infos == 0)
                        {
                            attribute_infos = GetScratchVertexAttributeInfos(material_infos.m_NumInfos);
                        }

                        FillAttributeInfos(&world->m_DynamicVertexAttributePool,
                                           instance_render_item->m_DynamicVertexAttributeIndex,
                                           instance_component->m_Resource->m_Materials[material_index].m_Attributes,
                                           instance_component->m_Resource->m_Materials[material_index].m_AttributeCount,
                                           &material_infos,
                                           attribute_infos,
                                           GetRenderMaterialCoordinateSpace(render_material));

                        if (instance_render_item->m_DynamicVertexAttributesDirty)
                        {
                            SetMeshAttributeRenderData(world, instance_component, render_context, &material_infos, attribute_infos, instance_render_item, instance_component->m_Resource->m_Materials[material_index].m_Attributes, instance_component->m_Resource->m_Materials[material_index].m_AttributeCount, attribute_rd);

                            // The vertex rebuild filters the shared scratch list. Restore the full
                            // attribute list before writing this instance's data.
                            FillAttributeInfos(&world->m_DynamicVertexAttributePool,
                                               instance_render_item->m_DynamicVertexAttributeIndex,
                                               instance_component->m_Resource->m_Materials[material_index].m_Attributes,
                                               instance_component->m_Resource->m_Materials[material_index].m_AttributeCount,
                                               &material_infos,
                                               attribute_infos,
                                               GetRenderMaterialCoordinateSpace(render_material));
                        }
                    }

                    if (share_vertex_data)
                    {
                        // Another mesh can grow the component's cache during this batch.
                        shared_attribute_data = *attribute_rd;
                        has_shared_attribute_data = true;
                        attribute_rd = &shared_attribute_data;
                    }
                }

                if (!share_vertex_data || !shared_attributes_bound)
                {
                    if (dmGraphics::GetVertexDeclarationStreamCount(attribute_rd->m_VertexDeclaration) > 0)
                    {
                        ro.m_VertexDeclarations[VX_DECL_CUSTOM_BUFFER] = attribute_rd->m_VertexDeclaration;
                        ro.m_VertexBuffers[VX_DECL_CUSTOM_BUFFER] = attribute_rd->m_VertexBuffer;

                        // Update statistics for custom vertex attributes
                        world->m_StatisticsVertexDataSize += dmGraphics::GetVertexBufferSize(attribute_rd->m_VertexBuffer);
                    }

                    if (dmGraphics::GetVertexDeclarationStreamCount(attribute_rd->m_InstanceVertexDeclaration) > 0)
                    {
                        ro.m_VertexDeclarations[VX_DECL_INSTANCE_BUFFER] = attribute_rd->m_InstanceVertexDeclaration;
                    }
                }
                shared_attributes_bound = share_vertex_data;

                if (gpu_driven)
                {
                    continue;
                }
                if (use_transform_layout)
                {
                    if (transform_layout.m_WorldOffset >= 0)
                        memcpy(instance_write_ptr + transform_layout.m_WorldOffset, &instance_render_item->m_World, sizeof(dmVMath::Matrix4));
                    if (transform_layout.m_NormalOffset >= 0)
                    {
                        dmVMath::Matrix4 normal_matrix = dmRender::GetNormalMatrix(render_context, instance_render_item->m_World);
                        if (transform_layout.m_NormalDimension == 3)
                        {
                            // SIMD matrix columns have four floats; vertex mat3 columns have three.
                            const float* normal = (const float*)&normal_matrix;
                            for (uint32_t column = 0; column < 3; ++column)
                                memcpy(instance_write_ptr + transform_layout.m_NormalOffset + column * 3 * sizeof(float), normal + column * 4, 3 * sizeof(float));
                        }
                        else
                            memcpy(instance_write_ptr + transform_layout.m_NormalOffset, &normal_matrix, sizeof(dmVMath::Matrix4));
                    }

                    if (animation_offset >= 0)
                    {
                        dmVMath::Vector4 animation_data = IsRenderItemSkinned(instance_component, instance_render_item) ? GetModelAnimationData(world, instance_component, graphics_context) : dmVMath::Vector4(0.0f);
                        memcpy(instance_write_ptr + animation_offset, &animation_data, sizeof(animation_data));
                    }
                    instance_write_ptr += transform_layout.m_Stride;
                }
                else
                {
                    // animation_data is an internal attribute without a semantic. Supply it
                    // explicitly so the generic writer retains skinning alongside custom values.
                    dmGraphics::VertexAttributeInfo* animation_attribute = 0;
                    dmGraphics::VertexAttributeInfo saved_animation_attribute;
                    uint8_t animation_values[sizeof(dmVMath::Vector4)];
                    if (animation_attribute_index != dmRender::INVALID_MATERIAL_ATTRIBUTE_INDEX)
                    {
                        dmGraphics::VertexAttributeInfo& info = (dmGraphics::VertexAttributeInfo&)attribute_infos->m_Infos[animation_attribute_index];
                        animation_attribute = &info;
                        saved_animation_attribute = info;
                        dmVMath::Vector4 animation_data = IsRenderItemSkinned(instance_component, instance_render_item) ? GetModelAnimationData(world, instance_component, graphics_context) : dmVMath::Vector4(0.0f);
                        uint8_t* animation_value_ptr = animation_values;
                        for (uint32_t element = 0; element < 4; ++element)
                        {
                            animation_value_ptr = dmGraphics::WriteVertexAttributeFromFloat(animation_value_ptr, animation_data.getElem(element), info.m_DataType);
                        }

                        info.m_ValuePtr = animation_values;
                        info.m_ValueVectorType = dmGraphics::VertexAttribute::VECTOR_TYPE_VEC4;
                    }

                    instance_write_ptr = WriteMeshAttributes(world, render_context, instance_render_item, dmGraphics::VERTEX_STEP_FUNCTION_INSTANCE, attribute_infos, instance_write_ptr, 1);
                    if (animation_attribute)
                    {
                        *animation_attribute = saved_animation_attribute;
                    }
                }
            }
            else if (gpu_driven)
            {
                continue;
            }
            else if (IsRenderItemSkinned(instance_component, render_item))
            {
                assert(dmGraphics::GetVertexDeclarationStride(world->m_InstanceVertexDeclarationSkinned) == sizeof(ModelSkinnedInstanceData));
                // Compact instance strides do not preserve SIMD alignment between batches.
                ModelSkinnedInstanceData instance_data;
                instance_data.m_InstanceData.m_WorldTransform  = instance_render_item->m_World;
                instance_data.m_InstanceData.m_NormalTransform = dmRender::GetNormalMatrix(render_context, instance_data.m_InstanceData.m_WorldTransform);

                // Match legacy behavior: only apply skinned animation matrices when the cache holds an animated pose.
                // This keeps non-playing skeleton setups aligned with non-skinned rendering without dropping the final frame of a completed one-shot animation.
                instance_data.m_AnimationData = GetModelAnimationData(world, instance_component, graphics_context);
                memcpy(instance_write_ptr, &instance_data, sizeof(instance_data));
                instance_write_ptr += sizeof(ModelSkinnedInstanceData);
            }
            else
            {
                // The material is using a standard vertex declaration and not custom vertex attributes,
                // which means we can use a standard data layout, which should be faster to write.
                assert(dmGraphics::GetVertexDeclarationStride(world->m_InstanceVertexDeclaration) == sizeof(ModelInstanceData));
                ModelInstanceData instance_data;
                instance_data.m_WorldTransform  = instance_render_item->m_World;
                instance_data.m_NormalTransform = dmRender::GetNormalMatrix(render_context, instance_data.m_WorldTransform);
                memcpy(instance_write_ptr, &instance_data, sizeof(instance_data));
                instance_write_ptr              += sizeof(ModelInstanceData);
            }
        }

        HComponentRenderConstants constants = component->m_RenderConstants;
        if (!ApplyPBRMaterial(graphics_context, component, render_item, render_material, &constants, &ro))
        {
            return;
        }

        if (!constants && MorphTargetsNeedUniformWeights(render_item, render_material))
        {
            constants = GetScratchConstantBuffer(world);
        }

        if (constants)
        {
            dmGameSystem::EnableRenderObjectConstants(&ro, constants);
        }

        ApplyMorphWeights(world, &ro, render_material, component, render_item);

        BindModelTextures(world, render_material, &ro, render_item);

        if (gpu_driven)
        {
            dmGraphics::HVertexDeclaration declaration = ro.m_VertexDeclarations[VX_DECL_INSTANCE_BUFFER];
            if (declaration == inst_decl_base)
            {
                // The native stream reserves both matrices even if the shader reads only one.
                if (transform_layout.m_WorldOffset >= 0)
                {
                    transform_layout.m_WorldOffset = offsetof(ModelInstanceData, m_WorldTransform);
                }

                if (transform_layout.m_NormalOffset >= 0)
                {
                    transform_layout.m_NormalOffset = offsetof(ModelInstanceData, m_NormalTransform);
                    transform_layout.m_NormalDimension = 4;
                }
            }

            transform_layout.m_Stride = dmGraphics::GetVertexDeclarationStride(declaration);
            dmRender::AddToRender(render_context, &ro, begin, instance_count, transform_layout);
        }
        else
        {
            dmRender::AddToRender(render_context, &ro);
            world->m_InstanceBufferDataLocalSpace.SetSize(instance_write_ptr - world->m_InstanceBufferDataLocalSpace.Begin());
        }

        // Update statistics for the render item
        if (render_item->m_Buffers->m_LastUsedFrame != world->m_CurrentFrameTick)
        {
            world->m_StatisticsVertexDataSize += GetMeshBufferSize(render_item->m_Buffers);
            render_item->m_Buffers->m_LastUsedFrame = world->m_CurrentFrameTick;
        }
        world->m_StatisticsVertexCount += ro.m_VertexCount;
    }

    static void RenderBatchLocalVSUninstanced(ModelWorld* world, dmRender::HRenderContext render_context,
        dmRender::HMaterial render_context_material, uint32_t material_index,
        ModelComponent* component, dmRender::RenderListEntry *buf, uint32_t* begin, uint32_t* end)
    {
        DM_PROFILE("VSUninstanced");
        bool render_context_material_custom_attributes = false;
        if (render_context_material)
        {
            render_context_material_custom_attributes = HasCustomVertexAttributes(render_context_material);
        }

        for (uint32_t *i=begin;i!=end;i++)
        {
            MeshRenderItem* render_item            = (MeshRenderItem*) buf[*i].m_UserData;
            component                              = render_item->m_Component;
            material_index                         = render_item->m_MaterialIndex;
            dmRender::HMaterial render_material    = GetRenderMaterial(render_context_material, component, component->m_Resource, material_index);
            ModelResourceBuffers* buffers          = render_item->m_Buffers;
            MeshAttributeRenderData* attribute_rd  = 0;
            bool has_skin_data                     = render_item->m_Buffers->m_RigModelVertexFormat == RIG_MODEL_VERTEX_FORMAT_SKINNED;
            dmGraphics::HContext graphics_context = dmRender::GetGraphicsContext(render_context);

            dmRender::HMaterial component_material      = GetComponentMaterial(component, component->m_Resource, material_index);
            dmGraphics::HVertexDeclaration vx_decl_base = GetBaseVertexDeclaration(world, component_material, has_skin_data);

            world->m_RenderObjects.SetSize(world->m_RenderObjects.Size()+1);
            dmRender::RenderObject& ro = world->m_RenderObjects.Back();
            ro.Init();
            ro.m_Material              = component_material;
            ro.m_PrimitiveType         = dmGraphics::PRIMITIVE_TRIANGLES;
            ro.m_VertexStart           = buffers->m_IndexBufferOffset;
            ro.m_VertexCount           = buffers->m_IndexCount;
            ro.m_IndexBuffer           = buffers->m_IndexBuffer;              // May be 0
            ro.m_IndexType             = buffers->m_IndexBufferElementType;
            ro.m_WorldTransform        = render_item->m_World;
            ro.m_VertexDeclarations[0] = vx_decl_base;
            ro.m_VertexBuffers[0]      = buffers->m_VertexBuffer;
            ro.m_VertexBufferOffsets[0] = buffers->m_VertexBufferOffset;

            if (render_context_material_custom_attributes || render_item->m_AttributeRenderDataIndex != ATTRIBUTE_RENDER_DATA_INDEX_UNUSED)
            {
                // The overridden material from the render script might be setup with custom vertex attributes,
                // while the component material might not. In this case, we need to setup the attribute render data
                // specifically for the render material.
                if (render_item->m_AttributeRenderDataIndex == ATTRIBUTE_RENDER_DATA_INDEX_UNUSED)
                {
                    render_item->m_AttributeRenderDataIndex = component->m_MeshAttributeRenderDatas.Size();
                    component->m_MeshAttributeRenderDatas.OffsetCapacity(1);
                    component->m_MeshAttributeRenderDatas.SetSize(component->m_MeshAttributeRenderDatas.Capacity());
                    memset(&component->m_MeshAttributeRenderDatas[render_item->m_AttributeRenderDataIndex], 0, sizeof(MeshAttributeRenderData));
                }

                attribute_rd = &component->m_MeshAttributeRenderDatas[render_item->m_AttributeRenderDataIndex];

                // Reuse or create attribute render data for this render item + material combination
                attribute_rd = GetOrCreateMeshAttributeRenderDataForMaterial(world,
                        component,
                        render_item,
                        render_context,
                        render_material,
                        component->m_Resource->m_Materials[material_index].m_Attributes,
                        component->m_Resource->m_Materials[material_index].m_AttributeCount,
                        attribute_rd);

                if (render_item->m_DynamicVertexAttributesDirty)
                {
                    SetMeshAttributeRenderData(world, component,
                        render_context,
                        render_material,
                        render_item,
                        component->m_Resource->m_Materials[material_index].m_Attributes,
                        component->m_Resource->m_Materials[material_index].m_AttributeCount,
                        attribute_rd);
                }

                if (dmGraphics::GetVertexDeclarationStreamCount(attribute_rd->m_VertexDeclaration) > 0)
                {
                    ro.m_VertexDeclarations[1] = attribute_rd->m_VertexDeclaration;
                    ro.m_VertexBuffers[1]      = attribute_rd->m_VertexBuffer;

                    // update statistics for the custom attribute data
                    world->m_StatisticsVertexDataSize += dmGraphics::GetVertexBufferSize(attribute_rd->m_VertexBuffer);
                }
            }

            FillTextures(&ro, component, material_index);
            HComponentRenderConstants constants = component->m_RenderConstants;

            if (IsRenderItemSkinned(component, render_item))
            {
                // We need individual constants here, otherwise we will overwrite the values in the buffer.
                // If the component doesn't have their own constant buffer, we need to retrieve a temporary constant buffer from the world.
                // Otherwise, we might end up in situations where instanced components can't be batched.
                // For example, if a component has multiple meshes (render items) that uses a mix of instanced and non-instanced materials.
                // If we use the constant buffer from the component, it will be part of the component hash, which will break the batching.
                if (!constants)
                {
                    constants = GetScratchConstantBuffer(world);
                }

                dmVMath::Vector4 animation_data(0.0f, 0.0f, 0.0f, 0.0f);

                if (component->m_Resource->m_RigScene->m_SkeletonRes &&
                    dmRig::HasPoseMatrixCacheAnimatedPose(component->m_RigInstance) &&
                    dmRig::GetPoseMatrixCacheDataOffset(world->m_RigContext, component->m_RigInstance) != dmRig::INVALID_POSE_MATRIX_CACHE_ENTRY)
                {
                    // *3 = 3 vectors per matrix (we store only first 3 columns, 4th is always 0,0,0,1)
                    uint32_t cache_offset = 3 * dmRig::GetPoseMatrixCacheDataOffset(world->m_RigContext, component->m_RigInstance);
                    animation_data.setX((float) cache_offset);
                    animation_data.setY((float) GetBoneCount(component->m_RigInstance));
                    dmGraphics::TextureInfo texture_info = dmGraphics::GetTextureInfo(graphics_context, world->m_SkinnedAnimationData.m_BindPoseCacheTexture);
                    animation_data.setZ((float)texture_info.m_Width);
                    animation_data.setW((float)texture_info.m_Height);
                }

                SetRenderConstant(constants, dmRender::VERTEX_STREAM_ANIMATION_DATA, &animation_data, 1);
            }

            if (!ApplyPBRMaterial(graphics_context, component, render_item, render_material, &constants, &ro))
            {
                continue;
            }

            if (!constants && MorphTargetsNeedUniformWeights(render_item, render_material))
            {
                constants = GetScratchConstantBuffer(world);
            }

            if (constants)
            {
                dmGameSystem::EnableRenderObjectConstants(&ro, constants);
            }

            ApplyMorphWeights(world, &ro, render_material, component, render_item);

            BindModelTextures(world, render_material, &ro, render_item);
            dmRender::AddToRender(render_context, &ro);

            // Update statistics for render item. We only count the render item once per frame
            if (render_item->m_Buffers->m_LastUsedFrame != world->m_CurrentFrameTick)
            {
                world->m_StatisticsVertexDataSize += GetMeshBufferSize(buffers);
                render_item->m_Buffers->m_LastUsedFrame = world->m_CurrentFrameTick;
            }
            world->m_StatisticsVertexCount += ro.m_VertexCount;
        }
    }

    static inline void RenderBatchLocalVS(ModelWorld* world, dmRender::HRenderContext render_context, dmRender::HMaterial render_context_material, dmRender::RenderListEntry *buf, uint32_t* begin, uint32_t* end)
    {
        DM_PROFILE("RenderBatchLocal");

        const MeshRenderItem* render_item        = (MeshRenderItem*) buf[*begin].m_UserData;
        ModelComponent* component                = render_item->m_Component;
        uint32_t material_index                  = render_item->m_MaterialIndex;
        dmRender::HMaterial material             = GetRenderMaterial(render_context_material,component, component->m_Resource, material_index);
        dmGraphics::HVertexDeclaration inst_decl = dmRender::GetVertexDeclaration(material, dmGraphics::VERTEX_STEP_FUNCTION_INSTANCE);

        if (inst_decl)
        {
            RenderBatchLocalVSInstanced(world, render_context, render_context_material, material_index, component, buf, begin, end, inst_decl);
            world->m_RenderBatchLocalVSInstancedCount++;
        }
        else
        {
            RenderBatchLocalVSUninstanced(world, render_context, render_context_material, material_index, component, buf, begin, end);
            world->m_RenderBatchLocalVSUninstancedCount++;
        }
    }

    #if 0
    static void OutputVector4(const dmVMath::Vector4& v)
    {
        printf("%f, %f, %f, %f\n", v.getX(), v.getY(), v.getZ(), v.getW());
    }

    static void OutputMatrix(dmVMath::Matrix4 mat)
    {
        printf("    "); OutputVector4(mat.getRow(0));
        printf("    "); OutputVector4(mat.getRow(1));
        printf("    "); OutputVector4(mat.getRow(2));
        printf("    "); OutputVector4(mat.getRow(3));
    }
    static void OutputTransform(const dmTransform::Transform& transform)
    {
        printf("t: %f, %f, %f  \n", transform.GetTranslation().getX(), transform.GetTranslation().getY(), transform.GetTranslation().getZ());
        printf("r: %f, %f, %f, %f  \n", transform.GetRotation().getX(), transform.GetRotation().getY(), transform.GetRotation().getZ(), transform.GetRotation().getW());
        printf("s: %f, %f, %f  \n", transform.GetScale().getX(), transform.GetScale().getY(), transform.GetScale().getZ());
    }
    #endif

    static inline bool CanUseDefaultVertexDeclaration(dmRender::HMaterial material)
    {
        const dmGraphics::VertexAttributeInfo* attributes = 0;
        uint32_t attribute_count = 0;
        dmRender::GetMaterialProgramAttributes(material, &attributes, &attribute_count);
        for (int i = 0; i < attribute_count; ++i)
        {
            const dmGraphics::VertexAttributeInfo& attr = attributes[i];
            if (attr.m_DataType != dmGraphics::VertexAttribute::TYPE_FLOAT)
            {
                return false;
            }
            if (!IsDefaultStream(attr.m_NameHash, attr.m_SemanticType, dmGraphics::VERTEX_STEP_FUNCTION_VERTEX))
            {
                return false;
            }
        }
        return true;
    }

    static dmGraphics::VertexAttributeInfos* PrepareWorldSpaceBatchBuffers(ModelWorld* world, uint32_t batch_index, dmRender::HMaterial material,
        dmGraphics::HVertexDeclaration* vx_decl_in_out, uint32_t* vertex_stride_out, uint32_t vertex_count, uint8_t** vb_begin)
    {
        *vb_begin = 0;

        dmGraphics::HVertexDeclaration vx_decl = *vx_decl_in_out;

        if (CanUseDefaultVertexDeclaration(material))
        {
            vx_decl = world->m_VertexDeclaration;
        }

        // Prepare vertex buffer
        uint32_t vx_decl_stream_count = dmGraphics::GetVertexDeclarationStreamCount(vx_decl);
        uint32_t vertex_stride = dmGraphics::GetVertexDeclarationStride(vx_decl);
        uint32_t required_vertex_memory_count = vertex_count * vertex_stride;
        dmArray<uint8_t>& vertex_buffer = world->m_VertexBufferData[batch_index];

        // We need to pad the buffer if the vertex stride doesn't start at an even byte offset from the start
        const uint32_t vb_buffer_offset = vertex_buffer.Size();
        uint32_t vb_buffer_padding = 0;

        if (vb_buffer_offset % vertex_stride != 0)
        {
            required_vertex_memory_count += vertex_stride;
            vb_buffer_padding = vertex_stride - vb_buffer_offset % vertex_stride;
        }

        if (vertex_buffer.Remaining() < required_vertex_memory_count)
        {
            vertex_buffer.OffsetCapacity(required_vertex_memory_count - vertex_buffer.Remaining());
        }

        *vb_begin = vertex_buffer.End() + vb_buffer_padding;

        dmGraphics::VertexAttributeInfos* scratch_attribute_infos = GetScratchVertexAttributeInfos(vx_decl_stream_count);
        FillMaterialAttributeInfos(material, vx_decl, scratch_attribute_infos);

        // We need to force the step function to vertex here since we don't support instancing.
        for (int i = 0; i < scratch_attribute_infos->m_NumInfos; ++i)
        {
            dmGraphics::VertexAttributeInfo* info = (dmGraphics::VertexAttributeInfo*) &scratch_attribute_infos->m_Infos[i];
            info->m_StepFunction = dmGraphics::VERTEX_STEP_FUNCTION_VERTEX;
        }
        scratch_attribute_infos->m_SemanticFlags[dmGraphics::VERTEX_STEP_FUNCTION_VERTEX] |= scratch_attribute_infos->m_SemanticFlags[dmGraphics::VERTEX_STEP_FUNCTION_INSTANCE];
        scratch_attribute_infos->m_SemanticFlags[dmGraphics::VERTEX_STEP_FUNCTION_INSTANCE] = 0;

        *vx_decl_in_out    = vx_decl;
        *vertex_stride_out = vertex_stride;

        return scratch_attribute_infos;
    }

    static uint8_t* WriteWorldSpaceVertexData(ModelWorld* world, dmRender::HRenderContext render_context, const ModelComponent* c, const MeshRenderItem* render_item, dmGraphics::VertexAttributeInfos* material_infos, uint32_t stride, dmRender::HMaterial material, uint32_t material_index, const dmVMath::Matrix4& world_matrix, const dmVMath::Matrix4& normal_matrix, bool has_custom_attributes, uint8_t* write_ptr)
    {
        dmResource::Result result = LoadModelMeshData(dmGameObject::GetFactory(c->m_Instance), render_item->m_Buffers, render_item->m_Mesh);
        if (result != dmResource::RESULT_OK)
        {
            dmLogError("Unable to load model CPU geometry (%s)", dmResource::ResultToString(result));
            return write_ptr;
        }
        // Either generate the vertices by using the attributes or the 'old' way.
        // This should mean that we won't take a performance hit if we don't use attributes.
        if (has_custom_attributes)
        {
            dmGraphics::VertexAttributeInfos* attribute_infos = GetScratchVertexAttributeInfos(material_infos->m_NumInfos);
            FillAttributeInfos(&world->m_DynamicVertexAttributePool,
                render_item->m_DynamicVertexAttributeIndex,
                c->m_Resource->m_Model->m_Materials[material_index].m_Attributes.m_Data,
                c->m_Resource->m_Model->m_Materials[material_index].m_Attributes.m_Count,
                material_infos,
                attribute_infos,
                GetRenderMaterialCoordinateSpace(material));

            return dmRig::GenerateVertexDataFromAttributes(world->m_RigContext, c->m_RigInstance, render_item->m_Mesh, world_matrix, normal_matrix, attribute_infos, stride, write_ptr);
        }
        else
        {
            return (uint8_t*) dmRig::GenerateVertexData(world->m_RigContext, c->m_RigInstance, render_item->m_Mesh, world_matrix, (dmRig::RigModelVertex*) write_ptr);
        }
    }

    static void RenderBatchWorldVSRange(ModelWorld* world, dmRender::HRenderContext render_context, dmRender::HMaterial render_context_material, dmRender::RenderListEntry* buf, uint32_t* begin, uint32_t* end, uint32_t batch_index, uint32_t vertex_count, uint32_t index_count)
    {
        DM_PROFILE("RenderBatchWorld");

        MeshRenderItem* render_item            = (MeshRenderItem*) buf[*begin].m_UserData;
        ModelComponent* component              = render_item->m_Component;
        uint32_t material_index                = render_item->m_MaterialIndex;
        dmRender::HMaterial material           = GetRenderMaterial(render_context_material, component, component->m_Resource, material_index);
        // vx_decl is the _shared_ vertex declaration here since we can't use instancing for WorldVs batches
        dmGraphics::HVertexDeclaration vx_decl = dmRender::GetVertexDeclaration(material);

        world->m_MaxBatchIndex = dmMath::Max(batch_index, world->m_MaxBatchIndex);

        // Early exit if there is nothing to render
        if (vertex_count == 0 || index_count == 0)
        {
            return;
        }

        // Since we currently don't support index buffer, we need to produce the indexed vertices
        uint32_t required_vertex_count = dmMath::Max(vertex_count, index_count);

        // Prepare vertex buffer
        uint32_t vertex_stride;
        uint8_t* vb_begin;

        dmGraphics::VertexAttributeInfos* material_infos_vertex = PrepareWorldSpaceBatchBuffers(world, batch_index, material,
            &vx_decl, &vertex_stride, required_vertex_count, &vb_begin);

        uint8_t* vb_end = vb_begin;

        dmRender::HBufferedRenderBuffer& gfx_vertex_buffer = world->m_VertexBuffers[batch_index];
        if (dmRender::GetBufferIndex(render_context, gfx_vertex_buffer) < world->m_VertexBufferDispatchCounts[batch_index])
        {
            dmRender::AddRenderBuffer(render_context, gfx_vertex_buffer);
        }

        for (uint32_t* i=begin; i != end; i++)
        {
            const MeshRenderItem* render_item = (MeshRenderItem*) buf[*i].m_UserData;
            const ModelComponent* c = render_item->m_Component;
            if (c->m_RigInstance)
            {
                const dmVMath::Matrix4& world_matrix = render_item->m_World;
                dmVMath::Matrix4 normal_matrix    = dmRender::GetNormalMatrix(render_context, world_matrix);
                bool has_custom_vertex_attributes = vx_decl != world->m_VertexDeclaration;
                vb_end = WriteWorldSpaceVertexData(world, render_context, c, render_item, material_infos_vertex, vertex_stride, material, render_item->m_MaterialIndex, world_matrix, normal_matrix, has_custom_vertex_attributes, vb_end);
            }
        }

        dmArray<uint8_t>& vertex_buffer = world->m_VertexBufferData[batch_index];

        uint32_t vx_start = (vb_begin - vertex_buffer.Begin()) / vertex_stride;
        uint32_t vx_count = (vb_end - vb_begin) / vertex_stride;
        vertex_buffer.SetSize(vb_end - vertex_buffer.Begin());

        world->m_RenderObjects.SetSize(world->m_RenderObjects.Size()+1);
        dmRender::RenderObject& ro = world->m_RenderObjects[world->m_RenderObjects.Size()-1];

        ro.Init();
        ro.m_Material              = GetComponentMaterial(component, component->m_Resource, material_index);
        ro.m_VertexDeclarations[0] = vx_decl;
        ro.m_VertexBuffers[0]      = (dmGraphics::HVertexBuffer) dmRender::GetBuffer(render_context, gfx_vertex_buffer);
        ro.m_PrimitiveType         = dmGraphics::PRIMITIVE_TRIANGLES;
        ro.m_VertexStart           = vx_start;
        ro.m_VertexCount           = vx_count;
        ro.m_WorldTransform        = Matrix4::identity(); // Pass identity world transform if outputing world positions directly.

        FillTextures(&ro, component, material_index);

        HComponentRenderConstants constants = component->m_RenderConstants;
        if (!ApplyPBRMaterial(dmRender::GetGraphicsContext(render_context), component, render_item, material, &constants, &ro))
        {
            return;
        }
        if (constants)
        {
            dmGameSystem::EnableRenderObjectConstants(&ro, constants);
        }

        dmRender::AddToRender(render_context, &ro);

        // Update statistics
        world->m_StatisticsVertexCount    += ro.m_VertexCount;
        world->m_StatisticsVertexDataSize += ro.m_VertexCount * vertex_stride;

        // Update test data
        world->m_RenderBatchWorldVSCount++;
    }

    static void RenderBatchWorldVS(ModelWorld* world, dmRender::HRenderContext render_context, dmRender::HMaterial render_context_material, dmRender::RenderListEntry* buf, uint32_t* begin, uint32_t* end)
    {
        // Split the visible batch here, where the effective material and expanded
        // geometry size are known. Persistent items need no buffer partition data.
        while (begin != end)
        {
            uint32_t* batch_end = begin;
            uint32_t  vertex_count = 0;
            uint32_t  index_count = 0;
            while (batch_end != end)
            {
                const MeshRenderItem* render_item = (MeshRenderItem*)buf[*batch_end].m_UserData;
                uint32_t              next_vertices = vertex_count + render_item->m_Buffers->m_VertexCount;
                uint32_t              next_indices = index_count + render_item->m_Buffers->m_IndexCount;
                uint32_t              required_vertices = dmMath::Max(next_vertices, next_indices);
                if ((uint64_t)world->m_VertexBufferVertexCount + required_vertices > world->m_MaxElementsVertices &&
                    (world->m_VertexBufferVertexCount || batch_end != begin))
                {
                    if (batch_end != begin)
                        break;
                    world->m_VertexBufferIndex = dmMath::Min(world->m_VertexBufferIndex + 1, VERTEX_BUFFER_MAX_BATCHES - 1);
                    world->m_VertexBufferVertexCount = 0;
                }
                vertex_count = next_vertices;
                index_count = next_indices;
                ++batch_end;
            }
            RenderBatchWorldVSRange(world, render_context, render_context_material, buf, begin, batch_end, world->m_VertexBufferIndex, vertex_count, index_count);
            world->m_VertexBufferVertexCount += dmMath::Max(vertex_count, index_count);
            begin = batch_end;
        }
    }

    static inline dmRenderDDF::MaterialDesc::VertexSpace GetRenderMaterialVertexSpace(dmRender::HMaterial material)
    {
        dmRenderDDF::MaterialDesc::VertexSpace material_vertex_space = dmRender::GetMaterialVertexSpace(material);
        dmGraphics::HVertexDeclaration instance_vx_decl = GetVertexDeclaration(material, dmGraphics::VERTEX_STEP_FUNCTION_INSTANCE);

        // If the material has "instanced" vertex attributes, we have to use whatever vertex space is set on the model.
        if (instance_vx_decl)
        {
            return material_vertex_space;
        }

        // If a "local" material space material has a world position attribute, we use world space when
        // producing the attributes instead of trying to shoehorn this into the current local space vertex generation code.
        // This is a bit of a shortcut because this case it not very likely to be used.
        dmGraphics::VertexAttributeInfoMetadata material_vertex_attribute_meta;
        dmRender::GetMaterialProgramAttributeMetadata(material, &material_vertex_attribute_meta);
        if (material_vertex_space == dmRenderDDF::MaterialDesc::VERTEX_SPACE_LOCAL && material_vertex_attribute_meta.m_HasAttributeWorldPosition)
        {
            return dmRenderDDF::MaterialDesc::VERTEX_SPACE_WORLD;
        }
        return material_vertex_space;
    }

    static void RenderBatch(ModelWorld* world, dmRender::HRenderContext render_context, dmRender::RenderListEntry *buf, uint32_t* begin, uint32_t* end)
    {
        DM_PROFILE("ModelRenderBatch");

        const MeshRenderItem* render_item = (MeshRenderItem*) buf[*begin].m_UserData;
        const ModelComponent* component = render_item->m_Component;

        dmRender::HMaterial render_context_material = dmRender::GetContextMaterial(render_context);
        dmRender::HMaterial material = GetRenderMaterial(render_context_material, component, component->m_Resource, render_item->m_MaterialIndex);

        switch(GetRenderMaterialVertexSpace(material))
        {
            case dmRenderDDF::MaterialDesc::VERTEX_SPACE_WORLD:
                RenderBatchWorldVS(world, render_context, render_context_material, buf, begin, end);
            break;

            case dmRenderDDF::MaterialDesc::VERTEX_SPACE_LOCAL:
                RenderBatchLocalVS(world, render_context, render_context_material,buf, begin, end);
            break;

            default:
                assert(false);
            break;
        }
    }

    static void WritePoseMatricesToTexture(dmGraphics::HContext graphics_context, ModelWorld* world)
    {
        ModelSkinnedAnimationData& anim_data = world->m_SkinnedAnimationData;
        const dmVMath::Matrix4* pose_matrix_read_ptr;
        uint32_t pose_matrix_count;

        dmRig::GetPoseMatrixCacheData(world->m_RigContext, &pose_matrix_read_ptr, &pose_matrix_count);
        if (pose_matrix_count == 0)
            return;

        // Store only the first 3 columns of each 4x4 matrix (4th column is always 0,0,0,1)
        // Each matrix now takes 3 pixels instead of 4, saving 25% memory
        uint32_t num_bone_pixels = pose_matrix_count * 3;
        uint32_t max_width  = dmMath::Min(num_bone_pixels, (uint32_t) anim_data.m_BindPoseCacheTextureMaxWidth);
        uint32_t max_height = dmMath::Min(num_bone_pixels / anim_data.m_BindPoseCacheTextureMaxWidth + 1, (uint32_t) anim_data.m_BindPoseCacheTextureMaxHeight);

        if (num_bone_pixels > (max_width * max_height))
        {
            dmLogOnceError("Bone matrix texture cache is too small to fit %d pixels of bone data. Increase model.max_bone_matrix_texture_width and/or max_bone_matrix_texture_height.", num_bone_pixels);
            // prevent overflow and crash
            pose_matrix_count = (max_width * max_height) / 3;
        }

        anim_data.m_BindPoseCacheBuffer.EnsureSize(max_width * max_height);
        dmVMath::Vector4* animation_data_write_ptr = anim_data.m_BindPoseCacheBuffer.Begin();

        // Store the first 3 columns and the translation from the 4th column
        for (uint32_t i = 0; i < pose_matrix_count; ++i)
        {
            const dmVMath::Matrix4& matrix = pose_matrix_read_ptr[i];

            // Store the first 3 columns as Vector4 (RGBA format)
            // Each matrix takes 3 pixels: [col0, col1, col2]
            // The translation is in column 3, and we reconstruct the 4th column as (0,0,0,1)
            animation_data_write_ptr[i * 3 + 0] = dmVMath::Vector4(matrix.getCol(0).getXYZ(), matrix.getCol(3).getX());
            animation_data_write_ptr[i * 3 + 1] = dmVMath::Vector4(matrix.getCol(1).getXYZ(), matrix.getCol(3).getY());
            animation_data_write_ptr[i * 3 + 2] = dmVMath::Vector4(matrix.getCol(2).getXYZ(), matrix.getCol(3).getZ());
        }

        dmGraphics::TextureParams tp;
        tp.m_Width     = max_width;
        tp.m_Height    = max_height;
        tp.m_Depth     = 1;
        tp.m_Format    = BIND_POSE_CACHE_TEXTURE_FORMAT;
        tp.m_Data      = animation_data_write_ptr;
        tp.m_MinFilter = dmGraphics::TEXTURE_FILTER_NEAREST;
        tp.m_MagFilter = dmGraphics::TEXTURE_FILTER_NEAREST;
        dmGraphics::SetTexture(graphics_context, anim_data.m_BindPoseCacheTexture, tp);
    }

    static void UpdateMeshTransforms(ModelWorld* world, ModelComponent* component, const dmVMath::Matrix4& component_world)
    {
        if (!component->m_RenderItemsDirty && !component->m_Resource->m_RigScene->m_SkeletonRes)
        {
            // An enabled identity mesh already owns the cached component-world transform.
            for (uint32_t i = 0; i < component->m_RenderItems.Size(); ++i)
            {
                const MeshRenderItem& item = component->m_RenderItems[i];
                if (item.m_Enabled && item.m_LocalTransformIsIdentity &&
                    memcmp(&item.m_World, &component_world, sizeof(component_world)) == 0)
                    return;
            }
        }
        dmArray<dmRig::BonePose>* pose = component->m_RigInstance ? dmRig::GetPose(component->m_RigInstance) : 0;

        for (uint32_t i = 0; i < component->m_RenderItems.Size(); ++i)
        {
            MeshRenderItem& item = component->m_RenderItems[i];
            if (!item.m_Enabled)
                continue;
            Matrix4          mesh_world;
            dmRigDDF::Model* model = item.m_Model;
            // Hierarchy handling: See ModelUtil.java:loadModel() for how model->m_Local is set.
            // For skinned models: bone hierarchy is applied in the vertex shader, not via bone_pose here.
            // For rigid meshes parented to a bone: apply bone_pose.m_World * node.local.
            // For non-skinned models without bone parent: m_Local contains node.world (flattened hierarchy).
            if (item.m_BoneIndex != dmRig::INVALID_BONE_INDEX)
            {
                dmRig::BonePose bone_pose = (*pose)[item.m_BoneIndex];
                mesh_world = component_world * (dmTransform::ToMatrix4(bone_pose.m_World) * dmTransform::ToMatrix4(model->m_Local));
            }
            else if (item.m_LocalTransformIsIdentity)
            {
                mesh_world = component_world;
            }
            else
            {
                mesh_world = component_world * dmTransform::ToMatrix4(model->m_Local);
            }
            if (memcmp(&item.m_World, &mesh_world, sizeof(mesh_world)) != 0)
            {
                item.m_World = mesh_world;
                dmRender::SetWorldTransform(world->m_RenderContext, item.m_RenderItem, mesh_world);
            }
        }
        component->m_RenderItemsDirty = 0;
    }

    // TODO: What are the dependencies here?
    // Why can we not call this in the CompModelUpdate() function?

    static void UpdateTransforms(ModelWorld* world)
    {
        DM_PROFILE(__FUNCTION__);

        const dmArray<ModelComponent*>& components = world->m_Components.GetRawObjects();
        uint32_t n = components.Size();
        uint32_t num_render_items = 0;
        for (uint32_t i = 0; i < n; ++i)
        {
            ModelComponent* c = components[i];

            // NOTE: texture_set = c->m_Resource might be NULL so it's essential to "continue" here
            if (!c->m_Enabled || !c->m_AddedToUpdate)
                continue;

            const Matrix4& go_world = dmGameObject::GetWorldMatrix(c->m_Instance);
            if (c->m_TransformIsIdentity)
            {
                UpdateMeshTransforms(world, c, go_world);
            }
            else
            {
                const Matrix4 world_matrix = go_world * dmTransform::ToMatrix4(c->m_Transform);
                UpdateMeshTransforms(world, c, world_matrix);
            }

            num_render_items += c->m_RenderItems.Size();
        }

        if (world->m_RenderObjects.Capacity() < num_render_items)
            world->m_RenderObjects.SetCapacity(num_render_items);
    }

    dmGameObject::CreateResult CompModelAddToUpdate(const dmGameObject::ComponentAddToUpdateParams& params)
    {
        ModelWorld* world = (ModelWorld*)params.m_World;
        uint32_t index = (uint32_t)*params.m_UserData;
        ModelComponent* component = world->m_Components.Get(index);
        component->m_AddedToUpdate = true;
        return dmGameObject::CREATE_RESULT_OK;
    }

    void CompModelSetBlendWeights(ModelComponent* component, const float* weights, uint32_t count)
    {
        component->m_BlendWeightsOverride.EnsureSize(count);
        memcpy(component->m_BlendWeightsOverride.Begin(), weights, count * sizeof(float));
        component->m_BlendWeightsOverrideActive = 1;
        component->m_ReHash = 1;
    }

    void CompModelResetBlendWeights(ModelComponent* component)
    {
        if (!component)
            return;
        component->m_BlendWeightsOverrideActive = 0;
        component->m_BlendWeightsOverride.SetSize(0);
        component->m_ReHash = 1;
    }

    // If true, out_weights and out_count are written
    bool CompModelGetBlendWeights(ModelComponent* component, const float** out_weights, uint32_t* out_count)
    {
        // 1. Check overrides first
        if (component->m_BlendWeightsOverrideActive)
        {
            *out_weights = component->m_BlendWeightsOverride.Begin();
            *out_count = component->m_BlendWeightsOverride.Size();
            return true;
        }

        // 2. Check rig
        if (!component->m_RigInstance)
        {
            return false;
        }

        uint32_t n = component->m_RenderItems.Size();
        for (uint32_t i = 0; i < n; ++i)
        {
            MeshRenderItem& render_item = component->m_RenderItems[i];

            // Not all render items might have morph targets
            if (render_item.m_Mesh->m_MorphTargetCount == 0)
            {
                continue;
            }

            uint32_t wc = 0;
            const float* w = dmRig::GetMorphWeights(component->m_RigInstance, render_item.m_MorphModelId, &wc);
            if (w && wc > 0)
            {
                *out_weights = w;
                *out_count = wc;
                return true;
            }
        }
        return false;
    }

    dmGameObject::UpdateResult CompModelUpdate(const dmGameObject::ComponentsUpdateParams& params, dmGameObject::ComponentsUpdateResult& update_result)
    {
        ModelWorld* world = (ModelWorld*)params.m_World;
        ModelContext* context = (ModelContext*)params.m_Context;
        dmGraphics::HContext graphics_context = dmRender::GetGraphicsContext(context->m_RenderContext);
        dmRig::ResetPoseMatrixCache(world->m_RigContext);

        const dmArray<ModelComponent*>& components = world->m_Components.GetRawObjects();
        const uint32_t count = components.Size();

        // Updating a profiler property takes a lock, so publish the count once per world.
        uint32_t num_enabled = 0;
        for (uint32_t i = 0; i < count; ++i)
        {
            ModelComponent& component = *components[i];
            bool            do_render = component.m_Enabled && component.m_AddedToUpdate;
            if (component.m_DoRender != do_render)
            {
                component.m_DoRender = do_render;
                for (uint32_t j = 0; j < component.m_RenderItems.Size(); ++j)
                    dmRender::Enable(world->m_RenderContext, component.m_RenderItems[j].m_RenderItem, do_render && component.m_RenderItems[j].m_Enabled);
            }
            if (!do_render)
                continue;

            if (component.m_ReHash || (component.m_RenderConstants && dmGameSystem::AreRenderConstantsUpdated(component.m_RenderConstants)))
            {
                ReHash(world, &component);
            }

            if (component.m_RequiresBindPoseCaching)
            {
                if (dmRig::AcquirePoseMatrixCacheEntry(world->m_RigContext, component.m_RigInstance) == dmRig::INVALID_POSE_MATRIX_CACHE_ENTRY)
                {
                    dmLogWarning("Model requires bind pose cache, but was not able to acquire a cache index. Consider increasing the cache size (model.max_bone_matrix_texture_width and model.max_bone_matrix_texture_height).");
                }
            }

            // Purge old mesh attribute data
            const uint8_t current_tick = world->m_CurrentFrameTick;
            const uint32_t num_render_datas = component.m_MeshAttributeRenderDatas.Size();
            for (uint32_t j = 0; j < num_render_datas; ++j)
            {
                MeshAttributeRenderData& rd = component.m_MeshAttributeRenderDatas[j];
                if (!rd.m_Initialized)
                {
                    continue;
                }
                if (GetFrameTickAge(current_tick, rd.m_LastUsedFrame) > ATTRIBUTE_RENDER_DATA_MAX_FRAME_TICKS)
                {
                    ReleaseMeshAttributeRenderData(&rd);
                }
            }

            ++num_enabled;
        }
        DM_PROPERTY_ADD_U32(rmtp_Model, num_enabled);

        dmRig::Result rig_res = dmRig::Update(world->m_RigContext, params.m_UpdateContext->m_DT);

        WritePoseMatricesToTexture(graphics_context, world);

        assert(world->m_MaxBatchIndex < VERTEX_BUFFER_MAX_BATCHES);
        for (int i = 0; i <= world->m_MaxBatchIndex; ++i)
        {
            dmRender::TrimBuffer(context->m_RenderContext, world->m_VertexBuffers[i]);
            dmRender::RewindBuffer(context->m_RenderContext, world->m_VertexBuffers[i]);
            world->m_VertexBufferDispatchCounts[i] = 0;
        }

        dmRender::TrimBuffer(context->m_RenderContext, world->m_InstanceBufferLocalSpace);
        dmRender::RewindBuffer(context->m_RenderContext, world->m_InstanceBufferLocalSpace);
        world->m_InstanceBufferDispatchCount = 0;

        world->m_ScratchConstantBuffersCount = 0;
        world->m_MaxBatchIndex = 0;
        world->m_CurrentFrameTick++;
        // Skip over frame 0xFF so we can use it as a special flag for recently enabled render items
        world->m_CurrentFrameTick = world->m_CurrentFrameTick == 0xFF ? 0 : world->m_CurrentFrameTick;

        update_result.m_TransformsUpdated = rig_res == dmRig::RESULT_UPDATED_POSE;
        return dmGameObject::UPDATE_RESULT_OK;
    }

    dmGameObject::UpdateResult CompModelLateUpdate(const dmGameObject::ComponentsUpdateParams& params, dmGameObject::ComponentsUpdateResult& update_result)
    {
        ModelWorld* world = (ModelWorld*)params.m_World;
        UpdateTransforms(world);
        return dmGameObject::UPDATE_RESULT_OK;
    }

    static void RenderListDispatch(dmRender::RenderListDispatchParams const &params)
    {
        ModelWorld *world = (ModelWorld *) params.m_UserData;

        switch (params.m_Operation)
        {
            case dmRender::RENDER_LIST_OPERATION_BEGIN:
            {
                world->m_StatisticsVertexCount    = 0;
                world->m_StatisticsVertexDataSize = 0;

                world->m_InstanceBufferDataLocalSpace.SetSize(0);
                world->m_RenderObjects.SetSize(0);
                world->m_VertexBufferIndex = 0;
                world->m_VertexBufferVertexCount = 0;

                for (uint32_t batch_index = 0; batch_index < VERTEX_BUFFER_MAX_BATCHES; ++batch_index)
                {
                    world->m_VertexBufferData[batch_index].SetSize(0);
                }
                break;
            }
            case dmRender::RENDER_LIST_OPERATION_BATCH:
            {
                RenderBatch(world, params.m_Context, params.m_Buf, params.m_Begin, params.m_End);
                break;
            }
            case dmRender::RENDER_LIST_OPERATION_END:
            {
                // A draw can leave either the instance buffer or world-space buffers unused.
                if (!world->m_InstanceBufferDataLocalSpace.Empty())
                {
                    dmRender::SetBufferData(params.m_Context, world->m_InstanceBufferLocalSpace, world->m_InstanceBufferDataLocalSpace.Size(), world->m_InstanceBufferDataLocalSpace.Begin(), dmGraphics::BUFFER_USAGE_DYNAMIC_DRAW);

                    // Update statistics for the instance buffer
                    world->m_StatisticsVertexDataSize += world->m_InstanceBufferDataLocalSpace.Size();
                    world->m_InstanceBufferDispatchCount++;
                }

                for (uint32_t batch_index = 0; batch_index < VERTEX_BUFFER_MAX_BATCHES; ++batch_index)
                {
                    dmArray<uint8_t>& vertex_buffer_data = world->m_VertexBufferData[batch_index];
                    if (vertex_buffer_data.Empty())
                    {
                        continue;
                    }

                    uint32_t vb_size = vertex_buffer_data.Size();
                    dmRender::HBufferedRenderBuffer& gfx_vertex_buffer = world->m_VertexBuffers[batch_index];
                    dmRender::SetBufferData(params.m_Context, gfx_vertex_buffer, vb_size, vertex_buffer_data.Begin(), dmGraphics::BUFFER_USAGE_DYNAMIC_DRAW);
                    world->m_VertexBufferDispatchCounts[batch_index]++;
                }

                DM_PROPERTY_ADD_U32(rmtp_ModelVertexCount, world->m_StatisticsVertexCount);
                DM_PROPERTY_ADD_U32(rmtp_ModelVertexSize, world->m_StatisticsVertexDataSize);
                break;
            }
            default:
                assert(false);
                break;
        }
    }

    dmGameObject::UpdateResult CompModelRender(const dmGameObject::ComponentsRenderParams& params)
    {
        ModelContext* context = (ModelContext*)params.m_Context;
        dmRender::HRenderContext render_context = context->m_RenderContext;
        ModelWorld* world = (ModelWorld*)params.m_World;

        if (world->m_RenderDispatch != 0)
            dmRender::SubmitRenderListDispatch(render_context, world->m_RenderDispatch);

        // Update test data
        world->m_RenderBatchLocalVSInstancedCount   = 0;
        world->m_RenderBatchLocalVSUninstancedCount = 0;
        world->m_RenderBatchWorldVSCount            = 0;

        return dmGameObject::UPDATE_RESULT_OK;
    }

    static bool CompModelGetConstantCallback(void* user_data, dmhash_t name_hash, dmRender::Constant** out_constant)
    {
        ModelComponent* component = (ModelComponent*)user_data;
        if (!component->m_RenderConstants)
            return false;
        return GetRenderConstant(component->m_RenderConstants, name_hash, out_constant);
    }

    static void CompModelSetConstantCallback(void* user_data, dmhash_t name_hash, int32_t value_index, uint32_t* element_index, const dmGameObject::PropertyVar& var)
    {
        ModelComponent* component = (ModelComponent*)user_data;
        if (!component->m_RenderConstants)
            component->m_RenderConstants = dmGameSystem::CreateRenderConstants();
        SetRenderConstant(component->m_RenderConstants, GetComponentMaterial(component, component->m_Resource, 0), name_hash, value_index, element_index, var);
        component->m_ReHash = 1;
    }

    static void SetAnimationCallback(dmArray<ModelAnimationCallbacks>& callbacks, dmRig::HAnimationLayer layer, FModelAnimationCallback callback, void* callback_ctx, FModelAnimationCallbackDestroy destroy_callback)
    {
        for (uint32_t i = 0; i < callbacks.Size(); ++i)
        {
            ModelAnimationCallbacks& previous = callbacks[i];
            if (previous.m_Layer == layer)
            {
                if (previous.m_DestroyCallback)
                {
                    previous.m_DestroyCallback(previous.m_Context);
                }

                callbacks.EraseSwap(i);
                break;
            }
        }
        if (callback || destroy_callback)
        {
            ModelAnimationCallbacks entry;
            entry.m_Layer = layer;
            entry.m_Callback = callback;
            entry.m_DestroyCallback = destroy_callback;
            entry.m_Context = callback_ctx;

            if (callbacks.Full())
            {
                callbacks.OffsetCapacity(dmMath::Max(1u, callbacks.Capacity()));
            }

            callbacks.Push(entry);
        }
    }

    ModelAnimationChannel* CompModelFindChannel(HModelWorld world, dmhash_t name)
    {
        ModelAnimationChannel** channel = world->m_Channels.Get(name);
        return channel ? *channel : 0;
    }

    dmRig::HRigInstance CompModelGetChannelRig(ModelAnimationChannel* channel)
    {
        return channel->m_RigInstance;
    }

    bool CompModelGetChannel(HModelComponent component, dmhash_t* name)
    {
        if (!component->m_Channel)
        {
            return false;
        }

        *name = component->m_Channel->m_Name;
        return true;
    }

    static bool IsCompatible(ModelAnimationChannel* channel, RigSceneResource* scene)
    {
        if (channel->m_Skeleton == scene->m_SkeletonRes)
        {
            return true;
        }

        if (!scene->m_SkeletonRes || channel->m_BindPose.Size() != scene->m_BindPose.Size())
        {
            return false;
        }

        const dmRigDDF::Skeleton* a = channel->m_Skeleton->m_Skeleton;
        const dmRigDDF::Skeleton* b = scene->m_SkeletonRes->m_Skeleton;
        for (uint32_t i = 0; i < channel->m_BindPose.Size(); ++i)
        {
            if (a->m_Bones[i].m_Id != b->m_Bones[i].m_Id || a->m_Bones[i].m_Parent != b->m_Bones[i].m_Parent ||
                memcmp(&channel->m_BindPose[i].m_ModelToLocal, &scene->m_BindPose[i].m_ModelToLocal, sizeof(Matrix4)) != 0)
            {
                return false;
            }
        }

        return true;
    }

    bool CompModelSetChannel(HModelWorld world, HModelComponent component, ModelAnimationChannel* channel)
    {
        ModelAnimationChannel* previous = component->m_Channel;
        if (channel == previous)
        {
            return true;
        }

        if (channel)
        {
            if (!IsCompatible(channel, component->m_Resource->m_RigScene))
            {
                return false;
            }

            if (!previous)
            {
                // Cancel delayed tracks too, before the base properties become inaccessible.
                dmhash_t id;
                dmGameObject::GetComponentId(component->m_Instance, component->m_ComponentIndex, &id);
                dmGameObject::HCollection collection = dmGameObject::GetCollection(component->m_Instance);
                dmGameObject::CancelAnimations(collection, component->m_Instance, id, PROP_CURSOR);
                dmGameObject::CancelAnimations(collection, component->m_Instance, id, PROP_PLAYBACK_RATE);
                SetAnimationCallback(component->m_AnimationCallbacks, 0, 0, 0, 0);
            }

            ++channel->m_Followers;
        }

        dmRig::SetPoseSource(component->m_RigInstance, channel ? channel->m_RigInstance : 0);
        component->m_Channel = channel;
        ReleaseChannel(world, previous);

        return true;
    }

    static dmRig::Result PlayAnimation(dmRig::HRigInstance instance, dmArray<ModelAnimationCallbacks>& callbacks, const ModelAnimationParams& params, dmRig::AnimationLayerError* error)
    {
        dmRig::Result result = dmRig::PlayAnimation(instance, params.m_Layer, params.m_AnimationId, params.m_Playback, params.m_BlendDuration, params.m_Offset, params.m_PlaybackRate, error);
        if (result == dmRig::RESULT_OK)
        {
            SetAnimationCallback(callbacks, params.m_Layer, params.m_Callback, params.m_CallbackContext, params.m_DestroyCallback);
        }

        return result;
    }

    dmRig::Result CompModelPlayChannelAnimation(HModelWorld world, dmhash_t name, HModelComponent source, const ModelAnimationParams& params, dmRig::AnimationLayerError* error)
    {
        ModelAnimationChannel* channel = CompModelFindChannel(world, name);
        if (channel)
        {
            if (source)
            {
                return dmRig::RESULT_ERROR;
            }

            return PlayAnimation(channel->m_RigInstance, channel->m_AnimationCallbacks, params, error);
        }

        if (!source || params.m_Layer)
        {
            return dmRig::RESULT_ERROR;
        }

        RigSceneResource* scene = source->m_Resource->m_RigScene;
        if (!scene->m_SkeletonRes || !scene->m_AnimationSetRes || scene->m_BindPose.Empty())
        {
            return dmRig::RESULT_NO_SKELETON;
        }

        channel = new ModelAnimationChannel();
        channel->m_Name = name;
        channel->m_Skeleton = scene->m_SkeletonRes;
        channel->m_AnimationSet = scene->m_AnimationSetRes;
        dmRig::CopyBindPose(*channel->m_Skeleton->m_Skeleton, channel->m_BindPose);
        channel->m_RigInstance = dmRig::NewPoseSource(world->m_RigContext, source->m_RigInstance, &channel->m_BindPose);
        if (!channel->m_RigInstance)
        {
            delete channel;
            return dmRig::RESULT_NO_SKELETON;
        }

        dmResource::IncRef(world->m_Factory, channel->m_Skeleton);
        dmResource::IncRef(world->m_Factory, channel->m_AnimationSet);
        dmRig::SetEventCallback(channel->m_RigInstance, CompModelEventCallback, &channel->m_AnimationCallbacks, 0);

        dmRig::Result result = PlayAnimation(channel->m_RigInstance, channel->m_AnimationCallbacks, params, error);
        if (result != dmRig::RESULT_OK)
        {
            DestroyChannel(world, channel);
            return result;
        }

        // Publish only after a successful play. Failure leaves the previous membership intact.
        if (world->m_Channels.Full())
        {
            uint32_t capacity = dmMath::Max(8u, world->m_Channels.Capacity() * 2);
            world->m_Channels.SetCapacity(capacity * 2, capacity);
        }

        world->m_Channels.Put(name, channel);
        CompModelSetChannel(world, source, channel);

        return dmRig::RESULT_OK;
    }

    static void CancelPlayback(dmRig::HRigInstance instance, dmArray<ModelAnimationCallbacks>& callbacks, dmRig::HAnimationLayer layer)
    {
        if (layer)
        {
            dmRig::CancelAnimation(instance, layer);
            SetAnimationCallback(callbacks, layer, 0, 0, 0);
        }
        else
        {
            dmRig::CancelAnimation(instance);
            ClearAnimationCallbacks(callbacks);
        }
    }

    void CompModelCancelChannelAnimation(ModelAnimationChannel* channel, dmRig::HAnimationLayer layer)
    {
        CancelPlayback(channel->m_RigInstance, channel->m_AnimationCallbacks, layer);
    }

    dmRig::Result CompModelPlayAnimation(HModelWorld world, HModelComponent component, const ModelAnimationParams& params, dmRig::AnimationLayerError* error)
    {
        dmRig::Result result = PlayAnimation(component->m_RigInstance, component->m_AnimationCallbacks, params, error);
        if (result == dmRig::RESULT_OK && !params.m_Layer && component->m_Channel)
        {
            CompModelSetChannel(world, component, 0);
        }
        return result;
    }

    void CompModelCancelAnimation(HModelWorld world, HModelComponent component, dmRig::HAnimationLayer layer)
    {
        CancelPlayback(component->m_RigInstance, component->m_AnimationCallbacks, layer);
        if (!layer && component->m_Channel)
        {
            CompModelSetChannel(world, component, 0);
        }
    }

    // Preserve the public SDK signature and binary symbol for existing native extensions.
    dmRig::Result CompModelPlayAnimation(HModelWorld world, HModelComponent component, dmhash_t anim_id, dmRig::RigPlayback playback, float blend_duration, float offset, float playback_rate, FModelAnimationCallback callback, void* callback_ctx)
    {
        ModelAnimationParams params = { anim_id, playback, blend_duration, offset, playback_rate, 0, callback, callback_ctx, 0 };
        return CompModelPlayAnimation(world, component, params, 0);
    }

    dmGameObject::UpdateResult CompModelOnMessage(const dmGameObject::ComponentOnMessageParams& params)
    {
        ModelWorld* world = (ModelWorld*)params.m_World;
        ModelComponent* component = world->m_Components.Get(*params.m_UserData);
        if (params.m_Message->m_Id == dmGameObjectDDF::Enable::m_DDFDescriptor->m_NameHash)
        {
            component->m_Enabled = 1;
            dmRig::SetEnabled(component->m_RigInstance, true);
        }
        else if (params.m_Message->m_Id == dmGameObjectDDF::Disable::m_DDFDescriptor->m_NameHash)
        {
            component->m_Enabled = 0;
            dmRig::SetEnabled(component->m_RigInstance, false);
        }
        else if (params.m_Message->m_Descriptor != 0x0)
        {
            if (params.m_Message->m_Id == dmModelDDF::ModelCancelAnimation::m_DDFDescriptor->m_NameHash)
            {
                CompModelCancelAnimation(world, component, 0);
            }
            else if (params.m_Message->m_Id == dmGameSystemDDF::ResetConstant::m_DDFDescriptor->m_NameHash)
            {
                dmGameSystemDDF::ResetConstant* ddf = (dmGameSystemDDF::ResetConstant*)params.m_Message->m_Data;
                if (component->m_RenderConstants && dmGameSystem::ClearRenderConstant(component->m_RenderConstants, ddf->m_NameHash))
                {
                    component->m_ReHash = 1;
                }
            }
        }
        return dmGameObject::UPDATE_RESULT_OK;
    }

    static bool OnResourceReloaded(ModelWorld* world, ModelComponent* component, int index)
    {
        DestroyModelRig(world, component);

        // CreateGOBones reuses live instances. A deferred deletion would invalidate them next frame.
        if (!CreateGOBones(component))
        {
            dmLogError("Failed to create game objects for bones in model. Consider increasing collection max instances (collection.max_instances).");
            DestroyComponent(world, index);
            return false;
        }

        // Create rig instance
        ModelResource* resource = component->m_Resource;
        dmGameObject::CreateResult res = SetupRigInstance(world->m_RigContext, component, resource->m_RigScene, dmHashString64(resource->m_Model->m_DefaultAnimation));
        if (res != dmGameObject::CREATE_RESULT_OK)
        {
            DestroyComponent(world, index);
            return false;
        }

        SetupRenderItems(world, component, component->m_Resource);

        component->m_ReHash = 1;

        return true;
    }


    void CompModelOnReload(const dmGameObject::ComponentOnReloadParams& params)
    {
        ModelWorld* world = (ModelWorld*)params.m_World;
        int index = *params.m_UserData;
        ModelComponent* component = world->m_Components.Get(index);
        component->m_Resource = (ModelResource*)params.m_Resource;
        (void)OnResourceReloaded(world, component, index);
    }

    static inline MeshRenderItem* GetMeshRenderItem(ModelComponent* component, uint32_t render_item_index)
    {
        if (render_item_index >= component->m_RenderItems.Size())
            return 0;
        return &component->m_RenderItems[render_item_index];
    }

    static bool CompModelGetMaterialAttributeCallback(void* user_data, dmhash_t name_hash, const dmGraphics::VertexAttribute** attribute)
    {
        ModelComponent* component = (ModelComponent*) user_data;

        // TODO: Support for multiple materials
        MaterialInfo* material_info = &component->m_Resource->m_Materials[0];

        const dmGraphics::VertexAttribute* resource_attributes = material_info->m_Attributes;
        const uint32_t resource_attribute_count                = material_info->m_AttributeCount;

        int attribute_index = FindAttributeIndex(resource_attributes, resource_attribute_count, name_hash);
        if (attribute_index >= 0)
        {
            *attribute = &resource_attributes[attribute_index];
            return true;
        }
        return false;
    }

    static bool IsAnimationProperty(dmhash_t property)
    {
        return property == PROP_ANIMATION || property == PROP_CURSOR || property == PROP_PLAYBACK_RATE;
    }

    static dmGameObject::PropertyResult ResolveAnimationPropertyLayer(ModelComponent* component, dmGameObject::HPropertyOptions options, dmRig::HAnimationLayer* layer)
    {
        *layer = 0;
        uint32_t count = dmGameObject::GetPropertyOptionsCount(options);
        if (count == 0 || options->m_IsAnimation)
        {
            return component->m_Channel ? dmGameObject::PROPERTY_RESULT_UNSUPPORTED_OPERATION : dmGameObject::PROPERTY_RESULT_OK;
        }
        if (count != 1)
        {
            return dmGameObject::PROPERTY_RESULT_INVALID_KEY;
        }
        dmhash_t name;
        if (dmGameObject::GetPropertyOptionsKey(options, 0, &name) == dmGameObject::PROPERTY_RESULT_OK)
        {
            *layer = dmRig::FindAnimationLayer(component->m_RigInstance, name);
        }
        return *layer ? dmGameObject::PROPERTY_RESULT_OK : dmGameObject::PROPERTY_RESULT_INVALID_KEY;
    }

    dmGameObject::PropertyResult CompModelGetProperty(const dmGameObject::ComponentGetPropertyParams& params, dmGameObject::PropertyDesc& out_value)
    {
        ModelWorld* world = (ModelWorld*)params.m_World;
        ModelComponent* component = world->m_Components.Get(*params.m_UserData);
        dmRig::HAnimationLayer layer = 0;
        if (IsAnimationProperty(params.m_PropertyId))
        {
            dmGameObject::PropertyResult result = ResolveAnimationPropertyLayer(component, params.m_Options, &layer);
            if (result != dmGameObject::PROPERTY_RESULT_OK)
            {
                return result;
            }
        }
        if (params.m_PropertyId == PROP_SKIN)
        {
            out_value.m_Variant = dmGameObject::PropertyVar(dmRig::GetModel(component->m_RigInstance));
            return dmGameObject::PROPERTY_RESULT_OK;
        }
        else if (params.m_PropertyId == PROP_ANIMATION)
        {
            if (layer)
            {
                out_value.m_ValueType = dmGameObject::PROP_VALUE_HASHTABLE;
            }
            out_value.m_Variant = dmGameObject::PropertyVar(dmRig::GetAnimation(component->m_RigInstance, layer));
            return dmGameObject::PROPERTY_RESULT_OK;
        }
        else if (params.m_PropertyId == PROP_CURSOR)
        {
            if (layer)
            {
                out_value.m_ValueType = dmGameObject::PROP_VALUE_HASHTABLE;
            }
            out_value.m_Variant = dmGameObject::PropertyVar(dmRig::GetCursor(component->m_RigInstance, layer, true));
            return dmGameObject::PROPERTY_RESULT_OK;
        }
        else if (params.m_PropertyId == PROP_PLAYBACK_RATE)
        {
            if (layer)
            {
                out_value.m_ValueType = dmGameObject::PROP_VALUE_HASHTABLE;
            }
            out_value.m_Variant = dmGameObject::PropertyVar(dmRig::GetPlaybackRate(component->m_RigInstance, layer));
            return dmGameObject::PROPERTY_RESULT_OK;
        }
        else if (params.m_PropertyId == PROP_MATERIAL)
        {
            return GetResourceProperty(dmGameObject::GetFactory(params.m_Instance), GetMaterialResource(component, component->m_Resource, 0), out_value);
        }
        for (uint32_t i = 0; i < dmRender::RenderObject::MAX_TEXTURE_COUNT; ++i)
        {
            if (params.m_PropertyId == PROP_TEXTURE[i])
            {
                return GetResourceProperty(dmGameObject::GetFactory(params.m_Instance), GetTextureResource(component, 0, i), out_value);
            }
        }

        int32_t value_index = 0;
        GetPropertyOptionsIndex(params.m_Options, 0, &value_index);

        dmRender::HMaterial material = GetComponentMaterial(component, component->m_Resource, 0);
        if (GetMaterialConstant(material, params.m_PropertyId, value_index, out_value, false, CompModelGetConstantCallback, component) == dmGameObject::PROPERTY_RESULT_OK)
        {
            return dmGameObject::PROPERTY_RESULT_OK;
        }

        // TODO: This will use the dynamic vertex attribute index for the first render item only.
        //       We need a way to address sub-components to support custom attributes for sub-models
        MeshRenderItem* render_item = GetMeshRenderItem(component, 0);
        uint16_t dynamic_attribute_index = render_item ? render_item->m_DynamicVertexAttributeIndex : INVALID_DYNAMIC_ATTRIBUTE_INDEX;

        return GetMaterialAttribute(world->m_DynamicVertexAttributePool, dynamic_attribute_index, material, params.m_PropertyId, out_value, CompModelGetMaterialAttributeCallback, component);
    }

    dmGameObject::PropertyResult CompModelSetProperty(const dmGameObject::ComponentSetPropertyParams& params)
    {
        ModelWorld* world = (ModelWorld*)params.m_World;
        ModelComponent* component = world->m_Components.Get(*params.m_UserData);
        dmRig::HAnimationLayer layer = 0;
        if (IsAnimationProperty(params.m_PropertyId))
        {
            dmGameObject::PropertyResult result = ResolveAnimationPropertyLayer(component, params.m_Options, &layer);
            if (result != dmGameObject::PROPERTY_RESULT_OK)
            {
                return result;
            }
        }
        if (params.m_PropertyId == PROP_SKIN)
        {
            if (params.m_Value.m_Type != dmGameObject::PROPERTY_TYPE_HASH)
                return dmGameObject::PROPERTY_RESULT_TYPE_MISMATCH;

            dmRig::Result res = dmRig::SetModel(component->m_RigInstance, params.m_Value.m_Hash);
            if (res == dmRig::RESULT_ERROR)
            {
                dmLogError("Could not find skin '%s' on the model.", dmHashReverseSafe64(params.m_Value.m_Hash));
                return dmGameObject::PROPERTY_RESULT_UNSUPPORTED_VALUE;
            }
            return dmGameObject::PROPERTY_RESULT_OK;
        }
        else if (params.m_PropertyId == PROP_ANIMATION)
        {
            return dmGameObject::PROPERTY_RESULT_READ_ONLY;
        }
        else if (params.m_PropertyId == PROP_CURSOR)
        {
            if (params.m_Value.m_Type != dmGameObject::PROPERTY_TYPE_NUMBER)
            {
                return dmGameObject::PROPERTY_RESULT_TYPE_MISMATCH;
            }
            if (!isfinite(params.m_Value.m_Number) || fabs(params.m_Value.m_Number) > FLT_MAX)
            {
                return dmGameObject::PROPERTY_RESULT_UNSUPPORTED_VALUE;
            }

            dmRig::Result res = dmRig::SetCursor(component->m_RigInstance, layer, params.m_Value.m_Number, true);
            if (res == dmRig::RESULT_ERROR)
            {
                dmLogError("Could not set cursor %f on the model.", params.m_Value.m_Number);
                return dmGameObject::PROPERTY_RESULT_UNSUPPORTED_VALUE;
            }
            return dmGameObject::PROPERTY_RESULT_OK;
        }
        else if (params.m_PropertyId == PROP_PLAYBACK_RATE)
        {
            if (params.m_Value.m_Type != dmGameObject::PROPERTY_TYPE_NUMBER)
            {
                return dmGameObject::PROPERTY_RESULT_TYPE_MISMATCH;
            }
            if (!isfinite(params.m_Value.m_Number) || fabs(params.m_Value.m_Number) > FLT_MAX)
            {
                return dmGameObject::PROPERTY_RESULT_UNSUPPORTED_VALUE;
            }

            dmRig::Result res = dmRig::SetPlaybackRate(component->m_RigInstance, layer, params.m_Value.m_Number);
            if (res == dmRig::RESULT_ERROR)
            {
                dmLogError("Could not set playback rate %f on the model.", params.m_Value.m_Number);
                return dmGameObject::PROPERTY_RESULT_UNSUPPORTED_VALUE;
            }
            return dmGameObject::PROPERTY_RESULT_OK;
        }
        else if (params.m_PropertyId == PROP_MATERIAL)
        {
            dmGameObject::PropertyResult res = SetResourceProperty(dmGameObject::GetFactory(params.m_Instance), params.m_Value, MATERIAL_EXT_HASH, (void**)&component->m_Material);
            component->m_ReHash |= res == dmGameObject::PROPERTY_RESULT_OK;
            if (res == dmGameObject::PROPERTY_RESULT_OK)
            {
                for (uint32_t i = 0; i < component->m_RenderItems.Size(); ++i)
                    SetRenderItemMaterial(world, &component->m_RenderItems[i], GetComponentMaterial(component, component->m_Resource, component->m_RenderItems[i].m_MaterialIndex));
            }
            return res;
        }
        for(uint32_t i = 0; i < dmRender::RenderObject::MAX_TEXTURE_COUNT; ++i)
        {
            if(params.m_PropertyId == PROP_TEXTURE[i])
            {
                dmhash_t ext_hashes[] = { TEXTURE_EXT_HASH, RENDER_TARGET_EXT_HASH };
                dmGameObject::PropertyResult res = SetResourceProperty(dmGameObject::GetFactory(params.m_Instance), params.m_Value, ext_hashes, DM_ARRAY_SIZE(ext_hashes), (void**)&component->m_Textures[i]);
                component->m_ReHash |= res == dmGameObject::PROPERTY_RESULT_OK;
                return res;
            }
        }

        int32_t value_index = 0;
        GetPropertyOptionsIndex(params.m_Options, 0, &value_index);

        dmRender::HMaterial material = GetComponentMaterial(component, component->m_Resource, 0);
        dmGameObject::PropertyResult res = SetMaterialConstant(material, params.m_PropertyId, params.m_Value, value_index, CompModelSetConstantCallback, component);

        // Only check attributes if the constant property was not found
        if (res == dmGameObject::PROPERTY_RESULT_NOT_FOUND)
        {
            const dmGraphics::VertexAttributeInfo* attribute = 0;
            MeshRenderItem* render_item = GetMeshRenderItem(component, 0);
            uint16_t* dynamic_attribute_index_ptr = render_item ? &render_item->m_DynamicVertexAttributeIndex : 0;

            res = SetMaterialAttribute(world->m_DynamicVertexAttributePool, dynamic_attribute_index_ptr, material, params.m_PropertyId, params.m_Value, CompModelGetMaterialAttributeCallback, component, &attribute);
            if (res == dmGameObject::PROPERTY_RESULT_OK)
            {
                if (render_item)
                {
                    dmRender::SetRenderItemGpuDriven(world->m_RenderContext, render_item->m_RenderItem, false);
                }
                // Mark the render item as dirty if the overridden attribute is not an instanced attribute
                // For instanced attributes, we will copy the data anyway so this just makes sure we don't
                // copy the base vertex data when we don't need to.
                if (attribute->m_StepFunction != dmGraphics::VERTEX_STEP_FUNCTION_INSTANCE && render_item)
                {
                    render_item->m_DynamicVertexAttributesDirty = 1;
                }
            }
        }
        return res;
    }

    static void ResourceReloadedCallback(const dmResource::ResourceReloadedParams* params)
    {
        ModelWorld* world = (ModelWorld*) params->m_UserData;
        const void*                     resource = dmResource::GetResource(params->m_Resource);
        const dmArray<ModelComponent*>& components = world->m_Components.GetRawObjects();
        uint32_t n = components.Size();
        for (uint32_t i = 0; i < n; ++i)
        {
            ModelComponent* component = components[i];
            if (component->m_Resource)
            {
                bool material_changed = component->m_Material == resource;
                for (uint32_t j = 0; j < component->m_Resource->m_Materials.Size(); ++j)
                {
                    if (component->m_Resource->m_Materials[j].m_Material == resource)
                        material_changed = true;
                }
                if (material_changed)
                {
                    component->m_ReHash = 1;
                    for (uint32_t j = 0; j < component->m_RenderItems.Size(); ++j)
                        dmRender::SetMaterial(world->m_RenderContext, component->m_RenderItems[j].m_RenderItem, GetComponentMaterial(component, component->m_Resource, component->m_RenderItems[j].m_MaterialIndex));
                }
                if(component->m_Resource == dmResource::GetResource(params->m_Resource))
                {
                    // Model resource reload
                    OnResourceReloaded(world, component, i);
                    continue;
                }

                RigSceneResource* scene = component->m_Resource->m_RigScene;
                if (scene && scene->m_SkeletonRes == resource)
                {
                    // Recreate replaces the DDF inside the retained skeleton resource.
                    SkeletonResource* previous = (SkeletonResource*)dmResource::GetPrevResource(params->m_Resource);
                    if (previous)
                    {
                        RemapGOBones(world, component, previous->m_Skeleton);
                    }

                    dmRig::CopyBindPose(*scene->m_SkeletonRes->m_Skeleton, scene->m_BindPose);
                    OnResourceReloaded(world, component, i);
                }
                else if (scene && scene->m_AnimationSetRes == resource)
                {
                    // Model resource reload because animset used in rig was reloaded
                    OnResourceReloaded(world, component, i);
                }
                else if (component->m_Channel && (component->m_Channel->m_AnimationSet == resource || component->m_Channel->m_Skeleton == resource))
                {
                    // Only the channel's resource changed. The follower's own rig survives the reload.
                    CompModelSetChannel(world, component, 0);
                }
            }
        }
    }

    static Vector3 UpdateIKInstanceCallback(dmRig::IKTarget* ik_target)
    {
        dmGameObject::HInstance target_instance = (dmGameObject::HInstance)ik_target->m_UserHash;
        if (!dmGameObject::IsValid(target_instance))
        {
            // The retained target has been removed. Do not silently retarget a
            // new game object that happens to reuse the same identifier.
            dmLogError("Could not get IK position for removed target game object");
            ik_target->m_Callback = 0x0;
            ik_target->m_Mix = 0x0;
            return Vector3(0.0f);
        }

        return (Vector3)dmGameObject::GetWorldPosition(target_instance);
    }

    bool CompModelSetIKTargetInstance(ModelComponent* component, dmhash_t constraint_id, float mix, dmhash_t instance_id)
    {
        dmRig::IKTarget* target = dmRig::GetIKTarget(component->m_RigInstance, constraint_id);
        if (!target) {
            return false;
        }
        dmGameObject::HInstance target_instance = dmGameObject::GetInstanceFromIdentifier(dmGameObject::GetCollection(component->m_Instance), instance_id);
        if (!target_instance)
        {
            return false;
        }
        target->m_Callback = UpdateIKInstanceCallback;
        target->m_Mix = mix;
        target->m_UserPtr = 0;
        target->m_UserHash = target_instance;

        return true;
    }

    bool CompModelSetIKTargetPosition(ModelComponent* component, dmhash_t constraint_id, float mix, Point3 position)
    {
        dmRig::IKTarget* target = dmRig::GetIKTarget(component->m_RigInstance, constraint_id);
        if (!target) {
            return false;
        }
        target->m_Callback = 0x0;
        target->m_Mix = mix;
        target->m_Position = (Vector3)position;
        return true;
    }

    ModelResource* CompModelGetModelResource(ModelComponent* component)
    {
        return component->m_Resource;
    }

    dmGameObject::HInstance CompModelGetNodeInstance(ModelComponent* component, uint32_t bone_index)
    {
        if (component->m_Resource->m_Model->m_CreateGoBones)
        {
            return component->m_NodeInstances[bone_index];
        }
        else
        {
            return 0x0;
        }
    }

    bool CompModelSetMeshEnabled(ModelWorld* world, ModelComponent* component, dmhash_t mesh_id, bool enabled)
    {
        bool found = false;
        bool update_transforms = false;
        for (uint32_t i = 0; i < component->m_RenderItems.Size(); ++i)
        {
            MeshRenderItem& item = component->m_RenderItems[i];
            if (item.m_Model->m_Id == mesh_id)
            {
                if (enabled && !item.m_Enabled)
                    update_transforms = true;
                item.m_Enabled = enabled?1:0;
                dmRender::Enable(world->m_RenderContext, item.m_RenderItem, component->m_DoRender && enabled);
                component->m_RenderItemsDirty = 1;
                item.m_Buffers->m_LastUsedFrame = 0xFF;
                found = true;
            }
        }

        if (found)
        {
            // Late update skips disabled meshes, and post-update can enable them before rendering.
            if (update_transforms)
            {
                const Matrix4& go_world = dmGameObject::GetWorldMatrix(component->m_Instance);
                const Matrix4 component_world = component->m_TransformIsIdentity ? go_world : go_world * dmTransform::ToMatrix4(component->m_Transform);
                UpdateMeshTransforms(world, component, component_world);
            }
            SetupRequiresBindPoseCaching(component);
        }

        return found;
    }

    bool CompModelGetMeshEnabled(ModelComponent* component, dmhash_t mesh_id, bool* out)
    {
        bool found = false;
        for (uint32_t i = 0; i < component->m_RenderItems.Size(); ++i)
        {
            MeshRenderItem& item = component->m_RenderItems[i];
            if (item.m_Model->m_Id == mesh_id)
            {
                *out = item.m_Enabled != 0;
                return true;
            }
        }
        return found;
    }

    uint32_t CompModelGetMeshCount(ModelComponent* component)
    {
        return component->m_RenderItems.Size();
    }

    void CompModelGetAABB(ModelComponent* component, dmVMath::Vector3* out_min, dmVMath::Vector3* out_max)
    {
        uint32_t mesh_count = component->m_RenderItems.Size();
        if (mesh_count == 0)
        {
            *out_min = dmVMath::Vector3(0.f);
            *out_max = dmVMath::Vector3(0.f);
            return;
        }

        dmVMath::Vector3 first_mesh_position = component->m_RenderItems[0].m_Model->m_Local.GetTranslation();

        *out_min = first_mesh_position + component->m_RenderItems[0].m_Mesh->m_AabbMin;
        *out_max = first_mesh_position + component->m_RenderItems[0].m_Mesh->m_AabbMax;

        for (uint32_t idx = 1; idx < mesh_count; ++idx)
        {
            const MeshRenderItem& item = component->m_RenderItems[idx];
            dmVMath::Vector3 mesh_position = component->m_RenderItems[idx].m_Model->m_Local.GetTranslation();

            dmVMath::Vector3      transformed_min = mesh_position + item.m_Mesh->m_AabbMin;
            dmVMath::Vector3      transformed_max = mesh_position + item.m_Mesh->m_AabbMax;

            for (uint32_t elem_idx = 0; elem_idx < 3; ++elem_idx)
            {
                (*out_min)[elem_idx] = dmMath::Min(transformed_min[elem_idx], (*out_min)[elem_idx]);
                (*out_max)[elem_idx] = dmMath::Max(transformed_max[elem_idx], (*out_max)[elem_idx]);
            }
        }
    }

    void CompModelGetMeshAABB(ModelComponent* component, uint32_t mesh_idx, dmhash_t* out_mesh_id, dmVMath::Vector3* out_min, dmVMath::Vector3* out_max)
    {
        if (mesh_idx >= component->m_RenderItems.Size())
        {
            return;
        }
        MeshRenderItem& item = component->m_RenderItems[mesh_idx];
        *out_min = item.m_Mesh->m_AabbMin;
        *out_max = item.m_Mesh->m_AabbMax;
        *out_mesh_id = item.m_Model->m_Id;
    }

    static bool CompModelIterPropertiesGetNext(dmGameObject::SceneNodePropertyIterator* pit)
    {
        ModelWorld* world = (ModelWorld*)pit->m_Node->m_ComponentWorld;
        ModelComponent* component = world->m_Components.Get(pit->m_Node->m_Component);

        uint64_t index = pit->m_Next++;

        uint32_t num_bool_properties = 1;
        if (index < num_bool_properties)
        {
            if (index == 0)
            {
                pit->m_Property.m_Type = dmGameObject::SCENE_NODE_PROPERTY_TYPE_BOOLEAN;
                pit->m_Property.m_Value.m_Bool = component->m_Enabled;
                pit->m_Property.m_NameHash = dmHashString64("enabled");
            }
            return true;
        }
        index -= num_bool_properties;

        return false;
    }

    void CompModelIterProperties(dmGameObject::SceneNodePropertyIterator* pit, dmGameObject::SceneNode* node)
    {
        assert(node->m_Type == dmGameObject::SCENE_NODE_TYPE_COMPONENT);
        assert(node->m_ComponentType != 0);
        pit->m_Node = node;
        pit->m_Next = 0;
        pit->m_FnIterateNext = CompModelIterPropertiesGetNext;
    }

    //////////////////////////////////////
    // TEST FUNCTIONS
    //////////////////////////////////////
    void GetModelWorldRenderBuffers(void* model_world, dmRender::HBufferedRenderBuffer** vx_buffers, uint32_t* vx_buffers_count)
    {
        ModelWorld* world = (ModelWorld*) model_world;
        *vx_buffers       = world->m_VertexBuffers;
        *vx_buffers_count = VERTEX_BUFFER_MAX_BATCHES;
    }

    void GetModelWorldInstanceRenderBuffer(void* model_world, dmRender::HBufferedRenderBuffer* instance_buffer)
    {
        ModelWorld* world = (ModelWorld*) model_world;
        *instance_buffer  = world->m_InstanceBufferLocalSpace;
    }

    void GetModelWorldRenderBatchStats(void* model_world, uint8_t* world_batch_count, uint8_t* local_batch_count, uint8_t* local_instanced_batch_count)
    {
        ModelWorld* world            = (ModelWorld*) model_world;
        *world_batch_count           = world->m_RenderBatchWorldVSCount;
        *local_batch_count           = world->m_RenderBatchLocalVSUninstancedCount;
        *local_instanced_batch_count = world->m_RenderBatchLocalVSInstancedCount;
    }

    // The scratch buffers hold the morph weight uniforms written during the last frame, one per
    // render object. The render objects themselves are stack allocated during the dispatch, so they
    // can't be inspected once the render list has been drawn.
    void GetModelWorldScratchConstantBuffers(void* model_world, dmGameSystem::HComponentRenderConstants** constant_buffers, uint32_t* count)
    {
        ModelWorld* world = (ModelWorld*) model_world;
        *constant_buffers = world->m_ScratchConstantBuffers.Begin();
        *count            = world->m_ScratchConstantBuffersCount;
    }

    void GetModelComponentRenderConstants(void* model_component, int render_item_ix, dmGameSystem::HComponentRenderConstants* render_constants)
    {
        ModelComponent* component = (ModelComponent*) model_component;
        if (render_item_ix < 0 || render_item_ix >= component->m_RenderItems.Size())
        {
            *render_constants = 0x0;
            return;
        }

        *render_constants = component->m_RenderItems[render_item_ix].m_RenderConstants;
    }

    void GetModelComponentAttributeRenderData(void* model_component, int render_item_ix, dmGraphics::HVertexBuffer* vx_buffer, dmGraphics::HVertexDeclaration* vx_decl, dmGraphics::HVertexDeclaration* inst_decl)
    {
        ModelComponent* component = (ModelComponent*) model_component;
        if (render_item_ix < 0 || render_item_ix >= component->m_RenderItems.Size())
        {
            *vx_buffer = 0x0;
            return;
        }

        MeshRenderItem& item = component->m_RenderItems[render_item_ix];
        MeshAttributeRenderData& rd = component->m_MeshAttributeRenderDatas[item.m_AttributeRenderDataIndex];

        *vx_buffer = rd.m_VertexBuffer;
        *vx_decl = rd.m_VertexDeclaration;
        *inst_decl = rd.m_InstanceVertexDeclaration;
    }

    uint32_t GetModelComponentAttributeRenderDataCount(void* model_component, uint32_t* initialized_count)
    {
        ModelComponent* component = (ModelComponent*) model_component;
        uint32_t count = 0;
        for (uint32_t i = 0; i < component->m_MeshAttributeRenderDatas.Size(); ++i)
        {
            count += component->m_MeshAttributeRenderDatas[i].m_Initialized;
        }
        *initialized_count = count;
        return component->m_MeshAttributeRenderDatas.Size();
    }

    void SetModelWorldCurrentFrameTick(void* model_world, uint8_t current_frame_tick)
    {
        ModelWorld* world = (ModelWorld*) model_world;
        assert(current_frame_tick != 0xFF);
        world->m_CurrentFrameTick = current_frame_tick;
    }
}
