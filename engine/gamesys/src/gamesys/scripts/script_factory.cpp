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

#include <dlib/hash.h>
#include <dlib/log.h>
#include <dmsdk/dlib/vmath.h>
#include <dmsdk/gameobject/gameobject.h>
#include <gameobject/gameobject_props_lua.h>
#include <gameobject/script.h>

#include "gamesys.h"
#include "../gamesys_private.h"
#include "../components/comp_factory.h"

#include "script_factory.h"

extern "C"
{
#include <lua/lauxlib.h>
#include <lua/lualib.h>
}

namespace dmGameSystem
{
    /*# Factory API documentation
     *
     * Functions for controlling factory components which are used to
     * dynamically spawn game objects into the runtime.
     *
     * @document
     * @name Factory
     * @namespace factory
     * @language Lua
     */

    /*# Factory status values
     * @enum
     * @name factory.STATUS
     * @member factory.STATUS_LOADED The factory resources are loaded.
     * @member factory.STATUS_LOADING The factory resources are loading.
     * @member factory.STATUS_UNLOADED The factory resources are unloaded.
     */

    struct FactoryTarget
    {
        dmGameObject::HCollection m_Collection;
        dmGameObject::HInstance   m_SenderInstance;
        dmMessage::URL            m_Receiver;
        HFactoryWorld             m_World;
        HFactoryComponent         m_Component;
    };

    // Resolve the target URL and keep self on the stack for spawning or for the load callback.
    static void PushFactoryCaller(lua_State* L, FactoryTarget* target, dmGameObject::HScriptInstance* out_script)
    {
        if (lua_gettop(L) == 0)
        {
            lua_pushnil(L); // Reserve the missing URL argument before pushing self.
        }

        dmScript::URLResolveParams caller;
        target->m_SenderInstance = dmGameObject::PushScriptInstance(L, &caller, out_script);
        target->m_Collection = dmGameObject::GetCollection(target->m_SenderInstance);
        dmScript::ResolveURL(L, 1, &target->m_Receiver, caller);
        if (caller.m_Sender.m_Socket != target->m_Receiver.m_Socket)
        {
            dmGameObject::RaiseComponentLookupError(L, 1, dmGameObject::COMPONENT_LOOKUP_WRONG_COLLECTION, target->m_Receiver, FACTORY_EXT, 0);
        }
    }

    static void CheckFactoryComponent(lua_State* L, FactoryTarget* target)
    {
        const char* actual_type = 0;
        dmGameObject::ComponentLookupResult result = CompFactoryResolve(target->m_Collection, target->m_Receiver,
                                                                        &target->m_World, &target->m_Component, &actual_type);
        if (result != dmGameObject::COMPONENT_LOOKUP_OK)
        {
            dmGameObject::RaiseComponentLookupError(L, 1, result, target->m_Receiver, FACTORY_EXT, actual_type);
        }
    }

    static int FactoryMakeLuaError(lua_State* L, CompFactoryResult result, const dmMessage::URL& url, const char* path)
    {
        switch (result)
        {
            case COMP_FACTORY_RESULT_LOAD_ERROR:
            {
                return luaL_error(L, "Error loading factory resources");
            }
            case COMP_FACTORY_RESULT_UNLOAD_WHILE_LOADING:
            {
                return luaL_error(L, "Error unloading factory resources");
            }
            case COMP_FACTORY_RESULT_STATIC_PROTOTYPE:
            {
                return luaL_error(L, "Cannot set prototype to a factory that doesn't have dynamic prototype set: '%s:%s#%s'",
                                  dmMessage::GetSocketName(url.m_Socket), dmHashReverseSafe64(url.m_Path), dmHashReverseSafe64(url.m_Fragment));
            }
            case COMP_FACTORY_RESULT_PROTOTYPE_WHILE_LOADING:
            {
                return luaL_error(L, "Cannot set prototype while factory is loading");
            }
            case COMP_FACTORY_RESULT_INVALID_PROTOTYPE_EXT:
            {
                return luaL_error(L, "Trying to set '%s' as prototype to '%s:%s#%s'. Only .goc resources are allowed", path,
                                  dmMessage::GetSocketName(url.m_Socket), dmHashReverseSafe64(url.m_Path), dmHashReverseSafe64(url.m_Fragment));
            }
            case COMP_FACTORY_RESULT_PROTOTYPE_LOAD_ERROR:
            {
                return luaL_error(L, "Failed to load collection factory prototype %s", path);
            }
            default:
            {
                assert(false);
                return 0;
            }
        }
    }

