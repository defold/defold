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

#include <float.h>
#include <stdio.h>
#include <assert.h>
#include <ctype.h>
#include <stdlib.h>
#include <string.h>

#include <dmsdk/dlib/configfile.h>
#include <dmsdk/engine/engine_event.hpp>
#include <dmsdk/gameobject/script.h>

#include <ddf/ddf.h>
#include <dlib/array.h>
#include <dlib/dstrings.h>
#include <dlib/hash.h>
#include <dlib/http_ddf.h>
#include <dlib/http/http_cache.h>
#include <dlib/http/http_internal.h>
#include <dlib/log.h>
#include <dlib/math.h>
#include <dlib/uri.h>

#include <script/script.h>

#include <extension/extension.hpp>

#include "script_http.h"

extern "C"
{
#include <lua/lauxlib.h>
#include <lua/lualib.h>
}

#include "script_http_util.h"

namespace dmGameSystem
{
    /*# HTTP API documentation
     *
     * Functions for performing HTTP and HTTPS requests.
     *
     * @document
     * @name HTTP
     * @namespace http
     * @language Lua
     */

    static HttpService* g_Service = 0;
    static uint64_t     g_Timeout = 0;
    static uint64_t     g_StallTimeout = 0;
    static const char*  SCRIPT_HTTP_SERVICE_CONTEXT_NAME = HTTP_SERVICE_CONTEXT_NAME;

    struct ScriptHttpRequest
    {
        ScriptHttpRequest()
            : m_Callback(0)
            , m_HttpRequest(0)
            , m_Handle(HTTP_REQUEST_HANDLE_INVALID)
        {
        }

        dmMessage::URL    m_Sender;
        uintptr_t         m_Callback;
        HttpRequest*      m_HttpRequest;
        HttpRequestHandle m_Handle;
        dmArray<char>     m_ResponseHeaders;
        dmArray<char>     m_Response;
    };

    static char* DuplicateString(const char* value)
    {
        return value ? strdup(value) : 0;
    }

    static void DestroyScriptHttpRequest(ScriptHttpRequest* request)
    {
        if (request)
        {
            if (request->m_HttpRequest)
            {
                HttpDeleteRequest(request->m_HttpRequest);
            }
            delete request;
        }
    }

    static void MessageDestroyCallback(dmMessage::Message* message)
    {
        dmHttpDDF::HttpResponse* response = (dmHttpDDF::HttpResponse*)message->m_Data;
        free((void*)response->m_Headers);
        free((void*)response->m_Response);
        free((void*)response->m_Path);
        free((void*)response->m_Url);
    }

    static bool CopyBuffer(const dmArray<char>& source, uint64_t* target)
    {
        *target = 0;
        if (source.Size() == 0)
        {
            return true;
        }

        void* copy = malloc(source.Size());
        if (!copy)
        {
            return false;
        }

        memcpy(copy, source.Begin(), source.Size());
        *target = (uint64_t)copy;
        return true;
    }

    static void FreeHttpResponse(dmHttpDDF::HttpResponse* response)
    {
        free((void*)response->m_Headers);
        free((void*)response->m_Response);
        free((void*)response->m_Path);
        free((void*)response->m_Url);
    }

