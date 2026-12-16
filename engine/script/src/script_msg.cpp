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

#include <stdint.h>
#include <string.h>

#include <dlib/dlib.h>
#include <dlib/dstrings.h>
#include <dlib/message.h>

#include <ddf/ddf.h>

extern "C"
{
#include <lua/lauxlib.h>
#include <lua/lualib.h>
}

namespace dmScript
{
#define SCRIPT_LIB_NAME "msg"
#define SCRIPT_TYPE_NAME_URL "url"

    /*# Messaging API documentation
     *
     * Functions for passing messages and constructing URL objects.
     *
     * @document
     * @name Message
     * @namespace msg
     * @language Lua
     */

    /*# Component URL
     *
     * A URL identifies a message endpoint in Defold. Its string form is
     * `[socket:][path][#fragment]`: the socket identifies a collection, the path
     * identifies a game object, and the fragment identifies a component. Missing
     * parts are resolved relative to the script that creates the URL.
     *
     * Create URLs with [ref:msg.url]. The `socket`, `path`, and `fragment`
     * components are exposed as [type:hash] values and can be inspected or
     * replaced individually. URLs are commonly passed to [ref:msg.post] and to
     * functions that address game objects or components.
     *
     * @class
     * @name url
     * @member socket [type:hash] socket component
     * @member path [type:hash] path component
     * @member fragment [type:hash] fragment component
     * @examples
     *
     * Create a relative URL for a component on the current game object:
     *
     * ```lua
     * local sprite_url = msg.url("#sprite")
     * msg.post(sprite_url, "disable")
     * print(sprite_url.fragment) --> hash: [sprite]
     * ```
     *
     * Create an absolute URL by specifying all three components:
     *
     * ```lua
     * local controller_url = msg.url("main:/player#controller")
     * print(controller_url) --> url: [main:/player#controller]
     * ```
     */

    const uint32_t MAX_MESSAGE_DATA_SIZE = 2048;

    const char* UrlToString(const dmMessage::URL* url, char* buffer, uint32_t buffer_size)
    {
        DM_HASH_REVERSE_MEM(hash_ctx, 512);
        *buffer = '\0';

        const char* unknown = "<unknown>";
        const char* socketname = 0;
        if (dmMessage::IsSocketValid(url->m_Socket))
        {
            // Backwards compatibility: If, for some reason, they want the socket name in Release mode, we keep this check
            const char* s = dmMessage::GetSocketName(url->m_Socket);
            socketname = s;
        }

        if( !socketname )
        {
            socketname = dmHashReverseSafe64Alloc(&hash_ctx, url->m_Socket);
        }

        dmStrlCpy(buffer, socketname ? socketname : unknown, buffer_size);
        dmStrlCat(buffer, ":", buffer_size);
        if (url->m_Path != 0)
        {
            const char* tmp = dmHashReverseSafe64Alloc(&hash_ctx, url->m_Path);
            dmStrlCat(buffer, tmp, buffer_size);
        }
        if (url->m_Fragment != 0)
        {
            const char* tmp = dmHashReverseSafe64Alloc(&hash_ctx, url->m_Fragment);
            dmStrlCat(buffer, "#", buffer_size);
            dmStrlCat(buffer, tmp, buffer_size);
        }
        return buffer;
    }

    static int URL_tostring(lua_State *L)
    {
        dmMessage::URL* url = (dmMessage::URL*)lua_touserdata(L, 1);
        char buffer[512];
        UrlToString(url, buffer, sizeof(buffer));
        lua_pushfstring(L, "%s: [%s]", SCRIPT_TYPE_NAME_URL, buffer);
        return 1;
    }

    static int URL_concat(lua_State *L)
    {
        const char* s = luaL_checkstring(L, 1);
        dmMessage::URL* url = CheckURL(L, 2);
        char buffer[512];
        UrlToString(url, buffer, sizeof(buffer));
        lua_pushfstring(L, "%s[%s]", s, buffer);
        return 1;
    }

