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

#ifndef DM_SCRIPT_VMATH_H
#define DM_SCRIPT_VMATH_H

#include <dlib/vmath.h>

extern "C"
{
#include <lua/lua.h>
}

namespace dmScript
{
    // Check a message field at the top of the Lua stack, including its numeric components.
    const dmVMath::Vector3* CheckVector3Field(lua_State* L, const char* name);
    const dmVMath::Vector4* CheckVector4Field(lua_State* L, const char* name);
    const dmVMath::Quat*    CheckQuatField(lua_State* L, const char* name);
    const dmVMath::Matrix4* CheckMatrix4Field(lua_State* L, const char* name);

    void InitializeVmath(lua_State* L);
}

#endif // DM_SCRIPT_VMATH_H