    static void PostResponse(ScriptHttpRequest* request, const HttpResponseInfo* response)
    {
        const char*             path = HttpResponseGetPath(response);
        const char*             url = HttpResponseGetURL(response);

        dmHttpDDF::HttpResponse resp;
        memset(&resp, 0, sizeof(resp));
        resp.m_Status = HttpResponseGetStatusCode(response);
        resp.m_HeadersLength = request->m_ResponseHeaders.Size();
        resp.m_ResponseLength = request->m_Response.Size();
        resp.m_RangeStart = HttpResponseGetRangeStart(response);
        resp.m_RangeEnd = HttpResponseGetRangeEnd(response);
        resp.m_DocumentSize = HttpResponseGetDocumentSize(response);

        if (!CopyBuffer(request->m_ResponseHeaders, &resp.m_Headers))
        {
            dmLogWarning("Failed to allocate http-response headers.");
            return;
        }

        if (!CopyBuffer(request->m_Response, &resp.m_Response))
        {
            free((void*)resp.m_Headers);
            dmLogWarning("Failed to allocate http-response body.");
            return;
        }

        resp.m_Path = DuplicateString(path);
        resp.m_Url = DuplicateString(url);
        if ((path && !resp.m_Path) || (url && !resp.m_Url))
        {
            FreeHttpResponse(&resp);
            dmLogWarning("Failed to allocate http-response strings.");
            return;
        }

        // Shutdown can start while we copy the response. Serialize only the final post with it.
        dmMessage::Result result;
        {
            DM_MUTEX_SCOPED_LOCK(dmHttpService::GetRequestMutex(g_Service));
            if (dmHttpService::IsStopping(g_Service))
            {
                FreeHttpResponse(&resp);
                return;
            }

            result = dmMessage::Post(0, &request->m_Sender, dmHttpDDF::HttpResponse::m_DDFHash, 0, request->m_Callback, (uintptr_t)dmHttpDDF::HttpResponse::m_DDFDescriptor, &resp, sizeof(resp), MessageDestroyCallback);
        }

        if (result != dmMessage::RESULT_OK)
        {
            FreeHttpResponse(&resp);
            dmLogWarning("Failed to return http-response. Requester deleted?");
        }
    }

    static void PostProgress(ScriptHttpRequest* request, const HttpResponseInfo* response)
    {
        dmHttpDDF::HttpRequestProgress msg = {};
        msg.m_BytesSent = HttpResponseGetBytesSent(response);
        msg.m_BytesReceived = HttpResponseGetBytesReceived(response);
        msg.m_BytesTotal = HttpResponseGetBytesTotal(response);
        msg.m_Url = HttpResponseGetURL(response);

        dmGameObject::Result result;
        {
            DM_MUTEX_SCOPED_LOCK(dmHttpService::GetRequestMutex(g_Service));
            if (dmHttpService::IsStopping(g_Service))
            {
                return;
            }

            result = dmGameObject::PostDDF(&msg, 0, &request->m_Sender, request->m_Callback, false);
        }

        if (result != dmGameObject::RESULT_OK)
        {
            dmLogWarning("Failed to return http-progress. Requester deleted?");
        }
    }

    static HttpCallbackResult ResponseCallback(HttpRequest* http_request, void* user_data, const HttpResponseInfo* response)
    {
        ScriptHttpRequest* request = (ScriptHttpRequest*)user_data;
        (void)http_request;

        switch (HttpResponseGetEvent(response))
        {
            case HTTP_RESPONSE_EVENT_HEADER:
            {
                char newline = '\n';
                if (!dmHttpService::AppendResponseBuffer(request->m_ResponseHeaders, HttpResponseGetHeader(response), HttpResponseGetHeaderSize(response)) ||
                    !dmHttpService::AppendResponseBuffer(request->m_ResponseHeaders, &newline, 1))
                {
                    dmLogError("HTTP response headers exceed the maximum buffer size. Canceling request.");
                    return HTTP_CALLBACK_RESULT_CANCEL;
                }
            }
            break;

            case HTTP_RESPONSE_EVENT_DATA:
                if (!dmHttpService::AppendResponseBuffer(request->m_Response, HttpResponseGetData(response), HttpResponseGetDataSize(response), HttpResponseGetBytesTotal(response)))
                {
                    dmLogError("HTTP response body exceeds the maximum buffer size. Canceling request.");
                    return HTTP_CALLBACK_RESULT_CANCEL;
                }
                break;

            case HTTP_RESPONSE_EVENT_PROGRESS:
            {
                PostProgress(request, response);
                break;
            }

            case HTTP_RESPONSE_EVENT_COMPLETE:
            {
                if (!dmHttpService::IsStopping(g_Service))
                {
                    PostResponse(request, response);
                }

                request->m_HttpRequest = 0;
                DestroyScriptHttpRequest(request);
                break;
            }
        }

        return HTTP_CALLBACK_RESULT_CONTINUE;
    }