    static int URL_index(lua_State *L)
    {
        dmMessage::URL* url = (dmMessage::URL*)lua_touserdata(L, 1);

        const char* key = luaL_checkstring(L, 2);
        if (strcmp("socket", key) == 0)
        {
            if (url->m_Socket != 0)
            {
                PushHash(L, url->m_Socket);
            }
            else
            {
                lua_pushnil(L);
            }
            return 1;
        }
        else if (strcmp("path", key) == 0)
        {
            if (url->m_Path != 0)
            {
                PushHash(L, url->m_Path);
            }
            else
            {
                lua_pushnil(L);
            }
            return 1;
        }
        else if (strcmp("fragment", key) == 0)
        {
            if (url->m_Fragment != 0)
            {
                PushHash(L, url->m_Fragment);
            }
            else
            {
                lua_pushnil(L);
            }
            return 1;
        }
        else
        {
            return luaL_error(L, "%s.%s only has fields socket, path, fragment.", SCRIPT_LIB_NAME, SCRIPT_TYPE_NAME_URL);
        }
    }

    static int URL_newindex(lua_State *L)
    {
        dmMessage::URL* url = (dmMessage::URL*)lua_touserdata(L, 1);

        const char* key = luaL_checkstring(L, 2);
        if (strcmp("socket", key) == 0)
        {
            dmhash_t* phash = dmScript::ToHash(L, 3);
            if (phash != 0)
            {
                url->m_Socket = *phash;
            }
            else if (lua_isstring(L, 3))
            {
                const char* socket_name = lua_tostring(L, 3);
                dmMessage::Result result = dmMessage::GetSocket(socket_name, &url->m_Socket);
                if (!(result == dmMessage::RESULT_OK || result == dmMessage::RESULT_NAME_OK_SOCKET_NOT_FOUND))
                {
                    if(result == dmMessage::RESULT_INVALID_SOCKET_NAME)
                    {
                        return luaL_error(L, "The socket '%s' name is invalid.", socket_name);
                    }
                    else
                    {
                        return luaL_error(L, "Error when getting socket '%s': %d.", socket_name, result);
                    }
                }
            }
            else if (lua_isnil(L, 3))
            {
                url->m_Socket = 0;
            }
            else
            {
                return luaL_error(L, "Invalid type for socket, must be number, string or nil.");
            }
        }
        else if (strcmp("path", key) == 0)
        {
            if (lua_isstring(L, 3))
            {
                url->m_Path = dmHashString64(lua_tostring(L, 3));
            }
            else if (lua_isnil(L, 3))
            {
                url->m_Path = 0;
            }
            else
            {
                dmhash_t* phash = dmScript::ToHash(L, 3);
                if (phash != 0)
                {
                    url->m_Path = *phash;
                }
                else
                {
                    return luaL_error(L, "Invalid type for path, must be hash, string or nil.");
                }
            }
        }
        else if (strcmp("fragment", key) == 0)
        {
            if (lua_isstring(L, 3))
            {
                url->m_Fragment = dmHashString64(lua_tostring(L, 3));
            }
            else if (lua_isnil(L, 3))
            {
                url->m_Fragment = 0;
            }
            else
            {
                dmhash_t* phash = dmScript::ToHash(L, 3);
                if (phash != 0)
                {
                    url->m_Fragment = *phash;
                }
                else
                {
                    return luaL_error(L, "Invalid type for fragment, must be hash, string or nil.");
                }
            }
        }
        else
        {
            return luaL_error(L, "%s.%s only has fields socket, path, fragment.", SCRIPT_LIB_NAME, SCRIPT_TYPE_NAME_URL);
        }
        return 0;
    }

    static int URL_eq(lua_State *L)
    {
        dmMessage::URL* url1 = (dmMessage::URL*)ToUserType(L, 1, TYPE_HASHES[SCRIPT_TYPE_URL]);
        dmMessage::URL* url2 = (dmMessage::URL*)ToUserType(L, 2, TYPE_HASHES[SCRIPT_TYPE_URL]);
        lua_pushboolean(L, url1 && url2 && url1->m_Socket == url2->m_Socket && url1->m_Path == url2->m_Path && url1->m_Fragment == url2->m_Fragment);
        return 1;
    }

    static const luaL_reg URL_methods[] =
    {
        {0,0}
    };

    static const luaL_reg URL_meta[] =
    {
        {"__tostring",  URL_tostring},
        {"__concat",    URL_concat},
        {"__index",     URL_index},
        {"__newindex",  URL_newindex},
        {"__eq",        URL_eq},
        {0,0}
    };

