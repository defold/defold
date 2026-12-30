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

#include <assert.h>
#include <string.h>
#include <inttypes.h>

#include <ddf/ddf.h>

#include <dlib/log.h>
#include <dlib/hash.h>
#include <dlib/hashtable.h>
#include <dlib/message.h>
#include <dlib/dstrings.h>
#include <dlib/profile.h>
#include <dmsdk/dlib/vmath.h>

#include <script/script.h>

#include "gameobject.h"
#include "gameobject_script.h"
#include "gameobject_script_util.h"
#include "gameobject_private.h"
#include "gameobject_props_lua.h"
#include "script.h"

#include "gameobject/gameobject_ddf.h"

// Not to pretty to include res_lua.h here but lua-modules
// are released at system shutdown and not on a per parent-resource basis
// as all other resource are. Due to the nature of lua-code and
// code in general, side-effects, we can't "shutdown" a module.
#include "res_lua.h"

extern "C"
{
#include <lua/lua.h>
#include <lua/lauxlib.h>
#include <lua/lualib.h>
}

namespace dmGameObject
{
    const char META_TABLE_GET_GAME_OBJECT[] = "__get_game_object";

    static Instance* ResolveScriptInstance(ScriptInstance* script_instance, Collection** out_collection = 0)
    {
        Collection* collection = script_instance->m_World->m_Collection;
        if (out_collection)
            *out_collection = collection;
        return GetInstanceFromHandle(collection, script_instance->m_Instance);
    }

    /*# Game object API documentation
     *
     * Functions, core hooks, messages and constants for manipulation of
     * game objects. The "go" namespace is accessible from game object script
     * files.
     *
     * @document
     * @name Game object
     * @namespace go
     * @language Lua
     */

    /*# Easing curves
     * @enum
     * @name go.EASING
     * @member go.EASING_INBACK in-back
     * @member go.EASING_INBOUNCE in-bounce
     * @member go.EASING_INCIRC in-circlic
     * @member go.EASING_INCUBIC in-cubic
     * @member go.EASING_INELASTIC in-elastic
     * @member go.EASING_INEXPO in-exponential
     * @member go.EASING_INOUTBACK in-out-back
     * @member go.EASING_INOUTBOUNCE in-out-bounce
     * @member go.EASING_INOUTCIRC in-out-circlic
     * @member go.EASING_INOUTCUBIC in-out-cubic
     * @member go.EASING_INOUTELASTIC in-out-elastic
     * @member go.EASING_INOUTEXPO in-out-exponential
     * @member go.EASING_INOUTQUAD in-out-quadratic
     * @member go.EASING_INOUTQUART in-out-quartic
     * @member go.EASING_INOUTQUINT in-out-quintic
     * @member go.EASING_INOUTSINE in-out-sine
     * @member go.EASING_INQUAD in-quadratic
     * @member go.EASING_INQUART in-quartic
     * @member go.EASING_INQUINT in-quintic
     * @member go.EASING_INSINE in-sine
     * @member go.EASING_LINEAR linear interpolation
     * @member go.EASING_OUTBACK out-back
     * @member go.EASING_OUTBOUNCE out-bounce
     * @member go.EASING_OUTCIRC out-circlic
     * @member go.EASING_OUTCUBIC out-cubic
     * @member go.EASING_OUTELASTIC out-elastic
     * @member go.EASING_OUTEXPO out-exponential
     * @member go.EASING_OUTINBACK out-in-back
     * @member go.EASING_OUTINBOUNCE out-in-bounce
     * @member go.EASING_OUTINCIRC out-in-circlic
     * @member go.EASING_OUTINCUBIC out-in-cubic
     * @member go.EASING_OUTINELASTIC out-in-elastic
     * @member go.EASING_OUTINEXPO out-in-exponential
     * @member go.EASING_OUTINQUAD out-in-quadratic
     * @member go.EASING_OUTINQUART out-in-quartic
     * @member go.EASING_OUTINQUINT out-in-quintic
     * @member go.EASING_OUTINSINE out-in-sine
     * @member go.EASING_OUTQUAD out-quadratic
     * @member go.EASING_OUTQUART out-quartic
     * @member go.EASING_OUTQUINT out-quintic
     * @member go.EASING_OUTSINE out-sine
     */

    /*# Playback modes
     * @enum
     * @name go.PLAYBACK
     * @member go.PLAYBACK_LOOP_BACKWARD loop backward
     * @member go.PLAYBACK_LOOP_FORWARD loop forward
     * @member go.PLAYBACK_LOOP_PINGPONG ping pong loop
     * @member go.PLAYBACK_NONE no playback
     * @member go.PLAYBACK_ONCE_BACKWARD once backward
     * @member go.PLAYBACK_ONCE_FORWARD once forward
     * @member go.PLAYBACK_ONCE_PINGPONG once ping pong
     */

    /*# Property access options
     *
     * Options for accessing indexed or internal component properties with [ref:go.get] and [ref:go.set].
     *
     * @struct
     * @name go.property_options
     * @member index? [type:integer] Index into an array property, starting at one.
     * @member key? [type:hash] Name of an internal property.
     * @member keys? [type:hash[]] Internal component resources identified by key, such as particle FX emitters.
     */

    /*# Input action
     *
     * Data supplied to the global `on_input` lifecycle function.
     *
     * The source identifies the input device category independently of the action
     * name. Clicks and pointer movement simulated from touch report `hash("touch")`,
     * as do separate touch actions. Text and marked-text input report
     * `hash("text")`, including input entered with a physical keyboard.
     *
     * If a named action merges contributions from several devices, the last
     * contributing device processed wins, in keyboard, text, mouse, then touch
     * order. Keyboard keys and mouse buttons contribute to source selection only
     * while pressed or held. Their releases keep the previously reported source
     * unless another input contributes in the same frame. Idle device polling
     * does not change the source. Gamepad actions remain separate per controller.
     *
     * Bind `MOUSE_SCROLL` to receive the net vertical scroll for the frame in
     * `action.value`. Positive values scroll up and negative values scroll down.
     * The value is measured in wheel steps and can be fractional or exceed one
     * step in either direction. Scrolling alone never sets `pressed`, `released`
     * or `repeated`. Use `MOUSE_WHEEL_UP` and `MOUSE_WHEEL_DOWN` for button events.
     * While a key, mouse button or wheel trigger with the same action name is
     * active, `action.value` stays at 1 and the button flags follow that trigger.
     * Bind `MOUSE_SCROLL` to a separate action to receive every scroll delta.
     *
     * Pointer movement and accelerometer samples are delivered in separate callbacks,
     * both with `action_id == nil`. Pointer movement reports `hash("mouse")` or
     * `hash("touch")` and has pointer coordinates but no accelerometer fields.
     * Accelerometer samples report `hash("accelerometer")` and have `acc_x`, `acc_y`,
     * and `acc_z` but no pointer coordinates. If both occur in a frame, two callbacks
     * are delivered and each can be consumed independently. Check `source` to
     * distinguish these callbacks. Accelerometer samples are delivered even when
     * their values have not changed.
     *
     * @struct
     * @name on_input.action
     * @member source [type:hash] Input device category: `hash("keyboard")`, `hash("text")`, `hash("mouse")`, `hash("touch")`, `hash("gamepad")`, or `hash("accelerometer")`.
     * @member value? [type:number] Amount of input, usually 1 for buttons, between 0 and 1 for analogue input, or a signed delta for `MOUSE_SCROLL`. Absent for pointer movement, accelerometer samples, and text input.
     * @member pressed? [type:boolean] Whether the input was pressed this frame; absent for pointer movement, accelerometer samples, and text input.
     * @member released? [type:boolean] Whether the input was released this frame; absent for pointer movement, accelerometer samples, and text input.
     * @member repeated? [type:boolean] Whether the input was repeated this frame; absent for pointer movement, accelerometer samples, and text input.
     * @member x? [type:number] Pointer x-coordinate; absent for gamepad, key, text, and accelerometer input.
     * @member y? [type:number] Pointer y-coordinate; absent for gamepad, key, text, and accelerometer input.
     * @member screen_x? [type:number] Pointer x-coordinate in screen space; absent for gamepad, key, text, and accelerometer input.
     * @member screen_y? [type:number] Pointer y-coordinate in screen space; absent for gamepad, key, text, and accelerometer input.
     * @member dx? [type:number] Change in the pointer x-coordinate; absent for gamepad, key, text, and accelerometer input.
     * @member dy? [type:number] Change in the pointer y-coordinate; absent for gamepad, key, text, and accelerometer input.
     * @member screen_dx? [type:number] Change in the pointer x-coordinate in screen space; absent for gamepad, key, text, and accelerometer input.
     * @member screen_dy? [type:number] Change in the pointer y-coordinate in screen space; absent for gamepad, key, text, and accelerometer input.
     * @member acc_x? [type:number] Accelerometer x value, when present.
     * @member acc_y? [type:number] Accelerometer y value, when present.
     * @member acc_z? [type:number] Accelerometer z value, when present.
     * @member gamepad? [type:integer] Index of the gamepad that provided the input.
     * @member userid? [type:integer] Id of the user associated with the controller.
     * @member gamepad_guid? [type:string] SDL-compatible guid, supplied with a gamepad-connected action.
     * @member gamepad_guid_info? [type:on_input.gamepad_guid_info] Parsed guid information, supplied with a gamepad-connected action.
     * @member gamepad_unknown? [type:boolean] Whether the input originated from an unknown or unmapped gamepad.
     * @member gamepad_name? [type:string] Name of a connected gamepad.
     * @member gamepad_axis? [type:number[]] Axis values, supplied only for raw gamepad input.
     * @member gamepad_hats? [type:number[]] Hat values, supplied only for raw gamepad input.
     * @member gamepad_buttons? [type:number[]] Button values, supplied only for raw gamepad input.
     * @member touch? [type:on_input.touch[]] Touch inputs, one entry per finger.
     * @member text? [type:string] Text entered by a text action, or the current sequence for marked-text composition such as Japanese Kana.
     */

    /*# Touch input
     *
     * One touch entry in [ref:on_input.action].
     *
     * @struct
     * @name on_input.touch
     * @member id [type:integer] Identifier for the touch during its lifetime.
     * @member pressed [type:boolean] Whether the finger was pressed this frame.
     * @member released [type:boolean] Whether the finger was released this frame.
     * @member tap_count [type:integer] Number of taps, such as one for a single tap and two for a double tap.
     * @member x [type:number] Touch x-coordinate.
     * @member y [type:number] Touch y-coordinate.
     * @member screen_x [type:number] Touch x-coordinate in screen space.
     * @member screen_y [type:number] Touch y-coordinate in screen space.
     * @member dx [type:number] Change in the touch x-coordinate.
     * @member dy [type:number] Change in the touch y-coordinate.
     * @member screen_dx [type:number] Change in the touch x-coordinate in screen space.
     * @member screen_dy [type:number] Change in the touch y-coordinate in screen space.
     */

    /*# Gamepad guid information
     *
     * Parsed fields from a connected gamepad guid.
     *
     * @struct
     * @name on_input.gamepad_guid_info
     * @member vendor [type:integer] USB vendor id.
     * @member product [type:integer] USB product id.
     * @member bus [type:integer] Bus used to communicate with the device.
     * @member crc [type:integer] SDL CRC16 signature.
     * @member version [type:integer] Device or firmware version.
     */

    /*# [type:vector3] game object position
     *
     * The position of the game object.
     * The type of the property is vector3.
     *
     * @name position
     * @property
     * @examples
     *
     * How to query a game object's position, either as a vector3 or selecting a specific dimension:
     *
     * ```lua
     * function init(self)
     *   -- get position from "player"
     *   local pos = go.get("player", "position")
     *   local posx = go.get("player", "position.x")
     *   -- do something useful
     *   assert(pos.x == posx)
     * end
     * ```
     */

    /*# [type:quaternion] game object rotation
     *
     * The rotation of the game object.
     * The type of the property is quaternion.
     *
     * @name rotation
     * @property
     * @examples
     *
     * How to set a game object's rotation:
     *
     * ```lua
     * function init(self)
     *   -- set "player" rotation to 45 degrees around z.
     *   local rotz = vmath.quat_rotation_z(3.141592 / 4)
     *   go.set("player", "rotation", rotz)
     * end
     * ```
     */

    /*# [type:vector3] game object euler rotation
     *
     * The rotation of the game object expressed in Euler angles.
     * Euler angles are specified in degrees in the interval (-360, 360).
     * The type of the property is vector3.
     *
     * @name euler
     * @property
     * @examples
     *
     * How to set a game object's rotation with euler angles, either as a vector3 or selecting a specific dimension:
     *
     * ```lua
     * function init(self)
     *   -- set "player" euler z rotation component to 45 degrees around z.
     *   local rotz = 45
     *   go.set("player", "euler.z", rotz)
     *   local rot = go.get("player", "euler")
     *   -- do something useful
     *   assert(rot.z == rotz)
     * end
     * ```
     */

    /*# [type:number] game object scale
     *
     * The uniform scale of the game object. The type of the property is number.
     *
     * @name scale
     * @property
     * @examples
     *
     * How to scale a game object:
     *
     * ```lua
     * function init(self)
     *   -- Double the scaling on "player"
     *   local scale = go.get("player", "scale")
     *   go.set("player", "scale", scale * 2)
     * end
     * ```
     */

#define SCRIPT "GOScript"

    static uint32_t SCRIPT_TYPE_HASH = 0;

    using namespace dmPropertiesDDF;

    const char* SCRIPT_INSTANCE_TYPE_NAME = dmScript::SCRIPT_INSTANCE_NAME_GAMEOBJECT;

    const char* SCRIPT_FUNCTION_NAMES[MAX_SCRIPT_FUNCTION_COUNT] =
    {
        "init",
        "final",
        "update",
        "late_update",
        "fixed_update",
        "on_message",
        "on_input",
        "on_reload"
    };

    CompScriptWorld::CompScriptWorld(uint32_t max_instance_count)
    : m_Instances()
    , m_ScriptWorld(0x0)
    , m_Collection(0x0)
    {
        m_Instances.SetCapacity(max_instance_count);
    }

    static Script* GetScript(lua_State *L)
    {
        int top = lua_gettop(L);
        (void)top;
        dmScript::GetInstance(L);
        Script* script = (Script*)dmScript::ToUserType(L, -1, SCRIPT_TYPE_HASH);
        // Clear stack and return
        lua_pop(L, 1);
        assert(top == lua_gettop(L));
        return script;
    }

    static int ScriptGetURL(lua_State* L)
    {
        dmMessage::URL url;
        dmMessage::ResetURL(&url);
        dmScript::PushURL(L, url);
        return 1;
    }

    static int ScriptResolvePath(lua_State* L)
    {
        const char* path = luaL_checkstring(L, 2);
        dmScript::PushHash(L, dmHashString64(path));
        return 1;
    }

    static int ScriptIsValid(lua_State* L)
    {
        Script* script = (Script*)lua_touserdata(L, 1);
        lua_pushboolean(L, script != 0x0 && script->m_LuaModule != 0x0);
        return 1;
    }

    static const luaL_reg Script_methods[] =
    {
        {0,0}
    };

