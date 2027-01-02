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

#include <inttypes.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <float.h>
#include <dlib/webserver.h>
#include <dlib/dlib.h>
#include <dlib/message.h>
#include <dlib/dstrings.h>
#include <dlib/json.hpp>
#include <dlib/math.h>
#include <dlib/log.h>
#include <dlib/memprofile.h>
#include <graphics/graphics.h>
#include <dlib/profile.h>
#include <dlib/socket.h>
#include <dlib/sys.h>
#include <dlib/time.h>
#include <dlib/template.h>
#include <ddf/ddf.h>
#include <resource/resource.h>
#include <resource/resource_ddf.h>
#include <gameobject/gameobject.h>
#include <dmsdk/engine/engine_event.hpp>
#include <dmsdk/extension/extension.hpp>
#include "engine.h"
#include "engine_service.h"
#include "engine_service_private.h"
#include "engine_service_discovery.h"
#include "engine_service_openapi.h"
#include "engine_version.h"

#if defined(_WIN32)
#include <dmsdk/dlib/safe_windows.h>
#elif defined(__APPLE__) || defined(__linux__)
#include <unistd.h>
#endif

#if defined(DM_PLATFORM_MACOS)
#include "engine_service_darwin.h"
#endif
#if defined(DM_PLATFORM_ANDROID)
#include "engine_service_perfetto.h"
#endif

extern unsigned char PROFILER_HTML[];
extern uint32_t PROFILER_HTML_SIZE;

namespace dmEngineService
{
    static HEngineService g_OwnedService;
    static uint16_t       g_RebootPort;

    static const char INFO_TEMPLATE[] =
        "{\"version\": \"${ENGINE_VERSION}\", \"platform\": \"${ENGINE_PLATFORM}\", \"sha1\": \"${ENGINE_SHA1}\", \"log_port\": \"${DEFOLD_LOG_PORT}\", \"service_api_version\": 2}";
    static const char STATE_TEMPLATE[] =
        "{\"connection_mode\": %s, \"engine_instance_id\": %s, \"ready\": %s, \"frame\": %s}";
    static const char MDNS_SCHEMA_VERSION[] = "1";
    static const char INTERNAL_SERVER_ERROR[] = "(500) Internal server error";
    static const uint32_t MAX_RELOAD_MESSAGE_SIZE = 64U * 1024U * 1024U;
    static const uint32_t OBSERVATION_FLAGS = dmWebServer::MATCH_EXACT_PATH | dmWebServer::GET_ONLY | dmWebServer::NO_REQUEST_BODY;
    const char* const FOURCC_RESOURCES = "RESS";

    struct EngineService
    {
        static void HttpServerHeader(void* user_data, const char* key, const char* value)
        {
            (void) user_data;
            (void) key;
            (void) value;
        }

        static bool ParsePostUrl(const char* resource, dmMessage::HSocket* socket, const dmDDF::Descriptor** desc, dmhash_t* message_id)
        {
            // Syntax: http://host:port/post/socket/message_type

            char buf[256];
            dmStrlCpy(buf, resource, sizeof(buf));

            char* last;
            int i = 0;
            char* s = dmStrTok(buf, "/", &last);
            bool error = false;

            while (s && !error)
            {
                switch (i)
                {
                    case 0:
                    {
                        if (strcmp(s, "post") != 0)
                        {
                            error = true;
                        }
                    }
                    break;

                    case 1:
                    {
                        dmMessage::Result mr = dmMessage::GetSocket(s, socket);
                        if (mr != dmMessage::RESULT_OK)
                        {
                            error = true;
                        }
                    }
                    break;

                    case 2:
                    {
                        *message_id = dmHashString64(s);
                        *desc = dmDDF::GetDescriptorFromHash(*message_id);
                        if (*desc == 0)
                        {
                            error = true;
                        }
                    }
                    break;
                }

                s = dmStrTok(0, "/", &last);
                ++i;
            }

            return !error;
        }

        static void SlurpHttpContent(dmWebServer::Request* request)
        {
            char buf[256];
            uint32_t total_recv = 0;

            while (total_recv < request->m_ContentLength)
            {
                uint32_t recv_bytes = 0;
                uint32_t to_read = dmMath::Min((uint32_t) sizeof(buf), request->m_ContentLength - total_recv);
                dmWebServer::Result r = dmWebServer::Receive(request, buf, to_read, &recv_bytes);
                if (r != dmWebServer::RESULT_OK)
                    return;
                total_recv += recv_bytes;
            }
        }

        static void PostHandler(void* user_data, dmWebServer::Request* request)
        {
            char msg_buf[1024];
            dmArray<char> reload_buffer;
            char* content = msg_buf;
            const char* error_msg = "";
            dmWebServer::Result r;
            uint32_t recv_bytes = 0;
            dmMessage::HSocket socket = 0;
            const dmDDF::Descriptor* desc = 0;
            dmhash_t message_id;
            bool is_reload;

            if (!ParsePostUrl(request->m_Resource, &socket, &desc, &message_id))
            {
                error_msg = "Invalid request";
                goto bail;
            }

            is_reload = socket == dmHashString64("@resource") && desc == dmResourceDDF::Reload::m_DDFDescriptor;
            if (request->m_ContentLength > (is_reload ? MAX_RELOAD_MESSAGE_SIZE : sizeof(msg_buf)))
            {
                error_msg = "Too large message";
                dmWebServer::CloseConnection(request);
                goto respond_error;
            }
            if (request->m_ContentLength > sizeof(msg_buf))
            {
                // Keep the whole reload batch so every cache entry is
                // invalidated before the first resource reload callback.
                reload_buffer.SetCapacity(request->m_ContentLength);
                content = reload_buffer.Begin();
            }

            r = dmWebServer::Receive(request, content, request->m_ContentLength, &recv_bytes);
            if (r == dmWebServer::RESULT_OK)
            {
                void* msg;
                uint32_t msg_size;
                dmDDF::Result ddf_r = dmDDF::LoadMessage(content, recv_bytes, desc, &msg, dmDDF::OPTION_OFFSET_POINTERS, &msg_size);
                if (ddf_r != dmDDF::RESULT_OK)
                {
                    error_msg = "Invalid message";
                    goto respond_error;
                }

                dmMessage::Result post_result;
                if (is_reload)
                {
                    // The queue owns the allocation until dispatch or socket
                    // deletion, including batches larger than a message page.
                    post_result = dmResource::PostReloadMessage(socket, (dmResourceDDF::Reload*)msg);
                    if (post_result != dmMessage::RESULT_OK)
                        dmDDF::FreeMessage(msg);
                }
                else
                {
                    if (msg_size > dmMessage::DM_MESSAGE_MAX_DATA_SIZE)
                    {
                        dmDDF::FreeMessage(msg);
                        error_msg = "Too large message";
                        goto respond_error;
                    }
                    dmMessage::URL url;
                    url.m_Socket = socket;
                    url.m_Path = 0;
                    url.m_Fragment = 0;
                    post_result = dmMessage::Post(0, &url, message_id, 0, (uintptr_t) desc, msg, msg_size, 0);
                    dmDDF::FreeMessage(msg);
                }
                if (post_result != dmMessage::RESULT_OK)
                {
                    error_msg = "Could not post message";
                    goto respond_error;
                }
            }
            else
            {
                dmLogError("Error while reading message post data (%d)", r);
                error_msg = INTERNAL_SERVER_ERROR;
                goto respond_error;
            }

            dmWebServer::SetStatusCode(request, 200);
            dmWebServer::SendAttribute(request, "Content-Type", "text/plain");
            dmWebServer::Send(request, "OK", strlen("OK"));
            return;

    bail:
            SlurpHttpContent(request);
    respond_error:
            dmLogError("%s", error_msg);
            dmWebServer::SetStatusCode(request, 400);
            dmWebServer::SendAttribute(request, "Content-Type", "text/plain");
            dmWebServer::Send(request, error_msg, strlen(error_msg));
        }

