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

#include <assert.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <dlib/array.h>
#include <dlib/atomic.h>
#include <dlib/condition_variable.h>
#include <dlib/dstrings.h>
#include <dlib/http/http_cache.h>
#include <dlib/http/http_client.h>
#include <dlib/jobsystem.h>
#include <dlib/log.h>
#include <dlib/math.h>
#include <dlib/time.h>
#include <dlib/uri.h>
#include <jc/ringbuffer.h>
#include "http_internal.h"
#include "http_private.h"
#include "http_service.h"

namespace dmHttpService
{
    struct Worker;
}

static const uint32_t REQUEST_HANDLE_INDEX_MASK = 0xffff;
static const uint32_t REQUEST_HANDLE_GENERATION_SHIFT = 16;
static const uint32_t REQUEST_HANDLE_MAX_SLOT_COUNT = 0xffff;

struct HttpRequestSlot
{
    HttpRequest* m_Request;
    uint16_t     m_Generation;
};

struct HttpService
{
    HttpService();
    ~HttpService();

    HJobContext                             m_Jobs;
    jc::RingBuffer<Job>                      m_PendingRequests;
    dmHttpService::Worker*                  m_Workers;
    uint32_t                                m_WorkerCount;
    dmHttpCache::HCache                     m_HttpCache;
    uint64_t                                m_NextCacheFlush;
    dmHttpService::ReportProgressCallback   m_ReportProgressCallback;
    dmMutex::HMutex                         m_RequestMutex;
    dmConditionVariable::HConditionVariable m_RequestsDone;
    uint32_t                                m_RequestCount;
    HttpRequestSlot*                        m_RequestSlots;
    uint32_t                                m_RequestSlotCount;
    uint32_t                                m_RequestSlotCapacity;
    uint16_t                                m_NextRequestGeneration;
    int32_atomic_t                          m_Stopping;
};

HttpService::HttpService()
{
    m_Jobs = 0;
    m_Workers = 0;
    m_WorkerCount = 0;
    m_HttpCache = 0;
    m_NextCacheFlush = 0;
    m_ReportProgressCallback = 0;
    m_RequestMutex = dmMutex::New();
    m_RequestsDone = dmConditionVariable::New();
    m_RequestCount = 0;
    m_RequestSlots = 0;
    m_RequestSlotCount = 0;
    m_RequestSlotCapacity = 0;
    m_NextRequestGeneration = 1;
    m_Stopping = 0;
}

HttpService::~HttpService()
{
    for (uint32_t i = 0; i < m_RequestSlotCount; ++i)
    {
        if (m_RequestSlots[i].m_Request)
        {
            m_RequestSlots[i].m_Request->m_Owner = 0;
            m_RequestSlots[i].m_Request->m_Service = 0;
            m_RequestSlots[i].m_Request->m_Handle = HTTP_REQUEST_HANDLE_INVALID;
            DestroyRequest(m_RequestSlots[i].m_Request);
            m_RequestSlots[i].m_Request = 0;
        }
    }

    free(m_RequestSlots);
    m_RequestSlots = 0;
    m_RequestSlotCount = 0;
    m_RequestSlotCapacity = 0;

    if (m_RequestsDone)
    {
        dmConditionVariable::Delete(m_RequestsDone);
    }

    if (m_RequestMutex)
    {
        dmMutex::Delete(m_RequestMutex);
        m_RequestMutex = 0;
    }
}

extern "C"
{
    HttpResult HttpNewServiceWithCacheInternal(uint32_t max_concurrent_requests, void* http_cache, HttpService** service)
    {
        if (!service)
        {
            return HTTP_RESULT_INVAL;
        }

        *service = 0;

        dmHttpService::Params service_params;
        service_params.m_ThreadCount = dmMath::Clamp(max_concurrent_requests, 1U, 15U);
        service_params.m_HttpCache = (dmHttpCache::HCache)http_cache;

        *service = dmHttpService::New(&service_params);
        if (!*service)
        {
            return HTTP_RESULT_IO_ERROR;
        }

        return HTTP_RESULT_OK;
    }

    HttpResult HttpNewServiceInternal(uint32_t max_concurrent_requests, HttpService** service)
    {
        return HttpNewServiceWithCacheInternal(max_concurrent_requests, 0, service);
    }

    void HttpUpdateServiceInternal(HttpService* service)
    {
        if (!JobSystemGetWorkerCount(service->m_Jobs))
        {
            Job job;
            {
                DM_MUTEX_SCOPED_LOCK(service->m_RequestMutex);
                if (service->m_PendingRequests.Empty())
                {
                    return;
                }

                job = service->m_PendingRequests.Pop();
            }

            // Native callers can submit from other threads even without job workers.
            // Run I/O and callbacks after releasing the queue lock.
            job.m_Process(service->m_Jobs, 0, job.m_Context, job.m_Data);
        }
    }

    void HttpDeleteServiceInternal(HttpService* service)
    {
        if (service)
        {
            dmHttpService::Delete(service);
        }
    }
}

