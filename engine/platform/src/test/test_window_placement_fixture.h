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

#ifndef DM_TEST_WINDOW_PLACEMENT_FIXTURE_H
#define DM_TEST_WINDOW_PLACEMENT_FIXTURE_H

#include <jc_test/jc_test.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <dlib/dstrings.h>
#include <dlib/path.h>
#include <dlib/sys.h>
#include <dlib/time.h>
#include "../window_placement.h"
#include "test_window_placement_native.h"
#include "../window_state.h"

inline void SetStateEnvironment(const char* value)
{
#if defined(_WIN32)
    _putenv_s("DM_WINDOW_STATE", value ? value : "");
#else
    if (value)
    {
        setenv("DM_WINDOW_STATE", value, 1);
    }
    else
    {
        unsetenv("DM_WINDOW_STATE");
    }

#endif
}

class WindowPlacementTest : public jc_test_base_class
{
    protected:
    HWindow            m_Window;
    char*              m_PreviousEnvironment;
    char               m_Path[DMPATH_MAX_PATH];
    WindowCreateParams m_Params;
    struct ResizeEvents
    {
        uint32_t m_Count;
        uint32_t m_Width;
        uint32_t m_Height;
    } m_ResizeEvents;

    static void OnResize(void* data, uint32_t width, uint32_t height)
    {
        ResizeEvents* events = (ResizeEvents*)data;
        ++events->m_Count;
        events->m_Width = width;
        events->m_Height = height;
    }

    void SetUp()
    {
        const char* value = dmSys::GetEnv("DM_WINDOW_STATE");
        m_PreviousEnvironment = value ? strdup(value) : 0;
        SetStateEnvironment("test-window-placement/player-0");
        dmSys::Mkdir("test-window-placement", 0755);
        remove("test-window-placement/reset-size");
        m_Window = dmPlatform::NewWindow();
        ASSERT_NE((HWindow)0, m_Window);
        const char* expected_backend = dmSys::GetEnv("DM_TEST_WINDOW_BACKEND");
        if (expected_backend)
        {
            ASSERT_STREQ(expected_backend, dmWindowTest::Backend());
        }

        dmSnPrintf(m_Path, sizeof(m_Path), "test-window-placement/player-0-%s.ini", dmWindowTest::Backend());
        remove(m_Path);
        WindowCreateParamsInitialize(&m_Params);
        m_Params.m_GraphicsApi = dmWindowTest::GraphicsApi();
        m_Params.m_StorePlacement = true;
        m_Params.m_Title = "Defold window placement test";
        m_Params.m_Width = 400;
        m_Params.m_Height = 300;
        m_Params.m_FocusOnShow = false;
        m_Params.m_Hidden = true;
    }

    void OpenAndShow()
    {
        ASSERT_EQ(WINDOW_RESULT_OK, dmPlatform::OpenWindow(m_Window, m_Params));
        dmPlatform::ShowWindow(m_Window);
        dmPlatform::PollEvents(m_Window);
    }

    void SetPosition(int x, int y)
    {
        if (!strcmp(dmWindowTest::Backend(), "wayland"))
        {
            return;
        }

        dmPlatform::SetWindowPosition(m_Window, x, y);
        uint64_t deadline = dmTime::GetMonotonicTime() + 5000000;
        int actual_x, actual_y;
        for (;;)
        {
            dmPlatform::PollEvents(m_Window);
            dmWindowTest::Position(m_Window, &actual_x, &actual_y);
            if ((actual_x == x && actual_y == y) || dmTime::GetMonotonicTime() >= deadline)
            {
                break;
            }
        }

        ASSERT_EQ(x, actual_x);
        ASSERT_EQ(y, actual_y);
    }

    void DestroyWindow()
    {
        if (m_Window)
        {
            if (dmPlatform::GetWindowStateParam(m_Window, WINDOW_STATE_OPENED))
            {
                dmPlatform::CloseWindow(m_Window);
            }

            dmPlatform::DeleteWindow(m_Window);
            m_Window = 0;
        }
    }

    void Recreate()
    {
        DestroyWindow();
        m_Window = dmPlatform::NewWindow();
        ASSERT_NE((HWindow)0, m_Window);
        OpenAndShow();
    }

    void TearDown()
    {
        DestroyWindow();
        remove(m_Path);
        remove("test-window-placement/reset-size");
        dmSys::Rmdir("test-window-placement");
        SetStateEnvironment(m_PreviousEnvironment);
        free(m_PreviousEnvironment);
    }

};

#endif
