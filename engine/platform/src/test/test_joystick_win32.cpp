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

// Deleting this callback's window and its successor must still deliver the hotplug to the remaining window.
TEST(Win32Joystick, DeleteWindowsInHotplugCallback)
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

    g_Connected[0] = true;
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
    g_Connected[0] = false;
    EXPECT_FALSE(dmPlatform::GetDeviceState(survivor, WINDOW_DEVICE_STATE_JOYSTICK_PRESENT, 0));
    EXPECT_EQ((HWindow)0, targets.m_Window);
}

// Deleting the last window on discovery must allow XInput enumeration to finish and the next window to start afresh.
TEST(Win32Joystick, DeleteLastWindowDuringEnumeration)
{
    HWindow window = dmPlatform::NewWindow();
    ASSERT_NE((HWindow)0, window);
    WindowCreateParams params;
    WindowCreateParamsInitialize(&params);
    params.m_GraphicsApi = WINDOW_GRAPHICS_API_DIRECTX;
    params.m_Hidden = true;
    DeleteOnGamepad targets = { window, 0, WINDOW_GAMEPAD_EVENT_CONNECTED };
    dmPlatform::SetGamepadEventCallback(window, DeleteFromGamepadCallback, &targets);
    g_Connected[0] = true;
    ASSERT_EQ(WINDOW_RESULT_OK, dmPlatform::OpenWindow(window, params));
    EXPECT_EQ((HWindow)0, targets.m_Window);

    window = dmPlatform::NewWindow();
    ASSERT_NE((HWindow)0, window);
    GamepadEvents events = {};
    dmPlatform::SetGamepadEventCallback(window, OnGamepad, &events);
    ASSERT_EQ(WINDOW_RESULT_OK, dmPlatform::OpenWindow(window, params));
    EXPECT_EQ(1u, events.m_Connected[0]);
    dmPlatform::DeleteWindow(window);
    g_Connected[0] = false;
}

// A reopened window must catch up with hotplug changes without notifying the window that already polled them.
TEST(Win32Joystick, HotplugWhileWindowClosed)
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
    g_Connected[0] = g_Connected[1] = true;
    SendMessageW(hwnd, WM_DEVICECHANGE, 0, 0);
    dmPlatform::PollEvents(second);
    EXPECT_EQ(0u, first_events.m_Connected[0]);
    EXPECT_EQ(1u, second_events.m_Connected[0]);

    // The second controller disappears before the first window can use it.
    g_Connected[1] = false;
    ASSERT_EQ(WINDOW_RESULT_OK, dmPlatform::OpenWindow(first, params));
    EXPECT_EQ(1u, first_events.m_Connected[0]);
    EXPECT_EQ(0u, first_events.m_Connected[1]);
    EXPECT_EQ(0u, first_events.m_Disconnected[1]);
    EXPECT_EQ(1u, second_events.m_Connected[0]);
    EXPECT_EQ(1u, second_events.m_Disconnected[1]);

    // A different controller takes the same slot while the first window is closed.
    dmPlatform::CloseWindow(first);
    g_Connected[0] = false;
    g_Connected[3] = true;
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
    g_Connected[3] = false;
    dmPlatform::PollEvents(second);
    ASSERT_EQ(WINDOW_RESULT_OK, dmPlatform::OpenWindow(first, params));
    dmPlatform::PollEvents(first);
    EXPECT_EQ(2u, first_events.m_Disconnected[0]);
    EXPECT_EQ(2u, second_events.m_Disconnected[0]);
    dmPlatform::DeleteWindow(first);
    dmPlatform::DeleteWindow(second);
}

// Verifies native XInput user IDs survive slot assignment, duplicate arrivals, removal and reuse.
TEST(Win32Joystick, HotplugAndIdentity)
{
    HWindow window = dmPlatform::NewWindow();
    ASSERT_NE((HWindow)0, window);
    WindowCreateParams params;
    WindowCreateParamsInitialize(&params);
    params.m_GraphicsApi = WINDOW_GRAPHICS_API_DIRECTX;
    params.m_Hidden = true;
    GamepadEvents events = {};
    g_Connected[3] = true;
    dmPlatform::SetGamepadEventCallback(window, OnGamepad, &events);
    ASSERT_EQ(WINDOW_RESULT_OK, dmPlatform::OpenWindow(window, params));
    ASSERT_EQ(1U, events.m_Connected[0]);
    ASSERT_STREQ("030000005e0400008e02000000000000", dmPlatform::GetJoystickDeviceGuid(window, 0));

    g_Connected[1] = true;
    HWND hwnd = dmPlatform::GetWindowsHWND(window);
    SendMessageW(hwnd, WM_DEVICECHANGE, 0, 0);
    dmPlatform::PollEvents(window);
    ASSERT_EQ(1U, events.m_Connected[0]);
    ASSERT_EQ(1U, events.m_Connected[1]);
    ASSERT_STREQ("78696e70757401000000000000000000", dmPlatform::GetJoystickDeviceGuid(window, 1));
    // Change each control after the last window poll to exercise all three direct reads.
    g_State[3].Gamepad.wButtons = XINPUT_GAMEPAD_A;
    uint8_t buttons[2] = {};
    ASSERT_EQ(2U, dmPlatform::GetJoystickButtons(window, 0, buttons, sizeof(buttons)));
    ASSERT_EQ(1U, buttons[0]);
    g_State[3].Gamepad.sThumbLX = 32767;
    float axis;
    ASSERT_EQ(1U, dmPlatform::GetJoystickAxes(window, 0, &axis, 1));
    ASSERT_EQ(1.0f, axis);
    g_State[3].Gamepad.wButtons = XINPUT_GAMEPAD_DPAD_UP;
    uint8_t hat;
    ASSERT_EQ(1U, dmPlatform::GetJoystickHats(window, 0, &hat, 1));
    ASSERT_EQ(1U, hat);
    g_Connected[1] = false;
    ASSERT_EQ(0U, dmPlatform::GetJoystickButtons(window, 1, buttons, sizeof(buttons)));
    ASSERT_EQ(1U, events.m_Disconnected[1]);
    ASSERT_FALSE(dmPlatform::GetDeviceState(window, WINDOW_DEVICE_STATE_JOYSTICK_PRESENT, 1));
    g_Connected[2] = true;
    SendMessageW(hwnd, WM_DEVICECHANGE, 0, 0);
    dmPlatform::PollEvents(window);
    ASSERT_EQ(2U, events.m_Connected[1]);
    ASSERT_EQ(1U, events.m_Connected[0]);
    ASSERT_EQ(0U, events.m_Disconnected[0]);
    // Identity queries must observe removal before the next window poll.
    g_Connected[3] = g_Connected[2] = false;
    EXPECT_FALSE(dmPlatform::GetJoystickDeviceName(window, 0));
    EXPECT_FALSE(dmPlatform::GetJoystickDeviceGuid(window, 1));
    EXPECT_EQ(1U, events.m_Disconnected[0]);
    EXPECT_EQ(2U, events.m_Disconnected[1]);
    dmPlatform::DeleteWindow(window);
}

// Learning a missing hardware ID must preserve the active mapping and still allow later replacements.
TEST(Win32Joystick, DelayedHardwareId)
{
    HWindow window = dmPlatform::NewWindow();
    WindowCreateParams params;
    WindowCreateParamsInitialize(&params);
    params.m_GraphicsApi = WINDOW_GRAPHICS_API_DIRECTX;
    params.m_Hidden = true;
    GamepadEvents events = {};
    dmPlatform::SetGamepadEventCallback(window, OnGamepad, &events);
    g_Connected[3] = true;
    g_State[3].Gamepad.wButtons = XINPUT_GAMEPAD_A;
    g_XInputProduct[3] = 0;
    ASSERT_EQ(WINDOW_RESULT_OK, dmPlatform::OpenWindow(window, params));
    HWND hwnd = dmPlatform::GetWindowsHWND(window);
    EXPECT_STREQ("78696e70757401000000000000000000", dmPlatform::GetJoystickDeviceGuid(window, 0));

    g_XInputProduct[3] = 0x028e;
    SendMessageW(hwnd, WM_DEVICECHANGE, 0, 0);
    dmPlatform::PollEvents(window);
    EXPECT_EQ(1U, events.m_Connected[0]);
    EXPECT_EQ(0U, events.m_Disconnected[0]);
    EXPECT_STREQ("78696e70757401000000000000000000", dmPlatform::GetJoystickDeviceGuid(window, 0));
    const dmPlatform::Win32JoystickPacket* packet = dmPlatform::GetWin32JoystickPacket(0);
    ASSERT_TRUE(packet);
    EXPECT_EQ(1U, packet->m_Buttons[0]);

    g_XInputProduct[3] = 0x1234;
    SendMessageW(hwnd, WM_DEVICECHANGE, 0, 0);
    dmPlatform::PollEvents(window);
    EXPECT_EQ(2U, events.m_Connected[0]);
    EXPECT_EQ(1U, events.m_Disconnected[0]);
    EXPECT_STREQ("030000005e0400003412000000000000", dmPlatform::GetJoystickDeviceGuid(window, 0));
    dmPlatform::DeleteWindow(window);
    g_XInputProduct[3] = 0x028e;
    g_State[3] = XINPUT_STATE();
    g_Connected[3] = false;
}

// A pad replacing another between polls must report its identity and sample in the same slot exactly once.
TEST(Win32Joystick, ReplaceXInputBetweenPolls)
{
    HWindow window = dmPlatform::NewWindow();
    WindowCreateParams params;
    WindowCreateParamsInitialize(&params);
    params.m_GraphicsApi = WINDOW_GRAPHICS_API_DIRECTX;
    params.m_Hidden = true;
    GamepadEvents events = {};
    dmPlatform::SetGamepadEventCallback(window, OnGamepad, &events);
    g_Connected[3] = true;
    g_State[3].Gamepad.wButtons = XINPUT_GAMEPAD_A;
    ASSERT_EQ(WINDOW_RESULT_OK, dmPlatform::OpenWindow(window, params));
    HWND hwnd = dmPlatform::GetWindowsHWND(window);
    EXPECT_EQ(1U, events.m_Connected[0]);
    EXPECT_STREQ("030000005e0400008e02000000000000", dmPlatform::GetJoystickDeviceGuid(window, 0));

    // Missing extended capabilities on an unrelated device change must preserve the known GUID.
    g_XInputProduct[3] = 0;
    SendMessageW(hwnd, WM_DEVICECHANGE, 0, 0);
    dmPlatform::PollEvents(window);
    EXPECT_EQ(0U, events.m_Disconnected[0]);
    EXPECT_STREQ("030000005e0400008e02000000000000", dmPlatform::GetJoystickDeviceGuid(window, 0));

    g_XInputProduct[3] = 0x1234;
    g_State[3].Gamepad.wButtons = XINPUT_GAMEPAD_B;
    g_XInputReads[3] = 0;
    SendMessageW(hwnd, WM_DEVICECHANGE, 0, 0);
    dmPlatform::PollEvents(window);
    EXPECT_EQ(1U, g_XInputReads[3]);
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
    g_XInputProduct[3] = 0x028e;
    g_State[3] = XINPUT_STATE();
    g_Connected[3] = false;
}

// A replacement can reuse a live user index before its hardware ID is ready, with no second device change.
TEST(Win32Joystick, RetryReplacementIdentity)
{
    HWindow window = dmPlatform::NewWindow();
    WindowCreateParams params;
    WindowCreateParamsInitialize(&params);
    params.m_GraphicsApi = WINDOW_GRAPHICS_API_DIRECTX;
    params.m_Hidden = true;
    GamepadEvents events = {};
    dmPlatform::SetGamepadEventCallback(window, OnGamepad, &events);
    g_Connected[3] = true;
    g_State[3].Gamepad.wButtons = XINPUT_GAMEPAD_A;
    ASSERT_EQ(WINDOW_RESULT_OK, dmPlatform::OpenWindow(window, params));
    const dmPlatform::Win32JoystickPacket* packet = dmPlatform::GetWin32JoystickPacket(0);
    ASSERT_TRUE(packet);
    EXPECT_STREQ("030000005e0400008e02000000000000", packet->m_Guid);

    g_State[3].Gamepad.wButtons = XINPUT_GAMEPAD_B;
    g_XInputProduct[3] = 0;
    g_XInputIdentityReads[3] = 0;
    SendMessageW(dmPlatform::GetWindowsHWND(window), WM_DEVICECHANGE, 0, 0);
    dmPlatform::Win32PollJoysticks(true, 100);
    dmPlatform::Win32PollJoysticks(true, 3099);
    EXPECT_EQ(1U, g_XInputIdentityReads[3]);
    dmPlatform::Win32PollJoysticks(true, 3100);
    EXPECT_EQ(2U, g_XInputIdentityReads[3]);
    packet = dmPlatform::GetWin32JoystickPacket(0);
    ASSERT_TRUE(packet);
    EXPECT_EQ(1U, packet->m_Buttons[1]);
    EXPECT_STREQ("030000005e0400008e02000000000000", packet->m_Guid);
    EXPECT_EQ(0U, events.m_Disconnected[0]);

    g_XInputProduct[3] = 0x1234;
    g_XInputReads[3] = 0;
    dmPlatform::Win32PollJoysticks(true, 6100);
    EXPECT_EQ(1U, g_XInputReads[3]);
    EXPECT_EQ(3U, g_XInputIdentityReads[3]);
    packet = dmPlatform::GetWin32JoystickPacket(0);
    ASSERT_TRUE(packet);
    EXPECT_STREQ("030000005e0400003412000000000000", packet->m_Guid);
    EXPECT_EQ(1U, packet->m_Buttons[1]);
    EXPECT_EQ(1U, events.m_Disconnected[0]);
    EXPECT_EQ(2U, events.m_Connected[0]);

    // A resolved identity needs no more timer queries or connection events.
    dmPlatform::Win32PollJoysticks(true, 9100);
    EXPECT_EQ(3U, g_XInputIdentityReads[3]);
    EXPECT_EQ(1U, events.m_Disconnected[0]);
    EXPECT_EQ(2U, events.m_Connected[0]);
    dmPlatform::DeleteWindow(window);
    g_XInputProduct[3] = 0x028e;
    g_State[3] = XINPUT_STATE();
    g_Connected[3] = false;
}

static void UnplugOnConnect(void* data, int slot, WindowGamepadEvent event)
{
    if (event == WINDOW_GAMEPAD_EVENT_CONNECTED)
    {
        HWindow window = (HWindow)data;
        g_Connected[0] = false;
        dmPlatform::PollEvents(window);
        EXPECT_STREQ("Xbox Controller", dmPlatform::GetJoystickDeviceName(window, slot));
    }
}

