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

#include <stdint.h>
#include <string.h>
#include <dlib/align.h>
#include <dlib/log.h>
#include <dlib/dstrings.h>
#include <dlib/static_assert.h>
#include "script.h"
#include "script_private.h"

extern "C"
{
#include <lua/lauxlib.h>
#include <lua/lualib.h>
}

// custom type when writing negative numbers or hashes as keys
// the rest of the types used when serializing a table come from lua.h
// make sure these types have a value quite a bit higher than the types in lua.h
#define LUA_TNEGATIVENUMBER 64
#define LUA_THASH 65

namespace dmScript
{
    const int TABLE_MAGIC = 0x42544448;
    const uint32_t TABLE_VERSION_CURRENT = 5;
    const uint32_t TABLE_VERSION_BASE = 4;
    const uint32_t TABLE_VERSION_HASH_KEYS_ADDED = TABLE_VERSION_CURRENT;

    /*
     * Version 0:
     *    Written without a header. Original table serialization format:
     *
     *      uint16_t   count
     *
     *      char   key_type (LUA_TSTRING or LUA_TNUMBER)
     *      char   value_type (LUA_TXXX)
     *      T      key (null terminated string or uint16_t)
     *      T      value
     *
     *      char   key_type (LUA_TSTRING or LUA_TNUMBER)
     *      char   value_type (LUA_TXXX)
     *      T      key (null terminated string or uint16_t)
     *      T      value
     *      ...
     *      if value is of type Vector3, Vector4, Quat, Matrix4 or Hash i.e. LUA_TUSERDATA, the first byte in value is the SubType
     *
     * Version 1:
     *    Adds a header block to the table at the head of the input, containing a magic identifier
     *    and version information. Keys of type LUA_TNUMBER use a variable length encoding, with continuation
     *    between bytes signaled by the MSB.
     *
     *    The values of the magic word is chosen so that it will not match values that could be created using
     *    the previous serialization format: this is exploited in implementing backward compatibility when reading
     *    serialized tables.
     *
     *    For the sake of brevity, the header block is not repeated for tables that are nested within this serialized data:
     *    i.e. we assume that the version is uniform throughout any one data set.
     *
     *    LUA_TNUMBER keys are restricted to 32 bits in length, an increase of 16 bits from the original version.
     *
     *    In all other respects, data is serialized in the same way. In particular, note that although users may
     *    create sparse arrays using 32 bit numbers as keys, we remain limited to 65536 (0xffff) rows per table.
     *
     *    Outside of their uses as keys, numerical values are not encoded in the fashion described above.
     *    For the imagined use cases, we consider it likely that taking this approach with keys will lead to smaller files,
     *    since a typical key will fit within a single byte of data. Numerical values when used elsewhere are essentially random
     *    and so we cannot guarantee that this encoding method will yield smaller data in such cases.
     *
     * Version 2:
     *    Adds support for binary strings.
     *
     * Version 3:
     *    Adds support for negative numeric keys (type LUA_TNEGATIVENUMBER). Always writes four bytes.
     *
     * Version 4:
     *    Adds support for more than 65535 keys in a table.
     * 
     * Version 5:
     *    Adds support for hash userdata (type LUA_THASH) as keys.
     */

    static bool EncodeMSB(uint32_t value, char*& buffer, const char* buffer_end)
    {
        bool ok = true;
        while (0x7f < value)
        {
            if (buffer >= buffer_end)
            {
                break;
            }
            *buffer++ = ((uint8_t)(value & 0x7f)) | 0x80;
            value >>= 7;
        }
        if (buffer < buffer_end)
        {
            *buffer++ = ((uint8_t)value) & 0x7f;
        }
        else
        {
            ok = false;
        }
        return ok;
    }

    static bool DecodeMSB(uint32_t& value, const char*& buffer)
    {
        bool ok = true;
        const uint32_t MAX_CONSUMED = 5;
        uint32_t consumed = 0;
        uint32_t decoded = 0;
        uint8_t count = 0;
        while (true)
        {
            uint8_t current = (uint8_t)*buffer++;
            ++consumed;
            decoded |= (current & 0x7f) << (7 * count++);
            if (0 == (current & 0x80))
            {
                break;
            }
            else if (consumed > MAX_CONSUMED)
            {
                ok = false;
                break;
            }
        }
        value = decoded;
        return ok;
    }

    enum SubType
    {
        SUB_TYPE_VECTOR3    = 0,
        SUB_TYPE_VECTOR4    = 1,
        SUB_TYPE_QUAT       = 2,
        SUB_TYPE_MATRIX4    = 3,
        SUB_TYPE_HASH       = 4,
        SUB_TYPE_URL        = 5,

        SUB_TYPE_MAX // See below
    };

    struct GlobalInit
    {
        GlobalInit() {
            // Make sure the struct sizes are in sync! Think of potential save files!
            DM_STATIC_ASSERT(SUB_TYPE_MAX==6, Must_Add_SubType_Size);
            DM_STATIC_ASSERT(sizeof(dmMessage::URL) == 32, Invalid_Struct_Size);
            DM_STATIC_ASSERT(sizeof(dmhash_t) == 8, Invalid_Struct_Size);
            DM_STATIC_ASSERT(sizeof(dmVMath::Vector3) == 16, Invalid_Struct_Size);
            DM_STATIC_ASSERT(sizeof(dmVMath::Vector4) == 16, Invalid_Struct_Size);
            DM_STATIC_ASSERT(sizeof(dmVMath::Quat)    == 16, Invalid_Struct_Size);
            DM_STATIC_ASSERT(sizeof(dmVMath::Matrix4) == 64, Invalid_Struct_Size);
        }

    } g_ScriptTableInit;

