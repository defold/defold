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

#include "window_geometry.h"
#include <dlib/math.h>

namespace dmPlatform
{
    using WindowPlacement::Rect;
    using WindowPlacement::Monitor;

    const char* GetPlacementBackendName(HWindow)
    {
        return "win32";
    }

    static bool Usable(const Monitor& monitor)
    {
        return monitor.m_WorkArea.m_Width > 0 && monitor.m_WorkArea.m_Height > 0 &&
               monitor.m_ScaleX > 0 && monitor.m_ScaleY > 0;
    }

    bool ReadPlacementGeometry(HWindow window, WindowPlacement::State* state, bool)
    {
        state->m_Rect = Win32ClientRect(window);
        if (state->m_Rect.m_Width <= 0 || state->m_Rect.m_Height <= 0)
        {
            return false;
        }

        float scale = Win32WindowScale(window);
        if (scale <= 0 || !Win32GetMonitor(state->m_Rect, &state->m_Monitor) || !Usable(state->m_Monitor))
        {
            return false;
        }

        state->m_Monitor.m_ScaleX = state->m_Monitor.m_ScaleY = scale;
        state->m_HasPosition = true;
        return true;
    }

    static bool Clamp(HWindow window, Rect rect, const Rect& work)
    {
        Win32Frame frame = Win32FrameInsets(window);
        WindowPlacement::ClampPosition(&rect, work, frame.m_Left, frame.m_Top, frame.m_Right, frame.m_Bottom);
        Rect current = Win32ClientRect(window);
        if (current.m_X != rect.m_X || current.m_Y != rect.m_Y)
        {
            return Win32MoveClient(window, rect.m_X, rect.m_Y);
        }

        return true;
    }

    bool RestorePlacementGeometry(HWindow window, const WindowPlacement::State& saved, bool restore_size)
    {
        if (!saved.m_HasPosition)
        {
            if (restore_size)
            {
                ApplyPlacementSize(window, saved.m_Rect.m_Width, saved.m_Rect.m_Height);
            }

            return true;
        }

        dmArray<Monitor> candidates;
        Win32GetDisplays(candidates);
        uint32_t count = 0;
        for (uint32_t i = 0; i < candidates.Size(); ++i)
        {
            if (Usable(candidates[i]))
            {
                candidates[count++] = candidates[i];
            }
        }

        candidates.SetSize(count);

        if (candidates.Empty())
        {
            return false;
        }

        const Monitor& target = candidates[WindowPlacement::SelectMonitor(saved, candidates.Begin(), candidates.Size())];
        Rect rect = WindowPlacement::RestoreRect(saved, target, true);
        Win32MoveClient(window, rect.m_X, rect.m_Y);
        if (restore_size)
        {
            ApplyPlacementSize(window, rect.m_Width, rect.m_Height);
        }
        else
        {
            Rect current = Win32ClientRect(window);
            rect.m_Width = current.m_Width;
            rect.m_Height = current.m_Height;
        }

        Clamp(window, rect, target.m_WorkArea);
        // A resize or clamp can synchronously cross a DPI boundary. Reconcile with the final frame.
        Rect current = Win32ClientRect(window);
        if (!restore_size)
        {
            // Keep the first clamp's clearance if the window shrank, and allow for growth at higher DPI.
            rect.m_Width = dmMath::Max(rect.m_Width, current.m_Width);
            rect.m_Height = dmMath::Max(rect.m_Height, current.m_Height);
        }
        else if (current.m_Width != rect.m_Width || current.m_Height != rect.m_Height)
        {
            ApplyPlacementSize(window, rect.m_Width, rect.m_Height);
        }

        Clamp(window, rect, target.m_WorkArea);
        return true;
    }

    void ClampWindowPlacement(HWindow window)
    {
        if (!GetPlacementStorage(window) || !NormalPlacementWindow(window))
        {
            return;
        }

        Rect rect = Win32ClientRect(window);
        Monitor monitor = {};
        if (Win32GetMonitor(rect, &monitor) && Usable(monitor) && Clamp(window, rect, monitor.m_WorkArea))
        {
            Clamp(window, Win32ClientRect(window), monitor.m_WorkArea);
        }
    }

}