// A removal before or during a connection broadcast must never leave a later listener connected.
TEST(Win32Joystick, RemovalDuringDiscovery)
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
    g_Connected[0] = true;
    g_StateResult[0] = ERROR_DEVICE_NOT_CONNECTED;
    SendMessageW(hwnd, WM_DEVICECHANGE, 0, 0);
    dmPlatform::PollEvents(first);
    EXPECT_EQ(0u, events.m_Connected[0]);
    EXPECT_EQ(0u, events.m_Disconnected[0]);

    // The first listener now unplugs a live device and pumps events inside the callback.
    g_StateResult[0] = ERROR_SUCCESS;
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
TEST(Win32Joystick, RetryVacantIndexAfterDiscovery)
{
    HWindow window = dmPlatform::NewWindow();
    WindowCreateParams params;
    WindowCreateParamsInitialize(&params);
    params.m_GraphicsApi = WINDOW_GRAPHICS_API_DIRECTX;
    params.m_Hidden = true;
    GamepadEvents events = {};
    dmPlatform::SetGamepadEventCallback(window, OnGamepad, &events);
    ASSERT_EQ(WINDOW_RESULT_OK, dmPlatform::OpenWindow(window, params));

    g_Connected[0] = true;
    g_StateResult[0] = ERROR_DEVICE_NOT_CONNECTED;
    g_XInputReads[0] = 0;
    dmPlatform::Win32JoysticksChanged();
    dmPlatform::Win32PollJoysticks(true, 100);
    ASSERT_EQ(1U, g_XInputReads[0]);
    g_StateResult[0] = ERROR_SUCCESS;
    dmPlatform::Win32PollJoysticks(true, 3099);
    EXPECT_EQ(1U, g_XInputReads[0]);
    EXPECT_EQ(0U, events.m_Connected[0]);
    dmPlatform::Win32PollJoysticks(true, 3100);
    EXPECT_EQ(2U, g_XInputReads[0]);
    EXPECT_EQ(1U, events.m_Connected[0]);
    dmPlatform::Win32PollJoysticks(true, 6100);
    EXPECT_EQ(3U, g_XInputReads[0]);
    EXPECT_EQ(1U, events.m_Connected[0]);
    EXPECT_EQ(0U, events.m_Disconnected[0]);
    dmPlatform::DeleteWindow(window);
    g_Connected[0] = false;
}

// A newly connected controller must recover from an unavailable first sample without another device change.
TEST(Win32Joystick, DiscoverBeforeFirstStateIsReady)
{
    HWindow window = dmPlatform::NewWindow();
    WindowCreateParams params;
    WindowCreateParamsInitialize(&params);
    params.m_GraphicsApi = WINDOW_GRAPHICS_API_DIRECTX;
    params.m_Hidden = true;
    GamepadEvents events = {};
    dmPlatform::SetGamepadEventCallback(window, OnGamepad, &events);
    g_Connected[0] = true;
    g_StateResult[0] = ERROR_NOT_READY;
    ASSERT_EQ(WINDOW_RESULT_OK, dmPlatform::OpenWindow(window, params));
    EXPECT_EQ(1u, events.m_Connected[0]);
    EXPECT_TRUE(dmPlatform::GetDeviceState(window, WINDOW_DEVICE_STATE_JOYSTICK_PRESENT, 0));

    g_StateResult[0] = ERROR_SUCCESS;
    g_State[0].Gamepad.wButtons = XINPUT_GAMEPAD_A;
    dmPlatform::PollEvents(window);
    uint8_t button = 0;
    EXPECT_EQ(1u, dmPlatform::GetJoystickButtons(window, 0, &button, 1));
    EXPECT_EQ(1u, button);
    EXPECT_EQ(1u, events.m_Connected[0]);
    dmPlatform::DeleteWindow(window);
    g_State[0] = XINPUT_STATE();
    g_Connected[0] = false;
}

// Unreadable XInput samples must release sticks, triggers, buttons and hats until a fresh sample arrives.
TEST(Win32Joystick, FailedStateReleasesControls)
{
    HWindow window = dmPlatform::NewWindow();
    g_Connected[0] = true;
    g_State[0] = XINPUT_STATE();
    float centered_axes[6] = {};
    EXPECT_EQ(6u, dmPlatform::GetJoystickAxes(window, 0, centered_axes, 6));
    XINPUT_GAMEPAD& pad = g_State[0].Gamepad;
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

    g_StateResult[0] = ERROR_GEN_FAILURE;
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

    g_StateResult[0] = ERROR_SUCCESS;
    EXPECT_EQ(1u, dmPlatform::GetJoystickButtons(window, 0, &button, 1));
    EXPECT_EQ(1u, button);
    packet = dmPlatform::GetWin32JoystickPacket(0);
    ASSERT_TRUE(packet);
    EXPECT_FALSE(packet->m_InputLost);
    dmPlatform::DeleteWindow(window);
    g_State[0] = XINPUT_STATE();
    g_Connected[0] = false;
}

// Registering on an open window must let HID finish installing its driver before reporting existing gamepads.
TEST(Win32Joystick, RegisterWithConnectedGamepad)
{
    memset(g_Connected, 0, sizeof(g_Connected));
    g_Connected[0] = true;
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
    g_Connected[0] = false;
}

// A growing Raw Input list must not let one controller occupy both XInput and DirectInput slots.
TEST(Win32Joystick, RawInputListGrowsDuringDiscovery)
{
    InitMockDirectInput();
    g_Connected[3] = true;
    g_RawInputDeviceCount = 1;
    HWindow window = dmPlatform::NewWindow();
    WindowCreateParams params;
    WindowCreateParamsInitialize(&params);
    params.m_GraphicsApi = WINDOW_GRAPHICS_API_DIRECTX;
    params.m_Hidden = true;
    GamepadEvents events = {};
    dmPlatform::SetGamepadEventCallback(window, OnGamepad, &events);
    ASSERT_EQ(WINDOW_RESULT_OK, dmPlatform::OpenWindow(window, params));
    EXPECT_EQ(2U, g_RawInputListReads);
    EXPECT_EQ(1U, events.m_Connected[0]);
    EXPECT_EQ(0U, events.m_Connected[1]);
    EXPECT_STREQ("030000005e0400008e02000000000000", dmPlatform::GetJoystickDeviceGuid(window, 0));
    EXPECT_EQ(0U, g_DirectReads);

    SendMessageW(dmPlatform::GetWindowsHWND(window), WM_DEVICECHANGE, 0, 0);
    dmPlatform::PollEvents(window);
    EXPECT_EQ(0U, events.m_Connected[1]);
    EXPECT_FALSE(dmPlatform::GetWin32JoystickPacket(1));
    dmPlatform::DeleteWindow(window);
    g_RawInputDeviceCount = 0;
    g_Connected[3] = false;
    g_DirectInput = 0;
}

// Late XInput discovery must replace the DirectInput mapping in place, even without another device change.
TEST(Win32Joystick, DelayedXInputTakesOverDirectInput)
{
    InitMockDirectInput();
    HWindow window = dmPlatform::NewWindow();
    WindowCreateParams params;
    WindowCreateParamsInitialize(&params);
    params.m_GraphicsApi = WINDOW_GRAPHICS_API_DIRECTX;
    params.m_Hidden = true;
    GamepadEvents events = {};
    dmPlatform::SetGamepadEventCallback(window, OnGamepad, &events);
    ASSERT_EQ(WINDOW_RESULT_OK, dmPlatform::OpenWindow(window, params));
    dmPlatform::Win32JoysticksChanged();
    dmPlatform::Win32PollJoysticks(true, 100);
    const dmPlatform::Win32JoystickPacket* packet = dmPlatform::GetWin32JoystickPacket(0);
    ASSERT_TRUE(packet);
    EXPECT_FALSE(packet->m_IsXInput);

    // A readable XInput sample with no Raw Input path must not be published a second time.
    g_Connected[3] = true;
    g_State[3].Gamepad.wButtons = XINPUT_GAMEPAD_A;
    dmPlatform::Win32PollJoysticks(true, 3100);
    EXPECT_EQ(0U, events.m_Disconnected[0]);
    EXPECT_EQ(0U, events.m_Connected[1]);

    // Keep the usable DirectInput sample until XInput can actually supply one.
    g_RawInputDeviceCount = 2;
    g_StateResult[3] = ERROR_DEVICE_NOT_CONNECTED;
    dmPlatform::Win32PollJoysticks(true, 6100);
    EXPECT_EQ(0U, events.m_Disconnected[0]);
    EXPECT_EQ(0U, events.m_Connected[1]);

    g_StateResult[3] = ERROR_SUCCESS;
    g_State[3].Gamepad.wButtons = XINPUT_GAMEPAD_B;
    g_XInputReads[3] = 0;
    dmPlatform::Win32PollJoysticks(true, 9100);
    packet = dmPlatform::GetWin32JoystickPacket(0);
    ASSERT_TRUE(packet);
    EXPECT_TRUE(packet->m_IsXInput);
    EXPECT_EQ(1U, packet->m_Buttons[1]);
    EXPECT_EQ(1U, g_XInputReads[3]);
    EXPECT_EQ(1U, events.m_Disconnected[0]);
    EXPECT_EQ(2U, events.m_Connected[0]);
    EXPECT_EQ(WINDOW_GAMEPAD_EVENT_CONNECTED, events.m_LastEvent[0]);
    EXPECT_FALSE(dmPlatform::GetWin32JoystickPacket(1));

    SendMessageW(dmPlatform::GetWindowsHWND(window), WM_DEVICECHANGE, 0, 0);
    dmPlatform::PollEvents(window);
    EXPECT_EQ(2U, events.m_Connected[0]);
    EXPECT_EQ(0U, events.m_Connected[1]);
    EXPECT_FALSE(dmPlatform::GetWin32JoystickPacket(1));
    dmPlatform::DeleteWindow(window);
    g_State[3] = XINPUT_STATE();
    g_RawInputDeviceCount = 0;
    g_Connected[3] = false;
    g_DirectInput = 0;
}

struct Win32JoystickHandoff : public jc_test_base_class
{
    HWindow       m_Window;
    GamepadEvents m_Events;

    void SetUp()
    {
        InitMockDirectInput();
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
        EXPECT_EQ(WINDOW_RESULT_OK, dmPlatform::OpenWindow(m_Window, params));
        dmPlatform::Win32JoysticksChanged();
        dmPlatform::Win32PollJoysticks(true, 100);
    }

    void TearDown()
    {
        dmPlatform::DeleteWindow(m_Window);
        g_Connected[0] = g_Connected[1] = g_Connected[2] = g_Connected[3] = false;
        g_State[0] = g_State[1] = g_State[2] = g_State[3] = XINPUT_STATE();
        g_StateResult[0] = g_StateResult[1] = g_StateResult[3] = ERROR_SUCCESS;
        g_ExtendedAvailable = true;
        g_MissingIdentityResult = ERROR_NOT_SUPPORTED;
        g_DirectProducts[0] = g_DirectProducts[1] = 0x028e;
        g_DirectProducts[2] = g_DirectProducts[3] = 0;
        g_XInputProduct[0] = g_XInputProduct[1] = g_XInputProduct[2] = 0;
        g_XInputProduct[3] = 0x028e;
        g_RawInputDeviceCount = 0;
        g_DirectInput = 0;
    }

    void CheckReverseDiscovery(UINT raw_device_count)
    {
        g_DirectDeviceCount = 2;
        g_DirectButtonCount = 2;
        g_DirectStates[1].rgbButtons[1] = 0x80;
        Open();

        // The second DirectInput pad is the first XInput user to report controls.
        g_RawInputDeviceCount = raw_device_count;
        g_Connected[0] = true;
        g_XInputProduct[0] = g_DirectProducts[1];
        g_State[0].Gamepad.wButtons = XINPUT_GAMEPAD_B;
        dmPlatform::Win32PollJoysticks(true, 3100);
        const dmPlatform::Win32JoystickPacket* first = dmPlatform::GetWin32JoystickPacket(0);
        const dmPlatform::Win32JoystickPacket* second = dmPlatform::GetWin32JoystickPacket(1);
        EXPECT_TRUE(first && first->m_Buttons[0]);
        EXPECT_TRUE(second && second->m_Buttons[1]);
        EXPECT_EQ(0U, m_Events.m_Disconnected[0]);
        EXPECT_EQ(0U, m_Events.m_Disconnected[1]);

        g_Connected[3] = true;
        g_State[3].Gamepad.wButtons = XINPUT_GAMEPAD_A;
        if (raw_device_count < 3)
        {
            // Both users have samples but one path is still missing. Neither may claim a third slot.
            dmPlatform::Win32PollJoysticks(true, 6100);
            dmPlatform::Win32PollJoysticks(true, 9100);
            EXPECT_EQ(0U, m_Events.m_Connected[2]);
            EXPECT_EQ(0U, m_Events.m_Disconnected[0]);
            EXPECT_EQ(0U, m_Events.m_Disconnected[1]);
        }

        g_RawInputDeviceCount = 3;
        dmPlatform::Win32PollJoysticks(true, 12100);
        first = dmPlatform::GetWin32JoystickPacket(0);
        second = dmPlatform::GetWin32JoystickPacket(1);
        EXPECT_TRUE(first && second && first->m_IsXInput && second->m_IsXInput);
        EXPECT_TRUE(first && second && first->m_Buttons[0] != second->m_Buttons[0]);
        EXPECT_TRUE(first && second && first->m_Buttons[1] != second->m_Buttons[1]);
        EXPECT_EQ(1U, m_Events.m_Disconnected[0]);
        EXPECT_EQ(1U, m_Events.m_Disconnected[1]);
        EXPECT_EQ(0U, m_Events.m_Connected[2]);
    }

    void OpenFilteredControllerWithIdenticalPad()
    {
        g_RawInputDeviceCount = 2;
        g_XInputProduct[0] = g_XInputProduct[3];
        g_Connected[0] = true;
        g_State[0].Gamepad.wButtons = XINPUT_GAMEPAD_A;
        Open();
        EXPECT_EQ(0U, m_Events.m_Connected[1]);

        g_DirectDeviceCount = 2;
        g_DirectButtonCount = 3;
        g_DirectStates[1].rgbButtons[1] = 0x80;
        g_RawInputDeviceCount = 0;
        dmPlatform::Win32JoysticksChanged();
        dmPlatform::Win32PollJoysticks(true, 200);
        EXPECT_EQ(1U, m_Events.m_Connected[1]);
        EXPECT_EQ(0U, m_Events.m_Connected[2]);
    }

    void CheckIdenticalPadInputs(bool xinput)
    {
        const dmPlatform::Win32JoystickPacket* first = dmPlatform::GetWin32JoystickPacket(0);
        const dmPlatform::Win32JoystickPacket* second = dmPlatform::GetWin32JoystickPacket(1);
        EXPECT_TRUE(first && first->m_IsXInput == xinput);
        EXPECT_TRUE(second && second->m_IsXInput == xinput);
        // Each slot must have a different button, even if XInput reverses their order.
        EXPECT_TRUE(first && first->m_Buttons[0] != first->m_Buttons[1]);
        EXPECT_TRUE(first && second && first->m_Buttons[0] != second->m_Buttons[0]);
        EXPECT_TRUE(first && second && first->m_Buttons[1] != second->m_Buttons[1]);
        EXPECT_EQ(0U, m_Events.m_Connected[2]);
    }

    void OpenCrossedControllers()
    {
        g_DirectButtonCount = 2;
        g_DirectStates[1].rgbButtons[1] = 0x80;
        g_RawInputDeviceCount = 2;
        g_Connected[0] = true;
        g_XInputProduct[0] = g_DirectProducts[1];
        g_State[0].Gamepad.wButtons = XINPUT_GAMEPAD_B;
        Open();
    }

