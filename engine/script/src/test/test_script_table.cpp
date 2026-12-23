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

#include <stdlib.h>

#include <testmain/testmain.h>
#include <dlib/align.h>
#include <dlib/dstrings.h>
#include <dlib/log.h>
#include <dlib/math.h>
#include <dlib/memory.h>

#include "../script.h"
#include "../script_private.h"
#include "test_script.h"
#include "test_script_private.h"
#include "test/test_ddf.h"

#include "data/table_cos_v0.dat.embed.h"
#include "data/table_sin_v0.dat.embed.h"
#include "data/table_cos_v1.dat.embed.h"
#include "data/table_sin_v1.dat.embed.h"
#include "data/table_v818192.dat.embed.h"
#include "data/table_tstring_v1.dat.embed.h"
#include "data/table_tstring_v2.dat.embed.h"
#include "data/table_tstring_v3.dat.embed.h"

class LuaTableTest* g_LuaTableTest = 0;

char DM_ALIGNED(16) g_Buf[256];

class LuaTableTest : public dmScriptTest::ScriptTest
{
};

TEST_F(LuaTableTest, EmptyTable)
{
    lua_newtable(L);
    char DM_ALIGNED(16) buf[8 + 4];
    uint32_t buffer_used = dmScript::CheckTable(L, buf, sizeof(buf), -1);
    // 4 bytes for count
    ASSERT_EQ(12U, buffer_used);
    lua_pop(L, 1);
}

/**
 * A helper function used when validating serialized data in original or v1 format.
 */
typedef double (*TableGenFunc)(double);
static int ReadSerializedTable(lua_State* L, uint8_t* source, uint32_t source_length, TableGenFunc fn, int key_stride)
{
    int error = 0;
    const double epsilon = 1.0e-7f;
    char* aligned_buf = (char*)source;

    dmScript::PushTable(L, aligned_buf, source_length);

    for (uint32_t i=0; i<0xfff; ++i)
    {
        lua_pushnumber(L, i * key_stride);
        lua_gettable(L, -2);
        EXPECT_EQ(LUA_TNUMBER, lua_type(L, -1));
        if  (LUA_TNUMBER != lua_type(L, -1))
        {
            printf("Invalid key on row %d\n", i);
        }
        double value_read = lua_tonumber(L, -1);
        double value_expected = fn(2.0 * M_PI * (double)i / (double)0xffff);
        double diff = fabs(value_read - value_expected);
        EXPECT_GT(epsilon, diff);
        lua_pop(L, 1);

        if (epsilon < diff)
        {
            error = 1;
            break;
        }
    }

    lua_pop(L, 1);

    return error;
}

static int ReadUnsupportedVersion(lua_State* L)
{
    dmScript::PushTable(L, (const char*)TABLE_V818192_DAT, TABLE_V818192_DAT_SIZE);
    return 1;
}


// The v0.0 tables were generated with dense keys.
static int ReadCosTableDataOriginal(lua_State* L)
{
    return ReadSerializedTable(L, TABLE_COS_V0_DAT, TABLE_COS_V0_DAT_SIZE, cos, 1);
}

static int ReadSinTableDataOriginal(lua_State* L)
{
    return ReadSerializedTable(L, TABLE_SIN_V0_DAT, TABLE_SIN_V0_DAT_SIZE, sin, 1);
}

TEST_F(LuaTableTest, AttemptReadUnsupportedVersion)
{
    int result = lua_cpcall(L, ReadUnsupportedVersion, 0x0);
    ASSERT_NE(0, result);
    char str[256];
    dmSnPrintf(str, sizeof(str), "Unsupported serialized table data: version = 0x%x (current = 0x%x)", 818192, 5);
    ASSERT_STREQ(str, lua_tostring(L, -1));
    // pop error message
    lua_pop(L, 1);
}

TEST_F(LuaTableTest, DeprecatedVersion0)
{
    int result = lua_cpcall(L, ReadCosTableDataOriginal, 0x0);
    ASSERT_EQ(LUA_ERRRUN, result);

    result = lua_cpcall(L, ReadSinTableDataOriginal, 0x0);
    ASSERT_EQ(LUA_ERRRUN, result);
}


// The v1 tables were generated with sparse keys: every other integer over the defined range.
int ReadCosTableDataVersion01(lua_State* L)
{
    return ReadSerializedTable(L, TABLE_COS_V1_DAT, TABLE_COS_V1_DAT_SIZE, cos, 2);
}


int ReadSinTableDataVersion01(lua_State* L)
{
    return ReadSerializedTable(L, TABLE_SIN_V1_DAT, TABLE_SIN_V1_DAT_SIZE, sin, 2);
}

TEST_F(LuaTableTest, VerifyCosTable01)
{
    int result = lua_cpcall(L, ReadCosTableDataVersion01, 0x0);
    ASSERT_EQ(0, result);
}

TEST_F(LuaTableTest, VerifySinTable01)
{
    int result = lua_cpcall(L, ReadSinTableDataVersion01, 0x0);
    ASSERT_EQ(0, result);
}

TEST_F(LuaTableTest, TestSerializeLargeNumbers)
{
    lua_Number numbers[] = {0, -1, -4294967295, 4294967295, 0x1234, 0x8765, 0xffff, 0x12345678, 0x7fffffff, 0x87654321, 268435456, 0xffffffff, 0xfffffffe};
    const uint32_t count = sizeof(numbers) / sizeof(lua_Number);

    lua_newtable(L);
    for (uint32_t i=0;i!=count;i++)
    {
        // same key & value
        lua_pushnumber(L, numbers[i]);
        lua_pushnumber(L, numbers[i]);
        lua_settable(L, -3);
    }

    uint32_t buffer_used = dmScript::CheckTable(L, g_Buf, sizeof(g_Buf), -1);
    (void) buffer_used;
    lua_pop(L, 1);

    dmScript::PushTable(L, g_Buf, sizeof(g_Buf));

    lua_Number found[count] = { 0 };

    lua_pushnil(L);
    while (lua_next(L, -2) != 0)
    {
        lua_Number value = lua_tonumber(L, -1);
        lua_Number key = lua_tonumber(L, -2);
        ASSERT_EQ(key, value);

        for (uint32_t i=0;i!=count;i++)
        {
            if (key == numbers[i])
                found[i]++;
        }

        lua_pop(L, 1);
    }

    for (uint32_t i=0;i!=count;i++)
        ASSERT_EQ(found[i], 1);

    lua_pop(L, 1);
}

const uint32_t IOOB_BUFFER_SIZE = 8 + 2 + 2 + (sizeof(char) + sizeof(char) + 5 * sizeof(char) + sizeof(lua_Number));

static int ProduceIndexOutOfBounds(lua_State *L)
{
    char DM_ALIGNED(16) buf[IOOB_BUFFER_SIZE];
    lua_newtable(L);
    // invalid key
    lua_pushnumber(L, 0xffffffffLL+1);
    // value
    lua_pushnumber(L, 0);
    // store pair
    lua_settable(L, -3);
    uint32_t buffer_used = dmScript::CheckTable(L, buf, IOOB_BUFFER_SIZE, -1);
    // expect it to fail, avoid warning
    (void)buffer_used;
    return 1;
}

TEST_F(LuaTableTest, IndexOutOfBounds)
{
    int result = lua_cpcall(L, ProduceIndexOutOfBounds, 0x0);
    // 2 bytes for count
    ASSERT_NE(0, result);
    char expected_error[64];
    dmSnPrintf(expected_error, 64, "index out of bounds, max is %d", 0xffffffff);
    ASSERT_STREQ(expected_error, lua_tostring(L, -1));
    // pop error message
    lua_pop(L, 1);
}

static int LuaCheckTable(lua_State* L) {
  int index = 1;
  char* buf = (char*) lua_topointer(L, 2);
  int buffer_size = (int) lua_tonumber(L, 3);
  dmScript::CheckTable(L, buf, buffer_size, index);
  return 0;
}

static int LuaCheckTableSize(lua_State* L)
{
    dmScript::CheckTableSize(L, 1);
    return 0;
}

#define abs_index(L, i) ((i) > 0 || (i) <= LUA_REGISTRYINDEX ? (i) : \
             lua_gettop(L) + (i) + 1)

static int PCallCheckTable(lua_State* L, char* buffer, uint32_t buffer_size, int index, bool do_log)
{
  index = abs_index(L, index);

  int oldtop = lua_gettop(L);
  lua_pushcfunction(L, LuaCheckTable);
  lua_pushvalue(L, index); // add table again...
  lua_pushlightuserdata(L, buffer);
  lua_pushnumber(L, buffer_size);
  int result = lua_pcall(L, 3, 0, 0);
  if (result != 0) {
    if (do_log)
        printf("error %s\n", lua_tostring(L, oldtop + 1));
    lua_pop(L, 1);
  }
  assert(lua_gettop(L) == oldtop);
  return result;
}

TEST_F(LuaTableTest, Table01)
{
    // Create table
    lua_newtable(L);
    lua_pushinteger(L, 123);
    lua_setfield(L, -2, "a");

    lua_pushinteger(L, 456);
    lua_setfield(L, -2, "b");

    uint32_t buffer_used = dmScript::CheckTable(L, g_Buf, sizeof(g_Buf), -1);
    (void) buffer_used;
    lua_pop(L, 1);

    dmScript::PushTable(L, g_Buf, sizeof(g_Buf));

    lua_getfield(L, -1, "a");
    ASSERT_EQ(LUA_TNUMBER, lua_type(L, -1));
    ASSERT_EQ(123, lua_tonumber(L, -1));
    lua_pop(L, 1);

    lua_getfield(L, -1, "b");
    ASSERT_EQ(LUA_TNUMBER, lua_type(L, -1));
    ASSERT_EQ(456, lua_tonumber(L, -1));
    lua_pop(L, 1);

    lua_pop(L, 1);

    // Create table again
    lua_newtable(L);
    lua_pushinteger(L, 123);
    lua_setfield(L, -2, "a");
    lua_pushinteger(L, 456);
    lua_setfield(L, -2, "b");

    int result = PCallCheckTable(L, g_Buf, buffer_used-1, -1, true);

    ASSERT_NE(result, 0);

    lua_pop(L, 1);
}

