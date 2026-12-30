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

#include <dlib/array.h>
#include <dlib/hash.h>
#include <dlib/log.h>
#include <dlib/opaque_handle_container.h>
#include <gameobject/script.h>

#include "gamesys.h"
#include "../gamesys_private.h"
#include "../components/comp_model.h"
#include "../resources/res_model.h"
#include "../resources/res_skeleton.h"
#include "../resources/res_rig_scene.h"

#include <gamesys/gamesys_ddf.h>
#include <gamesys/model_ddf.h>
#include <extension/extension.hpp>
#include <dmsdk/gamesys/script.h>
#include <rig/rig.h>
#include <math.h>
#include <limits.h>

extern "C"
{
#include <lua/lauxlib.h>
#include <lua/lualib.h>
}

#define MODEL_MODULE_NAME "model"

namespace dmGameSystem
{
    /*# Model API documentation
     *
     * Functions and messages for interacting with model components.
     *
     * @document
     * @name Model
     * @namespace model
     * @language Lua
     */

    /*# Model animation playback properties
     * @struct
     * @name model.play_properties
     * @member blend_duration? [type:number] duration of a linear blend from the current animation
     * @member source? [type:string|hash|url] source model for the first [ref:model.play_channel_anim] call only
     * @member offset? [type:number] normalized initial animation cursor
     * @member layer? [type:number] animation layer returned by [ref:model.animation_layer]; omit to play on the base layer
     * @member playback_rate? [type:number] positive animation playback rate
     */

    /*# Model animation layer options
     * @struct
     * @name model.animation_layer_options
     * @member order [type:integer] positive evaluation order; names and orders must be unique among layers on a model
     * @member weight? [type:number] influence in [0, 1], defaults to 1; a zero-weight layer still advances and completes
     * @member bones? [type:(string|hash)[]] bone names whose subtrees are selected; omit or pass an empty array to select all bones; names must exist on each target model
     */

    /*# Model animation cancellation options
     * @struct
     * @name model.cancel_options
     * @member layer? [type:number] handle returned by [ref:model.animation_layer]; omit to cancel all animation
     */

    /*# Channel playback property options
     * @struct
     * @name model.channel_options
     * @member layer? [type:number|string|hash] shared layer handle or name. The name remains valid after destroying the handle.
     */

    /*# Axis-aligned bounding box
     * @struct
     * @name model.aabb
     * @member min [type:vector3] minimum local-space bounds
     * @member max [type:vector3] maximum local-space bounds
     */

    /*# [type:number] model cursor
     *
     * The normalized animation cursor. The type of the property is number.
     * Pass `{ key = hash("layer_name") }` in the [ref:go.get]
     * options to address a layer on this model. Omit the key to address base playback.
     * The name remains usable while the model retains the layer, even after its handle is destroyed.
     *
     * [icon:attention] Please note that model events may not fire as expected when the cursor is manipulated directly.
     *
     * [ref:go.set] accepts the same selector. Changes affect only this model's layer playback.
     *
     * @name cursor
     * @property
     *
     * @examples
     *
     * How to read and change a layer's cursor by name:
     *
     * ```lua
     * local cursor = go.get("#model", "cursor", { key = hash("upper_body") })
     * go.set("#model", "cursor", cursor, { key = hash("upper_body") })
     * ```
     *
     * How to get the normalized cursor value:
     *
     * ```lua
     * function init(self)
     *   -- Get the cursor value on component "model"
     *   cursor = go.get("#model", "cursor")
     * end
     * ```
     *
     * How to animate the cursor from 0.0 to 1.0 using linear easing for 2.0 seconds:
     *
     * ```lua
     * function init(self)
     *   -- Get the current value on component "model"
     *   go.set("#model", "cursor", 0.0)
     *   -- Animate the cursor value
     *   go.animate("#model", "cursor", go.PLAYBACK_LOOP_FORWARD, 1.0, go.EASING_LINEAR, 2)
     * end
     * ```
     */

    /*# [type:number] model playback_rate
     *
     * The animation playback rate. A multiplier to the animation playback rate. The type of the property is number.
     * Pass `{ key = hash("layer_name") }` in the [ref:go.get]
     * options to address a layer on this model. Omit the key to address base playback.
     * The name remains usable while the model retains the layer, even after its handle is destroyed.
     *
     * [ref:go.set] accepts the same selector. Changes affect only this model's layer playback.
     *
     * @name playback_rate
     * @property
     *
     * @examples
     *
     * How to set the playback_rate on component "model" to play at double the current speed:
     *
     * ```lua
     * function init(self)
     *   -- Get the current value on component "model"
     *   playback_rate = go.get("#model", "playback_rate")
     *   -- Set the playback_rate to double the previous value.
     *   go.set("#model", "playback_rate", playback_rate * 2)
     * end
     * ```
     *
     * The playback_rate is a non-negative number, a negative value will be clamped to 0.
     */

     /*# [type:hash] model animation
     *
     * The current animation set on the component. The type of the property is hash.
     * Pass `{ key = hash("layer_name") }` in the [ref:go.get]
     * options to address a layer on this model. Omit the key to address base playback.
     * The name remains usable while the model retains the layer, even after its handle is destroyed.
     *
     * This property is read-only; use [ref:model.play_anim] to change the animation.
     *
     * @name animation
     * @property
     *
     * @examples
     *
     * How to read the current animation from a model component:
     *
     * ```lua
     * function init(self)
     *   -- Get the current animation on component "model"
     *   local animation = go.get("#model", "animation")
     *   if animation == hash("run_left") then
     *     -- Running left. Do something...
     *   end
     * end
     * ```
     */

    /*# [type:hash] model textureN where N is 0-7
     *
     * The texture hash id of the model. Used for getting/setting model texture for unit 0-7
     *
     * @name textureN
     * @property
     *
     * @examples
     *
     * How to set texture using a script property (see [ref:resource.texture]):
     *
     * ```lua
     * go.property("my_texture", texture("/texture.png"))
     * function init(self)
     *   go.set("#model", "texture0", self.my_texture)
     * end
     * ```
     *
     * See [ref:resource.set_texture] for an example on how to set the texture of an atlas.
     */

    struct ModelScriptContext
    {
        dmOpaqueHandleContainer<dmRig::AnimationLayer> m_AnimationLayers;
    };

    // Keep the handle version sequence across module finalization and reinitialization.
    static ModelScriptContext g_ModelScriptContext;

    static dmRig::HAnimationLayer CheckAnimationLayer(lua_State* L, int index)
    {
        luaL_checktype(L, index, LUA_TNUMBER);
        lua_Number value = lua_tonumber(L, index);
        if (!isfinite(value) || value < 1 || value >= INVALID_OPAQUE_HANDLE || floor(value) != value)
        {
            return (dmRig::HAnimationLayer)(uintptr_t)luaL_error(L, "invalid animation layer handle: %f", value);
        }
        HOpaqueHandle handle = (HOpaqueHandle)value;
        dmRig::HAnimationLayer layer = g_ModelScriptContext.m_AnimationLayers.Get(handle);
        if (!layer)
        {
            return (dmRig::HAnimationLayer)(uintptr_t)luaL_error(L, "animation layer handle %f is destroyed or invalid", value);
        }
        return layer;
    }

