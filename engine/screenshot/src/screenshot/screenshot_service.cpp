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

#include "screenshot.h"
#include "screenshot_service.h"
#include "screenshot_service_openapi.h"

#include <dlib/array.h>
#include <dlib/atomic.h>
#include <dlib/dstrings.h>
#include <dlib/json.hpp>
#include <dlib/log.h>
#include <dlib/math.h>
#include <dlib/memprofile.h>
#include <dlib/sys.h>
#include <dlib/time.h>
#include <dlib/webserver.h>
#include <dmsdk/dlib/context_registry.h>
#include <dmsdk/engine/engine_event.hpp>
#include <extension.hpp>
#include <gamesys/resources/res_render_target.h>
#include <resource/resource.h>
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if defined(_WIN32)
#include <process.h>
#else
#include <unistd.h>
#endif

namespace dmScreenshot
{
    struct File
    {
        CaptureResult  m_Capture;
        uint32_t       m_Id;
        uint32_t       m_AcceptedFrame;
        bool           m_Pending;
        bool           m_Raw;
        int32_atomic_t m_References;
        char           m_Path[MAX_PATH_SIZE];
    };

    struct Download
    {
        FILE*    m_Stream;
        File*    m_File;
        uint32_t m_Offset;
    };

    static dmArray<File*> g_Files;
    static dmWebServer::HServer g_Server;
    static char g_Instance[96];
    static char g_Directory[MAX_PATH_SIZE];
    static uint32_t g_Sequence;
    static uint32_t g_Generation;
    static HContextRegistry g_Registry;
    static int32_atomic_t g_RetainedBytes;
    static const uint32_t MAX_RETAINED_BYTES = 256u * 1024u * 1024u;

    static void ReleaseFile(File* file)
    {
        if (dmAtomicDecrement32(&file->m_References) == 1)
        {
            if (file->m_Capture.m_Bytes)
            {
                free(file->m_Capture.m_Bytes);
                dmAtomicSub32(&g_RetainedBytes, file->m_Capture.m_Size);
            }

            if (file->m_Path[0])
            {
                remove(file->m_Path);
            }

            delete file;
        }
    }

    static void CloseDownload(void* arg)
    {
        Download* download = (Download*)arg;
        if (download->m_Stream)
        {
            fclose(download->m_Stream);
        }

        ReleaseFile(download->m_File);
        delete download;
    }

    static uint32_t ReadDownload(void* arg, void* buffer, uint32_t size)
    {
        Download* download = (Download*)arg;
        if (download->m_Stream)
        {
            return (uint32_t)fread(buffer, 1, size, download->m_Stream);
        }

        size = dmMath::Min(size, download->m_File->m_Capture.m_Size - download->m_Offset);
        memcpy(buffer, download->m_File->m_Capture.m_Bytes + download->m_Offset, size);
        download->m_Offset += size;
        return size;
    }

    static void SendJson(dmWebServer::Request* request, int status, const char* body, const char* header, const char* value)
    {
        dmWebServer::SetStatusCode(request, status);
        if (header)
        {
            dmWebServer::SendAttribute(request, header, value);
        }

        dmWebServer::SendAttribute(request, "Content-Type", "application/json");
        dmWebServer::SendAttribute(request, "Cache-Control", "no-store");
        dmWebServer::Send(request, body, (uint32_t)strlen(body));
    }

    // Both strings are engine-defined literals, never request or filesystem data.
    static void Error(dmWebServer::Request* request, int status, const char* code, const char* message, const char* allow)
    {
        char body[512];
        dmSnPrintf(body, sizeof(body), "{\"error\":{\"code\":\"%s\",\"message\":\"%s\"}}", code, message);
        SendJson(request, status, body, allow ? "Allow" : 0, allow);
    }

    static void OnCaptureComplete(void* arg, CaptureResult& result)
    {
        File* file = (File*)arg;
        file->m_Capture = result;
        file->m_Capture.m_Path = file->m_Raw ? 0 : file->m_Path;
        file->m_Capture.m_Bytes = 0;
        if (file->m_Raw && result.m_Result == RESULT_OK)
        {
            if (result.m_Size <= MAX_RETAINED_BYTES - dmAtomicGet32(&g_RetainedBytes))
            {
                file->m_Capture.m_Bytes = result.m_Bytes;
                result.m_Bytes = 0;
                dmAtomicAdd32(&g_RetainedBytes, result.m_Size);
            }
            else
            {
                file->m_Capture.m_Result = RESULT_OUT_OF_MEMORY;
            }
        }

        file->m_Pending = false;
    }