namespace dmHttpService
{
    const uint64_t   CACHE_FLUSH_PERIOD = 5 * 1000000U;
    const uint32_t   DEFAULT_RESPONSE_BUFFER_SIZE = 64 * 1024;
    const uint32_t   DEFAULT_HEADER_BUFFER_SIZE = 16 * 1024;

    struct RequestContext
    {
        HttpRequest* m_HttpRequest;
        Request*     m_ServiceRequest;
        const char*  m_Method;
        const char*  m_Url;
        const char*  m_Headers;
        uint64_t     m_HeadersLength;
        char**       m_DirectHeaders;
        uint32_t     m_DirectHeaderCount;
        const void*  m_Body;
        uint32_t     m_BodyLength;
        const char*  m_Path;
        const char*  m_Proxy;
        uint32_t     m_Timeout;
        bool         m_IgnoreCache;
        bool         m_ChunkedTransfer;
        bool         m_ReportProgress;
        void*        m_UserData;
    };

    struct Worker
    {
        dmHttpClient::HClient m_Client;
        dmURI::Parts          m_CurrentURL;
        dmURI::Parts          m_CurrentProxyURL;
        RequestContext*       m_Request;
        const char*           m_Filepath;
        int                   m_Status;
        uint32_t              m_RangeStart;
        uint32_t              m_RangeEnd;
        uint32_t              m_DocumentSize;
        uint32_t              m_BytesReceived;
        dmArray<char>         m_Response;
        dmArray<char>         m_Headers;
        const HttpService*    m_Service;
        int                   m_Canceled;
        bool                  m_ReportProgress;
    };

    void HttpHeader(dmHttpClient::HResponse response, void* user_data, int status_code, const char* key, const char* value)
    {
        Worker* worker = (Worker*)user_data;
        if (dmAtomicGet32(&worker->m_Canceled))
        {
            return;
        }
        worker->m_Status = status_code;

        if (worker->m_Request && worker->m_Request->m_HttpRequest)
        {
            DirectRequestHeader(worker->m_Request->m_HttpRequest, status_code, key, value);
            return;
        }

        dmArray<char>& h = worker->m_Headers;
        uint32_t       len = strlen(key) + strlen(value) + 2;
        uint32_t       left = h.Capacity() - h.Size();
        if (left < len)
        {
            h.OffsetCapacity((int32_t)dmMath::Max(len - left, 8U * 1024U));
        }
        h.PushArray(key, strlen(key));
        h.Push(':');
        h.PushArray(value, strlen(value));
        h.Push('\n');
    }

    // Called from the http thread(s)
    void HttpContent(dmHttpClient::HResponse response, void* user_data, int status_code, const void* content_data, uint32_t content_data_size, int32_t content_length, uint32_t range_start, uint32_t range_end, uint32_t document_size, const char* method)
    {
        Worker* worker = (Worker*)user_data;
        if (dmAtomicGet32(&worker->m_Canceled))
        {
            return;
        }
        worker->m_Status = status_code;
        worker->m_RangeStart = range_start;
        worker->m_RangeEnd = range_end;
        worker->m_DocumentSize = document_size;
        bool method_is_head = method && strcmp(method, "HEAD") == 0;

        if (worker->m_Request && worker->m_Request->m_HttpRequest)
        {
            if (!method_is_head && !content_data && !content_data_size)
            {
                worker->m_BytesReceived = 0;
            }

            DirectRequestContent(worker->m_Request->m_HttpRequest, status_code, content_data, content_data_size, content_length, range_start, range_end, document_size);

            if (!method_is_head && content_data_size > 0)
            {
                worker->m_BytesReceived += content_data_size;
            }

            if (worker->m_ReportProgress && !dmAtomicGet32(&worker->m_Canceled) && (method_is_head || content_data_size > 0))
            {
                DirectRequestProgress(worker->m_Request->m_HttpRequest, 0, worker->m_BytesReceived, content_length);
            }
            return;
        }

        if (!method_is_head && !content_data && !content_data_size)
        {
            dmArray<char>& r = worker->m_Response;
            r.SetSize(0);
            worker->m_BytesReceived = 0;
            return;
        }

        uint32_t bytes_received = 0;
        if (!method_is_head)
        {
            dmArray<char>& r = worker->m_Response;
            if (!AppendResponseBuffer(r, content_data, content_data_size, content_length))
            {
                dmLogError("HTTP response body exceeds the maximum buffer size. Canceling request.");
                dmAtomicStore32(&worker->m_Canceled, 1);
                return;
            }
            bytes_received = r.Size();
            worker->m_BytesReceived = bytes_received;
        }

        if (worker->m_ReportProgress && (method_is_head || content_data_size > 0))
        {
            assert(worker->m_Service->m_ReportProgressCallback);

            RequestProgress progress = {};
            progress.m_BytesReceived = bytes_received;
            progress.m_BytesTotal = content_length;
            progress.m_Url = worker->m_Request->m_Url;
            worker->m_Service->m_ReportProgressCallback(&progress, worker->m_Request->m_UserData);
        }
    }