    static bool IsSupportedVersion(const TableHeader& header)
    {
        bool supported = false;
        switch(header.m_Version)
        {
        case 1:
        case 2:
        case 3:
        case 4:
        case 5:
            supported = true;
            break;
        default:
            break;
        }
        return supported;
    }

    // Lua 5.1 stores numeric keys as lua_Number. Split the conversion so
    // 0xffffffff can round-trip on wasm, where casting that double directly to
    // uint32_t wraps to 0.
    static uint32_t LuaNumberToUint32Key(lua_Number number)
    {
        if (number >= 2147483648.0)
        {
            return 0x80000000U + (uint32_t)(number - 2147483648.0);
        }
        return (uint32_t)number;
    }

    static bool WriteEncodedIndex(lua_State* L, lua_Number index, const TableHeader& header, char*& buffer, const char* buffer_end)
    {
        if (header.m_Version == 0)
        {
            if (buffer_end - buffer < 2)
            {
                return false;
            }

            if (index > 0xffff)
            {
                luaL_error(L, "index out of bounds, max is %d", 0xffff);
            }

            uint16_t key = (uint16_t)index;
            memcpy(buffer, &key, sizeof(uint16_t));
            buffer += sizeof(uint16_t);
        }
        else if (header.m_Version <= 2)
        {
            if (index > 0xffffffff)
            {
                luaL_error(L, "index out of bounds, max is %d", 0xffffffff);
            }

            uint32_t key = (uint32_t)index;
            return EncodeMSB(key, buffer, buffer_end);
        }
        else if (header.m_Version <= 5)
        {
            if (buffer_end - buffer < 4)
            {
                return false;
            }

            if (index < 0)
            {
                index = -index;
            }

            if (index > 0xffffffff)
            {
                luaL_error(L, "index out of bounds, max is %d", 0xffffffff);
            }

            uint32_t key = LuaNumberToUint32Key(index);
            *buffer++ = (uint8_t)(key & 0xFF);
            *buffer++ = (uint8_t)((key >> 8) & 0xFF);
            *buffer++ = (uint8_t)((key >> 16) & 0xFF);
            *buffer++ = (uint8_t)((key >> 24) & 0xFF);
        }
        else
        {
            assert(0);
        }

        return true;
    }

    enum TableWriteMode
    {
        WRITE_REQUIRED,
        WRITE_PROBE,
        WRITE_DEFER_LARGE_STRINGS,
    };

    struct TableWriteProgress
    {
        char*    m_DeferredStrings;
        uint32_t m_EntryOffset;
    };

    // Link the pending copies through the space reserved for each string.
    // These records can be unaligned and are overwritten before returning the bytes.
    struct DeferredString
    {
        const char* m_Value;
        size_t      m_Length;
        char*       m_Next;
    };

    static void CopyStringBytes(char* buffer, const char* value, size_t value_len)
    {
#if defined(__EMSCRIPTEN__)
        // The web build lowers a variable-size memcpy to a byte loop. Fixed-size
        // copies let the compiler use wide loads and stores for large strings.
        while (value_len >= 64)
        {
            memcpy(buffer, value, 64);
            buffer += 64;
            value += 64;
            value_len -= 64;
        }

#endif
        memcpy(buffer, value, value_len);
    }

    static bool SaveTSTRING(lua_State* L, int index, char*& buffer, uint32_t buffer_size, const char* buffer_end, uint32_t count, TableWriteMode mode, TableWriteProgress& progress)
    {
        size_t value_len = 0;
        const char* value = lua_tolstring(L, index, &value_len);
        const size_t available = buffer_end - buffer;
        if (available < sizeof(uint32_t) || value_len > available - sizeof(uint32_t))
        {
            if (mode == WRITE_REQUIRED)
            {
                luaL_error(L, "buffer (%d bytes) too small for table, exceeded at '%s' for element #%d", buffer_size, value, count);
            }

            return false;
        }

        uint32_t len = (uint32_t)value_len;
        memcpy(buffer, &len, sizeof(uint32_t));
        buffer += sizeof(uint32_t);
        if (mode == WRITE_DEFER_LARGE_STRINGS && value_len >= SERIALIZE_SCRATCH_SIZE)
        {
            // The input table keeps the strings alive. The writer reads raw Lua
            // values and finishes the copies before Lua can run any finalizers.
            DM_STATIC_ASSERT(sizeof(DeferredString) <= SERIALIZE_SCRATCH_SIZE, Deferred_String_Must_Fit);
            const DeferredString pending = { value, value_len, progress.m_DeferredStrings };
            memcpy(buffer, &pending, sizeof(pending));
            progress.m_DeferredStrings = buffer;
        }
        else
        {
            CopyStringBytes(buffer, value, value_len);
        }

        buffer += value_len;
        return true;
    }

    // When loading older save games, we will use the old unpack method (with truncated c strings)
    static uint32_t LoadOldTSTRING(lua_State* L, const char* buffer, const char* buffer_end, uint32_t count, PushTableLogger& logger)
    {
        uint32_t total_size = strlen(buffer) + 1;
        if (buffer_end - buffer < (intptr_t)total_size)
        {
            char log_str[PUSH_TABLE_LOGGER_STR_SIZE];
            PushTableLogPrint(logger, log_str);
            luaL_error(L, "Reading outside of buffer at element #%d (string): wanted to read: %d bytes left: %d [BufStart: %p, BufSize: %zu]\n'%s'", count, total_size, (int)(buffer_end - buffer), logger.m_BufferStart, logger.m_BufferSize, log_str);
        }

        lua_pushstring(L, buffer);
        return total_size;
    }