    static const luaL_reg Script_meta[] =
    {
        {dmScript::META_TABLE_GET_URL,      ScriptGetURL},
        {dmScript::META_TABLE_RESOLVE_PATH, ScriptResolvePath},
        {dmScript::META_TABLE_IS_VALID,     ScriptIsValid},
        {0, 0}
    };

    static ScriptInstance* AsScriptInstance(void* userdata)
    {
        ScriptInstance* instance = (ScriptInstance*)userdata;
        assert(instance && instance->m_ScriptInstance.m_Type == dmScript::SCRIPT_INSTANCE_TYPE_GAMEOBJECT);
        return instance;
    }

    static ScriptInstance* ScriptInstance_Check(lua_State* L, int index)
    {
        void* userdata = dmScript::CheckUserType(L, index, dmScript::SCRIPT_INSTANCE_TYPE_GAMEOBJECT, "You can only access go.* functions and values from a script instance (.script file)");
        return AsScriptInstance(userdata);
    }

    static ScriptInstance* ScriptInstance_Check(lua_State *L)
    {
        dmScript::GetInstance(L);
        ScriptInstance* i = ScriptInstance_Check(L, -1);
        lua_pop(L, 1);
        return i;
    }

    static int ScriptInstance_tostring (lua_State *L)
    {
        lua_pushfstring(L, "Script: %p", lua_touserdata(L, 1));
        return 1;
    }

    static int ScriptInstance_index(lua_State *L)
    {
        ScriptInstance* i = AsScriptInstance(lua_touserdata(L, 1));

        // Try to find value in instance data
        lua_rawgeti(L, LUA_REGISTRYINDEX, i->m_ScriptDataReference);
        lua_pushvalue(L, 2);
        lua_gettable(L, -2);
        return 1;
    }

    static int ScriptInstance_newindex(lua_State *L)
    {
        int top = lua_gettop(L);

        ScriptInstance* i = AsScriptInstance(lua_touserdata(L, 1));

        lua_rawgeti(L, LUA_REGISTRYINDEX, i->m_ScriptDataReference);
        lua_pushvalue(L, 2);
        lua_pushvalue(L, 3);
        lua_settable(L, -3);
        lua_pop(L, 1);

        assert(top == lua_gettop(L));

        return 0;
    }

    static dmMessage::URL GetScriptInstanceURL(const ScriptInstance* instance)
    {
        const dmMessage::URL& url = dmScript::GetURL(&instance->m_ScriptInstance);
        if (url.m_Socket)
        {
            return url;
        }

        return GetComponentURL(instance->m_World->m_Collection->m_HCollection, instance->m_Instance, instance->m_ComponentIndex);
    }

    static void ScriptInstanceGetURLCB(lua_State* L, dmMessage::URL* out_url)
    {
        *out_url = GetScriptInstanceURL(ScriptInstance_Check(L));
    }

    static void ResolveGameObjectPath(void* user_data, const char* path, uint32_t path_size, dmhash_t* out_hash)
    {
        Instance* instance = ResolveScriptInstance((ScriptInstance*)user_data);
        *out_hash = GetAbsoluteIdentifier(instance, path, path_size);
    }

    static dmScript::URLResolveParams GetURLResolveParams(ScriptInstance* instance)
    {
        dmScript::URLResolveParams params;
        params.m_Sender = GetScriptInstanceURL(instance);
        params.m_ResolvePath = ResolveGameObjectPath;
        params.m_UserData = instance;
        return params;
    }

    static dmhash_t ScriptInstanceResolvePathCB(uintptr_t resolve_user_data, const char* path) {
        ScriptInstance* i = (ScriptInstance*)resolve_user_data;
        Instance* instance = ResolveScriptInstance(i);
        if (path != 0x0 && *path != 0)
        {
            return GetAbsoluteIdentifier(instance, path);
        }
        else
        {
            return instance->m_Identifier;
        }
    }

    static int ScriptInstanceGetURL(lua_State* L)
    {
        ScriptInstance* instance = AsScriptInstance(lua_touserdata(L, 1));
        if (!instance->m_Instance)
        {
            return 0;
        }

        dmScript::PushURL(L, GetScriptInstanceURL(instance));
        return 1;
    }

    static int ScriptInstanceGetUserData(lua_State* L)
    {
        ScriptInstance* i = AsScriptInstance(lua_touserdata(L, 1));
        lua_pushlightuserdata(L, i);
        return 1;
    }

    static int ScriptInstanceResolvePath(lua_State* L)
    {
        ScriptInstance* i = AsScriptInstance(lua_touserdata(L, 1));
        Instance* instance = ResolveScriptInstance(i);
        const char* path = luaL_checkstring(L, 2);

        if (path != 0x0 && *path != 0)
        {
            dmScript::PushHash(L, GetAbsoluteIdentifier(instance, path));
        }
        else
        {
            dmScript::PushHash(L, instance->m_Identifier);
        }
        return 1;
    }

    bool IsScriptInstanceValid(HScriptInstance script)
    {
        return script && IsValid(script->m_Instance);
    }

    static int ScriptInstanceIsValid(lua_State* L)
    {
        ScriptInstance* i = AsScriptInstance(lua_touserdata(L, 1));
        lua_pushboolean(L, IsScriptInstanceValid(i));
        return 1;
    }

    static int ScriptGetInstanceContextTableRef(lua_State* L)
    {
        DM_LUA_STACK_CHECK(L, 1);

        const int self_index = 1;

        ScriptInstance* i = AsScriptInstance(lua_touserdata(L, self_index));
        lua_pushnumber(L, i ? i->m_ContextTableReference : LUA_NOREF);

        return 1;
    }

    static int ScriptGetInstanceDataTableRef(lua_State* L)
    {
        DM_LUA_STACK_CHECK(L, 1);

        ScriptInstance* i = AsScriptInstance(lua_touserdata(L, 1));
        lua_pushnumber(L, i ? i->m_ScriptDataReference : LUA_NOREF);

        return 1;
    }

    static int ScriptGetUniqueScriptId(lua_State* L)
    {
        ScriptInstance* inst = AsScriptInstance(lua_touserdata(L, 1));
        lua_pushinteger(L, (lua_Integer)inst->m_UniqueScriptId);
        return 1;
    }

    static const luaL_reg ScriptInstance_methods[] =
    {
        {0,0}
    };

    static const luaL_reg ScriptInstance_meta[] =
    {
        {"__tostring",                                  ScriptInstance_tostring},
        {"__index",                                     ScriptInstance_index},
        {"__newindex",                                  ScriptInstance_newindex},
        {dmScript::META_TABLE_GET_URL,                  ScriptInstanceGetURL},
        {dmScript::META_TABLE_GET_USER_DATA,            ScriptInstanceGetUserData},
        {dmScript::META_TABLE_RESOLVE_PATH,             ScriptInstanceResolvePath},
        {dmScript::META_TABLE_IS_VALID,                 ScriptInstanceIsValid},
        {dmScript::META_GET_INSTANCE_CONTEXT_TABLE_REF, ScriptGetInstanceContextTableRef},
        {dmScript::META_GET_INSTANCE_DATA_TABLE_REF,    ScriptGetInstanceDataTableRef},
        {dmScript::META_GET_UNIQUE_SCRIPT_ID,           ScriptGetUniqueScriptId},
        {0, 0}
    };

    /**
     * Get instance utility function helper.
     * The function will use the default "this" instance by default
     * but if lua_gettop(L) == instance_arg, i.e. an instance reference is specified,
     * the argument instance_arg will be resolved to an instance. The function
     * only accepts instances in "this" collection. Otherwise a lua-error will be raised.
     * @param L lua state
     * @param instance_arg lua-arg
     * @return instance handler
     */
    static Instance* ResolveInstance(lua_State* L, int instance_arg, Collection** out_collection)
    {
        ScriptInstance* i = ScriptInstance_Check(L);
        Collection* collection = i->m_World->m_Collection;
        if (out_collection)
        {
            *out_collection = collection;
        }

        int type = lua_gettop(L) == instance_arg ? lua_type(L, instance_arg) : LUA_TNIL;
        if (type == LUA_TNIL)
        {
            return GetInstanceFromHandle(collection, i->m_Instance);
        }

        const dmhash_t* path;
        const dmMessage::URL* url;
        dmMessage::URL receiver;
        if (type == LUA_TUSERDATA)
        {
            path = dmScript::ToURLPath(L, instance_arg, &url);
            if (!path)
            {
                dmScript::RaiseURLResolveError(L, instance_arg, dmScript::URL_RESOLVE_INVALID_TYPE);
                return 0;
            }
        }
        else
        {
            dmScript::ResolveURL(L, instance_arg, &receiver, GetURLResolveParams(i));
            path = &receiver.m_Path;
            url = &receiver;
        }

        if (url && url->m_Socket != collection->m_ComponentSocket)
        {
            luaL_error(L, "function called can only access instances within the same collection.");
        }

        Instance* instance = GetInstanceFromIdentifier(collection, *path);
        if (!instance)
        {
            luaL_error(L, "Instance %s not found", lua_tostring(L, instance_arg));
        }

        return instance;
    }

    int RaiseComponentLookupError(lua_State* L, int index, ComponentLookupResult result, const dmMessage::URL& receiver,
                                  const char* component_ext, const char* actual_type)
    {
        switch (result)
        {
            case COMPONENT_LOOKUP_WRONG_COLLECTION:
            {
                return luaL_error(L, "function called can only access instances within the same collection.");
            }
            case COMPONENT_LOOKUP_INSTANCE_NOT_FOUND:
            {
                return luaL_error(L, "Instance %s not found", lua_tostring(L, index));
            }
            case COMPONENT_LOOKUP_COMPONENT_NOT_FOUND:
            {
                char buffer[128];
                return luaL_error(L, "The component could not be found: '%s'", dmScript::UrlToString(&receiver, buffer, sizeof(buffer)));
            }
            case COMPONENT_LOOKUP_UNKNOWN_TYPE:
            {
                return luaL_error(L, "Component type '%s' not found", component_ext);
            }
            case COMPONENT_LOOKUP_WRONG_TYPE:
            {
                return luaL_error(L, "Component expected to be of type '%s' but was '%s'", component_ext, actual_type);
            }
            case COMPONENT_LOOKUP_OK:
            {
                return 0;
            }
        }

        assert(false);
        return 0;
    }

    static void CheckComponentFromURL(lua_State* L, int index, HCollection hcollection, dmMessage::HSocket sender_socket, const dmMessage::URL& receiver,
                                      const char* component_ext, HComponent* out_component, dmMessage::URL* url, HComponentWorld* out_world)
    {
        if (sender_socket != receiver.m_Socket)
        {
            RaiseComponentLookupError(L, index, COMPONENT_LOOKUP_WRONG_COLLECTION, receiver, component_ext, 0);
            return;
        }

        const char* actual_type = 0;
        ComponentLookupResult result = GetComponentFromURL(hcollection, receiver, component_ext, out_component, out_world, &actual_type);
        if (result != COMPONENT_LOOKUP_OK)
        {
            if (result != COMPONENT_LOOKUP_COMPONENT_NOT_FOUND || component_ext || (out_component && *out_component))
            {
                RaiseComponentLookupError(L, index, result, receiver, component_ext, actual_type);
                return;
            }

            if (out_world)
            {
                *out_world = 0;
            }
        }

        if (url)
        {
            *url = receiver;
        }
    }

    void GetComponentFromLua(lua_State* L, int index, HCollection hcollection, const char* component_ext, dmGameObject::HComponent* out_component, dmMessage::URL* url, dmGameObject::HComponentWorld* out_world)
    {
        dmMessage::URL sender;
        dmMessage::URL receiver;
        dmScript::URLResolveResult resolve_result = dmScript::TryResolveURL(L, index, &receiver, &sender);
        if (resolve_result != dmScript::URL_RESOLVE_OK)
        {
            dmScript::RaiseURLResolveError(L, index, resolve_result);
            return;
        }

        CheckComponentFromURL(L, index, hcollection, sender.m_Socket, receiver, component_ext, out_component, url, out_world);
    }

    HGameObject PushComponentCaller(lua_State* L, int index, const char* component_ext, HComponent* out_component, dmMessage::URL* url, HComponentWorld* out_world)
    {
        // Anchor the target before pushing self, including negative indices and omitted arguments.
        lua_pushvalue(L, index);
        dmScript::URLResolveParams caller;
        HGameObject instance = PushScriptInstance(L, &caller, 0);
        dmMessage::URL receiver;
        dmScript::URLResolveResult result = dmScript::TryResolveURL(L, -2, &receiver, caller);
        if (result != dmScript::URL_RESOLVE_OK)
        {
            lua_pop(L, 2);
            dmScript::RaiseURLResolveError(L, index, result);
            return 0;
        }

        CheckComponentFromURL(L, -2, GetCollection(instance), caller.m_Sender.m_Socket, receiver, component_ext, out_component, url, out_world);
        lua_remove(L, -2);
        return instance;
    }

    static HGameObject PushScriptInstance(lua_State* L, uint32_t script_instance_type_hash, dmScript::URLResolveParams* out_params, HScriptInstance* out_script)
    {
        DM_LUA_STACK_CHECK(L, 1);

        if (out_script)
        {
            *out_script = 0;
        }

        dmScript::GetInstance(L);
        if (lua_type(L, -1) != LUA_TUSERDATA)
        {
            return 0;
        }

        uint32_t user_type_hash = dmScript::GetUserType(L, -1);
        if (script_instance_type_hash != 0 && user_type_hash != script_instance_type_hash)
        {
            return 0;
        }

        if (user_type_hash == dmScript::SCRIPT_INSTANCE_TYPE_GAMEOBJECT)
        {
            ScriptInstance* script_instance = AsScriptInstance(lua_touserdata(L, -1));
            HGameObject instance = script_instance->m_Instance;
            if (out_params && instance)
            {
                *out_params = GetURLResolveParams(script_instance);
            }

            if (out_script)
            {
                *out_script = script_instance;
            }

            return instance;
        }

        if (!lua_getmetatable(L, -1))
        {
            return 0;
        }

        lua_pushlstring(L, META_TABLE_GET_GAME_OBJECT, sizeof(META_TABLE_GET_GAME_OBJECT) - 1);
        lua_rawget(L, -2);
        ScriptInstanceGameObjectResolver* resolver = (ScriptInstanceGameObjectResolver*)lua_touserdata(L, -1);
        if (!lua_islightuserdata(L, -1) || resolver == 0 || resolver->m_GetInstance == 0)
        {
            lua_pop(L, 2);
            return 0;
        }

        void* script_instance = lua_touserdata(L, -3);
        HGameObject instance = resolver->m_GetInstance(script_instance);
        lua_pop(L, 2);
        if (out_params && instance)
        {
            dmScript::GetLuaURLResolveParams(L, lua_gettop(L), user_type_hash, out_params);
        }

        return instance;
    }

    HInstance GetInstanceFromLua(lua_State* L)
    {
        return GetInstanceFromLua(L, 0u);
    }

    HInstance PushScriptInstance(lua_State* L, dmScript::URLResolveParams* out_params, HScriptInstance* out_script)
    {
        HInstance instance = PushScriptInstance(L, 0, out_params, out_script);
        if (!instance)
        {
            lua_pop(L, 1);
            luaL_error(L, "no instance could be found in the current script environment");
        }

        return instance;
    }