    /*# destroy an animation layer definition
     * Invalidates a handle returned by [ref:model.animation_layer]. Further use of the
     * handle, including another destroy, raises an error. Existing animations continue
     * and keep the definition alive until cancelled or their model is destroyed/reloaded.
     * Once-mode animations retain their final pose. Cancel individual layers before
     * destroying their handle if their contribution should be removed immediately.
     * Remaining definitions are released when the script context is finalized.
     *
     * @name model.destroy_animation_layer
     * @param layer_id [type:number] opaque animation layer handle
     */
    static int LuaModelComp_DestroyAnimationLayer(lua_State* L)
    {
        DM_LUA_STACK_CHECK(L, 0);
        dmRig::HAnimationLayer layer = CheckAnimationLayer(L, 1);
        HOpaqueHandle handle = (HOpaqueHandle)lua_tonumber(L, 1);
        g_ModelScriptContext.m_AnimationLayers.Release(handle);
        dmRig::ReleaseAnimationLayer(layer);
        return 0;
    }

    /*# create a reusable animation layer
     * Creates an immutable layer definition, independent of any model component.
     * Reuse the returned handle in the `layer` property of [ref:model.play_anim].
     * Each model keeps its own playback cursor, crossfade and completion callback.
     * Release the definition with [ref:model.destroy_animation_layer] when it is no longer
     * needed. Storing or discarding the numeric handle does not affect its lifetime.
     * Destroying a handle prevents reuse but leaves existing playback undisturbed.
     *
     * The base animation is evaluated first, followed by layers in increasing order.
     * Layers override the pose beneath them with their weight; weights are not normalized.
     * Masks select local bone transforms, including descendants of each listed bone.
     * Bones still inherit movement from their parents. Missing animation channels use
     * the skeleton's rest transforms. Additional layers only affect skeletal animation.
     *
     * @name model.animation_layer
     * @param name [type:string|hash] non-empty layer name
     * @param options [type:model.animation_layer_options] layer configuration, copied at creation
     *
     * @return layer_id [type:number] opaque layer handle
     * @examples
     * ```lua
     * local upper_body = model.animation_layer("upper_body", {
     *     order = 1, weight = 0.8, bones = { "spine" }
     * })
     * function init(self)
     *     model.play_anim("#model", "run", go.PLAYBACK_LOOP_FORWARD)
     *     model.play_anim("#model", "wave", go.PLAYBACK_ONCE_FORWARD, { layer = upper_body })
     * end
     * ```
     */
    static int LuaModelComp_AnimationLayer(lua_State* L)
    {
        DM_LUA_STACK_CHECK(L, 1);
        dmhash_t name = dmScript::CheckHashOrString(L, 1);
        if (name == dmHashString64(""))
        {
            return luaL_error(L, "animation layer name must be non-empty");
        }

        luaL_checktype(L, 2, LUA_TTABLE);
        lua_getfield(L, 2, "order");
        lua_Number order = luaL_checknumber(L, -1);
        if (!isfinite(order) || order < 1 || order > INT_MAX || floor(order) != order)
        {
            return luaL_error(L, "animation layer order must be a positive 32-bit integer");
        }

        lua_pop(L, 1);

        lua_getfield(L, 2, "weight");
        lua_Number weight = lua_isnil(L, -1) ? 1.0 : luaL_checknumber(L, -1);
        if (!isfinite(weight) || weight < 0 || weight > 1)
        {
            return luaL_error(L, "animation layer weight must be in [0, 1]");
        }
        lua_pop(L, 1);

        lua_getfield(L, 2, "bones");
        uint32_t bone_count = 0;
        if (!lua_isnil(L, -1))
        {
            luaL_checktype(L, -1, LUA_TTABLE);
            bone_count = lua_objlen(L, -1);
        }
        int bone_table = lua_gettop(L);
        // Lua owns the temporary buffer even if validation raises an error.
        dmhash_t* bones = (dmhash_t*)lua_newuserdata(L, sizeof(dmhash_t) * bone_count);
        uint32_t validated_count = 0;
        if (!lua_isnil(L, bone_table))
        {
            lua_pushnil(L);
            while (lua_next(L, bone_table))
            {
                lua_Number key = lua_type(L, -2) == LUA_TNUMBER ? lua_tonumber(L, -2) : 0;
                if (!isfinite(key) || key < 1 || key > bone_count || floor(key) != key)
                {
                    return luaL_error(L, "animation layer bones must be an array of bone names");
                }
                bones[(uint32_t)key - 1] = dmScript::CheckHashOrString(L, -1);
                ++validated_count;
                lua_pop(L, 1);
            }
            if (validated_count != bone_count)
            {
                return luaL_error(L, "animation layer bones must not contain holes");
            }
        }

        dmRig::AnimationLayerParams params;
        params.m_Name = name;
        params.m_Order = (int32_t)order;
        params.m_Weight = (float)weight;
        params.m_Bones = bones;
        params.m_BoneCount = bone_count;

        if (g_ModelScriptContext.m_AnimationLayers.Full() && !g_ModelScriptContext.m_AnimationLayers.Allocate(32))
        {
            return luaL_error(L, "could not allocate animation layer handle");
        }
        dmRig::HAnimationLayer layer = dmRig::NewAnimationLayer(params);
        if (!layer)
        {
            return luaL_error(L, "animation layers are not supported by this engine");
        }
        HOpaqueHandle handle = g_ModelScriptContext.m_AnimationLayers.Put(layer);
        lua_pop(L, 2); // Temporary bone buffer and bone array.
        lua_pushnumber(L, (lua_Number)handle);
        return 1;
    }

    // Preserve the base message shape while exposing identity for layered playback.
    static dmScript::Result ModelAnimationDoneDecoder(lua_State* L, const dmDDF::Descriptor* descriptor, const char* data)
    {
        dmScript::PushDDFNoDecoder(L, descriptor, data, false);
        if (!((const dmModelDDF::ModelAnimationDone*)data)->m_Layer)
        {
            lua_pushnil(L);
            lua_setfield(L, -2, "layer");
        }
        return dmScript::RESULT_OK;
    }

    struct AnimationCallbackContext
    {
        dmScript::LuaCallbackInfo* m_LuaCallback;
        dmMessage::URL             m_Listener;
        dmhash_t                   m_Channel;
    };

