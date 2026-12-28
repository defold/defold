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
#include "test_script.h"
#include "test_script_private.h"

#include <testmain/testmain.h>
#include <dlib/dalloca.h>
#include <dlib/hash.h>
#include <dlib/log.h>
#include <dlib/memprofile.h>

#include <string.h>
#include <setjmp.h>

#if defined(DM_SANITIZE_ADDRESS) && defined(ANDROID)
#include <sanitizer/asan_interface.h>
#endif

class ScriptTestLua : public dmScriptTest::ScriptTest
{
};

#if defined(DM_MEMORY_SCOPES)
// Lua owns its state and userdata even inside a resource scope. GC and close must release both.
TEST(ScriptLuaMemory, HeapLifetime)
{
    using namespace dmMemProfile;
    const HScope lua_heap = RegisterScope(RegisterScope(0, "Lua"), "Heap");
    const HScope resource = RegisterScope(0, "Resource");
    ScopeStats before[MAX_SCOPES], created[MAX_SCOPES], live[MAX_SCOPES], collected[MAX_SCOPES], closed[MAX_SCOPES];
    ASSERT_TRUE(AreScopesEnabled());
    GetScopeStats(before);
    dmScript::ContextParams params = {};
    dmScript::HContext context = dmScript::NewContext(params);
    lua_State* L = dmScript::GetLuaState(context);
    GetScopeStats(created);

    const size_t size = 64 * 1024;
    {
        DM_MEMORY_SCOPE("Resource");
        lua_newuserdata(L, size);
        GetScopeStats(live);
    }
    lua_pop(L, 1);
    lua_gc(L, LUA_GCCOLLECT, 0);
    GetScopeStats(collected);
    dmScript::DeleteContext(context);
    GetScopeStats(closed);

    ASSERT_GT(created[lua_heap].m_LiveBytes, before[lua_heap].m_LiveBytes);
    ASSERT_GE(live[lua_heap].m_LiveBytes, created[lua_heap].m_LiveBytes + size);
    ASSERT_EQ(created[resource].m_TotalCount, live[resource].m_TotalCount);
    ASSERT_GE(live[lua_heap].m_LiveBytes, collected[lua_heap].m_LiveBytes + size);
    ASSERT_EQ(before[lua_heap].m_LiveBytes, closed[lua_heap].m_LiveBytes);
    ASSERT_EQ(before[lua_heap].m_LiveCount, closed[lua_heap].m_LiveCount);
}

// Check requested bytes against the VM and keep other states alive when a state closes.
TEST(ScriptLuaMemory, MultipleHeaps)
{
    using namespace dmMemProfile;
    const HScope lua_heap = RegisterScope(RegisterScope(0, "Lua"), "Heap");
    ScopeStats before[MAX_SCOPES], both[MAX_SCOPES], remaining[MAX_SCOPES], closed[MAX_SCOPES];
    ASSERT_TRUE(AreScopesEnabled());
    GetScopeStats(before);
    dmScript::ContextParams params = {};
    dmScript::HContext first = dmScript::NewContext(params);
    dmScript::HContext second = dmScript::NewContext(params);
    lua_State* a = dmScript::GetLuaState(first);
    lua_State* b = dmScript::GetLuaState(second);
    lua_newuserdata(a, 1024);
    lua_newuserdata(b, 8192);
    uint64_t first_bytes = (uint64_t)lua_gc(a, LUA_GCCOUNT, 0) * 1024 + lua_gc(a, LUA_GCCOUNTB, 0);
    uint64_t second_bytes = (uint64_t)lua_gc(b, LUA_GCCOUNT, 0) * 1024 + lua_gc(b, LUA_GCCOUNTB, 0);
    GetScopeStats(both);
    dmScript::DeleteContext(first);
    GetScopeStats(remaining);
    dmScript::DeleteContext(second);
    GetScopeStats(closed);

    ASSERT_EQ(first_bytes + second_bytes, both[lua_heap].m_LiveBytes - before[lua_heap].m_LiveBytes);
    ASSERT_EQ(second_bytes, remaining[lua_heap].m_LiveBytes - before[lua_heap].m_LiveBytes);
    ASSERT_EQ(before[lua_heap].m_LiveBytes, closed[lua_heap].m_LiveBytes);
    ASSERT_EQ(before[lua_heap].m_LiveCount, closed[lua_heap].m_LiveCount);
    // FinalizeSys can intern a registry key while closing a state. Those
    // allocations belong in the cumulative total even after the heap is gone.
    ASSERT_GE(remaining[lua_heap].m_TotalBytes, both[lua_heap].m_TotalBytes);
    ASSERT_GE(closed[lua_heap].m_TotalBytes, remaining[lua_heap].m_TotalBytes);
}

// Grow and shrink one block through the actual Lua allocator without adding entries to the native heap.
TEST_F(ScriptTestLua, AllocatorResizes)
{
    using namespace dmMemProfile;
    const HScope lua_heap = RegisterScope(RegisterScope(0, "Lua"), "Heap");
    void* data;
    lua_Alloc allocate = lua_getallocf(L, &data);
    const HScope resource = RegisterScope(0, "Resource");
    ScopeStats before[MAX_SCOPES], live[MAX_SCOPES], after[MAX_SCOPES];
    ASSERT_TRUE(AreScopesEnabled());
    GetScopeStats(before);
    {
        DM_MEMORY_SCOPE("Resource");
        void* ptr = allocate(data, 0, 0, 75);
        ASSERT_NE((void*)0, ptr);
        ptr = allocate(data, ptr, 75, 1207);
        ASSERT_NE((void*)0, ptr);
        // LuaJIT rejects oversized growth before touching the original block.
        ASSERT_EQ((void*)0, allocate(data, ptr, 1207, SIZE_MAX));
        ptr = allocate(data, ptr, 1207, 42);
        ASSERT_NE((void*)0, ptr);
        GetScopeStats(live);
        ASSERT_EQ((void*)0, allocate(data, ptr, 42, 0));
    }
    GetScopeStats(after);
    ASSERT_EQ(42U, live[lua_heap].m_LiveBytes - before[lua_heap].m_LiveBytes);
    ASSERT_EQ(1U, live[lua_heap].m_LiveCount - before[lua_heap].m_LiveCount);
    ASSERT_EQ(3U, live[lua_heap].m_TotalCount - before[lua_heap].m_TotalCount);
    ASSERT_EQ(75U + 1207U + 42U, live[lua_heap].m_TotalBytes - before[lua_heap].m_TotalBytes);
    ASSERT_GE(live[lua_heap].m_PeakBytes, before[lua_heap].m_LiveBytes + 1207U);
    ASSERT_EQ(before[lua_heap].m_LiveBytes, after[lua_heap].m_LiveBytes);
    ASSERT_EQ(before[lua_heap].m_LiveCount, after[lua_heap].m_LiveCount);
    ASSERT_EQ(before[resource].m_TotalCount, after[resource].m_TotalCount);
}
#endif

static const char* RemoveTableAddresses(char* str)
{
    char* read_ptr = str;
    char* write_ptr = str;
    const char* address_prefix = " --[[";
    size_t address_prefix_length = strlen(address_prefix);
    char* addr_ptr = strstr(str, address_prefix);
    while (addr_ptr != 0x0)
    {
        uintptr_t offset = addr_ptr - read_ptr;
        size_t copy_length = offset + address_prefix_length;
        while (copy_length --)
        {
            *write_ptr++ = *read_ptr++;
        }
        char* address_end = strstr(read_ptr, "]]");
        if (address_end && (address_end - read_ptr) <= 18)
        {
            // Only skip if it was actually short enough to be an address
            read_ptr = address_end;
        }
        addr_ptr = strstr(read_ptr, address_prefix);
    }
    while (*read_ptr)
    {
        *write_ptr++ = *read_ptr++;
    }
    *write_ptr = 0;
    return str;
}

TEST_F(ScriptTestLua, TestPrint)
{
    int top = lua_gettop(L);
    ASSERT_TRUE(RunString(L, "print(\"test print\")"));
    ASSERT_TRUE(RunString(L, "print(\"test\", \"multiple\")"));

    char* log = GetLog();
    (void)log;

    ASSERT_EQ(top, lua_gettop(L));
#if defined(DM_NO_HTTP_CACHE)
    ASSERT_STREQ("WARNING:SCRIPT: Http cache disabled\nDEBUG:SCRIPT: test print\nDEBUG:SCRIPT: test\tmultiple\n", log);
#else
    ASSERT_STREQ("DEBUG:SCRIPT: test print\nDEBUG:SCRIPT: test\tmultiple\n", log);
#endif
}

TEST_F(ScriptTestLua, TestPPrint)
{
    int top = lua_gettop(L);
    ASSERT_TRUE(RunFile(L, "test_script_lua.luac"));
    ASSERT_EQ(top, lua_gettop(L));

    const char* log = GetLog();
    const char* result = RemoveTableAddresses(GetLog());

#if defined(DM_NO_HTTP_CACHE)
    ASSERT_EQ(result, strstr(result, "WARNING:SCRIPT: Http cache disabled\nDEBUG:SCRIPT: testing pprint\n"));
#else
    ASSERT_EQ(result, strstr(result, "DEBUG:SCRIPT: testing pprint\n"));
#endif
    ASSERT_NE((const char*)0, strstr(result, "{ --[[]]"));
    ASSERT_NE((const char*)0, strstr(result, "      m = vmath.matrix4(1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1)"));
    ASSERT_NE((const char*)0, strstr(result, "  3 = { } --[[]]"));
    const char* s = strstr(result, "  2 = \"hello\"");
    ASSERT_NE((const char*)0, s);
    ASSERT_NE((const char*)0, strstr(s, "      m = vmath.matrix4(1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1)"));
    ASSERT_NE((const char*)0, strstr(s, "      q = vmath.quat(0, 0, 0, 1)"));
    ASSERT_NE((const char*)0, strstr(s, "      n = vmath.vector3(0, 0, 0)"));
    ASSERT_NE((const char*)0, strstr(result, "DEBUG:SCRIPT: 5"));
}