    static void SendStatus(dmWebServer::Request* request, const File* file, int status)
    {
        const char* state = "pending";
        char details[512] = "";
        if (!file->m_Pending)
        {
            const CaptureResult& result = file->m_Capture;
            if (result.m_Result == RESULT_OK)
            {
                state = "complete";
                dmSnPrintf(details, sizeof(details), ",\"engine_frame\":%u,\"width\":%u,\"height\":%u,\"file\":{\"url\":\"/screenshot/files/%u\",\"size\":%u,\"sha256\":\"%s\"}",
                           result.m_EngineFrame, result.m_Width, result.m_Height, file->m_Id, result.m_Size, result.m_Sha256);
            }
            else
            {
                state = "failed";
                dmSnPrintf(details, sizeof(details), ",\"engine_frame\":%u,\"error\":\"%s\"", result.m_EngineFrame, GetResultString(result.m_Result));
            }
        }

        char url[64];
        dmSnPrintf(url, sizeof(url), "/screenshot/status/%u", file->m_Id);
        char body[1024];
        dmSnPrintf(body, sizeof(body), "{\"instance_id\":\"%s\",\"capture_id\":%u,\"accepted_frame\":%u,\"status_url\":\"%s\",\"state\":\"%s\",\"format\":\"%s\"%s}",
                   g_Instance, file->m_Id, file->m_AcceptedFrame, url, state, file->m_Raw ? "rgba8" : "png", details);
        SendJson(request, status, body, status == 202 ? "Location" : 0, url);
    }

    static Output GetCaptureOutput(bool raw)
    {
        return raw ? OUTPUT_RGBA_BYTES : OUTPUT_PNG_FILE;
    }

    static void StartCapture(dmWebServer::Request* request, CaptureParams& params, bool raw)
    {
        if (g_Files.Size() >= 128 || g_Sequence == UINT32_MAX)
        {
            Error(request, 507, "storage_full", "Screenshot storage is full", 0);
            return;
        }

        File* file = new File();
        file->m_Id = g_Sequence + 1;
        file->m_Raw = raw;
        if (!raw)
        {
            if (!g_Directory[0] && dmSys::GetApplicationSavePath("defold-screenshots", g_Directory, sizeof(g_Directory)) != dmSys::RESULT_OK)
            {
                g_Directory[0] = 0;
                delete file;
                Error(request, 500, "storage_unavailable", "Failed to create screenshot storage", 0);
                return;
            }

            int written = dmSnPrintf(file->m_Path, sizeof(file->m_Path), "%s/%s-%u.png", g_Directory, g_Instance, file->m_Id);
            if (written < 0 || (size_t)written >= sizeof(file->m_Path))
            {
                delete file;
                Error(request, 500, "storage_unavailable", "Screenshot storage path is too long", 0);
                return;
            }

            params.m_Path = file->m_Path;
        }

        params.m_Output = GetCaptureOutput(raw);
        params.m_ComputeHash = true;
        Result result = Capture(params, OnCaptureComplete, file);
        if (result != RESULT_OK)
        {
            delete file;
            if (result == RESULT_BUSY)
            {
                Error(request, 409, "screenshot_pending", GetResultString(result), 0);
            }
            else if (result == RESULT_FRAME_PASSED)
            {
                Error(request, 409, "frame_passed", GetResultString(result), 0);
            }
            else if (result == RESULT_INVALID_TARGET)
            {
                Error(request, 404, "target_not_found", GetResultString(result), 0);
            }
            else
            {
                Error(request, 501, "screenshot_unsupported", GetResultString(result), 0);
            }

            return;
        }

        g_Sequence = file->m_Id;
        file->m_AcceptedFrame = GetCompletedFrameCount();
        file->m_Pending = true;
        file->m_References = 1;
        if (g_Files.Full())
        {
            g_Files.OffsetCapacity(8);
        }

        g_Files.Push(file);
        SendStatus(request, file, 202);
    }

    static bool IsJsonContentType(const char* value)
    {
        if (!value)
        {
            return false;
        }

        value += strspn(value, " \t");
        for (const char* expected = "application/json"; *expected; ++expected, ++value)
        {
            if (tolower((unsigned char)*value) != *expected)
            {
                return false;
            }
        }

        value += strspn(value, " \t");
        return *value == 0 || *value == ';';
    }

