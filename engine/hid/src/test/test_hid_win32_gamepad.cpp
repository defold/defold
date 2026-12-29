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
        if (connected)
        {
            Win32GamepadTest* test = (Win32GamepadTest*)data;
            dmHID::HGamepad gamepad = dmHID::GetGamepad(test->m_Context, index);
            test->m_MappingSupport = dmHID::GetGamepadMappingSupport(test->m_Context, gamepad);
            dmHID::GetGamepadDeviceName(test->m_Context, gamepad, test->m_Name);
        }

        return true;
    }

    void SetUp()
    {
        InitMockJoystickContext();
        g_Mock.m_DirectStatus = DI_NOTATTACHED;
        m_MappingSupport = 0;
        m_Name[0] = 0;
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
    }

    void ConnectDirectInput()
    {
        g_Mock.m_DirectRead = DI_OK;
        g_Mock.m_DirectStatus = DI_OK;
        SendMessageW(dmPlatform::GetWindowsHWND(m_Window), WM_DEVICECHANGE, 0, 0);
        dmHID::Update(m_Context);
    }

    HWindow         m_Window;
    dmHID::HContext m_Context;
    dmHID::HGamepad m_Gamepad;
    uint32_t        m_MappingSupport;
    char            m_Name[dmHID::MAX_GAMEPAD_NAME_LENGTH];
};

// A window can keep processing input after HID shuts down and before it is initialized again.
TEST_F(Win32GamepadTest, PollBetweenHidContexts)
{
    HWND hwnd = dmPlatform::GetWindowsHWND(m_Window);
    dmHID::Update(m_Context);
    dmHID::Final(m_Context);
    SendMessageW(hwnd, WM_CHAR, 'x', 0);
    SendMessageW(hwnd, WM_IME_ENDCOMPOSITION, 0, 0);

    dmHID::TextPacket text;
    dmHID::MarkedTextPacket marked;
    ASSERT_TRUE(dmHID::GetTextPacket(m_Context, &text));
    ASSERT_EQ(0U, text.m_Size);
    ASSERT_TRUE(dmHID::GetMarkedTextPacket(m_Context, &marked));
    ASSERT_FALSE(marked.m_HasText);

    g_Mock.m_Connected[0] = true;
    SendMessageW(hwnd, WM_DEVICECHANGE, 0, 0);
    dmPlatform::PollEvents(m_Window);
    EXPECT_FALSE(dmHID::IsGamepadConnected(m_Gamepad));

    ASSERT_TRUE(dmHID::Init(m_Context));
    EXPECT_TRUE(dmHID::IsGamepadConnected(m_Gamepad));
    SendMessageW(hwnd, WM_CHAR, 0xd83d, 0);
    SendMessageW(hwnd, WM_CHAR, 0xde03, 0);
    SendMessageW(hwnd, WM_IME_ENDCOMPOSITION, 0, 0);
    ASSERT_TRUE(dmHID::GetTextPacket(m_Context, &text));
    EXPECT_STREQ("\xf0\x9f\x98\x83", text.m_Text);
    ASSERT_TRUE(dmHID::GetMarkedTextPacket(m_Context, &marked));
    EXPECT_TRUE(marked.m_HasText);

    g_Mock.m_Connected[0] = false;
    dmHID::Update(m_Context);
    EXPECT_FALSE(dmHID::IsGamepadConnected(m_Gamepad));
}

static bool RejectFirstConnection(uint32_t, bool connected, void* data)
{
    uint32_t* attempts = (uint32_t*)data;
    return !connected || ++(*attempts) > 1;
}

