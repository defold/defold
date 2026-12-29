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

#include "test_engine.h"
#include "../engine_service.h"
#include "../engine_service_private.h"
#include <resource/resource_test.hpp>
#include <dlib/atomic.h>
#include <dlib/http/http_client.h>
#include <dlib/log.h>
#include <dlib/mutex.h>
#include <dlib/socket.h>
#include <dlib/thread.h>
#include <dlib/time.h>
#include <test/http_service_test.h>
#include "platform_service.h"
#include "hid_service.h"
#include <dlib/math.h>
#include <dlib/testutil.h>
#include <dlib/webserver.h>
#include <resource/resource_ddf.h>
#include <graphics/graphics.h>
#include <dlib/json.hpp>
#include <dmsdk/engine/engine_event.hpp>
#include <dmsdk/extension/extension.hpp>
#include <dmsdk/script/script.h>

TEST_F(EngineTest, ServiceInstanceNameSanitizesAddress)
{
    char out[64];
    dmEngineService::BuildServiceInstanceName("Local Host", "8001", 0, out, sizeof(out));
    ASSERT_STREQ("defold-local-host-8001", out);
}

TEST_F(EngineTest, SanitizeMDNSLabelReplacesLeadingDashWhenRequested)
{
    char out[64];
    dmEngineService::SanitizeMDNSLabel("-service-id", "defold", true, 'd', out, sizeof(out));
    ASSERT_STREQ("dservice-id", out);
}

TEST_F(EngineTest, ManufacturerModelNameOmitsDanglingSeparator)
{
    char out[64];
    dmEngineService::BuildManufacturerModelName("Acme", 0, out, sizeof(out));
    ASSERT_STREQ("Acme", out);

    dmEngineService::BuildManufacturerModelName(0, "Device", out, sizeof(out));
    ASSERT_STREQ("Device", out);
}

TEST_F(EngineTest, ServiceInstanceNameDropsAddressBeforeDanglingSeparator)
{
    char out[12];
    dmEngineService::BuildServiceInstanceName("very-long-local-address", "8001", 0, out, sizeof(out));
    ASSERT_STREQ("defold-8001", out);
}

TEST_F(EngineTest, ServiceInstanceNameAvoidsTrailingDashWithoutPort)
{
    char out[8];
    dmEngineService::BuildServiceInstanceName("very-long-local-address", 0, 0, out, sizeof(out));
    ASSERT_STREQ("defold", out);
}

TEST_F(EngineTest, ServiceInstanceNameIncludesSuffix)
{
    char out[64];
    dmEngineService::BuildServiceInstanceName("Local Host", "8001", "89abcdef", out, sizeof(out));
    ASSERT_STREQ("defold-local-host-8001-89abcdef", out);
}

TEST_F(EngineTest, ServiceInstanceNamePreservesSuffixWhenTruncatingAddress)
{
    char out[64];
    dmEngineService::BuildServiceInstanceName("very-long-local-address-name-for-discovery-target-node", "8001", "89abcdef", out, sizeof(out));
    ASSERT_STREQ("defold-very-long-local-address-name-for-discovery-8001-89abcdef", out);
}

TEST_F(EngineTest, DiscoveryIdentityUsesRoutableAddress)
{
    char out[128];
    dmEngineService::BuildDiscoveryIdentity("fe80::1", "editor-host", "Acme", "Device", "Linux", out, sizeof(out));
    ASSERT_STREQ("fe80::1", out);
}

TEST_F(EngineTest, DiscoveryIdentityFallsBackToHostnameForLoopback)
{
    char out[128];
    dmEngineService::BuildDiscoveryIdentity("127.0.0.1", "editor-host", "Acme", "Device", "Linux", out, sizeof(out));
    ASSERT_STREQ("editor-host", out);
}

TEST_F(EngineTest, DiscoveryIdentityFallsBackToManufacturerAndModel)
{
    char out[128];
    dmEngineService::BuildDiscoveryIdentity("localhost", "localhost", "Acme", "Device", "Android", out, sizeof(out));
    ASSERT_STREQ("Acme-Device", out);
}

TEST_F(EngineTest, DiscoveryRetryDelayBackoffCapsAtThirtySeconds)
{
    ASSERT_EQ(1000000ULL, dmEngineService::GetDiscoveryRetryDelayUsec(0));
    ASSERT_EQ(2000000ULL, dmEngineService::GetDiscoveryRetryDelayUsec(1));
    ASSERT_EQ(16000000ULL, dmEngineService::GetDiscoveryRetryDelayUsec(4));
    ASSERT_EQ(30000000ULL, dmEngineService::GetDiscoveryRetryDelayUsec(5));
    ASSERT_EQ(30000000ULL, dmEngineService::GetDiscoveryRetryDelayUsec(8));
}

#if !defined(__EMSCRIPTEN__)

class EngineServiceHttpTest : public HttpServiceTest
{
    public:
    void ReadInstance(char* instance, uint32_t size)
    {
        m_RequestInstance = 0;
        Fetch("GET", "/state");
        ASSERT_EQ(200, m_Status);
        dmJson::Document json(32);
        ASSERT_TRUE(json.Parse(m_Body.Begin(), m_Body.Size() - 1, 0, dmJson::PARSE_DECODE_VALUES));
        const char* value = json.String(json.Field(0, "engine_instance_id"), 0);
        ASSERT_NE((const char*)0, value);
        dmStrlCpy(instance, value, size);
    }

};

class EngineServiceOpenAPITest : public EngineServiceHttpTest
{
    public:
    dmEngineService::HEngineService m_Service;

    void SetUpServer()
    {
        HttpServiceTest::SetUp();
        m_Service = dmEngineService::New(0);
        ASSERT_NE((dmEngineService::HEngineService)0, m_Service);
    }

    void SetUp()
    {
        SetUpServer();
        dmEngineService::OnEngineInit(m_Service);
    }

    void TearDown()
    {
        dmEngineService::Delete(m_Service);
        HttpServiceTest::TearDown();
    }

    uint16_t GetPort()
    {
        return dmEngineService::GetPort(m_Service);
    }

    void Poll()
    {
        uint64_t start = dmTime::GetMonotonicTime();
        dmEngineService::Update(m_Service);
        uint64_t elapsed = dmTime::GetMonotonicTime() - start;
        m_PollTime += elapsed;
        if (elapsed > m_MaxPollTime)
        {
            m_MaxPollTime = elapsed;
        }
        ++m_PollCount;
    }

    void CheckDetachedResponse()
    {
        ASSERT_EQ(200, m_Status);
        ASSERT_STREQ("{\"connection_mode\": false, \"engine_instance_id\": null, \"ready\": false, \"frame\": null}", m_Body.Begin());
    }

    void ExpectDetachedState()
    {
        Fetch("GET", "/state");
        CheckDetachedResponse();
    }

    static void ExtensionHandler(void* context, dmWebServer::Request* request)
    {
        const char* body = (const char*)context;
        dmWebServer::SetStatusCode(request, 200);
        dmWebServer::SendAttribute(request, "Content-Type", "text/plain");
        dmWebServer::Send(request, body, strlen(body));
    }

    static void EchoHeader(void*, dmWebServer::Request* request)
    {
        const char* value = dmWebServer::GetHeader(request, "X-Observation-Test");
        const char* body = value ? value : "absent";
        dmWebServer::Send(request, body, strlen(body));
    }

    static bool CountRequestFilter(void* context, dmWebServer::Request*)
    {
        ++*(uint32_t*)context;
        return true;
    }

    static void BufferedRequest(void* context, dmWebServer::Request* request)
    {
        uint32_t* calls = (uint32_t*)context;
        ++calls[0];
        char body[32];
        dmWebServer::Result result = dmWebServer::ReceiveBuffered(request, body, sizeof(body));
        if (result == dmWebServer::RESULT_TRY_AGAIN)
        {
            return;
        }
        ASSERT_EQ(dmWebServer::RESULT_OK, result);
        ++calls[1];
        dmWebServer::Send(request, "ok", 2);
    }

    static void EchoRequest(void* context, dmWebServer::Request* request)
    {
        ++*(uint32_t*)context;
        char response[256];
        dmSnPrintf(response, sizeof(response), "%s %s\n", request->m_Method, request->m_Resource);
        dmWebServer::Send(request, response, strlen(response));
        uint32_t remaining = request->m_ContentLength;
        while (remaining)
        {
            uint32_t received;
            ASSERT_EQ(dmWebServer::RESULT_OK, dmWebServer::Receive(request, response, dmMath::Min(remaining, (uint32_t)sizeof(response)), &received));
            ASSERT_GT(received, 0U);
            dmWebServer::Send(request, response, received);
            remaining -= received;
        }
    }
};

// Existing flat response fields keep their types; clients can explicitly detect the observation contract.
TEST_F(EngineServiceOpenAPITest, ObservationContract)
{
    Fetch("GET", "/info");
    ASSERT_EQ(200, m_Status);
    ASSERT_STREQ("no-store", m_CacheControl);
    const char* fields[] = { "\"version\": \"", "\"platform\": \"", "\"sha1\": \"", "\"log_port\": \"", "\"service_api_version\": 2" };
    for (uint32_t i = 0; i < DM_ARRAY_SIZE(fields); ++i)
    {
        ASSERT_NE((const char*)0, strstr(m_Body.Begin(), fields[i]));
    }
    Fetch("GET", "/state");
    ASSERT_EQ(200, m_Status);
    ASSERT_STREQ("no-store", m_CacheControl);
    ASSERT_NE((const char*)0, strstr(m_Body.Begin(), "\"connection_mode\": false"));
    ASSERT_NE((const char*)0, strstr(m_Body.Begin(), "\"ready\": false"));
    ASSERT_NE((const char*)0, strstr(m_Body.Begin(), "\"frame\": 0"));
    ASSERT_NE((const char*)0, strstr(m_Body.Begin(), "\"engine_instance_id\": \""));
    ASSERT_EQ((const char*)0, strstr(m_Body.Begin(), "\"data\""));
    Fetch("GET", "/openapi.json");
    const char* schema_fields[] = { "\"service_api_version\"", "\"engine_instance_id\"", "\"ready\"", "\"frame\"", "4294967295", "\"nullable\": true" };
    for (uint32_t i = 0; i < DM_ARRAY_SIZE(schema_fields); ++i)
    {
        ASSERT_NE((const char*)0, strstr(m_Body.Begin(), schema_fields[i]));
    }
}

// Observation constraints hold with or without the profiler's fallback, which handles only unmatched paths.
TEST_P(EngineServiceOpenAPITest, ObservationValidation)
{
    if (GetParam())
    {
        dmEngineService::InitProfiler(m_Service, 0, 0);
    }
    const char* paths[] = { "/ping", "/info", "/state", "/openapi.json" };
    for (uint32_t i = 0; i < DM_ARRAY_SIZE(paths); ++i)
    {
        char path[64];
        dmSnPrintf(path, sizeof(path), "%s/other", paths[i]);
        Fetch("GET", path);
        ASSERT_EQ(GetParam() ? 200 : 404, m_Status);
        if (GetParam())
        {
            ASSERT_STREQ("text/html", m_ContentType);
        }
        dmSnPrintf(path, sizeof(path), "%sXYZ", paths[i]);
        Fetch("GET", path);
        ASSERT_EQ(GetParam() ? 200 : 404, m_Status);
        if (GetParam())
        {
            ASSERT_STREQ("text/html", m_ContentType);
        }
        dmSnPrintf(path, sizeof(path), "%s?wait=1", paths[i]);
        Fetch("GET", path);
        ASSERT_EQ(200, m_Status);
        Fetch("DELETE", paths[i]);
        ASSERT_EQ(405, m_Status);
        ASSERT_STREQ("GET", m_Allow);
        char request[256];
        dmSnPrintf(request, sizeof(request), "GET %s HTTP/1.1\r\nHost: localhost\r\nContent-Length: 10\r\n\r\n", paths[i]);
        dmSocket::Socket stalled = OpenRequest(request);
        ASSERT_NE(dmSocket::INVALID_SOCKET_HANDLE, stalled);
        Fetch("GET", "/state"); // Must complete before the upload is released.
        ASSERT_EQ(200, m_Status);
        ReadResponse(stalled);
        ASSERT_NE((const char*)0, strstr(m_Body.Begin(), "400 Bad Request"));
        ASSERT_NE((const char*)0, strstr(m_Body.Begin(), "Connection: close"));
    }
    Fetch("GET", "/unknown");
    ASSERT_EQ(GetParam() ? 200 : 404, m_Status);
    if (GetParam())
    {
        ASSERT_STREQ("text/html", m_ContentType);
    }
}

// Preserve profiler HTML for root and unmatched URLs without imposing observation method restrictions.
TEST_F(EngineServiceOpenAPITest, ProfilerFallbackCompatibility)
{
    dmEngineService::InitProfiler(m_Service, 0, 0);
    Fetch("GET", "/");
    ASSERT_EQ(200, m_Status);
    ASSERT_STREQ("text/html", m_ContentType);
    dmArray<char> html;
    html.SetCapacity(m_Body.Size());
    html.PushArray(m_Body.Begin(), m_Body.Size());

    const char* paths[] = { "/", "/unknown?value=1" };
    const char* methods[] = { "GET", "POST", "DELETE" };
    for (uint32_t i = 0; i < DM_ARRAY_SIZE(paths); ++i)
    {
        for (uint32_t j = 0; j < DM_ARRAY_SIZE(methods); ++j)
        {
            Fetch(methods[j], paths[i]);
            ASSERT_EQ(200, m_Status);
            ASSERT_STREQ("text/html", m_ContentType);
            ASSERT_STREQ(html.Begin(), m_Body.Begin());
        }
    }
}

// Each registration flag is independent; exact matching preserves queries and allows a shorter prefix fallback.
TEST_F(EngineServiceOpenAPITest, IndependentHandlerFlags)
{
    dmWebServer::HServer server = dmEngineService::GetWebServer(m_Service);
    uint32_t calls = 0;
    dmWebServer::HandlerParams params;
    params.m_Handler = EchoRequest;
    params.m_Userdata = &calls;
    ASSERT_EQ(dmWebServer::RESULT_OK, dmWebServer::AddHandler(server, "/test/exact", &params, 0, dmWebServer::MATCH_EXACT_PATH));
    ASSERT_EQ(dmWebServer::RESULT_OK, dmWebServer::AddHandler(server, "/test/get", &params, 0, dmWebServer::GET_ONLY));
    ASSERT_EQ(dmWebServer::RESULT_OK, dmWebServer::AddHandler(server, "/test/empty", &params, 0, dmWebServer::NO_REQUEST_BODY));
    params.m_Handler = ExtensionHandler;
    params.m_Userdata = (void*)"Fallback";
    ASSERT_EQ(dmWebServer::RESULT_OK, dmWebServer::AddHandler(server, "/test", &params));

    Fetch("POST", "/test/exact?value=/child", "body");
    ASSERT_EQ(200, m_Status);
    ASSERT_STREQ("POST /test/exact?value=/child\nbody", m_Body.Begin());
    Fetch("GET", "/test/exact/child");
    ASSERT_STREQ("Fallback", m_Body.Begin());
    Fetch("GET", "/test/exactly");
    ASSERT_STREQ("Fallback", m_Body.Begin());
    ASSERT_EQ(1U, calls);

    Fetch("GET", "/test/get/child?value=1");
    ASSERT_EQ(200, m_Status);
    ASSERT_STREQ("GET /test/get/child?value=1\n", m_Body.Begin());
    Fetch("DELETE", "/test/get/child");
    ASSERT_EQ(405, m_Status);
    ASSERT_STREQ("GET", m_Allow);
    ASSERT_STREQ("application/json", m_ContentType);
    ASSERT_EQ(2U, calls);
    dmSocket::Socket socket = OpenRequest("GET /test/get HTTP/1.1\r\nHost: localhost\r\nContent-Length: 4\r\n\r\nbody");
    ASSERT_NE(dmSocket::INVALID_SOCKET_HANDLE, socket);
    ReadResponse(socket);
    ASSERT_NE((const char*)0, strstr(m_Body.Begin(), "200 OK"));
    ASSERT_NE((const char*)0, strstr(m_Body.Begin(), "body"));
    ASSERT_EQ(3U, calls);

    Fetch("DELETE", "/test/empty/child?value=1");
    ASSERT_EQ(200, m_Status);
    ASSERT_STREQ("DELETE /test/empty/child?value=1\n", m_Body.Begin());
    ASSERT_EQ(4U, calls);
}

// Registration overloads without flags keep prefix routing, arbitrary methods, request bodies, and the root fallback.
TEST_F(EngineServiceOpenAPITest, UnconstrainedHandlerRegistration)
{
    dmWebServer::HServer server = dmEngineService::GetWebServer(m_Service);
    uint32_t calls = 0;
    dmWebServer::HandlerParams params;
    params.m_Handler = EchoRequest;
    params.m_Userdata = &calls;
    for (uint32_t registration = 0; registration < 3; ++registration)
    {
        dmWebServer::Result result;
        if (registration == 0)
        {
            result = dmWebServer::AddHandler(server, "/", &params);
        }
        else if (registration == 1)
        {
            result = dmWebServer::AddHandler(server, "/", &params, 0);
        }
        else
        {
            result = dmWebServer::AddHandler(server, "/", &params, 0, 0);
        }
        ASSERT_EQ(dmWebServer::RESULT_OK, result);
        Fetch("POST", "/legacy/child?value=1", "body");
        ASSERT_EQ(200, m_Status);
        ASSERT_STREQ("POST /legacy/child?value=1\nbody", m_Body.Begin());
        ASSERT_EQ(registration + 1, calls);
        ASSERT_EQ(dmWebServer::RESULT_OK, dmWebServer::RemoveHandler(server, "/"));
    }
}