        static void ObservationError(dmWebServer::Request* request, int status, const char* code, const char* message)
        {
            char body[256];
            int length = dmSnPrintf(body, sizeof(body), "{\"error\":{\"code\":\"%s\",\"message\":\"%s\"}}", code, message);
            dmWebServer::SetStatusCode(request, status);
            dmWebServer::SendAttribute(request, "Content-Type", "application/json");
            dmWebServer::SendAttribute(request, "Cache-Control", "no-store");
            if (length > 0 && (uint32_t)length < sizeof(body))
            {
                dmWebServer::Send(request, body, length);
            }
        }

        static bool FilterRequest(void* user_data, dmWebServer::Request* request)
        {
            EngineService* service = (EngineService*)user_data;
            const char* instance = dmWebServer::GetHeader(request, "X-Engine-Instance");
            if (instance && (!instance[0] || strcmp(instance, service->m_InstanceId)))
            {
                dmWebServer::CloseConnection(request);
                ObservationError(request, 410, "stale_instance", "Engine instance changed; reacquire /state");
                return false;
            }
            return true;
        }

        static void PingHandler(void* user_data, dmWebServer::Request* request)
        {
            dmWebServer::SetStatusCode(request, 200);
            dmWebServer::SendAttribute(request, "Content-Type", "text/plain");
            dmWebServer::Send(request, "PONG\n", strlen("PONG\n"));
        }

        static void InfoHandler(void* user_data, dmWebServer::Request* request)
        {
            EngineService* service = (EngineService*) user_data;
            dmWebServer::SetStatusCode(request, 200);
            dmWebServer::SendAttribute(request, "Content-Type", "application/json");
            dmWebServer::SendAttribute(request, "Cache-Control", "no-store");
            dmWebServer::Send(request, service->m_InfoJson, strlen(service->m_InfoJson));
        }

        static void StateHandler(void* user_data, dmWebServer::Request* request)
        {
            EngineService* service = (EngineService*) user_data;
            char instance[sizeof(service->m_InstanceId) + 2]; // ID plus JSON quotes.
            char frame[11]; // UINT32_MAX plus terminator.
            bool has_instance = service->m_InstanceId[0] != 0;
            dmSnPrintf(instance, sizeof(instance), "\"%s\"", service->m_InstanceId);
            dmSnPrintf(frame, sizeof(frame), "%u", service->m_FrameCount);
            char body[sizeof(STATE_TEMPLATE) + sizeof(instance) + sizeof(frame) + 2 * sizeof("false")];
            int length = dmSnPrintf(body, sizeof(body), STATE_TEMPLATE,
                                    service->m_ConnectionAppMode ? "true" : "false",
                                    has_instance ? instance : "null",
                                    service->m_Ready ? "true" : "false",
                                    has_instance ? frame : "null");
            if (length < 0 || (uint32_t)length >= sizeof(body))
            {
                ObservationError(request, 500, "serialization_failed", "Unable to serialize engine state");
                return;
            }
            dmWebServer::SetStatusCode(request, 200);
            dmWebServer::SendAttribute(request, "Content-Type", "application/json");
            dmWebServer::SendAttribute(request, "Cache-Control", "no-store");
            dmWebServer::Send(request, body, length);
        }

        static void OpenAPIHandler(void* user_data, dmWebServer::Request* request)
        {
            EngineService* service = (EngineService*)user_data;
            dmArray<char> paths;
            dmWebServer::GetOpenAPIPaths(service->m_WebServer, &paths);
            char header[256];
            dmSnPrintf(header, sizeof(header),
                "{\"openapi\":\"3.0.3\",\"info\":{\"title\":\"Defold Engine HTTP API\",\"version\":\"%s\"},"
                "\"servers\":[{\"url\":\"/\"}],\"paths\":", dmEngineVersion::VERSION);
            dmWebServer::SetStatusCode(request, 200);
            dmWebServer::SendAttribute(request, "Content-Type", "application/json");
            dmWebServer::SendAttribute(request, "Cache-Control", "no-store");
            dmWebServer::SendAttribute(request, "Access-Control-Allow-Origin", "*");
            if (dmWebServer::Send(request, header, strlen(header)) != dmWebServer::RESULT_OK)
                return;
            if (dmWebServer::Send(request, paths.Begin(), paths.Size() - 1) != dmWebServer::RESULT_OK)
                return;
            dmWebServer::Send(request, "}", 1);
        }
        

        static const char* ReplaceCallback(void* user_data, const char* key)
        {
            EngineService* self = (EngineService*) user_data;
            if (strcmp(key, "DEFOLD_PORT") == 0)
            {
                return self->m_PortText;
            }
            else if (strcmp(key, "DEFOLD_LOG_PORT") == 0)
            {
                return self->m_LogPortText;
            }
            else if (strcmp(key, "NAME") == 0)
            {
                return self->m_Name;
            }
            else if (strcmp(key, "ENGINE_VERSION") == 0)
            {
                return dmEngineVersion::VERSION;
            }
            else if (strcmp(key, "ENGINE_SHA1") == 0)
            {
                return dmEngineVersion::VERSION_SHA1;
            }
            else if (strcmp(key, "ENGINE_PLATFORM") == 0)
            {
                return dmEngineVersion::PLATFORM;
            }
            else
            {
                return 0;
            }
        }