TEST_F(ScriptTestLua, TestCircularRefPPrint)
{
    int top = lua_gettop(L);
    ASSERT_TRUE(RunFile(L, "test_circular_ref_pprint.luac"));
    ASSERT_EQ(top, lua_gettop(L));

    const char* result = RemoveTableAddresses(GetLog());
#if defined(DM_NO_HTTP_CACHE)
    ASSERT_EQ(result, strstr(result, "WARNING:SCRIPT: Http cache disabled\nDEBUG:SCRIPT: testing pprint with circular ref\n"));
#else
    ASSERT_EQ(result, strstr(result, "DEBUG:SCRIPT: testing pprint with circular ref\n"));
#endif
    ASSERT_NE((const char*)0, strstr(result, "DEBUG:SCRIPT: \n"));
    ASSERT_NE((const char*)0, strstr(result, "{ --[[]]"));
    ASSERT_NE((const char*)0, strstr(result, "  foo = \"an old man was telling stories of circular references.\""));
    ASSERT_NE((const char*)0, strstr(result, "  gnu = { --[[]]"));
    ASSERT_NE((const char*)0, strstr(result, "    gnat = { ... } --[[]]"));
    ASSERT_NE((const char*)0, strstr(result, "    bar = \"It was a dark and stormy night,\""));
    ASSERT_NE((const char*)0, strstr(result, "  }"));
    ASSERT_NE((const char*)0, strstr(result, "}"));
}


TEST_F(ScriptTestLua, TestLuaCallstack)
{
    int top = lua_gettop(L);
    ASSERT_TRUE(RunFile(L, "test_lua_callstack.luac"));

    // Retrieve and run callback from c func
    lua_getglobal(L, "do_crash");
    luaL_checktype(L, -1, LUA_TFUNCTION);
    int ret = dmScript::PCall(L, 0, LUA_MULTRET);

    // A deep call stack must preserve the original runtime-error result instead
    // of turning it into an error raised by the native traceback handler.
    ASSERT_EQ(LUA_ERRRUN, ret);
    ASSERT_EQ(top, lua_gettop(L));

    // Verify that the existing call-stack fixture still logs the original error,
    // a traceback, and the marker that replaces its elided middle frames.
    const char* log = GetLog();
    ASSERT_NE((const char*)0, strstr(log, "attempt to index global 'testmodule'"));
    ASSERT_NE((const char*)0, strstr(log, "stack traceback:"));
    ASSERT_NE((const char*)0, strstr(log, "  ...\n"));
}

TEST_F(ScriptTestLua, TestPPrintTruncate)
{
    int top = lua_gettop(L);
    ASSERT_TRUE(RunFile(L, "test_pprint_truncate.luac"));
    ASSERT_EQ(top, lua_gettop(L));
    const char* log = GetLog();
    const char* truncate_message_addr = strstr(log, "...\n[Output truncated]\n");
    ASSERT_NE((const char*)0x0, truncate_message_addr);
    truncate_message_addr += 23;
    ASSERT_EQ(0, *truncate_message_addr);
}

TEST_F(ScriptTestLua, TestRandom)
{
    int top = lua_gettop(L);
    ASSERT_TRUE(RunString(L, "math.randomseed(123)"));
    ASSERT_TRUE(RunString(L, "assert(math.random(0,100) == 58)"));
    ASSERT_TRUE(RunString(L, "assert(math.random(0,100) == 71)"));
    ASSERT_TRUE(RunString(L, "assert(math.abs(math.random() - 0.39990234375) < 0.0000001)"));

    // https://github.com/defold/defold/issues/3753
    const char *sum_random_numbers =
        "local sum = 0\n"
        "local count = 1000\n"
        "for i=1,count do\n"
        "    math.randomseed(i)\n"
        "    sum = sum + math.random(1, 10)\n"
        "end\n"
        "assert(math.floor(sum/count) == 5)\n";
    ASSERT_TRUE(RunString(L, sum_random_numbers));

    ASSERT_EQ(top, lua_gettop(L));
}

// Coroutines share their context's sequence, while a second context seeds and advances independently.
TEST_F(ScriptTestLua, RandomSeedPerContext)
{
    ASSERT_TRUE(RunString(L, "assert(rawget(_G, '__random_seed') == nil)\n"
                          "coroutine.wrap(function() math.randomseed(123) end)()\n"
                          "assert(math.random(0, 100) == 58)"));

    dmScript::ContextParams params = {};
    dmScript::HContext other = dmScript::NewContext(params);
    dmScript::Initialize(other);
    EXPECT_TRUE(RunString(dmScript::GetLuaState(other), "math.randomseed(123)"));
    EXPECT_TRUE(RunString(L, "assert(math.random(0, 100) == 71)"));
    EXPECT_TRUE(RunString(dmScript::GetLuaState(other), "assert(math.random(0, 100) == 58)"));
    dmScript::Finalize(other);
    dmScript::DeleteContext(other);

    ASSERT_TRUE(RunString(L, "assert(math.random() == 0.39990234375)"));
}

static int LuaCallCallback(lua_State* L)
{
    luaL_checktype(L, -1, LUA_TFUNCTION);
    lua_pushvalue(L, 1);
    lua_setglobal(L, "_callback");
    lua_pushlightuserdata(L, L);
    lua_setglobal(L, "_state");
    return 0;
}

/*
 * This test mimicks how callbacks are handled in extensions, with respect to coroutine safety
 */
TEST_F(ScriptTestLua, TestCoroutineCallback)
{
    int top = lua_gettop(L);
    // Setup test function
    lua_pushcfunction(L, LuaCallCallback);
    lua_setglobal(L, "call_callback");
    // Run script
    ASSERT_TRUE(RunFile(L, "test_script_coroutine.luac"));
    // Retrieve lua state from c func
    lua_getglobal(L, "_state");
    lua_State* state = (lua_State*)lua_touserdata(L, -1);
    lua_pop(L, 1);
    // Retrieve and run callback from c func
    lua_getglobal(L, "_callback");
    luaL_checktype(L, -1, LUA_TFUNCTION);
    int ret = dmScript::PCall(dmScript::GetMainThread(state), 0, LUA_MULTRET);
    ASSERT_EQ(0, ret);

    // Retrieve coroutine
    lua_getglobal(L, "global_co");
    int status = lua_status(lua_tothread(L, -1));
    lua_pop(L, 1);
    ASSERT_NE(LUA_YIELD, status);

    ASSERT_EQ(top, lua_gettop(L));
}

struct TestDummy {
    uint32_t        m_Dummy;
    dmMessage::URL  m_URL;
    int             m_InstanceReference;
    int             m_ContextTableReference;
    uint32_t        m_UniqueScriptId;
};

static int TestGetURL(lua_State* L) {
    TestDummy* dummy = (TestDummy*)lua_touserdata(L, 1);
    dmScript::PushURL(L, dummy->m_URL);
    return 1;
}

static int TestGetUserData(lua_State* L) {
    TestDummy* dummy = (TestDummy*)lua_touserdata(L, 1);
    lua_pushlightuserdata(L, (void*)(uintptr_t)dummy->m_Dummy);
    return 1;
}

static int TestResolvePath(lua_State* L) {
    dmScript::PushHash(L, dmHashString64(luaL_checkstring(L, 2)));
    return 1;
}

static int TestIsValid(lua_State* L)
{
    TestDummy* dummy = (TestDummy*)lua_touserdata(L, 1);
    lua_pushboolean(L, dummy != 0x0 && dummy->m_Dummy != 0);
    return 1;
}

static int TestGetContextTableRef(lua_State* L)
{
    const int self_index = 1;

    int top = lua_gettop(L);

    TestDummy* i = (TestDummy*)lua_touserdata(L, self_index);
    lua_pushnumber(L, i ? i->m_ContextTableReference : LUA_NOREF);

    assert(top + 1 == lua_gettop(L));

    return 1;
}

static int TestScriptGetUniqueScriptId(lua_State* L)
{
    TestDummy* inst = (TestDummy*)lua_touserdata(L, 1);
    lua_pushinteger(L, (lua_Integer)inst->m_UniqueScriptId);
    return 1;
}

static int TestToString(lua_State* L)
{
    lua_pushstring(L, "TestDummy");
    return 1;
}

static const luaL_reg Test_methods[] =
{
    {0,0}
};

static const luaL_reg Test_meta[] =
{
    {dmScript::META_TABLE_GET_URL,                  TestGetURL},
    {dmScript::META_TABLE_GET_USER_DATA,            TestGetUserData},
    {dmScript::META_TABLE_RESOLVE_PATH,             TestResolvePath},
    {dmScript::META_TABLE_IS_VALID,                 TestIsValid},
    {dmScript::META_GET_INSTANCE_CONTEXT_TABLE_REF, TestGetContextTableRef},
    {dmScript::META_GET_UNIQUE_SCRIPT_ID,           TestScriptGetUniqueScriptId},
    {"__tostring",                                  TestToString},
    {0, 0}
};

#define ASSERT_EQ_URL(exp, act)\
    ASSERT_EQ(exp.m_Socket, act.m_Socket);\
    ASSERT_EQ(exp.m_Path, act.m_Path);\
    ASSERT_EQ(exp.m_Fragment, act.m_Fragment);\

#define ASSERT_NE_URL(exp, act)\
    ASSERT_NE(exp.m_Socket, act.m_Socket);\
    ASSERT_NE(exp.m_Path, act.m_Path);\
    ASSERT_NE(exp.m_Fragment, act.m_Fragment);\