// Router errors must complete with an upload withheld, skip callbacks, and clear headers before the next request.
TEST_F(EngineServiceOpenAPITest, RejectedHandlerRequests)
{
    dmWebServer::HServer server = dmEngineService::GetWebServer(m_Service);
    uint32_t calls = 0;
    dmWebServer::HandlerParams params;
    params.m_Handler = EchoRequest;
    params.m_Userdata = &calls;
    ASSERT_EQ(dmWebServer::RESULT_OK, dmWebServer::AddHandler(server, "/test/get", &params, 0, dmWebServer::GET_ONLY));
    ASSERT_EQ(dmWebServer::RESULT_OK, dmWebServer::AddHandler(server, "/test/empty", &params, 0, dmWebServer::NO_REQUEST_BODY));
    ASSERT_EQ(dmWebServer::RESULT_OK, dmWebServer::AddHandler(server, "/test/both", &params, 0, dmWebServer::GET_ONLY | dmWebServer::NO_REQUEST_BODY));
    params.m_Handler = EchoHeader;
    ASSERT_EQ(dmWebServer::RESULT_OK, dmWebServer::AddHandler(server, "/test/header", &params));
    const char* paths[] = { "/test/get", "/test/empty", "/test/both", "/unknown" };
    const char* statuses[] = { "405 Method Not Allowed", "400 Bad Request", "400 Bad Request", "404 Not Found" };
    for (uint32_t i = 0; i < DM_ARRAY_SIZE(paths); ++i)
    {
        char request[256];
        dmSnPrintf(request, sizeof(request), "DELETE %s HTTP/1.1\r\nHost: localhost\r\nX-Observation-Test: rejected\r\nContent-Length: 10\r\n\r\n", paths[i]);
        dmSocket::Socket socket = OpenRequest(request);
        ASSERT_NE(dmSocket::INVALID_SOCKET_HANDLE, socket);
        ReadResponse(socket);
        ASSERT_NE((const char*)0, strstr(m_Body.Begin(), statuses[i]));
        ASSERT_NE((const char*)0, strstr(m_Body.Begin(), "Connection: close"));
        ASSERT_EQ(0U, calls);
        Fetch("GET", "/test/header");
        ASSERT_EQ(200, m_Status);
        ASSERT_STREQ("absent", m_Body.Begin());
    }
}

// Partial headers must yield to another client, then finish normally once explicitly released.
TEST_F(EngineServiceOpenAPITest, PartialObservationHeaders)
{
    dmSocket::Socket stalled = OpenRequest("GET /openapi.json HTTP/1.1\r\nHost:");
    ASSERT_NE(dmSocket::INVALID_SOCKET_HANDLE, stalled);
    Fetch("GET", "/state");
    ASSERT_EQ(200, m_Status);
    const char suffix[] = " localhost\r\n\r\n";
    int sent;
    ASSERT_EQ(dmSocket::RESULT_OK, dmSocket::Send(stalled, suffix, sizeof(suffix) - 1, &sent));
    ReadResponse(stalled);
    ASSERT_NE((const char*)0, strstr(m_Body.Begin(), "200 OK"));
}

// Malformed framing must close with 400 without waiting for a body or leaking headers to the next client.
TEST_F(EngineServiceOpenAPITest, MalformedObservationFraming)
{
    dmWebServer::HandlerParams handler;
    handler.m_Handler = EchoHeader;
    handler.m_Userdata = 0;
    ASSERT_EQ(dmWebServer::RESULT_OK, dmWebServer::AddHandler(dmEngineService::GetWebServer(m_Service), "/test/header", &handler));
    const char* headers[] = { "Content-Length: -1", "Content-Length: 4294967296", "Content-Length: 0garbage",
                              "Content-Length:", "Content-Length: 0\r\nContent-Length: 10", "Transfer-Encoding: chunked",
                              "Content-Length: 0\r\nTransfer-Encoding: chunked", "Content-Length : 10", " Content-Length: 10" };
    for (uint32_t i = 0; i < DM_ARRAY_SIZE(headers); ++i)
    {
        char request[256];
        dmSnPrintf(request, sizeof(request), "GET /state HTTP/1.1\r\nX-Observation-Test: rejected\r\n%s\r\n\r\n", headers[i]);
        dmSocket::Socket socket = OpenRequest(request);
        ASSERT_NE(dmSocket::INVALID_SOCKET_HANDLE, socket);
        ReadResponse(socket);
        ASSERT_NE((const char*)0, strstr(m_Body.Begin(), "400 Bad Request"));
        Fetch("GET", "/test/header");
        ASSERT_STREQ("absent", m_Body.Begin());
    }
    dmSocket::Socket socket = OpenRequest("GET /test/header HTTP/1.1\r\nContent-Length:0\t \r\nX-Observation-Test: accepted\r\n\r\n");
    ASSERT_NE(dmSocket::INVALID_SOCKET_HANDLE, socket);
    ReadResponse(socket);
    ASSERT_NE((const char*)0, strstr(m_Body.Begin(), "200 OK"));
    ASSERT_NE((const char*)0, strstr(m_Body.Begin(), "accepted"));
}

// Replacement and teardown clear readiness and consume new identities even without a running project.
TEST_F(EngineServiceOpenAPITest, ObservationLifetime)
{
    Fetch("GET", "/state");
    char previous[256];
    dmStrlCpy(previous, m_Body.Begin(), sizeof(previous));
    dmEngineService::OnEngineDelete(m_Service);
    ExpectDetachedState();
    for (uint32_t i = 0; i < 4; ++i)
    {
        dmEngineService::OnEngineInit(m_Service);
        Fetch("GET", "/state");
        ASSERT_NE(0, strcmp(previous, m_Body.Begin()));
        ASSERT_NE((const char*)0, strstr(m_Body.Begin(), "\"ready\": false"));
        dmStrlCpy(previous, m_Body.Begin(), sizeof(previous));
    }
}

// Engine instance validation runs before extension handlers, including rejection of incomplete uploads after reboot.
TEST_F(EngineServiceOpenAPITest, InstanceValidation)
{
    uint32_t requests = 0;
    dmWebServer::HandlerParams params;
    params.m_Handler = EchoRequest;
    params.m_Userdata = &requests;
    ASSERT_EQ(dmWebServer::RESULT_OK, dmWebServer::AddHandler(dmEngineService::GetWebServer(m_Service), "/test/instance", &params));
    char instance[96];
    ReadInstance(instance, sizeof(instance));
    Fetch("GET", "/test/instance");
    ASSERT_EQ(200, m_Status);
    m_RequestInstance = instance;
    Fetch("GET", "/test/instance");
    ASSERT_EQ(200, m_Status);
    ASSERT_EQ(2U, requests);

    dmEngineService::OnEngineDelete(m_Service);
    Fetch("GET", "/test/instance");
    ASSERT_EQ(410, m_Status);
    dmEngineService::OnEngineInit(m_Service);
    Fetch("POST", "/test/instance", "", false, 10);
    ASSERT_EQ(410, m_Status);
    ASSERT_STREQ("close", m_Connection);
    ASSERT_NE((const char*)0, strstr(m_Body.Begin(), "stale_instance"));
    ASSERT_EQ(2U, requests);

    ReadInstance(instance, sizeof(instance));
    m_RequestInstance = instance;
    Fetch("GET", "/test/instance");
    ASSERT_EQ(200, m_Status);
    ASSERT_EQ(3U, requests);
}

// Header storage accepts its exact bound, rejects overflow before callbacks, and resets for the next request.
TEST_F(EngineServiceOpenAPITest, HeaderStorageOverflow)
{
    dmWebServer::HServer server = dmEngineService::GetWebServer(m_Service);
    uint32_t calls[2] = {};
    dmWebServer::SetRequestFilter(server, CountRequestFilter, &calls[0]);
    dmWebServer::HandlerParams params;
    params.m_Handler = EchoRequest;
    params.m_Userdata = &calls[1];
    ASSERT_EQ(dmWebServer::RESULT_OK, dmWebServer::AddHandler(server, "/test/headers", &params));

    char padding[2049], request[2304];
    memset(padding, 'x', sizeof(padding));
    // Host and X-Suffix use 13 bytes, including terminators; padding needs its own terminator.
    const uint32_t lengths[] = { 1010, 1011, 2048 };
    uint32_t expected_calls = 0;
    for (uint32_t i = 0; i < DM_ARRAY_SIZE(lengths); ++i)
    {
        padding[lengths[i]] = 0;
        dmSnPrintf(request, sizeof(request), "GET /test/headers HTTP/1.1\r\nHost: localhost\r\nX-Padding: %s\r\nX-Suffix: ok\r\n\r\n", padding);
        padding[lengths[i]] = 'x';
        dmSocket::Socket socket = OpenRequest(request);
        ASSERT_NE(dmSocket::INVALID_SOCKET_HANDLE, socket);
        ReadResponse(socket);
        if (i == 0)
        {
            ASSERT_NE((const char*)0, strstr(m_Body.Begin(), "200 OK"));
            ++expected_calls;
        }
        else
        {
            ASSERT_NE((const char*)0, strstr(m_Body.Begin(), "431 Request Header Fields Too Large"));
            ASSERT_NE((const char*)0, strstr(m_Body.Begin(), "\"code\":\"headers_too_large\""));
            ASSERT_NE((const char*)0, strstr(m_Body.Begin(), "Connection: close"));
        }
        ASSERT_EQ(expected_calls, calls[0]);
        ASSERT_EQ(expected_calls, calls[1]);

        Fetch("GET", "/test/headers");
        ASSERT_EQ(200, m_Status);
        ++expected_calls;
        ASSERT_EQ(expected_calls, calls[0]);
        ASSERT_EQ(expected_calls, calls[1]);
    }
}

// Overflow cannot hide a stale instance header in either order or wait for an incomplete upload.
TEST_F(EngineServiceOpenAPITest, InstanceHeaderStorageOverflow)
{
    uint32_t requests = 0;
    dmWebServer::HandlerParams params;
    params.m_Handler = EchoRequest;
    params.m_Userdata = &requests;
    ASSERT_EQ(dmWebServer::RESULT_OK, dmWebServer::AddHandler(dmEngineService::GetWebServer(m_Service), "/test/instance", &params));

    char padding[1009], request[1280];
    memset(padding, 'x', sizeof(padding) - 1);
    padding[sizeof(padding) - 1] = 0;
    const char* instance = "X-Engine-Instance: stale-instance\r\n";
    for (uint32_t i = 0; i < 4; ++i)
    {
        dmSnPrintf(request, sizeof(request), "%s /test/instance HTTP/1.1\r\nHost: localhost\r\nContent-Length: %u\r\n%sX-Padding: %s\r\n%s\r\n",
                   i < 2 ? "GET" : "POST", i < 2 ? 0U : 10U, i % 2 ? "" : instance, padding, i % 2 ? instance : "");
        dmSocket::Socket socket = OpenRequest(request);
        ASSERT_NE(dmSocket::INVALID_SOCKET_HANDLE, socket);
        ReadResponse(socket);
        ASSERT_NE((const char*)0, strstr(m_Body.Begin(), "431 Request Header Fields Too Large"));
        ASSERT_NE((const char*)0, strstr(m_Body.Begin(), "\"code\":\"headers_too_large\""));
        ASSERT_NE((const char*)0, strstr(m_Body.Begin(), "Connection: close"));
        ASSERT_EQ(i, requests);

        Fetch("GET", "/test/instance");
        ASSERT_EQ(200, m_Status);
        ASSERT_EQ(i + 1, requests);
    }
}

// A borrowed server must revalidate a buffered upload when a different engine attaches.
TEST_F(EngineServiceOpenAPITest, InstanceValidationDuringUpload)
{
    uint32_t calls[2] = {};
    dmWebServer::HandlerParams params;
    params.m_Handler = BufferedRequest;
    params.m_Userdata = calls;
    ASSERT_EQ(dmWebServer::RESULT_OK, dmWebServer::AddHandler(dmEngineService::GetWebServer(m_Service), "/test/upload", &params));
    char instance[96], request[256];
    ReadInstance(instance, sizeof(instance));
    dmSnPrintf(request, sizeof(request), "POST /test/upload HTTP/1.1\r\nHost: localhost\r\nX-Engine-Instance: %s\r\nContent-Length: 2\r\n\r\nx", instance);
    dmSocket::Socket upload = OpenRequest(request);
    ASSERT_NE(dmSocket::INVALID_SOCKET_HANDLE, upload);
    uint64_t deadline = dmTime::GetMonotonicTime() + SERVICE_TEST_TIMEOUT;
    while (!calls[0] && dmTime::GetMonotonicTime() < deadline)
    {
        Poll();
    }
    ASSERT_GT(calls[0], 0U);
    ASSERT_EQ(0U, calls[1]);
    dmEngineService::OnEngineDelete(m_Service);
    dmEngineService::OnEngineInit(m_Service);
    int sent;
    ASSERT_EQ(dmSocket::RESULT_OK, dmSocket::Send(upload, "y", 1, &sent));
    ASSERT_EQ(1, sent);
    ReadResponse(upload);
    ASSERT_NE((const char*)0, strstr(m_Body.Begin(), "410 Gone"));
    ASSERT_NE((const char*)0, strstr(m_Body.Begin(), "stale_instance"));
    ASSERT_EQ(0U, calls[1]);
}

// Measure owning-thread idle/first-request/saturated polling without treating host-dependent timings as assertions.
TEST_F(EngineServiceOpenAPITest, ObservationPollingCost)
{
    for (uint32_t i = 0; i < 1000; ++i)
    {
        Poll();
    }
    double idle = (double)m_PollTime / m_PollCount;
    Fetch("GET", "/state");
    ASSERT_EQ(200, m_Status);
    uint64_t first = m_MaxPollTime;
    dmSocket::Socket stalled[15];
    for (uint32_t i = 0; i < DM_ARRAY_SIZE(stalled); ++i)
    {
        stalled[i] = OpenRequest("GET /state HTTP/1.1\r\nHost:");
        ASSERT_NE(dmSocket::INVALID_SOCKET_HANDLE, stalled[i]);
    }
    Fetch("GET", "/state");
    ASSERT_EQ(200, m_Status);
    printf("M0 service poll (us): idle mean %.2f, first request max %llu, 15 stalled clients mean %.2f / max %llu\n",
           idle, (unsigned long long)first, (double)m_PollTime / m_PollCount, (unsigned long long)m_MaxPollTime);
    for (uint32_t i = 0; i < DM_ARRAY_SIZE(stalled); ++i)
    {
        CloseRequest(stalled[i]);
    }
}

class EngineServiceRuntimeTest : public EngineServiceOpenAPITest
{
    public:
    dmEngine::HEngine m_Engine;
    dmEngine::HEngine m_PollEngine;
    uint32_t          m_PollStepCount;
    char              m_Snapshot[256];
    uint32_t          m_SlowRequests;

    void CreateEngineWithService()
    {
        m_Engine = dmEngine::New();
        ContextRegistrySet(m_Engine->m_ContextRegistry, dmEngineService::CONTEXT_NAME, m_Service);
    }

    void SetUp()
    {
        InitializeTestEngine();
        SetUpServer();
        CreateEngineWithService();
        m_PollEngine = 0;
        m_PollStepCount = UINT32_MAX;
        m_SlowRequests = 0;
    }

    void TearDown()
    {
        m_PollEngine = 0;
        dmEngine::SetRenderEnabled(true);
        dmEngine::SetUpdateEnabled(true);
        if (m_Engine)
        {
            dmEngine::Delete(m_Engine);
        }

        EngineServiceOpenAPITest::TearDown();
        dmEngineFinalize();
    }

    void Poll()
    {
        if (!m_PollEngine)
        {
            // Observe the last engine poll without taking a new sample after frame completion.
            dmWebServer::Update(dmEngineService::GetWebServer(m_Service));
        }
        else if (m_PollStepCount == UINT32_MAX)
        {
            dmEngine::Step(m_PollEngine);
        }
        else
        {
            dmEngine::StepFrames(m_PollEngine, 1.0f / 60.0f, m_PollStepCount);
        }
    }

    bool InitProject(bool fail_bootstrap = false)
    {
        char project[512];
        dmTestUtil::MakeHostPathf(project, sizeof(project), "%s/game.projectc", CONTENT_ROOT);
        const char* argv[] = { "test_engine", "--config=dmengine.unload_builtins=0",
                               "--config=display.width=960", "--config=display.height=640",
                               "--config=bootstrap.main_collection=/service/runtime.collectionc",
                               "--config=input.game_binding=/service/runtime.input_bindingc",
                               fail_bootstrap ? "--config=test.fail_bootstrap=1" : "--config=test.fail_bootstrap=0", project };
        return dmEngine::Init(m_Engine, DM_ARRAY_SIZE(argv), (char**)argv, true);
    }

    dmPlatformService::HService PlatformService()
    {
        return (dmPlatformService::HService)ContextRegistryGet(m_Engine->m_ContextRegistry, dmPlatformService::CONTEXT_NAME);
    }

    void AttachTestWindow()
    {
        dmPlatformService::Attach(PlatformService(), m_Engine->m_Window);
    }

    void ExpectNoInputService()
    {
        ASSERT_EQ((void*)0, ContextRegistryGet(m_Engine->m_ContextRegistry, dmHIDService::CONTEXT_NAME));
        Fetch("GET", "/openapi.json");
        ASSERT_EQ(200, m_Status);
        ASSERT_EQ((const char*)0, strstr(m_Body.Begin(), "\"/input/"));
    }

    void ExpectState(bool ready, uint32_t frame)
    {
        Fetch("GET", "/state");
        ASSERT_EQ(200, m_Status);
        ASSERT_NE((const char*)0, strstr(m_Body.Begin(), ready ? "\"ready\": true" : "\"ready\": false"));
        char expected[48];
        dmSnPrintf(expected, sizeof(expected), "\"frame\": %u}", frame);
        ASSERT_NE((const char*)0, strstr(m_Body.Begin(), expected));
    }

    static void SlowResponse(void* context, dmWebServer::Request* request)
    {
        EngineServiceRuntimeTest* self = (EngineServiceRuntimeTest*)context;
        dmWebServer::Send(request, self->m_Snapshot, strlen(self->m_Snapshot));
        char padding[65536];
        memset(padding, 'x', sizeof(padding));
        for (uint32_t i = 0; i < 64; ++i)
        {
            dmWebServer::Send(request, padding, sizeof(padding));
        }
        ++self->m_SlowRequests;
    }
};

// A second web server may share the listener's port. Probe it with a socket without address reuse.
static dmSocket::Result TryBindServicePort(uint16_t port)
{
    dmSocket::Socket socket;
    dmSocket::Result result = dmSocket::New(dmSocket::DOMAIN_IPV4, dmSocket::TYPE_STREAM, dmSocket::PROTOCOL_TCP, &socket);
    if (result == dmSocket::RESULT_OK)
    {
        dmSocket::Address address;
        address.m_family = dmSocket::DOMAIN_IPV4;
        result = dmSocket::Bind(socket, address, port);
        dmSocket::Delete(socket);
    }

    return result;
}

struct ListenerProbe
{
    uint16_t         m_Port;
    dmSocket::Result m_BindResult;
};