    static void ScriptModelAnimationCallback(void* user_ctx, dmRig::RigEventType event_type, void* event_data)
    {
        if (event_type != dmRig::RIG_EVENT_TYPE_COMPLETED)
        {
            return;
        }
        AnimationCallbackContext* cbctx = (AnimationCallbackContext*)user_ctx;

        if (cbctx->m_LuaCallback)
        {
            if (dmScript::IsCallbackValid(cbctx->m_LuaCallback))
            {
                lua_State* L = dmScript::GetCallbackLuaContext(cbctx->m_LuaCallback);
                DM_LUA_STACK_CHECK(L, 0);
                if (!dmScript::SetupCallback(cbctx->m_LuaCallback))
                {
                    dmLogError("Failed to set up model animation callback.");
                    return;
                }

                switch (event_type)
                {
                    case dmRig::RIG_EVENT_TYPE_COMPLETED:
                    {
                        dmRig::RigCompletedEventData* data = (dmRig::RigCompletedEventData*)event_data;
                        dmModelDDF::ModelAnimationDone message;
                        message.m_AnimationId = data->m_AnimationId;
                        message.m_Playback    = data->m_Playback;
                        message.m_Layer       = dmRig::GetAnimationLayerName(data->m_Layer);

                        dmScript::PushHash(L, dmModelDDF::ModelAnimationDone::m_DDFDescriptor->m_NameHash);
                        dmScript::PushDDF(L, dmModelDDF::ModelAnimationDone::m_DDFDescriptor, (const char*)&message, false);
                        int ret = dmScript::PCall(L, 3, 0);
                        (void)ret;
                        break;
                    }
                    default:
                    {
                        dmLogError("Unknown rig event received (%d).", event_type);
                        break;
                    }
                }
                dmScript::TeardownCallback(cbctx->m_LuaCallback);
            }
        }
        else
        {
            switch (event_type)
            {
                case dmRig::RIG_EVENT_TYPE_COMPLETED:
                {
                    dmhash_t message_id = dmModelDDF::ModelAnimationDone::m_DDFDescriptor->m_NameHash;
                    const dmRig::RigCompletedEventData* completed_event = (const dmRig::RigCompletedEventData*)event_data;

                    dmModelDDF::ModelAnimationDone message;
                    message.m_AnimationId = completed_event->m_AnimationId;
                    message.m_Playback    = completed_event->m_Playback;
                    message.m_Layer       = dmRig::GetAnimationLayerName(completed_event->m_Layer);

                    uintptr_t descriptor = (uintptr_t)dmModelDDF::ModelAnimationDone::m_DDFDescriptor;
                    uint32_t data_size = sizeof(dmModelDDF::ModelAnimationDone);
                    dmMessage::Result result = dmMessage::Post(0, &cbctx->m_Listener, message_id, 0, 0, descriptor, &message, data_size, 0);
                    if (result != dmMessage::RESULT_OK)
                    {
                        dmLogError("Could not send animation_done to listener.");
                    }
                    break;
                }
                default:
                {
                    dmLogError("Unknown rig event received (%d).", event_type);
                    break;
                }
            }
        }
    }

    static void DestroyAnimationCallback(void* user_ctx)
    {
        AnimationCallbackContext* cbctx = (AnimationCallbackContext*)user_ctx;
        if (!cbctx)
        {
            return;
        }

        if (cbctx->m_LuaCallback)
        {
            dmScript::DestroyCallback(cbctx->m_LuaCallback);
        }
        delete cbctx;
    }

    static void ScriptChannelCallback(void* user_ctx, dmRig::RigEventType event_type, void* event_data)
    {
        AnimationCallbackContext* ctx = (AnimationCallbackContext*)user_ctx;
        if (event_type != dmRig::RIG_EVENT_TYPE_COMPLETED || !dmScript::IsCallbackValid(ctx->m_LuaCallback))
        {
            return;
        }

        lua_State* L = dmScript::GetCallbackLuaContext(ctx->m_LuaCallback);
        DM_LUA_STACK_CHECK(L, 0);
        if (dmScript::SetupCallback(ctx->m_LuaCallback))
        {
            dmRig::HAnimationLayer layer = ((dmRig::RigCompletedEventData*)event_data)->m_Layer;
            dmScript::PushHash(L, ctx->m_Channel);
            if (layer)
            {
                dmScript::PushHash(L, dmRig::GetAnimationLayerName(layer));
            }
            else
            {
                lua_pushnil(L);
            }

            dmScript::PCall(L, 3, 0);
            dmScript::TeardownCallback(ctx->m_LuaCallback);
        }
    }

    static ModelWorld* GetModelWorld(lua_State* L)
    {
        dmGameObject::HCollection collection = dmGameObject::GetCollection(CheckGoInstance(L));
        ModelWorld* world = (ModelWorld*)dmGameObject::GetWorld(collection, dmGameObject::GetComponentTypeIndex(collection, MODEL_EXT_HASH));
        if (!world)
        {
            luaL_error(L, "model components are unavailable in this collection");
        }

        return world;
    }

    static void CheckModel(lua_State* L, int index, ModelWorld** world, ModelComponent** component)
    {
        dmGameObject::HCollection collection = dmGameObject::GetCollection(CheckGoInstance(L));
        dmGameObject::GetComponentFromLua(L, index, collection, MODEL_EXT, (dmGameObject::HComponent*)component, 0, (dmGameObject::HComponentWorld*)world);
    }

    static int PlayModelAnimation(lua_State* L, bool shared);

    /*# play an animation on a model
     * Plays an animation on a model component with specified playback
     * mode and parameters.
     *
     * On a channel follower, base playback detaches the model and can blend from the last shared pose.
     * A layer plays privately over the shared pose.
     * With `play_properties.layer`, only playback on that layer is replaced. Other
     * layers and base playback continue independently. `blend_duration` crossfades
     * within the selected layer, or fades its influence in on first use. Once-mode
     * animations hold their final pose until replaced or cancelled. Layered completion
     * callbacks and messages include the layer name hash in `message.layer`.
     * Base playback omits this field. Callback arguments are unchanged.
     *
     * An optional completion callback function can be provided that will be called when
     * the animation has completed playing. If no function is provided,
     * a [ref:model_animation_done] message is sent to the script that started the animation.
     *
     * [icon:attention] The callback is not called (or message sent) if the animation is
     * cancelled with [ref:model.cancel]. The callback is called (or message sent) only for
     * animations that play with the following playback modes:
     *
     * - `go.PLAYBACK_ONCE_FORWARD`
     * - `go.PLAYBACK_ONCE_BACKWARD`
     * - `go.PLAYBACK_ONCE_PINGPONG`
     *
     * @name model.play_anim
     * @param url [type:string|hash|url] the model for which to play the animation
     * @param anim_id [type:string|hash] id of the animation to play
     * @param playback [type:go.PLAYBACK] playback mode of the animation
     * @param [play_properties] [type:model.play_properties] optional playback properties
     * @param [complete_function] [type:fun(self:script_instance, message_id:hash, message:message.model.model_animation_done, sender:url)] function to call when the animation has completed.
     *
     * `self`
     * : [type:script_instance] The current script instance.
     *
     * `message_id`
     * : [type:hash] The name of the completion message, `"model_animation_done"`.
     *
     * `message`
     * : [type:message.model.model_animation_done] Information about the completion.
     *
     * `sender`
     * : [type:url] The invoker of the callback: the model component.
     *
     * @examples
     *
     * The following examples assumes that the model has id "model".
     *
     * How to play the "jump" animation followed by the "run" animation:
     *
     * ```lua
     * local function anim_done(self, message_id, message, sender)
     *   if message_id == hash("model_animation_done") then
     *     if message.animation_id == hash("jump") then
     *       -- open animation done, chain with "run"
     *       local properties = { blend_duration = 0.2 }
     *       model.play_anim(url, "run", go.PLAYBACK_LOOP_FORWARD, properties, anim_done)
     *     end
     *   end
     * end
     *
     * function init(self)
     *     local url = msg.url("#model")
     *     local play_properties = { blend_duration = 0.1 }
     *     -- first blend during 0.1 sec into the jump, then during 0.2 s into the run animation
     *     model.play_anim(url, "jump", go.PLAYBACK_ONCE_FORWARD, play_properties, anim_done)
     * end
     * ```
     */
    static int LuaModelComp_PlayAnim(lua_State* L)
    {
        return PlayModelAnimation(L, false);
    }