    /*# creates a new URL
     * This is equivalent to `msg.url(nil)` or `msg.url("#")`, which creates an url to the current
     * script component.
     *
     * @name msg.url
     * @return url [type:url] a new URL
     * @examples
     *
     * Create a new URL which will address the current script:
     *
     * ```lua
     * local my_url = msg.url()
     * print(my_url) --> url: [current_collection:/my_instance#my_component]
     * ```
     */

    /*# creates a new URL from a string
     * The format of the string must be `[socket:][path][#fragment]`, which is similar to a HTTP URL.
     * When addressing instances:
     *
     * - `socket` is the name of a valid world (a collection)
     * - `path` is the id of the instance, which can either be relative the instance of the calling script or global
     * - `fragment` would be the id of the desired component
     *
     * In addition, the following shorthands are available:
     *
     * - `"."` the current game object
     * - `"#"` the current component
     *
     * @name msg.url
     * @param urlstring [type:string] string to create the url from
     * @return url [type:url] a new URL
     * @examples
     *
     * ```lua
     * local my_url = msg.url("#my_component")
     * print(my_url) --> url: [current_collection:/my_instance#my_component]
     *
     * local my_url = msg.url("my_collection:/my_sub_collection/my_instance#my_component")
     * print(my_url) --> url: [my_collection:/my_sub_collection/my_instance#my_component]
     *
     * local my_url = msg.url("my_socket:")
     * print(my_url) --> url: [my_collection:]
     * ```
     */

    /*# creates a new URL from separate arguments
     *
     * @name msg.url
     * @param [socket] [type:string|hash] socket of the URL
     * @param [path] [type:string|hash] path of the URL
     * @param [fragment] [type:string|hash] fragment of the URL
     * @return url [type:url] a new URL
     * @examples
     *
     * ```lua
     * local my_socket = "main" -- specify by valid name
     * local my_path = hash("/my_collection/my_gameobject") -- specify as string or hash
     * local my_fragment = "component" -- specify as string or hash
     * local my_url = msg.url(my_socket, my_path, my_fragment)
     *
     * print(my_url) --> url: [main:/my_collection/my_gameobject#component]
     * print(my_url.socket) --> 786443 (internal numeric value)
     * print(my_url.path) --> hash: [/my_collection/my_gameobject]
     * print(my_url.fragment) --> hash: [component]
     * ```
     */
    int URL_new(lua_State* L)
    {
        int top = lua_gettop(L);
        (void)top;
        dmMessage::URL url;
        dmMessage::ResetURL(&url);
        if (top < 2)
        {
            ResolveURL(L, 1, &url, 0x0);
        }
        else if (top == 3)
        {
            dmMessage::URL source;
            if (lua_isnil(L, 1))
            {
                dmMessage::ResetURL(&source);
                GetURL(L, &source);
            }
            if (!lua_isnil(L, 1))
            {
                dmhash_t* phash = dmScript::ToHash(L, 1);
                if (phash != 0)
                {
                    url.m_Socket = *phash;
                }
                else
                {
                    const char* s = lua_tostring(L, 1);
                    dmMessage::Result result = dmMessage::GetSocket(s, &url.m_Socket);
                    switch (result)
                    {
                        case dmMessage::RESULT_OK:
                        case dmMessage::RESULT_NAME_OK_SOCKET_NOT_FOUND:
                            break;
                        case dmMessage::RESULT_INVALID_SOCKET_NAME:
                            return luaL_error(L, "The socket '%s' name is invalid.", s);
                        default:
                            return luaL_error(L, "Error when getting socket '%s': %d.", s, result);
                    }
                }
            }
            else
            {
                url.m_Socket = source.m_Socket;
            }
            if (!lua_isnil(L, 2))
            {
                if (lua_isstring(L, 2))
                {
                    const char* path = lua_tostring(L, 2);
                    if (lua_isnil(L, 1) || (lua_isstring(L, 1) && *lua_tostring(L, 1) == '\0'))
                    {
                        size_t path_size = strlen(path);
                        if (path_size > 0)
                        {
                            ResolvePath(L, path, path_size, url.m_Path);
                        }
                        else
                        {
                            dmMessage::URL default_url;
                            dmMessage::ResetURL(&default_url);
                            GetURL(L, &default_url);
                            url.m_Path = default_url.m_Path;
                        }
                    }
                    else
                    {
                        url.m_Path = dmHashString64(path);
                    }
                }
                else
                {
                    url.m_Path = CheckHash(L, 2);
                }
            }
            else
            {
                if (lua_isnil(L, 1))
                {
                    url.m_Path = source.m_Path;
                }
                else if (!lua_isnil(L, 3))
                {
                    return luaL_error(L, "Can't resolve id with specified socket and fragment.");
                }
            }
            if (!lua_isnil(L, 3))
            {
                if (lua_isstring(L, 3))
                {
                    url.m_Fragment = dmHashString64(lua_tostring(L, 3));
                }
                else
                {
                    url.m_Fragment = CheckHash(L, 3);
                }
            }
            else
            {
                if (lua_isnil(L, 1) && lua_isnil(L, 2))
                {
                    url.m_Fragment = source.m_Fragment;
                }
                else
                {
                    url.m_Fragment = 0;
                }
            }
        }
        else if (top > 0)
        {
            luaL_error(L, "Only %s.%s(), %s.%s(\"[socket:][path][#fragment]\") or %s.%s(socket, path, fragment) is supported.", SCRIPT_LIB_NAME, SCRIPT_TYPE_NAME_URL, SCRIPT_LIB_NAME, SCRIPT_TYPE_NAME_URL, SCRIPT_LIB_NAME, SCRIPT_TYPE_NAME_URL);
        }
        PushURL(L, url);
        assert(top + 1 == lua_gettop(L));
        return 1;
    }