    static void CaptureRequest(dmWebServer::Request* request)
    {
        CaptureParams params = {};
        params.m_ResolutionMultiplier = 1.0;
        bool raw = false;
        if (request->m_ContentLength)
        {
            char body[1024];
            if (request->m_ContentLength >= sizeof(body))
            {
                dmWebServer::CloseConnection(request);
                Error(request, 413, "body_too_large", "Screenshot request is too large", 0);
                return;
            }

            if (!IsJsonContentType(dmWebServer::GetHeader(request, "Content-Type")))
            {
                dmWebServer::CloseConnection(request);
                Error(request, 415, "unsupported_media_type", "Use application/json", 0);
                return;
            }

            dmWebServer::Result received = dmWebServer::ReceiveBuffered(request, body, sizeof(body));
            if (received == dmWebServer::RESULT_TRY_AGAIN)
            {
                return;
            }

            if (received != dmWebServer::RESULT_OK)
            {
                dmWebServer::CloseConnection(request);
                Error(request, 400, "invalid_body", "Failed to receive the request", 0);
                return;
            }

            dmJson::Document json(8);
            if (memchr(body, 0, request->m_ContentLength) ||
                !json.Parse(body, request->m_ContentLength, 0, dmJson::PARSE_DECODE_VALUES) || json.Get(0).m_Type != dmJson::TYPE_OBJECT)
            {
                Error(request, 400, "invalid_options", "Expected a JSON object", 0);
                return;
            }

            int delay = json.Field(0, "after_frames");
            int frame = json.Field(0, "frame");
            int format = json.Field(0, "format");
            int target = json.Field(0, "render_target");
            int multiplier = json.Field(0, "resolution_multiplier");
            uint32_t fields = (delay >= 0) + (frame >= 0) + (format >= 0) + (target >= 0) + (multiplier >= 0);
            if (json.Get(0).m_Container.m_Count != fields ||
                (delay >= 0 && (!json.UnsignedInteger(delay, &params.m_AfterFrames) || params.m_AfterFrames > MAX_AFTER_FRAMES)))
            {
                Error(request, 400, "invalid_options", "Invalid screenshot options or frame delay", 0);
                return;
            }

            if (frame >= 0 && delay >= 0)
            {
                Error(request, 400, "invalid_options", "Cannot combine frame and after_frames", 0);
                return;
            }

            if (frame >= 0 && (!json.UnsignedInteger(frame, &params.m_Frame) || !params.m_Frame))
            {
                Error(request, 400, "invalid_options", "Expected frame to be an integer from 1 to 4294967295", 0);
                return;
            }

            if (multiplier >= 0)
            {
                const dmJson::Node& value = json.Get(multiplier);
                if (value.m_Type != dmJson::TYPE_NUMBER || !IsValidResolutionMultiplier(value.m_Number))
                {
                    Error(request, 400, "invalid_options", "Expected resolution_multiplier to be a number from 0.01 to 1.0", 0);
                    return;
                }

                params.m_ResolutionMultiplier = value.m_Number;
            }

            if (format >= 0)
            {
                const char* value = json.String(format, "");
                raw = !strcmp(value, "rgba8");
                if (!raw && strcmp(value, "png"))
                {
                    Error(request, 400, "invalid_options", "Expected format png or rgba8", 0);
                    return;
                }
            }

            if (target >= 0)
            {
                const char* path = json.String(target, "");
                if (path[0] != '/' || !path[1])
                {
                    Error(request, 400, "invalid_options", "Expected an absolute render target resource path", 0);
                    return;
                }

                HResourceFactory factory = g_Registry ? (HResourceFactory)ContextRegistryGet(g_Registry, RESOURCE_FACTORY_CONTEXT_NAME) : 0;
                HResourceDescriptor descriptor;
                dmhash_t extension = dmHashString64("render_targetc");
                if (!factory || dmResource::GetDescriptorWithExt(factory, dmHashString64(path), &extension, 1, &descriptor) != dmResource::RESULT_OK)
                {
                    Error(request, 404, "target_not_found", "Render target resource is not loaded", 0);
                    return;
                }

                params.m_RenderTarget = ((dmGameSystem::RenderTargetResource*)ResourceDescriptorGetResource(descriptor))->m_RenderTarget;
                if (!params.m_RenderTarget)
                {
                    Error(request, 404, "target_not_found", "Render target resource has no graphics handle", 0);
                    return;
                }
            }
        }

        StartCapture(request, params, raw);
    }