    static int PlayModelAnimation(lua_State* L, bool shared)
    {
        DM_LUA_STACK_CHECK(L, 0);
        int top = lua_gettop(L);

        (void)CheckGoInstance(L); // left to check that it's not called from incorrect context.

        dmhash_t anim_id = dmScript::CheckHashOrString(L, 2);
        lua_Integer playback = luaL_checkinteger(L, 3);
        lua_Number blend_duration = 0.0, offset = 0.0, playback_rate = 1.0;
        HOpaqueHandle layer_handle = INVALID_OPAQUE_HANDLE;

        dmMessage::URL receiver;
        dmMessage::URL sender;
        dmhash_t channel_name = 0;
        if (shared)
        {
            channel_name = dmScript::CheckHashOrString(L, 1);
        }
        else
        {
            dmScript::ResolveURL(L, 1, &receiver, &sender);
        }

        if (top > 3 && !lua_isnil(L, 4)) // table with args
        {
            luaL_checktype(L, 4, LUA_TTABLE);
            lua_pushvalue(L, 4);

            lua_getfield(L, -1, "layer");
            if (!lua_isnil(L, -1))
            {
                CheckAnimationLayer(L, -1);
                layer_handle = (HOpaqueHandle)lua_tonumber(L, -1);
            }
            lua_pop(L, 1);

            lua_getfield(L, -1, "blend_duration");
            blend_duration = lua_isnil(L, -1) ? 0.0 : luaL_checknumber(L, -1);
            lua_pop(L, 1);

            lua_getfield(L, -1, "offset");
            offset = lua_isnil(L, -1) ? 0.0 : luaL_checknumber(L, -1);
            lua_pop(L, 1);

            lua_getfield(L, -1, "playback_rate");
            playback_rate = lua_isnil(L, -1) ? 1.0 : luaL_checknumber(L, -1);
            lua_pop(L, 1);

            lua_pop(L, 1);
        }

        if (shared || layer_handle != INVALID_OPAQUE_HANDLE)
        {
            if (playback < (shared ? dmRig::PLAYBACK_ONCE_FORWARD : dmRig::PLAYBACK_NONE) || playback >= dmRig::PLAYBACK_COUNT)
            {
                return luaL_error(L, "invalid animation playback mode");
            }
            if (!isfinite((float)blend_duration) || !isfinite((float)offset) || !isfinite((float)playback_rate))
            {
                return luaL_error(L, "animation playback properties must be finite numbers");
            }
        }

        ModelWorld* world;
        ModelComponent* component = 0;
        if (shared)
        {
            world = GetModelWorld(L);
            if (lua_istable(L, 4))
            {
                lua_getfield(L, 4, "source");
                if (!lua_isnil(L, -1))
                {
                    CheckModel(L, lua_gettop(L), &world, &component);
                }

                lua_pop(L, 1);
            }

            bool exists = CompModelFindChannel(world, channel_name) != 0;
            if (exists && component)
            {
                return luaL_error(L, "only the first play on a channel accepts a source");
            }

            if (!exists && (!component || layer_handle != INVALID_OPAQUE_HANDLE))
            {
                return luaL_error(L, "the first play on a channel requires a source and a base animation");
            }

            if (!lua_isnoneornil(L, 5))
            {
                luaL_checktype(L, 5, LUA_TFUNCTION);
            }
        }
        else
        {
            CheckModel(L, 1, &world, &component);
        }

        AnimationCallbackContext* callback_ctx = 0;
        bool one_shot = playback >= dmRig::PLAYBACK_ONCE_FORWARD && playback <= dmRig::PLAYBACK_ONCE_PINGPONG;
        if (!shared || (one_shot && lua_isfunction(L, 5)))
        {
            callback_ctx = new AnimationCallbackContext();
            callback_ctx->m_Channel = channel_name;
            if (!shared)
            {
                callback_ctx->m_Listener = sender;
            }

            if (lua_isfunction(L, 5))
            {
                callback_ctx->m_LuaCallback = dmScript::CreateCallback(L, 5);
            }
        }

        // Option getters and callback creation can run Lua and destroy the layer.
        // Resolve the saved handle only after those operations have finished.
        dmRig::HAnimationLayer layer = 0;
        if (layer_handle != INVALID_OPAQUE_HANDLE)
        {
            layer = g_ModelScriptContext.m_AnimationLayers.Get(layer_handle);
            if (!layer)
            {
                DestroyAnimationCallback(callback_ctx);
                return luaL_error(L, "animation layer handle %f is destroyed or invalid", (lua_Number)layer_handle);
            }
        }

        dmRig::AnimationLayerError error;
        if (shared)
        {
            dmRig::Result result = CompModelPlayChannelAnimation(world, channel_name, component, anim_id, (dmRig::RigPlayback)playback, blend_duration, offset, playback_rate, callback_ctx ? ScriptChannelCallback : 0, callback_ctx, layer, callback_ctx ? DestroyAnimationCallback : 0, &error);
            if (result != dmRig::RESULT_OK)
            {
                DestroyAnimationCallback(callback_ctx);
                if (result == dmRig::RESULT_BONE_NOT_FOUND)
                {
                    return luaL_error(L, "bone '%s' does not exist on channel '%s'", dmHashReverseSafe64(error.m_Bone), dmHashReverseSafe64(channel_name));
                }

                if (result == dmRig::RESULT_LAYER_CONFLICT)
                {
                    return luaL_error(L, "channel layer conflicts with '%s'", dmHashReverseSafe64(error.m_ConflictingName));
                }

                return luaL_error(L, "cannot play animation '%s' on channel '%s' (rig result %d)", dmHashReverseSafe64(anim_id), dmHashReverseSafe64(channel_name), result);
            }

            return 0;
        }

        dmRig::Result result = CompModelPlayAnimation(world, component, anim_id, (dmRig::RigPlayback)playback, blend_duration, offset, playback_rate, ScriptModelAnimationCallback, callback_ctx, layer, DestroyAnimationCallback, &error);
        if (result != dmRig::RESULT_OK)
        {
            DestroyAnimationCallback(callback_ctx);
            if (result == dmRig::RESULT_ANIM_NOT_FOUND)
            {
                dmLogError("'%s:%s#%s' has no animation named '%s'",
                           dmMessage::GetSocketName(receiver.m_Socket),
                           dmHashReverseSafe64(receiver.m_Path),
                           dmHashReverseSafe64(receiver.m_Fragment),
                           dmHashReverseSafe64(anim_id));
            }
            else
            {
                const char* layer_name = dmHashReverseSafe64(dmRig::GetAnimationLayerName(layer));
                const char* socket = dmMessage::GetSocketName(receiver.m_Socket);
                const char* path = dmHashReverseSafe64(receiver.m_Path);
                const char* fragment = dmHashReverseSafe64(receiver.m_Fragment);
                if (result == dmRig::RESULT_BONE_NOT_FOUND)
                {
                    return luaL_error(L, "animation layer '%s' references bone '%s', which does not exist on model '%s:%s#%s'",
                                      layer_name, dmHashReverseSafe64(error.m_Bone), socket, path, fragment);
                }
                if (result == dmRig::RESULT_LAYER_CONFLICT)
                {
                    bool same_name = dmRig::GetAnimationLayerName(layer) == error.m_ConflictingName;
                    bool same_order = error.m_Order == error.m_ConflictingOrder;
                    const char* conflict = same_name ? (same_order ? "name and order" : "name") : "order";
                    return luaL_error(L, "animation layer '%s' (order %d) conflicts by %s with retained layer '%s' (order %d) on model '%s:%s#%s'",
                                      layer_name, error.m_Order, conflict, dmHashReverseSafe64(error.m_ConflictingName), error.m_ConflictingOrder, socket, path, fragment);
                }
                if (result == dmRig::RESULT_NO_SKELETON)
                {
                    return luaL_error(L, "cannot play animation '%s' on layer '%s': model '%s:%s#%s' has no usable skeleton",
                                      dmHashReverseSafe64(anim_id), layer_name, socket, path, fragment);
                }
                return luaL_error(L, "cannot play animation '%s' on layer '%s' of model '%s:%s#%s' (rig result %d)",
                                  dmHashReverseSafe64(anim_id), layer_name, socket, path, fragment, result);
            }
        }

        return 0;
    }

