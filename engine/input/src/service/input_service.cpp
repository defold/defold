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

#include "input_service.h"
#include "input_service_openapi.h"
#include "input.h"
#include <dlib/dstrings.h>
#include <dlib/json.hpp>
#include <dlib/log.h>
#include <dlib/utf8.h>
#include <dlib/webserver.h>
#include <dmsdk/resource/resource.h>
#include <engine.h>
#include <platform/platform_service.h>
#include <stdlib.h>
#include <string.h>

namespace dmInputService
{
    static const uint32_t MAX_PENDING = 32;
    static const uint32_t MAX_HISTORY = 128;
    static const uint32_t MAX_TEXT_BYTES = 4096;
    static const uint32_t MAX_BODY_BYTES = 8192;
    static const uint32_t DEFAULT_LEASE_MS = 5000;
    static const uint32_t MAX_DURATION_MS = 60000;

    enum Kind
    {
        CLICK,
        KEY,
        TEXT
    };

    enum State
    {
        ACCEPTED,
        STARTED,
        CANCELLING,
        RELEASED,
        CANCELLED,
        FAILED
    };

    struct Owner
    {
        char m_Client[65];
        char m_Session[65];
    };

    struct Receipt
    {
        Owner       m_Owner;
        char        m_Request[65];
        uint32_t    m_Id;
        Kind        m_Kind;
        State       m_State;
        uint32_t    m_AcceptedFrame;
        uint32_t    m_StartFrame;
        uint32_t    m_ReleaseFrame;
        uint64_t    m_AcceptedTime;
        uint64_t    m_StartTime;
        uint64_t    m_ReleaseTime;
        const char* m_Reason;
        bool        m_Started;
        bool        m_Released;
    };

    struct Action
    {
        Receipt            m_Receipt;
        uint32_t           m_X;
        uint32_t           m_Y;
        char               m_Revision[dmPlatformService::MAX_REVISION_LENGTH];
        dmHID::MouseButton m_Button;
        dmHID::Key         m_Key;
        uint32_t           m_HoldMs;
        char*              m_Text;
        uint32_t           m_Offset;
        uint32_t           m_Length;
    };

    struct Service
    {
        dmWebServer::HServer        m_Server;
        dmEngine::HEngine           m_Engine;
        dmHID::HContext             m_Hid;
        dmInput::HContext           m_Input;
        dmInput::InputProvider      m_Provider;
        uint64_t                    m_ApplyTime;
        bool                        m_Release;
        bool                        m_HasMousePosition;
        int32_t                     m_PhysicalX;
        int32_t                     m_PhysicalY;
        uint32_t                    m_LastMouseFrame;
        dmPlatformService::HService m_Platform;
        FGetTime                    m_GetTime;
        Owner                       m_Controller;
        uint64_t                    m_LeaseDeadline;
        uint32_t                    m_LeaseMs;
        uint32_t                    m_Sequence;
        Action                      m_Queue[MAX_PENDING];
        uint32_t                    m_Count;
        Receipt                     m_History[MAX_HISTORY];
        uint32_t                    m_NextHistory;
    };

    static bool SameOwner(const Owner& a, const Owner& b)
    {
        return !strcmp(a.m_Client, b.m_Client) && !strcmp(a.m_Session, b.m_Session);
    }

    static void Finish(Service* service, uint32_t index, State state, const char* reason)
    {
        Action& action = service->m_Queue[index];
        action.m_Receipt.m_State = state;
        action.m_Receipt.m_Reason = reason;
        service->m_History[service->m_NextHistory] = action.m_Receipt;
        service->m_NextHistory = (service->m_NextHistory + 1) % MAX_HISTORY;
        free(action.m_Text);
        --service->m_Count;
        memmove(&action, &action + 1, (service->m_Count - index) * sizeof(Action));
        if (!service->m_Count)
        {
            dmInput::SetPendingInput(service->m_Input, 0);
        }
    }