TEST_F(LuaTableTest, Table02)
{
    // Create table
    lua_newtable(L);
    lua_pushboolean(L, 1);
    lua_setfield(L, -2, "foo");

    lua_pushstring(L, "kalle");
    lua_setfield(L, -2, "foo2");

    uint32_t buffer_used = dmScript::CheckTable(L, g_Buf, sizeof(g_Buf), -1);
    (void) buffer_used;
    lua_pop(L, 1);

    dmScript::PushTable(L, g_Buf, sizeof(g_Buf));

    lua_getfield(L, -1, "foo");
    ASSERT_EQ(LUA_TBOOLEAN, lua_type(L, -1));
    ASSERT_EQ(1, lua_toboolean(L, -1));
    lua_pop(L, 1);

    lua_getfield(L, -1, "foo2");
    ASSERT_EQ(LUA_TSTRING, lua_type(L, -1));
    ASSERT_STREQ("kalle", lua_tostring(L, -1));
    lua_pop(L, 1);

    lua_pop(L, 1);

    // Create table again
    lua_newtable(L);
    lua_pushboolean(L, 1);
    lua_setfield(L, -2, "foo");

    lua_pushstring(L, "kalle");
    lua_setfield(L, -2, "foo2");

    int result = PCallCheckTable(L, g_Buf, buffer_used-1, -1, true);

    ASSERT_NE(result, 0);

    lua_pop(L, 1);
}

TEST_F(LuaTableTest, case1308)
{
    // Create table
    lua_newtable(L);
    lua_pushstring(L, "ab");
    lua_setfield(L, -2, "a");

    lua_newtable(L);
    lua_pushinteger(L, 123);
    lua_setfield(L, -2, "x");

    lua_setfield(L, -2, "t");

    uint32_t buffer_used = dmScript::CheckTable(L, g_Buf, sizeof(g_Buf), -1);
    (void) buffer_used;
    lua_pop(L, 1);

    dmScript::PushTable(L, g_Buf, sizeof(g_Buf));

    lua_getfield(L, -1, "a");
    ASSERT_EQ(LUA_TSTRING, lua_type(L, -1));
    ASSERT_STREQ("ab", lua_tostring(L, -1));
    lua_pop(L, 1);

    lua_getfield(L, -1, "t");
    ASSERT_EQ(LUA_TTABLE, lua_type(L, -1));
    lua_getfield(L, -1, "x");
    ASSERT_EQ(LUA_TNUMBER, lua_type(L, -1));
    ASSERT_EQ(123, lua_tonumber(L, -1));
    lua_pop(L, 1);
    lua_pop(L, 1);

    lua_pop(L, 1);
}

TEST_F(LuaTableTest, NestedTableSizeCheck)
{
    /**
     * This table structure was guaranteed to crash on frist version of #6676
     * Fix in https://github.com/defold/defold/pull/6991
     *
     * {
     *   foo = 1234,
     *   b = {
     *       a = 1234,
     *   }
     * }
     *
     */
    // create outer table
    lua_newtable(L);

    // foo = 1234
    lua_pushnumber(L, 1234);
    lua_setfield(L, -2, "foo");

    // create inner table "b"
    lua_newtable(L);

    // a = 1234
    lua_pushnumber(L, 1234);
    lua_setfield(L, -2, "a");

    // b = {}
    lua_setfield(L, -2, "b");

    uint32_t calculated_table_size = dmScript::CheckTableSize(L, -1);
    uint32_t actual_table_size = dmScript::CheckTable(L, g_Buf, sizeof(g_Buf), -1);

    lua_pop(L, 1);

    ASSERT_EQ(calculated_table_size, actual_table_size);
}

// Verifies that sizing and writing agree for mixed userdata and preserve every value on load.
TEST_F(LuaTableTest, MixedUserdataSizeCheck)
{
    const int top = lua_gettop(L);
    const char* source =
        "return { vmath.vector3(1, 2, 3), vmath.vector4(4, 5, 6, 7), vmath.quat(1, 0, 0, 0), "
        "vmath.matrix4_translation(vmath.vector3(1, 2, 3)), hash('id'), "
        "msg.url(hash('collection'), hash('/path'), hash('component')) }";
    ASSERT_EQ(0, luaL_dostring(L, source));
    const int original = lua_gettop(L);
    const uint32_t estimated = dmScript::CheckTableSize(L, original);
    const uint32_t written = dmScript::CheckTable(L, g_Buf, sizeof(g_Buf), original);
    ASSERT_EQ(estimated, written);

    dmScript::PushTable(L, g_Buf, written);
    const int decoded = lua_gettop(L);
    for (int i = 1; i <= 6; ++i)
    {
        lua_rawgeti(L, original, i);
        lua_rawgeti(L, decoded, i);
        EXPECT_TRUE(lua_equal(L, -2, -1));
        lua_pop(L, 2);
    }

    lua_pop(L, 2);
    ASSERT_EQ(top, lua_gettop(L));
}

TEST_F(LuaTableTest, KeyTypesTableSizeCheck)
{
    // create table
    lua_newtable(L);

    // string key
    lua_pushnumber(L, 1234);
    lua_setfield(L, -2, "foo");

    // hash key
    dmScript::PushHash(L, dmHashString64("key1"));
    lua_pushnumber(L, 1234);
    lua_settable(L, -3);

    // number key
    lua_pushnumber(L, 128);
    lua_pushnumber(L, 1234);
    lua_settable(L, -3);

    // negative, bigger number key
    lua_pushnumber(L, -123456789);
    lua_pushnumber(L, 1234);
    lua_settable(L, -3);

    uint32_t calculated_table_size = dmScript::CheckTableSize(L, -1);
    uint32_t actual_table_size = dmScript::CheckTable(L, g_Buf, sizeof(g_Buf), -1);

    lua_pop(L, 1);

    ASSERT_EQ(calculated_table_size, actual_table_size);
}

// Both serialization passes must preserve the value above a relative table index during recursion.
TEST_F(LuaTableTest, NestedHashKeyAtRelativeIndex)
{
    const int top = lua_gettop(L);
    ASSERT_EQ(0, luaL_dostring(L,
                               "local id = hash('outer')\n"
                               "return {[id] = {value = 42}}, function(t) assert(t[id].value == 42) end"));
    const uint32_t estimated = dmScript::CheckTableSize(L, -2);
    const uint32_t written = dmScript::CheckTable(L, g_Buf, sizeof(g_Buf), -2);
    ASSERT_EQ(estimated, written);
    ASSERT_EQ(top + 2, lua_gettop(L));
    dmScript::PushTable(L, g_Buf, written);
    ASSERT_EQ(0, lua_pcall(L, 1, 0, 0));
    lua_pop(L, 1);
    ASSERT_EQ(top, lua_gettop(L));
}

// sys.serialize must report an invalid root argument.
TEST_F(LuaTableTest, SerializeRequiresTable)
{
    ASSERT_TRUE(RunString(L,
                          "local ok, err = pcall(sys.serialize, 123)\n"
                          "assert(not ok and err:find('table expected, got number', 1, true))"));
}

// A bounded write must fit every supported type at its encoded size and stop safely at smaller capacities.
TEST_F(LuaTableTest, TryWriteTableUsesExactCapacity)
{
    const int top = lua_gettop(L);
    ASSERT_EQ(0, luaL_dostring(L,
                               "return {false, 0.5, 'abc', vmath.vector3(), vmath.vector4(), vmath.quat(), "
                               "vmath.matrix4(), hash('id'), msg.url(hash('collection'), hash('/path'), hash('component')), "
                               "label = 'value', [hash('key')] = {}}"));
    char DM_ALIGNED(16) expected[512];
    char DM_ALIGNED(16) buffer[sizeof(expected)];
    const uint32_t size = dmScript::CheckTable(L, expected, sizeof(expected), -1);
    for (uint32_t capacity = 0; capacity < size; ++capacity)
    {
        memset(buffer, 0x5a, sizeof(buffer));
        ASSERT_EQ(0U, dmScript::TryWriteTable(L, buffer, capacity, -1, false, 0, 0));
        ASSERT_EQ(0x5a, buffer[capacity]);
        ASSERT_EQ(top + 1, lua_gettop(L));

        uint32_t required = 0;
        ASSERT_EQ(0U, dmScript::TryWriteTable(L, buffer, capacity, -1, false, &required, 0));
        ASSERT_EQ(size, required);
        ASSERT_EQ(0x5a, buffer[capacity]);
        ASSERT_EQ(top + 1, lua_gettop(L));
    }

    ASSERT_EQ(size, dmScript::TryWriteTable(L, buffer, size, -1, false, 0, 0));
    ASSERT_EQ(0, memcmp(expected, buffer, size));
    lua_pop(L, 1);
    ASSERT_EQ(top, lua_gettop(L));
}

