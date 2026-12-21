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

#include <string.h> // memcpy

#include "script.h"
#include "test/test_ddf.h" // from the ddf library
#include "test_script.h"

#include <testmain/testmain.h>
#include <ddf/ddf_struct.h>
#include <dlib/dstrings.h>
#include <dlib/hash.h>
#include <dlib/log.h>
#include <dlib/time.h>
#include <script/script_instance.h>

#define DEFAULT_URL "__default_url"

static int ResolvePathCallback(lua_State* L)
{
    uint32_t* user_data = (uint32_t*)lua_touserdata(L, 1);
    assert(*user_data == 1);
    const char* path = luaL_checkstring(L, 2);
    dmScript::PushHash(L, dmHashString64(path));
    return 1;
}

static int GetURLCallback(lua_State* L)
{
    uint32_t* user_data = (uint32_t*)lua_touserdata(L, 1);
    assert(*user_data == 1);
    lua_getglobal(L, DEFAULT_URL);
    return 1;
}

static int CountGetURLCallback(lua_State* L)
{
    int* count = (int*) lua_touserdata(L, lua_upvalueindex(1));
    ++(*count);
    return GetURLCallback(L);
}

static int ClearInstanceAndGetURL(lua_State* L)
{
    lua_pushnil(L);
    dmScript::SetInstance(L);
    return GetURLCallback(L);
}

static const luaL_reg META_TABLE[] =
{
    {dmScript::META_TABLE_RESOLVE_PATH, ResolvePathCallback},
    {dmScript::META_TABLE_GET_URL,      GetURLCallback},
    {0, 0}
};

class ScriptMsgTest : public jc_test_base_class
{
protected:
    void SetUp() override
    {
        dmScript::ContextParams script_context_params = {};
        m_ScriptContext = dmScript::NewContext(script_context_params);
        dmScript::Initialize(m_ScriptContext);
        L = dmScript::GetLuaState(m_ScriptContext);

        assert(dmMessage::NewSocket("default_socket", &m_DefaultURL.m_Socket) == dmMessage::RESULT_OK);
        m_DefaultURL.m_Path = dmHashString64("default_path");
        m_DefaultURL.m_Fragment = dmHashString64("default_fragment");
        dmScript::PushURL(L, m_DefaultURL);
        lua_setglobal(L, DEFAULT_URL);

        int top = lua_gettop(L);
        (void)top;
        uint32_t* user_data = (uint32_t*)lua_newuserdata(L, 4);
        *user_data = 1;
        luaL_newmetatable(L, "ScriptMsgTest");
        luaL_register(L, 0, META_TABLE);
        lua_setmetatable(L, -2);
        dmScript::SetInstance(L);
        assert(top == lua_gettop(L));
    }

    void TearDown() override
    {
        lua_pushnil(L);
        dmScript::SetInstance(L);
        dmMessage::DeleteSocket(m_DefaultURL.m_Socket);
        dmScript::Finalize(m_ScriptContext);
        dmScript::DeleteContext(m_ScriptContext);
    }

    dmScript::HContext m_ScriptContext;
    lua_State* L;
    dmMessage::URL m_DefaultURL;
};

// Only built-in userdata with the matching native type can provide a cached URL.
TEST_F(ScriptMsgTest, RecognizesNativeScriptInstanceLayout)
{
    static const luaL_reg NO_METHODS[] = { { 0, 0 } };
    const char* names[] = { dmScript::SCRIPT_INSTANCE_NAME_GAMEOBJECT, dmScript::SCRIPT_INSTANCE_NAME_GUI, dmScript::SCRIPT_INSTANCE_NAME_RENDER };
    dmScript::RegisterUserType(L, "OtherTestUserdata", NO_METHODS, NO_METHODS);

    dmScript::ScriptInstance* instance = (dmScript::ScriptInstance*)lua_newuserdata(L, sizeof(dmScript::ScriptInstance));
    dmMessage::URL native_url = m_DefaultURL;
    native_url.m_Path = dmHashString64("native_path");
    lua_pushvalue(L, -1);
    dmScript::SetInstance(L);

    dmMessage::URL url;
    for (uint32_t i = 0; i < DM_ARRAY_SIZE(names); ++i)
    {
        instance->m_Type = dmScript::RegisterUserType(L, names[i], NO_METHODS, NO_METHODS);
        dmScript::SetURL(instance, native_url);
        luaL_getmetatable(L, "OtherTestUserdata");
        lua_setmetatable(L, -2);
        ASSERT_FALSE(dmScript::GetURL(L, &url));

        luaL_getmetatable(L, names[i]);
        lua_setmetatable(L, -2);
        ASSERT_TRUE(dmScript::GetURL(L, &url));
        ASSERT_EQ(native_url.m_Socket, url.m_Socket);
        ASSERT_EQ(native_url.m_Path, url.m_Path);
        ASSERT_EQ(native_url.m_Fragment, url.m_Fragment);

        instance->m_Type = dmHashString32(names[(i + 1) % DM_ARRAY_SIZE(names)]);
        ASSERT_FALSE(dmScript::GetURL(L, &url));
    }

    lua_pop(L, 1);
}

// A component lookup uses one sender read for local strings, cached URLs and hashes.
TEST_F(ScriptMsgTest, TryResolveURLUsesOneSenderRead)
{
    int sender_reads = 0;
    luaL_getmetatable(L, "ScriptMsgTest");
    lua_pushlightuserdata(L, &sender_reads);
    lua_pushcclosure(L, CountGetURLCallback, 1);
    lua_setfield(L, -2, dmScript::META_TABLE_GET_URL);
    lua_pop(L, 1);

    dmMessage::URL receiver;
    dmMessage::URL sender;
    lua_pushstring(L, "/pfx#pfx_order_complete");
    ASSERT_EQ(dmScript::URL_RESOLVE_OK, dmScript::TryResolveURL(L, -1, &receiver, &sender));
    ASSERT_EQ(1, sender_reads);
    ASSERT_EQ(m_DefaultURL.m_Socket, receiver.m_Socket);
    ASSERT_EQ(dmHashString64("/pfx"), receiver.m_Path);
    ASSERT_EQ(dmHashString64("pfx_order_complete"), receiver.m_Fragment);
    ASSERT_EQ(m_DefaultURL.m_Socket, sender.m_Socket);
    ASSERT_EQ(m_DefaultURL.m_Path, sender.m_Path);
    ASSERT_EQ(m_DefaultURL.m_Fragment, sender.m_Fragment);
    lua_pop(L, 1);

    dmScript::PushURL(L, receiver);
    ASSERT_EQ(dmScript::URL_RESOLVE_OK, dmScript::TryResolveURL(L, -1, &receiver, &sender));
    ASSERT_EQ(2, sender_reads);
    ASSERT_EQ(dmHashString64("/pfx"), receiver.m_Path);
    ASSERT_EQ(dmHashString64("pfx_order_complete"), receiver.m_Fragment);
    lua_pop(L, 1);

    dmScript::PushHash(L, dmHashString64("/pfx"));
    ASSERT_EQ(dmScript::URL_RESOLVE_OK, dmScript::TryResolveURL(L, -1, &receiver, &sender));
    ASSERT_EQ(3, sender_reads);
    ASSERT_EQ(m_DefaultURL.m_Socket, receiver.m_Socket);
    ASSERT_EQ(dmHashString64("/pfx"), receiver.m_Path);
    ASSERT_EQ(0, receiver.m_Fragment);
    lua_pop(L, 1);

    lua_pushstring(L, "default_socket:/pfx#pfx_order_complete");
    ASSERT_EQ(0, dmScript::ResolveURL(L, -1, &receiver, 0));
    ASSERT_EQ(3, sender_reads);
    ASSERT_EQ(m_DefaultURL.m_Socket, receiver.m_Socket);
    ASSERT_EQ(dmHashString64("/pfx"), receiver.m_Path);
    ASSERT_EQ(dmHashString64("pfx_order_complete"), receiver.m_Fragment);
    lua_pop(L, 1);
}

