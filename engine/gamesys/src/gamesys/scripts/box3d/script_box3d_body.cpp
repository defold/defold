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
#include <dmsdk/script/script.h>

#include "script_box3d.h"

extern "C" {
#include <lua/lauxlib.h>
}

/*# Box3D bodies
 * Positions and linear velocities use game units. Angular velocities use radians per second.
 * Disabled bodies report zero velocity and ignore velocity and sleep requests.
 * @document
 * @name b3d.body
 * @namespace b3d.body
 * @language Lua
 */
namespace dmGameSystem
{
    static const Box3DLuaBody* GetValidBody(lua_State* L)
    {
        const Box3DLuaBody* body = (const Box3DLuaBody*)luaL_checkudata(L, 1, BOX3D_TYPE_NAME_BODY);
        return b3World_IsValid(body->m_World) && b3Body_IsValid(body->m_Id) ? body : 0;
    }

    const Box3DLuaBody* CheckBox3DBody(lua_State* L)
    {
        const Box3DLuaBody* body = GetValidBody(L);
        if (!body)
        {
            luaL_error(L, "Box3D collision component has been destroyed");
        }

        return body;
    }

    /*# Check whether a body handle still refers to a live Box3D body.
     * @name b3d.body.is_valid
     * @param body [type:b3Body] body handle
     * @return valid [type:boolean] false if the body or its world has been destroyed
     */
    static int IsValid(lua_State* L)
    {
        lua_pushboolean(L, GetValidBody(L) != 0);
        return 1;
    }

    static float GetPhysicsScale(lua_State* L)
    {
        return (float)lua_tonumber(L, lua_upvalueindex(1));
    }

    static b3Vec3 CheckVec(lua_State* L, int index, float scale)
    {
        dmVMath::Vector3 v = *dmScript::CheckVector3(L, index) * scale;
        b3Vec3 result = { v.getX(), v.getY(), v.getZ() };
        luaL_argcheck(L, b3IsValidVec3(result), index, "expected a finite vector");
        return result;
    }

    static void PushVec(lua_State* L, b3Vec3 v, float scale)
    {
        dmScript::PushVector3(L, dmVMath::Vector3(v.x, v.y, v.z) * scale);
    }

    /*# Read the world position and orientation.
     * @name b3d.body.get_transform
     * @param body [type:b3Body]
     * @return position [type:vector3] world position
     * @return rotation [type:quaternion] orientation
     */
    static int GetTransform(lua_State* L)
    {
        b3BodyId id = CheckBox3DBody(L)->m_Id;
        b3WorldTransform t = b3Body_GetTransform(id);
        PushVec(L, t.p, 1.0f / GetPhysicsScale(L));
        dmScript::PushQuat(L, dmVMath::Quat(t.q.v.x, t.q.v.y, t.q.v.z, t.q.s));
        return 2;
    }

    /*# Set the body's world position and rotation.
     * The change applies immediately to the physics body only. On the next physics step,
     * enabled kinematic bodies and triggers take their game object's world transform.
     * Dynamic bodies do the same when `physics.allow_dynamic_transforms` is enabled.
     * @name b3d.body.set_transform
     * @param body [type:b3Body]
     * @param position [type:vector3] world position in game units
     * @param rotation [type:quaternion] world rotation as a unit quaternion
     */
    static int SetTransform(lua_State* L)
    {
        b3BodyId id = CheckBox3DBody(L)->m_Id;
        b3Vec3 p = CheckVec(L, 2, GetPhysicsScale(L));
        dmVMath::Quat* q = dmScript::CheckQuat(L, 3);
        b3Quat rotation = { { q->getX(), q->getY(), q->getZ() }, q->getW() };
        luaL_argcheck(L, b3IsValidQuat(rotation), 3, "expected a unit quaternion");
        b3Body_SetTransform(id, p, rotation);
        return 0;
    }

    /*# Check whether the body is awake.
     * @name b3d.body.is_awake
     * @param body [type:b3Body] body handle
     * @return awake [type:boolean] true if the body is awake
     */
    static int IsAwake(lua_State* L)
    {
        lua_pushboolean(L, b3Body_IsAwake(CheckBox3DBody(L)->m_Id));
        return 1;
    }

    /*# Wake or put the dynamic body to sleep.
     * @name b3d.body.set_awake
     * @param body [type:b3Body]
     * @param awake [type:boolean]
     */
    static int SetAwake(lua_State* L)
    {
        luaL_checktype(L, 2, LUA_TBOOLEAN);
        b3Body_SetAwake(CheckBox3DBody(L)->m_Id, lua_toboolean(L, 2));
        return 0;
    }

    /*# Read the linear velocity in game units per second.
     * @name b3d.body.get_linear_velocity
     * @param body [type:b3Body]
     * @return velocity [type:vector3]
     */
    static int GetLinear(lua_State* L)
    {
        b3BodyId id = CheckBox3DBody(L)->m_Id;
        PushVec(L, b3Body_GetLinearVelocity(id), 1.0f / GetPhysicsScale(L));
        return 1;
    }

    /*# Set the linear velocity in game units per second.
     * @name b3d.body.set_linear_velocity
     * @param body [type:b3Body]
     * @param velocity [type:vector3]
     */
    static int SetLinear(lua_State* L)
    {
        b3BodyId id = CheckBox3DBody(L)->m_Id;
        b3Body_SetLinearVelocity(id, CheckVec(L, 2, GetPhysicsScale(L)));
        return 0;
    }

    /*# Read angular velocity in radians per second.
     * @name b3d.body.get_angular_velocity
     * @param body [type:b3Body]
     * @return velocity [type:vector3]
     */
    static int GetAngular(lua_State* L)
    {
        b3BodyId id = CheckBox3DBody(L)->m_Id;
        PushVec(L, b3Body_GetAngularVelocity(id), 1.0f);
        return 1;
    }

    /*# Set angular velocity in radians per second.
     * @name b3d.body.set_angular_velocity
     * @param body [type:b3Body]
     * @param velocity [type:vector3]
     */
    static int SetAngular(lua_State* L)
    {
        b3BodyId id = CheckBox3DBody(L)->m_Id;
        b3Body_SetAngularVelocity(id, CheckVec(L, 2, 1.0f));
        return 0;
    }

    static const luaL_Reg BODIES[] = {
        { "is_valid", IsValid },
        { "get_transform", GetTransform },
        { "set_transform", SetTransform },
        { "is_awake", IsAwake },
        { "set_awake", SetAwake },
        { "get_linear_velocity", GetLinear },
        { "set_linear_velocity", SetLinear },
        { "get_angular_velocity", GetAngular },
        { "set_angular_velocity", SetAngular },
        { 0, 0 }
    };

    void ScriptBox3DInitializeBody(lua_State* L, float physics_scale)
    {
        lua_newtable(L);
        lua_pushnumber(L, physics_scale);
        luaL_openlib(L, 0, BODIES, 1);
        lua_setfield(L, -2, "body");
    }

}