TEST_F(ScriptTestLua, TestUserType) {
    const char* type_name = "TestType";
    uint32_t type_hash = dmScript::RegisterUserType(L, type_name, Test_methods, Test_meta);

    // Create an instance
    TestDummy* dummy = (TestDummy*)lua_newuserdata(L, sizeof(TestDummy));
    dummy->m_Dummy = 1;
    // dummy URL value
    memset(&dummy->m_URL, 0xABCD, sizeof(dmMessage::URL));
    luaL_getmetatable(L, type_name);
    lua_setmetatable(L, -2);
    dummy->m_InstanceReference = dmScript::Ref(L, LUA_REGISTRYINDEX);
    lua_newtable(L);
    dummy->m_ContextTableReference = dmScript::Ref(L, LUA_REGISTRYINDEX);
    dummy->m_UniqueScriptId = dmScript::GenerateUniqueScriptId();
    // Invalid
    ASSERT_FALSE(dmScript::IsInstanceValid(L));

    // Set as current instance
    lua_rawgeti(L, LUA_REGISTRYINDEX, dummy->m_InstanceReference);
    dmScript::SetInstance(L);

    // Valid
    ASSERT_TRUE(dmScript::IsInstanceValid(L));

    // GetURL
    dmMessage::URL url;
    dmMessage::ResetURL(&url);
    ASSERT_NE_URL(dummy->m_URL, url);
    dmScript::GetURL(L, &url);
    ASSERT_EQ_URL(dummy->m_URL, url);

    // GetUserData
    uintptr_t user_data;
    ASSERT_FALSE(dmScript::GetUserData(L, &user_data, dmHashString32("incorrect_type")));
    ASSERT_TRUE(dmScript::GetUserData(L, &user_data, type_hash));
    ASSERT_EQ(dummy->m_Dummy, user_data);

    // ResolvePath
    dmMessage::ResetURL(&url);
    dmMessage::Result result = dmScript::ResolveURL(L, "test_path", &url, &dummy->m_URL);
    ASSERT_EQ(dmMessage::RESULT_OK, result);
    ASSERT_EQ(dmHashString64("test_path"), url.m_Path);

    dmMessage::HSocket socket = 0;
    result = dmMessage::NewSocket("default", &socket);
    ASSERT_EQ(dmMessage::RESULT_OK, result);

    dmMessage::ResetURL(&url);
    result = dmScript::ResolveURL(L, "default:/foo#bar", &url, &dummy->m_URL);

    ASSERT_EQ(dmMessage::RESULT_OK, result);
    ASSERT_STREQ("default", dmMessage::GetSocketName(url.m_Socket));
    ASSERT_EQ(dmHashString64("/foo"), url.m_Path);
    ASSERT_EQ(dmHashString64("bar"), url.m_Fragment);

    result = dmMessage::DeleteSocket(socket);
    ASSERT_EQ(dmMessage::RESULT_OK, result);

    lua_pushstring(L, "__context_value_4711_");
    lua_pushnumber(L, 4711);
    ASSERT_TRUE(dmScript::SetInstanceContextValue(L));

    lua_pushstring(L, "__context_value_666_");
    lua_pushnumber(L, 666);
    ASSERT_TRUE(dmScript::SetInstanceContextValue(L));

    lua_pushstring(L, "__context_value_4711_");
    dmScript::GetInstanceContextValue(L);
    ASSERT_EQ(4711, lua_tonumber(L, -1));
    lua_pop(L, 1);

    lua_pushstring(L, "__context_value_666_");
    dmScript::GetInstanceContextValue(L);
    ASSERT_EQ(666, lua_tonumber(L, -1));
    lua_pop(L, 1);

    lua_pushstring(L, "__context_value_invalid_");
    dmScript::GetInstanceContextValue(L);
    ASSERT_TRUE(lua_isnil(L, -1));
    lua_pop(L, 1);

    dmScript::Unref(L, LUA_REGISTRYINDEX, dummy->m_ContextTableReference);
    dummy->m_ContextTableReference = LUA_NOREF;

    lua_pushstring(L, "__context_value_4711_");
    dmScript::GetInstanceContextValue(L);
    ASSERT_TRUE(lua_isnil(L, -1));
    lua_pop(L, 1);

    // Destruction
    dmScript::Unref(L, LUA_REGISTRYINDEX, dummy->m_InstanceReference);
    memset(dummy, 0, sizeof(TestDummy));

    lua_pushnil(L);
    dmScript::SetInstance(L);
    lua_pushstring(L, "__context_value_4711_");
    dmScript::GetInstanceContextValue(L);
    ASSERT_TRUE(lua_isnil(L, -1));
    lua_pop(L, 1);
}

#undef ASSERT_EQ_URL
#undef ASSERT_NE_URL

static int EmptyFunc(lua_State*)
{
    return 0;
}

static int GetLuaMemoryBytes(lua_State* L)
{
    return lua_gc(L, LUA_GCCOUNT, 0) * 1024 + lua_gc(L, LUA_GCCOUNTB, 0);
}

// Successful calls must reuse the cached traceback handler without allocating a closure per call.
TEST_F(ScriptTestLua, PCallDoesNotAllocate)
{
    const int top = lua_gettop(L);
    lua_pushcfunction(L, EmptyFunc);
    lua_pushvalue(L, -1);
    ASSERT_EQ(0, dmScript::PCall(L, 0, 0)); // Warm up the call stack.

    lua_gc(L, LUA_GCSTOP, 0);
    const int before = GetLuaMemoryBytes(L);
    for (int i = 0; i < 128; ++i)
    {
        lua_pushvalue(L, -1);
        EXPECT_EQ(0, dmScript::PCall(L, 0, 0));
    }

    const int after = GetLuaMemoryBytes(L);
    lua_gc(L, LUA_GCRESTART, 0);
    lua_pop(L, 1);

    ASSERT_EQ(top, lua_gettop(L));
    ASSERT_EQ(before, after);
}

static int FailingFunc(lua_State* L) {
    return luaL_error(L, "this function does not work");
}

TEST_F(ScriptTestLua, TestErrorHandler) {

    int top = lua_gettop(L);

    lua_pushcfunction(L, FailingFunc);
    int result = dmScript::PCall(L, 0, LUA_MULTRET);

    ASSERT_EQ(LUA_ERRRUN, result);
    ASSERT_EQ(top, lua_gettop(L));
}

// Verifies that PCall handles errors and preserves the caller's stack before
// Initialize installs the cached traceback handler.
TEST_F(ScriptTestLua, TestErrorHandlerWithoutCachedTraceback)
{
    dmScript::ContextParams params = {};
    dmScript::HContext context = dmScript::NewContext(params);
    lua_State* state = dmScript::GetLuaState(context);
    ASSERT_TRUE(state != 0);

    lua_pushinteger(state, 42);
    lua_pushcfunction(state, FailingFunc);
    EXPECT_EQ(LUA_ERRRUN, dmScript::PCall(state, 0, LUA_MULTRET));
    EXPECT_EQ(1, lua_gettop(state));
    EXPECT_EQ(42, lua_tointeger(state, 1));

    dmScript::DeleteContext(context);
}

// Sharing the cached error handler must preserve both stacks and report the
// failing coroutine's traceback even when the main thread has no Lua frames.
TEST_F(ScriptTestLua, CoroutineErrorWithCachedTraceback)
{
    const int top = lua_gettop(L);
    ASSERT_TRUE(RunString(L, "sys.set_error_handler(function(kind, message, trace) coroutine_trace = trace end)"));

    lua_State* coroutine = lua_newthread(L);
    lua_pushinteger(coroutine, 42);
    const char source[] = "error('coroutine failure')";
    ASSERT_EQ(0, luaL_loadbuffer(coroutine, source, sizeof(source) - 1, "@coroutine_error.lua"));
    ASSERT_EQ(LUA_ERRRUN, dmScript::PCall(coroutine, 0, LUA_MULTRET));
    EXPECT_EQ(1, lua_gettop(coroutine));
    EXPECT_EQ(42, lua_tointeger(coroutine, 1));
    ASSERT_EQ(top + 1, lua_gettop(L));
    EXPECT_EQ(coroutine, lua_tothread(L, -1));
    ASSERT_TRUE(RunString(L, "assert(string.find(coroutine_trace, 'coroutine_error.lua', 1, true))"));
    lua_pop(L, 1);
    EXPECT_EQ(top, lua_gettop(L));
}

static int g_PreUnwindErrorCount;
static bool g_PreUnwindErrorHasLocal;
static bool g_PreUnwindErrorHasOriginalValue;

static void InspectErrorBeforeUnwind(dmScript::HContext context, lua_State* L)
{
    (void)context;
    ++g_PreUnwindErrorCount;
    g_PreUnwindErrorHasOriginalValue = lua_istable(L, 1);
    lua_Debug frame;
    for (int level = 0; lua_getstack(L, level, &frame); ++level)
    {
        for (int local = 1;; ++local)
        {
            const char* name = lua_getlocal(L, &frame, local);
            if (!name)
                break;
            if (strcmp(name, "detail") == 0 && lua_tointeger(L, -1) == 42)
                g_PreUnwindErrorHasLocal = true;
            lua_pop(L, 1);
        }
    }
}

// Checks that the extension error callback ignores caught pcall errors and sees
// the original error table and live detail local before an uncaught error unwinds.
// The protected call must also leave the Lua stack at its original height.
TEST_F(ScriptTestLua, ScriptExtensionErrorBeforeUnwind)
{
    static dmScript::ScriptExtension extension = {};
    extension.OnError = InspectErrorBeforeUnwind;
    dmScript::RegisterScriptExtension(m_Context, &extension);
    g_PreUnwindErrorCount = 0;
    g_PreUnwindErrorHasLocal = false;
    g_PreUnwindErrorHasOriginalValue = false;
    int top = lua_gettop(L);
    ASSERT_EQ(0, luaL_loadstring(L, "assert(not pcall(function() error('caught') end))"));
    ASSERT_EQ(0, dmScript::PCall(L, 0, 0));
    ASSERT_EQ(0, g_PreUnwindErrorCount);
    ASSERT_EQ(0, luaL_loadstring(L, "local detail = 42; error({message='uncaught'}); return detail"));
    ASSERT_EQ(LUA_ERRRUN, dmScript::PCall(L, 0, 0));
    ASSERT_EQ(1, g_PreUnwindErrorCount);
    ASSERT_TRUE(g_PreUnwindErrorHasLocal);
    ASSERT_TRUE(g_PreUnwindErrorHasOriginalValue);
    ASSERT_EQ(top, lua_gettop(L));
}

struct LuaErrorStackRange
{
    uintptr_t m_Begin;
    uintptr_t m_End;
};

static int CheckArgumentWithStackBuffers(lua_State* L)
{
    LuaErrorStackRange* range = (LuaErrorStackRange*)lua_touserdata(L, lua_upvalueindex(1));
    // Dynamic allocations stay on the real stack even with ASAN's fake stack enabled.
    size_t size = 256 + lua_gettop(L) % 2;
    char* first = (char*)dmAlloca(size);
    char* second = (char*)dmAlloca(size);
    memset(first, 0, size);
    memset(second, 0, size);
    range->m_Begin = (uintptr_t)first < (uintptr_t)second ? (uintptr_t)first : (uintptr_t)second;
    range->m_End = ((uintptr_t)first > (uintptr_t)second ? (uintptr_t)first : (uintptr_t)second) + size;
    lua_pushlstring(L, first, size);
    lua_pushlstring(L, second, size);
    // This error originates inside LuaJIT and bypasses our luaL_error wrapper.
    luaL_checktype(L, 1, LUA_TNUMBER);
    return 0;
}

