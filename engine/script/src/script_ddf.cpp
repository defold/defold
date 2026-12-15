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

#include "script.h"
#include "script_private.h"
#include "script_vmath.h"
#include <ddf/ddf_util.h>
#include <dlib/hashtable.h>
#include <dlib/align.h>
#include <dlib/inline.h>
#include <dlib/profile.h>
#include <script/ddf_script.h>

#include <string.h>
extern "C"
{
#include <lua/lua.h>
#include <lua/lauxlib.h>
}

namespace dmScript
{
    static const dmhash_t DDF_TYPE_NAME_HASH_POINT3    = dmHashString64("point3");
    static const dmhash_t DDF_TYPE_NAME_HASH_VECTOR3   = dmHashString64("vector3");
    static const dmhash_t DDF_TYPE_NAME_HASH_VECTOR4   = dmHashString64("vector4");
    static const dmhash_t DDF_TYPE_NAME_HASH_QUAT      = dmHashString64("quat");
    static const dmhash_t DDF_TYPE_NAME_HASH_MATRIX4   = dmHashString64("matrix4");
    static const dmhash_t DDF_TYPE_NAME_HASH_LUAREF    = dmHashString64("lua_ref");

    dmHashTable<uintptr_t, MessageDecoder> g_Decoders;

    static void DoLuaTableToDDF(lua_State* L, const dmDDF::Descriptor* descriptor,
                                char* buffer, char** data_start, const char* data_last, int index, char* pointer_base);
    static void DDFToLuaValue(lua_State* L, const dmDDF::FieldDescriptor* f, const char* data, uintptr_t pointers_offset);

    static void WriteDDFString(lua_State* L, const char* value, char* where,
                               char** data_start, const char* data_end, const char* pointer_base)
    {
        const size_t size = strlen(value) + 1;
        if (size > (size_t)(data_end - *data_start))
        {
            luaL_error(L, "Message data doesn't fit");
        }

        memcpy(*data_start, value, size);
        // Offsets are relative to the root, including strings in nested messages and arrays.
        *(const char**)where = (const char*)(*data_start - pointer_base);
        *data_start += size;
    }

    static void DefaultLuaValueToDDF(lua_State* L, const dmDDF::FieldDescriptor* f,
                                     char* buffer, char** data_start, const char* data_end, const char* default_value, char* pointer_base)
    {
        switch (f->m_Type)
        {
            case dmDDF::TYPE_INT32:
            {
                *((int32_t *) &buffer[f->m_Offset]) = *((int32_t*) default_value);
            }
            break;

            case dmDDF::TYPE_UINT32:
            {
                *((uint32_t *) &buffer[f->m_Offset]) = *((uint32_t*) default_value);
            }
            break;

            case dmDDF::TYPE_UINT64:
            {
                // Generated defaults have four-byte alignment even for 64-bit values.
                memcpy(buffer + f->m_Offset, default_value, sizeof(uint64_t));
            }
            break;

            case dmDDF::TYPE_BOOL:
            {
                *((bool *) &buffer[f->m_Offset]) = *((bool*) default_value);
            }
            break;

            case dmDDF::TYPE_FLOAT:
            {
                *((float *) &buffer[f->m_Offset]) = *((float*) default_value);
            }
            break;

            case dmDDF::TYPE_STRING:
            {
                WriteDDFString(L, default_value, &buffer[f->m_Offset], data_start, data_end, pointer_base);
            }
            break;

            case dmDDF::TYPE_ENUM:
            {
                *((int32_t *) &buffer[f->m_Offset]) = *((int32_t*) default_value);
            }
            break;

            default:
            {
                luaL_error(L, "Unsupported type %d for default value in field %s", f->m_Type, f->m_Name);
            }
            break;
        }
    }