    HInstance GetInstanceFromLua(lua_State* L, uint32_t script_instance_type_hash)
    {
        HInstance instance = PushScriptInstance(L, script_instance_type_hash, 0, 0);
        lua_pop(L, 1);
        return instance;
    }

    Result PostScriptMessage(const dmDDF::Descriptor* payload_descriptor, const uint8_t* payload, uint32_t payload_size, const dmMessage::URL* sender, const dmMessage::URL* receiver, int function_ref, bool unref_function_after_call)
    {
        dmArray<uint8_t> msg_buffer;
        msg_buffer.EnsureSize(sizeof(dmGameObjectDDF::ScriptMessage) + payload_size);

        dmGameObjectDDF::ScriptMessage* script_msg = (dmGameObjectDDF::ScriptMessage*)msg_buffer.Begin();
        script_msg->m_PayloadSize = payload_size;
        script_msg->m_DescriptorHash = payload_descriptor->m_NameHash;
        script_msg->m_Function = function_ref;
        script_msg->m_UnrefFunction = unref_function_after_call;

        uint8_t* message_payload = msg_buffer.Begin() + sizeof(dmGameObjectDDF::ScriptMessage);
        memcpy(message_payload, payload, payload_size);

        dmDDF::Descriptor* descriptor = dmGameObjectDDF::ScriptMessage::m_DDFDescriptor;
        dmMessage::Result result = Post(sender, receiver, descriptor->m_NameHash, 0, 0,
                                        (uintptr_t)descriptor, msg_buffer.Begin(), msg_buffer.Size(), 0);

        if (dmMessage::RESULT_OK != result)
        {
            DM_HASH_REVERSE_MEM(hash_ctx, 512);
            dmLogError("Failed to send message %s to %s:%s/%s", dmHashReverseSafe64Alloc(&hash_ctx, descriptor->m_NameHash), dmMessage::GetSocketName(receiver->m_Socket), dmHashReverseSafe64Alloc(&hash_ctx, receiver->m_Path), dmHashReverseSafe64Alloc(&hash_ctx, receiver->m_Fragment));
            return RESULT_UNKNOWN_ERROR;
        }
        return RESULT_OK;
    }

    Result PostScriptUnrefMessage(const dmMessage::URL* sender, const dmMessage::URL* receiver, int reference)
    {
        dmGameObjectDDF::ScriptUnrefMessage msg = {};
        msg.m_Reference = reference;

        dmDDF::Descriptor* descriptor = dmGameObjectDDF::ScriptUnrefMessage::m_DDFDescriptor;
        dmMessage::Result result = Post(sender, receiver, descriptor->m_NameHash, 0, 0, (uintptr_t)descriptor, &msg, sizeof(msg), 0);

        if (dmMessage::RESULT_OK != result)
        {
            DM_HASH_REVERSE_MEM(hash_ctx, 512);
            dmLogError("Failed to send message %s to %s:%s/%s",
                dmHashReverseSafe64Alloc(&hash_ctx, descriptor->m_NameHash),
                dmMessage::GetSocketName(receiver->m_Socket),
                dmHashReverseSafe64Alloc(&hash_ctx, receiver->m_Path),
                dmHashReverseSafe64Alloc(&hash_ctx, receiver->m_Fragment));
            return RESULT_UNKNOWN_ERROR;
        }
        return RESULT_OK;
    }

    /*# gets a named property of the specified game object or component
     *
     * @name go.get
     * @param url [type:string|hash|url] url of the game object or component having the property
     * @param property [type:string|hash] id of the property to retrieve
     * @param [options] [type:go.property_options] optional property access options
     * @return value [type:number|boolean|hash|string|url|vector3|vector4|quaternion|resource_data] the value of the specified property
     *
     * @examples
     * Get a property "speed" from a script "player", the property must be declared in the player-script:
     *
     * ```lua
     * go.property("speed", 50)
     * ```
     *
     * Then in the calling script (assumed to belong to the same game object, but does not have to):
     *
     * ```lua
     * local speed = go.get("#player", "speed")
     * ```
     *
     * @examples
     * Get a value in a material property array
     *
     * ```lua
     * -- get the first vector4 in the array: example[0] (the glsl indices are 0-based)
     * go.get(url, "example", {index=1})
     *
     * -- get the last vector4 in the array: example[15] (the glsl indices are 0-based)
     * go.get(url, "example", {index=16})
     *
     * -- get an element of a vector4 in the array: example[0].x (the glsl indices are 0-based)
     * go.get(url, "example.x", {index=1})
     * ```
     *
     * Getting all values in a material property array as a table
     *
     * ```lua
     * -- get all vector4's in the constant array
     * go.get(url, "example")
     * -- result: { vector4, vector4, ... }
     *
     * -- get all elements of the vector4's from an array
     * go.get(url, "example.x")
     * -- result: { number1, number2, ... }
     * ```
     *
     * @examples
     * Get a named property
     *
     * ```lua
     * -- get the resource of a certain gui font
     * local font_hash = go.get("#gui", "fonts", {key = "system_font_BIG"})
     * ```
     *
     * @examples
     * Get a property from a sub-component, using the "keys" options table
     * 
     * ```lua
     * -- Addressing the first level of a component:
     * go.get("#particlefx", "material", { keys = { "cone_emitter" } })
     * ```
     *
     * @examples
     * Get a property into a deeper sub-hierarchy (if the component supports it).
     *
     * ```lua
     * -- Note: There is currently no component that supports this, but a custom component could.
     * go.get("#my_component", "some_property", { keys = { "root", "child_node" } })
     * ```
     */
    int Script_Get(lua_State* L)
    {
        ScriptInstance* i = ScriptInstance_Check(L);
        Collection* collection = i->m_World->m_Collection;
        dmMessage::URL target;
        dmScript::ResolveURL(L, 1, &target, GetURLResolveParams(i));
        DM_HASH_REVERSE_MEM(hash_ctx, 256);
        if (target.m_Socket != collection->m_ComponentSocket)
        {
            return luaL_error(L, "go.get can only access instances within the same collection.");
        }
        dmhash_t property_id = 0;
        if (lua_isstring(L, 2))
        {
            property_id = dmHashString64(lua_tostring(L, 2));
        }
        else
        {
            property_id = dmScript::CheckHash(L, 2);
        }
        Instance* target_instance = GetInstanceFromIdentifier(collection, target.m_Path);
        if (target_instance == 0)
        {
            return luaL_error(L, "Could not find any instance with id '%s'.", dmHashReverseSafe64Alloc(&hash_ctx, target.m_Path));
        }

        LuaToPropertyOptionsResult options_result = {};

        // Options table
        if (lua_gettop(L) > 2)
        {
            dmGameObject::LuaToPropertyOptions(L, 3, &options_result);
        }

        dmGameObject::PropertyDesc property_desc;
        dmGameObject::PropertyResult result = dmGameObject::GetProperty(collection, target_instance, target.m_Fragment, property_id, options_result.m_Options, property_desc);
        if (result == dmGameObject::PROPERTY_RESULT_OK && !options_result.m_IndexRequested && property_desc.m_ValueType == dmGameObject::PROP_VALUE_ARRAY && property_desc.m_ArrayLength > 1)
        {
            lua_newtable(L);

            dmGameObject::PropertyOptions get_arrayed_property_opts;
            dmGameObject::AddPropertyOptionsIndex(&get_arrayed_property_opts, 0);

            // We already have the first value, so no need to get it again.
            // But we do need to check the result, we could still get errors even if the result is OK
            int handle_go_get_result = CheckGetPropertyResult(L, "go", result, property_desc, property_id, target, get_arrayed_property_opts, options_result.m_IndexRequested, options_result.m_KeysRequested);
            if (handle_go_get_result != 1)
            {
                return handle_go_get_result;
            }
            lua_rawseti(L, -2, 1);

            // Get the rest of the array elements and check each result individually
            for (int i = 1; i < property_desc.m_ArrayLength; ++i)
            {
                SetPropertyOptionsByIndex(&get_arrayed_property_opts, 0, i);
                result                   = dmGameObject::GetProperty(collection, target_instance, target.m_Fragment, property_id, get_arrayed_property_opts, property_desc);
                handle_go_get_result     = CheckGetPropertyResult(L, "go", result, property_desc, property_id, target, get_arrayed_property_opts, options_result.m_IndexRequested, options_result.m_KeysRequested);

                if (handle_go_get_result != 1)
                {
                    return handle_go_get_result;
                }
                lua_rawseti(L, -2, i + 1);
            }

            return 1;
        }

        return CheckGetPropertyResult(L, "go", result, property_desc, property_id, target, options_result.m_Options, options_result.m_IndexRequested, options_result.m_KeysRequested);
    }

    /*# sets a named property of the specified game object or component, or a material constant
     *
     * @name go.set
     * @param url [type:string|hash|url] url of the game object or component having the property
     * @param property [type:string|hash] id of the property to set
     * @param value [type:number|boolean|hash|string|url|vector3|vector4|quaternion|matrix4|resource_data] the value to set
     * @param [options] [type:go.property_options] optional property access options
     * @examples
     *
     * Set a property "speed" of a script "player", the property must be declared in the player-script:
     *
     * ```lua
     * go.property("speed", 50)
     * ```
     *
     * Then in the calling script (assumed to belong to the same game object, but does not have to):
     *
     * ```lua
     * go.set("#player", "speed", 100)
     * ```
     *
     * Set a material constant of type User Matrix4:
     *
     * ```lua
     * local transform = vmath.matrix4()
     * go.set("#model", "matrix4_constant", transform)
     * ```
     *
     * @examples
     * Set a vector4 in a material property array
     *
     * ```lua
     * -- set the first vector4 in the array: example[0] = v (the glsl indices are 0-based)
     * go.set(url, "example", vmath.vector4(1,1,1,1), {index=1})
     *
     * -- set the last vector4 in the array: example[15] = v (the glsl indices are 0-based)
     * go.set(url, "example", vmath.vector4(2,2,2,2), {index=16})
     *
     * -- set an element of a vector4 in the array: example[0].x = 7 (the glsl indices are 0-based)
     * go.set(url, "example.x", 7, {index=1})
     * ```
     *
     * Set a material property array by a table of vector4
     *
     * ```lua
     * -- set the first two vector4's in the array
     * -- if the array has more than two elements in the array they will not be set
     * go.set(url, "example", { vmath.vector4(1,1,1,1), vmath.vector4(2,2,2,2) })
     * ```
     *
     * @examples
     * Set a named property
     *
     * ```lua
     * go.property("big_font", resource.font())
     *
     * function init(self)
     *     go.set("#gui", "fonts", self.big_font, {key = "system_font_BIG"})
     * end
     * ```
     *
     * @examples
     * Set a property on a sub-component, using the "keys" options table
     * 
     * ```lua
     * go.property("my_material", resource.material)
     * function init(self)
     *     go.set("#particlefx", "material", self.my_material, { keys = { "cone_emitter" } })
     * end
     * ```
     *
     * @examples
     * Set a property in a deeper sub-hierarchy (if the component supports it).
     *
     * ```lua
     * -- Note: There is currently no component that supports this, but a custom component could.
     * go.set("#my_component", "some_property", some_value, { keys = { "root", "child_node" } })
     * ```
     */
    int Script_Set(lua_State* L)
    {
        DM_LUA_STACK_CHECK(L, 0);

        DM_HASH_REVERSE_MEM(hash_ctx, 256);
        ScriptInstance* i = ScriptInstance_Check(L);
        Collection* collection = i->m_World->m_Collection;
        dmMessage::URL target;
        dmScript::ResolveURL(L, 1, &target, GetURLResolveParams(i));
        if (target.m_Socket != collection->m_ComponentSocket)
        {
            luaL_error(L, "go.set can only access instances within the same collection.");
        }
        dmhash_t property_id = 0;

        if (lua_isstring(L, 2))
        {
            property_id = dmHashString64(lua_tostring(L, 2));
        }
        else
        {
            property_id = dmScript::CheckHash(L, 2);
        }

        Instance* target_instance = GetInstanceFromIdentifier(collection, target.m_Path);
        if (target_instance == 0)
        {
            return luaL_error(L, "could not find any instance with id '%s'.", dmHashReverseSafe64Alloc(&hash_ctx, target.m_Path));
        }
        HInstance htarget = GetInstanceHandle(collection, target_instance);

        LuaToPropertyOptionsResult options_result = {};

        if (lua_gettop(L) > 3)
        {
            LuaToPropertyOptions(L, 4, &options_result);
        }

        if (lua_istable(L, 3))
        {
            lua_pushvalue(L, 3);
            lua_pushnil(L);
            while (lua_next(L, -2) != 0)
            {
                if (!lua_isnumber(L, -2))
                {
                    return luaL_error(L, "Trying to set property value '%s' as array with a non-integer key.", dmHashReverseSafe64Alloc(&hash_ctx, property_id));
                }

                int32_t table_index_lua = lua_tonumber(L, -2);

                if (table_index_lua < 1)
                {
                    return luaL_error(L, "Trying to set property value '%s' as array with a negative key (%d) is not permitted.", dmHashReverseSafe64Alloc(&hash_ctx, property_id), table_index_lua);
                }

                dmGameObject::PropertyVar property_var;
                dmGameObject::PropertyResult result = dmGameObject::LuaToVar(L, -1, property_var);

                dmGameObject::PropertyOptions set_arrayed_property_opts;
                dmGameObject::AddPropertyOptionsIndex(&set_arrayed_property_opts, 0);

                SetPropertyOptionsByIndex(&set_arrayed_property_opts, 0, table_index_lua - 1);

                if (result == PROPERTY_RESULT_OK)
                {
                    result = dmGameObject::SetProperty(collection, target_instance, target.m_Fragment, property_id, set_arrayed_property_opts, property_var);
                    if (result != PROPERTY_RESULT_OK)
                    {
                        return dmGameObject::HandleGoSetResult(L, result, property_id, htarget, target, set_arrayed_property_opts);
                    }
                }

                lua_pop(L, 1);
            }
            lua_pop(L, 1);
        }
        else
        {
            dmGameObject::PropertyVar property_var;
            dmGameObject::PropertyResult result = dmGameObject::LuaToVar(L, 3, property_var);

            if (result == PROPERTY_RESULT_OK)
            {
                result = dmGameObject::SetProperty(collection, target_instance, target.m_Fragment, property_id, options_result.m_Options, property_var);
            }

            return dmGameObject::HandleGoSetResult(L, result, property_id, htarget, target, options_result.m_Options);
        }

        return 0;
    }

    /*# gets the position of a game object instance
     * The position is relative the parent (if any). Use [ref:go.get_world_position] to retrieve the global world position.
     *
     * @name go.get_position
     * @replaces request_transform transform_response
     * @param [id] [type:string|hash|url] optional id of the game object instance to get the position for, by default the instance of the calling script
     * @return position [type:vector3] instance position
     * @examples
     *
     * Get the position of the game object instance the script is attached to:
     *
     * ```lua
     * local p = go.get_position()
     * ```
     *
     * Get the position of another game object instance "my_gameobject":
     *
     * ```lua
     * local pos = go.get_position("my_gameobject")
     * ```
     */
    int Script_GetPosition(lua_State* L)
    {
        Collection* collection;
        Instance* instance = ResolveInstance(L, 1, &collection);
        dmScript::PushVector3(L, dmVMath::Vector3(dmGameObject::GetPosition(collection, instance)));
        return 1;
    }