// This observer runs after EngineStateService, while extensions can still remove HTTP handlers.
static dmExtension::Result ProbeListenerOnAppFinalize(dmExtension::AppParams* params)
{
    HContextRegistry registry = dmExtension::AppParamsGetContextRegistry(params);
    ListenerProbe* probe = (ListenerProbe*)ContextRegistryGet(registry, "test_listener_probe");
    if (probe)
    {
        probe->m_BindResult = TryBindServicePort(probe->m_Port);
    }

    return dmExtension::RESULT_OK;
}

// Each listener must outlive all AppFinalize callbacks, then release its port for the next engine.
TEST_F(EngineTest, EngineServiceListenerAcrossReboot)
{
    char project[512];
    dmTestUtil::MakeHostPathf(project, sizeof(project), "%s/game.projectc", CONTENT_ROOT);
    const char* argv[] = { "test_engine", "--config=dmengine.unload_builtins=0", "--config=bootstrap.main_collection=/service/runtime.collectionc", project };
    uint16_t port = 0;

    InitializeTestEngine();
    for (uint32_t i = 0; i < 3; ++i)
    {
        dmEngine::HEngine engine = dmEngineCreate(DM_ARRAY_SIZE(argv), (char**)argv);
        EXPECT_NE((dmEngine::HEngine)0, engine);
        if (!engine)
        {
            break;
        }

        ListenerProbe listener = { GetTestHttpPort(engine), dmSocket::RESULT_OK };
        ContextRegistrySet(engine->m_ContextRegistry, "test_listener_probe", &listener);
        if (i == 0)
        {
            port = listener.m_Port;
            EXPECT_NE(0, port);
        }

        EXPECT_EQ(port, listener.m_Port);
        EXPECT_NE((void*)0, ContextRegistryGet(engine->m_ContextRegistry, dmPlatformService::CONTEXT_NAME));
        engine->m_RunResult.m_Action = i < 2 ? dmEngine::RunResult::REBOOT : dmEngine::RunResult::EXIT;
        dmEngineDestroy(engine);
        EXPECT_EQ(dmSocket::RESULT_ADDRINUSE, listener.m_BindResult);
        EXPECT_EQ(dmSocket::RESULT_OK, TryBindServicePort(port));
    }

    dmEngineFinalize();
}

// Closing the window ends the run loop without an explicit exit action. The listener must still close.
TEST_F(EngineTest, EngineServiceListenerAfterWindowClose)
{
    InitializeTestEngine();
    const char* argv[] = { "test_engine", "--config=dmengine.unload_builtins=0" };
    dmEngine::HEngine engine = dmEngineCreate(DM_ARRAY_SIZE(argv), (char**)argv);
    ASSERT_NE((dmEngine::HEngine)0, engine);
    uint16_t port = GetTestHttpPort(engine);
    ASSERT_NE(0, port);

    dmPlatform::TriggerCloseCallback(engine->m_Window);
    EXPECT_EQ(dmEngine::RESULT_EXIT, dmEngineUpdate(engine));
    dmEngineDestroy(engine);
    EXPECT_EQ(dmSocket::RESULT_OK, TryBindServicePort(port));
    dmEngineFinalize();
}

class FailedRebootTest : public EngineServiceHttpTest
{
    public:
    dmEngine::HEngine m_Engine;
    uint16_t          m_Port;

    dmEngine::HEngine CreateConnectionApp()
    {
        const char* connect[] = { "test_engine", "--config=dmengine.unload_builtins=0" };
        return dmEngineCreate(DM_ARRAY_SIZE(connect), (char**)connect);
    }

    void SetUp()
    {
        HttpServiceTest::SetUp();
        InitializeTestEngine();
        m_Engine = CreateConnectionApp();
        ASSERT_NE((dmEngine::HEngine)0, m_Engine);
        m_Port = GetTestHttpPort(m_Engine);
        ASSERT_NE(0, m_Port);
        m_Engine->m_RunResult.m_Action = dmEngine::RunResult::REBOOT;
        dmEngineDestroy(m_Engine);
        const char* invalid[] = { "test_engine", "missing-m0-project.projectc" };
        m_Engine = dmEngineCreate(DM_ARRAY_SIZE(invalid), (char**)invalid);
        ASSERT_EQ((dmEngine::HEngine)0, m_Engine);
        EXPECT_EQ(dmSocket::RESULT_OK, TryBindServicePort(m_Port));
    }

    void TearDown()
    {
        if (m_Engine)
        {
            dmEngineDestroy(m_Engine);
        }

        dmEngineFinalize();
        HttpServiceTest::TearDown();
    }

    uint16_t GetPort()
    {
        return m_Port;
    }

    void Poll()
    {
        dmEngine::StepFrames(m_Engine, 0.0f, 0);
    }

};

// A retry after a load failure before AppInitialize can recreate the service on the saved port.
TEST_F(FailedRebootTest, EngineServiceListenerAfterFailedReboot)
{
    m_Engine = CreateConnectionApp();
    ASSERT_NE((dmEngine::HEngine)0, m_Engine);
    ASSERT_EQ(m_Port, GetTestHttpPort(m_Engine));
    char previous[96];
    ReadInstance(previous, sizeof(previous));

    m_Engine->m_RunResult.m_Action = dmEngine::RunResult::REBOOT;
    dmEngineDestroy(m_Engine);
    m_Engine = CreateConnectionApp();
    ASSERT_NE((dmEngine::HEngine)0, m_Engine);
    ASSERT_EQ(m_Port, GetTestHttpPort(m_Engine));
    char current[96];
    ReadInstance(current, sizeof(current));
    EXPECT_NE(0, strcmp(previous, current));
    m_RequestInstance = previous;
    Fetch("GET", "/state");
    ASSERT_EQ(410, m_Status);
}

// A competing listener can claim the port between engines. Only dynamic ports may fall back.
TEST_F(FailedRebootTest, RebootPortTaken)
{
    dmSocket::Socket socket;
    ASSERT_EQ(dmSocket::RESULT_OK, dmSocket::New(dmSocket::DOMAIN_IPV4, dmSocket::TYPE_STREAM, dmSocket::PROTOCOL_TCP, &socket));
    dmSocket::Address address;
    address.m_family = dmSocket::DOMAIN_IPV4;
    EXPECT_EQ(dmSocket::RESULT_OK, dmSocket::Bind(socket, address, m_Port));
    EXPECT_EQ(dmSocket::RESULT_OK, dmSocket::Listen(socket, 1));

    m_Engine = CreateConnectionApp();
    dmSocket::Delete(socket);
    ASSERT_NE((dmEngine::HEngine)0, m_Engine);
    if (dmEngineService::GetServicePort(8001))
    {
        ASSERT_EQ(0, GetTestHttpPort(m_Engine));
        return;
    }

    ASSERT_NE(m_Port, GetTestHttpPort(m_Engine));
    m_Port = GetTestHttpPort(m_Engine);
    ASSERT_NE(0, m_Port);
    Fetch("GET", "/ping");
    ASSERT_EQ(200, m_Status);
    ASSERT_STREQ("PONG\n", m_Body.Begin());
}

// An abandoned reboot must release the listener. The next service must advertise the current log port.
TEST_F(FailedRebootTest, FinalizeWithoutRetry)
{
    dmEngineFinalize();
    EXPECT_EQ(dmSocket::RESULT_OK, TryBindServicePort(m_Port));

    InitializeTestEngine();
    m_Engine = CreateConnectionApp();
    ASSERT_NE((dmEngine::HEngine)0, m_Engine);
    m_Port = GetTestHttpPort(m_Engine);
    ASSERT_NE(0, m_Port);
    Fetch("GET", "/info");
    ASSERT_EQ(200, m_Status);
    char log_port[32];
    dmSnPrintf(log_port, sizeof(log_port), "\"log_port\": \"%u\"", (unsigned int)dmLog::GetPort());
    EXPECT_NE((const char*)0, strstr(m_Body.Begin(), log_port));
}

// A bootstrap failure after AppInitialize must release the listener without a STATE_INITIALIZED event.
TEST_F(EngineTest, EngineServiceListenerAfterFailedStartup)
{
    InitializeTestEngine();
    dmEngine::HEngine engine = dmEngine::New();
    const char* broken[] = { "test_engine", "--config=bootstrap.render=/missing-render.renderc" };
    ASSERT_FALSE(dmEngine::Init(engine, DM_ARRAY_SIZE(broken), (char**)broken, true));
    uint16_t port = GetTestHttpPort(engine);
    ASSERT_NE(0, port);
    dmEngine::Delete(engine);
    EXPECT_EQ(dmSocket::RESULT_OK, TryBindServicePort(port));
    dmEngineFinalize();
}

// The extension publishes a borrowed server during initialization and leaves it with its owner on exit.
TEST_F(EngineServiceRuntimeTest, BorrowedListenerSurvivesExit)
{
    ASSERT_EQ(0, GetTestHttpPort(m_Engine));
    ASSERT_TRUE(InitProject());
    ASSERT_EQ(GetPort(), GetTestHttpPort(m_Engine));
    m_Engine->m_RunResult.m_Action = dmEngine::RunResult::EXIT;
    dmEngine::Delete(m_Engine);
    m_Engine = 0;
    ExpectDetachedState();
}

static uint64_t g_InputTime;

static uint64_t InputTime()
{
    return g_InputTime;
}

class InputServiceTest : public EngineServiceRuntimeTest
{
    public:
    char m_Instance[96];

    void SetUp()
    {
        EngineServiceRuntimeTest::SetUp();
        ASSERT_TRUE(InitProject());
        ASSERT_NE((void*)0, ContextRegistryGet(m_Engine->m_ContextRegistry, dmHIDService::CONTEXT_NAME));
        Step();
        ReadInstance(m_Instance, sizeof(m_Instance));
        m_RequestInstance = m_Instance;
        m_RequestContentType = "application/json";
    }

    void StartDrag(dmHID::MouseButton button);
    void BindSharedClick(dmInputDDF::Mouse physical, bool physical_first);
    void MoveDrag();
    void QueueClick();
    void CheckDropAndClick(dmHID::MouseButton button);
    void CheckWheelAndClick(dmInputDDF::Mouse wheel, bool queue_on_release);

    void UseTestClock()
    {
        g_InputTime = 1000000;
        dmHIDService::Unregister(m_Engine->m_ContextRegistry);
        ASSERT_TRUE(dmHIDService::Register(m_Engine->m_ContextRegistry, InputTime));
    }

    void Step()
    {
        dmEngine::StepFrames(m_Engine, 1.0f / 60.0f, 1);
    }

    void ExpectLua(const char* name, const char* expected)
    {
        lua_State* L = dmScript::GetLuaState(m_Engine->m_ScriptContext);
        lua_getglobal(L, name);
        EXPECT_STREQ(expected, lua_tostring(L, -1));
        lua_pop(L, 1);
    }

    void ExpectResponse(int status, const char* contains)
    {
        ASSERT_EQ(status, m_Status);
        ASSERT_STREQ("application/json", m_ContentType);
        ASSERT_STREQ("no-store", m_CacheControl);
        EXPECT_NE((const char*)0, strstr(m_Body.Begin(), contains));
    }

};

static const char INPUT_OWNER[] = R"({"client_id":"a","session_id":"s"})";
static const char INPUT_KEY[] = R"({"client_id":"a","session_id":"s","key":"KEY_UP"})";
static const char INPUT_HOLD[] = R"({"client_id":"a","session_id":"s","key":"KEY_UP","hold_ms":500})";
static const char INPUT_CLICK[] = R"({"client_id":"a","session_id":"s","x":17,"y":32,"request_id":"first"})";
static const char INPUT_CANCEL[] = R"({"client_id":"a","session_id":"s","input_id":1})";

// A real focused script sees distinct click edges, key edges and literal text in exactly the accepted order.
TEST_F(InputServiceTest, FifoThroughLua)
{
    AttachTestWindow();
    Fetch("POST", "/input/click", INPUT_CLICK);
    ExpectResponse(202, "\"accepted_frame\":1");
    ASSERT_STREQ("/input/status/1", m_Location);
    Fetch("POST", "/input/key", INPUT_KEY);
    ExpectResponse(202, "\"queue_position\":2");
    Fetch("POST", "/input/text", R"({"client_id":"a","session_id":"s","text":"{KEY_UP}\u00e9\ud83d\ude00"})");
    ExpectResponse(202, "\"queue_position\":3");
    Fetch("GET", "/input/pending");
    ExpectResponse(200, "\"request_id\":\"first\"");
    dmJson::Document json(128);
    ASSERT_TRUE(json.Parse(m_Body.Begin(), m_Body.Size() - 1, 0, dmJson::PARSE_DECODE_VALUES));
    ASSERT_EQ(3u, json.Get(json.Field(0, "pending")).m_Container.m_Count);
    ExpectLua("input_events", "");
    Step();
    Fetch("GET", "/input/status/1");
    ExpectResponse(200, "\"state\":\"started\"");
    ExpectLua("input_events", "M+");
    ExpectLua("click_point", "17,607");
    Step();
    Fetch("GET", "/input/status/1");
    ExpectResponse(200, "\"state\":\"released\"");
    ExpectResponse(200, "\"start_frame\":2");
    ExpectResponse(200, "\"release_frame\":3");
    ExpectLua("click_point", "17,607");
    Step();
    Step();
    Step();
    ExpectLua("input_events", "M+M-K+K-T");
    ExpectLua("input_text", "{KEY_UP}\xc3\xa9\xf0\x9f\x98\x80");
    Fetch("GET", "/input/status/3");
    ExpectResponse(200, "\"release_frame\":6");
    Fetch("GET", "/input/pending");
    ASSERT_STREQ("{\"pending\":[]}", m_Body.Begin());
}

// Native text already in the packet leaves too little room for the four-byte character. Retry it intact on the next step.
TEST_F(InputServiceTest, Utf8PacketBoundary)
{
    for (uint32_t i = 0; i < dmHID::MAX_CHAR_COUNT - 4; ++i)
    {
        dmHID::AddKeyboardChar(m_Engine->m_HidContext, 'a');
    }

    Fetch("POST", "/input/text", R"({"client_id":"a","session_id":"s","text":"\ud83d\ude00!"})");
    ExpectResponse(202, "\"state\":\"accepted\"");
    Step();
    Fetch("GET", "/input/status/1");
    ExpectResponse(200, "\"state\":\"accepted\"");
    Step();
    char expected[dmHID::MAX_CHAR_COUNT + 8];
    memset(expected, 'a', dmHID::MAX_CHAR_COUNT - 4);
    memcpy(expected + dmHID::MAX_CHAR_COUNT - 4, "\xf0\x9f\x98\x80!", 6);
    ExpectLua("input_text", expected);
    Fetch("GET", "/input/status/1");
    ExpectResponse(200, "\"state\":\"released\"");
}

// A key accepted during the service's Update must reach bindings in that same step.
TEST_F(InputServiceTest, KeyDuringServiceUpdate)
{
    m_PollEngine = m_Engine;
    m_PollStepCount = 1;
    Fetch("POST", "/input/key", INPUT_KEY);
    m_PollEngine = 0;
    ExpectResponse(202, "\"state\":\"accepted\"");

    // The client may finish on the press step or later. Allow at least one step for release.
    Step();
    ExpectLua("input_events", "K+K-");
    Fetch("GET", "/input/status/1");
    ExpectResponse(200, "\"state\":\"released\"");
    dmJson::Document json(64);
    ASSERT_TRUE(json.Parse(m_Body.Begin(), m_Body.Size() - 1, 0, dmJson::PARSE_DECODE_VALUES));
    uint32_t accepted, start, release;
    ASSERT_TRUE(json.UnsignedInteger(json.Field(0, "accepted_frame"), &accepted));
    ASSERT_TRUE(json.UnsignedInteger(json.Field(0, "start_frame"), &start));
    ASSERT_TRUE(json.UnsignedInteger(json.Field(0, "release_frame"), &release));
    EXPECT_EQ(accepted + 1, start);
    EXPECT_EQ(start + 1, release);
}

// Skipped updates must accept input without advancing simulation. Idle throttling must then allow the hold and release.
TEST_F(InputServiceTest, HeldKeyAndThrottle)
{
    UseTestClock();
    dmEngine::SetEngineThrottle(m_Engine, true, 0);
    m_Engine->m_ThrottleCooldown = 1;
    dmEngine::SetUpdateEnabled(false);
    m_PollEngine = m_Engine;
    m_PollStepCount = 1;
    Fetch("POST", "/input/key", INPUT_HOLD);
    m_PollEngine = 0;
    ExpectResponse(202, "\"state\":\"accepted\"");
    Step();
    EXPECT_EQ(1u, m_Engine->m_Stats.m_FrameCount);
    ExpectLua("input_events", "");
    dmEngine::SetUpdateEnabled(true);
    Step();
    ExpectLua("input_events", "K+");
    dmHID::KeyboardPacket packet;
    ASSERT_TRUE(dmHID::GetKeyboardPacket(dmHID::GetKeyboard(m_Engine->m_HidContext, 0), &packet));
    ASSERT_FALSE(dmHID::GetKey(&packet, dmHID::KEY_UP));
    g_InputTime += 499999;
    Step();
    ExpectLua("input_events", "K+K=");
    ++g_InputTime;
    Step();
    ExpectLua("input_events", "K+K=K-");
    Fetch("GET", "/input/status/1");
    ExpectResponse(200, "\"release_time_us\":1500000");
}

// Physical polls leave queued input untouched. Cancelling, draining or detaching it allows throttling again.
TEST_F(InputServiceTest, PendingInputLifetime)
{
    dmHID::HContext hid = m_Engine->m_HidContext;
    dmHID::Update(hid);
    ASSERT_FALSE(dmHID::Update(hid));
    Fetch("POST", "/input/key", INPUT_KEY);
    EXPECT_TRUE(dmHID::HasSimulator(hid));
    EXPECT_FALSE(dmHID::Update(hid));
    EXPECT_TRUE(dmHID::HasSimulator(hid));
    Fetch("POST", "/input/cancel", INPUT_CANCEL);
    ExpectResponse(200, "\"state\":\"cancelled\"");
    EXPECT_FALSE(dmHID::HasSimulator(hid));
    Fetch("POST", "/input/key", INPUT_KEY);
    Step();
    EXPECT_TRUE(dmHID::HasSimulator(hid));
    Step();
    EXPECT_FALSE(dmHID::HasSimulator(hid));
    ExpectLua("input_events", "K+K-");
    Fetch("POST", "/input/key", INPUT_HOLD);
    EXPECT_TRUE(dmHID::HasSimulator(hid));
    dmHIDService::Unregister(m_Engine->m_ContextRegistry);
    EXPECT_FALSE(dmHID::HasSimulator(hid));
    Step();
    ExpectNoInputService();
    ExpectLua("input_events", "K+K-");
}