    static void UnityValueToDDF(lua_State* L, const dmDDF::FieldDescriptor* f,
                                char* buffer, char** data_start, const char* data_end, char* pointer_base)
    {
        switch (f->m_Type)
        {
            case dmDDF::TYPE_INT32:
            {
                *((int32_t *) &buffer[f->m_Offset]) = 0;
            }
            break;

            case dmDDF::TYPE_UINT32:
            {
                *((uint32_t *) &buffer[f->m_Offset]) = 0;
            }
            break;

            case dmDDF::TYPE_UINT64:
            {
                *((dmhash_t *) &buffer[f->m_Offset]) = 0;
            }
            break;

            case dmDDF::TYPE_BOOL:
            {
                *((bool *) &buffer[f->m_Offset]) = false;
            }
            break;

            case dmDDF::TYPE_FLOAT:
            {
                *((float *) &buffer[f->m_Offset]) = 0;
            }
            break;

            case dmDDF::TYPE_STRING:
            {
                WriteDDFString(L, "", &buffer[f->m_Offset], data_start, data_end, pointer_base);
            }
            break;

            case dmDDF::TYPE_ENUM:
            {
                *((int32_t *) &buffer[f->m_Offset]) = 0;
            }
            break;

            default:
            {
                luaL_error(L, "Unsupported type %d for unity value in field %s", f->m_Type, f->m_Name);
            }
            break;
        }
    }

    // Report the field name because its temporary Lua stack slot has no argument number.
    static void FieldTypeError(lua_State* L, const dmDDF::FieldDescriptor* f, const char* expected)
    {
        luaL_error(L, "Field '%s' expects a %s, got %s.", f->m_Name, expected, luaL_typename(L, -1));
    }

    // Keep the lookup for a conflicting field name out of the encoding loop.
    static DM_NO_INLINE void OneOfConflictError(lua_State* L, const dmDDF::Descriptor* descriptor,
                                                uint32_t selected, const dmDDF::FieldDescriptor* f)
    {
        const dmDDF::FieldDescriptor* previous = dmDDF::FindField(descriptor, selected, 0);
        luaL_error(L, "Cannot set both '%s' and '%s' in the same oneof.", previous->m_Name, f->m_Name);
    }

    // As in luaL_checkinteger and luaL_checknumber, only zero can mean conversion failed.
    static lua_Integer CheckIntegerField(lua_State* L, const dmDDF::FieldDescriptor* f)
    {
        lua_Integer value = lua_tointeger(L, -1);
        if (value == 0 && !lua_isnumber(L, -1))
        {
            FieldTypeError(L, f, "number");
        }

        return value;
    }

    static lua_Number CheckNumberField(lua_State* L, const dmDDF::FieldDescriptor* f)
    {
        lua_Number value = lua_tonumber(L, -1);
        if (value == 0 && !lua_isnumber(L, -1))
        {
            FieldTypeError(L, f, "number");
        }

        return value;
    }

    static void CheckTableField(lua_State* L, const dmDDF::FieldDescriptor* f)
    {
        if (!lua_istable(L, -1))
        {
            FieldTypeError(L, f, "table");
        }
    }