    /*# gets the rotation of the game object instance
     * The rotation is relative to the parent (if any). Use [ref:go.get_world_rotation] to retrieve the global world rotation.
     *
     * @name go.get_rotation
     * @param [id] [type:string|hash|url] optional id of the game object instance to get the rotation for, by default the instance of the calling script
     * @return rotation [type:quaternion] instance rotation
     * @examples
     *
     * Get the rotation of the game object instance the script is attached to:
     *
     * ```lua
     * local r = go.get_rotation()
     * ```
     *
     * Get the rotation of another game object instance with id "x":
     *
     * ```lua
     * local r = go.get_rotation("x")
     * ```
     */
    int Script_GetRotation(lua_State* L)
    {
        Collection* collection;
        Instance* instance = ResolveInstance(L, 1, &collection);
        dmScript::PushQuat(L, dmGameObject::GetRotation(collection, instance));
        return 1;
    }

     /*# gets the 3D scale factor of the game object instance
     * The scale is relative the parent (if any). Use [ref:go.get_world_scale] to retrieve the global world 3D scale factor.
     *
     * @name go.get_scale
     * @param [id] [type:string|hash|url] optional id of the game object instance to get the scale for, by default the instance of the calling script
     * @return scale [type:vector3] instance scale factor
     * @examples
     *
     * Get the scale of the game object instance the script is attached to:
     *
     * ```lua
     * local s = go.get_scale()
     * ```
     *
     * Get the scale of another game object instance with id "x":
     *
     * ```lua
     * local s = go.get_scale("x")
     * ```
     */
    static int Script_GetScale(lua_State* L)
    {
        Collection* collection;
        Instance* instance = ResolveInstance(L, 1, &collection);
        dmScript::PushVector3(L, dmGameObject::GetScale(collection, instance));
        return 1;
    }

    /*# gets the uniform scale factor of the game object instance
     * The uniform scale is relative the parent (if any). If the underlying scale vector is non-uniform the min element of the vector is returned as the uniform scale factor.
     *
     * @name go.get_scale_uniform
     * @param [id] [type:string|hash|url] optional id of the game object instance to get the uniform scale for, by default the instance of the calling script
     * @return scale [type:number] uniform instance scale factor
     * @examples
     *
     * Get the scale of the game object instance the script is attached to:
     *
     * ```lua
     * local s = go.get_scale_uniform()
     * ```
     *
     * Get the uniform scale of another game object instance with id "x":
     *
     * ```lua
     * local s = go.get_scale_uniform("x")
     * ```
     */
    int Script_GetScaleUniform(lua_State* L)
    {
        Collection* collection;
        Instance* instance = ResolveInstance(L, 1, &collection);
        lua_pushnumber(L, dmGameObject::GetUniformScale(collection, instance));
        return 1;
    }

    /*# sets the position of the game object instance
     * The position is relative to the parent (if any). The global world position cannot be manually set.
     *
     * @name go.set_position
     * @param position [type:vector3] position to set
     * @param [id] [type:string|hash|url] optional id of the game object instance to set the position for, by default the instance of the calling script
     * @examples
     *
     * Set the position of the game object instance the script is attached to:
     *
     * ```lua
     * local p = ...
     * go.set_position(p)
     * ```
     *
     * Set the position of another game object instance with id "x":
     *
     * ```lua
     * local p = ...
     * go.set_position(p, "x")
     * ```
     */
    int Script_SetPosition(lua_State* L)
    {
        Collection* collection;
        Instance* instance = ResolveInstance(L, 2, &collection);
        dmVMath::Vector3* v = dmScript::CheckVector3(L, 1);
        dmGameObject::SetPosition(collection, instance, dmVMath::Point3(*v));
        return 0;
    }

    /*# sets the rotation of the game object instance
     * The rotation is relative to the parent (if any). The global world rotation cannot be manually set.
     *
     * @name go.set_rotation
     * @param rotation [type:quaternion] rotation to set
     * @param [id] [type:string|hash|url] optional id of the game object instance to get the rotation for, by default the instance of the calling script
     * @examples
     *
     * Set the rotation of the game object instance the script is attached to:
     *
     * ```lua
     * local r = ...
     * go.set_rotation(r)
     * ```
     *
     * Set the rotation of another game object instance with id "x":
     *
     * ```lua
     * local r = ...
     * go.set_rotation(r, "x")
     * ```
     */
    int Script_SetRotation(lua_State* L)
    {
        Collection* collection;
        Instance* instance = ResolveInstance(L, 2, &collection);
        dmVMath::Quat* q = dmScript::CheckQuat(L, 1);
        dmGameObject::SetRotation(collection, instance, *q);
        return 0;
    }

    /*# sets the scale factor of the game object instance
     * The scale factor is relative to the parent (if any). The global world scale factor cannot be manually set.
     *
     * [icon:attention] See <a href="/manuals/project-settings/#allow-dynamic-transforms">manual</a> to know how physics affected when setting scale from this function.
     *
     * @name go.set_scale
     * @param scale [type:number|vector3] vector or uniform scale factor, must be greater than 0
     * @param [id] [type:string|hash|url] optional id of the game object instance to get the scale for, by default the instance of the calling script
     * @examples
     *
     * Set the scale of the game object instance the script is attached to:
     *
     * ```lua
     * local s = vmath.vector3(2.0, 1.0, 1.0)
     * go.set_scale(s)
     * ```
     *
     * Set the scale of another game object instance with id "obj_id":
     *
     * ```lua
     * local s = 1.2
     * go.set_scale(s, "obj_id")
     * ```
     */
    static int Script_SetScale(lua_State* L)
    {
        Collection* collection;
        Instance* instance = ResolveInstance(L, 2, &collection);

        // Supports both vector and number
        Vector3* v = dmScript::ToVector3(L, 1);
        if (v != 0)
        {
            Vector3 scale = *v;
            if (scale.getX() <= 0.0f || scale.getY() <= 0.0f || scale.getZ() <= 0.0f)
            {
                return luaL_error(L, "Vector passed to go.set_scale contains components that are below or equal to zero");
            }
            dmGameObject::SetScale(collection, instance, scale);
            return 0;
        }

        lua_Number n = luaL_checknumber(L, 1);
        if (n <= 0.0)
        {
            return luaL_error(L, "The scale supplied to go.set_scale must be greater than 0.");
        }
        dmGameObject::SetScale(collection, instance, (float)n);
        return 0;
    }

    /*# sets the scale factor only for width and height (x and y) of the game object instance
     * The scale factor is relative to the parent (if any). The global world scale factor cannot be manually set.
     *
     * [icon:attention] See <a href="/manuals/project-settings/#allow-dynamic-transforms">manual</a> to know how physics affected when setting scale from this function.
     *
     * @name go.set_scale_xy
     * @param scale [type:number|vector3] vector or uniform scale factor, must be greater than 0
     * @param [id] [type:string|hash|url] optional id of the game object instance to get the scale for, by default the instance of the calling script
     * @examples
     *
     * Set the scale of the game object instance the script is attached to:
     *
     * ```lua
     * local s = vmath.vector3(2.0, 1.0, 5.0)
     * go.set_scale_xy(s) -- z will not be set here, only x and y
     * ```
     *
     * Set the scale of another game object instance with id "obj_id":
     *
     * ```lua
     * local s = 1.2
     * go.set_scale_xy(s, "obj_id") -- z will not be set here, only x and y
     * ```
     */
    static int Script_SetScaleXY(lua_State* L)
    {
        Collection* collection;
        Instance* instance = ResolveInstance(L, 2, &collection);

        // Supports both vector and number
        Vector3* v = dmScript::ToVector3(L, 1);
        if (v != 0)
        {
            Vector3 scale = *v;
            if (scale.getX() <= 0.0f || scale.getY() <= 0.0f)
            {
                return luaL_error(L, "Vector passed to go.set_scale_xy contains components that are below or equal to zero");
            }
            dmGameObject::SetScaleXY(collection, instance, scale.getX(), scale.getY());
            return 0;
        }

        lua_Number n = luaL_checknumber(L, 1);
        if (n <= 0.0)
        {
            return luaL_error(L, "The scale supplied to go.set_scale_xy must be greater than 0.");
        }
        float value = (float)n;
        dmGameObject::SetScaleXY(collection, instance, value, value);
        return 0;
    }

    /*# sets the parent for a specific game object instance
     * Sets the parent for a game object instance. This means that the instance will exist in the geometrical space of its parent,
     * like a basic transformation hierarchy or scene graph. If no parent is specified, the instance will be detached from any parent and exist in world
     * space.
     * This function will generate a `set_parent` message. It is not until the message has been processed that the change actually takes effect. This
     * typically happens later in the same frame or the beginning of the next frame. Refer to the manual to learn how messages are processed by the
     * engine.
     *
     * @name go.set_parent
     * @param [id] [type:string|hash|url] optional id of the game object instance to set parent for, defaults to the instance containing the calling script
     * @param [parent_id] [type:string|hash|url] optional id of the new parent game object, defaults to detaching game object from its parent
     * @param [keep_world_transform] [type:boolean] optional boolean, set to true to maintain the world transform when changing spaces. Defaults to false.
     * @examples
     *
     * Attach myself to another instance "my_parent":
     *
     * ```lua
     * go.set_parent(go.get_id(),go.get_id("my_parent"))
     * ```
     *
     * Attach an instance "my_instance" to another instance "my_parent":
     *
     * ```lua
     * go.set_parent(go.get_id("my_instance"),go.get_id("my_parent"))
     * ```
     *
     * Detach an instance "my_instance" from its parent (if any):
     *
     * ```lua
     * go.set_parent(go.get_id("my_instance"))
     * ```
     */
    int Script_SetParent(lua_State* L)
    {
        DM_LUA_STACK_CHECK(L,0);

        DM_HASH_REVERSE_MEM(hash_ctx, 256);
        ScriptInstance* i  = ScriptInstance_Check(L);

        const dmScript::URLResolveParams params = GetURLResolveParams(i);
        dmMessage::URL target;
        dmScript::ResolveURL(L, 1, &target, params);

        Collection* collection = i->m_World->m_Collection;
        if (target.m_Socket != collection->m_ComponentSocket)
        {
            return DM_LUA_ERROR("go.set_parent can only access instances within the same collection.");
        }

        Instance* child_instance  = dmGameObject::GetInstanceFromIdentifier(collection, target.m_Path);
        Instance* parent_instance = 0x0;

        if (!child_instance)
        {
            return DM_LUA_ERROR("Could not find any instance with id '%s'.", dmHashReverseSafe64Alloc(&hash_ctx, target.m_Path));
        }

        if (lua_gettop(L) > 1 && !lua_isnil(L, 2))
        {
            dmScript::ResolveURL(L, 2, &target, params);
            parent_instance = dmGameObject::GetInstanceFromIdentifier(collection, target.m_Path);

            if (!parent_instance)
            {
                return DM_LUA_ERROR("Could not find any instance with id '%s'.", dmHashReverseSafe64Alloc(&hash_ctx, target.m_Path));
            }

            if (target.m_Socket != collection->m_ComponentSocket)
            {
                return DM_LUA_ERROR("go.set_parent can only access instances within the same collection.");
            }
        }

        dmGameObjectDDF::SetParent ddf;
        ddf.m_KeepWorldTransform = lua_toboolean(L, 3);

        if (parent_instance)
        {
            ddf.m_ParentId = parent_instance->m_Identifier;
        }
        else
        {
            ddf.m_ParentId = 0;
        }

        dmMessage::URL receiver;
        receiver.m_Socket   = collection->m_ComponentSocket;
        receiver.m_Path     = child_instance->m_Identifier;
        receiver.m_Fragment = 0;

        if (dmMessage::RESULT_OK != dmMessage::Post(0x0, &receiver, dmGameObjectDDF::SetParent::m_DDFDescriptor->m_NameHash,
            0, (uintptr_t) dmGameObjectDDF::SetParent::m_DDFDescriptor,
            &ddf, sizeof(dmGameObjectDDF::SetParent), 0))
        {
            return DM_LUA_ERROR("Could not send parenting message!");
        }

        return 0;
    }

    /*# get the parent for a specific game object instance
     * Get the parent for a game object instance.
     *
     * @name go.get_parent
     * @param [id] [type:string|hash|url] optional id of the game object instance to get parent for, defaults to the instance containing the calling script
     * @return parent_id [type:hash|nil] parent instance or `nil`
     * @examples
     *
     * Get parent of the instance containing the calling script:
     *
     * ```lua
     * local parent_id = go.get_parent()
     * ```
     *
     * Get parent of the instance with id "x":
     *
     * ```lua
     * local parent_id = go.get_parent("x")
     * ```
     *
     */
    int Script_GetParent(lua_State* L)
    {
        Collection* collection;
        Instance* instance = ResolveInstance(L, 1, &collection);
        Instance* parent = dmGameObject::GetParent(collection, instance);
        if (parent != 0)
        {
            dmScript::PushHash(L, parent->m_Identifier);
        }
        else
        {
            lua_pushnil(L);
        }
        return 1;

    }

    /*# gets the game object instance world position
     * The function will return the world position calculated at the end of the previous frame.
     * To recalculate it within the current frame, use [ref:go.update_world_transform] on the instance before calling this.
     * Use [ref:go.get_position] to retrieve the position relative to the parent.
     *
     * @name go.get_world_position
     * @param [id] [type:string|hash|url] optional id of the game object instance to get the world position for, by default the instance of the calling script
     * @return position [type:vector3] instance world position
     * @examples
     *
     * Get the world position of the game object instance the script is attached to:
     *
     * ```lua
     * local p = go.get_world_position()
     * ```
     *
     * Get the world position of another game object instance with id "x":
     *
     * ```lua
     * local p = go.get_world_position("x")
     * ```
     */
    int Script_GetWorldPosition(lua_State* L)
    {
        Collection* collection;
        Instance* instance = ResolveInstance(L, 1, &collection);
        dmScript::PushVector3(L, dmVMath::Vector3(dmGameObject::GetWorldPosition(collection, instance)));
        return 1;
    }

    /*# gets the game object instance world rotation
     * The function will return the world rotation calculated at the end of the previous frame.
     * To recalculate it within the current frame, use [ref:go.update_world_transform] on the instance before calling this.
     * Use [ref:go.get_rotation] to retrieve the rotation relative to the parent.
     *
     * @name go.get_world_rotation
     * @param [id] [type:string|hash|url] optional id of the game object instance to get the world rotation for, by default the instance of the calling script
     * @return rotation [type:quaternion] instance world rotation
     * @examples
     *
     * Get the world rotation of the game object instance the script is attached to:
     *
     * ```lua
     * local r = go.get_world_rotation()
     * ```
     *
     * Get the world rotation of another game object instance with id "x":
     *
     * ```lua
     * local r = go.get_world_rotation("x")
     * ```
     */
    int Script_GetWorldRotation(lua_State* L)
    {
        Collection* collection;
        Instance* instance = ResolveInstance(L, 1, &collection);
        dmScript::PushQuat(L, dmGameObject::GetWorldRotation(collection, instance));
        return 1;
    }