TEST_F(ScriptMsgTest, TryResolveURLUsesOriginalCallerForRelativePath)
{
    int top = lua_gettop(L);
    dmMessage::URL receiver;
    dmMessage::URL sender;
    ASSERT_EQ(dmScript::URL_RESOLVE_OK, dmScript::TryResolveURL(L, top + 1, &receiver, &sender));
    ASSERT_EQ(m_DefaultURL.m_Fragment, receiver.m_Fragment);
    ASSERT_EQ(top, lua_gettop(L));

    luaL_getmetatable(L, "ScriptMsgTest");
    lua_pushcfunction(L, ClearInstanceAndGetURL);
    lua_setfield(L, -2, dmScript::META_TABLE_GET_URL);
    lua_pop(L, 1);

    lua_pushliteral(L, "child#factory");
    ASSERT_EQ(dmScript::URL_RESOLVE_OK, dmScript::TryResolveURL(L, -1, &receiver, &sender));
    ASSERT_EQ(m_DefaultURL.m_Socket, receiver.m_Socket);
    ASSERT_EQ(dmHashString64("child"), receiver.m_Path);
    ASSERT_EQ(dmHashString64("factory"), receiver.m_Fragment);
    ASSERT_EQ(m_DefaultURL.m_Path, sender.m_Path);
    ASSERT_EQ(top + 1, lua_gettop(L));
    lua_pop(L, 1);
}

// A caller kept on the stack resolves shorthand, relative paths and URL userdata after the current instance changes.
TEST_F(ScriptMsgTest, ResolveURLWithStackCaller)
{
    dmScript::GetInstance(L);
    int self = lua_gettop(L);
    lua_pushnil(L);
    dmScript::SetInstance(L);
    dmScript::URLResolveParams caller;
    dmScript::GetLuaURLResolveParams(L, self, dmScript::GetUserType(L, self), &caller);

    dmMessage::URL receiver;
    lua_pushliteral(L, "#factory");
    dmScript::ResolveURL(L, -1, &receiver, caller);
    ASSERT_EQ(m_DefaultURL.m_Socket, receiver.m_Socket);
    ASSERT_EQ(m_DefaultURL.m_Path, receiver.m_Path);
    ASSERT_EQ(dmHashString64("factory"), receiver.m_Fragment);
    lua_pop(L, 1);

    lua_pushliteral(L, "child#factory");
    dmScript::ResolveURL(L, -1, &receiver, caller);
    ASSERT_EQ(m_DefaultURL.m_Socket, receiver.m_Socket);
    ASSERT_EQ(dmHashString64("child"), receiver.m_Path);
    ASSERT_EQ(dmHashString64("factory"), receiver.m_Fragment);
    lua_pop(L, 1);

    dmScript::PushURL(L, m_DefaultURL);
    dmScript::ResolveURL(L, -1, &receiver, caller);
    ASSERT_EQ(m_DefaultURL.m_Fragment, receiver.m_Fragment);
    lua_pop(L, 2);
}

// Native callers get explicit status for an unsupported value or missing sender.
TEST_F(ScriptMsgTest, TryResolveURLReportsFailure)
{
    dmMessage::URL receiver;
    dmMessage::URL sender;
    lua_pushboolean(L, 0);
    ASSERT_EQ(dmScript::URL_RESOLVE_INVALID_TYPE, dmScript::TryResolveURL(L, -1, &receiver, &sender));
    lua_pop(L, 1);

    lua_pushnil(L);
    dmScript::SetInstance(L);
    lua_pushstring(L, "/pfx#pfx_order_complete");
    ASSERT_EQ(dmScript::URL_RESOLVE_NO_SENDER, dmScript::TryResolveURL(L, -1, &receiver, &sender));
    lua_pop(L, 1);
}