    static void LuaValueToDDF(lua_State* L, const dmDDF::FieldDescriptor* f,
                              char* buffer, char** data_start, const char* data_end, char* pointer_base)
    {
        char* where = &buffer[f->m_Offset];
        bool array = false;
        uint32_t n = 1;
        uint32_t sz = 0;

        if (f->m_Label == dmDDF::LABEL_REPEATED)
        {
            CheckTableField(L, f);

            switch (f->m_Type)
            {
                case dmDDF::TYPE_INT32:
                case dmDDF::TYPE_UINT32:
                    sz = sizeof(int32_t);
                    break;
                case dmDDF::TYPE_UINT64:
                    sz = sizeof(uint64_t);
                    break;
                case dmDDF::TYPE_BOOL:
                    sz = sizeof(bool);
                    break;
                case dmDDF::TYPE_FLOAT:
                    sz = sizeof(float);
                    break;
                case dmDDF::TYPE_STRING:
                    sz = sizeof(const char*);
                    break;
                case dmDDF::TYPE_ENUM:
                    sz = sizeof(int);
                    break;
                case dmDDF::TYPE_MESSAGE:
                    {
                        const dmDDF::Descriptor* d = f->m_MessageDescriptor;
                        sz = d->m_Size;
                        break;
                    }
                default:
                    assert(false);
            }

            n = lua_objlen(L, -1);
            *data_start = (char*)DM_ALIGN(*data_start, 16);
            if (*data_start + n * sz > data_end)
            {
                luaL_error(L, "Message too large.");
                return;
            }

            dmDDF::RepeatedField* repeated = (dmDDF::RepeatedField*) where;
            repeated->m_ArrayCount = n;
            repeated->m_Array = (uintptr_t)(*data_start - pointer_base);

            where = *data_start;
            *data_start += n * sz;
            array = true;
        }

        for (uint32_t i=0;i!=n;i++)
        {
            if (array)
            {
                lua_rawgeti(L, -1, i + 1);
            }

            switch (f->m_Type)
            {
                case dmDDF::TYPE_INT32:
                case dmDDF::TYPE_ENUM:
                {
                    *((int32_t*)where) = (int32_t)CheckIntegerField(L, f);
                    break;
                }

                case dmDDF::TYPE_UINT32:
                {
                    *((uint32_t*)where) = (uint32_t)CheckIntegerField(L, f);
                    break;
                }

                case dmDDF::TYPE_UINT64:
                {
                    const dmhash_t* hash = ToHash(L, -1);
                    if (!hash)
                    {
                        FieldTypeError(L, f, "hash");
                    }

                    *((dmhash_t*)where) = *hash;
                    break;
                }

                case dmDDF::TYPE_BOOL:
                {
                    *((bool*)where) = (bool)lua_toboolean(L, -1);
                    break;
                }

                case dmDDF::TYPE_FLOAT:
                {
                    *((float*)where) = (float)CheckNumberField(L, f);
                    break;
                }

                case dmDDF::TYPE_STRING:
                {
                    const char* s = lua_tostring(L, -1);
                    if (!s)
                    {
                        FieldTypeError(L, f, "string");
                    }

                    WriteDDFString(L, s, where, data_start, data_end, pointer_base);
                    break;
                }

                case dmDDF::TYPE_MESSAGE:
                {
                    const dmDDF::Descriptor* d = f->m_MessageDescriptor;
                    if (!array && !f->m_FullyDefinedType)
                    {
                        uintptr_t aligned = (uintptr_t)DM_ALIGN(*data_start, 16);
                        if (aligned > (uintptr_t)data_end || (uintptr_t)data_end - aligned < d->m_Size)
                        {
                            luaL_error(L, "Message too large.");
                        }

                        *data_start = (char*)aligned;
                        *(uintptr_t*)where = (uintptr_t)(*data_start - pointer_base);
                        where = *data_start;
                        *data_start += d->m_Size;
                    }

                    const dmhash_t name_hash = d->m_NameHash;
                    const bool is_vector3 = name_hash == DDF_TYPE_NAME_HASH_VECTOR3;
                    if (is_vector3 || name_hash == DDF_TYPE_NAME_HASH_POINT3)
                    {
                        const dmVMath::Vector3* v = CheckVector3Field(L, f->m_Name);
                        if (is_vector3)
                        {
                            *((dmVMath::Vector3*)where) = *v;
                        }
                        else
                        {
                            *((dmVMath::Point3*)where) = dmVMath::Point3(*v);
                        }
                    }
                    else if (name_hash == DDF_TYPE_NAME_HASH_VECTOR4)
                    {
                        const dmVMath::Vector4* v = CheckVector4Field(L, f->m_Name);
                        *((dmVMath::Vector4*)where) = *v;
                    }
                    else if (name_hash == DDF_TYPE_NAME_HASH_QUAT)
                    {
                        const dmVMath::Quat* q = CheckQuatField(L, f->m_Name);
                        *((dmVMath::Quat*)where) = *q;
                    }
                    else if (name_hash == DDF_TYPE_NAME_HASH_MATRIX4)
                    {
                        const dmVMath::Matrix4* m = CheckMatrix4Field(L, f->m_Name);
                        *((dmVMath::Matrix4*)where) = *m;
                    }
                    else
                    {
                        CheckTableField(L, f);
                        // Recursive conversions share the caller's Lua stack frame.
                        luaL_checkstack(L, LUA_MINSTACK, "encoding a nested DDF message");
                        DoLuaTableToDDF(L, d, where, data_start, data_end, lua_gettop(L), pointer_base);
                    }

                    break;
                }

                default:
                {
                    luaL_error(L, "Unsupported type %d in field %s", f->m_Type, f->m_Name);
                }
                break;
            }

            if (array)
            {
                lua_pop(L, 1);
                where += sz;
            }
        }
    }

    static inline void ClearMessageWithOneOf(const dmDDF::Descriptor* descriptor, char* buffer)
    {
        // Supplied children clear their own oneofs when encoded into reused storage.
        if (descriptor->m_OneOfDataOffsetsCount)
        {
            memset(buffer, 0, descriptor->m_Size);
        }
    }