        static void RedirectHandler(void* ctx, dmWebServer::Request* request)
        {
            HEngineService engine_service = (HEngineService)ctx;
            char redirect[256];
            dmSnPrintf(redirect, sizeof(redirect), "http://%s:%d%s", engine_service->m_LocalAddress, engine_service->m_Port, request->m_Resource);
            dmWebServer::SetStatusCode(request, 302);
            dmWebServer::SendAttribute(request, "Location", redirect);
            dmWebServer::SendAttribute(request, "Cache-Control", "no-store");
        }

        static void LogServiceStartError(uint16_t port, int result)
        {
            char message[128];
            dmSnPrintf(message, sizeof(message), "Failed to start the engine web server on port %u (result %d).", (unsigned int)port, result);

            // The editor must drop the previous URL even when the project filters ERROR.
            if (dmLogGetLevel() > LOG_SEVERITY_ERROR)
            {
                fprintf(stderr, "ERROR:ENGINE: %s\n", message);
            }
            else
            {
                dmLogError("%s", message);
            }
        }

        bool Init(uint16_t configured_port, uint16_t reboot_port)
        {
            dmSys::SystemInfo info;
            dmSys::GetSystemInfo(&info);
            char host_name[128] = {0};
            dmSocket::GetHostname(host_name, sizeof(host_name));

            dmWebServer::NewParams params;
            params.m_Port = configured_port ? configured_port : reboot_port;
            params.m_ExclusivePort = true;
            dmSocket::Address local_address;
            dmSocket::Result sockr = dmSocket::GetLocalAddress(&local_address);
            if (sockr != dmSocket::RESULT_OK)
            {
                LogServiceStartError(params.m_Port, sockr);
                return false;
            }

            m_Name[0] = 0;

            /*
             * NOTE: On Android localhost is returned for dmSocket::GetHostname.
             * Therefore we use MANUFACTURER-DEVICEMODEL instead for display-name
             *
             */
            if (strcmp(info.m_SystemName, "Android") == 0) {
                BuildManufacturerModelName(info.m_Manufacturer, info.m_DeviceModel, m_Name, sizeof(m_Name));
            } else {
                dmStrlCpy(m_Name, host_name, sizeof(m_Name));
            }

            char* local_address_str = dmSocket::AddressToIPString(local_address);
            const char* addr = local_address_str ? local_address_str : "";
            if (addr[0] && strstr(m_Name, addr) == 0)
            {
                dmStrlCat(m_Name, " - ", sizeof(m_Name));
                dmStrlCat(m_Name, addr, sizeof(m_Name));
            }

            dmStrlCat(m_Name, " - ", sizeof(m_Name));
            dmStrlCat(m_Name, info.m_SystemName, sizeof(m_Name));

            dmWebServer::HServer web_server;
            dmWebServer::Result r = dmWebServer::New(&params, &web_server);
            if (r == dmWebServer::RESULT_SOCKET_ERROR && !configured_port && reboot_port)
            {
                dmLogWarning("Failed to reuse engine service port %u after reboot. Requesting a new dynamic port.", (unsigned int)reboot_port);
                params.m_Port = 0;
                r = dmWebServer::New(&params, &web_server);
            }

            if (r != dmWebServer::RESULT_OK)
            {
                LogServiceStartError(params.m_Port, r);
                free(local_address_str);
                return false;
            }

            dmWebServer::SetRequestFilter(web_server, FilterRequest, this);
            dmSocket::Address address;
            dmWebServer::GetName(web_server, &address, &m_Port);
            dmSnPrintf(m_PortText, sizeof(m_PortText), "%d", (int) m_Port);
            dmSnPrintf(m_LogPortText, sizeof(m_LogPortText), "%d", (int) dmLog::GetPort());

            // The redirect server
            params.m_Port = 8002;
            params.m_ExclusivePort = false;
            dmWebServer::HServer web_server_redirect = 0;
            r = dmWebServer::New(&params, &web_server_redirect);
            if (r != dmWebServer::RESULT_OK)
            {
                dmLogWarning("Unable to create engine (redirect) web-server (%d), use port %d for engine services instead", r, m_Port);
            }

            // Our profiler doesn't support Ipv6 addresses, so let's assume localhost if it is Ipv6
            if (local_address.m_family == dmSocket::DOMAIN_IPV4)
            {
                dmStrlCpy(m_LocalAddress, addr, sizeof(m_LocalAddress));
            }
            else
            {
                dmStrlCpy(m_LocalAddress, "localhost", sizeof(m_LocalAddress));
            }

            char discovery_identity[128];
            BuildDiscoveryIdentity(addr, host_name, info.m_Manufacturer, info.m_DeviceModel, info.m_SystemName, discovery_identity, sizeof(discovery_identity));

            char service_instance_suffix[9];
            dmSnPrintf(service_instance_suffix, sizeof(service_instance_suffix), "%08x", (uint32_t) (dmTime::GetMonotonicTime() & 0xffffffffULL));

            // DNS-SD instance labels are protocol identifiers, while the
            // human-readable target name and stable editor identity are
            // published separately in TXT.
            BuildServiceInstanceName(discovery_identity, m_PortText, service_instance_suffix, m_ServiceInstanceName, sizeof(m_ServiceInstanceName));

            // Service id must be unique and this scheme is probably unique enough.
            /*
             * Note that we use the engine service port for
             * distinguishing the dmengine instances rather than the
             * discovery endpoint port. Several dmengine's all running
             * on the standard port (8001) will thus be
             * indistinguishable. Having them show up as separate
             * devices is pointless since we can't determine which one
             * we're connecting to anyhow (port reuse).
             */
            dmSnPrintf(m_ServiceId, sizeof(m_ServiceId), "defold-%s:%s-%s", discovery_identity, m_PortText, info.m_DeviceModel);

            free(local_address_str);

            dmTemplate::Format(this, m_InfoJson, sizeof(m_InfoJson), INFO_TEMPLATE, ReplaceCallback);

            DiscoveryTxtEntry txt_entries[] =
            {
                {"id", m_ServiceId},
                {"name", m_Name},
                {"log_port", m_LogPortText},
                {"version", dmEngineVersion::VERSION},
                {"platform", dmEngineVersion::PLATFORM},
                {"sha1", dmEngineVersion::VERSION_SHA1},
                {"schema", MDNS_SCHEMA_VERSION},
            };
            HDiscoveryService discovery_service = DiscoveryServiceNew(m_ServiceId, m_ServiceInstanceName, m_Port, txt_entries, sizeof(txt_entries) / sizeof(txt_entries[0]));

            dmWebServer::HandlerParams post_params;
            post_params.m_Handler = PostHandler;
            post_params.m_Userdata = this;
            dmWebServer::AddHandler(web_server, "/post", &post_params, POST_OPENAPI);

            dmWebServer::HandlerParams ping_params;
            ping_params.m_Handler = PingHandler;
            ping_params.m_Userdata = this;
            dmWebServer::AddHandler(web_server, "/ping", &ping_params, PING_OPENAPI, OBSERVATION_FLAGS);

            dmWebServer::HandlerParams info_params;
            info_params.m_Handler = InfoHandler;
            info_params.m_Userdata = this;
            dmWebServer::AddHandler(web_server, "/info", &info_params, INFO_OPENAPI, OBSERVATION_FLAGS);

            dmWebServer::HandlerParams state_params;
            state_params.m_Handler = StateHandler;
            state_params.m_Userdata = this;
            dmWebServer::AddHandler(web_server, "/state", &state_params, STATE_OPENAPI, OBSERVATION_FLAGS);

            dmWebServer::HandlerParams openapi_params;
            openapi_params.m_Handler = OpenAPIHandler;
            openapi_params.m_Userdata = this;
            dmWebServer::AddHandler(web_server, "/openapi.json", &openapi_params, OPENAPI_OPENAPI, OBSERVATION_FLAGS);

            // Redirects from old profiler to the new
            if (web_server_redirect)
            {
                dmWebServer::HandlerParams redirect_params;
                redirect_params.m_Handler = RedirectHandler;
                redirect_params.m_Userdata = this;
                dmWebServer::AddHandler(web_server_redirect, "/", &redirect_params, REDIRECT_OPENAPI);
            }

            m_WebServer = web_server;
            m_WebServerRedirect = web_server_redirect;
            m_DiscoveryService = discovery_service;

            dmLogInfo("Target listening with name: %s", m_Name);

            return true;
        }

