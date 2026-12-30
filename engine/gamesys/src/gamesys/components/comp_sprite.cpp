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

#include "comp_sprite.h"
#include "comp_sprite_render.h"

#include <stdlib.h>
#include <string.h>

#include <dlib/array.h>
#include <dlib/hash.h>
#include <dlib/log.h>
#include <dlib/message.h>
#include <dlib/dstrings.h>
#include <dlib/object_pool.h>
#include <dlib/math.h>
#include <dmsdk/dlib/vmath.h>
#include <graphics/graphics.h>
#include <render/render.h>
#include <render/render_command.h>
#include <gameobject/gameobject_ddf.h>

#include "../resources/res_sprite.h"
#include "../component_render.h"
#include "../gamesys.h"
#include "../gamesys_private.h"
#include "comp_private.h"

#include <gamesys/sprite_ddf.h>
#include <gamesys/gamesys_ddf.h>

#include <dmsdk/gameobject/script.h>
#include <dmsdk/gamesys/render_constants.h>

#include <dmsdk/gamesys/resources/res_material.h>
#include <dmsdk/gamesys/resources/res_textureset.h>

namespace dmGameSystem
{
    using namespace dmVMath;

    static const char* SPRITE_MAX_COUNT_KEY = "sprite.max_count";

    // In general, rare overrides should be kept out of the struct, to keep memory down
    struct SpriteResourceOverrides
    {
        MaterialResource*       m_Material;
        dmArray<SpriteTexture>  m_Textures; // sampler name to texture set

        SpriteResourceOverrides() : m_Material(0) {}
    };

    struct SpriteComponent
    {
        Vector3                     m_Position;
        Quat                        m_Rotation;
        Vector3                     m_Scale;
        Vector3                     m_Size;     // The current size of the animation frame (in texels)
        Vector4                     m_Slice9;

        dmGameObject::HInstance     m_Instance;
        const Matrix4*              m_GameObjectWorld;
        SpriteResource*             m_Resource;
        SpriteResourceOverrides*    m_Overrides;
        HComponentRenderConstants   m_RenderConstants;

        dmMessage::URL              m_Listener;
        int32_t                     m_FunctionRef; // Animation callback function
        // Hash of the m_Resource-pointer etc. Hash is used to be compatible with 64-bit arch as a 32-bit value is used for sorting
        uint32_t                    m_MixedHash;
        uint32_t                    m_AnimationDataHash;

        int32_t                     m_AnimationFrameCount; // cached value when animation is playing
        /// Currently playing animation
        dmhash_t                    m_CurrentAnimation;
        uint32_t                    m_CurrentAnimationFrame;
        uint32_t                    m_RenderOrder;
        /// Used to scale the time step when updating the timer
        float                       m_AnimInvDuration;
        /// Timer in local space: [0,1]
        float                       m_AnimTimer;
        float                       m_PlaybackRate;
        uint16_t                    m_AnimationID; // index into array
        uint16_t                    m_DynamicVertexAttributeIndex;
        uint16_t                    m_ComponentIndex;
        uint16_t                    m_Enabled : 1;
        uint16_t                    m_DoTick : 1;
        uint16_t                    m_FlipHorizontal : 1;
        uint16_t                    m_FlipVertical : 1;
        uint16_t                    m_AddedToUpdate : 1;
        uint16_t                    m_ReHash : 1;
        uint16_t                    m_UseSlice9 : 1;
        uint16_t                    m_AnimationReHash : 1;
        uint16_t                    m_IsPlaying : 1;
        // currently we don't support multiple animation cursors that's why we can use Playback from the first
        // texture set
        uint16_t                    m_AnimationPlayback : 7; // narrowed enum dmGameSystemDDF::Playback
        uint8_t                     m_NumTextures; // cached value from m_Resource->m_NumTextures
        uint8_t                     m_LocalTransformIsIdentity : 1;
    };

    struct SpriteWorld
    {
        dmObjectPool<SpriteComponent> m_Components;
        dmArray<SpriteComponent*>     m_OrderScratch;
        DynamicAttributePool          m_DynamicVertexAttributePool;
        uint32_t                      m_NextRenderOrder;
        uint8_t                       m_Subpixels : 1;
    };

    DM_GAMESYS_PROP_VECTOR3(SPRITE_PROP_SCALE, scale, false);
    DM_GAMESYS_PROP_VECTOR3(SPRITE_PROP_SIZE, size, false);
    DM_GAMESYS_PROP_VECTOR4(SPRITE_PROP_SLICE, slice, false);

    static const dmhash_t SPRITE_PROP_CURSOR        = dmHashString64("cursor");
    static const dmhash_t SPRITE_PROP_PLAYBACK_RATE = dmHashString64("playback_rate");
    static const dmhash_t SPRITE_PROP_FRAME_COUNT   = dmHashString64("frame_count");

    static float GetCursor(SpriteComponent* component);
    static void SetCursor(SpriteComponent* component, float cursor);
    static float GetPlaybackRate(SpriteComponent* component);
    static void SetPlaybackRate(SpriteComponent* component, float playback_rate);
    static void ResourceReloadedCallback(const dmResource::ResourceReloadedParams* params);

    dmGameObject::CreateResult CompSpriteNewWorld(const dmGameObject::ComponentNewWorldParams& params)
    {
        SpriteContext* sprite_context = (SpriteContext*)params.m_Context;
        SpriteWorld* sprite_world = new SpriteWorld();
        sprite_world->m_Subpixels = sprite_context->m_Subpixels;
        uint32_t comp_count = dmMath::Min(params.m_MaxComponentInstances, sprite_context->m_MaxSpriteCount);
        sprite_world->m_Components.SetCapacity(comp_count);
        if (comp_count)
        {
            memset(sprite_world->m_Components.GetRawObjects().Begin(), 0, sizeof(SpriteComponent) * comp_count);
        }

        InitializeMaterialAttributeInfos(sprite_world->m_DynamicVertexAttributePool, 8);

        *params.m_World = sprite_world;

        dmResource::RegisterResourceReloadedCallback(sprite_context->m_Factory, ResourceReloadedCallback, sprite_world);
        return dmGameObject::CREATE_RESULT_OK;
    }

    dmGameObject::CreateResult CompSpriteDeleteWorld(const dmGameObject::ComponentDeleteWorldParams& params)
    {
        SpriteWorld* sprite_world = (SpriteWorld*)params.m_World;
        SpriteContext* sprite_context = (SpriteContext*)params.m_Context;
        DestroyMaterialAttributeInfos(sprite_world->m_DynamicVertexAttributePool);
        dmResource::UnregisterResourceReloadedCallback(sprite_context->m_Factory, ResourceReloadedCallback, sprite_world);
        delete sprite_world;
        return dmGameObject::CREATE_RESULT_OK;
    }

    static inline Vector3 GetSizeFromAnimation(const SpriteComponent* sprite, dmGameSystemDDF::TextureSet* texture_set_ddf, uint16_t anim_id)
    {
        Vector3 result;
        dmGameSystemDDF::TextureSetAnimation* animation = &texture_set_ddf->m_Animations[anim_id];
        if(texture_set_ddf->m_TexDims.m_Count)
        {
            const float* td = (const float*) texture_set_ddf->m_TexDims.m_Data + ((animation->m_Start + sprite->m_CurrentAnimationFrame ) << 1);
            result[0] = td[0];
            result[1] = td[1];
        }
        else
        {
            result[0] = animation->m_Width;
            result[1] = animation->m_Height;
        }
        result[2] = 1.0f;
        return result;
    }

    void DeleteOverrides(dmResource::HFactory factory, SpriteComponent* component)
    {
        SpriteResourceOverrides* overrides = component->m_Overrides;
        if (!overrides)
            return;

        uint32_t num_textures = overrides->m_Textures.Size();
        for (uint32_t i = 0; i < num_textures; ++i)
        {
            if (overrides->m_Textures[i].m_TextureSet) // it may be sparse
                dmResource::Release(factory, overrides->m_Textures[i].m_TextureSet);
        }
        if (overrides->m_Material)
        {
            dmResource::Release(factory, overrides->m_Material);
        }
        delete component->m_Overrides;
    }

    static inline void HashResourceOverrides(HashState32* state, SpriteResourceOverrides* overrides)
    {
        if (!overrides)
            return;

        if (overrides->m_Material)
            dmHashUpdateBuffer32(state, overrides->m_Material, sizeof(MaterialResource*));
        dmHashUpdateBuffer32(state, overrides->m_Textures.Begin(), sizeof(SpriteTexture) * overrides->m_Textures.Size());
    }