    void CheckOnlyBConnected()
    {
        const dmPlatform::Win32JoystickPacket* first = dmPlatform::GetWin32JoystickPacket(0);
        EXPECT_TRUE(first && first->m_IsXInput && first->m_Buttons[1]);
        EXPECT_FALSE(dmPlatform::GetWin32JoystickPacket(1));
        EXPECT_EQ(0U, m_Events.m_Connected[1]);
    }

    void ConnectCrossedControllerA(DWORD now)
    {
        // XInput discovers A on the timer without another device notification.
        g_RawInputDeviceCount = 3;
        g_Connected[3] = true;
        g_State[3].Gamepad.wButtons = XINPUT_GAMEPAD_A;
        dmPlatform::Win32PollJoysticks(true, now);
        CheckIdenticalPadInputs(true);
        const dmPlatform::Win32JoystickPacket* second = dmPlatform::GetWin32JoystickPacket(1);
        EXPECT_TRUE(second && second->m_Buttons[0]);
        EXPECT_EQ(0U, m_Events.m_Disconnected[0]);
        EXPECT_EQ(1U, m_Events.m_Connected[1]);
        EXPECT_EQ(0U, m_Events.m_Disconnected[1]);
    }

    void CheckDirectInputOnlyNeighbor(bool delayed_path)
    {
        g_DirectButtonCount = 2;
        g_DirectStates[1].rgbButtons[1] = 0x80;
        g_RawInputDeviceCount = 2;
        g_Connected[0] = true;
        g_XInputProduct[0] = g_DirectProducts[0];
        g_State[0].Gamepad.wButtons = XINPUT_GAMEPAD_A;
        Open();

        // A pending XInput path disappears and a legacy pad arrives in its place.
        g_RawInputDeviceCount = 3;
        dmPlatform::Win32JoysticksChanged();
        dmPlatform::Win32PollJoysticks(true, 200);
        g_SecondDeviceIsXInput = false;
        g_DirectDeviceCount = 2;
        g_RawInputDeviceCount = delayed_path ? 2 : 3;
        dmPlatform::Win32JoysticksChanged();
        dmPlatform::Win32PollJoysticks(true, 300);
        if (delayed_path)
        {
            EXPECT_EQ(0U, m_Events.m_Connected[1]);
            g_RawInputDeviceCount = 3;
            dmPlatform::Win32PollJoysticks(true, 3300);
        }

        const dmPlatform::Win32JoystickPacket* first = dmPlatform::GetWin32JoystickPacket(0);
        const dmPlatform::Win32JoystickPacket* second = dmPlatform::GetWin32JoystickPacket(1);
        EXPECT_TRUE(first && first->m_IsXInput && first->m_Buttons[0]);
        EXPECT_TRUE(second && !second->m_IsXInput && second->m_Buttons[1]);
        EXPECT_EQ(0U, m_Events.m_Disconnected[0]);
        EXPECT_EQ(1U, m_Events.m_Connected[1]);
    }

    void CheckNewPathBeforeInterface(UINT raw_count, uint32_t direct_count, bool pending_user)
    {
        g_DirectButtonCount = 2;
        g_DirectStates[1].rgbButtons[1] = 0x80;
        g_RawInputDeviceCount = 2;
        g_Connected[0] = true;
        g_XInputProduct[0] = pending_user ? 0 : g_DirectProducts[0];
        g_State[0].Gamepad.wButtons = XINPUT_GAMEPAD_A;
        Open();

        g_RawInputDeviceCount = 3;
        if (pending_user)
        {
            g_Connected[3] = true;
            g_StateResult[3] = ERROR_DEVICE_NOT_CONNECTED;
        }

        dmPlatform::Win32JoysticksChanged();
        dmPlatform::Win32PollJoysticks(true, 200);
        EXPECT_EQ(0U, m_Events.m_Connected[1]);

        // Incomplete data on the first timer scan must not cancel the retry.
        g_RawInputDeviceCount = raw_count;
        g_DirectDeviceCount = direct_count;
        dmPlatform::Win32PollJoysticks(true, 3200);
        EXPECT_EQ(0U, m_Events.m_Connected[1]);

        // Discover the second interface on the timer, but wait for a distinct XInput sample.
        const uint32_t scans = g_DirectEnumerations;
        g_RawInputDeviceCount = 3;
        g_DirectDeviceCount = 2;
        dmPlatform::Win32PollJoysticks(true, 6200);
        const dmPlatform::Win32JoystickPacket* first = dmPlatform::GetWin32JoystickPacket(0);
        EXPECT_EQ(scans + 1, g_DirectEnumerations);
        EXPECT_TRUE(first && first->m_IsXInput && first->m_Buttons[0]);
        EXPECT_FALSE(dmPlatform::GetWin32JoystickPacket(1));
        EXPECT_EQ(0U, m_Events.m_Connected[1]);
        EXPECT_EQ(0U, m_Events.m_Disconnected[0]);

        g_Connected[3] = true;
        g_StateResult[3] = ERROR_SUCCESS;
        g_State[3].Gamepad.wButtons = XINPUT_GAMEPAD_B;
        dmPlatform::Win32PollJoysticks(true, 9200);
        CheckIdenticalPadInputs(true);
        EXPECT_EQ(1U, m_Events.m_Connected[0]);
        EXPECT_EQ(0U, m_Events.m_Disconnected[0]);
        EXPECT_EQ(1U, m_Events.m_Connected[1]);
        EXPECT_EQ(0U, m_Events.m_Disconnected[1]);
    }

    void CheckThirdPadAfterHandoff(bool path_first, bool pending_user)
    {
        g_DirectButtonCount = 3;
        g_DirectProducts[2] = g_DirectProducts[0];
        g_DirectStates[1].rgbButtons[1] = 0x80;
        g_DirectStates[2].rgbButtons[2] = 0x80;
        Open();

        // A is already open through DirectInput. XInput reports B first, then A.
        g_DirectDeviceCount = 2;
        g_RawInputDeviceCount = 3;
        g_Connected[0] = g_Connected[3] = true;
        g_XInputProduct[0] = g_DirectProducts[0];
        g_State[0].Gamepad.wButtons = XINPUT_GAMEPAD_B;
        g_State[3].Gamepad.wButtons = XINPUT_GAMEPAD_A;
        dmPlatform::Win32JoysticksChanged();
        dmPlatform::Win32PollJoysticks(true, 200);
        CheckIdenticalPadInputs(true);

        g_RawInputDeviceCount = 4;
        if (pending_user)
        {
            g_Connected[1] = true;
            g_XInputProduct[1] = g_DirectProducts[2];
            g_StateResult[1] = ERROR_DEVICE_NOT_CONNECTED;
        }

        dmPlatform::Win32JoysticksChanged();
        if (path_first)
        {
            dmPlatform::Win32PollJoysticks(true, 300);
            CheckIdenticalPadInputs(true);
        }

        g_DirectDeviceCount = 3;
        const DWORD arrival = path_first ? 3300 : 300;
        for (DWORD now = arrival; now <= arrival + 3000; now += 3000)
        {
            dmPlatform::Win32PollJoysticks(true, now);
            const dmPlatform::Win32JoystickPacket* first = dmPlatform::GetWin32JoystickPacket(0);
            const dmPlatform::Win32JoystickPacket* second = dmPlatform::GetWin32JoystickPacket(1);
            const dmPlatform::Win32JoystickPacket* third = dmPlatform::GetWin32JoystickPacket(2);
            EXPECT_TRUE(first && first->m_IsXInput && first->m_Buttons[1]);
            EXPECT_TRUE(second && second->m_IsXInput && second->m_Buttons[0]);
            EXPECT_TRUE(third && !third->m_IsXInput && third->m_Buttons[2]);
            EXPECT_EQ(1U, m_Events.m_Disconnected[0]);
            EXPECT_EQ(0U, m_Events.m_Disconnected[1]);
            EXPECT_EQ(0U, m_Events.m_Connected[3]);
        }
    }

    void OpenPartialStartup(DWORD user_a)
    {
        // Only A has a visible path and interface, but either XInput user could own it.
        g_DirectButtonCount = 2;
        g_DirectStates[1].rgbButtons[1] = 0x80;
        g_RawInputDeviceCount = 2;
        g_Connected[0] = g_Connected[3] = true;
        g_State[user_a].Gamepad.wButtons = XINPUT_GAMEPAD_A;
        g_State[3 - user_a].Gamepad.wButtons = XINPUT_GAMEPAD_B;
        Open();
        CheckIdenticalPadInputs(true);
    }

    // A negative count skips the intermediate DirectInput scan.
    void CheckPartialStartup(DWORD user_a, int intermediate_count)
    {
        OpenPartialStartup(user_a);
        // A loses XInput. B must not occupy both slots when its interface appears.
        g_Connected[user_a] = false;
        dmPlatform::Win32JoysticksChanged();
        if (intermediate_count >= 0)
        {
            g_DirectDeviceCount = (uint32_t)intermediate_count;
            dmPlatform::Win32PollJoysticks(true, 150);
            const uint32_t slot_a = user_a == 0 ? 0 : 1;
            EXPECT_FALSE(dmPlatform::GetWin32JoystickPacket(slot_a));
            EXPECT_EQ(0U, m_Events.m_Disconnected[1 - slot_a]);
        }

        g_DirectDeviceCount = 2;
        g_RawInputDeviceCount = 3;
        const DWORD now = intermediate_count >= 0 ? 3150 : 200;
        dmPlatform::Win32PollJoysticks(true, now);
        CheckIdenticalPadInputs(false);
        dmPlatform::Win32PollJoysticks(true, now + 3000);
        CheckIdenticalPadInputs(false);

        g_Connected[user_a] = true;
        dmPlatform::Win32PollJoysticks(true, now + 6000);
        dmPlatform::Win32PollJoysticks(true, now + 9000);
        CheckIdenticalPadInputs(true);
    }

    void CheckFailedDirectInputFallback(bool fail_open)
    {
        g_DirectDeviceCount = 2;
        g_DirectButtonCount = 2;
        g_DirectStates[1].rgbButtons[1] = 0x80;
        g_RawInputDeviceCount = 3;
        g_Connected[0] = g_Connected[3] = true;
        g_XInputProduct[0] = g_DirectProducts[0];
        g_State[0].Gamepad.wButtons = XINPUT_GAMEPAD_A;
        g_State[3].Gamepad.wButtons = XINPUT_GAMEPAD_B;
        Open();
        CheckIdenticalPadInputs(true);

        g_Connected[3] = false;
        if (fail_open)
        {
            // Fail the second device after the first one has a good sample.
            g_FailCreateAttempt = g_CreateAttempts + 2;
        }
        else
        {
            g_DirectRead = DIERR_INPUTLOST;
        }

        dmPlatform::Win32PollJoysticks(true, 3100);
        const dmPlatform::Win32JoystickPacket* packet = dmPlatform::GetWin32JoystickPacket(0);
        EXPECT_TRUE(packet && packet->m_IsXInput && !packet->m_InputLost && packet->m_Buttons[0]);
        EXPECT_FALSE(dmPlatform::GetWin32JoystickPacket(1));
        EXPECT_EQ(0U, m_Events.m_Disconnected[0]);
        EXPECT_EQ(1U, m_Events.m_Connected[1]);
        EXPECT_EQ(1U, m_Events.m_Disconnected[1]);

        g_DirectRead = DI_OK;
        // The retry must still recognize the group if Raw Input is temporarily unavailable.
        g_RawInputDeviceCount = 0;
        const uint32_t attempts = g_CreateAttempts;
        dmPlatform::Win32PollJoysticks(true, 6099);
        EXPECT_EQ(attempts, g_CreateAttempts);
        dmPlatform::Win32PollJoysticks(true, 6100);
        CheckIdenticalPadInputs(false);
        EXPECT_EQ(1U, m_Events.m_Disconnected[0]);
        EXPECT_EQ(2U, m_Events.m_Connected[0]);
        EXPECT_EQ(2U, m_Events.m_Connected[1]);

        g_RawInputDeviceCount = 3;
        g_Connected[3] = true;
        dmPlatform::Win32PollJoysticks(true, 9100);
        CheckIdenticalPadInputs(true);
    }

    void CheckIdenticalPadArrival(bool original_first)
    {
        g_DirectButtonCount = 2;
        g_DirectStates[1].rgbButtons[1] = 0x80;
        Open();
        g_RawInputDeviceCount = 3;
        g_Connected[3] = true;
        g_State[3].Gamepad.wButtons = original_first ? XINPUT_GAMEPAD_A : XINPUT_GAMEPAD_B;
        dmPlatform::Win32PollJoysticks(true, 3100);
        const dmPlatform::Win32JoystickPacket* first = dmPlatform::GetWin32JoystickPacket(0);
        EXPECT_TRUE(first && !first->m_IsXInput && first->m_Buttons[0]);
        EXPECT_EQ(0U, m_Events.m_Connected[1]);

        // The new interface does not tell us which pad supplied the only XInput sample.
        g_DirectDeviceCount = 2;
        dmPlatform::Win32JoysticksChanged();
        for (DWORD now = 3200; now <= 9200; now += 3000)
        {
            dmPlatform::Win32PollJoysticks(true, now);
            CheckIdenticalPadInputs(false);
            EXPECT_EQ(0U, m_Events.m_Disconnected[0]);
            EXPECT_EQ(0U, m_Events.m_Disconnected[1]);
            EXPECT_EQ(1U, m_Events.m_Connected[1]);
        }

        // XInput user numbers need not follow DirectInput enumeration order.
        g_Connected[0] = true;
        g_XInputProduct[0] = g_DirectProducts[0];
        g_State[0].Gamepad.wButtons = original_first ? XINPUT_GAMEPAD_B : XINPUT_GAMEPAD_A;
        dmPlatform::Win32PollJoysticks(true, 12200);
        CheckIdenticalPadInputs(true);
        EXPECT_EQ(1U, m_Events.m_Disconnected[0]);
        EXPECT_EQ(1U, m_Events.m_Disconnected[1]);

        // A user number can disappear while both physical pads are still present.
        // Neither the old alias nor the order of the samples identifies the survivor.
        g_Connected[0] = false;
        dmPlatform::Win32PollJoysticks(true, 15200);
        CheckIdenticalPadInputs(false);
        dmPlatform::Win32PollJoysticks(true, 18200);
        CheckIdenticalPadInputs(false);

        g_Connected[0] = true;
        dmPlatform::Win32PollJoysticks(true, 21200);
        CheckIdenticalPadInputs(true);
    }