    static void Cancel(Service* service, uint32_t index, const char* reason)
    {
        Receipt& receipt = service->m_Queue[index].m_Receipt;
        if (receipt.m_State == ACCEPTED)
        {
            Finish(service, index, CANCELLED, reason);
        }
        else if (receipt.m_State == STARTED)
        {
            // Reserve the next binding update for the up edge, even if a
            // successor has already acquired control while simulation was paused.
            receipt.m_State = CANCELLING;
            receipt.m_Reason = reason;
        }
    }

    static uint32_t Flush(Service* service, const char* reason)
    {
        uint32_t count = 0;
        for (uint32_t i = service->m_Count; i > 0; --i)
        {
            Receipt& receipt = service->m_Queue[i - 1].m_Receipt;
            if (SameOwner(service->m_Controller, receipt.m_Owner) && receipt.m_State != CANCELLING)
            {
                Cancel(service, i - 1, reason);
                ++count;
            }
        }

        service->m_LeaseDeadline = 0;
        return count;
    }

    static void Expire(Service* service, uint64_t now)
    {
        if (service->m_LeaseDeadline && now >= service->m_LeaseDeadline)
        {
            Flush(service, "lease_expired");
        }
    }

    static bool ObserveDrawable(Service* service, dmPlatformService::WindowObservation* window)
    {
        if (!service->m_Platform)
        {
            return false;
        }

        dmPlatformService::Observe(service->m_Platform, window);
        return window->m_Metrics.m_DrawableAvailable;
    }

    struct PointError
    {
        int         m_Status;
        const char* m_Code;
    };

    static const PointError* CheckPoint(Service* service, const Action& action)
    {
        static const PointError unavailable = { 501, "drawable_unavailable" };
        static const PointError changed = { 409, "window_revision_changed" };
        static const PointError outside = { 400, "outside_drawable" };
        dmPlatformService::WindowObservation window;
        if (!ObserveDrawable(service, &window))
        {
            return &unavailable;
        }

        if (action.m_Revision[0] && strcmp(action.m_Revision, window.m_Revision))
        {
            return &changed;
        }

        if (action.m_X >= window.m_Metrics.m_DrawableWidth || action.m_Y >= window.m_Metrics.m_DrawableHeight)
        {
            return &outside;
        }

        return 0;
    }

    static bool Available(Service* service, Kind kind)
    {
        if (kind == CLICK)
        {
            return dmHID::IsMouseConnected(dmHID::GetMouse(service->m_Hid, 0));
        }

        return dmHID::IsKeyboardConnected(dmHID::GetKeyboard(service->m_Hid, 0));
    }

    static uint32_t AppendText(dmHID::TextPacket* packet, const char* text, uint32_t length)
    {
        uint32_t available = sizeof(packet->m_Text) - 1 - packet->m_Size;
        uint32_t count = dmUtf8::Validate(text, length < available ? length : available);
        memcpy(packet->m_Text + packet->m_Size, text, count);
        packet->m_Size += count;
        packet->m_Text[packet->m_Size] = 0;
        return count;
    }