    /*# gets the game object instance world 3D scale factor
     * The function will return the world 3D scale factor calculated at the end of the previous frame.
     * To recalculate it within the current frame, use [ref:go.update_world_transform] on the instance before calling this.
     * Use [ref:go.get_scale] to retrieve the 3D scale factor relative to the parent.
     * This vector is derived by decomposing the transformation matrix and should be used with care.
     * For most cases it should be fine to use [ref:go.get_world_scale_uniform] instead.
     *
     * @name go.get_world_scale
     * @param [id] [type:string|hash|url] optional id of the game object instance to get the world scale for, by default the instance of the calling script
     * @return scale [type:vector3] instance world 3D scale factor
     * @examples
     *
     * Get the world 3D scale of the game object instance the script is attached to:
     *
     * ```lua
     * local s = go.get_world_scale()
     * ```
     *
     * Get the world scale of another game object instance "x":
     *
     * ```lua
     * local s = go.get_world_scale("x")
     * ```
     */
    int Script_GetWorldScale(lua_State* L)
    {
        Collection* collection;
        Instance* instance = ResolveInstance(L, 1, &collection);
        dmScript::PushVector3(L, dmGameObject::GetWorldScale(collection, instance));
        return 1;
    }

    /*# gets the uniform game object instance world scale factor
     * The function will return the world scale factor calculated at the end of the previous frame.
     * To recalculate it within the current frame, use [ref:go.update_world_transform] on the instance before calling this.
     * Use [ref:go.get_scale_uniform] to retrieve the scale factor relative to the parent.
     *
     * @name go.get_world_scale_uniform
     * @param [id] [type:string|hash|url] optional id of the game object instance to get the world scale for, by default the instance of the calling script
     * @return scale [type:number] instance world scale factor
     * @examples
     *
     * Get the world scale of the game object instance the script is attached to:
     *
     * ```lua
     * local s = go.get_world_scale_uniform()
     * ```
     *
     * Get the world scale of another game object instance with id "x":
     *
     * ```lua
     * local s = go.get_world_scale_uniform("x")
     * ```
     */
    int Script_GetWorldScaleUniform(lua_State* L)
    {
        Collection* collection;
        Instance* instance = ResolveInstance(L, 1, &collection);
        lua_pushnumber(L, dmGameObject::GetWorldUniformScale(collection, instance));
        return 1;
    }

    /*# gets the game object instance world transform matrix
     * The function will return the world transform matrix calculated at the end of the previous frame.
     * To recalculate it within the current frame, use [ref:go.update_world_transform] on the instance before calling this.
     *
     * @name go.get_world_transform
     * @param [id] [type:string|hash|url] optional id of the game object instance to get the world transform for, by default the instance of the calling script
     * @return transform [type:matrix4] instance world transform
     * @examples
     *
     * Get the world transform of the game object instance the script is attached to:
     *
     * ```lua
     * local m = go.get_world_transform()
     * ```
     *
     * Get the world transform of another game object instance with id "x":
     *
     * ```lua
     * local m = go.get_world_transform("x")
     * ```
     */
    int Script_GetWorldTransform(lua_State* L)
    {
        Collection* collection;
        Instance* instance = ResolveInstance(L, 1, &collection);
        dmScript::PushMatrix4(L, dmGameObject::GetWorldMatrix(collection, instance));
        return 1;
    }

    /*# updates the world transform for a game object instance
     * Recalculates and updates the cached world transform immediately for the target instance
     * and its ancestors (parent chain up to the collection root). Descendants (children) are
     * not updated by this function.
     * If no id is provided, the instance of the calling script is used.
     *
     * [icon:attention] Use this after changing local transform mid-frame when you need the
     * new world transform right away (e.g. before end-of-frame updates). Note that child
     * instances will still have last-frame world transforms until the regular update.
     *
     * @name go.update_world_transform
     * @param [id] [type:string|hash|url] optional id of the game object instance to update
     * @examples
     *
     * Update this game object's world transform:
     *
     * ```lua
     * go.update_world_transform()
     * ```
     *
     * Update another game object's world transform:
     *
     * ```lua
     * go.update_world_transform("/other")
     * ```
     */
    static int Script_UpdateWorldTransform(lua_State* L)
    {
        DM_LUA_STACK_CHECK(L, 0);
        Collection* collection;
        Instance* instance = ResolveInstance(L, 1, &collection);
        dmGameObject::UpdateTransformsForInstance(collection, instance);
        return 0;
    }

    /*# gets the id of an instance
     * Returns or constructs an instance identifier. The instance id is a hash
     * of the absolute path to the instance.
     *
     * - If `path` is specified, it can either be absolute or relative to the instance of the calling script.
     * - If `path` is not specified, the id of the game object instance the script is attached to will be returned.
     *
     * @name go.get_id
     * @param [path] [type:string] path of the instance for which to return the id
     * @return id [type:hash] instance id
     * @examples
     *
     * For the instance with path `/my_sub_collection/my_instance`, the following calls are equivalent:
     *
     * ```lua
     * local id = go.get_id() -- no path, defaults to the instance containing the calling script
     * print(id) --> hash: [/my_sub_collection/my_instance]
     *
     * local id = go.get_id("/my_sub_collection/my_instance") -- absolute path
     * print(id) --> hash: [/my_sub_collection/my_instance]
     *
     * local id = go.get_id("my_instance") -- relative path
     * print(id) --> hash: [/my_sub_collection/my_instance]
     * ```
     */
    int Script_GetId(lua_State* L)
    {
        ScriptInstance* i = ScriptInstance_Check(L);
        Instance* instance = ResolveScriptInstance(i);
        if (lua_gettop(L) > 0)
        {
            const char* ident = luaL_checkstring(L, 1);
            dmScript::PushHash(L, GetAbsoluteIdentifier(instance, ident));
        }
        else
        {
            dmScript::PushHash(L, instance->m_Identifier);
        }
        return 1;
    }

    static lua_State* GetLuaState(ScriptInstance* instance) {
        return instance->m_Script->m_LuaState;
    }

    void LuaCurveRelease(dmEasing::Curve* curve)
    {
        lua_State *L = (lua_State*)curve->userdata1;

        int top = lua_gettop(L);
        (void) top;

        int ref = (int) (((uintptr_t) curve->userdata2) & 0xffffffff);
        dmScript::Unref(L, LUA_REGISTRYINDEX, ref);

        curve->release_callback = 0x0;
        curve->userdata1 = 0x0;
        curve->userdata2 = 0x0;

        assert(top == lua_gettop(L));
    }

    struct LuaAnimationStoppedArgs
    {
        LuaAnimationStoppedArgs(dmMessage::URL url, dmhash_t property_id)
            : m_URL(url), m_PropertyId(property_id)
        {}
        dmMessage::URL m_URL;
        dmhash_t m_PropertyId;
    };

    static void LuaAnimationStoppedCallback(lua_State* L, void* user_args)
    {
        LuaAnimationStoppedArgs* args = (LuaAnimationStoppedArgs*)user_args;
        dmScript::PushURL(L, args->m_URL);
        dmScript::PushHash(L, args->m_PropertyId);
    }

    static void LuaAnimationStopped(dmGameObject::HInstance instance, dmhash_t component_id,
                                    dmhash_t property_id, bool finished,
                                    void* userdata1, void* userdata2)
    {
        dmScript::LuaCallbackInfo* cbk = (dmScript::LuaCallbackInfo*)userdata1;
        if (dmScript::IsCallbackValid(cbk) && finished)
        {
            HCollection collection = GetCollection(instance);
            dmMessage::URL url;
            url.m_Socket = dmGameObject::GetMessageSocket(collection);
            url.m_Path = dmGameObject::GetIdentifier(instance);
            url.m_Fragment = component_id;

            LuaAnimationStoppedArgs args(url, property_id);
            dmScript::InvokeCallback(cbk, LuaAnimationStoppedCallback, &args);
        }
        dmScript::DestroyCallback(cbk);
    }

    /*# animates a named property of the specified game object or component
     *
     * This is only supported for numerical properties. If the node property is already being
     * animated, that animation will be canceled and replaced by the new one.
     *
     * If a `complete_function` (lua function) is specified, that function will be called when the animation has completed.
     * By starting a new animation in that function, several animations can be sequenced together. See the examples for more information.
     *
     * [icon:attention] If you call `go.animate()` from a game object's `final()` function,
     * any passed `complete_function` will be ignored and never called upon animation completion.
     *
     * See the <a href="/manuals/properties">properties guide</a> for which properties can be animated and the <a href="/manuals/animation">animation guide</a> for how
     them.
     *
     * @name go.animate
     * @param url [type:string|hash|url] url of the game object or component having the property
     * @param property [type:string|hash] id of the property to animate
     * @param playback [type:go.PLAYBACK] playback mode of the animation
     *
     * - `go.PLAYBACK_ONCE_FORWARD`
     * - `go.PLAYBACK_ONCE_BACKWARD`
     * - `go.PLAYBACK_ONCE_PINGPONG`
     * - `go.PLAYBACK_LOOP_FORWARD`
     * - `go.PLAYBACK_LOOP_BACKWARD`
     * - `go.PLAYBACK_LOOP_PINGPONG`
     *
     * @param to [type:number|vector3|vector4|quaternion] target property value
     * @param easing [type:vector|go.EASING] easing to use during animation. Either specify a constant, see the <a href="/manuals/property-animation/#easing">animation guide</a> for a complete list, or a vmath.vector with a curve
     * @param duration [type:number] duration of the animation in seconds
     * @param [delay] [type:number] delay before the animation starts in seconds
     * @param [complete_function] [type:fun(self:script_instance, url:url, property:hash)] optional function to call when the animation has completed
     *
     * `self`
     * :        [type:script_instance] The current script instance.
     *
     * `url`
     * :        [type:url] The game object or component instance for which the property is animated.
     *
     * `property`
     * :        [type:hash] The id of the animated property.
     *
     * @examples
     *
     * Animate the position of a game object to x = 10 during 1 second, then y = 20 during 1 second:
     *
     * ```lua
     * local function x_done(self, url, property)
     *     go.animate(go.get_id(), "position.y", go.PLAYBACK_ONCE_FORWARD, 20, go.EASING_LINEAR, 1)
     * end
     *
     * function init(self)
     *     go.animate(go.get_id(), "position.x", go.PLAYBACK_ONCE_FORWARD, 10, go.EASING_LINEAR, 1, 0, x_done)
     * end
     * ```
     *
     * Animate the y position of a game object using a crazy custom easing curve:
     *
     * ```lua
     * local values = { 0, 0, 0, 0, 0, 0, 0, 0,
     *                  1, 1, 1, 1, 1, 1, 1, 1,
     *                  0, 0, 0, 0, 0, 0, 0, 0,
     *                  1, 1, 1, 1, 1, 1, 1, 1,
     *                  0, 0, 0, 0, 0, 0, 0, 0,
     *                  1, 1, 1, 1, 1, 1, 1, 1,
     *                  0, 0, 0, 0, 0, 0, 0, 0,
     *                  1, 1, 1, 1, 1, 1, 1, 1 }
     * local vec = vmath.vector(values)
     * go.animate("go", "position.y", go.PLAYBACK_LOOP_PINGPONG, 100, vec, 2.0)
     * ```
     */
    int Script_Animate(lua_State* L)
    {
        int top = lua_gettop(L);
        (void)top;

        DM_HASH_REVERSE_MEM(hash_ctx, 256);
        ScriptInstance* i = ScriptInstance_Check(L);
        dmMessage::URL target;
        dmScript::ResolveURL(L, 1, &target, GetURLResolveParams(i));
        HCollection collection = i->m_World->m_Collection->m_HCollection;
        if (target.m_Socket != dmGameObject::GetMessageSocket(collection))
        {
            luaL_error(L, "go.animate can only animate instances within the same collection.");
        }
        dmhash_t property_id = 0;
        if (lua_isstring(L, 2))
        {
            property_id = dmHashString64(lua_tostring(L, 2));
        }
        else
        {
            property_id = dmScript::CheckHash(L, 2);
        }
        dmGameObject::HInstance target_instance = dmGameObject::GetInstanceFromIdentifier(collection, target.m_Path);
        if (target_instance == 0)
            return luaL_error(L, "Could not find any instance with id '%s'.", dmHashReverseSafe64Alloc(&hash_ctx, target.m_Path));
        lua_Integer playback = luaL_checkinteger(L, 3);
        if (playback >= PLAYBACK_COUNT)
            return luaL_error(L, "invalid playback mode when starting an animation");
        dmGameObject::PropertyVar property_var;
        dmGameObject::PropertyResult result = dmGameObject::LuaToVar(L, 4, property_var);
        if (result != PROPERTY_RESULT_OK)
        {
            return luaL_error(L, "only numerical values can be used as target values for animation");
        }

        dmEasing::Curve curve;
        if (lua_isnumber(L, 5))
        {
            curve.type = (dmEasing::Type)luaL_checkinteger(L, 5);
            if (curve.type >= dmEasing::TYPE_COUNT)
                return luaL_error(L, "invalid easing constant");
        }
        else if (dmScript::IsVector(L, 5))
        {
            curve.type = dmEasing::TYPE_FLOAT_VECTOR;
            curve.vector = dmScript::CheckVector(L, 5);

            lua_pushvalue(L, 5);
            curve.release_callback = LuaCurveRelease;
            curve.userdata1 = L;
            curve.userdata2 = (void*)(uintptr_t)dmScript::Ref(L, LUA_REGISTRYINDEX);
        }
        else
        {
            return luaL_error(L, "easing must be either a easing constant or a vmath.vector");
        }

        float duration = (float) luaL_checknumber(L, 6);
        float delay = 0.0f;
        if (top > 6)
            delay = (float) luaL_checknumber(L, 7);
        AnimationStopped stopped = 0x0;
        dmScript::LuaCallbackInfo* cbk = 0x0;
        if (top > 7)
        {
            if (lua_isfunction(L, 8))
            {
                cbk = dmScript::CreateCallback(L, 8);
                stopped = LuaAnimationStopped;
            }
        }

        result = dmGameObject::Animate(collection, target_instance, target.m_Fragment, property_id,
                (Playback)playback, property_var, curve, duration, delay, stopped, cbk, 0x0);
        switch (result)
        {
        case dmGameObject::PROPERTY_RESULT_OK:
            break;
        case PROPERTY_RESULT_NOT_FOUND:
            {
                lua_pushliteral(L, "");
                dmScript::PushURL(L, target);
                lua_concat(L, 2);
                const char* name = lua_tostring(L, -1);
                lua_pop(L, 1);
                return luaL_error(L, "'%s' does not have any property called '%s'", name, dmHashReverseSafe64Alloc(&hash_ctx, property_id));
            }
        case PROPERTY_RESULT_UNSUPPORTED_TYPE:
        case PROPERTY_RESULT_TYPE_MISMATCH:
            {
                lua_pushliteral(L, "");
                dmScript::PushURL(L, target);
                lua_concat(L, 2);
                const char* name = lua_tostring(L, -1);
                lua_pop(L, 1);
                return luaL_error(L, "The property '%s' of '%s' has incorrect type %d (errcode: %d)", dmHashReverseSafe64Alloc(&hash_ctx, property_id), name, property_var.m_Type, result);
            }
        case dmGameObject::PROPERTY_RESULT_COMP_NOT_FOUND:
            return luaL_error(L, "could not find component '%s' when resolving '%s'", dmHashReverseSafe64Alloc(&hash_ctx, target.m_Fragment), lua_tostring(L, 1));
        case dmGameObject::PROPERTY_RESULT_UNSUPPORTED_OPERATION:
            {
                lua_pushliteral(L, "");
                dmScript::PushURL(L, target);
                lua_concat(L, 2);
                const char* name = lua_tostring(L, -1);
                lua_pop(L, 1);
                return luaL_error(L, "Animation of the property '%s' of '%s' is unsupported", dmHashReverseSafe64Alloc(&hash_ctx, property_id), name);
            }
        default:
            // Should never happen, programmer error
            return luaL_error(L, "go.animate failed with error code %d", result);
        }

        assert(lua_gettop(L) == top);
        return 0;
    }