TEST_F(ScriptMsgTest, TestURLNewAndIndex)
{
    int top = lua_gettop(L);

    // empty
    ASSERT_TRUE(dmScriptTest::RunString(L,
        "local url = msg.url()\n"
        "assert(url.socket == __default_url.socket, \"invalid socket\")\n"
        "assert(url.path == __default_url.path, \"invalid path\")\n"
        "assert(url.fragment == __default_url.fragment, \"invalid fragment\")\n"
       ));

    // empty string
    ASSERT_TRUE(dmScriptTest::RunString(L,
        "local url = msg.url(\"\")\n"
        "assert(url.socket == __default_url.socket, \"invalid socket\")\n"
        "assert(url.path == __default_url.path, \"invalid path\")\n"
        "assert(url.fragment == __default_url.fragment, \"invalid fragment\")\n"
        ));

    // default path
    ASSERT_TRUE(dmScriptTest::RunString(L,
        "local url = msg.url(\".\")\n"
        "assert(url.socket == __default_url.socket, \"invalid socket\")\n"
        "assert(url.path == __default_url.path, \"invalid path\")\n"
        "assert(url.fragment == nil, \"invalid fragment\")\n"
       ));

    // default fragment
    ASSERT_TRUE(dmScriptTest::RunString(L,
        "local url = msg.url(\"#\")\n"
        "assert(url.socket == __default_url.socket, \"invalid socket\")\n"
        "assert(url.path == __default_url.path, \"invalid path\")\n"
        "assert(url.fragment == __default_url.fragment, \"invalid fragment\")\n"
       ));

    // socket string
    dmMessage::HSocket socket;
    ASSERT_EQ(dmMessage::RESULT_OK, dmMessage::NewSocket("test", &socket));
    ASSERT_TRUE(dmScriptTest::RunString(L,
        "local url = msg.url(\"test:\")\n"
        "assert(url.socket ~= __default_url.socket, \"invalid socket\")\n"
        "assert(url.path == nil, \"invalid path\")\n"
        "assert(url.fragment == nil, \"invalid fragment\")\n"
        ));
    ASSERT_EQ(dmMessage::RESULT_OK, dmMessage::DeleteSocket(socket));

    // fragment string
    ASSERT_TRUE(dmScriptTest::RunString(L,
        "local url = msg.url(\"test\")\n"
        "assert(url.socket == __default_url.socket, \"invalid socket\")\n"
        "assert(url.path == hash(\"test\"), \"invalid path\")\n"
        "assert(url.fragment == nil, \"invalid fragment\")\n"
        ));

    // path string
    ASSERT_TRUE(dmScriptTest::RunString(L,
        "local url = msg.url(\"#test\")\n"
        "assert(url.socket == __default_url.socket, \"invalid socket\")\n"
        "assert(url.path == __default_url.path, \"invalid path\")\n"
        "assert(url.fragment == hash(\"test\"), \"invalid fragment\")\n"
        ));

    ASSERT_EQ(dmMessage::RESULT_OK, dmMessage::NewSocket("test", &socket));

    // socket arg string
    ASSERT_TRUE(dmScriptTest::RunString(L,
        "local url = msg.url(\"test\", \"\", \"\")\n"
        "assert(url.socket ~= __default_url.socket, \"invalid socket\")\n"
        "assert(url.path == nil, \"invalid path\")\n"
        "assert(url.fragment == nil, \"invalid fragment\")\n"
        ));

    // socket arg value
    ASSERT_TRUE(dmScriptTest::RunString(L,
        "local url1 = msg.url(\"test:\")\n"
        "local url2 = msg.url(url1.socket, \"\", \"\")\n"
        "assert(url2.socket ~= __default_url.socket, \"invalid socket\")\n"
        "assert(url2.path == nil, \"invalid path\")\n"
        "assert(url2.fragment == nil, \"invalid fragment\")\n"
        ));

    // path arg string
    ASSERT_TRUE(dmScriptTest::RunString(L,
        "local url = msg.url(\"test\", \"test\", \"\")\n"
        "assert(url.socket ~= __default_url.socket, \"invalid socket\")\n"
        "assert(url.path == hash(\"test\"), \"invalid path\")\n"
        "assert(url.fragment == nil, \"invalid fragment\")\n"
        ));

    // path arg value
    ASSERT_TRUE(dmScriptTest::RunString(L,
        "local url = msg.url(\"test\", hash(\"test\"), \"\")\n"
        "assert(url.socket ~= __default_url.socket, \"invalid socket\")\n"
        "assert(url.path == hash(\"test\"), \"invalid path\")\n"
        "assert(url.fragment == nil, \"invalid fragment\")\n"
        ));

    // path arg value
    ASSERT_TRUE(dmScriptTest::RunString(L,
        "local url = msg.url(\"test\", hash(\"test\"), nil)\n"
        "assert(url.socket ~= __default_url.socket, \"invalid socket\")\n"
        "assert(url.path == hash(\"test\"), \"invalid path\")\n"
        "assert(url.fragment == nil, \"invalid fragment\")\n"
        ));

    // fragment arg string
    ASSERT_TRUE(dmScriptTest::RunString(L,
        "local url = msg.url(\"test\", \"\", \"test\")\n"
        "assert(url.socket ~= __default_url.socket, \"invalid socket\")\n"
        "assert(url.path == nil, \"invalid path\")\n"
        "assert(url.fragment == hash(\"test\"), \"invalid fragment\")\n"
        ));

    // fragment arg value
    ASSERT_TRUE(dmScriptTest::RunString(L,
        "local url = msg.url(\"test\", \"\", hash(\"test\"))\n"
        "assert(url.socket ~= __default_url.socket, \"invalid socket\")\n"
        "assert(url.path == nil, \"invalid path\")\n"
        "assert(url.fragment == hash(\"test\"), \"invalid fragment\")\n"
        ));

    ASSERT_EQ(dmMessage::RESULT_OK, dmMessage::DeleteSocket(socket));

    ASSERT_EQ(top, lua_gettop(L));
}

static void ExtractURL(const dmMessage::StringURL& url, char* socket, char* path, char* fragment)
{
    if (url.m_SocketSize)
        memcpy(socket, url.m_Socket, url.m_SocketSize);
    socket[url.m_SocketSize] = 0;
    if (url.m_PathSize)
        memcpy(path, url.m_Path, url.m_PathSize);
    path[url.m_PathSize] = 0;
    if (url.m_FragmentSize)
        memcpy(fragment, url.m_Fragment, url.m_FragmentSize);
    fragment[url.m_FragmentSize] = 0;
}