    static void FileRequest(dmWebServer::Request* request, uint32_t index, bool deleting)
    {
        File* file = g_Files[index];
        if (file->m_Pending && (!deleting || !CancelPendingCapture(GetCaptureOutput(file->m_Raw), file)))
        {
            Error(request, 409, "file_pending", "The screenshot is pending", 0);
            return;
        }

        if (deleting)
        {
            g_Files.EraseSwap(index);
            ReleaseFile(file);
            dmWebServer::SetStatusCode(request, 204);
            return;
        }

        if (file->m_Capture.m_Result != RESULT_OK)
        {
            Error(request, 409, "capture_failed", GetResultString(file->m_Capture.m_Result), 0);
            return;
        }

        Download* download = new Download();
        if (!file->m_Raw)
        {
            download->m_Stream = fopen(file->m_Path, "rb");
            if (!download->m_Stream)
            {
                delete download;
                Error(request, 500, "file_unavailable", "Failed to open the screenshot", 0);
                return;
            }
        }

        download->m_File = file;
        dmAtomicIncrement32(&file->m_References);
        dmWebServer::SendAttribute(request, "Content-Type", file->m_Raw ? "application/octet-stream" : "image/png");
        char etag[sizeof(file->m_Capture.m_Sha256) + 2];
        dmSnPrintf(etag, sizeof(etag), "\"%s\"", file->m_Capture.m_Sha256);
        dmWebServer::SendAttribute(request, "ETag", etag);
        if (dmWebServer::SendStream(request, file->m_Capture.m_Size, ReadDownload, CloseDownload, download) != dmWebServer::RESULT_OK)
        {
            CloseDownload(download);
        }
    }

    static void Handler(void*, dmWebServer::Request* request)
    {
        DM_MEMORY_SCOPE("Extension/Screenshot");
        const char* path = request->m_Resource;
        bool capabilities = !strcmp(path, "/screenshot/capabilities");
        bool capture = !strcmp(path, "/screenshot/capture");
        bool status = !strncmp(path, "/screenshot/status/", sizeof("/screenshot/status/") - 1);
        bool file = !strncmp(path, "/screenshot/files/", sizeof("/screenshot/files/") - 1);
        bool deleting = file && !strcmp(request->m_Method, "DELETE");
        if (strchr(path, '?') || !(capabilities || capture || status || file))
        {
            dmWebServer::CloseConnection(request);
            Error(request, 404, "not_found", "Unknown screenshot route", 0);
            return;
        }

        if (!deleting && strcmp(request->m_Method, capture ? "POST" : "GET"))
        {
            dmWebServer::CloseConnection(request);
            const char* allow = capture ? "POST" : file ? "GET, DELETE" : "GET";
            Error(request, 405, "method_not_allowed", "Unsupported method for this route", allow);
            return;
        }

        if (!capture && request->m_ContentLength)
        {
            dmWebServer::CloseConnection(request);
            Error(request, 400, "unexpected_body", "This route does not accept a request body", 0);
            return;
        }

        const char* instance = dmWebServer::GetHeader(request, "X-Screenshot-Instance");
        if ((capture || deleting) && (!instance || !instance[0]))
        {
            dmWebServer::CloseConnection(request);
            Error(request, 400, "missing_instance", "Send X-Screenshot-Instance from /screenshot/capabilities", 0);
            return;
        }

        if (!capabilities && instance && strcmp(instance, g_Instance))
        {
            dmWebServer::CloseConnection(request);
            Error(request, 410, "stale_instance", "The screenshot service has restarted", 0);
            return;
        }

        if (capabilities)
        {
            char body[320];
            dmSnPrintf(body, sizeof(body), "{\"version\":1,\"instance_id\":\"%s\",\"supported\":%s,\"format\":\"png\",\"formats\":[\"png\",\"rgba8\"],"
                       "\"min_resolution_multiplier\":0.01,\"max_resolution_multiplier\":1.0,\"max_after_frames\":%u}",
                       g_Instance, IsBackbufferReadbackSupported() ? "true" : "false", MAX_AFTER_FRAMES);
            SendJson(request, 200, body, 0, 0);
            return;
        }

        // HTTP keeps running when throttling or minimization skips extension updates.
        // Check for missed frames and deleted targets without dispatching Lua callbacks.
        Update(OnCaptureComplete);
        if (capture)
        {
            CaptureRequest(request);
            return;
        }

        const char* id = strrchr(path, '/') + 1;
        if (id != path + (status ? sizeof("/screenshot/status/") - 1 : sizeof("/screenshot/files/") - 1) || *id < '1' || *id > '9')
        {
            Error(request, 404, "not_found", "Invalid screenshot ID", 0);
            return;
        }

        char* end;
        uint64_t number = strtoull(id, &end, 10);
        for (uint32_t i = 0; !*end && i < g_Files.Size(); ++i)
        {
            if (g_Files[i]->m_Id == number)
            {
                if (status)
                {
                    SendStatus(request, g_Files[i], 200);
                }
                else
                {
                    FileRequest(request, i, deleting);
                }

                return;
            }
        }

        Error(request, 410, "stale_capture", "The screenshot is no longer retained", 0);
    }