// Verifies that a LuaJIT argument error clears Android ASAN stack poisoning
// after unwinding past temporary stack buffers.
TEST_F(ScriptTestLua, TestArgumentErrorClearsAsanStack)
{
    LuaErrorStackRange range = {};
    lua_pushlightuserdata(L, &range);
    lua_pushcclosure(L, CheckArgumentWithStackBuffers, 1);
    lua_pushboolean(L, 1);
    int result = lua_pcall(L, 1, 0, 0);
#if defined(DM_SANITIZE_ADDRESS) && defined(ANDROID)
    // Verify the stack cleanup provided by our Android unwind wrapper.
    // ASAN automatically poisons the redzones between the stack buffers.
    // Check that unwinding cleared them by reading only sanitizer metadata;
    // the query leaves poisoning unchanged and never accesses discarded objects.
    void* poisoned = __asan_region_is_poisoned((void*)range.m_Begin, range.m_End - range.m_Begin);
#endif
    lua_pop(L, 1);
    ASSERT_EQ(LUA_ERRRUN, result);
#if defined(DM_SANITIZE_ADDRESS) && defined(ANDROID)
    ASSERT_EQ((void*)0, poisoned);
#endif
}

TEST_F(ScriptTestLua, TestStackCheck) {

    DM_LUA_STACK_CHECK(L, 0);
    {
        DM_LUA_STACK_CHECK(L, 1);
        lua_pushnumber(L, 0);
    }
    lua_pop(L, 1);
}

#if !defined(JC_TEST_NO_DEATH_TEST)
static void TestStackCheckAssert(lua_State* L, int expected, int num_stack_vars) {
    DM_LUA_STACK_CHECK(L, expected);

    for (int i = 0; i < num_stack_vars; ++i)
    {
        lua_pushnumber(L, i);
    }
}

TEST_F(ScriptTestLua, TestStackCheckAssert) {
    for (int i = 0; i < 3; ++i )
    {
        int num_stack_vars = i+1;
        ASSERT_DEATH(TestStackCheckAssert(L, i, i+1),"");
        lua_pop(L, num_stack_vars);
    }
}
#endif // JC_TEST_NO_DEATH_TEST

static int TestStackCheckErrorFunc(lua_State* L) {
    DM_LUA_STACK_CHECK(L, 0);
    return DM_LUA_ERROR("this function does not work");
}

TEST_F(ScriptTestLua, TestStackCheckError) {
    lua_pushcfunction(L, TestStackCheckErrorFunc);
    int result = dmScript::PCall(L, 0, LUA_MULTRET);
    ASSERT_EQ(LUA_ERRRUN, result);
}

TEST_F(ScriptTestLua, TestErrorHandlerFunction)
{
    int top = lua_gettop(L);

    const char *install_working =
        "sys.set_error_handler(function(type, error, traceback)\n"
        "    _type = type\n"
        "    _error = error\n"
        "    _traceback = traceback\n"
        "    print(\"type is \" .. _type)\n"
        "end)\n";

    ASSERT_TRUE(RunString(L, install_working));

    lua_pushcfunction(L, FailingFunc);
    int result = dmScript::PCall(L, 0, LUA_MULTRET);
    ASSERT_EQ(LUA_ERRRUN, result);
    ASSERT_EQ(top, lua_gettop(L));

    ASSERT_TRUE(RunString(L, "assert(_type == \"lua\")"));
    ASSERT_TRUE(RunString(L, "assert(_error == \"this function does not work\")"));
    ASSERT_TRUE(RunString(L, "assert(string.len(_traceback) > 15)"));

    // test the path with failing error handler
    const char *install_failing =
        "sys.set_error_handler(function(type, error, traceback)\n"
        "   _G.error(\"Unable to handle error\")\n"
        "end)\n";

    ASSERT_TRUE(RunString(L, install_failing));

    lua_pushcfunction(L, FailingFunc);
    result = dmScript::PCall(L, 0, LUA_MULTRET);
    ASSERT_EQ(LUA_ERRRUN, result);
    ASSERT_EQ(top, lua_gettop(L));
}

// Verifies that an error raised from a deep Lua call stack reaches the registered
// error handler with both its original message and a usable traceback.
TEST_F(ScriptTestLua, TestErrorHandlerWithDeepCallstack)
{
    int top = lua_gettop(L);

    // Capture the values forwarded by PCallInternal after its native traceback
    // handler has processed the error.
    const char* install_error_handler =
        "sys.set_error_handler(function(type, error, traceback)\n"
        "    _type = type\n"
        "    _error = error\n"
        "    _traceback = traceback\n"
        "end)\n";

    ASSERT_TRUE(RunString(L, install_error_handler));

    // Prevent tail-call elimination so all 30 recursive Lua frames remain on
    // the stack when the error is raised. This takes GetLuaTraceback through
    // its middle-frame elision path (LEVELS1 + LEVELS2).
    const char* deep_error =
        "local function f(depth)\n"
        "    if depth == 0 then error('deep error', 0) end\n"
        "    local result = f(depth - 1)\n"
        "    return result\n"
        "end\n"
        "return function() return f(30) end\n";

    // Keep the source name short so this test only exercises deep-stack handling,
    // independently of the traceback buffer size.
    ASSERT_EQ(0, luaL_loadbuffer(L, deep_error, strlen(deep_error), "@x.lua"));
    ASSERT_EQ(0, lua_pcall(L, 0, 1, 0));
    ASSERT_TRUE(lua_isfunction(L, -1));

    // LUA_ERRRUN means the original runtime error survived. LUA_ERRERR here
    // means that BacktraceErrorHandler itself failed while handling the error.
    int result = dmScript::PCall(L, 0, LUA_MULTRET);
    EXPECT_EQ(LUA_ERRRUN, result);
    ASSERT_EQ(top, lua_gettop(L));

    // Use non-fatal checks so one run reports whether either callback argument
    // was lost even when the native error handler returned LUA_ERRERR.
    lua_getglobal(L, "_error");
    int error_type = lua_type(L, -1);
    EXPECT_EQ(LUA_TSTRING, error_type);
    if (error_type == LUA_TSTRING)
        EXPECT_STREQ("deep error", lua_tostring(L, -1));
    lua_pop(L, 1);

    lua_getglobal(L, "_traceback");
    int traceback_type = lua_type(L, -1);
    EXPECT_EQ(LUA_TSTRING, traceback_type);
    if (traceback_type == LUA_TSTRING)
        EXPECT_NE((const char*)0, strstr(lua_tostring(L, -1), "x.lua"));
    lua_pop(L, 1);

    ASSERT_EQ(top, lua_gettop(L));
}

static uint32_t CountCharacter(const char* string, char character)
{
    uint32_t count = 0;
    while (*string != '\0')
    {
        if (*string == character)
            ++count;
        ++string;
    }
    return count;
}

// Verifies that long source paths do not silently remove traceback frames by
// comparing them with an otherwise identical call chain using short paths.
TEST_F(ScriptTestLua, TestErrorHandlerTracebackWithLongPaths)
{
    int top = lua_gettop(L);

    // Build two identical chains from separately named chunks. Only their
    // source-path lengths differ, so both tracebacks must contain the same
    // number of complete frames.
    const char* setup =
        "sys.set_error_handler(function(type, error, traceback)\n"
        "    _error = error\n"
        "    _traceback = traceback\n"
        "end)\n"
        "local function make_chain(path, depth)\n"
        "    local source = [[\n"
        "local next = ...\n"
        "return function()\n"
        "    local result = next()\n"
        "    return result\n"
        "end]]\n"
        "    local result = assert(loadstring([[return function() error('traceback error', 0) end]], '@' .. path .. 'base.lua'))()\n"
        "    for i = 1, depth do\n"
        "        local factory = assert(loadstring(source, ('@%sframe_%02d.lua'):format(path, i)))\n"
        "        result = factory(result)\n"
        "    end\n"
        "    return result\n"
        "end\n"
        "_short_path_error = make_chain('s/', 16)\n"
        "_long_path_error = make_chain('main/deeply/nested/module/path/realistic_xxxxxxxxxxxxxxxxxxxxxxxxx/', 16)\n";

    // Sixteen frames exceeded the legacy 1024-byte traceback buffer only when
    // the paths were long, and remain below the deep-stack elision threshold.
    ASSERT_TRUE(RunString(L, setup));

    // Establish the complete-frame baseline using names that fit comfortably
    // inside the traceback buffer.
    lua_getglobal(L, "_short_path_error");
    ASSERT_TRUE(lua_isfunction(L, -1));
    ASSERT_EQ(LUA_ERRRUN, dmScript::PCall(L, 0, LUA_MULTRET));
    ASSERT_EQ(top, lua_gettop(L));

    lua_getglobal(L, "_traceback");
    ASSERT_EQ(LUA_TSTRING, lua_type(L, -1));
    uint32_t short_path_line_count = CountCharacter(lua_tostring(L, -1), '\n');
    lua_pop(L, 1);

    // Repeat with long names whose formatted entries exceeded the legacy buffer
    // in aggregate without increasing the call-stack depth.
    lua_getglobal(L, "_long_path_error");
    ASSERT_TRUE(lua_isfunction(L, -1));
    ASSERT_EQ(LUA_ERRRUN, dmScript::PCall(L, 0, LUA_MULTRET));
    ASSERT_EQ(top, lua_gettop(L));

    lua_getglobal(L, "_traceback");
    ASSERT_EQ(LUA_TSTRING, lua_type(L, -1));
    uint32_t long_path_line_count = CountCharacter(lua_tostring(L, -1), '\n');
    lua_pop(L, 1);

    // Path length may change the byte length of a traceback, but it must not
    // silently remove frames from an otherwise identical call chain.
    EXPECT_EQ(short_path_line_count, long_path_line_count);
    ASSERT_EQ(top, lua_gettop(L));
}