TEST_F(ScriptMsgTest, ResolveURL)
{
    int top = lua_gettop(L);

    dmHashEnableReverseHash(true);

    char socket[256];
    char path[256];
    char fragment[256];
    dmMessage::StringURL string_url;

    // The ParseURL function
    ASSERT_EQ(dmMessage::RESULT_OK, dmMessage::ParseURL(0, &string_url));
    ExtractURL(string_url, socket, path, fragment);
    ASSERT_EQ( dmHashString64(""), dmHashString64(socket));
    ASSERT_EQ( dmHashString64(""), dmHashString64(path));
    ASSERT_EQ( dmHashString64(""), dmHashString64(fragment));

    ASSERT_EQ(dmMessage::RESULT_OK, dmMessage::ParseURL("", &string_url));
    ExtractURL(string_url, socket, path, fragment);
    ASSERT_EQ( dmHashString64(""), dmHashString64(socket));
    ASSERT_EQ( dmHashString64(""), dmHashString64(path));
    ASSERT_EQ( dmHashString64(""), dmHashString64(fragment));

    ASSERT_EQ(dmMessage::RESULT_OK, dmMessage::ParseURL("#", &string_url));
    ExtractURL(string_url, socket, path, fragment);
    ASSERT_EQ( dmHashString64(""), dmHashString64(socket));
    ASSERT_EQ( dmHashString64(""), dmHashString64(path));
    ASSERT_EQ( dmHashString64(""), dmHashString64(fragment));

    ASSERT_EQ(dmMessage::RESULT_OK, dmMessage::ParseURL("path#", &string_url));
    ExtractURL(string_url, socket, path, fragment);
    ASSERT_EQ( dmHashString64(""), dmHashString64(socket));
    ASSERT_EQ( dmHashString64("path"), dmHashString64(path));
    ASSERT_EQ( dmHashString64(""), dmHashString64(fragment));

    ASSERT_EQ(dmMessage::RESULT_OK, dmMessage::ParseURL("#fragment", &string_url));
    ExtractURL(string_url, socket, path, fragment);
    ASSERT_EQ( dmHashString64(""), dmHashString64(socket));
    ASSERT_EQ( dmHashString64(""), dmHashString64(path));
    ASSERT_EQ( dmHashString64("fragment"), dmHashString64(fragment));

    ASSERT_EQ(dmMessage::RESULT_OK, dmMessage::ParseURL("path#fragment", &string_url));
    ExtractURL(string_url, socket, path, fragment);
    ASSERT_EQ( dmHashString64(""), dmHashString64(socket));
    ASSERT_EQ( dmHashString64("path"), dmHashString64(path));
    ASSERT_EQ( dmHashString64("fragment"), dmHashString64(fragment));


    // The resolve function
    dmMessage::URL receiver;

    // nil
    lua_pushnil(L);
    memset(&receiver, 0, sizeof(receiver));
    dmScript::ResolveURL(L, 1, &receiver, 0x0);
    ASSERT_EQ(dmHashString64("default_path"), receiver.m_Path);
    ASSERT_EQ(dmHashString64("default_fragment"), receiver.m_Fragment);
    ASSERT_EQ(m_DefaultURL.m_Socket, receiver.m_Socket);
    lua_pop(L, 1);

    //
    lua_pushstring(L, "");
    memset(&receiver, 0, sizeof(receiver));
    dmScript::ResolveURL(L, 1, &receiver, 0x0);
    ASSERT_EQ(dmHashString64("default_path"), receiver.m_Path);
    ASSERT_EQ(dmHashString64("default_fragment"), receiver.m_Fragment);
    ASSERT_EQ(m_DefaultURL.m_Socket, receiver.m_Socket);
    lua_pop(L, 1);

    //
    lua_pushstring(L, "foo#bar");
    memset(&receiver, 0, sizeof(receiver));
    dmScript::ResolveURL(L, 1, &receiver, 0x0);
    ASSERT_EQ(dmHashString64("foo"), receiver.m_Path);
    ASSERT_EQ(dmHashString64("bar"), receiver.m_Fragment);
    ASSERT_EQ(m_DefaultURL.m_Socket, receiver.m_Socket);
    lua_pop(L, 1);

    //
    lua_pushstring(L, "#");
    memset(&receiver, 0, sizeof(receiver));
    dmScript::ResolveURL(L, 1, &receiver, 0x0);
    ASSERT_EQ(dmHashString64("default_path"), receiver.m_Path);
    ASSERT_EQ(dmHashString64("default_fragment"), receiver.m_Fragment);
    ASSERT_EQ(m_DefaultURL.m_Socket, receiver.m_Socket);
    lua_pop(L, 1);

    //
    lua_pushstring(L, "#fragment");
    memset(&receiver, 0, sizeof(receiver));
    dmScript::ResolveURL(L, 1, &receiver, 0x0);
    ASSERT_EQ(dmHashString64("default_path"), receiver.m_Path);
    ASSERT_EQ(dmHashString64("fragment"), receiver.m_Fragment);
    ASSERT_EQ(m_DefaultURL.m_Socket, receiver.m_Socket);
    lua_pop(L, 1);

    //
    lua_pushstring(L, ".");
    memset(&receiver, 0, sizeof(receiver));
    dmScript::ResolveURL(L, 1, &receiver, 0x0);
    ASSERT_EQ(dmHashString64("default_path"), receiver.m_Path);
    ASSERT_EQ(0, receiver.m_Fragment);
    ASSERT_EQ(m_DefaultURL.m_Socket, receiver.m_Socket);
    lua_pop(L, 1);

    //
    lua_pushstring(L, "foo");
    memset(&receiver, 0, sizeof(receiver));
    dmScript::ResolveURL(L, 1, &receiver, 0x0);
    ASSERT_EQ(dmHashString64("foo"), receiver.m_Path);
    ASSERT_EQ(0, receiver.m_Fragment);
    ASSERT_EQ(m_DefaultURL.m_Socket, receiver.m_Socket);
    lua_pop(L, 1);


    ASSERT_EQ(top, lua_gettop(L));

    dmHashEnableReverseHash(false);
}

TEST_F(ScriptMsgTest, TestFailURLNewAndIndex)
{
    int top = lua_gettop(L);

    // invalid arg
    ASSERT_FALSE(dmScriptTest::RunString(L,
        "msg.url({})\n"
        ));
    // malformed
    ASSERT_FALSE(dmScriptTest::RunString(L,
        "msg.url(\"test:test:\")\n"
        ));
    // invalid socket arg
    ASSERT_FALSE(dmScriptTest::RunString(L,
        "msg.url(\"\", nil, nil)\n"
        ));
    // path arg
    ASSERT_FALSE(dmScriptTest::RunString(L,
        "msg.url(nil, {}, nil)\n"
        ));
    // fragment arg
    ASSERT_FALSE(dmScriptTest::RunString(L,
        "msg.url(nil, nil, {})\n"
        ));

    ASSERT_EQ(top+5, lua_gettop(L));
    lua_pop(L, lua_gettop(L)-top);
}

TEST_F(ScriptMsgTest, TestURLToString)
{
    int top = lua_gettop(L);

    dmHashEnableReverseHash(true);

    dmMessage::HSocket socket;
    dmMessage::HSocket overflow_socket;
    ASSERT_EQ(dmMessage::RESULT_OK, dmMessage::NewSocket("socket", &socket));
    ASSERT_EQ(dmMessage::RESULT_OK, dmMessage::NewSocket("very_very_very_very_very_very_very_very_very_very_very_very_socket", &overflow_socket));
    ASSERT_TRUE(dmScriptTest::RunString(L,
        "test_msg_fn = function (url, expected)\n"
        "    local s = tostring(url)\n"
        "    local e = string.format('url: [%s]', expected)\n"
        "    if s ~= e then\n"
        "        print('Expected url:', e)\n"
        "        print('     but got:', s)\n"
        "        assert(false)\n"
        "    else\n"
        "        print(s)\n"
        "    end\n"
        "end\n"
        "test_msg_regex_fn = function (url, pattern)\n"
        "    local s = tostring(url)\n"
        "    local e = string.format('url: [%s]', pattern)\n"
        "    if string.match(s, e) == nil then\n"
        "        print('Expected url:', e)\n"
        "        print('     but got:', s)\n"
        "        assert(false)\n"
        "    else\n"
        "        print(s)\n"
        "    end\n"
        "end\n"
        "test_msg_regex_fn(msg.url(), 'default_socket:<unknown:[0-9]*>#<unknown:[0-9]*>')\n"
        "test_msg_fn(msg.url('socket', 'path', 'test'), 'socket:path#test')\n"
        "\n" // test the per part concatenation
        "local long_s = string.rep('x', 300)\n"
        "test_msg_fn(msg.url(long_s, 'path', 'test'), long_s .. ':path#test')\n"
        "\n"
        // Test the length limit of the stack allocator (currently max 512 chars)
        // Here the 300+300 won't fit into the allocator, so it'll be 300 + unknown string + "#test"
        "test_msg_fn(msg.url(long_s, long_s, 'test'), long_s .. ':' .. '<unknown:10406604193357003573>#test')\n"
        ));
    ASSERT_EQ(dmMessage::RESULT_OK, dmMessage::DeleteSocket(socket));
    ASSERT_EQ(dmMessage::RESULT_OK, dmMessage::DeleteSocket(overflow_socket));

    ASSERT_TRUE(dmScriptTest::RunString(L,
        "local url = msg.url()\n"
        "-- the socket doesn't exist yet\n"
        "url = msg.url('socket_not_exist', 'path', 'test')\n"
        "test_msg_fn(url, 'socket_not_exist:path#test')\n"
        "assert(url.socket == hash('socket_not_exist'))\n"
        ));

    ASSERT_EQ(top, lua_gettop(L));
}

