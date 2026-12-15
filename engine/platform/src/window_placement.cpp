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

#include "window_placement.h"
#include "window_state.h"
#include <dlib/dstrings.h>
#include <dlib/log.h>
#include <dlib/path.h>
#include <dlib/sys.h>
#include <dlib/time.h>
#include <string.h>

struct WindowPlacement
{
    dmWindowState::State m_Normal;
    char                 m_Path[DMPATH_MAX_PATH];
    char                 m_ResetPath[DMPATH_MAX_PATH];
    char                 m_ResetToken[40];
    uint64_t             m_LastCheck;
    uint64_t             m_LastWrite;
    uint32_t             m_MonitorRevision;
    uint32_t             m_DeferredResizeCount;
    int32_t              m_ConfigWidth, m_ConfigHeight;
    uint8_t              m_HaveNormal : 1;
    uint8_t              m_CanWrite : 1;
    uint8_t              m_Ready : 1;
    uint8_t              m_NeedsCapture : 1;
    uint8_t              m_Dirty : 1;
    uint8_t              m_ResetPending : 1;
    uint8_t              m_ClampPending : 1;
    uint8_t              m_AdjustingGeometry : 1;
    uint8_t              m_ResizeDeferred : 1;
    uint8_t              m_Warned : 1;
};

namespace dmPlatform
{
    static uint32_t g_MonitorRevision;

    static bool SameRect(const dmWindowState::Rect& a, const dmWindowState::Rect& b)
    {
        return a.m_X == b.m_X && a.m_Y == b.m_Y && a.m_Width == b.m_Width && a.m_Height == b.m_Height;
    }

    static bool SameState(const dmWindowState::State& a, const dmWindowState::State& b)
    {
        return SameRect(a.m_Rect, b.m_Rect)
               && SameRect(a.m_Monitor.m_WorkArea, b.m_Monitor.m_WorkArea)
               && a.m_Monitor.m_NameHash == b.m_Monitor.m_NameHash
               && a.m_Monitor.m_ScaleX == b.m_Monitor.m_ScaleX && a.m_Monitor.m_ScaleY == b.m_Monitor.m_ScaleY
               && a.m_ConfigWidth == b.m_ConfigWidth && a.m_ConfigHeight == b.m_ConfigHeight
               && a.m_HasPosition == b.m_HasPosition && !strcmp(a.m_ResetToken, b.m_ResetToken);
    }

    void InitWindowPlacement(HWindow window, const WindowCreateParams& params)
    {
        const char* prefix = params.m_StorePlacement ? dmSys::GetEnv("DM_WINDOW_STATE") : 0;
        if (!prefix || !prefix[0])
        {
            return;
        }

        WindowPlacement* placement = new WindowPlacement;
        memset(placement, 0, sizeof(*placement));
        int length = dmSnPrintf(placement->m_Path, sizeof(placement->m_Path), "%s-%s.ini", prefix, GetPlacementBackendName(window));
        if (length < 0 || (uint32_t) length >= sizeof(placement->m_Path))
        {
            dmLogWarning("Editor window state path is too long.");
            delete placement;
            return;
        }

        char directory[DMPATH_MAX_PATH];
        dmPath::Dirname(prefix, directory, sizeof(directory));
        dmPath::Concat(directory, "reset-size", placement->m_ResetPath, sizeof(placement->m_ResetPath));
        dmWindowState::ReadResetToken(placement->m_ResetPath, placement->m_ResetToken, sizeof(placement->m_ResetToken));
        dmWindowState::LoadResult result = dmWindowState::Load(placement->m_Path, &placement->m_Normal);
        placement->m_HaveNormal = result == dmWindowState::LOAD_OK;
        placement->m_CanWrite = result != dmWindowState::LOAD_UNSUPPORTED_VERSION;
        placement->m_ConfigWidth = params.m_Width;
        placement->m_ConfigHeight = params.m_Height;
        placement->m_LastWrite = dmTime::GetMonotonicTime();
        placement->m_MonitorRevision = g_MonitorRevision;
        GetPlacementStorage(window) = placement;
    }

    const char* GetWindowPlacementPath(HWindow window)
    {
        WindowPlacement* placement = GetPlacementStorage(window);
        return placement ? placement->m_Path : 0;
    }

    bool RestoreWindowPlacement(HWindow window)
    {
        WindowPlacement* placement = GetPlacementStorage(window);
        if (!placement || !placement->m_HaveNormal || !NormalPlacementWindow(window))
        {
            return false;
        }

        const dmWindowState::State& saved = placement->m_Normal;
        bool restore_size = dmWindowState::RestoreSize(saved, placement->m_ConfigWidth, placement->m_ConfigHeight, placement->m_ResetToken);
        return RestorePlacementGeometry(window, saved, restore_size);
    }

    void WindowPlacementMonitorsChanged()
    {
        ++g_MonitorRevision;
    }

