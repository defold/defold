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

#include <CoreFoundation/CFRunLoop.h>
#include <dispatch/dispatch.h>

#include <dlib/configfile.h>
#include <dlib/dstrings.h>
#include <dlib/http/http_client.h>
#include <dlib/http/http_internal.h>
#include <dlib/log.h>
#include <dlib/memory.h>
#include <dlib/socket.h>
#include <dlib/sslsocket.h>
#include <dlib/testutil.h>
#include <dlib/time.h>
#include <dlib/uri.h>

#define JC_TEST_IMPLEMENTATION
#include <jc_test/jc_test.h>

static int g_HttpPortTLS = -1;
static int g_StalledPortTLS = -1;
static char g_HttpAddress[128] = "localhost";
static const char* g_ServerCA;
static const char* g_OtherCA;

struct SSLSocketTest : public jc_test_base_class
{
    dmSocket::Socket    m_Socket;
    dmSSLSocket::Socket m_SSLSocket;

    void SetUp()
    {
        m_Socket = dmSocket::INVALID_SOCKET_HANDLE;
        m_SSLSocket = dmSSLSocket::INVALID_SOCKET_HANDLE;
        dmSSLSocket::Initialize();
    }

    void TearDown()
    {
        dmSSLSocket::Delete(m_SSLSocket);
        if (m_Socket != dmSocket::INVALID_SOCKET_HANDLE)
        {
            dmSocket::Delete(m_Socket);
        }

        // Clear the process-wide trust anchors between tests.
        dmSSLSocket::Finalize();
    }

    void LoadAnchors(const char* anchors)
    {
        ASSERT_NE((const char*)0, anchors);
        uint32_t size;
        uint8_t* pem = dmTestUtil::ReadFile(anchors, &size);
        ASSERT_NE((void*)0, pem);
        dmSSLSocket::Result loaded = dmSSLSocket::SetSslPublicKeys(pem, size);
        dmMemory::AlignedFree(pem);
        ASSERT_EQ(dmSSLSocket::RESULT_OK, loaded);
    }

    void Connect(const char* host, dmSSLSocket::Result expected, int port, uint64_t timeout, int* cancelflag)
    {
        dmSocket::Address address;
        ASSERT_EQ(dmSocket::RESULT_OK, dmSocket::GetHostByName(g_HttpAddress, &address, true, false));
        ASSERT_EQ(dmSocket::RESULT_OK, dmSocket::New(dmSocket::DOMAIN_IPV4, dmSocket::TYPE_STREAM, dmSocket::PROTOCOL_TCP, &m_Socket));
        ASSERT_EQ(dmSocket::RESULT_OK, dmSocket::Connect(m_Socket, address, port));

        EXPECT_EQ(expected, dmSSLSocket::New(m_Socket, host, timeout, cancelflag, &m_SSLSocket));
        EXPECT_EQ(expected == dmSSLSocket::RESULT_OK, m_SSLSocket != dmSSLSocket::INVALID_SOCKET_HANDLE);
    }

    void Connect(const char* host, dmSSLSocket::Result expected)
    {
        Connect(host, expected, g_HttpPortTLS, 5000000, 0);
    }

    dmHttpClient::HClient NewHttpsClient()
    {
        char url[128];
        dmSnPrintf(url, sizeof(url), "https://localhost:%d/", g_HttpPortTLS);
        dmURI::Parts uri;
        if (dmURI::Parse(url, &uri) != dmURI::RESULT_OK)
        {
            return 0;
        }

        dmHttpClient::NewParams params;
        return dmHttpClient::New(&params, &uri);
    }

};

static void SendAll(dmSSLSocket::Socket ssl_socket, const char* buffer, uint32_t length)
{
    uint32_t total_sent = 0;
    uint64_t start = dmTime::GetMonotonicTime();
    while (total_sent < length)
    {
        int sent = 0;
        dmSocket::Result result = dmSSLSocket::Send(ssl_socket, buffer + total_sent, length - total_sent, &sent);
        if (result == dmSocket::RESULT_WOULDBLOCK)
        {
            ASSERT_LT(dmTime::GetMonotonicTime() - start, 5 * 1000000ULL);
            dmTime::Sleep(1000);
            continue;
        }

        ASSERT_EQ(dmSocket::RESULT_OK, result);
        ASSERT_GT(sent, 0);
        total_sent += sent;
    }
}

static void SendString(dmSSLSocket::Socket ssl_socket, const char* buffer)
{
    SendAll(ssl_socket, buffer, (uint32_t)strlen(buffer));
}