// Verifies that a traceback too large for the bounded native buffer ends with an
// explicit truncation marker instead of a silently shortened or partial frame.
TEST_F(ScriptTestLua, TestErrorHandlerMarksTruncatedTraceback)
{
    int top = lua_gettop(L);

    // Capture the error information passed through the native error handler so
    // the test can inspect the final traceback string directly.
    const char* install_error_handler =
        "sys.set_error_handler(function(type, error, traceback)\n"
        "    _error = error\n"
        "    _traceback = traceback\n"
        "end)\n";

    ASSERT_TRUE(RunString(L, install_error_handler));

    // Lua does not limit debug-entry function names to LUA_IDSIZE. Calling a
    // function with an unusually long identifier forces one formatted frame to
    // exceed the complete traceback buffer without requiring a huge call stack.
    const char* oversized_error =
        "return function()\n"
        "    local name = string.rep('a', 9000)\n"
        "    local source = \"function \" .. name .. \"() error('oversized error', 0) end\\n\" .. name .. \"()\"\n"
        "    assert(loadstring(source, '@oversized.lua'))()\n"
        "end\n";

    ASSERT_EQ(0, luaL_loadbuffer(L, oversized_error, strlen(oversized_error), "@truncation_test.lua"));
    ASSERT_EQ(0, lua_pcall(L, 0, 1, 0));
    ASSERT_TRUE(lua_isfunction(L, -1));
    ASSERT_EQ(LUA_ERRRUN, dmScript::PCall(L, 0, LUA_MULTRET));
    ASSERT_EQ(top, lua_gettop(L));

    // The original error remains usable even though its traceback could not be
    // represented in full.
    lua_getglobal(L, "_error");
    ASSERT_EQ(LUA_TSTRING, lua_type(L, -1));
    EXPECT_STREQ("oversized error", lua_tostring(L, -1));
    lua_pop(L, 1);

    // The marker must be the complete suffix, proving no later frame overwrote
    // it and no partial line was presented as a complete traceback.
    lua_getglobal(L, "_traceback");
    ASSERT_EQ(LUA_TSTRING, lua_type(L, -1));
    const char* marker = "  ... (traceback truncated)\n";
    const char* traceback = lua_tostring(L, -1);
    const char* marker_position = strstr(traceback, marker);
    ASSERT_NE((const char*)0, marker_position);
    EXPECT_STREQ(marker, marker_position);
    lua_pop(L, 1);

    ASSERT_EQ(top, lua_gettop(L));
}

static int UserdataErrorFunc(lua_State* L) {
    // This simulates calling error() from Lua with userdata
    lua_getglobal(L, "error");
    dmScript::PushHash(L, dmHashString64("test_userdata_error"));
    lua_call(L, 1, 0);
    return 0; // Never reached
}

TEST_F(ScriptTestLua, TestUserdataError)
{
    // Test that passing userdata to error() no longer crashes
    // https://github.com/defold/defold/issues/9392
    int top = lua_gettop(L);

    const char *install_error_handler =
        "sys.set_error_handler(function(type, error, traceback)\n"
        "    _type = type\n"
        "    _error = error\n"
        "    _traceback = traceback\n"
        "end)\n";

    ASSERT_TRUE(RunString(L, install_error_handler));

    lua_pushcfunction(L, UserdataErrorFunc);
    int result = dmScript::PCall(L, 0, LUA_MULTRET);
    ASSERT_EQ(LUA_ERRRUN, result);
    ASSERT_EQ(top, lua_gettop(L));

    // Check that the error was converted to a string representation
    ASSERT_TRUE(RunString(L, "assert(_type == \"lua\")"));
    // The error should now be the actual hash string representation, not just "(userdata)"
    ASSERT_TRUE(RunString(L, "assert(type(_error) == 'string')"));
    ASSERT_TRUE(RunString(L, "assert(string.len(_error) > 0)"));
    // Print the actual error to see what we get
    ASSERT_TRUE(RunString(L, "print('Error message: ' .. _error)"));
    
    // Check that traceback exists and is a string (content may be empty, but that's ok)
    // The important thing is that we didn't crash and the error message was converted
    ASSERT_TRUE(RunString(L, "assert(_traceback ~= nil)"));
    ASSERT_TRUE(RunString(L, "assert(type(_traceback) == 'string')"));
}

static int NumberErrorFunc(lua_State* L) {
    // Test with a number - this should use tostring() behavior
    lua_getglobal(L, "error");
    lua_pushnumber(L, 42.5);
    lua_call(L, 1, 0);
    return 0; // Never reached
}

TEST_F(ScriptTestLua, TestNumberError)
{
    // Test that passing numbers to error() works with tostring() behavior
    int top = lua_gettop(L);

    const char *install_error_handler =
        "sys.set_error_handler(function(type, error, traceback)\n"
        "    _type = type\n"
        "    _error = error\n"
        "    _traceback = traceback\n"
        "end)\n";

    ASSERT_TRUE(RunString(L, install_error_handler));

    lua_pushcfunction(L, NumberErrorFunc);
    int result = dmScript::PCall(L, 0, LUA_MULTRET);
    ASSERT_EQ(LUA_ERRRUN, result);
    ASSERT_EQ(top, lua_gettop(L));

    // Check that the number was converted to string using tostring() behavior
    ASSERT_TRUE(RunString(L, "assert(_type == \"lua\")"));
    ASSERT_TRUE(RunString(L, "assert(_error == \"42.5\")"));
    
    // Check that traceback exists
    ASSERT_TRUE(RunString(L, "assert(_traceback ~= nil)"));
    ASSERT_TRUE(RunString(L, "assert(type(_traceback) == 'string')"));
}

static int AssertNilNilFunc(lua_State* L) {
    lua_getglobal(L, "assert");
    lua_pushnil(L); // condition = nil (falsy)
    lua_pushnil(L); // message = nil
    lua_call(L, 2, 0);
    return 0; // Never reached
}

static int DeepLuaErrorFunc(lua_State* L) {
    // Create a Lua call stack to show traceback with content
    const char *lua_with_callstack = 
        "function deep_func()\n"
        "    error(nil)\n"
        "end\n"
        "function main_func()\n"
        "    deep_func()\n"
        "end\n"
        "main_func()\n";
    
    // Use loadstring + call instead of dostring to let error propagate
    int result = luaL_loadstring(L, lua_with_callstack);
    if (result != 0) {
        return result; // Compilation error
    }
    lua_call(L, 0, 0); // This will throw the error from error(nil)
    return 0; // Never reached
}

TEST_F(ScriptTestLua, TestAssertNilNil)
{
    // The exact assert(nil, nil) message depends on the linked Lua assert implementation.
    // https://github.com/defold/defold/issues/8540
    int top = lua_gettop(L);

    const char *install_error_handler =
        "sys.set_error_handler(function(type, error, traceback)\n"
        "    _type = type\n"
        "    _error = error\n"
        "    _traceback = traceback\n"
        "end)\n";

    ASSERT_TRUE(RunString(L, install_error_handler));

    lua_pushcfunction(L, AssertNilNilFunc);
    int result = dmScript::PCall(L, 0, LUA_MULTRET);
    ASSERT_EQ(LUA_ERRRUN, result);
    ASSERT_EQ(top, lua_gettop(L));

    ASSERT_TRUE(RunString(L, "assert(_type == \"lua\")"));
    ASSERT_TRUE(RunString(L, "assert(_error == \"nil\" or _error == \"assertion failed!\")"));
    
    // Check that traceback exists and is a string
    // Note: traceback may be empty for simple C->Lua->error calls
    ASSERT_TRUE(RunString(L, "assert(_traceback ~= nil)"));
    ASSERT_TRUE(RunString(L, "assert(type(_traceback) == 'string')"));
    
    // Debug: show why traceback might be empty
    ASSERT_TRUE(RunString(L, "print('Traceback content: [' .. _traceback .. ']')"));
    ASSERT_TRUE(RunString(L, "print('Traceback length: ' .. string.len(_traceback))"));
}

TEST_F(ScriptTestLua, TestErrorWithLuaCallstack)
{
    // Test error from deep Lua call stack to show traceback with content
    int top = lua_gettop(L);

    const char *install_error_handler =
        "sys.set_error_handler(function(type, error, traceback)\n"
        "    _type = type\n"
        "    _error = error\n"
        "    _traceback = traceback\n"
        "end)\n";

    ASSERT_TRUE(RunString(L, install_error_handler));

    // Create a Lua call stack: main -> deep_func -> error(nil)
    lua_pushcfunction(L, DeepLuaErrorFunc);

    int result = dmScript::PCall(L, 0, LUA_MULTRET);
    ASSERT_EQ(LUA_ERRRUN, result);
    ASSERT_EQ(top, lua_gettop(L));

    // Check that error is still "nil"
    ASSERT_TRUE(RunString(L, "assert(_type == \"lua\")"));
    ASSERT_TRUE(RunString(L, "assert(_error == \"nil\")"));
    
    // Check that traceback now has content because of Lua->Lua call stack
    ASSERT_TRUE(RunString(L, "assert(_traceback ~= nil)"));
    ASSERT_TRUE(RunString(L, "assert(type(_traceback) == 'string')"));
    ASSERT_TRUE(RunString(L, "print('Deep traceback content: [' .. _traceback .. ']')"));
    ASSERT_TRUE(RunString(L, "print('Deep traceback length: ' .. string.len(_traceback))"));
    
    // This traceback should have content showing the call chain
    ASSERT_TRUE(RunString(L, "assert(string.len(_traceback) > 10)"));
}


struct CallbackArgs
{
    dmhash_t a;
    float b;
};

static void LuaCallbackCustomArgs(lua_State* L, void* user_args)
{
    CallbackArgs* args = (CallbackArgs*)user_args;
    dmScript::PushHash(L, args->a);
    lua_pushnumber(L, args->b);
}


static int CreateAndPushInstance(lua_State* L)
{
    DM_LUA_STACK_CHECK(L, 0);

    const char* type_name = "TestType";
    dmScript::RegisterUserType(L, type_name, Test_methods, Test_meta);

    // Create an instance
    TestDummy* dummy = (TestDummy*)lua_newuserdata(L, sizeof(TestDummy));
    dummy->m_Dummy = 1;
    luaL_getmetatable(L, type_name);
    lua_setmetatable(L, -2);
    int instanceref = dmScript::Ref(L, LUA_REGISTRYINDEX);
    lua_newtable(L);
    dummy->m_ContextTableReference = dmScript::Ref(L, LUA_REGISTRYINDEX);
    dummy->m_UniqueScriptId = dmScript::GenerateUniqueScriptId();

    lua_rawgeti(L, LUA_REGISTRYINDEX, instanceref);
    dmScript::SetInstance(L);
    return instanceref;
}