    /*# cancels all or specified property animations of the game object or component
     *
     * By calling this function, all or specified stored property animations of the game object or component will be canceled.
     *
     * See the <a href="/manuals/properties">properties guide</a> for which properties can be animated and the <a href="/manuals/animation">animation guide</a> for how to animate them.
     *
     * @name go.cancel_animations
     * @param url [type:string|hash|url] url of the game object or component
     * @param [property] [type:string|hash] optional id of the property to cancel
     * @examples
     *
     * Cancel the animation of the position of a game object:
     *
     * ```lua
     * go.cancel_animations(go.get_id(), "position")
     * ```
     *
     * Cancel all property animations of the current game object:
     *
     * ```lua
     * go.cancel_animations(".")
     * ```
     *
     * Cancel all property animations of the sprite component of the current game object:
     *
     * ```lua
     * go.cancel_animations("#sprite")
     * ```
     */
    int Script_CancelAnimations(lua_State* L)
    {
        int top = lua_gettop(L);
        (void)top;

        DM_HASH_REVERSE_MEM(hash_ctx, 256);
        ScriptInstance* i = ScriptInstance_Check(L);
        dmMessage::URL target;
        dmScript::ResolveURL(L, 1, &target, GetURLResolveParams(i));
        HCollection collection = i->m_World->m_Collection->m_HCollection;
        if (target.m_Socket != dmGameObject::GetMessageSocket(collection))
        {
            luaL_error(L, "go.animate can only animate instances within the same collection.");
        }
        dmhash_t property_id = 0;
        if (top >= 2 && !lua_isnil(L, 2))
        {
            if (lua_isstring(L, 2))
            {
                property_id = dmHashString64(lua_tostring(L, 2));
            }
            else
            {
                property_id = dmScript::CheckHash(L, 2);
            }
        }
        dmGameObject::HInstance target_instance = dmGameObject::GetInstanceFromIdentifier(collection, target.m_Path);
        if (target_instance == 0)
            return luaL_error(L, "Could not find any instance with id '%s'.", dmHashReverseSafe64Alloc(&hash_ctx, target.m_Path));

        dmGameObject::PropertyOptions opt;
        dmGameObject::PropertyResult res = dmGameObject::CancelAnimations(collection, target_instance, target.m_Fragment, property_id);

        switch (res)
        {
        case dmGameObject::PROPERTY_RESULT_OK:
            break;
        case PROPERTY_RESULT_NOT_FOUND:
            {
                lua_pushliteral(L, "");
                dmScript::PushURL(L, target);
                lua_concat(L, 2);
                const char* name = lua_tostring(L, -1);
                lua_pop(L, 1);
                return luaL_error(L, "'%s' does not have any property called '%s'", name, dmHashReverseSafe64Alloc(&hash_ctx, property_id));
            }
        case PROPERTY_RESULT_UNSUPPORTED_TYPE:
        case PROPERTY_RESULT_TYPE_MISMATCH:
            {
                dmGameObject::PropertyOptions opt;
                dmGameObject::PropertyDesc property_desc;
                dmGameObject::GetProperty(target_instance, target.m_Fragment, property_id, opt, property_desc);
                return luaL_error(L, "The property '%s' must be of a numerical type", dmHashReverseSafe64Alloc(&hash_ctx, property_id));
            }
        case dmGameObject::PROPERTY_RESULT_COMP_NOT_FOUND:
            return luaL_error(L, "could not find component '%s' when resolving '%s'", dmHashReverseSafe64Alloc(&hash_ctx, target.m_Fragment), lua_tostring(L, 1));
        default:
            // Should never happen, programmer error
            return luaL_error(L, "go.cancel_animations failed with error code %d", res);
        }

        assert(lua_gettop(L) == top);
        return 0;
    }


    static int DeleteGOTable(lua_State* L, bool recursive)
    {
        DM_HASH_REVERSE_MEM(hash_ctx, 256);
        ScriptInstance* i = ScriptInstance_Check(L);
        Collection* collection = i->m_World->m_Collection;
        const dmScript::URLResolveParams params = GetURLResolveParams(i);

        // read table
        lua_pushnil(L);
        while (lua_next(L, 1)) {

            // value should be hashes
            dmMessage::URL receiver;
            dmScript::ResolveURL(L, -1, &receiver, params);
            if (receiver.m_Socket != collection->m_ComponentSocket)
            {
                luaL_error(L, "Function called can only access instances within the same collection.");
            }

            Instance *todelete = GetInstanceFromIdentifier(collection, receiver.m_Path);
            if (todelete)
            {
                if(dmGameObject::IsBone(todelete))
                {
                    return luaL_error(L, "Can not delete subinstances of spine or model components. '%s'", dmHashReverseSafe64Alloc(&hash_ctx, todelete->m_Identifier));
                }
                dmGameObject::Delete(collection, todelete, recursive);
            }
            else
            {
                dmLogWarning("go.delete(): instance could not be resolved");
            }

            lua_pop(L, 1);
        }
        return 0;
    }


    /*# delete one or more game object instances
     * Delete one or more game objects identified by id. Deletion is asynchronous meaning that
     * the game object(s) are scheduled for deletion which will happen at the end of the current
     * frame. Note that game objects scheduled for deletion will be counted against
     * `max_instances` in "game.project" until they are actually removed.
     *
     * [icon:attention] Deleting a game object containing a particle FX component emitting particles will not immediately stop the particle FX from emitting particles. You need to manually stop the particle FX using `particlefx.stop()`.
     * [icon:attention] Deleting a game object containing a sound component that is playing will not immediately stop the sound from playing. You need to manually stop the sound using `sound.stop()`.
     *
     * @name go.delete
     * @param [id] [type:string|hash|url|(string|hash|url)[]] optional id or table of id's of the instance(s) to delete, the instance of the calling script is deleted by default
     * @param [recursive] [type:boolean] optional boolean, set to true to recursively delete child hiearchy in child to parent order
     * @examples
     *
     * This example demonstrates how to delete game objects
     *
     * ```lua
     * -- Delete the script game object
     * go.delete()
     * -- Delete a game object with the id "my_game_object".
     * local id = go.get_id("my_game_object") -- retrieve the id of the game object to be deleted
     * go.delete(id)
     * -- Delete a list of game objects.
     * local ids = { hash("/my_object_1"), hash("/my_object_2"), hash("/my_object_3") }
     * go.delete(ids)
     * ```
     *
     * This example demonstrates how to delete a game objects and their children (child to parent order)
     *
     * ```lua
     * -- Delete the script game object and it's children
     * go.delete(true)
     * -- Delete a game object with the id "my_game_object" and it's children.
     * local id = go.get_id("my_game_object") -- retrieve the id of the game object to be deleted
     * go.delete(id, true)
     * -- Delete a list of game objects and their children.
     * local ids = { hash("/my_object_1"), hash("/my_object_2"), hash("/my_object_3") }
     * go.delete(ids, true)
     * ```
     *
     */
    static int Script_Delete(lua_State* L)
    {
        int args = lua_gettop(L);

        if(args > 2)
        {
            return luaL_error(L, "go.delete invoked with too many argumengs");
        }

        // deduct recursive bool parameter (optional last parameter)
        bool recursive = false;
        if(args != 0)
        {
            if(lua_isboolean(L, 1))
            {
                // if argument #1 is boolean, no more arguments are accepted
                if(args > 1)
                {
                    return luaL_error(L, "go.delete expected one argument when argument #1 is boolean type");
                }
                recursive = lua_toboolean(L, 1);
                lua_pop(L, 1);
                --args;
            }
            else if(args > 1)
            {
                // if argument #1 isn't a boolean, it's resolved later. Argument #2 is required to be a boolean
                if(lua_isboolean(L, 2))
                {
                    recursive = lua_toboolean(L, 2);
                }
                else
                {
                    return luaL_error(L, "go.delete expected boolean as argument #2");
                }
                lua_pop(L, 1);
                --args;
            }
        }

        // handle optional parameter #1 is table or nil
        if(args != 0)
        {
            if(lua_istable(L, 1))
            {
                int result = DeleteGOTable(L, recursive);
                if(result == 0)
                {
                    assert(args == lua_gettop(L));
                }
                return result;
            }
            else if(lua_isnil(L, 1))
            {
                return luaL_error(L, "go.delete() invoked with first argument 'id' set to 'nil'");
            }
        }

        // Resolve argument #1 url
        Collection* collection;
        Instance* instance = ResolveInstance(L, 1, &collection);
        if(dmGameObject::IsBone(instance))
        {
            DM_HASH_REVERSE_MEM(hash_ctx, 256);
            return luaL_error(L, "Can not delete subinstances of spine or model components. '%s'", dmHashReverseSafe64Alloc(&hash_ctx, instance->m_Identifier));
        }
        dmGameObject::Delete(collection, instance, recursive);
        return 0;
    }

    /*# define a property for the script
     * This function defines a property which can then be used in the script through the self-reference.
     * The properties defined this way are automatically exposed in the editor in game objects and collections which use the script.
     * Note that you can only use this function outside any callback-functions like init and update.
     *
     * @name go.property
     * @param name [type:string] the id of the property
     * @param value [type:number|hash|string|url|vector3|vector4|quaternion|resource_data|boolean] default value of the property. In the case of a url, only the empty constructor msg.url() is allowed. In the case of a resource one of the resource constructors (eg resource.atlas(), resource.font() etc) is expected.
     * @examples
     *
     * This example demonstrates how to define a property called "health" in a script.
     * The health is decreased whenever someone sends a message called "take_damage" to the script.
     *
     * ```lua
     * go.property("health", 100)
     *
     * function init(self)
     *     -- prints 100 to the output
     *     print(self.health)
     * end
     *
     * function on_message(self, message_id, message, sender)
     *     if message_id == hash("take_damage") then
     *         self.health = self.health - message.damage
     *         print("Ouch! My health is now: " .. self.health)
     *     end
     * end
     * ```
     *
     * Text properties can contain UTF-8 and newline characters:
     *
     * ```lua
     * go.property("player_name", "Player One")
     * go.property("dialogue", "First line\nSecond line")
     * ```
     */
    int Script_Property(lua_State* L)
    {
        int top = lua_gettop(L);
        (void)top;

        Script* script = GetScript(L);

        if (script == 0x0)
        {
            return luaL_error(L, "go.property can only be called outside the functions.");
        }

        const char* id = luaL_checkstring(L, 1);
        (void)id;

        bool valid_type = false;
        if (lua_isnumber(L, 2))
        {
            valid_type = true;
        }
        else if (dmScript::IsURL(L, 2))
        {
            valid_type = true;
        }
        else if (dmScript::IsHash(L, 2))
        {
            valid_type = true;
        }
        else if (dmScript::ToVector3(L, 2) != 0)
        {
            valid_type = true;
        }
        else if (dmScript::ToVector4(L, 2) != 0)
        {
            valid_type = true;
        }
        else if (dmScript::ToQuat(L, 2) != 0)
        {
            valid_type = true;
        }
        else if (lua_isboolean(L, 2))
        {
            valid_type = true;
        }
        if (!valid_type)
        {
            return luaL_error(L, "Invalid type (%s) supplied to go.property, must be either a number, boolean, hash, URL, vector3, vector4 or quaternion.", lua_typename(L, lua_type(L, 2)));
        }
        assert(top == lua_gettop(L));
        return 0;
    }


    /*# check if the specified game object exists
     * This function can check for game objects in any collection by specifying
     * the collection name in the URL.
     * 
     * @name go.exists
     * @param url [type:string|hash|url] url of the game object to check
     * @return exists [type:boolean] true if the game object exists
     *
     * @examples
     * Check if game object "my_game_object" exists in the current collection
     *
     * ```lua
     * go.exists("/my_game_object")
     * ```
     *
     * Check if game object exists in another collection
     *
     * ```lua
     * go.exists("other_collection:/my_game_object")
     * ```
     */
    int Script_Exists(lua_State* L)
    {
        DM_LUA_STACK_CHECK(L, 1);
        if (lua_isnil(L, 1))
        {
            return luaL_error(L, "The url shouldn't be `nil`");
        }

        // get "this" instance
        ScriptInstance* i = ScriptInstance_Check(L);

        // resolve target URL
        dmMessage::URL receiver;
        dmScript::ResolveURL(L, 1, &receiver, GetURLResolveParams(i));

        Collection* collection = i->m_World->m_Collection;
        HCollection target_collection = collection->m_HCollection;
        if (receiver.m_Socket != collection->m_ComponentSocket)
        {
            // Different collection - find target collection by socket
            dmhash_t target_socket_hash = dmMessage::GetSocketNameHash(receiver.m_Socket);
            target_collection = target_socket_hash ? GetCollectionByHash(collection->m_Register, target_socket_hash) : 0;
        }

        lua_pushboolean(L, target_collection && GetInstanceFromIdentifier(target_collection, receiver.m_Path));
        return 1;
    }


    /*# convert position to game object's coordinate space
    * [icon:attention] The function uses world transformation calculated at the end of previous frame.
    *
    * @name go.world_to_local_position
    * @param position [type:vector3] position which need to be converted
    * @param url [type:string|hash|url] url of the game object which coordinate system convert to
    * @return converted_postion [type:vector3] converted position
    *
    * @examples
    * Convert position of "test" game object into coordinate space of "child" object.
    *
    * ```lua
    *   local test_pos = go.get_world_position("/test")
    *   local child_pos = go.get_world_position("/child")
    *   local new_position = go.world_to_local_position(test_pos, "/child")
    * ```
    */
    int Script_WorldToLocalPosition(lua_State* L)
    {
        DM_LUA_STACK_CHECK(L, 1);
        dmVMath::Vector3* world_position = dmScript::CheckVector3(L, 1);
        Collection* collection;
        Instance* instance = ResolveInstance(L, 2, &collection);
        dmVMath::Matrix4 go_world_transform = dmGameObject::GetWorldMatrix(collection, instance);
        dmVMath::Matrix4 inv_transform = dmVMath::Inverse(go_world_transform);
        dmVMath::Vector4 local_position = inv_transform * dmVMath::Vector4(*world_position, 1.0f);
        dmScript::PushVector3(L, local_position.getXYZ());
        return 1;
    }


