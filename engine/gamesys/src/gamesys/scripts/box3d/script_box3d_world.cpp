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
#include "script_box3d.h"

extern "C" {
#include <lua/lauxlib.h>
}

/*# Box3D worlds
 * A collection owns its Box3D world. Use [ref:b3d.get_world] to obtain a handle.
 * @document
 * @name b3d.world
 * @namespace b3d.world
 * @language Lua
 */
namespace dmGameSystem
{
    /*# Check whether a world handle still refers to a live Box3D world.
     * @name b3d.world.is_valid
     * @param world [type:b3World] world handle
     * @return valid [type:boolean] false if the world has been destroyed
     */
    static int IsValid(lua_State* L)
    {
        const b3WorldId* world = (const b3WorldId*)luaL_checkudata(L, 1, BOX3D_TYPE_NAME_WORLD);
        lua_pushboolean(L, b3World_IsValid(*world));
        return 1;
    }

    void ScriptBox3DInitializeWorld(lua_State* L)
    {
        lua_newtable(L);
        lua_pushcfunction(L, IsValid);
        lua_setfield(L, -2, "is_valid");
        lua_setfield(L, -2, "world");
    }

}
