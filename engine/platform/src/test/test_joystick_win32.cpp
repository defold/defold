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

    void CheckDelayedFilter(WORD initial_product);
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
    EXPECT_EQ(1U, m_Events.m_Disconnected[0]);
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
    EXPECT_EQ(1U, m_Events.m_Disconnected[1 - slot]);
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
    EXPECT_TRUE(second && second->m_IsXInput && second->m_Buttons[1]);
    EXPECT_TRUE(third && third->m_IsXInput && third->m_Buttons[2]);
    EXPECT_EQ(0U, m_Events.m_Disconnected[0]);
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

// When both slots can switch at once, the new user must not take the waiting user's slot.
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
        EXPECT_TRUE(packet && packet->m_Buttons[slot] && packet->m_IsXInput == (slot != 0));
        EXPECT_EQ(slot ? 1U : 0U, test.m_Events.m_Disconnected[slot]);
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
        unsigned choices = order;
        for (unsigned n = steps; n > 1; --n)
        {
            unsigned index = choices % n;
            choices /= n;
            unsigned time = arrival[index];
            arrival[index] = arrival[n - 1];
            arrival[n - 1] = time;
        }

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
    EXPECT_EQ(1U, m_Events.m_Disconnected[1]);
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

    EXPECT_EQ(1U, m_Events.m_Disconnected[0]);
    EXPECT_EQ(1U, m_Events.m_Disconnected[1]);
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

        g_Mock.m_DirectDeviceCount = 2;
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
        EXPECT_EQ(1U, m_Events.m_Disconnected[0]);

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
        EXPECT_EQ(1U, m_Events.m_Disconnected[1]);
        EXPECT_EQ(early ? 1U : 0U, m_Events.m_Connected[2]);
    }
}

// Vary the model and both hardware IDs over all 75 orders of two users and two filters.
// Two live controllers must settle on two XInput slots even when identification arrives late.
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
                first |= packet->m_IsXInput && packet->m_Buttons[0];
                second |= packet->m_IsXInput && packet->m_Buttons[1];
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

// A user initially matched to A without a hardware ID can later identify itself as B.
TEST_F(Win32JoystickDiscovery, LateIdentityCorrectsHandoff)
{
    g_Mock.m_DirectLayout = MOCK_DIRECT_XBOX;
    g_Mock.m_DirectDeviceCount = 2;
    g_Mock.m_DirectProducts[1] = MAKELONG(0x045e, 0x02fd);
    g_Mock.m_DirectPaths[0] = L"HID#VID_045E&PID_028E#A";
    g_Mock.m_DirectPaths[1] = L"HID#VID_045E&PID_02FD#B";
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
    g_Mock.m_DirectPaths[1] = L"HID#VID_045E&PID_02FD&IG_00#B";
    Rescan(now);
    PollDiscovery(now, 5);
    EXPECT_EQ(1U, m_Events.m_Disconnected[0]);
    EXPECT_EQ(1U, m_Events.m_Disconnected[1]);
    EXPECT_FALSE(dmPlatform::GetWin32JoystickPacket(2));
    const dmPlatform::Win32JoystickPacket* first = dmPlatform::GetWin32JoystickPacket(0);
    const dmPlatform::Win32JoystickPacket* second = dmPlatform::GetWin32JoystickPacket(1);
    EXPECT_TRUE(first && first->m_IsXInput && first->m_Buttons[1]);
    EXPECT_TRUE(second && second->m_IsXInput && second->m_Buttons[0]);
}

// A completed handoff must not stop the next two players from waiting for each other.
TEST_F(Win32JoystickDiscovery, TwoLateUsersAfterHandoff)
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
    EXPECT_EQ(1U, m_Events.m_Disconnected[2]);

    g_Mock.m_Connected[0] = true;
    Rescan(now);
    PollDiscovery(now, 5);
    for (unsigned i = 0; i < 3; ++i)
    {
        const dmPlatform::Win32JoystickPacket* packet = dmPlatform::GetWin32JoystickPacket(i);
        EXPECT_TRUE(packet && packet->m_IsXInput && packet->m_Buttons[i]);
        EXPECT_EQ(1U, m_Events.m_Disconnected[i]);
    }

    EXPECT_EQ(0U, m_Events.m_Connected[3]);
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
    EXPECT_EQ(1U, m_Events.m_Disconnected[1]);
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
    EXPECT_EQ(1U, m_Events.m_Disconnected[1]);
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

// An initially unidentified user can be recognized as a duplicate when the hardware ID arrives.
TEST_F(Win32JoystickDiscovery, LateIdentityOnMixedControllers)
{
    OpenPathlessPair(false);
    DWORD now = GetTickCount();
    g_Mock.m_XInputProduct[3] = 0;
    StartLateUser(now);
    g_Mock.m_XInputProduct[3] = 0x028e;
    PollDiscovery(now, 5);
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
        EXPECT_EQ(1U, m_Events.m_Disconnected[1]);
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
    EXPECT_EQ(1U, m_Events.m_Disconnected[1]);
    EXPECT_EQ(2U, m_Events.m_Connected[1]);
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
    EXPECT_EQ(1U, m_Events.m_Disconnected[0]);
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
    EXPECT_EQ(1U, m_Events.m_Disconnected[0]);
    EXPECT_EQ(2U, m_Events.m_Connected[0]);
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
    EXPECT_EQ(1U, m_Events.m_Disconnected[0]);
    EXPECT_EQ(2U, m_Events.m_Connected[0]);
    EXPECT_EQ(0U, m_Events.m_Connected[1]);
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
    EXPECT_EQ(1U, m_Events.m_Disconnected[0]);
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

    EXPECT_EQ(1U, m_Events.m_Disconnected[0]);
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
    EXPECT_EQ(1U, m_Events.m_Disconnected[1]);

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