    void WindowPlacementMonitorsChanged(HWindow window)
    {
        WindowPlacement* placement = GetPlacementStorage(window);
        if (placement)
        {
            placement->m_ClampPending = true;
            placement->m_NeedsCapture = true;
        }
    }

    void WindowPlacementChanged(HWindow window)
    {
        if (GetPlacementStorage(window))
        {
            GetPlacementStorage(window)->m_NeedsCapture = true;
        }
    }

    bool DeferWindowPlacementResize(HWindow window, uint32_t resize_count)
    {
        WindowPlacement* placement = GetPlacementStorage(window);
        if (!placement || !placement->m_AdjustingGeometry)
        {
            return false;
        }

        placement->m_ResizeDeferred = true;
        placement->m_DeferredResizeCount = resize_count;
        return true;
    }

    bool TakeWindowPlacementResize(HWindow window, uint32_t resize_count)
    {
        WindowPlacement* placement = GetPlacementStorage(window);
        if (!placement || !placement->m_ResizeDeferred || placement->m_AdjustingGeometry)
        {
            return false;
        }

        placement->m_ResizeDeferred = false;
        // A later resize callback already reported the current drawable size.
        return placement->m_DeferredResizeCount == resize_count;
    }

    void WindowPlacementSizeRequested(HWindow window)
    {
        WindowPlacement* placement = GetPlacementStorage(window);
        // Renderer setup may adjust a hidden window before it is ready. That
        // must not acknowledge a reset requested during startup.
        if (!placement || !placement->m_Ready)
        {
            return;
        }

        // The editor writes the reset token before sending its resize message.
        // Consume it here so a delayed token check cannot undo that resize, or
        // a later explicit size request, with the dimensions cached at launch.
        dmWindowState::ReadResetToken(placement->m_ResetPath, placement->m_ResetToken, sizeof(placement->m_ResetToken));
        placement->m_ResetPending = false;
        placement->m_NeedsCapture = true;
    }

    void WindowPlacementShown(HWindow window)
    {
        if (GetPlacementStorage(window))
        {
            GetPlacementStorage(window)->m_Ready = true;
            GetPlacementStorage(window)->m_NeedsCapture = true;
        }
    }

    void UpdateWindowPlacement(HWindow window, bool flush)
    {
        WindowPlacement* placement = GetPlacementStorage(window);
        if (!placement || !placement->m_Ready || !placement->m_CanWrite)
        {
            return;
        }

        uint64_t now = dmTime::GetMonotonicTime();
        // Work area changes do not necessarily emit a window callback.
        bool check = flush || now - placement->m_LastCheck >= 250000;
        if (check)
        {
            char token[40];
            dmStrlCpy(token, placement->m_ResetToken, sizeof(token));
            dmWindowState::ReadResetToken(placement->m_ResetPath, token, sizeof(token));
            if (strcmp(token, placement->m_ResetToken))
            {
                dmStrlCpy(placement->m_ResetToken, token, sizeof(placement->m_ResetToken));
                placement->m_ResetPending = true;
            }

            placement->m_LastCheck = now;
        }

        if ((check || placement->m_NeedsCapture) && NormalPlacementWindow(window))
        {
            placement->m_NeedsCapture = false;
            if (placement->m_ResetPending || placement->m_ClampPending || placement->m_MonitorRevision != g_MonitorRevision)
            {
                // Native geometry changes may synchronously notify a listener that closes or reopens the window.
                // Finish capturing its placement before delivering the resize from the event pump.
                placement->m_AdjustingGeometry = true;
                if (placement->m_ResetPending)
                {
                    ApplyPlacementSize(window, placement->m_ConfigWidth, placement->m_ConfigHeight);
                    placement->m_ResetPending = false;
                }

                ClampWindowPlacement(window);
                placement->m_ClampPending = false;
                placement->m_AdjustingGeometry = false;
            }

            dmWindowState::State state = {};
            if (!ReadPlacementGeometry(window, &state, flush))
            {
                return;
            }

            state.m_ConfigWidth = placement->m_ConfigWidth;
            state.m_ConfigHeight = placement->m_ConfigHeight;
            dmStrlCpy(state.m_ResetToken, placement->m_ResetToken, sizeof(state.m_ResetToken));
            if (!placement->m_HaveNormal || !SameState(state, placement->m_Normal))
            {
                placement->m_Normal = state;
                placement->m_HaveNormal = true;
                placement->m_Dirty = true;
            }

            placement->m_MonitorRevision = g_MonitorRevision;
        }

        if (placement->m_Dirty && (flush || now - placement->m_LastWrite >= 500000))
        {
            if (dmWindowState::Save(placement->m_Path, placement->m_Normal))
            {
                placement->m_Dirty = false;
            }
            else if (!placement->m_Warned)
            {
                dmLogWarning("Could not save editor window state to '%s'.", placement->m_Path);
                placement->m_Warned = true;
            }

            placement->m_LastWrite = now;
        }
    }

    void DeleteWindowPlacement(HWindow window)
    {
        delete GetPlacementStorage(window);
        GetPlacementStorage(window) = 0;
    }

}