    /*# play an animation on a named channel
     * The first play requires `source` and attaches that model. Later plays omit it.
     * Each collection has its own channels. Playback pauses while all followers are
     * disabled. The last follower to leave releases the channel and its resources.
     * Pass `layer` to play a shared skeletal overlay. Private layers are applied afterwards.
     * Base morph tracks use the shared cursor on each model with matching morph targets.
     * Only the caller's explicit one-shot callback runs, once, on completion.
     * Cancellation, replacement or script deletion discards it. No message is sent.
     * @name model.play_channel_anim
     * @param channel [type:string|hash] channel name
     * @param anim_id [type:string|hash] clip from the source animation set
     * @param playback [type:go.PLAYBACK] playback mode
     * @param [play_properties] [type:model.play_properties] playback options
     * @param [complete_function] [type:fun(self:script_instance, channel:hash, layer:hash|nil)] channel and layer name hashes, with nil for the base
     * @examples
     * ```lua
     * if not model.set_channel(a, "crowd") then
     *     model.play_channel_anim("crowd", "walk", go.PLAYBACK_LOOP_FORWARD, { source = a })
     * end
     * model.set_channel(b, "crowd")
     * ```
     */
    static int LuaModelComp_PlayChannelAnim(lua_State* L)
    {
        return PlayModelAnimation(L, true);
    }

    /*# follow a named animation channel
     * Joining cancels base cursor and rate animations. Use channel accessors for
     * shared properties. Reading or writing an individual base property raises
     * an error. Private layers survive channel changes. Incompatible
     * skeletons or bind poses raise an error.
     * @name model.set_channel
     * @param url [type:string|hash|url] model component
     * @param channel [type:string|hash|nil] channel name, or nil to detach
     * @return success [type:boolean] false for a missing channel, leaving membership unchanged
     */
    static int LuaModelComp_SetChannel(lua_State* L)
    {
        bool detach = lua_isnil(L, 2);
        dmhash_t name = detach ? 0 : dmScript::CheckHashOrString(L, 2);
        ModelWorld* world;
        ModelComponent* component;
        CheckModel(L, 1, &world, &component);
        ModelAnimationChannel* channel = detach ? 0 : CompModelFindChannel(world, name);
        if (!detach && !channel)
        {
            lua_pushboolean(L, false);
            return 1;
        }

        if (!CompModelSetChannel(world, component, channel))
        {
            return luaL_error(L, "incompatible joint mapping or bind pose for channel '%s'", dmHashReverseSafe64(name));
        }

        lua_pushboolean(L, true);
        return 1;
    }

    /*# get a model's animation channel
     * @name model.get_channel
     * @param url [type:string|hash|url] model component
     * @return channel [type:hash|nil] channel name or nil for independent playback
     */
    static int LuaModelComp_GetChannel(lua_State* L)
    {
        ModelWorld* world;
        ModelComponent* component;
        CheckModel(L, 1, &world, &component);
        dmhash_t name;
        if (CompModelGetChannel(component, &name))
        {
            dmScript::PushHash(L, name);
        }
        else
        {
            lua_pushnil(L);
        }

        return 1;
    }

    static dmRig::HAnimationLayer CheckLayerOption(lua_State* L, int index)
    {
        if (lua_isnoneornil(L, index))
        {
            return 0;
        }

        luaL_checktype(L, index, LUA_TTABLE);
        lua_getfield(L, index, "layer");
        dmRig::HAnimationLayer layer = lua_isnil(L, -1) ? 0 : CheckAnimationLayer(L, -1);
        lua_pop(L, 1);
        return layer;
    }

    static ModelAnimationChannel* CheckChannelPlayback(lua_State* L, int index, dmRig::HAnimationLayer* layer)
    {
        // Reading an option can run a Lua metamethod that changes channel membership.
        *layer = 0;
        bool by_name = false;
        dmhash_t layer_name = 0;
        if (!lua_isnoneornil(L, index))
        {
            luaL_checktype(L, index, LUA_TTABLE);
            lua_getfield(L, index, "layer");
            if (lua_type(L, -1) == LUA_TNUMBER)
            {
                *layer = CheckAnimationLayer(L, -1);
                layer_name = dmRig::GetAnimationLayerName(*layer);
            }
            else if (!lua_isnil(L, -1))
            {
                layer_name = dmScript::CheckHashOrString(L, -1);
                by_name = true;
            }

            lua_pop(L, 1);
        }

        dmhash_t name = dmScript::CheckHashOrString(L, 1);
        ModelAnimationChannel* channel = CompModelFindChannel(GetModelWorld(L), name);
        if (!channel)
        {
            luaL_error(L, "animation channel '%s' does not exist", dmHashReverseSafe64(name));
        }

        if (by_name || *layer)
        {
            dmRig::HAnimationLayer retained = dmRig::FindAnimationLayer(CompModelGetChannelRig(channel), layer_name);
            if (!retained || (!by_name && retained != *layer))
            {
                luaL_error(L, "animation layer '%s' is not playing on this channel", dmHashReverseSafe64(layer_name));
            }

            *layer = retained;
        }

        return channel;
    }

    /*# cancel shared playback
     * Removes one shared layer or stops all channel playback and holds the base pose.
     * Followers remain attached and their private layers keep playing.
     * @name model.cancel_channel_anim
     * @param channel [type:string|hash] channel name
     * @param [options] [type:model.channel_options] shared layer handle or name. Omit to stop all shared playback.
     */
    static int LuaModelComp_CancelChannelAnim(lua_State* L)
    {
        dmRig::HAnimationLayer layer;
        ModelAnimationChannel* channel = CheckChannelPlayback(L, 2, &layer);
        CompModelCancelChannelAnimation(channel, layer);
        return 0;
    }

    /*# get the animation on a channel
     * @name model.get_channel_anim
     * @param channel [type:string|hash] channel name
     * @param [options] [type:model.channel_options] optional shared layer
     * @return animation [type:hash] animation ID
     */
    static int LuaModelComp_GetChannelAnim(lua_State* L)
    {
        dmRig::HAnimationLayer layer;
        dmRig::HRigInstance instance = CompModelGetChannelRig(CheckChannelPlayback(L, 2, &layer));
        dmScript::PushHash(L, dmRig::GetAnimation(instance, layer));
        return 1;
    }

    /*# get the normalized channel cursor
     * @name model.get_channel_cursor
     * @param channel [type:string|hash] channel name
     * @param [options] [type:model.channel_options] optional shared layer
     * @return cursor [type:number] normalized cursor
     */
    static int LuaModelComp_GetChannelCursor(lua_State* L)
    {
        dmRig::HAnimationLayer layer;
        dmRig::HRigInstance instance = CompModelGetChannelRig(CheckChannelPlayback(L, 2, &layer));
        lua_pushnumber(L, dmRig::GetCursor(instance, layer, true));
        return 1;
    }

    /*# get channel playback rate
     * @name model.get_channel_playback_rate
     * @param channel [type:string|hash] channel name
     * @param [options] [type:model.channel_options] optional shared layer
     * @return rate [type:number] playback rate
     */
    static int LuaModelComp_GetChannelPlaybackRate(lua_State* L)
    {
        dmRig::HAnimationLayer layer;
        dmRig::HRigInstance instance = CompModelGetChannelRig(CheckChannelPlayback(L, 2, &layer));
        lua_pushnumber(L, dmRig::GetPlaybackRate(instance, layer));
        return 1;
    }

