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

#include "gameobject_props_lua.h"

#include <stdlib.h>
#include <string.h>

#include <dlib/log.h>
#include <dmsdk/dlib/vmath.h>
#include <script/script.h>

namespace dmGameObject
{
    static PropertyType GetPropertyType(lua_State* L, int index, void** userdata)
    {
        int type = lua_type(L, index);
        switch (type)
        {
            case LUA_TNUMBER:
            {
                return PROPERTY_TYPE_NUMBER;
            }
            case LUA_TBOOLEAN:
            {
                return PROPERTY_TYPE_BOOLEAN;
            }
            case LUA_TSTRING:
            {
                return PROPERTY_TYPE_TEXT;
            }
            case LUA_TUSERDATA:
            {
                *userdata = lua_touserdata(L, index);
                switch (dmScript::GetBuiltinUserType(L, index))
                {
                    case dmScript::SCRIPT_TYPE_HASH:
                    {
                        return PROPERTY_TYPE_HASH;
                    }
                    case dmScript::SCRIPT_TYPE_URL:
                    {
                        return PROPERTY_TYPE_URL;
                    }
                    case dmScript::SCRIPT_TYPE_VECTOR3:
                    {
                        return PROPERTY_TYPE_VECTOR3;
                    }
                    case dmScript::SCRIPT_TYPE_VECTOR4:
                    {
                        return PROPERTY_TYPE_VECTOR4;
                    }
                    case dmScript::SCRIPT_TYPE_QUAT:
                    {
                        return PROPERTY_TYPE_QUAT;
                    }
                    case dmScript::SCRIPT_TYPE_MATRIX4:
                    {
                        return PROPERTY_TYPE_MATRIX4;
                    }
                    default:
                    {
                        dmLogError("Properties type can not be determined.");
                        return PROPERTY_TYPE_COUNT;
                    }
                }
            }
            default:
            {
                dmLogError("Properties can not be of type '%s'.", lua_typename(L, type));
                return PROPERTY_TYPE_COUNT;
            }
        }
    }

    PropertyResult LuaToVar(lua_State* L, int index, PropertyVar& out_var)
    {
        void* userdata = 0;
        out_var.m_Type = GetPropertyType(L, index, &userdata);
        switch (out_var.m_Type)
        {
            case PROPERTY_TYPE_NUMBER:
            {
                out_var.m_Number = lua_tonumber(L, index);
                return PROPERTY_RESULT_OK;
            }
            case PROPERTY_TYPE_HASH:
            {
                out_var.m_Hash = *(const dmhash_t*)userdata;
                return PROPERTY_RESULT_OK;
            }
            case PROPERTY_TYPE_URL:
            {
                dmMessage::URL* url = (dmMessage::URL*)out_var.m_URL;
                *url = *(const dmMessage::URL*)userdata;
                return PROPERTY_RESULT_OK;
            }
            case PROPERTY_TYPE_VECTOR3:
            {
                Vector3* v = (Vector3*)userdata;
                out_var.m_V4[0] = v->getX();
                out_var.m_V4[1] = v->getY();
                out_var.m_V4[2] = v->getZ();
                return PROPERTY_RESULT_OK;
            }
            case PROPERTY_TYPE_VECTOR4:
            {
                Vector4* v = (Vector4*)userdata;
                out_var.m_V4[0] = v->getX();
                out_var.m_V4[1] = v->getY();
                out_var.m_V4[2] = v->getZ();
                out_var.m_V4[3] = v->getW();
                return PROPERTY_RESULT_OK;
            }
            case PROPERTY_TYPE_QUAT:
            {
                Quat* q = (Quat*)userdata;
                out_var.m_V4[0] = q->getX();
                out_var.m_V4[1] = q->getY();
                out_var.m_V4[2] = q->getZ();
                out_var.m_V4[3] = q->getW();
                return PROPERTY_RESULT_OK;
            }
            case PROPERTY_TYPE_BOOLEAN:
            {
                out_var.m_Bool = (bool) lua_toboolean(L, index);
                return PROPERTY_RESULT_OK;
            }
            case PROPERTY_TYPE_TEXT:
            {
                size_t value_len = 0;
                const char* value = lua_tolstring(L, index, &value_len);
                if (memchr(value, '\0', value_len) != 0)
                {
                    return PROPERTY_RESULT_UNSUPPORTED_VALUE;
                }

                out_var.m_Text = value;
                return PROPERTY_RESULT_OK;
            }
            case PROPERTY_TYPE_MATRIX4:
            {
                Matrix4* m  = (Matrix4*) userdata;
                Vector4& c0 = (*m)[0];
                float& v0   = c0[0];
                memcpy(out_var.m_M4, &v0, sizeof(out_var.m_M4));
                return PROPERTY_RESULT_OK;
            }
            default:
            {
                return PROPERTY_RESULT_UNSUPPORTED_TYPE;
            }
        }
    }

