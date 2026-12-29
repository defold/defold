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
#include "script_hash.h"
#include "script_private.h"
#include "test_script.h"

#include <testmain/testmain.h>
#include <dlib/dstrings.h>
#include <dlib/hash.h>
#include <dlib/log.h>

class ScriptHashTest : public dmScriptTest::ScriptTest
{
};

TEST_F(ScriptHashTest, TestHash)
{
    int top = lua_gettop(L);

    char hash_hex[64];
    const char* s = "test_value";
    dmhash_t hash = dmHashString64(s);
    dmSnPrintf(hash_hex, sizeof(hash_hex), "%016llx", (unsigned long long)hash);
    dmScript::PushHash(L, hash);
    ASSERT_EQ(hash, dmScript::CheckHash(L, -1));
    lua_pop(L, 1);

    ASSERT_EQ(top, lua_gettop(L));

    ASSERT_TRUE(RunFile(L, "test_hash.luac"));

    lua_getglobal(L, "functions");
    ASSERT_EQ(LUA_TTABLE, lua_type(L, -1));
    lua_getfield(L, -1, "test_hash");
    ASSERT_EQ(LUA_TFUNCTION, lua_type(L, -1));
    dmScript::PushHash(L, hash);
    lua_pushstring(L, hash_hex);
    int result = dmScript::PCall(L, 2, LUA_MULTRET);
    if (result == LUA_ERRRUN)
    {
        ASSERT_TRUE(false);
    }
    else
    {
        ASSERT_EQ(0, result);
    }
    lua_pop(L, 1);

    dmScript::PushHash(L, dmHashString64("test"));
    ASSERT_TRUE(dmScript::IsHash(L, -1));
    lua_pop(L, 1);
    ASSERT_FALSE(dmScript::IsHash(L, -1));

    ASSERT_EQ(top, lua_gettop(L));
}

TEST_F(ScriptHashTest, TestHashUnknown)
{
    int top = lua_gettop(L);
    (void)top;

    dmHashEnableReverseHash(false);

    dmhash_t hash = 1234;
    dmScript::PushHash(L, hash);
    lua_setglobal(L, "test_hash");
    const char* script =
        "test_fail = false\n"
        "local function test(s, expected)\n"
        "   if s ~= expected then\n"
        "       print('Expected: \"' .. expected .. '\"')"
        "       print(' but got: \"' .. s .. '\"')"
        "       test_fail = true\n"
        "   end\n"
        "end\n"
        // string .. tostring(hash)
        "test('concat: ' .. tostring(test_hash), 'concat: hash: [<unknown:1234>]')\n"
        // string .. hash
        "test('concat: ' .. test_hash,           'concat: [<unknown:1234>]')\n"
        // hash .. string
        "test(test_hash .. ' :concat',           '[<unknown:1234>] :concat')\n"
        // hash .. hash
        "test(test_hash .. test_hash,            '[<unknown:1234>][<unknown:1234>]')\n";
    ASSERT_TRUE(RunString(L, script));

    lua_getglobal(L, "test_fail");
    bool test_fail = (bool)lua_toboolean(L, -1);
    lua_pop(L, 1);
    ASSERT_FALSE(test_fail);

    ASSERT_EQ(top, lua_gettop(L));
}

TEST_F(ScriptHashTest, TestHashGcDoesNotEraseLiveHashInstance)
{
    int top = lua_gettop(L);

    dmhash_t hash = dmHashString64("/collection112/collisionobject");

    dmScript::PushHash(L, hash);
    void* live_hash = lua_touserdata(L, -1);
    lua_setglobal(L, "live_hash");

    lua_getglobal(L, "live_hash");
    ASSERT_TRUE(lua_getmetatable(L, -1));

    dmhash_t* stale_hash = (dmhash_t*)lua_newuserdata(L, sizeof(dmhash_t));
    *stale_hash = hash;
    lua_pushvalue(L, -2);
    lua_setmetatable(L, -2);

    lua_getfield(L, -2, "__gc");
    lua_pushvalue(L, -2);
    ASSERT_EQ(0, lua_pcall(L, 1, 0, 0));

    lua_pushnil(L);
    lua_setmetatable(L, -2);
    lua_pop(L, 3);

    dmScript::PushHash(L, hash);
    ASSERT_EQ(live_hash, lua_touserdata(L, -1));
    lua_pop(L, 1);

    lua_pushnil(L);
    lua_setglobal(L, "live_hash");

    ASSERT_EQ(top, lua_gettop(L));
}


// A released hash keeps its Lua identity while held, and releasing it twice cannot unpin a reused strong slot.
TEST_F(ScriptHashTest, TestReleasedHashKeepsLuaIdentity)
{
    int top = lua_gettop(L);
    dmhash_t hash = dmHashString64("released-hash");
    dmhash_t other_hash = dmHashString64("other-hash");

    dmScript::PushHash(L, hash);
    lua_setglobal(L, "held_hash");
    dmScript::ReleaseHash(L, hash);
    dmScript::PushHash(L, other_hash);
    lua_setglobal(L, "other_hash");
    dmScript::ReleaseHash(L, hash);

    const char* script =
        "local reloaded = hash('released-hash')\n"
        "assert(rawequal(reloaded, held_hash))\n"
        "local weak = setmetatable({held_hash, other_hash}, {__mode = 'v'})\n"
        "held_hash, other_hash, reloaded = nil, nil, nil\n"
        "collectgarbage('collect')\n"
        "collectgarbage('collect')\n"
        "assert(weak[1] == nil and weak[2] ~= nil)\n";
    ASSERT_TRUE(RunString(L, script));
    dmScript::ReleaseHash(L, other_hash);

    ASSERT_EQ(top, lua_gettop(L));
}