    static ScriptHttpRequest* NewScriptHttpRequest()
    {
        ScriptHttpRequest* request = new ScriptHttpRequest;
        if (!request)
        {
            return 0;
        }

        if (HttpNewRequest(&request->m_HttpRequest) != HTTP_RESULT_OK)
        {
            delete request;
            return 0;
        }

        if (HttpSetResponseCallback(request->m_HttpRequest, ResponseCallback, request) != HTTP_RESULT_OK)
        {
            DestroyScriptHttpRequest(request);
            return 0;
        }
        return request;
    }

    /*# HTTP response data
     * @struct
     * @name http.response
     * @member status [type:integer] response status
     * @member response? [type:string] response data when it is not saved to disk
     * @member headers? [type:table<string, string>] response headers for status 200 or 206
     * @member path? [type:string] destination path when the response is saved to disk
     * @member error? [type:string] unexpected error, such as a file I/O error
     * @member bytes_received? [type:integer] bytes transferred when progress reporting is enabled
     * @member bytes_total? [type:integer] total request size when progress reporting is enabled
     * @member range_start? [type:integer] requested-file start offset
     * @member range_end? [type:integer] requested-file end offset, inclusive
     * @member document_size? [type:integer] full requested-file size
     */

    /*# HTTP request options
     * @struct
     * @name http.request_options
     * @member timeout? [type:number] timeout in seconds for the complete request, including the response body. A transfer that takes longer fails, even if data arrives.
     * @member stall_timeout? [type:number] timeout in seconds without sent or received data. The request fails if the transfer stops for this long. It also limits the connection setup.
     * @member path? [type:string] absolute destination path; overwritten only for status 200
     * @member ignore_cache? [type:boolean] do not return cached data for status 304; unavailable on HTML5
     * @member chunked_transfer? [type:boolean] use chunked transfer encoding for HTTPS requests larger than 16 KB; defaults to true and is unavailable on HTML5
     * @member report_progress? [type:boolean] report transferred and total byte counts to the callback
     */