    static void DoDefaultLuaTableToDDF(lua_State* L, const dmDDF::Descriptor* descriptor,
                                       char* buffer, char** data_start, const char* data_last, char* pointer_base)
    {
        for (uint32_t i = 0; i < descriptor->m_FieldCount; ++i)
        {
            const dmDDF::FieldDescriptor* f = &descriptor->m_Fields[i];

            // An omitted child has no repeated elements or selected oneof member.
            if (f->m_Label == dmDDF::LABEL_REPEATED || f->m_OneOfIndex != DDF_NO_ONE_OF_INDEX)
            {
                continue;
            }

            // An omitted child can declare defaults even on fields required when the child is supplied.
            if (f->m_DefaultValue)
            {
                DefaultLuaValueToDDF(L, f, buffer, data_start, data_last, f->m_DefaultValue, pointer_base);
            }
            else if (f->m_Type == dmDDF::TYPE_MESSAGE && f->m_FullyDefinedType)
            {
                DoDefaultLuaTableToDDF(L, f->m_MessageDescriptor, &buffer[f->m_Offset], data_start, data_last, pointer_base);
            }
            else if (f->m_Type == dmDDF::TYPE_STRING)
            {
                // The subtree is already zeroed. Only implicit strings need additional storage.
                UnityValueToDDF(L, f, buffer, data_start, data_last, pointer_base);
            }
            else
            {
                switch (f->m_Type)
                {
                    case dmDDF::TYPE_INT32:
                    case dmDDF::TYPE_UINT32:
                    case dmDDF::TYPE_UINT64:
                    case dmDDF::TYPE_BOOL:
                    case dmDDF::TYPE_FLOAT:
                    case dmDDF::TYPE_ENUM:
                    case dmDDF::TYPE_MESSAGE:
                    {
                        break;
                    }

                    default:
                    {
                        luaL_error(L, "Unsupported type %d in omitted field %s", f->m_Type, f->m_Name);
                    }
                }
            }
        }
    }

    // Keep missing-field handling inline when converting a partially filled table.
    static DM_FORCE_INLINE void MissingFieldToDDF(lua_State* L, const dmDDF::FieldDescriptor* f,
                                                  char* buffer, char** data_start, const char* data_end, char* pointer_base)
    {
        // Writing a default for an inactive member would overwrite the selected value.
        if (f->m_OneOfIndex != DDF_NO_ONE_OF_INDEX)
        {
            return;
        }

        if (f->m_Label != dmDDF::LABEL_OPTIONAL)
        {
            luaL_error(L, "Field %s not specified in table", f->m_Name);
        }
        else if (f->m_DefaultValue)
        {
            DefaultLuaValueToDDF(L, f, buffer, data_start, data_end, f->m_DefaultValue, pointer_base);
        }
        else if (f->m_Type == dmDDF::TYPE_MESSAGE)
        {
            // Clear the entire inline subtree once, including empty arrays and absent pointers.
            char* child = &buffer[f->m_Offset];
            memset(child, 0, f->m_FullyDefinedType ? f->m_MessageDescriptor->m_Size : sizeof(void*));
            if (f->m_FullyDefinedType)
            {
                DoDefaultLuaTableToDDF(L, f->m_MessageDescriptor, child, data_start, data_end, pointer_base);
            }
        }
        else
        {
            // For non-message fields without an explicit default, use the type's
            // unit value, e.g. 0 for numbers and "" for strings.
            UnityValueToDDF(L, f, buffer, data_start, data_end, pointer_base);
        }
    }

    static void DoLuaTableToDDF(lua_State* L, const dmDDF::Descriptor* descriptor,
                                char* buffer, char** data_start, const char* data_last, int index, char* pointer_base)
    {
        ClearMessageWithOneOf(descriptor, buffer);

        for (uint32_t i = 0; i < descriptor->m_FieldCount; ++i)
        {
            const dmDDF::FieldDescriptor* f = &descriptor->m_Fields[i];

            lua_pushstring(L, f->m_Name);
            lua_rawget(L, index);
            if (lua_isnil(L, -1))
            {
                MissingFieldToDDF(L, f, buffer, data_start, data_last, pointer_base);
            }
            else
            {
                if (f->m_OneOfIndex != DDF_NO_ONE_OF_INDEX)
                {
                    const uint32_t offset = descriptor->m_OneOfDataOffsets[f->m_OneOfIndex - 1];
                    uint32_t* selected = (uint32_t*)(buffer + offset);
                    if (*selected)
                    {
                        OneOfConflictError(L, descriptor, *selected, f);
                    }

                    *selected = f->m_Number;
                }

                LuaValueToDDF(L, f, buffer, data_start, data_last, pointer_base);
            }

            lua_pop(L, 1);
        }
    }