    void CheckSecondPadArrival(bool notify, UINT raw_device_count)
    {
        g_DirectDeviceCount = 2;
        g_DirectButtonCount = 2;
        g_DirectStates[1].rgbButtons[1] = 0x80;
        g_RawInputDeviceCount = raw_device_count;
        g_XInputProduct[0] = g_DirectProducts[1];
        g_Connected[0] = true;
        g_State[0].Gamepad.wButtons = XINPUT_GAMEPAD_B;
        if (notify)
        {
            dmPlatform::Win32JoysticksChanged();
        }

        const bool use_xinput = g_DirectProducts[0] != g_DirectProducts[1];
        DWORD now = notify ? 200 : 3100;
        for (int i = 0; i < 2; ++i)
        {
            dmPlatform::Win32PollJoysticks(true, now);
            const dmPlatform::Win32JoystickPacket* first = dmPlatform::GetWin32JoystickPacket(0);
            const dmPlatform::Win32JoystickPacket* second = dmPlatform::GetWin32JoystickPacket(1);
            EXPECT_TRUE(first && !first->m_IsXInput && first->m_Buttons[0]);
            EXPECT_TRUE(second && second->m_IsXInput == use_xinput && second->m_Buttons[1]);
            now += 3000;
        }

        // Losing Raw Input on the next notification must not expose B a second time.
        g_RawInputDeviceCount = 0;
        dmPlatform::Win32JoysticksChanged();
        dmPlatform::Win32PollJoysticks(true, now);
        EXPECT_EQ(0U, m_Events.m_Disconnected[0]);
        EXPECT_EQ(1U, m_Events.m_Connected[1]);
        EXPECT_EQ(0U, m_Events.m_Disconnected[1]);
        EXPECT_EQ(0U, m_Events.m_Connected[2]);
    }

    void CheckTwoPadArrival(WORD third_product, UINT raw_device_count)
    {
        g_DirectDeviceCount = 3;
        g_DirectProducts[2] = third_product;
        const bool use_xinput = g_DirectProducts[0] != g_DirectProducts[1];
        g_DirectButtonCount = 3;
        g_DirectStates[1].rgbButtons[1] = 0x80;
        g_DirectStates[2].rgbButtons[2] = 0x80;
        g_RawInputDeviceCount = raw_device_count;
        g_XInputProduct[0] = g_DirectProducts[1];
        g_XInputProduct[3] = third_product;
        g_Connected[0] = g_Connected[3] = true;
        g_State[0].Gamepad.wButtons = XINPUT_GAMEPAD_B;
        g_State[3].Gamepad.wButtons = XINPUT_GAMEPAD_X;
        const uint32_t enumerations = g_DirectEnumerations;
        dmPlatform::Win32JoysticksChanged();
        for (DWORD now = 200; now <= 6200; now += 3000)
        {
            dmPlatform::Win32PollJoysticks(true, now);
            const dmPlatform::Win32JoystickPacket* first = dmPlatform::GetWin32JoystickPacket(0);
            const dmPlatform::Win32JoystickPacket* second = dmPlatform::GetWin32JoystickPacket(1);
            const dmPlatform::Win32JoystickPacket* third = dmPlatform::GetWin32JoystickPacket(2);
            EXPECT_TRUE(first && !first->m_IsXInput && first->m_Buttons[0]);
            EXPECT_TRUE(second && second->m_IsXInput == use_xinput && second->m_Buttons[1]);
            EXPECT_TRUE(third && third->m_IsXInput == use_xinput && third->m_Buttons[2]);
            EXPECT_EQ(0U, m_Events.m_Disconnected[0]);
            EXPECT_EQ(1U, m_Events.m_Connected[1]);
            EXPECT_EQ(1U, m_Events.m_Connected[2]);
            EXPECT_EQ(0U, m_Events.m_Connected[3]);
        }

        // Only an incomplete group needs further scans on the timer.
        const uint32_t scans = use_xinput ? 1 : 3;
        EXPECT_EQ(enumerations + scans, g_DirectEnumerations);
        EXPECT_EQ(scans, g_RawInputListReads);
        g_RawInputDeviceCount = 0;
        dmPlatform::Win32JoysticksChanged();
        dmPlatform::Win32PollJoysticks(true, 6300);
        EXPECT_EQ(0U, m_Events.m_Disconnected[0]);
        EXPECT_EQ(0U, m_Events.m_Disconnected[1]);
        EXPECT_EQ(0U, m_Events.m_Disconnected[2]);
        EXPECT_EQ(0U, m_Events.m_Connected[3]);
    }

    void CheckTimerDiscovery(UINT initial_direct_count)
    {
        g_DirectDeviceCount = initial_direct_count;
        Open();
        g_DirectDeviceCount = 2;
        g_RawInputDeviceCount = 3;
        g_XInputProduct[0] = g_XInputProduct[3];
        g_Connected[0] = g_Connected[3] = true;
        g_State[0].Gamepad.wButtons = XINPUT_GAMEPAD_A;
        g_State[3].Gamepad.wButtons = XINPUT_GAMEPAD_B;
        dmPlatform::Win32PollJoysticks(true, 3100);
        dmPlatform::Win32PollJoysticks(true, 6100);
        const dmPlatform::Win32JoystickPacket* first = dmPlatform::GetWin32JoystickPacket(0);
        const dmPlatform::Win32JoystickPacket* second = dmPlatform::GetWin32JoystickPacket(1);
        EXPECT_TRUE(first && first->m_IsXInput && first->m_Buttons[0]);
        EXPECT_TRUE(second && second->m_IsXInput && second->m_Buttons[1]);

        // The first notification comes after both Raw Input paths disappear.
        g_RawInputDeviceCount = 0;
        dmPlatform::Win32JoysticksChanged();
        dmPlatform::Win32PollJoysticks(true, 6200);
        dmPlatform::Win32PollJoysticks(true, 9200);
        EXPECT_EQ(0U, m_Events.m_Connected[2]);
        EXPECT_FALSE(dmPlatform::GetWin32JoystickPacket(2));
        g_RawInputDeviceCount = 3;
        dmPlatform::Win32PollJoysticks(true, 12200);
        EXPECT_EQ(0U, m_Events.m_Disconnected[2]);
        EXPECT_EQ(1U, m_Events.m_Connected[1]);
        EXPECT_EQ(0U, m_Events.m_Disconnected[1]);
    }

    void CheckUnplugInReverseOrder(bool notify, WORD surviving_product)
    {
        g_DirectDeviceCount = 2;
        g_RawInputDeviceCount = 3;
        g_Connected[0] = g_Connected[3] = true;
        g_XInputProduct[0] = g_XInputProduct[3];
        g_State[0].Gamepad.wButtons = XINPUT_GAMEPAD_B;
        g_State[3].Gamepad.wButtons = XINPUT_GAMEPAD_A;
        Open();
        EXPECT_EQ(1U, m_Events.m_Connected[0]);
        EXPECT_EQ(1U, m_Events.m_Connected[1]);
        EXPECT_EQ(0U, m_Events.m_Connected[2]);

        // User 0 is the second DirectInput instance. The remaining alias must survive a missing Raw Input list.
        g_Connected[0] = false;
        g_XInputProduct[3] = surviving_product;
        g_DirectDeviceCount = 1;
        g_RawInputDeviceCount = 0;
        if (notify)
        {
            dmPlatform::Win32JoysticksChanged();
        }

        dmPlatform::Win32PollJoysticks(true, notify ? 200 : 3100);
        EXPECT_FALSE(dmPlatform::GetWin32JoystickPacket(0));
        g_XInputProduct[3] = g_DirectProducts[0];
        g_RawInputDeviceCount = 2;
        dmPlatform::Win32PollJoysticks(true, 6100);
        const dmPlatform::Win32JoystickPacket* second = dmPlatform::GetWin32JoystickPacket(1);
        EXPECT_TRUE(second && second->m_IsXInput && second->m_Buttons[0]);
        EXPECT_EQ(1U, m_Events.m_Disconnected[0]);
        EXPECT_EQ(1U, m_Events.m_Connected[0]);
        EXPECT_EQ(0U, m_Events.m_Disconnected[1]);
        EXPECT_FALSE(dmPlatform::GetWin32JoystickPacket(0));
    }

};

// One successful XInput sample must leave both identical controllers usable across rescans.
TEST_F(Win32JoystickHandoff, IdenticalControllers)
{
    g_DirectDeviceCount = 2;
    g_DirectButtonCount = 2;
    g_DirectStates[1].rgbButtons[1] = 0x80;
    Open();
    EXPECT_EQ(1U, m_Events.m_Connected[0]);
    EXPECT_EQ(1U, m_Events.m_Connected[1]);

    g_RawInputDeviceCount = 3;
    g_XInputProduct[0] = g_XInputProduct[3];
    g_Connected[0] = g_Connected[3] = true;
    g_State[0].Gamepad.wButtons = XINPUT_GAMEPAD_A;
    g_StateResult[3] = ERROR_DEVICE_NOT_CONNECTED;
    dmPlatform::Win32PollJoysticks(true, 3100);
    const dmPlatform::Win32JoystickPacket* first = dmPlatform::GetWin32JoystickPacket(0);
    EXPECT_TRUE(first && !first->m_IsXInput);
    EXPECT_TRUE(first && first->m_Buttons[0]);

    dmPlatform::Win32PollJoysticks(true, 6100);
    dmPlatform::Win32JoysticksChanged();
    dmPlatform::Win32PollJoysticks(true, 6200);
    EXPECT_EQ(0U, m_Events.m_Disconnected[1]);
    const dmPlatform::Win32JoystickPacket* second = dmPlatform::GetWin32JoystickPacket(1);
    EXPECT_TRUE(second && !second->m_IsXInput);
    EXPECT_TRUE(second && second->m_Buttons[1]);

    g_StateResult[3] = ERROR_SUCCESS;
    g_State[3].Gamepad.wButtons = XINPUT_GAMEPAD_B;
    dmPlatform::Win32PollJoysticks(true, 9200);
    second = dmPlatform::GetWin32JoystickPacket(1);
    EXPECT_TRUE(second && second->m_IsXInput);
    EXPECT_TRUE(second && second->m_Buttons[1]);
    EXPECT_EQ(1U, m_Events.m_Disconnected[0]);
    EXPECT_EQ(1U, m_Events.m_Disconnected[1]);
    EXPECT_EQ(2U, m_Events.m_Connected[0]);
    EXPECT_EQ(2U, m_Events.m_Connected[1]);
    g_RawInputDeviceCount = 0;
    dmPlatform::Win32JoysticksChanged();
    dmPlatform::Win32PollJoysticks(true, 9300);
    EXPECT_EQ(0U, m_Events.m_Connected[2]);
}

// A single XInput user must not replace the first of two identical pads just because it was enumerated first.
TEST_F(Win32JoystickHandoff, IdenticalControllersInReverseOrder)
{
    CheckReverseDiscovery(3);
}

// Both interfaces of a new pad can arrive together while an identical pad still uses DirectInput.
TEST_F(Win32JoystickHandoff, SimultaneousInterfaces)
{
    Open();
    CheckSecondPadArrival(true, 3);
}

// The XInput retry can discover both interfaces before Windows sends a device notification.
TEST_F(Win32JoystickHandoff, SimultaneousInterfacesOnTimer)
{
    Open();
    CheckSecondPadArrival(false, 3);
}

// Two new XInput pads of the same model must leave an existing DirectInput pad connected.
TEST_F(Win32JoystickHandoff, TwoIdenticalArrivals)
{
    Open();
    CheckTwoPadArrival(g_DirectProducts[1], 4);
}

// A legacy pad with no Raw Input path must not block a different pad on an older XInput driver.
TEST_F(Win32JoystickHandoff, LegacyNeighborWithoutExtendedCapabilities)
{
    g_ExtendedAvailable = false;
    g_DirectProducts[0] = 0x02fd;
    Open();
    g_FirstRawInputDevice = 1;
    CheckSecondPadArrival(true, 2);
}

// A legacy pad with no Raw Input path must leave both new pads usable without extended XInput IDs.
TEST_F(Win32JoystickHandoff, TwoArrivalsBesideLegacyPad)
{
    g_ExtendedAvailable = false;
    g_DirectProducts[0] = 0x02fd;
    Open();
    g_FirstRawInputDevice = 1;
    CheckTwoPadArrival(g_DirectProducts[1], 3);
}

// Without hardware IDs, even different models can supply the two new DirectInput instances in either order.
TEST_F(Win32JoystickHandoff, DifferentModelsBesideLegacyPad)
{
    g_ExtendedAvailable = false;
    g_DirectProducts[0] = 0x02fd;
    Open();
    g_FirstRawInputDevice = 1;
    CheckTwoPadArrival(0x02d1, 3);
}

// Two pairs must keep all four inputs usable while a sample and a hardware ID are missing.
TEST_F(Win32JoystickHandoff, PendingSampleBesideUnidentifiedUser)
{
    g_DirectButtonCount = 4;
    g_DirectHatCount = 0;
    for (unsigned i = 1; i < 4; ++i)
    {
        g_DirectStates[i].rgbButtons[i] = 0x80;
    }

    Open();
    g_DirectDeviceCount = 4;
    g_DirectProducts[1] = g_DirectProducts[3] = 0x02fd;
    g_DirectProducts[2] = g_DirectProducts[0];
    g_FirstRawInputDevice = 1;
    g_RawInputDeviceCount = 4;
    g_Connected[0] = g_Connected[1] = g_Connected[3] = true;
    g_XInputProduct[0] = g_DirectProducts[1];
    g_StateResult[0] = ERROR_DEVICE_NOT_CONNECTED;
    g_State[0].Gamepad.wButtons = XINPUT_GAMEPAD_Y;
    g_State[1].Gamepad.wButtons = XINPUT_GAMEPAD_B;
    g_State[3].Gamepad.wButtons = XINPUT_GAMEPAD_X;
    dmPlatform::Win32JoysticksChanged();
    for (DWORD now = 200; now <= 3200; now += 3000)
    {
        dmPlatform::Win32PollJoysticks(true, now);
        for (unsigned i = 0; i < 4; ++i)
        {
            const dmPlatform::Win32JoystickPacket* packet = dmPlatform::GetWin32JoystickPacket(i);
            EXPECT_TRUE(packet && !packet->m_IsXInput && packet->m_Buttons[i]);
            EXPECT_EQ(0U, m_Events.m_Disconnected[i]);
        }

        g_StateResult[0] = ERROR_SUCCESS;
    }

    // User 1 still has no ID, but the other three users now account for every other path.
    g_FirstRawInputDevice = 0;
    g_RawInputDeviceCount = 5;
    g_Connected[2] = true;
    g_XInputProduct[2] = g_DirectProducts[0];
    g_State[2].Gamepad.wButtons = XINPUT_GAMEPAD_A;
    dmPlatform::Win32PollJoysticks(true, 6200);
    unsigned presses[4] = {};
    for (unsigned i = 0; i < 4; ++i)
    {
        const dmPlatform::Win32JoystickPacket* packet = dmPlatform::GetWin32JoystickPacket(i);
        EXPECT_TRUE(packet && packet->m_IsXInput);
        for (unsigned j = 0; packet && j < 4; ++j)
        {
            presses[j] += packet->m_Buttons[j];
        }
    }

    for (unsigned i = 0; i < 4; ++i)
    {
        EXPECT_EQ(1U, presses[i]);
    }

    EXPECT_EQ(0U, m_Events.m_Connected[4]);
}

// A timer scan must remember the new pad's own interface before its Raw Input path disappears.
TEST_F(Win32JoystickHandoff, LegacyNeighborOnTimer)
{
    g_DirectProducts[0] = 0x02fd;
    Open();
    g_FirstRawInputDevice = 1;
    CheckSecondPadArrival(false, 2);
}