        void Final()
        {
#if defined(DM_PLATFORM_MACOS)
            GPUTraceStop(&m_GPUTrace);
#endif
#if defined(DM_PLATFORM_ANDROID)
            FinalizeSystemTrace(&m_SystemTrace);
#endif
            dmWebServer::Delete(m_WebServer);

            if (m_WebServerRedirect)
            {
                dmWebServer::Delete(m_WebServerRedirect);
            }

            DiscoveryServiceDelete(m_DiscoveryService);
        }

        dmWebServer::HServer m_WebServer;
        dmWebServer::HServer m_WebServerRedirect; // A redirect from 8002 to the engine service
        dmEngine::HEngine    m_Engine;
        uint32_t             m_FrameCount;
        uint16_t             m_Port;
        bool                 m_ConnectionAppMode;
        bool                 m_Ready;
        char                 m_PortText[16];
        char                 m_LogPortText[16];
        char                 m_Name[128];
        char                 m_ServiceInstanceName[128];
        char                 m_LocalAddress[128];

        char                 m_ServiceId[128];
        HDiscoveryService    m_DiscoveryService;

        char                 m_InfoJson[sizeof(INFO_TEMPLATE) + 512]; // 512 is rather arbitrary :-)
        // Two uint64 clocks, uint32 process id, uint64 generation, three separators and terminator.
        char                 m_InstanceId[16 + 16 + 8 + 20 + 3 + 1];

        ResourceHandlerParams m_ResourceHandlerParams;
#if defined(DM_PLATFORM_MACOS)
        GPUTrace             m_GPUTrace;
#endif
#if defined(DM_PLATFORM_ANDROID)
        SystemTrace          m_SystemTrace;
#endif
    };

    static void LogServicePort(const char* action, uint16_t port)
    {
        // The editor reads these lines even when the project filters INFO.
        if (dmLogGetLevel() > LOG_SEVERITY_INFO)
        {
            printf("INFO:ENGINE: Engine service %s on port %u\n", action, (unsigned int)port);
        }
        else
        {
            dmLogInfo("Engine service %s on port %u", action, (unsigned int)port);
        }

        // A reboot can block loading the next project before another frame flushes stdout.
        fflush(stdout);
    }

    static HEngineService New(uint16_t configured_port, uint16_t reboot_port)
    {
        HEngineService service = new EngineService();
        if (service->Init(configured_port, reboot_port))
        {
            LogServicePort("started", GetPort(service));
            dmLogInfo("OpenAPI: http://%s:%u/openapi.json", service->m_LocalAddress, (unsigned int) GetPort(service));
            return service;
        }
        else
        {
            delete service;
            return 0;
        }
    }

    HEngineService New(uint16_t port)
    {
        return New(port, 0);
    }

    void Delete(HEngineService engine_service)
    {
        engine_service->Final();
        delete engine_service;
    }

    void OnEngineDelete(HEngineService engine_service)
    {
        engine_service->m_Engine = 0;
        engine_service->m_Ready = false;
        engine_service->m_ConnectionAppMode = false;
        engine_service->m_InstanceId[0] = 0;
        memset(&engine_service->m_ResourceHandlerParams, 0, sizeof(engine_service->m_ResourceHandlerParams));
#if defined(DM_PLATFORM_MACOS)
        GPUTraceStop(&engine_service->m_GPUTrace);
#endif
#if defined(DM_PLATFORM_ANDROID)
        FinalizeSystemTrace(&engine_service->m_SystemTrace);
#endif
    }

    void OnEngineInit(HEngineService engine_service)
    {
#if defined(_WIN32)
        uint32_t process_id = GetCurrentProcessId();
#elif defined(__APPLE__) || defined(__linux__)
        uint32_t process_id = (uint32_t)getpid();
#else
        uint32_t process_id = 0; // Clocks and generation remain available on other service backends.
#endif
        // Distinguish engine instances even if the service is recreated within one clock tick.
        static uint64_t generation;
        dmSnPrintf(engine_service->m_InstanceId, sizeof(engine_service->m_InstanceId), "%llx-%llx-%x-%llu",
                   (unsigned long long)dmTime::GetTime(), (unsigned long long)dmTime::GetMonotonicTime(),
                   process_id, (unsigned long long)++generation);
        engine_service->m_Ready = false;
        engine_service->m_ConnectionAppMode = false;
        engine_service->m_FrameCount = 0;
    }

    void Update(HEngineService engine_service)
    {
        DM_PROFILE("Service");
        // A service poll can run without an extension update when simulation is skipped.
        // Sample before servicing requests, while the in-flight frame is still excluded.
        if (engine_service->m_Engine)
        {
            engine_service->m_FrameCount = dmEngine::GetFrameCount(engine_service->m_Engine);
        }

#if defined(DM_PLATFORM_ANDROID)
        UpdateSystemTrace(&engine_service->m_SystemTrace);
#endif
        dmWebServer::Update(engine_service->m_WebServer);
        if (engine_service->m_WebServerRedirect)
        {
            dmWebServer::Update(engine_service->m_WebServerRedirect);
        }

        DiscoveryServiceUpdate(engine_service->m_DiscoveryService);
    }

    uint16_t GetPort(HEngineService engine_service)
    {
        return engine_service->m_Port;
    }