// Discovery can report a connection from inside a presence query. A veto must last until a real reconnect.
TEST_F(Win32GamepadTest, OneConnectionAttemptPerArrival)
{
    uint32_t attempts = 0;
    dmHID::SetGamepadConnectivityCallback(m_Context, RejectFirstConnection, &attempts);
    ConnectDirectInput();
    EXPECT_EQ(1U, attempts);
    EXPECT_FALSE(dmHID::IsGamepadConnected(m_Gamepad));

    g_Mock.m_DirectRead = DIERR_INPUTLOST;
    g_Mock.m_DirectStatus = DI_NOTATTACHED;
    dmHID::Update(m_Context);
    ConnectDirectInput();
    EXPECT_EQ(2U, attempts);
    EXPECT_TRUE(dmHID::IsGamepadConnected(m_Gamepad));
}

// Unplugging between separate control reads used to leave a hat count with no buttons to remap.
TEST_F(Win32GamepadTest, OneSamplePerUpdate)
{
    ConnectDirectInput();
    ASSERT_TRUE(dmHID::IsGamepadConnected(m_Gamepad));
    EXPECT_EQ(1U, g_Mock.m_DirectReads);
    g_Mock.m_DirectReads = 0;
    dmHID::Update(m_Context);
    EXPECT_EQ(1U, g_Mock.m_DirectReads);
    dmHID::GamepadPacket packet;
    ASSERT_TRUE(dmHID::GetGamepadPacket(m_Gamepad, &packet));
    EXPECT_TRUE(packet.m_GamepadConnected);
    EXPECT_EQ(1.0f, packet.m_Axis[0]);
    EXPECT_EQ(2U, packet.m_Hat[0]);
    EXPECT_TRUE(dmHID::GetGamepadButton(&packet, 3));
    EXPECT_TRUE(dmHID::GetGamepadButton(&packet, 4));

    g_Mock.m_DirectRead = DIERR_INPUTLOST;
    g_Mock.m_DirectStatus = DI_NOTATTACHED;
    // Mapping selection must see the identity of this sample until the next update delivers the removal.
    dmHID::GamepadGuid guid;
    ASSERT_TRUE(dmHID::GetGamepadDeviceGuid(m_Context, m_Gamepad, &guid));
    dmHID::GetGamepadDeviceName(m_Context, m_Gamepad, m_Name);
    EXPECT_STREQ("J", m_Name);
    EXPECT_EQ(1U, g_Mock.m_DirectReads);
    EXPECT_TRUE(dmHID::IsGamepadConnected(m_Gamepad));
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

// A failed reacquisition clears controls without disconnecting. The next valid sample restores them.
TEST_F(Win32GamepadTest, DirectInputAcquisitionLoss)
{
    ConnectDirectInput();
    dmHID::GamepadPacket packet;
    ASSERT_TRUE(dmHID::GetGamepadPacket(m_Gamepad, &packet));
    ASSERT_FALSE(packet.m_InputLost);
    ASSERT_EQ(1.0f, packet.m_Axis[0]);

    g_Mock.m_DirectRead = DIERR_INPUTLOST;
    dmHID::Update(m_Context);
    ASSERT_TRUE(dmHID::IsGamepadConnected(m_Gamepad));
    ASSERT_TRUE(dmHID::GetGamepadPacket(m_Gamepad, &packet));
    EXPECT_TRUE(packet.m_InputLost);
    EXPECT_FALSE(packet.m_GamepadDisconnected);
    EXPECT_EQ(0.0f, packet.m_Axis[0]);

    g_Mock.m_DirectRead = DI_OK;
    g_Mock.m_DirectStates[0].lX = -32768;
    dmHID::Update(m_Context);
    ASSERT_TRUE(dmHID::GetGamepadPacket(m_Gamepad, &packet));
    EXPECT_FALSE(packet.m_InputLost);
    EXPECT_EQ(-1.0f, packet.m_Axis[0]);
}

// Reassigning actions on an unconverted SDL row must leave the entire physical packet in SDL order.
TEST_F(Win32GamepadTest, XInputPhysicalPermutations)
{
    g_Mock.m_XInputVendor = 0x046d;
    g_Mock.m_XInputProduct[0] = 0xc21d;
    g_Mock.m_Connected[0] = true;
    SendMessageW(dmPlatform::GetWindowsHWND(m_Window), WM_DEVICECHANGE, 0, 0);
    dmHID::Update(m_Context);
    dmHID::GamepadGuid guid;
    ASSERT_TRUE(dmHID::GetGamepadDeviceGuid(m_Context, m_Gamepad, &guid));

    const char* rows[] = {
        "030000006d0400001dc2000000000000,Menu,back:b4,start:b5,leftshoulder:b6,rightshoulder:b7,leftstick:b8,rightstick:b9,lefttrigger:a2,righttrigger:a5,",
        "030000006d0400001dc2000000000000,Clicks,back:b6,start:b7,leftshoulder:b8,rightshoulder:b9,leftstick:b4,rightstick:b5,lefttrigger:a2,righttrigger:a5,",
        "030000006d0400001dc2000000000000,Triggers,lefttrigger:a5,righttrigger:a2,",
        "030000006d0400001dc2000000000000,Single,righttrigger:a2,",
    };
    for (unsigned i = 0; i < DM_ARRAY_SIZE(rows); ++i)
    {
        dmHID::GamepadMapping mapping = {};
        ASSERT_TRUE(dmHID::ResolveGamepadMapping(m_Gamepad, guid, dmHID::GAMEPAD_LAYOUT_PHYSICAL, rows[i], true, &mapping));
        ASSERT_TRUE(mapping.m_Transform);
        dmHID::GamepadPacket packet = {};
        packet.m_Buttons[0] = 1U << dmHID::GAMEPAD_MAPPED_BUTTON_LEFT_SHOULDER;
        packet.m_Axis[dmHID::GAMEPAD_MAPPED_AXIS_LEFT_TRIGGER] = 0.5f;
        packet.m_Axis[dmHID::GAMEPAD_MAPPED_AXIS_RIGHT_TRIGGER] = -1.0f;
        packet.m_Axis[dmHID::GAMEPAD_MAPPED_AXIS_RIGHT_X] = 0.25f;
        packet.m_Axis[dmHID::GAMEPAD_MAPPED_AXIS_RIGHT_Y] = -0.75f;
        mapping.m_Transform(&packet);
        EXPECT_EQ(1U << 4, packet.m_Buttons[0]);
        EXPECT_EQ(0.5f, packet.m_Axis[2]);
        EXPECT_EQ(0.25f, packet.m_Axis[3]);
        EXPECT_EQ(-0.75f, packet.m_Axis[4]);
        EXPECT_EQ(-1.0f, packet.m_Axis[5]);
    }
}

// A positive half of physical Ry still belongs to the DirectInput stick when the triggers share Z.
TEST_F(Win32GamepadTest, PreviousBobSharedZWithPositiveRightY)
{
    g_Mock.m_XInputProduct[0] = 0x02e3;
    g_Mock.m_Connected[0] = true;
    SendMessageW(dmPlatform::GetWindowsHWND(m_Window), WM_DEVICECHANGE, 0, 0);
    dmHID::Update(m_Context);
    dmHID::GamepadGuid guid;
    ASSERT_TRUE(dmHID::GetGamepadDeviceGuid(m_Context, m_Gamepad, &guid));

    const char* rows[] = {
        "030000005e040000e302000000000000,Skipped Up,rightx:a3,+righty:+a4,lefttrigger:+a2,righttrigger:-a2,",
        "030000005e040000e302000000000000,Positive Y,rightx:a3,righty:+a4,lefttrigger:+a2,righttrigger:-a2,",
        "030000005e040000e302000000000000,Split Y,rightx:a3,-righty:-a4,+righty:+a4,lefttrigger:+a2,righttrigger:-a2,",
    };
    for (unsigned i = 0; i < DM_ARRAY_SIZE(rows); ++i)
    {
        dmHID::GamepadMapping mapping = {};
        EXPECT_FALSE(dmHID::ResolveGamepadMapping(m_Gamepad, guid, dmHID::GAMEPAD_LAYOUT_UNSPECIFIED, rows[i], false, &mapping));
    }
}

// Selecting a GUID row must leave raw XInput buttons in automatic order and legacy bits intact.
TEST_F(Win32GamepadTest, XInputButtonLayouts)
{
    const char* mapping = "030000005e0400008e02000000000000,Xbox 360 Controller,a:b0,b:b1,back:b6,dpup:h0.1,guide:b10,leftshoulder:b4,"
                          "leftstick:b8,leftx:a0,lefty:a1,rightshoulder:b5,rightstick:b9,rightx:a3,righty:a4,start:b7,platform:Windows,";
    const WORD buttons[] = { XINPUT_GAMEPAD_LEFT_SHOULDER, XINPUT_GAMEPAD_RIGHT_SHOULDER, XINPUT_GAMEPAD_BACK,
                             XINPUT_GAMEPAD_START, XINPUT_GAMEPAD_LEFT_THUMB, XINPUT_GAMEPAD_RIGHT_THUMB };
    const uint32_t automatic[] = { dmHID::GAMEPAD_MAPPED_BUTTON_LEFT_SHOULDER, dmHID::GAMEPAD_MAPPED_BUTTON_RIGHT_SHOULDER,
                                   dmHID::GAMEPAD_MAPPED_BUTTON_BACK, dmHID::GAMEPAD_MAPPED_BUTTON_START,
                                   dmHID::GAMEPAD_MAPPED_BUTTON_LEFT_THUMB, dmHID::GAMEPAD_MAPPED_BUTTON_RIGHT_THUMB };
    g_Mock.m_XInputProduct[0] = 0x028e;
    g_Mock.m_Connected[0] = true;
    SendMessageW(dmPlatform::GetWindowsHWND(m_Window), WM_DEVICECHANGE, 0, 0);
    dmHID::Update(m_Context);
    ASSERT_TRUE(dmHID::IsGamepadConnected(m_Gamepad));
    ASSERT_STREQ("030000005e0400008e02000000000000", dmPlatform::GetJoystickDeviceGuid(m_Window, 0));
    for (unsigned i = 0; i < DM_ARRAY_SIZE(buttons); ++i)
    {
        g_Mock.m_State[0].Gamepad.wButtons = buttons[i];
        dmHID::GamepadPacket packet;
        dmHID::SetGamepadLayoutLegacy(m_Gamepad, false);
        dmHID::SetGamepadMapping(m_Context, m_Gamepad, mapping);
        dmHID::Update(m_Context);
        ASSERT_TRUE(dmHID::GetGamepadPacket(m_Gamepad, &packet));
        EXPECT_EQ(1U << automatic[i], packet.m_Buttons[0]);

        dmHID::SetGamepadMapping(m_Context, m_Gamepad, 0);
        dmHID::Update(m_Context);
        ASSERT_TRUE(dmHID::GetGamepadPacket(m_Gamepad, &packet));
        EXPECT_EQ(1U << automatic[i], packet.m_Buttons[0]);

        dmHID::SetGamepadLayoutLegacy(m_Gamepad, true);
        dmHID::Update(m_Context);
        ASSERT_TRUE(dmHID::GetGamepadPacket(m_Gamepad, &packet));
        EXPECT_EQ((uint32_t)buttons[i], packet.m_Buttons[0]);
    }

    // Some database rows bind D-pad Up to the hat and Guide to button 10.
    g_Mock.m_State[0].Gamepad.wButtons = XINPUT_GAMEPAD_DPAD_UP;
    dmHID::SetGamepadLayoutLegacy(m_Gamepad, false);
    dmHID::SetGamepadMapping(m_Context, m_Gamepad, mapping);
    dmHID::Update(m_Context);
    dmHID::GamepadPacket packet;
    ASSERT_TRUE(dmHID::GetGamepadPacket(m_Gamepad, &packet));
    EXPECT_EQ((uint32_t)dmHID::GAMEPAD_MAPPED_BUTTON_COUNT, dmHID::GetGamepadButtonCount(m_Gamepad));
    EXPECT_EQ(1U, packet.m_Hat[0]);
    EXPECT_FALSE(dmHID::GetGamepadButton(&packet, 10));
}

static bool SelectRecordingLayout(uint32_t index, bool connected, void* data)
{
    if (connected)
    {
        dmHID::SetGamepadLayoutLegacy(dmHID::GetGamepad((dmHID::HContext)data, index), false);
    }

    return true;
}

// GDC selects the recording layout on each connection, including the first sample after a replug.
TEST_F(Win32GamepadTest, RecordingLayoutOnReconnect)
{
    dmHID::SetGamepadConnectivityCallback(m_Context, SelectRecordingLayout, m_Context);
    g_Mock.m_State[0].Gamepad.wButtons = XINPUT_GAMEPAD_BACK | XINPUT_GAMEPAD_A;
    for (uint32_t i = 0; i < 2; ++i)
    {
        g_Mock.m_Connected[0] = true;
        SendMessageW(dmPlatform::GetWindowsHWND(m_Window), WM_DEVICECHANGE, 0, 0);
        dmHID::Update(m_Context);
        ASSERT_TRUE(dmHID::IsGamepadConnected(m_Gamepad));
        dmHID::GamepadPacket packet;
        ASSERT_TRUE(dmHID::GetGamepadPacket(m_Gamepad, &packet));
        EXPECT_EQ((1U << dmHID::GAMEPAD_MAPPED_BUTTON_BACK) | 1U, packet.m_Buttons[0]);

        g_Mock.m_Connected[0] = false;
        dmHID::Update(m_Context);
        ASSERT_FALSE(dmHID::IsGamepadConnected(m_Gamepad));
    }
}

// The automatic button layout is shorter. It must not expose the old legacy face buttons in raw packets.
TEST_F(Win32GamepadTest, SwitchLayoutWithHeldButton)
{
    g_Mock.m_Connected[0] = true;
    g_Mock.m_State[0].Gamepad.wButtons = XINPUT_GAMEPAD_A;
    SendMessageW(dmPlatform::GetWindowsHWND(m_Window), WM_DEVICECHANGE, 0, 0);
    dmHID::Update(m_Context);
    dmHID::GamepadPacket packet;
    ASSERT_TRUE(dmHID::GetGamepadPacket(m_Gamepad, &packet));
    EXPECT_EQ(1U << 12, packet.m_Buttons[0]);

    dmHID::SetGamepadLayoutLegacy(m_Gamepad, false);
    dmHID::Update(m_Context);
    ASSERT_TRUE(dmHID::GetGamepadPacket(m_Gamepad, &packet));
    EXPECT_EQ(1U << dmHID::GAMEPAD_MAPPED_BUTTON_A, packet.m_Buttons[0]);

    g_Mock.m_State[0].Gamepad.wButtons = 0;
    dmHID::Update(m_Context);
    ASSERT_TRUE(dmHID::GetGamepadPacket(m_Gamepad, &packet));
    EXPECT_EQ(0U, packet.m_Buttons[0]);
    dmHID::SetGamepadLayoutLegacy(m_Gamepad, true);
    dmHID::Update(m_Context);
    ASSERT_TRUE(dmHID::GetGamepadPacket(m_Gamepad, &packet));
    EXPECT_EQ(0U, packet.m_Buttons[0]);
}

// The disconnect packet must release a held trigger and leave the idle one at rest in both layouts.
TEST_F(Win32GamepadTest, DisconnectReleasesXInputTriggers)
{
    for (int legacy = 0; legacy <= 1; ++legacy)
    {
        g_Mock.m_Connected[0] = true;
        g_Mock.m_State[0].Gamepad.bRightTrigger = 255;
        SendMessageW(dmPlatform::GetWindowsHWND(m_Window), WM_DEVICECHANGE, 0, 0);
        dmHID::Update(m_Context);
        dmHID::SetGamepadLayoutLegacy(m_Gamepad, legacy != 0);
        dmHID::Update(m_Context);
        dmHID::GamepadPacket packet;
        ASSERT_TRUE(dmHID::GetGamepadPacket(m_Gamepad, &packet));
        EXPECT_EQ(-1.0f, packet.m_Axis[dmHID::GAMEPAD_MAPPED_AXIS_LEFT_TRIGGER]);
        EXPECT_EQ(1.0f, packet.m_Axis[dmHID::GAMEPAD_MAPPED_AXIS_RIGHT_TRIGGER]);

        g_Mock.m_Connected[0] = false;
        dmHID::Update(m_Context);
        ASSERT_TRUE(dmHID::GetGamepadPacket(m_Gamepad, &packet));
        EXPECT_TRUE(packet.m_GamepadDisconnected);
        EXPECT_EQ(0U, dmHID::GetGamepadAxisCount(m_Gamepad));
        EXPECT_EQ(-1.0f, packet.m_Axis[dmHID::GAMEPAD_MAPPED_AXIS_LEFT_TRIGGER]);
        EXPECT_EQ(-1.0f, packet.m_Axis[dmHID::GAMEPAD_MAPPED_AXIS_RIGHT_TRIGGER]);
    }
}

// A recorder that selected the physical layout keeps it when the same pad gains an XInput user.
TEST_F(Win32GamepadTest, RecordingLayoutOnHandoff)
{
    g_Mock.m_DirectLayout = MOCK_DIRECT_XBOX;
    ConnectDirectInput();
    dmHID::SetGamepadLayoutLegacy(m_Gamepad, false);
    g_Mock.m_XInputHidPath = g_Mock.m_DirectPaths[0];
    g_Mock.m_Connected[3] = true;
    g_Mock.m_State[3].Gamepad.wButtons = XINPUT_GAMEPAD_A;
    SendMessageW(dmPlatform::GetWindowsHWND(m_Window), WM_DEVICECHANGE, 0, 0);
    dmHID::Update(m_Context);
    ASSERT_TRUE(dmHID::IsGamepadConnected(m_Gamepad));
    EXPECT_STREQ("J", m_Name);
    EXPECT_EQ((uint32_t)dmHID::GAMEPAD_MAPPING_SUPPORT_AUTOMATIC, dmHID::GetGamepadMappingSupport(m_Context, m_Gamepad));
    dmHID::GamepadPacket packet;
    ASSERT_TRUE(dmHID::GetGamepadPacket(m_Gamepad, &packet));
    EXPECT_EQ(1U << dmHID::GAMEPAD_MAPPED_BUTTON_A, packet.m_Buttons[0]);
    EXPECT_FALSE(packet.m_GamepadDisconnected);
}

// A slot can change drivers in a single poll. The callback must see the replacement's identity and layout.
TEST_F(Win32GamepadTest, ReuseSlotAcrossDrivers)
{
    ConnectDirectInput();
    ASSERT_TRUE(dmHID::IsGamepadConnected(m_Gamepad));
    EXPECT_EQ((uint32_t)dmHID::GAMEPAD_MAPPING_SUPPORT_NONE, m_MappingSupport);
    EXPECT_STREQ("J", m_Name);
    dmHID::SetGamepadLayoutLegacy(m_Gamepad, false);

    g_Mock.m_DirectRead = DIERR_INPUTLOST;
    g_Mock.m_DirectStatus = DI_NOTATTACHED;
    g_Mock.m_Connected[0] = true;
    g_Mock.m_State[0].Gamepad.wButtons = XINPUT_GAMEPAD_A;
    SendMessageW(dmPlatform::GetWindowsHWND(m_Window), WM_DEVICECHANGE, 0, 0);
    dmHID::Update(m_Context);
    ASSERT_TRUE(dmHID::IsGamepadConnected(m_Gamepad));
    EXPECT_EQ((uint32_t)dmHID::GAMEPAD_MAPPING_SUPPORT_AUTOMATIC, m_MappingSupport);
    EXPECT_STREQ("Xbox Controller", m_Name);
    dmHID::GamepadPacket packet;
    ASSERT_TRUE(dmHID::GetGamepadPacket(m_Gamepad, &packet));
    EXPECT_EQ(1U << 12, packet.m_Buttons[0]);

    g_Mock.m_Connected[0] = false;
    ConnectDirectInput();
    ASSERT_TRUE(dmHID::IsGamepadConnected(m_Gamepad));
    EXPECT_EQ((uint32_t)dmHID::GAMEPAD_MAPPING_SUPPORT_NONE, m_MappingSupport);
    EXPECT_STREQ("J", m_Name);
    ASSERT_TRUE(dmHID::GetGamepadPacket(m_Gamepad, &packet));
    EXPECT_EQ((1U << 3) | (1U << 4), packet.m_Buttons[0]);
    EXPECT_EQ(0.0f, packet.m_Axis[4]);
}

// Each hat needs four independent directions, with physical buttons following the last hat.
TEST_F(Win32GamepadTest, MultipleLegacyHats)
{
    g_Mock.m_DirectHatCount = 2;
    g_Mock.m_DirectStates[0].rgdwPOV[0] = 0xffffffff;
    g_Mock.m_DirectStates[0].rgdwPOV[1] = 0;
    ConnectDirectInput();
    ASSERT_EQ(2U, dmHID::GetGamepadHatCount(m_Gamepad));
    ASSERT_EQ(9U, dmHID::GetGamepadButtonCount(m_Gamepad));
    dmHID::GamepadPacket packet;
    ASSERT_TRUE(dmHID::GetGamepadPacket(m_Gamepad, &packet));
    EXPECT_EQ((1U << 4) | (1U << 8), packet.m_Buttons[0]);

    g_Mock.m_DirectStates[0].rgdwPOV[0] = 22500; // Down and left
    g_Mock.m_DirectStates[0].rgdwPOV[1] = 9000; // Right
    g_Mock.m_DirectStates[0].rgbButtons[0] = 0;
    dmHID::Update(m_Context);
    ASSERT_TRUE(dmHID::GetGamepadPacket(m_Gamepad, &packet));
    EXPECT_EQ((1U << 1) | (1U << 2) | (1U << 7), packet.m_Buttons[0]);
}

// A full button array must retain the legacy D-pad without treating physical buttons as directions.
TEST_F(Win32GamepadTest, LegacyHatWithFullButtonArray)
{
    g_Mock.m_DirectButtonCount = 32;
    g_Mock.m_DirectStates[0].rgdwPOV[0] = 0;
    g_Mock.m_DirectStates[0].rgbButtons[27] = 0x80;
    ConnectDirectInput();
    ASSERT_EQ(32U, dmHID::GetGamepadButtonCount(m_Gamepad));
    dmHID::GamepadPacket packet;
    ASSERT_TRUE(dmHID::GetGamepadPacket(m_Gamepad, &packet));
    EXPECT_EQ(1U | (1U << 4) | (1U << 31), packet.m_Buttons[0]);

    g_Mock.m_DirectStates[0].rgdwPOV[0] = 0xffffffff;
    g_Mock.m_DirectStates[0].rgbButtons[28] = 0x80;
    dmHID::Update(m_Context);
    ASSERT_TRUE(dmHID::GetGamepadPacket(m_Gamepad, &packet));
    EXPECT_EQ((1U << 4) | (1U << 31), packet.m_Buttons[0]);

    dmHID::SetGamepadLayoutLegacy(m_Gamepad, false);
    dmHID::Update(m_Context);
    ASSERT_TRUE(dmHID::GetGamepadPacket(m_Gamepad, &packet));
    EXPECT_EQ(32U, dmHID::GetGamepadButtonCount(m_Gamepad));
    EXPECT_EQ(1U | (1U << 27) | (1U << 28), packet.m_Buttons[0]);
}

int main(int argc, char** argv)
{
    jc_test_init(&argc, argv);
    return jc_test_run_all();
}