    /*# posts a message to a receiving URL
     *
     * Post a message to a receiving URL. The most common case is to send messages
     * to a component. If the component part of the receiver is omitted, the message
     * is broadcast to all components in the game object.
     *
     * The following receiver shorthands are available:
     *
     * - `"."` the current game object
     * - `"#"` the current component
     *
     * [icon:attention] There is a 2 kilobyte limit to the message parameter table size.
     *
     * @name msg.post
     * @param receiver [type:string|url|hash] The receiver must be a string in URL-format, a URL object or a hashed string.
     * @param message_id [type:string|hash] The id must be a string or a hashed string.
     * @param [message] [type:table<any, any>|nil] A Lua table with message parameters.
     * For typed messages such as `enable`, this argument must be a table if supplied.
     * Omitting it is equivalent to passing `{}`. Repeated fields require a table
     * even when empty. For example, pass `{ values = {} }` for an empty `values` list.
     * Untyped custom messages also accept `nil`.
     * @examples
     *
     * Send "enable" to the sprite "my_sprite" in "my_gameobject":
     *
     * ```lua
     * msg.post("my_gameobject#my_sprite", "enable")
     * ```
     *
     * Send a "my_message" to an url with some additional data:
     *
     * ```lua
     * local params = {my_parameter = "my_value"}
     * msg.post(my_url, "my_message", params)
     * ```
     */
    int Msg_Post(lua_State* L)
    {
        int top = lua_gettop(L);
        if (lua_isnil(L, 1))
        {
            return luaL_error(L, "The receiver shouldn't be `nil`");
        }

        dmMessage::URL receiver;
        dmMessage::URL sender;
        ResolveURL(L, 1, &receiver, &sender);

        dmhash_t message_id;
        if (lua_isstring(L, 2))
        {
            message_id = dmHashString64(lua_tostring(L, 2));
        }
        else
        {
            message_id = CheckHash(L, 2);
        }

        char DM_ALIGNED(16) data[MAX_MESSAGE_DATA_SIZE];
        uint32_t data_size = 0;


        const dmDDF::Descriptor* desc = dmDDF::GetDescriptorFromHash(message_id);
        if (desc != 0)
        {
            if (desc->m_Size > MAX_MESSAGE_DATA_SIZE)
            {
                return luaL_error(L, "The message is too large to be sent (%d bytes, max is %d).", desc->m_Size, MAX_MESSAGE_DATA_SIZE);
            }

            if (desc->m_FieldCount == 0)
            {
                if (top > 2)
                {
                    luaL_checktype(L, 3, LUA_TTABLE);
                }

                // Empty DDF structs can still occupy a byte in the native message.
                data_size = desc->m_Size;
                memset(data, 0, data_size);
            }
            else if (top > 2)
            {
                data_size = dmScript::CheckDDF(L, desc, data, MAX_MESSAGE_DATA_SIZE, 3);
            }
            else
            {
                data_size = dmScript::CheckDDFDefaults(L, desc, data, MAX_MESSAGE_DATA_SIZE);
            }
        }
        else if (top > 2)
        {
            if (!lua_isnil(L, 3))
            {
                data_size = dmScript::CheckTable(L, data, MAX_MESSAGE_DATA_SIZE, 3);
            }
        }

        assert(top == lua_gettop(L));

        dmMessage::Result result = dmMessage::Post(&sender, &receiver, message_id, 0, (uintptr_t) desc, data, data_size, 0);
        if (result == dmMessage::RESULT_SOCKET_NOT_FOUND)
        {
            char receiver_buffer[512];
            UrlToString(&receiver, receiver_buffer, sizeof(receiver_buffer));
            char sender_buffer[512];
            UrlToString(&sender, sender_buffer, sizeof(sender_buffer));
            return luaL_error(L, "Could not find socket '%s' when sending message '%s' from '%s' to '%s'.", dmHashReverseSafe64(receiver.m_Socket), dmHashReverseSafe64(message_id), sender_buffer, receiver_buffer);
        }
        else if (result != dmMessage::RESULT_OK)
        {
            return luaL_error(L, "Could not send message to %s.", dmMessage::GetSocketName(receiver.m_Socket));
        }

        return 0;
    }