// Measure from a partly written nested value without losing later siblings or a relative index.
TEST_F(LuaTableTest, SerializeMeasuresUnfinishedEntries)
{
    const int top = lua_gettop(L);
    ASSERT_EQ(0, luaL_dostring(L,
                               "local t = {}\n"
                               "for i = 1, 255 do t[i] = i end\n"
                               "t[256], t[257] = {false, {1, 'tail', 2}}, vmath.vector3(1, 2, 3)\n"
                               "return t, 'keep'"));
    const uint32_t size = dmScript::CheckTableSize(L, -2);
    char DM_ALIGNED(16) buffer[dmScript::SERIALIZE_SCRATCH_SIZE + 128];
    ASSERT_LT(size, sizeof(buffer));
    for (uint32_t capacity = dmScript::SERIALIZE_SCRATCH_SIZE - 16; capacity < size; ++capacity)
    {
        uint32_t required = 0;
        ASSERT_EQ(0U, dmScript::TryWriteTable(L, buffer, capacity, -2, false, &required, 0));
        ASSERT_EQ(size, required);
        ASSERT_EQ(top + 2, lua_gettop(L));
        ASSERT_STREQ("keep", lua_tostring(L, -1));
    }

    lua_pop(L, 2);
}

// Verify that nested tables use the full sys.serialize scratch buffer and unwind when one byte over.
TEST_F(LuaTableTest, SerializeAcrossBufferBoundary)
{
    const int top = lua_gettop(L);
    ASSERT_EQ(0, luaL_dostring(L,
                               "local overhead = #sys.serialize({{''}})\n"
                               "return function(size)\n"
                               "  local value = string.rep('x', size - overhead)\n"
                               "  local t = {{value}}\n"
                               "  local bytes = sys.serialize(t)\n"
                               "  assert(#bytes == size and sys.deserialize(bytes)[1][1] == value)\n"
                               "  return t, bytes\n"
                               "end"));
    const int make_table = lua_gettop(L);
    char DM_ALIGNED(16) scratch[dmScript::SERIALIZE_SCRATCH_SIZE];
    const uint32_t capacity = sizeof(scratch);
    for (uint32_t size = capacity - 1; size <= capacity + 1; ++size)
    {
        lua_pushvalue(L, make_table);
        lua_pushinteger(L, size);
        ASSERT_EQ(0, lua_pcall(L, 1, 2, 0));

        // Keep the serialized string above the table while the bounded writer walks the child.
        const char* bytes = lua_tostring(L, -1);
        const uint32_t used = dmScript::TryWriteTable(L, scratch, capacity, -2, false, 0, 0);
        ASSERT_EQ(size <= capacity ? size : 0U, used);
        ASSERT_EQ(make_table + 2, lua_gettop(L));
        ASSERT_TRUE(bytes == lua_tostring(L, -1));
        if (used)
        {
            ASSERT_EQ(0, memcmp(bytes, scratch, used));
        }

        lua_pop(L, 2);
    }

    lua_pop(L, 1);
    ASSERT_EQ(top, lua_gettop(L));
}

// Large nested tables must round-trip around the former 512 KiB limit and still validate later siblings.
TEST_F(LuaTableTest, SerializeLargeNestedTables)
{
    ASSERT_TRUE(RunString(L,
                          "local size = 512 * 1024\n"
                          "local overhead = #sys.serialize({{''}})\n"
                          "for delta = -1, 1 do\n"
                          "  local value = string.rep('x', size - overhead + delta)\n"
                          "  local bytes = sys.serialize({{value}})\n"
                          "  assert(#bytes == size + delta and sys.deserialize(bytes)[1][1] == value)\n"
                          "end\n"
                          "local nested = {{}, hash('tail')}\n"
                          "for i = 1, 512 do nested[1][i] = i end\n"
                          "local copy = sys.deserialize(sys.serialize(nested))\n"
                          "assert(copy[2] == nested[2] and #copy[1] == 512)\n"
                          "for i = 1, 512 do assert(copy[1][i] == i) end\n"
                          "local invalid = {{string.rep('x', size)}, function() end}\n"
                          "local ok, err = pcall(sys.serialize, invalid)\n"
                          "assert(not ok and err:find('unsupported value type', 1, true))\n"
                          "assert(sys.deserialize(sys.serialize({42}))[1] == 42)"));
}

static void CheckSerializeBufferReuse(lua_State* L, const char* script, uint32_t appends, uint32_t max_allocations)
{
    const int top = lua_gettop(L);
    ASSERT_EQ(0, luaL_dostring(L, script));
    const int append = lua_gettop(L);
    ASSERT_TRUE(lua_getupvalue(L, append - 1, 1) != 0);
    const int cache = lua_gettop(L);
    uint32_t allocations = 0;
    lua_pushnil(L);
    for (uint32_t i = 0; i < appends; ++i)
    {
        lua_pushvalue(L, append);
        ASSERT_EQ(0, lua_pcall(L, 0, 0, 0));
        lua_rawgeti(L, cache, 1);
        ASSERT_TRUE(lua_isuserdata(L, -1));
        if (!lua_rawequal(L, -1, -2))
        {
            ++allocations;
        }

        // Pin the weakly cached buffer until the next call so collection cannot affect the count.
        lua_remove(L, -2);
    }

    EXPECT_LE(allocations, max_allocations);
    lua_settop(L, top);
}

// A Lua error while sizing or writing must leave the native buffer available to the next call.
TEST_F(LuaTableTest, SerializeReusesBufferAfterError)
{
    lua_gc(L, LUA_GCSTOP, 0);
    CheckSerializeBufferReuse(L,
                              "local value = string.rep('x', 513 * 1024)\n"
                              "local valid, invalid = {value}, {value, function() end}\n"
                              "return sys.serialize, function()\n"
                              "  local ok, err = pcall(sys.serialize, invalid)\n"
                              "  assert(not ok and err:find('unsupported value type', 1, true))\n"
                              "  assert(sys.deserialize(sys.serialize(valid))[1] == value)\n"
                              "end", 3U, 1U);
    lua_gc(L, LUA_GCRESTART, 0);
}

// Small appends to a large table must not allocate a new serialization buffer on every call.
TEST_F(LuaTableTest, SerializeGrowingTableReusesBuffer)
{
    CheckSerializeBufferReuse(L,
                              "local t = {string.rep('x', 8192)}\n"
                              "return sys.serialize, function()\n"
                              "  t[#t + 1] = #t\n"
                              "  return sys.serialize(t)\n"
                              "end", 32U, 2U);
}

// A 64 KiB string plus its key and type tags used to exceed the growth limit on every append.
TEST_F(LuaTableTest, SerializeLargeAppendsReuseBuffer)
{
    CheckSerializeBufferReuse(L,
                              "local t = {string.rep('x', 256 * 1024)}\n"
                              "local chunk = string.rep('y', 64 * 1024)\n"
                              "return sys.serialize, function()\n"
                              "  t[#t + 1] = chunk\n"
                              "  return sys.serialize(t)\n"
                              "end", 32U, 8U);
}

// Appends larger than the normal growth step must leave room for the next chunk and its metadata.
TEST_F(LuaTableTest, SerializeAppendsBeyondGrowthLimitReuseBuffer)
{
    CheckSerializeBufferReuse(L,
                              "local t = {string.rep('x', 256 * 1024)}\n"
                              "local chunk = string.rep('y', 512 * 1024)\n"
                              "return sys.serialize, function()\n"
                              "  t[#t + 1] = chunk\n"
                              "  return sys.serialize(t)\n"
                              "end", 10U, 6U);
}

// Serializing a smaller table between large appends must preserve the buffer's growth history.
TEST_F(LuaTableTest, SerializeInterleavedAppendsReuseBuffer)
{
    CheckSerializeBufferReuse(L,
                              "local t = {string.rep('x', 256 * 1024)}\n"
                              "local chunk = string.rep('y', 512 * 1024)\n"
                              "local other = {string.rep('s', 8192)}\n"
                              "return sys.serialize, function()\n"
                              "  t[#t + 1] = chunk\n"
                              "  sys.serialize(t)\n"
                              "  return sys.serialize(other)\n"
                              "end", 10U, 6U);
}

// A predicted overflow must keep the numeric prefix and skip the large copy only when the table will not fit.
TEST_F(LuaTableTest, SerializeDefersOnlyLargeStrings)
{
    const int top = lua_gettop(L);
    ASSERT_EQ(0, luaL_dostring(L,
                               "local t = {}\n"
                               "for i = 1, 512 do t[i] = i end\n"
                               "return t"));
    char DM_ALIGNED(16) buffer[4 * dmScript::SERIALIZE_SCRATCH_SIZE];
    const uint32_t prefix = dmScript::CheckTableSize(L, -1);
    ASSERT_GT(prefix, dmScript::SERIALIZE_SCRATCH_SIZE);
    uint32_t required = 0;
    ASSERT_EQ(prefix, dmScript::TryWriteTable(L, buffer, sizeof(buffer), -1, true, &required, 0));

    ASSERT_EQ(0, luaL_loadstring(L, "return {string.rep('x', ...)}"));
    lua_pushinteger(L, dmScript::SERIALIZE_SCRATCH_SIZE);
    ASSERT_EQ(0, lua_pcall(L, 1, 1, 0));
    lua_rawseti(L, -2, 513);
    const uint32_t size = dmScript::CheckTableSize(L, -1);
    ASSERT_LE(size, sizeof(buffer));
    memset(buffer, 0, sizeof(buffer));
    ASSERT_EQ(0U, dmScript::TryWriteTable(L, buffer, size - 1, -1, true, &required, 0));
    ASSERT_EQ(size, required);
    ASSERT_EQ(0, buffer[size - 1]);
    EXPECT_EQ(size, dmScript::TryWriteTable(L, buffer, size, -1, true, &required, 0));
    EXPECT_EQ('x', buffer[size - 1]);
    lua_pop(L, 1);
    ASSERT_EQ(top, lua_gettop(L));
}