    /*# convert transformation matrix to game object's coordinate space
    * [icon:attention] The function uses world transformation calculated at the end of previous frame.
    *
    * @name go.world_to_local_transform
    * @param transformation [type:matrix4] transformation which need to be converted
    * @param url [type:string|hash|url] url of the game object which coordinate system convert to
    * @return converted_transform [type:matrix4] converted transformation
    *
    * @examples
    * Convert transformation of "test" game object into coordinate space of "child" object.
    *
    * ```lua
    *    local test_transform = go.get_world_transform("/test")
    *    local child_transform = go.get_world_transform("/child")
    *    local result_transform = go.world_to_local_transform(test_transform, "/child")
    * ```
    */
    int Script_WorldToLocalTransfrom(lua_State* L)
    {
        DM_LUA_STACK_CHECK(L, 1);
        dmVMath::Matrix4* world_transform = dmScript::CheckMatrix4(L, 1);
        Collection* collection;
        Instance* instance = ResolveInstance(L, 2, &collection);
        dmVMath::Matrix4 inv_transform = dmVMath::Inverse(dmGameObject::GetWorldMatrix(collection, instance));

        dmScript::PushMatrix4(L, inv_transform * *world_transform);
        return 1;
    }

    static const luaL_reg GO_methods[] =
    {
        {"get",                     Script_Get},
        {"set",                     Script_Set},
        {"get_position",            Script_GetPosition},
        {"get_rotation",            Script_GetRotation},
        {"get_scale",               Script_GetScale},
        {"get_scale_uniform",       Script_GetScaleUniform},
        {"get_parent",              Script_GetParent},
        {"set_position",            Script_SetPosition},
        {"set_rotation",            Script_SetRotation},
        {"set_scale",               Script_SetScale},
        {"set_scale_xy",            Script_SetScaleXY},
        {"set_parent",              Script_SetParent},
        {"get_world_position",      Script_GetWorldPosition},
        {"get_world_rotation",      Script_GetWorldRotation},
        {"get_world_scale",         Script_GetWorldScale},
        {"get_world_scale_uniform", Script_GetWorldScaleUniform},
        {"get_world_transform",     Script_GetWorldTransform},
        {"update_world_transform",  Script_UpdateWorldTransform},
        {"get_id",                  Script_GetId},
        {"animate",                 Script_Animate},
        {"cancel_animations",       Script_CancelAnimations},
        {"delete",                  Script_Delete},
        {"property",                Script_Property},
        {"exists",                  Script_Exists},
        {"world_to_local_position", Script_WorldToLocalPosition},
        {"world_to_local_transform",Script_WorldToLocalTransfrom},
        {0, 0}
    };

