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

#include "mock_win32_joystick.h"
#define JC_TEST_IMPLEMENTATION
#include <jc_test/jc_test.h>
#include "../hid.h"

class Win32GamepadTest : public jc_test_base_class
{
    protected:
    static bool OnConnection(uint32_t index, bool connected, void* data)
    {
        return true;
    }

    void SetUp()
    {
        InitMockDirectInput();
        g_DirectStatus = DI_NOTATTACHED;
        m_Window = dmPlatform::NewWindow();
        ASSERT_TRUE(m_Window);
        WindowCreateParams params;
        WindowCreateParamsInitialize(&params);
        params.m_GraphicsApi = WINDOW_GRAPHICS_API_DIRECTX;
        params.m_Hidden = true;
        ASSERT_EQ(WINDOW_RESULT_OK, dmPlatform::OpenWindow(m_Window, params));

        dmHID::NewContextParams hid_params;
        m_Context = dmHID::NewContext(hid_params);
        dmHID::SetWindow(m_Context, m_Window);
        dmHID::SetGamepadConnectivityCallback(m_Context, OnConnection, this);
        ASSERT_TRUE(dmHID::Init(m_Context));
        m_Gamepad = dmHID::GetGamepad(m_Context, 0);
    }

    void TearDown()
    {
        dmHID::Final(m_Context);
        dmHID::DeleteContext(m_Context);
        dmPlatform::DeleteWindow(m_Window);
        g_DirectInput = 0;
    }

    void ConnectDirectInput()
    {
        g_DirectStatus = DI_OK;
        SendMessageW(dmPlatform::GetWindowsHWND(m_Window), WM_DEVICECHANGE, 0, 0);
        dmHID::Update(m_Context);
    }

    HWindow         m_Window;
    dmHID::HContext m_Context;
    dmHID::HGamepad m_Gamepad;
};

// Unplugging between separate control reads used to leave a hat count with no buttons to remap.
TEST_F(Win32GamepadTest, OneSamplePerUpdate)
{
    ConnectDirectInput();
    ASSERT_TRUE(dmHID::IsGamepadConnected(m_Gamepad));
    EXPECT_EQ(1U, g_DirectReads);
    g_DirectReads = 0;
    dmHID::Update(m_Context);
    EXPECT_EQ(1U, g_DirectReads);
    dmHID::GamepadPacket packet;
    ASSERT_TRUE(dmHID::GetGamepadPacket(m_Gamepad, &packet));
    EXPECT_TRUE(packet.m_GamepadConnected);
    EXPECT_EQ(1.0f, packet.m_Axis[0]);
    EXPECT_EQ(2U, packet.m_Hat[0]);
    EXPECT_TRUE(dmHID::GetGamepadButton(&packet, 3));
    EXPECT_TRUE(dmHID::GetGamepadButton(&packet, 4));

    g_DirectRead = DIERR_INPUTLOST;
    g_DirectStatus = DI_NOTATTACHED;
    dmHID::Update(m_Context);
    EXPECT_FALSE(dmHID::IsGamepadConnected(m_Gamepad));
    ASSERT_TRUE(dmHID::GetGamepadPacket(m_Gamepad, &packet));
    EXPECT_TRUE(packet.m_GamepadDisconnected);
    EXPECT_EQ(0U, dmHID::GetGamepadAxisCount(m_Gamepad));
    EXPECT_EQ(0U, dmHID::GetGamepadHatCount(m_Gamepad));
    EXPECT_EQ(0U, dmHID::GetGamepadButtonCount(m_Gamepad));
    EXPECT_EQ(0.0f, packet.m_Axis[0]);
    EXPECT_EQ(0U, packet.m_Hat[0]);
    EXPECT_EQ(0U, packet.m_Buttons[0]);
}

int main(int argc, char** argv)
{
    jc_test_init(&argc, argv);
    return jc_test_run_all();
}