    // When loading/unpacking messages/save games, we use pascal strings, and the Lua binary string api
    static uint32_t LoadTSTRING(lua_State* L, const char* buffer, const char* buffer_end, uint32_t count, PushTableLogger& logger)
    {
        uint32_t len;
        memcpy(&len, buffer, sizeof(uint32_t));
        size_t value_len = (size_t)len;
        uint32_t total_size = value_len + sizeof(uint32_t);
        if (buffer_end - buffer < (intptr_t)total_size)
        {
            char log_str[PUSH_TABLE_LOGGER_STR_SIZE];
            PushTableLogPrint(logger, log_str);
            char str[512];
            dmSnPrintf(str, sizeof(str), "Reading outside of buffer at element #%d (string) [value_len=%zu]: wanted to read: %d bytes left: %d [BufStart: %p, BufSize: %zu]\n'%s'", count, value_len, total_size, (uint32_t)(buffer_end - buffer), logger.m_BufferStart, logger.m_BufferSize, log_str);
            luaL_error(L, "%s", str);
        }

        lua_pushlstring(L, buffer + sizeof(uint32_t), value_len);
        return total_size;
    }

    struct TableAncestor
    {
        const void*          m_Table;
        const TableAncestor* m_Parent;
    };

    static int CheckTableIndex(lua_State* L, int index)
    {
        luaL_checktype(L, index, LUA_TTABLE);
        // Keep the index stable while lua_next pushes keys and values.
        if (index < 0 && index > LUA_REGISTRYINDEX)
        {
            return lua_gettop(L) + index + 1;
        }

        return index;
    }

    static void CheckHashKey(lua_State* L, int key_type)
    {
        if (key_type != LUA_TUSERDATA || GetUserdataTypeHash(L, -2) != TYPE_HASHES[SCRIPT_TYPE_HASH])
        {
            luaL_error(L, "keys in table must be of type number, string or hash (found %s)", lua_typename(L, key_type));
        }
    }

    // Lua errors can skip destructors. Each recursive call owns one link on the native stack.
    static TableAncestor CheckTableForCycles(lua_State* L, int index, const TableAncestor* parent)
    {
        const TableAncestor current = { lua_topointer(L, index), parent };
        for (const TableAncestor* ancestor = parent; ancestor; ancestor = ancestor->m_Parent)
        {
            if (ancestor->m_Table == current.m_Table)
            {
                luaL_error(L, "Save table is recursive!");
            }
        }

        return current;
    }

    // Use offsets from the start of the serialized data so padding stays aligned
    // when sizing continues partway through a nested table.
    static uint32_t DoCheckTableSize(lua_State* L, int index, const TableAncestor* parent, uint32_t size, int pending_value_index)
    {
        const TableAncestor current = CheckTableForCycles(L, index, parent);

        // A short write leaves a key and value for each open table on the stack.
        // Finish the innermost pair first, then advance to each parent's next key.
        bool resume = pending_value_index && pending_value_index == lua_gettop(L);
        if (!pending_value_index)
        {
            size += sizeof(uint32_t);
            lua_pushnil(L);
        }
        else if (!resume)
        {
            size = DoCheckTableSize(L, pending_value_index, &current, size, pending_value_index + 2);
            lua_pop(L, 1);
        }

        while (resume || lua_next(L, index))
        {
            resume = false;
            int key_type = lua_type(L, -2);
            int value_type = lua_type(L, -1);

            // key + value type
            size += 2;
            if (key_type == LUA_TSTRING)
            {
                size += sizeof(uint32_t) + lua_objlen(L, -2);
            }
            else if (key_type == LUA_TNUMBER)
            {
                size += 4;
            }
            else
            {
                CheckHashKey(L, key_type);
                size += sizeof(dmhash_t);
            }

            switch (value_type)
            {
                case LUA_TBOOLEAN:
                {
                    size += 1;
                    break;
                }

                case LUA_TNUMBER:
                {
                    size = DM_ALIGN(size, sizeof(float));
                    size += sizeof(lua_Number);
                    break;
                }

                case LUA_TSTRING:
                {
                    size += sizeof(uint32_t) + lua_objlen(L, -1);
                    break;
                }

                case LUA_TUSERDATA:
                {
                    // subtype
                    size += 1;

                    size = DM_ALIGN(size, sizeof(float));

                    const ScriptUserType user_type = GetBuiltinUserType(L, -1);
                    if (user_type == SCRIPT_TYPE_VECTOR3)
                    {
                        size += sizeof(float) * 3;
                    }
                    else if (user_type == SCRIPT_TYPE_VECTOR4 || user_type == SCRIPT_TYPE_QUAT)
                    {
                        size += sizeof(float) * 4;
                    }
                    else if (user_type == SCRIPT_TYPE_MATRIX4)
                    {
                        size += sizeof(float) * 16;
                    }
                    else if (user_type == SCRIPT_TYPE_HASH)
                    {
                        size += sizeof(dmhash_t);
                    }
                    else if (user_type == SCRIPT_TYPE_URL)
                    {
                        size += sizeof(dmMessage::URL);
                    }
                    else
                    {
                        luaL_error(L, "unsupported value type in table: %s", lua_typename(L, value_type));
                    }

                    break;
                }

                case LUA_TTABLE:
                {
                    luaL_checkstack(L, LUA_MINSTACK, "too many nested tables");
                    size = DoCheckTableSize(L, lua_gettop(L), &current, size, 0);
                    break;
                }

                default:
                {
                    luaL_error(L, "unsupported value type in table: %s", lua_typename(L, value_type));
                    break;
                }
            }

            lua_pop(L, 1);
        }

        return size;
    }