    static bool Apply(void* user_data, dmInput::HBinding binding, const dmInput::BindingPackets& packets)
    {
        Service* service = (Service*)user_data;
        uint64_t now = service->m_GetTime();
        Expire(service, now);
        if (!service->m_Count)
        {
            return false;
        }

        Action& action = service->m_Queue[0];
        Receipt& receipt = action.m_Receipt;
        const PointError* error = receipt.m_Kind == CLICK && !receipt.m_Started ? CheckPoint(service, action) : 0;
        if (error || !Available(service, receipt.m_Kind))
        {
            Finish(service, 0, FAILED, error ? error->m_Code : "device_unavailable");
            return false;
        }

        bool cancel = receipt.m_State == CANCELLING;
        service->m_ApplyTime = now;
        service->m_Release = receipt.m_Started && (cancel || now - receipt.m_StartTime >= (uint64_t)action.m_HoldMs * 1000);
        if (receipt.m_Kind == CLICK)
        {
            if (!packets.m_Mouse)
            {
                service->m_HasMousePosition = false;
                return true;
            }

            // Consecutive clicks leave no native update between them. Keep the
            // original position until a frame resolves the physical packet.
            if (!service->m_HasMousePosition || service->m_LastMouseFrame != dmEngine::GetFrameCount(service->m_Engine))
            {
                service->m_PhysicalX = packets.m_Mouse->m_PositionX;
                service->m_PhysicalY = packets.m_Mouse->m_PositionY;
                service->m_HasMousePosition = true;
            }

            dmHID::SetPacketMousePosition(packets.m_Mouse, action.m_X, action.m_Y);
            if (service->m_Release)
            {
                // The release is at the press point, even when the physical cursor moved.
                dmInput::SetPreviousMousePosition(binding, action.m_X, action.m_Y);
            }
            else
            {
                dmHID::SetPacketMouseButton(packets.m_Mouse, action.m_Button, true);
            }
        }
        else if (receipt.m_Kind == KEY)
        {
            // Releasing the injected key must leave a physical press intact.
            if (!service->m_Release && packets.m_Keyboard)
            {
                dmHID::SetPacketKey(packets.m_Keyboard, action.m_Key, true);
            }
        }
        else if (cancel || !packets.m_Text || !dmInput::HasTextTrigger(binding, dmInputDDF::TEXT))
        {
            service->m_Release = true;
        }
        else
        {
            uint32_t appended = AppendText(packets.m_Text, action.m_Text + action.m_Offset, action.m_Length - action.m_Offset);
            if (!appended)
            {
                return false;
            }

            action.m_Offset += appended;
            service->m_Release = action.m_Offset == action.m_Length;
        }

        return true;
    }

    static void OnApplied(void* user_data, dmInput::HBinding binding)
    {
        Service* service = (Service*)user_data;
        uint64_t now = service->m_ApplyTime;
        Action& action = service->m_Queue[0];
        Receipt& receipt = action.m_Receipt;

        // Match screenshot numbering. /state counts previously completed frames.
        uint32_t frame = dmEngine::GetFrameCount(service->m_Engine) + 1;
        if (receipt.m_Kind == CLICK && service->m_HasMousePosition)
        {
            service->m_LastMouseFrame = frame;
            dmInput::SetPreviousMousePosition(binding, service->m_PhysicalX, service->m_PhysicalY);
        }

        if (!receipt.m_Started)
        {
            receipt.m_Started = true;
            receipt.m_StartFrame = frame;
            receipt.m_StartTime = now;
            receipt.m_State = STARTED;
        }

        if (service->m_Release)
        {
            receipt.m_Released = true;
            receipt.m_ReleaseFrame = frame;
            receipt.m_ReleaseTime = now;
            Finish(service, 0, receipt.m_State == CANCELLING ? CANCELLED : RELEASED, receipt.m_Reason);
        }
    }

    static void BeginResponse(dmWebServer::Request* request, int status)
    {
        dmWebServer::SetStatusCode(request, status);
        dmWebServer::SendAttribute(request, "Content-Type", "application/json");
        dmWebServer::SendAttribute(request, "Cache-Control", "no-store");
    }

    static void Send(dmWebServer::Request* request, const char* text)
    {
        dmWebServer::Send(request, text, strlen(text));
    }

    static void Error(dmWebServer::Request* request, int status, const char* code, const char* message, const char* allow)
    {
        // Only service-owned constants appear in errors.
        char body[384];
        dmSnPrintf(body, sizeof(body), "{\"error\":{\"code\":\"%s\",\"message\":\"%s\"}}", code, message);
        BeginResponse(request, status);
        if (allow)
        {
            dmWebServer::SendAttribute(request, "Allow", allow);
        }

        Send(request, body);
    }

