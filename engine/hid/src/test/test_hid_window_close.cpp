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

#include <platform/platform_window_win32.h>
#define JC_TEST_IMPLEMENTATION
#include <jc_test/jc_test.h>
#include "../hid.h"

struct CloseResponse
{
    int  m_Calls;
    bool m_Accept;
};

static int OnClose(void* data)
{
    CloseResponse* response = (CloseResponse*)data;
    ++response->m_Calls;
    return response->m_Accept;
}

// A close delivered inside HID polling must skip sampling if accepted and still sample after a veto.
TEST(HIDWindow, CloseDuringUpdate)
{
    for (int accept = 0; accept <= 1; ++accept)
    {
        HWindow window = dmPlatform::NewWindow();
        ASSERT_TRUE(window);
        CloseResponse response = {};
        response.m_Accept = accept != 0;
        WindowCreateParams params;
        WindowCreateParamsInitialize(&params);
        params.m_GraphicsApi = WINDOW_GRAPHICS_API_VULKAN;
        params.m_Hidden = true;
        params.m_CloseCallback = OnClose;
        params.m_CloseCallbackUserData = &response;
        ASSERT_EQ(WINDOW_RESULT_OK, dmPlatform::OpenWindow(window, params));

        dmHID::NewContextParams hid_params;
        hid_params.m_IgnoreGamepads = true;
        dmHID::HContext hid = dmHID::NewContext(hid_params);
        dmHID::SetWindow(hid, window);
        ASSERT_TRUE(dmHID::Init(hid));
        ASSERT_TRUE(PostMessageW(dmPlatform::GetWindowsHWND(window), WM_CLOSE, 0, 0));
        EXPECT_EQ(0, response.m_Calls);
        bool changed = dmHID::Update(hid);
        EXPECT_EQ(1, response.m_Calls);
        EXPECT_EQ(!response.m_Accept, dmPlatform::GetWindowStateParam(window, WINDOW_STATE_OPENED) != 0);
        EXPECT_EQ(!response.m_Accept, dmHID::IsKeyboardConnected(dmHID::GetKeyboard(hid, 0)));
        EXPECT_EQ(!response.m_Accept, dmHID::IsMouseConnected(dmHID::GetMouse(hid, 0)));
        if (response.m_Accept)
        {
            EXPECT_FALSE(changed);
        }

        dmHID::Final(hid);
        dmHID::DeleteContext(hid);
        dmPlatform::DeleteWindow(window);
    }
}

int main(int argc, char** argv)
{
    jc_test_init(&argc, argv);
    return jc_test_run_all();
}