    uint32_t CheckTableSize(lua_State* L, int index)
    {
        index = CheckTableIndex(L, index);
        return DoCheckTableSize(L, index, 0, sizeof(TableHeader), 0);
    }

    static uint32_t ValueExceedsBuffer(lua_State* L, bool probe, uint32_t buffer_size, int key_type, uint32_t count)
    {
        return probe ? 0 : luaL_error(L, "buffer (%d bytes) too small for table, exceeded at value (%s) for element #%d", buffer_size, lua_typename(L, key_type), count);
    }

    static uint32_t DoCheckTable(lua_State* L, TableHeader& header, const char* original_buffer, char* buffer, uint32_t buffer_size, int index, const TableAncestor* parent, TableWriteMode mode, TableWriteProgress& progress)
    {
        const int top = lua_gettop(L);
        (void)top;

        const bool probe = mode != WRITE_REQUIRED;
        char* buffer_start = buffer;
        char* buffer_end = buffer + buffer_size;
        const TableAncestor current = CheckTableForCycles(L, index, parent);

        if (buffer_size < sizeof(uint32_t))
        {
            return probe ? 0 : luaL_error(L, "table too large");
        }

        buffer += sizeof(uint32_t);
        uint32_t count = 0;
        lua_pushnil(L);
        while (lua_next(L, index))
        {
            // All levels share the offset of the first unfinished key and value.
            progress.m_EntryOffset = buffer - original_buffer;

            // Check overflow
            if (count == (uint32_t)0xffffffff)
            {
                luaL_error(L, "too many values in table, %d is max", 0xffffffff);
            }

            count++;

            int key_type = lua_type(L, -2);
            int value_type = lua_type(L, -1);

            if (key_type != LUA_TSTRING && key_type != LUA_TNUMBER)
            {
                CheckHashKey(L, key_type);
            }

            if (buffer_end - buffer < 2)
            {
                return probe ? 0 : luaL_error(L, "buffer (%d bytes) too small for table, exceeded at key for element #%d", buffer_size, count);
            }

            if (key_type == LUA_TSTRING)
            {
                (*buffer++) = (char) LUA_TSTRING;
                (*buffer++) = (char) value_type;
                if (!SaveTSTRING(L, -2, buffer, buffer_size, buffer_end, count, mode, progress))
                {
                    return 0;
                }
            }
            else if (key_type == LUA_TNUMBER)
            {
                lua_Number key = lua_tonumber(L, -2);
                (*buffer++) = (char) (key >= 0 ? LUA_TNUMBER : LUA_TNEGATIVENUMBER);
                (*buffer++) = (char) value_type;
                if (!WriteEncodedIndex(L, key, header, buffer, buffer_end))
                {
                    return probe ? 0 : luaL_error(L, "table too large");
                }
            }
            else
            {
                header.m_Version = TABLE_VERSION_HASH_KEYS_ADDED;
                (*buffer++) = (char) LUA_THASH;
                (*buffer++) = (char) value_type;

                const uint32_t hash_size = sizeof(dmhash_t);

                if (buffer_end - buffer < int32_t(hash_size))
                {
                    return probe ? 0 : luaL_error(L, "buffer (%d bytes) too small for table, exceeded at key (hash) for element #%d", buffer_size, count);
                }

                memcpy(buffer, lua_touserdata(L, -2), hash_size);
                buffer += hash_size;
            }

            switch (value_type)
            {
                case LUA_TBOOLEAN:
                {
                    if (buffer_end - buffer < 1)
                    {
                        return ValueExceedsBuffer(L, probe, buffer_size, key_type, count);
                    }

                    (*buffer++) = (char) lua_toboolean(L, -1);
                    break;
                }

                case LUA_TNUMBER:
                {
                    // NOTE: We align lua_Number to sizeof(float) even if lua_Number probably is of double type
                    intptr_t offset = buffer - original_buffer;
                    intptr_t aligned_buffer = ((intptr_t) offset + sizeof(float) - 1) & ~(sizeof(float) - 1);
                    intptr_t align_size = aligned_buffer - (intptr_t) offset;

                    if (buffer_end - buffer < align_size + (intptr_t)sizeof(lua_Number))
                    {
                        return ValueExceedsBuffer(L, probe, buffer_size, key_type, count);
                    }

                    memset(buffer, 0, align_size);
                    buffer += align_size;

                    union
                    {
                        lua_Number x;
                        char       buf[sizeof(lua_Number)];
                    };

                    x = lua_tonumber(L, -1);
                    memcpy(buffer, buf, sizeof(lua_Number));
                    buffer += sizeof(lua_Number);
                    break;
                }

                case LUA_TSTRING:
                {
                    if (!SaveTSTRING(L, -1, buffer, buffer_size, buffer_end, count, mode, progress))
                    {
                        return 0;
                    }

                    break;
                }

                case LUA_TUSERDATA:
                {
                    if (buffer_end - buffer < 1)
                    {
                        return ValueExceedsBuffer(L, probe, buffer_size, key_type, count);
                    }

                    char* sub_type = buffer++;

                    // NOTE: We align lua_Number to sizeof(float) even if lua_Number probably is of double type
                    intptr_t offset = buffer - original_buffer;
                    intptr_t aligned_buffer = ((intptr_t) offset + sizeof(float) - 1) & ~(sizeof(float) - 1);
                    intptr_t align_size = aligned_buffer - (intptr_t) offset;

                    if (buffer_end - buffer < align_size)
                    {
                        return ValueExceedsBuffer(L, probe, buffer_size, key_type, count);
                    }

                    memset(buffer, 0, align_size);
                    buffer += align_size;

                    float* f = (float*) (buffer);
                    const ScriptUserType user_type = GetBuiltinUserType(L, -1);
                    const void* userdata = lua_touserdata(L, -1);
                    if (user_type == SCRIPT_TYPE_VECTOR3)
                    {
                        const dmVMath::Vector3* v3 = (const dmVMath::Vector3*)userdata;
                        if (buffer_end - buffer < int32_t(sizeof(float) * 3))
                        {
                            return ValueExceedsBuffer(L, probe, buffer_size, key_type, count);
                        }

                        *sub_type = (char) SUB_TYPE_VECTOR3;
                        *f++ = v3->getX();
                        *f++ = v3->getY();
                        *f++ = v3->getZ();

                        buffer += sizeof(float) * 3;
                    }
                    else if (user_type == SCRIPT_TYPE_VECTOR4)
                    {
                        const dmVMath::Vector4* v4 = (const dmVMath::Vector4*)userdata;
                        if (buffer_end - buffer < int32_t(sizeof(float) * 4))
                        {
                            return ValueExceedsBuffer(L, probe, buffer_size, key_type, count);
                        }

                        *sub_type = (char) SUB_TYPE_VECTOR4;
                        *f++ = v4->getX();
                        *f++ = v4->getY();
                        *f++ = v4->getZ();
                        *f++ = v4->getW();

                        buffer += sizeof(float) * 4;
                    }
                    else if (user_type == SCRIPT_TYPE_QUAT)
                    {
                        const dmVMath::Quat* q = (const dmVMath::Quat*)userdata;
                        if (buffer_end - buffer < int32_t(sizeof(float) * 4))
                        {
                            return ValueExceedsBuffer(L, probe, buffer_size, key_type, count);
                        }

                        *sub_type = (char) SUB_TYPE_QUAT;
                        *f++ = q->getX();
                        *f++ = q->getY();
                        *f++ = q->getZ();
                        *f++ = q->getW();

                        buffer += sizeof(float) * 4;
                    }
                    else if (user_type == SCRIPT_TYPE_MATRIX4)
                    {
                        const dmVMath::Matrix4* m = (const dmVMath::Matrix4*)userdata;
                        if (buffer_end - buffer < int32_t(sizeof(float) * 16))
                        {
                            return ValueExceedsBuffer(L, probe, buffer_size, key_type, count);
                        }

                        *sub_type = (char) SUB_TYPE_MATRIX4;
                        for (uint32_t i = 0; i < 4; ++i)
                        {
                            for (uint32_t j = 0; j < 4; ++j)
                            {
                                *f++ = m->getElem(i, j);
                            }
                        }

                        buffer += sizeof(float) * 16;
                    }
                    else if (user_type == SCRIPT_TYPE_HASH)
                    {
                        const uint32_t hash_size = sizeof(dmhash_t);

                        if (buffer_end - buffer < int32_t(hash_size))
                        {
                            return ValueExceedsBuffer(L, probe, buffer_size, key_type, count);
                        }

                        *sub_type = (char) SUB_TYPE_HASH;

                        memcpy(buffer, userdata, hash_size);
                        buffer += hash_size;
                    }
                    else if (user_type == SCRIPT_TYPE_URL)
                    {
                        const uint32_t url_size = sizeof(dmMessage::URL);

                        if (buffer_end - buffer < int32_t(url_size))
                        {
                            return ValueExceedsBuffer(L, probe, buffer_size, key_type, count);
                        }

                        *sub_type = (char) SUB_TYPE_URL;

                        memcpy(buffer, userdata, url_size);
                        buffer += url_size;
                    }
                    else
                    {
                        luaL_error(L, "unsupported value type in table: %s", lua_typename(L, value_type));
                    }

                    break;
                }

                case LUA_TTABLE:
                {
                    luaL_checkstack(L, LUA_MINSTACK, "too many nested tables");
                    uint32_t n_used = DoCheckTable(L, header, original_buffer, buffer, buffer_end - buffer, lua_gettop(L), &current, mode, progress);
                    if (n_used == 0)
                    {
                        return 0;
                    }

                    buffer += n_used;
                    break;
                }

                default:
                {
                    luaL_error(L, "unsupported value type in table: %s", lua_typename(L, value_type));
                    break;
                }
            }

            lua_pop(L, 1);
        }

        memcpy(buffer_start, &count, sizeof(uint32_t));

        assert(top == lua_gettop(L));
        return buffer - buffer_start;
    }