    static int SetChannelProperty(lua_State* L, bool cursor)
    {
        float value = (float)luaL_checknumber(L, 2);
        if (!isfinite(value))
        {
            return luaL_error(L, "animation playback properties must be finite numbers");
        }

        dmRig::HAnimationLayer layer;
        dmRig::HRigInstance instance = CompModelGetChannelRig(CheckChannelPlayback(L, 3, &layer));
        dmRig::Result result = cursor ? dmRig::SetCursor(instance, layer, value, true) : dmRig::SetPlaybackRate(instance, layer, value);
        if (result != dmRig::RESULT_OK)
        {
            return luaL_error(L, "could not set channel playback property");
        }

        return 0;
    }

    /*# set the normalized channel cursor
     * @name model.set_channel_cursor
     * @param channel [type:string|hash] channel name
     * @param cursor [type:number] normalized cursor
     * @param [options] [type:model.channel_options] optional shared layer
     */
    static int LuaModelComp_SetChannelCursor(lua_State* L)
    {
        return SetChannelProperty(L, true);
    }

    /*# set channel playback rate
     * @name model.set_channel_playback_rate
     * @param channel [type:string|hash] channel name
     * @param rate [type:number] playback rate
     * @param [options] [type:model.channel_options] optional shared layer
     */
    static int LuaModelComp_SetChannelPlaybackRate(lua_State* L)
    {
        return SetChannelProperty(L, false);
    }

    /*# cancel animation on a model
     * On a follower, cancelling without a layer detaches and freezes its current pose.
     * Otherwise, cancelling without a layer stops all animation, freezes the base pose and releases
     * additional layers, without invoking their completion callbacks.
     * With a layer, removes only that layer from this model. Its contribution disappears
     * on the next pose update, revealing the base and remaining layers. Their playback
     * is unaffected. The cancelled layer's completion callback is not invoked.
     * Cancelling a layer that is not attached to the model has no effect.
     * The handle remains reusable and other models using it are unaffected.
     *
     * @name model.cancel
     * @param url [type:string|hash|url] the model for which to cancel the animation
     * @param [options] [type:model.cancel_options] optional cancellation properties
     *
     * @examples
     * ```lua
     * model.cancel("#model", { layer = upper_body })
     * ```
     */
    static int LuaModelComp_Cancel(lua_State* L)
    {
        dmRig::HAnimationLayer layer = CheckLayerOption(L, 2);
        ModelWorld* world;
        ModelComponent* component;
        if (layer)
        {
            CheckModel(L, 1, &world, &component);
        }
        else
        {
            // Cancel local playback before a subsequent play or join can replace it.
            dmGameObject::HCollection collection = dmGameObject::GetCollection(CheckGoInstance(L));
            dmMessage::URL receiver;
            dmMessage::URL sender;
            dmScript::ResolveURL(L, 1, &receiver, &sender);
            if (receiver.m_Socket != sender.m_Socket ||
                dmGameObject::GetComponentFromURL(collection, receiver, MODEL_EXT, (dmGameObject::HComponent*)&component, (dmGameObject::HComponentWorld*)&world, 0) != dmGameObject::COMPONENT_LOOKUP_OK)
            {
                dmModelDDF::ModelCancelAnimation msg;
                dmMessage::Post(&sender, &receiver, dmModelDDF::ModelCancelAnimation::m_DDFDescriptor->m_NameHash, 0, (uintptr_t)dmModelDDF::ModelCancelAnimation::m_DDFDescriptor, &msg, sizeof(msg), 0);
                return 0;
            }
        }

        CompModelCancelAnimation(world, component, layer);
        return 0;
    }

    /*# retrieve the game object corresponding to a model skeleton bone
     * Gets the id of the game object that corresponds to a model skeleton bone.
     * The returned game object can be used for parenting and transform queries.
     * This function has complexity `O(n)`, where `n` is the number of bones in the model skeleton.
     * Game objects corresponding to a model skeleton bone can not be individually deleted.
     *
     * @name model.get_go
     * @param url [type:string|hash|url] the model to query
     * @param bone_id [type:string|hash] id of the corresponding bone
     * @return id [type:hash] id of the game object
     * @examples
     *
     * The following examples assumes that the model component has id "model".
     *
     * How to parent the game object of the calling script to the "right_hand" bone of the model in a player game object:
     *
     * ```lua
     * function init(self)
     *     local parent = model.get_go("player#model", "right_hand")
     *     msg.post(".", "set_parent", {parent_id = parent})
     * end
     * ```
     */
    static int LuaModelComp_GetGO(lua_State* L)
    {
        int top = lua_gettop(L);

        dmGameObject::HInstance sender_instance = CheckGoInstance(L);
        dmGameObject::HCollection collection = dmGameObject::GetCollection(sender_instance);

        ModelComponent* component;
        dmGameObject::GetComponentFromLua(L, 1, collection, MODEL_EXT, (dmGameObject::HComponent*)&component, 0, 0);
        if (!component)
        {
            return luaL_error(L, "the component '%s' could not be found", lua_tostring(L, 1));
        }
        ModelResource* resource = CompModelGetModelResource(component);
        if (!resource || !resource->m_RigScene->m_SkeletonRes)
        {
            return luaL_error(L, "the bone '%s' could not be found", lua_tostring(L, 2));
        }

        dmhash_t bone_id = dmScript::CheckHashOrString(L, 2);

        const dmHashTable64<uint32_t>& bone_indices = resource->m_RigScene->m_SkeletonRes->m_BoneIndices;
        const uint32_t* bone_index = bone_indices.Get(bone_id);

        if (!bone_index)
        {
            return luaL_error(L, "the bone '%s' could not be found", lua_tostring(L, 2));
        }

        dmGameObject::HInstance instance = CompModelGetNodeInstance(component, *bone_index);
        if (instance == 0x0)
        {
            return luaL_error(L, "no game object found for the bone '%s'", lua_tostring(L, 2));
        }
        dmhash_t instance_id = dmGameObject::GetIdentifier(instance);
        if (instance_id == 0x0)
        {
            return luaL_error(L, "game object contains no identifier for the bone '%s'", lua_tostring(L, 2));
        }
        dmScript::PushHash(L, instance_id);

        assert((top + 1) == lua_gettop(L));
        return 1;
    }

    /** DEPRECATED! reset a shader constant for a model
     * Resets a shader constant for a model component.
     * The constant must be defined in the material assigned to the model.
     * Resetting a constant through this function implies that the value defined in the material will be used.
     * Which model to reset a constant for is identified by the URL.
     *
     * @name model.reset_constant
     * @param url [type:string|hash|url] the model that should have a constant reset.
     * @param constant [type:string|hash] name of the constant.
     * @examples
     *
     * The following examples assumes that the model has id "model" and that the default-material in builtins is used, which defines the constant "tint".
     * If you assign a custom material to the model, you can reset the constants defined there in the same manner.
     *
     * How to reset the tinting of a model:
     *
     * ```lua
     * function init(self)
     *     model.reset_constant("#model", "tint")
     * end
     * ```
     */
    static int LuaModelComp_ResetConstant(lua_State* L)
    {
        int top = lua_gettop(L);

        (void)CheckGoInstance(L); // left to check that it's not called from incorrect context.
        dmhash_t name_hash = dmScript::CheckHashOrString(L, 2);

        dmGameSystemDDF::ResetConstant msg;
        msg.m_NameHash = name_hash;

        dmMessage::URL receiver;
        dmMessage::URL sender;
        dmScript::ResolveURL(L, 1, &receiver, &sender);

        dmMessage::Post(&sender, &receiver, dmGameSystemDDF::ResetConstant::m_DDFDescriptor->m_NameHash, 0, (uintptr_t)dmGameSystemDDF::ResetConstant::m_DDFDescriptor, &msg, sizeof(msg), 0);
        assert(top == lua_gettop(L));
        return 0;
    }