    static void SendCapabilities(Service* service, dmWebServer::Request* request)
    {
        dmPlatformService::WindowObservation window;
        bool click = Available(service, CLICK) && ObserveDrawable(service, &window);
        bool key = Available(service, KEY);
        char body[384];
        dmSnPrintf(body, sizeof(body), "{\"version\":1,\"click\":%s,\"key\":%s,\"text\":%s,"
                   "\"coordinates\":\"drawable\",\"origin\":\"top-left\",\"max_pending\":%u,\"max_history\":%u,"
                   "\"max_text_bytes\":%u,\"default_lease_ms\":%u,\"max_lease_ms\":%u,\"max_hold_ms\":%u}",
                   click ? "true" : "false", key ? "true" : "false", key ? "true" : "false",
                   MAX_PENDING, MAX_HISTORY, MAX_TEXT_BYTES, DEFAULT_LEASE_MS, MAX_DURATION_MS, MAX_DURATION_MS);
        BeginResponse(request, 200);
        Send(request, body);
    }

    static void SendReceipt(dmWebServer::Request* request, const Receipt& receipt, uint32_t position)
    {
        static const char* const kinds[] = { "click", "key", "text" };
        static const char* const states[] = { "accepted", "started", "cancelling", "released", "cancelled", "failed" };
        char start[96] = "\"start_frame\":null,\"start_time_us\":null";
        char release[96] = "\"release_frame\":null,\"release_time_us\":null";
        if (receipt.m_Started)
        {
            dmSnPrintf(start, sizeof(start), "\"start_frame\":%u,\"start_time_us\":%llu", receipt.m_StartFrame, (unsigned long long)receipt.m_StartTime);
        }

        if (receipt.m_Released)
        {
            dmSnPrintf(release, sizeof(release), "\"release_frame\":%u,\"release_time_us\":%llu", receipt.m_ReleaseFrame, (unsigned long long)receipt.m_ReleaseTime);
        }

        // Identifiers use a bounded ASCII token alphabet. Never echo text input.
        char body[768];
        dmSnPrintf(body, sizeof(body), "{\"input_id\":%u,\"kind\":\"%s\",\"state\":\"%s\",\"queue_position\":%u,"
                   "\"client_id\":\"%s\",\"session_id\":\"%s\",\"request_id\":\"%s\",\"accepted_frame\":%u,"
                   "\"accepted_time_us\":%llu,%s,%s,\"reason\":%s%s%s}",
                   receipt.m_Id, kinds[receipt.m_Kind], states[receipt.m_State], position,
                   receipt.m_Owner.m_Client, receipt.m_Owner.m_Session, receipt.m_Request, receipt.m_AcceptedFrame,
                   (unsigned long long)receipt.m_AcceptedTime, start, release,
                   receipt.m_Reason ? "\"" : "", receipt.m_Reason ? receipt.m_Reason : "null", receipt.m_Reason ? "\"" : "");
        Send(request, body);
    }

    static void Status(Service* service, dmWebServer::Request* request, uint32_t id)
    {
        for (uint32_t i = 0; i < service->m_Count; ++i)
        {
            if (service->m_Queue[i].m_Receipt.m_Id == id)
            {
                BeginResponse(request, 200);
                SendReceipt(request, service->m_Queue[i].m_Receipt, i + 1);
                return;
            }
        }

        for (uint32_t i = 0; i < MAX_HISTORY; ++i)
        {
            if (service->m_History[i].m_Id == id)
            {
                BeginResponse(request, 200);
                SendReceipt(request, service->m_History[i], 0);
                return;
            }
        }

        if (id <= service->m_Sequence)
        {
            Error(request, 410, "expired_input", "Input receipt is no longer retained", 0);
        }
        else
        {
            Error(request, 404, "input_not_found", "Unknown input ID", 0);
        }
    }

    static bool Token(const char* value, char* output, uint32_t capacity)
    {
        const char* allowed = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789_.:-";
        if (!value || !value[0] || strlen(value) >= capacity || value[strspn(value, allowed)])
        {
            return false;
        }

        dmStrlCpy(output, value, capacity);
        return true;
    }

    enum Route
    {
        CONFIGURE, SUBMIT_CLICK, SUBMIT_KEY, SUBMIT_TEXT, CANCEL, FLUSH
    };