    static uint32_t WriteTable(lua_State* L, char* buffer, uint32_t buffer_size, int index, TableWriteMode mode, TableWriteProgress& progress)
    {
        assert((intptr_t)buffer % 16 == 0);
        if (buffer_size > sizeof(TableHeader))
        {
            char* original_buffer = buffer;

            TableHeader* header = (TableHeader*)buffer;
            header->m_Magic = TABLE_MAGIC;
            header->m_Version = TABLE_VERSION_BASE;
            buffer += sizeof(TableHeader);
            buffer_size -= (buffer - original_buffer);

            uint32_t used = DoCheckTable(L, *header, original_buffer, buffer, buffer_size, index, 0, mode, progress);
            return used ? sizeof(TableHeader) + used : 0;
        }
        else
        {
            luaL_error(L, "buffer (%d bytes) too small for header (%zu bytes)", buffer_size, sizeof(TableHeader));
            return 0;
        }
    }

    uint32_t CheckTable(lua_State* L, char* buffer, uint32_t buffer_size, int index)
    {
        TableWriteProgress progress = {};
        return WriteTable(L, buffer, buffer_size, CheckTableIndex(L, index), WRITE_REQUIRED, progress);
    }

    uint32_t TryWriteTable(lua_State* L, char* buffer, uint32_t capacity, int index, bool defer_large_strings, uint32_t* required, bool (*has_fallback)(lua_State*))
    {
        const int top = lua_gettop(L);
        TableWriteProgress progress = {};
        if (capacity >= sizeof(TableHeader) + sizeof(uint32_t))
        {
            index = CheckTableIndex(L, index);
            const TableWriteMode mode = defer_large_strings ? WRITE_DEFER_LARGE_STRINGS : WRITE_PROBE;
            uint32_t used = WriteTable(L, buffer, capacity, index, mode, progress);
            if (used)
            {
                // Only copy large strings once we know the entire table fits.
                // Read the next link before replacing it with the string bytes.
                char* data = progress.m_DeferredStrings;
                while (data)
                {
                    DeferredString pending;
                    memcpy(&pending, data, sizeof(pending));
                    CopyStringBytes(data, pending.m_Value, pending.m_Length);
                    data = pending.m_Next;
                }

                return used;
            }
        }

        if (!required || (has_fallback && has_fallback(L)))
        {
            lua_settop(L, top);
            return 0;
        }

        if (progress.m_EntryOffset)
        {
            // The first pending value follows the root key at top + 1.
            *required = DoCheckTableSize(L, index, 0, progress.m_EntryOffset, top + 2);
        }
        else
        {
            // The header did not fit, so start at the beginning.
            *required = CheckTableSize(L, index);
        }

        assert(lua_gettop(L) == top);
        return 0;
    }