TEST_F(ScriptTestLua, LuaCallbackHelpers)
{
    const char *install_working =
        "_self = 1\n"
        "_a = 1\n"
        "_b = 1\n"
        "function test_callback(self, a, b)\n"
        "    _a = a\n"
        "    _self = self\n"
        "    _b = b\n"
        "end\n";

    ASSERT_TRUE(RunString(L, install_working));

    int instanceref = CreateAndPushInstance(L);

    lua_rawgeti(L, LUA_REGISTRYINDEX, instanceref);
    TestDummy* dummy = (TestDummy*)lua_touserdata(L, -1);
    dmScript::SetInstance(L);

    ASSERT_TRUE(dmScript::IsInstanceValid(L));

    lua_getglobal(L, "test_callback");
    luaL_checktype(L, -1, LUA_TFUNCTION);

    int top = lua_gettop(L);

    dmScript::LuaCallbackInfo* cbk = dmScript::CreateCallback(L, -1);
    ASSERT_TRUE(dmScript::IsCallbackValid(cbk));

    dmScript::InvokeCallback(cbk, 0, 0); // no custom arguments, means the callback gets called with nil args

    ASSERT_TRUE(RunString(L, "assert(tostring(_self) == \"TestDummy\")"));
    ASSERT_TRUE(RunString(L, "assert(_a == nil)"));
    ASSERT_TRUE(RunString(L, "assert(_b == nil)"));

    CallbackArgs args = { dmHashString64("hello"), 42.0f };
    dmScript::InvokeCallback(cbk, LuaCallbackCustomArgs, (void*)&args);

    ASSERT_TRUE(RunString(L, "assert(tostring(_self) == \"TestDummy\")"));
    ASSERT_TRUE(RunString(L, "assert(_a == hash(\"hello\"))"));
    ASSERT_TRUE(RunString(L, "assert(_b == 42)"));

    ASSERT_TRUE(dmScript::IsCallbackValid(cbk));
    dmScript::DestroyCallback(cbk);
    ASSERT_FALSE(dmScript::IsCallbackValid(cbk));

    char* test_string = (char*)lua_newuserdata(L, strlen("test_ref_data") + 1);
    strcpy(test_string, "test_ref_data");
    int string_ref = dmScript::RefInInstance(L);
    dmScript::ResolveInInstance(L, string_ref);
    const char* verify_string = (const char*)lua_touserdata(L, -1);
    ASSERT_STREQ(test_string, verify_string);
    lua_pop(L, 1);

    dmScript::UnrefInInstance(L, string_ref);
    dmScript::ResolveInInstance(L, string_ref);
    void* unset_ref = lua_touserdata(L, -1);
    ASSERT_EQ(0x0, unset_ref);
    lua_pop(L, 1);

    char* test_string_gcd = (char*)lua_newuserdata(L, strlen("test_ref_data") + 1);
    strcpy(test_string_gcd, "test_ref_data");
    int string_ref_gcd = dmScript::RefInInstance(L);

    dmScript::Unref(L, LUA_REGISTRYINDEX, dummy->m_ContextTableReference);
    dmScript::Unref(L, LUA_REGISTRYINDEX, instanceref);

    dmScript::ResolveInInstance(L, string_ref_gcd);
    void* unset_ref_2 = lua_touserdata(L, -1);
    ASSERT_EQ(0x0, unset_ref_2);
    lua_pop(L, 1);

    ASSERT_EQ(top, lua_gettop(L));
}

#if defined(__EMSCRIPTEN__)
// Verify that the HTML5 listener setter accepts explicit nil and rejects a missing argument.
TEST_F(ScriptTestLua, Html5InteractionListenerRequiresArgument)
{
    ASSERT_TRUE(RunString(L, "html5.set_interaction_listener(nil)"));
    ASSERT_TRUE(RunString(L, "assert(not pcall(html5.set_interaction_listener))"));
}
#endif

// Verifies that callback setup validates the current instance after a proxy intercepts the write.
TEST_F(ScriptTestLua, CallbackSetupWithProxyGlobals)
{
    const int top = lua_gettop(L);
    int instance_ref = CreateAndPushInstance(L);
    dmScript::GetInstance(L);
    int context_ref = ((TestDummy*)lua_touserdata(L, -1))->m_ContextTableReference;
    lua_pop(L, 1);

    ASSERT_EQ(0, luaL_dostring(L, "return function(self) end"));
    dmScript::LuaCallbackInfo* callback = dmScript::CreateCallback(L, -1);
    ASSERT_TRUE(dmScript::IsCallbackValid(callback));
    lua_pop(L, 1);

    lua_pushvalue(L, LUA_GLOBALSINDEX);
    const int original_globals = lua_gettop(L);
    const char* proxy =
        "local previous = {}\n"
        "local setmetatable = setmetatable\n"
        "return previous, setmetatable({}, {\n"
        "    __index = function() return previous end,\n"
        "    __newindex = function(t) setmetatable(t, nil) end,\n"
        "})\n";
    ASSERT_EQ(0, luaL_dostring(L, proxy));
    lua_replace(L, LUA_GLOBALSINDEX);
    const int previous_instance = lua_gettop(L);

    const bool invoked = dmScript::InvokeCallback(callback, 0, 0);
    EXPECT_EQ(previous_instance, lua_gettop(L));
    dmScript::GetInstance(L);
    EXPECT_TRUE(lua_rawequal(L, previous_instance, -1));

    lua_pushvalue(L, original_globals);
    lua_replace(L, LUA_GLOBALSINDEX);
    lua_settop(L, top);
    dmScript::DestroyCallback(callback);
    dmScript::Unref(L, LUA_REGISTRYINDEX, context_ref);
    dmScript::Unref(L, LUA_REGISTRYINDEX, instance_ref);
    lua_pushnil(L);
    dmScript::SetInstance(L);
    ASSERT_FALSE(invoked);
    ASSERT_EQ(top, lua_gettop(L));
}

TEST_F(ScriptTestLua, GetTableValues)
{
    const char *install_lua =
        "test_table = {\n"
        "    a = 1,\n"
        "    b = 2,\n"
        "    c = \"3\",\n"
        "    d = function() return 4+4 end,\n"
        "    e = {5}\n"
        "}\n"
        "empty_table = {}\n";

    ASSERT_TRUE(RunString(L, install_lua));

    int instanceref = CreateAndPushInstance(L);

    lua_rawgeti(L, LUA_REGISTRYINDEX, instanceref);
    TestDummy* dummy = (TestDummy*)lua_touserdata(L, -1);
    dmScript::SetInstance(L);

    ASSERT_TRUE(dmScript::IsInstanceValid(L));

    lua_getglobal(L, "test_table");
    luaL_checktype(L, -1, LUA_TTABLE);
    int table_index = lua_gettop(L);

    // Check for integer values
    ASSERT_EQ(1, dmScript::GetTableIntValue(L, table_index, "a", 0));
    ASSERT_EQ(2, dmScript::GetTableIntValue(L, table_index, "b", 0));
    ASSERT_EQ(0, dmScript::GetTableIntValue(L, table_index, "c", 0));
    ASSERT_EQ(0, dmScript::GetTableIntValue(L, table_index, "d", 0));
    ASSERT_EQ(0, dmScript::GetTableIntValue(L, table_index, "e", 0));

    // Check for string values
    ASSERT_STREQ(NULL, dmScript::GetTableStringValue(L, table_index, "a", NULL));
    ASSERT_STREQ(NULL, dmScript::GetTableStringValue(L, table_index, "b", NULL));
    ASSERT_STREQ("3", dmScript::GetTableStringValue(L, table_index, "c", NULL));
    ASSERT_STREQ(NULL, dmScript::GetTableStringValue(L, table_index, "d", NULL));
    ASSERT_STREQ(NULL, dmScript::GetTableStringValue(L, table_index, "e", NULL));
    lua_pop(L, 1);

    // Test empty table
    lua_getglobal(L, "empty_table");
    luaL_checktype(L, -1, LUA_TTABLE);
    table_index = lua_gettop(L);

    ASSERT_EQ(0, dmScript::GetTableIntValue(L, table_index, "a", 0));
    ASSERT_STREQ(NULL, dmScript::GetTableStringValue(L, table_index, "a", NULL));
    lua_pop(L, 1);

    dmScript::Unref(L, LUA_REGISTRYINDEX, dummy->m_ContextTableReference);
    dmScript::Unref(L, LUA_REGISTRYINDEX, instanceref);
}

struct TestScriptExtension
{
    int m_SelfRef;
    float m_DeltaT;
    float m_FixedDeltaT;
    static uint32_t m_InitializeCalled;
    static uint32_t m_UpdateCalled;
    static uint32_t m_FinalizedCalled;
    static uint32_t m_NewScriptWorldCalled;
    static uint32_t m_DeleteScriptWorldCalled;
    static uint32_t m_UpdateScriptWorldCalled;
    static uint32_t m_FixedUpdateScriptWorldCalled;
    static uint32_t m_InitializeScriptInstancedCalled;
    static uint32_t m_FinalizeScriptInstancedCalled;
};

uint32_t TestScriptExtension::m_InitializeCalled = 0;
uint32_t TestScriptExtension::m_UpdateCalled = 0;
uint32_t TestScriptExtension::m_FinalizedCalled = 0;
uint32_t TestScriptExtension::m_NewScriptWorldCalled = 0;
uint32_t TestScriptExtension::m_DeleteScriptWorldCalled = 0;
uint32_t TestScriptExtension::m_UpdateScriptWorldCalled = 0;
uint32_t TestScriptExtension::m_FixedUpdateScriptWorldCalled = 0;
uint32_t TestScriptExtension::m_InitializeScriptInstancedCalled = 0;
uint32_t TestScriptExtension::m_FinalizeScriptInstancedCalled = 0;

static TestScriptExtension* GetTestScriptExtension(dmScript::HContext context)
{
    lua_State* L = dmScript::GetLuaState(context);
    DM_LUA_STACK_CHECK(L, 0);

    lua_pushinteger(L, (lua_Integer)dmHashBuffer32("__TestScriptExtension__", strlen("__TestScriptExtension__")));
    dmScript::GetContextValue(context);
    int ref = lua_tonumber(L, 1);
    lua_pop(L, 1);
    lua_rawgeti(L, LUA_REGISTRYINDEX, ref);
    TestScriptExtension* extension = (TestScriptExtension*)(lua_touserdata(L, -1));
    lua_pop(L, 1);
    return extension;
}

void TestScriptExtensionInitialize(dmScript::HContext context)
{
    lua_State* L = dmScript::GetLuaState(context);
    DM_LUA_STACK_CHECK(L, 0);

    TestScriptExtension* extension = (TestScriptExtension*)lua_newuserdata(L, sizeof(TestScriptExtension));
    memset(extension, 0, sizeof(TestScriptExtension));
    extension->m_SelfRef = dmScript::Ref(L, LUA_REGISTRYINDEX);
    extension->m_InitializeCalled = 1;
    lua_pushinteger(L, (lua_Integer)dmHashBuffer32("__TestScriptExtension__", strlen("__TestScriptExtension__")));
    lua_pushnumber(L, extension->m_SelfRef);
    dmScript::SetContextValue(context);
}