    uint16_t GetServicePort(uint16_t default_port)
    {
        uint16_t engine_port = default_port;

        char* service_port_env = dmSys::GetEnv("DM_SERVICE_PORT");

        // the editor specifies DM_SERVICE_PORT=dynamic when launching dmengine
        if (service_port_env) {
            unsigned int env_port = 0;
            if (sscanf(service_port_env, "%u", &env_port) == 1) {
                engine_port = (uint16_t) env_port;
            }
            else if (strcmp(service_port_env, "dynamic") == 0) {
                engine_port = 0;
            }
        }

        return engine_port;
    }

    dmWebServer::HServer GetWebServer(HEngineService engine_service)
    {
        return engine_service ? engine_service->m_WebServer : 0;
    }

    #define CHECK_RESULT_BOOL(_RESULT) \
        if (r != dmWebServer::RESULT_OK)\
        {\
            dmLogWarning("Failed to transmit profile data over HTTP (result: %d).", _RESULT); \
            return false; \
        }

    #define CHECK_RESULT(_RESULT) \
        if (r != dmWebServer::RESULT_OK)\
        {\
            dmLogWarning("Failed to transmit profile data over HTTP (result: %d).", _RESULT); \
        }

    static dmWebServer::Result SendString(dmWebServer::Request* request, const char* str)
    {
        uint16_t len = (uint16_t)strlen(str);
        dmWebServer::Result r = dmWebServer::Send(request, &len, 2);
        if (r != dmWebServer::RESULT_OK)
        {
            return r;
        }
        r = dmWebServer::Send(request, str, len);
        return r;
    }

    static dmWebServer::Result SendText(dmWebServer::Request* request, const char* str)
    {
        return dmWebServer::Send(request, str, strlen(str));
    }


    //
    // Resource profiler
    //

    static bool SendResourceData(dmWebServer::Request* request, const char* name, const char* extension, uint32_t size, uint32_t sizeOnDisc, uint32_t refCount, const dmResource::LoadTimings* timings)
    {
        dmWebServer::Result r;
        r = SendString(request, name); CHECK_RESULT_BOOL(r);
        r = SendString(request, extension); CHECK_RESULT_BOOL(r);
        r = dmWebServer::Send(request, &size, 4); CHECK_RESULT_BOOL(r);
        r = dmWebServer::Send(request, &sizeOnDisc, 4); CHECK_RESULT_BOOL(r);
        r = dmWebServer::Send(request, &refCount, 4); CHECK_RESULT_BOOL(r);
        if (timings)
        {
            // RES2 adds availability, seven durations in microseconds, and the PostCreate call count.
            uint32_t recorded = timings->m_Recorded ? 1 : 0;
            uint64_t durations[] = { timings->m_Total, timings->m_Preload, timings->m_Read, timings->m_Create, timings->m_PostCreate, timings->m_Queue, timings->m_Wait };
            r = dmWebServer::Send(request, &recorded, sizeof(recorded));
            CHECK_RESULT_BOOL(r);
            r = dmWebServer::Send(request, durations, sizeof(durations));
            CHECK_RESULT_BOOL(r);
            r = dmWebServer::Send(request, &timings->m_PostCreateCount, sizeof(timings->m_PostCreateCount));
            CHECK_RESULT_BOOL(r);
        }
        return true;
    }

    struct ResourceIteratorContext
    {
        dmWebServer::Request* m_Request;
        bool                  m_IncludeTimings;
    };

    static bool ResourceIteratorFunction(const dmResource::IteratorResource& resource, void* user_ctx)
    {
        ResourceIteratorContext* context = (ResourceIteratorContext*)user_ctx;

        const char* name = dmHashReverseSafe64(resource.m_Id);
        const char* extension = strrchr(name, '.');
        if (!extension)
            extension = "";
        return SendResourceData(context->m_Request, name, extension, resource.m_Size, resource.m_SizeOnDisc, resource.m_RefCount, context->m_IncludeTimings ? &resource.m_LoadTimings : 0);
    }

    static void HttpResourceRequestCallback(void* context, dmWebServer::Request* request)
    {
        dmWebServer::SendAttribute(request, "Access-Control-Allow-Origin", "*");
        dmWebServer::SendAttribute(request, "Cache-Control", "no-store");

        ResourceHandlerParams* params = (ResourceHandlerParams*)context;
        if (!params->m_Factory || !params->m_Regist)
        {
            dmWebServer::SetStatusCode(request, 500);
            dmWebServer::SendAttribute(request, "Content-Type", "text/plain");
            SendText(request, "Profiler state is not initialized");
            return;
        }

        dmWebServer::SendAttribute(request, "Content-Type", "application/octet-stream");

        // Keep the existing response format for clients that do not request timings.
        ResourceIteratorContext iterator_context = { request, strcmp(request->m_Resource, "/resources_data?timings=1") == 0 };
        dmWebServer::Result     r = SendString(request, iterator_context.m_IncludeTimings ? "RES2" : FOURCC_RESOURCES);
        if (r != dmWebServer::RESULT_OK)
        {
            dmLogWarning("Failed to transmit profile data over HTTP (result: %d).", r);
            return;
        }
        dmResource::IterateResources(params->m_Factory, ResourceIteratorFunction, &iterator_context);
    }

    //
    // GameObject profiler
    //

    static bool SendGameObjectData(dmWebServer::Request* request, dmhash_t id, dmhash_t resource_id, dmhash_t type, uint32_t index, uint32_t parent)
    {
        // See profiler.html, loadGameObjects() for the receiving end of this code
        dmWebServer::Result r;
        r = SendString(request, dmHashReverseSafe64(id)); CHECK_RESULT_BOOL(r);
        r = SendString(request, dmHashReverseSafe64(resource_id)); CHECK_RESULT_BOOL(r);
        r = SendString(request, dmHashReverseSafe64(type)); CHECK_RESULT_BOOL(r);
        r = dmWebServer::Send(request, &index, 4); CHECK_RESULT_BOOL(r);
        r = dmWebServer::Send(request, &parent, 4); CHECK_RESULT_BOOL(r);
        return true;
    }

