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

#ifndef DM_GAMEOBJECT_SCRIPT_H
#define DM_GAMEOBJECT_SCRIPT_H

#include <gameobject/gameobject.h>

extern "C"
{
#include <dmsdk/lua/lua.h>
#include <dmsdk/lua/lauxlib.h>
}

namespace dmScript
{
    struct URLResolveParams;
}

namespace dmGameObject
{
    /**
     * Native resolver stored in a script-instance metatable to expose game object ownership.
     * The resolver must outlive the script context and return 0 if ownership cannot be resolved.
     */
    struct ScriptInstanceGameObjectResolver
    {
        HGameObject (*m_GetInstance)(void* script_instance);
    };

    extern const char META_TABLE_GET_GAME_OBJECT[];

    /*#
     * Get component user data from lua-argument. This function is typically used from lua-bindings
     * and can only be used from protected lua-calls as luaL_error might be invoked
     * @name GetComponentFromLua
     * @param L lua-state
     * @param index index to argument
     * @param collection in which to search
     * @param component_ext when specified, the call will fail if the found component does not have the specified extension
     * @param user_data will be overwritten component user-data output if available
     * @param url will be overwritten with a URL to the component when specified
     * @param world world associated when specified
     */
    void GetComponentFromLua(lua_State* L, int index, HCollection hcollection, const char* component_ext, dmGameObject::HComponent* out_user_data, dmMessage::URL* out_url, dmGameObject::HComponentWorld* world);
    // Resolve a component in the caller's collection and leave self on the stack for a callback or spawn.
    HGameObject PushComponentCaller(lua_State* L, int index, const char* component_ext, HComponent* out_component, dmMessage::URL* url, HComponentWorld* out_world);
    // Raise the existing Lua diagnostic for a native component lookup failure.
    int RaiseComponentLookupError(lua_State* L, int index, ComponentLookupResult result, const dmMessage::URL& receiver,
                                  const char* component_ext, const char* actual_type);

    /**
     * Get current game object instance from the lua state, if any.
     * The lua state has an instance while the script callbacks are being run on the state.
     * @param L lua-state
     * @return current game object instance
     */
    HInstance GetInstanceFromLua(lua_State* L);

    // Push the current Lua self and raise a Lua error if it has no owning game object.
    // out_script receives the game object script, or null for other script types.
    HInstance PushScriptInstance(lua_State* L, dmScript::URLResolveParams* out_params, HScriptInstance* out_script);

    // The caller must keep the Lua userdata alive while holding the script instance.
    bool IsScriptInstanceValid(HScriptInstance script);

    /**
     * Get current game object instance from a script instance of the specified type.
     * The script instance type must provide a ScriptInstanceGameObjectResolver in META_TABLE_GET_GAME_OBJECT.
     * @param L lua-state
     * @param script_instance_type_hash script instance user type
     * @return current game object instance
     */
    HInstance GetInstanceFromLua(lua_State* L, uint32_t script_instance_type_hash);

}

#endif // DM_GAMEOBJECT_SCRIPT_H