    uint32_t HttpSendContentLength(dmHttpClient::HResponse response, void* user_data)
    {
        Worker* worker = (Worker*)user_data;
        return worker->m_Request->m_BodyLength;
    }

    dmHttpClient::Result HttpWrite(dmHttpClient::HResponse response, uint32_t offset, uint32_t size, void* user_data)
    {
        Worker*        worker = (Worker*)user_data;
        const uint8_t* request_data = (const uint8_t*)worker->m_Request->m_Body;
        uint32_t       request_len = offset < worker->m_Request->m_BodyLength ? dmMath::Min(worker->m_Request->m_BodyLength - offset, size) : 0;
        if (request_len == 0)
        {
            return dmHttpClient::RESULT_OK;
        }
        if (!request_data)
        {
            return dmHttpClient::RESULT_INVAL;
        }

        dmHttpClient::Result res_write = dmHttpClient::Write(response, (const void*)&request_data[offset], request_len);

        if (res_write == dmHttpClient::RESULT_OK && worker->m_ReportProgress && size > 0)
        {
            if (worker->m_Request->m_HttpRequest)
            {
                DirectRequestProgress(worker->m_Request->m_HttpRequest, offset + request_len, 0, worker->m_Request->m_BodyLength);
            }
            else
            {
                assert(worker->m_Service->m_ReportProgressCallback);
                RequestProgress progress = {};
                progress.m_BytesSent = offset + request_len;
                progress.m_BytesTotal = worker->m_Request->m_BodyLength;
                progress.m_Url = worker->m_Request->m_Url;
                worker->m_Service->m_ReportProgressCallback(&progress, worker->m_Request->m_UserData);
            }
        }

        return res_write;
    }

    static dmHttpClient::Result WriteHeaderLine(dmHttpClient::HResponse response, const char* line)
    {
        char* header = strdup(line);
        if (!header)
        {
            return dmHttpClient::RESULT_IO_ERROR;
        }

        dmHttpClient::Result result = dmHttpClient::RESULT_INVAL;
        char*                colon = strchr(header, ':');
        if (colon)
        {
            *colon = '\0';
            result = dmHttpClient::WriteHeader(response, header, colon + 1);
            *colon = ':';
        }
        else
        {
            uint32_t len = (uint32_t)strlen(header);
            if (len > 0 && header[len - 1] == ';')
            {
                header[len - 1] = 0;
                result = dmHttpClient::WriteHeader(response, header, "");
            }
        }

        free(header);
        return result;
    }

    dmHttpClient::Result HttpWriteHeaders(dmHttpClient::HResponse response, void* user_data)
    {
        Worker*         worker = (Worker*)user_data;
        RequestContext* request = worker->m_Request;

        if (request->m_HttpRequest)
        {
            for (uint32_t i = 0; i < request->m_DirectHeaderCount; ++i)
            {
                dmHttpClient::Result r = WriteHeaderLine(response, request->m_DirectHeaders[i]);
                if (r != dmHttpClient::RESULT_OK)
                {
                    return r;
                }
            }
            return dmHttpClient::RESULT_OK;
        }

        char* headers = 0;
        if (request->m_Headers && request->m_HeadersLength > 0)
        {
            headers = (char*)malloc(request->m_HeadersLength);
            if (!headers)
            {
                return dmHttpClient::RESULT_IO_ERROR;
            }
            // NOTE: We must copy the buffer as retry might happen
            // and dmStrTok is destructive
            // We don't know the actual size inadvance, hence the malloc()
            memcpy(headers, (char*)request->m_Headers, request->m_HeadersLength);
            headers[request->m_HeadersLength - 1] = '\0';

            char *s, *last;
            s = dmStrTok(headers, "\n", &last);
            while (s)
            {
                char* colon = strchr(s, ':');
                *colon = '\0';
                dmHttpClient::Result r = dmHttpClient::WriteHeader(response, s, colon + 1);
                if (r != dmHttpClient::RESULT_OK)
                {
                    free(headers);
                    return r;
                }
                *colon = ':';
                s = dmStrTok(0, "\n", &last);
            }
        }

        free(headers);
        return dmHttpClient::RESULT_OK;
    }