    static const luaL_reg ScriptMsg_methods[] =
    {
        {SCRIPT_TYPE_NAME_URL, URL_new},
        {"post", Msg_Post},
        {0, 0}
    };

    void InitializeMsg(lua_State* L)
    {
        int top = lua_gettop(L);

        TYPE_HASHES[SCRIPT_TYPE_URL] = dmScript::RegisterUserType(L, SCRIPT_TYPE_NAME_URL, URL_methods, URL_meta);

        luaL_register(L, SCRIPT_LIB_NAME, ScriptMsg_methods);
        lua_pop(L, 1);

        assert(top == lua_gettop(L));
    }

    void PushURL(lua_State* L, const dmMessage::URL& url)
    {
        dmMessage::URL* urlp = (dmMessage::URL*)lua_newuserdata(L, sizeof(dmMessage::URL));
        *urlp = url;
        luaL_getmetatable(L, SCRIPT_TYPE_NAME_URL);
        lua_setmetatable(L, -2);
    }

    bool IsURL(lua_State *L, int index)
    {
        return dmScript::GetUserType(L, index) == TYPE_HASHES[SCRIPT_TYPE_URL];
    }

    dmMessage::URL* ToURL(lua_State* L, int index)
    {
        return (dmMessage::URL*)dmScript::ToUserType(L, index, TYPE_HASHES[SCRIPT_TYPE_URL]);
    }

    dmMessage::URL* CheckURL(lua_State* L, int index)
    {
        return (dmMessage::URL*)dmScript::CheckUserType(L, index, TYPE_HASHES[SCRIPT_TYPE_URL], 0);
    }

    bool GetURL(lua_State* L, dmMessage::URL* out_url)
    {
        return GetURL(L, *out_url);
    }

    static bool ResolveURLInternal(const char* url, dmMessage::URL* out_url, const dmMessage::URL* default_url)
    {
        // Special handling for "." which means default socket + path
        if (url[0] == '.' && url[1] == '\0')
        {
            out_url->m_Socket = default_url->m_Socket;
            out_url->m_Path = default_url->m_Path;
            return true;
        }
        // Special handling for "#" which means default socket + path + fragment
        if (url[0] == '#' && url[1] == '\0')
        {
            *out_url = *default_url;
            return true;
        }

        return false;
    }

    static void ResolveLuaPath(void* user_data, const char* path, uint32_t path_size, dmhash_t* out_hash)
    {
        ResolvePath((lua_State*)user_data, path, path_size, *out_hash);
    }

    struct LuaPathContext
    {
        lua_State* m_L;
        int        m_InstanceIndex;
    };

    static void ResolveLuaInstancePath(void* user_data, const char* path, uint32_t path_size, dmhash_t* out_hash)
    {
        LuaPathContext* caller = (LuaPathContext*)user_data;
        ResolvePath(caller->m_L, caller->m_InstanceIndex, path, path_size, *out_hash);
    }