    // Keep the size/ordering up-to-date for the textures in the overrides list
    // Given a material, with an array of textures+samplers, will create an corresponding array
    // where we keep overrides. The samplers are set, but the texturesets may be null:
    //  material:  [(diffuse, textureset0), (normal, textureset1), (emissive, textureset1)]
    //  overrides: [(diffuse, null),        (normal, textureset1), (emissive, null)]
    static void UpdateOverrideTexturesArray(dmResource::HFactory factory, SpriteComponent* component, MaterialResource* material)
    {
        SpriteResourceOverrides* overrides = component->m_Overrides;

        // Create a new array
        uint32_t num_textures = material->m_NumTextures;
        dmArray<SpriteTexture> textures;
        textures.SetCapacity(num_textures);
        textures.SetSize(num_textures);
        memset(textures.Begin(), 0, sizeof(SpriteTexture) * num_textures);

        for (uint32_t i = 0; i < num_textures; ++i)
        {
            textures[i].m_SamplerNameHash = material->m_SamplerNames[i];
            textures[i].m_TextureSet = 0;
        }

        // For each kept sampler, copy the texture set
        uint32_t num_old_textures = overrides->m_Textures.Size();
        for (uint32_t i = 0; i < num_old_textures; ++i)
        {
            // Copy the texture set to the new array
            const dmhash_t sampler_name_hash = overrides->m_Textures[i].m_SamplerNameHash;
            for (uint32_t j = 0; j < num_textures; ++j)
            {
                if (sampler_name_hash == textures[j].m_SamplerNameHash)
                {
                    textures[j].m_TextureSet = overrides->m_Textures[i].m_TextureSet;
                    overrides->m_Textures[i].m_TextureSet = 0;
                    break;
                }
            }

            // if the texture set wasn't copied to the new array, it should be released
            if (overrides->m_Textures[i].m_TextureSet)
            {
                dmResource::Release(factory, overrides->m_Textures[i].m_TextureSet);
            }
        }

        overrides->m_Textures.Swap(textures);
    }

    static dmGameObject::PropertyResult AddOverrideMaterial(dmResource::HFactory factory, SpriteComponent* component, dmhash_t resource)
    {
        if (!component->m_Overrides)
            component->m_Overrides = new SpriteResourceOverrides;
        SpriteResourceOverrides* overrides = component->m_Overrides;

        dmGameObject::PropertyResult res = SetResourceProperty(factory, resource, MATERIAL_EXT_HASH, (void**)&overrides->m_Material);
        if (dmGameObject::PROPERTY_RESULT_OK == res)
            UpdateOverrideTexturesArray(factory, component, overrides->m_Material);
        return res;
    }

    static dmGameObject::PropertyResult AddOverrideTextureSet(dmResource::HFactory factory, SpriteComponent* component, dmhash_t sampler_name_hash, dmhash_t resource)
    {
        // scenarios
        // * Change material, with possibly different sampler indices
        // * Update a texture / sampler
        // * Clear a texture / sampler

        if (!component->m_Overrides)
        {
            component->m_Overrides = new SpriteResourceOverrides;

            // Make sure the array is of equal length as the materials' sampler list
            MaterialResource* material = component->m_Resource->m_Material;
            UpdateOverrideTexturesArray(factory, component, material);
        }
        SpriteResourceOverrides* overrides = component->m_Overrides;

        // At this point, the array holds each available sampler name
        TextureSetResource** texture_set = 0;

        if (sampler_name_hash == 0)
        {
            if (overrides->m_Textures.Empty())
            {
                SpriteTexture empty = {};
                overrides->m_Textures.SetCapacity(1);
                overrides->m_Textures.Push(empty);
            }
            texture_set = &overrides->m_Textures[0].m_TextureSet;
        }
        else
        {
            uint32_t num_textures = overrides->m_Textures.Size();
            for (uint32_t i = 0; i < num_textures; ++i)
            {
                if (overrides->m_Textures[i].m_SamplerNameHash == sampler_name_hash)
                {
                    texture_set = &overrides->m_Textures[i].m_TextureSet;
                    break;
                }
            }
            if (!texture_set)
            {
                return dmGameObject::PROPERTY_RESULT_NOT_FOUND;
            }
        }

        return SetResourceProperty(factory, resource, TEXTURE_SET_EXT_HASH, (void**)texture_set);
    }

    static inline HComponentRenderConstants GetRenderConstants(const SpriteComponent* component)
    {
        return component->m_RenderConstants;
    }

    static inline MaterialResource* GetMaterialResource(const SpriteComponent* component)
    {
        const SpriteResource* resource = component->m_Resource;
        const SpriteResourceOverrides* overrides = component->m_Overrides;
        return (overrides && overrides->m_Material) ? overrides->m_Material : resource->m_Material;
    }

    static inline dmRender::HMaterial GetComponentMaterial(const SpriteComponent* component)
    {
        return GetMaterialResource(component)->m_Material;
    }

    static inline TextureSetResource* GetTextureSetByIndex(const SpriteComponent* component, uint32_t index)
    {
        const SpriteResourceOverrides* overrides = component->m_Overrides;
        const SpriteTexture* texture = 0;
        if (overrides && index < overrides->m_Textures.Size())
            texture = &overrides->m_Textures[index];
        if ((!texture || !texture->m_TextureSet) && index < component->m_Resource->m_NumTextures)
            texture = &component->m_Resource->m_Textures[index];
        return texture ? texture->m_TextureSet : 0;
    }

    static inline TextureSetResource* GetTextureSetByHash(const SpriteComponent* component, dmhash_t sampler_name_hash)
    {
        if (component->m_Overrides)
        {
            for (uint32_t i = 0; i < component->m_Overrides->m_Textures.Size(); ++i)
            {
                if (sampler_name_hash == component->m_Overrides->m_Textures[i].m_SamplerNameHash)
                {
                    return component->m_Overrides->m_Textures[i].m_TextureSet;
                }
            }
        }
        for (uint32_t i = 0; i < component->m_Resource->m_NumTextures; ++i)
        {
            if (sampler_name_hash == component->m_Resource->m_Textures[i].m_SamplerNameHash)
            {
                return component->m_Resource->m_Textures[i].m_TextureSet;
            }
        }
        return 0;
    }

    // Until we can set multiple play cursors, we'll use the first texture set as the driving animation
    static inline TextureSetResource* GetFirstTextureSet(const SpriteComponent* component)
    {
        return GetTextureSetByIndex(component, 0);
    }

    uint8_t GetTextureResourceGeneration(const SpriteComponent* component, uint32_t texture_unit)
    {
        if(texture_unit >= component->m_Resource->m_NumTextures)
            return 0;

        const SpriteResourceOverrides* overrides = component->m_Overrides;
        if (overrides && texture_unit < overrides->m_Textures.Size())
        {
            if (overrides->m_Textures[texture_unit].m_TextureSet)
                return overrides->m_Textures[texture_unit].m_TextureSet->m_TexturesGeneration;
        }
        return component->m_Resource->m_Textures[texture_unit].m_TextureSet->m_TexturesGeneration;
    }

    static void UpdateCurrentAnimationFrame(SpriteComponent* component)
    {
        TextureSetResource* texture_set = GetFirstTextureSet(component);
        if (!texture_set)
            return;

        dmGameSystemDDF::TextureSet* texture_set_ddf = texture_set->m_TextureSet;
        const dmGameSystemDDF::Playback playback = (dmGameSystemDDF::Playback)component->m_AnimationPlayback;

        // Set frame from cursor (tileindex or animframe)
        float t = component->m_AnimTimer;
        float backwards = (playback == dmGameSystemDDF::PLAYBACK_ONCE_BACKWARD
                        || playback == dmGameSystemDDF::PLAYBACK_LOOP_BACKWARD) ? 1.0f : 0;

        // Original: t = backwards ? (1.0f - t) : t;
        // which translates to:
        t = backwards - 2 * t * backwards + t;

        uint32_t interval = component->m_AnimationFrameCount;
        uint32_t frame_count = interval;
        if (playback == dmGameSystemDDF::PLAYBACK_ONCE_PINGPONG ||
            playback == dmGameSystemDDF::PLAYBACK_LOOP_PINGPONG)
        {
            frame_count = dmMath::Max(1u, frame_count * 2 - 2);
        }
        uint32_t frame = dmMath::Min(frame_count - 1, (uint32_t)(t * frame_count));
        if (frame >= interval)
        {
            frame = 2 * (interval - 1) - frame;
        }

        uint32_t frame_current = component->m_CurrentAnimationFrame;
        component->m_CurrentAnimationFrame = frame;
        component->m_AnimationReHash |= frame != frame_current;

        if (component->m_Resource->m_DDF->m_SizeMode == dmGameSystemDDF::SpriteDesc::SIZE_MODE_AUTO && frame != frame_current)
        {
            component->m_Size = GetSizeFromAnimation(component, texture_set_ddf, component->m_AnimationID);
        }
    }

    static void ClearCurrentAnimation(SpriteComponent* component)
    {
        component->m_AnimationPlayback = dmGameSystemDDF::PLAYBACK_NONE;
        component->m_IsPlaying = 0;
        component->m_CurrentAnimation = 0x0;
        component->m_CurrentAnimationFrame = 0;
        component->m_AnimationID = 0;

        component->m_AnimationReHash = 1;
    }