    static void SendResponse(RequestContext* request, int status, const char* headers, uint32_t headers_length, const char* response, uint32_t response_length, const char* url, const char* filepath, uint32_t range_start, uint32_t range_end, uint32_t document_size, dmHttpClient::Result result)
    {
        if (request->m_HttpRequest)
        {
            (void)response;
            (void)response_length;
            CompleteDirectRequest(request->m_HttpRequest, result, status, headers, headers_length);
            return;
        }

        if (request->m_ServiceRequest && request->m_ServiceRequest->m_ResponseCallback)
        {
            Response service_response;
            service_response.m_Status = status;
            service_response.m_Headers = headers;
            service_response.m_HeadersLength = headers_length;
            service_response.m_Response = response;
            service_response.m_ResponseLength = response_length;
            service_response.m_Url = url;
            service_response.m_Path = filepath;
            service_response.m_RangeStart = range_start;
            service_response.m_RangeEnd = range_end;
            service_response.m_DocumentSize = document_size;
            service_response.m_Result = result;
            request->m_ServiceRequest->m_ResponseCallback(&service_response, request->m_UserData);
        }
    }

    static const char* FindHeader(Worker* worker, const char* header, char* buffer, uint32_t buffer_length)
    {
        // Headers are either 0, of a list of strings "header1: value\nheader2: value\n"
        RequestContext* request = worker->m_Request;
        uint32_t        header_length = strlen(header);

        if (request->m_HttpRequest)
        {
            for (uint32_t i = 0; i < request->m_DirectHeaderCount; ++i)
            {
                const char* current = request->m_DirectHeaders[i];
                uint32_t    length = strlen(current);
                if (length >= header_length && memcmp(current, header, header_length) == 0)
                {
                    if (length < buffer_length)
                    {
                        memcpy(buffer, current, length);
                        buffer[length] = 0;
                        return buffer;
                    }
                }
            }
            return 0;
        }

        if (!request->m_Headers || request->m_HeadersLength == 0)
        {
            return 0;
        }

        const char* current = (const char*)request->m_Headers;
        const char* headers_end = current + request->m_HeadersLength;
        while (current < headers_end)
        {
            const char* end = (const char*)memchr(current, '\n', headers_end - current);
            if (!end)
            {
                end = headers_end;
            }
            uint32_t length = end - current;
            if (length >= header_length && memcmp(current, header, header_length) == 0)
            {
                if (length < buffer_length)
                {
                    memcpy(buffer, current, length);
                    buffer[length] = 0;
                    return buffer;
                }
            }
            current = end + (end < headers_end ? 1 : 0);
        }
        return 0;
    }