static const char INPUT_WRITER_CONTEXT[] = "test_input_writer";

static dmExtension::Result UpdateInputWriter(dmExtension::Params* params)
{
    HContextRegistry registry = dmExtension::ParamsGetContextRegistry(params);
    dmHID::HContext hid = (dmHID::HContext)ContextRegistryGet(registry, INPUT_WRITER_CONTEXT);
    if (hid)
    {
        dmHID::AddKeyboardChar(hid, 'P');
        ContextRegistrySet(registry, INPUT_WRITER_CONTEXT, 0);
    }

    return dmExtension::RESULT_OK;
}

static dmExtension::Result RegisterInputWriter(dmExtension::HExtension extension)
{
    dmExtension::SetUpdateFn(extension, UpdateInputWriter);
    return dmExtension::RESULT_OK;
}

DM_DECLARE_EXTENSION(TestInputWriter, RegisterInputWriter, 0)

// Preserve another extension's raw mouse and text writes while resolving service input in the same frame.
TEST_F(InputServiceTest, ExtensionInput)
{
    dmHID::HContext hid = m_Engine->m_HidContext;
    dmHID::HMouse mouse = dmHID::GetMouse(hid, 0);
    Fetch("POST", "/input/key", INPUT_KEY);
    dmHID::SetMousePosition(mouse, 40, 50);
    dmHID::SetMouseButton(mouse, dmHID::MOUSE_BUTTON_LEFT, true);
    Step();
    EXPECT_TRUE(dmInput::Pressed(m_Engine->m_GameInputBinding, dmHashString64("up")));
    EXPECT_TRUE(dmInput::Pressed(m_Engine->m_GameInputBinding, dmHashString64("click")));
    ExpectLua("click_point", "40,589");
    dmHID::SetMouseButton(mouse, dmHID::MOUSE_BUTTON_LEFT, false);
    Step();
    EXPECT_TRUE(dmInput::Released(m_Engine->m_GameInputBinding, dmHashString64("up")));
    EXPECT_TRUE(dmInput::Released(m_Engine->m_GameInputBinding, dmHashString64("click")));

    ContextRegistrySet(m_Engine->m_ContextRegistry, INPUT_WRITER_CONTEXT, hid);
    Fetch("POST", "/input/text", R"({"client_id":"a","session_id":"s","text":"Q"})");
    Step();
    ExpectLua("input_text", "PQ");
    Step();
    ExpectLua("input_text", "PQ");
}

// Only the owning client/session may mutate the FIFO. Cancellation leaves one update for the up edge.
TEST_F(InputServiceTest, OwnershipAndCancel)
{
    UseTestClock();
    Fetch("POST", "/input/key", INPUT_HOLD);
    Step();
    Fetch("POST", "/input/cancel", R"({"client_id":"a","session_id":"other","input_id":1})");
    ExpectResponse(409, "input_controller_busy");
    Fetch("POST", "/input/flush", R"({"client_id":"b","session_id":"s"})");
    ExpectResponse(409, "input_controller_busy");
    Fetch("POST", "/input/key", INPUT_KEY);
    Fetch("POST", "/input/cancel", R"({"client_id":"a","session_id":"s","input_id":2})");
    ExpectResponse(200, "\"state\":\"cancelled\"");
    ExpectResponse(200, "\"start_frame\":null");
    Fetch("POST", "/input/cancel", INPUT_CANCEL);
    ExpectResponse(200, "\"state\":\"cancelling\"");
    Step();
    Fetch("GET", "/input/status/1");
    ExpectResponse(200, "\"state\":\"cancelled\"");
    ExpectResponse(200, "\"release_frame\":3");
    ExpectLua("input_events", "K+K-");
}

// A lease can expire while simulation is paused. The next controller cannot mask a pending release with another down.
TEST_F(InputServiceTest, LeaseExpiryAndSuccessor)
{
    UseTestClock();
    Fetch("PUT", "/input/configure", R"({"client_id":"a","session_id":"s","lease_ms":100})");
    ExpectResponse(200, "\"lease_ms\":100");
    Fetch("POST", "/input/key", INPUT_HOLD);
    Fetch("POST", "/input/key", INPUT_KEY);
    Step();
    g_InputTime += 99999;
    Fetch("GET", "/input/status/1");
    ExpectResponse(200, "\"state\":\"started\"");
    ++g_InputTime;
    Fetch("POST", "/input/key", R"({"client_id":"b","session_id":"s","key":"KEY_UP"})");
    ExpectResponse(202, "\"queue_position\":2");
    Fetch("GET", "/input/status/2");
    ExpectResponse(200, "lease_expired");
    Step();
    Fetch("GET", "/input/status/1");
    ExpectResponse(200, "lease_expired");
    ExpectResponse(200, "\"release_frame\":3");
    Step();
    Step();
    ExpectLua("input_events", "K+K-K+K-");
}

void InputServiceTest::StartDrag(dmHID::MouseButton button)
{
    AttachTestWindow();
    dmHID::HMouse mouse = dmHID::GetMouse(m_Engine->m_HidContext, 0);
    dmHID::SetMousePosition(mouse, 40, 50);
    dmHID::SetMouseButton(mouse, button, true);
    Step();
}

void InputServiceTest::BindSharedClick(dmInputDDF::Mouse physical, bool physical_first)
{
    dmInputDDF::MouseTrigger triggers[] = {
        { physical_first ? physical : dmInputDDF::MOUSE_BUTTON_LEFT, "click" },
        { physical_first ? dmInputDDF::MOUSE_BUTTON_LEFT : physical, "click" },
    };
    dmInputDDF::InputBinding ddf = {};
    ddf.m_MouseTrigger.m_Data = triggers;
    ddf.m_MouseTrigger.m_Count = DM_ARRAY_SIZE(triggers);
    dmInput::SetBinding(m_Engine->m_GameInputBinding, &ddf);
}

void InputServiceTest::MoveDrag()
{
    dmHID::SetMousePosition(dmHID::GetMouse(m_Engine->m_HidContext, 0), 50, 46);
    Step();
    ExpectLua("input_events", "M+M=");
    ExpectLua("click_point", "50,593");
}

void InputServiceTest::QueueClick()
{
    Fetch("POST", "/input/click", INPUT_CLICK);
    ExpectResponse(202, "\"state\":\"accepted\"");
}

void InputServiceTest::CheckDropAndClick(dmHID::MouseButton button)
{
    Fetch("GET", "/input/status/1");
    ExpectResponse(200, "\"state\":\"accepted\"");

    dmHID::HMouse mouse = dmHID::GetMouse(m_Engine->m_HidContext, 0);
    dmHID::SetMousePosition(mouse, 60, 42);
    dmHID::SetMouseButton(mouse, button, false);
    Step();
    ExpectLua("input_events", "M+M=M-");
    ExpectLua("click_point", "60,597");
    const dmInput::Action* drop = dmInput::GetAction(m_Engine->m_GameInputBinding, dmHashString64("click"));
    ASSERT_NE((const dmInput::Action*)0, drop);
    EXPECT_TRUE(drop->m_Released);
    EXPECT_EQ(10, drop->m_DX);
    EXPECT_EQ(-4, drop->m_DY);
    Fetch("GET", "/input/status/1");
    ExpectResponse(200, "\"state\":\"accepted\"");

    Step();
    ExpectLua("input_events", "M+M=M-M+");
    ExpectLua("click_point", "17,607");
    Step();
    ExpectLua("input_events", "M+M=M-M+M-");
    ExpectLua("click_point", "17,607");
    Fetch("GET", "/input/status/1");
    ExpectResponse(200, "\"state\":\"released\"");
}

// A queued click must wait through a physical drag and its release so Lua receives the drop at the real cursor.
TEST_F(InputServiceTest, ClickAfterPhysicalDrag)
{
    StartDrag(dmHID::MOUSE_BUTTON_LEFT);
    QueueClick();
    MoveDrag();
    CheckDropAndClick(dmHID::MOUSE_BUTTON_LEFT);
}

// A left press queued on the right drop must not keep their shared action held.
TEST_P(InputServiceTest, SharedClickPressOnDrop)
{
    BindSharedClick(dmInputDDF::MOUSE_BUTTON_RIGHT, GetParam());
    StartDrag(dmHID::MOUSE_BUTTON_RIGHT);
    MoveDrag();
    QueueClick();
    CheckDropAndClick(dmHID::MOUSE_BUTTON_RIGHT);
}

// A left click queued one update earlier must not replace the right drop with a simulated release.
TEST_P(InputServiceTest, SharedClickReleaseOnDrop)
{
    BindSharedClick(dmInputDDF::MOUSE_BUTTON_RIGHT, GetParam());
    StartDrag(dmHID::MOUSE_BUTTON_RIGHT);
    QueueClick();
    MoveDrag();
    CheckDropAndClick(dmHID::MOUSE_BUTTON_RIGHT);
}

void InputServiceTest::CheckWheelAndClick(dmInputDDF::Mouse wheel, bool queue_on_release)
{
    BindSharedClick(wheel, GetParam());
    AttachTestWindow();
    dmHID::HMouse mouse = dmHID::GetMouse(m_Engine->m_HidContext, 0);
    dmHID::SetMousePosition(mouse, 40, 50);
    dmHID::SetMouseWheel(mouse, wheel == dmInputDDF::MOUSE_WHEEL_UP ? 1 : -1);
    if (!queue_on_release)
    {
        QueueClick();
    }

    Step();
    ExpectLua("input_events", "M+");
    ExpectLua("click_point", "40,589");
    if (queue_on_release)
    {
        QueueClick();
    }

    dmHID::SetMousePosition(mouse, 60, 42);
    Step();
    ExpectLua("input_events", "M+M-");
    ExpectLua("click_point", "60,597");
    const dmInput::Action* release = dmInput::GetAction(m_Engine->m_GameInputBinding, dmHashString64("click"));
    ASSERT_NE((const dmInput::Action*)0, release);
    EXPECT_TRUE(release->m_Released);
    EXPECT_EQ(20, release->m_DX);
    EXPECT_EQ(-8, release->m_DY);
    Fetch("GET", "/input/status/1");
    ExpectResponse(200, "\"state\":\"accepted\"");

    Step();
    ExpectLua("input_events", "M+M-M+");
    ExpectLua("click_point", "17,607");
    Step();
    ExpectLua("input_events", "M+M-M+M-");
    ExpectLua("click_point", "17,607");
    Fetch("GET", "/input/status/1");
    ExpectResponse(200, "\"state\":\"released\"");
}

// A click queued with an upward scroll must leave the wheel release at the real cursor.
TEST_P(InputServiceTest, ClickOnWheelUp)
{
    CheckWheelAndClick(dmInputDDF::MOUSE_WHEEL_UP, false);
}

// An upward scroll must release before a click queued on the following update presses.
TEST_P(InputServiceTest, ClickOnWheelUpRelease)
{
    CheckWheelAndClick(dmInputDDF::MOUSE_WHEEL_UP, true);
}

// A click queued with a downward scroll must preserve the physical release and its delta.
TEST_P(InputServiceTest, ClickOnWheelDown)
{
    CheckWheelAndClick(dmInputDDF::MOUSE_WHEEL_DOWN, false);
}

// A click queued on a downward scroll's release must produce a separate press.
TEST_P(InputServiceTest, ClickOnWheelDownRelease)
{
    CheckWheelAndClick(dmInputDDF::MOUSE_WHEEL_DOWN, true);
}

static const bool physical_trigger_first[] = { false, true };
INSTANTIATE_TEST_CASE_P(MouseTriggerOrder, InputServiceTest, jc_test_values_in(physical_trigger_first));

// A wheel trigger bound in the opposite direction must not postpone the click.
TEST_F(InputServiceTest, ClickDuringOppositeScroll)
{
    BindSharedClick(dmInputDDF::MOUSE_WHEEL_UP, true);
    AttachTestWindow();
    dmHID::SetMouseWheel(dmHID::GetMouse(m_Engine->m_HidContext, 0), -1);
    QueueClick();
    Step();
    ExpectLua("input_events", "M+");
    ExpectLua("click_point", "17,607");
    Step();
    ExpectLua("input_events", "M+M-");
}

// A drag bound to a different action must not delay an automated click.
TEST_F(InputServiceTest, ClickDuringUnrelatedDrag)
{
    StartDrag(dmHID::MOUSE_BUTTON_RIGHT);
    ExpectLua("input_events", "R+");
    QueueClick();
    Step();
    EXPECT_TRUE(dmInput::Pressed(m_Engine->m_GameInputBinding, dmHashString64("click")));
    Step();
    EXPECT_TRUE(dmInput::Released(m_Engine->m_GameInputBinding, dmHashString64("click")));
    Fetch("GET", "/input/status/1");
    ExpectResponse(200, "\"state\":\"released\"");
}

// Restoring the physical cursor after a click must not send a phantom move alongside the next queued key.
TEST_F(InputServiceTest, MouseMotionAfterClick)
{
    AttachTestWindow();
    dmHID::HMouse mouse = dmHID::GetMouse(m_Engine->m_HidContext, 0);
    dmHID::SetMousePosition(mouse, 40, 50);
    Step();
    Fetch("POST", "/input/click", INPUT_CLICK);
    Fetch("POST", "/input/key", INPUT_KEY);
    Step();
    Step();
    ExpectLua("input_events", "M+M-");
    ExpectLua("mouse_moves", "40,-50;-23,18;");
    Step();
    ExpectLua("input_events", "M+M-K+");
    ExpectLua("mouse_moves", "40,-50;-23,18;");
}

// The press must not discard physical movement polled after the last native update.
TEST_F(InputServiceTest, MouseMotionOnClickPress)
{
    AttachTestWindow();
    dmHID::HMouse mouse = dmHID::GetMouse(m_Engine->m_HidContext, 0);
    dmHID::SetMousePosition(mouse, 40, 50);
    Step();
    Fetch("POST", "/input/click", R"({"client_id":"a","session_id":"s","x":40,"y":50})");
    dmHID::SetMousePosition(mouse, 60, 42);
    Step();
    ExpectLua("input_events", "M+");
    ExpectLua("click_point", "40,589");
    Step();
    ExpectLua("input_events", "M+M-");
    ExpectLua("click_point", "40,589");
    ExpectLua("mouse_moves", "40,-50;");
    Step();
    ExpectLua("mouse_moves", "40,-50;20,8;");
    Step();
    ExpectLua("mouse_moves", "40,-50;20,8;");
}

// A physical move between click edges must reach Lua exactly once after the click releases at the injected point.
TEST_F(InputServiceTest, MouseMotionDuringClick)
{
    AttachTestWindow();
    dmHID::HMouse mouse = dmHID::GetMouse(m_Engine->m_HidContext, 0);
    dmHID::SetMousePosition(mouse, 40, 50);
    Step();
    Fetch("POST", "/input/click", INPUT_CLICK);
    Step();
    ExpectLua("input_events", "M+");
    dmHID::SetMousePosition(mouse, 60, 42);
    Step();
    ExpectLua("input_events", "M+M-");
    ExpectLua("click_point", "17,607");
    ExpectLua("mouse_moves", "40,-50;-23,18;");
    Step();
    ExpectLua("mouse_moves", "40,-50;-23,18;20,8;");
    Step();
    ExpectLua("mouse_moves", "40,-50;-23,18;20,8;");
}

// A second queued click must not overwrite the undelivered physical movement from the first click.
TEST_F(InputServiceTest, MouseMotionAcrossQueuedClicks)
{
    AttachTestWindow();
    dmHID::HMouse mouse = dmHID::GetMouse(m_Engine->m_HidContext, 0);
    dmHID::SetMousePosition(mouse, 40, 50);
    Step();
    const char* click = R"({"client_id":"a","session_id":"s","x":40,"y":50})";
    Fetch("POST", "/input/click", click);
    ExpectResponse(202, "\"queue_position\":1");
    Fetch("POST", "/input/click", click);
    ExpectResponse(202, "\"queue_position\":2");

    Step();
    ExpectLua("input_events", "M+");
    dmHID::SetMousePosition(mouse, 60, 42);
    Step();
    Step();
    Step();
    ExpectLua("input_events", "M+M-M+M-");
    ExpectLua("click_point", "40,589");
    ExpectLua("mouse_moves", "40,-50;");
    Step();
    ExpectLua("mouse_moves", "40,-50;20,8;");
    Step();
    ExpectLua("mouse_moves", "40,-50;20,8;");

    // A later click at the new cursor position must not replay the movement.
    Fetch("POST", "/input/click", R"({"client_id":"a","session_id":"s","x":60,"y":42})");
    Step();
    Step();
    Step();
    ExpectLua("input_events", "M+M-M+M-M+M-");
    ExpectLua("mouse_moves", "40,-50;20,8;");
}

// Consecutive clicks move from the previous click until a native update restores the physical cursor as the starting point.
TEST_F(InputServiceTest, MouseMotionBetweenQueuedClicks)
{
    AttachTestWindow();
    dmHID::SetMousePosition(dmHID::GetMouse(m_Engine->m_HidContext, 0), 40, 50);
    Step();
    Fetch("POST", "/input/click", INPUT_CLICK);
    Fetch("POST", "/input/click", INPUT_CLICK);
    Fetch("POST", "/input/click", R"({"client_id":"a","session_id":"s","x":40,"y":50})");
    Fetch("POST", "/input/click", INPUT_CLICK);

    Step();
    Step();
    Step();
    Step();
    ExpectLua("input_events", "M+M-M+M-");
    ExpectLua("mouse_moves", "40,-50;-23,18;");
    Step();
    ExpectLua("click_point", "40,589");
    ExpectLua("mouse_moves", "40,-50;-23,18;23,-18;");
    Step();
    Step();
    Step();
    ExpectLua("input_events", "M+M-M+M-M+M-M+M-");
    ExpectLua("mouse_moves", "40,-50;-23,18;23,-18;-23,18;");

    // Even a stationary native update resets the starting point for the next click.
    Step();
    ExpectLua("mouse_moves", "40,-50;-23,18;23,-18;-23,18;");
    Fetch("POST", "/input/click", INPUT_CLICK);
    Step();
    ExpectLua("mouse_moves", "40,-50;-23,18;23,-18;-23,18;-23,18;");
}