    static void OutputResourceSceneGraph(dmGameObject::SceneNode* node, uint32_t parent, uint32_t* counter, dmWebServer::Request* request)
    {
        static const dmhash_t s_PropertyId = dmHashString64("id");
        static const dmhash_t s_PropertyResource = dmHashString64("resource");
        static const dmhash_t s_PropertyType = dmHashString64("type");

        if (node->m_Type == dmGameObject::SCENE_NODE_TYPE_SUBCOMPONENT)
            return;

        dmhash_t id = 0;
        dmhash_t resource_id = 0;
        dmhash_t type = 0;
        dmGameObject::SceneNodePropertyIterator pit = TraverseIterateProperties(node);
        while(dmGameObject::TraverseIteratePropertiesNext(&pit))
        {
            if (pit.m_Property.m_NameHash == s_PropertyId)
                id = pit.m_Property.m_Value.m_Hash;
            else if (pit.m_Property.m_NameHash == s_PropertyResource)
                resource_id = pit.m_Property.m_Value.m_Hash;
            else if (pit.m_Property.m_NameHash == s_PropertyType)
                type = pit.m_Property.m_Value.m_Hash;
        }

        uint32_t index = (*counter)++;

        SendGameObjectData(request, id, resource_id, type, index, parent);

        dmGameObject::SceneNodeIterator it = dmGameObject::TraverseIterateChildren(node);
        while(dmGameObject::TraverseIterateNext(&it))
        {
            OutputResourceSceneGraph( &it.m_Node, index, counter, request );
        }
    }

    static void HttpGameObjectRequestCallback(void* context, dmWebServer::Request* request)
    {
        ResourceHandlerParams* params = (ResourceHandlerParams*)context;
        dmGameObject::HRegister regist = params->m_Regist;
        if (!regist)
        {
            dmWebServer::SetStatusCode(request, 500);
            dmWebServer::SendAttribute(request, "Content-Type", "text/plain");
            SendText(request, "Profiler state is not initialized");
            return;
        }

        dmGameObject::SceneNode root;
        if (!dmGameObject::TraverseGetRoot(regist, &root))
        {
            dmWebServer::SetStatusCode(request, 500);
            dmWebServer::SendAttribute(request, "Content-Type", "text/plain");
            SendText(request, "Failed to get root node");
            return;
        }

        dmWebServer::SetStatusCode(request, 200);
        dmWebServer::SendAttribute(request, "Content-Type", "application/octet-stream");
        dmWebServer::SendAttribute(request, "Access-Control-Allow-Origin", "*");
        dmWebServer::SendAttribute(request, "Cache-Control", "no-store");

        SendString(request, "GOBJ");

        uint32_t counter = 1;
        OutputResourceSceneGraph(&root, 0, &counter, request);
    }

    static void SendIndent(dmWebServer::Request* request, int indent)
    {
        const char buf[4] = {' ', ' ', ' ', ' '};
        for (int i = 0; i < indent; ++i)
            dmWebServer::Send(request, buf, sizeof(buf));
    }

    static void WriteJsonString(void* context, const char* text, uint32_t size)
    {
        dmWebServer::Send((dmWebServer::Request*)context, text, size);
    }

    static void SendJsonString(dmWebServer::Request* request, const char* text)
    {
        dmJson::WriteString(text, (uint32_t)strlen(text), WriteJsonString, request);
    }

    static float JsonSafeFloat(float f)
    {
        return isfinite(f) ? f : FLT_MAX;
    }

    static void OutputJsonProperty(dmGameObject::SceneNodeProperty* property, dmWebServer::Request* request, int indent)
    {
        SendIndent(request, indent);
        SendJsonString(request, dmHashReverseSafe64(property->m_NameHash));
        SendText(request, ": ");

        char buffer[512];
        buffer[0] = 0;

        switch (property->m_Type)
        {
            case dmGameObject::SCENE_NODE_PROPERTY_TYPE_HASH:
            {
                const char* rev_hash = (const char*)dmHashReverse64(property->m_Value.m_Hash, 0);
                if (rev_hash)
                {
                    SendJsonString(request, rev_hash);
                }
                else
                {
                    dmSnPrintf(buffer, sizeof(buffer), "\"0x%016llX\"", (unsigned long long)property->m_Value.m_Hash);
                }
                break;
            }
            case dmGameObject::SCENE_NODE_PROPERTY_TYPE_NUMBER:
            {
                dmSnPrintf(buffer, sizeof(buffer), "%f", JsonSafeFloat(property->m_Value.m_Number));
                break;
            }
            case dmGameObject::SCENE_NODE_PROPERTY_TYPE_BOOLEAN:
            {
                dmSnPrintf(buffer, sizeof(buffer), "%d", property->m_Value.m_Bool ? 1 : 0);
                break;
            }
            case dmGameObject::SCENE_NODE_PROPERTY_TYPE_VECTOR3:
            {
                dmSnPrintf(buffer, sizeof(buffer), "[%f, %f, %f]",
                           JsonSafeFloat(property->m_Value.m_V4[0]),
                           JsonSafeFloat(property->m_Value.m_V4[1]),
                           JsonSafeFloat(property->m_Value.m_V4[2]));
                break;
            }
            case dmGameObject::SCENE_NODE_PROPERTY_TYPE_VECTOR4:
            case dmGameObject::SCENE_NODE_PROPERTY_TYPE_QUAT:
            {
                dmSnPrintf(buffer, sizeof(buffer), "[%f, %f, %f, %f]",
                           JsonSafeFloat(property->m_Value.m_V4[0]),
                           JsonSafeFloat(property->m_Value.m_V4[1]),
                           JsonSafeFloat(property->m_Value.m_V4[2]),
                           JsonSafeFloat(property->m_Value.m_V4[3]));
                break;
            }
            case dmGameObject::SCENE_NODE_PROPERTY_TYPE_URL:
            {
                SendJsonString(request, property->m_Value.m_URL);
                break;
            }
            case dmGameObject::SCENE_NODE_PROPERTY_TYPE_TEXT:
            {
                SendJsonString(request, property->m_Value.m_Text);
                break;
            }
            default:
            {
                break;
            }
        }

        if (buffer[0] != 0)
        {
            SendText(request, buffer);
        }
    }

    static void OutputJsonSceneGraph(dmGameObject::SceneNode* node, dmWebServer::Request* request, int indent)
    {
        SendIndent(request, indent);
        SendText(request, "{\n");

        bool first_property = true;
        dmGameObject::SceneNodePropertyIterator pit = TraverseIterateProperties(node);
        while(dmGameObject::TraverseIteratePropertiesNext(&pit))
        {
            if (!first_property)
                SendText(request, ",\n");
            first_property = false;

            OutputJsonProperty( &pit.m_Property, request, indent+1 );
        }

        if (!first_property)
            SendText(request, ",\n");

        SendIndent(request, indent+1);
        SendText(request, "\"children\": [");

        bool first_object = true;
        dmGameObject::SceneNodeIterator it = dmGameObject::TraverseIterateChildren(node);
        while(dmGameObject::TraverseIterateNext(&it))
        {
            if (!first_object)
                SendText(request, ",\n");
            else
                SendText(request, "\n");
            first_object = false;

            OutputJsonSceneGraph( &it.m_Node, request, indent+1 );
        }
        SendText(request, "]\n");

        SendIndent(request, indent);
        SendText(request, "}");
    }