    void InitializeScript(dmScript::HContext context)
    {
        lua_State* L = dmScript::GetLuaState(context);

        int top = lua_gettop(L);
        (void)top;

        SCRIPT_TYPE_HASH = dmScript::RegisterUserType(L, SCRIPT, Script_methods, Script_meta);

        dmScript::RegisterUserType(L, dmScript::SCRIPT_INSTANCE_NAME_GAMEOBJECT, ScriptInstance_methods, ScriptInstance_meta);
        luaL_register(L, "go", GO_methods);

#define SETPLAYBACK(name) \
        lua_pushnumber(L, (lua_Number) PLAYBACK_##name); \
        lua_setfield(L, -2, "PLAYBACK_"#name);\

        SETPLAYBACK(NONE)
        SETPLAYBACK(ONCE_FORWARD)
        SETPLAYBACK(ONCE_BACKWARD)
        SETPLAYBACK(ONCE_PINGPONG)
        SETPLAYBACK(LOOP_FORWARD)
        SETPLAYBACK(LOOP_BACKWARD)
        SETPLAYBACK(LOOP_PINGPONG)

#undef SETPLAYBACK

#define SETEASING(name) \
        lua_pushnumber(L, (lua_Number) dmEasing::TYPE_##name); \
        lua_setfield(L, -2, "EASING_"#name);\

        SETEASING(LINEAR)
        SETEASING(INQUAD)
        SETEASING(OUTQUAD)
        SETEASING(INOUTQUAD)
        SETEASING(OUTINQUAD)
        SETEASING(INCUBIC)
        SETEASING(OUTCUBIC)
        SETEASING(INOUTCUBIC)
        SETEASING(OUTINCUBIC)
        SETEASING(INQUART)
        SETEASING(OUTQUART)
        SETEASING(INOUTQUART)
        SETEASING(OUTINQUART)
        SETEASING(INQUINT)
        SETEASING(OUTQUINT)
        SETEASING(INOUTQUINT)
        SETEASING(OUTINQUINT)
        SETEASING(INSINE)
        SETEASING(OUTSINE)
        SETEASING(INOUTSINE)
        SETEASING(OUTINSINE)
        SETEASING(INEXPO)
        SETEASING(OUTEXPO)
        SETEASING(INOUTEXPO)
        SETEASING(OUTINEXPO)
        SETEASING(INCIRC)
        SETEASING(OUTCIRC)
        SETEASING(INOUTCIRC)
        SETEASING(OUTINCIRC)
        SETEASING(INELASTIC)
        SETEASING(OUTELASTIC)
        SETEASING(INOUTELASTIC)
        SETEASING(OUTINELASTIC)
        SETEASING(INBACK)
        SETEASING(OUTBACK)
        SETEASING(INOUTBACK)
        SETEASING(OUTINBACK)
        SETEASING(INBOUNCE)
        SETEASING(OUTBOUNCE)
        SETEASING(INOUTBOUNCE)
        SETEASING(OUTINBOUNCE)

#undef SETEASING

        lua_pop(L, 1);

        assert(top == lua_gettop(L));
    }

    static bool LoadScript(lua_State* L, dmLuaDDF::LuaSource *source, Script* script)
    {
        for (uint32_t i = 0; i < MAX_SCRIPT_FUNCTION_COUNT; ++i)
            script->m_FunctionReferences[i] = LUA_NOREF;

        bool result = false;
        int top = lua_gettop(L);
        (void) top;

        int ret = dmScript::LuaLoad(L, source);
        if (ret == 0)
        {
            lua_rawgeti(L, LUA_REGISTRYINDEX, script->m_InstanceReference);
            dmScript::SetInstance(L);

            ret = dmScript::PCall(L, 0, 0);
            if (ret == 0)
            {
                for (uint32_t i = 0; i < MAX_SCRIPT_FUNCTION_COUNT; ++i)
                {
                    lua_getglobal(L, SCRIPT_FUNCTION_NAMES[i]);
                    if (lua_isnil(L, -1) == 0)
                    {
                        if (lua_type(L, -1) == LUA_TFUNCTION)
                        {
                            script->m_FunctionReferences[i] = dmScript::Ref(L, LUA_REGISTRYINDEX);
                        }
                        else
                        {
                            dmLogError("The global name '%s' in '%s' must be a function.", SCRIPT_FUNCTION_NAMES[i], source->m_Filename);
                            lua_pop(L, 1);
                            goto bail;
                        }
                    }
                    else
                    {
                        script->m_FunctionReferences[i] = LUA_NOREF;
                        lua_pop(L, 1);
                    }
                }
                result = true;
            }
            lua_pushnil(L);
            dmScript::SetInstance(L);
        } else {
            dmLogError("Error running script: %s", lua_tostring(L,-1));
            lua_pop(L, 1);
        }
bail:
        for (uint32_t i = 0; i < MAX_SCRIPT_FUNCTION_COUNT; ++i)
        {
            lua_pushnil(L);
            lua_setglobal(L, SCRIPT_FUNCTION_NAMES[i]);
        }
        assert(top == lua_gettop(L));
        return result;
    }

    static PropertyResult GetPropertyDefault(const HProperties properties, uintptr_t user_data, dmhash_t id, PropertyVar& out_var);

    static void ResetScript(HScript script) {
        memset(script, 0, sizeof(Script));
        for (uint32_t i = 0; i < MAX_SCRIPT_FUNCTION_COUNT; ++i) {
            script->m_FunctionReferences[i] = LUA_NOREF;
        }
        script->m_InstanceReference = LUA_NOREF;
    }

    HScript NewScript(lua_State* L, dmLuaDDF::LuaModule* lua_module)
    {
        Script* script = (Script*)lua_newuserdata(L, sizeof(Script));
        ResetScript(script);
        script->m_LuaState = L;

        lua_pushvalue(L, -1);
        script->m_InstanceReference = dmScript::Ref(L, LUA_REGISTRYINDEX);

        script->m_PropertySet.m_UserData = (uintptr_t)script;
        script->m_PropertySet.m_GetPropertyCallback = GetPropertyDefault;
        script->m_LuaModule = lua_module;
        luaL_getmetatable(L, SCRIPT);
        lua_setmetatable(L, -2);

        if (!LoadScript(L, &lua_module->m_Source, script))
        {
            DeleteScript(script);
            return 0;
        }

        lua_pop(L, 1);
        return script;
    }

    bool ReloadScript(HScript script, dmLuaDDF::LuaModule* lua_module)
    {
        script->m_LuaModule = lua_module;
        return LoadScript(script->m_LuaState, &lua_module->m_Source, script);
    }

    void DeleteScript(HScript script)
    {
        lua_State* L = script->m_LuaState;
        for (uint32_t i = 0; i < MAX_SCRIPT_FUNCTION_COUNT; ++i)
        {
            if (script->m_FunctionReferences[i] != LUA_NOREF) {
                dmScript::Unref(L, LUA_REGISTRYINDEX, script->m_FunctionReferences[i]);
            }
        }

        dmScript::Unref(L, LUA_REGISTRYINDEX, script->m_InstanceReference);
        script->~Script();
        ResetScript(script);
    }

    static PropertyResult GetPropertyDefault(const HProperties properties, uintptr_t user_data, dmhash_t id, PropertyVar& out_var)
    {
        Script* script = (Script*)user_data;
        const PropertyDeclarations* defs = &script->m_LuaModule->m_Properties;
        uint32_t n = defs->m_NumberEntries.m_Count;
        for (uint32_t i = 0; i < n; ++i)
        {
            const PropertyDeclarationEntry& entry = defs->m_NumberEntries[i];
            if (entry.m_Id == id)
            {
                out_var.m_Type = PROPERTY_TYPE_NUMBER;
                out_var.m_Number = defs->m_FloatValues[entry.m_Index];
                return PROPERTY_RESULT_OK;
            }
        }
        n = defs->m_HashEntries.m_Count;
        for (uint32_t i = 0; i < n; ++i)
        {
            const PropertyDeclarationEntry& entry = defs->m_HashEntries[i];
            if (entry.m_Id == id)
            {
                out_var.m_Type = PROPERTY_TYPE_HASH;
                out_var.m_Hash = defs->m_HashValues[entry.m_Index];
                return PROPERTY_RESULT_OK;
            }
        }
        n = defs->m_UrlEntries.m_Count;
        for (uint32_t i = 0; i < n; ++i)
        {
            const PropertyDeclarationEntry& entry = defs->m_UrlEntries[i];
            if (entry.m_Id == id)
            {
                out_var.m_Type = PROPERTY_TYPE_URL;
                dmMessage::URL default_url;
                lua_State* L = (lua_State*)properties->m_ResolvePathUserData;
                properties->m_GetURLCallback(L, &default_url);
                const char* url_string = defs->m_StringValues[entry.m_Index];
                dmMessage::Result result = dmScript::ResolveURL(L, url_string, (dmMessage::URL*) out_var.m_URL, &default_url);
                if (result != dmMessage::RESULT_OK)
                {
                    return PROPERTY_RESULT_INVALID_FORMAT;
                }
                return PROPERTY_RESULT_OK;
            }
        }
        n = defs->m_Vector3Entries.m_Count;
        for (uint32_t i = 0; i < n; ++i)
        {
            const PropertyDeclarationEntry& entry = defs->m_Vector3Entries[i];
            if (entry.m_Id == id)
            {
                out_var.m_Type = PROPERTY_TYPE_VECTOR3;
                const float* v = &defs->m_FloatValues[entry.m_Index];
                out_var.m_V4[0] = v[0];
                out_var.m_V4[1] = v[1];
                out_var.m_V4[2] = v[2];
                return PROPERTY_RESULT_OK;
            }
        }
        n = defs->m_Vector4Entries.m_Count;
        for (uint32_t i = 0; i < n; ++i)
        {
            const PropertyDeclarationEntry& entry = defs->m_Vector4Entries[i];
            if (entry.m_Id == id)
            {
                out_var.m_Type = PROPERTY_TYPE_VECTOR4;
                const float* v = &defs->m_FloatValues[entry.m_Index];
                out_var.m_V4[0] = v[0];
                out_var.m_V4[1] = v[1];
                out_var.m_V4[2] = v[2];
                out_var.m_V4[3] = v[3];
                return PROPERTY_RESULT_OK;
            }
        }
        n = defs->m_QuatEntries.m_Count;
        for (uint32_t i = 0; i < n; ++i)
        {
            const PropertyDeclarationEntry& entry = defs->m_QuatEntries[i];
            if (entry.m_Id == id)
            {
                out_var.m_Type = PROPERTY_TYPE_QUAT;
                const float* v = &defs->m_FloatValues[entry.m_Index];
                out_var.m_V4[0] = v[0];
                out_var.m_V4[1] = v[1];
                out_var.m_V4[2] = v[2];
                out_var.m_V4[3] = v[3];
                return PROPERTY_RESULT_OK;
            }
        }
        n = defs->m_BoolEntries.m_Count;
        for (uint32_t i = 0; i < n; ++i)
        {
            const PropertyDeclarationEntry& entry = defs->m_BoolEntries[i];
            if (entry.m_Id == id)
            {
                out_var.m_Type = PROPERTY_TYPE_BOOLEAN;
                out_var.m_Bool = defs->m_FloatValues[entry.m_Index] != 0.0f;
                return PROPERTY_RESULT_OK;
            }
        }
        n = defs->m_TextEntries.m_Count;
        for (uint32_t i = 0; i < n; ++i)
        {
            const PropertyDeclarationEntry& entry = defs->m_TextEntries[i];
            if (entry.m_Id == id)
            {
                out_var.m_Type = PROPERTY_TYPE_TEXT;
                out_var.m_Text = defs->m_StringValues[entry.m_Index];
                return PROPERTY_RESULT_OK;
            }
        }
        return PROPERTY_RESULT_NOT_FOUND;
    }

    static void ResetScriptInstance(HScriptInstance script_instance) {
        memset(script_instance, 0, sizeof(ScriptInstance));
        script_instance->m_ScriptInstance.m_Type = dmScript::SCRIPT_INSTANCE_TYPE_GAMEOBJECT;
        script_instance->m_InstanceReference = LUA_NOREF;
        script_instance->m_ScriptDataReference = LUA_NOREF;
        script_instance->m_ContextTableReference = LUA_NOREF;
    }

    HScriptInstance NewScriptInstance(CompScriptWorld* script_world, HScript script, HInstance instance, uint16_t component_index)
    {
        lua_State* L = script->m_LuaState;

        int top = lua_gettop(L);
        (void) top;

        ScriptInstance* i = (ScriptInstance *)lua_newuserdata(L, sizeof(ScriptInstance));
        ResetScriptInstance(i);
        i->m_Script = script;

        lua_pushvalue(L, -1);
        i->m_InstanceReference = dmScript::Ref( L, LUA_REGISTRYINDEX );

        lua_newtable(L);
        i->m_ScriptDataReference = dmScript::Ref( L, LUA_REGISTRYINDEX );

        lua_newtable(L);
        i->m_ContextTableReference = dmScript::Ref( L, LUA_REGISTRYINDEX );

        i->m_Instance = instance;
        i->m_World = script_world;
        i->m_ComponentIndex = component_index;

        i->m_UniqueScriptId = dmScript::GenerateUniqueScriptId();
        NewPropertiesParams params;
        params.m_ResolvePathCallback = ScriptInstanceResolvePathCB;
        params.m_ResolvePathUserData = (uintptr_t)L;
        params.m_GetURLCallback = ScriptInstanceGetURLCB;
        i->m_Properties = NewProperties(params);
        SetPropertySet(i->m_Properties, PROPERTY_LAYER_DEFAULT, script->m_PropertySet);
        luaL_getmetatable(L, dmScript::SCRIPT_INSTANCE_NAME_GAMEOBJECT);
        lua_setmetatable(L, -2);

        lua_pop(L, 1);

        lua_rawgeti(L, LUA_REGISTRYINDEX, i->m_InstanceReference);
        dmScript::SetInstance(L);
        dmScript::InitializeInstance(i->m_World->m_ScriptWorld);
        lua_pushnil(L);
        dmScript::SetInstance(L);

        assert(top == lua_gettop(L));

        return i;
    }

    void DeleteScriptInstance(HScriptInstance script_instance)
    {
        HCollection collection = script_instance->m_World->m_Collection->m_HCollection;
        CancelAnimationCallbacks(collection, script_instance);

        lua_State* L = GetLuaState(script_instance);

        int top = lua_gettop(L);
        (void) top;

        lua_rawgeti(L, LUA_REGISTRYINDEX, script_instance->m_InstanceReference);
        dmScript::SetInstance(L);
        dmScript::FinalizeInstance(script_instance->m_World->m_ScriptWorld);
        lua_pushnil(L);
        dmScript::SetInstance(L);

        dmScript::Unref(L, LUA_REGISTRYINDEX, script_instance->m_ContextTableReference);
        dmScript::Unref(L, LUA_REGISTRYINDEX, script_instance->m_InstanceReference);
        dmScript::Unref(L, LUA_REGISTRYINDEX, script_instance->m_ScriptDataReference);

        DeleteProperties(script_instance->m_Properties);
        script_instance->~ScriptInstance();
        ResetScriptInstance(script_instance);

        assert(top == lua_gettop(L));
    }

#define CHECK_PROP_RESULT(key, type, expected_type, result)\
    if (result == PROPERTY_RESULT_OK) {\
        if (type != expected_type) {\
            dmLogError("The property '%s' must be of type '%s'.", key, dmGameObject::TYPE_NAMES[expected_type]);\
            result = PROPERTY_RESULT_TYPE_MISMATCH;\
        }\
    }\
    if (result != PROPERTY_RESULT_OK) {\
        return result;\
    }

    PropertyResult PropertiesToLuaTable(HInstance instance, HScript script, const HProperties properties, lua_State* L, int index)
    {
        const PropertyDeclarations* declarations = &script->m_LuaModule->m_Properties;
        PropertyVar var;
        uint32_t count = declarations->m_NumberEntries.m_Count;
        for (uint32_t i = 0; i < count; ++i)
        {
            const PropertyDeclarationEntry& entry = declarations->m_NumberEntries[i];
            PropertyResult result = GetProperty(properties, entry.m_Id, var);
            CHECK_PROP_RESULT(entry.m_Key, var.m_Type, PROPERTY_TYPE_NUMBER, result)
            lua_pushstring(L, entry.m_Key);
            lua_pushnumber(L, var.m_Number);
            lua_settable(L, index - 2);
        }
        count = declarations->m_HashEntries.m_Count;
        for (uint32_t i = 0; i < count; ++i)
        {
            const PropertyDeclarationEntry& entry = declarations->m_HashEntries[i];
            PropertyResult result = GetProperty(properties, entry.m_Id, var);
            CHECK_PROP_RESULT(entry.m_Key, var.m_Type, PROPERTY_TYPE_HASH, result)
            lua_pushstring(L, entry.m_Key);
            dmScript::PushHash(L, var.m_Hash);
            lua_settable(L, index - 2);
        }
        count = declarations->m_UrlEntries.m_Count;
        for (uint32_t i = 0; i < count; ++i)
        {
            /*
             * NOTE/TODO: var above is reused and URL::m_FunctionRef must
             * always be zero or a valid lua-reference. By reusing a union-type here, PropertyVar,
             * m_FunctionRef could have an invalid value. We could move PropertyVar var inside every
             * loop but the problem and risk is illustrated here.
             */
            var = PropertyVar();
            const PropertyDeclarationEntry& entry = declarations->m_UrlEntries[i];
            PropertyResult result = GetProperty(properties, entry.m_Id, var);
            CHECK_PROP_RESULT(entry.m_Key, var.m_Type, PROPERTY_TYPE_URL, result)
            lua_pushstring(L, entry.m_Key);
            dmMessage::URL* url = (dmMessage::URL*) var.m_URL;
            dmScript::PushURL(L, *url);
            lua_settable(L, index - 2);
        }
        count = declarations->m_Vector3Entries.m_Count;
        for (uint32_t i = 0; i < count; ++i)
        {
            const PropertyDeclarationEntry& entry = declarations->m_Vector3Entries[i];
            PropertyResult result = GetProperty(properties, entry.m_Id, var);
            CHECK_PROP_RESULT(entry.m_Key, var.m_Type, PROPERTY_TYPE_VECTOR3, result)
            lua_pushstring(L, entry.m_Key);
            dmScript::PushVector3(L, Vector3(var.m_V4[0], var.m_V4[1], var.m_V4[2]));
            lua_settable(L, index - 2);
        }
        count = declarations->m_Vector4Entries.m_Count;
        for (uint32_t i = 0; i < count; ++i)
        {
            const PropertyDeclarationEntry& entry = declarations->m_Vector4Entries[i];
            PropertyResult result = GetProperty(properties, entry.m_Id, var);
            CHECK_PROP_RESULT(entry.m_Key, var.m_Type, PROPERTY_TYPE_VECTOR4, result)
            lua_pushstring(L, entry.m_Key);
            dmScript::PushVector4(L, Vector4(var.m_V4[0], var.m_V4[1], var.m_V4[2], var.m_V4[3]));
            lua_settable(L, index - 2);
        }
        count = declarations->m_QuatEntries.m_Count;
        for (uint32_t i = 0; i < count; ++i)
        {
            const PropertyDeclarationEntry& entry = declarations->m_QuatEntries[i];
            PropertyResult result = GetProperty(properties, entry.m_Id, var);
            CHECK_PROP_RESULT(entry.m_Key, var.m_Type, PROPERTY_TYPE_QUAT, result)
            lua_pushstring(L, entry.m_Key);
            dmScript::PushQuat(L, Quat(var.m_V4[0], var.m_V4[1], var.m_V4[2], var.m_V4[3]));
            lua_settable(L, index - 2);
        }
        count = declarations->m_BoolEntries.m_Count;
        for (uint32_t i = 0; i < count; ++i)
        {
            const PropertyDeclarationEntry& entry = declarations->m_BoolEntries[i];
            PropertyResult result = GetProperty(properties, entry.m_Id, var);
            CHECK_PROP_RESULT(entry.m_Key, var.m_Type, PROPERTY_TYPE_BOOLEAN, result)
            lua_pushstring(L, entry.m_Key);
            lua_pushboolean(L, var.m_Bool);
            lua_settable(L, index - 2);
        }
        count = declarations->m_TextEntries.m_Count;
        for (uint32_t i = 0; i < count; ++i)
        {
            const PropertyDeclarationEntry& entry = declarations->m_TextEntries[i];
            PropertyResult result = GetProperty(properties, entry.m_Id, var);
            CHECK_PROP_RESULT(entry.m_Key, var.m_Type, PROPERTY_TYPE_TEXT, result)
            lua_pushstring(L, entry.m_Key);
            lua_pushstring(L, var.m_Text);
            lua_settable(L, index - 2);
        }
        return PROPERTY_RESULT_OK;
    }

    // Documentation for the scripts

    /*# called when a script component is initialized
     * This is a callback-function, which is called by the engine when a script component is initialized. It can be used
     * to set the initial state of the script.
     *
     * @name init
     * @param self [type:script_instance] script instance used for storing state
     * @examples
     *
     * ```lua
     * function init(self)
     *     -- set up useful data
     *     self.my_value = 1
     * end
     * ```
     */

    /*# called when a script component is finalized
     * This is a callback-function, which is called by the engine when a script component is finalized (destroyed). It can
     * be used to e.g. take some last action, report the finalization to other game object instances, delete spawned objects
     * or release user input focus (see [ref:release_input_focus]).
     *
     * @name final
     * @param self [type:script_instance] script instance used for storing state
     * @examples
     *
     * ```lua
     * function final(self)
     *     -- report finalization
     *     msg.post("my_friend_instance", "im_dead", {my_stats = self.some_value})
     * end
     * ```
     */

    /*# called every frame to update the script component
     * This is a callback-function, which is called by the engine every frame to update the state of a script component.
     * It can be used to perform any kind of game related tasks, e.g. moving the game object instance.
     *
     * @name update
     * @param self [type:script_instance] script instance used for storing state
     * @param dt [type:number] the time-step of the frame update
     * @examples
     *
     * This example demonstrates how to move a game object instance through the script component:
     *
     * ```lua
     * function init(self)
     *     -- set initial velocity to be 1 along world x-axis
     *     self.my_velocity = vmath.vector3(1, 0, 0)
     * end
     *
     * function update(self, dt)
     *     -- move the game object instance
     *     go.set_position(go.get_position() + dt * self.my_velocity)
     * end
     * ```
     */

    /*# called at fixed intervals to update the script component
     *
     * This is a callback-function, which is called by the engine at fixed intervals to update the state of a script
     * component. The function will be called if 'Fixed Update Frequency' is enabled in the Engine section of game.project.
     * It can for instance be used to update game logic with the physics simulation if using a fixed timestep for the
     * physics (enabled by ticking 'Use Fixed Timestep' in the Physics section of game.project).
     *
     * @name fixed_update
     * @param self [type:script_instance] script instance used for storing state
     * @param dt [type:number] the time-step of the frame update
     * @examples
     */

    /*# called at the end of the frame for a final update of the script component
     *
     * This is a callback-function, which is called by the engine at the end of the frame to update the state of a script
     * component. Use it to make final adjustments to the game object instance.
     *
     * @name late_update
     * @param self [type:script_instance] script instance used for storing state
     * @param dt [type:number] the time-step of the frame update
     * @examples
     */

    /*# called when a message has been sent to the script component
     *
     * This is a callback-function, which is called by the engine whenever a message has been sent to the script component.
     * It can be used to take action on the message, e.g. send a response back to the sender of the message.
     *
     * The `message` parameter is a table containing the message data. If the message is sent from the engine, the
     * documentation of the message specifies which data is supplied.
     *
     * @name on_message
     * @param self [type:script_instance] script instance used for storing state
     * @param message_id [type:hash] id of the received message
     * @param message [type:table<any, any>] a table containing the message data
     * @param sender [type:url] address of the sender
     * @examples
     *
     * This example demonstrates how a game object instance, called "a", can communicate with another instance, called "b". It
     * is assumed that both script components of the instances has id "script".
     *
     * Script of instance "a":
     *
     * ```lua
     * function init(self)
     *     -- let b know about some important data
     *     msg.post("b#script", "my_data", {important_value = 1})
     * end
     * ```
     *
     * Script of instance "b":
     *
     * ```lua
     * function init(self)
     *     -- store the url of instance "a" for later use, by specifying nil as socket we
     *     -- automatically use our own socket
     *     self.a_url = msg.url(nil, go.get_id("a"), "script")
     * end
     *
     * function on_message(self, message_id, message, sender)
     *     -- check message and sender
     *     if message_id == hash("my_data") and sender == self.a_url then
     *         -- use the data in some way
     *         self.important_value = message.important_value
     *     end
     * end
     * ```
     */

    /*# called when user input is received
     *
     * This is a callback-function, which is called by the engine when user input is sent to the game object instance of the script.
     * It can be used to take action on the input, e.g. move the instance according to the input.
     *
     * For an instance to obtain user input, it must first acquire input focus
     * through the message `acquire_input_focus`.
     *
     * Any instance that has obtained input will be put on top of an
     * input stack. Input is sent to all listeners on the stack until the
     * end of stack is reached, or a listener returns `true`
     * to signal that it wants input to be consumed.
     *
     * See the documentation of [ref:acquire_input_focus] for more
     * information.
     *
     * @name on_input
     * @param self [type:script_instance] script instance used for storing state
     * @param action_id [type:hash|nil] id of the received input action, as mapped in the input_binding-file, or `nil` for pointer movement and accelerometer samples; check `action.source` to distinguish them
     * @param action [type:on_input.action] input data for the action
     * @return consume [type:boolean|nil] optional boolean to signal if the input should be consumed (not passed on to others) or not, default is false
     * @examples
     *
     * This example demonstrates how a game object instance can be moved as a response to user input.
     *
     * ```lua
     * function init(self)
     *     -- acquire input focus
     *     msg.post(".", "acquire_input_focus")
     *     -- maximum speed the instance can be moved
     *     self.max_speed = 2
     *     -- velocity of the instance, initially zero
     *     self.velocity = vmath.vector3()
     * end
     *
     * function update(self, dt)
     *     -- move the instance
     *     go.set_position(go.get_position() + dt * self.velocity)
     * end
     *
     * function on_input(self, action_id, action)
     *     -- check for movement input
     *     if action_id == hash("right") then
     *         if action.released then -- reset velocity if input was released
     *             self.velocity = vmath.vector3()
     *         else -- update velocity
     *             self.velocity = vmath.vector3(action.value * self.max_speed, 0, 0)
     *         end
     *     end
     * end
     * ```
     */

    /*# called when the script component is reloaded
     *
     * This is a callback-function, which is called by the engine when the script component is reloaded, e.g. from the editor.
     * It can be used for live development, e.g. to tweak constants or set up the state properly for the instance.
     *
     * @name on_reload
     * @param self [type:script_instance] script instance used for storing state
     * @examples
     *
     * This example demonstrates how to tweak the speed of a game object instance that is moved on user input.
     *
     * ```lua
     * function init(self)
     *     -- acquire input focus
     *     msg.post(".", "acquire_input_focus")
     *     -- maximum speed the instance can be moved, this value is tweaked in the on_reload function below
     *     self.max_speed = 2
     *     -- velocity of the instance, initially zero
     *     self.velocity = vmath.vector3()
     * end
     *
     * function update(self, dt)
     *     -- move the instance
     *     go.set_position(go.get_position() + dt * self.velocity)
     * end
     *
     * function on_input(self, action_id, action)
     *     -- check for movement input
     *     if action_id == hash("right") then
     *         if action.released then -- reset velocity if input was released
     *             self.velocity = vmath.vector3()
     *         else -- update velocity
     *             self.velocity = vmath.vector3(action.value * self.max_speed, 0, 0)
     *         end
     *     end
     * end
     *
     * function on_reload(self)
     *     -- edit this value and reload the script component
     *     self.max_speed = 100
     * end
     * ```
     */


}