TEST_F(ScriptMsgTest, TestURLConcat)
{
    int top = lua_gettop(L);

    dmMessage::HSocket socket;
    dmMessage::HSocket overflow_socket;
    ASSERT_EQ(dmMessage::RESULT_OK, dmMessage::NewSocket("socket", &socket));
    ASSERT_EQ(dmMessage::RESULT_OK, dmMessage::NewSocket("very_very_very_very_very_very_very_very_very_very_very_very_socket", &overflow_socket));
    ASSERT_TRUE(dmScriptTest::RunString(L,
        "local url = msg.url()\n"
        "print(\"url: \" .. url)\n"
        "url = msg.url(\"socket\", \"path\", \"fragment\")\n"
        "print(\"url: \" .. url)\n"
        "-- overflow\n"
        "url = msg.url(\"very_very_very_very_very_very_very_very_very_very_very_very_socket\", \"path\", \"fragment\")\n"
        "print(\"url: \" .. url)\n"
        ));
    ASSERT_EQ(dmMessage::RESULT_OK, dmMessage::DeleteSocket(socket));
    ASSERT_EQ(dmMessage::RESULT_OK, dmMessage::DeleteSocket(overflow_socket));

    ASSERT_EQ(top, lua_gettop(L));
}

TEST_F(ScriptMsgTest, TestURLNewIndex)
{
    int top = lua_gettop(L);

    dmMessage::HSocket socket;
    ASSERT_EQ(dmMessage::RESULT_OK, dmMessage::NewSocket("socket", &socket));
    ASSERT_TRUE(dmScriptTest::RunString(L,
        "local url1 = msg.url()\n"
        "local url2 = msg.url(\"socket\", nil, nil)\n"
        "url1.socket = url2.socket\n"
        "assert(url1.socket == url2.socket)\n"
        "url1.socket = nil\n"
        "assert(url1.socket ~= url2.socket)\n"
        "assert(url1.socket == nil)\n"
        "url1.socket = \"socket\"\n"
        "assert(url1.socket == url2.socket)\n"
        "url1.path = \"path\"\n"
        "url2.path = hash(\"path\")\n"
        "assert(url1.path == url2.path)\n"
        "url1.path = nil\n"
        "assert(url1.path == nil)\n"
        "url1.fragment = \"fragment\"\n"
        "url2.fragment = hash(\"fragment\")\n"
        "assert(url1.fragment == url2.fragment)\n"
        "url1.fragment = nil\n"
        "assert(url1.fragment == nil)\n"
        ));
    ASSERT_EQ(dmMessage::RESULT_OK, dmMessage::DeleteSocket(socket));

    // socket not created yet
    ASSERT_TRUE(dmScriptTest::RunString(L,
        "msg.url(\"test:\")\n"
        ));

    // socket arg not found
    ASSERT_TRUE(dmScriptTest::RunString(L,
        "msg.url(\"test\", nil, nil)\n"
        ));

    ASSERT_EQ(top, lua_gettop(L));
}

TEST_F(ScriptMsgTest, TestFailURLNewIndex)
{
    int top = lua_gettop(L);

    ASSERT_FALSE(dmScriptTest::RunString(L,
        "local url = msg.url()\n"
        "url.socket = {}\n"
        ));
    ASSERT_FALSE(dmScriptTest::RunString(L,
        "local url = msg.url()\n"
        "url.path = {}\n"
        ));
    ASSERT_FALSE(dmScriptTest::RunString(L,
        "local url = msg.url()\n"
        "url.fragment = {}\n"
        ));

    ASSERT_EQ(top+3, lua_gettop(L));
    lua_pop(L, lua_gettop(L)-top);
}

TEST_F(ScriptMsgTest, TestURLEq)
{
    int top = lua_gettop(L);

    dmMessage::HSocket socket;
    ASSERT_EQ(dmMessage::RESULT_OK, dmMessage::NewSocket("socket", &socket));
    ASSERT_TRUE(dmScriptTest::RunString(L,
        "local url1 = msg.url(\"socket\", \"path\", \"fragment\")\n"
        "local url2 = msg.url()\n"
        "assert(url1 ~= url2)\n"
        "url2.socket = \"socket\"\n"
        "url2.path = \"path\"\n"
        "url2.fragment = \"fragment\"\n"
        "assert(url1 == url2)\n"
        "url2.socket = nil\n"
        "assert(url1 ~= url2)\n"
        "url2.socket = \"socket\"\n"
        "assert(url1 == url2)\n"
        "url2.path = nil\n"
        "assert(url1 ~= url2)\n"
        "url2.path = \"path\"\n"
        "assert(url1 == url2)\n"
        "url2.fragment = nil\n"
        "assert(url1 ~= url2)\n"
        "url2.fragment = \"fragment\"\n"
        "assert(url1 == url2)\n"
        "assert(url1 ~= 1)\n"
        ));
    ASSERT_EQ(dmMessage::RESULT_OK, dmMessage::DeleteSocket(socket));

    ASSERT_EQ(top, lua_gettop(L));
}

TEST_F(ScriptMsgTest, TestURLGlobal)
{
    lua_pushnil(L);
    lua_setglobal(L, DEFAULT_URL);

    ASSERT_TRUE(dmScriptTest::RunString(L,
            "local url1 = msg.url(\"default_socket:/path#fragment\")\n"
            "assert(url1.path == hash(\"/path\"))\n"
            "print(url1.fragment)\n"
            "assert(url1.fragment == hash(\"fragment\"))\n"));

    ASSERT_FALSE(dmScriptTest::RunString(L,
            "local url1 = msg.url(\"path#fragment\")\n"));
}

void DispatchCallbackDDF(dmMessage::Message *message, void* user_ptr)
{
    assert(message->m_Descriptor != 0);
    dmDDF::Descriptor* descriptor = (dmDDF::Descriptor*)message->m_Descriptor;
    if (descriptor == TestScript::SubMsg::m_DDFDescriptor)
    {
        TestScript::SubMsg* msg = (TestScript::SubMsg*)message->m_Data;
        *((uint32_t*)user_ptr) = msg->m_UintValue;
    }
    else if (descriptor == TestScript::EmptyMsg::m_DDFDescriptor)
    {
        ASSERT_EQ(descriptor->m_NameHash, message->m_Id);
        ASSERT_EQ(descriptor->m_Size, message->m_DataSize);
        for (uint32_t i = 0; i < message->m_DataSize; ++i)
        {
            ASSERT_EQ(0u, (uint32_t)message->m_Data[i]);
        }

        *((uint32_t*)user_ptr) = 2;
    }
    else if (descriptor == TestScript::DefaultValue::m_DDFDescriptor)
    {
        *((uint32_t*)user_ptr) = ((const TestScript::DefaultValue*)message->m_Data)->m_UintValue;
    }
}

struct TableUserData
{
    TableUserData() { dmMessage::ResetURL(&m_URL); }

    lua_State* L;
    uint32_t m_TestValue;
    dmMessage::URL m_URL;
};