// Deferring a nested string key must preserve the header version, entry count and alignment of later values.
TEST_F(LuaTableTest, SerializeDeferredStringKey)
{
    const int top = lua_gettop(L);
    ASSERT_EQ(0, luaL_loadstring(L,
                                 "local key = string.rep('k', ...)\n"
                                 "return {{[hash('id')] = 7}, {false, {[key] = key}}, 3.5, vmath.vector3()}, 'keep'"));
    lua_pushinteger(L, dmScript::SERIALIZE_SCRATCH_SIZE);
    ASSERT_EQ(0, lua_pcall(L, 1, 2, 0));
    char DM_ALIGNED(16) expected[2 * dmScript::SERIALIZE_SCRATCH_SIZE + 256];
    char DM_ALIGNED(16) buffer[sizeof(expected)];
    const uint32_t size = dmScript::CheckTable(L, expected, sizeof(expected), -2);
    uint32_t required = 0;
    memset(buffer, 0, sizeof(buffer));
    ASSERT_EQ(0U, dmScript::TryWriteTable(L, buffer, size - 1, -2, true, &required, 0));
    ASSERT_EQ(size, required);
    ASSERT_EQ(0, buffer[dmScript::SERIALIZE_SCRATCH_SIZE]);
    EXPECT_EQ(size, dmScript::TryWriteTable(L, buffer, size, -2, true, &required, 0));
    EXPECT_EQ(0, memcmp(expected, buffer, size));
    ASSERT_EQ(top + 2, lua_gettop(L));
    ASSERT_STREQ("keep", lua_tostring(L, -1));
    lua_pop(L, 2);
}

// A deferred string in a child must not force a second sizing pass over the already written array.
TEST_F(LuaTableTest, SerializeNestedArrayWithLargeStrings)
{
    const int top = lua_gettop(L);
    const uint32_t chunk_size = dmScript::SERIALIZE_SCRATCH_SIZE;
    ASSERT_EQ(0, luaL_loadstring(L,
                                 "local child = {}\n"
                                 "for i = 1, 256 do child[i] = i end\n"
                                 "child[257] = string.rep('x', ...)\n"
                                 "local key = string.rep('y', ...)\n"
                                 "return {{items = child}, {[key] = 'end'}, 1.5}, 'keep'"));
    lua_pushinteger(L, chunk_size);
    ASSERT_EQ(0, lua_pcall(L, 1, 2, 0));
    char DM_ALIGNED(16) expected[4 * chunk_size];
    char DM_ALIGNED(16) buffer[sizeof(expected)];
    const uint32_t size = dmScript::CheckTable(L, expected, sizeof(expected), -2);

    // The scratch buffer fills inside the numeric array. Count the remaining
    // child values and the siblings without disturbing the caller's stack.
    uint32_t required = 0;
    ASSERT_EQ(0U, dmScript::TryWriteTable(L, buffer, chunk_size, -2, false, &required, 0));
    ASSERT_EQ(size, required);
    ASSERT_EQ(top + 2, lua_gettop(L));

    required = 0;
    EXPECT_EQ(size, dmScript::TryWriteTable(L, buffer, size, -2, true, &required, 0));
    EXPECT_EQ(0U, required);
    EXPECT_EQ(0, memcmp(expected, buffer, size));
    EXPECT_EQ(top + 2, lua_gettop(L));
    EXPECT_STREQ("keep", lua_tostring(L, -1));

    // The final number no longer fits. Neither string should have been copied.
    memset(buffer, 0, sizeof(buffer));
    EXPECT_EQ(0U, dmScript::TryWriteTable(L, buffer, size - 1, -2, true, &required, 0));
    EXPECT_EQ(size, required);
    const uint32_t value_offset = chunk_size + chunk_size / 2;
    const uint32_t key_offset = value_offset + chunk_size;
    ASSERT_EQ('x', expected[value_offset]);
    ASSERT_EQ('y', expected[key_offset]);
    EXPECT_EQ(0, buffer[value_offset]);
    EXPECT_EQ(0, buffer[key_offset]);
    EXPECT_EQ(top + 2, lua_gettop(L));
    EXPECT_STREQ("keep", lua_tostring(L, -1));
    lua_pop(L, 2);
}

// Predictable growth must skip the partial write into the buffer that will be replaced.
TEST_F(LuaTableTest, SerializePredictedGrowthSkipsPartialWrite)
{
    const int top = lua_gettop(L);
    const int table_count = 5;
    const size_t chunk_size = 2 * dmScript::SERIALIZE_SCRATCH_SIZE;
    ASSERT_EQ(0, luaL_loadstring(L,
                                 "local size = ...\n"
                                 "local x = string.rep('x', size)\n"
                                 "local y = string.rep('y', size)\n"
                                 "local pair = {x, x}\n"
                                 "return sys.serialize, {x}, pair, pair, {x}, {y, y, y}"));
    lua_pushinteger(L, chunk_size);
    ASSERT_EQ(0, lua_pcall(L, 1, table_count + 1, 0));
    const int serialize = top + 1;
    ASSERT_TRUE(lua_getupvalue(L, serialize, 1) != 0);
    const int cache = lua_gettop(L);

    // The first two calls establish a one-chunk increase. Repeating the second
    // save and writing a smaller table must both preserve that prediction.
    // Pin the buffers so we can inspect them after the final append.
    for (int i = 1; i <= table_count; ++i)
    {
        lua_pushvalue(L, serialize);
        lua_pushvalue(L, serialize + i);
        ASSERT_EQ(0, lua_pcall(L, 1, 0, 0));
        lua_rawgeti(L, cache, 1);
        ASSERT_TRUE(lua_isuserdata(L, -1));
        ASSERT_GT(lua_objlen(L, -1), chunk_size);
    }

    // A failed probe would overwrite the old buffer with 'y' before running out of space.
    const char* previous = (const char*)lua_touserdata(L, -2);
    const char* current = (const char*)lua_touserdata(L, -1);
    EXPECT_EQ('x', previous[chunk_size / 2]);
    EXPECT_EQ('y', current[chunk_size / 2]);
    lua_settop(L, top);
}

// A predicted overflow must still reuse the cached buffer when the next table shrinks.
TEST_F(LuaTableTest, SerializeShrinkingTableAfterLargeAppend)
{
    CheckSerializeBufferReuse(L,
                              "local chunk = string.rep('x', 8192)\n"
                              "local t = {chunk}\n"
                              "local i = 0\n"
                              "return sys.serialize, function()\n"
                              "  i = i + 1\n"
                              "  t[2] = i % 2 == 0 and chunk or nil\n"
                              "  local copy = sys.deserialize(sys.serialize(t))\n"
                              "  assert(copy[1] == chunk and copy[2] == t[2])\n"
                              "end", 4U, 2U);
}

// Growing across the inline storage limit must release each workspace exactly once.
TEST_F(LuaTableTest, SerializeAcrossLargeBufferBoundary)
{
    ASSERT_TRUE(RunString(L,
                          "local overhead = #sys.serialize({''})\n"
                          "local limit = 512 * 1024\n"
                          "collectgarbage('collect')\n"
                          "collectgarbage('stop')\n"
                          "for _, size in ipairs({limit, limit + 1, limit + 64, 2 * limit, 8192}) do\n"
                          "  local value = string.rep('x', size - overhead - 2) .. '\\0y'\n"
                          "  local bytes = sys.serialize({value})\n"
                          "  assert(#bytes == size and sys.deserialize(bytes)[1] == value)\n"
                          "end\n"
                          "collectgarbage('restart')\n"
                          "collectgarbage('collect')\n"
                          "collectgarbage('collect')"));
}

// Measuring unfinished entries and deferring strings must fit in the stack space for one traversal.
TEST_F(LuaTableTest, SerializeNestedTableWithLimitedStack)
{
    const int top = lua_gettop(L);
    ASSERT_EQ(0, luaL_dostring(L,
                               "local t = {string.rep('x', 4096)}\n"
                               "for i = 1, 16 do t = {t} end\n"
                               "return sys.serialize(t), sys.serialize, t"));

    // Keep the expected string on the stack but collect the weakly cached buffer to force sizing.
    lua_gc(L, LUA_GCCOLLECT, 0);
    lua_gc(L, LUA_GCSTOP, 0);

    // Each level needs two slots. Leave room for one traversal and the Lua API calls it makes.
    const int nargs = LUAI_MAXCSTACK - LUA_MINSTACK - 48;
    ASSERT_TRUE(lua_checkstack(L, nargs + 1));
    for (int i = 0; i < 2; ++i)
    {
        if (i == 1)
        {
            // A large save makes the next call defer copying the nested string.
            ASSERT_EQ(0, luaL_dostring(L, "sys.serialize({string.rep('x', 513 * 1024)})"));
        }

        lua_pushvalue(L, -2);
        lua_pushvalue(L, -2);
        lua_settop(L, lua_gettop(L) + nargs - 1);
        EXPECT_EQ(0, lua_pcall(L, nargs, 1, 0));
        EXPECT_TRUE(lua_rawequal(L, -1, top + 1));
        lua_pop(L, 1);
    }

    lua_gc(L, LUA_GCRESTART, 0);
    lua_settop(L, top);
}

// Serializing during a load must preserve the bytes the file reader still owns.
TEST_F(LuaTableTest, SerializePreservesSaveLoadBuffer)
{
    const char pending[] = "save data still being read";
    char* buffer = dmScript::Sys_SetupTableSerializationBuffer(sizeof(pending));
    ASSERT_NE((char*)0, buffer);
    memcpy(buffer, pending, sizeof(pending));
    EXPECT_TRUE(RunString(L,
                          "for _, size in ipairs({1, 8192, 513 * 1024}) do\n"
                          "  local value = string.rep('x', size)\n"
                          "  local bytes = sys.serialize({value})\n"
                          "  assert(sys.deserialize(bytes)[1] == value)\n"
                          "end"));
    EXPECT_EQ(0, memcmp(pending, buffer, sizeof(pending)));
    dmScript::Sys_FreeTableSerializationBuffer(buffer);
}

struct SerializeOnCloseResult
{
    bool m_RoundTrip;
    bool m_Cached;
};