static void TestScriptExtensionUpdate(dmScript::HContext context)
{
    lua_State* L = dmScript::GetLuaState(context);
    DM_LUA_STACK_CHECK(L, 0);

    TestScriptExtension* extension = GetTestScriptExtension(context);
    ++extension->m_UpdateCalled;
}

static void TestScriptExtensionFinalize(dmScript::HContext context)
{
    lua_State* L = dmScript::GetLuaState(context);
    DM_LUA_STACK_CHECK(L, 0);

    TestScriptExtension* extension = GetTestScriptExtension(context);
    ++extension->m_FinalizedCalled = 1;
    lua_pushinteger(L, (lua_Integer)dmHashBuffer32("__TestScriptExtension__", strlen("__TestScriptExtension__")));
    lua_pushnil(L);
    dmScript::SetContextValue(context);
    dmScript::Unref(L, LUA_REGISTRYINDEX, extension->m_SelfRef);
}

struct TestScriptWorldContext
{
    TestScriptExtension* m_Extension;
    int m_SelfRef;
    float m_DeltaT;
    float m_FixedDeltaT;
    static uint32_t m_NewScriptWorldCalled;
    static uint32_t m_DeleteScriptWorldCalled;
    static uint32_t m_UpdateScriptWorldCalled;
    static uint32_t m_FixedUpdateScriptWorldCalled;
    static uint32_t m_InitializeScriptInstancedCalled;
    static uint32_t m_FinalizeScriptInstancedCalled;
};

uint32_t TestScriptWorldContext::m_NewScriptWorldCalled = 0;
uint32_t TestScriptWorldContext::m_DeleteScriptWorldCalled = 0;
uint32_t TestScriptWorldContext::m_UpdateScriptWorldCalled = 0;
uint32_t TestScriptWorldContext::m_FixedUpdateScriptWorldCalled = 0;
uint32_t TestScriptWorldContext::m_InitializeScriptInstancedCalled = 0;
uint32_t TestScriptWorldContext::m_FinalizeScriptInstancedCalled = 0;

static void TestScriptExtensionNewScriptWorld(dmScript::HScriptWorld script_world)
{
    dmScript::HContext context = dmScript::GetScriptWorldContext(script_world);
    lua_State* L = dmScript::GetLuaState(context);
    DM_LUA_STACK_CHECK(L, 0);

    TestScriptExtension* extension = GetTestScriptExtension(context);
    ++extension->m_NewScriptWorldCalled = 1;

    TestScriptWorldContext* extension_world = (TestScriptWorldContext*)lua_newuserdata(L, sizeof(TestScriptWorldContext));
    memset(extension_world, 0, sizeof(TestScriptWorldContext));
    extension_world->m_Extension = extension;
    lua_pushstring(L, "__TestScriptWorldContext__");
    lua_pushvalue(L, -2);
    dmScript::SetScriptWorldContextValue(script_world);
    extension_world->m_SelfRef = dmScript::Ref(L, LUA_REGISTRYINDEX);
    ++extension_world->m_NewScriptWorldCalled;
}

static void TestScriptExtensionDeleteScriptWorld(dmScript::HScriptWorld script_world)
{
    dmScript::HContext context = dmScript::GetScriptWorldContext(script_world);
    lua_State* L = dmScript::GetLuaState(context);
    DM_LUA_STACK_CHECK(L, 0);

    lua_pushstring(L, "__TestScriptWorldContext__");
    dmScript::GetScriptWorldContextValue(script_world);
    TestScriptWorldContext* extension_world = (TestScriptWorldContext*)lua_touserdata(L, -1);
    lua_pop(L, 1);
    ++extension_world->m_DeleteScriptWorldCalled;
    ++extension_world->m_Extension->m_DeleteScriptWorldCalled;
    dmScript::Unref(L, LUA_REGISTRYINDEX, extension_world->m_SelfRef);
}

static void TestScriptExtensionUpdateScriptWorld(dmScript::HScriptWorld script_world, float dt)
{
    dmScript::HContext context = dmScript::GetScriptWorldContext(script_world);
    lua_State* L = dmScript::GetLuaState(context);
    DM_LUA_STACK_CHECK(L, 0);

    lua_pushstring(L, "__TestScriptWorldContext__");
    dmScript::GetScriptWorldContextValue(script_world);
    TestScriptWorldContext* extension_world = (TestScriptWorldContext*)lua_touserdata(L, -1);
    lua_pop(L, 1);
    ++extension_world->m_UpdateScriptWorldCalled;
    extension_world->m_DeltaT += dt;
    ++extension_world->m_Extension->m_UpdateScriptWorldCalled;
    ++extension_world->m_Extension->m_DeltaT += dt;
}

static void TestScriptExtensionFixedUpdateScriptWorld(dmScript::HScriptWorld script_world, float dt)
{
    dmScript::HContext context = dmScript::GetScriptWorldContext(script_world);
    lua_State* L = dmScript::GetLuaState(context);
    DM_LUA_STACK_CHECK(L, 0);

    lua_pushstring(L, "__TestScriptWorldContext__");
    dmScript::GetScriptWorldContextValue(script_world);
    TestScriptWorldContext* extension_world = (TestScriptWorldContext*)lua_touserdata(L, -1);
    lua_pop(L, 1);
    ++extension_world->m_FixedUpdateScriptWorldCalled;
    extension_world->m_FixedDeltaT += dt;
    ++extension_world->m_Extension->m_FixedUpdateScriptWorldCalled;
    ++extension_world->m_Extension->m_FixedDeltaT += dt;
}

static void TestScriptExtensionInitializeScriptInstance(dmScript::HScriptWorld script_world)
{
    dmScript::HContext context = dmScript::GetScriptWorldContext(script_world);
    lua_State* L = dmScript::GetLuaState(context);
    DM_LUA_STACK_CHECK(L, 0);

    lua_pushstring(L, "__TestScriptWorldContext__");
    dmScript::GetScriptWorldContextValue(script_world);
    TestScriptWorldContext* extension_world = (TestScriptWorldContext*)lua_touserdata(L, -1);
    ++extension_world->m_InitializeScriptInstancedCalled;
    ++extension_world->m_Extension->m_InitializeScriptInstancedCalled;
    lua_pushstring(L, "__TestScriptWorldContext__");
    lua_insert(L, -2);
    dmScript::SetInstanceContextValue(L);
}

static void TestScriptExtensionFinalizeScriptInstance(dmScript::HScriptWorld script_world)
{
    dmScript::HContext context = dmScript::GetScriptWorldContext(script_world);
    lua_State* L = dmScript::GetLuaState(context);
    DM_LUA_STACK_CHECK(L, 0);
    lua_pushstring(L, "__TestScriptWorldContext__");
    dmScript::GetInstanceContextValue(L);
    TestScriptWorldContext* extension_world = (TestScriptWorldContext*)lua_touserdata(L, -1);
    lua_pop(L, 1);
    ++extension_world->m_FinalizeScriptInstancedCalled;
    ++extension_world->m_Extension->m_FinalizeScriptInstancedCalled;
    lua_pushstring(L, "__TestScriptWorldContext__");
    lua_pushnil(L);
    dmScript::SetInstanceContextValue(L);
}

TEST_F(ScriptTestLua, ScriptExtension)
{
    dmScript::ContextParams script_context_params = {};
    dmScript::HContext context = dmScript::NewContext(script_context_params);

    static dmScript::ScriptExtension extension =
    {
        TestScriptExtensionInitialize,
        TestScriptExtensionUpdate,
        TestScriptExtensionFinalize,
        TestScriptExtensionNewScriptWorld,
        TestScriptExtensionDeleteScriptWorld,
        TestScriptExtensionUpdateScriptWorld,
        TestScriptExtensionFixedUpdateScriptWorld,
        TestScriptExtensionInitializeScriptInstance,
        TestScriptExtensionFinalizeScriptInstance
    };

    {
        lua_State* L = dmScript::GetLuaState(context);

        DM_LUA_STACK_CHECK(L, 0);
        int ref_count = dmScript::GetLuaRefCount();

        dmScript::RegisterScriptExtension(context, &extension);

        ASSERT_EQ(0u, TestScriptExtension::m_InitializeCalled);
        dmScript::Initialize(context);
        ASSERT_EQ(1u, TestScriptExtension::m_InitializeCalled);

        ASSERT_EQ(0u, TestScriptExtension::m_NewScriptWorldCalled);
        ASSERT_EQ(0u, TestScriptWorldContext::m_NewScriptWorldCalled);
        dmScript::HScriptWorld script_world = dmScript::NewScriptWorld(context);
        ASSERT_NE((dmScript::HScriptWorld)0x0, script_world);
        ASSERT_EQ(1u, TestScriptExtension::m_NewScriptWorldCalled);
        ASSERT_EQ(1u, TestScriptWorldContext::m_NewScriptWorldCalled);

        ASSERT_EQ(0u, TestScriptExtension::m_UpdateCalled);
        dmScript::Update(context);
        ASSERT_EQ(1u, TestScriptExtension::m_UpdateCalled);

        ASSERT_EQ(0u, TestScriptExtension::m_UpdateScriptWorldCalled);
        ASSERT_EQ(0u, TestScriptWorldContext::m_UpdateScriptWorldCalled);
        dmScript::UpdateScriptWorld(script_world, 0.16f);
        dmScript::FixedUpdateScriptWorld(script_world, 0.16f);
        ASSERT_EQ(1u, TestScriptExtension::m_UpdateScriptWorldCalled);
        ASSERT_EQ(1u, TestScriptWorldContext::m_UpdateScriptWorldCalled);
        ASSERT_EQ(1u, TestScriptExtension::m_FixedUpdateScriptWorldCalled);
        ASSERT_EQ(1u, TestScriptWorldContext::m_FixedUpdateScriptWorldCalled);

        int instanceref = CreateAndPushInstance(L);

        lua_rawgeti(L, LUA_REGISTRYINDEX, instanceref);
        TestDummy* dummy = (TestDummy*)lua_touserdata(L, -1);
        lua_pop(L, 1);

        ASSERT_EQ(0u, TestScriptExtension::m_InitializeScriptInstancedCalled);
        ASSERT_EQ(0u, TestScriptWorldContext::m_InitializeScriptInstancedCalled);
        dmScript::InitializeInstance(script_world);
        ASSERT_EQ(1u, TestScriptExtension::m_InitializeScriptInstancedCalled);
        ASSERT_EQ(1u, TestScriptWorldContext::m_InitializeScriptInstancedCalled);

        ASSERT_EQ(0u, TestScriptExtension::m_FinalizeScriptInstancedCalled);
        ASSERT_EQ(0u, TestScriptWorldContext::m_FinalizeScriptInstancedCalled);
        dmScript::FinalizeInstance(script_world);
        ASSERT_EQ(1u, TestScriptExtension::m_FinalizeScriptInstancedCalled);
        ASSERT_EQ(1u, TestScriptWorldContext::m_FinalizeScriptInstancedCalled);

        lua_pushnil(L);
        dmScript::SetInstance(L);

        dmScript::Unref(L, LUA_REGISTRYINDEX, dummy->m_ContextTableReference);
        dmScript::Unref(L, LUA_REGISTRYINDEX, instanceref);

        ASSERT_EQ(0u, TestScriptExtension::m_DeleteScriptWorldCalled);
        ASSERT_EQ(0u, TestScriptWorldContext::m_DeleteScriptWorldCalled);
        dmScript::DeleteScriptWorld(script_world);

        ASSERT_EQ(1u, TestScriptExtension::m_DeleteScriptWorldCalled);
        ASSERT_EQ(1u, TestScriptWorldContext::m_DeleteScriptWorldCalled);

        ASSERT_EQ(0u, TestScriptExtension::m_FinalizedCalled);
        dmScript::Finalize(context);
        ASSERT_EQ(1u, TestScriptExtension::m_FinalizedCalled);

        ASSERT_EQ(ref_count, dmScript::GetLuaRefCount());
    }
    dmScript::DeleteContext(context);
}