    static void HttpSceneGraphRequestCallback(void* context, dmWebServer::Request* request)
    {
        ResourceHandlerParams* params = (ResourceHandlerParams*)context;
        dmGameObject::HRegister regist = params->m_Regist;
        if (!regist)
        {
            dmWebServer::SetStatusCode(request, 500);
            dmWebServer::SendAttribute(request, "Content-Type", "text/plain");
            SendText(request, "Profiler state is not initialized");
            return;
        }

        dmGameObject::SceneNode root;
        if (!dmGameObject::TraverseGetRoot(regist, &root))
        {
            dmWebServer::SetStatusCode(request, 500);
            dmWebServer::SendAttribute(request, "Content-Type", "text/plain");
            SendText(request, "Failed to get root node");
            return;
        }

        dmWebServer::SetStatusCode(request, 200);
        dmWebServer::SendAttribute(request, "Content-Type", "application/json");
        dmWebServer::SendAttribute(request, "Access-Control-Allow-Origin", "*");
        dmWebServer::SendAttribute(request, "Cache-Control", "no-store");

        OutputJsonSceneGraph(&root, request, 0);
    }

#undef CHECK_RESULT_BOOL

    //
    // All profilers' setup
    //

    static void ProfileHandler(void* user_data, dmWebServer::Request* request)
    {
        dmWebServer::SetStatusCode(request, 200);
        dmWebServer::SendAttribute(request, "Content-Type", "text/html");
        dmWebServer::SendAttribute(request, "Cache-Control", "no-store");
        dmWebServer::Send(request, PROFILER_HTML, PROFILER_HTML_SIZE);
    }

    static void MemoryRequest(void*, dmWebServer::Request* request)
    {
        // Take one snapshot before sending anything. The HTTP server may itself allocate.
        dmMemProfile::ScopeStats stats[dmMemProfile::MAX_SCOPES];
        bool enabled = dmMemProfile::AreScopesEnabled();
        uint32_t count = dmMemProfile::GetScopeStats(stats);
        dmGraphics::MemoryStats graphics;
        uint64_t scope_bytes[dmMemProfile::MAX_SCOPES];
        bool has_graphics = dmGraphics::GetMemoryStats(&graphics, scope_bytes, count);
        dmWebServer::SetStatusCode(request, 200);
        dmWebServer::SendAttribute(request, "Content-Type", "application/json");
        dmWebServer::SendAttribute(request, "Cache-Control", "no-store");
        const char* header = enabled ? "{\"enabled\":true,\"scopes\":[" : "{\"enabled\":false,\"scopes\":[";
        dmWebServer::Send(request, header, strlen(header));
        // Keep registration order within each group. Only the root Debug subtree goes last.
        HMemoryScope order[dmMemProfile::MAX_SCOPES];
        uint32_t rows = 0;
        for (uint32_t pass = 0; pass < 2; ++pass)
        {
            for (uint32_t i = 0; i < count; ++i)
            {
                const char* name = dmMemProfile::GetScopeName(i);
                bool debug = strcmp(name, "Debug") == 0 || strncmp(name, "Debug/", 6) == 0;
                if (debug == (pass == 1))
                {
                    order[rows++] = i;
                }
            }
        }

        for (uint32_t row_index = 0; row_index < rows; ++row_index)
        {
            HMemoryScope i = order[row_index];
            const char* prefix = row_index ? ",{\"name\":" : "{\"name\":";
            dmWebServer::Send(request, prefix, strlen(prefix));
            SendJsonString(request, dmMemProfile::GetScopeName(i));
            const dmMemProfile::ScopeStats& s = stats[i];
            char row[320];
            int length = dmSnPrintf(row, sizeof(row),
                                    ",\"live_bytes\":%" PRIu64 ",\"peak_bytes\":%" PRIu64
                                    ",\"total_bytes\":%" PRIu64 ",\"live_count\":%" PRIu64 ",\"total_count\":%" PRIu64
                                    ",\"graphics_bytes\":%" PRIu64 "}",
                                    s.m_LiveBytes, s.m_PeakBytes, s.m_TotalBytes, s.m_LiveCount, s.m_TotalCount, scope_bytes[i]);
            dmWebServer::Send(request, row, length);
        }

        char tail[512];
        int length = dmSnPrintf(tail, sizeof(tail),
                                "],\"graphics\":{\"enabled\":%s,\"estimated_bytes\":%" PRIu64
                                ",\"texture_bytes\":%" PRIu64 ",\"render_target_bytes\":%" PRIu64
                                ",\"vertex_buffer_bytes\":%" PRIu64 ",\"index_buffer_bytes\":%" PRIu64
                                ",\"uniform_buffer_bytes\":%" PRIu64 ",\"storage_buffer_bytes\":%" PRIu64 "}}",
                                has_graphics ? "true" : "false", graphics.GetTotalBytes(),
                                graphics.m_Bytes[dmGraphics::MEMORY_TYPE_TEXTURE], graphics.m_Bytes[dmGraphics::MEMORY_TYPE_RENDER_TARGET],
                                graphics.m_Bytes[dmGraphics::MEMORY_TYPE_VERTEX_BUFFER], graphics.m_Bytes[dmGraphics::MEMORY_TYPE_INDEX_BUFFER],
                                graphics.m_Bytes[dmGraphics::MEMORY_TYPE_UNIFORM_BUFFER], graphics.m_Bytes[dmGraphics::MEMORY_TYPE_STORAGE_BUFFER]);
        dmWebServer::Send(request, tail, length);
    }

    static void AddProfilerHandler(dmWebServer::HServer web_server, const char* path, const dmWebServer::HandlerParams* params, const char* openapi_json, uint32_t flags)
    {
        dmWebServer::Result result = dmWebServer::AddHandler(web_server, path, params, openapi_json, flags);
        if (result != dmWebServer::RESULT_OK && result != dmWebServer::RESULT_HANDLER_ALREADY_REGISTRED)
        {
            dmLogWarning("Unable to register profiler handler '%s' (%d)", path, result);
        }
    }