// A binding that first sees the mouse on release must not treat the origin as the previous native position.
TEST_F(InputServiceTest, MouseBindingDuringClick)
{
    AttachTestWindow();
    dmHID::SetMousePosition(dmHID::GetMouse(m_Engine->m_HidContext, 0), 40, 50);
    Step();
    dmInput::HBinding keys_only;
    ASSERT_EQ(dmResource::RESULT_OK, dmResource::Get(m_Engine->m_Factory, "/default.input_bindingc", (void**)&keys_only));
    dmInput::HBinding original = m_Engine->m_GameInputBinding;
    m_Engine->m_GameInputBinding = keys_only;
    Fetch("POST", "/input/click", INPUT_CLICK);
    Step();
    m_Engine->m_GameInputBinding = original;
    dmResource::Release(m_Engine->m_Factory, keys_only);
    Step();
    Step();
    Fetch("GET", "/input/status/1");
    ExpectResponse(200, "\"state\":\"released\"");
    ExpectLua("mouse_moves", "40,-50;");
}

// A flush cancels queued text immediately and releases the active pointer at its pressed coordinates on the next step.
TEST_F(InputServiceTest, FlushMouse)
{
    AttachTestWindow();
    Fetch("POST", "/input/click", INPUT_CLICK);
    Fetch("POST", "/input/text", R"({"client_id":"a","session_id":"s","text":"skip"})");
    Step();
    Fetch("POST", "/input/flush", INPUT_OWNER);
    ExpectResponse(200, "\"cancelled\":2");
    Fetch("GET", "/input/status/2");
    ExpectResponse(200, "\"state\":\"cancelled\"");
    dmHID::HMouse mouse = dmHID::GetMouse(m_Engine->m_HidContext, 0);
    dmHID::SetMousePosition(mouse, 2, 1);
    Step();
    ExpectLua("input_events", "M+M-");
    ExpectLua("click_point", "17,607");
    Fetch("GET", "/input/status/1");
    ExpectResponse(200, "\"state\":\"cancelled\"");
    dmHID::SetMousePosition(mouse, 3, 4);
    Step();
    ExpectLua("mouse_moves", "17,-32;3,-4;");
    Fetch("PUT", "/input/configure", R"({"client_id":"b","session_id":"s"})");
    ExpectResponse(200, "\"lease_ms\":5000");
}

// Geometry can change after admission while another action is ahead of the click in the queue.
TEST_F(InputServiceTest, WindowRevisionBeforePress)
{
    AttachTestWindow();
    Fetch("GET", "/window");
    dmJson::Document json(64);
    ASSERT_TRUE(json.Parse(m_Body.Begin(), m_Body.Size() - 1, 0, dmJson::PARSE_DECODE_VALUES));
    const char* revision = json.String(json.Field(0, "revision"), 0);
    ASSERT_NE((const char*)0, revision);
    char body[256];
    dmSnPrintf(body, sizeof(body), R"({"client_id":"a","session_id":"s","x":1,"y":2,"expected_window_revision":"%s"})", revision);
    Fetch("POST", "/input/key", INPUT_KEY);
    Fetch("POST", "/input/click", body);
    ExpectResponse(202, "\"queue_position\":2");
    Fetch("POST", "/window/resize", R"({"width":640,"height":360})");
    ASSERT_EQ(202, m_Status);
    Step();
    Step();
    Step();
    Fetch("GET", "/input/status/2");
    ExpectResponse(200, "window_revision_changed");
    ExpectLua("input_events", "K+K-");
    Fetch("POST", "/input/click", body);
    ExpectResponse(409, "window_revision_changed");
}

// A replacement engine rejects old handles even when its fresh queue allocates the same numeric ID.
TEST_F(InputServiceTest, RebootDuringHold)
{
    Fetch("POST", "/input/key", INPUT_HOLD);
    Step();
    Fetch("POST", "/input/text", R"({"client_id":"a","session_id":"s","text":"discard"})");
    ExpectLua("input_events", "K+");
    dmEngine::Delete(m_Engine);
    CreateEngineWithService();
    m_RequestInstance = 0;
    ExpectNoInputService();
    ASSERT_TRUE(InitProject());
    Step();
    char current[96];
    ReadInstance(current, sizeof(current));
    m_RequestInstance = current;
    Fetch("POST", "/input/key", INPUT_KEY);
    ExpectResponse(202, "\"input_id\":1");
    m_RequestInstance = m_Instance;
    Fetch("GET", "/input/status/1");
    ExpectResponse(410, "stale_instance");
    Fetch("POST", "/input/cancel", INPUT_CANCEL);
    ExpectResponse(410, "stale_instance");
    Step();
    Step();
    ExpectLua("input_events", "K+K-");
}

// Input discovery is instance-independent. A headless window cannot accept clicks, even with a connected mouse.
TEST_F(InputServiceTest, DiscoveryAndHeadless)
{
    m_RequestInstance = 0;
    Fetch("GET", "/openapi.json");
    ASSERT_EQ(200, m_Status);
    dmJson::Document json(256);
    ASSERT_TRUE(json.Parse(m_Body.Begin(), m_Body.Size() - 1, 0, dmJson::PARSE_DECODE_VALUES));
    int paths = json.Field(0, "paths");
    const char* routes[] = { "/input/capabilities", "/input/configure", "/input/click", "/input/key", "/input/text",
                             "/input/pending", "/input/status/{id}", "/input/cancel", "/input/flush" };
    for (uint32_t i = 0; i < DM_ARRAY_SIZE(routes); ++i)
    {
        ASSERT_GE(json.Field(paths, routes[i]), 0);
    }

    Fetch("GET", "/input/capabilities");
    ExpectResponse(200, "\"click\":false");
    ExpectResponse(200, "\"key\":true");
    Fetch("GET", "/input/pending");
    ExpectResponse(400, "missing_instance");
    Fetch("POST", "/input/key", INPUT_KEY);
    ExpectResponse(400, "missing_instance");
    m_RequestInstance = m_Instance;
    Fetch("POST", "/input/click", INPUT_CLICK);
    ExpectResponse(501, "drawable_unavailable");
    AttachTestWindow();
    Fetch("GET", "/input/capabilities");
    ExpectResponse(200, "\"click\":true");
}

// Reject malformed requests before they acquire ownership or queue a default action.
TEST_F(InputServiceTest, InvalidRequests)
{
    AttachTestWindow();
    Fetch("GET", "/input/key");
    ExpectResponse(405, "method_not_allowed");
    ASSERT_STREQ("POST", m_Allow);
    Fetch("GET", "/input/status/01");
    ExpectResponse(404, "input_not_found");
    Fetch("GET", "/input/status/1");
    ExpectResponse(404, "input_not_found");
    Fetch("GET", "/input/capabilities?x=1");
    ExpectResponse(404, "not_found");
    Fetch("POST", "/input/key", R"({"key":"KEY_UP"})");
    ExpectResponse(400, "invalid_identity");
    Fetch("POST", "/input/key", R"({"client_id":"a","session_id":"s","key":"KEY_UP","key":"KEY_DOWN"})");
    ExpectResponse(400, "invalid_body");
    Fetch("POST", "/input/key", R"({"client_id":"a","session_id":"s","key":"KEY_UP","hold_ms":null})");
    ExpectResponse(400, "invalid_hold");
    Fetch("POST", "/input/key", R"({"client_id":"a","session_id":"s","key":"KEY_UP","hold_ms":60001})");
    ExpectResponse(400, "invalid_hold");
    Fetch("POST", "/input/key", R"({"client_id":"a","session_id":"s","key":"MAX_KEY_COUNT"})");
    ExpectResponse(400, "unsupported_key");
    Fetch("POST", "/input/key", R"({"client_id":"a","session_id":"s","key":"KEY_INVALID"})");
    ExpectResponse(400, "unsupported_key");
    Fetch("POST", "/input/click", R"({"client_id":"a","session_id":"s","x":1.5,"y":0})");
    ExpectResponse(400, "invalid_point");
    Fetch("POST", "/input/click", R"({"client_id":"a","session_id":"s","x":960,"y":0})");
    ExpectResponse(400, "outside_drawable");
    Fetch("POST", "/input/click", R"({"client_id":"a","session_id":"s","x":0,"y":0,"button":"side"})");
    ExpectResponse(400, "invalid_button");
    Fetch("POST", "/input/click", R"({"client_id":"a","session_id":"s","x":0,"y":0,"button":null})");
    ExpectResponse(400, "invalid_button");
    Fetch("POST", "/input/click", R"({"client_id":"a","session_id":"s","x":0,"y":0,"touch":true})");
    ExpectResponse(400, "unknown_field");
    Fetch("POST", "/input/text", R"({"client_id":"a","session_id":"s","text":"a\u0000b"})");
    ExpectResponse(400, "invalid_body");
    Fetch("POST", "/input/text", R"({"client_id":"a","session_id":"s","text":""})");
    ExpectResponse(400, "invalid_text");
    Fetch("PUT", "/input/configure", R"({"client_id":"a","session_id":"s","lease_ms":99})");
    ExpectResponse(400, "invalid_lease");
    Fetch("POST", "/input/text", "", false, 8193);
    ExpectResponse(413, "body_too_large");
    Fetch("GET", "/input/pending");
    ExpectResponse(200, "\"pending\":[]");
    Fetch("PUT", "/input/configure", R"({"client_id":"b","session_id":"s"})");
    ExpectResponse(200, "\"lease_ms\":5000");
}

// Multiple updates carry long UTF-8 input without losing the character at a packet boundary. Cancellation discards the suffix.
TEST_F(InputServiceTest, LongTextAndCancellation)
{
    char message[4098];
    memset(message, 'x', sizeof(message));
    message[4097] = 0;
    char body[4300];
    const char* format = R"({"client_id":"a","session_id":"s","text":"%s"})";
    dmSnPrintf(body, sizeof(body), format, message);
    Fetch("POST", "/input/text", body);
    ExpectResponse(400, "invalid_text");
    message[4096] = 0;
    memcpy(message + 253, "\xf0\x9f\x98\x80", 4);
    dmSnPrintf(body, sizeof(body), format, message);
    Fetch("POST", "/input/text", body);
    ExpectResponse(202, "\"state\":\"accepted\"");
    Step();
    Fetch("GET", "/input/status/1");
    ExpectResponse(200, "\"state\":\"started\"");
    Fetch("POST", "/input/cancel", INPUT_CANCEL);
    Step();
    char prefix[254];
    memcpy(prefix, message, 253);
    prefix[253] = 0;
    ExpectLua("input_text", prefix);
    Fetch("POST", "/input/text", body);
    dmEngine::StepFrames(m_Engine, 1.0f / 60.0f, 17);
    Fetch("GET", "/input/status/2");
    ExpectResponse(200, "\"state\":\"released\"");
    char expected[4400];
    dmSnPrintf(expected, sizeof(expected), "%s%s", prefix, message);
    ExpectLua("input_text", expected);
}

// The queue applies backpressure independently of terminal history, which evicts only completed receipts.
TEST_F(InputServiceTest, BoundedQueueAndHistory)
{
    UseTestClock();
    for (uint32_t batch = 0; batch < 5; ++batch)
    {
        for (uint32_t i = 0; i < 32; ++i)
        {
            Fetch("POST", "/input/key", INPUT_KEY);
            ASSERT_EQ(202, m_Status);
        }

        Fetch("POST", "/input/key", INPUT_KEY);
        ExpectResponse(409, "input_queue_full");
        Fetch("POST", "/input/flush", INPUT_OWNER);
        ExpectResponse(200, "\"cancelled\":32");
    }

    Fetch("GET", "/input/status/1");
    ExpectResponse(410, "expired_input");
    Fetch("GET", "/input/status/33");
    ExpectResponse(200, "\"state\":\"cancelled\"");
    Fetch("GET", "/input/status/160");
    ExpectResponse(200, "\"state\":\"cancelled\"");
    Fetch("GET", "/input/status/161");
    ExpectResponse(404, "input_not_found");
}

// Ending an automated press must not synthesize an up/down pair for a key the player is still holding.
TEST_F(InputServiceTest, PhysicalKeyDuringRelease)
{
    Fetch("POST", "/input/key", INPUT_KEY);
    Step();
    dmHID::HKeyboard keyboard = dmHID::GetKeyboard(m_Engine->m_HidContext, 0);
    dmHID::SetKey(keyboard, dmHID::KEY_UP, true);
    Step();
    Fetch("GET", "/input/status/1");
    ExpectResponse(200, "\"state\":\"released\"");
    ExpectLua("input_events", "K+K=");
    dmHID::SetKey(keyboard, dmHID::KEY_UP, false);
    Step();
    ExpectLua("input_events", "K+K=K-");
}

// A controller can keep a long key hold alive by renewing before the original deadline.
TEST_F(InputServiceTest, RenewDuringHold)
{
    UseTestClock();
    Fetch("PUT", "/input/configure", R"({"client_id":"a","session_id":"s","lease_ms":300})");
    Fetch("POST", "/input/key", INPUT_HOLD);
    Step();
    g_InputTime += 250000;
    Fetch("PUT", "/input/configure", INPUT_OWNER);
    ExpectResponse(200, "\"lease_ms\":300");
    g_InputTime += 250000;
    Step();
    Fetch("GET", "/input/status/1");
    ExpectResponse(200, "\"state\":\"released\"");
    ExpectLua("input_events", "K+K-");
}

// Distinct right and middle clicks at the drawable edges must preserve the native pointer between steps and on teardown.
TEST_F(InputServiceTest, MouseButtonsAndTeardown)
{
    AttachTestWindow();
    dmHID::HMouse mouse = dmHID::GetMouse(m_Engine->m_HidContext, 0);
    dmHID::SetMousePosition(mouse, 40, 50);
    Fetch("POST", "/input/click", R"({"client_id":"a","session_id":"s","x":0,"y":0,"button":"right"})");
    ExpectResponse(202, "\"queue_position\":1");
    Fetch("POST", "/input/click", R"({"client_id":"a","session_id":"s","x":959,"y":639,"button":"middle"})");
    ExpectResponse(202, "\"queue_position\":2");
    Step();
    Step();
    ExpectLua("input_events", "R+R-");
    ExpectLua("click_point", "0,639");
    Step();
    ExpectLua("input_events", "R+R-B+");
    ExpectLua("click_point", "959,0");
    // Neither click has delivered the physical move from (0, 0) to (40, 50).
    ExpectLua("mouse_moves", "959,-639;");
    dmHIDService::Unregister(m_Engine->m_ContextRegistry);
    ExpectNoInputService();
    dmHID::MousePacket packet;
    ASSERT_TRUE(dmHID::GetMousePacket(mouse, &packet));
    ASSERT_FALSE(dmHID::GetMouseButton(&packet, dmHID::MOUSE_BUTTON_RIGHT));
    ASSERT_FALSE(dmHID::GetMouseButton(&packet, dmHID::MOUSE_BUTTON_MIDDLE));
    ASSERT_EQ(40, packet.m_PositionX);
    ASSERT_EQ(50, packet.m_PositionY);
    Step();
    ExpectLua("input_events", "R+R-B+B-");
    ExpectLua("mouse_moves", "959,-639;40,-50;");
}

// Match the screenshot service's JSON media types, including case and whitespace, without accepting partial matches.
TEST_F(InputServiceTest, JsonContentType)
{
    const char* invalid[] = { 0, "text/plain", "application/jsonx", "application/json other" };
    for (uint32_t i = 0; i < DM_ARRAY_SIZE(invalid); ++i)
    {
        m_RequestContentType = invalid[i];
        Fetch("POST", "/input/key", INPUT_KEY);
        ExpectResponse(400, "invalid_content_type");
    }

    const char* valid[] = { "Application/JSON", "application/json; charset=UTF-8", "application/json ; charset=utf-8", "APPLICATION/JSON\t; charset=utf-8" };
    for (uint32_t i = 0; i < DM_ARRAY_SIZE(valid); ++i)
    {
        m_RequestContentType = valid[i];
        Fetch("POST", "/input/key", INPUT_KEY);
        ExpectResponse(202, "\"state\":\"accepted\"");
    }
}

// Rejected queue operations must leave both the pending input and the owner's lease intact.
TEST_F(InputServiceTest, InvalidQueueOperations)
{
    Fetch("POST", "/input/flush", INPUT_OWNER);
    ExpectResponse(409, "input_not_owned");
    Fetch("POST", "/input/key", INPUT_KEY);
    ExpectResponse(202, "\"input_id\":1");
    Fetch("POST", "/input/cancel", INPUT_OWNER);
    ExpectResponse(400, "invalid_id");
    Fetch("POST", "/input/cancel", R"({"client_id":"a","session_id":"s","input_id":0})");
    ExpectResponse(400, "invalid_id");
    Fetch("POST", "/input/cancel", R"({"client_id":"a","session_id":"s","input_id":2})");
    ExpectResponse(404, "input_not_found");
    Fetch("POST", "/input/flush", INPUT_CANCEL);
    ExpectResponse(400, "unknown_field");
    const char* paths[] = { "/input/pending", "/input/status/1" };
    for (uint32_t i = 0; i < DM_ARRAY_SIZE(paths); ++i)
    {
        char request[256];
        dmSnPrintf(request, sizeof(request), "GET %s HTTP/1.1\r\nHost: localhost\r\nX-Engine-Instance: %s\r\nContent-Length: 4\r\n\r\nbody", paths[i], m_Instance);
        dmSocket::Socket socket = OpenRequest(request);
        ASSERT_NE(dmSocket::INVALID_SOCKET_HANDLE, socket);
        ReadResponse(socket);
        ASSERT_NE((const char*)0, strstr(m_Body.Begin(), "400 Bad Request"));
        ASSERT_NE((const char*)0, strstr(m_Body.Begin(), "unexpected_body"));
    }

    Fetch("PUT", "/input/configure", R"({"client_id":"b","session_id":"s"})");
    ExpectResponse(409, "input_controller_busy");
    Fetch("GET", "/input/pending");
    ExpectResponse(200, "\"input_id\":1");
    Step();
    Step();
    ExpectLua("input_events", "K+K-");
}

// Partial UTF-8 uploads must yield to other service requests and enter the queue only once the body is complete.
TEST_F(InputServiceTest, PartialTextUpload)
{
    const char* body = "{\"client_id\":\"a\",\"session_id\":\"s\",\"text\":\"\xf0\x9f\x98\x80\"}";
    m_RequestPrefixSize = strlen(body) - 4;
    Fetch("POST", "/input/text", body);
    m_RequestPrefixSize = -1;
    ASSERT_EQ(dmHttpClient::RESULT_OK, m_ProbeResult);
    ASSERT_EQ(200, m_ProbeStatus);
    ExpectResponse(202, "\"input_id\":1");
    Step();
    Fetch("GET", "/input/pending");
    ExpectResponse(200, "\"pending\":[]");
    ExpectLua("input_text", "\xf0\x9f\x98\x80");
}

