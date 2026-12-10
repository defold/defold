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

#ifndef DM_GAMESYS_SCRIPT_BOX3D_H
#define DM_GAMESYS_SCRIPT_BOX3D_H

#include <box3d/id.h>
#include <dmsdk/dlib/hash.h>

#define BOX3D_TYPE_NAME_BODY "b3d.body"
#define BOX3D_TYPE_NAME_WORLD "b3d.world"

struct lua_State;

namespace dmGameSystem
{
    struct Box3DLuaBody
    {
        b3BodyId  m_Id;
        b3WorldId m_World;
        dmhash_t  m_GameObjectId;
    };

    const Box3DLuaBody* CheckBox3DBody(lua_State* L);
    void                ScriptBox3DInitializeBody(lua_State* L, float physics_scale);
    void                ScriptBox3DInitializeWorld(lua_State* L);
}

#endif