    struct FactoryLuaCallback
    {
        lua_State*                    m_L;
        dmMessage::URL                m_URL;
        dmGameObject::HScriptInstance m_GameObjectScript; // Kept alive by m_SelfRef.
        int                           m_FunctionRef;
        int                           m_SelfRef;
    };

    static void DestroyFactoryLuaCallback(FactoryLuaCallback* callback)
    {
        dmScript::Unref(callback->m_L, LUA_REGISTRYINDEX, callback->m_FunctionRef);
        dmScript::Unref(callback->m_L, LUA_REGISTRYINDEX, callback->m_SelfRef);
        delete callback;
    }

    static void FactoryLoadComplete(void* context, CompFactoryResult result)
    {
        FactoryLuaCallback* callback = (FactoryLuaCallback*)context;
        lua_State* L = callback->m_L;
        DM_LUA_STACK_CHECK(L, 0);
        if (result != COMP_FACTORY_RESULT_LOAD_CANCELLED)
        {
            // Use raw access to self so global metamethods cannot raise errors outside PCall.
            dmScript::GetInstanceRaw(L);
            lua_rawgeti(L, LUA_REGISTRYINDEX, callback->m_FunctionRef);
            lua_rawgeti(L, LUA_REGISTRYINDEX, callback->m_SelfRef);
            lua_pushvalue(L, -1);
            dmScript::SetInstanceRaw(L);
            bool valid = callback->m_GameObjectScript ? dmGameObject::IsScriptInstanceValid(callback->m_GameObjectScript) : dmScript::IsInstanceValid(L);
            if (valid)
            {
                dmScript::PushURL(L, callback->m_URL);
                lua_pushboolean(L, result == COMP_FACTORY_RESULT_OK);
                dmScript::PCall(L, 3, 0);
            }
            else
            {
                lua_pop(L, 2);
                dmLogError("Could not run factory.load complete callback because the instance has been deleted.");
            }

            dmScript::SetInstanceRaw(L);
        }

        DestroyFactoryLuaCallback(callback);
    }

    /*# Get factory status
     *
     * This returns status of the factory.
     *
     * Calling this function when the factory is not marked as dynamic loading always returns
     * factory.STATUS_LOADED.
     *
     * @name factory.get_status
     * @param [url] [type:string|hash|url] the factory component to get status from
     * @return status [type:factory.STATUS] status of the factory component
     */
    static int FactoryComp_GetStatus(lua_State* L)
    {
        FactoryTarget target;
        PushFactoryCaller(L, &target, 0);
        CheckFactoryComponent(L, &target);
        lua_pushinteger(L, CompFactoryGetStatus(target.m_World, target.m_Component));
        return 1;
    }

    /*# Unload resources previously loaded using factory.load
     *
     * This decreases the reference count for each resource loaded with factory.load. If reference is zero, the resource is destroyed.
     *
     * Calling this function when the factory is not marked as dynamic loading does nothing.
     *
     * @name factory.unload
     * @param [url] [type:string|hash|url] the factory component to unload
     *
     * @examples
     *
     * How to unload resources of a factory prototype loaded with factory.load
     *
     * ```lua
     * factory.unload("#factory")
     * ```
     */
    static int FactoryComp_Unload(lua_State* L)
    {
        FactoryTarget target;
        PushFactoryCaller(L, &target, 0);
        CheckFactoryComponent(L, &target);
        CompFactoryResult result = CompFactoryUnload(target.m_World, target.m_Component);
        if (result != COMP_FACTORY_RESULT_OK)
        {
            return FactoryMakeLuaError(L, result, target.m_Receiver, 0);
        }
        return 0;
    }