    static bool AllowedField(Route route, const char* field)
    {
        if (!strcmp(field, "client_id") || !strcmp(field, "session_id"))
        {
            return true;
        }

        if (!strcmp(field, "request_id"))
        {
            return route == SUBMIT_CLICK || route == SUBMIT_KEY || route == SUBMIT_TEXT;
        }

        switch (route)
        {
            case CONFIGURE:
            {
                return !strcmp(field, "lease_ms");
            }
            case SUBMIT_CLICK:
            {
                return !strcmp(field, "x") || !strcmp(field, "y") || !strcmp(field, "button") || !strcmp(field, "expected_window_revision");
            }
            case SUBMIT_KEY:
            {
                return !strcmp(field, "key") || !strcmp(field, "hold_ms");
            }
            case SUBMIT_TEXT:
            {
                return !strcmp(field, "text");
            }
            case CANCEL:
            {
                return !strcmp(field, "input_id");
            }
            case FLUSH:
            {
                return false;
            }
        }

        return false;
    }

    static bool ReadRequest(dmWebServer::Request* request, Route route, dmJson::Document& json, Action* action)
    {
        if (request->m_ContentLength > MAX_BODY_BYTES)
        {
            dmWebServer::CloseConnection(request);
            Error(request, 413, "body_too_large", "Input requests are limited to 8192 bytes", 0);
            return false;
        }

        if (!dmWebServer::HasJsonContentType(request))
        {
            dmWebServer::CloseConnection(request);
            Error(request, 400, "invalid_content_type", "Use application/json", 0);
            return false;
        }

        char body[MAX_BODY_BYTES + 1];
        dmWebServer::Result result = dmWebServer::ReceiveBuffered(request, body, sizeof(body));
        if (result == dmWebServer::RESULT_TRY_AGAIN)
        {
            return false;
        }

        if (result != dmWebServer::RESULT_OK)
        {
            dmWebServer::CloseConnection(request);
            Error(request, 400, "invalid_body", "Unable to read the input request", 0);
            return false;
        }

        if (!json.Parse(body, request->m_ContentLength, 0, dmJson::PARSE_DECODE_VALUES) || json.Get(0).m_Type != dmJson::TYPE_OBJECT)
        {
            Error(request, 400, "invalid_body", "Expected a JSON object with unique fields", 0);
            return false;
        }

        for (int field = json.Get(0).m_Container.m_First; field >= 0; field = json.Get(field).m_Next)
        {
            if (!AllowedField(route, json.Name(field)))
            {
                Error(request, 400, "unknown_field", "Unexpected input request field", 0);
                return false;
            }
        }

        Owner& owner = action->m_Receipt.m_Owner;
        int correlation = json.Field(0, "request_id");
        if (!Token(json.String(json.Field(0, "client_id"), 0), owner.m_Client, sizeof(owner.m_Client)) ||
            !Token(json.String(json.Field(0, "session_id"), 0), owner.m_Session, sizeof(owner.m_Session)) ||
            (correlation >= 0 && !Token(json.String(correlation, 0), action->m_Receipt.m_Request, sizeof(action->m_Receipt.m_Request))))
        {
            Error(request, 400, "invalid_identity", "Supply client_id and session_id as 1-64 character tokens and optionally request_id on actions", 0);
            return false;
        }

        return true;
    }