    const char* ReadHeader(const char* buffer, TableHeader& header)
    {
        TableHeader* buffered_header = (TableHeader*)buffer;
        if (TABLE_MAGIC == buffered_header->m_Magic) {
            buffer += sizeof(TableHeader);
            header = *buffered_header;
        }
        return buffer;
    }

    // Return positive integer keys separately so lua_rawseti can consume the value directly.
    // For all other keys, leave the original Lua number on the stack.
    static const char* ReadEncodedIndex(lua_State* L, char key_type, const TableHeader& header, const char* buffer, int& array_index)
    {
        if (header.m_Version == 0)
        {
            if (key_type != LUA_TNUMBER)
            {
                luaL_error(L, "Unknown key type %d", key_type);
            }

            uint16_t value;
            memcpy(&value, buffer, sizeof(uint16_t));
            lua_pushnumber(L, value);
            buffer += sizeof(uint16_t);
        }
        else if (header.m_Version <= 2)
        {
            if (key_type != LUA_TNUMBER)
            {
                luaL_error(L, "Unknown key type %d", key_type);
            }

            uint32_t index;
            if (DecodeMSB(index, buffer))
            {
                lua_pushnumber(L, index);
            }
            else
            {
                luaL_error(L, "Invalid number encoding");
            }
        }
        else if (header.m_Version <= 5)
        {
            if (key_type != LUA_TNUMBER && key_type != LUA_TNEGATIVENUMBER)
            {
                luaL_error(L, "Unknown key type %d", key_type);
            }

            uint32_t b1 = (uint8_t)*buffer++;
            uint32_t b2 = (uint8_t)*buffer++;
            uint32_t b3 = (uint8_t)*buffer++;
            uint32_t b4 = (uint8_t)*buffer++;
            uint32_t index = (b4 << 24) | (b3 << 16) | (b2 << 8) | b1;
            if (key_type == LUA_TNUMBER && index > 0 && index <= INT32_MAX)
            {
                array_index = (int)index;
                return buffer;
            }

            lua_Number number = index;
            if (key_type == LUA_TNEGATIVENUMBER)
            {
                number = -number;
            }

            lua_pushnumber(L, number);
        }
        else
        {
            assert(0);
        }

        return buffer;
    }

    void PushTableLogChar(PushTableLogger& logger, char c)
    {
        logger.m_Log[logger.m_Cursor++] = c;
        if (logger.m_Cursor > logger.m_Size) {
            logger.m_Size = logger.m_Cursor;
        }
        logger.m_Cursor = logger.m_Cursor % PUSH_TABLE_LOGGER_CAPACITY;
    }

    void PushTableLogString(PushTableLogger& logger, const char* s)
    {
        size_t len = strlen(s);
        for (size_t i = 0; i < len; i++)
        {
            PushTableLogChar(logger, s[i]);
        }
    }

    void PushTableLogCount(PushTableLogger& logger, uint32_t count)
    {
        PushTableLogChar(logger, '{');
        // The diagnostic trace represents the count as a signed 32-bit integer.
        if ((int32_t)count < 0)
        {
            PushTableLogChar(logger, '-');
            count = 0u - count;
        }

        char digits[10];
        uint32_t length = 0;
        do
        {
            digits[length++] = (char)('0' + count % 10);
            count /= 10;
        } while (count);

        while (length)
        {
            PushTableLogChar(logger, digits[--length]);
        }

        PushTableLogChar(logger, '|');
    }

    void PushTableLogPrint(PushTableLogger& logger, char out[PUSH_TABLE_LOGGER_STR_SIZE])
    {
        memset(out, 0x0, PUSH_TABLE_LOGGER_STR_SIZE);
        if (logger.m_Size == 0) {
            return;
        }

        int t_c = ((int)logger.m_Cursor) - 1;
        for (int32_t i = 0; i < logger.m_Size;)
        {
            if (t_c < 0)
                t_c = PUSH_TABLE_LOGGER_CAPACITY + t_c;
            t_c = t_c % PUSH_TABLE_LOGGER_CAPACITY;

            int b = logger.m_Size - 1 - i++;
            out[b] = logger.m_Log[t_c--];
        }
    }

#define CHECK_PUSHTABLE_OOB(ELEMTYPE, LOGGER, BUFFER, BUFFER_END, COUNT, DEPTH) \
    if (BUFFER > BUFFER_END) { \
        char log_str[PUSH_TABLE_LOGGER_STR_SIZE]; \
        PushTableLogPrint(LOGGER, log_str); \
        char str[512]; \
        dmSnPrintf(str, sizeof(str), "Reading outside of buffer after %s element #%d (depth: #%d) [BufStart: %p, Cursor: %p, End: %p, BufSize: %u, Bytes OOB: %d].\n'%s'", ELEMTYPE, COUNT, DEPTH, LOGGER.m_BufferStart, BUFFER, BUFFER_END, (uint32_t)LOGGER.m_BufferSize, (int)(BUFFER_END - BUFFER), log_str); \
        return luaL_error(L, "%s", str); \
    }