// A weakly cached hash held by Lua must keep its identity across pool growth and release its slot after GC.
TEST_F(ScriptHashTest, ReleasedHashSurvivesCacheGrowth)
{
    const uint32_t count = 4096;
    const dmhash_t first = dmHashString64("held-across-growth");
    const uint32_t slots = m_Context->m_HashWeakSlots.Size();
    dmScript::PushHash(L, first);
    dmScript::ReleaseHash(L, first);

    for (uint32_t i = 1; i < count; ++i)
    {
        dmScript::PushHash(L, first + i);
        lua_pop(L, 1);
    }

    ASSERT_EQ(slots + count, m_Context->m_HashWeakSlots.Size());
    dmScript::PushHash(L, first);
    ASSERT_TRUE(lua_rawequal(L, -1, -2));
    lua_pop(L, 2);

    for (uint32_t i = 1; i < count; ++i)
    {
        dmScript::ReleaseHash(L, first + i);
    }

    lua_gc(L, LUA_GCCOLLECT, 0);
    lua_gc(L, LUA_GCCOLLECT, 0);
    ASSERT_EQ(slots, m_Context->m_HashWeakSlots.Size());
}

static int PushHashInFinalizer(lua_State* L)
{
    dmScript::PushHash(L, dmHashString64("reentrant-hash"));
    lua_rawseti(L, lua_upvalueindex(1), 1);
    return 0;
}

// Interleaved hash creation must return one userdata and release its weak slot after collection.
TEST_F(ScriptHashTest, HashCreatedInFinalizer)
{
    lua_gc(L, LUA_GCCOLLECT, 0);
    uint32_t slots = m_Context->m_HashWeakSlots.Size();
    lua_gc(L, LUA_GCSTOP, 0);
    lua_newtable(L); // Holds the hash returned to the finalizer.
    lua_newuserdata(L, 0);
    lua_newtable(L);
    lua_pushvalue(L, -3);
    lua_pushcclosure(L, PushHashInFinalizer, 1);
    lua_setfield(L, -2, "__gc");
    lua_setmetatable(L, -2);
    lua_pop(L, 1);

    // Let the next userdata allocation run the pending collection in one step.
    int step_mul = lua_gc(L, LUA_GCSETSTEPMUL, 0);
    lua_gc(L, LUA_GCRESTART, 0);
    dmhash_t hash = dmHashString64("reentrant-hash");
    dmScript::PushHash(L, hash);
    lua_rawgeti(L, -2, 1);
    EXPECT_TRUE(dmScript::IsHash(L, -1));
    EXPECT_TRUE(lua_rawequal(L, -1, -2));
    lua_pop(L, 3);

    lua_gc(L, LUA_GCSETSTEPMUL, step_mul);
    dmScript::ReleaseHash(L, hash);
    lua_gc(L, LUA_GCCOLLECT, 0);
    lua_gc(L, LUA_GCCOLLECT, 0);
    EXPECT_EQ(slots, m_Context->m_HashWeakSlots.Size());

    // Neither allocation should leave a hash pinned in the context's strong reference table.
    lua_rawgeti(L, LUA_REGISTRYINDEX, m_Context->m_ContextTableRef);
    lua_pushnil(L);
    while (lua_next(L, -2))
    {
        const dmhash_t* held = dmScript::ToHash(L, -1);
        EXPECT_FALSE(held && *held == hash);
        lua_pop(L, 1);
    }

    lua_pop(L, 1);
}

TEST_F(ScriptHashTest, TestGetStringFromHashOrString)
{
    int top = lua_gettop(L);
    (void)top;

    dmHashEnableReverseHash(true);

    dmhash_t hash = dmHashString64("Hello");
    dmScript::PushHash(L, hash);

    char buffer[128];
    const char* s;

    s = dmScript::GetStringFromHashOrString(L, -1, buffer, sizeof(buffer));
    ASSERT_NE(0U, (uintptr_t)s);
    ASSERT_TRUE(strcmp("Hello", s) == 0);

    dmHashEnableReverseHash(false);

    s = dmScript::GetStringFromHashOrString(L, -1, buffer, sizeof(buffer));
    ASSERT_NE(0U, (uintptr_t)s);
    ASSERT_STREQ("<unknown:8244253450232885714>", s);

    lua_pop(L, 1);
    lua_pushstring(L, "Lua Hello");

    s = dmScript::GetStringFromHashOrString(L, -1, buffer, sizeof(buffer));
    ASSERT_NE(0U, (uintptr_t)s);
    ASSERT_STREQ("Lua Hello", s);

    lua_pop(L, 1);
    lua_pushnumber(L, 42.0);

    s = dmScript::GetStringFromHashOrString(L, -1, buffer, sizeof(buffer));
    ASSERT_NE(0U, (uintptr_t)s);
    ASSERT_STREQ("<unknown type>", s);

    lua_pop(L, 1);
    ASSERT_EQ(top, lua_gettop(L));
}

TEST_F(ScriptHashTest, TestHashTString) // def2821 - Making sure that the strings before/after the fix get hashed the same
{
    lua_pushstring(L, "Hello World!");
    const char* str = lua_tostring(L, -1);

    dmhash_t hash_tostring = dmHashString64(str);

    size_t len = 0;
    str = lua_tolstring(L, -1, &len);
    dmhash_t hash_tolstring = dmHashBuffer64(str, len);

    ASSERT_EQ(strlen(str), len);
    ASSERT_EQ(hash_tostring, hash_tolstring);
}

extern "C" void dmExportedSymbols();

int main(int argc, char **argv)
{
    dmExportedSymbols();
    TestMainPlatformInit();
    jc_test_init(&argc, argv);
    return jc_test_run_all();
}