    static dmMessage::Result ResolveParsedURL(const dmMessage::StringURL& string_url, dmMessage::URL* out_url, const dmMessage::URL* default_url,
                                              URLPathResolver resolve_path, void* user_data)
    {
        assert(out_url->_reserved == 0);
        if (string_url.m_SocketSize > 0)
        {
            char socket_name[64];
            if (string_url.m_SocketSize >= sizeof(socket_name))
            {
                return dmMessage::RESULT_INVALID_SOCKET_NAME;
            }

            memcpy(socket_name, string_url.m_Socket, string_url.m_SocketSize);
            socket_name[string_url.m_SocketSize] = '\0';
            dmMessage::Result result = dmMessage::GetSocket(socket_name, &out_url->m_Socket);
            if (!(result == dmMessage::RESULT_OK || result == dmMessage::RESULT_NAME_OK_SOCKET_NOT_FOUND))
            {
                return result;
            }
            out_url->m_Path = dmHashBuffer64(string_url.m_Path, string_url.m_PathSize);
        }
        else
        {
            out_url->m_Socket = default_url->m_Socket;
            if (string_url.m_PathSize > 0)
            {
                resolve_path(user_data, string_url.m_Path, string_url.m_PathSize, &out_url->m_Path);
            }
            else
            {
                out_url->m_Path = default_url->m_Path;
            }
        }
        if (string_url.m_FragmentSize > 0)
        {
            out_url->m_Fragment = dmHashBuffer64(string_url.m_Fragment, string_url.m_FragmentSize);
        }
        else if (string_url.m_SocketSize == 0 && string_url.m_PathSize == 0)
        {
            out_url->m_Fragment = default_url->m_Fragment;
        }
        else
        {
            out_url->m_Fragment = 0;
        }
        return dmMessage::RESULT_OK;
    }

    dmMessage::Result ResolveURL(lua_State* L, const char* url, dmMessage::URL* out_url, dmMessage::URL* default_url)
    {
        if (ResolveURLInternal(url, out_url, default_url))
        {
            return dmMessage::RESULT_OK;
        }

        dmMessage::StringURL string_url;
        dmMessage::Result result = dmMessage::ParseURL(url, &string_url);
        if (result != dmMessage::RESULT_OK)
        {
            return result;
        }

        return ResolveParsedURL(string_url, out_url, default_url, ResolveLuaPath, L);
    }

    static bool IsURLGlobal(const dmMessage::StringURL& url)
    {
        return url.m_SocketSize > 0 && url.m_PathSize > 0 && *url.m_Path == '/';
    }

    const dmhash_t* ToURLPath(lua_State* L, int index, const dmMessage::URL** out_url)
    {
        uint32_t type = GetUserType(L, index);
        *out_url = 0;
        if (type == GetHashUserType())
        {
            return (const dmhash_t*)lua_touserdata(L, index);
        }

        if (type == TYPE_HASHES[SCRIPT_TYPE_URL])
        {
            *out_url = (const dmMessage::URL*)lua_touserdata(L, index);
            return &(*out_url)->m_Path;
        }

        return 0;
    }

