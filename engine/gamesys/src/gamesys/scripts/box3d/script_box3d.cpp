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

#include <box3d/box3d.h>
#include <dlib/configfile.h>
#include <dlib/math.h>
#include <extension/extension.hpp>
#include <gameobject/script.h>
#include <script/script.h>

#include "gamesys.h"
#include "gamesys_private.h"
#include "components/comp_collision_object.h"
#include "components/bullet3d/comp_collision_object_bullet3d.h"
#include "script_box3d.h"

extern "C" {
#include <lua/lauxlib.h>
}

/*# Box3D physics
 * Manipulate the bodies of collision components in the calling collection's Box3D world.
 * @document
 * @name Box3D
 * @namespace b3d
 * @language Lua
 */

/*# Box3D world owned by a collection
 * @typedef
 * @name b3World
 * @param value [type:userdata] world handle
 */

/*# Box3D body owned by a collision component
 * @typedef
 * @name b3Body
 * @param value [type:userdata] handle valid for the lifetime of the body and its world
 */

namespace dmGameSystem
{
    static void SetType(lua_State* L, const char* name)
    {
        luaL_getmetatable(L, name);
        lua_setmetatable(L, -2);
    }

    static bool CheckBackend(lua_State* L, void* world)
    {
        if (!world)
        {
            return false;
        }

        if (GetPhysicsEngineType((CollisionWorld*)world) != PHYSICS_ENGINE_BOX3D)
        {
            luaL_error(L, "Expected a Box3D collection (backend %d)", GetPhysicsEngineType((CollisionWorld*)world));
        }

        return true;
    }

    /*# get the Box3D world of the calling script's collection
     * Raises a Lua error if the collection uses a different physics backend.
     * @name b3d.get_world
     * @return world [type:b3World|nil] engine-owned world, or nil if the collection has no collision world
     */
    static int GetWorld(lua_State* L)
    {
        DM_LUA_STACK_CHECK(L, 1);
        dmGameObject::HCollection collection = dmGameObject::GetCollection(CheckGoInstance(L));
        void* world = dmGameObject::GetWorld(collection, dmGameObject::GetComponentTypeIndex(collection, COLLISION_OBJECT_EXT_HASH));
        b3WorldId* id = CheckBackend(L, world) ? (b3WorldId*)CompCollisionObjectGetBullet3DWorld(world) : 0;
        if (!id)
        {
            lua_pushnil(L);
            return 1;
        }

        *(b3WorldId*)lua_newuserdata(L, sizeof(b3WorldId)) = *id;
        SetType(L, BOX3D_TYPE_NAME_WORLD);
        return 1;
    }

    /*# get the native body of a collision component
     * Raises a Lua error if the collection uses a different physics backend.
     * @name b3d.get_body
     * @param url [type:string|hash|url] address of the collision component
     * @return body [type:b3Body|nil] body handle, or nil if the component has no body
     */
    static int GetBody(lua_State* L)
    {
        DM_LUA_STACK_CHECK(L, 1);
        dmGameObject::HCollection collection = dmGameObject::GetCollection(CheckGoInstance(L));
        dmGameObject::HComponent component = 0;
        void* world = 0;
        dmMessage::URL url;
        dmGameObject::GetComponentFromLua(L, 1, collection, COLLISION_OBJECT_EXT, &component, &url, &world);
        b3BodyId* id = CheckBackend(L, world) ? (b3BodyId*)CompCollisionObjectGetBullet3DCollisionObject(component) : 0;
        if (!id)
        {
            lua_pushnil(L);
            return 1;
        }

        Box3DLuaBody* b = (Box3DLuaBody*)lua_newuserdata(L, sizeof(Box3DLuaBody));
        b->m_Id = *id;
        b->m_World = b3Body_GetWorld(b->m_Id);
        b->m_GameObjectId = url.m_Path;
        SetType(L, BOX3D_TYPE_NAME_BODY);
        return 1;
    }

    /*# Get the ID of the game object that owns a Box3D body.
     * Raises a Lua error if the body or its world has been destroyed.
     * @name b3d.get_gameobject_id
     * @param body [type:b3Body] body handle from [ref:b3d.get_body]
     * @return id [type:hash] the owning game object's ID
     */
    static int GetGameObjectId(lua_State* L)
    {
        DM_LUA_STACK_CHECK(L, 1);
        dmScript::PushHash(L, CheckBox3DBody(L)->m_GameObjectId);
        return 1;
    }

    /*# Box3D version information
     * @struct
     * @name b3d.version_info
     * @member version [type:string] full Box3D version string
     * @member major [type:integer] first version number
     * @member middle [type:integer] second version number
     * @member minor [type:integer] third version number
     */

    /*# Get the version of the active Box3D library.
     * @name b3d.get_version
     * @return info [type:b3d.version_info] version information
     */
    static int GetVersion(lua_State* L)
    {
        DM_LUA_STACK_CHECK(L, 1);
        b3Version version = b3GetVersion();
        lua_createtable(L, 0, 4);
        lua_pushfstring(L, "%d.%d.%d", version.major, version.minor, version.revision);
        lua_setfield(L, -2, "version");
        lua_pushinteger(L, version.major);
        lua_setfield(L, -2, "major");
        lua_pushinteger(L, version.minor);
        lua_setfield(L, -2, "middle");
        lua_pushinteger(L, version.revision);
        lua_setfield(L, -2, "minor");
        return 1;
    }

    static const luaL_Reg MODULE[] = {
        { "get_body", GetBody },
        { "get_world", GetWorld },
        { "get_gameobject_id", GetGameObjectId },
        { "get_version", GetVersion },
        { 0, 0 }
    };

    static dmExtension::Result Initialize(dmExtension::Params* params)
    {
        lua_State* L = params->m_L;
        luaL_newmetatable(L, BOX3D_TYPE_NAME_BODY);
        lua_pop(L, 1);
        luaL_newmetatable(L, BOX3D_TYPE_NAME_WORLD);
        lua_pop(L, 1);
        luaL_register(L, "b3d", MODULE);
        float scale = params->m_ConfigFile ? dmConfigFile::GetFloat(params->m_ConfigFile, "physics.scale", 1.0f) : 1.0f;
        ScriptBox3DInitializeBody(L, dmMath::Clamp(scale, dmPhysics::MIN_SCALE, dmPhysics::MAX_SCALE));
        ScriptBox3DInitializeWorld(L);
        lua_pop(L, 1);
        return dmExtension::RESULT_OK;
    }

    static dmExtension::Result Register(dmExtension::HExtension extension)
    {
        dmExtension::SetInitializeFn(extension, Initialize);
        return dmExtension::RESULT_OK;
    }

    DM_DECLARE_EXTENSION(ScriptBox3DExt, Register, 0)
}