void DispatchCallbackTable(dmMessage::Message *message, void* user_ptr)
{
    assert(message->m_Id == dmHashString64("table"));
    TableUserData* user_data = (TableUserData*)user_ptr;
    dmScript::PushTable(user_data->L, (const char*)message->m_Data, message->m_DataSize);
    lua_getfield(user_data->L, -1, "uint_value");
    user_data->m_TestValue = (uint32_t) lua_tonumber(user_data->L, -1);
    lua_pop(user_data->L, 2);
    assert(user_data->m_URL.m_Socket == message->m_Receiver.m_Socket);
    assert(user_data->m_URL.m_Path == message->m_Receiver.m_Path);
    assert(user_data->m_URL.m_Fragment == message->m_Receiver.m_Fragment);
}

TEST_F(ScriptMsgTest, TestPost)
{
    int top = lua_gettop(L);

    // DDF to default socket
    ASSERT_TRUE(dmScriptTest::RunString(L,
        "msg.post(\".\", \"sub_msg\", {uint_value = 1})\n"
        ));
    uint32_t test_value = 0;
    ASSERT_EQ(1u, dmMessage::Dispatch(m_DefaultURL.m_Socket, DispatchCallbackDDF, &test_value));
    ASSERT_EQ(1u, test_value);

    // DDF to default socket
    ASSERT_TRUE(dmScriptTest::RunString(L,
        "msg.post(\"\", \"sub_msg\", {uint_value = 1})\n"
        ));
    test_value = 0;
    ASSERT_EQ(1u, dmMessage::Dispatch(m_DefaultURL.m_Socket, DispatchCallbackDDF, &test_value));
    ASSERT_EQ(1u, test_value);

    dmMessage::HSocket socket;
    ASSERT_EQ(dmMessage::RESULT_OK, dmMessage::NewSocket("socket", &socket));

    // DDF
    ASSERT_TRUE(dmScriptTest::RunString(L,
        "msg.post(\"socket:\", \"sub_msg\", {uint_value = 1})\n"
        ));
    test_value = 0;
    dmMessage::Dispatch(socket, DispatchCallbackDDF, &test_value);
    ASSERT_EQ(1u, test_value);

    // Empty DDF
    ASSERT_TRUE(dmScriptTest::RunString(L,
        "msg.post(\"socket:\", \"empty_msg\")\n"
        ));
    test_value = 0;
    dmMessage::Dispatch(socket, DispatchCallbackDDF, &test_value);
    ASSERT_EQ(2u, test_value);

    // table
    ASSERT_TRUE(dmScriptTest::RunString(L,
        "msg.post(\"socket:\", \"table\", {uint_value = 1})\n"
        ));
    TableUserData user_data;
    user_data.L = L;
    user_data.m_TestValue = 0;
    user_data.m_URL.m_Socket = socket;
    ASSERT_EQ(1u, dmMessage::Dispatch(socket, DispatchCallbackTable, &user_data));
    ASSERT_EQ(1u, user_data.m_TestValue);

    // table, full url
    ASSERT_TRUE(dmScriptTest::RunString(L,
        "msg.post(\"socket:path2#fragment2\", \"table\", {uint_value = 1})\n"
        ));
    user_data.m_URL.m_Socket = socket;
    user_data.m_URL.m_Path = dmHashString64("path2");
    user_data.m_URL.m_Fragment = dmHashString64("fragment2");
    ASSERT_EQ(1u, dmMessage::Dispatch(socket, DispatchCallbackTable, &user_data));
    ASSERT_EQ(1u, user_data.m_TestValue);

    // table, resolve path
    ASSERT_TRUE(dmScriptTest::RunString(L,
        "msg.post(\"path2#fragment2\", \"table\", {uint_value = 1})\n"
        ));
    user_data.m_URL.m_Socket = m_DefaultURL.m_Socket;
    user_data.m_URL.m_Path = dmHashString64("path2");
    user_data.m_URL.m_Fragment = dmHashString64("fragment2");
    ASSERT_EQ(1u, dmMessage::Dispatch(m_DefaultURL.m_Socket, DispatchCallbackTable, &user_data));
    ASSERT_EQ(1u, user_data.m_TestValue);

    ASSERT_EQ(dmMessage::RESULT_OK, dmMessage::DeleteSocket(socket));

    ASSERT_EQ(top, lua_gettop(L));
}

// A bad payload field should identify the field and its type, regardless of the Lua stack depth.
TEST_F(ScriptMsgTest, TypedPostFieldErrors)
{
    const char script[] =
        "local function check(id, payload, expected)\n"
        "    local ok, err = pcall(msg.post, '.', id, payload)\n"
        "    assert(not ok, 'msg.post accepted an invalid payload for ' .. id)\n"
        "    assert(err:find(expected, 1, true), err)\n"
        "end\n"
        "check('sub_msg', {uint_value = 'oops'}, \"Field 'uint_value' expects a number, got string\")\n"
        "check('vector3', {x = false}, \"Field 'x' expects a number, got boolean\")\n"
        "check('default_value', {enum_value = {}}, \"Field 'enum_value' expects a number, got table\")\n"
        "check('default_value', {nested = false}, \"Field 'nested' expects a table, got boolean\")\n"
        "check('default_value', {nested = {string_value = false}}, \"Field 'string_value' expects a string, got boolean\")\n"
        "check('repeated_container', {items = 1}, \"Field 'items' expects a table, got number\")\n"
        "check('uint64_msg', {uint64_value = 'oops'}, \"Field 'uint64_value' expects a hash, got string\")\n"
        "check('script_test_transform', {position = false}, \"Field 'position' expects a vector3, got boolean\")\n"
        "check('nested_strings', {id = 1, child = {names = {'ok', false}}}, \"Field 'names' expects a string, got boolean\")\n"
        "check('script_test_transform', {position = vmath.vector3(0/0, 0, 0)}, \"Field 'position' contains a vector3 with a NaN component\")\n"
        "msg.post('.', 'sub_msg', {uint_value = '42'})";
    ASSERT_TRUE(dmScriptTest::RunString(L, script));
    uint32_t value = 0;
    ASSERT_EQ(1u, dmMessage::Dispatch(m_DefaultURL.m_Socket, DispatchCallbackDDF, &value));
    ASSERT_EQ(42u, value);

    // Failed numeric conversions and valid zeroes both return zero from the Lua API.
    ASSERT_TRUE(dmScriptTest::RunString(L, "msg.post('.', 'sub_msg', {uint_value = '0'})"));
    ASSERT_EQ(1u, dmMessage::Dispatch(m_DefaultURL.m_Socket, DispatchCallbackDDF, &value));
    ASSERT_EQ(0u, value);
    ASSERT_TRUE(dmScriptTest::RunString(L, "msg.post('.', 'vector3', {x = 0, y = '0', z = 1.5})"));
    ASSERT_EQ(1u, dmMessage::Consume(m_DefaultURL.m_Socket));
}

// Untyped messages must accept explicit nil as well as an omitted payload.
TEST_F(ScriptMsgTest, UntypedPostAcceptsNil)
{
    ASSERT_TRUE(dmScriptTest::RunString(L, "msg.post('.', 'custom')\nmsg.post('.', 'custom', nil)"));
    ASSERT_EQ(2u, dmMessage::Consume(m_DefaultURL.m_Socket));
}