    static void HandleRequest(Worker* worker, RequestContext* request)
    {
        dmURI::Parts  url;

        dmURI::Result ur = dmURI::Parse(request->m_Url, &url);
        if (ur != dmURI::RESULT_OK)
        {
            SendResponse(request, 0, 0, 0, 0, 0, request->m_Url, 0, 0, 0, 0, dmHttpClient::RESULT_INVAL);
            return;
        }
        if (url.m_Path[0] == '\0')
        {
            // NOTE: Default to / for empty path
            url.m_Path[0] = '/';
            url.m_Path[1] = '\0';
        }

        dmURI::Parts proxy_url;
        if (request->m_Proxy)
        {
            dmURI::Result pr = dmURI::Parse(request->m_Proxy, &proxy_url);
            if (pr != dmURI::RESULT_OK)
            {
                SendResponse(request, 0, 0, 0, 0, 0, request->m_Url, 0, 0, 0, 0, dmHttpClient::RESULT_INVAL);
                return;
            }
        }
        else
        {
            memset(&proxy_url, 0, sizeof(proxy_url));
        }

        if (worker->m_Client == 0 ||
            !dmURI::Compare(&url, &worker->m_CurrentURL) ||
            !dmURI::Compare(&proxy_url, &worker->m_CurrentProxyURL))
        {
            if (worker->m_Client)
            {
                dmHttpClient::Delete(worker->m_Client);
            }
            // New connection
            dmHttpClient::NewParams params;
            params.m_HttpContent = &HttpContent;
            params.m_HttpHeader = &HttpHeader;
            params.m_HttpSendContentLength = &HttpSendContentLength;
            params.m_HttpWrite = &HttpWrite;
            params.m_HttpWriteHeaders = &HttpWriteHeaders;
            params.m_Userdata = worker;
            params.m_HttpCache = worker->m_Service->m_HttpCache;
            params.m_RequestTimeout = request->m_Timeout;

            worker->m_Client = dmHttpClient::New(&params, &url, &worker->m_Canceled, &proxy_url);

            memcpy(&worker->m_CurrentURL, &url, sizeof(url));
            memcpy(&worker->m_CurrentProxyURL, &proxy_url, sizeof(proxy_url));
        }

        if (request->m_HttpRequest)
        {
            worker->m_Response.SetSize(0);
            worker->m_Headers.SetSize(0);
        }
        else
        {
            worker->m_Response.SetSize(0);
            worker->m_Response.SetCapacity(DEFAULT_RESPONSE_BUFFER_SIZE);
            worker->m_Headers.SetSize(0);
            worker->m_Headers.SetCapacity(DEFAULT_HEADER_BUFFER_SIZE);
        }
        worker->m_Filepath = request->m_Path;
        worker->m_RangeStart = 0;
        worker->m_RangeEnd = 0;
        worker->m_DocumentSize = 0;
        worker->m_BytesReceived = 0;
        worker->m_ReportProgress = false;

        if (request->m_ReportProgress)
        {
            worker->m_ReportProgress = request->m_ReportProgress;
        }

        if (worker->m_Client)
        {
            dmHttpClient::SetOptionInt(worker->m_Client, dmHttpClient::OPTION_REQUEST_TIMEOUT, request->m_Timeout);
            dmHttpClient::SetOptionInt(worker->m_Client, dmHttpClient::OPTION_REQUEST_IGNORE_CACHE, request->m_IgnoreCache);
            dmHttpClient::SetOptionInt(worker->m_Client, dmHttpClient::OPTION_REQUEST_CHUNKED_TRANSFER, request->m_ChunkedTransfer);

            char cache_key[dmURI::MAX_URI_LEN];
            dmHttpClient::GetURI(worker->m_Client, url.m_Path, cache_key, sizeof(cache_key));

            char        header_buffer[256];
            const char* range_header = FindHeader(worker, "Range:", header_buffer, sizeof(header_buffer));
            if (range_header)
            {
                // If we find a range header, let's use it to append to the cache key
                range_header += strlen("Range:");
                while (*range_header == ' ')
                    ++range_header;
                dmStrlCat(cache_key, "=", sizeof(cache_key));
                dmStrlCat(cache_key, range_header, sizeof(cache_key)); // "=bytes=%d-%d"
            }
            dmHttpClient::SetCacheKey(worker->m_Client, cache_key);

            dmHttpClient::Result r = dmHttpClient::Request(worker->m_Client, request->m_Method, url.m_Path);
            if (dmAtomicGet32(&worker->m_Canceled))
            {
                // Cancellation can occur in the final callback even if the transfer succeeded.
                r = dmHttpClient::RESULT_INVAL;
            }

            if (r == dmHttpClient::RESULT_OK || r == dmHttpClient::RESULT_NOT_200_OK)
            {
                SendResponse(request, worker->m_Status, worker->m_Headers.Begin(), worker->m_Headers.Size(), worker->m_Response.Begin(), worker->m_Response.Size(), request->m_Url, worker->m_Filepath, worker->m_RangeStart, worker->m_RangeEnd, worker->m_DocumentSize, r);
            }
            else
            {
                // TODO: Error codes to lua?
                if (!dmAtomicGet32(&worker->m_Canceled))
                {
                    dmLogError("HTTP request to '%s' failed (http result: %d  socket result: %d)", request->m_Url, r, GetLastSocketResult(worker->m_Client));
                }
                SendResponse(request, 0, worker->m_Headers.Begin(), worker->m_Headers.Size(), worker->m_Response.Begin(), worker->m_Response.Size(), request->m_Url, worker->m_Filepath, worker->m_RangeStart, worker->m_RangeEnd, worker->m_DocumentSize, r);
            }
        }
        else
        {
            // TODO: Error codes to lua?
            if (!dmAtomicGet32(&worker->m_Canceled))
            {
                dmLogError("Unable to create HTTP connection to '%s'. No route to host?", request->m_Url);
            }
            SendResponse(request, 0, worker->m_Headers.Begin(), worker->m_Headers.Size(), worker->m_Response.Begin(), worker->m_Response.Size(), request->m_Url, worker->m_Filepath, worker->m_RangeStart, worker->m_RangeEnd, worker->m_DocumentSize, dmHttpClient::RESULT_SOCKET_ERROR);
        }
    }

    static void InitRequestContext(RequestContext* context, Request* request)
    {
        memset(context, 0, sizeof(*context));

        context->m_ServiceRequest = request;
        context->m_Method = request->m_Method ? request->m_Method : "GET";
        context->m_Url = request->m_Url;
        context->m_Headers = request->m_Headers;
        context->m_HeadersLength = request->m_HeadersLength;
        context->m_Body = request->m_Body;
        context->m_BodyLength = request->m_BodyLength;
        context->m_Path = request->m_Path;
        context->m_Proxy = request->m_Proxy;
        context->m_Timeout = request->m_Timeout;
        context->m_IgnoreCache = request->m_IgnoreCache;
        context->m_ChunkedTransfer = request->m_ChunkedTransfer;
        context->m_ReportProgress = request->m_ReportProgress;
        context->m_UserData = request->m_UserData;
    }