// Reloading a binding with only marked text must discard simulated literal text even when the native packet is full.
TEST_F(InputServiceTest, MarkedTextOnly)
{
    dmInputDDF::TextTrigger trigger = { dmInputDDF::MARKED_TEXT, "text" };
    dmInputDDF::InputBinding ddf = {};
    ddf.m_TextTrigger.m_Data = &trigger;
    ddf.m_TextTrigger.m_Count = 1;
    dmInput::SetBinding(m_Engine->m_GameInputBinding, &ddf);
    for (uint32_t i = 0; i < dmHID::MAX_CHAR_COUNT - 1; ++i)
    {
        dmHID::AddKeyboardChar(m_Engine->m_HidContext, 'a');
    }

    char composition[] = "composing";
    dmHID::SetMarkedText(m_Engine->m_HidContext, composition);
    Fetch("POST", "/input/text", R"({"client_id":"a","session_id":"s","text":"discard"})");
    ExpectResponse(202, "\"state\":\"accepted\"");
    Step();
    ExpectLua("input_text", "composing");
    Fetch("GET", "/input/status/1");
    ExpectResponse(200, "\"state\":\"released\"");
}

// With no text binding, even a full native packet must allow the next key through and survive a binding change intact.
TEST_F(InputServiceTest, UnboundText)
{
    UseTestClock();
    dmInput::HBinding keys_only;
    ASSERT_EQ(dmResource::RESULT_OK, dmResource::Get(m_Engine->m_Factory, "/default.input_bindingc", (void**)&keys_only));
    Fetch("POST", "/input/text", R"({"client_id":"a","session_id":"s","text":"discard"})");
    ExpectResponse(202, "\"input_id\":1");
    Fetch("POST", "/input/text", R"({"client_id":"a","session_id":"s","text":"discard too"})");
    ExpectResponse(202, "\"input_id\":2");
    Fetch("POST", "/input/key", INPUT_KEY);
    ExpectResponse(202, "\"input_id\":3");

    dmInput::HBinding original = m_Engine->m_GameInputBinding;
    m_Engine->m_GameInputBinding = keys_only;
    dmHID::AddKeyboardChar(m_Engine->m_HidContext, 'a');
    Step();
    for (uint32_t i = 1; i < dmHID::MAX_CHAR_COUNT - 1; ++i)
    {
        dmHID::AddKeyboardChar(m_Engine->m_HidContext, 'b');
    }

    Step();
    m_Engine->m_GameInputBinding = original;
    dmResource::Release(m_Engine->m_Factory, keys_only);
    Fetch("GET", "/input/status/1");
    ExpectResponse(200, "\"state\":\"released\"");
    Fetch("GET", "/input/status/2");
    ExpectResponse(200, "\"state\":\"released\"");
    ExpectLua("input_text", "");

    Step();
    Step();
    ExpectLua("input_events", "K+TK-");
    char expected[dmHID::MAX_CHAR_COUNT];
    memset(expected, 'b', sizeof(expected));
    expected[0] = 'a';
    expected[sizeof(expected) - 1] = 0;
    ExpectLua("input_text", expected);
    Fetch("GET", "/input/status/3");
    ExpectResponse(200, "\"state\":\"released\"");
}

// Headless observations report unavailable native metrics and resizing without advancing a frame.
TEST_F(EngineServiceRuntimeTest, HeadlessWindow)
{
    ExpectDetachedState();
    Fetch("GET", "/openapi.json");
    ASSERT_EQ((const char*)0, strstr(m_Body.Begin(), "\"/window\""));
    ASSERT_TRUE(InitProject());
    ASSERT_NE((dmPlatformService::HService)0, PlatformService());
    m_PollEngine = m_Engine;
    m_PollStepCount = 0;
    Fetch("GET", "/window");
    ASSERT_EQ(200, m_Status);
    ASSERT_NE((const char*)0, strstr(m_Body.Begin(), "\"window\":null,\"drawable\":null"));
    ASSERT_NE((const char*)0, strstr(m_Body.Begin(), "client_metrics_unavailable"));
    ASSERT_EQ(0U, m_Engine->m_Stats.m_FrameCount);
}

// A /window conflict must leave the engine ready and the original handler intact through teardown.
TEST_F(EngineServiceRuntimeTest, WindowRouteConflict)
{
    dmWebServer::HServer server = dmEngineService::GetWebServer(m_Service);
    dmWebServer::HandlerParams params;
    params.m_Handler = ExtensionHandler;
    params.m_Userdata = (void*)"original";
    ASSERT_EQ(dmWebServer::RESULT_OK, dmWebServer::AddHandler(server, "/window", &params));

    ASSERT_TRUE(InitProject());
    ASSERT_EQ((dmPlatformService::HService)0, PlatformService());
    ExpectState(true, 0);
    Fetch("GET", "/window");
    ASSERT_EQ(200, m_Status);
    ASSERT_STREQ("original", m_Body.Begin());

    dmEngine::Delete(m_Engine);
    m_Engine = 0;
    ExpectDetachedState();
    Fetch("GET", "/window");
    ASSERT_EQ(200, m_Status);
    ASSERT_STREQ("original", m_Body.Begin());

    ASSERT_EQ(dmWebServer::RESULT_OK, dmWebServer::RemoveHandler(server, "/window"));
    CreateEngineWithService();
    ASSERT_TRUE(InitProject());
    ASSERT_NE((dmPlatformService::HService)0, PlatformService());
    ExpectState(true, 0);
}

// Failed initialization still runs extension cleanup, unregistering routes from the borrowed server.
TEST_F(EngineServiceRuntimeTest, WindowExtensionInitializationFailure)
{
    char project[512];
    dmTestUtil::MakeHostPathf(project, sizeof(project), "%s/game.projectc", CONTENT_ROOT);
    const char* argv[] = { "test_engine", "--config=dmengine.unload_builtins=0", "--config=bootstrap.render=/missing-render.renderc", project };
    ASSERT_FALSE(dmEngine::Init(m_Engine, DM_ARRAY_SIZE(argv), (char**)argv, true));
    ASSERT_NE((dmPlatformService::HService)0, PlatformService());
    Fetch("GET", "/window");
    ASSERT_EQ(200, m_Status);
    dmEngine::Delete(m_Engine);
    CreateEngineWithService();
    Fetch("GET", "/openapi.json");
    ASSERT_EQ((const char*)0, strstr(m_Body.Begin(), "\"/window\""));
}

// Resize/rotate/reset through the extension update must preserve render and GUI reference dimensions (#11025).
TEST_F(EngineServiceRuntimeTest, WindowResizeKeepsProjectResolution)
{
    ASSERT_TRUE(InitProject());
    // Attach the null test window explicitly; production headless engines leave it unavailable.
    AttachTestWindow();
    char instance[96];
    ReadInstance(instance, sizeof(instance));
    m_RequestInstance = instance;
    m_RequestContentType = "application/json";
    m_PollEngine = m_Engine;
    m_PollStepCount = 1;
    const uint32_t sizes[][2] = { { 640, 360 }, { 360, 640 }, { 960, 640 } };
    for (uint32_t i = 0; i < DM_ARRAY_SIZE(sizes); ++i)
    {
        char request[64], receipt[192];
        dmSnPrintf(request, sizeof(request), "{\"width\":%u,\"height\":%u}", sizes[i][0], sizes[i][1]);
        Fetch("POST", "/window/resize", request);
        ASSERT_EQ(202, m_Status);
        dmStrlCpy(receipt, m_Location, sizeof(receipt));
        Fetch("GET", receipt);
        ASSERT_EQ(200, m_Status);
        ASSERT_NE((const char*)0, strstr(m_Body.Begin(), "\"state\":\"complete\""));
        ASSERT_EQ(sizes[i][0], WindowGetWidth(m_Engine->m_Window));
        ASSERT_EQ(sizes[i][1], WindowGetHeight(m_Engine->m_Window));
        // These are the live values exposed by render.get_width()/get_height().
        ASSERT_EQ(960U, dmGraphics::GetWidth(m_Engine->m_GraphicsContext));
        ASSERT_EQ(640U, dmGraphics::GetHeight(m_Engine->m_GraphicsContext));
        uint32_t width, height;
        dmGui::GetDefaultResolution(m_Engine->m_GuiContext, width, height);
        ASSERT_EQ(960U, width);
        ASSERT_EQ(640U, height);
    }
    ASSERT_GT(m_Engine->m_Stats.m_FrameCount, 0U);
}

// Reboot recreates the extension; the engine service rejects old submissions and receipt polls even when local IDs repeat.
TEST_F(EngineServiceRuntimeTest, WindowServiceAcrossReboot)
{
    ASSERT_TRUE(InitProject());
    AttachTestWindow();
    char previous[96];
    ReadInstance(previous, sizeof(previous));
    m_RequestInstance = previous;
    m_RequestContentType = "application/json";
    Fetch("POST", "/window/resize", "{\"width\":640,\"height\":360}");
    ASSERT_EQ(202, m_Status);
    char receipt[192];
    dmStrlCpy(receipt, m_Location, sizeof(receipt));
    dmEngine::Delete(m_Engine);
    m_RequestInstance = 0;
    Fetch("GET", "/window");
    ASSERT_EQ(200, m_Status);
    ASSERT_STREQ("text/html", m_ContentType);
    Fetch("GET", "/openapi.json");
    ASSERT_EQ((const char*)0, strstr(m_Body.Begin(), "\"/window\""));
    CreateEngineWithService();
    ASSERT_TRUE(InitProject());
    AttachTestWindow();
    char current[96];
    ReadInstance(current, sizeof(current));
    ASSERT_NE(0, strcmp(previous, current));
    m_RequestInstance = current;
    Fetch("POST", "/window/resize", "{\"width\":800,\"height\":600}");
    ASSERT_EQ(202, m_Status);
    ASSERT_STREQ(receipt, m_Location);
    m_RequestInstance = previous;
    Fetch("GET", receipt);
    ASSERT_EQ(410, m_Status);
    Fetch("POST", "/window/resize", "", false, 20);
    ASSERT_EQ(410, m_Status);
    m_RequestInstance = current;
    Fetch("GET", receipt);
    ASSERT_EQ(200, m_Status);
    Fetch("GET", "/openapi.json");
    ASSERT_EQ(200, m_Status);
    const char* path = strstr(m_Body.Begin(), "\"/window\"");
    ASSERT_NE((const char*)0, path);
    ASSERT_EQ((const char*)0, strstr(path + 1, "\"/window\""));
}

// Consecutive selections during zero-step, throttled, and disabled simulation apply only the latest size on resume.
TEST_F(EngineServiceRuntimeTest, WindowResizeWaitsForSimulation)
{
    ASSERT_TRUE(InitProject());
    AttachTestWindow();
    // Consume the null HID backend's initial input notifications before enabling throttling.
    dmEngine::Step(m_Engine);
    dmEngine::Step(m_Engine);
    char instance[96];
    ReadInstance(instance, sizeof(instance));
    m_RequestInstance = instance;
    m_RequestContentType = "application/json";
    m_PollEngine = m_Engine;
    const uint32_t sizes[][2] = { { 640, 360 }, { 360, 640 }, { 800, 450 } };
    for (uint32_t i = 0; i < DM_ARRAY_SIZE(sizes); ++i)
    {
        uint32_t frame = m_Engine->m_Stats.m_FrameCount;
        uint32_t width = WindowGetWidth(m_Engine->m_Window);
        uint32_t height = WindowGetHeight(m_Engine->m_Window);
        m_PollStepCount = i == 0 ? 0 : 1;
        dmEngine::SetEngineThrottle(m_Engine, i == 1, 0);
        m_Engine->m_ThrottleCooldown = 1;
        dmEngine::SetUpdateEnabled(i != 2);
        char request[96], receipt[192], previous[192];
        dmSnPrintf(request, sizeof(request), "{\"width\":%u,\"height\":%u,\"supersede\":true}", sizes[i][1], sizes[i][0]);
        Fetch("POST", "/window/resize", request);
        ASSERT_EQ(202, m_Status);
        dmStrlCpy(previous, m_Location, sizeof(previous));
        dmSnPrintf(request, sizeof(request), "{\"width\":%u,\"height\":%u,\"supersede\":true}", sizes[i][0], sizes[i][1]);
        Fetch("POST", "/window/resize", request);
        ASSERT_EQ(202, m_Status);
        dmStrlCpy(receipt, m_Location, sizeof(receipt));
        Fetch("GET", previous);
        ASSERT_EQ(200, m_Status);
        ASSERT_NE((const char*)0, strstr(m_Body.Begin(), "resize_superseded"));
        ExpectState(true, frame);
        Fetch("GET", receipt);
        ASSERT_EQ(200, m_Status);
        ASSERT_NE((const char*)0, strstr(m_Body.Begin(), "\"state\":\"queued\""));
        ASSERT_EQ(width, WindowGetWidth(m_Engine->m_Window));
        ASSERT_EQ(height, WindowGetHeight(m_Engine->m_Window));
        ASSERT_EQ(frame, m_Engine->m_Stats.m_FrameCount);

        dmEngine::SetEngineThrottle(m_Engine, false, 0);
        dmEngine::SetUpdateEnabled(true);
        // Let Platform apply the resize before checking the receipt, regardless of extension order.
        dmEngine::StepFrames(m_Engine, 1.0f / 60.0f, 1);
        m_PollStepCount = 0;
        Fetch("GET", receipt);
        ASSERT_EQ(200, m_Status);
        ASSERT_NE((const char*)0, strstr(m_Body.Begin(), "\"state\":\"complete\""));
        ASSERT_EQ(sizes[i][0], WindowGetWidth(m_Engine->m_Window));
        ASSERT_EQ(sizes[i][1], WindowGetHeight(m_Engine->m_Window));
        ASSERT_EQ(frame + 1, m_Engine->m_Stats.m_FrameCount);
    }
}

// A borrowed server can finish an unread response while the host replaces the engine.
TEST_F(EngineServiceRuntimeTest, SlowReaderAcrossReboot)
{
    ASSERT_TRUE(InitProject());
    ExpectState(true, 0);
    dmStrlCpy(m_Snapshot, m_Body.Begin(), sizeof(m_Snapshot));
    dmWebServer::HandlerParams handler;
    handler.m_Handler = SlowResponse;
    handler.m_Userdata = this;
    ASSERT_EQ(dmWebServer::RESULT_OK, dmWebServer::AddHandler(dmEngineService::GetWebServer(m_Service), "/test/slow", &handler));
    dmSocket::Socket slow = OpenRequest("GET /test/slow HTTP/1.1\r\nHost: localhost\r\n\r\n");
    ASSERT_NE(dmSocket::INVALID_SOCKET_HANDLE, slow);
    m_PollEngine = m_Engine;
    uint64_t deadline = dmTime::GetMonotonicTime() + SERVICE_TEST_TIMEOUT;
    while (!m_SlowRequests && dmTime::GetMonotonicTime() < deadline)
    {
        Poll();
    }
    ASSERT_EQ(1U, m_SlowRequests);
    uint32_t frame = m_Engine->m_Stats.m_FrameCount;
    Fetch("GET", "/state");
    ASSERT_EQ(200, m_Status);
    ASSERT_GT(m_Engine->m_Stats.m_FrameCount, frame);
    m_PollEngine = 0;
    dmEngine::Delete(m_Engine);
    CreateEngineWithService();
    ASSERT_TRUE(InitProject());
    ReadResponse(slow);
    ASSERT_NE((const char*)0, strstr(m_Body.Begin(), m_Snapshot));
    ExpectState(true, 0);
    ASSERT_NE(0, strcmp(m_Snapshot, m_Body.Begin()));
}

// Publish actual bootstrap success, preserve it through hot reload, and reset identity across engine replacement.
TEST_F(EngineServiceRuntimeTest, ProjectLifecycle)
{
    ASSERT_TRUE(InitProject());
    ExpectState(true, 0);
    char previous[256];
    dmStrlCpy(previous, m_Body.Begin(), sizeof(previous));
    ResourceDescriptor* descriptor;
    ASSERT_EQ(dmResource::RESULT_OK, dmResource::ReloadResource(m_Engine->m_Factory, "/service/runtime.scriptc", &descriptor));
    ExpectState(true, 0);
    ASSERT_STREQ(previous, m_Body.Begin());

    dmSocket::Socket pending = OpenRequest("GET /state HTTP/1.1\r\nHost: localhost\r\n\r\n");
    ASSERT_NE(dmSocket::INVALID_SOCKET_HANDLE, pending);
    WaitForResponse(pending); // Serialization completed before replacement; the response remains unread.
    dmEngine::Delete(m_Engine);
    CreateEngineWithService();
    ASSERT_TRUE(InitProject());
    ReadResponse(pending);
    ASSERT_NE((const char*)0, strstr(m_Body.Begin(), previous));
    ExpectState(true, 0);
    ASSERT_NE(0, strcmp(previous, m_Body.Begin()));
}

// The service must use the initialization payload, accepting appended fields but ignoring a short event.
TEST_F(EngineServiceRuntimeTest, InitializationPayload)
{
    ASSERT_TRUE(InitProject());
    struct
    {
        dmEngine::StateEvent m_Event;
        uint32_t             m_Extra;
    } extended = {};
    extended.m_Event.m_State = dmEngine::STATE_INITIALIZED;
    extended.m_Event.m_Data.m_Initialized.m_ConnectionAppMode = true;
    dmExtension::BroadcastEvent(m_Engine->m_ContextRegistry, dmEngine::EVENT_STATE, &extended, sizeof(extended.m_Event) - 1);
    ExpectState(true, 0);
    ASSERT_NE((const char*)0, strstr(m_Body.Begin(), "\"connection_mode\": false"));

    dmExtension::BroadcastEvent(m_Engine->m_ContextRegistry, dmEngine::EVENT_STATE, &extended, sizeof(extended));
    ExpectState(false, 0);
    ASSERT_NE((const char*)0, strstr(m_Body.Begin(), "\"connection_mode\": true"));
}

// Input registration needs a complete ready event and must tolerate appended SDK fields.
TEST_F(EngineServiceRuntimeTest, InputRegistrationFromInitializationEvent)
{
    ASSERT_TRUE(InitProject());
    HContextRegistry registry = m_Engine->m_ContextRegistry;
    dmHIDService::Unregister(registry);
    struct
    {
        dmEngine::StateEvent m_Event;
        uint32_t             m_Extra;
    } extended = {};
    extended.m_Event.m_State = dmEngine::STATE_INITIALIZED;
    dmExtension::BroadcastEvent(registry, dmEngine::EVENT_STATE, &extended, sizeof(extended));
    ExpectNoInputService();

    extended.m_Event.m_Data.m_Initialized.m_ProjectReady = true;
    dmExtension::BroadcastEvent(registry, dmEngine::EVENT_STATE, &extended, sizeof(extended.m_Event) - 1);
    ExpectNoInputService();
    dmExtension::BroadcastEvent(registry, dmEngine::EVENT_STATE, &extended, sizeof(extended));
    ASSERT_NE((void*)0, ContextRegistryGet(registry, dmHIDService::CONTEXT_NAME));
    Fetch("GET", "/openapi.json");
    ASSERT_EQ(200, m_Status);
    ASSERT_NE((const char*)0, strstr(m_Body.Begin(), "\"/input/key\""));
}