    static URLResolveResult ResolveURLArgument(lua_State* L, int index, dmMessage::URL* out_url, const dmMessage::URL* sender,
                                               dmMessage::URL* out_sender, URLPathResolver resolve_path, void* user_data)
    {
        const dmhash_t* path = 0;
        const dmMessage::URL* target = 0;
        int type = lua_type(L, index);
        if (type == LUA_TUSERDATA)
        {
            path = ToURLPath(L, index, &target);
            if (target)
            {
                // A custom __get_url can reuse this userdata for the sender.
                *out_url = *target;
            }
        }

        if (out_sender)
        {
            GetURL(L, out_sender);
            sender = out_sender;
        }

        if (target)
        {
            return URL_RESOLVE_OK;
        }

        const char* url = 0;
        dmMessage::StringURL string_url;
        if (type == LUA_TSTRING || type == LUA_TNUMBER)
        {
            url = lua_tostring(L, index);
            if (dmMessage::ParseURL(url, &string_url) != dmMessage::RESULT_OK)
            {
                return URL_RESOLVE_INVALID_TYPE;
            }
        }
        else if (!path && type != LUA_TNIL && type != LUA_TNONE)
        {
            return URL_RESOLVE_INVALID_TYPE;
        }

        dmMessage::URL default_url;
        if (!sender)
        {
            if (!url || !IsURLGlobal(string_url))
            {
                GetURL(L, &default_url);
            }

            sender = &default_url;
        }

        dmMessage::URL receiver;
        if (url)
        {
            if (!ResolveURLInternal(url, &receiver, sender))
            {
                dmMessage::Result result = ResolveParsedURL(string_url, &receiver, sender, resolve_path, user_data);
                if (result == dmMessage::RESULT_INVALID_SOCKET_NAME)
                {
                    return URL_RESOLVE_INVALID_SOCKET;
                }

                if (result != dmMessage::RESULT_OK)
                {
                    return URL_RESOLVE_SOCKET_NOT_FOUND;
                }
            }
        }
        else if (path)
        {
            receiver.m_Socket = sender->m_Socket;
            receiver.m_Path = *path;
        }
        else
        {
            receiver = *sender;
        }

        *out_url = receiver;
        return URL_RESOLVE_OK;
    }

    URLResolveResult TryResolveURL(lua_State* L, int index, dmMessage::URL* receiver, const URLResolveParams& params)
    {
        if (params.m_ResolvePath)
        {
            return ResolveURLArgument(L, index, receiver, &params.m_Sender, 0, params.m_ResolvePath, params.m_UserData);
        }

        if (!params.m_InstanceIndex)
        {
            return URL_RESOLVE_NO_SENDER;
        }

        LuaPathContext caller = { L, params.m_InstanceIndex };
        return ResolveURLArgument(L, index, receiver, &params.m_Sender, 0, ResolveLuaInstancePath, &caller);
    }

    URLResolveResult TryResolveURL(lua_State* L, int index, dmMessage::URL* receiver, dmMessage::URL* sender)
    {
        assert(sender);
        // Anchor the target (including an omitted argument) before pushing the caller.
        lua_pushvalue(L, index);
        GetInstance(L);
        int self = lua_gettop(L);
        URLResolveParams params;
        GetLuaURLResolveParams(L, self, GetUserType(L, self), &params);
        URLResolveResult result = TryResolveURL(L, -2, receiver, params);
        lua_pop(L, 2);
        if (result == URL_RESOLVE_OK)
        {
            *sender = params.m_Sender;
        }

        return result;
    }

    int RaiseURLResolveError(lua_State* L, int index, URLResolveResult result)
    {
        switch (result)
        {
            case URL_RESOLVE_NO_SENDER:
            {
                return luaL_error(L, "function called is not available from this script-type.");
            }
            case URL_RESOLVE_INVALID_SOCKET:
            {
                return luaL_error(L, "The socket name in '%s' is invalid.", lua_tostring(L, index));
            }
            case URL_RESOLVE_SOCKET_NOT_FOUND:
            {
                return luaL_error(L, "The socket in '%s' could not be found.", lua_tostring(L, index));
            }
            case URL_RESOLVE_INVALID_TYPE:
            {
                return luaL_typerror(L, index, SCRIPT_TYPE_NAME_URL);
            }
            case URL_RESOLVE_OK:
            {
                return 0;
            }
        }

        assert(false);
        return 0;
    }

    int ResolveURL(lua_State* L, int index, dmMessage::URL* out_url, dmMessage::URL* out_default_url)
    {
        dmMessage::URL sender;
        URLResolveResult result = ResolveURLArgument(L, index, out_url, 0, out_default_url ? &sender : 0, ResolveLuaPath, L);
        if (result != URL_RESOLVE_OK)
        {
            return RaiseURLResolveError(L, index, result);
        }

        if (out_default_url)
        {
            *out_default_url = sender;
        }

        return 0;
    }

    void ResolveURL(lua_State* L, int index, dmMessage::URL* receiver, const URLResolveParams& params)
    {
        URLResolveResult result = TryResolveURL(L, index, receiver, params);
        if (result != URL_RESOLVE_OK)
        {
            RaiseURLResolveError(L, index, result);
        }
    }

#undef SCRIPT_LIB_NAME
#undef SCRIPT_TYPE_NAME_URL
}