    /*# perform a HTTP/HTTPS request
     * Perform a HTTP/HTTPS request.
     *
     * [icon:attention] If no timeout value is passed, the configuration value "network.http_timeout" is used. If that is not set, the timeout value is `0` (which blocks indefinitely).
     *
     * [icon:attention] Timeout values above 2147 seconds are limited to 2147 seconds.
     *
     * [icon:attention] If no stall_timeout value is passed, the configuration value "network.http_stall_timeout" is used. If that is not set, the stall timeout value is `0` (disabled).
     * To limit unresponsive servers but let slow downloads complete, set a stall timeout and no total timeout.
     *
     * [icon:html5] If a request with post data has a stall timeout, cross-origin requests use a CORS preflight request.
     *
     * @name http.request
     * @param url [type:string] target url
     * @param method [type:string] HTTP/HTTPS method, e.g. "GET", "PUT", "POST" etc.
     * @param callback [type:fun(self:script_instance, id:hash, response:http.response)] response callback function
     *
     * `self`
     * : [type:script_instance] The current script instance
     *
     * `id`
     * : [type:hash] Internal message identifier. Do not use!
     *
     * @param [headers] [type:table<string, string>] optional table with custom headers
     * @param [post_data] [type:string] optional data to send
     * @param [options] [type:http.request_options] optional request options
     *
     * @examples
     *
     * Basic HTTP-GET request. The callback receives a table with the response
     * in the fields status, the response (the data) and headers (a table).
     *
     * ```lua
     * local function http_result(self, _, response)
     *     if response.bytes_total ~= nil then
     *         update_my_progress_bar(self, response.bytes_received / response.bytes_total)
     *     else
     *         print(response.status)
     *         print(response.response)
     *         pprint(response.headers)
     *     end
     * end
     *
     * function init(self)
     *     http.request("http://www.google.com", "GET", http_result, nil, nil, { report_progress = true })
     * end
     * ```
     */
    static int Http_Request(lua_State* L)
    {
        int            top = lua_gettop(L);

        dmMessage::URL sender;
        if (dmScript::GetURL(L, &sender))
        {
            const char*    url = luaL_checkstring(L, 1);
            const uint32_t max_url_len = dmURI::MAX_URI_LEN;
            const uint32_t url_len = (uint32_t)strlen(url);
            if (url_len > max_url_len)
            {
                assert(top == lua_gettop(L));
                return luaL_error(L, "http.request does not support URIs longer than %d characters.", max_url_len);
            }

            const char*    method = luaL_checkstring(L, 2);
            const uint32_t max_method_len = 16;
            const uint32_t method_len = (uint32_t)strlen(method);
            if (method_len > max_method_len)
            {
                assert(top == lua_gettop(L));
                return luaL_error(L, "http.request does not support request methods longer than %d characters.", max_method_len);
            }

            // The callback is called from CompScriptOnMessage in comp_script.cpp
            luaL_checktype(L, 3, LUA_TFUNCTION);
            lua_pushvalue(L, 3);
            // NOTE: By convention m_FunctionRef is offset by LUA_NOREF, in order to have 0 for "no function"
            int   callback = dmScript::RefInInstance(L) - LUA_NOREF;

            char* headers = 0;
            int   headers_length = 0;
            if (top > 3 && !lua_isnil(L, 4))
            {
                dmArray<char> h;
                h.SetCapacity(4 * 1024);

                luaL_checktype(L, 4, LUA_TTABLE);
                lua_pushvalue(L, 4);
                lua_pushnil(L);
                while (lua_next(L, -2))
                {
                    const char* attr = lua_tostring(L, -2);
                    const char* val = lua_tostring(L, -1);
                    if (attr && val)
                    {
                        uint32_t left = h.Capacity() - h.Size();
                        uint32_t required = strlen(attr) + strlen(val) + 2;
                        if (left < required)
                        {
                            h.OffsetCapacity(dmMath::Max(required, 1024U));
                        }
                        h.PushArray(attr, strlen(attr));
                        h.Push(':');
                        h.PushArray(val, strlen(val));
                        h.Push('\n');
                    }
                    else
                    {
                        // luaL_error would be nice but that would evade call to 'h' destructor
                        dmLogWarning("Ignoring non-string data passed as http request header data");
                    }
                    lua_pop(L, 1);
                }
                lua_pop(L, 1);

                headers = (char*)malloc(h.Size() + 1);
                if (!headers)
                {
                    return luaL_error(L, "Failed to create HTTP request headers");
                }
                memcpy(headers, h.Begin(), h.Size());
                headers[h.Size()] = '\0';
                headers_length = h.Size();
            }

            const char* request_data = 0;
            size_t      request_data_length = 0;
            if (top > 4 && !lua_isnil(L, 5))
            {
                size_t len;
                luaL_checktype(L, 5, LUA_TSTRING);
                request_data = luaL_checklstring(L, 5, &len);
                request_data_length = len;
                if (request_data_length > 0xffffffffU)
                {
                    free(headers);
                    return luaL_error(L, "http.request does not support request data larger than 4 GiB.");
                }
            }

            uint64_t    timeout = g_Timeout;
            uint64_t    stall_timeout = g_StallTimeout;
            const char* path = 0;
            const char* proxy = 0;
            bool        ignore_cache = false;
            bool        chunked_transfer = true;
            bool        report_progress = false;
            if (top > 5 && !lua_isnil(L, 6))
            {
                luaL_checktype(L, 6, LUA_TTABLE);
                lua_pushvalue(L, 6);
                lua_pushnil(L);
                while (lua_next(L, -2))
                {
                    const char* attr = lua_tostring(L, -2);
                    if (strcmp(attr, "timeout") == 0)
                    {
                        timeout = HttpTimeoutFromSeconds(luaL_checknumber(L, -1));
                    }
                    else if (strcmp(attr, "stall_timeout") == 0)
                    {
                        stall_timeout = HttpTimeoutFromSeconds(luaL_checknumber(L, -1));
                    }
                    else if (strcmp(attr, "path") == 0)
                    {
                        path = luaL_checkstring(L, -1);
                    }
                    else if (strcmp(attr, "ignore_cache") == 0)
                    {
                        ignore_cache = lua_toboolean(L, -1);
                    }
                    else if (strcmp(attr, "chunked_transfer") == 0)
                    {
                        chunked_transfer = lua_toboolean(L, -1);
                    }
                    else if (strcmp(attr, "report_progress") == 0)
                    {
                        report_progress = lua_toboolean(L, -1);
                    }
                    else if (strcmp(attr, "proxy") == 0)
                    {
                        proxy = luaL_checkstring(L, -1);
                    }

                    lua_pop(L, 1);
                }
                lua_pop(L, 1);
            }

            ScriptHttpRequest* request = NewScriptHttpRequest();
            if (!request)
            {
                free(headers);
                return luaL_error(L, "Failed to create HTTP request");
            }

            request->m_Sender = sender;
            request->m_Callback = (uintptr_t)callback;

            HttpResult r = HttpSetMethod(request->m_HttpRequest, method);
            if (r == HTTP_RESULT_OK)
            {
                r = HttpSetURL(request->m_HttpRequest, url);
            }
            if (r == HTTP_RESULT_OK && headers && headers_length > 0)
            {
                char* s;
                char* last;
                s = dmStrTok(headers, "\n", &last);
                while (s && r == HTTP_RESULT_OK)
                {
                    r = HttpAddHeader(request->m_HttpRequest, s);
                    s = dmStrTok(0, "\n", &last);
                }
            }
            free(headers);
            headers = 0;

            if (r == HTTP_RESULT_OK && request_data_length > 0)
            {
                r = HttpSetRequestBody(request->m_HttpRequest, request_data, (uint32_t)request_data_length);
            }
            if (r == HTTP_RESULT_OK)
            {
                r = HttpSetTimeout(request->m_HttpRequest, (uint32_t)timeout);
            }
            if (r == HTTP_RESULT_OK)
            {
                r = HttpSetStallTimeout(request->m_HttpRequest, (uint32_t)stall_timeout);
            }
            if (r == HTTP_RESULT_OK && path)
            {
                r = HttpSetResponsePath(request->m_HttpRequest, path);
            }
            if (r == HTTP_RESULT_OK && proxy)
            {
                r = HttpSetProxy(request->m_HttpRequest, proxy);
            }
            if (r == HTTP_RESULT_OK)
            {
                r = HttpSetIgnoreCache(request->m_HttpRequest, ignore_cache);
            }
            if (r == HTTP_RESULT_OK)
            {
                r = HttpSetChunkedTransfer(request->m_HttpRequest, chunked_transfer);
            }
            if (r == HTTP_RESULT_OK)
            {
                r = HttpSetReportProgress(request->m_HttpRequest, report_progress);
            }
            if (r == HTTP_RESULT_OK)
            {
                HttpRequest* http_request = request->m_HttpRequest;
                request->m_HttpRequest = 0;
                r = HttpPushRequest(g_Service, http_request, &request->m_Handle);
                if (r != HTTP_RESULT_OK)
                {
                    HttpDeleteRequest(http_request);
                }
            }
            if (r != HTTP_RESULT_OK)
            {
                DestroyScriptHttpRequest(request);
                dmLogError("Failed to create HTTP request");
            }
            assert(top == lua_gettop(L));
            return 0;
        }
        else
        {
            assert(top == lua_gettop(L));
            return luaL_error(L, "http.request is not available from this script-type.");
        }
        return 0;
    }