    static bool GetCurrentOrFirstAnimation(TextureSetResource* texture_set, dmhash_t current_animation, dmhash_t* animation_out)
    {
        if (!texture_set)
            return false;

        if (texture_set->m_AnimationIds.Get(current_animation) != 0)
        {
            *animation_out = current_animation;
            return true;
        }

        dmHashTable64<uint32_t>::Iterator animation_iterator = texture_set->m_AnimationIds.GetIterator();
        if (!animation_iterator.Next())
            return false;

        *animation_out = animation_iterator.GetKey();
        return true;
    }

    static bool PlayAnimation(SpriteComponent* component, dmhash_t animation, float offset, float playback_rate)
    {
        TextureSetResource* texture_set = GetFirstTextureSet(component);
        if (!texture_set)
        {
            ClearCurrentAnimation(component);
            dmLogError("Unable to play animation '%s' since the sprite has no texture.", dmHashReverseSafe64(animation));
            return false;
        }

        uint32_t* anim_id = texture_set->m_AnimationIds.Get(animation);
        if (anim_id)
        {
            component->m_AnimationID = (uint16_t)(*anim_id);
            component->m_AnimationReHash |= component->m_CurrentAnimation != animation;
            component->m_CurrentAnimation = animation;

            dmGameSystemDDF::TextureSetAnimation* animation = &texture_set->m_TextureSet->m_Animations[*anim_id];
            uint32_t frame_count = animation->m_End - animation->m_Start;
            const dmGameSystemDDF::Playback playback = animation->m_Playback;
            component->m_AnimationFrameCount = frame_count;
            if (playback == dmGameSystemDDF::PLAYBACK_ONCE_PINGPONG ||
                playback == dmGameSystemDDF::PLAYBACK_LOOP_PINGPONG)
            {
                frame_count = dmMath::Max(1u, frame_count * 2 - 2);
            }
            component->m_AnimInvDuration = (float)animation->m_Fps / frame_count;
            component->m_AnimationPlayback = playback;
            component->m_IsPlaying = playback != dmGameSystemDDF::PLAYBACK_NONE;

            if (component->m_Resource->m_DDF->m_SizeMode == dmGameSystemDDF::SpriteDesc::SIZE_MODE_AUTO)
            {
                component->m_Size = GetSizeFromAnimation(component, texture_set->m_TextureSet, component->m_AnimationID);
            }

            offset = dmMath::Clamp(offset, 0.0f, 1.0f);
            if (playback == dmGameSystemDDF::PLAYBACK_ONCE_BACKWARD ||
                playback == dmGameSystemDDF::PLAYBACK_LOOP_BACKWARD)
            {
                offset = 1.0f - offset;
            }

            component->m_PlaybackRate = dmMath::Max(playback_rate, 0.0f);
            SetCursor(component, offset);
            UpdateCurrentAnimationFrame(component);
        }
        else
        {
            ClearCurrentAnimation(component);
            dmLogError("Unable to play animation '%s' from texture '%s' since it could not be found.", dmHashReverseSafe64(animation), dmHashReverseSafe64(texture_set->m_TexturePath));
        }
        return anim_id != 0;
    }

    static void ReHash(SpriteComponent* component)
    {
        // Hash material, texture set, blend mode and render constants
        HashState32 state;
        bool reverse = false;
        SpriteResource* resource = component->m_Resource;
        dmGameSystemDDF::SpriteDesc* ddf = resource->m_DDF;

        dmHashInit32(&state, reverse);
        dmHashUpdateBuffer32(&state, &ddf->m_BlendMode, sizeof(ddf->m_BlendMode));
        HComponentRenderConstants constants = GetRenderConstants(component);
        if (constants)
        {
            dmGameSystem::HashRenderConstants(constants, &state);
        }

        dmHashUpdateBuffer32(&state, resource->m_Textures, sizeof(SpriteTexture) * resource->m_NumTextures);
        for (size_t idx = 0; idx < resource->m_NumTextures; ++idx)
        {
            uint8_t generation = GetTextureResourceGeneration(component, idx);
            dmHashUpdateBuffer32(&state, &generation, sizeof(generation));
        }
        if (resource->m_NumTextures > 0)
        {
            dmHashUpdateBuffer32(&state, resource->m_Textures->m_TextureSet, sizeof(resource->m_Textures->m_TextureSet));
        }
        dmHashUpdateBuffer32(&state, resource->m_Material, sizeof(MaterialResource*));

        HashResourceOverrides(&state, component->m_Overrides);

        component->m_MixedHash = dmHashFinal32(&state);
        component->m_ReHash = 0;
        component->m_AnimationReHash = 1;
    }

    static void AnimationReHash(SpriteComponent* component)
    {
        // Match SameAnimationFrame in the renderer. Different tints split draw
        // batches but can still share the same atlas geometry and UVs.
        HashState32 state;
        dmHashInit32(&state, false);
        for (uint32_t i = 0; i < component->m_Resource->m_NumTextures; ++i)
        {
            TextureSetResource* texture_set = GetTextureSetByIndex(component, i);
            dmHashUpdateBuffer32(&state, &texture_set, sizeof(texture_set));
        }

        dmHashUpdateBuffer32(&state, &component->m_CurrentAnimation, sizeof(component->m_CurrentAnimation));
        dmHashUpdateBuffer32(&state, &component->m_CurrentAnimationFrame, sizeof(component->m_CurrentAnimationFrame));
        component->m_AnimationDataHash = dmHashFinal32(&state);
        component->m_AnimationReHash = 0;
    }

    // Position and rotation are fixed at creation. Only a scale change can
    // make us start or stop applying a local transform during capture.
    static void SetSpriteScale(SpriteComponent* component, const Vector3& scale)
    {
        component->m_Scale = scale;
        component->m_LocalTransformIsIdentity =
            scale.getX() == 1 && scale.getY() == 1 && scale.getZ() == 1 &&
            dmVMath::LengthSqr(component->m_Position) == 0 &&
            component->m_Rotation.getX() == 0 && component->m_Rotation.getY() == 0 &&
            component->m_Rotation.getZ() == 0 && component->m_Rotation.getW() == 1;
    }

    static int CompareSpriteRenderOrder(const void* lhs, const void* rhs)
    {
        uint32_t a = (*(SpriteComponent* const*)lhs)->m_RenderOrder;
        uint32_t b = (*(SpriteComponent* const*)rhs)->m_RenderOrder;
        return (a > b) - (a < b);
    }

    // The pool can move sprites on deletion. Sort pointers to the survivors
    // by their old order so gaps cost no space and the pool stays untouched.
    static bool CompactSpriteOrder(SpriteWorld* world)
    {
        dmArray<SpriteComponent>& components = world->m_Components.GetRawObjects();
        dmArray<SpriteComponent*>& ordered = world->m_OrderScratch;
        ordered.EnsureSize(components.Size());
        if (ordered.Size() != components.Size())
        {
            return false;
        }

        for (uint32_t i = 0; i < components.Size(); ++i)
        {
            ordered[i] = &components[i];
        }

        qsort(ordered.Begin(), ordered.Size(), sizeof(SpriteComponent*), CompareSpriteRenderOrder);
        for (uint32_t i = 0; i < ordered.Size(); ++i)
        {
            ordered[i]->m_RenderOrder = i;
        }

        world->m_NextRenderOrder = ordered.Size();
        ordered.SetSize(0);
        return true;
    }