    static bool IsFieldKey(char key_type)
    {
        return key_type == LUA_TSTRING || key_type == LUA_THASH;
    }

    static int DoPushTable(lua_State* L, PushTableLogger& logger, const TableHeader& header, const char* original_buffer, const char* buffer, const char* buffer_end, uint32_t depth)
    {
        int top = lua_gettop(L);
        (void)top;

        const char* buffer_start = buffer;
        const uint32_t count_size = header.m_Version <= 3 ? sizeof(uint16_t) : sizeof(uint32_t);
        CHECK_PUSHTABLE_OOB("table header", logger, buffer + count_size, buffer_end, 0, depth);

        uint32_t count = 0;
        memcpy(&count, buffer, count_size);
        buffer += count_size;

        PushTableLogCount(logger, count);

        // Only reserve storage if the input can hold both type tags for every entry.
        uint32_t hash_hint = 0;
        if (count > 0 && count <= (uint32_t)(buffer_end - buffer) / 2 && IsFieldKey(*buffer))
        {
            // Keep the half-count hint for small records. On larger tables, reserving
            // a quarter lets Lua move dense numeric keys into array storage sooner.
            const uint32_t max_hash_hint = dmMath::Clamp(count / 4, 32U, 1024U);
            hash_hint = count <= 2 ? count : dmMath::Min(count / 2, max_hash_hint);
        }

        lua_createtable(L, 0, hash_hint);

        for (uint32_t i = 0; i < count; ++i)
        {
            CHECK_PUSHTABLE_OOB("key-value tags", logger, buffer + 2, buffer_end, count, depth);

            int array_index = 0;
            char key_type = (*buffer++);
            char value_type = (*buffer++);

            if (key_type == LUA_TSTRING)
            {
                PushTableLogString(logger, "KS");

                if (header.m_Version <= 1)
                {
                    buffer += LoadOldTSTRING(L, buffer, buffer_end, count, logger);
                }
                else
                {
                    buffer += LoadTSTRING(L, buffer, buffer_end, count, logger);
                }

                CHECK_PUSHTABLE_OOB("key string", logger, buffer, buffer_end, count, depth);
            }
            else if (key_type == LUA_TNUMBER || key_type == LUA_TNEGATIVENUMBER)
            {
                PushTableLogString(logger, "KN");

                buffer = ReadEncodedIndex(L, key_type, header, buffer, array_index);
                CHECK_PUSHTABLE_OOB("key number", logger, buffer, buffer_end, count, depth);
            }
            else if (key_type == LUA_THASH)
            {
                PushTableLogString(logger, "KH");

                dmhash_t hash;
                uint32_t hash_size = sizeof(dmhash_t);
                memcpy(&hash, buffer, hash_size);
                dmScript::PushHash(L, hash);
                buffer += hash_size;
                CHECK_PUSHTABLE_OOB("key hash", logger, buffer, buffer_end, count, depth);
            }
            else
            {
                return luaL_error(L, "Table contains invalid key type (%d) at element #%d.", (uint8_t)key_type, i);
            }

            switch (value_type)
            {
                case LUA_TBOOLEAN:
                {
                    PushTableLogString(logger, "VB");

                    lua_pushboolean(L, *buffer++);
                    CHECK_PUSHTABLE_OOB("value bool", logger, buffer, buffer_end, count, depth);
                    break;
                }

                case LUA_TNUMBER:
                {
                    PushTableLogString(logger, "VN");

                    // NOTE: We align lua_Number to sizeof(float) even if lua_Number probably is of double type
                    intptr_t offset = buffer - original_buffer;
                    intptr_t aligned_buffer = ((intptr_t) offset + sizeof(float) - 1) & ~(sizeof(float) - 1);
                    intptr_t align_size = aligned_buffer - (intptr_t) offset;
                    buffer += align_size;

                    union
                    {
                        lua_Number x;
                        char       x_buf[sizeof(lua_Number)];
                    };
                    memcpy(x_buf, buffer, sizeof(lua_Number));
                    lua_pushnumber(L, x);
                    buffer += sizeof(lua_Number);

                    CHECK_PUSHTABLE_OOB("value number", logger, buffer, buffer_end, count, depth);
                    break;
                }

                case LUA_TSTRING:
                {
                    PushTableLogString(logger, "VS");

                    if (header.m_Version <= 1)
                    {
                        buffer += LoadOldTSTRING(L, buffer, buffer_end, count, logger);
                    }
                    else
                    {
                        buffer += LoadTSTRING(L, buffer, buffer_end, count, logger);
                    }

                    CHECK_PUSHTABLE_OOB("value string", logger, buffer, buffer_end, count, depth);
                    break;
                }

                case LUA_TUSERDATA:
                {
                    PushTableLogString(logger, "VU");

                    char sub_type = *buffer++;

                    // NOTE: We align lua_Number to sizeof(float) even if lua_Number probably is of double type
                    intptr_t offset = buffer - original_buffer;
                    intptr_t aligned_buffer = ((intptr_t) offset + sizeof(float) - 1) & ~(sizeof(float) - 1);
                    intptr_t align_size = aligned_buffer - (intptr_t) offset;
                    buffer += align_size;
                    // Sanity-check. At least 4 bytes alignment (de facto)
                    assert((((intptr_t) buffer) & 3) == 0);

                    CHECK_PUSHTABLE_OOB("descriptor for udata", logger, buffer, buffer_end, count, depth);

                    if (sub_type == (char) SUB_TYPE_VECTOR3)
                    {
                        PushTableLogString(logger, "V3");

                        float* f = (float*) buffer;
                        dmScript::PushVector3(L, dmVMath::Vector3(f[0], f[1], f[2]));
                        buffer += sizeof(float) * 3;
                        CHECK_PUSHTABLE_OOB("udata vec3", logger, buffer, buffer_end, count, depth);
                    }
                    else if (sub_type == (char) SUB_TYPE_VECTOR4)
                    {
                        PushTableLogString(logger, "V4");

                        float* f = (float*) buffer;
                        dmScript::PushVector4(L, dmVMath::Vector4(f[0], f[1], f[2], f[3]));
                        buffer += sizeof(float) * 4;
                        CHECK_PUSHTABLE_OOB("udata vec4", logger, buffer, buffer_end, count, depth);
                    }
                    else if (sub_type == (char) SUB_TYPE_QUAT)
                    {
                        PushTableLogString(logger, "Q4");

                        float* f = (float*) buffer;
                        dmScript::PushQuat(L, dmVMath::Quat(f[0], f[1], f[2], f[3]));
                        buffer += sizeof(float) * 4;
                        CHECK_PUSHTABLE_OOB("udata quat", logger, buffer, buffer_end, count, depth);
                    }
                    else if (sub_type == (char) SUB_TYPE_MATRIX4)
                    {
                        PushTableLogString(logger, "M4");

                        float* f = (float*) buffer;
                        dmVMath::Matrix4 m;
                        for (uint32_t i = 0; i < 4; ++i)
                        {
                            for (uint32_t j = 0; j < 4; ++j)
                            {
                                m.setElem(i, j, f[i * 4 + j]);
                            }
                        }

                        dmScript::PushMatrix4(L, m);
                        buffer += sizeof(float) * 16;
                        CHECK_PUSHTABLE_OOB("udata mat4", logger, buffer, buffer_end, count, depth);
                    }
                    else if (sub_type == (char) SUB_TYPE_HASH)
                    {
                        PushTableLogString(logger, "H");

                        dmhash_t hash;
                        uint32_t hash_size = sizeof(dmhash_t);
                        memcpy(&hash, buffer, hash_size);
                        dmScript::PushHash(L, hash);
                        buffer += hash_size;
                        CHECK_PUSHTABLE_OOB("udata hash", logger, buffer, buffer_end, count, depth);
                    }
                    else if (sub_type == (char) SUB_TYPE_URL)
                    {
                        PushTableLogString(logger, "URL");

                        dmMessage::URL url;
                        uint32_t url_size = sizeof(dmMessage::URL);
                        memcpy(&url, buffer, url_size);
                        dmScript::PushURL(L, url);
                        buffer += url_size;
                        CHECK_PUSHTABLE_OOB("udata url", logger, buffer, buffer_end, count, depth);
                    }
                    else
                    {
                        return luaL_error(L, "Table contains invalid UserData subtype (%d) at element #%d: %s", sub_type, i, buffer);
                    }

                    break;
                }
                case LUA_TTABLE:
                {
                    luaL_checkstack(L, LUA_MINSTACK, "too many nested tables");
                    int n_consumed = DoPushTable(L, logger, header, original_buffer, buffer, buffer_end, depth + 1);
                    buffer += n_consumed;
                    CHECK_PUSHTABLE_OOB("table", logger, buffer, buffer_end, count, depth);
                    break;
                }

                default:
                {
                    return luaL_error(L, "Table contains invalid value type (%s) at element #%d: %s", lua_typename(L, value_type), i, buffer);
                    break;
                }
            }

            if (array_index)
            {
                lua_rawseti(L, -2, array_index);
            }
            else
            {
                lua_rawset(L, -3);
            }

            CHECK_PUSHTABLE_OOB("loop end", logger, buffer, buffer_end, count, depth);
        }

        assert(top + 1 == lua_gettop(L));

        PushTableLogString(logger, "}");
        return buffer - buffer_start;
    }

#undef CHECK_PUSHTABLE_OOB

    void PushTable(lua_State*L, const char* buffer, uint32_t buffer_size)
    {
        TableHeader header;
        const char* original_buffer = buffer;

        // Check so that buffer has enough size to read header
        if (buffer_size < sizeof(TableHeader)) {
            char str[256];
            dmSnPrintf(str, sizeof(str), "Not enough data to read table header (buffer size: %u, header size: %u)", buffer_size, (uint32_t)sizeof(TableHeader));
            luaL_error(L, "%s", str);
        }

        buffer = ReadHeader(buffer, header);
        if (IsSupportedVersion(header))
        {
            buffer_size -= sizeof(TableHeader);
            PushTableLogger logger;
            logger.m_BufferStart = buffer;
            logger.m_BufferSize = buffer_size;
            DoPushTable(L, logger, header, original_buffer, buffer, buffer + buffer_size, 0);
        }
        else
        {
            char str[256];
            dmSnPrintf(str, sizeof(str), "Unsupported serialized table data: version = 0x%x (current = 0x%x)", header.m_Version, TABLE_VERSION_CURRENT);
            luaL_error(L, "%s", str);
        }
    }

}