static void SendWebSocketHandshakeLikeExtension(dmSSLSocket::Socket ssl_socket)
{
    char host[160];
    dmSnPrintf(host, sizeof(host), "%s:%d", g_HttpAddress, g_HttpPortTLS);

    SendString(ssl_socket, "GET ");
    SendString(ssl_socket, "/");
    SendString(ssl_socket, " HTTP/1.1\r\n");
    SendString(ssl_socket, "Host: ");
    SendString(ssl_socket, host);
    SendString(ssl_socket, "\r\n");
    SendString(ssl_socket, "Upgrade: websocket\r\n");
    SendString(ssl_socket, "Connection: Upgrade\r\n");
    SendString(ssl_socket, "Sec-WebSocket-Key: 0123456789ABCDEF012345==\r\n");
    SendString(ssl_socket, "Sec-WebSocket-Version: 13\r\n");
    SendString(ssl_socket, "\r\n");
}

static bool WaitForRawSocketReadable(dmSocket::Socket socket, uint64_t timeout)
{
    dmSocket::Selector selector;
    dmSocket::SelectorZero(&selector);
    dmSocket::SelectorSet(&selector, dmSocket::SELECTOR_KIND_READ, socket);
    dmSocket::Result select_result = dmSocket::Select(&selector, timeout);
    return select_result == dmSocket::RESULT_OK && dmSocket::SelectorIsSet(&selector, dmSocket::SELECTOR_KIND_READ, socket);
}

// The SSL socket API must preserve nonblocking socket semantics. The Apple
// CFStream backend used to call CFReadStreamRead directly here, which can block
// when the TLS connection is established but no application data is available.
TEST_F(SSLSocketTest, ReceiveWithoutApplicationDataReturnsWouldBlock)
{
#if !defined(__MACH__)
    SKIP();
#endif

    // Complete the handshake before checking the idle connection and closing its socket.
    LoadAnchors(g_ServerCA);
    Connect(g_HttpAddress, dmSSLSocket::RESULT_OK);
    ASSERT_NE(dmSSLSocket::INVALID_SOCKET_HANDLE, m_SSLSocket);
    ASSERT_EQ(dmSocket::RESULT_OK, dmSSLSocket::SetReceiveTimeout(m_SSLSocket, 1000));

    char response[4096];
    int received = -1;
    uint64_t start = dmTime::GetMonotonicTime();
    dmSocket::Result receive_result = dmSSLSocket::Receive(m_SSLSocket, response, sizeof(response), &received);
    uint64_t elapsed = dmTime::GetMonotonicTime() - start;

    ASSERT_EQ(dmSocket::RESULT_WOULDBLOCK, receive_result);
    ASSERT_EQ(0, received);
    ASSERT_LT(elapsed, 100 * 1000ULL);
}

// Reproduces the extension-websocket#65 read pattern: send the websocket
// handshake as several SSL writes, wait for the raw TCP socket to become
// readable, and then do one SSL receive. This must not stall for seconds.
TEST_F(SSLSocketTest, ReceiveReturnsAfterUnderlyingSocketIsReadable)
{
#if !defined(__MACH__)
    SKIP();
#endif

    Connect(g_HttpAddress, dmSSLSocket::RESULT_OK);
    ASSERT_NE(dmSSLSocket::INVALID_SOCKET_HANDLE, m_SSLSocket);

    SendWebSocketHandshakeLikeExtension(m_SSLSocket);

    char response[4096];
    int received = 0;
    dmSocket::Result receive_result = dmSocket::RESULT_WOULDBLOCK;
    uint64_t start = dmTime::GetMonotonicTime();
    while (receive_result == dmSocket::RESULT_WOULDBLOCK && dmTime::GetMonotonicTime() - start < 1000 * 1000ULL)
    {
        ASSERT_TRUE(WaitForRawSocketReadable(m_Socket, 5 * 1000000));
        receive_result = dmSSLSocket::Receive(m_SSLSocket, response, sizeof(response) - 1, &received);
        if (receive_result == dmSocket::RESULT_WOULDBLOCK)
        {
            dmTime::Sleep(10 * 1000);
        }
    }
    uint64_t elapsed = dmTime::GetMonotonicTime() - start;

    ASSERT_EQ(dmSocket::RESULT_OK, receive_result);
    ASSERT_GT(received, 0);
    ASSERT_LT(elapsed, 1000 * 1000ULL);
}

// Verifies that a trusted server succeeds even when CFStream opens before peer trust is available (#14120).
TEST_F(SSLSocketTest, AcceptsTrustedPeer)
{
    LoadAnchors(g_ServerCA);
    Connect("localhost", dmSSLSocket::RESULT_OK);
}

