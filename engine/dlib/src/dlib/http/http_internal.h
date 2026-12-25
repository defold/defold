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

#ifndef DM_HTTP_INTERNAL_H
#define DM_HTTP_INTERNAL_H

#include <stdint.h>

#include <dmsdk/dlib/http.h>

#ifdef __cplusplus
#include <dlib/array.h>
#include <dlib/mutex.h>

namespace dmHttpService
{
    bool AppendResponseBuffer(dmArray<char>& buffer, const void* data, uint32_t data_size, int32_t content_length = -1);
    // Hold this mutex across the last IsStopping check and the message post.
    dmMutex::HMutex GetRequestMutex(HttpService* service);
    bool IsStopping(HttpService* service);
}

extern "C"
{
#endif

    HttpResult HttpNewServiceInternal(uint32_t max_concurrent_requests, HttpService** service);
    HttpResult HttpNewServiceWithCacheInternal(uint32_t max_concurrent_requests, void* http_cache, HttpService** service);
    // Process one queued request on the calling thread when the service has no workers.
    void       HttpUpdateServiceInternal(HttpService* service);
    // Cancel transfers and stop accepting work before engine teardown closes the connections.
    void       HttpStopServiceInternal(HttpService* service);
    void       HttpDeleteServiceInternal(HttpService* service);

#ifdef __cplusplus
}
#endif

#endif // DM_HTTP_INTERNAL_H