    static const luaL_reg HTTP_COMP_FUNCTIONS[] = {
        { "request", Http_Request },
        { 0, 0 }
    };

    // Used for unit test
    void SetHttpRequestTimeout(uint64_t timeout)
    {
        g_Timeout = timeout;
    }

    static dmExtension::Result ScriptHttpAppInitialize(dmExtension::AppParams* params)
    {
        HContextRegistry context_registry = ExtensionAppParamsGetContextRegistry((ExtensionAppParams*)params);

        dmConfigFile::HConfig config_file = (dmConfigFile::HConfig)ContextRegistryGet(context_registry, CONFIGFILE_CONTEXT_NAME);
        assert(config_file != 0);
        assert(g_Service == 0);

        uint32_t thread_count = 4;

        if (config_file)
        {
            thread_count = dmConfigFile::GetInt(config_file, "network.http_thread_count", thread_count);
        }

        HttpResult http_result = HttpNewServiceWithCacheInternal(thread_count, ContextRegistryGet(context_registry, "http_cache"), &g_Service);
        if (http_result != HTTP_RESULT_OK || g_Service == 0)
        {
            return dmExtension::RESULT_INIT_ERROR;
        }

        dmScript::RegisterDDFDecoder(dmHttpDDF::HttpResponse::m_DDFDescriptor, &HttpResponseDecoder);
        dmScript::RegisterDDFDecoder(dmHttpDDF::HttpRequestProgress::m_DDFDescriptor, &HttpRequestProgressDecoder);

        ContextRegistrySet(context_registry, SCRIPT_HTTP_SERVICE_CONTEXT_NAME, g_Service);

        return dmExtension::RESULT_OK;
    }