static int RecordSerializeOnClose(lua_State* L)
{
    SerializeOnCloseResult* result = (SerializeOnCloseResult*)lua_touserdata(L, lua_upvalueindex(1));
    if (!lua_getupvalue(L, 1, 1))
    {
        return luaL_error(L, "Missing serializer cache");
    }

    lua_rawgeti(L, -1, 1);
    result->m_RoundTrip = lua_toboolean(L, 2);
    result->m_Cached = lua_isuserdata(L, -1);
    lua_pop(L, 2);
    return 0;
}

static void CheckSerializeOnClose(bool warm)
{
    dmScript::ContextParams params = {};
    dmScript::HContext context = dmScript::NewContext(params);
    dmScript::Initialize(context);
    lua_State* L = dmScript::GetLuaState(context);
    SerializeOnCloseResult result = {};
    ASSERT_EQ(0, luaL_loadstring(L,
                                 "local record, warm = ...\n"
                                 "collectgarbage('stop')\n"
                                 "local serialize, deserialize = sys.serialize, sys.deserialize\n"
                                 "local t = {string.rep('x', 513 * 1024)}\n"
                                 "on_close = newproxy(true)\n"
                                 "getmetatable(on_close).__gc = function()\n"
                                 "  local copy = deserialize(serialize(t))\n"
                                 "  record(serialize, copy[1] == t[1])\n"
                                 "end\n"
                                 "if warm then\n"
                                 "  serialize(t)\n"
                                 "  serialize(t)\n"
                                 "end"));
    lua_pushlightuserdata(L, &result);
    lua_pushcclosure(L, RecordSerializeOnClose, 1);
    lua_pushboolean(L, warm);
    ASSERT_EQ(0, lua_pcall(L, 2, 0, 0));
    dmScript::Finalize(context);
    dmScript::DeleteContext(context);
    EXPECT_TRUE(result.m_RoundTrip);
    EXPECT_FALSE(result.m_Cached);
}

// Lua 5.1 has already queued its finalizers at close, so a new native buffer would never be released.
TEST(LuaTableCloseTest, SerializeFirstLargeTable)
{
    CheckSerializeOnClose(false);
}

// The buffer created after the proxy can finalize first, leaving a zero-capacity handle in the cache.
TEST(LuaTableCloseTest, SerializeAfterBufferFinalized)
{
    CheckSerializeOnClose(true);
}

// A finalizer running during the result copy must not overwrite the outer call's cached bytes.
TEST_F(LuaTableTest, SerializeFromFinalizerPreservesResult)
{
    ASSERT_TRUE(RunString(L,
                          "collectgarbage('collect')\n"
                          "collectgarbage('stop')\n"
                          "local outer = {string.rep('x', 8192)}\n"
                          "local inner = {string.rep('y', 8192)}\n"
                          "sys.serialize(inner)\n"
                          "local proxy, nested = newproxy(true)\n"
                          "getmetatable(proxy).__gc = function() nested = sys.serialize(inner) end\n"
                          "proxy = nil\n"
                          "collectgarbage('setstepmul', 100000)\n"
                          "collectgarbage('restart')\n"
                          "local bytes = sys.serialize(outer)\n"
                          "assert(nested and sys.deserialize(nested)[1] == inner[1])\n"
                          "assert(sys.deserialize(bytes)[1] == outer[1])"));
}

// Growth beyond the first buffer's alignment padding must force sys.serialize to allocate and retry.
TEST_F(LuaTableTest, SerializeTableGrownByFinalizer)
{
    ASSERT_TRUE(RunString(L,
                          "collectgarbage('collect')\n"
                          "collectgarbage('stop')\n"
                          "local payload = string.rep('x', 5000)\n"
                          "local extra = string.rep('y', 64)\n"
                          "local t = {payload}\n"
                          "local proxy = newproxy(true)\n"
                          "getmetatable(proxy).__gc = function() t[2] = extra end\n"
                          "proxy = nil\n"
                          "collectgarbage('setstepmul', 100000)\n"
                          "collectgarbage('restart')\n"
                          "local bytes = sys.serialize(t)\n"
                          "assert(t[2] == extra)\n"
                          "local copy = sys.deserialize(bytes)\n"
                          "assert(copy[1] == payload and copy[2] == extra)"));
}

// Padding in serialized numbers and userdata must be independent of prior buffer contents.
TEST_F(LuaTableTest, SerializeInitializesPadding)
{
    char DM_ALIGNED(16) first[128];
    char DM_ALIGNED(16) second[128];
    memset(first, 0, sizeof(first));
    memset(second, 0xff, sizeof(second));
    ASSERT_EQ(0, luaL_dostring(L, "return {1, vmath.vector3(2, 3, 4)}"));
    uint32_t size = dmScript::CheckTable(L, first, sizeof(first), -1);
    ASSERT_EQ(size, dmScript::CheckTable(L, second, sizeof(second), -1));
    EXPECT_EQ(0, memcmp(first, second, size));
    lua_pop(L, 1);
}

// Sizing and independently writing a table must both reject userdata keys of another type.
TEST_F(LuaTableTest, RejectNonHashUserdataKey)
{
    ASSERT_EQ(0, luaL_dostring(L, "return {[hash('valid')] = 1, [vmath.vector3()] = 2}"));
    lua_pushcfunction(L, LuaCheckTableSize);
    lua_pushvalue(L, -2);
    ASSERT_EQ(LUA_ERRRUN, lua_pcall(L, 1, 0, 0));
    ASSERT_STREQ("keys in table must be of type number, string or hash (found userdata)", lua_tostring(L, -1));
    lua_pop(L, 1);
    ASSERT_EQ(LUA_ERRRUN, PCallCheckTable(L, g_Buf, sizeof(g_Buf), -1, false));
    lua_pop(L, 1);
}

// A child reached through two different branches must serialize at both locations.
TEST_F(LuaTableTest, SharedChildTable)
{
    ASSERT_TRUE(RunString(L,
                          "local child = {value = 42}\n"
                          "local copy = sys.deserialize(sys.serialize({left = {child}, right = {child}}))\n"
                          "assert(copy.left[1].value == 42 and copy.right[1].value == 42)"));
}

static int g_CustomPanicFunctionCalled = 0;
static int CustomPanicFn(lua_State* L)
{
    fprintf(stderr, "PANIC: unprotected error in call to Lua API (%s) (custom CustomPanicFn)\n", lua_tostring(L, -1));
    return ++g_CustomPanicFunctionCalled; // In our case, we pass this to the longjmp, and we check it with setjmp()
}

static void SetupCyclicTable(lua_State* L)
{
    /**
     *  local x1 = {}
     *  local x2 = {}
     *  x1.x2 = x2
     *  x2.x1 = x1
     */

    lua_newtable(L); // x1
    // -1: x1

    lua_newtable(L); // x2
    // -2: x1
    // -1: x2

    lua_pushvalue(L, -2);
    // -3: x1
    // -2: x2
    // -1: x1

    lua_setfield(L, -2, "x1"); // x2.x1 = x1
    // -2: x1
    // -1: x2

    lua_setfield(L, -2, "x2"); // x1.x2 = x2
    // -1: x1
}

TEST_F(LuaTableTest, CyclicTable_CheckTableSize)
{
    g_CustomPanicFunctionCalled = 0;
    SetupCyclicTable(L);

    int scope_top = lua_gettop(L);

    printf("\nExpected error begin -->\n");
#if !defined(_WIN32)
    {
        static int count = 0;
        int jmpval;
        DM_SCRIPT_TEST_PANIC_SCOPE(L, CustomPanicFn, jmpval);
        ++count;

        if (jmpval == 0)
        {
            dmScript::CheckTableSize(L, -1);
            ASSERT_FALSE(true && "We shouldn't get here");
        }

        ASSERT_EQ(2, count);
    }
#else
    try {
        dmScript::CheckTableSize(L, -1);
        ASSERT_FALSE(true && "We shouldn't get here");
    } catch (...)
    {
        g_CustomPanicFunctionCalled = 1;
    }
#endif
    printf("<-- Expected error end\n");

    ASSERT_EQ(1, g_CustomPanicFunctionCalled);
    lua_pop(L, lua_gettop(L) - scope_top); // Pop any items that the function put on the stack
    lua_pop(L, 1);
}

TEST_F(LuaTableTest, CyclicTable_CheckTable)
{
    g_CustomPanicFunctionCalled = 0;
    SetupCyclicTable(L);

    int scope_top = lua_gettop(L);

    printf("\nExpected error begin -->\n");
#if !defined(_WIN32)
    {
        static int count = 0;
        int jmpval;
        DM_SCRIPT_TEST_PANIC_SCOPE(L, CustomPanicFn, jmpval);
        ++count;

        if (jmpval == 0)
        {
            dmScript::CheckTable(L, g_Buf, sizeof(g_Buf), -1);
            ASSERT_FALSE(true && "We shouldn't get here");
        }

        ASSERT_EQ(2, count);
    }
#else
    try {
        dmScript::CheckTable(L, g_Buf, sizeof(g_Buf), -1);
        ASSERT_FALSE(true && "We shouldn't get here");
    } catch (...)
    {
        g_CustomPanicFunctionCalled = 1;
    }
#endif
    printf("<-- Expected error end\n");

    ASSERT_EQ(1, g_CustomPanicFunctionCalled);
    lua_pop(L, lua_gettop(L) - scope_top); // Pop any items that the function put on the stack
    lua_pop(L, 1);
}


// TODO!!
// TEST_F(LuaTableTest, ReadTruncatedFile)
// {
//     char buf[TABLE_TSTRING_V1_DAT_SIZE/2];
//     memcpy(buf, sizeof(buf), TABLE_TSTRING_V1_DAT);
//     dmScript::PushTable(L, (const char*)buf, sizeof(buf));
// }