    static void InitRequestContext(RequestContext* context, HttpRequest* request)
    {
        memset(context, 0, sizeof(*context));

        context->m_HttpRequest = request;
        context->m_Method = request->m_Method ? request->m_Method : "GET";
        context->m_Url = request->m_URL;
        context->m_DirectHeaders = request->m_Headers;
        context->m_DirectHeaderCount = request->m_HeaderCount;
        context->m_Body = request->m_Body;
        context->m_BodyLength = request->m_BodyLength;
        context->m_Path = request->m_Path;
        context->m_Proxy = request->m_Proxy;
        context->m_Timeout = request->m_Timeout;
        context->m_IgnoreCache = request->m_IgnoreCache != 0;
        context->m_ChunkedTransfer = request->m_ChunkedTransfer != 0;
        context->m_ReportProgress = request->m_ReportProgress != 0;
        context->m_UserData = request->m_UserData;
    }

    dmMutex::HMutex GetRequestMutex(HttpService* service)
    {
        return service->m_RequestMutex;
    }

    // Response callbacks can skip copying the body if shutdown has already started.
    bool IsStopping(HttpService* service)
    {
        return dmAtomicLoadAcquire32(&service->m_Stopping) != 0;
    }

    // Claim a reusable client and publish its request under the same lock as CancelRequest.
    static Worker* AcquireWorker(HttpService* service, RequestContext* request)
    {
        DM_MUTEX_SCOPED_LOCK(service->m_RequestMutex);
        if (IsStopping(service) || (request->m_HttpRequest && dmAtomicGet32(&request->m_HttpRequest->m_CancelFlag)))
        {
            return 0;
        }

        for (uint32_t i = 0; i < service->m_WorkerCount; ++i)
        {
            Worker* worker = &service->m_Workers[i];
            if (!worker->m_Request)
            {
                worker->m_Request = request;
                dmAtomicStore32(&worker->m_Canceled, 0);
                return worker;
            }
        }

        assert(false); // There is one client per worker or one for the calling thread.
        return 0;
    }

    static void ProcessRequest(HttpService* service, RequestContext* request)
    {
        Worker* worker = AcquireWorker(service, request);
        if (worker)
        {
            HandleRequest(worker, request);
        }
        else
        {
            SendResponse(request, 0, 0, 0, 0, 0, request->m_Url, 0, 0, 0, 0, dmHttpClient::RESULT_INVAL);
        }

        Request* service_request = request->m_ServiceRequest;
        if (service_request && service_request->m_DestroyCallback)
        {
            service_request->m_DestroyCallback(service_request, service_request->m_UserData);
        }

        bool flush = false;
        {
            DM_MUTEX_SCOPED_LOCK(service->m_RequestMutex);
            if (worker)
            {
                worker->m_Request = 0;
            }

            if (service->m_HttpCache && !IsStopping(service))
            {
                uint64_t now = dmTime::GetMonotonicTime();
                if (now >= service->m_NextCacheFlush)
                {
                    service->m_NextCacheFlush = now + CACHE_FLUSH_PERIOD;
                    flush = true;
                }
            }

            --service->m_RequestCount;
            if (!service->m_RequestCount && IsStopping(service))
            {
                dmConditionVariable::Signal(service->m_RequestsDone);
            }
        }
        if (flush)
        {
            dmHttpCache::Flush(service->m_HttpCache);
        }
    }

    static int32_t ProcessHttpRequest(HJobContext, HJob, void* context, void* data)
    {
        RequestContext request;
        InitRequestContext(&request, (HttpRequest*)data);
        ProcessRequest((HttpService*)context, &request);
        return 0;
    }

    static int32_t ProcessServiceRequest(HJobContext, HJob, void* context, void* data)
    {
        RequestContext request;
        InitRequestContext(&request, (Request*)data);
        ProcessRequest((HttpService*)context, &request);
        return 0;
    }

    HHttpService New(const Params* params)
    {
        HttpService* service = new HttpService;
        if (!service || !service->m_RequestMutex || !service->m_RequestsDone)
        {
            delete service;
            return 0;
        }

        service->m_HttpCache = params->m_HttpCache;
        service->m_NextCacheFlush = dmTime::GetMonotonicTime() + CACHE_FLUSH_PERIOD;
        service->m_ReportProgressCallback = params->m_ReportProgressCallback;

        // Blocking transfers must not occupy the engine's shared job workers.
        JobSystemCreateParams jobs = {};
        jobs.m_ThreadNamePrefix = "http";
        jobs.m_ThreadCount = params->m_ThreadCount ? params->m_ThreadCount : 1;
#if defined(__NX__)
        jobs.m_ThreadCount = dmMath::Min((uint32_t)jobs.m_ThreadCount, 2U);
#endif
        service->m_Jobs = JobSystemCreate(&jobs);
        if (!service->m_Jobs)
        {
            delete service;
            return 0;
        }

        service->m_WorkerCount = dmMath::Max(JobSystemGetWorkerCount(service->m_Jobs), 1U);
        service->m_Workers = new Worker[service->m_WorkerCount]();
        for (uint32_t i = 0; i < service->m_WorkerCount; ++i)
        {
            service->m_Workers[i].m_Service = service;
        }

        return service;
    }