    /*# Load resources of a factory prototype.
     *
     * Resources are referenced by the factory component until the existing (parent) collection is destroyed or factory.unload is called.
     *
     * Calling this function when the factory is not marked as dynamic loading does nothing.
     *
     * @name factory.load
     * @param [url] [type:string|hash|url] the factory component to load
     * @param [complete_function] [type:fun(self:script_instance, url:url, result:boolean)] function to call when resources are loaded.
     *
     * `self`
     * : [type:script_instance] The current script instance.
     *
     * `url`
     * : [type:url] url of the factory component
     *
     * `result`
     * : [type:boolean] True if resources were loaded successfully
     *
     * @examples
     *
     * How to load resources of a factory prototype.
     *
     * ```lua
     * factory.load("#factory", function(self, url, result) end)
     * ```
     */
    static int FactoryComp_Load(lua_State* L)
    {
        if (!lua_isfunction(L, 2))
        {
            return luaL_error(L, "Argument #2 is expected to be completion function.");
        }

        FactoryTarget target;
        dmGameObject::HScriptInstance script;
        PushFactoryCaller(L, &target, &script);
        CheckFactoryComponent(L, &target);
        FactoryLuaCallback* callback = new FactoryLuaCallback();
        callback->m_L = dmScript::GetMainThread(L);
        callback->m_URL = target.m_Receiver;
        callback->m_GameObjectScript = script;
        callback->m_SelfRef = dmScript::Ref(L, LUA_REGISTRYINDEX);
        lua_pushvalue(L, 2);
        callback->m_FunctionRef = dmScript::Ref(L, LUA_REGISTRYINDEX);

        const FactoryLoadRequest request = { FactoryLoadComplete, callback };
        CompFactoryResult result = CompFactoryLoad(target.m_World, target.m_Component, request);
        if (result != COMP_FACTORY_RESULT_OK)
        {
            DestroyFactoryLuaCallback(callback);
            return FactoryMakeLuaError(L, result, target.m_Receiver, 0);
        }

        return 0;
    }


    /*# make a factory create a new game object
     *
     * The URL identifies which factory should create the game object.
     * If the game object is created inside of the frame (e.g. from an update callback), the game object will be created instantly, but none of its component will be updated in the same frame.
     *
     * Properties defined in scripts in the created game object can be overridden through the properties-parameter below.
     * See go.property for more information on script properties.
     *
     * [icon:attention] Calling [ref:factory.create] on a factory that is marked as dynamic without having loaded resources
     * using [ref:factory.load] will synchronously load and create resources which may affect application performance.
     *
     * @name factory.create
     * @param url [type:string|hash|url] the factory that should create a game object.
     * @param [position] [type:vector3] the position of the new game object, the position of the game object calling `factory.create()` is used by default, or if the value is `nil`.
     * @param [rotation] [type:quaternion] the rotation of the new game object, the rotation of the game object calling `factory.create()` is used by default, or if the value is `nil`.
     * @param [properties] [type:table<string|hash, any>] the properties defined in a script attached to the new game object.
     * @param [scale] [type:number|vector3] the scale of the new game object (must be greater than 0), the scale of the game object containing the factory is used by default, or if the value is `nil`
     * @return id [type:hash] the global id of the spawned game object
     * @examples
     *
     * How to create a new game object:
     *
     * ```lua
     * function init(self)
     *     -- create a new game object and provide property values
     *     self.my_created_object = factory.create("#factory", nil, nil, {my_value = 1})
     *     -- communicate with the object
     *     msg.post(self.my_created_object, "hello")
     * end
     * ```
     *
     * And then let the new game object have a script attached:
     *
     * ```lua
     * go.property("my_value", 0)
     *
     * function init(self)
     *     -- do something with self.my_value which is now one
     * end
     * ```
     */
    static int FactoryComp_Create(lua_State* L)
    {
        lua_settop(L, 5); // Keep the optional argument slots separate from the saved caller.
        DM_LUA_STACK_CHECK(L, 1);

        FactoryTarget target;
        PushFactoryCaller(L, &target, 0);

        dmVMath::Point3 position;
        if (!lua_isnil(L, 2))
        {
            position = dmVMath::Point3(*dmScript::CheckVector3(L, 2));
        }
        else
        {
            position = dmGameObject::GetWorldPosition(target.m_SenderInstance);
        }
        dmVMath::Quat rotation;
        if (!lua_isnil(L, 3))
        {
            rotation = *dmScript::CheckQuat(L, 3);
        }
        else
        {
            rotation = dmGameObject::GetWorldRotation(target.m_SenderInstance);
        }

        dmVMath::Vector3 scale;
        if (!lua_isnil(L, 5))
        {
            // We check for zero in the ToTransform/ResetScale in transform.h
            dmVMath::Vector3* v = dmScript::ToVector3(L, 5);
            if (v != 0)
            {
                scale = *v;
            }
            else
            {
                float val = luaL_checknumber(L, 5);
                scale = dmVMath::Vector3(val, val, val);
            }
        }
        else
        {
            scale = dmGameObject::GetWorldScale(target.m_SenderInstance);
        }

        CheckFactoryComponent(L, &target);
        dmGameObject::HPropertyContainer properties = 0;
        if (lua_istable(L, 4))
        {
            properties = dmGameObject::PropertyContainerCreateFromLua(L, 4);
        }

        dmhash_t id = dmGameObject::CreateInstanceId();
        dmGameObject::HInstance instance;
        dmGameObject::Result result = CompFactorySpawn(target.m_World, target.m_Component, target.m_Collection,
                                                       id, position, rotation, scale, properties, &instance);
        dmScript::SetInstance(L); // Spawning can run the new instance's init script.
        dmGameObject::PropertyContainerDestroy(properties);

        if (result == dmGameObject::RESULT_OK)
        {
            dmScript::PushHash(L, id);
        }
        else
        {
            lua_pushnil(L);
        }

        return 1;
    }