    static dmExtension::Result ScriptHttpInitialize(dmExtension::Params* params)
    {
        HContextRegistry context_registry = ExtensionParamsGetContextRegistry((ExtensionParams*)params);

        lua_State*       L = (lua_State*)ContextRegistryGet(context_registry, LUA_CONTEXT_NAME);
        assert(L != 0);

        dmConfigFile::HConfig config_file = (dmConfigFile::HConfig)ContextRegistryGet(context_registry, CONFIGFILE_CONTEXT_NAME);
        assert(config_file != 0);

        int top = lua_gettop(L);

        if (config_file)
        {
            float timeout = dmConfigFile::GetFloat(config_file, "network.http_timeout", 0.0f);
            g_Timeout = HttpTimeoutFromSeconds(timeout);
            float stall_timeout = dmConfigFile::GetFloat(config_file, "network.http_stall_timeout", 0.0f);
            g_StallTimeout = HttpTimeoutFromSeconds(stall_timeout);
        }

        luaL_register(L, "http", HTTP_COMP_FUNCTIONS);
        lua_pop(L, 1);

        assert(top == lua_gettop(L));

        return dmExtension::RESULT_OK;
    }

    static void ScriptHttpOnEvent(dmExtension::Params*, dmhash_t id, const void* data, uint32_t size)
    {
        if (id == dmEngine::EVENT_STATE && data && size == sizeof(dmEngine::StateEvent) &&
            ((const dmEngine::StateEvent*)data)->m_State == dmEngine::STATE_DELETE_BEGIN)
        {
            // Closing the connection pool wakes workers before AppFinalize runs.
            HttpStopServiceInternal(g_Service);
        }
    }

    static dmExtension::Result ScriptHttpFinalize(dmExtension::Params* params)
    {
        (void)params;
        return dmExtension::RESULT_OK;
    }

    static dmExtension::Result ScriptHttpAppFinalize(dmExtension::AppParams* params)
    {
        HContextRegistry context_registry = ExtensionAppParamsGetContextRegistry((ExtensionAppParams*)params);
        ContextRegistrySet(context_registry, SCRIPT_HTTP_SERVICE_CONTEXT_NAME, 0);

        if (g_Service != 0)
        {
            HttpDeleteServiceInternal(g_Service);
            g_Service = 0;
        }
        return dmExtension::RESULT_OK;
    }

    static dmExtension::Result RegisterExtension(dmExtension::HExtension extension)
    {
        dmExtension::SetAppInitializeFn(extension, ScriptHttpAppInitialize);
        dmExtension::SetAppFinalizeFn(extension, ScriptHttpAppFinalize);
        dmExtension::SetEventFn(extension, ScriptHttpOnEvent);
        dmExtension::SetInitializeFn(extension, ScriptHttpInitialize);
        dmExtension::SetFinalizeFn(extension, ScriptHttpFinalize);
        return dmExtension::RESULT_OK;
    }

    DM_DECLARE_EXTENSION(ScriptHttp, RegisterExtension, 0);
} // namespace dmGameSystem
