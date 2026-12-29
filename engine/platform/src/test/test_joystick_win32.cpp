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
#include "../win32/window_win32.h"
#include <dbt.h>

struct Win32Joystick : public jc_test_base_class
{
    void SetUp()
    {
        InitMockJoystickContext();
        g_Mock.m_DirectAvailable = false;
    }

};

static UINT WINAPI GrowingRawInputList(RAWINPUTDEVICELIST* list, UINT* count, UINT)
{
    *count = list ? 2 : 1;
    return list ? (UINT)-1 : 0;
}

static UINT WINAPI ShrinkingRawInputList(RAWINPUTDEVICELIST* list, UINT* count, UINT)
{
    if (!list)
    {
        *count = 2;
        return 0;
    }

    list[0].dwType = RIM_TYPEHID;
    return 1;
}

// A hotplug between the two Raw Input calls must not publish a partial list or an unwritten device.
TEST_F(Win32Joystick, RawInputListChangesDuringDiscovery)
{
    dmArray<RAWINPUTDEVICELIST> devices;
    EXPECT_FALSE(dmPlatform::Win32GetRawInputDevices(devices, GrowingRawInputList));
    EXPECT_EQ(0U, devices.Size());
    ASSERT_TRUE(dmPlatform::Win32GetRawInputDevices(devices, ShrinkingRawInputList));
    ASSERT_EQ(1U, devices.Size());
    EXPECT_EQ((DWORD)RIM_TYPEHID, devices[0].dwType);
}

struct GamepadEvents
{
    uint32_t           m_Connected[16];
    uint32_t           m_Disconnected[16];
    WindowGamepadEvent m_LastEvent[16];
};

static void OnGamepad(void* data, int slot, WindowGamepadEvent event)
{
    GamepadEvents* events = (GamepadEvents*)data;
    events->m_LastEvent[slot] = event;
    if (event == WINDOW_GAMEPAD_EVENT_CONNECTED)
    {
        ++events->m_Connected[slot];
    }
    else if (event == WINDOW_GAMEPAD_EVENT_DISCONNECTED)
    {
        ++events->m_Disconnected[slot];
    }
}

struct DeleteOnGamepad
{
    HWindow            m_Window;
    HWindow            m_Other;
    WindowGamepadEvent m_Event;
};

static void DeleteFromGamepadCallback(void* data, int, WindowGamepadEvent event)
{
    DeleteOnGamepad* targets = (DeleteOnGamepad*)data;
    if (event == targets->m_Event)
    {
        dmPlatform::DeleteWindow(targets->m_Window);
        targets->m_Window = 0;
        if (targets->m_Other)
        {
            dmPlatform::DeleteWindow(targets->m_Other);
            targets->m_Other = 0;
        }
    }
}

// Deleting one of two windows must keep the device and its slot alive until the last window is deleted.
TEST_F(Win32Joystick, SharedJoystickLifetime)
{
    g_Mock.m_DirectAvailable = true;
    HWindow first = dmPlatform::NewWindow();
    HWindow second = dmPlatform::NewWindow();
    ASSERT_TRUE(first && second);
    WindowCreateParams params;
    WindowCreateParamsInitialize(&params);
    params.m_GraphicsApi = WINDOW_GRAPHICS_API_DIRECTX;
    params.m_Hidden = true;
    GamepadEvents first_events = {};
    GamepadEvents second_events = {};
    dmPlatform::SetGamepadEventCallback(first, OnGamepad, &first_events);
    dmPlatform::SetGamepadEventCallback(second, OnGamepad, &second_events);
    ASSERT_EQ(WINDOW_RESULT_OK, dmPlatform::OpenWindow(first, params));
    ASSERT_EQ(WINDOW_RESULT_OK, dmPlatform::OpenWindow(second, params));
    ASSERT_EQ(1U, first_events.m_Connected[0]);
    ASSERT_EQ(1U, second_events.m_Connected[0]);
    EXPECT_EQ(1U, g_Mock.m_CreateAttempts);

    dmPlatform::DeleteWindow(first);
    EXPECT_EQ(0U, g_Mock.m_DirectReleases);
    g_Mock.m_DirectStates[0].lX = -32768;
    dmPlatform::PollEvents(second);
    const dmPlatform::Win32JoystickPacket* packet = dmPlatform::GetWin32JoystickPacket(0);
    ASSERT_TRUE(packet);
    EXPECT_EQ(-1.0f, packet->m_Axes[0]);
    EXPECT_EQ(1U, g_Mock.m_CreateAttempts);
    EXPECT_EQ(0U, second_events.m_Disconnected[0]);
    dmPlatform::DeleteWindow(second);
    EXPECT_EQ(1U, g_Mock.m_DirectReleases);
    EXPECT_FALSE(dmPlatform::GetWin32JoystickPacket(0));

    HWindow next = dmPlatform::NewWindow();
    ASSERT_TRUE(next);
    GamepadEvents next_events = {};
    dmPlatform::SetGamepadEventCallback(next, OnGamepad, &next_events);
    ASSERT_EQ(WINDOW_RESULT_OK, dmPlatform::OpenWindow(next, params));
    EXPECT_EQ(2U, g_Mock.m_CreateAttempts);
    EXPECT_EQ(1U, next_events.m_Connected[0]);
    EXPECT_EQ(0U, next_events.m_Disconnected[0]);
    dmPlatform::DeleteWindow(next);
    EXPECT_EQ(2U, g_Mock.m_DirectReleases);
}

// Deleting this callback's window and its successor must still deliver the hotplug to the remaining window.
TEST_F(Win32Joystick, DeleteWindowsInHotplugCallback)
{
    HWindow survivor = dmPlatform::NewWindow();
    HWindow other = dmPlatform::NewWindow();
    HWindow current = dmPlatform::NewWindow();
    ASSERT_TRUE(survivor && other && current);
    WindowCreateParams params;
    WindowCreateParamsInitialize(&params);
    params.m_GraphicsApi = WINDOW_GRAPHICS_API_DIRECTX;
    params.m_Hidden = true;
    GamepadEvents surviving = {}, removed = {};
    DeleteOnGamepad targets = { current, other, WINDOW_GAMEPAD_EVENT_CONNECTED };
    dmPlatform::SetGamepadEventCallback(survivor, OnGamepad, &surviving);
    dmPlatform::SetGamepadEventCallback(other, OnGamepad, &removed);
    dmPlatform::SetGamepadEventCallback(current, DeleteFromGamepadCallback, &targets);
    ASSERT_EQ(WINDOW_RESULT_OK, dmPlatform::OpenWindow(survivor, params));
    ASSERT_EQ(WINDOW_RESULT_OK, dmPlatform::OpenWindow(other, params));
    ASSERT_EQ(WINDOW_RESULT_OK, dmPlatform::OpenWindow(current, params));

    g_Mock.m_Connected[0] = true;
    SendMessageW(dmPlatform::GetWindowsHWND(survivor), WM_DEVICECHANGE, 0, 0);
    dmPlatform::PollEvents(survivor);
    EXPECT_EQ((HWindow)0, targets.m_Window);
    EXPECT_EQ((HWindow)0, targets.m_Other);
    EXPECT_EQ(0u, removed.m_Connected[0]);
    EXPECT_EQ(1u, surviving.m_Connected[0]);

    // A raw presence query can deliver a disconnect without going through PollEvents.
    targets.m_Window = survivor;
    targets.m_Event = WINDOW_GAMEPAD_EVENT_DISCONNECTED;
    dmPlatform::SetGamepadEventCallback(survivor, DeleteFromGamepadCallback, &targets);
    g_Mock.m_Connected[0] = false;
    EXPECT_FALSE(dmPlatform::GetDeviceState(survivor, WINDOW_DEVICE_STATE_JOYSTICK_PRESENT, 0));
    EXPECT_EQ((HWindow)0, targets.m_Window);
}

// Deleting the last window on discovery must allow XInput enumeration to finish and the next window to start afresh.
TEST_F(Win32Joystick, DeleteLastWindowDuringEnumeration)
{
    HWindow window = dmPlatform::NewWindow();
    ASSERT_NE((HWindow)0, window);
    WindowCreateParams params;
    WindowCreateParamsInitialize(&params);
    params.m_GraphicsApi = WINDOW_GRAPHICS_API_DIRECTX;
    params.m_Hidden = true;
    DeleteOnGamepad targets = { window, 0, WINDOW_GAMEPAD_EVENT_CONNECTED };
    dmPlatform::SetGamepadEventCallback(window, DeleteFromGamepadCallback, &targets);
    g_Mock.m_Connected[0] = true;
    ASSERT_EQ(WINDOW_RESULT_OK, dmPlatform::OpenWindow(window, params));
    EXPECT_EQ((HWindow)0, targets.m_Window);

    window = dmPlatform::NewWindow();
    ASSERT_NE((HWindow)0, window);
    GamepadEvents events = {};
    dmPlatform::SetGamepadEventCallback(window, OnGamepad, &events);
    ASSERT_EQ(WINDOW_RESULT_OK, dmPlatform::OpenWindow(window, params));
    EXPECT_EQ(1u, events.m_Connected[0]);
    dmPlatform::DeleteWindow(window);
}

// A reopened window must catch up with hotplug changes without notifying the window that already polled them.
TEST_F(Win32Joystick, HotplugWhileWindowClosed)
{
    HWindow first = dmPlatform::NewWindow();
    HWindow second = dmPlatform::NewWindow();
    WindowCreateParams params;
    WindowCreateParamsInitialize(&params);
    params.m_GraphicsApi = WINDOW_GRAPHICS_API_DIRECTX;
    params.m_Hidden = true;
    GamepadEvents first_events = {}, second_events = {};
    dmPlatform::SetGamepadEventCallback(first, OnGamepad, &first_events);
    dmPlatform::SetGamepadEventCallback(second, OnGamepad, &second_events);
    ASSERT_EQ(WINDOW_RESULT_OK, dmPlatform::OpenWindow(first, params));
    ASSERT_EQ(WINDOW_RESULT_OK, dmPlatform::OpenWindow(second, params));
    HWND hwnd = dmPlatform::GetWindowsHWND(second);

    dmPlatform::CloseWindow(first);
    g_Mock.m_Connected[0] = g_Mock.m_Connected[1] = true;
    SendMessageW(hwnd, WM_DEVICECHANGE, 0, 0);
    dmPlatform::PollEvents(second);
    EXPECT_EQ(0u, first_events.m_Connected[0]);
    EXPECT_EQ(1u, second_events.m_Connected[0]);

    // The second controller disappears before the first window can use it.
    g_Mock.m_Connected[1] = false;
    ASSERT_EQ(WINDOW_RESULT_OK, dmPlatform::OpenWindow(first, params));
    EXPECT_EQ(1u, first_events.m_Connected[0]);
    EXPECT_EQ(0u, first_events.m_Connected[1]);
    EXPECT_EQ(0u, first_events.m_Disconnected[1]);
    EXPECT_EQ(1u, second_events.m_Connected[0]);
    EXPECT_EQ(1u, second_events.m_Disconnected[1]);

    // A different controller takes the same slot while the first window is closed.
    dmPlatform::CloseWindow(first);
    g_Mock.m_Connected[0] = false;
    g_Mock.m_Connected[3] = true;
    SendMessageW(hwnd, WM_DEVICECHANGE, 0, 0);
    dmPlatform::PollEvents(second);
    EXPECT_EQ(0u, first_events.m_Disconnected[0]);
    ASSERT_EQ(WINDOW_RESULT_OK, dmPlatform::OpenWindow(first, params));
    EXPECT_EQ(1u, first_events.m_Disconnected[0]);
    EXPECT_EQ(2u, first_events.m_Connected[0]);
    EXPECT_EQ(WINDOW_GAMEPAD_EVENT_CONNECTED, first_events.m_LastEvent[0]);
    EXPECT_EQ(1u, second_events.m_Disconnected[0]);
    EXPECT_EQ(2u, second_events.m_Connected[0]);

    dmPlatform::CloseWindow(first);
    g_Mock.m_Connected[3] = false;
    dmPlatform::PollEvents(second);
    ASSERT_EQ(WINDOW_RESULT_OK, dmPlatform::OpenWindow(first, params));
    dmPlatform::PollEvents(first);
    EXPECT_EQ(2u, first_events.m_Disconnected[0]);
    EXPECT_EQ(2u, second_events.m_Disconnected[0]);
    dmPlatform::DeleteWindow(first);
    dmPlatform::DeleteWindow(second);
}

// Verifies native XInput user IDs survive slot assignment, duplicate arrivals, removal and reuse.
TEST_F(Win32Joystick, HotplugAndIdentity)
{
    HWindow window = dmPlatform::NewWindow();
    ASSERT_NE((HWindow)0, window);
    WindowCreateParams params;
    WindowCreateParamsInitialize(&params);
    params.m_GraphicsApi = WINDOW_GRAPHICS_API_DIRECTX;
    params.m_Hidden = true;
    GamepadEvents events = {};
    g_Mock.m_Connected[3] = true;
    dmPlatform::SetGamepadEventCallback(window, OnGamepad, &events);
    ASSERT_EQ(WINDOW_RESULT_OK, dmPlatform::OpenWindow(window, params));
    ASSERT_EQ(1U, events.m_Connected[0]);
    ASSERT_STREQ("030000005e0400008e02000000000000", dmPlatform::GetJoystickDeviceGuid(window, 0));

    g_Mock.m_Connected[1] = true;
    HWND hwnd = dmPlatform::GetWindowsHWND(window);
    SendMessageW(hwnd, WM_DEVICECHANGE, 0, 0);
    dmPlatform::PollEvents(window);
    ASSERT_EQ(1U, events.m_Connected[0]);
    ASSERT_EQ(1U, events.m_Connected[1]);
    ASSERT_STREQ("78696e70757401000000000000000000", dmPlatform::GetJoystickDeviceGuid(window, 1));
    // Change each control after the last window poll to exercise all three direct reads.
    g_Mock.m_State[3].Gamepad.wButtons = XINPUT_GAMEPAD_A;
    uint8_t buttons[2] = {};
    ASSERT_EQ(2U, dmPlatform::GetJoystickButtons(window, 0, buttons, sizeof(buttons)));
    ASSERT_EQ(1U, buttons[0]);
    g_Mock.m_State[3].Gamepad.sThumbLX = 32767;
    float axis;
    ASSERT_EQ(1U, dmPlatform::GetJoystickAxes(window, 0, &axis, 1));
    ASSERT_EQ(1.0f, axis);
    g_Mock.m_State[3].Gamepad.wButtons = XINPUT_GAMEPAD_DPAD_UP;
    uint8_t hat;
    ASSERT_EQ(1U, dmPlatform::GetJoystickHats(window, 0, &hat, 1));
    ASSERT_EQ(1U, hat);
    g_Mock.m_Connected[1] = false;
    ASSERT_EQ(0U, dmPlatform::GetJoystickButtons(window, 1, buttons, sizeof(buttons)));
    ASSERT_EQ(1U, events.m_Disconnected[1]);
    ASSERT_FALSE(dmPlatform::GetDeviceState(window, WINDOW_DEVICE_STATE_JOYSTICK_PRESENT, 1));
    g_Mock.m_Connected[2] = true;
    SendMessageW(hwnd, WM_DEVICECHANGE, 0, 0);
    dmPlatform::PollEvents(window);
    ASSERT_EQ(2U, events.m_Connected[1]);
    ASSERT_EQ(1U, events.m_Connected[0]);
    ASSERT_EQ(0U, events.m_Disconnected[0]);
    // Identity queries must observe removal before the next window poll.
    g_Mock.m_Connected[3] = g_Mock.m_Connected[2] = false;
    EXPECT_FALSE(dmPlatform::GetJoystickDeviceName(window, 0));
    EXPECT_FALSE(dmPlatform::GetJoystickDeviceGuid(window, 1));
    EXPECT_EQ(1U, events.m_Disconnected[0]);
    EXPECT_EQ(2U, events.m_Disconnected[1]);
    dmPlatform::DeleteWindow(window);
}

// Learning a missing hardware ID must preserve the active mapping and still allow later replacements.
TEST_F(Win32Joystick, DelayedHardwareId)
{
    HWindow window = dmPlatform::NewWindow();
    WindowCreateParams params;
    WindowCreateParamsInitialize(&params);
    params.m_GraphicsApi = WINDOW_GRAPHICS_API_DIRECTX;
    params.m_Hidden = true;
    GamepadEvents events = {};
    dmPlatform::SetGamepadEventCallback(window, OnGamepad, &events);
    g_Mock.m_Connected[3] = true;
    g_Mock.m_State[3].Gamepad.wButtons = XINPUT_GAMEPAD_A;
    g_Mock.m_XInputProduct[3] = 0;
    ASSERT_EQ(WINDOW_RESULT_OK, dmPlatform::OpenWindow(window, params));
    HWND hwnd = dmPlatform::GetWindowsHWND(window);
    EXPECT_STREQ("78696e70757401000000000000000000", dmPlatform::GetJoystickDeviceGuid(window, 0));

    g_Mock.m_XInputProduct[3] = 0x028e;
    SendMessageW(hwnd, WM_DEVICECHANGE, 0, 0);
    dmPlatform::PollEvents(window);
    EXPECT_EQ(1U, events.m_Connected[0]);
    EXPECT_EQ(0U, events.m_Disconnected[0]);
    EXPECT_STREQ("78696e70757401000000000000000000", dmPlatform::GetJoystickDeviceGuid(window, 0));
    const dmPlatform::Win32JoystickPacket* packet = dmPlatform::GetWin32JoystickPacket(0);
    ASSERT_TRUE(packet);
    EXPECT_EQ(1U, packet->m_Buttons[0]);

    g_Mock.m_XInputProduct[3] = 0x1234;
    SendMessageW(hwnd, WM_DEVICECHANGE, 0, 0);
    dmPlatform::PollEvents(window);
    EXPECT_EQ(2U, events.m_Connected[0]);
    EXPECT_EQ(1U, events.m_Disconnected[0]);
    EXPECT_STREQ("030000005e0400003412000000000000", dmPlatform::GetJoystickDeviceGuid(window, 0));
    dmPlatform::DeleteWindow(window);
}

// A pad replacing another between polls must report its identity and sample in the same slot exactly once.
TEST_F(Win32Joystick, ReplaceXInputBetweenPolls)
{
    HWindow window = dmPlatform::NewWindow();
    WindowCreateParams params;
    WindowCreateParamsInitialize(&params);
    params.m_GraphicsApi = WINDOW_GRAPHICS_API_DIRECTX;
    params.m_Hidden = true;
    GamepadEvents events = {};
    dmPlatform::SetGamepadEventCallback(window, OnGamepad, &events);
    g_Mock.m_Connected[3] = true;
    g_Mock.m_State[3].Gamepad.wButtons = XINPUT_GAMEPAD_A;
    ASSERT_EQ(WINDOW_RESULT_OK, dmPlatform::OpenWindow(window, params));
    HWND hwnd = dmPlatform::GetWindowsHWND(window);
    EXPECT_EQ(1U, events.m_Connected[0]);
    EXPECT_STREQ("030000005e0400008e02000000000000", dmPlatform::GetJoystickDeviceGuid(window, 0));

    // Missing extended capabilities on an unrelated device change must preserve the known GUID.
    g_Mock.m_XInputProduct[3] = 0;
    SendMessageW(hwnd, WM_DEVICECHANGE, 0, 0);
    dmPlatform::PollEvents(window);
    EXPECT_EQ(0U, events.m_Disconnected[0]);
    EXPECT_STREQ("030000005e0400008e02000000000000", dmPlatform::GetJoystickDeviceGuid(window, 0));

    g_Mock.m_XInputProduct[3] = 0x1234;
    g_Mock.m_State[3].Gamepad.wButtons = XINPUT_GAMEPAD_B;
    g_Mock.m_XInputReads[3] = 0;
    SendMessageW(hwnd, WM_DEVICECHANGE, 0, 0);
    dmPlatform::PollEvents(window);
    EXPECT_EQ(1U, g_Mock.m_XInputReads[3]);
    EXPECT_EQ(1U, events.m_Disconnected[0]);
    EXPECT_EQ(2U, events.m_Connected[0]);
    const dmPlatform::Win32JoystickPacket* packet = dmPlatform::GetWin32JoystickPacket(0);
    ASSERT_TRUE(packet);
    EXPECT_EQ(0U, packet->m_Buttons[0]);
    EXPECT_EQ(1U, packet->m_Buttons[1]);
    EXPECT_STREQ("030000005e0400003412000000000000", dmPlatform::GetJoystickDeviceGuid(window, 0));

    SendMessageW(hwnd, WM_DEVICECHANGE, 0, 0);
    dmPlatform::PollEvents(window);
    EXPECT_EQ(1U, events.m_Disconnected[0]);
    EXPECT_EQ(2U, events.m_Connected[0]);
    dmPlatform::DeleteWindow(window);
}

// A replacement can reuse a live user index before its hardware ID is ready, with no second device change.
TEST_F(Win32Joystick, RetryReplacementIdentity)
{
    HWindow window = dmPlatform::NewWindow();
    WindowCreateParams params;
    WindowCreateParamsInitialize(&params);
    params.m_GraphicsApi = WINDOW_GRAPHICS_API_DIRECTX;
    params.m_Hidden = true;
    GamepadEvents events = {};
    dmPlatform::SetGamepadEventCallback(window, OnGamepad, &events);
    g_Mock.m_Connected[3] = true;
    g_Mock.m_State[3].Gamepad.wButtons = XINPUT_GAMEPAD_A;
    ASSERT_EQ(WINDOW_RESULT_OK, dmPlatform::OpenWindow(window, params));
    const dmPlatform::Win32JoystickPacket* packet = dmPlatform::GetWin32JoystickPacket(0);
    ASSERT_TRUE(packet);
    EXPECT_STREQ("030000005e0400008e02000000000000", packet->m_Guid);

    g_Mock.m_State[3].Gamepad.wButtons = XINPUT_GAMEPAD_B;
    g_Mock.m_XInputProduct[3] = 0;
    g_Mock.m_XInputIdentityReads[3] = 0;
    SendMessageW(dmPlatform::GetWindowsHWND(window), WM_DEVICECHANGE, 0, 0);
    dmPlatform::Win32PollJoysticks(true, 100);
    dmPlatform::Win32PollJoysticks(true, 3099);
    EXPECT_EQ(1U, g_Mock.m_XInputIdentityReads[3]);
    dmPlatform::Win32PollJoysticks(true, 3100);
    EXPECT_EQ(2U, g_Mock.m_XInputIdentityReads[3]);
    packet = dmPlatform::GetWin32JoystickPacket(0);
    ASSERT_TRUE(packet);
    EXPECT_EQ(1U, packet->m_Buttons[1]);
    EXPECT_STREQ("030000005e0400008e02000000000000", packet->m_Guid);
    EXPECT_EQ(0U, events.m_Disconnected[0]);

    g_Mock.m_XInputProduct[3] = 0x1234;
    g_Mock.m_XInputReads[3] = 0;
    dmPlatform::Win32PollJoysticks(true, 6100);
    EXPECT_EQ(1U, g_Mock.m_XInputReads[3]);
    EXPECT_EQ(3U, g_Mock.m_XInputIdentityReads[3]);
    packet = dmPlatform::GetWin32JoystickPacket(0);
    ASSERT_TRUE(packet);
    EXPECT_STREQ("030000005e0400003412000000000000", packet->m_Guid);
    EXPECT_EQ(1U, packet->m_Buttons[1]);
    EXPECT_EQ(1U, events.m_Disconnected[0]);
    EXPECT_EQ(2U, events.m_Connected[0]);

    // A resolved identity needs no more timer queries or connection events.
    dmPlatform::Win32PollJoysticks(true, 9100);
    EXPECT_EQ(3U, g_Mock.m_XInputIdentityReads[3]);
    EXPECT_EQ(1U, events.m_Disconnected[0]);
    EXPECT_EQ(2U, events.m_Connected[0]);
    dmPlatform::DeleteWindow(window);
}

static void UnplugOnConnect(void* data, int slot, WindowGamepadEvent event)
{
    if (event == WINDOW_GAMEPAD_EVENT_CONNECTED)
    {
        HWindow window = (HWindow)data;
        g_Mock.m_Connected[0] = false;
        dmPlatform::PollEvents(window);
        EXPECT_STREQ("Xbox Controller", dmPlatform::GetJoystickDeviceName(window, slot));
    }
}

// A removal before or during a connection broadcast must never leave a later listener connected.
TEST_F(Win32Joystick, RemovalDuringDiscovery)
{
    HWindow observer = dmPlatform::NewWindow();
    HWindow first = dmPlatform::NewWindow();
    WindowCreateParams params;
    WindowCreateParamsInitialize(&params);
    params.m_GraphicsApi = WINDOW_GRAPHICS_API_DIRECTX;
    params.m_Hidden = true;
    GamepadEvents events = {};
    dmPlatform::SetGamepadEventCallback(observer, OnGamepad, &events);
    dmPlatform::SetGamepadEventCallback(first, UnplugOnConnect, first);
    ASSERT_EQ(WINDOW_RESULT_OK, dmPlatform::OpenWindow(observer, params));
    ASSERT_EQ(WINDOW_RESULT_OK, dmPlatform::OpenWindow(first, params));

    // Capabilities succeeded, but the device vanished before its first state query.
    HWND hwnd = dmPlatform::GetWindowsHWND(first);
    g_Mock.m_Connected[0] = true;
    g_Mock.m_StateResult[0] = ERROR_DEVICE_NOT_CONNECTED;
    SendMessageW(hwnd, WM_DEVICECHANGE, 0, 0);
    dmPlatform::PollEvents(first);
    EXPECT_EQ(0u, events.m_Connected[0]);
    EXPECT_EQ(0u, events.m_Disconnected[0]);

    // The first listener now unplugs a live device and pumps events inside the callback.
    g_Mock.m_StateResult[0] = ERROR_SUCCESS;
    SendMessageW(hwnd, WM_DEVICECHANGE, 0, 0);
    dmPlatform::PollEvents(first);
    EXPECT_EQ(1u, events.m_Connected[0]);
    EXPECT_EQ(0u, events.m_Disconnected[0]);
    dmPlatform::PollEvents(observer);
    EXPECT_EQ(1u, events.m_Disconnected[0]);
    EXPECT_FALSE(dmPlatform::GetDeviceState(first, WINDOW_DEVICE_STATE_JOYSTICK_PRESENT, 0));
    dmPlatform::DeleteWindow(first);
    dmPlatform::DeleteWindow(observer);
}

// Retry a vacant XInput index after a failed first read even if no more WM_DEVICECHANGE messages arrive.
TEST_F(Win32Joystick, RetryVacantIndexAfterDiscovery)
{
    HWindow window = dmPlatform::NewWindow();
    WindowCreateParams params;
    WindowCreateParamsInitialize(&params);
    params.m_GraphicsApi = WINDOW_GRAPHICS_API_DIRECTX;
    params.m_Hidden = true;
    GamepadEvents events = {};
    dmPlatform::SetGamepadEventCallback(window, OnGamepad, &events);
    ASSERT_EQ(WINDOW_RESULT_OK, dmPlatform::OpenWindow(window, params));

    g_Mock.m_Connected[0] = true;
    g_Mock.m_StateResult[0] = ERROR_DEVICE_NOT_CONNECTED;
    g_Mock.m_XInputReads[0] = 0;
    dmPlatform::Win32JoysticksChanged(false);
    dmPlatform::Win32PollJoysticks(true, 100);
    ASSERT_EQ(1U, g_Mock.m_XInputReads[0]);
    g_Mock.m_StateResult[0] = ERROR_SUCCESS;
    dmPlatform::Win32PollJoysticks(true, 3099);
    EXPECT_EQ(1U, g_Mock.m_XInputReads[0]);
    EXPECT_EQ(0U, events.m_Connected[0]);
    dmPlatform::Win32PollJoysticks(true, 3100);
    EXPECT_EQ(2U, g_Mock.m_XInputReads[0]);
    EXPECT_EQ(1U, events.m_Connected[0]);
    dmPlatform::Win32PollJoysticks(true, 6100);
    EXPECT_EQ(3U, g_Mock.m_XInputReads[0]);
    EXPECT_EQ(1U, events.m_Connected[0]);
    EXPECT_EQ(0U, events.m_Disconnected[0]);
    dmPlatform::DeleteWindow(window);
}

// A newly connected controller must recover from an unavailable first sample without another device change.
TEST_F(Win32Joystick, DiscoverBeforeFirstStateIsReady)
{
    HWindow window = dmPlatform::NewWindow();
    WindowCreateParams params;
    WindowCreateParamsInitialize(&params);
    params.m_GraphicsApi = WINDOW_GRAPHICS_API_DIRECTX;
    params.m_Hidden = true;
    GamepadEvents events = {};
    dmPlatform::SetGamepadEventCallback(window, OnGamepad, &events);
    g_Mock.m_Connected[0] = true;
    g_Mock.m_StateResult[0] = ERROR_NOT_READY;
    ASSERT_EQ(WINDOW_RESULT_OK, dmPlatform::OpenWindow(window, params));
    EXPECT_EQ(1u, events.m_Connected[0]);
    EXPECT_TRUE(dmPlatform::GetDeviceState(window, WINDOW_DEVICE_STATE_JOYSTICK_PRESENT, 0));

    g_Mock.m_StateResult[0] = ERROR_SUCCESS;
    g_Mock.m_State[0].Gamepad.wButtons = XINPUT_GAMEPAD_A;
    dmPlatform::PollEvents(window);
    uint8_t button = 0;
    EXPECT_EQ(1u, dmPlatform::GetJoystickButtons(window, 0, &button, 1));
    EXPECT_EQ(1u, button);
    EXPECT_EQ(1u, events.m_Connected[0]);
    dmPlatform::DeleteWindow(window);
}

// Unreadable XInput samples must release sticks, triggers, buttons and hats until a fresh sample arrives.
TEST_F(Win32Joystick, FailedStateReleasesControls)
{
    HWindow window = dmPlatform::NewWindow();
    g_Mock.m_Connected[0] = true;
    g_Mock.m_State[0] = XINPUT_STATE();
    float centered_axes[6] = {};
    EXPECT_EQ(6u, dmPlatform::GetJoystickAxes(window, 0, centered_axes, 6));
    XINPUT_GAMEPAD& pad = g_Mock.m_State[0].Gamepad;
    pad.sThumbLX = 32767;
    pad.bRightTrigger = 255;
    pad.wButtons = XINPUT_GAMEPAD_A | XINPUT_GAMEPAD_DPAD_UP;

    float axes[6] = {};
    uint8_t button = 0, hat = 0;
    EXPECT_EQ(6u, dmPlatform::GetJoystickAxes(window, 0, axes, 6));
    EXPECT_EQ(1.0f, axes[0]);
    EXPECT_EQ(1.0f, axes[5]);
    EXPECT_EQ(1u, dmPlatform::GetJoystickButtons(window, 0, &button, 1));
    EXPECT_EQ(1u, button);
    EXPECT_EQ(1u, dmPlatform::GetJoystickHats(window, 0, &hat, 1));
    EXPECT_EQ(1u, hat);

    g_Mock.m_StateResult[0] = ERROR_GEN_FAILURE;
    EXPECT_TRUE(dmPlatform::GetDeviceState(window, WINDOW_DEVICE_STATE_JOYSTICK_PRESENT, 0));
    const dmPlatform::Win32JoystickPacket* packet = dmPlatform::GetWin32JoystickPacket(0);
    ASSERT_TRUE(packet);
    EXPECT_TRUE(packet->m_InputLost);
    EXPECT_EQ(6u, dmPlatform::GetJoystickAxes(window, 0, axes, 6));
    EXPECT_EQ(centered_axes[0], axes[0]);
    EXPECT_EQ(-1.0f, axes[5]);
    EXPECT_EQ(1u, dmPlatform::GetJoystickButtons(window, 0, &button, 1));
    EXPECT_EQ(0u, button);
    EXPECT_EQ(1u, dmPlatform::GetJoystickHats(window, 0, &hat, 1));
    EXPECT_EQ(0u, hat);

    g_Mock.m_StateResult[0] = ERROR_SUCCESS;
    EXPECT_EQ(1u, dmPlatform::GetJoystickButtons(window, 0, &button, 1));
    EXPECT_EQ(1u, button);
    packet = dmPlatform::GetWin32JoystickPacket(0);
    ASSERT_TRUE(packet);
    EXPECT_FALSE(packet->m_InputLost);
    dmPlatform::DeleteWindow(window);
}

// Registering on an open window must let HID finish installing its driver before reporting existing gamepads.
TEST_F(Win32Joystick, RegisterWithConnectedGamepad)
{
    memset(g_Mock.m_Connected, 0, sizeof(g_Mock.m_Connected));
    g_Mock.m_Connected[0] = true;
    HWindow window = dmPlatform::NewWindow();
    WindowCreateParams params;
    WindowCreateParamsInitialize(&params);
    params.m_GraphicsApi = WINDOW_GRAPHICS_API_DIRECTX;
    params.m_Hidden = true;
    ASSERT_EQ(WINDOW_RESULT_OK, dmPlatform::OpenWindow(window, params));

    GamepadEvents events = {};
    dmPlatform::SetGamepadEventCallback(window, OnGamepad, &events);
    ASSERT_EQ(0U, events.m_Connected[0]);
    ASSERT_TRUE(dmPlatform::GetDeviceState(window, WINDOW_DEVICE_STATE_JOYSTICK_PRESENT, 0));
    ASSERT_EQ(1U, events.m_Connected[0]);
    dmPlatform::PollEvents(window);
    ASSERT_EQ(1U, events.m_Connected[0]);
    dmPlatform::DeleteWindow(window);
}

struct Win32JoystickDiscovery : public jc_test_base_class
{
    HWindow       m_Window;
    GamepadEvents m_Events;

    void SetUp()
    {
        InitMockJoystickContext();
        m_Events = GamepadEvents();
        m_Window = dmPlatform::NewWindow();
        dmPlatform::SetGamepadEventCallback(m_Window, OnGamepad, &m_Events);
    }

    void Open()
    {
        WindowCreateParams params;
        WindowCreateParamsInitialize(&params);
        params.m_GraphicsApi = WINDOW_GRAPHICS_API_DIRECTX;
        params.m_Hidden = true;
        ASSERT_EQ(WINDOW_RESULT_OK, dmPlatform::OpenWindow(m_Window, params));
    }

    void Rescan(DWORD now)
    {
        dmPlatform::Win32JoysticksChanged(false);
        dmPlatform::Win32PollJoysticks(true, now);
    }

    void CheckContinuousPlayer(unsigned slot)
    {
        EXPECT_EQ(1U, m_Events.m_Connected[slot]);
        EXPECT_EQ(0U, m_Events.m_Disconnected[slot]);
    }

    void CheckDelayedFilter(WORD initial_product);
    void CheckBluetoothOverflow(bool reused);
    void CheckReusedSlot();
    void CheckLateIdentity(HRESULT path_result);
    void OpenPathlessPair(bool reverse);
    void OpenPathlessTrio();
    void CheckXusbRemoval(bool delayed, WORD product, unsigned remaining_user);
    void StartLateUser(DWORD& now);
    enum AliasArrival
    {
        BOTH_USERS_FIRST,
        USERS_WITH_FIRST_PATH,
        ONE_USER_WITH_FIRST_PATH,
        SECOND_USER_LATE,
        ORDINARY_PATH_FIRST,
    };
    void CheckStaggeredAliases(unsigned first, AliasArrival arrival);
    void CheckHandoffUsers(const unsigned* users, unsigned count, bool staggered);
    void CheckNewPlayer(unsigned count);
    void CheckLateThirdController(bool partial_list);
    void CheckLateDirectPath(bool reverse, HRESULT path_result, bool fail_query);
    void CheckLateRawInput(bool empty);
    void CheckLateSinglePath(HRESULT initial_result);
    void CheckShortStartupList(HRESULT path_result, uint32_t count);
    void CheckLateAliasPath(HRESULT initial_result, HRESULT retry_result);

    void NotifyArrival()
    {
        DEV_BROADCAST_DEVICEINTERFACE_W arrival = {};
        arrival.dbcc_size = sizeof(arrival);
        arrival.dbcc_devicetype = DBT_DEVTYP_DEVICEINTERFACE;
        SendMessageW(dmPlatform::GetWindowsHWND(m_Window), WM_DEVICECHANGE, DBT_DEVICEARRIVAL, (LPARAM)&arrival);
    }

    void TearDown()
    {
        dmPlatform::DeleteWindow(m_Window);
    }

};

static void ReplaceOtherUser(void* data, int slot, WindowGamepadEvent event)
{
    Win32JoystickDiscovery* test = (Win32JoystickDiscovery*)data;
    OnGamepad(&test->m_Events, slot, event);
    if (slot == 1)
    {
        g_Mock.m_XInputProduct[3] = 0x1234;
        g_Mock.m_State[3].Gamepad.wButtons = XINPUT_GAMEPAD_B;
        dmPlatform::Win32JoysticksChanged(false);
        dmPlatform::PollEvents(test->m_Window);
    }
}

// A callback can pump a device change between another user's state and identity queries.
TEST_F(Win32JoystickDiscovery, ReplacementDuringConnectCallback)
{
    g_Mock.m_DirectDeviceCount = 0;
    g_Mock.m_Connected[3] = true;
    g_Mock.m_State[3].Gamepad.wButtons = XINPUT_GAMEPAD_A;
    dmPlatform::SetGamepadEventCallback(m_Window, ReplaceOtherUser, this);
    Open();
    g_Mock.m_Connected[0] = true;
    Rescan(100);
    ASSERT_EQ(1U, m_Events.m_Connected[1]);
    const dmPlatform::Win32JoystickPacket* packet = dmPlatform::GetWin32JoystickPacket(0);
    ASSERT_TRUE(packet && packet->m_Buttons[0]);
    EXPECT_STREQ("030000005e0400008e02000000000000", packet->m_Guid);
    EXPECT_EQ(0U, m_Events.m_Disconnected[0]);

    dmPlatform::Win32PollJoysticks(true, 101);
    packet = dmPlatform::GetWin32JoystickPacket(0);
    ASSERT_TRUE(packet && !packet->m_Buttons[0] && packet->m_Buttons[1]);
    EXPECT_STREQ("030000005e0400003412000000000000", packet->m_Guid);
    EXPECT_EQ(1U, m_Events.m_Disconnected[0]);
    EXPECT_EQ(2U, m_Events.m_Connected[0]);
    EXPECT_EQ(1U, m_Events.m_Connected[1]);
}

// A DirectInput interface can arrive before XInput. Never connect it twice or change its layout on the timer.
TEST_F(Win32JoystickDiscovery, InterfaceBeforeUser)
{
    g_Mock.m_DirectPaths[0] = L"\\\\?\\HID#VID_045E&PID_028E&IG_00#pad";
    Open();
    EXPECT_EQ(0U, m_Events.m_Connected[0]);
    EXPECT_EQ(1U, g_Mock.m_DirectReleases);
    EXPECT_EQ(0U, g_Mock.m_DirectReads);

    g_Mock.m_Connected[3] = true;
    g_Mock.m_StateResult[3] = ERROR_DEVICE_NOT_CONNECTED;
    Rescan(100);
    EXPECT_EQ(0U, m_Events.m_Connected[0]);
    g_Mock.m_StateResult[3] = ERROR_SUCCESS;
    g_Mock.m_State[3].Gamepad.wButtons = XINPUT_GAMEPAD_B;
    dmPlatform::Win32PollJoysticks(true, 3100);
    const dmPlatform::Win32JoystickPacket* packet = dmPlatform::GetWin32JoystickPacket(0);
    ASSERT_TRUE(packet && packet->m_IsXInput && packet->m_Buttons[1]);
    EXPECT_EQ(1U, m_Events.m_Connected[0]);
    EXPECT_EQ(0U, m_Events.m_Disconnected[0]);
    EXPECT_EQ(0U, m_Events.m_Connected[1]);
    EXPECT_EQ(2U, g_Mock.m_DirectEnumerations);
    EXPECT_EQ(2U, g_Mock.m_DirectReleases);
    EXPECT_EQ(0U, g_Mock.m_DirectReads);
}

// The wireless ROG Pugio II receiver alone must produce no gamepad connections (#14148).
TEST_F(Win32JoystickDiscovery, IgnoreWirelessRogPugioII)
{
    g_Mock.m_DirectLayout = MOCK_DIRECT_XBOX;
    g_Mock.m_DirectDeviceCount = 5;
    for (unsigned i = 0; i < g_Mock.m_DirectDeviceCount; ++i)
    {
        g_Mock.m_DirectProducts[i] = MAKELONG(0x0b05, 0x1908);
    }

    Open();
    EXPECT_EQ(1U, g_Mock.m_DirectEnumerations);
    EXPECT_EQ(0U, g_Mock.m_CreateAttempts);
    EXPECT_EQ(0U, m_Events.m_Connected[0]);
    EXPECT_FALSE(dmPlatform::GetWin32JoystickPacket(0));
}

// The ROG Pugio II exposes five gamepads per connection. Neither USB nor wireless should take a slot.
TEST_F(Win32JoystickDiscovery, IgnoreRogPugioII)
{
    // Enumerate the mouse first and keep the ASUS controller at index zero when the mouse is unplugged.
    g_Mock.m_DirectLayout = MOCK_DIRECT_XBOX;
    g_Mock.m_ReverseDirectOrder = true;
    g_Mock.m_DirectProducts[0] = MAKELONG(0x0b05, 0x1234);
    for (unsigned i = 1; i <= 5; ++i)
    {
        g_Mock.m_DirectProducts[i] = MAKELONG(0x0b05, 0x1906);
        g_Mock.m_DirectProducts[i + 5] = MAKELONG(0x0b05, 0x1908);
    }

    g_Mock.m_DirectDeviceCount = 11;
    Open();
    const dmPlatform::Win32JoystickPacket* packet = dmPlatform::GetWin32JoystickPacket(0);
    EXPECT_STREQ("03000000050b00003412000000000000", packet ? packet->m_Guid : 0);
    EXPECT_EQ(1U, g_Mock.m_CreateAttempts);

    g_Mock.m_DirectDeviceCount = 1;
    Rescan(100);
    g_Mock.m_DirectDeviceCount = 11;
    Rescan(200);
    packet = dmPlatform::GetWin32JoystickPacket(0);
    EXPECT_TRUE(packet && packet->m_Buttons[0]);
    EXPECT_EQ(3U, g_Mock.m_DirectEnumerations);
    EXPECT_EQ(1U, g_Mock.m_CreateAttempts);
    EXPECT_EQ(1U, m_Events.m_Connected[0]);
    EXPECT_EQ(0U, m_Events.m_Disconnected[0]);
    EXPECT_EQ(0U, m_Events.m_Connected[1]);
}

// Skip the nonfunctional Huntsman V2 and Mini interfaces so the mapped V3 Pro gets the first slot.
TEST_F(Win32JoystickDiscovery, IgnoreHuntsmanAnalogKeyboards)
{
    g_Mock.m_DirectLayout = MOCK_DIRECT_XBOX;
    g_Mock.m_DirectDeviceCount = 3;
    g_Mock.m_DirectProducts[0] = MAKELONG(0x1532, 0x0266);
    g_Mock.m_DirectProducts[1] = MAKELONG(0x1532, 0x0282);
    g_Mock.m_DirectProducts[2] = MAKELONG(0x1532, 0x02a6);
    Open();

    const dmPlatform::Win32JoystickPacket* packet = dmPlatform::GetWin32JoystickPacket(0);
    EXPECT_STREQ("0300000032150000a602000000000000", packet ? packet->m_Guid : 0);
    EXPECT_EQ(1U, g_Mock.m_CreateAttempts);
    EXPECT_EQ(1U, m_Events.m_Connected[0]);
    EXPECT_EQ(0U, m_Events.m_Connected[1]);
}

// A matching Data1 field only identifies the mouse when the product GUID carries the PIDVID marker.
TEST_F(Win32JoystickDiscovery, KeepJoystickWithoutPidVid)
{
    g_Mock.m_DirectLayout = MOCK_DIRECT_JOYSTICK;
    g_Mock.m_DirectProducts[0] = MAKELONG(0x0b05, 0x1906);
    Open();
    EXPECT_EQ(1U, m_Events.m_Connected[0]);
}

// Only the IG_ instance belongs to XInput, even when both controllers report the same vendor and product.
TEST_F(Win32JoystickDiscovery, DirectInputOnlyNeighborWithSameProduct)
{
    g_Mock.m_DirectDeviceCount = 2;
    g_Mock.m_DirectLayout = MOCK_DIRECT_XBOX;
    g_Mock.m_DirectPaths[1] = L"\\\\?\\hid#vid_045e&pid_028e&ig_00#pad";
    g_Mock.m_Connected[3] = true;
    g_Mock.m_State[3].Gamepad.wButtons = XINPUT_GAMEPAD_B;
    Open();

    const dmPlatform::Win32JoystickPacket* first = dmPlatform::GetWin32JoystickPacket(0);
    const dmPlatform::Win32JoystickPacket* second = dmPlatform::GetWin32JoystickPacket(1);
    ASSERT_TRUE(first && first->m_IsXInput && first->m_Buttons[1]);
    ASSERT_TRUE(second && !second->m_IsXInput && second->m_Buttons[0]);
    EXPECT_STREQ(first->m_Guid, second->m_Guid);
    EXPECT_EQ(1U, g_Mock.m_DirectReads);
    EXPECT_EQ(1U, g_Mock.m_DirectReleases);

    g_Mock.m_ReverseDirectOrder = true;
    Rescan(100);
    dmPlatform::Win32PollJoysticks(true, 3100);
    EXPECT_EQ(2U, g_Mock.m_DirectEnumerations);
    EXPECT_EQ(3U, g_Mock.m_CreateAttempts);
    EXPECT_EQ(1U, m_Events.m_Connected[0]);
    EXPECT_EQ(1U, m_Events.m_Connected[1]);
    EXPECT_EQ(0U, m_Events.m_Connected[2]);

    // The XInput user can disappear before its DirectInput interface does.
    g_Mock.m_Connected[3] = false;
    Rescan(3200);
    EXPECT_FALSE(dmPlatform::GetWin32JoystickPacket(0));
    EXPECT_EQ(1U, m_Events.m_Disconnected[0]);
    EXPECT_EQ(0U, m_Events.m_Disconnected[1]);
    second = dmPlatform::GetWin32JoystickPacket(1);
    EXPECT_TRUE(second && second->m_Buttons[0]);
}

// A serial number containing ig_ is not an XInput marker in the device's hardware ID.
TEST_F(Win32JoystickDiscovery, InterfaceMarkerInSerial)
{
    g_Mock.m_DirectDeviceCount = 3;
    g_Mock.m_DirectPaths[0] = L"\\\\?\\HID#VID_045E&PID_028E&MI_00#rig_1234#{guid}";
    g_Mock.m_DirectPaths[1] = L"\\\\?\\HID#VID_045E&PID_028E&MI_00#123&IG_00#{guid}";
    g_Mock.m_DirectPaths[2] = L"\\\\?\\HID#VID_045E&PID_028E&iG_00#123#{guid}";
    Open();
    EXPECT_EQ(1U, m_Events.m_Connected[0]);
    EXPECT_EQ(1U, m_Events.m_Connected[1]);
    EXPECT_EQ(0U, m_Events.m_Connected[2]);
    EXPECT_EQ(2U, g_Mock.m_DirectReads);
    EXPECT_EQ(1U, g_Mock.m_DirectReleases);
}

// XUSB and Bluetooth XInputHID interfaces may have no IG_ marker. A third, ordinary HID must still work.
TEST_F(Win32JoystickDiscovery, XInputWithoutInterfaceMarker)
{
    g_Mock.m_DirectDeviceCount = 3;
    g_Mock.m_DirectLayout = MOCK_DIRECT_XBOX;
    const GUID xusb = { 0xec87f1e3, 0xc13b, 0x4100, { 0xb5, 0xf7, 0x8b, 0x84, 0xd5, 0x42, 0x60, 0xcb } };
    g_Mock.m_DirectClasses[1] = xusb;
    g_Mock.m_DirectDeviceTypes[1] = 0;
    g_Mock.m_DirectPaths[1] = L"\\\\?\\USB#VID_045E&PID_028E#pad#{ec87f1e3-c13b-4100-b5f7-8b84d54260cb}";
    g_Mock.m_DirectPaths[2] = L"\\\\?\\HID#VID_045E&PID_028E#bluetooth";
    g_Mock.m_XInputHidPath = g_Mock.m_DirectPaths[2];
    g_Mock.m_Connected[0] = g_Mock.m_Connected[3] = true;
    g_Mock.m_ExtendedAvailable = false;
    Open();
    const dmPlatform::Win32JoystickPacket* packet = dmPlatform::GetWin32JoystickPacket(2);
    ASSERT_TRUE(packet && !packet->m_IsXInput && packet->m_Buttons[0]);
    EXPECT_EQ(0U, m_Events.m_Connected[3]);
    EXPECT_EQ(1U, g_Mock.m_DirectReads);
    EXPECT_EQ(2U, g_Mock.m_DirectReleases);
}

// Non-HID controllers can be used even if they reject the HID interface path query.
TEST_F(Win32JoystickDiscovery, LegacyDeviceWithoutHidInterface)
{
    g_Mock.m_DirectDeviceTypes[0] = 0;
    g_Mock.m_DirectPathResult = DIERR_NOTINITIALIZED;
    Open();
    const dmPlatform::Win32JoystickPacket* packet = dmPlatform::GetWin32JoystickPacket(0);
    ASSERT_TRUE(packet && !packet->m_IsXInput && packet->m_Buttons[0]);
    EXPECT_EQ(1U, m_Events.m_Connected[0]);
    EXPECT_EQ(0U, g_Mock.m_DirectReleases);
}

// A legacy device with no HID path must not block an XInput user whose optional ID is missing.
TEST_F(Win32JoystickDiscovery, LegacyNeighborWithoutHardwareIds)
{
    g_Mock.m_DirectPathResult = DIERR_UNSUPPORTED;
    g_Mock.m_ExtendedAvailable = false;
    Open();
    Rescan(100);
    const dmPlatform::Win32JoystickPacket* first = dmPlatform::GetWin32JoystickPacket(0);
    ASSERT_TRUE(first && !first->m_IsXInput && first->m_Buttons[0]);

    g_Mock.m_Connected[0] = true;
    g_Mock.m_State[0].Gamepad.wButtons = XINPUT_GAMEPAD_B;
    dmPlatform::Win32PollJoysticks(true, 3100);
    const dmPlatform::Win32JoystickPacket* second = dmPlatform::GetWin32JoystickPacket(1);
    ASSERT_TRUE(second && second->m_IsXInput && second->m_Buttons[1]);
    EXPECT_STREQ("78696e70757401000000000000000000", second->m_Guid);
    EXPECT_EQ(0U, m_Events.m_Disconnected[0]);
    EXPECT_EQ(1U, m_Events.m_Connected[1]);
    EXPECT_EQ(2U, g_Mock.m_DirectEnumerations);
}

// Raw Input can identify an XInput alias even when a HID driver rejects the path property.
TEST_F(Win32JoystickDiscovery, UnsupportedPathWithRawXInput)
{
    g_Mock.m_DirectDeviceCount = 0;
    g_Mock.m_Connected[3] = true;
    g_Mock.m_DirectLayout = MOCK_DIRECT_XBOX;
    g_Mock.m_RawXInputOnlyProduct = MockDirectProductId();
    Open();
    g_Mock.m_DirectDeviceCount = 1;
    g_Mock.m_DirectPaths[0] = L"HID#VID_045E&PID_028E&IG_00#A";
    const HRESULT rejected[] = { DIERR_UNSUPPORTED, DIERR_OBJECTNOTFOUND, DIERR_INVALIDPARAM };
    for (unsigned i = 0; i < DM_ARRAY_SIZE(rejected); ++i)
    {
        g_Mock.m_DirectPathResult = rejected[i];
        Rescan(100 + i);
        EXPECT_EQ(0U, m_Events.m_Connected[1]);
    }

    g_Mock.m_DirectPathResult = DI_OK;
    Rescan(200);
    EXPECT_EQ(1U, m_Events.m_Connected[0]);
    EXPECT_EQ(0U, m_Events.m_Disconnected[0]);
    EXPECT_EQ(0U, m_Events.m_Connected[1]);
    EXPECT_EQ(0U, g_Mock.m_DirectReads);
    EXPECT_EQ(g_Mock.m_CreateAttempts, g_Mock.m_DirectReleases);
}

// Raw Input can be incomplete while Windows adds the HID device. Delay a pathless alias until it can be checked.
TEST_F(Win32JoystickDiscovery, RetryRawInputForUnsupportedPath)
{
    g_Mock.m_DirectDeviceCount = 0;
    g_Mock.m_Connected[3] = true;
    g_Mock.m_DirectLayout = MOCK_DIRECT_XBOX;
    Open();

    g_Mock.m_DirectDeviceCount = 1;
    g_Mock.m_DirectPathResult = DIERR_UNSUPPORTED;
    g_Mock.m_RawQueryFailed = true;
    Rescan(100);
    ASSERT_EQ(0U, m_Events.m_Connected[1]);

    g_Mock.m_RawQueryFailed = false;
    g_Mock.m_RawXInputOnlyProduct = MockDirectProductId();
    dmPlatform::Win32PollJoysticks(true, 3100);
    EXPECT_EQ(2U, g_Mock.m_RawQueryCount);
    EXPECT_EQ(0U, m_Events.m_Connected[1]);
    EXPECT_EQ(1U, m_Events.m_Connected[0]);
    EXPECT_EQ(0U, m_Events.m_Disconnected[0]);
    EXPECT_EQ(g_Mock.m_CreateAttempts, g_Mock.m_DirectReleases);
}

static void PollDiscovery(DWORD& now, unsigned ticks)
{
    for (unsigned i = 0; i < ticks; ++i)
    {
        now += 3000;
        dmPlatform::Win32PollJoysticks(true, now);
    }
}

void Win32JoystickDiscovery::CheckLateRawInput(bool empty)
{
    g_Mock.m_DirectLayout = MOCK_DIRECT_XBOX;
    g_Mock.m_DirectPathResult = DIERR_UNSUPPORTED;
    g_Mock.m_RawQueryFailed = true;
    Open();
    DWORD now = GetTickCount();
    PollDiscovery(now, 5);
    EXPECT_EQ(0U, m_Events.m_Connected[0]);
    EXPECT_EQ(3U, g_Mock.m_DirectEnumerations);

    // No XInput user or device notification will trigger another scan.
    const uint32_t queries = g_Mock.m_RawQueryCount;
    g_Mock.m_RawQueryFailed = false;
    g_Mock.m_RawListEmpty = empty;
    PollDiscovery(now, 1);
    const dmPlatform::Win32JoystickPacket* pad = dmPlatform::GetWin32JoystickPacket(0);
    EXPECT_TRUE(pad && !pad->m_IsXInput && pad->m_Buttons[0]);
    EXPECT_EQ(queries + 1, g_Mock.m_RawQueryCount);
    EXPECT_EQ(4U, g_Mock.m_DirectEnumerations);

    PollDiscovery(now, 5);
    EXPECT_EQ(1U, m_Events.m_Connected[0]);
    EXPECT_EQ(0U, m_Events.m_Disconnected[0]);
    EXPECT_EQ(4U, g_Mock.m_DirectEnumerations);
}

// A pathless DirectInput pad can outlive the startup retries before Raw Input first succeeds.
TEST_F(Win32JoystickDiscovery, LateRawInputWithoutXInputUser)
{
    CheckLateRawInput(false);
}

// An empty success is meaningful for legacy devices even when the previous failure also returned zero counts.
TEST_F(Win32JoystickDiscovery, LateEmptyRawInput)
{
    CheckLateRawInput(true);
}

// A successful but incomplete list may outlast all startup retries. Query it without rescanning stable devices.
TEST_F(Win32JoystickDiscovery, LatePartialRawInput)
{
    g_Mock.m_DirectLayout = MOCK_DIRECT_XBOX;
    g_Mock.m_DirectDeviceCount = 2;
    g_Mock.m_DirectPathResult = DIERR_UNSUPPORTED;
    g_Mock.m_RawQueryFailed = true;
    Open();
    DWORD now = GetTickCount();
    PollDiscovery(now, 5);
    g_Mock.m_RawQueryFailed = false;
    g_Mock.m_RawDeviceMask = 1;
    PollDiscovery(now, 5);
    const uint32_t scans = g_Mock.m_DirectEnumerations;
    PollDiscovery(now, 5);
    EXPECT_EQ(scans, g_Mock.m_DirectEnumerations);
    EXPECT_EQ(0U, m_Events.m_Connected[0]);

    g_Mock.m_RawDeviceMask = 3;
    PollDiscovery(now, 1);
    EXPECT_EQ(1U, m_Events.m_Connected[0]);
    EXPECT_EQ(1U, m_Events.m_Connected[1]);
    PollDiscovery(now, 5);
    EXPECT_EQ(scans + 1, g_Mock.m_DirectEnumerations);
}

// A successful timer probe must not restart full enumeration forever if the path then fails to open.
TEST_F(Win32JoystickDiscovery, LateRawInputWithStartingDriver)
{
    g_Mock.m_DirectLayout = MOCK_DIRECT_XBOX;
    g_Mock.m_DirectPathResult = DIERR_UNSUPPORTED;
    g_Mock.m_RawQueryFailed = true;
    Open();
    DWORD now = GetTickCount();
    PollDiscovery(now, 5);
    g_Mock.m_RawQueryFailed = false;
    g_Mock.m_DirectPathResult = DIERR_NOTINITIALIZED;
    PollDiscovery(now, 10);
    const uint32_t scans = g_Mock.m_DirectEnumerations;
    PollDiscovery(now, 100);
    EXPECT_EQ(scans, g_Mock.m_DirectEnumerations);
    EXPECT_EQ(g_Mock.m_CreateAttempts, g_Mock.m_DirectReleases);
    EXPECT_EQ(0U, m_Events.m_Connected[0]);

    g_Mock.m_DirectPathResult = DI_OK;
    Rescan(now + 1);
    EXPECT_EQ(1U, m_Events.m_Connected[0]);
}

// All models that recover on the same tick share one full enumeration.
TEST_F(Win32JoystickDiscovery, LateRawInputForTwoProducts)
{
    g_Mock.m_DirectLayout = MOCK_DIRECT_XBOX;
    g_Mock.m_DirectDeviceCount = 2;
    g_Mock.m_DirectProducts[1] = MAKELONG(0x045e, 0x02fd);
    g_Mock.m_DirectPathResult = DIERR_UNSUPPORTED;
    g_Mock.m_RawQueryFailed = true;
    Open();
    DWORD now = GetTickCount();
    PollDiscovery(now, 5);
    const uint32_t scans = g_Mock.m_DirectEnumerations;
    const uint32_t queries = g_Mock.m_RawQueryCount;
    g_Mock.m_RawQueryFailed = false;
    PollDiscovery(now, 1);
    EXPECT_EQ(1U, m_Events.m_Connected[0]);
    EXPECT_EQ(1U, m_Events.m_Connected[1]);
    PollDiscovery(now, 5);
    EXPECT_EQ(scans + 1, g_Mock.m_DirectEnumerations);
    EXPECT_EQ(queries + 2, g_Mock.m_RawQueryCount);
}

// A legacy HID joystick can lack a Raw Input collection. Later evidence may still identify its alias.
TEST_F(Win32JoystickDiscovery, PathlessHidWithoutRawInput)
{
    g_Mock.m_DirectLayout = MOCK_DIRECT_XBOX;
    g_Mock.m_DirectPathResult = DIERR_UNSUPPORTED;
    g_Mock.m_RawListEmpty = true;
    Open();
    const dmPlatform::Win32JoystickPacket* direct = dmPlatform::GetWin32JoystickPacket(0);
    ASSERT_TRUE(direct && !direct->m_IsXInput && direct->m_Buttons[0]);

    Rescan(100);
    g_Mock.m_RawListEmpty = false;
    g_Mock.m_RawXInputOnlyProduct = MockDirectProductId();
    g_Mock.m_Connected[3] = true;
    dmPlatform::Win32PollJoysticks(true, 3100);
    const dmPlatform::Win32JoystickPacket* packet = dmPlatform::GetWin32JoystickPacket(0);
    EXPECT_TRUE(packet && packet->m_IsXInput);
    CheckContinuousPlayer(0);
    EXPECT_EQ(0U, m_Events.m_Connected[1]);
}

// Extra Raw Input collections for the same product do not prevent opening a known DirectInput pad.
TEST_F(Win32JoystickDiscovery, ExtraRawInputCollections)
{
    g_Mock.m_DirectLayout = MOCK_DIRECT_XBOX;
    g_Mock.m_DirectPathResult = DIERR_UNSUPPORTED;
    g_Mock.m_RawDeviceMask = (1U << 0) | (1U << 1);
    Open();
    EXPECT_EQ(1U, g_Mock.m_RawQueryCount);
    const dmPlatform::Win32JoystickPacket* packet = dmPlatform::GetWin32JoystickPacket(0);
    EXPECT_TRUE(packet && !packet->m_IsXInput && packet->m_Buttons[0]);
    EXPECT_EQ(1U, m_Events.m_Connected[0]);
    EXPECT_EQ(0U, m_Events.m_Connected[1]);
}

struct Win32ProvisionalAlias : public Win32JoystickDiscovery
{
    void SetUp()
    {
        Win32JoystickDiscovery::SetUp();
        g_Mock.m_DirectLayout = MOCK_DIRECT_XBOX;
        g_Mock.m_DirectPathResult = DIERR_UNSUPPORTED;
        g_Mock.m_RawListEmpty = true;
        Open();
        ASSERT_EQ(1U, m_Events.m_Connected[0]);

        g_Mock.m_Connected[3] = true;
        g_Mock.m_State[3].Gamepad.wButtons = XINPUT_GAMEPAD_A;
        Rescan(100);
        dmPlatform::Win32PollJoysticks(true, 3100);
        ASSERT_EQ(1U, m_Events.m_Connected[1]);

        g_Mock.m_RawListEmpty = false;
        g_Mock.m_RawXInputOnlyProduct = MockDirectProductId();
    }

    void CheckRecovery()
    {
        EXPECT_EQ(0U, m_Events.m_Disconnected[0]);
        dmPlatform::Win32PollJoysticks(true, 9100);
        EXPECT_EQ(1U, m_Events.m_Disconnected[0]);
        dmPlatform::Win32PollJoysticks(true, 12100);
        EXPECT_FALSE(dmPlatform::GetWin32JoystickPacket(0));
        const dmPlatform::Win32JoystickPacket* packet = dmPlatform::GetWin32JoystickPacket(1);
        EXPECT_TRUE(packet && packet->m_IsXInput && packet->m_Buttons[0]);
        EXPECT_EQ(1U, m_Events.m_Connected[0]);
        EXPECT_EQ(1U, m_Events.m_Connected[1]);
        EXPECT_EQ(0U, m_Events.m_Disconnected[1]);
    }

};

// A failed final enumeration must not leave the same pad connected twice after recovery.
TEST_F(Win32ProvisionalAlias, FailedEnumeration)
{
    g_Mock.m_DirectEnumResult = DIERR_GENERIC;
    dmPlatform::Win32PollJoysticks(true, 6100);
    g_Mock.m_DirectEnumResult = DI_OK;
    CheckRecovery();
}

// Raw Input can fail independently of DirectInput on the last scheduled interface check.
TEST_F(Win32ProvisionalAlias, FailedRawInputQuery)
{
    g_Mock.m_RawQueryFailed = true;
    dmPlatform::Win32PollJoysticks(true, 6100);
    g_Mock.m_RawQueryFailed = false;
    CheckRecovery();
}

// The path can become readable before the Bluetooth filter lookup succeeds.
TEST_F(Win32ProvisionalAlias, FailedBluetoothFilterQuery)
{
    g_Mock.m_DirectPathResult = DI_OK;
    g_Mock.m_XInputHidPath = g_Mock.m_DirectPaths[0];
    g_Mock.m_FilterLookupFailed = true;
    dmPlatform::Win32PollJoysticks(true, 6100);
    g_Mock.m_FilterLookupFailed = false;
    CheckRecovery();
}

// An open pad can be missing from an otherwise successful list while its input samples still arrive.
TEST_F(Win32ProvisionalAlias, IncompleteEnumeration)
{
    g_Mock.m_DirectDeviceCount = 0;
    dmPlatform::Win32PollJoysticks(true, 6100);
    g_Mock.m_DirectDeviceCount = 1;
    CheckRecovery();
}

// Unavailable Raw Input must neither evict a real controller nor keep enumeration running forever.
TEST_F(Win32ProvisionalAlias, PersistentRawInputFailure)
{
    g_Mock.m_RawQueryFailed = true;
    dmPlatform::Win32PollJoysticks(true, 6100);
    dmPlatform::Win32PollJoysticks(true, 9100);
    const uint32_t scans = g_Mock.m_DirectEnumerations;
    dmPlatform::Win32PollJoysticks(true, 12100);
    dmPlatform::Win32PollJoysticks(true, 15100);
    EXPECT_EQ(scans, g_Mock.m_DirectEnumerations);
    EXPECT_EQ(0U, m_Events.m_Disconnected[0]);
    EXPECT_EQ(0U, m_Events.m_Disconnected[1]);
}

// Raw Input can initially list only B while DirectInput lists only A. Never keep B's handle on A.
TEST_F(Win32JoystickDiscovery, CrossedInterfacesAfterPartialRawInput)
{
    g_Mock.m_DirectLayout = MOCK_DIRECT_XBOX;
    g_Mock.m_DirectButtonCount = 2;
    g_Mock.m_PathResults[0] = DIERR_UNSUPPORTED;
    g_Mock.m_DirectPaths[0] = L"HID#VID_045E&PID_028E&IG_00#A";
    g_Mock.m_DirectStates[1].rgbButtons[1] = 0x80;
    g_Mock.m_RawDeviceMask = 1U << 1;
    g_Mock.m_ExtendedAvailable = false;
    g_Mock.m_Connected[3] = true;
    g_Mock.m_State[3].Gamepad.wButtons = XINPUT_GAMEPAD_A;
    Open();

    g_Mock.m_RawDeviceMask = 0;
    g_Mock.m_DirectDeviceCount = 2;
    Rescan(100);
    g_Mock.m_ReverseDirectOrder = true;
    Rescan(200);
    for (unsigned i = 1; i <= 100; ++i)
    {
        dmPlatform::Win32PollJoysticks(true, 200 + 3000 * i);
    }

    const dmPlatform::Win32JoystickPacket* first = dmPlatform::GetWin32JoystickPacket(0);
    ASSERT_TRUE(first && first->m_IsXInput && first->m_Buttons[0]);
    uint32_t direct = 0;
    for (unsigned i = 1; i < 3; ++i)
    {
        const dmPlatform::Win32JoystickPacket* packet = dmPlatform::GetWin32JoystickPacket(i);
        if (packet)
        {
            EXPECT_TRUE(!packet->m_IsXInput && !packet->m_Buttons[0] && packet->m_Buttons[1]);
            ++direct;
        }
    }

    EXPECT_EQ(1U, direct);
    EXPECT_EQ(0U, m_Events.m_Disconnected[0]);
    EXPECT_EQ(1U, m_Events.m_Connected[0]);
}

// Capabilities alone can announce a new user, but cannot replace a working pad before its first sample.
TEST_F(Win32JoystickDiscovery, WaitForHandoffSample)
{
    for (unsigned i = 0; i < 2 * XUSER_MAX_COUNT; ++i)
    {
        if (i)
        {
            TearDown();
            SetUp();
        }

        // Both a late filter and a complete Raw Input list can identify the alias.
        const unsigned user = i % XUSER_MAX_COUNT;
        g_Mock.m_DirectLayout = MOCK_DIRECT_XBOX;
        g_Mock.m_PathResults[0] = i < XUSER_MAX_COUNT ? DI_OK : DIERR_UNSUPPORTED;
        g_Mock.m_RawListEmpty = true;
        Open();
        DWORD now = GetTickCount();
        PollDiscovery(now, 5);
        g_Mock.m_RawListEmpty = false;
        g_Mock.m_XInputHidPath = g_Mock.m_DirectPaths[0];
        g_Mock.m_Connected[user] = true;
        g_Mock.m_XInputProduct[user] = 0x028e;
        g_Mock.m_State[user].Gamepad.wButtons = XINPUT_GAMEPAD_A;
        g_Mock.m_StateResult[user] = ERROR_NOT_READY;
        for (unsigned tick = 0; tick < 3; ++tick)
        {
            PollDiscovery(now, 1);
            const dmPlatform::Win32JoystickPacket* pad = dmPlatform::GetWin32JoystickPacket(0);
            EXPECT_TRUE(pad && !pad->m_IsXInput && !pad->m_InputLost && pad->m_Buttons[0]);
            EXPECT_EQ(0U, m_Events.m_Disconnected[0]);
            EXPECT_EQ(0U, m_Events.m_Connected[1]);
        }

        g_Mock.m_StateResult[user] = ERROR_SUCCESS;
        PollDiscovery(now, 1);
        const dmPlatform::Win32JoystickPacket* pad = dmPlatform::GetWin32JoystickPacket(0);
        EXPECT_TRUE(pad && pad->m_IsXInput && !pad->m_InputLost && pad->m_Buttons[0]);
        CheckContinuousPlayer(0);
        EXPECT_EQ(0U, m_Events.m_Connected[1]);
    }
}

// Choose each value from the unused suffix. The first N choices cover
// every assignment to N players without repeating the remaining users.
static void Permute(unsigned* values, unsigned count, unsigned order)
{
    for (unsigned i = 0; i + 1 < count; ++i)
    {
        const unsigned index = i + order % (count - i);
        order /= count - i;
        const unsigned value = values[index];
        values[index] = values[i];
        values[i] = value;
    }
}

void Win32JoystickDiscovery::CheckHandoffUsers(const unsigned* users, unsigned count, bool staggered)
{
    const wchar_t* paths[] = {
        L"HID#VID_045E&PID_028E&IG_00#A",
        L"HID#VID_045E&PID_028E&IG_00#B",
        L"HID#VID_045E&PID_028E&IG_00#C",
        L"HID#VID_045E&PID_028E&IG_00#D",
    };
    g_Mock.m_DirectLayout = MOCK_DIRECT_XBOX;
    g_Mock.m_DirectDeviceCount = count;
    g_Mock.m_RawListEmpty = !staggered;
    for (unsigned i = 0; i < count; ++i)
    {
        g_Mock.m_PathResults[i] = staggered ? DI_OK : DIERR_UNSUPPORTED;
        g_Mock.m_DirectStates[i].rgbButtons[0] = 0;
    }

    Open();
    DWORD now = GetTickCount();
    g_Mock.m_RawListEmpty = false;
    for (unsigned i = 0; i < count; ++i)
    {
        g_Mock.m_Connected[users[i]] = true;
        g_Mock.m_XInputProduct[users[i]] = 0x028e;
    }

    // The first filter may appear a tick before its neighbors.
    if (staggered)
    {
        g_Mock.m_DirectPaths[0] = paths[0];
        PollDiscovery(now, 1);
    }

    for (unsigned i = 0; i < count; ++i)
    {
        g_Mock.m_DirectPaths[i] = paths[i];
        g_Mock.m_PathResults[i] = DI_OK;
    }

    PollDiscovery(now, 3);
    for (unsigned press = 0; press < count; ++press)
    {
        g_Mock.m_State[users[press]].Gamepad.wButtons = XINPUT_GAMEPAD_A;
        g_Mock.m_DirectStates[press].rgbButtons[0] = 0x80;
        PollDiscovery(now, 1);
        for (unsigned slot = 0; slot < count; ++slot)
        {
            const dmPlatform::Win32JoystickPacket* pad = dmPlatform::GetWin32JoystickPacket(slot);
            const bool valid = pad && !pad->m_InputLost && (press == slot) == (pad->m_Buttons[0] != 0);
            if (!valid)
            {
                printf("Controllers %u, staggered %d, user %u, press %u, slot %u\n", count, staggered, users[press], press, slot);
                EXPECT_TRUE(valid);
                return;
            }
        }

        g_Mock.m_State[users[press]].Gamepad.wButtons = 0;
        g_Mock.m_DirectStates[press].rgbButtons[0] = 0;
        PollDiscovery(now, 1);
    }

    for (unsigned slot = 0; slot < count; ++slot)
    {
        CheckContinuousPlayer(slot);
        const dmPlatform::Win32JoystickPacket* packet = dmPlatform::GetWin32JoystickPacket(slot);
        EXPECT_TRUE(packet && packet->m_IsXInput == (count == 1));
    }

    EXPECT_EQ(0U, m_Events.m_Connected[count]);

    // A new pad of the same model can still use a vacant slot.
    if (count > 1 && count < XUSER_MAX_COUNT)
    {
        const unsigned extra = users[count];
        g_Mock.m_DirectDeviceCount = count + 1;
        g_Mock.m_DirectPaths[count] = paths[count];
        g_Mock.m_Connected[extra] = true;
        g_Mock.m_XInputProduct[extra] = 0x028e;
        g_Mock.m_State[extra].Gamepad.wButtons = XINPUT_GAMEPAD_B;
        Rescan(now);
        PollDiscovery(now, 2);
        const dmPlatform::Win32JoystickPacket* pad = dmPlatform::GetWin32JoystickPacket(count);
        EXPECT_TRUE(pad && pad->m_IsXInput && pad->m_Buttons[1]);
        EXPECT_EQ(1U, m_Events.m_Connected[count]);
        EXPECT_EQ(0U, m_Events.m_Disconnected[count]);
        g_Mock.m_Connected[extra] = false;
    }

    // Removing the other controllers leaves a single, unambiguous owner.
    if (count > 1)
    {
        for (unsigned i = 1; i < count; ++i)
        {
            g_Mock.m_Connected[users[i]] = false;
        }

        g_Mock.m_DirectDeviceCount = 1;
        g_Mock.m_DirectRead = DIERR_INPUTLOST;
        g_Mock.m_State[users[0]].Gamepad.wButtons = XINPUT_GAMEPAD_A;
        PollDiscovery(now, 1);
        g_Mock.m_DirectRead = DI_OK;
        PollDiscovery(now, 1);
        const dmPlatform::Win32JoystickPacket* pad = dmPlatform::GetWin32JoystickPacket(0);
        EXPECT_TRUE(pad && pad->m_IsXInput && pad->m_Buttons[0]);
        EXPECT_FALSE(dmPlatform::GetWin32JoystickPacket(1));
    }
}

// Exercise every assignment of one through four identical controllers to distinct XInput users.
// A fresh press after all the paths resolve must still reach only the original player.
TEST_F(Win32JoystickDiscovery, HandoffUserPermutations)
{
    unsigned permutations = 1;
    for (unsigned count = 1; count <= XUSER_MAX_COUNT; ++count)
    {
        permutations *= XUSER_MAX_COUNT - count + 1;
        for (unsigned order = 0; order < 2 * permutations; ++order)
        {
            if (count > 1 || order)
            {
                TearDown();
                SetUp();
            }

            unsigned users[] = { 0, 1, 2, 3 };
            Permute(users, DM_ARRAY_SIZE(users), order % permutations);
            CheckHandoffUsers(users, count, order >= permutations);
        }
    }
}

void Win32JoystickDiscovery::OpenPathlessPair(bool reverse)
{
    g_Mock.m_DirectLayout = MOCK_DIRECT_XBOX;
    g_Mock.m_DirectDeviceCount = 2;
    g_Mock.m_DirectButtonCount = 2;
    g_Mock.m_ReverseDirectOrder = reverse;
    g_Mock.m_DirectStates[1].rgbButtons[1] = 0x80;
    g_Mock.m_DirectPaths[0] = L"HID#VID_045E&PID_028E#A";
    g_Mock.m_DirectPaths[1] = L"HID#VID_045E&PID_028E&IG_00#B";
    g_Mock.m_PathResults[0] = DIERR_UNSUPPORTED;
    g_Mock.m_PathResults[1] = DIERR_UNSUPPORTED;
    g_Mock.m_RawListEmpty = true;
    Open();
    EXPECT_EQ(1U, m_Events.m_Connected[0]);
    EXPECT_EQ(1U, m_Events.m_Connected[1]);
}

void Win32JoystickDiscovery::CheckLateDirectPath(bool reverse, HRESULT path_result, bool fail_query)
{
    OpenPathlessPair(reverse);
    // B becomes available on the timer. Neither path tells us which DirectInput slot belongs to B yet.
    g_Mock.m_RawListEmpty = false;
    g_Mock.m_Connected[3] = true;
    g_Mock.m_State[3].Gamepad.wButtons = XINPUT_GAMEPAD_B;
    g_Mock.m_PathResults[0] = path_result;
    DWORD now = GetTickCount();
    PollDiscovery(now, 5);

    const unsigned slot = reverse ? 1 : 0;
    const uint32_t scans = g_Mock.m_DirectEnumerations;
    PollDiscovery(now, 5);
    EXPECT_EQ(scans, g_Mock.m_DirectEnumerations);
    EXPECT_EQ(0U, m_Events.m_Connected[2]);
    EXPECT_EQ(0U, m_Events.m_Disconnected[0]);
    EXPECT_EQ(0U, m_Events.m_Disconnected[1]);
    const dmPlatform::Win32JoystickPacket* second = dmPlatform::GetWin32JoystickPacket(1 - slot);
    ASSERT_TRUE(second && !second->m_IsXInput && second->m_Buttons[1]);

    g_Mock.m_PathResults[0] = DI_OK;
    if (fail_query)
    {
        g_Mock.m_RawQueryFailed = true;
        PollDiscovery(now, 5);
        EXPECT_EQ(0U, m_Events.m_Disconnected[0]);
        EXPECT_EQ(0U, m_Events.m_Disconnected[1]);
        EXPECT_EQ(0U, m_Events.m_Connected[2]);
        g_Mock.m_RawQueryFailed = false;
    }

    PollDiscovery(now, 1);
    const dmPlatform::Win32JoystickPacket* direct = dmPlatform::GetWin32JoystickPacket(slot);
    EXPECT_TRUE(direct && !direct->m_IsXInput && direct->m_Buttons[0]);
    EXPECT_EQ(0U, m_Events.m_Disconnected[slot]);
    CheckContinuousPlayer(1 - slot);
    const dmPlatform::Win32JoystickPacket* user = dmPlatform::GetWin32JoystickPacket(1 - slot);
    EXPECT_TRUE(user && user->m_IsXInput && user->m_Buttons[1]);
    EXPECT_EQ(0U, m_Events.m_Connected[2]);
    PollDiscovery(now, 5);
    EXPECT_EQ(scans + 1, g_Mock.m_DirectEnumerations);
}

// Resolving A's path after retries identifies B's duplicate even though the Raw Input counts did not change.
TEST_F(Win32JoystickDiscovery, LateDirectPathIdentifiesNeighbor)
{
    CheckLateDirectPath(false, DIERR_UNSUPPORTED, false);
}

// Reversing enumeration must not make the first same-model controller own the other player's slot.
TEST_F(Win32JoystickDiscovery, LateDirectPathReversed)
{
    CheckLateDirectPath(true, DIERR_UNSUPPORTED, false);
}

// A failed Raw Input query must not consume the path change or continually enumerate devices.
TEST_F(Win32JoystickDiscovery, LateDirectPathDuringRawFailure)
{
    CheckLateDirectPath(false, DIERR_UNSUPPORTED, true);
}

// A starting driver is inconclusive until it returns a usable path, even if both interface counts are stable.
TEST_F(Win32JoystickDiscovery, LateDirectPathAfterStartupError)
{
    CheckLateDirectPath(false, DIERR_NOTINITIALIZED, false);
}

void Win32JoystickDiscovery::StartLateUser(DWORD& now)
{
    g_Mock.m_RawListEmpty = false;
    g_Mock.m_Connected[3] = true;
    g_Mock.m_State[3].Gamepad.wButtons = XINPUT_GAMEPAD_B;
    PollDiscovery(now, 5);
}

void Win32JoystickDiscovery::OpenPathlessTrio()
{
    g_Mock.m_DirectLayout = MOCK_DIRECT_XBOX;
    g_Mock.m_DirectDeviceCount = 3;
    g_Mock.m_DirectButtonCount = 3;
    g_Mock.m_DirectPaths[0] = L"HID#VID_045E&PID_028E#A";
    g_Mock.m_DirectPaths[1] = L"HID#VID_045E&PID_028E&IG_00#B";
    g_Mock.m_DirectPaths[2] = L"HID#VID_045E&PID_028E&IG_00#C";
    for (unsigned i = 0; i < 3; ++i)
    {
        g_Mock.m_PathResults[i] = DIERR_UNSUPPORTED;
        g_Mock.m_DirectStates[i].rgbButtons[i] = 0x80;
    }

    g_Mock.m_RawListEmpty = true;
    Open();
    g_Mock.m_RawListEmpty = false;
}

void Win32JoystickDiscovery::CheckStaggeredAliases(unsigned first, AliasArrival arrival)
{
    OpenPathlessTrio();
    DWORD now = GetTickCount();
    const bool late_user = arrival == SECOND_USER_LATE || arrival == ONE_USER_WITH_FIRST_PATH;
    g_Mock.m_Connected[1] = !late_user;
    g_Mock.m_XInputProduct[1] = 0x028e;
    g_Mock.m_State[1].Gamepad.wButtons = XINPUT_GAMEPAD_B;
    g_Mock.m_Connected[3] = arrival != ORDINARY_PATH_FIRST;
    g_Mock.m_State[3].Gamepad.wButtons = XINPUT_GAMEPAD_X;
    if (arrival != USERS_WITH_FIRST_PATH && arrival != ONE_USER_WITH_FIRST_PATH)
    {
        PollDiscovery(now, 5);
        EXPECT_EQ(0U, m_Events.m_Connected[3]);
    }

    // The first path identifies an alias, but cannot distinguish the two users.
    g_Mock.m_PathResults[first] = DI_OK;
    if (arrival == ORDINARY_PATH_FIRST)
    {
        g_Mock.m_PathResults[0] = DI_OK;
    }

    PollDiscovery(now, 5);
    const uint32_t scans = g_Mock.m_DirectEnumerations;
    PollDiscovery(now, 5);
    EXPECT_EQ(scans, g_Mock.m_DirectEnumerations);
    for (unsigned i = 0; i < 3; ++i)
    {
        const dmPlatform::Win32JoystickPacket* packet = dmPlatform::GetWin32JoystickPacket(i);
        EXPECT_TRUE(packet && packet->m_Buttons[i]);
        EXPECT_EQ(0U, m_Events.m_Disconnected[i]);
    }

    if (late_user)
    {
        // A failed list is inconclusive. Retry on the next poll, not again during this scan.
        g_Mock.m_RawQueryFailed = true;
        const uint32_t queries = g_Mock.m_RawQueryCount;
        PollDiscovery(now, 1);
        EXPECT_EQ(queries + 1, g_Mock.m_RawQueryCount);
        g_Mock.m_RawQueryFailed = false;

        // A short Raw Input list still cannot identify the missing user.
        g_Mock.m_RawDeviceMask = 1U | (1U << first);
        PollDiscovery(now, 5);
        EXPECT_EQ(0U, m_Events.m_Disconnected[1]);
        EXPECT_EQ(0U, m_Events.m_Disconnected[2]);
        g_Mock.m_RawDeviceMask = 7;
        g_Mock.m_Connected[1] = true;
        PollDiscovery(now, 5);
        EXPECT_EQ(0U, m_Events.m_Disconnected[1]);
        EXPECT_EQ(0U, m_Events.m_Disconnected[2]);
    }

    if (arrival == ORDINARY_PATH_FIRST)
    {
        // Even when every path is known, the first user could be either controller.
        g_Mock.m_PathResults[3 - first] = DI_OK;
        PollDiscovery(now, 5);
        EXPECT_EQ(0U, m_Events.m_Disconnected[1]);
        EXPECT_EQ(0U, m_Events.m_Disconnected[2]);
        g_Mock.m_Connected[3] = true;
        PollDiscovery(now, 5);
    }

    g_Mock.m_PathResults[3 - first] = DI_OK;
    PollDiscovery(now, 5);
    const dmPlatform::Win32JoystickPacket* second = dmPlatform::GetWin32JoystickPacket(1);
    const dmPlatform::Win32JoystickPacket* third = dmPlatform::GetWin32JoystickPacket(2);
    EXPECT_TRUE(second && second->m_Buttons[1]);
    EXPECT_TRUE(third && third->m_Buttons[2]);
    EXPECT_EQ(0U, m_Events.m_Disconnected[0]);
    EXPECT_EQ(0U, m_Events.m_Disconnected[1]);
    EXPECT_EQ(0U, m_Events.m_Disconnected[2]);
    EXPECT_EQ(0U, m_Events.m_Connected[3]);
}

// Resolving B before C must not leave B without either a DirectInput or an XInput slot.
TEST_F(Win32JoystickDiscovery, StaggeredAliases)
{
    CheckStaggeredAliases(1, BOTH_USERS_FIRST);
}

// The first available XInput user need not be the first controller whose HID path resolves.
TEST_F(Win32JoystickDiscovery, StaggeredAliasesReversed)
{
    CheckStaggeredAliases(2, BOTH_USERS_FIRST);
}

// The first HID path can resolve in the same discovery pass that first sees both XInput users.
TEST_F(Win32JoystickDiscovery, StaggeredAliasesOnArrival)
{
    CheckStaggeredAliases(2, USERS_WITH_FIRST_PATH);
}

// When the first user and path appear together, only the current Raw Input list shows the second alias.
TEST_F(Win32JoystickDiscovery, StaggeredAliasesOnFirstUser)
{
    CheckStaggeredAliases(1, ONE_USER_WITH_FIRST_PATH);
}

// Raw Input can see both aliases before the second user is ready to take over its slot.
TEST_F(Win32JoystickDiscovery, StaggeredAliasesWithLateUser)
{
    CheckStaggeredAliases(2, SECOND_USER_LATE);
}

// Even when both users are ready, resolving the ordinary path cannot distinguish the two aliases.
TEST_F(Win32JoystickDiscovery, StaggeredAliasesWithOrdinaryPath)
{
    CheckStaggeredAliases(1, ORDINARY_PATH_FIRST);
}

static void CheckAliasArrival(Win32JoystickDiscovery& test, const unsigned* arrival, unsigned steps)
{
    enum Arrival
    {
        USER_B,
        USER_C,
        PATH_B,
        PATH_C,
        RAW_LIST,
        PATH_A,
    };

    test.OpenPathlessTrio();
    g_Mock.m_XInputProduct[1] = 0x028e;
    g_Mock.m_State[1].Gamepad.wButtons = XINPUT_GAMEPAD_B;
    g_Mock.m_State[3].Gamepad.wButtons = XINPUT_GAMEPAD_X;
    DWORD now = GetTickCount();
    for (unsigned step = 0; step < steps; ++step)
    {
        g_Mock.m_PathResults[0] = step >= arrival[PATH_A] ? DI_OK : DIERR_UNSUPPORTED;
        g_Mock.m_Connected[1] = step >= arrival[USER_B];
        g_Mock.m_Connected[3] = step >= arrival[USER_C];
        g_Mock.m_PathResults[1] = step >= arrival[PATH_B] ? DI_OK : DIERR_UNSUPPORTED;
        g_Mock.m_PathResults[2] = step >= arrival[PATH_C] ? DI_OK : DIERR_UNSUPPORTED;
        g_Mock.m_RawListEmpty = step < arrival[RAW_LIST];

        // Check the first poll as well as the end of the startup retries.
        for (unsigned tick = 0; tick < 3; ++tick)
        {
            PollDiscovery(now, 1);
            for (unsigned slot = 0; slot < 5; ++slot)
            {
                const dmPlatform::Win32JoystickPacket* packet = dmPlatform::GetWin32JoystickPacket(slot);
                const bool valid = slot < 3 ? packet && packet->m_Buttons[slot] : g_Mock.m_RawListEmpty || !packet;
                if (!valid)
                {
                    printf("Users %u/%u, paths %u/%u/%u, raw %u, step %u, tick %u, slot %u\n",
                           arrival[USER_B], arrival[USER_C], arrival[PATH_A], arrival[PATH_B], arrival[PATH_C], arrival[RAW_LIST], step, tick, slot);
                    EXPECT_TRUE(valid);
                    return;
                }
            }
        }
    }

    test.Rescan(now);
    PollDiscovery(now, 5);
    for (unsigned slot = 0; slot < 3; ++slot)
    {
        const dmPlatform::Win32JoystickPacket* packet = dmPlatform::GetWin32JoystickPacket(slot);
        EXPECT_TRUE(packet && packet->m_Buttons[slot] && !packet->m_IsXInput);
        EXPECT_EQ(0U, test.m_Events.m_Disconnected[slot]);
    }

    EXPECT_FALSE(dmPlatform::GetWin32JoystickPacket(3));
    EXPECT_FALSE(dmPlatform::GetWin32JoystickPacket(4));
}

static void CheckAliasPermutations(Win32JoystickDiscovery& test, unsigned steps)
{
    unsigned permutations = 1;
    for (unsigned i = 2; i <= steps; ++i)
    {
        permutations *= i;
    }

    for (unsigned order = 0; order < permutations; ++order)
    {
        if (order)
        {
            test.TearDown();
            test.SetUp();
        }

        // Pick each arrival time from the remaining choices. With five
        // events A's path stays unreadable for the entire sequence.
        unsigned arrival[] = { 0, 1, 2, 3, 4, 5 };
        Permute(arrival, steps, order);
        CheckAliasArrival(test, arrival, steps);
    }
}

// Keep each player's input available in all 120 orders of two users, their HID paths and the Raw Input list.
TEST_F(Win32JoystickDiscovery, AliasArrivalPermutations)
{
    CheckAliasPermutations(*this, 5);
}

// Identifying the ordinary DirectInput neighbor must not change who owns either XInput slot.
TEST_F(Win32JoystickDiscovery, AliasAndNeighborPermutations)
{
    CheckAliasPermutations(*this, 6);
}

// C can arrive before Raw Input, then B's user and path appear with the first complete list.
TEST_F(Win32JoystickDiscovery, ActiveUserBeforeRawList)
{
    const unsigned arrival[] = { 1, 0, 1, 2, 1, 3 };
    CheckAliasArrival(*this, arrival, 3);
}

// B can report its XInput path while DirectInput lists only A and Raw Input lists only B.
// B's interface must not be used a second time to remove A.
TEST_F(Win32JoystickDiscovery, CrossedListsDuringHandoff)
{
    OpenPathlessPair(false);
    g_Mock.m_RawListEmpty = false;
    g_Mock.m_RawDeviceMask = 2;
    g_Mock.m_OmittedInstances = 2;
    g_Mock.m_PathResults[1] = DI_OK;
    g_Mock.m_Connected[3] = true;
    g_Mock.m_State[3].Gamepad.wButtons = XINPUT_GAMEPAD_B;
    DWORD now = GetTickCount();
    PollDiscovery(now, 1);
    EXPECT_EQ(0U, m_Events.m_Disconnected[0]);
    g_Mock.m_RawDeviceMask = 0;
    g_Mock.m_OmittedInstances = 0;
    Rescan(now);
    PollDiscovery(now, 5);
    const dmPlatform::Win32JoystickPacket* first = dmPlatform::GetWin32JoystickPacket(0);
    const dmPlatform::Win32JoystickPacket* second = dmPlatform::GetWin32JoystickPacket(1);
    EXPECT_TRUE(first && !first->m_IsXInput && first->m_Buttons[0]);
    EXPECT_TRUE(second && second->m_IsXInput && second->m_Buttons[1]);
    EXPECT_EQ(0U, m_Events.m_Disconnected[0]);
    CheckContinuousPlayer(1);
    EXPECT_EQ(0U, m_Events.m_Connected[2]);
}

// A's readable path accounts for its Raw Input record even when only B is enumerated.
// It cannot also prove that B's pathless handle is an ordinary DirectInput controller.
TEST_F(Win32JoystickDiscovery, PendingDeviceWithCrossedLists)
{
    g_Mock.m_DirectLayout = MOCK_DIRECT_XBOX;
    g_Mock.m_DirectButtonCount = 2;
    g_Mock.m_DirectPaths[0] = L"HID#VID_045E&PID_028E#A";
    g_Mock.m_DirectPaths[1] = L"HID#VID_045E&PID_028E&IG_00#B";
    g_Mock.m_DirectStates[1].rgbButtons[1] = 0x80;
    Open();

    g_Mock.m_XInputHidPath = g_Mock.m_DirectPaths[0];
    g_Mock.m_DirectDeviceCount = 2;
    g_Mock.m_PathResults[1] = DIERR_UNSUPPORTED;
    g_Mock.m_OmittedInstances = 1;
    g_Mock.m_RawDeviceMask = 1;
    g_Mock.m_Connected[1] = g_Mock.m_Connected[3] = true;
    g_Mock.m_State[3].Gamepad.wButtons = XINPUT_GAMEPAD_A;
    g_Mock.m_State[1].Gamepad.wButtons = XINPUT_GAMEPAD_B;
    DWORD now = GetTickCount();
    Rescan(now);
    PollDiscovery(now, 5);
    EXPECT_EQ(0U, m_Events.m_Connected[2]);

    g_Mock.m_OmittedInstances = 0;
    g_Mock.m_RawDeviceMask = 0;
    Rescan(now);
    PollDiscovery(now, 5);
    const dmPlatform::Win32JoystickPacket* first = dmPlatform::GetWin32JoystickPacket(0);
    const dmPlatform::Win32JoystickPacket* second = dmPlatform::GetWin32JoystickPacket(1);
    EXPECT_TRUE(first && first->m_IsXInput && first->m_Buttons[0]);
    EXPECT_TRUE(second && second->m_IsXInput && second->m_Buttons[1]);
    EXPECT_EQ(0U, m_Events.m_Connected[2]);
}

// One model needing a second Raw Input list must not block a verified handoff for another model.
TEST_F(Win32JoystickDiscovery, IndependentModelHandoffs)
{
    g_Mock.m_DirectLayout = MOCK_DIRECT_XBOX;
    g_Mock.m_DirectDeviceCount = 2;
    g_Mock.m_DirectButtonCount = 2;
    g_Mock.m_DirectProducts[1] = MAKELONG(0x045e, 0x02fd);
    g_Mock.m_PathResults[0] = g_Mock.m_PathResults[1] = DIERR_UNSUPPORTED;
    g_Mock.m_DirectStates[1].rgbButtons[1] = 0x80;
    Open();
    EXPECT_EQ(1U, m_Events.m_Connected[0]);
    EXPECT_EQ(1U, m_Events.m_Connected[1]);

    g_Mock.m_PathResults[1] = DI_OK;
    g_Mock.m_DirectPaths[0] = L"HID#VID_045E&PID_028E&IG_00#A";
    g_Mock.m_DirectPaths[1] = L"HID#VID_045E&PID_02FD&IG_00#B";
    g_Mock.m_Connected[1] = g_Mock.m_Connected[3] = true;
    g_Mock.m_XInputProduct[1] = 0x02fd;
    g_Mock.m_State[1].Gamepad.wButtons = XINPUT_GAMEPAD_B;
    g_Mock.m_State[3].Gamepad.wButtons = XINPUT_GAMEPAD_A;
    DWORD now = GetTickCount();
    Rescan(now);
    for (unsigned i = 0; i < 2; ++i)
    {
        const dmPlatform::Win32JoystickPacket* first = dmPlatform::GetWin32JoystickPacket(0);
        const dmPlatform::Win32JoystickPacket* second = dmPlatform::GetWin32JoystickPacket(1);
        EXPECT_TRUE(first && first->m_Buttons[0]);
        EXPECT_TRUE(second && second->m_IsXInput && second->m_Buttons[1]);
        EXPECT_FALSE(dmPlatform::GetWin32JoystickPacket(2));
        PollDiscovery(now, 1);
    }

    const dmPlatform::Win32JoystickPacket* first = dmPlatform::GetWin32JoystickPacket(0);
    EXPECT_TRUE(first && first->m_IsXInput && first->m_Buttons[0]);
    CheckContinuousPlayer(0);
    CheckContinuousPlayer(1);
}

// An unidentified user cannot take over multiple controllers with different hardware IDs.
TEST_F(Win32JoystickDiscovery, UnknownUserAmongTwoModels)
{
    g_Mock.m_DirectLayout = MOCK_DIRECT_XBOX;
    g_Mock.m_DirectDeviceCount = 2;
    g_Mock.m_DirectButtonCount = 2;
    g_Mock.m_DirectProducts[1] = MAKELONG(0x045e, 0x02fd);
    g_Mock.m_DirectStates[1].rgbButtons[1] = 0x80;
    Open();

    g_Mock.m_DirectPaths[0] = L"HID#VID_045E&PID_028E&IG_00#A";
    g_Mock.m_DirectPaths[1] = L"HID#VID_045E&PID_02FD&IG_00#B";
    g_Mock.m_Connected[3] = true;
    g_Mock.m_XInputProduct[3] = 0;
    g_Mock.m_State[3].Gamepad.wButtons = XINPUT_GAMEPAD_A;
    DWORD now = GetTickCount();
    Rescan(now);
    const dmPlatform::Win32JoystickPacket* first = dmPlatform::GetWin32JoystickPacket(0);
    const dmPlatform::Win32JoystickPacket* second = dmPlatform::GetWin32JoystickPacket(1);
    EXPECT_TRUE(first && first->m_Buttons[0]);
    EXPECT_TRUE(second && second->m_Buttons[1]);
    EXPECT_EQ(0U, m_Events.m_Disconnected[0]);
    EXPECT_EQ(0U, m_Events.m_Disconnected[1]);
    EXPECT_EQ(0U, m_Events.m_Connected[2]);

    g_Mock.m_XInputProduct[3] = 0x028e;
    g_Mock.m_XInputProduct[1] = 0x02fd;
    g_Mock.m_State[1].Gamepad.wButtons = XINPUT_GAMEPAD_B;
    g_Mock.m_Connected[1] = true;
    PollDiscovery(now, 5);
    EXPECT_EQ(0U, m_Events.m_Connected[2]);
    first = dmPlatform::GetWin32JoystickPacket(0);
    second = dmPlatform::GetWin32JoystickPacket(1);
    EXPECT_TRUE(first && first->m_IsXInput && first->m_Buttons[0]);
    EXPECT_TRUE(second && second->m_IsXInput && second->m_Buttons[1]);
    EXPECT_FALSE(dmPlatform::GetWin32JoystickPacket(2));
}

// Without hardware IDs, one confirmed handoff must not hide a second XInput player.
TEST_F(Win32JoystickDiscovery, TwoUsersWithoutHardwareIds)
{
    g_Mock.m_ExtendedAvailable = false;
    g_Mock.m_DirectLayout = MOCK_DIRECT_XBOX;
    g_Mock.m_DirectButtonCount = 2;
    Open();
    g_Mock.m_DirectDeviceCount = 2;
    g_Mock.m_DirectPaths[0] = L"HID#VID_045E&PID_028E&IG_00#A";
    g_Mock.m_DirectPaths[1] = L"HID#VID_045E&PID_028E&IG_00#B";
    g_Mock.m_Connected[1] = g_Mock.m_Connected[3] = true;
    g_Mock.m_State[1].Gamepad.wButtons = XINPUT_GAMEPAD_A;
    g_Mock.m_State[3].Gamepad.wButtons = XINPUT_GAMEPAD_B;
    DWORD now = GetTickCount();
    Rescan(now);
    PollDiscovery(now, 5);

    const dmPlatform::Win32JoystickPacket* first = dmPlatform::GetWin32JoystickPacket(0);
    const dmPlatform::Win32JoystickPacket* second = dmPlatform::GetWin32JoystickPacket(1);
    EXPECT_TRUE(first && first->m_IsXInput && first->m_Buttons[0]);
    EXPECT_TRUE(second && second->m_IsXInput && second->m_Buttons[1]);
    EXPECT_FALSE(dmPlatform::GetWin32JoystickPacket(2));
}

// A user that already took over A cannot retire B if its path resolves on a later scan.
// The user may arrive first, never supply a hardware ID or identify itself on the second scan.
TEST_F(Win32JoystickDiscovery, OneHandoffPerUser)
{
    for (unsigned i = 0; i < 4; ++i)
    {
        if (i)
        {
            TearDown();
            SetUp();
        }

        const bool early = i == 3;
        g_Mock.m_DirectLayout = MOCK_DIRECT_XBOX;
        if (early)
        {
            g_Mock.m_DirectProducts[1] = MAKELONG(0x045e, 0x02fd);
        }

        // An identical neighbor must join after the first handoff.
        // Otherwise either pad could be the first user.
        g_Mock.m_DirectDeviceCount = early ? 2 : 1;
        g_Mock.m_DirectButtonCount = 2;
        g_Mock.m_DirectStates[1].rgbButtons[1] = 0x80;
        Open();
        DWORD now = GetTickCount();
        g_Mock.m_Connected[3] = true;
        g_Mock.m_XInputProduct[3] = i == 0 ? 0x028e : 0;
        g_Mock.m_State[3].Gamepad.wButtons = XINPUT_GAMEPAD_A;
        if (early)
        {
            Rescan(now);
            PollDiscovery(now, 5);
        }

        g_Mock.m_DirectPaths[0] = L"HID#VID_045E&PID_028E&IG_00#A";
        Rescan(now);
        PollDiscovery(now, 5);
        // An early user already has its own slot. Removing that duplicate
        // is a disconnect, while a unique transfer keeps the first player.
        EXPECT_EQ(early ? 1U : 0U, m_Events.m_Disconnected[0]);
        EXPECT_EQ(1U, m_Events.m_Connected[0]);

        g_Mock.m_DirectDeviceCount = 2;
        Rescan(now);
        g_Mock.m_DirectPaths[1] = early ? L"HID#VID_045E&PID_02FD&IG_00#B" : L"HID#VID_045E&PID_028E&IG_00#B";
        if (i == 2)
        {
            g_Mock.m_XInputProduct[3] = 0x028e;
        }

        Rescan(now);
        PollDiscovery(now, 5);
        const dmPlatform::Win32JoystickPacket* second = dmPlatform::GetWin32JoystickPacket(1);
        EXPECT_TRUE(second && !second->m_IsXInput && second->m_Buttons[1]);
        EXPECT_EQ(0U, m_Events.m_Disconnected[1]);

        g_Mock.m_Connected[1] = true;
        g_Mock.m_XInputProduct[1] = early ? 0x02fd : 0x028e;
        g_Mock.m_State[1].Gamepad.wButtons = XINPUT_GAMEPAD_B;
        PollDiscovery(now, 5);
        second = dmPlatform::GetWin32JoystickPacket(1);
        EXPECT_TRUE(second && second->m_IsXInput && second->m_Buttons[1]);
        // A was accounted for before B's filter appeared. B is the
        // only remaining player even when their hardware IDs match.
        CheckContinuousPlayer(1);
        EXPECT_EQ(early ? 1U : 0U, m_Events.m_Connected[2]);
    }
}

// Raw Input counts can cover the group without proving that the new user owns the pathless slot.
TEST_F(Win32JoystickDiscovery, PathlessHandoffBesideIdenticalPlayer)
{
    g_Mock.m_DirectLayout = MOCK_DIRECT_XBOX;
    g_Mock.m_DirectDeviceCount = 2;
    g_Mock.m_DirectButtonCount = 10;
    g_Mock.m_DirectPaths[0] = L"HID#PAD#A";
    g_Mock.m_PathResults[0] = DIERR_UNSUPPORTED;
    g_Mock.m_DirectPaths[1] = L"HID#PAD&IG_00#B";
    g_Mock.m_Connected[0] = true;
    g_Mock.m_XInputProduct[0] = 0x028e;
    Open();
    DWORD now = GetTickCount();
    PollDiscovery(now, 4);
    const dmPlatform::Win32JoystickPacket* second = dmPlatform::GetWin32JoystickPacket(1);
    ASSERT_TRUE(second && !second->m_IsXInput);

    // User 0 could already own A. Giving B the slot silently would preserve A's held actions.
    g_Mock.m_DirectPaths[0] = L"HID#PAD&IG_00#A";
    g_Mock.m_Connected[1] = true;
    g_Mock.m_XInputProduct[1] = 0x028e;
    g_Mock.m_State[1].Gamepad.wButtons = XINPUT_GAMEPAD_B;
    Rescan(++now);
    PollDiscovery(now, 4);
    second = dmPlatform::GetWin32JoystickPacket(1);
    EXPECT_TRUE(second && second->m_IsXInput && second->m_Buttons[1]);
    CheckContinuousPlayer(0);
    EXPECT_EQ(1U, m_Events.m_Disconnected[1]);
    EXPECT_EQ(2U, m_Events.m_Connected[1]);
    EXPECT_EQ(0U, m_Events.m_Connected[2]);
}

// Vary the model and both hardware IDs over all 75 orders of two users and two filters.
// Both players must stay usable exactly once. Only an unambiguous handoff can require XInput.
TEST_F(Win32JoystickDiscovery, LateFilterPermutations)
{
    unsigned tested = 0;
    const unsigned combinations = 4 * 4 * 4 * 4;
    for (unsigned order = 0; order < 8 * combinations; ++order)
    {
        // Each event chooses a poll. Skip gaps to visit every distinct ordering once.
        unsigned arrival[4];
        unsigned polls = 0;
        unsigned choices = order % combinations;
        for (unsigned i = 0; i < 4; ++i)
        {
            arrival[i] = choices % 4;
            choices /= 4;
            polls |= 1U << arrival[i];
        }

        if (polls & (polls + 1))
        {
            continue;
        }

        if (tested)
        {
            TearDown();
            SetUp();
        }

        ++tested;
        const unsigned identity = order / combinations;
        const bool different = (identity & 4) != 0;
        const WORD product = different ? 0x02fd : 0x028e;
        g_Mock.m_DirectProducts[1] = MAKELONG(0x045e, product);
        g_Mock.m_DirectLayout = MOCK_DIRECT_XBOX;
        g_Mock.m_DirectDeviceCount = 2;
        g_Mock.m_DirectButtonCount = 2;
        g_Mock.m_DirectStates[1].rgbButtons[1] = 0x80;
        g_Mock.m_DirectPaths[0] = L"HID#VID_045E&PID_028E#A";
        g_Mock.m_DirectPaths[1] = different ? L"HID#VID_045E&PID_02FD#B" : L"HID#VID_045E&PID_028E#B";
        Open();
        DWORD now = GetTickCount();
        g_Mock.m_XInputProduct[1] = identity & 1 ? 0x028e : 0;
        g_Mock.m_XInputProduct[3] = identity & 2 ? product : 0;
        g_Mock.m_State[1].Gamepad.wButtons = XINPUT_GAMEPAD_A;
        g_Mock.m_State[3].Gamepad.wButtons = XINPUT_GAMEPAD_B;
        for (unsigned step = 0; (polls >> step) != 0; ++step)
        {
            if (step == arrival[0])
            {
                g_Mock.m_XInputHidPath = g_Mock.m_DirectPaths[0];
            }

            if (step == arrival[1])
            {
                g_Mock.m_DirectPaths[1] = different ? L"HID#VID_045E&PID_02FD&IG_00#B" : L"HID#VID_045E&PID_028E&IG_00#B";
            }

            g_Mock.m_Connected[1] = step >= arrival[2];
            g_Mock.m_Connected[3] = step >= arrival[3];
            Rescan(now);
            PollDiscovery(now, 3);
        }

        unsigned players = 0;
        bool first = false;
        bool second = false;
        for (unsigned slot = 0; slot < 4; ++slot)
        {
            const dmPlatform::Win32JoystickPacket* packet = dmPlatform::GetWin32JoystickPacket(slot);
            if (packet)
            {
                ++players;
                if (different && (identity & 3) == 3)
                {
                    EXPECT_TRUE(packet->m_IsXInput);
                }

                first |= packet->m_Buttons[0] && !packet->m_Buttons[1];
                second |= packet->m_Buttons[1] && !packet->m_Buttons[0];
            }
        }

        // A distinct model identifies the original slot when its filter
        // is ready by the time the corresponding user first appears.
        if (different && (identity & 3) == 3)
        {
            for (unsigned i = 0; i < 2; ++i)
            {
                if (arrival[i] <= arrival[i + 2])
                {
                    const dmPlatform::Win32JoystickPacket* packet = dmPlatform::GetWin32JoystickPacket(i);
                    EXPECT_TRUE(packet && packet->m_Buttons[i]);
                }
            }
        }

        if (players != 2 || !first || !second)
        {
            printf("Filters %u/%u, users %u/%u, identity %u\n", arrival[0], arrival[1], arrival[2], arrival[3], identity);
        }

        EXPECT_EQ(2U, players);
        EXPECT_TRUE(first && second);
    }

    EXPECT_EQ(600U, tested);
}

void Win32JoystickDiscovery::CheckLateIdentity(HRESULT path_result)
{
    g_Mock.m_DirectLayout = MOCK_DIRECT_XBOX;
    g_Mock.m_DirectDeviceCount = 2;
    g_Mock.m_DirectProducts[1] = MAKELONG(0x045e, 0x02fd);
    g_Mock.m_DirectPaths[0] = L"HID#VID_045E&PID_028E#A";
    g_Mock.m_DirectPaths[1] = L"HID#VID_045E&PID_02FD#B";
    g_Mock.m_PathResults[1] = path_result;
    Open();
    DWORD now = GetTickCount();
    g_Mock.m_XInputHidPath = g_Mock.m_DirectPaths[0];
    g_Mock.m_Connected[3] = true;
    g_Mock.m_XInputProduct[3] = 0;
    g_Mock.m_State[3].Gamepad.wButtons = XINPUT_GAMEPAD_B;
    Rescan(now);
    PollDiscovery(now, 5);

    g_Mock.m_Connected[1] = true;
    g_Mock.m_XInputProduct[1] = 0x028e;
    g_Mock.m_XInputProduct[3] = 0x02fd;
    g_Mock.m_State[1].Gamepad.wButtons = XINPUT_GAMEPAD_A;
    g_Mock.m_PathResults[1] = DI_OK;
    g_Mock.m_DirectPaths[1] = L"HID#VID_045E&PID_02FD&IG_00#B";
    Rescan(now);
    PollDiscovery(now, 5);
    // A's first match was provisional. B could also own the anonymous user.
    EXPECT_EQ(1U, m_Events.m_Disconnected[0]);
    EXPECT_EQ(1U, m_Events.m_Disconnected[1]);
    EXPECT_FALSE(dmPlatform::GetWin32JoystickPacket(2));
    const dmPlatform::Win32JoystickPacket* first = dmPlatform::GetWin32JoystickPacket(0);
    const dmPlatform::Win32JoystickPacket* second = dmPlatform::GetWin32JoystickPacket(1);
    EXPECT_TRUE(first && first->m_IsXInput && first->m_Buttons[1]);
    EXPECT_TRUE(second && second->m_IsXInput && second->m_Buttons[0]);
}

// A user initially matched to A without a hardware ID can later identify itself as B.
TEST_F(Win32JoystickDiscovery, LateIdentityCorrectsHandoff)
{
    CheckLateIdentity(DI_OK);
}

// B can also own the anonymous user while its path is unavailable. Never inherit A's actions.
TEST_F(Win32JoystickDiscovery, LateIdentityBesidePathlessPlayer)
{
    CheckLateIdentity(DIERR_UNSUPPORTED);
}

// Even when C happens to report first on both drivers, that order cannot prove ownership.
TEST_F(Win32JoystickDiscovery, TwoLateUsersOnIdenticalControllers)
{
    g_Mock.m_DirectLayout = MOCK_DIRECT_XBOX;
    g_Mock.m_DirectDeviceCount = 3;
    g_Mock.m_DirectButtonCount = 3;
    for (unsigned i = 0; i < 3; ++i)
    {
        g_Mock.m_DirectStates[i].rgbButtons[i] = 0x80;
        g_Mock.m_XInputProduct[i] = 0x028e;
        g_Mock.m_State[i].Gamepad.wButtons = XINPUT_GAMEPAD_A << i;
    }

    Open();
    DWORD now = GetTickCount();
    g_Mock.m_DirectPaths[2] = L"HID#VID_045E&PID_028E&IG_00#C";
    g_Mock.m_Connected[2] = true;
    Rescan(now);
    PollDiscovery(now, 3);

    g_Mock.m_DirectPaths[0] = L"HID#VID_045E&PID_028E&IG_00#A";
    g_Mock.m_DirectPaths[1] = L"HID#VID_045E&PID_028E&IG_00#B";
    g_Mock.m_Connected[1] = true;
    Rescan(now);
    PollDiscovery(now, 3);
    EXPECT_EQ(0U, m_Events.m_Disconnected[0]);
    EXPECT_EQ(0U, m_Events.m_Disconnected[1]);
    EXPECT_EQ(0U, m_Events.m_Disconnected[2]);

    g_Mock.m_Connected[0] = true;
    Rescan(now);
    PollDiscovery(now, 5);
    for (unsigned i = 0; i < 3; ++i)
    {
        const dmPlatform::Win32JoystickPacket* packet = dmPlatform::GetWin32JoystickPacket(i);
        EXPECT_TRUE(packet && packet->m_Buttons[i] && !packet->m_IsXInput);
        EXPECT_EQ(0U, m_Events.m_Disconnected[i]);
    }

    EXPECT_EQ(0U, m_Events.m_Connected[3]);
}

// A third pad can already be on XInput or arrive with the two live pads' filters.
// Its user number cannot be used to distinguish it from the original pair.
TEST_F(Win32JoystickDiscovery, ThirdPlayerBesideAmbiguousPair)
{
    enum Arrival
    {
        ALREADY_CONNECTED,
        ALREADY_CONNECTED_ONE_USER_LATE,
        ARRIVES_WITH_PATHS,
        ARRIVES_WITH_RAW_LIST,
    };

    for (unsigned i = 0; i < 4 * XUSER_MAX_COUNT; ++i)
    {
        if (i)
        {
            TearDown();
            SetUp();
        }

        const Arrival arrival = (Arrival)(i / XUSER_MAX_COUNT);
        const bool early = arrival == ALREADY_CONNECTED || arrival == ALREADY_CONNECTED_ONE_USER_LATE;
        const bool pathless = arrival == ARRIVES_WITH_RAW_LIST;
        const unsigned user = i % XUSER_MAX_COUNT;
        const unsigned third_slot = early ? 0 : 2;
        g_Mock.m_DirectLayout = MOCK_DIRECT_XBOX;
        g_Mock.m_DirectDeviceCount = early ? 3 : 2;
        g_Mock.m_RawListEmpty = pathless;
        g_Mock.m_PathResults[0] = g_Mock.m_PathResults[1] = pathless ? DIERR_UNSUPPORTED : DI_OK;
        g_Mock.m_DirectButtonCount = 3;
        g_Mock.m_DirectPaths[2] = L"HID#VID_045E&PID_028E&IG_00#C";
        g_Mock.m_Connected[user] = early;
        g_Mock.m_XInputProduct[user] = 0x028e;
        Open();
        DWORD now = GetTickCount();
        PollDiscovery(now, 5);

        g_Mock.m_DirectDeviceCount = 3;
        g_Mock.m_RawListEmpty = false;
        g_Mock.m_DirectPaths[0] = L"HID#VID_045E&PID_028E&IG_00#A";
        g_Mock.m_DirectPaths[1] = L"HID#VID_045E&PID_028E&IG_00#B";
        for (unsigned j = 0; j < 3; ++j)
        {
            const unsigned index = (user + j) % XUSER_MAX_COUNT;
            g_Mock.m_Connected[index] = arrival != ALREADY_CONNECTED_ONE_USER_LATE || j < 2;
            g_Mock.m_XInputProduct[index] = 0x028e;
        }

        // The timer can see the new users before any device notification.
        if (user & 1)
        {
            Rescan(now);
        }
        else
        {
            PollDiscovery(now, 1);
        }

        g_Mock.m_State[user].Gamepad.wButtons = XINPUT_GAMEPAD_X;
        g_Mock.m_DirectStates[2].rgbButtons[2] = 0x80;
        PollDiscovery(now, 5);
        if (arrival == ALREADY_CONNECTED_ONE_USER_LATE)
        {
            // A missing user cannot invalidate the pad that was already on XInput.
            const dmPlatform::Win32JoystickPacket* first = dmPlatform::GetWin32JoystickPacket(0);
            EXPECT_TRUE(first && first->m_Buttons[2]);
            g_Mock.m_Connected[(user + 2) % XUSER_MAX_COUNT] = true;
            PollDiscovery(now, 5);
        }

        for (unsigned slot = 0; slot < 3; ++slot)
        {
            const dmPlatform::Win32JoystickPacket* pad = dmPlatform::GetWin32JoystickPacket(slot);
            EXPECT_TRUE(pad && (pad->m_Buttons[2] != 0) == (slot == third_slot));
            EXPECT_EQ(1U, m_Events.m_Connected[slot]);
            EXPECT_EQ(0U, m_Events.m_Disconnected[slot]);
        }

        EXPECT_EQ(0U, m_Events.m_Connected[3]);
    }
}

// Press each physical pad through both APIs. A player must receive only its own button.
static void CheckPlayerSlots(DWORD& now, const unsigned* users, const unsigned* slots, unsigned count)
{
    const WORD buttons[] = { XINPUT_GAMEPAD_A, XINPUT_GAMEPAD_B, XINPUT_GAMEPAD_X, XINPUT_GAMEPAD_Y };
    for (unsigned i = 0; i < count; ++i)
    {
        g_Mock.m_State[users[i]].Gamepad.wButtons = buttons[i];
        g_Mock.m_DirectStates[i].rgbButtons[i] = 0x80;
        PollDiscovery(now, 1);
        for (unsigned slot = 0; slot < count; ++slot)
        {
            const dmPlatform::Win32JoystickPacket* pad = dmPlatform::GetWin32JoystickPacket(slot);
            EXPECT_TRUE(pad && !pad->m_InputLost && (pad->m_Buttons[i] != 0) == (slot == slots[i]));
        }

        g_Mock.m_State[users[i]].Gamepad.wButtons = 0;
        g_Mock.m_DirectStates[i].rgbButtons[i] = 0;
        PollDiscovery(now, 1);
    }
}

static DWORD OpenPlayers(Win32JoystickDiscovery& test, unsigned count)
{
    g_Mock.m_DirectLayout = MOCK_DIRECT_XBOX;
    g_Mock.m_DirectDeviceCount = count;
    g_Mock.m_DirectButtonCount = XUSER_MAX_COUNT;
    g_Mock.m_DirectStates[0].rgbButtons[0] = 0;
    test.Open();
    return GetTickCount();
}

static void CheckPlayersAfterRescan(Win32JoystickDiscovery& test, DWORD& now, unsigned count)
{
    // Allow all retries to expire, then verify fresh input on every slot.
    PollDiscovery(now, 100);
    test.Rescan(now);
    PollDiscovery(now, 5);
    const unsigned players[] = { 0, 1, 2, 3 };
    CheckPlayerSlots(now, players, players, count);
    // A duplicate between scans also publishes a connection event.
    EXPECT_EQ(0U, test.m_Events.m_Connected[count]);
    EXPECT_FALSE(dmPlatform::GetWin32JoystickPacket(count));
}

// A slot may be reassigned during a handoff. Each fresh press must reach
// exactly one slot, including when a duplicate appears after an empty slot.
static void CheckUniquePresses(Win32JoystickDiscovery& test, DWORD& now, const unsigned* users, unsigned count)
{
    unsigned used = 0;
    for (unsigned i = 0; i < count; ++i)
    {
        g_Mock.m_State[users[i]].Gamepad.wButtons = XINPUT_GAMEPAD_A;
        g_Mock.m_DirectStates[i].rgbButtons[0] = 0x80;
        PollDiscovery(now, 1);
        unsigned presses = 0;
        for (unsigned slot = 0; slot < DM_ARRAY_SIZE(test.m_Events.m_Connected); ++slot)
        {
            const dmPlatform::Win32JoystickPacket* packet = dmPlatform::GetWin32JoystickPacket(slot);
            if (packet && !packet->m_InputLost && packet->m_Buttons[0])
            {
                EXPECT_EQ(0U, used & (1U << slot));
                used |= 1U << slot;
                ++presses;
            }
        }

        EXPECT_EQ(1U, presses);
        g_Mock.m_State[users[i]].Gamepad.wButtons = 0;
        g_Mock.m_DirectStates[i].rgbButtons[0] = 0;
        PollDiscovery(now, 1);
    }
}

static void CheckUniquePlayers(Win32JoystickDiscovery& test, DWORD& now, const unsigned* users, unsigned count)
{
    PollDiscovery(now, 100);
    // A device notification can repair a broken timer-only assignment.
    CheckUniquePresses(test, now, users, count);
    test.Rescan(now);
    PollDiscovery(now, 5);
    CheckUniquePresses(test, now, users, count);
}

static void CheckUniquePlayers(Win32JoystickDiscovery& test, DWORD& now, unsigned count)
{
    const unsigned users[] = { 0, 1, 2, 3 };
    CheckUniquePlayers(test, now, users, count);
}

static void CheckSettledPlayers(Win32JoystickDiscovery& test, DWORD& now, const unsigned* users, unsigned count)
{
    PollDiscovery(now, 10);
    const uint32_t scans = g_Mock.m_DirectEnumerations;
    CheckUniquePresses(test, now, users, count);
    EXPECT_EQ(scans, g_Mock.m_DirectEnumerations);
}

// A and B have XInput users, C is an ordinary DirectInput pad. B's filter
// becomes visible after startup, with or without a device notification.
static void CheckDelayedPeerFilter(Win32JoystickDiscovery& test, bool pathless)
{
    const unsigned pairs = XUSER_MAX_COUNT * (XUSER_MAX_COUNT - 1);
    const unsigned variants = pathless ? 8 : 16;
    for (unsigned order = 0; order < variants * pairs; ++order)
    {
        if (order)
        {
            test.TearDown();
            test.SetUp();
        }

        unsigned users[] = { 0, 1, 2, 3 };
        Permute(users, DM_ARRAY_SIZE(users), order % pairs);
        const unsigned variant = order / pairs;
        g_Mock.m_ReverseDirectOrder = variant & 1;
        g_Mock.m_DirectPaths[0] = L"HID#PAD&IG_00#A";
        g_Mock.m_DirectPaths[1] = L"HID#PAD#B";
        g_Mock.m_DirectPaths[2] = L"HID#PAD#C";
        g_Mock.m_DirectProducts[1] = MAKELONG(0x045e, 0x02fd);
        g_Mock.m_DirectProducts[2] = pathless ? MAKELONG(0x045e, 0x028e) : g_Mock.m_DirectProducts[1];
        g_Mock.m_PathResults[0] = pathless ? DIERR_UNSUPPORTED : DI_OK;
        g_Mock.m_XInputProduct[users[0]] = pathless ? 0x028e : 0;
        g_Mock.m_XInputProduct[users[1]] = 0;
        g_Mock.m_Connected[users[0]] = !pathless;
        g_Mock.m_Connected[users[1]] = true;
        DWORD now = OpenPlayers(test, 3);
        PollDiscovery(now, (variant & 2) ? 4 : 1);

        g_Mock.m_XInputHidPath = g_Mock.m_DirectPaths[1];
        g_Mock.m_Connected[users[0]] = true;
        if (variant & 8)
        {
            g_Mock.m_DirectEnumResult = DIERR_GENERIC;
        }

        if (variant & 4)
        {
            test.NotifyArrival();
            dmPlatform::Win32PollJoysticks(true, ++now);
        }
        else
        {
            PollDiscovery(now, 1);
        }

        if (!pathless)
        {
            // A's interface was already filtered at startup. Neither active user can be discarded.
            EXPECT_EQ(0U, test.m_Events.m_Disconnected[0]);
            EXPECT_EQ(0U, test.m_Events.m_Disconnected[1]);
        }

        g_Mock.m_DirectEnumResult = DI_OK;
        CheckUniquePlayers(test, now, users, 3);
        const uint32_t scans = g_Mock.m_DirectEnumerations;
        PollDiscovery(now, 5);
        EXPECT_EQ(scans, g_Mock.m_DirectEnumerations);
    }
}

// A timer that discovers B's filter must still account for A's separate interface.
TEST_F(Win32JoystickDiscovery, LateFilterBesideAnonymousUsers)
{
    CheckDelayedPeerFilter(*this, false);
}

// Raw Input identifies A's alias, but the earlier anonymous XInput user belongs to B.
TEST_F(Win32JoystickDiscovery, LateIdentityBesideRawAlias)
{
    CheckDelayedPeerFilter(*this, true);
}

// Two anonymous users cover A and B. C's filter can appear before its user,
// so counting A and C together cannot establish the model of B.
TEST_F(Win32JoystickDiscovery, AnonymousUsersBeforeThirdIdentity)
{
    g_Mock.m_DirectProducts[1] = MAKELONG(0x045e, 0x02fd);
    g_Mock.m_DirectPaths[0] = L"HID#PAD#A";
    g_Mock.m_DirectPaths[1] = L"HID#PAD#B";
    g_Mock.m_Connected[0] = g_Mock.m_Connected[1] = true;
    DWORD now = OpenPlayers(*this, 2);
    PollDiscovery(now, 3);

    g_Mock.m_DirectDeviceCount = 3;
    g_Mock.m_DirectPaths[0] = L"HID#PAD&IG_00#A";
    g_Mock.m_DirectPaths[2] = L"HID#PAD&IG_00#C";
    Rescan(now);
    PollDiscovery(now, 3);

    g_Mock.m_DirectPaths[1] = L"HID#PAD&IG_00#B";
    g_Mock.m_Connected[2] = true;
    g_Mock.m_XInputProduct[2] = 0x028e;
    Rescan(now);
    CheckUniquePlayers(*this, now, 3);
}

// A, B and C gain XInput filters beside D, an ordinary HID. Cover the
// complete group even when only some users report their product IDs.
TEST_F(Win32JoystickDiscovery, MixedModelsWithPartialIdentities)
{
    const wchar_t* paths[] = { L"HID#PAD#A", L"HID#PAD#B", L"HID#PAD#C", L"HID#PAD#D" };
    const wchar_t* filters[] = { L"HID#PAD&IG_00#A", L"HID#PAD&IG_00#B", L"HID#PAD&IG_00#C" };
    const WORD x = 0x028e, y = 0x02fd, z = 0x02dd;
    const unsigned a = 1, b = 2, c = 4, d = 8;
    struct Scenario
    {
        WORD    m_Products[4];
        uint8_t m_Filters;
        uint8_t m_Users;
        uint8_t m_Identified;
        uint8_t m_Pathless;
        uint8_t m_Lost;
    };
    const Scenario cases[] = {
        { { x, y, y, x }, 0,     b, b,     0, 0 },
        { { x, y, y, x }, b | c, b, a | b, 0, 0 },
        { { x, y, x, x }, a,     0, a | c, d, 0 },
        { { x, z, y, z }, a,     a, b,     b, c }
    };
    const unsigned permutations = 24;
    for (unsigned order = 0; order < DM_ARRAY_SIZE(cases) * permutations * 2; ++order)
    {
        if (order)
        {
            TearDown();
            SetUp();
        }

        unsigned users[] = { 0, 1, 2, 3 };
        Permute(users, DM_ARRAY_SIZE(users), order % permutations);
        g_Mock.m_ReverseDirectOrder = (order / permutations) & 1;
        const Scenario& scenario = cases[order / (permutations * 2)];
        for (unsigned i = 0; i < DM_ARRAY_SIZE(users); ++i)
        {
            const unsigned bit = 1U << i;
            g_Mock.m_DirectProducts[i] = MAKELONG(0x045e, scenario.m_Products[i]);
            g_Mock.m_DirectPaths[i] = i < DM_ARRAY_SIZE(filters) && (scenario.m_Filters & bit) ? filters[i] : paths[i];
            g_Mock.m_PathResults[i] = (scenario.m_Pathless & bit) ? DIERR_UNSUPPORTED : DI_OK;
            g_Mock.m_XInputProduct[users[i]] = (scenario.m_Identified & bit) ? scenario.m_Products[i] : 0;
            g_Mock.m_Connected[users[i]] = (scenario.m_Users & bit) != 0;
        }

        DWORD now = OpenPlayers(*this, DM_ARRAY_SIZE(users));
        PollDiscovery(now, 4);
        for (unsigned i = 0; i < DM_ARRAY_SIZE(filters); ++i)
        {
            g_Mock.m_DirectPaths[i] = filters[i];
            g_Mock.m_Connected[users[i]] = true;
        }

        if (scenario.m_Lost)
        {
            Rescan(now);
        }

        PollDiscovery(now, 5);
        g_Mock.m_LostDevices = scenario.m_Lost;
        CheckSettledPlayers(*this, now, users, DM_ARRAY_SIZE(users));
    }
}

// A waiting identified user owns A. Repeated sightings of A's filter should
// not restart enumeration for B while an ordinary pathless pad is present.
TEST_F(Win32JoystickDiscovery, StopScanningAfterMixedFilterRetry)
{
    g_Mock.m_DirectProducts[1] = MAKELONG(0x045e, 0x02fd);
    g_Mock.m_DirectPaths[0] = L"HID#PAD#A";
    g_Mock.m_DirectPaths[1] = L"HID#PAD&IG_00#B";
    g_Mock.m_DirectPaths[2] = L"HID#PAD#C";
    g_Mock.m_DirectPaths[3] = L"HID#PAD#D";
    g_Mock.m_PathResults[2] = DIERR_UNSUPPORTED;
    DWORD now = OpenPlayers(*this, 4);
    PollDiscovery(now, 4);

    g_Mock.m_XInputProduct[0] = 0x028e;
    g_Mock.m_Connected[0] = g_Mock.m_Connected[1] = true;
    g_Mock.m_DirectPaths[0] = L"HID#PAD&IG_00#A";
    g_Mock.m_DirectEnumResult = DIERR_GENERIC;
    PollDiscovery(now, 1);
    g_Mock.m_DirectEnumResult = DI_OK;
    const unsigned users[] = { 0, 1, 2, 3 };
    CheckSettledPlayers(*this, now, users, DM_ARRAY_SIZE(users));
}

// Losing one enumeration during a filter change must not reserve users against a partial list.
// Retry with the full set of users before assigning overlapping models, then stop enumerating.
TEST_F(Win32JoystickDiscovery, RetryFilterChangeWithSeveralUsers)
{
    // B acquires its user as the missing filters appear. The final pad is DirectInput only.
    // C may start filtered, report its alias through Raw Input, or be absent altogether.
    enum Peer
    {
        NO_PEER,
        FILTERED,
        PATHLESS
    };

    for (unsigned order = 0; order < 3 * 8; ++order)
    {
        if (order)
        {
            TearDown();
            SetUp();
        }

        const Peer peer = (Peer)(order / 8);
        const unsigned count = peer == NO_PEER ? 3 : 4;
        const bool pathless = peer == PATHLESS;
        g_Mock.m_ReverseDirectOrder = order & 1;
        g_Mock.m_DirectProducts[1] = MAKELONG(0x045e, 0x02fd);
        g_Mock.m_DirectPaths[0] = pathless ? L"HID#PAD#A" : L"HID#PAD&IG_00#A";
        g_Mock.m_DirectPaths[1] = pathless ? L"HID#PAD&IG_00#B" : L"HID#PAD#B";
        g_Mock.m_DirectPaths[2] = peer == FILTERED ? L"HID#PAD&IG_00#C" : L"HID#PAD#C";
        g_Mock.m_DirectPaths[3] = L"HID#PAD#D";
        g_Mock.m_XInputProduct[0] = pathless ? 0 : 0x028e;
        if (pathless)
        {
            g_Mock.m_PathResults[2] = DIERR_UNSUPPORTED;
            g_Mock.m_DirectProducts[2] = MAKELONG(0x045e, 0x02dd);
            g_Mock.m_DirectProducts[3] = g_Mock.m_DirectProducts[1];
            g_Mock.m_XInputProduct[1] = 0x02fd;
            g_Mock.m_XInputProduct[2] = 0x02dd;
            g_Mock.m_Connected[0] = g_Mock.m_Connected[2] = true;
        }

        DWORD now = OpenPlayers(*this, count);
        PollDiscovery(now, 4);
        g_Mock.m_DirectPaths[0] = L"HID#PAD&IG_00#A";
        g_Mock.m_DirectPaths[1] = L"HID#PAD&IG_00#B";
        if (pathless)
        {
            g_Mock.m_DirectPaths[2] = L"HID#PAD&IG_00#C";
        }

        g_Mock.m_Connected[0] = g_Mock.m_Connected[1] = true;
        g_Mock.m_Connected[2] = peer != NO_PEER;
        g_Mock.m_DirectEnumResult = (order & 2) ? DIERR_GENERIC : DI_OK;
        if (order & 4)
        {
            NotifyArrival();
            dmPlatform::Win32PollJoysticks(true, ++now);
        }
        else
        {
            PollDiscovery(now, 1);
        }

        g_Mock.m_DirectEnumResult = DI_OK;
        const unsigned users[] = { 0, 1, 2, 3 };
        CheckSettledPlayers(*this, now, users, count);
    }
}

// Exercise both enumeration orders, all hardware ID combinations and every pair of XInput user numbers.
// A and the second XInput pad can appear in either API first.
static void CheckMixedArrival(Win32JoystickDiscovery& test, bool pathless)
{
    const unsigned assignments = XUSER_MAX_COUNT * (XUSER_MAX_COUNT - 1);
    for (unsigned order = 0; order < 2 * 4 * 2 * assignments; ++order)
    {
        if (order)
        {
            test.TearDown();
            test.SetUp();
        }

        unsigned pair[] = { 0, 1, 2, 3 };
        Permute(pair, DM_ARRAY_SIZE(pair), order % assignments);
        const unsigned ids = (order / (2 * assignments)) % 4;
        const WORD product = order < 8 * assignments ? 0x028e : 0x02fd;
        g_Mock.m_ReverseDirectOrder = (order / assignments) & 1;
        g_Mock.m_XInputProduct[pair[0]] = (ids & 1) ? 0x028e : 0;
        g_Mock.m_XInputProduct[pair[1]] = (ids & 2) ? product : 0;
        g_Mock.m_DirectProducts[pathless ? 2 : 1] = MAKELONG(0x045e, product);
        if (pathless)
        {
            // The second user belongs to C. A and B have no DirectInput paths.
            g_Mock.m_PathResults[0] = g_Mock.m_PathResults[1] = DIERR_UNSUPPORTED;
            g_Mock.m_DirectPaths[0] = L"HID#PAD#A";
            g_Mock.m_DirectPaths[1] = L"HID#PAD#B";
            g_Mock.m_DirectPaths[2] = L"HID#PAD&IG_00#C";
        }
        else
        {
            // The first enumeration has A's interface and B's user.
            g_Mock.m_DirectPaths[0] = L"HID#PAD&IG_00#A";
            g_Mock.m_DirectPaths[1] = L"HID#PAD&IG_00#B";
            g_Mock.m_DirectPaths[2] = L"HID#PAD#C";
            g_Mock.m_Connected[pair[1]] = true;
        }

        DWORD now = OpenPlayers(test, pathless ? 2 : 1);
        if (pathless)
        {
            PollDiscovery(now, 5);
            g_Mock.m_XInputHidPath = g_Mock.m_DirectPaths[0];
            g_Mock.m_Connected[pair[1]] = true;
        }

        g_Mock.m_DirectDeviceCount = 3;
        g_Mock.m_Connected[pair[0]] = true;
        test.NotifyArrival();
        dmPlatform::Win32PollJoysticks(true, ++now);

        const unsigned users[] = { pair[0], pair[pathless ? 2 : 1], pair[pathless ? 1 : 2] };
        CheckUniquePlayers(test, now, users, DM_ARRAY_SIZE(users));
        // A hardware ID can arrive independently after all discovery retries.
        for (unsigned i = 0; i < 2; ++i)
        {
            if (!(ids & (1U << i)))
            {
                g_Mock.m_XInputProduct[pair[i]] = i ? product : 0x028e;
                CheckUniquePlayers(test, now, users, DM_ARRAY_SIZE(users));
            }
        }

        EXPECT_EQ(0U, test.m_Events.m_Connected[3]);
    }
}

// Completing a crossed startup list beside an ordinary pad must not publish B twice and hide A.
TEST_F(Win32JoystickDiscovery, PartialStartupBesideOrdinaryNeighbor)
{
    CheckMixedArrival(*this, false);
}

// B's first identified sample and two ordinary pads of B's model arrive with A's filter.
// The anonymous user already serving A must not publish the same button on a second slot.
TEST_F(Win32JoystickDiscovery, LateFilterBesideIdentifiedArrival)
{
    for (unsigned reverse = 0; reverse < 2; ++reverse)
    {
        if (reverse)
        {
            TearDown();
            SetUp();
        }

        g_Mock.m_ReverseDirectOrder = reverse != 0;
        g_Mock.m_DirectPaths[0] = L"HID#PAD#A";
        g_Mock.m_DirectPaths[1] = L"HID#PAD&IG_00#B";
        g_Mock.m_DirectPaths[2] = L"HID#PAD#C";
        g_Mock.m_DirectPaths[3] = L"HID#PAD#D";
        for (unsigned i = 1; i < 4; ++i)
        {
            g_Mock.m_DirectProducts[i] = MAKELONG(0x045e, 0x02fd);
        }

        g_Mock.m_Connected[0] = true;
        DWORD now = OpenPlayers(*this, 2);
        PollDiscovery(now, 5);
        g_Mock.m_DirectPaths[0] = L"HID#PAD&IG_00#A";
        g_Mock.m_DirectDeviceCount = 4;
        g_Mock.m_XInputProduct[1] = 0x02fd;
        g_Mock.m_Connected[1] = true;
        NotifyArrival();
        dmPlatform::Win32PollJoysticks(true, ++now);
        CheckUniquePlayers(*this, now, 4);
        EXPECT_EQ(0U, m_Events.m_Connected[4]);
    }
}

// A Raw Input filter on A and an independent player C must not trade owners by user number.
TEST_F(Win32JoystickDiscovery, RawAliasBesideNewPlayer)
{
    CheckMixedArrival(*this, true);
}

// Keep a working pair on its original handles. If a confirmed alias loses input,
// every player must have a readable slot once XInput covers the affected group.
static void CheckAliasAvailability(Win32JoystickDiscovery& test, unsigned aliases, WORD second_product)
{
    const unsigned pairs = XUSER_MAX_COUNT * (XUSER_MAX_COUNT - 1);
    const unsigned masks = 1U << aliases;
    // Distinct models are ambiguous only while both users lack hardware IDs.
    const unsigned identities = second_product == 0x028e ? masks : 1;
    for (unsigned order = 0; order < 2 * pairs * identities * masks; ++order)
    {
        if (order)
        {
            test.TearDown();
            test.SetUp();
        }

        unsigned users[] = { 0, 1, 2, 3 };
        Permute(users, DM_ARRAY_SIZE(users), order % pairs);
        const unsigned reverse = (order / pairs) & 1;
        const unsigned ids = (order / (2 * pairs)) % identities;
        const uint16_t lost = (uint16_t)(order / (2 * pairs * identities));
        const unsigned slots[] = { reverse, 1 - reverse };
        g_Mock.m_ReverseDirectOrder = reverse != 0;
        g_Mock.m_DirectProducts[1] = MAKELONG(0x045e, second_product);
        g_Mock.m_DirectPaths[0] = L"HID#PAD#A";
        g_Mock.m_DirectPaths[1] = L"HID#PAD#B";
        DWORD now = OpenPlayers(test, 2);
        PollDiscovery(now, 5);
        g_Mock.m_XInputHidPath = g_Mock.m_DirectPaths[0];
        if (aliases == 2)
        {
            g_Mock.m_DirectPaths[1] = L"HID#PAD&IG_00#B";
        }

        for (unsigned i = 0; i < aliases; ++i)
        {
            g_Mock.m_XInputProduct[users[i]] = (ids & (1U << i)) ? 0x028e : 0;
            g_Mock.m_Connected[users[i]] = true;
        }

        test.Rescan(now);
        CheckPlayerSlots(now, users, slots, 2);

        // A missing sample must prevent a partial handoff. The next good
        // sample arrives on the timer without another device notification.
        g_Mock.m_LostDevices = lost;
        g_Mock.m_StateResult[users[0]] = ERROR_NOT_SUPPORTED;
        PollDiscovery(now, 3);
        EXPECT_EQ(0U, test.m_Events.m_Disconnected[0]);
        EXPECT_EQ(0U, test.m_Events.m_Disconnected[1]);
        g_Mock.m_StateResult[users[0]] = ERROR_SUCCESS;
        PollDiscovery(now, 2);
        for (unsigned i = 0; i < 2; ++i)
        {
            const dmPlatform::Win32JoystickPacket* packet = dmPlatform::GetWin32JoystickPacket(slots[i]);
            const bool transferred = lost && i < aliases;
            const bool valid = packet && !packet->m_InputLost && packet->m_IsXInput == transferred;
            if (!valid)
            {
                printf("Aliases %u, users %u/%u, reversed %u, IDs %u, lost %u, slot %u\n",
                       aliases, users[0], users[1], reverse, ids, (unsigned)lost, slots[i]);
                EXPECT_TRUE(valid);
                return;
            }
        }

        CheckUniquePlayers(test, now, users, 2);
        if (!lost || aliases == 1)
        {
            CheckPlayerSlots(now, users, slots, 2);
            EXPECT_EQ(0U, test.m_Events.m_Disconnected[slots[1]]);
        }

        EXPECT_EQ(0U, test.m_Events.m_Connected[2]);
    }
}

// A lost Bluetooth interface must not wait behind a readable neighbor of the same model.
TEST_F(Win32JoystickDiscovery, LostAliasBesideSameModel)
{
    CheckAliasAvailability(*this, 1, 0x028e);
}

// Losing either or both handles must allow a complete handoff without pairing by user order.
TEST_F(Win32JoystickDiscovery, IdenticalAliasAvailability)
{
    CheckAliasAvailability(*this, 2, 0x028e);
}

// Anonymous users can cover all confirmed interfaces together even when neither model can claim one.
TEST_F(Win32JoystickDiscovery, AnonymousAliasAvailabilityAcrossModels)
{
    CheckAliasAvailability(*this, 2, 0x02fd);
}

// A readable, ordinary HID handle contributes no XInput interface, even when it shares a product ID.
TEST_F(Win32JoystickDiscovery, AnonymousAliasesBesideOrdinaryDevice)
{
    for (unsigned order = 0; order < 12; ++order)
    {
        if (order)
        {
            TearDown();
            SetUp();
        }

        const unsigned ids = order % 4;
        const unsigned lost = 1 + order / 4;
        const unsigned users[] = { 1, 0, 2 };
        g_Mock.m_DirectPaths[0] = L"HID#PAD#A";
        g_Mock.m_DirectPaths[1] = L"HID#PAD#B";
        g_Mock.m_DirectPaths[2] = L"HID#PAD#C";
        g_Mock.m_DirectProducts[1] = MAKELONG(0x045e, 0x02fd);
        g_Mock.m_XInputProduct[users[0]] = (ids & 1) ? 0x028e : 0;
        g_Mock.m_XInputProduct[users[1]] = (ids & 2) ? 0x02fd : 0;
        DWORD now = OpenPlayers(*this, 3);
        g_Mock.m_XInputHidPath = g_Mock.m_DirectPaths[0];
        g_Mock.m_DirectPaths[1] = L"HID#PAD&IG_00#B";
        g_Mock.m_Connected[0] = g_Mock.m_Connected[1] = true;
        g_Mock.m_LostDevices = (uint16_t)lost;
        Rescan(now);
        CheckUniquePlayers(*this, now, users, 3);
        EXPECT_EQ(0U, m_Events.m_Disconnected[2]);
    }
}

// If either pair is fully identified, neither pair needs the other one's users.
TEST_F(Win32JoystickDiscovery, LossBesideIndependentPair)
{
    const unsigned users[] = { 1, 0, 3, 2 };
    const wchar_t* paths[] = { L"HID#PAD#A", L"HID#PAD#B", L"HID#PAD#C", L"HID#PAD#D" };
    const wchar_t* filters[] = { L"HID#PAD&IG_00#A", L"HID#PAD&IG_00#B", L"HID#PAD&IG_00#C", L"HID#PAD&IG_00#D" };
    const unsigned ids[] = { 3, 7, 11, 12, 13, 14, 15 };
    for (unsigned order = 0; order < DM_ARRAY_SIZE(ids) * DM_ARRAY_SIZE(users); ++order)
    {
        if (order)
        {
            TearDown();
            SetUp();
        }

        const unsigned known = ids[order / DM_ARRAY_SIZE(users)];
        const unsigned lost = order % DM_ARRAY_SIZE(users);
        for (unsigned i = 0; i < DM_ARRAY_SIZE(users); ++i)
        {
            const WORD product = i < 2 ? 0x028e : 0x02fd;
            g_Mock.m_DirectPaths[i] = paths[i];
            g_Mock.m_DirectProducts[i] = MAKELONG(0x045e, product);
            g_Mock.m_XInputProduct[users[i]] = (known & (1U << i)) ? product : 0;
        }

        DWORD now = OpenPlayers(*this, DM_ARRAY_SIZE(users));
        for (unsigned i = 0; i < DM_ARRAY_SIZE(users); ++i)
        {
            g_Mock.m_DirectPaths[i] = filters[i];
            g_Mock.m_Connected[users[i]] = true;
        }

        Rescan(now);
        PollDiscovery(now, 5);
        g_Mock.m_LostDevices = 1U << lost;
        CheckUniquePlayers(*this, now, users, DM_ARRAY_SIZE(users));
        const unsigned neighbor = lost < 2 ? 2 : 0;
        EXPECT_EQ(0U, m_Events.m_Disconnected[neighbor]);
        EXPECT_EQ(0U, m_Events.m_Disconnected[neighbor + 1]);
    }
}

// A timer tick without a fresh device list cannot transfer A's anonymous match to its identified peer B.
TEST_F(Win32JoystickDiscovery, RecoveredPairBetweenDeviceChanges)
{
    const wchar_t* filters[] = { L"HID#PAD&IG_00#A", L"HID#PAD&IG_00#B", L"HID#PAD&IG_00#C", L"HID#PAD&IG_00#D" };
    const unsigned permutations = 24;
    for (unsigned order = 0; order < 2 * permutations; ++order)
    {
        if (order)
        {
            TearDown();
            SetUp();
        }

        unsigned users[] = { 0, 1, 2, 3 };
        Permute(users, DM_ARRAY_SIZE(users), order % permutations);
        g_Mock.m_ReverseDirectOrder = order >= permutations;
        g_Mock.m_DirectPaths[0] = L"HID#PAD#A";
        g_Mock.m_DirectPaths[1] = filters[1];
        g_Mock.m_DirectPaths[2] = filters[2];
        g_Mock.m_DirectPaths[3] = L"HID#PAD#D";
        g_Mock.m_PathResults[3] = DIERR_UNSUPPORTED;
        for (unsigned i = 0; i < DM_ARRAY_SIZE(users); ++i)
        {
            const WORD product = i < 2 ? 0x028e : 0x02fd;
            g_Mock.m_DirectProducts[i] = MAKELONG(0x045e, product);
            g_Mock.m_XInputProduct[users[i]] = i ? product : 0;
        }

        DWORD now = OpenPlayers(*this, DM_ARRAY_SIZE(users));
        PollDiscovery(now, 4);
        for (unsigned i = 0; i < DM_ARRAY_SIZE(users); ++i)
        {
            g_Mock.m_DirectPaths[i] = filters[i];
            g_Mock.m_Connected[users[i]] = true;
        }

        Rescan(now);
        PollDiscovery(now, 8);
        g_Mock.m_LostDevices = 1;
        Rescan(now);
        PollDiscovery(now, 100);
        CheckUniquePresses(*this, now, users, DM_ARRAY_SIZE(users));
    }
}

// A separate interface for B's model still needs an anonymous user when A and D gain filters.
TEST_F(Win32JoystickDiscovery, AnonymousUserBesideSeparateInterface)
{
    const wchar_t* filters[] = { L"HID#PAD&IG_00#A", L"HID#PAD&IG_00#B", L"HID#PAD&IG_00#C", L"HID#PAD&IG_00#D" };
    g_Mock.m_DirectProducts[1] = g_Mock.m_DirectProducts[2] = MAKELONG(0x045e, 0x02dd);
    g_Mock.m_DirectPaths[1] = filters[1];
    g_Mock.m_DirectPaths[2] = filters[2];
    g_Mock.m_XInputProduct[1] = 0x02dd;
    g_Mock.m_XInputProduct[3] = 0;
    g_Mock.m_Connected[1] = g_Mock.m_Connected[2] = true;
    DWORD now = OpenPlayers(*this, 4);
    PollDiscovery(now, 3);

    g_Mock.m_DirectPaths[0] = filters[0];
    g_Mock.m_DirectPaths[3] = filters[3];
    Rescan(now);
    PollDiscovery(now, 1);
    g_Mock.m_Connected[0] = g_Mock.m_Connected[3] = true;
    Rescan(now);
    CheckUniquePlayers(*this, now, 4);
}

// Check fresh presses and repeated complete scans after all interfaces and samples are available.
static bool StablePlayers(Win32JoystickDiscovery& test, DWORD& now, const unsigned* users, unsigned count)
{
    PollDiscovery(now, 20);
    test.Rescan(now);
    PollDiscovery(now, 5);
    unsigned used = 0;
    for (unsigned i = 0; i < count; ++i)
    {
        g_Mock.m_State[users[i]].Gamepad.wButtons = XINPUT_GAMEPAD_A;
        g_Mock.m_DirectStates[i].rgbButtons[0] = 0x80;
        PollDiscovery(now, 1);
        unsigned pressed = 0;
        for (unsigned slot = 0; slot < DM_ARRAY_SIZE(test.m_Events.m_Connected); ++slot)
        {
            const dmPlatform::Win32JoystickPacket* packet = dmPlatform::GetWin32JoystickPacket(slot);
            if (packet && !packet->m_InputLost && packet->m_Buttons[0])
            {
                pressed |= 1U << slot;
            }
        }

        g_Mock.m_State[users[i]].Gamepad.wButtons = 0;
        g_Mock.m_DirectStates[i].rgbButtons[0] = 0;
        if (!pressed || (pressed & (pressed - 1)) || (used & pressed))
        {
            return false;
        }

        used |= pressed;
        PollDiscovery(now, 1);
    }

    const GamepadEvents events = test.m_Events;
    PollDiscovery(now, 10);
    test.Rescan(now);
    PollDiscovery(now, 5);
    for (unsigned i = 0; i < DM_ARRAY_SIZE(events.m_Connected); ++i)
    {
        if (events.m_Connected[i] != test.m_Events.m_Connected[i] || events.m_Disconnected[i] != test.m_Events.m_Disconnected[i])
        {
            return false;
        }

        if ((dmPlatform::GetWin32JoystickPacket(i) != 0) != ((used & (1U << i)) != 0))
        {
            return false;
        }
    }

    return true;
}

static void CheckDelayedModelInformation(Win32JoystickDiscovery& test, bool grouped)
{
    const unsigned permutations = 24;
    const DWORD products[] = { MAKELONG(0x045e, 0x028e), MAKELONG(0x045e, 0x02fd), MAKELONG(0x045e, 0x028e) };
    const wchar_t* paths[] = { L"HID#PAD#A", L"HID#PAD#B", L"HID#PAD#C" };
    const wchar_t* filters[] = { L"HID#PAD&IG_00#A", L"HID#PAD&IG_00#B", L"HID#PAD&IG_00#C" };
    for (unsigned order = 0; order < permutations * 2 * 2 * 8; ++order)
    {
        if (order)
        {
            test.TearDown();
            test.SetUp();
        }

        unsigned users[] = { 0, 1, 2, 3 };
        Permute(users, DM_ARRAY_SIZE(users), order % permutations);
        const bool reversed = (order / permutations) & 1;
        const bool arrival = (order / (permutations * 2)) & 1;
        const unsigned identities = order / (permutations * 4);
        g_Mock.m_ReverseDirectOrder = reversed;
        memset(g_Mock.m_XInputProduct, 0, sizeof(g_Mock.m_XInputProduct));
        for (unsigned i = 0; i < DM_ARRAY_SIZE(products); ++i)
        {
            g_Mock.m_DirectProducts[i] = products[i];
            g_Mock.m_DirectPaths[i] = paths[i];
            g_Mock.m_XInputProduct[users[i]] = (identities & (1U << i)) ? HIWORD(products[i]) : 0;
        }

        g_Mock.m_Connected[users[0]] = true;
        if (!grouped)
        {
            g_Mock.m_DirectPaths[0] = filters[0];
        }

        DWORD now = OpenPlayers(test, grouped ? 1 : 2);
        PollDiscovery(now, 3);
        g_Mock.m_DirectDeviceCount = DM_ARRAY_SIZE(products);
        if (grouped)
        {
            g_Mock.m_DirectPaths[0] = filters[0];
            g_Mock.m_DirectPaths[2] = filters[2];
            g_Mock.m_Connected[users[1]] = true;
        }
        else
        {
            g_Mock.m_DirectPaths[1] = filters[1];
        }

        if (arrival)
        {
            test.NotifyArrival();
            dmPlatform::Win32PollJoysticks(true, ++now);
        }
        else
        {
            test.Rescan(now);
        }

        PollDiscovery(now, grouped ? 3 : 1);
        for (unsigned i = 0; i < DM_ARRAY_SIZE(products); ++i)
        {
            g_Mock.m_DirectPaths[i] = filters[i];
            g_Mock.m_Connected[users[i]] = true;
        }

        test.Rescan(now);
        PollDiscovery(now, 6);
        unsigned connected = 0;
        for (unsigned slot = 0; slot < DM_ARRAY_SIZE(test.m_Events.m_Connected); ++slot)
        {
            connected += dmPlatform::GetWin32JoystickPacket(slot) != 0;
        }

        const bool valid = StablePlayers(test, now, users, DM_ARRAY_SIZE(products));
        if (!valid || connected != DM_ARRAY_SIZE(products))
        {
            printf("Delayed model information group %u, order %u, IDs %u, arrival %u\n", grouped, order, identities, arrival);
        }

        EXPECT_EQ(DM_ARRAY_SIZE(products), connected);
        EXPECT_TRUE(valid);
    }
}

// An established anonymous user must not acquire the model of a later filter belonging to another player.
TEST_F(Win32JoystickDiscovery, DelayedModelArrival)
{
    CheckDelayedModelInformation(*this, false);
}

// Local group coverage cannot permanently claim an anonymous user still serving another model.
TEST_F(Win32JoystickDiscovery, DelayedModelGroup)
{
    CheckDelayedModelInformation(*this, true);
}

static void CheckMixedAliasRecovery(Win32JoystickDiscovery& test, bool pathless)
{
    const unsigned pairs = XUSER_MAX_COUNT * (XUSER_MAX_COUNT - 1);
    for (unsigned order = 0; order < pairs * 2 * 4 * 4 * 2 * 2; ++order)
    {
        if (order)
        {
            test.TearDown();
            test.SetUp();
        }

        unsigned users[] = { 0, 1, 2, 3 };
        Permute(users, DM_ARRAY_SIZE(users), order % pairs);
        const bool reversed = (order / pairs) & 1;
        const unsigned identities = (order / (pairs * 2)) % 4;
        const unsigned lost = (order / (pairs * 8)) % 4;
        const bool shared_model = (order / (pairs * 32)) & 1;
        const bool arrival = (order / (pairs * 64)) & 1;
        const unsigned players[] = { users[0], users[2], users[1] };
        g_Mock.m_ReverseDirectOrder = reversed;
        g_Mock.m_ExtendedAvailable = identities != 0;
        memset(g_Mock.m_XInputProduct, 0, sizeof(g_Mock.m_XInputProduct));
        g_Mock.m_XInputProduct[users[0]] = (identities & 1) ? 0x02fd : 0;
        g_Mock.m_XInputProduct[users[1]] = (identities & 2) ? 0x028e : 0;
        g_Mock.m_DirectProducts[0] = MAKELONG(0x045e, 0x02fd);
        g_Mock.m_DirectProducts[1] = shared_model ? MAKELONG(0x045e, 0x028e) : MAKELONG(0x054c, 0x0ce6);
        g_Mock.m_DirectProducts[2] = MAKELONG(0x045e, 0x028e);
        g_Mock.m_DirectPaths[0] = L"HID#PAD#A";
        g_Mock.m_DirectPaths[1] = L"HID#PAD#B";
        g_Mock.m_DirectPaths[2] = L"HID#PAD&IG_00#C";
        g_Mock.m_DirectPathResult = pathless ? DIERR_UNSUPPORTED : DI_OK;
        DWORD now = OpenPlayers(test, 2);
        PollDiscovery(now, 3);
        const unsigned neighbor = reversed ? 0 : 1;
        const GamepadEvents events = test.m_Events;
        g_Mock.m_XInputHidPath = g_Mock.m_DirectPaths[0];
        g_Mock.m_DirectDeviceCount = 3;
        g_Mock.m_LostDevices = (uint16_t)((lost & 1) | ((lost & 2) << 1));
        g_Mock.m_Connected[users[0]] = g_Mock.m_Connected[users[1]] = true;
        if (arrival)
        {
            test.NotifyArrival();
            dmPlatform::Win32PollJoysticks(true, ++now);
        }
        else
        {
            test.Rescan(now);
        }

        // A mixed pathless model cannot identify which handle is the alias.
        // Keep the readable neighbor while waiting, then resolve the paths
        // before requiring a lost handle to transfer to the correct user.
        if (pathless && shared_model && lost)
        {
            PollDiscovery(now, 10);
            const dmPlatform::Win32JoystickPacket* packet = dmPlatform::GetWin32JoystickPacket(neighbor);
            EXPECT_TRUE(packet && !packet->m_InputLost);
            EXPECT_EQ(events.m_Disconnected[neighbor], test.m_Events.m_Disconnected[neighbor]);
            g_Mock.m_DirectPathResult = DI_OK;
            test.NotifyArrival();
            dmPlatform::Win32PollJoysticks(true, ++now);
        }

        const bool valid = StablePlayers(test, now, players, 3);
        if (!valid)
        {
            printf("Mixed aliases paths %u, order %u, IDs %u, lost %u, shared %u, arrival %u\n",
                   !pathless, order, identities, lost, shared_model, arrival);
        }

        EXPECT_TRUE(valid);
        EXPECT_EQ(events.m_Connected[neighbor], test.m_Events.m_Connected[neighbor]);
        EXPECT_EQ(events.m_Disconnected[neighbor], test.m_Events.m_Disconnected[neighbor]);
    }
}

// A live filter and a new filtered pad must share anonymous users without hiding an ordinary neighbor.
TEST_F(Win32JoystickDiscovery, MixedAliasRecovery)
{
    CheckMixedAliasRecovery(*this, false);
}

// Raw Input's mixed models need the same allocation when DirectInput cannot provide any paths.
TEST_F(Win32JoystickDiscovery, MixedPathlessRecovery)
{
    CheckMixedAliasRecovery(*this, true);
}

// A live pathless player of another model prevents an anonymous reservation becoming a permanent match.
TEST_F(Win32JoystickDiscovery, ProvisionalUserOwnership)
{
    const unsigned pairs = XUSER_MAX_COUNT * (XUSER_MAX_COUNT - 1);
    for (unsigned order = 0; order < pairs * 2 * 2 * 2; ++order)
    {
        if (order)
        {
            TearDown();
            SetUp();
        }

        unsigned users[] = { 0, 1, 2, 3 };
        Permute(users, DM_ARRAY_SIZE(users), order % pairs);
        const bool reversed = (order / pairs) & 1;
        const bool shared_model = (order / (pairs * 2)) & 1;
        const bool arrival = (order / (pairs * 4)) & 1;
        g_Mock.m_ReverseDirectOrder = reversed;
        memset(g_Mock.m_XInputProduct, 0, sizeof(g_Mock.m_XInputProduct));
        g_Mock.m_DirectProducts[0] = MAKELONG(0x045e, 0x02fd);
        g_Mock.m_DirectProducts[2] = shared_model ? MAKELONG(0x045e, 0x028e) : MAKELONG(0x054c, 0x0ce6);
        g_Mock.m_DirectPaths[0] = L"HID#PAD#A";
        g_Mock.m_DirectPaths[1] = L"HID#PAD&IG_00#B";
        g_Mock.m_DirectPaths[2] = L"HID#PAD#C";
        g_Mock.m_PathResults[0] = DIERR_UNSUPPORTED;
        g_Mock.m_Connected[users[0]] = true;
        DWORD now = OpenPlayers(*this, 2);
        PollDiscovery(now, 3);
        g_Mock.m_XInputHidPath = g_Mock.m_DirectPaths[0];
        g_Mock.m_DirectDeviceCount = 3;
        g_Mock.m_XInputProduct[users[1]] = 0x028e;
        g_Mock.m_Connected[users[1]] = true;
        if (arrival)
        {
            NotifyArrival();
            dmPlatform::Win32PollJoysticks(true, ++now);
        }
        else
        {
            Rescan(now);
        }

        const bool valid = StablePlayers(*this, now, users, 3);
        if (!valid)
        {
            printf("Provisional ownership order %u, shared %u, arrival %u\n", order, shared_model, arrival);
        }

        EXPECT_TRUE(valid);
    }
}

static void CheckPersistentMixedHandoff(Win32JoystickDiscovery& test, bool grouped)
{
    const unsigned identities_count = grouped ? 8 : 4;
    const unsigned pairs = XUSER_MAX_COUNT * (XUSER_MAX_COUNT - 1);
    for (unsigned order = 0; order < pairs * 2 * identities_count * 4 * 2; ++order)
    {
        if (order)
        {
            test.TearDown();
            test.SetUp();
        }

        unsigned users[] = { 0, 1, 2, 3 };
        Permute(users, DM_ARRAY_SIZE(users), order % pairs);
        const bool reversed = (order / pairs) & 1;
        const unsigned identities = (order / (pairs * 2)) % identities_count;
        const unsigned lost = (order / (pairs * 2 * identities_count)) % 4;
        const bool arrival = (order / (pairs * 8 * identities_count)) & 1;
        const unsigned players[] = { users[0], users[3], users[1], users[3], users[2] };
        const unsigned count = grouped ? 5 : 4;
        const DWORD products[] = {
            MAKELONG(0x045e, 0x028e), MAKELONG(0x045e, 0x02fd),
            MAKELONG(0x045e, 0x02fd), MAKELONG(0x045e, 0x028e), MAKELONG(0x045e, 0x02fd)
        };
        for (unsigned i = 0; i < DM_ARRAY_SIZE(products); ++i)
        {
            g_Mock.m_DirectProducts[i] = products[i];
        }

        memset(g_Mock.m_XInputProduct, 0, sizeof(g_Mock.m_XInputProduct));
        g_Mock.m_XInputProduct[users[0]] = (identities & 1) ? 0x028e : 0;
        g_Mock.m_XInputProduct[users[1]] = (identities & 2) ? 0x02fd : 0;
        g_Mock.m_XInputProduct[users[2]] = (identities & 4) ? 0x02fd : 0;
        g_Mock.m_DirectPaths[0] = L"HID#PAD#A";
        g_Mock.m_DirectPaths[1] = L"HID#PAD#B";
        g_Mock.m_DirectPaths[2] = L"HID#PAD&IG_00#C";
        g_Mock.m_DirectPaths[3] = L"HID#PAD#D";
        g_Mock.m_DirectPaths[4] = L"HID#PAD&IG_00#E";
        g_Mock.m_ReverseDirectOrder = reversed;
        DWORD now = OpenPlayers(test, 2);
        PollDiscovery(now, 5);
        const unsigned neighbor = reversed ? 0 : 1;
        g_Mock.m_DirectDeviceCount = count;
        g_Mock.m_DirectPaths[0] = L"HID#PAD&IG_00#A";
        g_Mock.m_LostDevices = (uint16_t)((lost & 1) | ((lost & 2) ? (grouped ? 20 : 4) : 0));
        g_Mock.m_Connected[users[0]] = g_Mock.m_Connected[users[1]] = true;
        g_Mock.m_Connected[users[2]] = grouped;
        if (arrival)
        {
            test.NotifyArrival();
            dmPlatform::Win32PollJoysticks(true, ++now);
        }
        else
        {
            test.Rescan(now);
        }

        const bool valid = StablePlayers(test, now, players, count);
        if (!valid)
        {
            printf("Persistent mixed ownership order %u, IDs %u, lost %u, arrival %u\n", order, identities, lost, arrival);
        }

        EXPECT_TRUE(valid);
        EXPECT_EQ(0U, test.m_Events.m_Disconnected[neighbor]);
    }
}

// A unique recovered user keeps its proven model beside same-model ordinary devices.
TEST_F(Win32JoystickDiscovery, PersistentMixedHandoff)
{
    CheckPersistentMixedHandoff(*this, false);
}

// A recovered group keeps its model without guessing an instance for either anonymous user.
TEST_F(Win32JoystickDiscovery, PersistentGroupedHandoff)
{
    CheckPersistentMixedHandoff(*this, true);
}

// A complete separate-interface allocation must survive the following timer-only scan without becoming a lasting guess.
TEST_F(Win32JoystickDiscovery, PathlessSeparateUserAllocation)
{
    const DWORD products[] = {
        MAKELONG(0x045e, 0x028e), MAKELONG(0x045e, 0x028e),
        MAKELONG(0x045e, 0x02fd), MAKELONG(0x045e, 0x02fd)
    };
    const wchar_t* paths[] = { L"HID#PAD#A", L"HID#PAD#B", L"HID#PAD#C", L"HID#PAD#D" };
    const wchar_t* filtered[] = { L"HID#PAD&IG_00#A", L"HID#PAD#B", L"HID#PAD&IG_00#C", L"HID#PAD&IG_00#D" };
    const unsigned permutations = 24;
    for (unsigned order = 0; order < permutations * 2 * 2; ++order)
    {
        if (order)
        {
            TearDown();
            SetUp();
        }

        unsigned users[] = { 0, 1, 2, 3 };
        Permute(users, DM_ARRAY_SIZE(users), order % permutations);
        const bool reversed = (order / permutations) & 1;
        const bool arrival = (order / (permutations * 2)) & 1;
        for (unsigned i = 0; i < DM_ARRAY_SIZE(products); ++i)
        {
            g_Mock.m_DirectProducts[i] = products[i];
            g_Mock.m_DirectPaths[i] = paths[i];
        }

        memset(g_Mock.m_XInputProduct, 0, sizeof(g_Mock.m_XInputProduct));
        g_Mock.m_XInputProduct[users[0]] = 0x028e;
        g_Mock.m_XInputProduct[users[3]] = 0x02fd;
        g_Mock.m_DirectPathResult = DIERR_UNSUPPORTED;
        g_Mock.m_ReverseDirectOrder = reversed;
        DWORD now = OpenPlayers(*this, 2);
        PollDiscovery(now, 5);
        g_Mock.m_DirectDeviceCount = 4;
        for (unsigned i = 0; i < DM_ARRAY_SIZE(products); ++i)
        {
            g_Mock.m_DirectPaths[i] = filtered[i];
            g_Mock.m_Connected[users[i]] = i != 1;
        }

        Rescan(now);
        PollDiscovery(now, 10);
        g_Mock.m_DirectPathResult = DI_OK;
        if (arrival)
        {
            NotifyArrival();
            dmPlatform::Win32PollJoysticks(true, ++now);
        }
        else
        {
            Rescan(now);
        }

        const bool valid = StablePlayers(*this, now, users, DM_ARRAY_SIZE(users));
        if (!valid)
        {
            printf("Separate inventory allocation order %u, reversed %u, arrival %u\n", order, reversed, arrival);
        }

        EXPECT_TRUE(valid);
        EXPECT_EQ(0U, m_Events.m_Disconnected[reversed ? 0 : 1]);
    }
}

// An unavailable hardware ID must not leave the only readable sample behind a lost DirectInput handle.
TEST_F(Win32JoystickDiscovery, WorkingUserBesideDifferentModel)
{
    g_Mock.m_DirectProducts[0] = MAKELONG(0x045e, 0x02fd);
    g_Mock.m_DirectPaths[0] = L"HID#VID_045E&PID_02FD#A";
    g_Mock.m_DirectPaths[1] = L"HID#VID_045E&PID_028E&IG_00#B";
    g_Mock.m_ExtendedAvailable = false;
    g_Mock.m_LostDevices = 1U << 1;
    DWORD now = OpenPlayers(*this, 1);
    PollDiscovery(now, 5);
    g_Mock.m_DirectDeviceCount = 2;
    g_Mock.m_Connected[1] = true;
    NotifyArrival();
    dmPlatform::Win32PollJoysticks(true, ++now);
    CheckPlayersAfterRescan(*this, now, 2);
    EXPECT_EQ(0U, m_Events.m_Disconnected[0]);
}

// XInput was already serving the players before their Bluetooth filters appeared.
// Remove only the confirmed duplicates, including beside an ordinary HID neighbor.
TEST_F(Win32JoystickDiscovery, LateFiltersOnEstablishedPlayers)
{
    for (unsigned users = 1; users <= 2; ++users)
    {
        if (users > 1)
        {
            TearDown();
            SetUp();
        }

        g_Mock.m_DirectPaths[0] = L"HID#PAD#A";
        g_Mock.m_DirectPaths[1] = L"HID#PAD#B";
        for (unsigned i = 0; i < users; ++i)
        {
            g_Mock.m_Connected[i] = true;
            g_Mock.m_XInputProduct[i] = 0x028e;
        }

        DWORD now = OpenPlayers(*this, 2);
        PollDiscovery(now, 3);
        g_Mock.m_XInputHidPath = g_Mock.m_DirectPaths[0];
        if (users == 2)
        {
            g_Mock.m_DirectPaths[1] = L"HID#PAD&IG_00#B";
        }

        Rescan(now);
        CheckUniquePlayers(*this, now, 2);
        for (unsigned i = 0; i < users; ++i)
        {
            EXPECT_EQ(0U, m_Events.m_Disconnected[i]);
            EXPECT_EQ(1U, m_Events.m_Disconnected[users + i]);
        }

        if (users == 1)
        {
            EXPECT_EQ(0U, m_Events.m_Disconnected[2]);
        }
    }
}

// A pathless A can own the first anonymous user even when only B has a readable filter.
TEST_F(Win32JoystickDiscovery, PathlessUserBeforeNeighbor)
{
    for (unsigned ids = 0; ids < 4; ++ids)
    {
        if (ids)
        {
            TearDown();
            SetUp();
        }

        g_Mock.m_PathResults[0] = DIERR_UNSUPPORTED;
        DWORD now = OpenPlayers(*this, 1);
        PollDiscovery(now, 3);
        g_Mock.m_DirectDeviceCount = 2;
        g_Mock.m_DirectPaths[1] = L"HID#PAD&IG_00#B";
        g_Mock.m_XInputProduct[0] = (ids & 1) ? 0x028e : 0;
        g_Mock.m_Connected[0] = true;
        Rescan(now);
        PollDiscovery(now, 3);

        g_Mock.m_DirectPaths[0] = L"HID#PAD&IG_00#A";
        g_Mock.m_XInputProduct[1] = (ids & 2) ? 0x028e : 0;
        g_Mock.m_Connected[1] = true;
        Rescan(now);
        CheckUniquePlayers(*this, now, 2);
    }
}

// After B leaves, its old filtered interface must not reserve a second slot for pathless A.
TEST_F(Win32JoystickDiscovery, PathlessPlayerAfterPeerRemoval)
{
    const unsigned assignments = XUSER_MAX_COUNT * (XUSER_MAX_COUNT - 1);
    for (unsigned order = 0; order < 2 * 4 * assignments; ++order)
    {
        if (order)
        {
            TearDown();
            SetUp();
        }

        unsigned users[] = { 0, 1, 2, 3 };
        Permute(users, DM_ARRAY_SIZE(users), order % assignments);
        const unsigned ids = order / (2 * assignments);
        g_Mock.m_ReverseDirectOrder = (order / assignments) & 1;
        g_Mock.m_PathResults[0] = DIERR_UNSUPPORTED;
        g_Mock.m_DirectPaths[0] = L"HID#PAD#A";
        g_Mock.m_DirectPaths[1] = L"HID#PAD&IG_00#B";
        g_Mock.m_XInputProduct[users[0]] = (ids & 1) ? 0x028e : 0;
        g_Mock.m_XInputProduct[users[1]] = (ids & 2) ? 0x028e : 0;
        DWORD now = OpenPlayers(*this, 2);
        PollDiscovery(now, 4);

        g_Mock.m_DirectPaths[0] = L"HID#PAD&IG_00#A";
        g_Mock.m_Connected[users[0]] = g_Mock.m_Connected[users[1]] = true;
        Rescan(now);
        CheckUniquePlayers(*this, now, users, 2);

        g_Mock.m_DirectDeviceCount = 1;
        g_Mock.m_Connected[users[1]] = false;
        g_Mock.m_LostDevices = 1U << 1;
        Rescan(now);
        CheckUniquePlayers(*this, now, users, 1);
        EXPECT_TRUE(dmPlatform::GetWin32JoystickPacket(0));
        EXPECT_FALSE(dmPlatform::GetWin32JoystickPacket(1));
    }
}

// A Raw Input filter for A can arrive with B's user. Neither that user nor the later pair identifies a player.
TEST_F(Win32JoystickDiscovery, PathlessFilterBesideUnmarkedPlayers)
{
    const unsigned players[] = { 0, 1, 2 };
    g_Mock.m_DirectPaths[0] = L"HID#PAD&IG_00#A";
    g_Mock.m_PathResults[0] = DIERR_UNSUPPORTED;
    g_Mock.m_DirectPaths[1] = L"HID#PAD#B";
    g_Mock.m_DirectPaths[2] = L"HID#PAD#C";
    g_Mock.m_Connected[1] = true;
    g_Mock.m_XInputProduct[0] = g_Mock.m_XInputProduct[1] = 0x028e;
    DWORD now = OpenPlayers(*this, 3);
    CheckPlayerSlots(now, players, players, DM_ARRAY_SIZE(players));

    g_Mock.m_DirectPaths[1] = L"HID#PAD&IG_00#B";
    g_Mock.m_Connected[0] = true;
    Rescan(now);
    CheckPlayersAfterRescan(*this, now, 3);
    for (unsigned i = 0; i < DM_ARRAY_SIZE(players); ++i)
    {
        EXPECT_EQ(0U, m_Events.m_Disconnected[i]);
    }
}

// A deferred interface that opens on DirectInput must not count against its own XInput replacement.
TEST_F(Win32JoystickDiscovery, LostDeferredAliasBesidePathlessPad)
{
    for (unsigned delayed = 0; delayed < 2; ++delayed)
    {
        if (delayed)
        {
            TearDown();
            SetUp();
        }

        g_Mock.m_DirectProducts[0] = MAKELONG(0x045e, 0x02fd);
        DWORD now = OpenPlayers(*this, 1);
        PollDiscovery(now, 4);
        g_Mock.m_DirectDeviceCount = 3;
        g_Mock.m_DirectPaths[1] = L"HID#PAD&IG_00#B";
        g_Mock.m_PathResults[2] = DIERR_UNSUPPORTED;
        g_Mock.m_Connected[1] = true;
        g_Mock.m_LostDevices = delayed ? 0 : 1U << 1;
        Rescan(now);
        PollDiscovery(now, 3);
        g_Mock.m_LostDevices = 1U << 1;
        PollDiscovery(now, 2);
        const dmPlatform::Win32JoystickPacket* pad = dmPlatform::GetWin32JoystickPacket(1);
        EXPECT_TRUE(pad && pad->m_IsXInput && !pad->m_InputLost);
        CheckPlayersAfterRescan(*this, now, 3);
        EXPECT_EQ(0U, m_Events.m_Disconnected[0]);
        EXPECT_EQ(0U, m_Events.m_Disconnected[2]);
    }
}

// With two ordinary HID paths, the anonymous user can belong to A or to B pending its filter.
// Both arrangements must keep three playable slots even if DirectInput shares the trigger axis.
TEST_F(Win32JoystickDiscovery, AnonymousUserBesideTwoHidDevices)
{
    g_Mock.m_ExtendedAvailable = false;
    g_Mock.m_DirectPaths[0] = L"HID#PAD&IG_00#A";
    g_Mock.m_DirectPaths[1] = L"HID#PAD#B";
    g_Mock.m_DirectPaths[2] = L"HID#PAD#C";
    g_Mock.m_DirectProducts[1] = MAKELONG(0x1234, 0x5692);
    g_Mock.m_DirectProducts[2] = MAKELONG(0x1234, 0x5693);
    g_Mock.m_Connected[0] = true;
    DWORD now = OpenPlayers(*this, 3);
    const unsigned first[] = { 0, 1, 2 };
    const unsigned second[] = { 1, 0, 2 };
    CheckSettledPlayers(*this, now, first, DM_ARRAY_SIZE(first));
    CheckSettledPlayers(*this, now, second, DM_ARRAY_SIZE(second));
    EXPECT_EQ(0U, m_Events.m_Connected[3]);
}

// A filter can arrive with a different player's first sample. Test both startup
// and hotplug, including a pathless neighbor that only Raw Input can classify.
TEST_F(Win32JoystickDiscovery, CrossedUsersAndFilters)
{
    const wchar_t* paths[] = { L"HID#PAD&IG_00#A", L"HID#PAD&IG_00#B", L"HID#PAD&IG_00#C" };
    enum Arrival
    {
        STARTUP_PAIR,
        STARTUP_TRIO,
        PATHLESS_NEIGHBOR,
        ORDINARY_NEIGHBOR,
        ARRIVAL_COUNT,
    };

    for (unsigned i = 0; i < ARRIVAL_COUNT * 4 * 8 * 2; ++i)
    {
        if (i)
        {
            TearDown();
            SetUp();
        }

        const Arrival arrival = (Arrival)((i / (4 * 8)) % ARRIVAL_COUNT);
        const bool repeat = i >= ARRIVAL_COUNT * 4 * 8;
        const unsigned models = ((i / 8) % 4) << 1;
        const unsigned ids = i % 8;
        for (unsigned j = 0; j < DM_ARRAY_SIZE(paths); ++j)
        {
            const WORD product = (models & (1U << j)) ? 0x02fd : 0x028e;
            g_Mock.m_DirectProducts[j] = MAKELONG(0x045e, product);
            g_Mock.m_XInputProduct[j] = (ids & (1U << j)) ? product : 0;
        }

        const bool hotplug = arrival == PATHLESS_NEIGHBOR;
        if (hotplug)
        {
            g_Mock.m_PathResults[1] = DIERR_UNSUPPORTED;
        }
        else
        {
            g_Mock.m_DirectPaths[0] = paths[0];
            g_Mock.m_Connected[1] = true;
        }

        DWORD now = OpenPlayers(*this, hotplug ? 1 : (arrival == STARTUP_TRIO ? 3 : 2));
        PollDiscovery(now, 3);
        if (repeat)
        {
            // The same ordinary handle is now live instead of newly prepared.
            Rescan(now);
        }

        g_Mock.m_DirectDeviceCount = DM_ARRAY_SIZE(paths);
        if (hotplug)
        {
            g_Mock.m_DirectPaths[0] = paths[0];
            g_Mock.m_DirectPaths[2] = paths[2];
            g_Mock.m_Connected[2] = true;
            Rescan(now);
            PollDiscovery(now, 3);
        }

        const unsigned filtered = arrival == ORDINARY_NEIGHBOR ? 2 : DM_ARRAY_SIZE(paths);
        for (unsigned j = 0; j < filtered; ++j)
        {
            g_Mock.m_DirectPaths[j] = paths[j];
            g_Mock.m_Connected[j] = true;
        }

        Rescan(now);
        CheckUniquePlayers(*this, now, DM_ARRAY_SIZE(paths));
    }
}

// Two live DirectInput pads resolve beside two established users, one established
// user and a new model, or a pair of newcomers. Exercise all hardware ID subsets.
TEST_F(Win32JoystickDiscovery, FourPlayersWithPartialIdentities)
{
    const wchar_t* paths[] = { L"HID#PAD&IG_00#A", L"HID#PAD&IG_00#B", L"HID#PAD&IG_00#C", L"HID#PAD&IG_00#D" };
    for (unsigned i = 0; i < 3 * 16; ++i)
    {
        if (i)
        {
            TearDown();
            SetUp();
        }

        const unsigned established = i / 16;
        const unsigned initial = established + 2;
        const unsigned ids = i % 16;
        for (unsigned j = 0; j < XUSER_MAX_COUNT; ++j)
        {
            const WORD product = j < initial ? 0x028e : 0x02dd;
            g_Mock.m_DirectProducts[j] = MAKELONG(0x045e, product);
            g_Mock.m_XInputProduct[j] = (ids & (1U << j)) ? product : 0;
            if (j < established)
            {
                g_Mock.m_DirectPaths[j] = paths[j];
                g_Mock.m_Connected[j] = true;
            }
        }

        DWORD now = OpenPlayers(*this, initial);
        PollDiscovery(now, 3);
        g_Mock.m_DirectDeviceCount = XUSER_MAX_COUNT;
        for (unsigned j = established; j < XUSER_MAX_COUNT; ++j)
        {
            g_Mock.m_DirectPaths[j] = paths[j];
            g_Mock.m_Connected[j] = true;
        }

        Rescan(now);
        CheckUniquePlayers(*this, now, XUSER_MAX_COUNT);
        EXPECT_EQ(0U, m_Events.m_Connected[XUSER_MAX_COUNT]);
        for (unsigned j = 0; j < established; ++j)
        {
            EXPECT_EQ(0U, m_Events.m_Disconnected[j]);
        }
    }
}

// B identifies itself while A's user is waiting for its own DirectInput filter.
TEST_F(Win32JoystickDiscovery, DeferredUserBeforeSecondFilter)
{
    DWORD now = OpenPlayers(*this, 2);
    g_Mock.m_DirectPaths[1] = L"HID#PAD&IG_00#B";
    g_Mock.m_Connected[0] = g_Mock.m_Connected[1] = true;
    Rescan(now);
    g_Mock.m_XInputProduct[1] = 0x028e;
    PollDiscovery(now, 1);
    g_Mock.m_DirectPaths[0] = L"HID#PAD&IG_00#A";
    Rescan(now);
    CheckPlayersAfterRescan(*this, now, 2);
}

// A has already switched drivers. Its interface must stay reserved for every combination of user IDs.
TEST_F(Win32JoystickDiscovery, MatchedUserBesideLatePair)
{
    for (unsigned ids = 0; ids < 8; ++ids)
    {
        if (ids)
        {
            TearDown();
            SetUp();
        }

        g_Mock.m_ExtendedAvailable = ids != 0;
        DWORD now = OpenPlayers(*this, 1);
        for (unsigned i = 0; i < 3; ++i)
        {
            g_Mock.m_XInputProduct[i] = (ids & (1U << i)) ? 0x028e : 0;
        }

        g_Mock.m_DirectPaths[0] = L"HID#PAD&IG_00#A";
        g_Mock.m_Connected[0] = true;
        Rescan(now);
        PollDiscovery(now, 3);
        const dmPlatform::Win32JoystickPacket* first = dmPlatform::GetWin32JoystickPacket(0);
        ASSERT_TRUE(first && first->m_IsXInput);

        g_Mock.m_DirectDeviceCount = 3;
        Rescan(now);
        g_Mock.m_DirectPaths[1] = L"HID#PAD&IG_00#B";
        g_Mock.m_DirectPaths[2] = L"HID#PAD&IG_00#C";
        g_Mock.m_Connected[1] = g_Mock.m_Connected[2] = true;
        Rescan(now);
        CheckPlayersAfterRescan(*this, now, 3);
        CheckContinuousPlayer(0);
    }
}

// A user and a filter can arrive together on different controllers. A second model
// must not claim a user that could still belong to the pair waiting for its filter.
TEST_F(Win32JoystickDiscovery, FirstFilterBelongsToAnotherPlayer)
{
    for (unsigned i = 0; i < 16; ++i)
    {
        if (i)
        {
            TearDown();
            SetUp();
        }

        const bool different = i >= 8;
        const WORD product = different ? 0x02dd : 0x028e;
        g_Mock.m_DirectProducts[2] = MAKELONG(0x045e, product);
        DWORD now = OpenPlayers(*this, 3);
        g_Mock.m_XInputProduct[0] = (i & 1) ? 0x028e : 0;
        g_Mock.m_XInputProduct[1] = (i & 2) ? 0x028e : 0;
        g_Mock.m_XInputProduct[2] = (i & 4) ? product : 0;
        if (different)
        {
            g_Mock.m_DirectPaths[0] = L"HID#PAD&IG_00#A";
            g_Mock.m_DirectPaths[2] = L"HID#PAD&IG_00#C";
            g_Mock.m_Connected[1] = true;
        }
        else
        {
            g_Mock.m_DirectPaths[1] = L"HID#PAD&IG_00#B";
        }

        g_Mock.m_Connected[0] = true;
        Rescan(now);
        PollDiscovery(now, 1);
        g_Mock.m_DirectPaths[0] = L"HID#PAD&IG_00#A";
        g_Mock.m_DirectPaths[1] = L"HID#PAD&IG_00#B";
        g_Mock.m_DirectPaths[2] = L"HID#PAD&IG_00#C";
        g_Mock.m_Connected[1] = g_Mock.m_Connected[2] = true;
        Rescan(now);
        CheckPlayersAfterRescan(*this, now, 3);
    }
}

// A different model can join a pair whose users cannot be distinguished by hardware ID.
TEST_F(Win32JoystickDiscovery, NewModelBesideAnonymousPair)
{
    // A device can keep its instance GUID even if its path query is unsupported.
    for (unsigned i = 0; i < 32; ++i)
    {
        if (i)
        {
            TearDown();
            SetUp();
        }

        const unsigned ids = i % 8;
        g_Mock.m_ExtendedAvailable = ids != 0;
        g_Mock.m_PathResults[1] = (i & 8) ? DIERR_UNSUPPORTED : DI_OK;
        g_Mock.m_PathResults[2] = (i & 16) ? DIERR_UNSUPPORTED : DI_OK;
        DWORD now = OpenPlayers(*this, 2);
        g_Mock.m_DirectDeviceCount = 3;
        g_Mock.m_DirectProducts[2] = MAKELONG(0x045e, 0x02dd);
        g_Mock.m_DirectPaths[0] = L"HID#PAD&IG_00#A";
        g_Mock.m_DirectPaths[1] = L"HID#PAD&IG_00#B";
        g_Mock.m_DirectPaths[2] = L"HID#PAD&IG_00#C";
        g_Mock.m_XInputProduct[0] = (ids & 1) ? 0x028e : 0;
        g_Mock.m_XInputProduct[1] = (ids & 2) ? 0x028e : 0;
        g_Mock.m_XInputProduct[2] = (ids & 4) ? 0x02dd : 0;
        g_Mock.m_Connected[0] = g_Mock.m_Connected[1] = g_Mock.m_Connected[2] = true;
        Rescan(now);
        CheckPlayersAfterRescan(*this, now, 3);
    }
}

// Raw Input can confirm a second alias before DirectInput can read its path.
// A is already on XInput without a hardware ID, and only B supplies one.
TEST_F(Win32JoystickDiscovery, PathlessPlayerBesideAnonymousUser)
{
    g_Mock.m_DirectPaths[0] = L"HID#PAD&IG_00#A";
    g_Mock.m_Connected[0] = true;
    g_Mock.m_PathResults[1] = DIERR_UNSUPPORTED;
    DWORD now = OpenPlayers(*this, 2);
    PollDiscovery(now, 3);

    g_Mock.m_DirectPaths[1] = L"HID#PAD&IG_00#B";
    g_Mock.m_Connected[1] = true;
    g_Mock.m_XInputProduct[1] = 0x028e;
    Rescan(now);
    CheckPlayersAfterRescan(*this, now, 2);
    EXPECT_EQ(0U, m_Events.m_Disconnected[0]);
}

// Only D is new. The enumeration order of A and D must not choose which interface to open.
TEST_F(Win32JoystickDiscovery, NewPlayerBesideEstablishedUserAndPair)
{
    for (unsigned i = 0; i < 32; ++i)
    {
        if (i)
        {
            TearDown();
            SetUp();
        }

        const unsigned ids = i / 2;
        g_Mock.m_DirectPaths[0] = L"HID#PAD&IG_00#A";
        g_Mock.m_XInputProduct[0] = (ids & 1) ? 0x028e : 0;
        g_Mock.m_Connected[0] = true;
        DWORD now = OpenPlayers(*this, 3);
        PollDiscovery(now, 3);
        g_Mock.m_ReverseDirectOrder = (i & 1) != 0;
        g_Mock.m_DirectDeviceCount = 4;
        g_Mock.m_DirectPaths[1] = L"HID#PAD&IG_00#B";
        g_Mock.m_DirectPaths[2] = L"HID#PAD&IG_00#C";
        g_Mock.m_DirectPaths[3] = L"HID#PAD&IG_00#D";
        for (unsigned user = 1; user < XUSER_MAX_COUNT; ++user)
        {
            g_Mock.m_XInputProduct[user] = (ids & (1U << user)) ? 0x028e : 0;
            g_Mock.m_Connected[user] = true;
        }

        Rescan(now);
        CheckPlayersAfterRescan(*this, now, 4);
        EXPECT_EQ(0U, m_Events.m_Disconnected[0]);
    }
}

// One new pad exposes its interface with the existing pads. Any of the XInput users may be late.
void Win32JoystickDiscovery::CheckNewPlayer(unsigned count)
{
    const unsigned slots[] = { 0, 1, 2 };
    unsigned assignments = 1;
    for (unsigned i = 0; i < count; ++i)
    {
        assignments *= XUSER_MAX_COUNT - i;
    }

    for (unsigned i = 0; i < 2 * (count + 1) * assignments; ++i)
    {
        if (i)
        {
            TearDown();
            SetUp();
        }

        unsigned users[] = { 0, 1, 2, 3 };
        Permute(users, DM_ARRAY_SIZE(users), i % assignments);
        const unsigned late = i / assignments % (count + 1);
        g_Mock.m_DirectLayout = MOCK_DIRECT_XBOX;
        g_Mock.m_DirectButtonCount = 3;
        g_Mock.m_DirectDeviceCount = count - 1;
        g_Mock.m_DirectStates[0].rgbButtons[0] = 0;
        Open();
        DWORD now = GetTickCount();
        PollDiscovery(now, 5);

        g_Mock.m_DirectDeviceCount = count;
        g_Mock.m_DirectPaths[0] = L"HID#VID_045E&PID_028E&IG_00#A";
        g_Mock.m_DirectPaths[1] = L"HID#VID_045E&PID_028E&IG_00#B";
        g_Mock.m_DirectPaths[2] = L"HID#VID_045E&PID_028E&IG_00#C";
        for (unsigned j = 0; j < count; ++j)
        {
            g_Mock.m_XInputProduct[users[j]] = 0x028e;
            g_Mock.m_Connected[users[j]] = j != late;
        }

        if (i < assignments * (count + 1))
        {
            Rescan(now);
        }
        else
        {
            PollDiscovery(now, 1);
        }

        if (late < count)
        {
            g_Mock.m_Connected[users[late]] = true;
        }

        PollDiscovery(now, 5);
        CheckPlayerSlots(now, users, slots, count);
        for (unsigned slot = 0; slot < count; ++slot)
        {
            EXPECT_EQ(1U, m_Events.m_Connected[slot]);
            EXPECT_EQ(0U, m_Events.m_Disconnected[slot]);
        }

        EXPECT_EQ(0U, m_Events.m_Connected[count]);
    }
}

// A second controller must not take over the first player's slot by getting a lower user number.
TEST_F(Win32JoystickDiscovery, SecondPlayerWithLateUser)
{
    CheckNewPlayer(2);
}

// Two available users need not belong to the two controllers that were already connected.
TEST_F(Win32JoystickDiscovery, ThirdPlayerWithLateUser)
{
    CheckNewPlayer(3);
}

// Missing hardware IDs must not displace an established XInput player when other filters appear.
TEST_F(Win32JoystickDiscovery, EstablishedUserWithoutHardwareId)
{
    const unsigned slots[][3] = { { 1, 2, 0 }, { 0, 1, 2 } };
    const unsigned users[] = { 0, 1, 2 };
    // A and B have the same model, different models, or share C's model.
    const WORD products[][2] = { { 0x028e, 0x02fd }, { 0x02d1, 0x02fd }, { 0x028e, 0x028e } };
    for (unsigned i = 0; i < 8 * DM_ARRAY_SIZE(products); ++i)
    {
        if (i)
        {
            TearDown();
            SetUp();
        }

        const bool hotplug = (i & 1) != 0;
        const bool identify = (i & 2) != 0;
        const bool staggered = (i & 4) != 0;
        const unsigned* expected = slots[hotplug];
        const WORD* product = products[i / 8];
        g_Mock.m_ExtendedAvailable = identify;
        g_Mock.m_DirectLayout = MOCK_DIRECT_XBOX;
        g_Mock.m_DirectButtonCount = 3;
        g_Mock.m_DirectDeviceCount = hotplug ? 2 : 3;
        g_Mock.m_DirectStates[0].rgbButtons[0] = 0;
        g_Mock.m_DirectProducts[1] = MAKELONG(0x045e, product[0]);
        g_Mock.m_DirectProducts[2] = MAKELONG(0x045e, product[1]);
        g_Mock.m_DirectPaths[2] = L"HID#PAD&IG_00#C";
        g_Mock.m_Connected[2] = !hotplug;
        g_Mock.m_XInputProduct[2] = 0;
        Open();
        DWORD now = GetTickCount();
        if (hotplug)
        {
            g_Mock.m_DirectDeviceCount = 3;
            g_Mock.m_Connected[2] = true;
            Rescan(now);
        }

        PollDiscovery(now, 5);
        EXPECT_EQ(1U, m_Events.m_Connected[expected[2]]);

        g_Mock.m_DirectPaths[0] = L"HID#PAD&IG_00#A";
        if (staggered)
        {
            Rescan(now);
            EXPECT_EQ(0U, m_Events.m_Disconnected[expected[0]]);
        }

        g_Mock.m_DirectPaths[1] = L"HID#PAD&IG_00#B";
        Rescan(now);
        EXPECT_EQ(0U, m_Events.m_Disconnected[expected[2]]);
        g_Mock.m_XInputProduct[0] = 0x028e;
        g_Mock.m_XInputProduct[1] = product[0];
        g_Mock.m_Connected[0] = true;
        PollDiscovery(now, 1);
        g_Mock.m_Connected[1] = true;
        Rescan(now);
        PollDiscovery(now, 5);
        CheckPlayerSlots(now, users, expected, DM_ARRAY_SIZE(users));
        EXPECT_EQ(1U, m_Events.m_Connected[expected[2]]);
        EXPECT_EQ(0U, m_Events.m_Disconnected[expected[2]]);
        EXPECT_EQ(0U, m_Events.m_Connected[3]);
    }
}

// A disconnected user can leave a lower free slot before a different player switches from DirectInput.
TEST_F(Win32JoystickDiscovery, HandoffBesideFreeSlot)
{
    g_Mock.m_DirectLayout = MOCK_DIRECT_XBOX;
    g_Mock.m_Connected[1] = true;
    g_Mock.m_XInputProduct[1] = 0x02fd;
    g_Mock.m_State[1].Gamepad.wButtons = XINPUT_GAMEPAD_B;
    Open();
    DWORD now = GetTickCount();
    g_Mock.m_Connected[1] = false;
    PollDiscovery(now, 1);
    g_Mock.m_DirectPaths[0] = L"HID#VID_045E&PID_028E&IG_00#A";
    g_Mock.m_Connected[3] = true;
    g_Mock.m_State[3].Gamepad.wButtons = XINPUT_GAMEPAD_A;
    Rescan(now);
    EXPECT_FALSE(dmPlatform::GetWin32JoystickPacket(0));
    const dmPlatform::Win32JoystickPacket* second = dmPlatform::GetWin32JoystickPacket(1);
    EXPECT_TRUE(second && second->m_IsXInput && second->m_Buttons[0]);
    CheckContinuousPlayer(1);
    EXPECT_EQ(1U, m_Events.m_Connected[0]);
}

// A short Raw Input list must not keep a confirmed duplicate of an already active XInput player.
TEST_F(Win32JoystickDiscovery, ActiveAliasWithShortList)
{
    OpenPathlessTrio();
    g_Mock.m_DirectPaths[1] = L"HID#VID_045E&PID_028E#B";
    g_Mock.m_RawDeviceMask = (1U << 0) | (1U << 2);
    g_Mock.m_Connected[3] = true;
    g_Mock.m_State[3].Gamepad.wButtons = XINPUT_GAMEPAD_X;
    DWORD now = GetTickCount();
    PollDiscovery(now, 5);
    g_Mock.m_PathResults[2] = DI_OK;
    PollDiscovery(now, 5);
    const dmPlatform::Win32JoystickPacket* third = dmPlatform::GetWin32JoystickPacket(3);
    EXPECT_TRUE(third && third->m_IsXInput && third->m_Buttons[2]);
    EXPECT_FALSE(dmPlatform::GetWin32JoystickPacket(2));
    EXPECT_EQ(0U, m_Events.m_Disconnected[0]);
    EXPECT_EQ(0U, m_Events.m_Disconnected[1]);
    g_Mock.m_RawDeviceMask = 7;
    PollDiscovery(now, 5);
    EXPECT_EQ(0U, m_Events.m_Disconnected[3]);
}

// A live XUSB path may start working without a corresponding Raw Input collection.
TEST_F(Win32JoystickDiscovery, LateXusbPathBesideOrdinaryPad)
{
    OpenPathlessPair(false);
    const GUID xusb = { 0xec87f1e3, 0xc13b, 0x4100, { 0xb5, 0xf7, 0x8b, 0x84, 0xd5, 0x42, 0x60, 0xcb } };
    g_Mock.m_DirectClasses[1] = xusb;
    g_Mock.m_DirectPaths[1] = L"USB#VID_045E&PID_028E#B";
    g_Mock.m_PathResults[1] = DI_OK;
    g_Mock.m_RawDeviceMask = 1;
    DWORD now = GetTickCount();
    StartLateUser(now);
    const dmPlatform::Win32JoystickPacket* first = dmPlatform::GetWin32JoystickPacket(0);
    const dmPlatform::Win32JoystickPacket* second = dmPlatform::GetWin32JoystickPacket(1);
    EXPECT_TRUE(first && !first->m_IsXInput && first->m_Buttons[0]);
    EXPECT_TRUE(second && second->m_IsXInput && second->m_Buttons[1]);
    EXPECT_EQ(0U, m_Events.m_Disconnected[0]);
    CheckContinuousPlayer(1);
    EXPECT_EQ(0U, m_Events.m_Connected[2]);
}

// An identified XUSB player must remain connected when its Raw Input collection appears before B's.
TEST_F(Win32JoystickDiscovery, LateXusbCollectionWithShortList)
{
    OpenPathlessPair(false);
    g_Mock.m_DirectPaths[1] = L"HID#VID_045E&PID_028E#B";
    g_Mock.m_DirectDeviceCount = 3;
    const GUID xusb = { 0xec87f1e3, 0xc13b, 0x4100, { 0xb5, 0xf7, 0x8b, 0x84, 0xd5, 0x42, 0x60, 0xcb } };
    g_Mock.m_DirectClasses[2] = xusb;
    g_Mock.m_DirectPaths[2] = L"USB#VID_045E&PID_028E#C";
    g_Mock.m_DirectPaths[3] = L"HID#VID_045E&PID_028E&IG_00#C";
    g_Mock.m_RawListEmpty = false;
    g_Mock.m_RawDeviceMask = 1;
    g_Mock.m_Connected[3] = true;
    g_Mock.m_State[3].Gamepad.wButtons = XINPUT_GAMEPAD_X;
    DWORD now = GetTickCount();
    Rescan(now);
    PollDiscovery(now, 5);
    ASSERT_EQ(1U, m_Events.m_Connected[2]);

    g_Mock.m_RawDeviceMask = (1U << 0) | (1U << 3);
    PollDiscovery(now, 5);
    const dmPlatform::Win32JoystickPacket* third = dmPlatform::GetWin32JoystickPacket(2);
    EXPECT_TRUE(third && third->m_IsXInput && third->m_Buttons[2]);
    EXPECT_EQ(0U, m_Events.m_Disconnected[0]);
    EXPECT_EQ(0U, m_Events.m_Disconnected[1]);
    EXPECT_EQ(0U, m_Events.m_Disconnected[2]);
}

// C can already own an identified XInput interface when B's duplicate user appears.
TEST_F(Win32JoystickDiscovery, LateAliasAfterThirdPlayer)
{
    OpenPathlessPair(false);
    g_Mock.m_RawListEmpty = false;
    g_Mock.m_DirectDeviceCount = 3;
    g_Mock.m_DirectPaths[2] = L"HID#VID_045E&PID_028E&IG_00#C";
    g_Mock.m_Connected[1] = true;
    g_Mock.m_XInputProduct[1] = 0x028e;
    g_Mock.m_State[1].Gamepad.wButtons = XINPUT_GAMEPAD_X;
    DWORD now = GetTickCount();
    Rescan(now);
    PollDiscovery(now, 5);
    ASSERT_EQ(1U, m_Events.m_Connected[2]);

    StartLateUser(now);
    const dmPlatform::Win32JoystickPacket* second = dmPlatform::GetWin32JoystickPacket(1);
    EXPECT_TRUE(second && !second->m_IsXInput && second->m_Buttons[1]);
    EXPECT_EQ(0U, m_Events.m_Connected[3]);
    g_Mock.m_PathResults[1] = DI_OK;
    PollDiscovery(now, 5);
    second = dmPlatform::GetWin32JoystickPacket(1);
    const dmPlatform::Win32JoystickPacket* third = dmPlatform::GetWin32JoystickPacket(2);
    EXPECT_TRUE(second && second->m_IsXInput && second->m_Buttons[1]);
    EXPECT_TRUE(third && third->m_IsXInput && third->m_Buttons[2]);
    EXPECT_EQ(0U, m_Events.m_Disconnected[2]);
    EXPECT_EQ(0U, m_Events.m_Connected[3]);
}

// A deferred user can move to a lower index, then another pad can take its old index.
TEST_F(Win32JoystickDiscovery, DeferredUserChangesIndex)
{
    OpenPathlessPair(false);
    DWORD now = GetTickCount();
    StartLateUser(now);
    ASSERT_EQ(0U, m_Events.m_Connected[2]);
    g_Mock.m_XInputProduct[0] = 0x028e;
    g_Mock.m_State[0].Gamepad.wButtons = XINPUT_GAMEPAD_B;
    g_Mock.m_Connected[3] = false;
    g_Mock.m_Connected[0] = true;
    PollDiscovery(now, 5);
    const dmPlatform::Win32JoystickPacket* second = dmPlatform::GetWin32JoystickPacket(1);
    EXPECT_TRUE(second && !second->m_IsXInput && second->m_Buttons[1]);
    EXPECT_EQ(0U, m_Events.m_Connected[2]);

    // Reusing the higher user index for C must leave the deferred player B in place.
    g_Mock.m_DirectDeviceCount = 3;
    g_Mock.m_DirectPaths[2] = L"HID#VID_045E&PID_028E&IG_00#C";
    g_Mock.m_RawDeviceMask = (1U << 0) | (1U << 2);
    g_Mock.m_Connected[3] = true;
    g_Mock.m_State[3].Gamepad.wButtons = XINPUT_GAMEPAD_X;
    Rescan(now);
    PollDiscovery(now, 5);
    const dmPlatform::Win32JoystickPacket* third = dmPlatform::GetWin32JoystickPacket(2);
    EXPECT_TRUE(third && third->m_IsXInput && third->m_Buttons[2]);
    EXPECT_EQ(0U, m_Events.m_Disconnected[1]);
    EXPECT_EQ(0U, m_Events.m_Connected[3]);
}

// A short device list or a failed hardware ID query cannot turn a deferred alias into a new player.
TEST_F(Win32JoystickDiscovery, IncompleteListsDuringLateUser)
{
    OpenPathlessPair(false);
    DWORD now = GetTickCount();
    g_Mock.m_OmittedInstances = 2;
    StartLateUser(now);
    EXPECT_EQ(0U, m_Events.m_Connected[2]);
    g_Mock.m_OmittedInstances = 0;
    Rescan(now);

    g_Mock.m_XInputProduct[3] = 0;
    PollDiscovery(now, 1);
    g_Mock.m_XInputProduct[3] = 0x028e;
    g_Mock.m_RawDeviceMask = 1;
    PollDiscovery(now, 1);
    g_Mock.m_RawListEmpty = true;
    PollDiscovery(now, 1);
    g_Mock.m_RawListEmpty = false;
    g_Mock.m_RawDeviceMask = 0;
    PollDiscovery(now, 5);
    EXPECT_EQ(0U, m_Events.m_Connected[2]);
    EXPECT_EQ(0U, m_Events.m_Disconnected[0]);
    EXPECT_EQ(0U, m_Events.m_Disconnected[1]);
}

// Raw Input can be unavailable when the XInput user is first identified.
TEST_F(Win32JoystickDiscovery, LateMixedInventory)
{
    OpenPathlessPair(false);
    DWORD now = GetTickCount();
    g_Mock.m_RawQueryFailed = true;
    StartLateUser(now);
    g_Mock.m_RawQueryFailed = false;
    g_Mock.m_RawDeviceMask = 1;
    PollDiscovery(now, 1);
    g_Mock.m_RawDeviceMask = 0;
    PollDiscovery(now, 5);
    EXPECT_FALSE(dmPlatform::GetWin32JoystickPacket(2));
    EXPECT_EQ(0U, m_Events.m_Disconnected[0]);
    EXPECT_EQ(0U, m_Events.m_Disconnected[1]);
}

// Raw Input can classify B as DirectInput until its Bluetooth filter finishes loading.
TEST_F(Win32JoystickDiscovery, LateFilterOnPathlessPair)
{
    OpenPathlessPair(false);
    DWORD now = GetTickCount();
    g_Mock.m_DirectPaths[1] = L"HID#VID_045E&PID_028E#B";
    StartLateUser(now);
    g_Mock.m_XInputHidPath = g_Mock.m_DirectPaths[1];
    PollDiscovery(now, 5);
    EXPECT_FALSE(dmPlatform::GetWin32JoystickPacket(2));
    EXPECT_EQ(0U, m_Events.m_Disconnected[0]);
    EXPECT_EQ(0U, m_Events.m_Disconnected[1]);
}

// An unreadable handle in a mixed pathless pair must not cause repeated enumeration while ownership is unknown.
TEST_F(Win32JoystickDiscovery, PathlessPairWithLostInput)
{
    for (unsigned variant = 0; variant < 8; ++variant)
    {
        if (variant)
        {
            TearDown();
            SetUp();
        }

        const bool early = (variant & 1) != 0;
        const bool notify = (variant & 2) != 0;
        const unsigned alias = (variant & 4) ? 1 : 0;
        const unsigned users[] = { alias, 1U - alias };
        g_Mock.m_DirectPaths[0] = L"HID#PAD#A";
        g_Mock.m_DirectPaths[1] = L"HID#PAD#B";
        g_Mock.m_PathResults[0] = g_Mock.m_PathResults[1] = DIERR_UNSUPPORTED;
        g_Mock.m_XInputProduct[0] = 0;
        g_Mock.m_Connected[0] = early;
        DWORD now = OpenPlayers(*this, 2);
        PollDiscovery(now, 4);

        g_Mock.m_DirectPaths[alias] = alias ? L"HID#PAD&IG_00#B" : L"HID#PAD&IG_00#A";
        g_Mock.m_Connected[0] = true;
        if (notify)
        {
            NotifyArrival();
            dmPlatform::Win32PollJoysticks(true, ++now);
        }

        PollDiscovery(now, 5);
        CheckUniquePresses(*this, now, users, 2);

        // B loses input. A must still drive exactly one player even when it owns the XInput user.
        g_Mock.m_LostDevices = 1U << 1;
        PollDiscovery(now, 5);
        const uint32_t scans = g_Mock.m_DirectEnumerations;
        PollDiscovery(now, 100);
        EXPECT_EQ(scans, g_Mock.m_DirectEnumerations);
        CheckUniquePresses(*this, now, users, 1);

        // A readable path can recover B through XInput. An ordinary B needs its DirectInput sample back.
        if (alias == 1)
        {
            g_Mock.m_PathResults[1] = DI_OK;
        }
        else
        {
            g_Mock.m_LostDevices = 0;
        }

        CheckSettledPlayers(*this, now, users, 2);
    }
}

// A, C and D share a model. Raw Input counts one alias, already covered by C's identified user.
// B must recover on its own user without repeatedly enumerating the unchanged group.
TEST_F(Win32JoystickDiscovery, LostAliasBesideCoveredModel)
{
    const unsigned users[] = { 0, 1, 2, 3 };
    for (unsigned reverse = 0; reverse < 2; ++reverse)
    {
        if (reverse)
        {
            TearDown();
            SetUp();
        }

        g_Mock.m_ReverseDirectOrder = reverse != 0;
        g_Mock.m_DirectPaths[0] = L"HID#PAD#A";
        g_Mock.m_DirectPaths[1] = L"HID#PAD&IG_00#B";
        g_Mock.m_DirectPaths[2] = L"HID#PAD&IG_00#C";
        g_Mock.m_DirectPaths[3] = L"HID#PAD#D";
        g_Mock.m_PathResults[0] = g_Mock.m_PathResults[2] = DIERR_UNSUPPORTED;
        g_Mock.m_DirectProducts[1] = MAKELONG(0x045e, 0x02fd);
        DWORD now = OpenPlayers(*this, 1);
        PollDiscovery(now, 5);
        g_Mock.m_DirectDeviceCount = DM_ARRAY_SIZE(users);
        g_Mock.m_XInputProduct[2] = 0x028e;
        g_Mock.m_Connected[1] = g_Mock.m_Connected[2] = true;
        NotifyArrival();
        dmPlatform::Win32PollJoysticks(true, ++now);
        PollDiscovery(now, 8);
        g_Mock.m_LostDevices = 1U << 1;
        PollDiscovery(now, 10);
        const uint32_t scans = g_Mock.m_DirectEnumerations;
        PollDiscovery(now, 100);
        EXPECT_EQ(scans, g_Mock.m_DirectEnumerations);
        CheckUniquePresses(*this, now, users, DM_ARRAY_SIZE(users));
    }
}

// Missing hardware IDs must not publish the same pathless pad twice, even if the lookup never succeeds.
TEST_F(Win32JoystickDiscovery, MixedControllersWithoutIdentity)
{
    for (unsigned i = 0; i < 2 * XUSER_MAX_COUNT; ++i)
    {
        if (i)
        {
            TearDown();
            SetUp();
        }

        const unsigned user = i % XUSER_MAX_COUNT;
        g_Mock.m_ExtendedAvailable = i < XUSER_MAX_COUNT;
        g_Mock.m_XInputProduct[user] = 0;
        OpenPathlessPair(false);
        DWORD now = GetTickCount();
        g_Mock.m_RawListEmpty = false;
        g_Mock.m_Connected[user] = true;
        g_Mock.m_DirectStates[1].rgbButtons[1] = 0;
        PollDiscovery(now, 5);
        const uint32_t scans = g_Mock.m_DirectEnumerations;
        PollDiscovery(now, 100);
        EXPECT_EQ(scans, g_Mock.m_DirectEnumerations);

        g_Mock.m_DirectStates[1].rgbButtons[1] = 0x80;
        g_Mock.m_State[user].Gamepad.wButtons = XINPUT_GAMEPAD_B;
        PollDiscovery(now, 1);
        const dmPlatform::Win32JoystickPacket* second = dmPlatform::GetWin32JoystickPacket(1);
        EXPECT_TRUE(second && second->m_Buttons[1]);
        EXPECT_FALSE(dmPlatform::GetWin32JoystickPacket(2));
        EXPECT_EQ(0U, m_Events.m_Connected[2]);
        EXPECT_EQ(0U, m_Events.m_Disconnected[0]);
        EXPECT_EQ(0U, m_Events.m_Disconnected[1]);

        // Once B's path identifies the only alias, the same user can take over its slot.
        g_Mock.m_PathResults[1] = DI_OK;
        PollDiscovery(now, 2);
        second = dmPlatform::GetWin32JoystickPacket(1);
        EXPECT_TRUE(second && second->m_IsXInput && second->m_Buttons[1]);
        EXPECT_EQ(0U, m_Events.m_Disconnected[0]);
        CheckContinuousPlayer(1);
        EXPECT_EQ(0U, m_Events.m_Connected[2]);
    }
}

// Raw Input can appear after an anonymous user, or alongside a second, unrelated controller.
// Only the duplicate should wait, irrespective of the two XInput user indices.
TEST_F(Win32JoystickDiscovery, MixedControllerInventory)
{
    for (unsigned i = 0; i < 5; ++i)
    {
        if (i)
        {
            TearDown();
            SetUp();
        }

        OpenPathlessPair(false);
        DWORD now = GetTickCount();
        const unsigned user = i % 2 ? 0 : 3;
        const unsigned other = 3 - user;
        g_Mock.m_XInputProduct[user] = i == 0 ? 0 : 0x028e;
        g_Mock.m_Connected[user] = true;
        g_Mock.m_State[user].Gamepad.wButtons = XINPUT_GAMEPAD_B;
        if (i == 0)
        {
            PollDiscovery(now, 5);
        }
        else
        {
            g_Mock.m_XInputProduct[other] = 0;
            g_Mock.m_Connected[other] = true;
            g_Mock.m_State[other].Gamepad.wButtons = XINPUT_GAMEPAD_X;
            if (i >= 3)
            {
                // The unrelated user can appear before B and temporarily look like the alias.
                g_Mock.m_Connected[user] = false;
                g_Mock.m_DirectDeviceCount = 3;
                g_Mock.m_DirectProducts[2] = MAKELONG(0x045e, 0x02fd);
                g_Mock.m_DirectPaths[2] = L"HID#VID_045E&PID_02FD&IG_00#C";
                g_Mock.m_RawListEmpty = false;
                Rescan(now);
                PollDiscovery(now, 5);
                g_Mock.m_Connected[user] = true;
            }
        }

        g_Mock.m_RawListEmpty = false;
        PollDiscovery(now, 5);
        const dmPlatform::Win32JoystickPacket* second = dmPlatform::GetWin32JoystickPacket(1);
        const dmPlatform::Win32JoystickPacket* third = dmPlatform::GetWin32JoystickPacket(2);
        EXPECT_TRUE(second && second->m_Buttons[1]);
        if (i == 0)
        {
            EXPECT_FALSE(third);
        }
        else
        {
            EXPECT_TRUE(third && third->m_Buttons[2] && !third->m_Buttons[1]);
            g_Mock.m_PathResults[1] = DI_OK;
            PollDiscovery(now, 5);
            second = dmPlatform::GetWin32JoystickPacket(1);
            third = dmPlatform::GetWin32JoystickPacket(2);
            EXPECT_TRUE(second && second->m_IsXInput && second->m_Buttons[1]);
            EXPECT_TRUE(third && third->m_Buttons[2]);
        }

        EXPECT_EQ(0U, m_Events.m_Connected[3]);
        EXPECT_EQ(0U, m_Events.m_Disconnected[0]);
        CheckContinuousPlayer(1);
    }
}

// An initially unidentified user can be recognized as a duplicate when the hardware ID arrives.
TEST_F(Win32JoystickDiscovery, LateIdentityOnMixedControllers)
{
    OpenPathlessPair(false);
    DWORD now = GetTickCount();
    g_Mock.m_XInputProduct[3] = 0;
    StartLateUser(now);
    EXPECT_EQ(0U, m_Events.m_Connected[2]);
    g_Mock.m_XInputProduct[3] = 0x028e;
    PollDiscovery(now, 5);
    EXPECT_EQ(0U, m_Events.m_Connected[2]);
    EXPECT_FALSE(dmPlatform::GetWin32JoystickPacket(2));
    EXPECT_EQ(0U, m_Events.m_Disconnected[0]);
    EXPECT_EQ(0U, m_Events.m_Disconnected[1]);
}

void Win32JoystickDiscovery::CheckXusbRemoval(bool delayed, WORD product, unsigned remaining_user)
{
    OpenPathlessPair(false);
    DWORD now = GetTickCount();
    StartLateUser(now);
    const GUID xusb = { 0xec87f1e3, 0xc13b, 0x4100, { 0xb5, 0xf7, 0x8b, 0x84, 0xd5, 0x42, 0x60, 0xcb } };
    g_Mock.m_RawDeviceMask = 3;
    g_Mock.m_DirectDeviceCount = 3;
    g_Mock.m_DirectClasses[2] = xusb;
    g_Mock.m_Connected[0] = true;
    g_Mock.m_XInputProduct[0] = product;
    g_Mock.m_State[0].Gamepad.wButtons = XINPUT_GAMEPAD_X;
    PollDiscovery(now, 5);
    const dmPlatform::Win32JoystickPacket* third = dmPlatform::GetWin32JoystickPacket(2);
    EXPECT_TRUE(third && third->m_IsXInput && third->m_Buttons[2]);
    EXPECT_EQ(0U, m_Events.m_Connected[3]);

    // XInput can report C's removal before a device change. Its interface cannot be reused for B.
    g_Mock.m_Connected[0] = false;
    g_Mock.m_Connected[3] = false;
    g_Mock.m_Connected[remaining_user] = true;
    g_Mock.m_XInputProduct[remaining_user] = 0x028e;
    g_Mock.m_State[remaining_user].Gamepad.wButtons = XINPUT_GAMEPAD_B;
    if (delayed)
    {
        dmPlatform::Win32PollJoysticks(true, ++now);
        dmPlatform::Win32PollJoysticks(true, ++now);
        EXPECT_FALSE(dmPlatform::GetWin32JoystickPacket(2));
    }

    g_Mock.m_DirectDeviceCount = 2;
    PollDiscovery(now, 1);
    EXPECT_FALSE(dmPlatform::GetWin32JoystickPacket(2));
    Rescan(now);
    PollDiscovery(now, 5);
    EXPECT_EQ(1U, m_Events.m_Connected[2]);
    EXPECT_EQ(1U, m_Events.m_Disconnected[2]);
    const dmPlatform::Win32JoystickPacket* second = dmPlatform::GetWin32JoystickPacket(1);
    EXPECT_TRUE(second && !second->m_IsXInput && second->m_Buttons[1]);
}

// An extra XUSB controller can appear without a new Raw Input collection for this model.
TEST_F(Win32JoystickDiscovery, LateXusbBesideDeferredUser)
{
    CheckXusbRemoval(false, 0x028e, 3);
}

// DirectInput can still list an unplugged XUSB controller after XInput stops reporting its user.
TEST_F(Win32JoystickDiscovery, DelayedXusbRemoval)
{
    CheckXusbRemoval(true, 0x028e, 3);
}

// A deferred player changing its XInput index must not inherit the departing XUSB player's interface.
TEST_F(Win32JoystickDiscovery, UserChangesIndexDuringXusbRemoval)
{
    CheckXusbRemoval(true, 0x028e, 1);
}

// An XUSB device can leave before the extended capabilities query ever identifies it.
TEST_F(Win32JoystickDiscovery, DelayedUnidentifiedXusbRemoval)
{
    CheckXusbRemoval(true, 0, 3);
}

// When C has its own XInput slot, losing B's Raw Input record cannot reassign C's path to B.
TEST_F(Win32JoystickDiscovery, ShortListWithAnotherUser)
{
    OpenPathlessPair(false);
    DWORD now = GetTickCount();
    StartLateUser(now);
    g_Mock.m_DirectDeviceCount = 3;
    g_Mock.m_DirectPaths[2] = L"HID#VID_045E&PID_028E&IG_00#C";
    g_Mock.m_Connected[1] = true;
    g_Mock.m_XInputProduct[1] = 0;
    g_Mock.m_State[1].Gamepad.wButtons = XINPUT_GAMEPAD_X;
    Rescan(now);
    PollDiscovery(now, 5);
    EXPECT_EQ(1U, m_Events.m_Connected[2]);
    // The path can already belong to C before its hardware ID becomes available.
    g_Mock.m_RawDeviceMask = 5;
    PollDiscovery(now, 5);
    EXPECT_EQ(0U, m_Events.m_Connected[3]);
    g_Mock.m_XInputProduct[1] = 0x028e;
    g_Mock.m_RawDeviceMask = 7;
    PollDiscovery(now, 5);
    g_Mock.m_RawDeviceMask = 5;
    PollDiscovery(now, 5);
    const dmPlatform::Win32JoystickPacket* third = dmPlatform::GetWin32JoystickPacket(2);
    EXPECT_TRUE(third && third->m_IsXInput && third->m_Buttons[2]);
    EXPECT_EQ(0U, m_Events.m_Connected[3]);
}

// A confirmed path must not produce an extra player while the Raw Input list is empty, failed or short.
TEST_F(Win32JoystickDiscovery, ConfirmedAliasBeforeRawInput)
{
    for (unsigned i = 0; i < 3; ++i)
    {
        if (i)
        {
            TearDown();
            SetUp();
        }

        OpenPathlessPair(false);
        DWORD now = GetTickCount();
        PollDiscovery(now, 5);
        g_Mock.m_PathResults[1] = DI_OK;
        g_Mock.m_Connected[3] = true;
        g_Mock.m_State[3].Gamepad.wButtons = XINPUT_GAMEPAD_B;
        g_Mock.m_RawListEmpty = i == 0;
        g_Mock.m_RawQueryFailed = i == 1;
        g_Mock.m_RawDeviceMask = 1;
        Rescan(now);
        PollDiscovery(now, 5);
        const dmPlatform::Win32JoystickPacket* second = dmPlatform::GetWin32JoystickPacket(1);
        EXPECT_TRUE(second && second->m_Buttons[1]);
        EXPECT_EQ(0U, m_Events.m_Connected[2]);

        g_Mock.m_RawListEmpty = g_Mock.m_RawQueryFailed = false;
        g_Mock.m_RawDeviceMask = 0;
        PollDiscovery(now, 5);
        second = dmPlatform::GetWin32JoystickPacket(1);
        EXPECT_TRUE(second && second->m_IsXInput && second->m_Buttons[1]);
        EXPECT_EQ(0U, m_Events.m_Disconnected[0]);
        CheckContinuousPlayer(1);
        EXPECT_EQ(0U, m_Events.m_Connected[2]);
    }
}

// A confirmed alias can hand over its player slot even if the Raw Input list then fails.
TEST_F(Win32JoystickDiscovery, LateAliasDuringRawFailure)
{
    OpenPathlessPair(false);
    DWORD now = GetTickCount();
    StartLateUser(now);
    // A lost sample does not free the attached controller's player slot.
    g_Mock.m_DirectRead = DIERR_GENERIC;
    PollDiscovery(now, 1);
    g_Mock.m_DirectRead = DI_OK;
    EXPECT_EQ(0U, m_Events.m_Connected[2]);

    g_Mock.m_PathResults[1] = DI_OK;
    g_Mock.m_RawQueryFailed = true;
    PollDiscovery(now, 1);
    const dmPlatform::Win32JoystickPacket* second = dmPlatform::GetWin32JoystickPacket(1);
    EXPECT_TRUE(second && second->m_IsXInput && second->m_Buttons[1]);
    EXPECT_EQ(0U, m_Events.m_Disconnected[0]);
    CheckContinuousPlayer(1);
    EXPECT_EQ(0U, m_Events.m_Connected[2]);
}

void Win32JoystickDiscovery::CheckLateThirdController(bool partial_list)
{
    OpenPathlessPair(false);
    g_Mock.m_DirectPaths[1] = L"HID#VID_045E&PID_028E#B";
    g_Mock.m_DirectStates[1].rgbButtons[1] = 0;
    g_Mock.m_RawListEmpty = false;
    g_Mock.m_RawDeviceMask = partial_list ? 5 : 7;
    g_Mock.m_DirectPaths[2] = L"HID#VID_045E&PID_028E&IG_00#C";
    g_Mock.m_Connected[3] = true;
    g_Mock.m_State[3].Gamepad.wButtons = XINPUT_GAMEPAD_B;
    DWORD now = GetTickCount();
    PollDiscovery(now, 1);
    if (partial_list)
    {
        // Raw Input omits B. The next DirectInput list identifies C separately.
        EXPECT_EQ(0U, m_Events.m_Connected[2]);
        g_Mock.m_DirectDeviceCount = 3;
        Rescan(now);
        PollDiscovery(now, 5);
    }

    const dmPlatform::Win32JoystickPacket* third = dmPlatform::GetWin32JoystickPacket(2);
    EXPECT_TRUE(third && third->m_IsXInput && third->m_Buttons[1]);
    EXPECT_EQ(1U, m_Events.m_Connected[2]);
    EXPECT_EQ(0U, m_Events.m_Disconnected[0]);
    EXPECT_EQ(0U, m_Events.m_Disconnected[1]);
}

// Raw Input accounts for both pathless pads and a third XInput player.
TEST_F(Win32JoystickDiscovery, LateThirdControllerOfSameModel)
{
    CheckLateThirdController(false);
}

// A distinct IG_ path can identify the third player even when Raw Input omits one pad.
TEST_F(Win32JoystickDiscovery, LateThirdControllerWithPartialList)
{
    CheckLateThirdController(true);
}

// An unidentified user can temporarily claim C's path. Once its ID arrives, both players must be available.
TEST_F(Win32JoystickDiscovery, LateThirdControllerWithUnrelatedUser)
{
    OpenPathlessPair(false);
    g_Mock.m_DirectPaths[1] = L"HID#VID_045E&PID_028E#B";
    g_Mock.m_DirectPaths[2] = L"HID#VID_045E&PID_028E&IG_00#C";
    g_Mock.m_RawDeviceMask = (1U << 0) | (1U << 2);
    g_Mock.m_RawListEmpty = false;
    g_Mock.m_Connected[3] = true;
    g_Mock.m_State[3].Gamepad.wButtons = XINPUT_GAMEPAD_X;
    DWORD now = GetTickCount();
    PollDiscovery(now, 1);
    ASSERT_EQ(0U, m_Events.m_Connected[2]);

    g_Mock.m_DirectDeviceCount = 3;
    g_Mock.m_Connected[0] = true;
    g_Mock.m_State[0].Gamepad.wButtons = XINPUT_GAMEPAD_Y;
    g_Mock.m_XInputProduct[0] = 0;
    Rescan(now);
    g_Mock.m_XInputProduct[0] = 0x02fd;
    PollDiscovery(now, 5);
    const dmPlatform::Win32JoystickPacket* other = dmPlatform::GetWin32JoystickPacket(2);
    const dmPlatform::Win32JoystickPacket* third = dmPlatform::GetWin32JoystickPacket(3);
    EXPECT_TRUE(other && other->m_IsXInput && other->m_Buttons[3]);
    EXPECT_TRUE(third && third->m_IsXInput && third->m_Buttons[2]);
    EXPECT_EQ(0U, m_Events.m_Disconnected[0]);
    EXPECT_EQ(0U, m_Events.m_Disconnected[1]);
}

// A controller opened before Raw Input was ready must yield its slot when its same-model neighbor is DirectInput.
TEST_F(Win32JoystickDiscovery, LateMixedInterfacesRetireAlias)
{
    g_Mock.m_DirectLayout = MOCK_DIRECT_XBOX;
    g_Mock.m_DirectButtonCount = 2;
    g_Mock.m_PathResults[0] = DIERR_UNSUPPORTED;
    g_Mock.m_DirectPaths[0] = L"HID#VID_045E&PID_028E&IG_00#A";
    g_Mock.m_RawListEmpty = true;
    Open();
    ASSERT_EQ(1U, m_Events.m_Connected[0]);

    g_Mock.m_RawListEmpty = false;
    g_Mock.m_DirectDeviceCount = 2;
    g_Mock.m_DirectStates[1].rgbButtons[1] = 0x80;
    g_Mock.m_State[3].Gamepad.wButtons = XINPUT_GAMEPAD_A;
    g_Mock.m_Connected[3] = true;
    Rescan(100);
    g_Mock.m_ReverseDirectOrder = true;
    Rescan(200);
    dmPlatform::Win32PollJoysticks(true, 3200);
    const dmPlatform::Win32JoystickPacket* first = dmPlatform::GetWin32JoystickPacket(0);
    const dmPlatform::Win32JoystickPacket* second = dmPlatform::GetWin32JoystickPacket(1);
    ASSERT_TRUE(first && first->m_IsXInput && first->m_Buttons[0]);
    ASSERT_TRUE(second && !second->m_IsXInput && second->m_Buttons[1]);
    CheckContinuousPlayer(0);
    EXPECT_EQ(0U, m_Events.m_Disconnected[1]);
    EXPECT_EQ(0U, m_Events.m_Connected[2]);
}

// A late XInput interface belonging to the other controller must leave the original DirectInput slot intact.
TEST_F(Win32JoystickDiscovery, LateMixedInterfacesKeepNeighbor)
{
    g_Mock.m_DirectLayout = MOCK_DIRECT_XBOX;
    g_Mock.m_PathResults[0] = DIERR_UNSUPPORTED;
    g_Mock.m_RawListEmpty = true;
    Open();
    ASSERT_EQ(1U, m_Events.m_Connected[0]);

    g_Mock.m_RawListEmpty = false;
    g_Mock.m_DirectDeviceCount = 2;
    g_Mock.m_DirectPaths[1] = L"HID#VID_045E&PID_028E&IG_00#B";
    g_Mock.m_ReverseDirectOrder = true;
    g_Mock.m_Connected[3] = true;
    g_Mock.m_State[3].Gamepad.wButtons = XINPUT_GAMEPAD_B;
    g_Mock.m_FailCreateAttempt = g_Mock.m_CreateAttempts + 1;
    Rescan(100);
    g_Mock.m_RawDeviceMask = 1U << 1;
    dmPlatform::Win32PollJoysticks(true, 3100);
    g_Mock.m_RawDeviceMask = 0;
    dmPlatform::Win32PollJoysticks(true, 6100);
    const uint32_t scans = g_Mock.m_DirectEnumerations;
    dmPlatform::Win32PollJoysticks(true, 9100);
    dmPlatform::Win32PollJoysticks(true, 12100);
    EXPECT_EQ(scans, g_Mock.m_DirectEnumerations);

    // Even if each list subsequently drops one device, the alias still belongs to B.
    g_Mock.m_DirectDeviceCount = 1;
    g_Mock.m_RawListEmpty = true;
    Rescan(12150);
    g_Mock.m_RawListEmpty = false;
    g_Mock.m_RawDeviceMask = 1U << 1;
    Rescan(15100);
    dmPlatform::Win32PollJoysticks(true, 18100);
    g_Mock.m_RawDeviceMask = 0;
    g_Mock.m_DirectDeviceCount = 2;
    dmPlatform::Win32PollJoysticks(true, 21100);
    const dmPlatform::Win32JoystickPacket* first = dmPlatform::GetWin32JoystickPacket(0);
    const dmPlatform::Win32JoystickPacket* second = dmPlatform::GetWin32JoystickPacket(1);
    ASSERT_TRUE(first && !first->m_IsXInput && first->m_Buttons[0]);
    ASSERT_TRUE(second && second->m_IsXInput && second->m_Buttons[1]);
    EXPECT_EQ(0U, m_Events.m_Disconnected[0]);
    EXPECT_EQ(0U, m_Events.m_Disconnected[1]);
    EXPECT_EQ(0U, m_Events.m_Connected[2]);
}

// An XInput user can be identified before its DirectInput interface is present.
TEST_F(Win32JoystickDiscovery, LateIdBeforeSecondAlias)
{
    g_Mock.m_DirectLayout = MOCK_DIRECT_XBOX;
    g_Mock.m_PathResults[0] = DIERR_UNSUPPORTED;
    Open();
    g_Mock.m_DirectDeviceCount = 2;
    g_Mock.m_DirectPaths[1] = L"HID#VID_045E&PID_028E&IG_00#B";
    g_Mock.m_Connected[0] = g_Mock.m_Connected[3] = true;
    g_Mock.m_XInputProduct[0] = 0;
    Rescan(100);
    dmPlatform::Win32PollJoysticks(true, 3100);
    dmPlatform::Win32PollJoysticks(true, 6100);
    ASSERT_EQ(1U, m_Events.m_Connected[2]);

    g_Mock.m_XInputProduct[0] = 0x028e;
    dmPlatform::Win32PollJoysticks(true, 9100);
    g_Mock.m_RawDeviceMask = 1U << 1;
    dmPlatform::Win32PollJoysticks(true, 12100);
    g_Mock.m_RawDeviceMask = 0;
    g_Mock.m_DirectDeviceCount = 3;
    g_Mock.m_DirectPaths[2] = L"HID#VID_045E&PID_028E&IG_00#C";
    dmPlatform::Win32PollJoysticks(true, 15100);
    const dmPlatform::Win32JoystickPacket* first = dmPlatform::GetWin32JoystickPacket(0);
    EXPECT_TRUE(first && !first->m_IsXInput && first->m_Buttons[0]);
    EXPECT_EQ(0U, m_Events.m_Disconnected[0]);
}

// A partial Raw Input list can show only B while DirectInput still sees only A.
TEST_F(Win32JoystickDiscovery, CrossedListsOnArrival)
{
    g_Mock.m_DirectLayout = MOCK_DIRECT_XBOX;
    g_Mock.m_PathResults[0] = DIERR_UNSUPPORTED;
    Open();
    g_Mock.m_Connected[3] = true;
    g_Mock.m_DirectPaths[1] = L"HID#VID_045E&PID_028E&IG_00#B";
    g_Mock.m_RawDeviceMask = 1U << 1;
    Rescan(100);
    dmPlatform::Win32PollJoysticks(true, 116);
    EXPECT_EQ(0U, m_Events.m_Disconnected[0]);
    g_Mock.m_RawDeviceMask = 0;
    g_Mock.m_DirectDeviceCount = 2;
    g_Mock.m_RawQueryFailed = true;
    dmPlatform::Win32PollJoysticks(true, 3100);
    ASSERT_EQ(1U, m_Events.m_Connected[1]);

    // DirectInput identified B even though Raw Input failed on the same scan.
    g_Mock.m_RawQueryFailed = false;
    g_Mock.m_RawDeviceMask = 1U << 1;
    g_Mock.m_DirectDeviceCount = 1;
    Rescan(3116);
    Rescan(3132);
    const dmPlatform::Win32JoystickPacket* first = dmPlatform::GetWin32JoystickPacket(0);
    EXPECT_TRUE(first && !first->m_IsXInput && first->m_Buttons[0]);
    EXPECT_EQ(0U, m_Events.m_Disconnected[0]);
    EXPECT_EQ(1U, m_Events.m_Connected[1]);
}

// An extra Raw Input collection can outlive the startup retries. Avoid polling DirectInput's full list.
TEST_F(Win32JoystickDiscovery, PersistentExtraRawCollection)
{
    g_Mock.m_DirectLayout = MOCK_DIRECT_XBOX;
    g_Mock.m_PathResults[0] = DIERR_UNSUPPORTED;
    Open();
    g_Mock.m_Connected[3] = true;
    g_Mock.m_DirectPaths[1] = L"HID#VID_045E&PID_028E&IG_00#B";
    g_Mock.m_RawDeviceMask = 3;
    Rescan(100);
    dmPlatform::Win32PollJoysticks(true, 3100);
    dmPlatform::Win32PollJoysticks(true, 6100);
    dmPlatform::Win32PollJoysticks(true, 9100);
    const uint32_t scans = g_Mock.m_DirectEnumerations;
    dmPlatform::Win32PollJoysticks(true, 12100);
    dmPlatform::Win32PollJoysticks(true, 15100);
    EXPECT_EQ(scans, g_Mock.m_DirectEnumerations);
    EXPECT_EQ(0U, m_Events.m_Disconnected[0]);
}

// A pending pathless controller can account for the only alias. Keep the original player.
TEST_F(Win32JoystickDiscovery, TwoPathlessNeighbors)
{
    g_Mock.m_DirectLayout = MOCK_DIRECT_XBOX;
    g_Mock.m_DirectPathResult = DIERR_UNSUPPORTED;
    Open();
    ASSERT_EQ(1U, m_Events.m_Connected[0]);
    g_Mock.m_DirectDeviceCount = 2;
    g_Mock.m_DirectPaths[1] = L"HID#VID_045E&PID_028E&IG_00#B";
    g_Mock.m_Connected[3] = true;
    Rescan(100);
    dmPlatform::Win32PollJoysticks(true, 3100);
    dmPlatform::Win32PollJoysticks(true, 6100);
    const dmPlatform::Win32JoystickPacket* direct = dmPlatform::GetWin32JoystickPacket(0);
    ASSERT_TRUE(direct && !direct->m_IsXInput && direct->m_Buttons[0]);
    EXPECT_EQ(0U, m_Events.m_Disconnected[0]);
    EXPECT_EQ(1U, m_Events.m_Connected[1]);
    EXPECT_EQ(0U, m_Events.m_Connected[2]);
}

// A pathless alias must not duplicate the XInput user or hide a same-model DirectInput device.
TEST_F(Win32JoystickDiscovery, UnsupportedPathOnSameModelAlias)
{
    g_Mock.m_DirectLayout = MOCK_DIRECT_XBOX;
    g_Mock.m_Connected[3] = true;
    g_Mock.m_DirectDeviceCount = 2;
    g_Mock.m_DirectPaths[0] = L"HID#VID_045E&PID_028E&IG_00#A";
    g_Mock.m_PathResults[0] = DIERR_INVALIDPARAM;
    g_Mock.m_DirectStates[0].rgbButtons[0] = 0;
    g_Mock.m_DirectStates[1].rgbButtons[0] = 0x80;
    Open();
    g_Mock.m_ReverseDirectOrder = true;
    Rescan(100);
    const dmPlatform::Win32JoystickPacket* direct = dmPlatform::GetWin32JoystickPacket(1);
    ASSERT_TRUE(direct && !direct->m_IsXInput && direct->m_Buttons[0]);
    EXPECT_EQ(1U, m_Events.m_Connected[0]);
    EXPECT_EQ(1U, m_Events.m_Connected[1]);
    EXPECT_EQ(0U, m_Events.m_Connected[2]);
    EXPECT_EQ(g_Mock.m_CreateAttempts - 1, g_Mock.m_DirectReleases);
}

// The known alias can arrive after a same-model device whose driver has no path property.
TEST_F(Win32JoystickDiscovery, UnsupportedPathOnSameModelNeighbor)
{
    g_Mock.m_DirectLayout = MOCK_DIRECT_XBOX;
    g_Mock.m_Connected[3] = true;
    g_Mock.m_DirectDeviceCount = 0;
    Open();
    g_Mock.m_DirectDeviceCount = 2;
    g_Mock.m_DirectPaths[1] = L"HID#VID_045E&PID_028E&IG_00#A";
    g_Mock.m_PathResults[0] = DIERR_OBJECTNOTFOUND;
    g_Mock.m_RawXInputOnlyProduct = MockDirectProductId();
    Rescan(100);
    ASSERT_EQ(0U, m_Events.m_Connected[1]);
    g_Mock.m_RawXInputOnlyProduct = 0;
    dmPlatform::Win32PollJoysticks(true, 3100);
    const dmPlatform::Win32JoystickPacket* direct = dmPlatform::GetWin32JoystickPacket(1);
    ASSERT_TRUE(direct && !direct->m_IsXInput && direct->m_Buttons[0]);
    EXPECT_EQ(1U, m_Events.m_Connected[0]);
    EXPECT_EQ(1U, m_Events.m_Connected[1]);
    EXPECT_EQ(0U, m_Events.m_Connected[2]);
    EXPECT_EQ(g_Mock.m_CreateAttempts - 1, g_Mock.m_DirectReleases);
}

// Raw Input may identify a provisional HID controller as XInput after the Bluetooth filter loads.
TEST_F(Win32JoystickDiscovery, LateRawInputFilter)
{
    g_Mock.m_DirectLayout = MOCK_DIRECT_XBOX;
    g_Mock.m_DirectPathResult = DIERR_UNSUPPORTED;
    Open();
    ASSERT_EQ(1U, m_Events.m_Connected[0]);
    g_Mock.m_XInputHidPath = g_Mock.m_DirectPaths[0];
    g_Mock.m_Connected[3] = true;
    Rescan(100);
    Rescan(200);
    const dmPlatform::Win32JoystickPacket* packet = dmPlatform::GetWin32JoystickPacket(0);
    ASSERT_TRUE(packet && packet->m_IsXInput);
    CheckContinuousPlayer(0);
    EXPECT_EQ(0U, m_Events.m_Connected[1]);
}

// Even a readable HID path may gain its Bluetooth filter after the first complete lookup.
TEST_F(Win32JoystickDiscovery, LateBluetoothFilterOnReadablePath)
{
    g_Mock.m_DirectLayout = MOCK_DIRECT_XBOX;
    Open();
    ASSERT_EQ(1U, m_Events.m_Connected[0]);
    g_Mock.m_XInputHidPath = g_Mock.m_DirectPaths[0];
    g_Mock.m_Connected[3] = true;
    g_Mock.m_State[3].Gamepad.wButtons = XINPUT_GAMEPAD_B;
    g_Mock.m_FilterLookupFailed = true;
    Rescan(100);
    g_Mock.m_FilterLookupFailed = false;
    dmPlatform::Win32PollJoysticks(true, 3100);
    uint32_t active = 0;
    for (unsigned i = 0; i < 2; ++i)
    {
        const dmPlatform::Win32JoystickPacket* packet = dmPlatform::GetWin32JoystickPacket(i);
        if (packet)
        {
            ++active;
            EXPECT_TRUE(packet->m_IsXInput && packet->m_Buttons[1]);
        }
    }

    EXPECT_EQ(1U, active);
    EXPECT_EQ(1U, m_Events.m_Disconnected[0]);
}

// A delayed filter and XInput user can both appear without a notification. Keep the original player index.
TEST_F(Win32JoystickDiscovery, LateBluetoothFilterOnTimer)
{
    g_Mock.m_DirectLayout = MOCK_DIRECT_XBOX;
    g_Mock.m_State[3].Gamepad.wButtons = XINPUT_GAMEPAD_B;
    Open();
    ASSERT_EQ(1U, m_Events.m_Connected[0]);
    Rescan(100);
    dmPlatform::Win32PollJoysticks(true, 3100);
    dmPlatform::Win32PollJoysticks(true, 6100);

    g_Mock.m_XInputHidPath = g_Mock.m_DirectPaths[0];
    g_Mock.m_Connected[3] = true;
    dmPlatform::Win32PollJoysticks(true, 9100);
    const dmPlatform::Win32JoystickPacket* packet = dmPlatform::GetWin32JoystickPacket(0);
    EXPECT_TRUE(packet && packet->m_IsXInput && packet->m_Buttons[1]);
    CheckContinuousPlayer(0);
    EXPECT_EQ(0U, m_Events.m_Connected[1]);
}

static void SetupBluetoothOverflow()
{
    const wchar_t* paths[] = { L"HID#PAD&IG_00#A", L"HID#PAD&IG_00#B", L"HID#PAD&IG_00#C", L"HID#PAD&IG_00#D", L"HID#PAD#E" };
    for (unsigned i = 0; i < DM_ARRAY_SIZE(paths); ++i)
    {
        g_Mock.m_DirectPaths[i] = paths[i];
        g_Mock.m_DirectProducts[i] = MAKELONG(0x045e, 0x0280 + i);
        if (i < XUSER_MAX_COUNT)
        {
            g_Mock.m_Connected[i] = true;
            g_Mock.m_XInputProduct[i] = HIWORD(g_Mock.m_DirectProducts[i]);
        }
    }

    g_Mock.m_DirectLayout = MOCK_DIRECT_XBOX;
    g_Mock.m_DirectDeviceCount = DM_ARRAY_SIZE(paths);
    g_Mock.m_XInputHidPath = paths[4];
}

// A timer-only fourth user can rule out the last possible XInput owner of the Bluetooth interface.
TEST_F(Win32JoystickDiscovery, BluetoothPadAfterLastXInputUser)
{
    for (unsigned late = 0; late < XUSER_MAX_COUNT; ++late)
    {
        if (late)
        {
            TearDown();
            SetUp();
        }

        SetupBluetoothOverflow();
        g_Mock.m_Connected[late] = false;
        Open();
        DWORD now = GetTickCount();
        PollDiscovery(now, 2);
        EXPECT_EQ(0U, m_Events.m_Connected[3]);
        const uint32_t scans = g_Mock.m_DirectEnumerations;
        g_Mock.m_DirectStates[4].rgbButtons[0] = 0x80;
        g_Mock.m_Connected[late] = true;
        PollDiscovery(now, 1);
        const dmPlatform::Win32JoystickPacket* fourth = dmPlatform::GetWin32JoystickPacket(3);
        const dmPlatform::Win32JoystickPacket* fifth = dmPlatform::GetWin32JoystickPacket(4);
        EXPECT_TRUE(fourth && fourth->m_IsXInput);
        EXPECT_TRUE(fifth && !fifth->m_IsXInput && fifth->m_Buttons[0]);
        PollDiscovery(now, 3);
        EXPECT_EQ(scans + 1, g_Mock.m_DirectEnumerations);
        EXPECT_EQ(1U, m_Events.m_Connected[4]);
        EXPECT_EQ(0U, m_Events.m_Disconnected[4]);
        EXPECT_EQ(0U, m_Events.m_Connected[5]);
    }
}

void Win32JoystickDiscovery::CheckBluetoothOverflow(bool reused)
{
    SetupBluetoothOverflow();
    Open();
    DWORD now = GetTickCount();
    g_Mock.m_DirectStates[4].rgbButtons[0] = 0x80;
    dmPlatform::Win32PollJoysticks(true, ++now);
    const dmPlatform::Win32JoystickPacket* fifth = dmPlatform::GetWin32JoystickPacket(4);
    EXPECT_TRUE(fifth && !fifth->m_IsXInput && fifth->m_Buttons[0]);
    Rescan(++now);
    EXPECT_EQ(1U, m_Events.m_Connected[4]);
    EXPECT_EQ(0U, m_Events.m_Disconnected[4]);

    // When a user becomes available the same interface can switch without publishing another player.
    g_Mock.m_OmittedInstances = 1;
    if (!reused)
    {
        g_Mock.m_Connected[0] = false;
        Rescan(++now);
    }

    g_Mock.m_XInputReads[0] = 0;
    g_Mock.m_XInputProduct[0] = HIWORD(g_Mock.m_DirectProducts[4]);
    g_Mock.m_Connected[0] = true;
    g_Mock.m_State[0].Gamepad.wButtons = XINPUT_GAMEPAD_B;
    if (reused)
    {
        Rescan(++now);
    }
    else
    {
        PollDiscovery(now, 1);
    }

    EXPECT_EQ(1U, g_Mock.m_XInputReads[0]);
    for (unsigned tick = 0; tick < 3; ++tick)
    {
        if (tick)
        {
            PollDiscovery(now, 1);
        }

        EXPECT_FALSE(dmPlatform::GetWin32JoystickPacket(0));
        fifth = dmPlatform::GetWin32JoystickPacket(4);
        EXPECT_TRUE(fifth && fifth->m_IsXInput && fifth->m_Buttons[1]);
        EXPECT_EQ(1U, m_Events.m_Connected[0]);
        EXPECT_EQ(1U, m_Events.m_Disconnected[0]);
        EXPECT_EQ(0U, m_Events.m_Connected[5]);
    }
}

// A Bluetooth filter alone cannot hide a fifth pad when every XInput user is identified on another model.
TEST_F(Win32JoystickDiscovery, BluetoothPadBeyondXInputCapacity)
{
    CheckBluetoothOverflow(false);
}

// Reusing a user index between polls must not publish the fifth pad in the departed player's slot.
TEST_F(Win32JoystickDiscovery, BluetoothPadReusesXInputUser)
{
    CheckBluetoothOverflow(true);
}

void Win32JoystickDiscovery::CheckReusedSlot()
{
    g_Mock.m_DirectDeviceCount = 0;
    g_Mock.m_Connected[0] = g_Mock.m_Connected[3] = true;
    g_Mock.m_XInputProduct[3] = 0x028e;
    Open();
    g_Mock.m_Connected[0] = false;
    g_Mock.m_XInputProduct[3] = 0x1234;
    g_Mock.m_State[3].Gamepad.wButtons = XINPUT_GAMEPAD_B;
    g_Mock.m_XInputReads[3] = 0;
    Rescan(GetTickCount());
    EXPECT_FALSE(dmPlatform::GetWin32JoystickPacket(0));
    const dmPlatform::Win32JoystickPacket* second = dmPlatform::GetWin32JoystickPacket(1);
    EXPECT_TRUE(second && second->m_IsXInput && second->m_Buttons[1]);
    EXPECT_EQ(1U, g_Mock.m_XInputReads[3]);
    EXPECT_EQ(2U, m_Events.m_Connected[1]);
    EXPECT_EQ(1U, m_Events.m_Disconnected[1]);

    // The queued scan must read the new state without assigning the player again.
    g_Mock.m_State[3].Gamepad.wButtons = 0;
    dmPlatform::Win32PollJoysticks(true, GetTickCount());
    EXPECT_FALSE(dmPlatform::GetWin32JoystickPacket(0));
    second = dmPlatform::GetWin32JoystickPacket(1);
    EXPECT_TRUE(second && !second->m_Buttons[1]);
    EXPECT_EQ(2U, g_Mock.m_XInputReads[3]);
    EXPECT_EQ(2U, m_Events.m_Connected[1]);
    EXPECT_EQ(1U, m_Events.m_Disconnected[1]);
}

// With no matching DirectInput player a replacement keeps the reused slot, even beside a lower vacancy.
TEST_F(Win32JoystickDiscovery, ReusedXInputUserBesideVacancy)
{
    CheckReusedSlot();
}

static void RescanDuringReplacement(void* data, int slot, WindowGamepadEvent event)
{
    Win32JoystickDiscovery* test = (Win32JoystickDiscovery*)data;
    OnGamepad(&test->m_Events, slot, event);
    if (slot == 1 && test->m_Events.m_Disconnected[1])
    {
        dmPlatform::Win32JoysticksChanged(false);
        dmPlatform::PollEvents(test->m_Window);
    }
}

// Pumping another notification from either callback must preserve the slot and the one-frame press.
TEST_F(Win32JoystickDiscovery, RescanDuringXInputReplacement)
{
    dmPlatform::SetGamepadEventCallback(m_Window, RescanDuringReplacement, this);
    CheckReusedSlot();
}

static void RescanBetweenReplacements(void* data, int slot, WindowGamepadEvent event)
{
    Win32JoystickDiscovery* test = (Win32JoystickDiscovery*)data;
    OnGamepad(&test->m_Events, slot, event);
    if (slot == 0 && test->m_Events.m_Disconnected[0])
    {
        // A callback must never observe the other replacement's button with the previous GUID.
        const dmPlatform::Win32JoystickPacket* other = dmPlatform::GetWin32JoystickPacket(1);
        EXPECT_FALSE(other && other->m_Buttons[1] && other->m_XInputHardwareId == MAKELONG(0x045e, 0x028e));
        if (event == WINDOW_GAMEPAD_EVENT_CONNECTED)
        {
            dmPlatform::Win32JoysticksChanged(false);
            dmPlatform::PollEvents(test->m_Window);
        }
    }
}

// A notification from the first replacement must not leave the second sample on the old player.
TEST_F(Win32JoystickDiscovery, RescanBetweenXInputReplacements)
{
    g_Mock.m_DirectDeviceCount = 0;
    g_Mock.m_Connected[0] = g_Mock.m_Connected[3] = true;
    g_Mock.m_XInputProduct[0] = 0x02fd;
    dmPlatform::SetGamepadEventCallback(m_Window, RescanBetweenReplacements, this);
    Open();

    g_Mock.m_XInputProduct[0] = 0x1234;
    g_Mock.m_XInputProduct[3] = 0x5678;
    g_Mock.m_State[3].Gamepad.wButtons = XINPUT_GAMEPAD_B;
    g_Mock.m_XInputReads[3] = 0;
    Rescan(GetTickCount());
    for (unsigned frame = 0; frame < 2; ++frame)
    {
        if (frame)
        {
            g_Mock.m_State[3].Gamepad.wButtons = 0;
            dmPlatform::Win32PollJoysticks(true, GetTickCount());
        }

        const dmPlatform::Win32JoystickPacket* second = dmPlatform::GetWin32JoystickPacket(1);
        ASSERT_TRUE(second);
        EXPECT_STREQ("030000005e0400007856000000000000", second->m_Guid);
        EXPECT_EQ(frame == 0, (bool)second->m_Buttons[1]);
        EXPECT_EQ(frame + 1, g_Mock.m_XInputReads[3]);
        EXPECT_EQ(2U, m_Events.m_Connected[1]);
        EXPECT_EQ(1U, m_Events.m_Disconnected[1]);
    }
}

static void RescanOnDeparture(void* data, int slot, WindowGamepadEvent event)
{
    Win32JoystickDiscovery* test = (Win32JoystickDiscovery*)data;
    OnGamepad(&test->m_Events, slot, event);
    if (slot == 0 && test->m_Events.m_Disconnected[0])
    {
        dmPlatform::Win32JoysticksChanged(false);
        dmPlatform::PollEvents(test->m_Window);
    }
}

// A rescan from the departing player's callback cannot discard a confirmed transfer to another slot.
TEST_F(Win32JoystickDiscovery, RescanDuringDriverHandoff)
{
    for (unsigned user = 0; user < XUSER_MAX_COUNT; ++user)
    {
        if (user)
        {
            TearDown();
            SetUp();
        }

        dmPlatform::SetGamepadEventCallback(m_Window, RescanOnDeparture, this);
        g_Mock.m_Connected[0] = true;
        g_Mock.m_XInputProduct[0] = 0x02fd;
        DWORD now = OpenPlayers(*this, 1);
        const dmPlatform::Win32JoystickPacket* second = dmPlatform::GetWin32JoystickPacket(1);
        ASSERT_TRUE(second && !second->m_IsXInput);

        // Either the same pad takes over user 0, or a separate replacement also arrives there.
        g_Mock.m_XInputProduct[0] = 0x1234;
        g_Mock.m_LostDevices = 1;
        g_Mock.m_XInputHidPath = g_Mock.m_DirectPaths[0];
        g_Mock.m_Connected[user] = true;
        g_Mock.m_XInputProduct[user] = HIWORD(MockDirectProductId());
        g_Mock.m_XInputReads[user] = 0;
        g_Mock.m_State[user].Gamepad.wButtons = XINPUT_GAMEPAD_B;
        Rescan(++now);
        for (unsigned frame = 0; frame < 2; ++frame)
        {
            if (frame)
            {
                g_Mock.m_State[user].Gamepad.wButtons = 0;
                dmPlatform::Win32PollJoysticks(true, ++now);
            }

            second = dmPlatform::GetWin32JoystickPacket(1);
            ASSERT_TRUE(second);
            EXPECT_TRUE(second->m_IsXInput && !second->m_InputLost);
            EXPECT_EQ(frame == 0, (bool)second->m_Buttons[1]);
            EXPECT_EQ(frame + 1, g_Mock.m_XInputReads[user]);
            CheckContinuousPlayer(1);
            EXPECT_EQ(1U, m_Events.m_Disconnected[0]);
            EXPECT_EQ(user ? 2U : 1U, m_Events.m_Connected[0]);
            EXPECT_EQ(0U, m_Events.m_Connected[2]);
        }
    }
}

// A late timer-only user can belong to the live Bluetooth pad or to a separate pad of the same model.
TEST_F(Win32JoystickDiscovery, UserBeforeBluetoothFilter)
{
    for (unsigned separate = 0; separate < 2; ++separate)
    {
        if (separate)
        {
            TearDown();
            SetUp();
        }

        g_Mock.m_DirectLayout = MOCK_DIRECT_XBOX;
        g_Mock.m_DirectStates[0].rgbButtons[0] = 0;
        Open();
        DWORD now = GetTickCount();
        PollDiscovery(now, 3);
        g_Mock.m_Connected[3] = true;
        PollDiscovery(now, 1);

        // A fresh press between discovery passes must reach only the original player.
        g_Mock.m_DirectStates[0].rgbButtons[0] = 0x80;
        g_Mock.m_State[3].Gamepad.wButtons = separate ? XINPUT_GAMEPAD_B : XINPUT_GAMEPAD_A;
        dmPlatform::Win32PollJoysticks(true, ++now);
        const dmPlatform::Win32JoystickPacket* first = dmPlatform::GetWin32JoystickPacket(0);
        ASSERT_TRUE(first && first->m_Buttons[0]);
        EXPECT_EQ(0U, m_Events.m_Connected[1]);

        if (!separate)
        {
            g_Mock.m_XInputHidPath = g_Mock.m_DirectPaths[0];
        }

        for (unsigned tick = 0; tick < 3; ++tick)
        {
            PollDiscovery(now, 1);
            first = dmPlatform::GetWin32JoystickPacket(0);
            EXPECT_TRUE(first && first->m_Buttons[0]);
            EXPECT_TRUE(first && (!separate == (bool)first->m_IsXInput));
            EXPECT_EQ(separate, m_Events.m_Connected[1]);
            const dmPlatform::Win32JoystickPacket* second = dmPlatform::GetWin32JoystickPacket(1);
            if (separate)
            {
                ASSERT_TRUE(second && second->m_IsXInput && second->m_Buttons[1] && !second->m_Buttons[0]);
            }
            else
            {
                EXPECT_FALSE(second);
            }
        }

        EXPECT_EQ(0U, m_Events.m_Connected[2]);
    }
}

// A timer retry for B must not mask A's late Bluetooth filter after A has exhausted its own retries.
TEST_F(Win32JoystickDiscovery, LateUserWithPathlessNeighbor)
{
    g_Mock.m_DirectLayout = MOCK_DIRECT_XBOX;
    g_Mock.m_DirectDeviceCount = 2;
    g_Mock.m_DirectProducts[1] = MAKELONG(0x054c, 0x0ce6);
    g_Mock.m_DirectPaths[0] = L"HID#VID_045E&PID_028E#A";
    g_Mock.m_DirectPaths[1] = L"HID#VID_054C&PID_0CE6#B";
    g_Mock.m_PathResults[1] = DIERR_NOTINITIALIZED;
    g_Mock.m_DirectButtonCount = 2;
    g_Mock.m_DirectStates[1].rgbButtons[1] = 0x80;
    Open();
    Rescan(100);
    dmPlatform::Win32PollJoysticks(true, 3100);
    g_Mock.m_PathResults[1] = DIERR_UNSUPPORTED;
    dmPlatform::Win32PollJoysticks(true, 6100);
    ASSERT_EQ(1U, m_Events.m_Connected[1]);

    g_Mock.m_XInputHidPath = g_Mock.m_DirectPaths[0];
    g_Mock.m_Connected[3] = true;
    g_Mock.m_State[3].Gamepad.wButtons = XINPUT_GAMEPAD_A;
    dmPlatform::Win32PollJoysticks(true, 9100);
    const dmPlatform::Win32JoystickPacket* first = dmPlatform::GetWin32JoystickPacket(0);
    const dmPlatform::Win32JoystickPacket* second = dmPlatform::GetWin32JoystickPacket(1);
    ASSERT_TRUE(first && first->m_IsXInput && first->m_Buttons[0]);
    ASSERT_TRUE(second && !second->m_IsXInput && second->m_Buttons[1]);
    CheckContinuousPlayer(0);
    EXPECT_EQ(0U, m_Events.m_Disconnected[1]);
    EXPECT_EQ(0U, m_Events.m_Connected[2]);
}

// An expired retry budget must not leave a pad on both drivers when its hardware ID finally arrives.
TEST_F(Win32JoystickDiscovery, LateHardwareIdRetiresPathlessAlias)
{
    g_Mock.m_DirectLayout = MOCK_DIRECT_XBOX;
    g_Mock.m_DirectPathResult = DIERR_UNSUPPORTED;
    g_Mock.m_RawListEmpty = true;
    Open();
    g_Mock.m_XInputProduct[3] = 0;
    g_Mock.m_Connected[3] = true;
    g_Mock.m_State[3].Gamepad.wButtons = XINPUT_GAMEPAD_A;
    Rescan(100);
    dmPlatform::Win32PollJoysticks(true, 3100);
    dmPlatform::Win32PollJoysticks(true, 6100);
    ASSERT_EQ(1U, m_Events.m_Connected[0]);
    ASSERT_EQ(1U, m_Events.m_Connected[1]);

    g_Mock.m_RawListEmpty = false;
    g_Mock.m_RawXInputOnlyProduct = MockDirectProductId();
    g_Mock.m_XInputProduct[3] = 0x028e;
    dmPlatform::Win32PollJoysticks(true, 9100);
    EXPECT_FALSE(dmPlatform::GetWin32JoystickPacket(0));
    const dmPlatform::Win32JoystickPacket* packet = dmPlatform::GetWin32JoystickPacket(1);
    ASSERT_TRUE(packet && packet->m_IsXInput && packet->m_Buttons[0]);
    EXPECT_STREQ("78696e70757401000000000000000000", packet->m_Guid);
    EXPECT_EQ(1U, m_Events.m_Disconnected[0]);
    EXPECT_EQ(0U, m_Events.m_Disconnected[1]);
    EXPECT_EQ(1U, m_Events.m_Connected[1]);
}

// An unrelated XInput user with a late ID must unblock a legacy pad without another device notification.
TEST_F(Win32JoystickDiscovery, LateHardwareIdReleasesLegacyPad)
{
    g_Mock.m_DirectLayout = MOCK_DIRECT_XBOX;
    g_Mock.m_DirectPathResult = DIERR_UNSUPPORTED;
    g_Mock.m_RawListEmpty = true;
    g_Mock.m_XInputProduct[3] = 0;
    g_Mock.m_Connected[3] = true;
    Open();
    Rescan(100);
    dmPlatform::Win32PollJoysticks(true, 3100);
    dmPlatform::Win32PollJoysticks(true, 6100);
    ASSERT_EQ(0U, m_Events.m_Connected[1]);

    g_Mock.m_XInputProduct[3] = 0x02fd;
    dmPlatform::Win32PollJoysticks(true, 9100);
    const dmPlatform::Win32JoystickPacket* packet = dmPlatform::GetWin32JoystickPacket(1);
    ASSERT_TRUE(packet && !packet->m_IsXInput && packet->m_Buttons[0]);
    EXPECT_EQ(0U, m_Events.m_Disconnected[0]);
    EXPECT_EQ(1U, m_Events.m_Connected[0]);
    const uint32_t scans = g_Mock.m_DirectEnumerations;
    dmPlatform::Win32PollJoysticks(true, 12100);
    dmPlatform::Win32PollJoysticks(true, 15100);
    dmPlatform::Win32PollJoysticks(true, 18100);
    EXPECT_EQ(scans + 2, g_Mock.m_DirectEnumerations);
}

// A polling-only XInput disconnect must release the legacy pad deferred for that unknown user.
TEST_F(Win32JoystickDiscovery, MissingUserReleasesLegacyPad)
{
    g_Mock.m_DirectLayout = MOCK_DIRECT_XBOX;
    g_Mock.m_DirectPathResult = DIERR_UNSUPPORTED;
    g_Mock.m_RawListEmpty = true;
    g_Mock.m_XInputProduct[3] = 0;
    g_Mock.m_Connected[3] = true;
    Open();
    Rescan(100);
    dmPlatform::Win32PollJoysticks(true, 3100);
    dmPlatform::Win32PollJoysticks(true, 6100);
    ASSERT_EQ(0U, m_Events.m_Connected[1]);

    g_Mock.m_Connected[3] = false;
    dmPlatform::Win32PollJoysticks(true, 6101);
    dmPlatform::Win32PollJoysticks(true, 6102);
    const dmPlatform::Win32JoystickPacket* packet = dmPlatform::GetWin32JoystickPacket(0);
    ASSERT_TRUE(packet && !packet->m_IsXInput && packet->m_Buttons[0]);
    EXPECT_EQ(1U, m_Events.m_Disconnected[0]);
    EXPECT_EQ(2U, m_Events.m_Connected[0]);
}

void Win32JoystickDiscovery::CheckDelayedFilter(WORD initial_product)
{
    g_Mock.m_DirectLayout = MOCK_DIRECT_XBOX;
    g_Mock.m_Connected[3] = true;
    g_Mock.m_XInputProduct[3] = initial_product;
    g_Mock.m_State[3].Gamepad.wButtons = XINPUT_GAMEPAD_B;
    Open();
    Rescan(100);
    dmPlatform::Win32PollJoysticks(true, 3100);
    dmPlatform::Win32PollJoysticks(true, 6100);
    ASSERT_EQ(1U, m_Events.m_Connected[1]);
    EXPECT_EQ(0U, m_Events.m_Disconnected[1]);
    g_Mock.m_XInputProduct[3] = 0x028e;
    g_Mock.m_XInputHidPath = g_Mock.m_DirectPaths[0];
    dmPlatform::Win32PollJoysticks(true, 9100);
    const dmPlatform::Win32JoystickPacket* packet = dmPlatform::GetWin32JoystickPacket(0);
    EXPECT_TRUE(packet && packet->m_IsXInput && packet->m_Buttons[1]);
    EXPECT_FALSE(dmPlatform::GetWin32JoystickPacket(1));
    EXPECT_EQ(1U, m_Events.m_Disconnected[1]);
    EXPECT_EQ(0U, m_Events.m_Disconnected[0]);
}

// A successful lookup can report no filters until after both startup retries.
TEST_F(Win32JoystickDiscovery, FilterAfterBothDriversStarted)
{
    CheckDelayedFilter(0x028e);
}

// An XInput user that gains its ID and Bluetooth filter together keeps its binding.
TEST_F(Win32JoystickDiscovery, FilterWithDelayedIdentity)
{
    CheckDelayedFilter(0);
}

// A transient path failure on B must not assign its new Bluetooth filter to A.
TEST_F(Win32JoystickDiscovery, LateFilterWithUnresolvedNeighbor)
{
    g_Mock.m_DirectLayout = MOCK_DIRECT_XBOX;
    g_Mock.m_PathResults[0] = DIERR_UNSUPPORTED;
    Open();
    g_Mock.m_DirectDeviceCount = 2;
    g_Mock.m_DirectPaths[1] = L"HID#VID_045E&PID_028E#B";
    g_Mock.m_Connected[3] = true;
    Rescan(100);
    dmPlatform::Win32PollJoysticks(true, 3100);
    dmPlatform::Win32PollJoysticks(true, 6100);
    ASSERT_EQ(1U, m_Events.m_Connected[2]);

    g_Mock.m_XInputHidPath = g_Mock.m_DirectPaths[1];
    g_Mock.m_PathResults[1] = DIERR_NOTINITIALIZED;
    dmPlatform::Win32PollJoysticks(true, 9100);
    g_Mock.m_PathResults[1] = DI_OK;
    dmPlatform::Win32PollJoysticks(true, 12100);
    EXPECT_EQ(0U, m_Events.m_Disconnected[0]);
    EXPECT_EQ(1U, m_Events.m_Disconnected[1]);
    EXPECT_EQ(0U, m_Events.m_Disconnected[2]);
}

// Retiring the only identified alias can unblock a pathless neighbor without a device notification.
TEST_F(Win32JoystickDiscovery, LateFilterReleasesDeferredNeighbor)
{
    g_Mock.m_DirectLayout = MOCK_DIRECT_XBOX;
    g_Mock.m_PathResults[0] = DIERR_UNSUPPORTED;
    g_Mock.m_DirectDeviceCount = 2;
    g_Mock.m_DirectPaths[1] = L"HID#VID_045E&PID_028E#B";
    g_Mock.m_Connected[3] = true;
    Open();
    Rescan(100);
    dmPlatform::Win32PollJoysticks(true, 3100);
    dmPlatform::Win32PollJoysticks(true, 6100);
    ASSERT_EQ(1U, m_Events.m_Connected[1]);
    ASSERT_EQ(0U, m_Events.m_Connected[2]);

    g_Mock.m_XInputHidPath = g_Mock.m_DirectPaths[1];
    dmPlatform::Win32PollJoysticks(true, 9100);
    const dmPlatform::Win32JoystickPacket* legacy = dmPlatform::GetWin32JoystickPacket(1);
    EXPECT_TRUE(legacy && !legacy->m_IsXInput && legacy->m_Buttons[0]);
    EXPECT_EQ(0U, m_Events.m_Disconnected[0]);
    EXPECT_EQ(1U, m_Events.m_Disconnected[1]);
    EXPECT_EQ(2U, m_Events.m_Connected[1]);
    EXPECT_EQ(0U, m_Events.m_Connected[2]);
}

void Win32JoystickDiscovery::CheckLateSinglePath(HRESULT initial_result)
{
    g_Mock.m_DirectLayout = MOCK_DIRECT_XBOX;
    g_Mock.m_DirectPathResult = initial_result;
    g_Mock.m_RawListEmpty = true;
    g_Mock.m_ExtendedAvailable = false;
    g_Mock.m_Connected[3] = true;
    Open();

    DWORD now = GetTickCount();
    PollDiscovery(now, 5);
    const uint32_t scans = g_Mock.m_DirectEnumerations;
    PollDiscovery(now, 2);
    EXPECT_EQ(scans, g_Mock.m_DirectEnumerations);
    EXPECT_EQ(g_Mock.m_CreateAttempts, g_Mock.m_DirectReleases);
    EXPECT_EQ(0U, m_Events.m_Connected[1]);

    g_Mock.m_DirectPathResult = DI_OK;
    PollDiscovery(now, 1);
    const dmPlatform::Win32JoystickPacket* direct = dmPlatform::GetWin32JoystickPacket(1);
    ASSERT_TRUE(direct && !direct->m_IsXInput && direct->m_Buttons[0]);
    PollDiscovery(now, 5);
    EXPECT_EQ(scans + 1, g_Mock.m_DirectEnumerations);
    EXPECT_EQ(g_Mock.m_CreateAttempts - 1, g_Mock.m_DirectReleases);
    EXPECT_EQ(1U, m_Events.m_Connected[0]);
    EXPECT_EQ(0U, m_Events.m_Disconnected[0]);
    EXPECT_EQ(1U, m_Events.m_Connected[1]);
    EXPECT_EQ(0U, m_Events.m_Disconnected[1]);
}

// An unidentified XInput user must not hide a lone DirectInput pad once its rejected HID path is readable.
TEST_F(Win32JoystickDiscovery, LatePathOnDeferredPad)
{
    CheckLateSinglePath(DIERR_UNSUPPORTED);
}

// A single HID driver that outlasts the open retries must still connect when it finishes starting.
TEST_F(Win32JoystickDiscovery, LatePathOnStartingPad)
{
    CheckLateSinglePath(DIERR_NOTINITIALIZED);
}

void Win32JoystickDiscovery::CheckShortStartupList(HRESULT path_result, uint32_t count)
{
    g_Mock.m_DirectLayout = MOCK_DIRECT_PS5;
    g_Mock.m_DirectDeviceCount = count;
    g_Mock.m_DirectStates[count - 1].rgbButtons[0] = 0x80;
    g_Mock.m_DirectPathResult = DIERR_NOTINITIALIZED;
    Open();
    DWORD now = GetTickCount();
    PollDiscovery(now, 5);
    ASSERT_EQ(0U, m_Events.m_Connected[0]);

    // The probe succeeds before EnumDevices reports every controller.
    const uint32_t scans = g_Mock.m_DirectEnumerations;
    g_Mock.m_DirectPathResult = path_result;
    g_Mock.m_DirectDeviceCount = count - 1;
    PollDiscovery(now, 1);
    ASSERT_EQ(scans + 1, g_Mock.m_DirectEnumerations);
    ASSERT_EQ(0U, m_Events.m_Connected[count - 1]);

    g_Mock.m_DirectDeviceCount = count;
    PollDiscovery(now, 1);
    const dmPlatform::Win32JoystickPacket* pad = dmPlatform::GetWin32JoystickPacket(count - 1);
    EXPECT_TRUE(pad && !pad->m_IsXInput && pad->m_Buttons[0]);
    PollDiscovery(now, 2);
    const uint32_t settled = g_Mock.m_DirectEnumerations;
    PollDiscovery(now, 5);
    EXPECT_EQ(settled, g_Mock.m_DirectEnumerations);
    for (unsigned i = 0; i < count; ++i)
    {
        EXPECT_EQ(1U, m_Events.m_Connected[i]);
        EXPECT_EQ(0U, m_Events.m_Disconnected[i]);
    }
}

// Two drivers can finish starting together while the first successful enumeration reports only one.
TEST_F(Win32JoystickDiscovery, ShortListAfterLatePath)
{
    CheckShortStartupList(DI_OK, 2);
}

// A driver without HID path support must also recover from a short list after startup.
TEST_F(Win32JoystickDiscovery, ShortListAfterLatePathless)
{
    CheckShortStartupList(DIERR_UNSUPPORTED, 1);
}

// A short successful list on the second open retry must not consume the last chance to discover the pad.
TEST_F(Win32JoystickDiscovery, ShortListDuringStartup)
{
    g_Mock.m_DirectLayout = MOCK_DIRECT_PS5;
    g_Mock.m_DirectPathResult = DIERR_NOTINITIALIZED;
    Open();
    DWORD now = GetTickCount();
    PollDiscovery(now, 1);
    g_Mock.m_OmittedInstances = 1;
    PollDiscovery(now, 1);
    ASSERT_EQ(0U, m_Events.m_Connected[0]);

    g_Mock.m_OmittedInstances = 0;
    g_Mock.m_DirectPathResult = DI_OK;
    PollDiscovery(now, 1);
    EXPECT_EQ(1U, m_Events.m_Connected[0]);
    EXPECT_EQ(0U, m_Events.m_Disconnected[0]);
}

// A same-model XInput alias can keep the count stable while the newly readable DirectInput instance is missing.
TEST_F(Win32JoystickDiscovery, AliasReplacesDeferredInstance)
{
    g_Mock.m_DirectLayout = MOCK_DIRECT_XBOX;
    g_Mock.m_Connected[3] = true;
    g_Mock.m_DirectPaths[1] = L"HID#VID_045E&PID_028E&IG_00#B";
    g_Mock.m_PathResults[0] = DIERR_UNSUPPORTED;
    g_Mock.m_RawDeviceMask = 3;
    Open();
    DWORD now = GetTickCount();
    PollDiscovery(now, 5);
    ASSERT_EQ(1U, m_Events.m_Connected[0]);
    ASSERT_EQ(0U, m_Events.m_Connected[1]);

    g_Mock.m_PathResults[0] = DI_OK;
    g_Mock.m_DirectDeviceCount = 2;
    g_Mock.m_OmittedInstances = 1;
    PollDiscovery(now, 1);
    ASSERT_EQ(0U, m_Events.m_Connected[1]);
    g_Mock.m_OmittedInstances = 0;
    PollDiscovery(now, 1);
    EXPECT_EQ(1U, m_Events.m_Connected[1]);
    EXPECT_EQ(0U, m_Events.m_Disconnected[0]);
}

// A controller unplugged as its driver finishes starting must only spend the enumeration retries.
TEST_F(Win32JoystickDiscovery, RemovedDuringLateStartup)
{
    g_Mock.m_DirectPathResult = DIERR_NOTINITIALIZED;
    Open();
    DWORD now = GetTickCount();
    PollDiscovery(now, 5);
    const uint32_t scans = g_Mock.m_DirectEnumerations;
    g_Mock.m_DirectPathResult = DI_OK;
    g_Mock.m_DirectDeviceCount = 0;
    PollDiscovery(now, 10);
    EXPECT_EQ(scans + 3, g_Mock.m_DirectEnumerations);
    EXPECT_EQ(0U, m_Events.m_Connected[0]);
    EXPECT_EQ(g_Mock.m_CreateAttempts, g_Mock.m_DirectReleases);
}

// A late driver can reject HID paths. Rescan once to open the pad while keeping the XInput alias deferred.
TEST_F(Win32JoystickDiscovery, StartingDevicesBecomePathless)
{
    g_Mock.m_DirectLayout = MOCK_DIRECT_PS5;
    g_Mock.m_DirectDeviceCount = 2;
    g_Mock.m_DirectProducts[1] = MAKELONG(0x045e, 0x028e);
    g_Mock.m_RawXInputOnlyProduct = g_Mock.m_DirectProducts[1];
    g_Mock.m_Connected[3] = true;
    g_Mock.m_DirectPathResult = DIERR_NOTINITIALIZED;
    Open();

    DWORD now = GetTickCount();
    PollDiscovery(now, 5);
    ASSERT_EQ(0U, m_Events.m_Connected[1]);
    const uint32_t scans = g_Mock.m_DirectEnumerations;
    g_Mock.m_DirectPathResult = DIERR_UNSUPPORTED;
    PollDiscovery(now, 1);
    const dmPlatform::Win32JoystickPacket* direct = dmPlatform::GetWin32JoystickPacket(1);
    ASSERT_TRUE(direct && !direct->m_IsXInput && direct->m_Buttons[0]);
    EXPECT_STREQ("030000004c050000e60c000000000000", direct->m_Guid);
    EXPECT_EQ(scans + 1, g_Mock.m_DirectEnumerations);

    PollDiscovery(now, 10);
    EXPECT_EQ(scans + 1, g_Mock.m_DirectEnumerations);
    EXPECT_EQ(g_Mock.m_CreateAttempts - 1, g_Mock.m_DirectReleases);
    EXPECT_EQ(1U, m_Events.m_Connected[0]);
    EXPECT_EQ(1U, m_Events.m_Connected[1]);
    EXPECT_EQ(0U, m_Events.m_Connected[2]);
    EXPECT_EQ(0U, m_Events.m_Disconnected[0]);
    EXPECT_EQ(0U, m_Events.m_Disconnected[1]);
}

// Both HID paths can become readable after retries expire without a change to the Raw Input list.
TEST_F(Win32JoystickDiscovery, LatePathsOnDeferredPair)
{
    g_Mock.m_DirectLayout = MOCK_DIRECT_XBOX;
    g_Mock.m_DirectDeviceCount = 2;
    g_Mock.m_Connected[3] = true;
    g_Mock.m_DirectPaths[0] = L"HID#VID_045E&PID_028E#A";
    g_Mock.m_DirectPaths[1] = L"HID#VID_045E&PID_028E&IG_00#B";
    g_Mock.m_PathResults[0] = g_Mock.m_PathResults[1] = DIERR_UNSUPPORTED;
    Open();

    DWORD now = GetTickCount();
    PollDiscovery(now, 5);
    const uint32_t scans = g_Mock.m_DirectEnumerations;
    PollDiscovery(now, 2);
    EXPECT_EQ(scans, g_Mock.m_DirectEnumerations);
    EXPECT_EQ(1U, m_Events.m_Connected[0]);
    EXPECT_EQ(0U, m_Events.m_Connected[1]);

    g_Mock.m_PathResults[0] = g_Mock.m_PathResults[1] = DI_OK;
    PollDiscovery(now, 1);
    const dmPlatform::Win32JoystickPacket* direct = dmPlatform::GetWin32JoystickPacket(1);
    EXPECT_TRUE(direct && !direct->m_IsXInput && direct->m_Buttons[0]);
    PollDiscovery(now, 5);
    EXPECT_EQ(scans + 1, g_Mock.m_DirectEnumerations);
    EXPECT_EQ(0U, m_Events.m_Disconnected[0]);
    EXPECT_EQ(1U, m_Events.m_Connected[1]);
    EXPECT_EQ(0U, m_Events.m_Disconnected[1]);
    EXPECT_EQ(0U, m_Events.m_Connected[2]);
}

void Win32JoystickDiscovery::CheckLateAliasPath(HRESULT initial_result, HRESULT retry_result)
{
    g_Mock.m_DirectLayout = MOCK_DIRECT_XBOX;
    g_Mock.m_DirectDeviceCount = 2;
    g_Mock.m_Connected[3] = true;
    g_Mock.m_DirectPaths[1] = L"HID#VID_045E&PID_028E&IG_00#B";
    g_Mock.m_PathResults[0] = DIERR_UNSUPPORTED;
    g_Mock.m_PathResults[1] = initial_result;
    Open();

    DWORD now = GetTickCount();
    PollDiscovery(now, 1);
    g_Mock.m_PathResults[1] = retry_result;
    PollDiscovery(now, 4);
    const uint32_t scans = g_Mock.m_DirectEnumerations;
    g_Mock.m_PathResults[1] = DIERR_NOTINITIALIZED;
    PollDiscovery(now, 1);
    EXPECT_EQ(scans, g_Mock.m_DirectEnumerations);
    EXPECT_EQ(0U, m_Events.m_Connected[1]);
    EXPECT_EQ(g_Mock.m_CreateAttempts, g_Mock.m_DirectReleases);

    g_Mock.m_PathResults[1] = DI_OK;
    PollDiscovery(now, 1);
    const dmPlatform::Win32JoystickPacket* direct = dmPlatform::GetWin32JoystickPacket(1);
    EXPECT_TRUE(direct && !direct->m_IsXInput && direct->m_Buttons[0]);
    EXPECT_EQ(1U, m_Events.m_Connected[0]);
    EXPECT_EQ(0U, m_Events.m_Disconnected[0]);
    EXPECT_EQ(1U, m_Events.m_Connected[1]);
    EXPECT_EQ(0U, m_Events.m_Connected[2]);
    EXPECT_EQ(g_Mock.m_CreateAttempts - 1, g_Mock.m_DirectReleases);
}

// Identifying just the XInput alias must release its neighbor even if that pad never supplies a path.
TEST_F(Win32JoystickDiscovery, LateAliasPathReleasesDeferredPad)
{
    CheckLateAliasPath(DIERR_UNSUPPORTED, DIERR_UNSUPPORTED);
}

// An alias still starting when retries expire must not hide a second controller with the same product ID.
TEST_F(Win32JoystickDiscovery, StartingAliasReleasesDeferredPad)
{
    CheckLateAliasPath(DIERR_NOTINITIALIZED, DIERR_NOTINITIALIZED);
}

// A path that starts initializing during retries must stay eligible for a later probe in either scan order.
TEST_F(Win32JoystickDiscovery, AliasStartsDuringPathRetries)
{
    g_Mock.m_ReverseDirectOrder = true;
    CheckLateAliasPath(DIERR_UNSUPPORTED, DIERR_NOTINITIALIZED);
}

// A Bluetooth filter can resolve two deferred devices even when neither has an open slot to recheck.
TEST_F(Win32JoystickDiscovery, LateFilterOnDeferredPair)
{
    g_Mock.m_DirectLayout = MOCK_DIRECT_XBOX;
    g_Mock.m_PathResults[0] = g_Mock.m_PathResults[1] = DIERR_UNSUPPORTED;
    g_Mock.m_DirectDeviceCount = 2;
    g_Mock.m_DirectPaths[1] = L"HID#VID_045E&PID_028E#B";
    g_Mock.m_Connected[3] = true;
    Open();
    Rescan(100);
    dmPlatform::Win32PollJoysticks(true, 3100);
    dmPlatform::Win32PollJoysticks(true, 6100);
    ASSERT_EQ(0U, m_Events.m_Connected[1]);
    const uint32_t scans = g_Mock.m_DirectEnumerations;
    dmPlatform::Win32PollJoysticks(true, 9100);
    EXPECT_EQ(scans, g_Mock.m_DirectEnumerations);

    g_Mock.m_PathResults[1] = DI_OK;
    g_Mock.m_XInputHidPath = g_Mock.m_DirectPaths[1];
    g_Mock.m_RawDeviceMask = 3;
    g_Mock.m_DirectDeviceCount = 0;
    dmPlatform::Win32PollJoysticks(true, 12100);
    g_Mock.m_DirectDeviceCount = 2;
    dmPlatform::Win32PollJoysticks(true, 15100);
    const dmPlatform::Win32JoystickPacket* legacy = dmPlatform::GetWin32JoystickPacket(1);
    EXPECT_TRUE(legacy && !legacy->m_IsXInput && legacy->m_Buttons[0]);
    EXPECT_EQ(1U, m_Events.m_Connected[1]);
    EXPECT_EQ(0U, m_Events.m_Disconnected[0]);
}

// A late filter needs its own recovery checks if DirectInput omits the pad after startup retries expired.
TEST_F(Win32JoystickDiscovery, LateFilterDuringPartialEnumeration)
{
    g_Mock.m_DirectLayout = MOCK_DIRECT_XBOX;
    g_Mock.m_PathResults[0] = DIERR_UNSUPPORTED;
    Open();
    g_Mock.m_Connected[3] = true;
    Rescan(100);
    dmPlatform::Win32PollJoysticks(true, 3100);
    g_Mock.m_RawQueryFailed = true;
    dmPlatform::Win32PollJoysticks(true, 6100);
    g_Mock.m_RawQueryFailed = false;
    dmPlatform::Win32PollJoysticks(true, 9100);
    ASSERT_EQ(1U, m_Events.m_Connected[1]);

    g_Mock.m_XInputHidPath = g_Mock.m_DirectPaths[0];
    g_Mock.m_RawDeviceMask = 1;
    g_Mock.m_DirectDeviceCount = 0;
    dmPlatform::Win32PollJoysticks(true, 12100);
    dmPlatform::Win32PollJoysticks(true, 15100);
    EXPECT_EQ(0U, m_Events.m_Disconnected[0]);
    g_Mock.m_DirectDeviceCount = 1;
    dmPlatform::Win32PollJoysticks(true, 18100);
    EXPECT_EQ(1U, m_Events.m_Disconnected[0]);
    EXPECT_EQ(0U, m_Events.m_Disconnected[1]);
}

// An XUSB device may have no corresponding Raw Input alias. It must not hide a second controller.
TEST_F(Win32JoystickDiscovery, PathlessNeighborOfXUSB)
{
    g_Mock.m_DirectLayout = MOCK_DIRECT_XBOX;
    g_Mock.m_Connected[3] = true;
    g_Mock.m_DirectDeviceCount = 2;
    static const GUID xusb = { 0xec87f1e3, 0xc13b, 0x4100, { 0xb5, 0xf7, 0x8b, 0x84, 0xd5, 0x42, 0x60, 0xcb } };
    g_Mock.m_DirectClasses[1] = xusb;
    g_Mock.m_PathResults[0] = DIERR_UNSUPPORTED;
    Open();
    const dmPlatform::Win32JoystickPacket* direct = dmPlatform::GetWin32JoystickPacket(1);
    ASSERT_TRUE(direct && !direct->m_IsXInput && direct->m_Buttons[0]);
    EXPECT_EQ(1U, m_Events.m_Connected[0]);
    EXPECT_EQ(1U, m_Events.m_Connected[1]);
    EXPECT_EQ(0U, m_Events.m_Connected[2]);
}

// An XUSB interface without a Raw collection cannot account for both matching XInput users.
TEST_F(Win32JoystickDiscovery, PathlessAliasBesideXUSB)
{
    g_Mock.m_DirectLayout = MOCK_DIRECT_XBOX;
    g_Mock.m_PathResults[0] = DIERR_UNSUPPORTED;
    g_Mock.m_RawListEmpty = true;
    Open();
    ASSERT_EQ(1U, m_Events.m_Connected[0]);

    g_Mock.m_RawListEmpty = false;
    g_Mock.m_RawDeviceMask = 1U;
    g_Mock.m_DirectDeviceCount = 2;
    g_Mock.m_DirectPaths[0] = L"HID#VID_045E&PID_028E&IG_00#A";
    static const GUID xusb = { 0xec87f1e3, 0xc13b, 0x4100, { 0xb5, 0xf7, 0x8b, 0x84, 0xd5, 0x42, 0x60, 0xcb } };
    g_Mock.m_DirectClasses[1] = xusb;
    g_Mock.m_Connected[0] = g_Mock.m_Connected[3] = true;
    g_Mock.m_XInputProduct[0] = 0x028e;
    Rescan(100);
    dmPlatform::Win32PollJoysticks(true, 3100);
    EXPECT_EQ(1U, m_Events.m_Disconnected[0]);
    EXPECT_FALSE(dmPlatform::GetWin32JoystickPacket(0));
    ASSERT_TRUE(dmPlatform::GetWin32JoystickPacket(1));
    ASSERT_TRUE(dmPlatform::GetWin32JoystickPacket(2));
}

// A HID path rejected at startup can become readable later. Retire only a verified alias.
TEST_F(Win32JoystickDiscovery, RecheckUnsupportedHidPath)
{
    g_Mock.m_DirectPathResult = DIERR_UNSUPPORTED;
    Open();
    ASSERT_EQ(1U, m_Events.m_Connected[0]);

    g_Mock.m_DirectPathResult = DI_OK;
    g_Mock.m_DirectPaths[0] = L"HID#VID_045E&PID_028E&IG_00#A";
    g_Mock.m_Connected[3] = true;
    g_Mock.m_State[3].Gamepad.wButtons = XINPUT_GAMEPAD_B;
    for (unsigned i = 1; i <= 2; ++i)
    {
        Rescan(i * 100);
        const dmPlatform::Win32JoystickPacket* packet = dmPlatform::GetWin32JoystickPacket(0);
        EXPECT_TRUE(packet && packet->m_IsXInput && packet->m_Buttons[1]);
        EXPECT_FALSE(dmPlatform::GetWin32JoystickPacket(1));
    }

    CheckContinuousPlayer(0);
    EXPECT_EQ(0U, m_Events.m_Connected[1]);
}

// An interface with no product ID must not take another device's identified XInput user.
TEST_F(Win32JoystickDiscovery, PreferIdentifiedHandoff)
{
    g_Mock.m_DirectButtonCount = 2;
    Open();
    DWORD now = GetTickCount();
    g_Mock.m_DirectLayout = MOCK_DIRECT_XBOX;
    g_Mock.m_DirectDeviceCount = 2;
    g_Mock.m_DirectStates[1].rgbButtons[1] = 0x80;
    Rescan(now);
    EXPECT_EQ(1U, m_Events.m_Connected[1]);

    g_Mock.m_DirectPaths[0] = L"HID#VID_045E&PID_02FD&IG_00#A";
    g_Mock.m_DirectPaths[1] = L"HID#VID_045E&PID_028E&IG_00#B";
    g_Mock.m_Connected[3] = true;
    g_Mock.m_State[3].Gamepad.wButtons = XINPUT_GAMEPAD_B;
    Rescan(now);
    PollDiscovery(now, 5);
    EXPECT_EQ(0U, m_Events.m_Disconnected[0]);
    CheckContinuousPlayer(1);

    g_Mock.m_Connected[1] = true;
    g_Mock.m_XInputProduct[1] = 0x02fd;
    g_Mock.m_State[1].Gamepad.wButtons = XINPUT_GAMEPAD_A;
    PollDiscovery(now, 5);
    const dmPlatform::Win32JoystickPacket* first = dmPlatform::GetWin32JoystickPacket(0);
    const dmPlatform::Win32JoystickPacket* second = dmPlatform::GetWin32JoystickPacket(1);
    EXPECT_TRUE(first && first->m_IsXInput && first->m_Buttons[0]);
    EXPECT_TRUE(second && second->m_IsXInput && second->m_Buttons[1]);
    EXPECT_EQ(0U, m_Events.m_Connected[2]);
}

// When two identical pads start in opposite orders, the first usable user must keep its slot and controls.
TEST_F(Win32JoystickDiscovery, IdenticalControllersWithDelayedUser)
{
    g_Mock.m_DirectDeviceCount = 2;
    g_Mock.m_DirectPaths[0] = L"\\\\?\\HID#VID_045E&PID_028E&IG_00#A";
    g_Mock.m_DirectPaths[1] = L"\\\\?\\HID#VID_045E&PID_028E&IG_00#B";
    g_Mock.m_Connected[0] = g_Mock.m_Connected[3] = true;
    g_Mock.m_XInputProduct[0] = g_Mock.m_XInputProduct[3];
    g_Mock.m_State[0].Gamepad.wButtons = XINPUT_GAMEPAD_A;
    g_Mock.m_State[3].Gamepad.wButtons = XINPUT_GAMEPAD_B;
    g_Mock.m_StateResult[0] = ERROR_DEVICE_NOT_CONNECTED;
    Open();
    const dmPlatform::Win32JoystickPacket* first = dmPlatform::GetWin32JoystickPacket(0);
    ASSERT_TRUE(first && first->m_IsXInput && first->m_Buttons[1]);
    EXPECT_FALSE(dmPlatform::GetWin32JoystickPacket(1));

    g_Mock.m_ReverseDirectOrder = true;
    Rescan(100);
    g_Mock.m_StateResult[0] = ERROR_SUCCESS;
    dmPlatform::Win32PollJoysticks(true, 3100);
    const dmPlatform::Win32JoystickPacket* second = dmPlatform::GetWin32JoystickPacket(1);
    ASSERT_TRUE(second && second->m_IsXInput && second->m_Buttons[0]);
    first = dmPlatform::GetWin32JoystickPacket(0);
    EXPECT_TRUE(first && first->m_Buttons[1]);
    EXPECT_EQ(1U, m_Events.m_Connected[0]);
    EXPECT_EQ(0U, m_Events.m_Disconnected[0]);
    EXPECT_EQ(1U, m_Events.m_Connected[1]);
    EXPECT_EQ(0U, g_Mock.m_DirectReads);

    g_Mock.m_Connected[3] = false;
    g_Mock.m_DirectDeviceCount = 1;
    Rescan(3200);
    EXPECT_FALSE(dmPlatform::GetWin32JoystickPacket(0));
    EXPECT_EQ(1U, m_Events.m_Disconnected[0]);
    EXPECT_EQ(0U, m_Events.m_Disconnected[1]);
    second = dmPlatform::GetWin32JoystickPacket(1);
    EXPECT_TRUE(second && second->m_Buttons[0]);

    g_Mock.m_Connected[3] = true;
    dmPlatform::Win32PollJoysticks(true, 6200);
    EXPECT_EQ(2U, m_Events.m_Connected[0]);
    EXPECT_EQ(1U, m_Events.m_Connected[1]);
    EXPECT_EQ(0U, m_Events.m_Connected[2]);
    first = dmPlatform::GetWin32JoystickPacket(0);
    EXPECT_TRUE(first && first->m_Buttons[1]);
}

// A partial list in the opposite order from the XInput users must never assign the surviving user twice.
TEST_F(Win32JoystickDiscovery, PartialStartupWithReversedUsers)
{
    g_Mock.m_DirectLayout = MOCK_DIRECT_XBOX;
    g_Mock.m_DirectDeviceCount = 1;
    g_Mock.m_DirectButtonCount = 2;
    g_Mock.m_DirectPaths[0] = L"HID#VID_045E&PID_028E&IG_00#A";
    g_Mock.m_DirectPaths[1] = L"HID#VID_045E&PID_028E&IG_00#B";
    g_Mock.m_DirectStates[1].rgbButtons[1] = 0x80;
    g_Mock.m_XInputProduct[0] = g_Mock.m_XInputProduct[3];
    g_Mock.m_Connected[0] = g_Mock.m_Connected[3] = true;
    g_Mock.m_State[0].Gamepad.wButtons = XINPUT_GAMEPAD_B;
    g_Mock.m_State[3].Gamepad.wButtons = XINPUT_GAMEPAD_A;
    Open();
    const dmPlatform::Win32JoystickPacket* first = dmPlatform::GetWin32JoystickPacket(0);
    const dmPlatform::Win32JoystickPacket* second = dmPlatform::GetWin32JoystickPacket(1);
    ASSERT_TRUE(first && first->m_IsXInput && first->m_Buttons[1]);
    ASSERT_TRUE(second && second->m_IsXInput && second->m_Buttons[0]);

    g_Mock.m_Connected[3] = false;
    g_Mock.m_DirectDeviceCount = 2;
    g_Mock.m_ReverseDirectOrder = true;
    g_Mock.m_DirectRead = DIERR_INPUTLOST;
    g_Mock.m_FailCreateAttempt = g_Mock.m_CreateAttempts + 1;
    Rescan(100);
    ASSERT_EQ(1U, m_Events.m_Disconnected[1]);
    g_Mock.m_DirectRead = DI_OK;
    for (unsigned i = 1; i <= 100; ++i)
    {
        dmPlatform::Win32PollJoysticks(true, 100 + 3000 * i);
        ASSERT_TRUE(first->m_Buttons[1] && !first->m_Buttons[0] && !first->m_InputLost);
        ASSERT_FALSE(dmPlatform::GetWin32JoystickPacket(1));
    }

    g_Mock.m_Connected[3] = true;
    dmPlatform::Win32PollJoysticks(true, 303100);
    second = dmPlatform::GetWin32JoystickPacket(1);
    ASSERT_TRUE(second && second->m_IsXInput && second->m_Buttons[0] && !second->m_Buttons[1]);
    EXPECT_EQ(1U, m_Events.m_Connected[0]);
    EXPECT_EQ(0U, m_Events.m_Disconnected[0]);
    EXPECT_EQ(2U, m_Events.m_Connected[1]);
    EXPECT_EQ(0U, m_Events.m_Connected[2]);
    EXPECT_EQ(0U, g_Mock.m_DirectReads);
}

// An unsupported identity function must not delay two ready users, even with missing or reordered aliases.
TEST_F(Win32JoystickDiscovery, UnsupportedExtendedCapabilitiesPair)
{
    g_Mock.m_DirectDeviceCount = 2;
    g_Mock.m_DirectPaths[0] = L"HID#VID_045E&PID_028E&IG_00#A";
    g_Mock.m_DirectPaths[1] = L"HID#VID_045E&PID_028E&IG_00#B";
    g_Mock.m_DirectPaths[2] = L"HID#VID_045E&PID_028E&IG_00#C";
    g_Mock.m_XInputProduct[3] = 0;
    g_Mock.m_MissingIdentityResult = ERROR_NOT_SUPPORTED;
    Open();
    ASSERT_FALSE(dmPlatform::GetWin32JoystickPacket(0));

    g_Mock.m_Connected[0] = g_Mock.m_Connected[3] = true;
    g_Mock.m_State[0].Gamepad.wButtons = XINPUT_GAMEPAD_B;
    g_Mock.m_State[3].Gamepad.wButtons = XINPUT_GAMEPAD_A;
    dmPlatform::Win32PollJoysticks(true, 3100);
    ASSERT_EQ(1U, m_Events.m_Connected[1]);

    g_Mock.m_Connected[2] = true;
    g_Mock.m_State[2].Gamepad.wButtons = XINPUT_GAMEPAD_X;
    g_Mock.m_ReverseDirectOrder = true;
    const uint32_t counts[] = { 0, 1, 3 };
    for (uint32_t i = 0; i < DM_ARRAY_SIZE(counts); ++i)
    {
        g_Mock.m_DirectDeviceCount = counts[i];
        Rescan(3200 + i);
        const dmPlatform::Win32JoystickPacket* first = dmPlatform::GetWin32JoystickPacket(0);
        const dmPlatform::Win32JoystickPacket* second = dmPlatform::GetWin32JoystickPacket(1);
        const dmPlatform::Win32JoystickPacket* third = dmPlatform::GetWin32JoystickPacket(2);
        ASSERT_TRUE(first && first->m_IsXInput && first->m_Buttons[1]);
        ASSERT_TRUE(second && second->m_IsXInput && second->m_Buttons[0]);
        ASSERT_TRUE(third && third->m_IsXInput && third->m_Buttons[2]);
    }

    for (uint32_t i = 0; i < 3; ++i)
    {
        EXPECT_EQ(1U, m_Events.m_Connected[i]);
        EXPECT_EQ(0U, m_Events.m_Disconnected[i]);
    }

    EXPECT_EQ(0U, m_Events.m_Connected[3]);
    EXPECT_EQ(0U, g_Mock.m_DirectReads);
}

// Late IDs, a delayed first sample and a replacement must not move or release an unrelated held button.
TEST_F(Win32JoystickDiscovery, MixedControllersWithDelayedIdentity)
{
    g_Mock.m_DirectDeviceCount = 3;
    g_Mock.m_DirectLayout = MOCK_DIRECT_XBOX;
    g_Mock.m_DirectPaths[1] = L"\\\\?\\HID#VID_045E&PID_028E&IG_00#A";
    g_Mock.m_DirectPaths[2] = L"\\\\?\\HID#VID_045E&PID_02FD&IG_00#B";
    g_Mock.m_DirectProducts[2] = MAKELONG(0x045e, 0x02fd);
    g_Mock.m_Connected[0] = g_Mock.m_Connected[3] = true;
    g_Mock.m_XInputProduct[3] = 0;
    g_Mock.m_State[3].Gamepad.wButtons = XINPUT_GAMEPAD_B;
    g_Mock.m_State[0].Gamepad.wButtons = XINPUT_GAMEPAD_X;
    g_Mock.m_StateResult[0] = ERROR_DEVICE_NOT_CONNECTED;
    Open();
    ASSERT_EQ(1U, m_Events.m_Connected[1]);
    ASSERT_EQ(0U, m_Events.m_Connected[2]);

    g_Mock.m_ReverseDirectOrder = true;
    g_Mock.m_MissingIdentityResult = ERROR_NOT_READY;
    Rescan(100);
    g_Mock.m_MissingIdentityResult = ERROR_NOT_SUPPORTED;
    g_Mock.m_XInputProduct[0] = 0x02fd;
    g_Mock.m_XInputProduct[3] = 0x028e;
    g_Mock.m_StateResult[0] = ERROR_SUCCESS;
    dmPlatform::Win32PollJoysticks(true, 3100);
    const dmPlatform::Win32JoystickPacket* first = dmPlatform::GetWin32JoystickPacket(0);
    const dmPlatform::Win32JoystickPacket* direct = dmPlatform::GetWin32JoystickPacket(1);
    const dmPlatform::Win32JoystickPacket* second = dmPlatform::GetWin32JoystickPacket(2);
    ASSERT_TRUE(first && first->m_IsXInput && first->m_Buttons[1]);
    ASSERT_TRUE(direct && !direct->m_IsXInput && direct->m_Buttons[0]);
    ASSERT_TRUE(second && second->m_IsXInput && second->m_Buttons[2]);
    EXPECT_STREQ("030000005e040000fd02000000000000", second->m_Guid);
    EXPECT_EQ(1U, m_Events.m_Connected[0]);

    g_Mock.m_DirectEnumResult = DIERR_GENERIC;
    g_Mock.m_XInputProduct[3] = 0x1234;
    g_Mock.m_State[3].Gamepad.wButtons = XINPUT_GAMEPAD_Y;
    Rescan(3200);
    first = dmPlatform::GetWin32JoystickPacket(0);
    ASSERT_TRUE(first && first->m_Buttons[3] && !first->m_Buttons[1]);
    EXPECT_EQ(1U, m_Events.m_Disconnected[0]);
    EXPECT_EQ(2U, m_Events.m_Connected[0]);

    g_Mock.m_DirectEnumResult = DI_OK;
    g_Mock.m_Connected[0] = false;
    dmPlatform::Win32PollJoysticks(true, 6200);
    EXPECT_FALSE(dmPlatform::GetWin32JoystickPacket(2));
    EXPECT_EQ(1U, m_Events.m_Disconnected[2]);
    EXPECT_EQ(1U, m_Events.m_Connected[2]);
    EXPECT_EQ(0U, m_Events.m_Connected[3]);
    EXPECT_EQ(1U, m_Events.m_Connected[1]);
    EXPECT_EQ(0U, m_Events.m_Disconnected[1]);
    direct = dmPlatform::GetWin32JoystickPacket(1);
    first = dmPlatform::GetWin32JoystickPacket(0);
    EXPECT_TRUE(direct && direct->m_Buttons[0]);
    EXPECT_TRUE(first && first->m_Buttons[3]);
}

// Missing product IDs and late, reordered or incomplete DirectInput lists must not disturb four live users.
TEST_F(Win32JoystickDiscovery, LateInterfacesWithoutHardwareIds)
{
    g_Mock.m_DirectDeviceCount = 0;
    for (DWORD i = 0; i < XUSER_MAX_COUNT; ++i)
    {
        g_Mock.m_Connected[i] = true;
        g_Mock.m_XInputProduct[i] = 0;
        g_Mock.m_State[i].Gamepad.wButtons = XINPUT_GAMEPAD_A << i;
        g_Mock.m_DirectPaths[i] = L"\\\\?\\HID#VID_045E&PID_028E&IG_00#pad";
    }

    Open();
    const uint32_t counts[] = { 1, 3, 0, 4, 2, 4 };
    for (unsigned i = 0; i < DM_ARRAY_SIZE(counts); ++i)
    {
        g_Mock.m_DirectDeviceCount = counts[i];
        g_Mock.m_ReverseDirectOrder = !g_Mock.m_ReverseDirectOrder;
        Rescan(100 + i);
        for (DWORD user = 0; user < XUSER_MAX_COUNT; ++user)
        {
            const dmPlatform::Win32JoystickPacket* packet = dmPlatform::GetWin32JoystickPacket(user);
            ASSERT_TRUE(packet && packet->m_IsXInput && packet->m_Buttons[user]);
            EXPECT_EQ(1U, m_Events.m_Connected[user]);
            EXPECT_EQ(0U, m_Events.m_Disconnected[user]);
        }

        EXPECT_EQ(0U, m_Events.m_Connected[XUSER_MAX_COUNT]);
        EXPECT_EQ(0U, g_Mock.m_DirectReads);
        EXPECT_EQ(g_Mock.m_CreateAttempts, g_Mock.m_DirectReleases);
    }

    // Remove users in reverse order without notifications while their aliases are still listed.
    DWORD now = 3105;
    for (DWORD remaining = XUSER_MAX_COUNT; remaining > 0; --remaining)
    {
        DWORD removed = remaining - 1;
        g_Mock.m_Connected[removed] = false;
        dmPlatform::Win32PollJoysticks(true, now);
        now += 3000;
        EXPECT_FALSE(dmPlatform::GetWin32JoystickPacket(removed));
        EXPECT_EQ(1U, m_Events.m_Disconnected[removed]);
        for (DWORD user = 0; user < removed; ++user)
        {
            const dmPlatform::Win32JoystickPacket* packet = dmPlatform::GetWin32JoystickPacket(user);
            ASSERT_TRUE(packet && packet->m_IsXInput && packet->m_Buttons[user]);
            EXPECT_EQ(1U, m_Events.m_Connected[user]);
            EXPECT_EQ(0U, m_Events.m_Disconnected[user]);
        }
    }
}

// A failed filter lookup on a markerless Bluetooth interface must not publish a persistent duplicate.
TEST_F(Win32JoystickDiscovery, RetryBluetoothFilter)
{
    g_Mock.m_DirectDeviceCount = 0;
    g_Mock.m_Connected[3] = true;
    Open();
    g_Mock.m_DirectDeviceCount = 1;
    g_Mock.m_XInputHidPath = g_Mock.m_DirectPaths[0];
    g_Mock.m_FilterLookupFailed = true;
    Rescan(100);
    ASSERT_EQ(1U, g_Mock.m_DirectReleases);
    EXPECT_EQ(0U, m_Events.m_Connected[1]);

    g_Mock.m_FilterLookupFailed = false;
    dmPlatform::Win32PollJoysticks(true, 3100);
    EXPECT_EQ(2U, g_Mock.m_DirectReleases);
    Rescan(3200);
    EXPECT_EQ(3U, g_Mock.m_DirectReleases);
    EXPECT_EQ(0U, g_Mock.m_DirectReads);
    EXPECT_EQ(0U, m_Events.m_Connected[1]);
    EXPECT_EQ(0U, m_Events.m_Disconnected[0]);
}

// A real DirectInput controller must become usable after a failed lookup confirms no XInput filter.
TEST_F(Win32JoystickDiscovery, RetryDirectInputFilter)
{
    g_Mock.m_DirectDeviceCount = 0;
    Open();
    g_Mock.m_DirectDeviceCount = 1;
    g_Mock.m_FilterLookupFailed = true;
    Rescan(100);
    ASSERT_EQ(0U, m_Events.m_Connected[0]);
    g_Mock.m_FilterLookupFailed = false;
    dmPlatform::Win32PollJoysticks(true, 3100);
    const dmPlatform::Win32JoystickPacket* packet = dmPlatform::GetWin32JoystickPacket(0);
    ASSERT_TRUE(packet && !packet->m_IsXInput && packet->m_Buttons[0]);
    dmPlatform::Win32PollJoysticks(true, 6100);
    EXPECT_EQ(2U, g_Mock.m_CreateAttempts);
    EXPECT_EQ(1U, m_Events.m_Connected[0]);
}

// A permanently unreadable filter must not start an unbounded scan loop or publish an unverified pad.
TEST_F(Win32JoystickDiscovery, StopRetryOnPersistentFilterError)
{
    g_Mock.m_DirectDeviceCount = 0;
    Open();
    g_Mock.m_DirectDeviceCount = 1;
    g_Mock.m_FilterLookupFailed = true;
    Rescan(100);
    DWORD now = 100;
    PollDiscovery(now, 2);
    EXPECT_EQ(3U, g_Mock.m_CreateAttempts);
    const uint32_t scans = g_Mock.m_DirectEnumerations;
    PollDiscovery(now, 5);
    EXPECT_EQ(scans, g_Mock.m_DirectEnumerations);
    EXPECT_EQ(g_Mock.m_CreateAttempts, g_Mock.m_DirectReleases);
    EXPECT_EQ(0U, m_Events.m_Connected[0]);

    // The filter service can recover without a new device notification.
    g_Mock.m_FilterLookupFailed = false;
    PollDiscovery(now, 1);
    const dmPlatform::Win32JoystickPacket* packet = dmPlatform::GetWin32JoystickPacket(0);
    EXPECT_TRUE(packet && !packet->m_IsXInput && packet->m_Buttons[0]);
    PollDiscovery(now, 5);
    EXPECT_EQ(scans + 1, g_Mock.m_DirectEnumerations);
    EXPECT_EQ(1U, m_Events.m_Connected[0]);
}

// A temporarily unavailable device path must be retried without publishing a duplicate in the meantime.
TEST_F(Win32JoystickDiscovery, RetryDirectInputPath)
{
    g_Mock.m_Connected[3] = true;
    g_Mock.m_DirectDeviceCount = 0;
    Open();
    g_Mock.m_DirectDeviceCount = 1;
    g_Mock.m_DirectPathResult = DIERR_NOTINITIALIZED;
    Rescan(100);
    EXPECT_EQ(1U, g_Mock.m_DirectReleases);
    EXPECT_EQ(0U, m_Events.m_Connected[1]);

    g_Mock.m_DirectPathResult = DI_OK;
    g_Mock.m_DirectPaths[0] = L"";
    dmPlatform::Win32PollJoysticks(true, 3100);
    EXPECT_EQ(2U, g_Mock.m_DirectReleases);
    EXPECT_EQ(0U, m_Events.m_Connected[1]);

    g_Mock.m_DirectPaths[0] = L"\\\\?\\HID#VID_045E&PID_028E&IG_00#pad";
    dmPlatform::Win32PollJoysticks(true, 6100);
    dmPlatform::Win32PollJoysticks(true, 9100);
    EXPECT_EQ(3U, g_Mock.m_CreateAttempts);
    EXPECT_EQ(3U, g_Mock.m_DirectReleases);
    EXPECT_EQ(0U, g_Mock.m_DirectReads);
    EXPECT_EQ(0U, m_Events.m_Connected[1]);
    EXPECT_EQ(0U, m_Events.m_Disconnected[0]);
}

// A HID arrival can precede a successful but empty DirectInput list. No second notification is guaranteed.
TEST_F(Win32JoystickDiscovery, ArrivalBeforeDirectInputReady)
{
    g_Mock.m_DirectDeviceCount = 0;
    g_Mock.m_DirectLayout = MOCK_DIRECT_PS5;
    Open();
    NotifyArrival();
    dmPlatform::Win32PollJoysticks(true, 100);
    ASSERT_EQ(2U, g_Mock.m_DirectEnumerations);
    ASSERT_EQ(0U, m_Events.m_Connected[0]);

    g_Mock.m_DirectDeviceCount = 1;
    dmPlatform::Win32PollJoysticks(true, 3099);
    EXPECT_EQ(2U, g_Mock.m_DirectEnumerations);
    dmPlatform::Win32PollJoysticks(true, 3100);
    const dmPlatform::Win32JoystickPacket* packet = dmPlatform::GetWin32JoystickPacket(0);
    EXPECT_TRUE(packet && !packet->m_IsXInput && packet->m_Buttons[0]);
    EXPECT_EQ(1U, m_Events.m_Connected[0]);
    dmPlatform::Win32PollJoysticks(true, 6100);
    dmPlatform::Win32PollJoysticks(true, 9100);
    EXPECT_EQ(3U, g_Mock.m_DirectEnumerations);
    EXPECT_EQ(1U, m_Events.m_Connected[0]);
}

// An arrival during a scheduled scan must still get a later check, even on a DirectInput-only machine.
TEST_F(Win32JoystickDiscovery, ArrivalDuringDirectInputRetry)
{
    g_Mock.m_XInputAvailable = false;
    g_Mock.m_DirectDeviceCount = 0;
    Open();
    NotifyArrival();
    dmPlatform::Win32PollJoysticks(true, 100);
    g_Mock.m_DirectDeviceCount = 1;
    NotifyArrival();
    SendMessageW(dmPlatform::GetWindowsHWND(m_Window), WM_DEVICECHANGE, DBT_DEVNODES_CHANGED, 0);
    dmPlatform::Win32PollJoysticks(true, 3100);
    ASSERT_EQ(1U, m_Events.m_Connected[0]);
    ASSERT_EQ(0U, m_Events.m_Connected[1]);

    g_Mock.m_DirectDeviceCount = 2;
    dmPlatform::Win32PollJoysticks(true, 6100);
    EXPECT_EQ(1U, m_Events.m_Connected[1]);
    dmPlatform::Win32PollJoysticks(true, 9100);
    EXPECT_EQ(4U, g_Mock.m_DirectEnumerations);
    EXPECT_EQ(1U, m_Events.m_Connected[0]);
    EXPECT_EQ(0U, m_Events.m_Disconnected[0]);
}

// The previous arrival's deadline may be too early to catch a second pad. Keep both timer checks.
TEST_F(Win32JoystickDiscovery, ArrivalJustBeforeRetry)
{
    g_Mock.m_DirectDeviceCount = 0;
    Open();
    NotifyArrival();
    dmPlatform::Win32PollJoysticks(true, 100);
    NotifyArrival();
    dmPlatform::Win32PollJoysticks(true, 3099);
    g_Mock.m_DirectDeviceCount = 1;
    dmPlatform::Win32PollJoysticks(true, 3100);
    EXPECT_EQ(1U, m_Events.m_Connected[0]);
    g_Mock.m_DirectDeviceCount = 2;
    dmPlatform::Win32PollJoysticks(true, 6100);
    EXPECT_EQ(1U, m_Events.m_Connected[1]);
    dmPlatform::Win32PollJoysticks(true, 9100);
    EXPECT_EQ(5U, g_Mock.m_DirectEnumerations);
}

// A failed path query can be followed by an empty list while a DirectInput pad is still starting.
TEST_F(Win32JoystickDiscovery, RetryAfterEmptyEnumeration)
{
    g_Mock.m_Connected[3] = true;
    g_Mock.m_State[3].Gamepad.wButtons = XINPUT_GAMEPAD_B;
    g_Mock.m_DirectDeviceCount = 0;
    Open();
    g_Mock.m_DirectDeviceCount = 1;
    g_Mock.m_DirectPathResult = DIERR_NOTINITIALIZED;
    Rescan(100);
    g_Mock.m_DirectDeviceCount = 0;
    dmPlatform::Win32PollJoysticks(true, 3100);
    EXPECT_EQ(0U, m_Events.m_Connected[1]);

    g_Mock.m_DirectDeviceCount = 1;
    g_Mock.m_DirectPathResult = DI_OK;
    dmPlatform::Win32PollJoysticks(true, 6100);
    const dmPlatform::Win32JoystickPacket* direct = dmPlatform::GetWin32JoystickPacket(1);
    ASSERT_TRUE(direct && !direct->m_IsXInput && direct->m_Buttons[0]);
    dmPlatform::Win32PollJoysticks(true, 9100);
    EXPECT_EQ(4U, g_Mock.m_DirectEnumerations);
    EXPECT_EQ(1U, m_Events.m_Connected[1]);
    EXPECT_EQ(1U, m_Events.m_Connected[0]);
    EXPECT_EQ(0U, m_Events.m_Disconnected[0]);
    const dmPlatform::Win32JoystickPacket* first = dmPlatform::GetWin32JoystickPacket(0);
    EXPECT_TRUE(first && first->m_IsXInput && first->m_Buttons[1]);
}

// A filtered XInput interface must not cancel the retry for a different pad missing from a partial list.
TEST_F(Win32JoystickDiscovery, RetryAfterAliasOnlyEnumeration)
{
    g_Mock.m_Connected[3] = true;
    g_Mock.m_DirectDeviceCount = 0;
    Open();
    g_Mock.m_DirectDeviceCount = 2;
    g_Mock.m_DirectLayout = MOCK_DIRECT_PS5;
    g_Mock.m_DirectProducts[0] = MAKELONG(0x045e, 0x028e);
    g_Mock.m_DirectPaths[0] = L"\\\\?\\HID#VID_045E&PID_028E&IG_00#xbox";
    g_Mock.m_DirectPaths[1] = L"\\\\?\\HID#VID_054C&PID_0CE6&MI_00#ps5";
    g_Mock.m_DirectStates[1].rgbButtons[0] = 0x80;
    // Enumerate the alias last so remembering only the last failure would end the retry too early.
    g_Mock.m_ReverseDirectOrder = true;
    g_Mock.m_DirectPathResult = DIERR_NOTINITIALIZED;
    Rescan(100);
    ASSERT_EQ(2U, g_Mock.m_DirectReleases);
    ASSERT_EQ(0U, m_Events.m_Connected[1]);

    g_Mock.m_DirectPathResult = DI_OK;
    g_Mock.m_DirectDeviceCount = 1;
    dmPlatform::Win32PollJoysticks(true, 3100);
    EXPECT_EQ(0U, m_Events.m_Connected[1]);

    g_Mock.m_DirectDeviceCount = 2;
    dmPlatform::Win32PollJoysticks(true, 6100);
    const dmPlatform::Win32JoystickPacket* direct = dmPlatform::GetWin32JoystickPacket(1);
    EXPECT_TRUE(direct && !direct->m_IsXInput && direct->m_Buttons[0]);
    EXPECT_STREQ("030000004c050000e60c000000000000", direct ? direct->m_Guid : 0);
    dmPlatform::Win32PollJoysticks(true, 9100);
    EXPECT_EQ(4U, g_Mock.m_DirectEnumerations);
    EXPECT_EQ(1U, m_Events.m_Connected[0]);
    EXPECT_EQ(0U, m_Events.m_Disconnected[0]);
    EXPECT_EQ(1U, m_Events.m_Connected[1]);
    EXPECT_EQ(0U, m_Events.m_Connected[2]);
}

// A second, smaller list of failures cannot turn the original two failures into a single resolved alias.
TEST_F(Win32JoystickDiscovery, RetryAfterRepeatedPartialFailure)
{
    g_Mock.m_Connected[3] = true;
    g_Mock.m_DirectDeviceCount = 0;
    Open();
    g_Mock.m_DirectDeviceCount = 2;
    g_Mock.m_DirectPaths[0] = L"\\\\?\\HID#VID_045E&PID_028E&IG_00#xbox";
    g_Mock.m_DirectPathResult = DIERR_NOTINITIALIZED;
    Rescan(100);
    g_Mock.m_DirectDeviceCount = 1;
    Rescan(200);

    g_Mock.m_DirectPathResult = DI_OK;
    dmPlatform::Win32PollJoysticks(true, 3100);
    EXPECT_EQ(0U, m_Events.m_Connected[1]);
    g_Mock.m_DirectDeviceCount = 2;
    dmPlatform::Win32PollJoysticks(true, 6100);
    const dmPlatform::Win32JoystickPacket* packet = dmPlatform::GetWin32JoystickPacket(1);
    ASSERT_TRUE(packet && !packet->m_IsXInput);
    EXPECT_EQ(1U, m_Events.m_Connected[1]);
    EXPECT_EQ(0U, m_Events.m_Disconnected[0]);
}

// Device notifications while a pad is starting must not use up or postpone either timed scan.
TEST_F(Win32JoystickDiscovery, RetryAfterDeviceChangeBurst)
{
    g_Mock.m_Connected[3] = true;
    g_Mock.m_DirectDeviceCount = 0;
    Open();
    g_Mock.m_DirectDeviceCount = 2;
    g_Mock.m_DirectPaths[0] = L"\\\\?\\HID#VID_045E&PID_028E&IG_00#xbox";
    g_Mock.m_DirectPathResult = DIERR_NOTINITIALIZED;
    Rescan(100);
    g_Mock.m_DirectDeviceCount = 1;
    g_Mock.m_DirectPathResult = DI_OK;
    Rescan(200);
    Rescan(300);
    ASSERT_EQ(0U, m_Events.m_Connected[1]);
    dmPlatform::Win32PollJoysticks(true, 3100);
    EXPECT_EQ(5U, g_Mock.m_DirectEnumerations);

    g_Mock.m_DirectDeviceCount = 2;
    dmPlatform::Win32PollJoysticks(true, 6100);
    EXPECT_EQ(1U, m_Events.m_Connected[1]);
    EXPECT_EQ(0U, m_Events.m_Disconnected[0]);
    dmPlatform::Win32PollJoysticks(true, 9100);
    EXPECT_EQ(6U, g_Mock.m_DirectEnumerations);
}

// When only one open failed, resolving a different instance of the same model cannot finish its retry.
TEST_F(Win32JoystickDiscovery, RetryMissingInstanceOfSameModel)
{
    g_Mock.m_Connected[3] = true;
    g_Mock.m_DirectDeviceCount = 0;
    Open();
    g_Mock.m_DirectDeviceCount = 2;
    g_Mock.m_DirectLayout = MOCK_DIRECT_XBOX;
    g_Mock.m_DirectPaths[0] = L"\\\\?\\HID#VID_045E&PID_028E&IG_00#xbox";
    g_Mock.m_FailCreateAttempt = 2;
    Rescan(100);
    EXPECT_EQ(0U, m_Events.m_Connected[1]);

    g_Mock.m_DirectDeviceCount = 1;
    dmPlatform::Win32PollJoysticks(true, 3100);
    EXPECT_EQ(0U, m_Events.m_Connected[1]);
    g_Mock.m_DirectDeviceCount = 2;
    dmPlatform::Win32PollJoysticks(true, 6100);
    const dmPlatform::Win32JoystickPacket* direct = dmPlatform::GetWin32JoystickPacket(1);
    EXPECT_TRUE(direct && !direct->m_IsXInput);
    EXPECT_EQ(1U, m_Events.m_Connected[1]);
    EXPECT_EQ(1U, m_Events.m_Connected[0]);
    EXPECT_EQ(0U, m_Events.m_Disconnected[0]);
}

// A newly failing B must get its own attempts even when B is enumerated before the recovering A.
TEST_F(Win32JoystickDiscovery, NewFailureDuringRecovery)
{
    g_Mock.m_DirectDeviceCount = 0;
    Open();
    g_Mock.m_DirectDeviceCount = 1;
    g_Mock.m_DirectPaths[0] = L"";
    Rescan(100);
    dmPlatform::Win32PollJoysticks(true, 3100);
    ASSERT_EQ(0U, m_Events.m_Connected[0]);

    g_Mock.m_ReverseDirectOrder = true;
    g_Mock.m_DirectDeviceCount = 2;
    g_Mock.m_DirectPaths[0] = L"HID#VID_054C&PID_0CE6#A";
    g_Mock.m_DirectPaths[1] = L"";
    Rescan(3500);
    ASSERT_EQ(1U, m_Events.m_Connected[0]);
    dmPlatform::Win32PollJoysticks(true, 6100);
    ASSERT_EQ(0U, m_Events.m_Connected[1]);

    g_Mock.m_DirectPaths[1] = L"HID#VID_054C&PID_0CE6#B";
    dmPlatform::Win32PollJoysticks(true, 9100);
    EXPECT_EQ(1U, m_Events.m_Connected[1]);
    EXPECT_EQ(1U, m_Events.m_Connected[0]);
    EXPECT_EQ(0U, m_Events.m_Disconnected[0]);
    const uint32_t scans = g_Mock.m_DirectEnumerations;
    dmPlatform::Win32PollJoysticks(true, 12100);
    EXPECT_EQ(scans, g_Mock.m_DirectEnumerations);
}

// A single failed CreateDevice for a new instance on the last timer tick must not be forgotten.
TEST_F(Win32JoystickDiscovery, NewOpenOnLastRetry)
{
    g_Mock.m_DirectDeviceCount = 0;
    Open();
    g_Mock.m_DirectDeviceCount = 1;
    g_Mock.m_FilterLookupFailed = true;
    Rescan(100);
    dmPlatform::Win32PollJoysticks(true, 3100);
    ASSERT_EQ(0U, m_Events.m_Connected[0]);

    g_Mock.m_FilterLookupFailed = false;
    g_Mock.m_DirectDeviceCount = 2;
    g_Mock.m_ReverseDirectOrder = true;
    g_Mock.m_FailCreateAttempt = g_Mock.m_CreateAttempts + 1;
    Rescan(6100);
    ASSERT_EQ(1U, m_Events.m_Connected[0]);
    ASSERT_EQ(0U, m_Events.m_Connected[1]);
    dmPlatform::Win32PollJoysticks(true, 9100);
    EXPECT_EQ(1U, m_Events.m_Connected[1]);
    EXPECT_EQ(1U, m_Events.m_Connected[0]);
}

// A controller can remain listed while Windows initializes it across several discovery passes.
TEST_F(Win32JoystickDiscovery, SlowDirectInputStartup)
{
    g_Mock.m_DirectDeviceCount = 0;
    Open();
    g_Mock.m_DirectDeviceCount = 1;
    g_Mock.m_DirectPathResult = DIERR_NOTINITIALIZED;
    Rescan(100);
    dmPlatform::Win32PollJoysticks(true, 3100);
    dmPlatform::Win32PollJoysticks(true, 6100);
    ASSERT_EQ(0U, m_Events.m_Connected[0]);
    g_Mock.m_DirectPathResult = DI_OK;
    dmPlatform::Win32PollJoysticks(true, 9100);
    EXPECT_EQ(1U, m_Events.m_Connected[0]);
    const uint32_t scans = g_Mock.m_DirectEnumerations;
    dmPlatform::Win32PollJoysticks(true, 12100);
    EXPECT_EQ(scans, g_Mock.m_DirectEnumerations);
}

static HRESULT STDMETHODCALLTYPE FailFirstDeviceSetup(IDirectInputDevice8W* device, LPCDIDATAFORMAT)
{
    return device == &g_Mock.m_DirectDevices[0] ? DIERR_GENERIC : DI_OK;
}

// A failed setup of the filtered interface must leave the anonymous XInput player first, even before the retry.
TEST_F(Win32JoystickDiscovery, AnonymousUserWithFailedFallback)
{
    g_Mock.m_DeviceVTable.SetDataFormat = FailFirstDeviceSetup;
    g_Mock.m_ExtendedAvailable = false;
    g_Mock.m_DirectPaths[0] = L"HID#PAD&IG_00#A";
    g_Mock.m_DirectPaths[1] = L"HID#PAD#B";
    g_Mock.m_DirectPaths[2] = L"HID#PAD#C";
    g_Mock.m_DirectProducts[1] = MAKELONG(0x1234, 0x5692);
    g_Mock.m_DirectProducts[2] = MAKELONG(0x1234, 0x5693);
    g_Mock.m_Connected[0] = true;
    g_Mock.m_State[0].Gamepad.wButtons = XINPUT_GAMEPAD_A;
    g_Mock.m_DirectStates[1].rgbButtons[1] = 0x80;
    g_Mock.m_DirectStates[2].rgbButtons[2] = 0x80;
    DWORD now = OpenPlayers(*this, 3);
    for (unsigned frame = 0; frame < 3; ++frame)
    {
        if (frame)
        {
            PollDiscovery(now, 1);
        }

        for (unsigned slot = 0; slot < 3; ++slot)
        {
            const dmPlatform::Win32JoystickPacket* packet = dmPlatform::GetWin32JoystickPacket(slot);
            EXPECT_TRUE(packet && packet->m_Buttons[slot]);
            EXPECT_TRUE(packet && ((slot == 0) == (bool)packet->m_IsXInput));
            EXPECT_EQ(1U, m_Events.m_Connected[slot]);
            EXPECT_EQ(0U, m_Events.m_Disconnected[slot]);
        }

        EXPECT_EQ(0U, m_Events.m_Connected[3]);
    }
}

// A known hotplug can play immediately. An anonymous user beside a live pad gets one ownership recheck.
TEST_F(Win32JoystickDiscovery, HotplugWithFailedFallback)
{
    for (unsigned identified = 0; identified < 2; ++identified)
    {
        if (identified)
        {
            TearDown();
            SetUp();
        }

        g_Mock.m_DeviceVTable.SetDataFormat = FailFirstDeviceSetup;
        g_Mock.m_DirectPaths[0] = L"HID#PAD&IG_00#A";
        g_Mock.m_DirectPaths[1] = L"HID#PAD#B";
        g_Mock.m_DirectProducts[1] = MAKELONG(0x1234, 0x5692);
        g_Mock.m_OmittedInstances = 1;
        DWORD now = OpenPlayers(*this, 2);
        PollDiscovery(now, 3);

        g_Mock.m_OmittedInstances = 0;
        g_Mock.m_Connected[0] = true;
        g_Mock.m_XInputProduct[0] = identified ? HIWORD(MockDirectProductId()) : 0;
        g_Mock.m_State[0].Gamepad.wButtons = XINPUT_GAMEPAD_A;
        Rescan(++now);
        EXPECT_EQ(identified, m_Events.m_Connected[1]);
        if (!identified)
        {
            PollDiscovery(now, 1);
        }

        const dmPlatform::Win32JoystickPacket* second = dmPlatform::GetWin32JoystickPacket(1);
        EXPECT_TRUE(second && second->m_IsXInput && second->m_Buttons[0]);
        CheckContinuousPlayer(0);
        CheckContinuousPlayer(1);
        EXPECT_EQ(0U, m_Events.m_Connected[2]);
    }
}

// Creating a DirectInput handle succeeds, but a persistent setup failure must still exhaust the open retries.
TEST_F(Win32JoystickDiscovery, StopRetryOnPersistentSetupFailure)
{
    g_Mock.m_DeviceVTable.SetDataFormat = FailFirstDeviceSetup;
    Open();
    DWORD now = GetTickCount();
    PollDiscovery(now, 10);
    EXPECT_EQ(4U, g_Mock.m_CreateAttempts);
    EXPECT_EQ(g_Mock.m_CreateAttempts, g_Mock.m_DirectReleases);
    EXPECT_EQ(0U, m_Events.m_Connected[0]);
}

// A failed setup must leave the last slot available to a working device in the same enumeration.
TEST_F(Win32JoystickDiscovery, FailedSetupAtCapacity)
{
    g_Mock.m_DeviceVTable.SetDataFormat = FailFirstDeviceSetup;
    g_Mock.m_Connected[3] = true;
    g_Mock.m_DirectDeviceCount = 16;
    g_Mock.m_DirectStates[15].rgbButtons[0] = 0x80;
    Open();
    const dmPlatform::Win32JoystickPacket* last = dmPlatform::GetWin32JoystickPacket(15);
    EXPECT_TRUE(last && !last->m_IsXInput && last->m_Buttons[0]);
    EXPECT_EQ(1U, g_Mock.m_DirectReleases);

    DWORD now = GetTickCount();
    PollDiscovery(now, 10);
    EXPECT_EQ(1U, g_Mock.m_DirectEnumerations);
    EXPECT_EQ(16U, g_Mock.m_CreateAttempts);
}

// A failed open followed by a real unplug must not keep enumerating every three seconds.
TEST_F(Win32JoystickDiscovery, StopRetryWhenDeviceIsGone)
{
    g_Mock.m_DirectDeviceCount = 0;
    Open();
    g_Mock.m_DirectDeviceCount = 1;
    g_Mock.m_FailCreateAttempt = 1;
    Rescan(100);
    g_Mock.m_DirectDeviceCount = 0;
    Rescan(200);
    dmPlatform::Win32PollJoysticks(true, 3200);
    dmPlatform::Win32PollJoysticks(true, 6200);
    const uint32_t scans = g_Mock.m_DirectEnumerations;
    dmPlatform::Win32PollJoysticks(true, 9200);
    EXPECT_EQ(scans, g_Mock.m_DirectEnumerations);
    EXPECT_EQ(0U, m_Events.m_Connected[0]);
}

// A failed enumeration must retry without another device change, even on a system without XInput.
TEST_F(Win32JoystickDiscovery, RetryEnumerationWithoutXInputDriver)
{
    g_Mock.m_XInputAvailable = false;
    g_Mock.m_DirectDeviceCount = 0;
    Open();
    g_Mock.m_DirectDeviceCount = 1;
    g_Mock.m_DirectLayout = MOCK_DIRECT_XBOX;
    g_Mock.m_DirectPaths[0] = L"\\\\?\\HID#VID_045E&PID_028E&IG_00#pad";
    g_Mock.m_DirectEnumResult = DIERR_GENERIC;
    Rescan(100);
    EXPECT_EQ(0U, m_Events.m_Connected[0]);

    g_Mock.m_DirectEnumResult = DI_OK;
    dmPlatform::Win32PollJoysticks(true, 3100);
    const dmPlatform::Win32JoystickPacket* packet = dmPlatform::GetWin32JoystickPacket(0);
    ASSERT_TRUE(packet && !packet->m_IsXInput && packet->m_Buttons[0]);
    EXPECT_EQ(0x1f, packet->m_AxisMask);
    EXPECT_EQ(1U, m_Events.m_Connected[0]);
    dmPlatform::Win32PollJoysticks(true, 6100);
    dmPlatform::Win32PollJoysticks(true, 9100);
    EXPECT_EQ(4U, g_Mock.m_DirectEnumerations);
    EXPECT_EQ(1U, m_Events.m_Connected[0]);
}

// Opening the first controller after a failed enumeration must leave a retry for a slower second one.
TEST_F(Win32JoystickDiscovery, RetryAfterIncompleteEnumeration)
{
    g_Mock.m_DirectDeviceCount = 0;
    Open();
    g_Mock.m_DirectEnumResult = DIERR_GENERIC;
    Rescan(100);
    dmPlatform::Win32PollJoysticks(true, 3100);
    ASSERT_EQ(0U, m_Events.m_Connected[0]);

    g_Mock.m_DirectEnumResult = DI_OK;
    g_Mock.m_DirectDeviceCount = 1;
    dmPlatform::Win32PollJoysticks(true, 6100);
    ASSERT_EQ(1U, m_Events.m_Connected[0]);
    ASSERT_EQ(0U, m_Events.m_Connected[1]);

    g_Mock.m_DirectDeviceCount = 2;
    dmPlatform::Win32PollJoysticks(true, 9100);
    ASSERT_EQ(1U, m_Events.m_Connected[1]);
    dmPlatform::Win32PollJoysticks(true, 12100);
    EXPECT_EQ(1U, m_Events.m_Connected[0]);
    EXPECT_EQ(5U, g_Mock.m_DirectEnumerations);
}

// A second controller first seen on the last enumeration retry needs its own chance to resolve the HID filter.
TEST_F(Win32JoystickDiscovery, RetryFilterAfterPartialEnumeration)
{
    g_Mock.m_DirectDeviceCount = 0;
    Open();
    g_Mock.m_DirectEnumResult = DIERR_GENERIC;
    Rescan(100);
    g_Mock.m_DirectEnumResult = DI_OK;
    g_Mock.m_DirectDeviceCount = 1;
    dmPlatform::Win32PollJoysticks(true, 3100);
    ASSERT_EQ(1U, m_Events.m_Connected[0]);

    g_Mock.m_DirectDeviceCount = 2;
    g_Mock.m_FilterLookupFailed = true;
    dmPlatform::Win32PollJoysticks(true, 6100);
    ASSERT_EQ(0U, m_Events.m_Connected[1]);
    g_Mock.m_FilterLookupFailed = false;
    dmPlatform::Win32PollJoysticks(true, 9100);
    EXPECT_EQ(1U, m_Events.m_Connected[1]);
    EXPECT_EQ(1U, m_Events.m_Connected[0]);
    EXPECT_EQ(0U, m_Events.m_Disconnected[0]);
}

// Filtering a duplicate in the middle of the list must leave room for all fifteen DirectInput devices.
TEST_F(Win32JoystickDiscovery, FilterAtCapacity)
{
    g_Mock.m_DirectDeviceCount = 16;
    g_Mock.m_DirectPaths[7] = L"\\\\?\\HID#VID_045E&PID_028E&IG_00#pad";
    g_Mock.m_Connected[3] = true;
    Open();
    ASSERT_EQ(15U, g_Mock.m_DirectReads);
    EXPECT_EQ(1U, g_Mock.m_DirectReleases);
    g_Mock.m_ReverseDirectOrder = true;
    Rescan(100);
    for (unsigned i = 0; i < DM_ARRAY_SIZE(m_Events.m_Connected); ++i)
    {
        const dmPlatform::Win32JoystickPacket* packet = dmPlatform::GetWin32JoystickPacket(i);
        EXPECT_TRUE(packet && packet->m_IsXInput == (i == 0));
        EXPECT_EQ(1U, m_Events.m_Connected[i]);
        EXPECT_EQ(0U, m_Events.m_Disconnected[i]);
    }
}

// A late alias must not trigger full enumeration on every tick while all slots are occupied.
TEST_F(Win32JoystickDiscovery, StableDeferredAliasAtCapacity)
{
    OpenPathlessPair(false);
    for (unsigned i = 2; i < 16; ++i)
    {
        g_Mock.m_DirectProducts[i] = MAKELONG(0x054c, 0x0ce6);
    }

    g_Mock.m_DirectDeviceCount = 16;
    DWORD now = GetTickCount();
    Rescan(now);
    PollDiscovery(now, 5);
    EXPECT_EQ(1U, m_Events.m_Connected[15]);
    g_Mock.m_RawDeviceMask = 3;
    StartLateUser(now);
    const uint32_t scans = g_Mock.m_DirectEnumerations;
    PollDiscovery(now, 10);
    EXPECT_EQ(scans, g_Mock.m_DirectEnumerations);
    for (unsigned i = 0; i < 16; ++i)
    {
        EXPECT_EQ(1U, m_Events.m_Connected[i]);
        EXPECT_EQ(0U, m_Events.m_Disconnected[i]);
    }
}

// A late interface at capacity must not displace another player or reappear after its XInput user is gone.
TEST_F(Win32JoystickDiscovery, LateDirectInputInterfaceAtCapacity)
{
    g_Mock.m_DirectDeviceCount = 15;
    g_Mock.m_Connected[3] = true;
    g_Mock.m_State[3].Gamepad.wButtons = XINPUT_GAMEPAD_B;
    Open();
    ASSERT_EQ(1U, m_Events.m_Connected[15]);
    g_Mock.m_DirectDeviceCount = 16;
    g_Mock.m_DirectPaths[15] = L"\\\\?\\HID#VID_045E&PID_028E&IG_00#late";
    g_Mock.m_ReverseDirectOrder = true;
    Rescan(100);
    const dmPlatform::Win32JoystickPacket* first = dmPlatform::GetWin32JoystickPacket(0);
    ASSERT_TRUE(first && first->m_IsXInput && first->m_Buttons[1]);

    // The first attempt to inspect the interface fails just as the XInput slot becomes free.
    g_Mock.m_FailCreateAttempt = g_Mock.m_CreateAttempts + 1;
    g_Mock.m_Connected[3] = false;
    dmPlatform::Win32PollJoysticks(true, 3100);
    dmPlatform::Win32PollJoysticks(true, 6100);
    EXPECT_EQ(g_Mock.m_FailCreateAttempt + 1, g_Mock.m_CreateAttempts);
    EXPECT_EQ(1U, g_Mock.m_DirectReleases);
    EXPECT_EQ(1U, m_Events.m_Disconnected[0]);
    EXPECT_EQ(1U, m_Events.m_Connected[0]);
    EXPECT_FALSE(dmPlatform::GetWin32JoystickPacket(0));
    const dmPlatform::Win32JoystickPacket* second = dmPlatform::GetWin32JoystickPacket(1);
    EXPECT_TRUE(second && !second->m_IsXInput && second->m_Buttons[0]);
    EXPECT_EQ(0U, m_Events.m_Disconnected[1]);
}

// An unrelated overflow pad must not prevent a confirmed alias from yielding its slot.
TEST_F(Win32JoystickDiscovery, RetireAliasAtCapacity)
{
    g_Mock.m_DirectLayout = MOCK_DIRECT_XBOX;
    g_Mock.m_DirectDeviceCount = 15;
    g_Mock.m_PathResults[0] = DIERR_UNSUPPORTED;
    for (unsigned i = 1; i < 16; ++i)
    {
        g_Mock.m_DirectProducts[i] = MAKELONG(0x054c, 0x0ce6);
    }

    g_Mock.m_RawListEmpty = true;
    Open();
    g_Mock.m_Connected[3] = true;
    Rescan(100);
    dmPlatform::Win32PollJoysticks(true, 3100);
    ASSERT_EQ(1U, m_Events.m_Connected[15]);

    g_Mock.m_DirectDeviceCount = 16;
    g_Mock.m_ReverseDirectOrder = true;
    g_Mock.m_RawListEmpty = false;
    g_Mock.m_RawXInputOnlyProduct = MockDirectProductId();
    dmPlatform::Win32PollJoysticks(true, 6100);
    dmPlatform::Win32PollJoysticks(true, 9100);
    const dmPlatform::Win32JoystickPacket* replaced = dmPlatform::GetWin32JoystickPacket(14);
    ASSERT_TRUE(replaced && !replaced->m_IsXInput);
    EXPECT_STREQ("030000004c050000e60c000000000000", replaced->m_Guid);
    EXPECT_EQ(1U, m_Events.m_Disconnected[14]);
    EXPECT_EQ(2U, m_Events.m_Connected[14]);
    EXPECT_EQ(0U, m_Events.m_Disconnected[15]);
    EXPECT_EQ(16U, g_Mock.m_CreateAttempts);
}

// An overflow device must be discovered when polling frees a slot without a second device change.
TEST_F(Win32JoystickDiscovery, FreeSlotAfterPollingDisconnect)
{
    g_Mock.m_Connected[3] = true;
    g_Mock.m_DirectDeviceCount = 16;
    g_Mock.m_DirectStates[0].rgbButtons[0] = 0;
    g_Mock.m_DirectStates[15].rgbButtons[0] = 0x80;
    Open();
    ASSERT_EQ(15U, g_Mock.m_CreateAttempts);
    dmPlatform::Win32PollJoysticks(true, 100);
    dmPlatform::Win32PollJoysticks(true, 3100);
    EXPECT_EQ(1U, g_Mock.m_DirectEnumerations);

    g_Mock.m_Connected[3] = false;
    dmPlatform::Win32PollJoysticks(true, 6100);
    EXPECT_EQ(1U, m_Events.m_Disconnected[0]);
    EXPECT_EQ(2U, m_Events.m_Connected[0]);
    const dmPlatform::Win32JoystickPacket* packet = dmPlatform::GetWin32JoystickPacket(0);
    ASSERT_TRUE(packet && !packet->m_IsXInput && packet->m_Buttons[0]);
    dmPlatform::Win32PollJoysticks(true, 9100);
    EXPECT_EQ(2U, g_Mock.m_DirectEnumerations);
    EXPECT_EQ(16U, g_Mock.m_CreateAttempts);
    for (unsigned i = 1; i < DM_ARRAY_SIZE(m_Events.m_Connected); ++i)
    {
        EXPECT_EQ(1U, m_Events.m_Connected[i]);
        EXPECT_EQ(0U, m_Events.m_Disconnected[i]);
    }
}

// Device changes while all slots are occupied cannot exhaust the waiting controller's retry.
TEST_F(Win32JoystickDiscovery, RescanAtCapacity)
{
    g_Mock.m_Connected[3] = true;
    g_Mock.m_DirectDeviceCount = 16;
    g_Mock.m_DirectStates[15].rgbButtons[0] = 0x80;
    Open();
    Rescan(100);
    Rescan(3100);
    Rescan(6100);
    ASSERT_EQ(15U, g_Mock.m_CreateAttempts);

    g_Mock.m_Connected[3] = false;
    dmPlatform::Win32PollJoysticks(true, 9100);
    const dmPlatform::Win32JoystickPacket* packet = dmPlatform::GetWin32JoystickPacket(0);
    ASSERT_TRUE(packet && !packet->m_IsXInput && packet->m_Buttons[0]);
    EXPECT_EQ(2U, m_Events.m_Connected[0]);
    EXPECT_EQ(1U, m_Events.m_Disconnected[0]);
    EXPECT_EQ(16U, g_Mock.m_CreateAttempts);
}

// If a previous failure has disappeared for two timer ticks, its return gets a new retry.
TEST_F(Win32JoystickDiscovery, ReturningControllerDuringRetry)
{
    g_Mock.m_DirectDeviceCount = 0;
    Open();
    g_Mock.m_DirectDeviceCount = 2;
    g_Mock.m_DirectPaths[0] = L"HID#VID_045E&PID_028E&IG_00#pad";
    g_Mock.m_FilterLookupFailed = true;
    Rescan(100);
    g_Mock.m_DirectDeviceCount = 1;
    g_Mock.m_DirectPaths[0] = L"HID#VID_054C&PID_0CE6#A";
    Rescan(3100);
    dmPlatform::Win32PollJoysticks(true, 6100);
    ASSERT_EQ(0U, m_Events.m_Connected[0]);

    g_Mock.m_DirectDeviceCount = 2;
    g_Mock.m_DirectPaths[0] = L"HID#VID_045E&PID_028E&IG_00#pad";
    Rescan(6500);
    g_Mock.m_FilterLookupFailed = false;
    dmPlatform::Win32PollJoysticks(true, 9100);
    EXPECT_EQ(1U, m_Events.m_Connected[0]);
    EXPECT_EQ(0U, m_Events.m_Connected[1]);
}

// The same GUID can reappear with a starting filter on its last scheduled retry.
TEST_F(Win32JoystickDiscovery, ReconnectOnLastRetry)
{
    g_Mock.m_DirectDeviceCount = 0;
    Open();
    g_Mock.m_DirectDeviceCount = 1;
    g_Mock.m_FilterLookupFailed = true;
    Rescan(100);
    g_Mock.m_DirectDeviceCount = 0;
    Rescan(3100);
    g_Mock.m_DirectDeviceCount = 1;
    Rescan(6100);
    ASSERT_EQ(0U, m_Events.m_Connected[0]);

    g_Mock.m_FilterLookupFailed = false;
    dmPlatform::Win32PollJoysticks(true, 9100);
    EXPECT_EQ(1U, m_Events.m_Connected[0]);
    const uint32_t scans = g_Mock.m_DirectEnumerations;
    dmPlatform::Win32PollJoysticks(true, 12100);
    EXPECT_EQ(scans, g_Mock.m_DirectEnumerations);
}

// An arriving controller can fail to open before sixteen earlier retries have been cleared.
TEST_F(Win32JoystickDiscovery, NewInstanceDuringFullRetryList)
{
    g_Mock.m_DirectDeviceCount = 0;
    Open();
    g_Mock.m_DirectDeviceCount = 16;
    g_Mock.m_FilterLookupFailed = true;
    Rescan(100);
    Rescan(3100);
    ASSERT_EQ(0U, m_Events.m_Connected[0]);

    ++g_Mock.m_InstanceGeneration[0];
    g_Mock.m_FilterLookupFailed = false;
    g_Mock.m_FailCreateAttempt = g_Mock.m_CreateAttempts + 1;
    Rescan(6500);
    ASSERT_EQ(1U, m_Events.m_Connected[14]);
    ASSERT_EQ(0U, m_Events.m_Connected[15]);
    dmPlatform::Win32PollJoysticks(true, 9500);
    EXPECT_EQ(1U, m_Events.m_Connected[15]);
    EXPECT_EQ(1U, m_Events.m_Connected[0]);
    EXPECT_EQ(0U, m_Events.m_Disconnected[0]);
}

// A DirectInput-only pad can enumerate before CreateDevice succeeds. Retry on the timer, then stop.
TEST_F(Win32JoystickDiscovery, RetryDirectInputOpen)
{
    g_Mock.m_DirectDeviceCount = 0;
    Open();
    g_Mock.m_DirectDeviceCount = 1;
    g_Mock.m_FailCreateAttempt = 1;
    Rescan(200);
    EXPECT_EQ(1U, g_Mock.m_CreateAttempts);
    EXPECT_EQ(0U, m_Events.m_Connected[0]);
    EXPECT_FALSE(dmPlatform::GetWin32JoystickPacket(0));

    dmPlatform::Win32PollJoysticks(true, 3199);
    EXPECT_EQ(1U, g_Mock.m_CreateAttempts);
    dmPlatform::Win32PollJoysticks(true, 3200);
    EXPECT_EQ(2U, g_Mock.m_CreateAttempts);
    const dmPlatform::Win32JoystickPacket* packet = dmPlatform::GetWin32JoystickPacket(0);
    EXPECT_TRUE(packet && !packet->m_IsXInput && !packet->m_InputLost && packet->m_Buttons[0]);
    EXPECT_EQ(1U, m_Events.m_Connected[0]);

    const uint32_t scans = g_Mock.m_DirectEnumerations;
    dmPlatform::Win32PollJoysticks(true, 6200);
    EXPECT_EQ(scans, g_Mock.m_DirectEnumerations);
    EXPECT_EQ(2U, g_Mock.m_CreateAttempts);
    EXPECT_EQ(1U, m_Events.m_Connected[0]);
    EXPECT_EQ(0U, m_Events.m_Disconnected[0]);
}

// A failed status query loses one sample and must not require a device change to resume polling.
TEST_F(Win32JoystickDiscovery, TransientDirectInputStatusFailure)
{
    Open();
    ASSERT_EQ(1U, m_Events.m_Connected[0]);
    g_Mock.m_DirectRead = DIERR_INPUTLOST;
    g_Mock.m_DirectStatus = DIERR_GENERIC;
    dmPlatform::Win32PollJoysticks(true, 100);
    const dmPlatform::Win32JoystickPacket* packet = dmPlatform::GetWin32JoystickPacket(0);
    ASSERT_TRUE(packet && packet->m_InputLost && !packet->m_Buttons[0]);

    g_Mock.m_DirectRead = DI_OK;
    g_Mock.m_DirectStatus = DI_OK;
    dmPlatform::Win32PollJoysticks(true, 101);
    packet = dmPlatform::GetWin32JoystickPacket(0);
    ASSERT_TRUE(packet && !packet->m_InputLost && packet->m_Buttons[0]);
    EXPECT_EQ(0U, m_Events.m_Disconnected[0]);
    EXPECT_EQ(1U, m_Events.m_Connected[0]);
    EXPECT_EQ(1U, g_Mock.m_CreateAttempts);
}

// Failed reads must release held controls while preserving the device until it is unplugged.
TEST_F(Win32Joystick, DirectInputDisconnectAndReconnect)
{
    g_Mock.m_DirectAvailable = true;

    HWindow window = dmPlatform::NewWindow();
    WindowCreateParams params;
    WindowCreateParamsInitialize(&params);
    params.m_GraphicsApi = WINDOW_GRAPHICS_API_DIRECTX;
    params.m_Hidden = true;
    GamepadEvents events = {};
    dmPlatform::SetGamepadEventCallback(window, OnGamepad, &events);
    ASSERT_EQ(WINDOW_RESULT_OK, dmPlatform::OpenWindow(window, params));
    EXPECT_EQ(1U, events.m_Connected[0]);
    float axis = 0.0f;
    uint8_t button = 0, hat = 0;
    EXPECT_EQ(1U, dmPlatform::GetJoystickAxes(window, 0, &axis, 1));
    EXPECT_EQ(1.0f, axis);
    EXPECT_EQ(1U, dmPlatform::GetJoystickButtons(window, 0, &button, 1));
    EXPECT_EQ(1U, button);
    EXPECT_EQ(1U, dmPlatform::GetJoystickHats(window, 0, &hat, 1));
    EXPECT_EQ(2U, hat);
    g_Mock.m_DirectRead = DIERR_INPUTLOST;
    dmPlatform::PollEvents(window);
    EXPECT_TRUE(dmPlatform::GetDeviceState(window, WINDOW_DEVICE_STATE_JOYSTICK_PRESENT, 0));
    EXPECT_EQ(1U, dmPlatform::GetJoystickAxes(window, 0, &axis, 1));
    EXPECT_EQ(0.0f, axis);
    EXPECT_EQ(1U, dmPlatform::GetJoystickButtons(window, 0, &button, 1));
    EXPECT_EQ(0U, button);
    EXPECT_EQ(1U, dmPlatform::GetJoystickHats(window, 0, &hat, 1));
    EXPECT_EQ(0U, hat);
    g_Mock.m_DirectRead = DI_OK;
    EXPECT_EQ(1U, dmPlatform::GetJoystickButtons(window, 0, &button, 1));
    EXPECT_EQ(1U, button);
    g_Mock.m_DirectRead = DIERR_INPUTLOST;
    g_Mock.m_DirectStatus = DI_NOTATTACHED;
    EXPECT_FALSE(dmPlatform::GetDeviceState(window, WINDOW_DEVICE_STATE_JOYSTICK_PRESENT, 0));
    dmPlatform::PollEvents(window);
    EXPECT_EQ(1U, events.m_Disconnected[0]);
    g_Mock.m_DirectRead = g_Mock.m_DirectStatus = DI_OK;
    SendMessageW(dmPlatform::GetWindowsHWND(window), WM_DEVICECHANGE, 0, 0);
    dmPlatform::PollEvents(window);
    EXPECT_EQ(2U, events.m_Connected[0]);
    dmPlatform::DeleteWindow(window);
}

// Verifies the raw XInput packet consumed by the existing automatic, database, and legacy mappings.
TEST_F(Win32Joystick, XInputPacket)
{
    XINPUT_GAMEPAD state = {};
    state.sThumbLX = -32768;
    state.sThumbRY = 32767;
    state.bRightTrigger = 255;
    state.wButtons = XINPUT_GAMEPAD_A | XINPUT_GAMEPAD_START | XINPUT_GAMEPAD_DPAD_UP | XINPUT_GAMEPAD_DPAD_RIGHT;
    dmPlatform::Win32JoystickPacket packet = {};
    dmPlatform::DecodeWin32XInput(state, &packet);
    ASSERT_EQ(6U, packet.m_AxisCount);
    ASSERT_EQ(-1.0f, packet.m_Axes[0]);
    ASSERT_EQ(-0.5f / 32767.5f, packet.m_Axes[1]);
    ASSERT_EQ(-1.0f, packet.m_Axes[3]);
    ASSERT_EQ(-1.0f, packet.m_Axes[4]);
    ASSERT_EQ(1.0f, packet.m_Axes[5]);
    ASSERT_EQ(1U, packet.m_HatCount);
    ASSERT_EQ(3U, packet.m_Hats[0]);
    const uint8_t expected[] = { 1, 0, 0, 0, 0, 0, 0, 1, 0, 0, 1, 1, 0, 0 };
    ASSERT_EQ(sizeof(expected), packet.m_ButtonCount);
    ASSERT_EQ(0, memcmp(expected, packet.m_Buttons, sizeof(expected)));
}

// Verifies sparse DirectInput axes, sliders, POV diagonals, neutral hats, and appended buttons.
TEST_F(Win32Joystick, DirectInputPacket)
{
    DIJOYSTATE2 state = {};
    state.lZ = 32767;
    state.rglSlider[0] = -32768;
    state.rgdwPOV[0] = 22500;
    state.rgdwPOV[1] = 0xffffffff;
    state.rgbButtons[1] = 0x80;
    dmPlatform::Win32DirectControls controls = { 0x44, 2, 2 };
    dmPlatform::Win32JoystickPacket packet = {};
    dmPlatform::DecodeWin32DirectInput(state, controls, &packet);
    ASSERT_EQ(2U, packet.m_AxisCount);
    ASSERT_EQ(1.0f, packet.m_Axes[0]);
    ASSERT_EQ(-1.0f, packet.m_Axes[1]);
    ASSERT_EQ(2U, packet.m_HatCount);
    ASSERT_EQ(12U, packet.m_Hats[0]);
    ASSERT_EQ(0U, packet.m_Hats[1]);
    const uint8_t expected[] = { 0, 1, 0, 0, 1, 1, 0, 0, 0, 0 };
    ASSERT_EQ(sizeof(expected), packet.m_ButtonCount);
    ASSERT_EQ(0, memcmp(expected, packet.m_Buttons, sizeof(expected)));
}

int main(int argc, char** argv)
{
    jc_test_init(&argc, argv);
    return jc_test_run_all();
}