// Verifies that waiting for the handshake still rejects a chain outside the configured roots.
TEST_F(SSLSocketTest, RejectsUntrustedPeer)
{
    LoadAnchors(g_OtherCA);
    Connect("localhost", dmSSLSocket::RESULT_HANDSHAKE_FAILED);
}

// Verifies that a trusted chain cannot authenticate a different hostname.
TEST_F(SSLSocketTest, RejectsWrongHostname)
{
    LoadAnchors(g_ServerCA);
    Connect("wrong.invalid", dmSSLSocket::RESULT_HANDSHAKE_FAILED);
}

// Verifies that an open TCP connection with no TLS response times out while waiting for peer trust.
TEST_F(SSLSocketTest, HandshakeTimeout)
{
    LoadAnchors(g_ServerCA);
    Connect("localhost", dmSSLSocket::RESULT_WOULDBLOCK, g_StalledPortTLS, 100000, 0);
}

static CFRunLoopObserverRef ObserveHandshake(CFRunLoopActivity activity, bool repeat, CFRunLoopObserverCallBack callback, void* context)
{
    CFRunLoopObserverContext info = { 0, context, 0, 0, 0 };
    CFRunLoopObserverRef observer = CFRunLoopObserverCreate(0, activity, repeat, 0, callback, &info);
    CFRunLoopAddObserver(CFRunLoopGetCurrent(), observer, CFSTR("dmSSLSocketHandshake"));
    return observer;
}

static void ExpireCancellationPoll(CFRunLoopObserverRef, CFRunLoopActivity, void* context)
{
    // Let the 50 ms poll expire before CFRunLoop dispatches any ready sources.
    dmTime::Sleep(60000);
    *(bool*)context = true;
}

// A readiness callback at the end of a cancellation poll must complete the handshake
// even if CFRunLoop reports a timeout instead of reporting that the callback stopped it.
TEST_F(SSLSocketTest, HandshakeReadyAtPollTimeout)
{
    LoadAnchors(g_ServerCA);
    int cancelflag = 0;
    bool poll_expired = false;
    CFRunLoopObserverRef observer = ObserveHandshake(kCFRunLoopBeforeSources, true, ExpireCancellationPoll, &poll_expired);
    Connect("localhost", dmSSLSocket::RESULT_OK, g_HttpPortTLS, 2000000, &cancelflag);
    EXPECT_TRUE(poll_expired);
    CFRunLoopObserverInvalidate(observer);
    CFRelease(observer);
}

// Run once, after CFRunLoop has decided how the wait ended but before New
// evaluates trust. This lets the tests expire a deadline at a known event.
static CFRunLoopObserverRef ObserveHandshakeExit(CFRunLoopObserverCallBack callback, void* context)
{
    return ObserveHandshake(kCFRunLoopExit, false, callback, context);
}

static void ExhaustHandshakeTimeout(CFRunLoopObserverRef, CFRunLoopActivity, void* context)
{
    // Deliberately consume the entire timeout after readiness. The test makes
    // no assumption about how quickly the local server completes a handshake.
    dmTime::Sleep(*(uint32_t*)context);
}

// A trusted peer must not yield a socket if the deadline expires after the stream wait.
TEST_F(SSLSocketTest, DeadlineAfterReadiness)
{
    LoadAnchors(g_ServerCA);
    uint32_t timeout = 100000;
    CFRunLoopObserverRef observer = ObserveHandshakeExit(ExhaustHandshakeTimeout, &timeout);
    Connect("localhost", dmSSLSocket::RESULT_WOULDBLOCK, g_HttpPortTLS, timeout, 0);
    EXPECT_FALSE(CFRunLoopObserverIsValid(observer));
    CFRunLoopObserverInvalidate(observer);
    CFRelease(observer);
}

static void ExpireHttpRequest(CFRunLoopObserverRef, CFRunLoopActivity, void* context)
{
    // Expire only the HTTP request. The SSL handshake itself has no timeout.
    dmHttpClient::SetOptionInt((dmHttpClient::HClient)context, dmHttpClient::OPTION_REQUEST_TIMEOUT, 1);
}