    static bool ParseAction(Service* service, dmWebServer::Request* request, Route route, const dmJson::Document& json, Action* action)
    {
        if (route == SUBMIT_CLICK)
        {
            action->m_Receipt.m_Kind = CLICK;
            int revision = json.Field(0, "expected_window_revision");
            if (!json.UnsignedInteger(json.Field(0, "x"), &action->m_X) || action->m_X > INT16_MAX ||
                !json.UnsignedInteger(json.Field(0, "y"), &action->m_Y) || action->m_Y > INT16_MAX ||
                (revision >= 0 && !Token(json.String(revision, 0), action->m_Revision, sizeof(action->m_Revision))))
            {
                Error(request, 400, "invalid_point", "Expected integer drawable coordinates in 0..32767 and an optional window revision", 0);
                return false;
            }

            int button = json.Field(0, "button");
            const char* name = button < 0 ? "left" : json.String(button, "");
            if (!strcmp(name, "left"))
            {
                action->m_Button = dmHID::MOUSE_BUTTON_LEFT;
            }
            else if (!strcmp(name, "right"))
            {
                action->m_Button = dmHID::MOUSE_BUTTON_RIGHT;
            }
            else if (!strcmp(name, "middle"))
            {
                action->m_Button = dmHID::MOUSE_BUTTON_MIDDLE;
            }
            else
            {
                Error(request, 400, "invalid_button", "Expected left, right or middle", 0);
                return false;
            }

            const PointError* error = CheckPoint(service, *action);
            if (error)
            {
                Error(request, error->m_Status, error->m_Code, "Check drawable size and revision with GET /window", 0);
                return false;
            }
        }
        else if (route == SUBMIT_KEY)
        {
            action->m_Receipt.m_Kind = KEY;
            const char* key = json.String(json.Field(0, "key"), 0);
            if (!key || !dmInput::FindKey(key, &action->m_Key))
            {
                Error(request, 400, "unsupported_key", "Expected a named Defold key such as KEY_ENTER", 0);
                return false;
            }

            int hold = json.Field(0, "hold_ms");
            if (hold >= 0 && (!json.UnsignedInteger(hold, &action->m_HoldMs) || action->m_HoldMs > MAX_DURATION_MS))
            {
                Error(request, 400, "invalid_hold", "hold_ms must be an integer in 0..60000", 0);
                return false;
            }
        }
        else
        {
            action->m_Receipt.m_Kind = TEXT;
            const char* text = json.String(json.Field(0, "text"), 0);
            if (!text || !text[0] || strlen(text) > MAX_TEXT_BYTES)
            {
                Error(request, 400, "invalid_text", "Expected 1..4096 bytes of UTF-8 text", 0);
                return false;
            }

            action->m_Length = (uint32_t)strlen(text);
            if (dmUtf8::Validate(text, action->m_Length) != action->m_Length)
            {
                Error(request, 400, "invalid_text", "Expected valid UTF-8", 0);
                return false;
            }
        }

        if (!Available(service, action->m_Receipt.m_Kind))
        {
            Error(request, 501, "device_unavailable", "Input device unavailable. Check /input/capabilities", 0);
            return false;
        }

        return true;
    }