// A timer handover must remember the other pad's DirectInput instance before Raw Input disappears.
TEST_F(Win32JoystickHandoff, TimerHandoverWithTwoUsers)
{
    CheckTimerDiscovery(1);
}

// Timer discovery must also pair new interfaces when there was no DirectInput pad to hand over.
TEST_F(Win32JoystickHandoff, TimerArrivalWithoutDirectInputPads)
{
    CheckTimerDiscovery(0);
}

// Looking for a timer arrival's alias must not publish the same pad twice while its path is unknown.
TEST_F(Win32JoystickHandoff, TimerArrivalWithoutRawInput)
{
    g_DirectDeviceCount = 0;
    Open();
    g_DirectDeviceCount = 1;
    g_Connected[3] = true;
    dmPlatform::Win32PollJoysticks(true, 3100);
    EXPECT_EQ(1U, m_Events.m_Connected[0]);
    EXPECT_EQ(0U, m_Events.m_Connected[1]);
}

// Two XInput users can appear while only one of their DirectInput interfaces has a slot.
TEST_F(Win32JoystickHandoff, PendingUserWithOneWorkingPad)
{
    Open();
    g_DirectDeviceCount = 2;
    g_DirectButtonCount = 2;
    g_DirectStates[1].rgbButtons[1] = 0x80;
    g_RawInputDeviceCount = 3;
    g_XInputProduct[0] = g_XInputProduct[3];
    g_Connected[0] = g_Connected[3] = true;
    g_State[0].Gamepad.wButtons = XINPUT_GAMEPAD_B;
    g_State[3].Gamepad.wButtons = XINPUT_GAMEPAD_A;
    g_StateResult[3] = ERROR_DEVICE_NOT_CONNECTED;
    dmPlatform::Win32JoysticksChanged();
    dmPlatform::Win32PollJoysticks(true, 200);
    const dmPlatform::Win32JoystickPacket* first = dmPlatform::GetWin32JoystickPacket(0);
    EXPECT_TRUE(first && !first->m_IsXInput && first->m_Buttons[0]);
    EXPECT_EQ(0U, m_Events.m_Disconnected[0]);

    // The sample order can also reverse. A must still be reported by exactly one slot.
    g_StateResult[0] = ERROR_DEVICE_NOT_CONNECTED;
    g_StateResult[3] = ERROR_SUCCESS;
    dmPlatform::Win32PollJoysticks(true, 3200);
    const dmPlatform::Win32JoystickPacket* second = dmPlatform::GetWin32JoystickPacket(1);
    EXPECT_TRUE(second && !second->m_IsXInput && second->m_Buttons[1]);
    EXPECT_EQ(1U, m_Events.m_Connected[1]);
    EXPECT_EQ(0U, m_Events.m_Disconnected[0]);

    // Both samples are ready and cover both paths, even though only A has an ID.
    g_XInputProduct[0] = 0;
    g_StateResult[0] = ERROR_SUCCESS;
    dmPlatform::Win32PollJoysticks(true, 6200);
    first = dmPlatform::GetWin32JoystickPacket(0);
    second = dmPlatform::GetWin32JoystickPacket(1);
    EXPECT_TRUE(first && second && first->m_IsXInput && second->m_IsXInput);
    EXPECT_TRUE(first && second && first->m_Buttons[0] != second->m_Buttons[0]);
    EXPECT_TRUE(first && second && first->m_Buttons[1] != second->m_Buttons[1]);

    g_XInputProduct[0] = g_DirectProducts[1];
    dmPlatform::Win32PollJoysticks(true, 9200);
    EXPECT_EQ(1U, m_Events.m_Disconnected[1]);
    EXPECT_EQ(2U, m_Events.m_Connected[1]);
    EXPECT_EQ(0U, m_Events.m_Connected[2]);
}

// A second controller with usable controls needs no ID once the working pad has a confirmed owner.
TEST_F(Win32JoystickHandoff, ExtraUserWithoutIdentity)
{
    Open();
    g_DirectDeviceCount = 2;
    g_DirectProducts[1] = 0x02fd;
    g_RawInputDeviceCount = 3;
    g_Connected[0] = g_Connected[3] = true;
    g_State[0].Gamepad.wButtons = XINPUT_GAMEPAD_B;
    g_State[3].Gamepad.wButtons = XINPUT_GAMEPAD_A;
    dmPlatform::Win32JoysticksChanged();
    dmPlatform::Win32PollJoysticks(true, 200);
    const dmPlatform::Win32JoystickPacket* first = dmPlatform::GetWin32JoystickPacket(0);
    const dmPlatform::Win32JoystickPacket* second = dmPlatform::GetWin32JoystickPacket(1);
    EXPECT_TRUE(first && first->m_IsXInput && first->m_Buttons[0]);
    EXPECT_TRUE(second && second->m_IsXInput && second->m_Buttons[1]);
    dmPlatform::Win32PollJoysticks(true, 3200);
    EXPECT_EQ(1U, m_Events.m_Connected[1]);
    EXPECT_EQ(0U, m_Events.m_Disconnected[1]);
    EXPECT_EQ(0U, m_Events.m_Connected[2]);
}

// Without hardware IDs, even different controller models need a complete set of XInput samples.
TEST_F(Win32JoystickHandoff, NoExtendedCapabilitiesInReverseOrder)
{
    g_ExtendedAvailable = false;
    g_DirectProducts[1] = 0x02fd;
    CheckReverseDiscovery(3);
}

// A missing Raw Input path is not evidence that the first visible path belongs to the first XInput user.
TEST_F(Win32JoystickHandoff, IncompleteRawInputWithoutExtendedCapabilities)
{
    g_ExtendedAvailable = false;
    g_DirectProducts[1] = 0x02fd;
    CheckReverseDiscovery(2);
}

// A confirmed DirectInput-only controller must not prevent a different pad from switching to XInput.
TEST_F(Win32JoystickHandoff, DirectInputOnlyNeighbor)
{
    g_ExtendedAvailable = false;
    g_DirectDeviceCount = 2;
    g_DirectProducts[1] = 0x02fd;
    g_SecondDeviceIsXInput = false;
    Open();

    g_RawInputDeviceCount = 3;
    g_Connected[3] = true;
    dmPlatform::Win32PollJoysticks(true, 3100);
    const dmPlatform::Win32JoystickPacket* first = dmPlatform::GetWin32JoystickPacket(0);
    const dmPlatform::Win32JoystickPacket* second = dmPlatform::GetWin32JoystickPacket(1);
    EXPECT_TRUE(first && first->m_IsXInput);
    EXPECT_TRUE(second && !second->m_IsXInput);
    EXPECT_EQ(0U, m_Events.m_Disconnected[1]);
    EXPECT_EQ(0U, m_Events.m_Connected[2]);
}

// A filtered DirectInput instance stays paired when Raw Input disappears while another identical pad arrives.
TEST_F(Win32JoystickHandoff, InitiallyFilteredController)
{
    OpenFilteredControllerWithIdenticalPad();
    g_RawInputDeviceCount = 3;
    g_Connected[3] = true;
    g_StateResult[3] = ERROR_DEVICE_NOT_CONNECTED;
    dmPlatform::Win32PollJoysticks(true, 3200);
    EXPECT_EQ(0U, m_Events.m_Disconnected[1]);
    const dmPlatform::Win32JoystickPacket* second = dmPlatform::GetWin32JoystickPacket(1);
    EXPECT_TRUE(second && !second->m_IsXInput);
    EXPECT_TRUE(second && second->m_Buttons[1]);
}

// A second Raw Input path can precede its DirectInput interface. The first player must stay connected.
TEST_F(Win32JoystickHandoff, NewPathBeforeInterface)
{
    CheckNewPathBeforeInterface(3, 1, false);
}

// A failed Raw Input list read while waiting for the new interface must not cancel the retry.
TEST_F(Win32JoystickHandoff, NewPathBeforeMissingRawInput)
{
    CheckNewPathBeforeInterface(0, 1, false);
}

// An empty DirectInput scan provides no evidence that either controller has gone away.
TEST_F(Win32JoystickHandoff, NewPathBeforeEmptyEnumeration)
{
    CheckNewPathBeforeInterface(3, 0, false);
}

// B may report its product before its first sample. Keep the existing interface with A.
TEST_F(Win32JoystickHandoff, NewPathBeforePendingUser)
{
    CheckNewPathBeforeInterface(3, 1, true);
}

// At startup XInput reports B, but only A's DirectInput interface is visible.
// When B's interface arrives it must not expose the same controller twice.
TEST_F(Win32JoystickHandoff, CrossedControllerInterfacesAtStartup)
{
    OpenCrossedControllers();
    g_DirectProducts[2] = g_DirectProducts[0];

    // A third interface arrives before its path, then the Raw Input list shrinks.
    // None of these scans can identify which interface belongs to B.
    struct Scan
    {
        uint32_t m_DirectCount;
        UINT     m_RawCount;
    };
    const Scan scans[] = { { 2, 3 }, { 3, 3 }, { 3, 4 }, { 2, 2 }, { 2, 0 } };
    for (unsigned i = 0; i < DM_ARRAY_SIZE(scans); ++i)
    {
        g_DirectDeviceCount = scans[i].m_DirectCount;
        g_RawInputDeviceCount = scans[i].m_RawCount;
        dmPlatform::Win32JoysticksChanged();
        dmPlatform::Win32PollJoysticks(true, 200 + i * 100);
        CheckOnlyBConnected();
    }

    ConnectCrossedControllerA(3600);
}

// Raw Input may identify both controllers before the timer sees the second interface.
TEST_F(Win32JoystickHandoff, CrossedInterfacesAfterPartialRawInput)
{
    OpenCrossedControllers();
    g_RawInputDeviceCount = 3;
    dmPlatform::Win32JoysticksChanged();
    dmPlatform::Win32PollJoysticks(true, 200);

    g_DirectDeviceCount = 2;
    g_RawInputDeviceCount = 2;
    dmPlatform::Win32PollJoysticks(true, 3200);
    CheckOnlyBConnected();
    ConnectCrossedControllerA(6200);
}

// A DirectInput-only pad can share the paired controller's vendor and product IDs.
TEST_F(Win32JoystickHandoff, DirectInputOnlyNeighborWithSameProduct)
{
    CheckDirectInputOnlyNeighbor(false);
}

// A late Raw Input path can identify a DirectInput-only replacement without another notification.
TEST_F(Win32JoystickHandoff, DirectInputOnlyNeighborWithLatePath)
{
    CheckDirectInputOnlyNeighbor(true);
}

// A's old alias must not claim B's sample if A stops reporting through XInput.
TEST_F(Win32JoystickHandoff, DisconnectedUserWithIdenticalPad)
{
    OpenFilteredControllerWithIdenticalPad();
    g_RawInputDeviceCount = 3;
    g_Connected[0] = false;
    g_Connected[3] = true;
    g_State[3].Gamepad.wButtons = XINPUT_GAMEPAD_B;
    for (DWORD now = 3200; now <= 9200; now += 3000)
    {
        dmPlatform::Win32PollJoysticks(true, now);
        CheckIdenticalPadInputs(false);
        EXPECT_EQ(0U, m_Events.m_Disconnected[1]);
    }

    g_Connected[0] = true;
    dmPlatform::Win32PollJoysticks(true, 12200);
    CheckIdenticalPadInputs(true);
}

// An earlier enumeration position must not let a new pad take a live user's paired interface.
TEST_F(Win32JoystickHandoff, NewInterfaceBeforePairedController)
{
    OpenFilteredControllerWithIdenticalPad();
    g_ReverseDirectOrder = true;
    g_DirectDeviceCount = 3;
    g_DirectProducts[2] = g_DirectProducts[0];
    g_DirectStates[2].rgbButtons[2] = 0x80;
    g_RawInputDeviceCount = 4;
    dmPlatform::Win32JoysticksChanged();
    dmPlatform::Win32PollJoysticks(true, 300);
    const dmPlatform::Win32JoystickPacket* first = dmPlatform::GetWin32JoystickPacket(0);
    const dmPlatform::Win32JoystickPacket* second = dmPlatform::GetWin32JoystickPacket(1);
    const dmPlatform::Win32JoystickPacket* third = dmPlatform::GetWin32JoystickPacket(2);
    EXPECT_TRUE(first && first->m_IsXInput && first->m_Buttons[0]);
    EXPECT_TRUE(second && !second->m_IsXInput && second->m_Buttons[1]);
    EXPECT_TRUE(third && !third->m_IsXInput && third->m_Buttons[2]);
    EXPECT_EQ(0U, m_Events.m_Connected[3]);
}

// A third identical pad must not displace a player just handed over from DirectInput to XInput.
TEST_F(Win32JoystickHandoff, ThirdPadAfterHandoff)
{
    CheckThirdPadAfterHandoff(false, false);
}

// Reordering existing interfaces when a third path arrives must not disconnect either player.
TEST_F(Win32JoystickHandoff, ThirdPathAfterHandoffInReverseOrder)
{
    g_ReverseDirectOrder = true;
    CheckThirdPadAfterHandoff(true, false);
}

// Without hardware IDs, XInput users can be matched to the existing interfaces in either order.
TEST_F(Win32JoystickHandoff, ThirdPathAfterHandoffWithoutHardwareIds)
{
    g_ExtendedAvailable = false;
    CheckThirdPadAfterHandoff(true, false);
}

// A third user with only a product ID must not take either of the two reordered interfaces.
TEST_F(Win32JoystickHandoff, ThirdPathWithPendingUserInReverseOrder)
{
    g_XInputProduct[3] = 0;
    g_ReverseDirectOrder = true;
    CheckThirdPadAfterHandoff(true, true);
}

// Both DirectInput interfaces can be present at startup before the first pad reports XInput.
TEST_F(Win32JoystickHandoff, IdenticalPadsAtStartup)
{
    g_DirectDeviceCount = 2;
    g_DirectButtonCount = 2;
    g_DirectStates[1].rgbButtons[1] = 0x80;
    g_RawInputDeviceCount = 3;
    g_Connected[3] = true;
    g_State[3].Gamepad.wButtons = XINPUT_GAMEPAD_B;
    Open();
    CheckIdenticalPadInputs(false);

    g_RawInputDeviceCount = 0;
    dmPlatform::Win32JoysticksChanged();
    dmPlatform::Win32PollJoysticks(true, 200);
    CheckIdenticalPadInputs(false);

    g_RawInputDeviceCount = 3;
    g_Connected[0] = true;
    g_XInputProduct[0] = g_XInputProduct[3];
    g_State[0].Gamepad.wButtons = XINPUT_GAMEPAD_A;
    dmPlatform::Win32PollJoysticks(true, 3200);
    CheckIdenticalPadInputs(true);
}