// An expired request must not return a successful connect result without sending its GET.
TEST_F(SSLSocketTest, RequestTimeoutAfterConnect)
{
    LoadAnchors(g_ServerCA);
    dmHttpClient::HClient client = NewHttpsClient();
    ASSERT_NE((void*)0, client);
    CFRunLoopObserverRef observer = ObserveHandshakeExit(ExpireHttpRequest, client);
    dmHttpClient::Result result = dmHttpClient::Get(client, "/");
    EXPECT_FALSE(CFRunLoopObserverIsValid(observer));
    CFRunLoopObserverInvalidate(observer);
    CFRelease(observer);
    EXPECT_EQ(dmHttpClient::RESULT_SOCKET_ERROR, result);
    EXPECT_EQ(dmSocket::RESULT_WOULDBLOCK, dmHttpClient::GetLastSocketResult(client));
    dmHttpClient::Delete(client);
}

struct HttpHandshakeTest : public SSLSocketTest
{
    HttpService*         m_Service;
    HttpRequest*         m_Request;
    HttpRequestHandle    m_Handle;
    dmSocket::Socket     m_Peer;
    dispatch_semaphore_t m_Complete;
    HttpResult           m_Result;
    int                  m_Status;

    void SetUp()
    {
        SSLSocketTest::SetUp();
        m_Peer = dmSocket::INVALID_SOCKET_HANDLE;
        m_Service = 0;
        m_Request = 0;
        m_Complete = dispatch_semaphore_create(0);
        LoadAnchors(g_ServerCA);
        ASSERT_EQ(HTTP_RESULT_OK, HttpNewServiceInternal(1, &m_Service));
        ASSERT_EQ(HTTP_RESULT_OK, HttpNewRequest(&m_Request));
        ASSERT_EQ(HTTP_RESULT_OK, HttpSetResponseCallback(m_Request, OnResponse, this));
    }

    void TearDown()
    {
        // Release a stalled worker even if the cancellation assertion failed.
        if (m_Peer != dmSocket::INVALID_SOCKET_HANDLE)
        {
            dmSocket::Delete(m_Peer);
        }

        HttpDeleteServiceInternal(m_Service);
        HttpDeleteRequest(m_Request);
        dispatch_release(m_Complete);
        SSLSocketTest::TearDown();
    }

    static HttpCallbackResult OnResponse(HttpRequest*, void* context, const HttpResponseInfo* response)
    {
        HttpHandshakeTest* test = (HttpHandshakeTest*)context;
        if (HttpResponseGetEvent(response) == HTTP_RESPONSE_EVENT_COMPLETE)
        {
            test->m_Result = HttpResponseGetResult(response);
            test->m_Status = HttpResponseGetStatusCode(response);
            dispatch_semaphore_signal(test->m_Complete);
        }

        return HTTP_CALLBACK_RESULT_CONTINUE;
    }

    void CheckCancellation(bool proxy)
    {
        dmSocket::Address address;
        uint16_t port;
        ASSERT_EQ(dmSocket::RESULT_OK, dmSocket::GetHostByName(g_HttpAddress, &address, true, false));
        ASSERT_EQ(dmSocket::RESULT_OK, dmSocket::New(dmSocket::DOMAIN_IPV4, dmSocket::TYPE_STREAM, dmSocket::PROTOCOL_TCP, &m_Socket));
        ASSERT_EQ(dmSocket::RESULT_OK, dmSocket::Bind(m_Socket, address, 0));
        ASSERT_EQ(dmSocket::RESULT_OK, dmSocket::Listen(m_Socket, 1));
        ASSERT_EQ(dmSocket::RESULT_OK, dmSocket::GetName(m_Socket, &address, &port));

        char url[256];
        dmSnPrintf(url, sizeof(url), "%s://%s:%u/", proxy ? "http" : "https", g_HttpAddress, port);
        if (proxy)
        {
            ASSERT_EQ(HTTP_RESULT_OK, HttpSetProxy(m_Request, url));
        }

        ASSERT_EQ(HTTP_RESULT_OK, HttpSetURL(m_Request, proxy ? "https://localhost/" : url));
        ASSERT_EQ(HTTP_RESULT_OK, HttpPushRequest(m_Service, m_Request, &m_Handle));
        m_Request = 0;
        ASSERT_TRUE(WaitForRawSocketReadable(m_Socket, 5000000));
        ASSERT_EQ(dmSocket::RESULT_OK, dmSocket::Accept(m_Socket, &address, &m_Peer));
        ASSERT_EQ(dmSocket::RESULT_OK, dmSocket::SetReceiveTimeout(m_Peer, 5000000));
        int count;
        if (proxy)
        {
            char headers[2048] = {};
            int size = 0;
            while (!strstr(headers, "\r\n\r\n"))
            {
                ASSERT_LT(size, (int)sizeof(headers) - 1);
                ASSERT_EQ(dmSocket::RESULT_OK, dmSocket::Receive(m_Peer, headers + size, sizeof(headers) - size - 1, &count));
                ASSERT_GT(count, 0);
                size += count;
            }

            ASSERT_EQ(0, strncmp(headers, "CONNECT ", 8));
            const char reply[] = "HTTP/1.1 200 Connection established\r\n\r\n";
            ASSERT_EQ(dmSocket::RESULT_OK, dmSocket::Send(m_Peer, reply, sizeof(reply) - 1, &count));
            ASSERT_EQ((int)sizeof(reply) - 1, count);
        }

        // Wait for the TLS handshake record before cancelling. Keep the peer
        // open and silent until the completion callback runs.
        uint8_t record_type;
        ASSERT_EQ(dmSocket::RESULT_OK, dmSocket::Receive(m_Peer, &record_type, 1, &count));
        ASSERT_EQ(1, count);
        ASSERT_EQ(22, record_type);
        ASSERT_EQ(HTTP_RESULT_OK, HttpCancelRequest(m_Service, m_Handle));
        CheckCompletion(HTTP_RESULT_INVAL);
    }