    static char* CheckDDFDataStart(lua_State* L, const dmDDF::Descriptor* descriptor, char* buffer, uint32_t buffer_size)
    {
        if (descriptor->m_Size > buffer_size)
        {
            luaL_error(L, "sizeof(%s) > %d", descriptor->m_Name, buffer_size);
        }

        return buffer + descriptor->m_Size;
    }

    uint32_t CheckDDF(lua_State* L, const dmDDF::Descriptor* descriptor, char* buffer, uint32_t buffer_size, int index)
    {
        if (index < 0)
        {
            index = lua_gettop(L) + 1 + index;
        }

        char* data_start = CheckDDFDataStart(L, descriptor, buffer, buffer_size);
        const char* data_end = buffer + buffer_size;
        luaL_checktype(L, index, LUA_TTABLE);
        DoLuaTableToDDF(L, descriptor, buffer, &data_start, data_end, index, buffer);
        return data_start - buffer;
    }

    uint32_t CheckDDFDefaults(lua_State* L, const dmDDF::Descriptor* descriptor, char* buffer, uint32_t buffer_size)
    {
        char* data_start = CheckDDFDataStart(L, descriptor, buffer, buffer_size);
        const char* data_end = buffer + buffer_size;
        ClearMessageWithOneOf(descriptor, buffer);
        for (uint32_t i = 0; i < descriptor->m_FieldCount; ++i)
        {
            MissingFieldToDDF(L, &descriptor->m_Fields[i], buffer, &data_start, data_end, buffer);
        }

        return data_start - buffer;
    }

    static void PushDDFFields(lua_State* L, const dmDDF::Descriptor* descriptor, const char* data, uintptr_t pointers_offset)
    {
        lua_createtable(L, 0, descriptor->m_FieldCount);
        for (uint32_t i = 0; i < descriptor->m_FieldCount; ++i)
        {
            const dmDDF::FieldDescriptor* f = &descriptor->m_Fields[i];
            if (f->m_OneOfIndex == DDF_NO_ONE_OF_INDEX || dmDDF::IsOneOfFieldSelected(descriptor, f, data))
            {
                DDFToLuaValue(L, f, data, pointers_offset);
                lua_setfield(L, -2, f->m_Name);
            }
        }
    }