TEST_F(ScriptTestLua, InstanceId)
{
    uintptr_t instanceid0 = dmScript::GetInstanceId(L);
    ASSERT_EQ(0, instanceid0);
    int instanceref1 = CreateAndPushInstance(L);
    lua_rawgeti(L, LUA_REGISTRYINDEX, instanceref1);
    dmScript::SetInstance(L);
    uintptr_t instanceid1 = dmScript::GetInstanceId(L);
    int instanceref2 = CreateAndPushInstance(L);
    lua_rawgeti(L, LUA_REGISTRYINDEX, instanceref2);
    dmScript::SetInstance(L);
    uintptr_t instanceid2 = dmScript::GetInstanceId(L);
    int instanceref3 = CreateAndPushInstance(L);
    lua_rawgeti(L, LUA_REGISTRYINDEX, instanceref3);
    dmScript::SetInstance(L);
    uintptr_t instanceid3 = dmScript::GetInstanceId(L);
    lua_pushnil(L);
    dmScript::SetInstance(L);
    uintptr_t instanceid0_2 = dmScript::GetInstanceId(L);
    ASSERT_EQ(0, instanceid0_2);

    ASSERT_NE(0, instanceid1);
    ASSERT_NE(0, instanceid2);
    ASSERT_NE(0, instanceid3);

    ASSERT_NE(instanceid2, instanceid1);
    ASSERT_NE(instanceid3, instanceid1);
    ASSERT_NE(instanceid2, instanceid3);

    dmScript::Unref(L, LUA_REGISTRYINDEX, instanceref1);
    dmScript::Unref(L, LUA_REGISTRYINDEX, instanceref2);
    dmScript::Unref(L, LUA_REGISTRYINDEX, instanceref3);
}

static bool g_panic_function_called = false;

static int boolean_panic_fn(lua_State* L)
{
    g_panic_function_called = true;
    fprintf(stderr, "PANIC: unprotected error in call to Lua API (%s) (custom boolean_panic_fn)\n", lua_tostring(L, -1));
    return 1; // In our case, we pass this to the longjmp, and we check it with setjmp()
}

TEST_F(ScriptTestLua, LuaBooleanFunctions)
{
    DM_LUA_STACK_CHECK(L, 0);

    ///////////////////////////////
    // Test simple CheckBoolean fn
    ///////////////////////////////
    lua_pushboolean(L, true);
    ASSERT_TRUE(dmScript::CheckBoolean(L, -1));
    lua_pop(L, 1);

    lua_pushboolean(L, true);
    ASSERT_TRUE(dmScript::CheckBoolean(L, -1));
    lua_pop(L, 1);

    /////////////////////////////////////////////
    // Test checking something that isn't boolean
    /////////////////////////////////////////////

    int top = lua_gettop(L);
    printf("\nExpected error begin -->\n");
#if !defined(_WIN32)
    {
        static int count = 0;
        int jmpval;
        DM_SCRIPT_TEST_PANIC_SCOPE(L, boolean_panic_fn, jmpval);

        ++count;
        if (jmpval == 0)
        {
            lua_pushnumber(L, 123);
            dmScript::CheckBoolean(L, -1);
        }

        ASSERT_EQ(2, count);
    }
#else
    try {

        lua_pushnumber(L, 123);
        dmScript::CheckBoolean(L, -1);

    } catch (...)
    {
        g_panic_function_called = true;
    }
#endif
    printf("<-- Expected error end\n");

    ASSERT_TRUE(g_panic_function_called);

    lua_pop(L, lua_gettop(L) - top); // There is no guarantuee how many items are left on the stack

    /////////////////////////////////////
    // Test PushBoolean with simple value
    /////////////////////////////////////
    dmScript::PushBoolean(L, true);
    ASSERT_TRUE(lua_toboolean(L, -1));
    lua_pop(L, 1);
}

// Invalidating a standalone callback on reload must still let destruction release self and the function.
TEST_F(ScriptTestLua, DestroyCallbackAfterScriptIdChange)
{
    int instance_ref = CreateAndPushInstance(L);
    dmScript::GetInstance(L);
    TestDummy* instance = (TestDummy*)lua_touserdata(L, -1);
    int context_ref = instance->m_ContextTableReference;
    lua_setglobal(L, "instance");
    ASSERT_TRUE(RunString(L, "function callback() end\n"
                          "refs = setmetatable({instance, callback}, {__mode = 'v'})"));
    lua_getglobal(L, "callback");
    dmScript::LuaCallbackInfo* callback = dmScript::CreateCallback(L, -1);
    lua_pop(L, 1);
    ASSERT_TRUE(dmScript::IsCallbackValid(callback));

    instance->m_UniqueScriptId = dmScript::GenerateUniqueScriptId();
    ASSERT_FALSE(dmScript::IsCallbackValid(callback));
    dmScript::DestroyCallback(callback);
    lua_pushnil(L);
    dmScript::SetInstance(L);
    dmScript::Unref(L, LUA_REGISTRYINDEX, instance_ref);
    ASSERT_TRUE(RunString(L, "instance, callback = nil, nil\n"
                          "collectgarbage('collect')\n"
                          "assert(refs[1] == nil and refs[2] == nil)"));
    dmScript::Unref(L, LUA_REGISTRYINDEX, context_ref);
}

// Test that callback registry reference collision (reuse) does not allow invoking the old callback after the instance is destroyed or reused.
TEST_F(ScriptTestLua, TestCallbackCollisionByInstanceReuse)
{
    // Define Lua function
    ASSERT_TRUE(RunString(L, "function test_cb(self) _G.cb_call_count = (_G.cb_call_count or 0) + 1 end"));
    // Create and destroy instance with callback
    int instanceref1 = CreateAndPushInstance(L);
    lua_rawgeti(L, LUA_REGISTRYINDEX, instanceref1);
    TestDummy* dummy = (TestDummy*)lua_touserdata(L, -1);
    dmScript::SetInstance(L);
    lua_getglobal(L, "test_cb");
    dmScript::LuaCallbackInfo* cbk1 = dmScript::CreateCallback(L, -1);
    dmScript::InvokeCallback(cbk1, 0, 0);
    dmScript::Unref(L, LUA_REGISTRYINDEX, instanceref1);
    dmScript::Unref(L, LUA_REGISTRYINDEX, dummy->m_ContextTableReference);

    // Create and destroy instance with callback
    int instanceref2 = CreateAndPushInstance(L);
    lua_rawgeti(L, LUA_REGISTRYINDEX, instanceref2);
    TestDummy* dummy2 = (TestDummy*)lua_touserdata(L, -1);
    dmScript::SetInstance(L);
    lua_getglobal(L, "test_cb");
    dmScript::LuaCallbackInfo* cbk2 = dmScript::CreateCallback(L, -1);
    dmScript::InvokeCallback(cbk2, 0, 0);
    dmScript::Unref(L, LUA_REGISTRYINDEX, instanceref2);
    dmScript::Unref(L, LUA_REGISTRYINDEX, dummy2->m_ContextTableReference);


    ASSERT_TRUE(RunString(L, "function test_cb1(self) _G.cb2_call_count = (_G.cb2_call_count or 0) + 1 end"));
    // Create and destroy instance with callback
    int instanceref3 = CreateAndPushInstance(L);
    lua_rawgeti(L, LUA_REGISTRYINDEX, instanceref3);
    TestDummy* dummy3 = (TestDummy*)lua_touserdata(L, -1);
    dmScript::SetInstance(L);
    lua_getglobal(L, "test_cb1");
    dmScript::LuaCallbackInfo* cbk3 = dmScript::CreateCallback(L, -1);

    // We expect that dummy3 reuses the same context table address
    ASSERT_EQ(dummy->m_ContextTableReference, dummy3->m_ContextTableReference);

    // Destroy callback to free the registry reference
    // But dummy3 uses the same registry address as cbk1 used to use
    // DestroyCallback shouldn't remove elements it doesn't own
    // https://github.com/defold/defold/issues/10868
    dmScript::DestroyCallback(cbk1);
    dmScript::DestroyCallback(cbk2);

    dmScript::InvokeCallback(cbk3, 0, 0);
    dmScript::Unref(L, LUA_REGISTRYINDEX, instanceref3);
    dmScript::DestroyCallback(cbk3);

    // At the end, assert that _G.cb_call_count == 2
    ASSERT_TRUE(RunString(L, "assert(_G.cb_call_count == 2)"));
    // If DestroyCallback(cbk1) works fine and doesn't remove what it doesn't own,
    // this assert should pass
    ASSERT_TRUE(RunString(L, "assert(_G.cb2_call_count == 1)"));
}

#undef USE_PANIC_FN

extern "C" void dmExportedSymbols();

int main(int argc, char **argv)
{
    dmExportedSymbols();
    TestMainPlatformInit();
#if defined(DM_MEMORY_SCOPES)
    dmMemProfile::Initialize();
#endif
    jc_test_init(&argc, argv);
    int result = jc_test_run_all();
#if defined(DM_MEMORY_SCOPES)
    dmMemProfile::Finalize();
#endif
    return result;
}