static void FetchStateOnEvent(dmExtension::Params* params, dmhash_t id, const void* data, uint32_t size)
{
    if (id == dmEngine::EVENT_INPUT_ACTIONS ||
        (id == dmEngine::EVENT_STATE && data && size >= sizeof(dmEngine::StateEvent) &&
         ((const dmEngine::StateEvent*)data)->m_State == dmEngine::STATE_DELETE_BEGIN))
    {
        HContextRegistry registry = dmExtension::ParamsGetContextRegistry(params);
        EngineServiceRuntimeTest* test = (EngineServiceRuntimeTest*)ContextRegistryGet(registry, "test_engine_service_observer");
        if (test)
        {
            test->Fetch("GET", "/state");
        }
    }
}

static dmExtension::Result RegisterEngineServiceObserver(dmExtension::HExtension extension)
{
    dmExtension::SetAppFinalizeFn(extension, ProbeListenerOnAppFinalize);
    dmExtension::SetEventFn(extension, FetchStateOnEvent);
    return dmExtension::RESULT_OK;
}

DM_DECLARE_EXTENSION(TestEngineServiceObserver, RegisterEngineServiceObserver, 0)

// Extension Update must sample the completed frame count before input dispatch, even without rendering.
TEST_F(EngineServiceRuntimeTest, StateAtInputDispatch)
{
    ASSERT_TRUE(InitProject());
    dmEngine::SetRenderEnabled(false);
    dmEngine::StepFrames(m_Engine, 1.0f / 60.0f, 1);
    ExpectState(true, 0);
    ContextRegistrySet(m_Engine->m_ContextRegistry, "test_engine_service_observer", this);
    dmEngine::StepFrames(m_Engine, 1.0f / 60.0f, 1);
    ContextRegistrySet(m_Engine->m_ContextRegistry, "test_engine_service_observer", 0);
    ASSERT_EQ(200, m_Status);
    ASSERT_NE((const char*)0, strstr(m_Body.Begin(), "\"frame\": 1}"));
}

// A later STATE_DELETE_BEGIN listener must see a detached engine before finalization.
TEST_F(EngineServiceRuntimeTest, DetachedDuringDeleteEvent)
{
    ASSERT_TRUE(InitProject());
    ExpectState(true, 0); // The callback must replace this attached response.
    ContextRegistrySet(m_Engine->m_ContextRegistry, "test_engine_service_observer", this);
    dmEngine::Delete(m_Engine);
    m_Engine = 0;
    CheckDetachedResponse();
}

// A server that outlives a ready engine must detach before a failed reboot can reuse its state.
TEST_F(EngineServiceRuntimeTest, StateAfterFailedReboot)
{
    ASSERT_TRUE(InitProject());
    dmEngine::StepFrames(m_Engine, 1.0f / 60.0f, 2);
    ExpectState(true, 1);
    dmEngine::Delete(m_Engine);
    CreateEngineWithService();
    dmEngineService::Update(m_Service);
    ExpectDetachedState();

    const char* invalid[] = { "test_engine", "missing-m0-project.projectc" };
    ASSERT_FALSE(dmEngine::Init(m_Engine, DM_ARRAY_SIZE(invalid), (char**)invalid, true));
    dmEngineService::Update(m_Service);
    ExpectDetachedState();
}

// A bootstrap script error leaves both flags false even though the engine continues running.
TEST_F(EngineServiceRuntimeTest, BootstrapFailure)
{
    ASSERT_TRUE(InitProject(true));
    ExpectState(false, 0);
    ASSERT_NE((const char*)0, strstr(m_Body.Begin(), "\"connection_mode\": false"));
    ExpectNoInputService();
    dmEngine::Step(m_Engine);
    ExpectState(false, 0);
    ExpectNoInputService();
    ASSERT_EQ(1U, m_Engine->m_Stats.m_FrameCount);
}

// Only an initialized connection app reports its mode. A failed reboot must not inherit it.
TEST_F(EngineServiceRuntimeTest, ConnectionAndInitializationFailure)
{
    const char* connect[] = { "test_engine", "--config=dmengine.unload_builtins=0" };
    ASSERT_TRUE(dmEngine::Init(m_Engine, DM_ARRAY_SIZE(connect), (char**)connect, true));
    ExpectState(false, 0);
    ASSERT_NE((const char*)0, strstr(m_Body.Begin(), "\"connection_mode\": true"));
    ExpectNoInputService();
    dmEngine::Delete(m_Engine);
    CreateEngineWithService();
    ExpectDetachedState();

    const char* broken_connect[] = { "test_engine", "--config=bootstrap.render=/missing-render.renderc" };
    ASSERT_FALSE(dmEngine::Init(m_Engine, DM_ARRAY_SIZE(broken_connect), (char**)broken_connect, true));
    ExpectState(false, 0);
    ASSERT_NE((const char*)0, strstr(m_Body.Begin(), "\"connection_mode\": false"));
    ASSERT_NE((const char*)0, strstr(m_Body.Begin(), "\"engine_instance_id\": \""));
    ExpectNoInputService();
    dmEngine::Delete(m_Engine);
    CreateEngineWithService();
    ExpectDetachedState();

    const char* invalid[] = { "test_engine", "missing-m0-project.projectc" };
    ASSERT_FALSE(dmEngine::Init(m_Engine, DM_ARRAY_SIZE(invalid), (char**)invalid, true));
    ExpectDetachedState();
    ExpectNoInputService();
}

// Samples exclude the in-flight frame, retain 32-bit wrap, and advance for complete render-disabled updates.
TEST_F(EngineServiceRuntimeTest, AuthoritativeFrames)
{
    ASSERT_TRUE(InitProject());
    dmEngine::SetRenderEnabled(false);
    char before[128], after[128];
    ReadInstance(before, sizeof(before));
    m_Engine->m_Stats.m_FrameCount = UINT32_MAX;
    dmEngine::Step(m_Engine);
    ASSERT_EQ(0U, m_Engine->m_Stats.m_FrameCount);
    ExpectState(true, UINT32_MAX);
    dmEngine::Step(m_Engine);
    ASSERT_EQ(1U, m_Engine->m_Stats.m_FrameCount);
    ExpectState(true, 0);
    ExpectState(true, 0); // Observation alone does not advance the counter.
    ReadInstance(after, sizeof(after));
    ASSERT_STREQ(before, after);
    ASSERT_EQ(1U, m_Engine->m_Stats.m_FrameCount);
}

// Throttled and externally skipped iterations still service requests, including a stalled discovery upload.
TEST_F(EngineServiceRuntimeTest, SkippedSimulationPolling)
{
    ASSERT_TRUE(InitProject());
    // Consume the null HID backend's initial connection/input notifications.
    dmEngine::Step(m_Engine);
    dmEngine::Step(m_Engine);
    dmEngine::SetEngineThrottle(m_Engine, true, 0);
    m_Engine->m_ThrottleCooldown = 1;
    m_PollEngine = m_Engine;
    ExpectState(true, 2);
    dmSocket::Socket stalled = OpenRequest("GET /openapi.json HTTP/1.1\r\nContent-Length: 1024\r\n\r\n");
    ASSERT_NE(dmSocket::INVALID_SOCKET_HANDLE, stalled);
    ExpectState(true, 2);
    ReadResponse(stalled);
    ASSERT_NE((const char*)0, strstr(m_Body.Begin(), "400 Bad Request"));
    ASSERT_EQ(2U, m_Engine->m_Stats.m_FrameCount);
    Fetch("GET", "/resources_data");
    ASSERT_EQ(200, m_Status);
#if defined(DM_PLATFORM_MACOS)
    Fetch("POST", "/profiler/gputrace", "{\"path\":\"/tmp/m0-unused.gputrace\"}");
    ASSERT_EQ(501, m_Status); // Null graphics retains its rejection outside a render phase.
#endif
    dmEngine::SetEngineThrottle(m_Engine, false, 0);
    dmEngine::SetUpdateEnabled(false);
    ExpectState(true, 2);
    dmEngine::SetUpdateEnabled(true);
    m_PollEngine = 0;
    dmEngine::Step(m_Engine);
    ASSERT_EQ(3U, m_Engine->m_Stats.m_FrameCount);
}

// Explicit step counts exercise zero-step polling and multi-step publication on every platform without a clock race.
TEST_F(EngineServiceRuntimeTest, ScheduledStepsPolling)
{
    ASSERT_TRUE(InitProject());
    m_PollEngine = m_Engine;
    m_PollStepCount = 0;
    ExpectState(true, 0);
    ASSERT_EQ(0U, m_Engine->m_Stats.m_FrameCount);
    m_PollEngine = 0;
    dmEngine::StepFrames(m_Engine, 1.0f / 60.0f, 2);
    ASSERT_EQ(2U, m_Engine->m_Stats.m_FrameCount);
    ExpectState(true, 1);
    m_PollEngine = m_Engine;
    ExpectState(true, 2);
    ASSERT_EQ(2U, m_Engine->m_Stats.m_FrameCount);
}

class EngineServiceReloadTest : public EngineServiceOpenAPITest
{
public:
    dmMessage::HSocket m_ResourceSocket;
    dmResourceDDF::Reload* m_ExpectedReload;

    void SetUp()
    {
        m_ExpectedReload = 0;
        EngineServiceOpenAPITest::SetUp();
        ASSERT_EQ(dmMessage::RESULT_OK, dmMessage::NewSocket("@resource", &m_ResourceSocket));
    }

    void TearDown()
    {
        ASSERT_EQ(dmMessage::RESULT_OK, dmMessage::DeleteSocket(m_ResourceSocket));
        EngineServiceOpenAPITest::TearDown();
    }

    static void CheckReload(dmMessage::Message* message, void* context)
    {
        EngineServiceReloadTest* self = (EngineServiceReloadTest*)context;
        ASSERT_EQ((uintptr_t)dmResourceDDF::Reload::m_DDFDescriptor, message->m_Descriptor);
        ASSERT_EQ(0U, message->m_DataSize);
        ASSERT_NE((uintptr_t)0, message->m_UserData1);
        ASSERT_NE((dmResourceDDF::Reload*)0, self->m_ExpectedReload);
        dmResourceDDF::Reload* reload = (dmResourceDDF::Reload*)message->m_UserData1;
        ASSERT_EQ(self->m_ExpectedReload->m_Resources.m_Count, reload->m_Resources.m_Count);
        const char* base = (const char*)reload;
        const uintptr_t* offsets = (const uintptr_t*)(base + (uintptr_t)reload->m_Resources.m_Data);
        for (uint32_t i = 0; i < reload->m_Resources.m_Count; ++i)
            ASSERT_STREQ(self->m_ExpectedReload->m_Resources[i], base + offsets[i]);
    }
};

// Reloads larger than both the old 1 KiB HTTP limit and a message page must
// arrive as one batch with every path in order, including uploads above 64 KiB.
TEST_F(EngineServiceReloadTest, LargeReloadBatches)
{
    const uint32_t counts[] = { 0, 1, 40, 256, 4096 };
    dmArray<char> paths;
    paths.SetCapacity(4096 * 64);
    paths.SetSize(paths.Capacity());
    dmArray<const char*> names;
    names.SetCapacity(4096);
    for (uint32_t i = 0; i < names.Capacity(); ++i)
    {
        char* path = paths.Begin() + i * 64;
        dmSnPrintf(path, 64, "/assets/data/item-%04u.json", i);
        names.Push(path);
    }
    dmResourceDDF::Reload reload = {};
    reload.m_Resources.m_Data = names.Begin();
    m_ExpectedReload = &reload;
    for (uint32_t i = 0; i < DM_ARRAY_SIZE(counts); ++i)
    {
        reload.m_Resources.m_Count = counts[i];
        dmArray<uint8_t> encoded;
        ASSERT_EQ(dmDDF::RESULT_OK, dmDDF::SaveMessageToArray(&reload, dmResourceDDF::Reload::m_DDFDescriptor, encoded));
        if (counts[i] == 40)
            ASSERT_GT(encoded.Size(), 1024U);
        if (counts[i] == 4096)
            ASSERT_GT(encoded.Size(), 64U * 1024U);
        Fetch("POST", "/post/@resource/reload", (const char*)encoded.Begin(), true, encoded.Size());
        ASSERT_EQ(dmHttpClient::RESULT_OK, m_Result);
        ASSERT_EQ(200, m_Status);
        ASSERT_EQ(1U, dmMessage::Dispatch(m_ResourceSocket, CheckReload, this));
    }
}

// A malformed reload must fail before posting anything and must not wait for
// more body bytes after the complete, invalid payload has already been read.
TEST_F(EngineServiceReloadTest, InvalidReload)
{
    const char truncated[] = { 0x0a, 0x05, 'a' };
    Fetch("POST", "/post/@resource/reload", truncated, true, sizeof(truncated));
    ASSERT_EQ(dmHttpClient::RESULT_NOT_200_OK, m_Result);
    ASSERT_EQ(400, m_Status);
    ASSERT_STREQ("Invalid message", m_Body.Begin());
    ASSERT_EQ(0U, dmMessage::Dispatch(m_ResourceSocket, CheckReload, this));
}

// Reject oversized reload headers without allocating or waiting for the body.
TEST_F(EngineServiceReloadTest, ReloadBodyLimit)
{
    Fetch("POST", "/post/@resource/reload", "", false, 64U * 1024U * 1024U + 1);
    ASSERT_EQ(dmHttpClient::RESULT_NOT_200_OK, m_Result);
    ASSERT_EQ(400, m_Status);
    ASSERT_STREQ("close", m_Connection);
    ASSERT_STREQ("Too large message", m_Body.Begin());
    ASSERT_EQ(0U, dmMessage::Dispatch(m_ResourceSocket, CheckReload, this));
}

// The actual discovery endpoint must expose all built-ins and take precedence over the profiler's root fallback.
TEST_F(EngineServiceOpenAPITest, BuiltinDocument)
{
    dmEngineService::InitProfiler(m_Service, 0, 0);
    dmEngineService::InitProfiler(m_Service, 0, 0); // A host can reuse a borrowed server.
    Fetch("GET", "/openapi.json");
    ASSERT_EQ(dmHttpClient::RESULT_OK, m_Result);
    ASSERT_EQ(200, m_Status);
    ASSERT_STREQ("application/json", m_ContentType);
    ASSERT_NE((const char*)0, strstr(m_Body.Begin(), "\"openapi\":\"3.0.3\""));
    const char* paths[] = { "/ping", "/info", "/state", "/openapi.json", "/scene_graph", "/resources_data", "/gameobjects_data", "/",
                            "/post/{socket}/{message_type}", "/post/@system/reboot", "/post/@system/exit", "/post/@system/run_script",
                            "/post/@resource/reload" };
    for (uint32_t i = 0; i < DM_ARRAY_SIZE(paths); ++i)
    {
        char key[128];
        dmSnPrintf(key, sizeof(key), "\"%s\":", paths[i]);
        const char* occurrence = strstr(m_Body.Begin(), key);
        ASSERT_NE((const char*)0, occurrence);
        ASSERT_EQ((const char*)0, strstr(occurrence + strlen(key), key));
    }
    ASSERT_EQ((const char*)0, strstr(m_Body.Begin(), "\"/post/@render/resize\":"));
    Fetch("GET", "/");
    ASSERT_EQ(200, m_Status);
    ASSERT_STREQ("text/html", m_ContentType);
}

// Register and advertise GPU tracing only when its platform implementation is built.
TEST_F(EngineServiceOpenAPITest, GPUTraceRegistration)
{
    dmEngineService::InitProfiler(m_Service, 0, 0);
    dmEngineService::InitProfiler(m_Service, 0, 0); // A host can reuse a borrowed server.
    Fetch("GET", "/openapi.json");
    ASSERT_EQ(200, m_Status);
    const char* key = "\"/profiler/gputrace\":";
    const char* occurrence = strstr(m_Body.Begin(), key);
    dmWebServer::HServer server = dmEngineService::GetWebServer(m_Service);
#if defined(DM_PLATFORM_MACOS)
    ASSERT_NE((const char*)0, occurrence);
    ASSERT_EQ((const char*)0, strstr(occurrence + strlen(key), key));
    ASSERT_EQ(dmWebServer::RESULT_OK, dmWebServer::RemoveHandler(server, "/profiler/gputrace"));
#else
    ASSERT_EQ((const char*)0, occurrence);
    ASSERT_EQ(dmWebServer::RESULT_HANDLER_NOT_REGISTRED, dmWebServer::RemoveHandler(server, "/profiler/gputrace"));
#endif
}

// Advertise Android system-trace coordination once without exposing it on other platforms.
TEST_F(EngineServiceOpenAPITest, SystemTraceRegistration)
{
    dmEngineService::InitProfiler(m_Service, 0, 0);
    dmEngineService::InitProfiler(m_Service, 0, 0);
    Fetch("GET", "/openapi.json");
    ASSERT_EQ(200, m_Status);
    const char* key = "\"/profiler/perfetto\":";
    const char* occurrence = strstr(m_Body.Begin(), key);
#if defined(DM_PLATFORM_ANDROID)
    ASSERT_NE((const char*)0, occurrence);
    ASSERT_EQ((const char*)0, strstr(occurrence + strlen(key), key));
    Fetch("GET", "/profiler/perfetto");
    ASSERT_EQ(200, m_Status);
    ASSERT_NE((const char*)0, strstr(m_Body.Begin(), "\"trigger_available\":false"));
#else
    ASSERT_EQ((const char*)0, occurrence);
#endif
}

#if defined(DM_PLATFORM_MACOS)
// GPU trace requests reach the service even with the profiler's HTML fallback and a null graphics adapter.
TEST_F(EngineServiceOpenAPITest, GPUTraceUnsupported)
{
    dmEngineService::InitProfiler(m_Service, 0, 0);
    const char* methods[] = { "GET", "POST", "DELETE" };
    for (uint32_t i = 0; i < DM_ARRAY_SIZE(methods); ++i)
    {
        Fetch(methods[i], "/profiler/gputrace", "{\"path\":\"/tmp/frame.gputrace\"}");
        ASSERT_EQ(501, m_Status);
        ASSERT_STREQ("application/json", m_ContentType);
        ASSERT_NE((const char*)0, strstr(m_Body.Begin(), "\"code\":\"gputrace_unsupported\""));
    }
}