    static void LuaModelComp_GetSetMeshEnabled_Internal(lua_State* L, ModelComponent** out_component, dmhash_t* out_mesh_id, ModelWorld** out_world)
    {
        dmGameObject::HInstance sender_instance = CheckGoInstance(L);
        dmGameObject::HCollection collection = dmGameObject::GetCollection(sender_instance);

        dmGameObject::GetComponentFromLua(L, 1, collection, MODEL_EXT, (dmGameObject::HComponent*)out_component, 0, (dmGameObject::HComponentWorld*)out_world);
        *out_mesh_id = dmScript::CheckHashOrString(L, 2);
    }

    /*# enable or disable a mesh
     * Enable or disable visibility of a mesh
     *
     * @name model.set_mesh_enabled
     * @param url [type:string|hash|url] the model
     * @param mesh_id [type:string|hash|url] the id of the mesh
     * @param enabled [type:boolean] true if the mesh should be visible, false if it should be hideen
     * @examples
     *
     * ```lua
     * function init(self)
     *     model.set_mesh_enabled("#model", "Sword", false) -- hide the sword
     *     model.set_mesh_enabled("#model", "Axe", true)    -- show the axe
     * end
     * ```
     */
    static int LuaModelComp_SetMeshEnabled(lua_State* L)
    {
        int top = lua_gettop(L);

        ModelComponent* component = 0;
        dmhash_t mesh_id = 0;
        ModelWorld*     world = 0;
        LuaModelComp_GetSetMeshEnabled_Internal(L, &component, &mesh_id, &world);
        if (!component)
        {
            return luaL_error(L, "the component '%s' could not be found", lua_tostring(L, 1));
        }

        bool enable = dmScript::CheckBoolean(L, 3);
        bool result = CompModelSetMeshEnabled(world, component, mesh_id, enable);
        if (!result)
            return luaL_error(L, "Component %s had no mesh with id %s", lua_tostring(L, 1), lua_tostring(L, 2));

        assert(top == lua_gettop(L));
        return 0;
    }

    /*# get the enabled state of a mesh
     * Get the enabled state of a mesh
     *
     * @name model.get_mesh_enabled
     * @param url [type:string|hash|url] the model
     * @param mesh_id [type:string|hash|url] the id of the mesh
     * @return enabled [type:boolean] true if the mesh is visible, false otherwise
     * @examples
     *
     * ```lua
     * function init(self)
     *     if model.get_mesh_enabled("#model", "Sword") then
     *        -- set properties specific for the sword
     *        self.weapon_properties = game.data.weapons["Sword"]
     *     end
     * end
     * ```
     */
    static int LuaModelComp_GetMeshEnabled(lua_State* L)
    {
        int top = lua_gettop(L);

        ModelComponent* component = 0;
        dmhash_t mesh_id = 0;
        LuaModelComp_GetSetMeshEnabled_Internal(L, &component, &mesh_id, 0);
        if (!component)
        {
            return luaL_error(L, "the component '%s' could not be found", lua_tostring(L, 1));
        }

        bool enabled = true;
        bool result = CompModelGetMeshEnabled(component, mesh_id, &enabled);
        if (!result)
            return luaL_error(L, "Component %s had no mesh with id %s", lua_tostring(L, 1), lua_tostring(L, 2));

        lua_pushboolean(L, enabled);
        assert((top + 1) == lua_gettop(L));
        return 1;
    }

    /*# get the AABB of the whole model in local coordinate space
     * Get AABB of the whole model in local coordinate space.
     * @name model.get_aabb
     * @param url [type:string|hash|url] the model
     * @return aabb [type:model.aabb] model bounds; an empty model returns zero vectors
     * @examples
     *
     * ```lua
     * model.get_aabb("#model") -> { min = vmath.vector3(-2.5, -3.0, 0), max = vmath.vector3(1.5, 5.5, 0) }
     * model.get_aabb("#empty") -> { min = vmath.vector3(0, 0, 0), max = vmath.vector3(0, 0, 0) }
     * ```
     */
    static int LuaModelComp_GetAabb(lua_State* L)
    {
        DM_LUA_STACK_CHECK(L, 1);
        ModelComponent* component = 0;
        dmGameObject::HInstance sender_instance = CheckGoInstance(L);
        dmGameObject::HCollection collection = dmGameObject::GetCollection(sender_instance);
        dmGameObject::GetComponentFromLua(L, 1, collection, MODEL_EXT, (dmGameObject::HComponent*)&component, 0, 0);
        if (!component)
        {
            return luaL_error(L, "the component '%s' could not be found", lua_tostring(L, 1));
        }
        lua_newtable(L);
        dmVMath::Vector3 min, max;
        CompModelGetAABB(component, &min, &max);

        dmScript::PushVector3(L, min);
        lua_setfield(L, -2, "min");
        dmScript::PushVector3(L, max);
        lua_setfield(L, -2, "max");

        return 1;
    }

    /*# get the AABB of all meshes
     * Get AABB of all meshes.
     * @name model.get_mesh_aabb
     * @param url [type:string|hash|url] the model
     * @return aabb [type:table<hash, model.aabb>] mesh bounds keyed by mesh identifier
     * @examples
     *
     * ```lua
     * model.get_mesh_aabb("#model") -> { hash("Sword") = { min = vmath.vector3(-0.5, -0.5, 0), max = vmath.vector3(0.5, 0.5, 0) }, hash("Shield") = { min = vmath.vector3(-0.5, -0.5, -0.5), max = vmath.vector3(0.5, 0.5, 0.5) } }
     * ```
     */
    static int LuaModelComp_GetMeshAabb(lua_State* L)
    {
        DM_LUA_STACK_CHECK(L, 1);
        ModelComponent* component = 0;
        dmGameObject::HInstance sender_instance = CheckGoInstance(L);
        dmGameObject::HCollection collection = dmGameObject::GetCollection(sender_instance);
        dmGameObject::GetComponentFromLua(L, 1, collection, MODEL_EXT, (dmGameObject::HComponent*)&component, 0, 0);
        if (!component)
        {
            return luaL_error(L, "the component '%s' could not be found", lua_tostring(L, 1));
        }

        uint32_t mesh_count = CompModelGetMeshCount(component);
        lua_createtable(L, 0, mesh_count);
        for (uint32_t idx = 0; idx < mesh_count; ++idx)
        {
            dmVMath::Vector3 min, max;
            dmhash_t mesh_id;
            CompModelGetMeshAABB(component, idx, &mesh_id, &min, &max);
            dmScript::PushHash(L, mesh_id);

            lua_newtable(L);
            dmScript::PushVector3(L, min);
            lua_setfield(L, -2, "min");
            dmScript::PushVector3(L, max);
            lua_setfield(L, -2, "max");

            lua_settable(L, -3);
        }
        return 1;
    }

