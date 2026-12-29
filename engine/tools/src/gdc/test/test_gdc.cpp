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


#if defined(DM_PLATFORM_WINDOWS)
#include "mock_win32_joystick.h"
#include <hid_gamepad_mapping.h>
#endif

#define JC_TEST_IMPLEMENTATION
#include <jc_test/jc_test.h>

#include "../mapping.h"
#include <dlib/platform.h>

#if defined(DM_PLATFORM_WINDOWS)
// The final calibration sample and the device identity must come from the same poll.
TEST(Gdc, HandoffDuringCalibration)
{
    InitMockJoystickContext();
    g_Mock.m_DirectLayout = MOCK_DIRECT_XBOX;
    g_Mock.m_DirectButtonCount = 10;
    HWindow window = dmPlatform::NewWindow();
    ASSERT_TRUE(window);
    WindowCreateParams params;
    WindowCreateParamsInitialize(&params);
    params.m_GraphicsApi = WINDOW_GRAPHICS_API_DIRECTX;
    params.m_Hidden = true;
    ASSERT_EQ(WINDOW_RESULT_OK, dmPlatform::OpenWindow(window, params));

    dmHID::NewContextParams hid_params;
    dmHID::HContext context = dmHID::NewContext(hid_params);
    dmHID::SetWindow(context, window);
    ASSERT_TRUE(dmHID::Init(context));
    dmHID::HGamepad selected = dmHID::GetGamepad(context, 0);
    dmHID::SetGamepadMappingChangedCallback(context, InvalidateCalibration, &selected);
    dmHID::GamepadPacket packet;
    g_Mock.m_DirectReads = 0;
    EXPECT_EQ(SAMPLE_READY, ReadSample(context, selected, &packet));
    EXPECT_EQ(1U, g_Mock.m_DirectReads);

    g_Mock.m_Connected[3] = true;
    g_Mock.m_XInputHidPath = g_Mock.m_DirectPaths[0];
    SendMessageW(dmPlatform::GetWindowsHWND(window), WM_DEVICECHANGE, 0, 0);
    EXPECT_EQ(SAMPLE_DISCONNECTED, ReadSample(context, selected, &packet));
    EXPECT_EQ(dmHID::INVALID_GAMEPAD_HANDLE, selected);

    dmHID::SetGamepadMappingChangedCallback(context, 0, 0);
    dmHID::Final(context);
    dmHID::DeleteContext(context);
    dmPlatform::DeleteWindow(window);
}
#endif

static Driver EmptyRecording(bool xinput)
{
    Driver driver = {};
    driver.m_Guid = "030000005e040000fd02000000000000";
    driver.m_Device = "Test,Pad";
    driver.m_Platform = DM_PLATFORM_NAME_WINDOWS;
    driver.m_XInput = xinput;
    for (uint32_t i = 0; i < dmInputDDF::MAX_GAMEPAD_COUNT; ++i)
    {
        driver.m_Triggers[i].m_Skip = true;
    }

    return driver;
}

static void CheckEntry(const Driver& driver, const char* expected)
{
    FILE* out = tmpfile();
    ASSERT_NE((FILE*)0, out);
    DumpSDLEntry(out, &driver);
    rewind(out);
    char entry[512] = {};
    fread(entry, 1, sizeof(entry) - 1, out);
    fclose(out);
    EXPECT_STREQ(expected, entry);
}

// Skipping Left or Up must not map the opposite direction when a trigger rests at -1.
TEST(Gdc, PositiveStickDirectionsOnly)
{
    Driver driver = EmptyRecording(true);
    RecordAxis(&driver, dmInputDDF::GAMEPAD_LSTICK_RIGHT, 0, 0.0f, -0.5f);
    RecordAxis(&driver, dmInputDDF::GAMEPAD_LSTICK_DOWN, 4, -1.0f, 0.3f);
    RecordAxis(&driver, dmInputDDF::GAMEPAD_RSTICK_RIGHT, 5, -1.0f, 0.3f);
    RecordAxis(&driver, dmInputDDF::GAMEPAD_RSTICK_DOWN, 3, 0.0f, 0.5f);
    CheckEntry(driver, "030000005e040000fd02000000000000,Test Pad,+leftx:-a0,+lefty:a4,+rightx:a5,+righty:+a3,defold:xinput-hid,platform:Windows,\n");
}

// Skipping Right or Down keeps the negative logical direction for buttons, hats and axes.
TEST(Gdc, NegativeStickDirectionsOnly)
{
    Driver driver = EmptyRecording(true);
    driver.m_Triggers[dmInputDDF::GAMEPAD_LSTICK_LEFT] = { dmInputDDF::GAMEPAD_TYPE_BUTTON, 3, {}, 0, false };
    driver.m_Triggers[dmInputDDF::GAMEPAD_LSTICK_UP] = { dmInputDDF::GAMEPAD_TYPE_HAT, 0, {}, 1, false };
    RecordAxis(&driver, dmInputDDF::GAMEPAD_RSTICK_LEFT, 5, -1.0f, 0.3f);
    RecordAxis(&driver, dmInputDDF::GAMEPAD_RSTICK_UP, 3, 0.0f, 0.5f);
    CheckEntry(driver, "030000005e040000fd02000000000000,Test Pad,-leftx:b3,-lefty:h0.1,-rightx:a5,-righty:+a3,defold:xinput-hid,platform:Windows,\n");
}