    dmGameObject::CreateResult CompSpriteCreate(const dmGameObject::ComponentCreateParams& params)
    {
        SpriteWorld* sprite_world = (SpriteWorld*)params.m_World;

        if (sprite_world->m_Components.Full())
        {
            ShowFullBufferError("Sprite", SPRITE_MAX_COUNT_KEY, sprite_world->m_Components.Capacity());
            return dmGameObject::CREATE_RESULT_TOO_MANY_COMPONENTS;
        }

        // Each capture in a frame adds its order range to the previous one.
        // Compact at twice the pool capacity so at least half the numbers
        // can be reused before we need to compact again.
        if (sprite_world->m_Components.Size() == 0)
        {
            sprite_world->m_NextRenderOrder = 0;
        }
        else if (sprite_world->m_NextRenderOrder >= 2 * sprite_world->m_Components.Capacity())
        {
            if (!CompactSpriteOrder(sprite_world))
            {
                dmLogError("Failed to allocate temporary storage for sprite draw order.");
                return dmGameObject::CREATE_RESULT_UNKNOWN_ERROR;
            }
        }

        uint32_t index = sprite_world->m_Components.Alloc();
        SpriteComponent* component = &sprite_world->m_Components.Get(index);
        memset(component, 0, sizeof(SpriteComponent));

        component->m_Instance = params.m_Instance;
        // The game object keeps the same matrix slot for its lifetime. Capture
        // copies the current matrix into the frame, so the pointer stays here.
        component->m_GameObjectWorld = &dmGameObject::GetWorldMatrix(params.m_Instance);
        component->m_Position = Vector3(params.m_Position);
        component->m_Rotation = params.m_Rotation;
        SetSpriteScale(component, params.m_Scale);
        SpriteResource* resource = (SpriteResource*)params.m_Resource;
        component->m_Resource = resource;
        // narrow to 8 bits because I don't believe that sprite can have more than 255 textures
        component->m_NumTextures = (uint8_t)resource->m_NumTextures;
        component->m_Overrides = 0;

        dmMessage::ResetURL(&component->m_Listener);

        component->m_ComponentIndex = params.m_ComponentIndex;
        // Pool slots are reused. Equal-depth sprites must follow creation order.
        component->m_RenderOrder = sprite_world->m_NextRenderOrder++;
        component->m_Enabled = 1;
        component->m_FunctionRef = 0;
        component->m_ReHash = 1;
        component->m_AnimationReHash = 1;
        component->m_Slice9 = component->m_Resource->m_DDF->m_Slice9;
        component->m_UseSlice9 = sum(component->m_Slice9) != 0 &&
                component->m_Resource->m_DDF->m_SizeMode == dmGameSystemDDF::SpriteDesc::SIZE_MODE_MANUAL;

        component->m_DynamicVertexAttributeIndex = INVALID_DYNAMIC_ATTRIBUTE_INDEX;
        component->m_Size = Vector3(0.0f, 0.0f, 0.0f);
        component->m_AnimationID = 0;
        component->m_AnimationPlayback = dmGameSystemDDF::PLAYBACK_NONE;
        component->m_AnimationFrameCount = 1;

        if (component->m_Resource->m_DDF->m_SizeMode == dmGameSystemDDF::SpriteDesc::SIZE_MODE_MANUAL || component->m_NumTextures == 0)
        {
            component->m_Size[0] = component->m_Resource->m_DDF->m_Size.getX();
            component->m_Size[1] = component->m_Resource->m_DDF->m_Size.getY();
        }

        if (component->m_NumTextures > 0)
        {
            PlayAnimation(component, resource->m_DefaultAnimation,
                    component->m_Resource->m_DDF->m_Offset, component->m_Resource->m_DDF->m_PlaybackRate);
        }

        *params.m_UserData = (uintptr_t)index;
        return dmGameObject::CREATE_RESULT_OK;
    }

    void* CompSpriteGetComponent(const dmGameObject::ComponentGetParams& params)
    {
        SpriteWorld* world = (SpriteWorld*)params.m_World;
        return (void*)&world->m_Components.Get(params.m_UserData);
    }

    dmGameObject::CreateResult CompSpriteDestroy(const dmGameObject::ComponentDestroyParams& params)
    {
        SpriteWorld* sprite_world = (SpriteWorld*)params.m_World;
        uint32_t index = *params.m_UserData;
        SpriteComponent* component = &sprite_world->m_Components.Get(index);
        dmResource::HFactory factory = dmGameObject::GetFactory(params.m_Instance);
        HComponentRenderConstants constants = GetRenderConstants(component);
        if (constants)
        {
            dmGameSystem::DestroyRenderConstants(constants);
        }

        DeleteOverrides(factory, component);

        FreeMaterialAttribute(sprite_world->m_DynamicVertexAttributePool, component->m_DynamicVertexAttributeIndex);

        sprite_world->m_Components.Free(index, true);
        return dmGameObject::CREATE_RESULT_OK;
    }

    static const DynamicAttributeInfo* GetSpriteAttributes(SpriteWorld* world, const SpriteComponent* component)
    {
        uint16_t index = component->m_DynamicVertexAttributeIndex;
        return index == INVALID_DYNAMIC_ATTRIBUTE_INDEX ? 0 : &world->m_DynamicVertexAttributePool.Get(index);
    }

    static Matrix4 GetSpriteWorldTransform(const SpriteComponent* component, bool sub_pixels)
    {
        Matrix4 world = *component->m_GameObjectWorld;
        if (!component->m_LocalTransformIsIdentity)
        {
            dmTransform::Transform transform = dmTransform::Transform(component->m_Position, component->m_Rotation, component->m_Scale);
            world = world * dmTransform::ToMatrix4(transform);
        }

        if (!sub_pixels)
        {
            Vector4 position = world.getCol3();
            position.setX((int) position.getX());
            position.setY((int) position.getY());
            world.setCol3(position);
        }

        return world;
    }

    static bool GetSender(SpriteComponent* component, dmMessage::URL* out_sender)
    {
        dmMessage::URL sender;
        sender.m_Socket = dmGameObject::GetMessageSocket(dmGameObject::GetCollection(component->m_Instance));
        if (dmMessage::IsSocketValid(sender.m_Socket))
        {
            dmGameObject::Result go_result = dmGameObject::GetComponentId(component->m_Instance, component->m_ComponentIndex, &sender.m_Fragment);
            if (go_result == dmGameObject::RESULT_OK)
            {
                sender.m_Path = dmGameObject::GetIdentifier(component->m_Instance);
                *out_sender = sender;
                return true;
            }
        }
        return false;
    }

    static void PostMessages(SpriteComponent* component)
    {
        const dmGameSystemDDF::Playback playback = (dmGameSystemDDF::Playback)component->m_AnimationPlayback;
        bool once = playback == dmGameSystemDDF::PLAYBACK_ONCE_FORWARD
                || playback == dmGameSystemDDF::PLAYBACK_ONCE_BACKWARD
                || playback == dmGameSystemDDF::PLAYBACK_ONCE_PINGPONG;
        // Stop once-animation and broadcast animation_done
        if (once && component->m_AnimTimer >= 1.0f)
        {
            component->m_IsPlaying = 0;
            if (component->m_Listener.m_Fragment != 0x0)
            {
                dmMessage::URL sender;
                if (!GetSender(component, &sender))
                {
                    dmLogError("Could not send animation_done from component. Has it been deleted?");
                    return;
                }

                // Should this check be handled by the comp_script.cpp?
                dmGameObject::HInstance listener_instance = dmGameObject::GetInstanceFromIdentifier(dmGameObject::GetCollection(component->m_Instance), component->m_Listener.m_Path);
                if (!listener_instance)
                {
                    dmLogError("Could not send animation_done to instance: %s:%s#%s", dmHashReverseSafe64(component->m_Listener.m_Socket), dmHashReverseSafe64(component->m_Listener.m_Path), dmHashReverseSafe64(component->m_Listener.m_Fragment));
                    return;
                }

                dmGameSystemDDF::AnimationDone message;
                message.m_CurrentTile = component->m_CurrentAnimationFrame + 1; // Engine has 0-based indices, scripts use 1-based
                message.m_Id = component->m_CurrentAnimation;

                // This is a 'done' callback, so we should tell the message system to remove the callback once it's been consumed
                dmGameObject::Result go_result = dmGameObject::PostDDF(&message, &sender, &component->m_Listener, component->m_FunctionRef, true);
                component->m_FunctionRef = 0;

                dmMessage::ResetURL(&component->m_Listener);
                if (go_result != dmGameObject::RESULT_OK)
                {
                    dmLogError("Could not send animation_done to listener. Has it been deleted?");
                }
            }
        }
    }


    static void Animate(SpriteComponent* component, float dt)
    {
        if (component->m_IsPlaying && component->m_AddedToUpdate)
        {
            // Animate
            component->m_AnimTimer += dt * component->m_AnimInvDuration * component->m_PlaybackRate;
            if (component->m_AnimTimer >= 1.0f)
            {
                switch (component->m_AnimationPlayback)
                {
                    case dmGameSystemDDF::PLAYBACK_ONCE_FORWARD:
                    case dmGameSystemDDF::PLAYBACK_ONCE_BACKWARD:
                    case dmGameSystemDDF::PLAYBACK_ONCE_PINGPONG:
                        component->m_AnimTimer = 1.0f;
                        break;
                    default:
                        component->m_AnimTimer -= floorf(component->m_AnimTimer);
                        break;
                }
            }
            component->m_DoTick = 1;
        }

        if (component->m_DoTick)
        {
            component->m_DoTick = 0;
            UpdateCurrentAnimationFrame(component);
        }
    }

    dmGameObject::CreateResult CompSpriteAddToUpdate(const dmGameObject::ComponentAddToUpdateParams& params)
    {
        SpriteWorld* sprite_world = (SpriteWorld*)params.m_World;
        uint32_t index = (uint32_t)*params.m_UserData;
        SpriteComponent* component = &sprite_world->m_Components.Get(index);
        component->m_AddedToUpdate = true;
        return dmGameObject::CREATE_RESULT_OK;
    }

    static void UpdateSpriteHashes(SpriteComponent* component)
    {
        HComponentRenderConstants constants = GetRenderConstants(component);
        if (component->m_ReHash || (constants && AreRenderConstantsUpdated(constants)))
        {
            ReHash(component);
        }

        if (component->m_AnimationReHash)
        {
            AnimationReHash(component);
        }
    }