    // Called with m_RequestMutex held. HTTP callbacks run in the job itself,
    // so threaded services need no main-thread completion dispatch.
    static HttpResult QueueRequest(HttpService* service, FJobProcess process, void* request)
    {
        if (IsStopping(service))
        {
            return HTTP_RESULT_IO_ERROR;
        }

        Job job = { process, 0, service, request };
        if (JobSystemGetWorkerCount(service->m_Jobs))
        {
            HJob handle = JobSystemCreateJob(service->m_Jobs, &job);
            if (!handle || JobSystemPushJob(service->m_Jobs, handle) != JOBSYSTEM_RESULT_OK)
            {
                return HTTP_RESULT_IO_ERROR;
            }
        }
        else
        {
            if (service->m_PendingRequests.Full())
            {
                service->m_PendingRequests.OffsetCapacity(16);
            }

            service->m_PendingRequests.Push(job);
        }

        ++service->m_RequestCount;
        return HTTP_RESULT_OK;
    }

    static HttpRequestHandle MakeRequestHandle(uint32_t index, uint16_t generation)
    {
        return (HttpRequestHandle)(((uint32_t)generation << REQUEST_HANDLE_GENERATION_SHIFT) | (index + 1));
    }

    static bool DecodeRequestHandle(HttpRequestHandle handle, uint32_t* index, uint16_t* generation)
    {
        if (handle == HTTP_REQUEST_HANDLE_INVALID)
        {
            return false;
        }

        uint32_t decoded_index = handle & REQUEST_HANDLE_INDEX_MASK;
        uint16_t decoded_generation = (uint16_t)(handle >> REQUEST_HANDLE_GENERATION_SHIFT);
        if (decoded_index == 0 || decoded_generation == 0)
        {
            return false;
        }

        *index = decoded_index - 1;
        *generation = decoded_generation;
        return true;
    }

    static uint16_t NextRequestGeneration(HHttpService service)
    {
        uint16_t generation = service->m_NextRequestGeneration++;
        if (service->m_NextRequestGeneration == 0)
        {
            service->m_NextRequestGeneration = 1;
        }
        return generation;
    }

    // Called with m_RequestMutex held through submission to the job queue.
    static HttpResult RegisterRequest(HHttpService service, HttpRequest* request, HttpRequestHandle* request_handle)
    {
        if (!service || !request || !request_handle || !service->m_RequestMutex)
        {
            return HTTP_RESULT_INVAL;
        }

        *request_handle = HTTP_REQUEST_HANDLE_INVALID;

        uint16_t generation = NextRequestGeneration(service);

        uint32_t index = 0;
        bool     found = false;
        for (uint32_t i = 0; i < service->m_RequestSlotCount; ++i)
        {
            if (service->m_RequestSlots[i].m_Request == 0)
            {
                index = i;
                found = true;
                break;
            }
        }

        if (!found)
        {
            index = service->m_RequestSlotCount;
            if (index >= REQUEST_HANDLE_MAX_SLOT_COUNT)
            {
                return HTTP_RESULT_INVAL;
            }

            if (service->m_RequestSlotCount == service->m_RequestSlotCapacity)
            {
                uint32_t         old_capacity = service->m_RequestSlotCapacity;
                uint32_t         capacity = old_capacity == 0 ? 8 : old_capacity * 2;
                HttpRequestSlot* slots = (HttpRequestSlot*)realloc(service->m_RequestSlots, sizeof(HttpRequestSlot) * capacity);
                if (!slots)
                {
                    return HTTP_RESULT_IO_ERROR;
                }

                service->m_RequestSlots = slots;
                service->m_RequestSlotCapacity = capacity;

                for (uint32_t i = old_capacity; i < capacity; ++i)
                {
                    service->m_RequestSlots[i].m_Request = 0;
                    service->m_RequestSlots[i].m_Generation = 0;
                }
            }

            service->m_RequestSlotCount++;
        }

        HttpRequestHandle handle = MakeRequestHandle(index, generation);

        service->m_RequestSlots[index].m_Request = request;
        service->m_RequestSlots[index].m_Generation = generation;
        request->m_Owner = service;
        request->m_Handle = handle;
        *request_handle = handle;

        return HTTP_RESULT_OK;
    }

    void UnregisterRequest(HttpRequest* request)
    {
        HHttpService service = request ? request->m_Owner : 0;
        if (!service || !service->m_RequestMutex)
        {
            return;
        }

        DM_MUTEX_SCOPED_LOCK(service->m_RequestMutex);

        uint32_t index;
        uint16_t generation;
        if (DecodeRequestHandle(request->m_Handle, &index, &generation) && index < service->m_RequestSlotCount)
        {
            HttpRequestSlot* slot = &service->m_RequestSlots[index];
            if (slot->m_Request == request && slot->m_Generation == generation)
            {
                slot->m_Request = 0;
            }
        }

        request->m_Owner = 0;
        request->m_Handle = HTTP_REQUEST_HANDLE_INVALID;
    }