// Prefix routing must reject unknown GPU trace paths and methods instead of accepting a capture request.
TEST_F(EngineServiceOpenAPITest, GPUTraceRouting)
{
    dmEngineService::InitProfiler(m_Service, 0, 0);
    Fetch("GET", "/profiler/gputrace/unknown");
    ASSERT_EQ(404, m_Status);
    Fetch("GET", "/profiler/gputrace_other");
    ASSERT_EQ(404, m_Status);
    Fetch("PUT", "/profiler/gputrace", "{}");
    ASSERT_EQ(405, m_Status);
    ASSERT_STREQ("GET, POST, DELETE", m_Allow);
    Fetch("GET", "/profiler/gputrace?unused=value");
    ASSERT_EQ(501, m_Status);
}

// The size limit includes headers; oversized requests are rejected even when only headers arrive.
TEST_F(EngineServiceOpenAPITest, GPUTraceBodyLimit)
{
    dmEngineService::InitProfiler(m_Service, 0, 0);
    uint32_t body_sizes[] = { 65535, 65537 };
    for (uint32_t i = 0; i < DM_ARRAY_SIZE(body_sizes); ++i)
    {
        dmArray<char> body;
        body.SetCapacity(body_sizes[i] + 1);
        body.SetSize(body.Capacity());
        memset(body.Begin(), ' ', body_sizes[i]);
        body[body_sizes[i]] = 0;
        for (uint32_t send_body = 0; send_body < 2; ++send_body)
        {
            Fetch("POST", "/profiler/gputrace", body.Begin(), send_body != 0);
            ASSERT_EQ(413, m_Status);
            ASSERT_STREQ("close", m_Connection);
            ASSERT_NE((const char*)0, strstr(m_Body.Begin(), "\"code\":\"request_too_large\""));
            Fetch("GET", "/ping");
            ASSERT_EQ(200, m_Status);
            ASSERT_STREQ("PONG\n", m_Body.Begin());
        }
    }
}

// Headers-only and partial uploads must allow other requests to finish, then resume when the remaining body arrives.
TEST_F(EngineServiceOpenAPITest, GPUTraceIncompleteBody)
{
    dmEngineService::InitProfiler(m_Service, 0, 0);
    dmArray<char> large_body;
    large_body.SetCapacity(65001);
    large_body.SetSize(large_body.Capacity());
    memset(large_body.Begin(), ' ', large_body.Size() - 1);
    large_body[large_body.Size() - 1] = 0;
    const char* bodies[] = { " ", "{}", large_body.Begin() };
    for (uint32_t prefix_size = 0; prefix_size < DM_ARRAY_SIZE(bodies); ++prefix_size)
    {
        m_RequestPrefixSize = prefix_size;
        Fetch("POST", "/profiler/gputrace", bodies[prefix_size]);
        ASSERT_EQ(dmHttpClient::RESULT_OK, m_ProbeResult);
        ASSERT_EQ(200, m_ProbeStatus);
        ASSERT_EQ(501, m_Status);
        ASSERT_NE((const char*)0, strstr(m_Body.Begin(), "\"code\":\"gputrace_unsupported\""));
    }
    m_RequestPrefixSize = -1;
    Fetch("GET", "/ping");
    ASSERT_EQ(200, m_Status);
    ASSERT_STREQ("PONG\n", m_Body.Begin());
}
#endif

// Extension requests and metadata must survive either profiler initialization order and removal/re-registration.
TEST_P(EngineServiceOpenAPITest, ExtensionLifecycle)
{
    static const char json[] = "{\"/extension/test\":{\"get\":{\"responses\":{\"200\":{\"description\":\"Extension response\"}}}}}";
    static const char response[] = "Extension response";
    dmWebServer::HandlerParams params;
    params.m_Handler = ExtensionHandler;
    params.m_Userdata = (void*)response;
    dmWebServer::HServer server = dmEngineService::GetWebServer(m_Service);
    if (GetParam())
        dmEngineService::InitProfiler(m_Service, 0, 0);
    ASSERT_EQ(dmWebServer::RESULT_OK, dmWebServer::AddHandler(server, "/extension", &params, json));

    Fetch("GET", "/extension/test");
    ASSERT_EQ(dmHttpClient::RESULT_OK, m_Result);
    ASSERT_EQ(200, m_Status);
    ASSERT_STREQ("text/plain", m_ContentType);
    ASSERT_STREQ(response, m_Body.Begin());

    dmEngineService::InitProfiler(m_Service, 0, 0);
    for (uint32_t registration = 0; registration < 2; ++registration)
    {
        if (registration != 0)
            ASSERT_EQ(dmWebServer::RESULT_OK, dmWebServer::AddHandler(server, "/extension", &params, json));

        Fetch("GET", "/openapi.json");
        ASSERT_EQ(dmHttpClient::RESULT_OK, m_Result);
        ASSERT_EQ(200, m_Status);
        ASSERT_STREQ("application/json", m_ContentType);
        ASSERT_NE((const char*)0, strstr(m_Body.Begin(), "\"/extension/test\""));

        Fetch("GET", "/extension/test");
        ASSERT_EQ(dmHttpClient::RESULT_OK, m_Result);
        ASSERT_EQ(200, m_Status);
        ASSERT_STREQ("text/plain", m_ContentType);
        ASSERT_STREQ(response, m_Body.Begin());

        ASSERT_EQ(dmWebServer::RESULT_OK, dmWebServer::RemoveHandler(server, "/extension"));
        Fetch("GET", "/openapi.json");
        ASSERT_EQ(dmHttpClient::RESULT_OK, m_Result);
        ASSERT_EQ(200, m_Status);
        ASSERT_STREQ("application/json", m_ContentType);
        ASSERT_EQ((const char*)0, strstr(m_Body.Begin(), "\"/extension/test\""));

        Fetch("GET", "/extension/test");
        ASSERT_EQ(dmHttpClient::RESULT_OK, m_Result);
        ASSERT_EQ(200, m_Status);
        ASSERT_STREQ("text/html", m_ContentType);

        // Removing an extension may move the root fallback ahead of the other profiler handlers.
        Fetch("GET", "/scene_graph");
        ASSERT_EQ(500, m_Status);
        ASSERT_STREQ("text/plain", m_ContentType);
        ASSERT_STREQ("Profiler state is not initialized", m_Body.Begin());

        dmEngineService::InitProfiler(m_Service, 0, 0); // A host can reuse a borrowed server.
    }

    Fetch("GET", "/");
    ASSERT_EQ(dmHttpClient::RESULT_OK, m_Result);
    ASSERT_EQ(200, m_Status);
    ASSERT_STREQ("text/html", m_ContentType);
}

static const bool profiler_initialization_orders[] = {false, true};
INSTANTIATE_TEST_CASE_P(ProfilerInitializationOrder, EngineServiceOpenAPITest, jc_test_values_in(profiler_initialization_orders));

// Both registration APIs must serve undocumented extensions through HTTP without changing discovery.
TEST_F(EngineServiceOpenAPITest, UndocumentedExtensionLifecycle)
{
    static const char response[] = "Undocumented extension response";
    dmWebServer::HandlerParams params;
    params.m_Handler = ExtensionHandler;
    params.m_Userdata = (void*)response;
    dmWebServer::HServer server = dmEngineService::GetWebServer(m_Service);
    dmEngineService::InitProfiler(m_Service, 0, 0);
    Fetch("GET", "/openapi.json");
    ASSERT_EQ(200, m_Status);
    dmArray<char> original;
    original.SetCapacity(m_Body.Size());
    original.PushArray(m_Body.Begin(), m_Body.Size());

    for (uint32_t registration = 0; registration < 2; ++registration)
    {
        dmWebServer::Result result = registration == 0
            ? dmWebServer::AddHandler(server, "/undocumented", &params)
            : dmWebServer::AddHandler(server, "/undocumented", &params, 0);
        ASSERT_EQ(dmWebServer::RESULT_OK, result);
        Fetch("GET", "/undocumented");
        ASSERT_EQ(dmHttpClient::RESULT_OK, m_Result);
        ASSERT_EQ(200, m_Status);
        ASSERT_STREQ(response, m_Body.Begin());
        Fetch("GET", "/openapi.json");
        ASSERT_EQ(200, m_Status);
        ASSERT_STREQ(original.Begin(), m_Body.Begin());

        ASSERT_EQ(dmWebServer::RESULT_OK, dmWebServer::RemoveHandler(server, "/undocumented"));
        Fetch("GET", "/undocumented");
        ASSERT_EQ(200, m_Status);
        ASSERT_STREQ("text/html", m_ContentType);
        Fetch("GET", "/openapi.json");
        ASSERT_EQ(200, m_Status);
        ASSERT_STREQ(original.Begin(), m_Body.Begin());
    }
}

// Overlapping extension prefixes must select the most specific handler regardless of registration and removal order.
TEST_F(EngineServiceOpenAPITest, MostSpecificHandler)
{
    static const char parent_json[] = "{\"/extension\":{\"get\":{\"responses\":{\"200\":{\"description\":\"Parent response\"}}}}}";
    static const char child_json[] = "{\"/extension/child\":{\"get\":{\"responses\":{\"200\":{\"description\":\"Child response\"}}}}}";
    static const char parent_response[] = "Parent response";
    static const char child_response[] = "Child response";
    dmWebServer::HandlerParams params;
    params.m_Handler = ExtensionHandler;
    params.m_Userdata = (void*)parent_response;
    dmWebServer::HServer server = dmEngineService::GetWebServer(m_Service);
    ASSERT_EQ(dmWebServer::RESULT_OK, dmWebServer::AddHandler(server, "/extension", &params, parent_json));
    params.m_Userdata = (void*)child_response;
    ASSERT_EQ(dmWebServer::RESULT_OK, dmWebServer::AddHandler(server, "/extension/child", &params, child_json));
    dmEngineService::InitProfiler(m_Service, 0, 0);

    Fetch("GET", "/extension/child");
    ASSERT_EQ(dmHttpClient::RESULT_OK, m_Result);
    ASSERT_STREQ(child_response, m_Body.Begin());

    ASSERT_EQ(dmWebServer::RESULT_OK, dmWebServer::RemoveHandler(server, "/extension"));
    Fetch("GET", "/extension/child");
    ASSERT_EQ(dmHttpClient::RESULT_OK, m_Result);
    ASSERT_STREQ(child_response, m_Body.Begin());

    params.m_Userdata = (void*)parent_response;
    ASSERT_EQ(dmWebServer::RESULT_OK, dmWebServer::AddHandler(server, "/extension", &params, parent_json));
    Fetch("GET", "/extension/child");
    ASSERT_EQ(dmHttpClient::RESULT_OK, m_Result);
    ASSERT_STREQ(child_response, m_Body.Begin());

    ASSERT_EQ(dmWebServer::RESULT_OK, dmWebServer::RemoveHandler(server, "/extension/child"));
    Fetch("GET", "/extension/child");
    ASSERT_EQ(dmHttpClient::RESULT_OK, m_Result);
    ASSERT_STREQ(parent_response, m_Body.Begin());
}

// Discovery must reject unsupported methods and avoid serving its JSON for unrelated prefix matches.
TEST_F(EngineServiceOpenAPITest, DiscoveryRequestValidation)
{
    Fetch("DELETE", "/openapi.json");
    ASSERT_EQ(405, m_Status);
    ASSERT_STREQ("GET", m_Allow);
    Fetch("GET", "/openapi.json/other");
    ASSERT_EQ(404, m_Status);
    Fetch("GET", "/info");
    ASSERT_EQ(200, m_Status);
    ASSERT_STREQ("application/json", m_ContentType);
    Fetch("GET", "/state");
    ASSERT_EQ(200, m_Status);
    ASSERT_STREQ("application/json", m_ContentType);
}

class EngineServiceResourceTest : public EngineServiceOpenAPITest
{
public:
    dmResource::HFactory    m_Factory;
    dmGameObject::HRegister m_Register;
    void*                   m_Resource;
    HResourceDescriptor     m_Descriptor;
    dmResource::LoadTimings m_Timings;

    void SetUp()
    {
        m_Factory = 0;
        m_Register = 0;
        m_Resource = 0;
        EngineServiceOpenAPITest::SetUp();
        if (!m_Service)
            return;
        m_Register = dmGameObject::NewRegister();
        dmResource::NewFactoryParams params;
        m_Factory = dmResource::NewFactory(&params, ".");
        ASSERT_NE((dmResource::HFactory)0, m_Factory);
        ASSERT_EQ(dmResource::RESULT_OK, dmResource::RegisterType(m_Factory, "profile", 0, 0, Create, 0, Destroy, 0));
        uint32_t data = 42;
        ASSERT_EQ(dmResource::RESULT_OK, dmResource::CreateResource(m_Factory, "/test.profile", &data, sizeof(data), &m_Resource));
        ASSERT_EQ(dmResource::RESULT_OK, dmResource::GetDescriptorWithExt(m_Factory, dmHashString64("/test.profile"), 0, 0, &m_Descriptor));

        // Seed distinct measurements to verify field order and width without relying on clock resolution.
        dmResource::LoadTimings timings = { UINT32_MAX, 0x80000000U, 3, 5, 7, 11, 0x7fffffe5U, 17, true };
        m_Timings = timings;
        dmResource::TestSetLoadTimings(m_Descriptor, m_Timings);
        dmEngineService::InitProfiler(m_Service, m_Factory, m_Register);
    }

    void TearDown()
    {
        EngineServiceOpenAPITest::TearDown();
        // Collection deletion is deferred; destroy collections while their
        // resource factory can still unregister callbacks and release resources.
        if (m_Register)
        {
            dmGameObject::DeleteRegister(m_Register);
        }
        if (m_Resource)
        {
            dmResource::Release(m_Factory, m_Resource);
        }
        if (m_Factory)
        {
            dmResource::DeleteFactory(m_Factory);
        }
    }

    static dmResource::Result Create(const dmResource::ResourceCreateParams* params)
    {
        ResourceDescriptorSetResource(params->m_Resource, new uint32_t(42));
        ResourceDescriptorSetResourceSize(params->m_Resource, 256);
        return dmResource::RESULT_OK;
    }

    static dmResource::Result Destroy(const dmResource::ResourceDestroyParams* params)
    {
        delete (uint32_t*)ResourceDescriptorGetResource(params->m_Resource);
        return dmResource::RESULT_OK;
    }

    void ExpectBytes(uint32_t* offset, const void* expected, uint32_t size)
    {
        ASSERT_LE(*offset + size, m_Body.Size() - 1);
        ASSERT_ARRAY_EQ_LEN((const char*)expected, m_Body.Begin() + *offset, size);
        *offset += size;
    }

    void ExpectString(uint32_t* offset, const char* expected)
    {
        uint16_t length = (uint16_t)strlen(expected);
        ExpectBytes(offset, &length, sizeof(length));
        ExpectBytes(offset, expected, length);
    }

    void ExpectResponse(bool include_timings)
    {
        ASSERT_EQ(dmHttpClient::RESULT_OK, m_Result);
        ASSERT_EQ(200, m_Status);
        ASSERT_STREQ("application/octet-stream", m_ContentType);
        uint32_t offset = 0;
        ExpectString(&offset, include_timings ? "RES2" : "RESS");
        ExpectString(&offset, "/test.profile");
        ExpectString(&offset, ".profile");
        uint32_t sizes_and_refs[] = { 256, sizeof(uint32_t), 1 };
        ExpectBytes(&offset, sizes_and_refs, sizeof(sizes_and_refs));
        if (include_timings)
        {
            const dmResource::LoadTimings& timings = m_Timings;
            uint32_t                       recorded = timings.m_Recorded ? 1 : 0;
            uint64_t                       durations[] = { timings.m_Total, timings.m_Preload, timings.m_Read, timings.m_Create, timings.m_PostCreate, timings.m_Queue, timings.m_Wait };
            ExpectBytes(&offset, &recorded, sizeof(recorded));
            ExpectBytes(&offset, durations, sizeof(durations));
            ExpectBytes(&offset, &timings.m_PostCreateCount, sizeof(timings.m_PostCreateCount));
        }
        ASSERT_EQ(offset + 1, m_Body.Size()); // Fetch appends a trailing zero outside the HTTP body.
    }
};

// Scene graph identifiers must round-trip through JSON even when reverse hashes contain quotes and control characters.
TEST_F(EngineServiceResourceTest, SceneGraphEscapesIdentifiers)
{
    const char identifier[] = "json\"\\\b\f\n";
    dmGameObject::HCollection collection = dmGameObject::NewCollection(identifier, m_Factory, m_Register, 1, 0);
    ASSERT_NE((dmGameObject::HCollection)0, collection);
    Fetch("GET", "/scene_graph");
    dmGameObject::DeleteCollection(collection);
    ASSERT_EQ(200, m_Status);
    dmJson::Document json(32);
    ASSERT_TRUE(json.Parse(m_Body.Begin(), m_Body.Size() - 1, 0, dmJson::PARSE_DECODE_VALUES));
    ASSERT_STREQ(identifier, json.String(json.Field(0, "id"), 0));
}

// Existing clients must receive the unchanged RESS layout even when timing data is available.
TEST_F(EngineServiceResourceTest, LegacyResources)
{
    Fetch("GET", "/resources_data");
    ExpectResponse(false);
}

// RES2 must zero-extend 32-bit durations through UINT32_MAX into the existing 64-bit wire fields.
TEST_F(EngineServiceResourceTest, ResourceTimings)
{
    Fetch("GET", "/resources_data?timings=1");
    ExpectResponse(true);
}

// A completed zero-duration measurement must remain distinguishable from unavailable timing data.
TEST_F(EngineServiceResourceTest, ZeroResourceTimings)
{
    memset(&m_Timings, 0, sizeof(m_Timings));
    m_Timings.m_Recorded = true;
    dmResource::TestSetLoadTimings(m_Descriptor, m_Timings);
    Fetch("GET", "/resources_data?timings=1");
    ExpectResponse(true);
}

// Unavailable timings still occupy a full RES2 record so the next resource starts at the correct byte.
TEST_F(EngineServiceResourceTest, UnavailableResourceTimings)
{
    memset(&m_Timings, 0, sizeof(m_Timings));
    dmResource::TestSetLoadTimings(m_Descriptor, m_Timings);
    Fetch("GET", "/resources_data?timings=1");
    ExpectResponse(true);
}

#endif