    bool RegisterService(dmWebServer::HServer server, const char* directory)
    {
        if (g_Server)
        {
            return server == g_Server;
        }

        if (!server || (directory && strlen(directory) >= sizeof(g_Directory)))
        {
            return false;
        }

        dmWebServer::HandlerParams handler = {};
        handler.m_Handler = Handler;
        if (dmWebServer::AddHandler(server, "/screenshot", &handler, SCREENSHOT_OPENAPI) != dmWebServer::RESULT_OK)
        {
            return false;
        }

#if defined(_WIN32)
        uint32_t pid = (uint32_t)_getpid();
#else
        uint32_t pid = (uint32_t)getpid();
#endif
        dmSnPrintf(g_Instance, sizeof(g_Instance), "%llx-%llx-%x-%x", (unsigned long long)dmTime::GetTime(),
                   (unsigned long long)dmTime::GetMonotonicTime(), pid, ++g_Generation);
        dmStrlCpy(g_Directory, directory ? directory : "", sizeof(g_Directory));
        g_Server = server;
        return true;
    }

    static dmExtension::Result AppInitialize(dmExtension::AppParams* params)
    {
        g_Registry = dmExtension::AppParamsGetContextRegistry(params);
        dmWebServer::HServer server = g_Registry ? (dmWebServer::HServer)ContextRegistryGet(g_Registry, WEBSERVER_CONTEXT_NAME) : 0;
        if (server && !RegisterService(server, 0))
        {
            dmLogError("Failed to register the screenshot service");
        }

        return dmExtension::RESULT_OK;
    }

    static void FinalizeService()
    {
        g_Registry = 0;
        if (g_Server)
        {
            dmWebServer::RemoveHandler(g_Server, "/screenshot");
            Finalize();
            for (uint32_t i = 0; i < g_Files.Size(); ++i)
            {
                ReleaseFile(g_Files[i]);
            }

            g_Files.SetSize(0);
            g_Files.SetCapacity(0);
            g_Server = 0;
            g_Directory[0] = 0;
            g_Sequence = 0;
        }
    }

    static void OnEvent(dmExtension::Params*, dmhash_t id, const void* data, uint32_t size)
    {
        if (id == dmEngine::EVENT_STATE && data && size == sizeof(dmEngine::StateEvent) &&
            ((const dmEngine::StateEvent*)data)->m_State == dmEngine::STATE_DELETE_BEGIN)
        {
            FinalizeService();
        }
    }

    static dmExtension::Result OnFinalize(dmExtension::Params*)
    {
        FinalizeService();
        return dmExtension::RESULT_OK;
    }

    static dmExtension::Result AppFinalize(dmExtension::AppParams*)
    {
        FinalizeService();
        return dmExtension::RESULT_OK;
    }

}

static dmExtension::Result RegisterExtension(dmExtension::HExtension extension)
{
    dmExtension::SetAppInitializeFn(extension, dmScreenshot::AppInitialize);
    dmExtension::SetAppFinalizeFn(extension, dmScreenshot::AppFinalize);
    dmExtension::SetFinalizeFn(extension, dmScreenshot::OnFinalize);
    dmExtension::SetEventFn(extension, dmScreenshot::OnEvent);
    return dmExtension::RESULT_OK;
}

DM_DECLARE_SCOPED_EXTENSION(ScreenshotService, RegisterExtension, 0, "Extension/Screenshot")