    void CheckCompletion(HttpResult expected)
    {
        long wait = dispatch_semaphore_wait(m_Complete, dispatch_time(DISPATCH_TIME_NOW, 5 * NSEC_PER_SEC));
        EXPECT_EQ(0, wait);
        if (wait == 0)
        {
            EXPECT_EQ(expected, m_Result);
            EXPECT_EQ(0, m_Status);
        }
    }

};

// Cancelling a request with no timeout must interrupt a stalled TLS handshake.
TEST_F(HttpHandshakeTest, CancelDuringHandshake)
{
    CheckCancellation(false);
}

// The TLS handshake after a proxy CONNECT must observe the same request cancellation.
TEST_F(HttpHandshakeTest, CancelDuringProxyHandshake)
{
    CheckCancellation(true);
}

// Checking for cancellation during a stalled handshake must not restart the request timeout.
TEST_F(HttpHandshakeTest, RequestTimeoutDuringHandshake)
{
    char url[256];
    dmSnPrintf(url, sizeof(url), "https://%s:%d/", g_HttpAddress, g_StalledPortTLS);
    ASSERT_EQ(HTTP_RESULT_OK, HttpSetURL(m_Request, url));
    ASSERT_EQ(HTTP_RESULT_OK, HttpSetTimeout(m_Request, 150000));
    ASSERT_EQ(HTTP_RESULT_OK, HttpPushRequest(m_Service, m_Request, &m_Handle));
    m_Request = 0;
    CheckCompletion(HTTP_RESULT_SOCKET_ERROR);
}

// Verifies that both sending and receiving work after trust evaluation with the default unlimited timeout.
TEST_F(SSLSocketTest, HttpsRequest)
{
    LoadAnchors(g_ServerCA);
    dmHttpClient::HClient client = NewHttpsClient();
    ASSERT_NE((void*)0, client);
    dmHttpClient::Result result = dmHttpClient::Get(client, "/");
    dmHttpClient::Delete(client);
    ASSERT_EQ(dmHttpClient::RESULT_OK, result);
}

static void Usage()
{
    dmLogError("Usage: <exe> <config>");
    dmLogError("Use the run_test_sslsocket target to start the local TLS server.");
}

int main(int argc, char** argv)
{
    jc_test_init(&argc, argv);

    dmConfigFile::HConfig config;
    if (argc > 1)
    {
        char path[512];
        dmTestUtil::MakeHostPath(path, sizeof(path), argv[1]);

        if (dmConfigFile::Load(path, argc, (const char**)argv, &config) != dmConfigFile::RESULT_OK)
        {
            dmLogError("Could not read config file '%s'", argv[1]);
            Usage();
            return 1;
        }

        const char* ip = dmConfigFile::GetString(config, "server.ip", "localhost");
        dmStrlCpy(g_HttpAddress, ip, sizeof(g_HttpAddress));
        dmTestUtil::GetSocketsFromConfig(config, 0, &g_HttpPortTLS, &g_StalledPortTLS);
        g_ServerCA = dmConfigFile::GetString(config, "server.ca", 0);
        g_OtherCA = dmConfigFile::GetString(config, "server.other_ca", 0);
    }
    else
    {
        Usage();
        return 1;
    }

    dmLogSetLevel(LOG_SEVERITY_INFO);
    dmSocket::Initialize();

    int ret = jc_test_run_all();

    dmSocket::Finalize();
    dmConfigFile::Delete(config);
    return ret;
}