// NOTE: This test is here to allow for generating an old test file
// in order to test upgrades of the table file format.
// E.g. "git checkout 1.2.113" and run this test
// Once done, copy the file and add it to the repo / wscript so we can test against it
// TEST_F(LuaTableTest, TSTRING_GenerateData)
// {
//     int top = lua_gettop(L);

//     ASSERT_TRUE(RunString(L, "TEST_PATH = 'src/test/data/table_tstring_v2.dat'"));
//     ASSERT_TRUE(RunString(L, "TEST_WRITE = 1"));
//     ASSERT_TRUE(RunString(L, "TABLE_VERSION_CURRENT = 2"));
//     ASSERT_TRUE(RunFile(L, "test_script_table.luac"));
//     ASSERT_EQ(top, lua_gettop(L));
// }


TEST_F(LuaTableTest, Verify_TSTRING_V1) // old tostring/pushstring format
{
    dmScript::PushTable(L, (const char*)TABLE_TSTRING_V1_DAT, TABLE_TSTRING_V1_DAT_SIZE);
    lua_setglobal(L, "t");

    ASSERT_TRUE(RunString(L, " \
        --assert( t['binary\\0string'] == 'payload\\1\\0\\2\\3' ) \
        assert( t['binary'] == 'payload\\1' ) \
        assert( t['vector3'] == vmath.vector3(1,2,3) ) \
        assert( t['vector4'] == vmath.vector4(4, 5, 6, 7) ) \
        assert( t['quat'] == vmath.quat(1,2,3,4) ) \
        assert( t['number'] == 0.5 ) \
        assert( t['hash'] == hash('hashed value') ) \
        assert( t['url'] == msg.url('a', 'b', 'c') ) \
    "));
}

TEST_F(LuaTableTest, Verify_TSTRING_V2) // tolstring / pushlstring
{
    dmScript::PushTable(L, (const char*)TABLE_TSTRING_V2_DAT, TABLE_TSTRING_V2_DAT_SIZE);
    lua_setglobal(L, "t");

    ASSERT_TRUE(RunString(L, " \
        assert( t['binary\\0string'] == 'payload\\1\\0\\2\\3' ) \
        assert( t['vector3'] == vmath.vector3(1,2,3) ) \
        assert( t['vector4'] == vmath.vector4(4, 5, 6, 7) ) \
        assert( t['quat'] == vmath.quat(1,2,3,4) ) \
        assert( t['number'] == 0.5 ) \
        assert( t['hash'] == hash('hashed value') ) \
        assert( t['url'] == msg.url('a', 'b', 'c') ) \
    "));
}

TEST_F(LuaTableTest, Verify_TSTRING_V3) // tolstring / pushlstring
{
    dmScript::PushTable(L, (const char*)TABLE_TSTRING_V3_DAT, TABLE_TSTRING_V3_DAT_SIZE);
    lua_setglobal(L, "t");

    ASSERT_TRUE(RunString(L, " \
        assert( t['binary\\0string'] == 'payload\\1\\0\\2\\3' ) \
        assert( t['vector3'] == vmath.vector3(1,2,3) ) \
        assert( t['vector4'] == vmath.vector4(4, 5, 6, 7) ) \
        assert( t['quat'] == vmath.quat(1,2,3,4) ) \
        assert( t['number'] == 0.5 ) \
        assert( t['hash'] == hash('hashed value') ) \
        assert( t['url'] == msg.url('a', 'b', 'c') ) \
    "));
}

TEST_F(LuaTableTest, TSTRING) // binary strings (def2821)
{
    lua_newtable(L);

    lua_pushstring(L, "plain string");
    lua_setfield(L, -2, "key1");

    char binary_string[] = "\0binary\0string\0"; // 16 chars in total
    lua_pushlstring(L, binary_string, 16);
    lua_setfield(L, -2, "key2");

    uint8_t binary_string2[] = {0,1,2,3,4,5,6,7};
    lua_pushlstring(L, (const char*)binary_string2, 8);
    lua_setfield(L, -2, "key3");

    uint32_t buffer_used = dmScript::CheckTable(L, g_Buf, sizeof(g_Buf), -1);
    (void) buffer_used;
    lua_pop(L, 1);

    dmScript::TableHeader header;
    (void) dmScript::ReadHeader(g_Buf, header);
    ASSERT_EQ(header.m_Version, 4); // TABLE_VERSION_BASE

    dmScript::PushTable(L, g_Buf, sizeof(g_Buf));

    lua_getfield(L, -1, "key1");
    ASSERT_EQ(LUA_TSTRING, lua_type(L, -1));
    ASSERT_STREQ("plain string", lua_tostring(L, -1));
    lua_pop(L, 1);

    lua_getfield(L, -1, "key2");
    ASSERT_EQ(LUA_TSTRING, lua_type(L, -1));
    size_t length = 0;
    const char* str = lua_tolstring(L, -1, &length);
    ASSERT_EQ(16, length);
    lua_pop(L, 1);

    lua_getfield(L, -1, "key3");
    ASSERT_EQ(LUA_TSTRING, lua_type(L, -1));
    length = 0;
    str = lua_tolstring(L, -1, &length);
    ASSERT_EQ(8, length);
    ASSERT_EQ( 0u, memcmp(binary_string2, str, 8) );
    lua_pop(L, 1);

    lua_pop(L, 1);
}

TEST_F(LuaTableTest, Vector3)
{
    // Create table
    lua_newtable(L);
    dmScript::PushVector3(L, dmVMath::Vector3(1,2,3));
    lua_setfield(L, -2, "v");

    uint32_t buffer_used = dmScript::CheckTable(L, g_Buf, sizeof(g_Buf), -1);
    (void) buffer_used;
    lua_pop(L, 1);

    dmScript::TableHeader header;
    (void) dmScript::ReadHeader(g_Buf, header);
    ASSERT_EQ(header.m_Version, 4); // TABLE_VERSION_BASE

    dmScript::PushTable(L, g_Buf, sizeof(g_Buf));

    lua_getfield(L, -1, "v");
    dmVMath::Vector3* v1 = dmScript::ToVector3(L, -1);
    ASSERT_EQ(1, v1->getX());
    ASSERT_EQ(2, v1->getY());
    ASSERT_EQ(3, v1->getZ());

    dmVMath::Vector3* v2 = dmScript::CheckVector3(L, -1);
    ASSERT_EQ(1, v2->getX());
    ASSERT_EQ(2, v2->getY());
    ASSERT_EQ(3, v2->getZ());
    lua_pop(L, 1);

    lua_pop(L, 1);
}

TEST_F(LuaTableTest, Vector4)
{
    // Create table
    lua_newtable(L);
    dmScript::PushVector4(L, dmVMath::Vector4(1,2,3,4));
    lua_setfield(L, -2, "v");

    uint32_t buffer_used = dmScript::CheckTable(L, g_Buf, sizeof(g_Buf), -1);
    (void) buffer_used;
    lua_pop(L, 1);

    dmScript::TableHeader header;
    (void) dmScript::ReadHeader(g_Buf, header);
    ASSERT_EQ(header.m_Version, 4); // TABLE_VERSION_BASE

    dmScript::PushTable(L, g_Buf, sizeof(g_Buf));

    lua_getfield(L, -1, "v");
    dmVMath::Vector4* v1 = dmScript::ToVector4(L, -1);
    ASSERT_EQ(1, v1->getX());
    ASSERT_EQ(2, v1->getY());
    ASSERT_EQ(3, v1->getZ());
    ASSERT_EQ(4, v1->getW());

    dmVMath::Vector4* v2 = dmScript::CheckVector4(L, -1);
    ASSERT_EQ(1, v2->getX());
    ASSERT_EQ(2, v2->getY());
    ASSERT_EQ(3, v2->getZ());
    ASSERT_EQ(4, v2->getW());
    lua_pop(L, 1);

    lua_pop(L, 1);
}

TEST_F(LuaTableTest, Quat)
{
    // Create table
    lua_newtable(L);
    dmScript::PushQuat(L, dmVMath::Quat(1,2,3,4));
    lua_setfield(L, -2, "v");

    uint32_t buffer_used = dmScript::CheckTable(L, g_Buf, sizeof(g_Buf), -1);
    (void) buffer_used;
    lua_pop(L, 1);

    dmScript::TableHeader header;
    (void) dmScript::ReadHeader(g_Buf, header);
    ASSERT_EQ(header.m_Version, 4); // TABLE_VERSION_BASE

    dmScript::PushTable(L, g_Buf, sizeof(g_Buf));

    lua_getfield(L, -1, "v");
    dmVMath::Quat* v1 = dmScript::ToQuat(L, -1);
    ASSERT_EQ(1, v1->getX());
    ASSERT_EQ(2, v1->getY());
    ASSERT_EQ(3, v1->getZ());
    ASSERT_EQ(4, v1->getW());

    dmVMath::Quat* v2 = dmScript::CheckQuat(L, -1);
    ASSERT_EQ(1, v2->getX());
    ASSERT_EQ(2, v2->getY());
    ASSERT_EQ(3, v2->getZ());
    ASSERT_EQ(4, v2->getW());
    lua_pop(L, 1);

    lua_pop(L, 1);
}