static void CheckPostedURLPaths(dmMessage::Message* message, void*)
{
    EXPECT_EQ(dmHashString64("/target"), message->m_Receiver.m_Path);
    EXPECT_EQ(dmHashString64("/sender"), message->m_Sender.m_Path);
}

// An extension may reuse the receiver userdata to return its sender URL. Each address must keep its own path.
TEST_F(ScriptMsgTest, PostCopiesReceiverBeforeReadingSender)
{
    luaL_getmetatable(L, "ScriptMsgTest");
    lua_setglobal(L, "instance_meta");
    const char script[] =
        "local target = msg.url('default_socket:/target')\n"
        "local reads = 0\n"
        "function instance_meta.__get_url()\n"
        "    reads = reads + 1\n"
        "    target.path = hash('/sender')\n"
        "    return target\n"
        "end\n"
        "msg.post(target, 'probe')\n"
        "assert(reads == 1)";
    ASSERT_TRUE(dmScriptTest::RunString(L, script));
    EXPECT_EQ(1u, dmMessage::Dispatch(m_DefaultURL.m_Socket, CheckPostedURLPaths, 0));
}

static void CheckPostedChoice(dmMessage::Message* message, void* context)
{
    const dmDDF::Descriptor* descriptor = TestScript::MessageChoice::m_DDFDescriptor;
    ASSERT_EQ(descriptor, (const dmDDF::Descriptor*)message->m_Descriptor);
    const TestScript::MessageChoice* payload = (const TestScript::MessageChoice*)message->m_Data;
    const uint32_t expected[] = { 1, 300, 3, 0, 0 };
    uint32_t index = (*(uint32_t*)context)++;
    ASSERT_LT(index, DM_ARRAY_SIZE(expected));
    ASSERT_EQ(expected[index], payload->m_ValueOneOfIndex);
    ASSERT_EQ(dmDDF::RESULT_OK, dmDDF::ResolvePointers(descriptor, message->m_Data));
    if (payload->m_ValueOneOfIndex == 1)
    {
        EXPECT_EQ(7u, payload->m_Value.m_Number);
    }
    else if (payload->m_ValueOneOfIndex == 300)
    {
        ASSERT_GE((uintptr_t)payload->m_Value.m_Text, (uintptr_t)message->m_Data + descriptor->m_Size);
        ASSERT_LE((uintptr_t)payload->m_Value.m_Text, (uintptr_t)message->m_Data + message->m_DataSize - 4);
        EXPECT_STREQ("abc", payload->m_Value.m_Text);
    }
    else if (payload->m_ValueOneOfIndex == 3)
    {
        EXPECT_EQ(9u, payload->m_Value.m_Child.m_UintValue);
    }
}

// Missing alternatives must not overwrite the posted value or change which member the receiver resolves.
TEST_F(ScriptMsgTest, PostOneOf)
{
    const char* script =
        "msg.post('.', 'message_choice', {number = 7})\n"
        "msg.post('.', 'message_choice', {text = 'abc'})\n"
        "msg.post('.', 'message_choice', {child = {uint_value = 9}})\n"
        "msg.post('.', 'message_choice', {})\n"
        "msg.post('.', 'message_choice')";
    ASSERT_TRUE(dmScriptTest::RunString(L, script));
    uint32_t index = 0;
    ASSERT_EQ(5u, dmMessage::Dispatch(m_DefaultURL.m_Socket, CheckPostedChoice, &index));
}

// Reject a second oneof field before it consumes message space or overwrites the first choice.
TEST_F(ScriptMsgTest, RejectConflictingOneOfFields)
{
    const char* script =
        "local function check(payload, expected)\n"
        "    local ok, err = pcall(msg.post, '.', 'message_choice', payload)\n"
        "    assert(not ok, 'msg.post accepted conflicting oneof fields')\n"
        "    assert(err:find(expected, 1, true), err)\n"
        "end\n"
        "check({text = string.rep('x', 100), child = {uint_value = 9}}, \"Cannot set both 'text' and 'child' in the same oneof.\")\n"
        "check({number = 0, text = string.rep('x', 4096)}, \"Cannot set both 'number' and 'text' in the same oneof.\")";
    ASSERT_TRUE(dmScriptTest::RunString(L, script));
    ASSERT_EQ(0u, dmMessage::Consume(m_DefaultURL.m_Socket));
}

static void PushPostedValue(dmMessage::Message* message, void* context)
{
    const dmDDF::Descriptor* descriptor = dmStructDDF::Value::m_DDFDescriptor;
    ASSERT_EQ(descriptor, (const dmDDF::Descriptor*)message->m_Descriptor);
    dmScript::PushDDF((lua_State*)context, descriptor, (const char*)message->m_Data, true);
}

// Nested lists must round-trip even when the parent tables occupy more than LUA_MINSTACK slots.
TEST_F(ScriptMsgTest, PostNestedLists)
{
    int top = lua_gettop(L);
    const char script[] =
        "local depth = 24\n"
        "local value = {bool = true}\n"
        "for i = 1, depth do value = {list = {values = {value}}} end\n"
        "msg.post('.', 'value', value)\n"
        "return function(received)\n"
        "    for i = 1, depth do received = received.list.values[1] end\n"
        "    assert(received.bool == true)\n"
        "end";
    ASSERT_TRUE(dmScriptTest::RunString(L, script));

    // Decode on a fresh stack so the encoder's stack growth cannot mask a missing decoder check.
    lua_State* receiver = lua_newthread(L);
    ASSERT_EQ(1u, dmMessage::Dispatch(m_DefaultURL.m_Socket, PushPostedValue, receiver));
    ASSERT_EQ(1, lua_gettop(receiver));
    lua_xmove(receiver, L, 1);
    lua_remove(L, -2); // Remove the thread, keeping the decoded value.

    ASSERT_EQ(top + 2, lua_gettop(L));
    ASSERT_EQ(0, dmScript::PCall(L, 1, 0));
    ASSERT_EQ(top, lua_gettop(L));
}

// Fieldless messages accept tables, while messages with fields still apply defaults and require mandatory values.
TEST_F(ScriptMsgTest, TypedPostPayloads)
{
    ASSERT_TRUE(dmScriptTest::RunString(L,
                                        "msg.post('.', 'empty_msg', {ignored = true})\n"
                                        "assert(not pcall(msg.post, '.', 'empty_msg', nil))\n"
                                        "assert(not pcall(msg.post, '.', 'empty_msg', false))\n"
                                        "assert(not pcall(msg.post, '.', 'sub_msg'))\n"
                                        "assert(not pcall(msg.post, '.', 'repeated_container'))\n"
                                        "assert(not pcall(msg.post, '.', 'default_value', nil))\n"
                                        "assert(not pcall(msg.post, '.', 'sub_msg', nil))"));
    uint32_t value = 0;
    ASSERT_EQ(1u, dmMessage::Dispatch(m_DefaultURL.m_Socket, DispatchCallbackDDF, &value));
    ASSERT_EQ(2u, value);

    ASSERT_TRUE(dmScriptTest::RunString(L, "msg.post('.', 'default_value')"));
    ASSERT_EQ(1u, dmMessage::Dispatch(m_DefaultURL.m_Socket, DispatchCallbackDDF, &value));
    ASSERT_EQ(10u, value);
}