// A controller can report capabilities before its first sample. Keep the two startup
// interfaces together until both identical controllers have usable XInput samples.
TEST_F(Win32JoystickHandoff, PendingSampleAtStartup)
{
    g_DirectDeviceCount = 2;
    g_DirectButtonCount = 2;
    g_DirectStates[1].rgbButtons[1] = 0x80;
    g_RawInputDeviceCount = 3;
    g_Connected[0] = g_Connected[3] = true;
    g_XInputProduct[0] = g_XInputProduct[3];
    g_State[0].Gamepad.wButtons = XINPUT_GAMEPAD_B;
    g_State[3].Gamepad.wButtons = XINPUT_GAMEPAD_A;
    g_StateResult[3] = ERROR_DEVICE_NOT_CONNECTED;
    Open();
    CheckIdenticalPadInputs(false);
    dmPlatform::Win32PollJoysticks(true, 3100);
    CheckIdenticalPadInputs(false);

    g_StateResult[3] = ERROR_SUCCESS;
    dmPlatform::Win32PollJoysticks(true, 6100);
    CheckIdenticalPadInputs(true);
}

// A partial open must not publish the same controller twice or retire its working XInput slot.
TEST_F(Win32JoystickHandoff, FailedDirectInputFallbackOpen)
{
    CheckFailedDirectInputFallback(true);
}

// An attached controller can still have no sample after DirectInput reacquisition.
TEST_F(Win32JoystickHandoff, FailedDirectInputFallbackRead)
{
    CheckFailedDirectInputFallback(false);
}

// A failed DirectInput handover must still publish the new controller in a reused XInput slot.
TEST_F(Win32JoystickHandoff, ReplacementDuringFailedFallback)
{
    g_DirectDeviceCount = 0;
    g_Connected[0] = true;
    g_XInputProduct[0] = 0x02fd;
    Open();
    const dmPlatform::Win32JoystickPacket* packet = dmPlatform::GetWin32JoystickPacket(0);
    ASSERT_TRUE(packet && packet->m_IsXInput);
    EXPECT_STREQ("030000005e040000fd02000000000000", packet->m_Guid);

    g_DirectDeviceCount = 2;
    g_DirectButtonCount = 2;
    g_DirectStates[1].rgbButtons[1] = 0x80;
    g_RawInputDeviceCount = 3;
    g_XInputProduct[0] = g_DirectProducts[0];
    g_State[0].Gamepad.wButtons = XINPUT_GAMEPAD_A;
    g_FailCreateAttempt = g_CreateAttempts + 2;
    dmPlatform::Win32JoysticksChanged();
    dmPlatform::Win32PollJoysticks(true, 200);
    packet = dmPlatform::GetWin32JoystickPacket(0);
    ASSERT_TRUE(packet && packet->m_IsXInput && packet->m_Buttons[0]);
    EXPECT_STREQ("030000005e0400008e02000000000000", packet->m_Guid);
    EXPECT_EQ(1U, m_Events.m_Disconnected[0]);
    EXPECT_EQ(2U, m_Events.m_Connected[0]);
    EXPECT_EQ(0U, m_Events.m_Connected[1]);

    // The timer must recognize both interfaces as the replacement's model.
    dmPlatform::Win32PollJoysticks(true, 3200);
    CheckIdenticalPadInputs(false);
    g_Connected[3] = true;
    g_State[3].Gamepad.wButtons = XINPUT_GAMEPAD_B;
    dmPlatform::Win32PollJoysticks(true, 6200);
    CheckIdenticalPadInputs(true);
}

// If XInput recovers before the retry, a missing Raw Input list must not expose a third slot.
TEST_F(Win32JoystickHandoff, XInputReturnsDuringFailedFallback)
{
    g_DirectDeviceCount = 2;
    g_DirectButtonCount = 2;
    g_DirectStates[1].rgbButtons[1] = 0x80;
    g_RawInputDeviceCount = 3;
    g_Connected[0] = g_Connected[3] = true;
    g_XInputProduct[0] = g_DirectProducts[0];
    g_State[0].Gamepad.wButtons = XINPUT_GAMEPAD_A;
    g_State[3].Gamepad.wButtons = XINPUT_GAMEPAD_B;
    Open();

    g_Connected[3] = false;
    g_FailCreateAttempt = g_CreateAttempts + 1;
    dmPlatform::Win32PollJoysticks(true, 3100);
    g_RawInputDeviceCount = 0;
    g_Connected[3] = true;
    dmPlatform::Win32PollJoysticks(true, 6100);
    CheckIdenticalPadInputs(true);
    EXPECT_EQ(0U, m_Events.m_Disconnected[0]);
}

// Without the optional ID query, a single startup path cannot identify either of two users.
TEST_F(Win32JoystickHandoff, PartialStartupWithoutExtendedCapabilities)
{
    g_ExtendedAvailable = false;
    CheckPartialStartup(0, -1);
}

// Some drivers export the ID query but report ERROR_NOT_SUPPORTED for both users.
TEST_F(Win32JoystickHandoff, PartialStartupWithUnsupportedIdentities)
{
    g_XInputProduct[3] = 0;
    CheckPartialStartup(0, -1);
}

// B's product ID identifies the model, but the only visible interface may still belong to A.
TEST_F(Win32JoystickHandoff, PartialStartupWithOneIdentity)
{
    g_XInputProduct[3] = g_DirectProducts[1];
    CheckPartialStartup(0, -1);
}

// Losing one XInput user a scan earlier cannot confirm the other user's provisional match.
TEST_F(Win32JoystickHandoff, UnidentifiedUserBeforeLateInterface)
{
    g_ExtendedAvailable = false;
    CheckPartialStartup(0, 1);
}

// A provisional interface can change XInput user when the original candidate drops out.
TEST_F(Win32JoystickHandoff, UnidentifiedUserBeforeLateInterfaceReversed)
{
    g_XInputProduct[3] = 0;
    CheckPartialStartup(3, 1);
}

// The missing interface may still belong to the remaining user after an empty scan.
TEST_F(Win32JoystickHandoff, UnidentifiedUserAfterEmptyEnumeration)
{
    g_ExtendedAvailable = false;
    CheckPartialStartup(3, 0);
}

// Even with both product IDs, an empty scan cannot resolve two pads of the same model.
TEST_F(Win32JoystickHandoff, IdenticalUsersAfterEmptyEnumeration)
{
    g_XInputProduct[0] = g_XInputProduct[3] = g_DirectProducts[0];
    CheckPartialStartup(0, 0);
}

// A late interface of another model completes the pair without any more timer scans.
TEST_F(Win32JoystickHandoff, UnidentifiedUsersWithDifferentModels)
{
    g_ExtendedAvailable = false;
    OpenPartialStartup(0);
    g_DirectProducts[1] = 0x02fd;
    g_DirectDeviceCount = 2;
    g_RawInputDeviceCount = 3;
    const uint32_t scans = g_DirectEnumerations;
    dmPlatform::Win32PollJoysticks(true, 3100);
    dmPlatform::Win32PollJoysticks(true, 6100);
    CheckIdenticalPadInputs(true);
    EXPECT_EQ(scans + 1, g_DirectEnumerations);
}

// A single interface cannot identify the XInput user when both identical paths are already visible.
TEST_F(Win32JoystickHandoff, PartialStartupEnumeration)
{
    g_DirectButtonCount = 2;
    g_DirectStates[1].rgbButtons[1] = 0x80;
    g_RawInputDeviceCount = 3;
    g_Connected[3] = true;
    g_State[3].Gamepad.wButtons = XINPUT_GAMEPAD_B;
    Open();

    g_DirectDeviceCount = 2;
    dmPlatform::Win32JoysticksChanged();
    dmPlatform::Win32PollJoysticks(true, 200);
    CheckIdenticalPadInputs(false);
    dmPlatform::Win32PollJoysticks(true, 3200);
    CheckIdenticalPadInputs(false);
}

// A partial scan sees only A's interface, but the first XInput user is B.
TEST_F(Win32JoystickHandoff, PartialStartupEnumerationReversedUsers)
{
    g_DirectButtonCount = 2;
    g_DirectStates[1].rgbButtons[1] = 0x80;
    g_RawInputDeviceCount = 3;
    g_Connected[0] = g_Connected[3] = true;
    g_XInputProduct[0] = g_DirectProducts[1];
    g_State[0].Gamepad.wButtons = XINPUT_GAMEPAD_B;
    g_State[3].Gamepad.wButtons = XINPUT_GAMEPAD_A;
    Open();
    CheckIdenticalPadInputs(true);
    // A missing Raw Input list must not turn a provisional match into a confirmed alias.
    g_RawInputDeviceCount = 0;
    dmPlatform::Win32PollJoysticks(true, 3100);
    CheckIdenticalPadInputs(true);
    EXPECT_EQ(0U, m_Events.m_Disconnected[0]);
    EXPECT_EQ(0U, m_Events.m_Disconnected[1]);

    // Only A's path is visible when its XInput user disappears.
    g_RawInputDeviceCount = 2;
    g_Connected[3] = false;
    dmPlatform::Win32PollJoysticks(true, 6100);
    EXPECT_EQ(0U, m_Events.m_Disconnected[0]);
    EXPECT_FALSE(dmPlatform::GetWin32JoystickPacket(1));

    // A successful but empty scan is still incomplete.
    g_DirectDeviceCount = 0;
    dmPlatform::Win32PollJoysticks(true, 9100);

    // Both interfaces become visible without another notification.
    g_RawInputDeviceCount = 3;
    g_DirectDeviceCount = 2;
    dmPlatform::Win32PollJoysticks(true, 12100);
    CheckIdenticalPadInputs(false);
    dmPlatform::Win32PollJoysticks(true, 15100);
    CheckIdenticalPadInputs(false);

    g_Connected[3] = true;
    dmPlatform::Win32PollJoysticks(true, 18100);
    CheckIdenticalPadInputs(true);
}

// A DirectInput-only pad can enumerate before CreateDevice succeeds. Retry on the timer, then stop.
TEST_F(Win32JoystickHandoff, RetryDirectInputOpen)
{
    g_DirectDeviceCount = 0;
    Open();
    g_DirectDeviceCount = 1;
    g_FailCreateAttempt = 1;
    dmPlatform::Win32JoysticksChanged();
    dmPlatform::Win32PollJoysticks(true, 200);
    EXPECT_EQ(1U, g_CreateAttempts);
    EXPECT_EQ(0U, m_Events.m_Connected[0]);
    EXPECT_FALSE(dmPlatform::GetWin32JoystickPacket(0));

    dmPlatform::Win32PollJoysticks(true, 3199);
    EXPECT_EQ(1U, g_CreateAttempts);
    dmPlatform::Win32PollJoysticks(true, 3200);
    EXPECT_EQ(2U, g_CreateAttempts);
    const dmPlatform::Win32JoystickPacket* packet = dmPlatform::GetWin32JoystickPacket(0);
    EXPECT_TRUE(packet && !packet->m_IsXInput && !packet->m_InputLost && packet->m_Buttons[0]);
    EXPECT_EQ(1U, m_Events.m_Connected[0]);

    const uint32_t scans = g_DirectEnumerations;
    dmPlatform::Win32PollJoysticks(true, 6200);
    EXPECT_EQ(scans, g_DirectEnumerations);
    EXPECT_EQ(2U, g_CreateAttempts);
    EXPECT_EQ(1U, m_Events.m_Connected[0]);
    EXPECT_EQ(0U, m_Events.m_Disconnected[0]);
}

// A failed enumeration must retry on the timer even without a second device notification.
TEST_F(Win32JoystickHandoff, IdenticalPadsAfterFailedEnumeration)
{
    g_DirectDeviceCount = 2;
    g_DirectButtonCount = 2;
    g_DirectStates[1].rgbButtons[1] = 0x80;
    g_RawInputDeviceCount = 3;
    g_Connected[3] = true;
    g_State[3].Gamepad.wButtons = XINPUT_GAMEPAD_B;
    g_DirectEnumResult = DIERR_GENERIC;
    Open();
    EXPECT_EQ(1U, m_Events.m_Connected[0]);
    EXPECT_EQ(0U, m_Events.m_Connected[1]);

    g_DirectEnumResult = DI_OK;
    const uint32_t scans = g_DirectEnumerations;
    dmPlatform::Win32PollJoysticks(true, 200);
    EXPECT_EQ(scans, g_DirectEnumerations);
    dmPlatform::Win32PollJoysticks(true, 3100);
    CheckIdenticalPadInputs(false);
    dmPlatform::Win32PollJoysticks(true, 6100);
    CheckIdenticalPadInputs(false);
}

// DirectInput enumeration can be the reverse of XInput user order when one identical pad is unplugged.
TEST_F(Win32JoystickHandoff, UnplugInReverseOrder)
{
    CheckUnplugInReverseOrder(true, g_DirectProducts[0]);
}

// An XInput disconnect can also be detected by polling before Windows sends a device notification.
TEST_F(Win32JoystickHandoff, UnplugInReverseOrderOnTimer)
{
    CheckUnplugInReverseOrder(false, g_DirectProducts[0]);
}

// A transiently unreadable ID must not reintroduce the surviving pad through DirectInput.
TEST_F(Win32JoystickHandoff, UnplugWithMissingIdentity)
{
    CheckUnplugInReverseOrder(true, 0);
}

// A provisional pairing must yield a surviving instance to a controller with a known product.
TEST_F(Win32JoystickHandoff, UnplugWithProvisionalPairing)
{
    g_DirectDeviceCount = 3;
    g_DirectProducts[1] = 0x02fd;
    g_DirectProducts[2] = g_DirectProducts[0];
    g_RawInputDeviceCount = 4;
    g_Connected[0] = g_Connected[1] = g_Connected[3] = true;
    g_XInputProduct[3] = 0;
    Open();
    EXPECT_EQ(1U, m_Events.m_Connected[2]);

    // User 3 identifies the first model. Its assigned instance is the last one of that model.
    g_XInputProduct[3] = g_DirectProducts[0];
    dmPlatform::Win32PollJoysticks(true, 3100);
    g_XInputProduct[3] = 0;
    g_Connected[1] = false;
    g_DirectDeviceCount = 2;
    g_RawInputDeviceCount = 0;
    dmPlatform::Win32JoysticksChanged();
    dmPlatform::Win32PollJoysticks(true, 3200);
    EXPECT_FALSE(dmPlatform::GetWin32JoystickPacket(1));
    EXPECT_EQ(1U, m_Events.m_Connected[1]);
    EXPECT_EQ(1U, m_Events.m_Disconnected[1]);
    EXPECT_EQ(0U, m_Events.m_Disconnected[0]);
    EXPECT_EQ(0U, m_Events.m_Disconnected[2]);
}