    static void Mutate(Service* service, dmWebServer::Request* request, Route route, uint64_t now)
    {
        Action action = {};
        dmJson::Document json(16);
        if (!ReadRequest(request, route, json, &action))
        {
            return;
        }

        const Owner& owner = action.m_Receipt.m_Owner;
        if (service->m_LeaseDeadline && !SameOwner(service->m_Controller, owner))
        {
            Error(request, 409, "input_controller_busy", "Another client or session controls input", 0);
            return;
        }

        if (route == CANCEL || route == FLUSH)
        {
            if (!service->m_LeaseDeadline)
            {
                Error(request, 409, "input_not_owned", "No active input lease", 0);
                return;
            }

            if (route == FLUSH)
            {
                uint32_t count = Flush(service, "flushed");
                char result[64];
                dmSnPrintf(result, sizeof(result), "{\"cancelled\":%u}", count);
                BeginResponse(request, 200);
                Send(request, result);
                return;
            }

            uint32_t id;
            if (!json.UnsignedInteger(json.Field(0, "input_id"), &id) || !id)
            {
                Error(request, 400, "invalid_id", "Supply a positive input_id", 0);
                return;
            }

            for (uint32_t i = 0; i < service->m_Count; ++i)
            {
                const Receipt& receipt = service->m_Queue[i].m_Receipt;
                if (receipt.m_Id == id && SameOwner(owner, receipt.m_Owner))
                {
                    Cancel(service, i, "cancelled_by_client");
                    Status(service, request, id);
                    return;
                }
            }

            Error(request, 404, "input_not_found", "No matching pending input for this owner", 0);
            return;
        }

        uint32_t lease_ms = service->m_LeaseDeadline ? service->m_LeaseMs : DEFAULT_LEASE_MS;
        if (route == CONFIGURE)
        {
            int lease = json.Field(0, "lease_ms");
            if (lease >= 0 && (!json.UnsignedInteger(lease, &lease_ms) || lease_ms < 100 || lease_ms > MAX_DURATION_MS))
            {
                Error(request, 400, "invalid_lease", "lease_ms must be an integer in 100..60000", 0);
                return;
            }
        }
        else
        {
            if (!ParseAction(service, request, route, json, &action))
            {
                return;
            }

            if (service->m_Count == MAX_PENDING || service->m_Sequence == UINT32_MAX)
            {
                Error(request, 409, "input_queue_full", "No input slot or ID available", 0);
                return;
            }

            if (route == SUBMIT_TEXT)
            {
                action.m_Text = (char*)malloc(action.m_Length + 1);
                if (!action.m_Text)
                {
                    Error(request, 500, "out_of_memory", "Failed to retain text", 0);
                    return;
                }

                memcpy(action.m_Text, json.String(json.Field(0, "text"), 0), action.m_Length + 1);
            }
        }

        // Failed validation and observer requests never acquire or renew control.
        service->m_Controller = owner;
        service->m_LeaseMs = lease_ms;
        service->m_LeaseDeadline = now + (uint64_t)lease_ms * 1000;
        if (route == CONFIGURE)
        {
            char result[64];
            dmSnPrintf(result, sizeof(result), "{\"lease_ms\":%u}", lease_ms);
            BeginResponse(request, 200);
            Send(request, result);
            return;
        }

        Receipt& receipt = action.m_Receipt;
        receipt.m_Id = ++service->m_Sequence;
        receipt.m_State = ACCEPTED;
        receipt.m_AcceptedFrame = dmEngine::GetFrameCount(service->m_Engine);
        receipt.m_AcceptedTime = now;
        service->m_Queue[service->m_Count++] = action;
        if (service->m_Count == 1)
        {
            dmInput::SetPendingInput(service->m_Input, &service->m_Provider);
        }

        char location[64];
        dmSnPrintf(location, sizeof(location), "/input/status/%u", receipt.m_Id);
        BeginResponse(request, 202);
        dmWebServer::SendAttribute(request, "Location", location);
        SendReceipt(request, receipt, service->m_Count);
    }

    static void Handler(void* context, dmWebServer::Request* request)
    {
        Service* service = (Service*)context;
        const char* path = request->m_Resource;
        const char* method = "POST";
        Route route = CONFIGURE;
        uint32_t id = 0;
        bool capabilities = !strcmp(path, "/input/capabilities");
        bool pending = !strcmp(path, "/input/pending");
        if (capabilities || pending)
        {
            method = "GET";
        }
        else if (!strncmp(path, "/input/status/", 14))
        {
            const char* number = path + 14;
            char* end;
            uint64_t value = strtoull(number, &end, 10);
            if (*number < '1' || *number > '9' || *end || value > UINT32_MAX)
            {
                dmWebServer::CloseConnection(request);
                Error(request, 404, "input_not_found", "Invalid input ID", 0);
                return;
            }

            id = (uint32_t)value;
            method = "GET";
        }
        else if (!strcmp(path, "/input/configure"))
        {
            method = "PUT";
        }
        else if (!strcmp(path, "/input/click"))
        {
            route = SUBMIT_CLICK;
        }
        else if (!strcmp(path, "/input/key"))
        {
            route = SUBMIT_KEY;
        }
        else if (!strcmp(path, "/input/text"))
        {
            route = SUBMIT_TEXT;
        }
        else if (!strcmp(path, "/input/cancel"))
        {
            route = CANCEL;
        }
        else if (!strcmp(path, "/input/flush"))
        {
            route = FLUSH;
        }
        else
        {
            dmWebServer::CloseConnection(request);
            Error(request, 404, "not_found", "Unknown input route", 0);
            return;
        }

        if (strcmp(request->m_Method, method))
        {
            dmWebServer::CloseConnection(request);
            Error(request, 405, "method_not_allowed", "Unsupported method for this route", method);
            return;
        }

        if ((capabilities || pending || id) && request->m_ContentLength)
        {
            dmWebServer::CloseConnection(request);
            Error(request, 400, "unexpected_body", "Input observations take no body", 0);
            return;
        }

        // The shared filter verifies any supplied identity before routing.
        if (!capabilities && !dmWebServer::GetHeader(request, "X-Engine-Instance"))
        {
            dmWebServer::CloseConnection(request);
            Error(request, 400, "missing_instance", "Supply X-Engine-Instance from /state", 0);
            return;
        }

        uint64_t now = service->m_GetTime();
        Expire(service, now);
        if (capabilities)
        {
            SendCapabilities(service, request);
        }
        else if (pending)
        {
            BeginResponse(request, 200);
            Send(request, "{\"pending\":[");
            for (uint32_t i = 0; i < service->m_Count; ++i)
            {
                if (i)
                {
                    Send(request, ",");
                }

                SendReceipt(request, service->m_Queue[i].m_Receipt, i + 1);
            }

            Send(request, "]}");
        }
        else if (id)
        {
            Status(service, request, id);
        }
        else
        {
            Mutate(service, request, route, now);
        }
    }