    dmGameObject::UpdateResult CompSpriteUpdate(const dmGameObject::ComponentsUpdateParams& params, dmGameObject::ComponentsUpdateResult& update_result)
    {
        SpriteWorld* world = (SpriteWorld*)params.m_World;
        dmArray<SpriteComponent>& components = world->m_Components.GetRawObjects();
        for (uint32_t i = 0; i < components.Size(); ++i)
        {
            SpriteComponent* component = &components[i];
            if (!component->m_Enabled || !component->m_AddedToUpdate)
            {
                continue;
            }

            Animate(component, params.m_UpdateContext->m_DT);
            if (component->m_IsPlaying)
            {
                PostMessages(component);
            }
        }

        return dmGameObject::UPDATE_RESULT_OK;
    }

    static dmRender::RenderFrameResult CaptureSpriteBindings(const ComponentRenderCaptureParams& params, const SpriteComponent* component, SpriteRenderData* input)
    {
        // The sprite resource keeps the default material, atlases and DDF alive.
        dmRender::RenderFrameResult result = RetainComponentRenderResource(params, component->m_Resource);
        if (result != dmRender::RENDER_FRAME_OK)
        {
            return result;
        }

        input->m_Resource = component->m_Resource;
        // A reload can replace the sprite's default bindings during inline
        // script execution. Resolve those from the retained resource at draw time.
        const SpriteResourceOverrides* overrides = component->m_Overrides;
        input->m_MaterialOverride = overrides ? overrides->m_Material : 0;
        input->m_TextureOverrides = 0;
        input->m_NumTextureOverrides = 0;

        if (input->m_MaterialOverride)
        {
            result = RetainComponentRenderResource(params, overrides->m_Material);
            if (result != dmRender::RENDER_FRAME_OK)
            {
                return result;
            }
        }

        if (overrides && !overrides->m_Textures.Empty())
        {
            uint32_t table;
            void* data;
            result = dmRender::CopyRenderFrameTable(params.m_Frame, SPRITE_TABLE_TEXTURES, overrides->m_Textures.Size(),
                                                    sizeof(SpriteTexture), alignof(SpriteTexture), overrides->m_Textures.Begin(), &table, &data);
            if (result != dmRender::RENDER_FRAME_OK)
            {
                return result;
            }

            input->m_TextureOverrides = (const SpriteTexture*)data;
            input->m_NumTextureOverrides = overrides->m_Textures.Size();
            for (uint32_t i = 0; i < input->m_NumTextureOverrides; ++i)
            {
                TextureSetResource* texture_set = input->m_TextureOverrides[i].m_TextureSet;
                if (texture_set)
                {
                    result = RetainComponentRenderResource(params, texture_set);
                    if (result != dmRender::RENDER_FRAME_OK)
                    {
                        return result;
                    }
                }
            }
        }

        return dmRender::RENDER_FRAME_OK;
    }

    // Keep a small cache on the game thread for one capture. A batch hash is
    // only a lookup hint: the frame must own an exact copy of every value.
    struct SpriteConstantEntry
    {
        uint32_t                       m_Hash;
        dmRender::HNamedConstantBuffer m_Buffer;
    };

    struct SpriteConstantCache
    {
        SpriteConstantEntry m_Entries[64];
        uint32_t            m_BlockTable;
    };

    static bool MatchesSpriteConstants(HComponentRenderConstants constants, uint32_t count, dmRender::HNamedConstantBuffer buffer)
    {
        if (count != dmRender::GetNamedConstantCount(buffer))
        {
            return false;
        }

        for (uint32_t i = 0; i < count; ++i)
        {
            dmRender::HConstant constant = GetRenderConstant(constants, i);
            uint32_t num_values, num_copied;
            Vector4* values = dmRender::GetConstantValues(constant, &num_values);
            Vector4* copied;
            dmRenderDDF::MaterialDesc::ConstantType type;
            if (!dmRender::GetNamedConstant(buffer, dmRender::GetConstantName(constant), &copied, &num_copied, &type) ||
                type != dmRender::GetConstantType(constant) || num_values != num_copied ||
                memcmp(values, copied, num_values * sizeof(Vector4)) != 0)
            {
                return false;
            }
        }

        return true;
    }

    static dmRender::RenderFrameResult CaptureSpriteConstants(dmRender::HRenderFrameStorage frame, const SpriteComponent* component,
                                                              SpriteConstantCache& cache, dmRender::HNamedConstantBuffer* buffer)
    {
        HComponentRenderConstants constants = GetRenderConstants(component);
        uint32_t count = GetRenderConstantCount(constants);
        if (!count)
        {
            return dmRender::RENDER_FRAME_OK;
        }

        // Bound the search even if every sprite has different constants. On
        // eviction the old buffer remains valid for draws already captured.
        uint32_t hash = component->m_MixedHash;
        const uint32_t capacity = DM_ARRAY_SIZE(cache.m_Entries);
        SpriteConstantEntry* slot = &cache.m_Entries[hash % capacity];
        for (uint32_t i = 0; i < 8; ++i)
        {
            SpriteConstantEntry* entry = &cache.m_Entries[(hash + i) % capacity];
            if (!entry->m_Buffer)
            {
                slot = entry;
                break;
            }

            if (entry->m_Hash == hash && MatchesSpriteConstants(constants, count, entry->m_Buffer))
            {
                *buffer = entry->m_Buffer;
                return dmRender::RENDER_FRAME_OK;
            }
        }

        dmRender::RenderFrameResult result = dmRender::CopyRenderCommandConstants(frame, UpdateRenderConstantsNamedBuffer(constants), buffer, &cache.m_BlockTable);
        if (result == dmRender::RENDER_FRAME_OK)
        {
            slot->m_Hash = hash;
            slot->m_Buffer = *buffer;
        }

        return result;
    }

    static dmRender::RenderFrameResult CaptureSpriteDraw(const ComponentRenderCaptureParams& params, SpriteWorld* world,
                                                         const SpriteComponent* component, dmRender::HNamedConstantBuffer constants, SpriteRenderData* input)
    {
        input->m_Count = 1;
        input->m_Slice9 = component->m_Slice9;
        input->m_CurrentAnimation = component->m_CurrentAnimation;
        input->m_CurrentAnimationFrame = component->m_CurrentAnimationFrame;
        input->m_MixedHash = component->m_MixedHash;
        input->m_AnimationDataHash = component->m_AnimationDataHash;
        input->m_UseSlice9 = component->m_UseSlice9;
        input->m_Constants = constants;

        dmRender::RenderFrameResult result = CaptureSpriteBindings(params, component, input);
        if (result != dmRender::RENDER_FRAME_OK)
        {
            return result;
        }

        const DynamicAttributeInfo* attributes = GetSpriteAttributes(world, component);
        input->m_Attributes.m_NumInfos = attributes ? attributes->m_NumInfos : 0;
        input->m_Attributes.m_Infos = 0;
        if (input->m_Attributes.m_NumInfos)
        {
            uint32_t attribute_table;
            void* copied;
            result = dmRender::CopyRenderFrameTable(params.m_Frame, SPRITE_TABLE_ATTRIBUTES, attributes->m_NumInfos,
                                                    sizeof(DynamicAttributeInfo::Info), alignof(DynamicAttributeInfo::Info), attributes->m_Infos, &attribute_table, &copied);
            if (result != dmRender::RENDER_FRAME_OK)
            {
                return result;
            }

            input->m_Attributes.m_Infos = (DynamicAttributeInfo::Info*)copied;
        }

        return dmRender::RENDER_FRAME_OK;
    }

    // Material overrides also carry the sampler layout. Check every binding
    // before sharing, even for sprites with the same batch key.
    static bool MatchesSpriteBindings(const SpriteResourceOverrides* overrides, const SpriteRenderData* draw)
    {
        if (!overrides)
        {
            return !draw->m_MaterialOverride && !draw->m_NumTextureOverrides;
        }

        if (draw->m_MaterialOverride != overrides->m_Material || draw->m_NumTextureOverrides != overrides->m_Textures.Size())
        {
            return false;
        }

        for (uint32_t i = 0; i < draw->m_NumTextureOverrides; ++i)
        {
            const SpriteTexture& texture = overrides->m_Textures[i];
            if (texture.m_SamplerNameHash != draw->m_TextureOverrides[i].m_SamplerNameHash ||
                texture.m_TextureSet != draw->m_TextureOverrides[i].m_TextureSet)
            {
                return false;
            }
        }

        return true;
    }

    static bool CanShareSpriteDraw(const SpriteComponent* component, dmRender::HNamedConstantBuffer constants, const SpriteRenderData* draw)
    {
        return draw->m_Resource == component->m_Resource &&
               draw->m_CurrentAnimation == component->m_CurrentAnimation &&
               draw->m_CurrentAnimationFrame == component->m_CurrentAnimationFrame &&
               draw->m_MixedHash == component->m_MixedHash &&
               draw->m_Constants == constants &&
               draw->m_UseSlice9 == component->m_UseSlice9 &&
               (!draw->m_UseSlice9 || memcmp(&draw->m_Slice9, &component->m_Slice9, sizeof(Vector4)) == 0) &&
               MatchesSpriteBindings(component->m_Overrides, draw);
    }