// A late DirectInput interface must leave the other pad working even if enumeration fails initially.
TEST_F(Win32JoystickHandoff, LateDirectInputInterface)
{
    g_Connected[0] = true;
    g_XInputProduct[0] = g_DirectProducts[1];
    g_State[0].Gamepad.wButtons = XINPUT_GAMEPAD_B;
    Open();
    EXPECT_EQ(1U, m_Events.m_Connected[0]);
    EXPECT_EQ(1U, m_Events.m_Connected[1]);

    // Both paths are visible before the device notification. The original DirectInput pad holds A.
    g_DirectDeviceCount = 2;
    g_DirectButtonCount = 2;
    g_DirectStates[1].rgbButtons[1] = 0x80;
    g_RawInputDeviceCount = 3;
    g_DirectEnumResult = DIERR_GENERIC;
    dmPlatform::Win32PollJoysticks(true, 3100);
    const dmPlatform::Win32JoystickPacket* second = dmPlatform::GetWin32JoystickPacket(1);
    EXPECT_TRUE(second && !second->m_IsXInput && second->m_Buttons[0]);
    EXPECT_EQ(0U, m_Events.m_Disconnected[1]);

    g_DirectEnumResult = DI_OK;
    dmPlatform::Win32PollJoysticks(true, 6100);
    dmPlatform::Win32JoysticksChanged();
    dmPlatform::Win32PollJoysticks(true, 6200);
    const dmPlatform::Win32JoystickPacket* first = dmPlatform::GetWin32JoystickPacket(0);
    second = dmPlatform::GetWin32JoystickPacket(1);
    EXPECT_TRUE(first && !first->m_IsXInput && first->m_Buttons[1]);
    EXPECT_TRUE(second && !second->m_IsXInput && second->m_Buttons[0]);
    EXPECT_EQ(0U, m_Events.m_Disconnected[1]);

    g_Connected[3] = true;
    g_State[3].Gamepad.wButtons = XINPUT_GAMEPAD_A;
    dmPlatform::Win32PollJoysticks(true, 9200);
    CheckIdenticalPadInputs(true);
    EXPECT_EQ(1U, m_Events.m_Disconnected[1]);
    EXPECT_EQ(0U, m_Events.m_Connected[2]);
}

// A failed open can also leave a live DirectInput pad beside the surviving XInput user.
TEST_F(Win32JoystickHandoff, FailedLateInterfaceWithoutRawInput)
{
    g_Connected[0] = true;
    g_XInputProduct[0] = g_DirectProducts[1];
    g_State[0].Gamepad.wButtons = XINPUT_GAMEPAD_B;
    g_DirectButtonCount = 2;
    g_DirectStates[1].rgbButtons[1] = 0x80;
    Open();

    g_DirectDeviceCount = 2;
    g_RawInputDeviceCount = 3;
    g_FailCreateAttempt = g_CreateAttempts + 1;
    dmPlatform::Win32PollJoysticks(true, 3100);
    EXPECT_EQ(0U, m_Events.m_Disconnected[0]);
    g_RawInputDeviceCount = 0;
    dmPlatform::Win32PollJoysticks(true, 6100);
    CheckIdenticalPadInputs(false);
    EXPECT_EQ(0U, m_Events.m_Disconnected[1]);
}

// Without hardware IDs, both matching paths still need separate samples before the switch.
TEST_F(Win32JoystickHandoff, LateInterfaceWithoutHardwareIds)
{
    g_ExtendedAvailable = false;
    g_Connected[0] = true;
    g_State[0].Gamepad.wButtons = XINPUT_GAMEPAD_A;
    g_DirectButtonCount = 2;
    g_DirectStates[1].rgbButtons[1] = 0x80;
    Open();

    g_DirectDeviceCount = 2;
    g_RawInputDeviceCount = 3;
    dmPlatform::Win32PollJoysticks(true, 3100);
    CheckIdenticalPadInputs(false);
    dmPlatform::Win32PollJoysticks(true, 6100);
    CheckIdenticalPadInputs(false);

    g_Connected[3] = true;
    g_State[3].Gamepad.wButtons = XINPUT_GAMEPAD_B;
    dmPlatform::Win32PollJoysticks(true, 9100);
    CheckIdenticalPadInputs(true);
}

// Filtering a late interface must work when all 16 gamepad slots are occupied.
TEST_F(Win32JoystickHandoff, LateDirectInputInterfaceAtCapacity)
{
    g_Connected[0] = true;
    g_XInputProduct[0] = g_DirectProducts[0];
    g_State[0].Gamepad.wButtons = XINPUT_GAMEPAD_B;
    g_DirectDeviceCount = 15;
    for (uint32_t i = 1; i < g_DirectDeviceCount; ++i)
    {
        g_DirectProducts[i] = 0x02fd;
    }

    Open();
    EXPECT_EQ(1U, m_Events.m_Connected[15]);

    // The last instance belongs to XInput user 0. No new slot is needed to remember it.
    g_DirectProducts[15] = g_XInputProduct[0];
    g_DirectDeviceCount = 16;
    g_RawInputDeviceCount = 2;
    dmPlatform::Win32PollJoysticks(true, 3100);
    const dmPlatform::Win32JoystickPacket* second = dmPlatform::GetWin32JoystickPacket(1);
    EXPECT_TRUE(second && !second->m_IsXInput && second->m_Buttons[0]);
    EXPECT_EQ(0U, m_Events.m_Disconnected[1]);
}

// The Raw Input marker can disappear before an initially filtered controller supplies its XInput ID.
TEST_F(Win32JoystickHandoff, InitiallyFilteredWithLateId)
{
    g_Connected[0] = true;
    g_RawInputDeviceCount = 2;
    Open();
    EXPECT_EQ(1U, m_Events.m_Connected[0]);
    EXPECT_EQ(0U, m_Events.m_Connected[1]);

    g_RawInputDeviceCount = 0;
    g_XInputProduct[0] = g_DirectProducts[0];
    dmPlatform::Win32JoysticksChanged();
    dmPlatform::Win32PollJoysticks(true, 200);
    EXPECT_EQ(1U, m_Events.m_Connected[0]);
    EXPECT_EQ(0U, m_Events.m_Disconnected[0]);
    EXPECT_EQ(0U, m_Events.m_Connected[1]);
    EXPECT_FALSE(dmPlatform::GetWin32JoystickPacket(1));
}

// A later, different product ID must free a provisional DirectInput association without reconnecting XInput.
TEST_F(Win32JoystickHandoff, InitiallyFilteredWithDifferentId)
{
    g_Connected[0] = true;
    g_RawInputDeviceCount = 2;
    Open();
    EXPECT_EQ(0U, m_Events.m_Connected[1]);

    g_RawInputDeviceCount = 0;
    dmPlatform::Win32JoysticksChanged();
    dmPlatform::Win32PollJoysticks(true, 200);
    EXPECT_EQ(0U, m_Events.m_Connected[1]);

    // The timer is the only discovery opportunity once the hardware ID becomes available.
    g_XInputProduct[0] = 0x02fd;
    dmPlatform::Win32PollJoysticks(true, 3200);
    EXPECT_EQ(1U, m_Events.m_Connected[0]);
    EXPECT_EQ(0U, m_Events.m_Disconnected[0]);
    EXPECT_EQ(1U, m_Events.m_Connected[1]);
    const dmPlatform::Win32JoystickPacket* second = dmPlatform::GetWin32JoystickPacket(1);
    EXPECT_TRUE(second && !second->m_IsXInput && second->m_Buttons[0]);
}

// The optional extended capabilities entry point must not be required for a one-slot takeover.
TEST_F(Win32JoystickHandoff, NoExtendedCapabilities)
{
    g_ExtendedAvailable = false;
    Open();
    EXPECT_EQ(1U, m_Events.m_Connected[0]);

    g_Connected[3] = true;
    g_State[3].Gamepad.wButtons = XINPUT_GAMEPAD_A;
    dmPlatform::Win32PollJoysticks(true, 3100);
    EXPECT_EQ(0U, m_Events.m_Connected[1]);
    EXPECT_EQ(0U, m_Events.m_Disconnected[0]);

    g_RawInputDeviceCount = 2;
    dmPlatform::Win32PollJoysticks(true, 6100);
    dmPlatform::Win32JoysticksChanged();
    dmPlatform::Win32PollJoysticks(true, 6200);
    const dmPlatform::Win32JoystickPacket* packet = dmPlatform::GetWin32JoystickPacket(0);
    EXPECT_TRUE(packet && packet->m_IsXInput);
    EXPECT_TRUE(packet && packet->m_Buttons[0]);
    EXPECT_EQ(1U, m_Events.m_Disconnected[0]);
    EXPECT_EQ(2U, m_Events.m_Connected[0]);
    EXPECT_EQ(0U, m_Events.m_Connected[1]);
    EXPECT_FALSE(dmPlatform::GetWin32JoystickPacket(1));
}

// A transiently missing hardware ID must never expose the same controller on two live slots.
TEST_F(Win32JoystickHandoff, DelayedExtendedCapabilities)
{
    Open();
    g_RawInputDeviceCount = 2;
    g_Connected[3] = true;
    g_XInputProduct[3] = 0;
    g_State[3].Gamepad.wButtons = XINPUT_GAMEPAD_A;
    dmPlatform::Win32PollJoysticks(true, 3100);
    EXPECT_EQ(0U, m_Events.m_Disconnected[0]);
    EXPECT_EQ(0U, m_Events.m_Connected[1]);
    EXPECT_FALSE(dmPlatform::GetWin32JoystickPacket(1));

    g_XInputProduct[3] = 0x028e;
    dmPlatform::Win32PollJoysticks(true, 6100);
    const dmPlatform::Win32JoystickPacket* packet = dmPlatform::GetWin32JoystickPacket(0);
    EXPECT_TRUE(packet && packet->m_IsXInput);
    EXPECT_TRUE(packet && packet->m_Buttons[0]);
    EXPECT_EQ(1U, m_Events.m_Disconnected[0]);
    EXPECT_EQ(2U, m_Events.m_Connected[0]);
    EXPECT_EQ(0U, m_Events.m_Connected[1]);
}

// A driver can export the optional query but never support it. Retry before retiring the only matching pad.
TEST_F(Win32JoystickHandoff, UnsupportedExtendedCapabilities)
{
    Open();
    g_RawInputDeviceCount = 2;
    g_Connected[3] = true;
    g_XInputProduct[3] = 0;
    g_State[3].Gamepad.wButtons = XINPUT_GAMEPAD_B;
    dmPlatform::Win32PollJoysticks(true, 3100);
    EXPECT_EQ(0U, m_Events.m_Disconnected[0]);
    EXPECT_EQ(0U, m_Events.m_Connected[1]);

    dmPlatform::Win32PollJoysticks(true, 6100);
    const dmPlatform::Win32JoystickPacket* packet = dmPlatform::GetWin32JoystickPacket(0);
    EXPECT_TRUE(packet && packet->m_IsXInput);
    EXPECT_TRUE(packet && packet->m_Buttons[1]);
    dmPlatform::Win32PollJoysticks(true, 9100);
    EXPECT_EQ(1U, m_Events.m_Disconnected[0]);
    EXPECT_EQ(2U, m_Events.m_Connected[0]);
    EXPECT_EQ(0U, m_Events.m_Connected[1]);
    EXPECT_FALSE(dmPlatform::GetWin32JoystickPacket(1));
}

// Two matching paths and interfaces can switch together after the same users twice lack optional IDs.
TEST_F(Win32JoystickHandoff, UnsupportedExtendedCapabilitiesPair)
{
    g_DirectDeviceCount = 2;
    g_DirectButtonCount = 2;
    g_DirectStates[1].rgbButtons[1] = 0x80;
    g_RawInputDeviceCount = 3;
    Open();
    CheckIdenticalPadInputs(false);

    g_Connected[0] = g_Connected[3] = true;
    g_XInputProduct[3] = 0;
    g_State[0].Gamepad.wButtons = XINPUT_GAMEPAD_B;
    g_State[3].Gamepad.wButtons = XINPUT_GAMEPAD_A;
    dmPlatform::Win32PollJoysticks(true, 3100);
    CheckIdenticalPadInputs(false);
    EXPECT_EQ(0U, m_Events.m_Disconnected[0]);
    EXPECT_EQ(0U, m_Events.m_Disconnected[1]);

    dmPlatform::Win32PollJoysticks(true, 6100);
    CheckIdenticalPadInputs(true);
    dmPlatform::Win32PollJoysticks(true, 9100);
    CheckIdenticalPadInputs(true);
    EXPECT_EQ(1U, m_Events.m_Disconnected[0]);
    EXPECT_EQ(1U, m_Events.m_Disconnected[1]);
    EXPECT_EQ(2U, m_Events.m_Connected[0]);
    EXPECT_EQ(2U, m_Events.m_Connected[1]);
}

// Raw Input can identify a duplicate after both APIs have already published the same controller.
TEST_F(Win32JoystickHandoff, UnsupportedIdentityWithLatePath)
{
    g_Connected[0] = true;
    Open();
    EXPECT_EQ(1U, m_Events.m_Connected[0]);
    EXPECT_EQ(1U, m_Events.m_Connected[1]);

    g_RawInputDeviceCount = 2;
    dmPlatform::Win32PollJoysticks(true, 3100);
    EXPECT_EQ(0U, m_Events.m_Disconnected[1]);
    dmPlatform::Win32PollJoysticks(true, 6100);
    const dmPlatform::Win32JoystickPacket* packet = dmPlatform::GetWin32JoystickPacket(0);
    EXPECT_TRUE(packet && packet->m_IsXInput);
    EXPECT_EQ(0U, m_Events.m_Disconnected[0]);
    EXPECT_EQ(1U, m_Events.m_Disconnected[1]);
    EXPECT_FALSE(dmPlatform::GetWin32JoystickPacket(1));
}

// Losing the optional query must not let an existing user retire a different product.
TEST_F(Win32JoystickHandoff, UnsupportedIdentityWithDifferentProduct)
{
    g_Connected[0] = true;
    g_XInputProduct[0] = 0x02fd;
    Open();

    g_XInputProduct[0] = 0;
    g_RawInputDeviceCount = 2;
    dmPlatform::Win32JoysticksChanged();
    dmPlatform::Win32PollJoysticks(true, 3100);
    dmPlatform::Win32PollJoysticks(true, 6100);
    EXPECT_EQ(0U, m_Events.m_Disconnected[0]);
    EXPECT_EQ(0U, m_Events.m_Disconnected[1]);
    const dmPlatform::Win32JoystickPacket* packet = dmPlatform::GetWin32JoystickPacket(1);
    EXPECT_TRUE(packet && !packet->m_IsXInput);

    // Its last known ID also rules it out as a second user of the two identical pads.
    g_RawInputDeviceCount = 3;
    g_Connected[3] = true;
    g_State[3].Gamepad.wButtons = XINPUT_GAMEPAD_B;
    dmPlatform::Win32PollJoysticks(true, 9100);
    packet = dmPlatform::GetWin32JoystickPacket(1);
    EXPECT_TRUE(packet && !packet->m_IsXInput && packet->m_Buttons[0]);
    EXPECT_EQ(0U, m_Events.m_Disconnected[1]);
    EXPECT_EQ(0U, m_Events.m_Connected[2]);
}

// A transient query failure breaks the run of unsupported results even while XInput samples are valid.
TEST_F(Win32JoystickHandoff, TransientExtendedCapabilities)
{
    Open();
    g_RawInputDeviceCount = 2;
    g_Connected[3] = true;
    g_XInputProduct[3] = 0;
    dmPlatform::Win32PollJoysticks(true, 3100);
    g_MissingIdentityResult = ERROR_NOT_READY;
    dmPlatform::Win32PollJoysticks(true, 6100);
    dmPlatform::Win32PollJoysticks(true, 9100);
    g_MissingIdentityResult = ERROR_NOT_SUPPORTED;
    dmPlatform::Win32PollJoysticks(true, 12100);
    EXPECT_EQ(0U, m_Events.m_Disconnected[0]);
    EXPECT_EQ(0U, m_Events.m_Connected[1]);

    g_XInputProduct[3] = g_DirectProducts[0];
    dmPlatform::Win32PollJoysticks(true, 15100);
    EXPECT_EQ(1U, m_Events.m_Disconnected[0]);
    EXPECT_EQ(2U, m_Events.m_Connected[0]);
}