    bool Register(HContextRegistry registry, FGetTime get_time)
    {
        dmWebServer::HServer server = (dmWebServer::HServer)ContextRegistryGet(registry, WEBSERVER_CONTEXT_NAME);
        HResourceFactory factory = (HResourceFactory)ContextRegistryGet(registry, RESOURCE_FACTORY_CONTEXT_NAME);
        HResourceType type;
        if (!server || !factory || ContextRegistryGet(registry, CONTEXT_NAME) ||
            ResourceGetTypeFromExtension(factory, "input_bindingc", &type) != RESOURCE_RESULT_OK)
        {
            return false;
        }

        // All bindings loaded by this factory share the project's input context.
        dmInput::HContext input = (dmInput::HContext)ResourceTypeGetContext(type);
        if (!input)
        {
            return false;
        }

        Service* service = new Service();
        service->m_Input = input;
        service->m_Provider.m_UserData = service;
        service->m_Provider.m_Apply = Apply;
        service->m_Provider.m_OnApplied = OnApplied;
        service->m_GetTime = get_time;
        service->m_Engine = (dmEngine::HEngine)ContextRegistryGet(registry, ENGINE_CONTEXT_NAME);
        service->m_Server = server;
        service->m_Hid = (dmHID::HContext)ContextRegistryGet(registry, HID_CONTEXT_NAME);
        service->m_Platform = (dmPlatformService::HService)ContextRegistryGet(registry, dmPlatformService::CONTEXT_NAME);
        dmWebServer::HandlerParams handler = {};
        handler.m_Userdata = service;
        handler.m_Handler = Handler;
        if (dmWebServer::AddHandler(service->m_Server, "/input", &handler, INPUT_OPENAPI) != dmWebServer::RESULT_OK)
        {
            dmLogError("Failed to register the input service.");
            delete service;
            return false;
        }

        ContextRegistrySet(registry, CONTEXT_NAME, service);
        return true;
    }

    void Unregister(HContextRegistry registry)
    {
        Service* service = (Service*)ContextRegistryGet(registry, CONTEXT_NAME);
        if (!service)
        {
            return;
        }

        ContextRegistrySet(registry, CONTEXT_NAME, 0);
        if (service->m_Count)
        {
            dmInput::SetPendingInput(service->m_Input, 0);
        }

        dmWebServer::RemoveHandler(service->m_Server, "/input");
        for (uint32_t i = 0; i < service->m_Count; ++i)
        {
            free(service->m_Queue[i].m_Text);
        }

        delete service;
    }

}