    void InitProfiler(HEngineService engine_service, dmResource::HFactory factory, dmGameObject::HRegister regist)
    {
        DM_MEMORY_SCOPE("Engine/OpenAPI");
        dmWebServer::HandlerParams memory_params = {};
        memory_params.m_Handler = MemoryRequest;
        AddProfilerHandler(engine_service->m_WebServer, "/profiler/memory", &memory_params, MEMORY_OPENAPI, OBSERVATION_FLAGS);

#if defined(DM_PLATFORM_MACOS)
        dmWebServer::HandlerParams gputrace_params;
        gputrace_params.m_Handler = GPUTraceRequest;
        gputrace_params.m_Userdata = &engine_service->m_GPUTrace;
        AddProfilerHandler(engine_service->m_WebServer, "/profiler/gputrace", &gputrace_params, GPU_TRACE_OPENAPI, 0);
#endif
#if defined(DM_PLATFORM_ANDROID)
        dmWebServer::HandlerParams systemtrace_params;
        systemtrace_params.m_Handler = SystemTraceRequest;
        systemtrace_params.m_Userdata = &engine_service->m_SystemTrace;
        AddProfilerHandler(engine_service->m_WebServer, "/profiler/perfetto", &systemtrace_params, SYSTEM_TRACE_OPENAPI, 0);
#endif

        dmWebServer::HandlerParams resource_params;
        resource_params.m_Handler = HttpResourceRequestCallback;
        engine_service->m_ResourceHandlerParams.m_Factory = factory;
        engine_service->m_ResourceHandlerParams.m_Regist = regist;
        resource_params.m_Userdata = &engine_service->m_ResourceHandlerParams;
        AddProfilerHandler(engine_service->m_WebServer, "/resources_data", &resource_params, RESOURCES_OPENAPI, 0);

        dmWebServer::HandlerParams gameobject_params;
        gameobject_params.m_Handler = HttpGameObjectRequestCallback;
        gameobject_params.m_Userdata = &engine_service->m_ResourceHandlerParams;
        AddProfilerHandler(engine_service->m_WebServer, "/gameobjects_data", &gameobject_params, GAMEOBJECTS_OPENAPI, 0);

        dmWebServer::HandlerParams scenegraph_params;
        scenegraph_params.m_Handler = HttpSceneGraphRequestCallback;
        scenegraph_params.m_Userdata = &engine_service->m_ResourceHandlerParams;
        AddProfilerHandler(engine_service->m_WebServer, "/scene_graph", &scenegraph_params, SCENE_GRAPH_OPENAPI, 0);

        // Preserve the profiler's root fallback for URLs without a more specific handler.
        dmWebServer::HandlerParams profile_params;
        profile_params.m_Handler = ProfileHandler;
        profile_params.m_Userdata = 0;
        AddProfilerHandler(engine_service->m_WebServer, "/", &profile_params, PROFILE_OPENAPI, 0);
    }

    static dmExtension::Result AppInitialize(dmExtension::AppParams* params)
    {
        // Consume the saved port once, even if the host supplies a service or startup fails.
        uint16_t reboot_port = g_RebootPort;
        g_RebootPort = 0;

        HContextRegistry registry = dmExtension::AppParamsGetContextRegistry(params);
        HEngineService service = (HEngineService)ContextRegistryGet(registry, CONTEXT_NAME);
        if (!service && dLib::FeaturesSupported(DM_FEATURE_BIT_SOCKET_SERVER_TCP | DM_FEATURE_BIT_SOCKET_SERVER_UDP))
        {
            service = New(GetServicePort(8001), reboot_port);
            g_OwnedService = service;
            ContextRegistrySet(registry, CONTEXT_NAME, service);
        }

        if (service)
        {
            OnEngineInit(service);
            ContextRegistrySet(registry, WEBSERVER_CONTEXT_NAME, GetWebServer(service));
        }

        return dmExtension::RESULT_OK;
    }

    static dmExtension::Result AppFinalize(dmExtension::AppParams* params)
    {
        if (g_OwnedService && dmExtension::AppParamsGetAppExitCode(params) == dmExtension::APP_EXIT_CODE_REBOOT)
        {
            g_RebootPort = GetPort(g_OwnedService);
            LogServicePort("stopping", g_RebootPort);
        }

        return dmExtension::RESULT_OK;
    }

    static dmExtension::Result UpdateExtension(dmExtension::Params* params)
    {
        HContextRegistry registry = dmExtension::ParamsGetContextRegistry(params);
        HEngineService service = (HEngineService)ContextRegistryGet(registry, CONTEXT_NAME);
        if (service)
        {
            Update(service);
        }

        return dmExtension::RESULT_OK;
    }

    static void OnEvent(dmExtension::Params* params, dmhash_t id, const void* data, uint32_t size)
    {
        if (id == dmEngine::EVENT_UPDATE_SKIPPED)
        {
            UpdateExtension(params);
            return;
        }

        if (id != dmEngine::EVENT_STATE || !data || size < sizeof(dmEngine::StateEvent))
        {
            return;
        }

        HContextRegistry registry = dmExtension::ParamsGetContextRegistry(params);
        HEngineService service = (HEngineService)ContextRegistryGet(registry, CONTEXT_NAME);
        if (!service)
        {
            return;
        }

        const dmEngine::StateEvent* event = (const dmEngine::StateEvent*)data;
        if (event->m_State == dmEngine::STATE_INITIALIZED)
        {
            service->m_Engine = (dmEngine::HEngine)ContextRegistryGet(registry, ENGINE_CONTEXT_NAME);
            service->m_Ready = event->m_Data.m_Initialized.m_ProjectReady;
            service->m_ConnectionAppMode = event->m_Data.m_Initialized.m_ConnectionAppMode;
            dmResource::HFactory factory = (dmResource::HFactory)ContextRegistryGet(registry, RESOURCE_FACTORY_CONTEXT_NAME);
            dmGameObject::HRegister regist = (dmGameObject::HRegister)ContextRegistryGet(registry, GAMEOBJECT_CONTEXT_NAME);
            InitProfiler(service, factory, regist);
        }
        else if (event->m_State == dmEngine::STATE_DELETE_BEGIN)
        {
            OnEngineDelete(service);
        }

#if defined(DM_PLATFORM_MACOS)
        else if (event->m_State == dmEngine::STATE_RENDER_BEGIN)
        {
            GPUTraceBeginFrame(&service->m_GPUTrace);
        }
        else if (event->m_State == dmEngine::STATE_RENDER_END)
        {
            GPUTraceEndFrame(&service->m_GPUTrace);
        }
#endif
    }

    static dmExtension::Result RegisterExtension(dmExtension::HExtension extension)
    {
        dmExtension::SetAppInitializeFn(extension, AppInitialize);
        dmExtension::SetAppFinalizeFn(extension, AppFinalize);
        dmExtension::SetUpdateFn(extension, UpdateExtension);
        dmExtension::SetEventFn(extension, OnEvent);
        return dmExtension::RESULT_OK;
    }

    static dmExtension::Result UnregisterExtension(dmExtension::HExtension)
    {
        // All AppFinalize callbacks have now had a chance to remove their HTTP routes.
        if (g_OwnedService)
        {
            Delete(g_OwnedService);
            g_OwnedService = 0;
        }

        return dmExtension::RESULT_OK;
    }
}

DM_DECLARE_EXTENSION(EngineStateService, dmEngineService::RegisterExtension, dmEngineService::UnregisterExtension)