    /*# changes the prototype for the factory
     *
     * Changes the prototype for the factory.
     *
     * @name factory.set_prototype
     * @param [url] [type:string|hash|url] the factory component
     * @param [prototype] [type:string|nil] the path to the new prototype, or `nil`
     *
     * @note
     *   - Requires the factory to have the "Dynamic Prototype" set
     *   - Cannot be set when the state is COMP_FACTORY_STATUS_LOADING
     *   - Setting the prototype to `nil` will revert back to the original prototype.
     *
     * @examples
     *
     * How to unload the previous prototypes resources, and then spawn a new game object
     *
     * ```lua
     * factory.unload("#factory") -- unload the previous resources
     * factory.set_prototype("#factory", "/main/levels/enemyA.goc")
     * local id = factory.create("#factory", go.get_world_position(), vmath.quat())
     * ```
     */
    static int FactoryComp_SetPrototype(lua_State* L)
    {
        FactoryTarget target;
        PushFactoryCaller(L, &target, 0);
        lua_pop(L, 1);
        const char* path = lua_isnil(L, 2) ? 0 : luaL_checkstring(L, 2);
        CheckFactoryComponent(L, &target);
        CompFactoryResult result = CompFactorySetPrototype(target.m_World, target.m_Component, path);
        if (result != COMP_FACTORY_RESULT_OK)
        {
            return FactoryMakeLuaError(L, result, target.m_Receiver, path);
        }

        return 0;
    }

    static const luaL_reg FACTORY_COMP_FUNCTIONS[] =
    {
        {"create",            FactoryComp_Create},
        {"load",              FactoryComp_Load},
        {"unload",            FactoryComp_Unload},
        {"get_status",        FactoryComp_GetStatus},
        {"set_prototype",     FactoryComp_SetPrototype},
        {0, 0}
    };


    void ScriptFactoryRegister(const ScriptLibContext& context)
    {
        lua_State* L = context.m_LuaState;
        luaL_register(L, "factory", FACTORY_COMP_FUNCTIONS);

        #define SETCONSTANT(value, name) \
                lua_pushnumber(L, (lua_Number) value); \
                lua_setfield(L, -2, #name);
        SETCONSTANT(COMP_FACTORY_STATUS_UNLOADED, STATUS_UNLOADED)
        SETCONSTANT(COMP_FACTORY_STATUS_LOADING, STATUS_LOADING)
        SETCONSTANT(COMP_FACTORY_STATUS_LOADED, STATUS_LOADED)
        #undef SETCONSTANT

        lua_pop(L, 1);
    }
}