    static dmRender::RenderFrameResult CaptureSprites(const ComponentRenderCaptureParams& params)
    {
        SpriteWorld* world = (SpriteWorld*)params.m_World;
        dmArray<SpriteComponent>& components = world->m_Components.GetRawObjects();
        if (components.Empty())
        {
            return dmRender::RENDER_FRAME_OK;
        }

        uint32_t transform_table;
        void* data;
        dmRender::RenderFrameResult result = dmRender::AllocateRenderFrameTable(params.m_Frame, SPRITE_TABLE_TRANSFORMS, components.Size(),
                                                                                sizeof(SpriteRenderTransform), alignof(SpriteRenderTransform), &transform_table, &data);
        if (result != dmRender::RENDER_FRAME_OK)
        {
            return result;
        }

        SpriteRenderTransform* transforms = (SpriteRenderTransform*)data;
        SpriteConstantCache constant_cache = {};
        constant_cache.m_BlockTable = UINT32_MAX;
        SpriteRenderData* draws = 0;
        SpriteRenderData* previous = 0;
        uint32_t draw_table = 0;
        uint32_t capacity = 0;
        uint32_t used = 0;
        uint32_t count = 0;
        for (uint32_t i = 0; i < components.Size(); ++i)
        {
            SpriteComponent* component = &components[i];
            if (!component->m_Enabled || !component->m_AddedToUpdate)
            {
                continue;
            }

            UpdateSpriteHashes(component);
            SpriteRenderTransform& transform = transforms[count++];
            transform.m_World = GetSpriteWorldTransform(component, world->m_Subpixels);
            transform.m_Width = component->m_Size.getX();
            transform.m_Height = component->m_Size.getY();
            transform.m_RenderOrder = component->m_RenderOrder;
            transform.m_FlipHorizontal = component->m_FlipHorizontal;
            transform.m_FlipVertical = component->m_FlipVertical;

            dmRender::HNamedConstantBuffer constants = 0;
            if (component->m_RenderConstants)
            {
                result = CaptureSpriteConstants(params.m_Frame, component, constant_cache, &constants);
                if (result != dmRender::RENDER_FRAME_OK)
                {
                    return result;
                }
            }

            bool share = component->m_DynamicVertexAttributeIndex == INVALID_DYNAMIC_ATTRIBUTE_INDEX;
            if (share && previous && CanShareSpriteDraw(component, constants, previous))
            {
                ++previous->m_Count;
                continue;
            }

            // A whole collection can share one draw. Allocate additional draws
            // in blocks to avoid one frame allocation per distinct sprite.
            if (used == capacity)
            {
                capacity = draws ? dmMath::Min(64u, components.Size() - i) : 1;
                result = dmRender::AllocateRenderFrameTable(params.m_Frame, SPRITE_TABLE_DRAWS, capacity,
                                                            sizeof(SpriteRenderData), alignof(SpriteRenderData), &draw_table, &data);
                if (result != dmRender::RENDER_FRAME_OK)
                {
                    return result;
                }

                draws = (SpriteRenderData*)data;
                used = 0;
            }

            SpriteRenderData* draw = &draws[used++];
            result = CaptureSpriteDraw(params, world, component, constants, draw);
            if (result != dmRender::RENDER_FRAME_OK)
            {
                return result;
            }

            previous = share ? draw : 0;
        }

        if (used < capacity)
        {
            result = dmRender::TrimRenderFrameTable(params.m_Frame, draw_table, used);
            if (result != dmRender::RENDER_FRAME_OK)
            {
                return result;
            }
        }

        if (count)
        {
            ReserveComponentRenderDispatch(params);
        }

        return dmRender::TrimRenderFrameTable(params.m_Frame, transform_table, count);
    }

    void GetSpriteRenderType(const SpriteContext& context, ComponentRenderType* type)
    {
        type->m_Capture = CaptureSprites;
        type->m_RenderContext = context.m_RenderContext;
        GetSpriteRenderCallbacks(&type->m_RenderCallbacks);
    }

    static bool CompSpriteGetConstantCallback(void* user_data, dmhash_t name_hash, dmRender::Constant** out_constant)
    {
        SpriteComponent* component = (SpriteComponent*)user_data;

        HComponentRenderConstants constants = GetRenderConstants(component);
        if (!constants)
            return false;
        return GetRenderConstant(constants, name_hash, out_constant);
    }

    static void CompSpriteSetConstantCallback(void* user_data, dmhash_t name_hash, int32_t value_index, uint32_t* element_index, const dmGameObject::PropertyVar& var)
    {
        SpriteComponent* component = (SpriteComponent*)user_data;
        if (!component->m_RenderConstants)
        {
            component->m_RenderConstants = dmGameSystem::CreateRenderConstants();
        }
        dmGameSystem::SetRenderConstant(component->m_RenderConstants, GetComponentMaterial(component), name_hash, value_index, element_index, var);
        component->m_ReHash = 1;
    }

    static bool CompSpriteGetMaterialAttributeCallback(void* user_data, dmhash_t name_hash, const dmGraphics::VertexAttribute** attribute)
    {
        SpriteComponent* component                                    = (SpriteComponent*) user_data;
        const dmGraphics::VertexAttribute* sprite_resource_attributes = component->m_Resource->m_DDF->m_Attributes.m_Data;
        const uint32_t sprite_resource_attribute_count                = component->m_Resource->m_DDF->m_Attributes.m_Count;

        int sprite_attribute_index = FindAttributeIndex(sprite_resource_attributes, sprite_resource_attribute_count, name_hash);
        if (sprite_attribute_index >= 0)
        {
            *attribute = &sprite_resource_attributes[sprite_attribute_index];
            return true;
        }
        return false;
    }

    static void SetCursor(SpriteComponent* component, float cursor)
    {
        const dmGameSystemDDF::Playback playback = (dmGameSystemDDF::Playback)component->m_AnimationPlayback;
        cursor = dmMath::Clamp(cursor, 0.0f, 1.0f);
        if (playback == dmGameSystemDDF::PLAYBACK_ONCE_PINGPONG 
            || playback == dmGameSystemDDF::PLAYBACK_LOOP_PINGPONG)
        {
            cursor /= 2.0f;
        }
        else if (playback == dmGameSystemDDF::PLAYBACK_ONCE_BACKWARD 
            || playback == dmGameSystemDDF::PLAYBACK_LOOP_BACKWARD)
        {
            cursor = 1.0f - cursor;
        }

        component->m_AnimTimer = cursor;
        component->m_DoTick = 1;
    }

    static float GetCursor(SpriteComponent* component)
    {
        float cursor = component->m_AnimTimer;
        const dmGameSystemDDF::Playback playback = (dmGameSystemDDF::Playback)component->m_AnimationPlayback;

        if (playback == dmGameSystemDDF::PLAYBACK_ONCE_BACKWARD 
            || playback == dmGameSystemDDF::PLAYBACK_LOOP_BACKWARD)
        {
            cursor = 1.0f - cursor;
        }
        else if (playback == dmGameSystemDDF::PLAYBACK_ONCE_PINGPONG 
            || playback == dmGameSystemDDF::PLAYBACK_LOOP_PINGPONG)
        {
            cursor *= 2.0f;
            if (cursor > 1.0f)
            {
                cursor = 2.0f - cursor;
            }
        }
        return cursor;
    }

    static void SetPlaybackRate(SpriteComponent* component, float playback_rate)
    {
        component->m_PlaybackRate = playback_rate;
    }

    static float GetPlaybackRate(SpriteComponent* component)
    {
        return component->m_PlaybackRate;
    }

    static inline float GetAnimationFrameCount(SpriteComponent* component)
    {
        return component->m_AnimationFrameCount;
    }