// Only opposing halves of the same axis collapse to one binding, including inverted sticks.
TEST(Gdc, CompleteAndSplitStickPairs)
{
    Driver driver = EmptyRecording(true);
    RecordAxis(&driver, dmInputDDF::GAMEPAD_LSTICK_LEFT, 0, 0.0f, -0.5f);
    RecordAxis(&driver, dmInputDDF::GAMEPAD_LSTICK_RIGHT, 0, 0.0f, 0.5f);
    RecordAxis(&driver, dmInputDDF::GAMEPAD_LSTICK_UP, 1, 0.0f, 0.5f);
    RecordAxis(&driver, dmInputDDF::GAMEPAD_LSTICK_DOWN, 1, 0.0f, -0.5f);
    RecordAxis(&driver, dmInputDDF::GAMEPAD_RSTICK_UP, 4, -1.0f, 0.3f);
    RecordAxis(&driver, dmInputDDF::GAMEPAD_RSTICK_DOWN, 5, -1.0f, 0.3f);
    CheckEntry(driver, "030000005e040000fd02000000000000,Test Pad,leftx:a0,lefty:a1~,-righty:a4,+righty:a5,defold:xinput-hid,platform:Windows,\n");
}

// A light press on a DirectInput trigger must preserve its full range for any action, while shared Z stays split.
TEST(Gdc, DirectInputTriggerTravel)
{
    Driver driver = EmptyRecording(false);
    RecordAxis(&driver, dmInputDDF::GAMEPAD_RPAD_UP, 5, 1.0f, -0.3f);
    RecordAxis(&driver, dmInputDDF::GAMEPAD_LSTICK_DOWN, 4, -1.0f, 0.3f);
    RecordAxis(&driver, dmInputDDF::GAMEPAD_LTRIGGER, 2, 0.0f, 0.3f);
    RecordAxis(&driver, dmInputDDF::GAMEPAD_RTRIGGER, 2, 0.0f, -0.3f);
    CheckEntry(driver, "030000005e040000fd02000000000000,Test Pad,y:a5~,+lefty:a4,lefttrigger:+a2,righttrigger:-a2,defold:directinput,platform:Windows,\n");
}

// A cleared packet during readiness, settling or recording must never replace a released trigger.
TEST(Gdc, LostSamplePreservesRest)
{
    dmHID::GamepadPacket packet = {};
    dmHID::GamepadPacket rest = {};
    rest.m_Axis[5] = -1.0f;
    dmHID::GamepadPacket lost = {};
    lost.m_InputLost = true;
    EXPECT_EQ(SAMPLE_LOST, AcceptSample(true, lost, &packet));
    ASSERT_EQ(SAMPLE_READY, AcceptSample(true, rest, &packet));
    EXPECT_EQ(SAMPLE_LOST, AcceptSample(true, lost, &packet));
    EXPECT_EQ(-1.0f, packet.m_Axis[5]);
    EXPECT_EQ(SAMPLE_READY, AcceptSample(true, rest, &packet));
    EXPECT_EQ(-1.0f, packet.m_Axis[5]);
    EXPECT_EQ(SAMPLE_DISCONNECTED, AcceptSample(false, lost, &packet));
    rest.m_GamepadDisconnected = true;
    EXPECT_EQ(SAMPLE_DISCONNECTED, AcceptSample(true, rest, &packet));
}

// A new driver changes the resting trigger values. Discard only the selected pad's old baseline.
TEST(Gdc, RestartCalibrationOnDriverChange)
{
    dmHID::NewContextParams params;
    dmHID::HContext context = dmHID::NewContext(params);
    dmHID::HGamepad first = dmHID::GetGamepad(context, 0);
    dmHID::HGamepad selected = first;
    InvalidateCalibration(dmHID::GetGamepad(context, 1), &selected);
    EXPECT_EQ(first, selected);
    InvalidateCalibration(first, &selected);
    EXPECT_EQ(dmHID::INVALID_GAMEPAD_HANDLE, selected);
    dmHID::DeleteContext(context);
}

// An XInput pad can acquire a hardware GUID while the user is still assigning buttons.
TEST(Gdc, LateHardwareIdentity)
{
    Driver driver = EmptyRecording(true);
    driver.m_Guid = "78696e70757401000000000000000000";
    RecordAxis(&driver, dmInputDDF::GAMEPAD_RPAD_UP, 5, -1.0f, 0.3f);
    driver.m_Triggers[dmInputDDF::GAMEPAD_RTRIGGER] = { dmInputDDF::GAMEPAD_TYPE_BUTTON, 3, {}, 0, false };
    EXPECT_FALSE(FinishRecording(&driver, false, "030000005e0400008e02000000000000", "Other"));
    ASSERT_TRUE(FinishRecording(&driver, true, "030000005e0400008e02000000000000", "Xbox"));
    CheckEntry(driver, "030000005e0400008e02000000000000,Xbox,y:a5,righttrigger:b3,defold:xinput-hid,platform:Windows,\n");
}

int main(int argc, char** argv)
{
    jc_test_init(&argc, argv);
    return jc_test_run_all();
}