// Two unidentified users must not claim the same DirectInput pad, even after repeated retries.
TEST_F(Win32JoystickHandoff, AmbiguousUnsupportedIdentities)
{
    Open();
    g_RawInputDeviceCount = 2;
    g_Connected[0] = g_Connected[3] = true;
    g_XInputProduct[3] = 0;
    dmPlatform::Win32PollJoysticks(true, 3100);
    dmPlatform::Win32PollJoysticks(true, 6100);
    EXPECT_EQ(0U, m_Events.m_Disconnected[0]);
    EXPECT_EQ(0U, m_Events.m_Connected[1]);
    const dmPlatform::Win32JoystickPacket* packet = dmPlatform::GetWin32JoystickPacket(0);
    EXPECT_TRUE(packet && !packet->m_IsXInput);
}

// The second pad can report XInput before DirectInput enumerates its interface.
TEST_F(Win32JoystickHandoff, KnownIdentityWithAnotherIdenticalPath)
{
    CheckIdenticalPadArrival(false);
}

// The first pad's XInput sample must not be published again when the second interface arrives.
TEST_F(Win32JoystickHandoff, OriginalPadReportsFirstWithAnotherIdenticalPath)
{
    CheckIdenticalPadArrival(true);
}

// An unidentified user can belong to a different model, even when two users and two identical paths are ready.
TEST_F(Win32JoystickHandoff, IdenticalPathsBesideUnidentifiedUser)
{
    Open();
    g_DirectProducts[2] = 0x02fd;
    g_RawInputDeviceCount = 4;
    g_Connected[0] = g_Connected[3] = true;
    g_State[0].Gamepad.wButtons = XINPUT_GAMEPAD_X;
    g_State[3].Gamepad.wButtons = XINPUT_GAMEPAD_B;
    dmPlatform::Win32PollJoysticks(true, 3100);
    const dmPlatform::Win32JoystickPacket* first = dmPlatform::GetWin32JoystickPacket(0);
    EXPECT_TRUE(first && !first->m_IsXInput && first->m_Buttons[0]);
    EXPECT_EQ(0U, m_Events.m_Disconnected[0]);
    EXPECT_EQ(0U, m_Events.m_Connected[1]);

    // Once the other two interfaces arrive, only the distinct model can switch.
    g_DirectDeviceCount = 3;
    g_DirectButtonCount = 2;
    g_DirectStates[1].rgbButtons[1] = 0x80;
    g_XInputProduct[0] = g_DirectProducts[2];
    dmPlatform::Win32JoysticksChanged();
    dmPlatform::Win32PollJoysticks(true, 3200);
    const dmPlatform::Win32JoystickPacket* second = dmPlatform::GetWin32JoystickPacket(1);
    const dmPlatform::Win32JoystickPacket* third = dmPlatform::GetWin32JoystickPacket(2);
    EXPECT_TRUE(second && second->m_IsXInput && second->m_Buttons[2]);
    EXPECT_TRUE(third && !third->m_IsXInput && third->m_Buttons[1]);
    EXPECT_EQ(0U, m_Events.m_Disconnected[0]);
    EXPECT_EQ(0U, m_Events.m_Connected[3]);
}

// A second IG_ path can precede its DirectInput interface. Wait until the other pad is accounted for.
TEST_F(Win32JoystickHandoff, UnsupportedIdentityWithAnotherPath)
{
    Open();
    g_DirectProducts[1] = 0x02fd;
    g_RawInputDeviceCount = 3;
    g_Connected[0] = true;
    g_State[0].Gamepad.wButtons = XINPUT_GAMEPAD_B;
    dmPlatform::Win32PollJoysticks(true, 3100);
    dmPlatform::Win32PollJoysticks(true, 6100);
    const dmPlatform::Win32JoystickPacket* packet = dmPlatform::GetWin32JoystickPacket(0);
    EXPECT_TRUE(packet && !packet->m_IsXInput && packet->m_Buttons[0]);
    EXPECT_EQ(0U, m_Events.m_Disconnected[0]);
    EXPECT_EQ(0U, m_Events.m_Connected[1]);

    g_DirectDeviceCount = 2;
    g_XInputProduct[0] = g_DirectProducts[1];
    dmPlatform::Win32PollJoysticks(true, 9100);
    EXPECT_EQ(1U, m_Events.m_Connected[1]);

    g_Connected[3] = true;
    g_XInputProduct[3] = 0;
    g_State[3].Gamepad.wButtons = XINPUT_GAMEPAD_A;
    dmPlatform::Win32PollJoysticks(true, 12100);
    EXPECT_EQ(0U, m_Events.m_Disconnected[0]);
    dmPlatform::Win32PollJoysticks(true, 15100);
    packet = dmPlatform::GetWin32JoystickPacket(0);
    EXPECT_TRUE(packet && packet->m_IsXInput && packet->m_Buttons[0]);
    EXPECT_EQ(1U, m_Events.m_Disconnected[0]);
    EXPECT_EQ(0U, m_Events.m_Disconnected[1]);
    EXPECT_EQ(0U, m_Events.m_Connected[2]);
}

// A late ID must select the correct product even when the other DirectInput device was enumerated first.
TEST_F(Win32JoystickHandoff, DelayedIdentityWithTwoProducts)
{
    g_DirectDeviceCount = 2;
    g_DirectProducts[1] = 0x02fd;
    g_DirectButtonCount = 2;
    g_DirectStates[1].rgbButtons[1] = 0x80;
    Open();

    g_RawInputDeviceCount = 3;
    g_Connected[0] = true;
    g_State[0].Gamepad.wButtons = XINPUT_GAMEPAD_B;
    dmPlatform::Win32PollJoysticks(true, 3100);
    EXPECT_EQ(0U, m_Events.m_Disconnected[0]);
    EXPECT_EQ(0U, m_Events.m_Disconnected[1]);
    EXPECT_EQ(0U, m_Events.m_Connected[2]);

    // Repeated unsupported results cannot disambiguate the two DirectInput slots.
    dmPlatform::Win32PollJoysticks(true, 6100);
    EXPECT_EQ(0U, m_Events.m_Disconnected[0]);
    EXPECT_EQ(0U, m_Events.m_Disconnected[1]);
    EXPECT_EQ(0U, m_Events.m_Connected[2]);

    g_XInputProduct[0] = g_DirectProducts[1];
    dmPlatform::Win32PollJoysticks(true, 9100);
    const dmPlatform::Win32JoystickPacket* first = dmPlatform::GetWin32JoystickPacket(0);
    const dmPlatform::Win32JoystickPacket* second = dmPlatform::GetWin32JoystickPacket(1);
    EXPECT_TRUE(first && !first->m_IsXInput && first->m_Buttons[0]);
    EXPECT_TRUE(second && second->m_IsXInput && second->m_Buttons[1]);
    EXPECT_EQ(0U, m_Events.m_Disconnected[0]);
    EXPECT_EQ(1U, m_Events.m_Disconnected[1]);
    EXPECT_EQ(0U, m_Events.m_Connected[2]);
}

// An unidentified user must leave the matching DirectInput pad for a later user whose first sample failed.
TEST_F(Win32JoystickHandoff, MissingIdentityWithPendingOwner)
{
    g_Connected[0] = true;
    Open();
    EXPECT_EQ(1U, m_Events.m_Connected[0]);
    EXPECT_EQ(1U, m_Events.m_Connected[1]);

    g_RawInputDeviceCount = 2;
    dmPlatform::Win32PollJoysticks(true, 3100);
    EXPECT_EQ(0U, m_Events.m_Disconnected[1]);

    g_Connected[3] = true;
    g_StateResult[3] = ERROR_DEVICE_NOT_CONNECTED;
    dmPlatform::Win32PollJoysticks(true, 6100);
    EXPECT_EQ(0U, m_Events.m_Disconnected[1]);
    const dmPlatform::Win32JoystickPacket* packet = dmPlatform::GetWin32JoystickPacket(1);
    EXPECT_TRUE(packet && !packet->m_IsXInput);

    g_StateResult[3] = ERROR_SUCCESS;
    dmPlatform::Win32PollJoysticks(true, 9100);
    packet = dmPlatform::GetWin32JoystickPacket(1);
    EXPECT_TRUE(packet && packet->m_IsXInput);
    EXPECT_EQ(1U, m_Events.m_Disconnected[1]);
    EXPECT_EQ(0U, m_Events.m_Disconnected[0]);
    EXPECT_EQ(0U, m_Events.m_Connected[2]);
}

// An XInput user with a late hardware ID must not take another pad's working DirectInput slot.
TEST(Win32Joystick, DelayedIdentityKeepsOtherDirectInputPad)
{
    InitMockDirectInput();
    g_Connected[0] = true;
    g_XInputProduct[0] = 0;
    HWindow window = dmPlatform::NewWindow();
    WindowCreateParams params;
    WindowCreateParamsInitialize(&params);
    params.m_GraphicsApi = WINDOW_GRAPHICS_API_DIRECTX;
    params.m_Hidden = true;
    GamepadEvents events = {};
    dmPlatform::SetGamepadEventCallback(window, OnGamepad, &events);
    ASSERT_EQ(WINDOW_RESULT_OK, dmPlatform::OpenWindow(window, params));
    dmPlatform::Win32JoysticksChanged();
    dmPlatform::Win32PollJoysticks(true, 100);
    EXPECT_EQ(1U, events.m_Connected[0]);
    EXPECT_EQ(1U, events.m_Connected[1]);

    // The IG_ path belongs to user 3. User 0's newly available product ID is different.
    g_XInputProduct[0] = 0x02fd;
    g_RawInputDeviceCount = 2;
    g_Connected[3] = true;
    g_StateResult[3] = ERROR_DEVICE_NOT_CONNECTED;
    dmPlatform::Win32JoysticksChanged();
    dmPlatform::Win32PollJoysticks(true, 200);
    EXPECT_EQ(0U, events.m_Disconnected[1]);
    const dmPlatform::Win32JoystickPacket* packet = dmPlatform::GetWin32JoystickPacket(1);
    ASSERT_TRUE(packet);
    EXPECT_FALSE(packet->m_IsXInput);
    EXPECT_EQ(1U, packet->m_Buttons[0]);

    g_StateResult[3] = ERROR_SUCCESS;
    g_State[3].Gamepad.wButtons = XINPUT_GAMEPAD_B;
    dmPlatform::Win32PollJoysticks(true, 3200);
    packet = dmPlatform::GetWin32JoystickPacket(1);
    ASSERT_TRUE(packet);
    EXPECT_TRUE(packet->m_IsXInput);
    EXPECT_EQ(1U, packet->m_Buttons[1]);
    EXPECT_EQ(1U, events.m_Disconnected[1]);
    EXPECT_EQ(2U, events.m_Connected[1]);
    EXPECT_EQ(0U, events.m_Disconnected[0]);
    EXPECT_EQ(1U, events.m_Connected[0]);
    EXPECT_FALSE(dmPlatform::GetWin32JoystickPacket(2));
    dmPlatform::DeleteWindow(window);
    g_XInputProduct[0] = 0;
    g_State[3] = XINPUT_STATE();
    g_RawInputDeviceCount = 0;
    g_Connected[0] = g_Connected[3] = false;
    g_DirectInput = 0;
}

// Matching product IDs alone must not remove a DirectInput pad. A late IG_ marker must retire its slot.
TEST(Win32Joystick, DelayedRawInputIdentity)
{
    InitMockDirectInput();
    g_Connected[3] = true;
    HWindow window = dmPlatform::NewWindow();
    WindowCreateParams params;
    WindowCreateParamsInitialize(&params);
    params.m_GraphicsApi = WINDOW_GRAPHICS_API_DIRECTX;
    params.m_Hidden = true;
    GamepadEvents events = {};
    dmPlatform::SetGamepadEventCallback(window, OnGamepad, &events);
    ASSERT_EQ(WINDOW_RESULT_OK, dmPlatform::OpenWindow(window, params));
    dmPlatform::Win32JoysticksChanged();
    dmPlatform::Win32PollJoysticks(true, 100);
    EXPECT_EQ(1U, events.m_Connected[0]);
    EXPECT_EQ(1U, events.m_Connected[1]);
    EXPECT_EQ(0U, events.m_Disconnected[1]);

    g_RawInputDeviceCount = 2;
    dmPlatform::Win32PollJoysticks(true, 3100);
    EXPECT_EQ(0U, events.m_Disconnected[0]);
    EXPECT_EQ(1U, events.m_Disconnected[1]);
    EXPECT_FALSE(dmPlatform::GetWin32JoystickPacket(1));
    dmPlatform::DeleteWindow(window);
    g_RawInputDeviceCount = 0;
    g_Connected[3] = false;
    g_DirectInput = 0;
}

// Failed reads must release held controls while preserving the device until it is unplugged.
TEST(Win32Joystick, DirectInputDisconnectAndReconnect)
{
    InitMockDirectInput();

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
    g_DirectRead = DIERR_INPUTLOST;
    dmPlatform::PollEvents(window);
    EXPECT_TRUE(dmPlatform::GetDeviceState(window, WINDOW_DEVICE_STATE_JOYSTICK_PRESENT, 0));
    EXPECT_EQ(1U, dmPlatform::GetJoystickAxes(window, 0, &axis, 1));
    EXPECT_EQ(0.0f, axis);
    EXPECT_EQ(1U, dmPlatform::GetJoystickButtons(window, 0, &button, 1));
    EXPECT_EQ(0U, button);
    EXPECT_EQ(1U, dmPlatform::GetJoystickHats(window, 0, &hat, 1));
    EXPECT_EQ(0U, hat);
    g_DirectRead = DI_OK;
    EXPECT_EQ(1U, dmPlatform::GetJoystickButtons(window, 0, &button, 1));
    EXPECT_EQ(1U, button);
    g_DirectRead = DIERR_INPUTLOST;
    g_DirectStatus = DI_NOTATTACHED;
    EXPECT_FALSE(dmPlatform::GetDeviceState(window, WINDOW_DEVICE_STATE_JOYSTICK_PRESENT, 0));
    dmPlatform::PollEvents(window);
    EXPECT_EQ(1U, events.m_Disconnected[0]);
    g_DirectRead = g_DirectStatus = DI_OK;
    SendMessageW(dmPlatform::GetWindowsHWND(window), WM_DEVICECHANGE, 0, 0);
    dmPlatform::PollEvents(window);
    EXPECT_EQ(2U, events.m_Connected[0]);
    dmPlatform::DeleteWindow(window);
    g_DirectInput = 0;
}

// Verifies the raw XInput packet consumed by the existing automatic, database, and legacy mappings.
TEST(Win32Joystick, XInputPacket)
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
TEST(Win32Joystick, DirectInputPacket)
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