TEST_F(LuaTableTest, Matrix4)
{
    // Create table
    lua_newtable(L);
    dmVMath::Matrix4 m;
    for (uint32_t i = 0; i < 4; ++i)
        for (uint32_t j = 0; j < 4; ++j)
            m.setElem((float) i, (float) j, (float) (i * 4 + j));
    dmScript::PushMatrix4(L, m);
    lua_setfield(L, -2, "v");

    uint32_t buffer_used = dmScript::CheckTable(L, g_Buf, sizeof(g_Buf), -1);
    (void) buffer_used;
    lua_pop(L, 1);

    dmScript::TableHeader header;
    (void) dmScript::ReadHeader(g_Buf, header);
    ASSERT_EQ(header.m_Version, 4); // TABLE_VERSION_BASE

    dmScript::PushTable(L, g_Buf, sizeof(g_Buf));

    lua_getfield(L, -1, "v");
    dmVMath::Matrix4* m1 = dmScript::ToMatrix4(L, -1);
    for (uint32_t i = 0; i < 4; ++i)
        for (uint32_t j = 0; j < 4; ++j)
            ASSERT_EQ(i * 4 + j, m1->getElem(i, j));

    dmVMath::Matrix4* m2 = dmScript::CheckMatrix4(L, -1);
    for (uint32_t i = 0; i < 4; ++i)
        for (uint32_t j = 0; j < 4; ++j)
            ASSERT_EQ(i * 4 + j, m2->getElem(i, j));
    lua_pop(L, 1);

    lua_pop(L, 1);
}

TEST_F(LuaTableTest, Hash)
{
    int top = lua_gettop(L);

    // Create table
    lua_newtable(L);
    dmhash_t hash = dmHashString64("test");
    dmScript::PushHash(L, hash);
    lua_setfield(L, -2, "h");

    uint32_t buffer_used = dmScript::CheckTable(L, g_Buf, sizeof(g_Buf), -1);
    (void) buffer_used;
    lua_pop(L, 1);

    dmScript::TableHeader header;
    (void) dmScript::ReadHeader(g_Buf, header);
    ASSERT_EQ(header.m_Version, 4); // TABLE_VERSION_HASH_KEYS_ADDED

    dmScript::PushTable(L, g_Buf, sizeof(g_Buf));

    lua_getfield(L, -1, "h");
    ASSERT_TRUE(dmScript::IsHash(L, -1));
    dmhash_t hash2 = dmScript::CheckHash(L, -1);
    ASSERT_EQ(hash, hash2);
    lua_pop(L, 1);

    lua_pop(L, 1);

    ASSERT_EQ(top, lua_gettop(L));
}

TEST_F(LuaTableTest, Hashkey)
{
    int top = lua_gettop(L);

    // Create table
    lua_newtable(L);

    dmhash_t hash = dmHashString64("key1");
    dmScript::PushHash(L, hash);   // key
    lua_pushnumber(L, 1234);       // value
    lua_settable(L, -3);           // table[key] = 1234

    // Serialize table into buffer
    uint32_t buffer_used = dmScript::CheckTable(L, g_Buf, sizeof(g_Buf), -1);
    (void) buffer_used;

    lua_pop(L, 1); // pop the original table

    // Deserialize table from buffer
    dmScript::TableHeader header;
    (void) dmScript::ReadHeader(g_Buf, header);
    ASSERT_EQ(header.m_Version, 5); // TABLE_VERSION_HASH_KEYS_ADDED

    dmScript::PushTable(L, g_Buf, sizeof(g_Buf));
    ASSERT_TRUE(lua_istable(L, -1));

    // Push hash key and get the value back
    dmScript::PushHash(L, hash);
    lua_gettable(L, -2); // value = table[hash]

    ASSERT_TRUE(lua_isnumber(L, -1));
    ASSERT_EQ(lua_tonumber(L, -1), 1234);

    lua_pop(L, 2); // pop value and table

    ASSERT_EQ(top, lua_gettop(L));
}

TEST_F(LuaTableTest, URL)
{
    int top = lua_gettop(L);

    // Create table
    lua_newtable(L);
    dmMessage::URL url = dmMessage::URL();
    url.m_Socket = 1;
    url.m_Path = 2;
    url.m_Fragment = 3;
    dmScript::PushURL(L, url);
    lua_setfield(L, -2, "url");

    uint32_t buffer_used = dmScript::CheckTable(L, g_Buf, sizeof(g_Buf), -1);
    (void) buffer_used;
    lua_pop(L, 1);

    dmScript::TableHeader header;
    (void) dmScript::ReadHeader(g_Buf, header);
    ASSERT_EQ(header.m_Version, 4); // TABLE_VERSION_BASE

    dmScript::PushTable(L, g_Buf, sizeof(g_Buf));

    lua_getfield(L, -1, "url");
    ASSERT_TRUE(dmScript::IsURL(L, -1));
    dmMessage::URL url2 = *dmScript::CheckURL(L, -1);
    ASSERT_EQ(url.m_Socket, url2.m_Socket);
    ASSERT_EQ(url.m_Path, url2.m_Path);
    ASSERT_EQ(url.m_Fragment, url2.m_Fragment);
    lua_pop(L, 1);

    lua_pop(L, 1);

    ASSERT_EQ(top, lua_gettop(L));
}

TEST_F(LuaTableTest, MixedKeys)
{
    // Create table
    lua_newtable(L);

    lua_pushnumber(L, 1);
    lua_pushnumber(L, 2);
    lua_settable(L, -3);

    lua_pushstring(L, "key1");
    lua_pushnumber(L, 3);
    lua_settable(L, -3);

    dmScript::PushHash(L, dmHashString64("key2"));
    lua_pushnumber(L, 4);
    lua_settable(L, -3);

    lua_pushnumber(L, 2);
    lua_pushnumber(L, 5);
    lua_settable(L, -3);

    lua_pushstring(L, "key3");
    lua_pushnumber(L, 6);
    lua_settable(L, -3);

    dmScript::PushHash(L, dmHashString64("key4"));
    lua_pushnumber(L, 7);
    lua_settable(L, -3);

    uint32_t buffer_used = dmScript::CheckTable(L, g_Buf, sizeof(g_Buf), -1);
    (void) buffer_used;
    lua_pop(L, 1);

    dmScript::PushTable(L, g_Buf, sizeof(g_Buf));

    lua_pushnumber(L, 1);
    lua_gettable(L, -2);
    ASSERT_EQ(LUA_TNUMBER, lua_type(L, -1));
    ASSERT_EQ(2, lua_tonumber(L, -1));
    lua_pop(L, 1);

    lua_pushstring(L, "key1");
    lua_gettable(L, -2);
    ASSERT_EQ(LUA_TNUMBER, lua_type(L, -1));
    ASSERT_EQ(3, lua_tonumber(L, -1));
    lua_pop(L, 1);

    dmScript::PushHash(L, dmHashString64("key2"));
    lua_gettable(L, -2);
    ASSERT_EQ(LUA_TNUMBER, lua_type(L, -1));
    ASSERT_EQ(4, lua_tonumber(L, -1));
    lua_pop(L, 1);

    lua_pushnumber(L, 2);
    lua_gettable(L, -2);
    ASSERT_EQ(LUA_TNUMBER, lua_type(L, -1));
    ASSERT_EQ(5, lua_tonumber(L, -1));
    lua_pop(L, 1);

    lua_pushstring(L, "key3");
    lua_gettable(L, -2);
    ASSERT_EQ(LUA_TNUMBER, lua_type(L, -1));
    ASSERT_EQ(6, lua_tonumber(L, -1));
    lua_pop(L, 1);

    dmScript::PushHash(L, dmHashString64("key4"));
    lua_gettable(L, -2);
    ASSERT_EQ(LUA_TNUMBER, lua_type(L, -1));
    ASSERT_EQ(7, lua_tonumber(L, -1));
    lua_pop(L, 1);

    lua_pop(L, 1);
}

// Decode on a fresh coroutine so the reader has to grow its own Lua stack.
TEST_F(LuaTableTest, DeserializeNestedTableOnFreshStack)
{
    ASSERT_TRUE(RunString(L,
                          "local value = 'leaf'\n"
                          "for i = 1, 64 do value = {child = value, level = i} end\n"
                          "local bytes = sys.serialize(value)\n"
                          "local read = coroutine.wrap(function() return sys.deserialize(bytes) end)\n"
                          "local copy = read()\n"
                          "for i = 64, 1, -1 do\n"
                          "  assert(copy.level == i)\n"
                          "  copy = copy.child\n"
                          "end\n"
                          "assert(copy == 'leaf')"));
}

static int ParseTruncatedTable(lua_State* L)
{
    size_t buffer_len = 0;
    const char* buffer = lua_tolstring(L, -2, &buffer_len);
    int buffer_size = luaL_checknumber(L, -1);
    dmScript::PushTable(L, buffer, buffer_size);
    return 0;
}

struct TableDecodeAllocationLimit
{
    lua_Alloc m_Allocator;
    void*     m_UserData;
    size_t    m_Peak;
    uint32_t  m_RejectedAllocations;
};

static void* AllocateLimitedTableDecode(void* user_data, void* ptr, size_t old_size, size_t new_size)
{
    TableDecodeAllocationLimit* limit = (TableDecodeAllocationLimit*)user_data;
    limit->m_Peak = dmMath::Max(limit->m_Peak, new_size);
    if (new_size > 1024 * 1024)
    {
        ++limit->m_RejectedAllocations;
        return 0;
    }

    return limit->m_Allocator(limit->m_UserData, ptr, old_size, new_size);
}