    dmGameObject::UpdateResult CompSpriteOnMessage(const dmGameObject::ComponentOnMessageParams& params)
    {
        SpriteWorld* sprite_world = (SpriteWorld*)params.m_World;
        SpriteComponent* component = &sprite_world->m_Components.Get(*params.m_UserData);
        const dmhash_t message_id = params.m_Message->m_Id;
        if (message_id == dmGameObjectDDF::Enable::m_DDFDescriptor->m_NameHash)
        {
            component->m_Enabled = 1;
        }
        else if (message_id == dmGameObjectDDF::Disable::m_DDFDescriptor->m_NameHash)
        {
            component->m_Enabled = 0;
        }
        else if (params.m_Message->m_Descriptor != 0x0)
        {
            if (message_id == dmGameSystemDDF::PlayAnimation::m_DDFDescriptor->m_NameHash)
            {
                dmGameSystemDDF::PlayAnimation* ddf = (dmGameSystemDDF::PlayAnimation*)params.m_Message->m_Data;
                if (PlayAnimation(component, ddf->m_Id, ddf->m_Offset, ddf->m_PlaybackRate))
                {
                    // Remove the currently assigned callback by sending an unref message
                    if (component->m_FunctionRef)
                    {
                        dmMessage::URL sender = {};
                        GetSender(component, &sender);
                        dmGameObject::PostScriptUnrefMessage(&sender, &component->m_Listener, component->m_FunctionRef);
                    }
                    component->m_Listener = params.m_Message->m_Sender;
                    component->m_FunctionRef = params.m_Message->m_UserData2;
                }
            }
            else if (message_id == dmGameSystemDDF::SetFlipHorizontal::m_DDFDescriptor->m_NameHash)
            {
                dmGameSystemDDF::SetFlipHorizontal* ddf = (dmGameSystemDDF::SetFlipHorizontal*)params.m_Message->m_Data;
                component->m_FlipHorizontal = ddf->m_Flip != 0 ? 1 : 0;
            }
            else if (message_id == dmGameSystemDDF::SetFlipVertical::m_DDFDescriptor->m_NameHash)
            {
                dmGameSystemDDF::SetFlipVertical* ddf = (dmGameSystemDDF::SetFlipVertical*)params.m_Message->m_Data;
                component->m_FlipVertical = ddf->m_Flip != 0 ? 1 : 0;
            }
            else if (message_id == dmGameSystemDDF::ResetConstant::m_DDFDescriptor->m_NameHash)
            {
                dmGameSystemDDF::ResetConstant* ddf = (dmGameSystemDDF::ResetConstant*)params.m_Message->m_Data;
                if (component->m_RenderConstants && dmGameSystem::ClearRenderConstant(component->m_RenderConstants, ddf->m_NameHash))
                {
                    component->m_ReHash = 1;
                }
            }
            else if (message_id == dmGameSystemDDF::SetScale::m_DDFDescriptor->m_NameHash)
            {
                dmGameSystemDDF::SetScale* ddf = (dmGameSystemDDF::SetScale*)params.m_Message->m_Data;
                SetSpriteScale(component, ddf->m_Scale);
            }
        }

        return dmGameObject::UPDATE_RESULT_OK;
    }

    void CompSpriteOnReload(const dmGameObject::ComponentOnReloadParams& params)
    {
        SpriteWorld* sprite_world = (SpriteWorld*)params.m_World;
        SpriteComponent* component = &sprite_world->m_Components.Get(*params.m_UserData);
        if (component->m_IsPlaying)
        {
            PlayAnimation(component, component->m_CurrentAnimation, component->m_AnimTimer, component->m_PlaybackRate);
        }
    }

    dmGameObject::PropertyResult CompSpriteGetProperty(const dmGameObject::ComponentGetPropertyParams& params, dmGameObject::PropertyDesc& out_value)
    {
        SpriteWorld* sprite_world = (SpriteWorld*)params.m_World;
        SpriteComponent* component = &sprite_world->m_Components.Get(*params.m_UserData);
        dmhash_t get_property = params.m_PropertyId;

        if (IsReferencingProperty(SPRITE_PROP_SCALE, get_property))
        {
            return GetProperty(out_value, get_property, component->m_Scale, SPRITE_PROP_SCALE);
        }
        else if (IsReferencingProperty(SPRITE_PROP_SIZE, get_property))
        {
            return GetProperty(out_value, get_property, component->m_Size, SPRITE_PROP_SIZE);
        }
        else if (IsReferencingProperty(SPRITE_PROP_SLICE, get_property))
        {
            return GetProperty(out_value, get_property, component->m_Slice9, SPRITE_PROP_SLICE);
        }
        else if (get_property == SPRITE_PROP_CURSOR)
        {
            out_value.m_Variant = dmGameObject::PropertyVar(GetCursor(component));
            return dmGameObject::PROPERTY_RESULT_OK;
        }
        else if (get_property == SPRITE_PROP_PLAYBACK_RATE)
        {
            out_value.m_Variant = dmGameObject::PropertyVar(GetPlaybackRate(component));
            return dmGameObject::PROPERTY_RESULT_OK;
        }
        else if (get_property == PROP_MATERIAL)
        {
            return GetResourceProperty(dmGameObject::GetFactory(params.m_Instance), GetMaterialResource(component), out_value);
        }
        else if (get_property == PROP_IMAGE)
        {
            TextureSetResource* texture_set = 0;

            dmhash_t key = 0;
            if (GetPropertyOptionsKey(params.m_Options, 0, &key) == dmGameObject::PROPERTY_RESULT_OK)
            {
                out_value.m_ValueType = dmGameObject::PROP_VALUE_HASHTABLE;
                texture_set = GetTextureSetByHash(component, key);
            }
            if (!texture_set)
            {
                texture_set = GetFirstTextureSet(component);
            }
            if (!texture_set)
            {
                return dmGameObject::PROPERTY_RESULT_RESOURCE_NOT_FOUND;
            }
            return GetResourceProperty(dmGameObject::GetFactory(params.m_Instance), texture_set, out_value);
        }
        else if (get_property == PROP_TEXTURE[0])
        {
            TextureSetResource* texture_set = GetFirstTextureSet(component);
            if (!texture_set)
                return dmGameObject::PROPERTY_RESULT_RESOURCE_NOT_FOUND;
            return GetResourceProperty(dmGameObject::GetFactory(params.m_Instance), texture_set->m_Texture, out_value);
        }
        else if (get_property == PROP_ANIMATION)
        {
            out_value.m_Variant = dmGameObject::PropertyVar(component->m_CurrentAnimation);
            return dmGameObject::PROPERTY_RESULT_OK;
        }
        else if (get_property == SPRITE_PROP_FRAME_COUNT)
        {
            out_value.m_Variant = dmGameObject::PropertyVar(GetAnimationFrameCount(component));
            return dmGameObject::PROPERTY_RESULT_OK;
        }

        int32_t value_index = 0;
        GetPropertyOptionsIndex(params.m_Options, 0, &value_index);
        dmRender::HMaterial material = GetComponentMaterial(component);
        if (GetMaterialConstant(material, get_property, value_index, out_value, false, CompSpriteGetConstantCallback, component) == dmGameObject::PROPERTY_RESULT_OK)
        {
            return dmGameObject::PROPERTY_RESULT_OK;
        }

        return GetMaterialAttribute(sprite_world->m_DynamicVertexAttributePool, component->m_DynamicVertexAttributeIndex, material, get_property, out_value, CompSpriteGetMaterialAttributeCallback, component);
    }