    void LuaPushVar(lua_State* L, const PropertyVar& var)
    {
        switch (var.m_Type)
        {
        case PROPERTY_TYPE_NUMBER:
            lua_pushnumber(L, var.m_Number);
            break;
        case PROPERTY_TYPE_HASH:
            dmScript::PushHash(L, var.m_Hash);
            break;
        case PROPERTY_TYPE_URL:
        {
            dmMessage::URL* url = (dmMessage::URL*) var.m_URL;
            dmScript::PushURL(L, *url);
        }
            break;
        case PROPERTY_TYPE_VECTOR3:
            dmScript::PushVector3(L, dmVMath::Vector3(var.m_V4[0], var.m_V4[1], var.m_V4[2]));
            break;
        case PROPERTY_TYPE_VECTOR4:
            dmScript::PushVector4(L, dmVMath::Vector4(var.m_V4[0], var.m_V4[1], var.m_V4[2], var.m_V4[3]));
            break;
        case PROPERTY_TYPE_QUAT:
            dmScript::PushQuat(L, dmVMath::Quat(var.m_V4[0], var.m_V4[1], var.m_V4[2], var.m_V4[3]));
            break;
        case PROPERTY_TYPE_BOOLEAN:
            lua_pushboolean(L, var.m_Bool);
            break;
        case PROPERTY_TYPE_TEXT:
            lua_pushstring(L, var.m_Text);
            break;
        case PROPERTY_TYPE_MATRIX4:
            dmScript::PushMatrix4(L, dmVMath::Matrix4(
                dmVMath::Vector4(var.m_M4[0],  var.m_M4[1],  var.m_M4[2],  var.m_M4[3]),
                dmVMath::Vector4(var.m_M4[4],  var.m_M4[5],  var.m_M4[6],  var.m_M4[7]),
                dmVMath::Vector4(var.m_M4[8],  var.m_M4[9],  var.m_M4[10], var.m_M4[11]),
                dmVMath::Vector4(var.m_M4[12], var.m_M4[13], var.m_M4[14], var.m_M4[15])));
            break;
        default:
            break;
        }
    }