static void MeasureDecodeAllocation(lua_State* L, uint32_t count, uint32_t payload_size, size_t* peak)
{
    int top = lua_gettop(L);
    const uint32_t count_offset = sizeof(dmScript::TableHeader);
    const uint32_t header_size = count_offset + sizeof(count);
    char DM_ALIGNED(16) buffer[header_size + 16384];
    memset(buffer, 0, sizeof(buffer));
    lua_newtable(L);
    lua_pushboolean(L, 1);
    lua_setfield(L, -2, "a");
    const uint32_t second_key = dmScript::CheckTable(L, buffer, sizeof(buffer), -1);
    lua_pop(L, 1);

    // The four zero bytes after the tags encode an empty string key.
    // Fail on the second value so we measure the initial reservation before Lua can rehash.
    const uint32_t value_offset = second_key + 2 + sizeof(uint32_t);
    const uint32_t value_size = sizeof(buffer);
    ASSERT_GE(header_size + payload_size, value_offset + sizeof(value_size));
    ASSERT_LE(header_size + payload_size, sizeof(buffer));
    memcpy(&buffer[count_offset], &count, sizeof(count));
    buffer[second_key] = LUA_TSTRING;
    buffer[second_key + 1] = LUA_TSTRING;
    memcpy(&buffer[value_offset], &value_size, sizeof(value_size));
    lua_pushcfunction(L, ParseTruncatedTable);
    lua_pushlstring(L, buffer, header_size + payload_size);
    lua_pushnumber(L, header_size + payload_size);

    // Collect earlier errors and tables before measuring allocations for this input.
    lua_gc(L, LUA_GCCOLLECT, 0);
    TableDecodeAllocationLimit limit = {};
    limit.m_Allocator = lua_getallocf(L, &limit.m_UserData);
    lua_setallocf(L, AllocateLimitedTableDecode, &limit);
    int result = lua_pcall(L, 2, 0, 0);
    lua_setallocf(L, limit.m_Allocator, limit.m_UserData);

    ASSERT_EQ(LUA_ERRRUN, result);
    ASSERT_EQ(0u, limit.m_RejectedAllocations);
    lua_pop(L, 1);
    ASSERT_EQ(top, lua_gettop(L));
    *peak = limit.m_Peak;
}

// An implausible count at the cap must not reserve more than a two-field control.
TEST_F(LuaTableTest, TruncatedTableDoesNotPreallocate)
{
    size_t control = 0;
    size_t truncated = 0;
    size_t oversized = 0;
    MeasureDecodeAllocation(L, 2, 24, &control);
    MeasureDecodeAllocation(L, 4096, 24, &truncated);
    MeasureDecodeAllocation(L, 1024 * 1024, 24, &oversized);
    // Allow small differences in the formatted Lua errors across runtimes.
    ASSERT_LE(truncated, 2 * control);
    ASSERT_LE(oversized, 2 * control);
}

// Both counts fit the input byte budget. The hash reservation must stop at 1024 slots.
TEST_F(LuaTableTest, LargeTablePreallocationIsCapped)
{
    size_t control = 0;
    size_t at_cap = 0;
    size_t above_cap = 0;
    MeasureDecodeAllocation(L, 2, 8192, &control);
    MeasureDecodeAllocation(L, 4096, 8192, &at_cap);
    MeasureDecodeAllocation(L, 8192, 16384, &above_cap);
    ASSERT_GT(at_cap, 2 * control);
    ASSERT_LE(above_cap, at_cap);
}

// One or two leading fields must not keep a dense array in hash storage after a complete decode.
TEST_F(LuaTableTest, MixedTableWithLeadingFieldsUsesArrayStorage)
{
    // Each boolean field occupies eight bytes, so moving it preserves number alignment.
    // Measure a batch to keep one-off Lua allocations small relative to the 16-key case.
    ASSERT_TRUE(RunString(L,
                          "local header_size = #sys.serialize({})\n"
                          "local function retained(bytes, n, fields)\n"
                          "  local copies = {}\n"
                          "  for i = 1, 16 do copies[i] = false end\n"
                          "  collectgarbage('collect')\n"
                          "  local before = collectgarbage('count')\n"
                          "  for i = 1, #copies do copies[i] = sys.deserialize(bytes) end\n"
                          "  local size = (collectgarbage('count') - before) * 1024 / #copies\n"
                          "  local copy = copies[1]\n"
                          "  assert(copy.a and copy.b == fields.b)\n"
                          "  for i = 1, n do assert(copy[i] == i) end\n"
                          "  return size\n"
                          "end\n"
                          "for _, n in ipairs({16, 512}) do\n"
                          "  local t = {}\n"
                          "  for i = 1, n do t[i] = i end\n"
                          "  local numbers = sys.serialize(t):sub(header_size + 1)\n"
                          "  for _, fields in ipairs({{a = true}, {a = true, b = true}}) do\n"
                          "    local named = sys.serialize(fields):sub(header_size + 1)\n"
                          "    t.a, t.b = fields.a, fields.b\n"
                          "    local header = sys.serialize(t):sub(1, header_size)\n"
                          "    local control = retained(header .. numbers .. named, n, fields)\n"
                          "    local mixed = retained(header .. named .. numbers, n, fields)\n"
                          "    assert(mixed <= 2 * control, string.format('%d keys, %.0f vs %.0f bytes', n, mixed, control))\n"
                          "  end\n"
                          "end"));
}

// An unknown key tag must raise a Lua error before inserting a value into the root or a nested table.
TEST_F(LuaTableTest, DeserializeRejectsUnknownKeyType)
{
    ASSERT_TRUE(RunString(L,
                          "local function check(t, empty)\n"
                          "  local bytes = sys.serialize(t)\n"
                          "  local offset = #sys.serialize(empty)\n"
                          "  local invalid = bytes:sub(1, offset) .. string.char(0) .. bytes:sub(offset + 2)\n"
                          "  local ok, err = pcall(sys.deserialize, invalid)\n"
                          "  assert(not ok and err:find('invalid key type (0)', 1, true))\n"
                          "end\n"
                          "check({true}, {})\n"
                          "check({{true}}, {{}})"));
}

TEST_F(LuaTableTest, CorruptedTables)
{
    int top = lua_gettop(L);

    // Create table
    lua_newtable(L);

    lua_pushnumber(L, 1);
    lua_pushnumber(L, 2);
    lua_settable(L, -3);

    lua_pushstring(L, "key1");
    lua_pushnumber(L, 3);
    lua_settable(L, -3);

    lua_pushnumber(L, 2);
    lua_pushnumber(L, 4);
    lua_settable(L, -3);

    lua_pushstring(L, "key2");
    lua_pushnumber(L, 5);
    lua_settable(L, -3);

    // Initialize the whole buffer because lua_pushlstring below copies it,
    // including bytes beyond the serialized table.
    memset(g_Buf, 0, sizeof(g_Buf));

    uint32_t buffer_used = dmScript::CheckTable(L, g_Buf, sizeof(g_Buf), -1);
    (void) buffer_used;
    lua_pop(L, 1);

    for (uint32_t i = buffer_used-1; i > 0; --i)
    {
        lua_pushcfunction(L, ParseTruncatedTable);
        lua_pushlstring(L, g_Buf, sizeof(g_Buf));
        lua_pushnumber(L, i);
        int res = lua_pcall(L, 2, 0, 0x0);
        ASSERT_EQ(LUA_ERRRUN, res);

        printf("Err: %s\n", lua_tostring(L, -1));
        lua_pop(L, 1);
    }

    ASSERT_EQ(top, lua_gettop(L));
}

static void RandomString(char* s, int max_len)
{
    int n = rand() % max_len + 1;
    for (int i = 0; i < n; ++i)
    {
        (*s++) = (char)(rand() % 256);
    }
    *s = '\0';
}

#if defined(__GNUC__)
#define NO_INLINE __attribute__ ((noinline))
#elif defined(_MSC_VER)
#define NO_INLINE __declspec(noinline)
#else
#error "Unsupported compiler: cannot specify 'noinline'."
#endif

#undef NO_INLINE

TEST_F(LuaTableTest, Stress)
{
    for (int iter = 0; iter < 100; ++iter)
    {
        for (int buf_size = 0; buf_size < 256; ++buf_size)
        {
            int n = rand() % 15 + 1;

            lua_newtable(L);
            for (int i = 0; i < n; ++i)
            {
                int key_type = rand() % 2;
                if (key_type == 0)
                {
                    char key[12];
                    RandomString(key, 11);
                    lua_pushstring(L, key);
                }
                else if (key_type == 1)
                {
                    lua_pushnumber(L, rand() % (n + 1));
                }
                int value_type = rand() % 3;
                if (value_type == 0)
                {
                    lua_pushboolean(L, 1);
                }
                else if (value_type == 1)
                {
                    lua_pushnumber(L, 123);
                }
                else if (value_type == 2)
                {
                    char value[16];
                    RandomString(value, 15);
                    lua_pushstring(L, value);
                }

                lua_settable(L, -3);
            }

            // Add eight to ensure there is room for the header too.
            char* buf;
            dmMemory::AlignedMalloc((void**)&buf, 16, 8 + buf_size + 4); // add 4 extra at end for GUARD BYTES
            buf[8 + buf_size + 0] = 0xBA;
            buf[8 + buf_size + 1] = 0xAD;
            buf[8 + buf_size + 2] = 0xF0;
            buf[8 + buf_size + 3] = 0x0D;

            int result = PCallCheckTable(L, buf, buf_size, -1, false);

            if (result == 0) {
              dmScript::PushTable(L, buf, buf_size);
              lua_pop(L, 1);
            }

            uint8_t a = (uint8_t)0xBA;
            uint8_t b = (uint8_t)0xAD;
            uint8_t c = (uint8_t)0xF0;
            uint8_t d = (uint8_t)0x0D;
            uint8_t ra = (uint8_t)buf[8 + buf_size + 0];
            uint8_t rb = (uint8_t)buf[8 + buf_size + 1];
            uint8_t rc = (uint8_t)buf[8 + buf_size + 2];
            uint8_t rd = (uint8_t)buf[8 + buf_size + 3];

            if (a != ra || b != rb || c != rc || d != rd)
            {
                PCallCheckTable(L, buf, buf_size, -1, true);
            }

            ASSERT_EQ(a, ra);
            ASSERT_EQ(b, rb);
            ASSERT_EQ(c, rc);
            ASSERT_EQ(d, rd);

            lua_pop(L, 1);
            dmMemory::AlignedFree(buf);
        }
    }
}

extern "C" void dmExportedSymbols();

int main(int argc, char **argv)
{
    dmExportedSymbols();
    TestMainPlatformInit();
    jc_test_init(&argc, argv);
    return jc_test_run_all();
}