    /*# get current morph (blend shape) weights
     * Returns a table of numbers with one entry per morph target on the first mesh of the model that has morph targets.
     * Values reflect the rig state at call time (after animation, and any active script override from [ref:model.set_blend_weights]).
     *
     * @name model.get_blend_weights
     * @param url [type:string|hash|url] the model component
     * @return weights [type:number[]] array of weight values, or empty table if the model has no morph targets
     * @examples
     *
     * ```lua
     * local w = model.get_blend_weights("#model")
     * for i = 1, #w do
     *   print(i, w[i])
     * end
     * -- change the data in the table and then set the weights again
     * w[1] = 0.75
     * w[2] = 0.25
     * model.set_blend_weights("#model", w)
     * ```
     */
    static int LuaModelComp_GetBlendWeights(lua_State* L)
    {
        DM_LUA_STACK_CHECK(L, 1);
        ModelComponent* component = 0;
        dmGameObject::HInstance sender_instance = CheckGoInstance(L);
        dmGameObject::HCollection collection = dmGameObject::GetCollection(sender_instance);
        dmGameObject::GetComponentFromLua(L, 1, collection, MODEL_EXT, (dmGameObject::HComponent*)&component, 0, 0);
        if (!component)
        {
            return luaL_error(L, "the component '%s' could not be found", lua_tostring(L, 1));
        }

        const float* w = 0;
        uint32_t wc = 0;
        if (!CompModelGetBlendWeights(component, &w, &wc))
        {
            lua_createtable(L, 0, 0);
            return 1;
        }

        lua_createtable(L, (int)wc, 0);
        for (uint32_t i = 0; i < wc; ++i)
        {
            lua_pushnumber(L, (lua_Number)w[i]);
            lua_rawseti(L, -2, (int)(i + 1));
        }
        return 1;
    }

    /*# set morph (blend shape) weights from a table
     * Copies numeric values from `weights` into each morph target slot for every mesh on the model that has morph targets.
     * At most as many weights are applied as each mesh has morph targets; extra entries in the table are ignored.
     * Missing weights leave the tail zero-filled for meshes with more targets than entries.
     *
     * The override is re-applied every frame after animations run, until cleared by omitting `weights` or passing `nil`.
     * To reset the weights, use `model.set_blend_weights(url)` or `model.set_blend_weights(url, nil)`.
     *
     * @name model.set_blend_weights
     * @param url [type:string|hash|url] the model component
     * @param [weights] [type:number[]|nil] array of weight values (1-based indices). Omit or pass `nil` to clear the override and return morphs to animation only
     * @examples
     *
     * ```lua
     * -- set the weights for the first 4 morph targets
     * model.set_blend_weights("#model", { 0, 1, 0.5, 0 })
     * -- clear the override, animation will continue if the weights are driven by an animation
     * model.set_blend_weights("#model") -- clear script override
     * ```
     */
    static int LuaModelComp_SetBlendWeights(lua_State* L)
    {
        DM_LUA_STACK_CHECK(L, 0);
        ModelComponent* component = 0;
        dmGameObject::HInstance sender_instance = CheckGoInstance(L);
        dmGameObject::HCollection collection = dmGameObject::GetCollection(sender_instance);
        dmGameObject::GetComponentFromLua(L, 1, collection, MODEL_EXT, (dmGameObject::HComponent*)&component, 0, 0);
        if (!component)
        {
            return luaL_error(L, "the component '%s' could not be found", lua_tostring(L, 1));
        }

        if (lua_gettop(L) < 2 || lua_isnil(L, 2))
        {
            CompModelResetBlendWeights(component);
            return 0;
        }

        luaL_checktype(L, 2, LUA_TTABLE);
        const size_t len = lua_objlen(L, 2);
        if (len == 0)
        {
            return luaL_error(L, "blend weights table must not be empty (use model.set_blend_weights without weights or pass nil to reset)");
        }

        dmArray<float> buffer;
        buffer.SetCapacity((uint32_t)len);
        buffer.SetSize((uint32_t)len);
        for (size_t i = 0; i < len; ++i)
        {
            lua_rawgeti(L, 2, (int)(i + 1));
            if (!lua_isnumber(L, -1))
            {
                lua_pop(L, 1);
                buffer.SetCapacity(0); // Required as luaL_error longjmps and skips the destructor
                return luaL_error(L, "blend weights must be numbers (bad value at index %d)", (int)(i + 1));
            }
            buffer[(uint32_t)i] = (float)lua_tonumber(L, -1);
            lua_pop(L, 1);
        }
        CompModelSetBlendWeights(component, buffer.Begin(), buffer.Size());
        return 0;
    }

    static const luaL_reg MODEL_COMP_FUNCTIONS[] =
    {
        { "animation_layer", LuaModelComp_AnimationLayer },
        { "destroy_animation_layer", LuaModelComp_DestroyAnimationLayer },
        { "play_anim", LuaModelComp_PlayAnim },
        { "set_channel", LuaModelComp_SetChannel },
        { "get_channel", LuaModelComp_GetChannel },
        { "play_channel_anim", LuaModelComp_PlayChannelAnim },
        { "cancel_channel_anim", LuaModelComp_CancelChannelAnim },
        { "get_channel_anim", LuaModelComp_GetChannelAnim },
        { "get_channel_cursor", LuaModelComp_GetChannelCursor },
        { "set_channel_cursor", LuaModelComp_SetChannelCursor },
        { "get_channel_playback_rate", LuaModelComp_GetChannelPlaybackRate },
        { "set_channel_playback_rate", LuaModelComp_SetChannelPlaybackRate },
        { "cancel",  LuaModelComp_Cancel },
        { "get_go",  LuaModelComp_GetGO },
        { "reset_constant",  LuaModelComp_ResetConstant },
        { "set_mesh_enabled",  LuaModelComp_SetMeshEnabled },
        { "get_mesh_enabled",  LuaModelComp_GetMeshEnabled },
        { "get_aabb",          LuaModelComp_GetAabb },
        { "get_mesh_aabb",     LuaModelComp_GetMeshAabb },
        { "get_blend_weights", LuaModelComp_GetBlendWeights },
        { "set_blend_weights", LuaModelComp_SetBlendWeights },
        { 0, 0 }
    };

    static dmExtension::Result ScriptModelInitialize(dmExtension::Params* params)
    {
        lua_State* L = params->m_L;
        dmScript::RegisterDDFDecoder(dmModelDDF::ModelAnimationDone::m_DDFDescriptor, ModelAnimationDoneDecoder);
        luaL_register(L, MODEL_MODULE_NAME, MODEL_COMP_FUNCTIONS);
        lua_pop(L, 1);
        return dmExtension::RESULT_OK;
    }


    static dmExtension::Result ScriptModelFinalize(dmExtension::Params* params)
    {
        for (uint32_t i = 0; i < g_ModelScriptContext.m_AnimationLayers.Capacity(); ++i)
        {
            dmRig::HAnimationLayer layer = g_ModelScriptContext.m_AnimationLayers.GetByIndex(i);
            if (layer)
            {
                g_ModelScriptContext.m_AnimationLayers.Release(g_ModelScriptContext.m_AnimationLayers.IndexToHandle(i));
                dmRig::ReleaseAnimationLayer(layer);
            }
        }
        return dmExtension::RESULT_OK;
    }

    static dmExtension::Result RegisterExtension(dmExtension::HExtension extension)
    {
        dmExtension::SetInitializeFn(extension, ScriptModelInitialize);
        dmExtension::SetFinalizeFn(extension, ScriptModelFinalize);
        return dmExtension::RESULT_OK;
    }

    DM_DECLARE_EXTENSION(ScriptModelExt, RegisterExtension, 0)
}