    HPropertyContainer PropertyContainerCreateFromLua(lua_State* L, int index)
    {
        DM_LUA_STACK_CHECK(L, 0);

        PropertyContainerBuilderParams params;

        luaL_checktype(L, index, LUA_TTABLE);
        lua_pushvalue(L, index);

        lua_pushnil(L);
        while (lua_next(L, -2) != 0)
        {
            if (lua_isstring(L, -2))
            {
                void* userdata = 0;
                switch (GetPropertyType(L, -1, &userdata))
                {
                    case PROPERTY_TYPE_NUMBER:
                    {
                        ++params.m_NumberCount;
                        break;
                    }
                    case PROPERTY_TYPE_HASH:
                    {
                        ++params.m_HashCount;
                        break;
                    }
                    case PROPERTY_TYPE_URL:
                    {
                        ++params.m_URLCount;
                        break;
                    }
                    case PROPERTY_TYPE_VECTOR3:
                    {
                        ++params.m_Vector3Count;
                        break;
                    }
                    case PROPERTY_TYPE_VECTOR4:
                    {
                        ++params.m_Vector4Count;
                        break;
                    }
                    case PROPERTY_TYPE_QUAT:
                    {
                        ++params.m_QuatCount;
                        break;
                    }
                    case PROPERTY_TYPE_BOOLEAN:
                    {
                        ++params.m_BoolCount;
                        break;
                    }
                    case PROPERTY_TYPE_TEXT:
                    {
                        size_t value_len = 0;
                        const char* value = lua_tolstring(L, -1, &value_len);
                        // Text is stored as null-terminated strings with 32-bit lengths, so reject embedded nulls
                        // and values that would overflow either the length or the accumulated storage size.
                        // E.g "embedded\0null" would be considered an invalid property.
                        if (value_len >= UINT32_MAX || memchr(value, '\0', value_len) != 0 || params.m_TextSize > UINT32_MAX - (uint32_t)value_len - 1)
                        {
                            lua_pop(L, 3);
                            return 0x0;
                        }

                        ++params.m_TextCount;
                        params.m_TextSize += (uint32_t)value_len + 1;
                        break;
                    }
                    case PROPERTY_TYPE_MATRIX4: // Not supported
                    case PROPERTY_TYPE_COUNT:
                    {
                        lua_pop(L, 3);
                        return 0x0;
                    }
                }
            }

            lua_pop(L, 1);
        }

        HPropertyContainerBuilder builder = PropertyContainerCreateBuilder(params);
        lua_pushnil(L);
        while (lua_next(L, -2) != 0)
        {
            if (lua_isstring(L, -2))
            {
                void* userdata = 0;
                dmhash_t id = dmHashString64(lua_tostring(L, -2));
                switch (GetPropertyType(L, -1, &userdata))
                {
                    case PROPERTY_TYPE_NUMBER:
                    {
                        PropertyContainerPushFloat(builder, id, lua_tonumber(L, -1));
                        break;
                    }
                    case PROPERTY_TYPE_HASH:
                    {
                        PropertyContainerPushHash(builder, id, *(const dmhash_t*)userdata);
                        break;
                    }
                    case PROPERTY_TYPE_URL:
                    {
                        PropertyContainerPushURL(builder, id, (const char*)userdata);
                        break;
                    }
                    case PROPERTY_TYPE_VECTOR3:
                    {
                        PropertyContainerPushVector3(builder, id, (const float*)dmScript::CheckVector3(L, -1));
                        break;
                    }
                    case PROPERTY_TYPE_VECTOR4:
                    {
                        PropertyContainerPushVector4(builder, id, (const float*)dmScript::CheckVector4(L, -1));
                        break;
                    }
                    case PROPERTY_TYPE_QUAT:
                    {
                        PropertyContainerPushQuat(builder, id, (const float*)dmScript::CheckQuat(L, -1));
                        break;
                    }
                    case PROPERTY_TYPE_BOOLEAN:
                    {
                        PropertyContainerPushBool(builder, id, lua_toboolean(L, -1) != 0);
                        break;
                    }
                    case PROPERTY_TYPE_TEXT:
                    {
                        size_t value_len = 0;
                        const char* value = lua_tolstring(L, -1, &value_len);
                        PropertyContainerPushText(builder, id, value, (uint32_t)value_len);
                        break;
                    }
                    case PROPERTY_TYPE_MATRIX4: // Not supported
                    case PROPERTY_TYPE_COUNT:
                    {
                        assert(false);
                        break;
                    }
                }
            }

            lua_pop(L, 1);
        }

        lua_pop(L, 1);
        return PropertyContainerCreate(builder);
    }
}

namespace dmScript
{
    dmGameObject::HPropertyContainer PropertyContainerCreateFromLua(lua_State* L, int index)
    {
        return dmGameObject::PropertyContainerCreateFromLua(L, index);
    }
}