    static void DDFToLuaValue(lua_State* L, const dmDDF::FieldDescriptor* f, const char* data, uintptr_t pointers_offset)
    {
        DM_PROFILE("DDFToLuaValue");

        const char* where = &data[f->m_Offset];
        uint32_t count;
        bool array;

        uint32_t type = f->m_Type;
        if (f->m_Label == dmDDF::LABEL_REPEATED)
        {
            dmDDF::RepeatedField* repeated = (dmDDF::RepeatedField*) &data[f->m_Offset];
            where = (const char*)(repeated->m_Array + pointers_offset);
            count = repeated->m_ArrayCount;
            array = true;

            lua_createtable(L, count, 0);
        }
        else
        {
            array = false;
            count = 1;
            where = &data[f->m_Offset];
        }

        const int*      iptr = (int32_t*) where;
        const uint32_t* uptr = (uint32_t*) where;
        const dmhash_t* hptr = (dmhash_t*) where;
        const float*    fptr = (float*) where;
        const bool*     bptr = (bool*) where;

        for (uint32_t i=0;i!=count;i++)
        {
            switch (type)
            {
                case dmDDF::TYPE_ENUM:
                case dmDDF::TYPE_INT32:
                {
                    lua_pushinteger(L, iptr[i]);
                }
                break;

                case dmDDF::TYPE_UINT32:
                {
                    lua_pushinteger(L, (int)uptr[i]);
                }
                break;

                case dmDDF::TYPE_UINT64:
                {
                    dmScript::PushHash(L, hptr[i]);
                }
                break;

                case dmDDF::TYPE_BOOL:
                {
                    lua_pushboolean(L, bptr[i]);
                }
                break;

                case dmDDF::TYPE_FLOAT:
                {
                    lua_pushnumber(L, fptr[i]);
                }
                break;

                case dmDDF::TYPE_STRING:
                {
                    uintptr_t* ptr = (uintptr_t*) where;
                    uintptr_t loc = ptr[i] + pointers_offset;
                    lua_pushstring(L, (const char*) loc);
                }
                break;

                case dmDDF::TYPE_MESSAGE:
                {
                    const dmDDF::Descriptor* d = f->m_MessageDescriptor;
                    const char* ptr = where + i * d->m_Size;
                    if (!array && !f->m_FullyDefinedType)
                    {
                        uintptr_t location = *(uintptr_t*)where;
                        if (!location)
                        {
                            lua_pushnil(L);
                            break;
                        }

                        ptr = (const char*)(location + pointers_offset);
                    }

                    if (d->m_NameHash == DDF_TYPE_NAME_HASH_VECTOR3)
                    {
                        dmScript::PushVector3(L, *((dmVMath::Vector3*) ptr));
                    }
                    else if (d->m_NameHash == DDF_TYPE_NAME_HASH_POINT3)
                    {
                        dmScript::PushVector3(L, dmVMath::Vector3(*((dmVMath::Vector3*) ptr)));
                    }
                    else if (d->m_NameHash == DDF_TYPE_NAME_HASH_VECTOR4)
                    {
                        dmScript::PushVector4(L, *((dmVMath::Vector4*) ptr));
                    }
                    else if (d->m_NameHash == DDF_TYPE_NAME_HASH_QUAT)
                    {
                        dmScript::PushQuat(L, *((dmVMath::Quat*) ptr));
                    }
                    else if (d->m_NameHash == DDF_TYPE_NAME_HASH_MATRIX4)
                    {
                        dmScript::PushMatrix4(L, *((dmVMath::Matrix4*) ptr));
                    }
                    else if (d->m_NameHash == DDF_TYPE_NAME_HASH_LUAREF)
                    {
                        dmScriptDDF::LuaRef* lua_ref = (dmScriptDDF::LuaRef*) ptr;
                        if (lua_ref->m_Ref)
                        {
                            lua_rawgeti(L, LUA_REGISTRYINDEX, lua_ref->m_ContextTableRef);
                            lua_rawgeti(L, -1, lua_ref->m_Ref);
                            lua_remove(L, -2);
                        }
                        else
                        {
                            lua_pushnil(L);
                        }
                    }
                    else
                    {
                        luaL_checkstack(L, LUA_MINSTACK, "decoding a nested DDF message");
                        PushDDFFields(L, d, ptr, pointers_offset);
                    }
                }
                break;
                default:
                {
                    luaL_error(L, "Unsupported type %d in field %s", f->m_Type, f->m_Name);
                }
            }

            if (array)
            {
                lua_rawseti(L, -2, i+1);
            }
        }
    }

    void PushDDFNoDecoder(lua_State* L, const dmDDF::Descriptor* d, const char* data, bool pointers_are_offsets)
    {
        DM_PROFILE("PushDDFNoDecoder");
        PushDDFFields(L, d, data, pointers_are_offsets ? (uintptr_t)data : 0);
    }

    void PushDDF(lua_State* L, const dmDDF::Descriptor* d, const char* data)
    {
        // TODO: Can/should we use the decoders here too?
        PushDDF(L, d, data, false);
    }

    void PushDDF(lua_State* L, const dmDDF::Descriptor* d, const char* data, bool pointers_are_offsets)
    {
        DM_PROFILE("PushDDF");
        MessageDecoder* decoder = g_Decoders.Get((uintptr_t) d);
        if (decoder) {
            Result r = (*decoder)(L, d, data); // May call PushDDFNoDecoder with different value on pointers_are_offsets
            if (r != RESULT_OK) {
                luaL_error(L, "Failed to decode %s message (%d)", d->m_Name, r);
            }
        } else {
            PushDDFNoDecoder(L, d, data, pointers_are_offsets);
        }
    }

    void RegisterDDFDecoder(void* descriptor, MessageDecoder decoder)
    {
        if (g_Decoders.Full())
        {
            uint32_t capacity = g_Decoders.Capacity() + 128;
            g_Decoders.SetCapacity((100 * capacity) / 80, capacity);
        }
        g_Decoders.Put((uintptr_t) descriptor, decoder);
    }

}