    dmGameObject::PropertyResult CompSpriteSetProperty(const dmGameObject::ComponentSetPropertyParams& params)
    {
        SpriteWorld* sprite_world = (SpriteWorld*)params.m_World;
        SpriteComponent* component = &sprite_world->m_Components.Get(*params.m_UserData);
        dmhash_t set_property = params.m_PropertyId;

        if (IsReferencingProperty(SPRITE_PROP_SCALE, set_property))
        {
            Vector3 scale = component->m_Scale;
            dmGameObject::PropertyResult result = SetProperty(set_property, params.m_Value, scale, SPRITE_PROP_SCALE);
            if (result == dmGameObject::PROPERTY_RESULT_OK)
            {
                SetSpriteScale(component, scale);
            }

            return result;
        }
        else if (IsReferencingProperty(SPRITE_PROP_SIZE, set_property))
        {
            if (component->m_Resource->m_DDF->m_SizeMode == dmGameSystemDDF::SpriteDesc::SIZE_MODE_AUTO)
            {
                return dmGameObject::PROPERTY_RESULT_UNSUPPORTED_OPERATION;
            }
            return SetProperty(set_property, params.m_Value, component->m_Size, SPRITE_PROP_SIZE);
        }
        else if (IsReferencingProperty(SPRITE_PROP_SLICE, set_property))
        {
            if (component->m_Resource->m_DDF->m_SizeMode == dmGameSystemDDF::SpriteDesc::SIZE_MODE_AUTO)
            {
                return dmGameObject::PROPERTY_RESULT_UNSUPPORTED_OPERATION;
            }

            dmGameObject::PropertyResult result = SetProperty(set_property, params.m_Value, component->m_Slice9, SPRITE_PROP_SLICE);
            if (dmGameObject::PROPERTY_RESULT_OK == result)
            {
                component->m_UseSlice9 = sum(component->m_Slice9) != 0;
            }
            return result;
        }
        else if (params.m_PropertyId == SPRITE_PROP_CURSOR)
        {
            if (params.m_Value.m_Type != dmGameObject::PROPERTY_TYPE_NUMBER)
                return dmGameObject::PROPERTY_RESULT_TYPE_MISMATCH;

            SetCursor(component, params.m_Value.m_Number);
            return dmGameObject::PROPERTY_RESULT_OK;
        }
        else if (params.m_PropertyId == SPRITE_PROP_PLAYBACK_RATE)
        {
            if (params.m_Value.m_Type != dmGameObject::PROPERTY_TYPE_NUMBER)
                return dmGameObject::PROPERTY_RESULT_TYPE_MISMATCH;

            SetPlaybackRate(component, params.m_Value.m_Number);
            return dmGameObject::PROPERTY_RESULT_OK;
        }
        else if (set_property == PROP_MATERIAL)
        {
            dmGameObject::PropertyResult res = AddOverrideMaterial(dmGameObject::GetFactory(params.m_Instance), component, params.m_Value.m_Hash);
            component->m_ReHash |= res == dmGameObject::PROPERTY_RESULT_OK;
            return res;
        }
        else if (set_property == PROP_IMAGE)
        {
            dmhash_t sampler_name_hash = 0;
            GetPropertyOptionsKey(params.m_Options, 0, &sampler_name_hash);

            dmGameObject::PropertyResult res = AddOverrideTextureSet(dmGameObject::GetFactory(params.m_Instance), component, sampler_name_hash, params.m_Value.m_Hash);
            component->m_ReHash |= res == dmGameObject::PROPERTY_RESULT_OK;

            // Since the animation referred to the old texture, we need to update it
            if (res == dmGameObject::PROPERTY_RESULT_OK)
            {
                TextureSetResource* texture_set = GetFirstTextureSet(component);
                dmhash_t current_animation = component->m_CurrentAnimation;
                if (GetCurrentOrFirstAnimation(texture_set, current_animation, &current_animation))
                {
                    PlayAnimation(component, current_animation, GetCursor(component), component->m_PlaybackRate);
                }
                else
                {
                    ClearCurrentAnimation(component);
                }
            }
            return res;
        }
        else if ((set_property == SPRITE_PROP_FRAME_COUNT) || (set_property == PROP_ANIMATION))
        {
            return dmGameObject::PROPERTY_RESULT_READ_ONLY;
        }

        int32_t value_index = 0;
        GetPropertyOptionsIndex(params.m_Options, 0, &value_index);

        dmRender::HMaterial material = GetComponentMaterial(component);
        dmGameObject::PropertyResult res = SetMaterialConstant(material, params.m_PropertyId, params.m_Value, value_index, CompSpriteSetConstantCallback, component);

        // Only check attributes if the constant property was not found
        if (res == dmGameObject::PROPERTY_RESULT_NOT_FOUND)
        {
            return SetMaterialAttribute(sprite_world->m_DynamicVertexAttributePool, &component->m_DynamicVertexAttributeIndex, material, set_property, params.m_Value, CompSpriteGetMaterialAttributeCallback, component, 0);
        }
        return res;
    }

    static bool CompSpriteIterPropertiesGetNext(dmGameObject::SceneNodePropertyIterator* pit)
    {
        SpriteWorld* sprite_world = (SpriteWorld*)pit->m_Node->m_ComponentWorld;
        SpriteComponent* component = &sprite_world->m_Components.Get(pit->m_Node->m_Component);

        uint64_t index = pit->m_Next++;

        const char* property_names[] = {
            "position",
            "rotation",
            "scale",
            "size",
        };

        uint32_t num_properties = DM_ARRAY_SIZE(property_names);
        if (index < 4)
        {
            int num_elements = 3;
            Vector4 value;
            switch(index)
            {
            case 0: value = Vector4(component->m_Position); break;
            case 1: value = Vector4(component->m_Rotation); num_elements = 4; break;
            case 2: value = Vector4(component->m_Scale); break;
            case 3: value = Vector4(component->m_Size); break;
            }

            pit->m_Property.m_NameHash = dmHashString64(property_names[index]);
            pit->m_Property.m_Type = num_elements == 3 ? dmGameObject::SCENE_NODE_PROPERTY_TYPE_VECTOR3 : dmGameObject::SCENE_NODE_PROPERTY_TYPE_VECTOR4;
            pit->m_Property.m_Value.m_V4[0] = value.getX();
            pit->m_Property.m_Value.m_V4[1] = value.getY();
            pit->m_Property.m_Value.m_V4[2] = value.getZ();
            pit->m_Property.m_Value.m_V4[3] = value.getW();

            return true;
        }

        index -= num_properties;

        const char* world_property_names[] = {
            "world_position",
            "world_rotation",
            "world_scale",
            "world_size",
        };

        uint32_t num_world_properties = DM_ARRAY_SIZE(world_property_names);
        if (index < num_world_properties)
        {
            dmGameObject::SceneNodePropertyType type = dmGameObject::SCENE_NODE_PROPERTY_TYPE_VECTOR3;
            Vector4 value;
            switch(index)
            {
                case 0:
                    value = Vector4(GetSpriteWorldTransform(component, sprite_world->m_Subpixels).getTranslation());
                    break;
                case 1:
                    value = Vector4(dmTransform::ToTransform(GetSpriteWorldTransform(component, sprite_world->m_Subpixels)).GetRotation());
                    type = dmGameObject::SCENE_NODE_PROPERTY_TYPE_VECTOR4;
                    break;
                case 2:
                {
                    Vector3 parent_scale = dmTransform::ToTransform(*component->m_GameObjectWorld).GetScale();
                    Vector3 world_scale = dmVMath::MulPerElem(parent_scale, component->m_Scale);
                    value = Vector4(world_scale);
                    break;
                }
                case 3:
                    // world_size: size is not in the matrix, return component size * scale
                    value = Vector4(dmVMath::MulPerElem(component->m_Size, component->m_Scale));
                    value.setZ(1.0f);
                    break;
                default: return false;
            }

            pit->m_Property.m_Type = type;
            pit->m_Property.m_NameHash = dmHashString64(world_property_names[index]);
            pit->m_Property.m_Value.m_V4[0] = value.getX();
            pit->m_Property.m_Value.m_V4[1] = value.getY();
            pit->m_Property.m_Value.m_V4[2] = value.getZ();
            pit->m_Property.m_Value.m_V4[3] = value.getW();
            return true;
        }
        index -= num_world_properties;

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

    void CompSpriteIterProperties(dmGameObject::SceneNodePropertyIterator* pit, dmGameObject::SceneNode* node)
    {
        assert(node->m_Type == dmGameObject::SCENE_NODE_TYPE_COMPONENT);
        assert(node->m_ComponentType != 0);
        pit->m_Node = node;
        pit->m_Next = 0;
        pit->m_FnIterateNext = CompSpriteIterPropertiesGetNext;
    }

    static void ResourceReloadedCallback(const dmResource::ResourceReloadedParams* params)
    {
        dmhash_t name_hash = ResourceTypeGetNameHash(params->m_Type);
        static const dmhash_t sprite_ext_hash = dmHashString64("spritec");
        if (name_hash != TEXTURE_SET_EXT_HASH && name_hash != MATERIAL_EXT_HASH && name_hash != sprite_ext_hash)
        {
            return;
        }
        SpriteWorld* sprite_world = (SpriteWorld*) params->m_UserData;
        dmArray<SpriteComponent>& components = sprite_world->m_Components.GetRawObjects();
        uint32_t component_count = components.Size();

        const void* resource = dmResource::GetResource(params->m_Resource);
        for (uint32_t i = 0; i < component_count; ++i)
        {
            SpriteComponent* component = &components[i];
            if (component->m_Resource != 0x0)
            {
                if (GetMaterialResource(component) == resource || component->m_Resource == resource)
                {
                    component->m_NumTextures = component->m_Resource->m_NumTextures;
                    component->m_ReHash = 1;
                    continue;
                }
                if (name_hash != TEXTURE_SET_EXT_HASH)
                    continue;
                uint32_t num_textures = component->m_NumTextures;
                for (uint32_t texture_idx = 0; texture_idx < num_textures; ++texture_idx)
                {
                    uintptr_t texture = (uintptr_t)GetTextureSetByIndex(component, texture_idx);
                    if (texture == (uintptr_t) resource)
                    {
                        component->m_ReHash = 1;
                        break;
                    }
                }
            }
        }
    }

    // For tests
    const void* GetSpriteOrderScratch(void* sprite_world, uint32_t* capacity)
    {
        SpriteWorld* world = (SpriteWorld*)sprite_world;
        *capacity = world->m_OrderScratch.Capacity();
        return world->m_OrderScratch.Begin();
    }

    void GetSpriteWorldDynamicAttributePool(void* sprite_world, DynamicAttributePool** pool_out)
    {
        *pool_out = &((SpriteWorld*) sprite_world)->m_DynamicVertexAttributePool;
    }

    void GetSpriteComponentScale(void* sprite_component, dmVMath::Vector3* scale_out)
    {
        SpriteComponent* comp = (SpriteComponent*) sprite_component;
        *scale_out = comp->m_Scale;
    }

    uint16_t GetSpriteComponentAnimationIndex(void* sprite_component)
    {
        SpriteComponent* comp = (SpriteComponent*) sprite_component;
        return comp->m_AnimationID;
    }
}