    static HttpResult CancelRequestInternal(HHttpService http_service, HttpRequest* request)
    {
        if (!http_service || !request || request->m_Service != http_service)
        {
            return HTTP_RESULT_INVAL;
        }

        dmAtomicStore32(&request->m_CancelFlag, 1);
        for (uint32_t i = 0; i < http_service->m_WorkerCount; ++i)
        {
            Worker* worker = &http_service->m_Workers[i];
            if (worker->m_Request && worker->m_Request->m_HttpRequest == request)
            {
                dmAtomicStore32(&worker->m_Canceled, 1);
            }
        }

        return HTTP_RESULT_OK;
    }

    HttpResult PushRequest(HHttpService http_service, Request* request)
    {
        if (!http_service || !request || !request->m_Url)
        {
            return HTTP_RESULT_INVAL;
        }

        DM_MUTEX_SCOPED_LOCK(http_service->m_RequestMutex);
        return QueueRequest(http_service, ProcessServiceRequest, request);
    }

    HttpResult PushRequest(HHttpService http_service, HttpRequest* request, HttpRequestHandle* request_handle)
    {
        if (request_handle)
        {
            *request_handle = HTTP_REQUEST_HANDLE_INVALID;
        }

        if (!http_service || !request || !request_handle || !request->m_URL || request->m_State != HTTP_REQUEST_STATE_CREATED || request->m_Service != 0)
        {
            return HTTP_RESULT_INVAL;
        }

        DM_MUTEX_SCOPED_LOCK(http_service->m_RequestMutex);
        HttpResult result = RegisterRequest(http_service, request, request_handle);
        if (result != HTTP_RESULT_OK)
        {
            return result;
        }

        request->m_Service = http_service;
        request->m_State = HTTP_REQUEST_STATE_QUEUED;

        result = QueueRequest(http_service, ProcessHttpRequest, request);
        if (result != HTTP_RESULT_OK)
        {
            request->m_Service = 0;
            request->m_State = HTTP_REQUEST_STATE_CREATED;
            UnregisterRequest(request);
            *request_handle = HTTP_REQUEST_HANDLE_INVALID;
        }

        return result;
    }

    HttpResult CancelRequest(HHttpService http_service, HttpRequestHandle request_handle)
    {
        uint32_t index;
        uint16_t generation;
        if (!http_service || !DecodeRequestHandle(request_handle, &index, &generation) || !http_service->m_RequestMutex)
        {
            return HTTP_RESULT_INVAL;
        }

        DM_MUTEX_SCOPED_LOCK(http_service->m_RequestMutex);

        HttpResult result = HTTP_RESULT_INVAL;
        if (index < http_service->m_RequestSlotCount)
        {
            HttpRequestSlot* slot = &http_service->m_RequestSlots[index];
            if (slot->m_Request && slot->m_Generation == generation)
            {
                result = CancelRequestInternal(http_service, slot->m_Request);
            }
        }

        return result;
    }

    void Delete(HHttpService http_service)
    {
        HttpStopServiceInternal(http_service);
        bool threaded = JobSystemGetWorkerCount(http_service->m_Jobs) != 0;
        {
            DM_MUTEX_SCOPED_LOCK(http_service->m_RequestMutex);
            // JobSystemDestroy discards queued jobs. Complete canceled requests first
            // so their callbacks can release the caller's data.
            while (threaded && http_service->m_RequestCount)
            {
                dmConditionVariable::Wait(http_service->m_RequestsDone, http_service->m_RequestMutex);
            }
        }

        if (!threaded)
        {
            while (http_service->m_RequestCount)
            {
                HttpUpdateServiceInternal(http_service);
            }
        }

        // GetHostByNameT detaches canceled lookups, so joining the HTTP workers
        // does not wait for a stalled getaddrinfo call.
        JobSystemDestroy(http_service->m_Jobs);
        for (uint32_t i = 0; i < http_service->m_WorkerCount; ++i)
        {
            Worker* worker = &http_service->m_Workers[i];
            if (worker->m_Client)
            {
                dmHttpClient::Delete(worker->m_Client);
            }
        }

        delete[] http_service->m_Workers;
        delete http_service;
    }

} // namespace dmHttpService

void HttpStopServiceInternal(HttpService* service)
{
    DM_MUTEX_SCOPED_LOCK(service->m_RequestMutex);
    dmAtomicStoreRelease32(&service->m_Stopping, 1);
    for (uint32_t i = 0; i < service->m_RequestSlotCount; ++i)
    {
        HttpRequest* request = service->m_RequestSlots[i].m_Request;
        if (request)
        {
            // Client creation can be canceled before a worker has an HTTP client.
            dmAtomicStore32(&request->m_CancelFlag, 1);
        }
    }

    for (uint32_t i = 0; i < service->m_WorkerCount; ++i)
    {
        dmAtomicStore32(&service->m_Workers[i].m_Canceled, 1);
    }
}
