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

#include "window.hpp"

#include <jc/ringbuffer.h>

namespace dmPlatform
{
    struct WindowFocusEvent
    {
        WindowFocusState*    m_State;
        FWindowFocusCallback m_Callback;
        void*                m_UserData;
        WindowPressedInput   m_Input;
        bool                 m_Focused;
    };

    // Focus transfers span windows, but each native event thread has its own delivery order.
    static thread_local jc::RingBuffer<WindowFocusEvent> g_PendingFocus;
    static thread_local WindowFocusEvent* g_ReportingFocus;

    WindowFocusState::~WindowFocusState()
    {
        if (g_ReportingFocus && g_ReportingFocus->m_State == this)
        {
            g_ReportingFocus->m_State = 0;
        }

        for (uint32_t i = g_PendingFocus.Size(); i > 0; --i)
        {
            if (g_PendingFocus[i - 1].m_State == this)
            {
                g_PendingFocus.Erase(i - 1);
            }
        }
    }

    void DispatchPendingWindowFocus()
    {
        if (g_ReportingFocus)
        {
            return;
        }

        while (!g_PendingFocus.Empty() && g_PendingFocus[0].m_State->m_DispatchEnabled)
        {
            // A callback may enqueue more events, close either window or poll again.
            WindowFocusEvent event = g_PendingFocus.Pop();
            g_ReportingFocus = &event;
            event.m_State->m_ReportedInput = &event.m_Input;
            event.m_Callback(event.m_UserData, event.m_Focused);
            if (event.m_State)
            {
                event.m_State->m_ReportedInput = 0;
            }

            g_ReportingFocus = 0;
        }
    }

    void WindowFocusChanged(WindowFocusState& state, const WindowCreateParams& params, bool focused, const WindowPressedInput& input)
    {
        if (params.m_FocusCallback && state.m_Focused != focused)
        {
            state.m_Focused = focused;
            if (state.m_DispatchEnabled && g_PendingFocus.Empty() && !g_ReportingFocus)
            {
                params.m_FocusCallback(params.m_FocusCallbackUserData, focused);
                return;
            }

            // Deliver startup callbacks after graphics initialization, with the input visible at the transition.
            if (g_PendingFocus.Full())
            {
                g_PendingFocus.OffsetCapacity(4);
            }

            WindowFocusEvent event = { &state, params.m_FocusCallback, params.m_FocusCallbackUserData, input, focused };
            g_PendingFocus.Push(event);
        }
    }

}