// Both omitted payloads and empty tables must reach settings.scale and fail before dispatch.
// Supplying the child still requires its priority field.
TEST_F(ScriptMsgTest, RejectUnsupportedNativeDefaults)
{
    const char* script =
        "local function check_unsupported(id, field, ...)\n"
        "    local ok, err = pcall(msg.post, '.', id, ...)\n"
        "    assert(not ok, 'msg.post accepted an unsupported field in ' .. id)\n"
        "    assert(err:find('Unsupported type', 1, true) and err:find('field ' .. field, 1, true), err)\n"
        "end\n"
        "check_unsupported('settings', 'scale')\n"
        "check_unsupported('native_int64_defaults', 'offset')\n"
        "check_unsupported('native_defaults', 'scale')\n"
        "check_unsupported('native_defaults', 'scale', {})\n"
        "check_unsupported('unsupported_omitted_child', 'data')\n"
        "local ok, err = pcall(msg.post, '.', 'native_defaults', {child = {}})\n"
        "assert(not ok and err:find('Field priority not specified in table', 1, true))";
    ASSERT_TRUE(dmScriptTest::RunString(L, script));
    ASSERT_EQ(0u, dmMessage::Consume(m_DefaultURL.m_Socket));
}

static void CheckPostedNestedDefaults(dmMessage::Message* message, void* context)
{
    const dmDDF::Descriptor* descriptor = TestScript::NestedDefaults::m_DDFDescriptor;
    ASSERT_EQ(descriptor, (const dmDDF::Descriptor*)message->m_Descriptor);
    lua_State* L = (lua_State*)context;
    dmScript::PushDDF(L, descriptor, (const char*)message->m_Data, true);
    lua_getfield(L, -1, "child");
    lua_getfield(L, -1, "leaf");
    lua_getfield(L, -1, "title");
    ASSERT_STREQ("abc", lua_tostring(L, -1));
    lua_pop(L, 4);

    ASSERT_EQ(dmDDF::RESULT_OK, dmDDF::ResolvePointers(descriptor, message->m_Data));
    const TestScript::NestedDefaults* payload = (const TestScript::NestedDefaults*)message->m_Data;
    ASSERT_EQ(0u, payload->m_Child.m_Values.m_Count);
    ASSERT_STREQ("", payload->m_Child.m_Name);
    ASSERT_STREQ("abc", payload->m_Child.m_Leaf.m_Title);
}

// Dispatch must preserve a supported nested default for both Lua decoding and native payload access.
TEST_F(ScriptMsgTest, DispatchNestedDefaults)
{
    ASSERT_TRUE(dmScriptTest::RunString(L, "msg.post('.', 'nested_defaults')"));
    ASSERT_EQ(1u, dmMessage::Dispatch(m_DefaultURL.m_Socket, CheckPostedNestedDefaults, L));
}

TEST_F(ScriptMsgTest, TestFailPost)
{
    int top = lua_gettop(L);

    dmMessage::HSocket socket;
    ASSERT_EQ(dmMessage::RESULT_OK, dmMessage::NewSocket("socket", &socket));

    ASSERT_FALSE(dmScriptTest::RunString(L,
        "msg.post(\"socket2:\", \"sub_msg\", {uint_value = 1})\n"
        ));

    ASSERT_FALSE(dmScriptTest::RunString(L,
        "msg.post(\"#:\", \"sub_msg\", {uint_value = 1})\n"
        ));

    ASSERT_FALSE(dmScriptTest::RunString(L,
        "msg.post(\"::\", \"sub_msg\", {uint_value = 1})\n"
        ));

    ASSERT_FALSE(dmScriptTest::RunString(L,
        "msg.post(nil, \"sub_msg\", {uint_value = 1})\n"
        ));

    ASSERT_EQ(dmMessage::RESULT_OK, dmMessage::DeleteSocket(socket));

    ASSERT_EQ(top+4, lua_gettop(L));
    lua_pop(L, lua_gettop(L)-top);
}


TEST_F(ScriptMsgTest, TestURLCreateBeforeSocket)
{
    int top = lua_gettop(L);

    dmHashEnableReverseHash(true);

    ASSERT_FALSE(dmScriptTest::RunString(L,
        "local url = msg.url(\"socket:\")"
        "msg.post(url, \"table\", {uint_value = 1})\n"
        ));

    dmMessage::HSocket socket;
    ASSERT_EQ(dmMessage::RESULT_OK, dmMessage::NewSocket("socket", &socket));

    ASSERT_TRUE(dmScriptTest::RunString(L,
        "local url = msg.url(\"socket:\")"
        "msg.post(url, \"table\", {uint_value = 2})\n"
        ));
    TableUserData user_data;
    user_data.L = L;
    user_data.m_TestValue = 0;
    user_data.m_URL.m_Socket = socket;
    ASSERT_EQ(1u, dmMessage::Dispatch(socket, DispatchCallbackTable, &user_data));
    ASSERT_EQ(2u, user_data.m_TestValue);

    ASSERT_EQ(dmMessage::RESULT_OK, dmMessage::DeleteSocket(socket));

    ASSERT_FALSE(dmScriptTest::RunString(L,
        "local url = msg.url(\"socket:\")"
        "msg.post(url, \"table\", {uint_value = 1})\n"
        ));

    ASSERT_EQ(top+2, lua_gettop(L));
    lua_pop(L, lua_gettop(L)-top);
}


TEST_F(ScriptMsgTest, TestPerf)
{
    uint64_t time = dmTime::GetMonotonicTime();
    uint32_t count = 10000;
    char program[256];
    dmSnPrintf(program, 256,
        "local count = %u\n"
        "for i = 1,count do\n"
        "    msg.post(\"test_path\", \"table\", {uint_value = 1})\n"
        "end\n",
        count);
    ASSERT_TRUE(dmScriptTest::RunString(L, program));
    time = dmTime::GetMonotonicTime() - time;
    printf("Time per post: %.4f\n", time / (double)count);
}

TEST_F(ScriptMsgTest, TestPostDeletedSocket)
{
    dmMessage::HSocket socket;
    ASSERT_EQ(dmMessage::RESULT_OK, dmMessage::NewSocket("test_socket", &socket));

    ASSERT_TRUE(dmScriptTest::RunString(L, "test_url = msg.url(\"test_socket:\")"));
    ASSERT_TRUE(dmScriptTest::RunString(L, "msg.post(test_url, \"test_message\")"));

    ASSERT_EQ(1u, dmMessage::Consume(socket));

    dmMessage::DeleteSocket(socket);

    ASSERT_FALSE(dmScriptTest::RunString(L, "msg.post(test_url, \"test_message\")"));
}

int main(int argc, char **argv)
{
    dmHashEnableReverseHash(true);

    TestMainPlatformInit();
    dmLog::LogParams params;
    dmLog::LogInitialize(&params);
    dmDDF::RegisterAllTypes();

    jc_test_init(&argc, argv);
    int ret = jc_test_run_all();

    dmLog::LogFinalize();
    return ret;
}
