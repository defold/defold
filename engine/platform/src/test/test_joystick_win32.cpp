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
TEST(Win32Joystick, RawInputListChangesDuringDiscovery)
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
TEST(Win32Joystick, SharedJoystickLifetime)
{
    InitMockDirectInput();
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
    EXPECT_EQ(1U, g_CreateAttempts);

    dmPlatform::DeleteWindow(first);
    EXPECT_EQ(0U, g_DirectReleases);
    g_DirectStates[0].lX = -32768;
    dmPlatform::PollEvents(second);
    const dmPlatform::Win32JoystickPacket* packet = dmPlatform::GetWin32JoystickPacket(0);
    ASSERT_TRUE(packet);
    EXPECT_EQ(-1.0f, packet->m_Axes[0]);
    EXPECT_EQ(1U, g_CreateAttempts);
    EXPECT_EQ(0U, second_events.m_Disconnected[0]);
    dmPlatform::DeleteWindow(second);
    EXPECT_EQ(1U, g_DirectReleases);
    EXPECT_FALSE(dmPlatform::GetWin32JoystickPacket(0));

    HWindow next = dmPlatform::NewWindow();
    ASSERT_TRUE(next);
    GamepadEvents next_events = {};
    dmPlatform::SetGamepadEventCallback(next, OnGamepad, &next_events);
    ASSERT_EQ(WINDOW_RESULT_OK, dmPlatform::OpenWindow(next, params));
    EXPECT_EQ(2U, g_CreateAttempts);
    EXPECT_EQ(1U, next_events.m_Connected[0]);
    EXPECT_EQ(0U, next_events.m_Disconnected[0]);
    dmPlatform::DeleteWindow(next);
    EXPECT_EQ(2U, g_DirectReleases);
    g_DirectInput = 0;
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

struct Win32JoystickDiscovery : public jc_test_base_class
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
        ASSERT_EQ(WINDOW_RESULT_OK, dmPlatform::OpenWindow(m_Window, params));
    }

    void Rescan(DWORD now)
    {
        dmPlatform::Win32JoysticksChanged();
        dmPlatform::Win32PollJoysticks(true, now);
    }

    void TearDown()
    {
        dmPlatform::DeleteWindow(m_Window);
        for (DWORD i = 0; i < XUSER_MAX_COUNT; ++i)
        {
            g_Connected[i] = false;
            g_State[i] = XINPUT_STATE();
            g_StateResult[i] = ERROR_SUCCESS;
            g_XInputProduct[i] = 0;
        }

        g_XInputProduct[3] = 0x028e;
        g_XInputAvailable = true;
        g_ExtendedAvailable = true;
        g_DirectInput = 0;
    }

};

static void ReplaceOtherUser(void* data, int slot, WindowGamepadEvent event)
{
    Win32JoystickDiscovery* test = (Win32JoystickDiscovery*)data;
    OnGamepad(&test->m_Events, slot, event);
    if (slot == 1)
    {
        g_XInputProduct[3] = 0x1234;
        g_State[3].Gamepad.wButtons = XINPUT_GAMEPAD_B;
        dmPlatform::Win32JoysticksChanged();
        dmPlatform::PollEvents(test->m_Window);
    }
}

// A callback can pump a device change between another user's state and identity queries.
TEST_F(Win32JoystickDiscovery, ReplacementDuringConnectCallback)
{
    g_DirectDeviceCount = 0;
    g_Connected[3] = true;
    g_State[3].Gamepad.wButtons = XINPUT_GAMEPAD_A;
    dmPlatform::SetGamepadEventCallback(m_Window, ReplaceOtherUser, this);
    Open();
    g_Connected[0] = true;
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
    g_DirectPaths[0] = L"\\\\?\\HID#VID_045E&PID_028E&IG_00#pad";
    Open();
    EXPECT_EQ(0U, m_Events.m_Connected[0]);
    EXPECT_EQ(1U, g_DirectReleases);
    EXPECT_EQ(0U, g_DirectReads);

    g_Connected[3] = true;
    g_StateResult[3] = ERROR_DEVICE_NOT_CONNECTED;
    Rescan(100);
    EXPECT_EQ(0U, m_Events.m_Connected[0]);
    g_StateResult[3] = ERROR_SUCCESS;
    g_State[3].Gamepad.wButtons = XINPUT_GAMEPAD_B;
    dmPlatform::Win32PollJoysticks(true, 3100);
    const dmPlatform::Win32JoystickPacket* packet = dmPlatform::GetWin32JoystickPacket(0);
    ASSERT_TRUE(packet && packet->m_IsXInput && packet->m_Buttons[1]);
    EXPECT_EQ(1U, m_Events.m_Connected[0]);
    EXPECT_EQ(0U, m_Events.m_Disconnected[0]);
    EXPECT_EQ(0U, m_Events.m_Connected[1]);
    EXPECT_EQ(2U, g_DirectEnumerations);
    EXPECT_EQ(2U, g_DirectReleases);
    EXPECT_EQ(0U, g_DirectReads);
}

// Only the IG_ instance belongs to XInput, even when both controllers report the same vendor and product.
TEST_F(Win32JoystickDiscovery, DirectInputOnlyNeighborWithSameProduct)
{
    g_DirectDeviceCount = 2;
    g_DirectLayout = MOCK_DIRECT_XBOX;
    g_DirectPaths[1] = L"\\\\?\\hid#vid_045e&pid_028e&ig_00#pad";
    g_Connected[3] = true;
    g_State[3].Gamepad.wButtons = XINPUT_GAMEPAD_B;
    Open();

    const dmPlatform::Win32JoystickPacket* first = dmPlatform::GetWin32JoystickPacket(0);
    const dmPlatform::Win32JoystickPacket* second = dmPlatform::GetWin32JoystickPacket(1);
    ASSERT_TRUE(first && first->m_IsXInput && first->m_Buttons[1]);
    ASSERT_TRUE(second && !second->m_IsXInput && second->m_Buttons[0]);
    EXPECT_STREQ(first->m_Guid, second->m_Guid);
    EXPECT_EQ(1U, g_DirectReads);
    EXPECT_EQ(1U, g_DirectReleases);

    g_ReverseDirectOrder = true;
    Rescan(100);
    dmPlatform::Win32PollJoysticks(true, 3100);
    EXPECT_EQ(2U, g_DirectEnumerations);
    EXPECT_EQ(3U, g_CreateAttempts);
    EXPECT_EQ(1U, m_Events.m_Connected[0]);
    EXPECT_EQ(1U, m_Events.m_Connected[1]);
    EXPECT_EQ(0U, m_Events.m_Connected[2]);

    // The XInput user can disappear before its DirectInput interface does.
    g_Connected[3] = false;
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
    g_DirectDeviceCount = 3;
    g_DirectPaths[0] = L"\\\\?\\HID#VID_045E&PID_028E&MI_00#rig_1234#{guid}";
    g_DirectPaths[1] = L"\\\\?\\HID#VID_045E&PID_028E&MI_00#123&IG_00#{guid}";
    g_DirectPaths[2] = L"\\\\?\\HID#VID_045E&PID_028E&iG_00#123#{guid}";
    Open();
    EXPECT_EQ(1U, m_Events.m_Connected[0]);
    EXPECT_EQ(1U, m_Events.m_Connected[1]);
    EXPECT_EQ(0U, m_Events.m_Connected[2]);
    EXPECT_EQ(2U, g_DirectReads);
    EXPECT_EQ(1U, g_DirectReleases);
}

// XUSB and Bluetooth XInputHID interfaces may have no IG_ marker. A third, ordinary HID must still work.
TEST_F(Win32JoystickDiscovery, XInputWithoutInterfaceMarker)
{
    g_DirectDeviceCount = 3;
    g_DirectLayout = MOCK_DIRECT_XBOX;
    const GUID xusb = { 0xec87f1e3, 0xc13b, 0x4100, { 0xb5, 0xf7, 0x8b, 0x84, 0xd5, 0x42, 0x60, 0xcb } };
    g_DirectClasses[1] = xusb;
    g_DirectDeviceTypes[1] = 0;
    g_DirectPaths[1] = L"\\\\?\\USB#VID_045E&PID_028E#pad#{ec87f1e3-c13b-4100-b5f7-8b84d54260cb}";
    g_DirectPaths[2] = L"\\\\?\\HID#VID_045E&PID_028E#bluetooth";
    g_XInputHidPath = g_DirectPaths[2];
    g_Connected[0] = g_Connected[3] = true;
    g_ExtendedAvailable = false;
    Open();
    const dmPlatform::Win32JoystickPacket* packet = dmPlatform::GetWin32JoystickPacket(2);
    ASSERT_TRUE(packet && !packet->m_IsXInput && packet->m_Buttons[0]);
    EXPECT_EQ(0U, m_Events.m_Connected[3]);
    EXPECT_EQ(1U, g_DirectReads);
    EXPECT_EQ(2U, g_DirectReleases);
}

// Non-HID controllers can be used even if they reject the HID interface path query.
TEST_F(Win32JoystickDiscovery, LegacyDeviceWithoutHidInterface)
{
    g_DirectDeviceTypes[0] = 0;
    g_DirectPathResult = DIERR_NOTINITIALIZED;
    Open();
    const dmPlatform::Win32JoystickPacket* packet = dmPlatform::GetWin32JoystickPacket(0);
    ASSERT_TRUE(packet && !packet->m_IsXInput && packet->m_Buttons[0]);
    EXPECT_EQ(1U, m_Events.m_Connected[0]);
    EXPECT_EQ(0U, g_DirectReleases);
}

// A legacy device with no HID path must not block an XInput user whose optional ID is missing.
TEST_F(Win32JoystickDiscovery, LegacyNeighborWithoutHardwareIds)
{
    g_DirectPathResult = DIERR_UNSUPPORTED;
    g_ExtendedAvailable = false;
    Open();
    Rescan(100);
    const dmPlatform::Win32JoystickPacket* first = dmPlatform::GetWin32JoystickPacket(0);
    ASSERT_TRUE(first && !first->m_IsXInput && first->m_Buttons[0]);

    g_Connected[0] = true;
    g_State[0].Gamepad.wButtons = XINPUT_GAMEPAD_B;
    dmPlatform::Win32PollJoysticks(true, 3100);
    const dmPlatform::Win32JoystickPacket* second = dmPlatform::GetWin32JoystickPacket(1);
    ASSERT_TRUE(second && second->m_IsXInput && second->m_Buttons[1]);
    EXPECT_STREQ("78696e70757401000000000000000000", second->m_Guid);
    EXPECT_EQ(0U, m_Events.m_Disconnected[0]);
    EXPECT_EQ(1U, m_Events.m_Connected[1]);
    EXPECT_EQ(2U, g_DirectEnumerations);
}

// Raw Input can identify an XInput alias even when a HID driver rejects the path property.
TEST_F(Win32JoystickDiscovery, UnsupportedPathWithRawXInput)
{
    g_DirectDeviceCount = 0;
    g_Connected[3] = true;
    g_DirectLayout = MOCK_DIRECT_XBOX;
    g_RawXInputOnlyProduct = MockDirectProductId();
    Open();
    g_DirectDeviceCount = 1;
    g_DirectPaths[0] = L"HID#VID_045E&PID_028E&IG_00#A";
    const HRESULT rejected[] = { DIERR_UNSUPPORTED, DIERR_OBJECTNOTFOUND, DIERR_INVALIDPARAM };
    for (unsigned i = 0; i < DM_ARRAY_SIZE(rejected); ++i)
    {
        g_DirectPathResult = rejected[i];
        Rescan(100 + i);
        EXPECT_EQ(0U, m_Events.m_Connected[1]);
    }

    g_DirectPathResult = DI_OK;
    Rescan(200);
    EXPECT_EQ(1U, m_Events.m_Connected[0]);
    EXPECT_EQ(0U, m_Events.m_Disconnected[0]);
    EXPECT_EQ(0U, m_Events.m_Connected[1]);
    EXPECT_EQ(0U, g_DirectReads);
    EXPECT_EQ(g_CreateAttempts, g_DirectReleases);
}

// Raw Input can be incomplete while Windows adds the HID device. Delay a pathless alias until it can be checked.
TEST_F(Win32JoystickDiscovery, RetryRawInputForUnsupportedPath)
{
    g_DirectDeviceCount = 0;
    g_Connected[3] = true;
    g_DirectLayout = MOCK_DIRECT_XBOX;
    Open();

    g_DirectDeviceCount = 1;
    g_DirectPathResult = DIERR_UNSUPPORTED;
    g_RawQueryFailed = true;
    Rescan(100);
    ASSERT_EQ(0U, m_Events.m_Connected[1]);

    g_RawQueryFailed = false;
    g_RawXInputOnlyProduct = MockDirectProductId();
    dmPlatform::Win32PollJoysticks(true, 3100);
    EXPECT_EQ(2U, g_RawQueryCount);
    EXPECT_EQ(0U, m_Events.m_Connected[1]);
    EXPECT_EQ(1U, m_Events.m_Connected[0]);
    EXPECT_EQ(0U, m_Events.m_Disconnected[0]);
    EXPECT_EQ(g_CreateAttempts, g_DirectReleases);
}

// A legacy HID joystick can lack a Raw Input collection. Later evidence may still identify its alias.
TEST_F(Win32JoystickDiscovery, PathlessHidWithoutRawInput)
{
    g_DirectLayout = MOCK_DIRECT_XBOX;
    g_DirectPathResult = DIERR_UNSUPPORTED;
    g_RawListEmpty = true;
    Open();
    const dmPlatform::Win32JoystickPacket* direct = dmPlatform::GetWin32JoystickPacket(0);
    ASSERT_TRUE(direct && !direct->m_IsXInput && direct->m_Buttons[0]);

    Rescan(100);
    g_RawListEmpty = false;
    g_RawXInputOnlyProduct = MockDirectProductId();
    g_Connected[3] = true;
    dmPlatform::Win32PollJoysticks(true, 3100);
    const dmPlatform::Win32JoystickPacket* packet = dmPlatform::GetWin32JoystickPacket(0);
    EXPECT_TRUE(packet && packet->m_IsXInput);
    EXPECT_EQ(1U, m_Events.m_Disconnected[0]);
    EXPECT_EQ(0U, m_Events.m_Connected[1]);
}

// Raw Input can initially list only B while DirectInput lists only A. Never keep B's handle on A.
TEST_F(Win32JoystickDiscovery, CrossedInterfacesAfterPartialRawInput)
{
    g_DirectLayout = MOCK_DIRECT_XBOX;
    g_DirectButtonCount = 2;
    g_PathResults[0] = DIERR_UNSUPPORTED;
    g_DirectPaths[0] = L"HID#VID_045E&PID_028E&IG_00#A";
    g_DirectStates[1].rgbButtons[1] = 0x80;
    g_RawDeviceMask = 1U << 1;
    g_ExtendedAvailable = false;
    g_Connected[3] = true;
    g_State[3].Gamepad.wButtons = XINPUT_GAMEPAD_A;
    Open();

    g_RawDeviceMask = 0;
    g_DirectDeviceCount = 2;
    Rescan(100);
    g_ReverseDirectOrder = true;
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

// A controller opened before Raw Input was ready must yield its slot when its same-model neighbor is DirectInput.
TEST_F(Win32JoystickDiscovery, LateMixedInterfacesRetireAlias)
{
    g_DirectLayout = MOCK_DIRECT_XBOX;
    g_DirectButtonCount = 2;
    g_PathResults[0] = DIERR_UNSUPPORTED;
    g_DirectPaths[0] = L"HID#VID_045E&PID_028E&IG_00#A";
    g_RawListEmpty = true;
    Open();
    ASSERT_EQ(1U, m_Events.m_Connected[0]);

    g_RawListEmpty = false;
    g_DirectDeviceCount = 2;
    g_DirectStates[1].rgbButtons[1] = 0x80;
    g_State[3].Gamepad.wButtons = XINPUT_GAMEPAD_A;
    g_Connected[3] = true;
    Rescan(100);
    g_ReverseDirectOrder = true;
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
    g_DirectLayout = MOCK_DIRECT_XBOX;
    g_PathResults[0] = DIERR_UNSUPPORTED;
    g_RawListEmpty = true;
    Open();
    ASSERT_EQ(1U, m_Events.m_Connected[0]);

    g_RawListEmpty = false;
    g_DirectDeviceCount = 2;
    g_DirectPaths[1] = L"HID#VID_045E&PID_028E&IG_00#B";
    g_ReverseDirectOrder = true;
    g_Connected[3] = true;
    g_State[3].Gamepad.wButtons = XINPUT_GAMEPAD_B;
    g_FailCreateAttempt = g_CreateAttempts + 1;
    Rescan(100);
    dmPlatform::Win32PollJoysticks(true, 3100);
    Rescan(3200);
    const dmPlatform::Win32JoystickPacket* first = dmPlatform::GetWin32JoystickPacket(0);
    const dmPlatform::Win32JoystickPacket* second = dmPlatform::GetWin32JoystickPacket(1);
    ASSERT_TRUE(first && !first->m_IsXInput && first->m_Buttons[0]);
    ASSERT_TRUE(second && second->m_IsXInput && second->m_Buttons[1]);
    EXPECT_EQ(0U, m_Events.m_Disconnected[0]);
    EXPECT_EQ(0U, m_Events.m_Disconnected[1]);
    EXPECT_EQ(0U, m_Events.m_Connected[2]);
}

// A pathless alias must not duplicate the XInput user or hide a same-model DirectInput device.
TEST_F(Win32JoystickDiscovery, UnsupportedPathOnSameModelAlias)
{
    g_DirectLayout = MOCK_DIRECT_XBOX;
    g_Connected[3] = true;
    g_DirectDeviceCount = 2;
    g_DirectPaths[0] = L"HID#VID_045E&PID_028E&IG_00#A";
    g_PathResults[0] = DIERR_INVALIDPARAM;
    g_DirectStates[0].rgbButtons[0] = 0;
    g_DirectStates[1].rgbButtons[0] = 0x80;
    Open();
    g_ReverseDirectOrder = true;
    Rescan(100);
    const dmPlatform::Win32JoystickPacket* direct = dmPlatform::GetWin32JoystickPacket(1);
    ASSERT_TRUE(direct && !direct->m_IsXInput && direct->m_Buttons[0]);
    EXPECT_EQ(1U, m_Events.m_Connected[0]);
    EXPECT_EQ(1U, m_Events.m_Connected[1]);
    EXPECT_EQ(0U, m_Events.m_Connected[2]);
    EXPECT_EQ(g_CreateAttempts - 1, g_DirectReleases);
}

// The known alias can arrive after a same-model device whose driver has no path property.
TEST_F(Win32JoystickDiscovery, UnsupportedPathOnSameModelNeighbor)
{
    g_DirectLayout = MOCK_DIRECT_XBOX;
    g_Connected[3] = true;
    g_DirectDeviceCount = 0;
    Open();
    g_DirectDeviceCount = 2;
    g_DirectPaths[1] = L"HID#VID_045E&PID_028E&IG_00#A";
    g_PathResults[0] = DIERR_OBJECTNOTFOUND;
    g_RawXInputOnlyProduct = MockDirectProductId();
    Rescan(100);
    ASSERT_EQ(0U, m_Events.m_Connected[1]);
    g_RawXInputOnlyProduct = 0;
    dmPlatform::Win32PollJoysticks(true, 3100);
    const dmPlatform::Win32JoystickPacket* direct = dmPlatform::GetWin32JoystickPacket(1);
    ASSERT_TRUE(direct && !direct->m_IsXInput && direct->m_Buttons[0]);
    EXPECT_EQ(1U, m_Events.m_Connected[0]);
    EXPECT_EQ(1U, m_Events.m_Connected[1]);
    EXPECT_EQ(0U, m_Events.m_Connected[2]);
    EXPECT_EQ(g_CreateAttempts - 1, g_DirectReleases);
}

// Raw Input may identify a provisional HID controller as XInput after the Bluetooth filter loads.
TEST_F(Win32JoystickDiscovery, LateRawInputFilter)
{
    g_DirectLayout = MOCK_DIRECT_XBOX;
    g_DirectPathResult = DIERR_UNSUPPORTED;
    Open();
    ASSERT_EQ(1U, m_Events.m_Connected[0]);
    g_XInputHidPath = g_DirectPaths[0];
    g_Connected[3] = true;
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
    g_DirectLayout = MOCK_DIRECT_XBOX;
    Open();
    ASSERT_EQ(1U, m_Events.m_Connected[0]);
    g_XInputHidPath = g_DirectPaths[0];
    g_Connected[3] = true;
    g_State[3].Gamepad.wButtons = XINPUT_GAMEPAD_B;
    g_FilterLookupFailed = true;
    Rescan(100);
    g_FilterLookupFailed = false;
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
    g_DirectLayout = MOCK_DIRECT_XBOX;
    g_State[3].Gamepad.wButtons = XINPUT_GAMEPAD_B;
    Open();
    ASSERT_EQ(1U, m_Events.m_Connected[0]);
    Rescan(100);
    dmPlatform::Win32PollJoysticks(true, 3100);
    dmPlatform::Win32PollJoysticks(true, 6100);

    g_XInputHidPath = g_DirectPaths[0];
    g_Connected[3] = true;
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
    g_DirectLayout = MOCK_DIRECT_XBOX;
    g_DirectDeviceCount = 2;
    g_DirectProducts[1] = MAKELONG(0x054c, 0x0ce6);
    g_DirectPaths[0] = L"HID#VID_045E&PID_028E#A";
    g_DirectPaths[1] = L"HID#VID_054C&PID_0CE6#B";
    g_PathResults[1] = DIERR_NOTINITIALIZED;
    g_DirectButtonCount = 2;
    g_DirectStates[1].rgbButtons[1] = 0x80;
    Open();
    Rescan(100);
    dmPlatform::Win32PollJoysticks(true, 3100);
    g_PathResults[1] = DIERR_UNSUPPORTED;
    dmPlatform::Win32PollJoysticks(true, 6100);
    ASSERT_EQ(1U, m_Events.m_Connected[1]);

    g_XInputHidPath = g_DirectPaths[0];
    g_Connected[3] = true;
    g_State[3].Gamepad.wButtons = XINPUT_GAMEPAD_A;
    dmPlatform::Win32PollJoysticks(true, 9100);
    const dmPlatform::Win32JoystickPacket* first = dmPlatform::GetWin32JoystickPacket(0);
    const dmPlatform::Win32JoystickPacket* second = dmPlatform::GetWin32JoystickPacket(1);
    ASSERT_TRUE(first && first->m_IsXInput && first->m_Buttons[0]);
    ASSERT_TRUE(second && !second->m_IsXInput && second->m_Buttons[1]);
    EXPECT_EQ(1U, m_Events.m_Disconnected[0]);
    EXPECT_EQ(0U, m_Events.m_Disconnected[1]);
    EXPECT_EQ(0U, m_Events.m_Connected[2]);
}

// A successful lookup can report no filters before Bluetooth installation finishes.
TEST_F(Win32JoystickDiscovery, FilterAfterBothDriversStarted)
{
    g_DirectLayout = MOCK_DIRECT_XBOX;
    g_Connected[3] = true;
    g_State[3].Gamepad.wButtons = XINPUT_GAMEPAD_B;
    Open();
    Rescan(100);
    ASSERT_EQ(1U, m_Events.m_Connected[1]);
    g_XInputHidPath = g_DirectPaths[0];
    dmPlatform::Win32PollJoysticks(true, 3100);
    const dmPlatform::Win32JoystickPacket* packet = dmPlatform::GetWin32JoystickPacket(0);
    EXPECT_TRUE(packet && packet->m_IsXInput && packet->m_Buttons[1]);
    EXPECT_FALSE(dmPlatform::GetWin32JoystickPacket(1));
    EXPECT_EQ(1U, m_Events.m_Disconnected[1]);
    EXPECT_EQ(0U, m_Events.m_Disconnected[0]);
}

// An XUSB device may have no corresponding Raw Input alias. It must not hide a second controller.
TEST_F(Win32JoystickDiscovery, PathlessNeighborOfXUSB)
{
    g_DirectLayout = MOCK_DIRECT_XBOX;
    g_Connected[3] = true;
    g_DirectDeviceCount = 2;
    static const GUID xusb = { 0xec87f1e3, 0xc13b, 0x4100, { 0xb5, 0xf7, 0x8b, 0x84, 0xd5, 0x42, 0x60, 0xcb } };
    g_DirectClasses[1] = xusb;
    g_PathResults[0] = DIERR_UNSUPPORTED;
    Open();
    const dmPlatform::Win32JoystickPacket* direct = dmPlatform::GetWin32JoystickPacket(1);
    ASSERT_TRUE(direct && !direct->m_IsXInput && direct->m_Buttons[0]);
    EXPECT_EQ(1U, m_Events.m_Connected[0]);
    EXPECT_EQ(1U, m_Events.m_Connected[1]);
    EXPECT_EQ(0U, m_Events.m_Connected[2]);
}

// A HID path rejected at startup can become readable later. Retire only a verified alias.
TEST_F(Win32JoystickDiscovery, RecheckUnsupportedHidPath)
{
    g_DirectPathResult = DIERR_UNSUPPORTED;
    Open();
    ASSERT_EQ(1U, m_Events.m_Connected[0]);

    g_DirectPathResult = DI_OK;
    g_DirectPaths[0] = L"HID#VID_045E&PID_028E&IG_00#A";
    g_Connected[3] = true;
    g_State[3].Gamepad.wButtons = XINPUT_GAMEPAD_B;
    Rescan(100);
    Rescan(200);
    unsigned active = 0;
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

// When two identical pads start in opposite orders, the first usable user must keep its slot and controls.
TEST_F(Win32JoystickDiscovery, IdenticalControllersWithDelayedUser)
{
    g_DirectDeviceCount = 2;
    g_DirectPaths[0] = L"\\\\?\\HID#VID_045E&PID_028E&IG_00#A";
    g_DirectPaths[1] = L"\\\\?\\HID#VID_045E&PID_028E&IG_00#B";
    g_Connected[0] = g_Connected[3] = true;
    g_XInputProduct[0] = g_XInputProduct[3];
    g_State[0].Gamepad.wButtons = XINPUT_GAMEPAD_A;
    g_State[3].Gamepad.wButtons = XINPUT_GAMEPAD_B;
    g_StateResult[0] = ERROR_DEVICE_NOT_CONNECTED;
    Open();
    const dmPlatform::Win32JoystickPacket* first = dmPlatform::GetWin32JoystickPacket(0);
    ASSERT_TRUE(first && first->m_IsXInput && first->m_Buttons[1]);
    EXPECT_FALSE(dmPlatform::GetWin32JoystickPacket(1));

    g_ReverseDirectOrder = true;
    Rescan(100);
    g_StateResult[0] = ERROR_SUCCESS;
    dmPlatform::Win32PollJoysticks(true, 3100);
    const dmPlatform::Win32JoystickPacket* second = dmPlatform::GetWin32JoystickPacket(1);
    ASSERT_TRUE(second && second->m_IsXInput && second->m_Buttons[0]);
    first = dmPlatform::GetWin32JoystickPacket(0);
    EXPECT_TRUE(first && first->m_Buttons[1]);
    EXPECT_EQ(1U, m_Events.m_Connected[0]);
    EXPECT_EQ(0U, m_Events.m_Disconnected[0]);
    EXPECT_EQ(1U, m_Events.m_Connected[1]);
    EXPECT_EQ(0U, g_DirectReads);

    g_Connected[3] = false;
    g_DirectDeviceCount = 1;
    Rescan(3200);
    EXPECT_FALSE(dmPlatform::GetWin32JoystickPacket(0));
    EXPECT_EQ(1U, m_Events.m_Disconnected[0]);
    EXPECT_EQ(0U, m_Events.m_Disconnected[1]);
    second = dmPlatform::GetWin32JoystickPacket(1);
    EXPECT_TRUE(second && second->m_Buttons[0]);

    g_Connected[3] = true;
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
    g_DirectLayout = MOCK_DIRECT_XBOX;
    g_DirectDeviceCount = 1;
    g_DirectButtonCount = 2;
    g_DirectPaths[0] = L"HID#VID_045E&PID_028E&IG_00#A";
    g_DirectPaths[1] = L"HID#VID_045E&PID_028E&IG_00#B";
    g_DirectStates[1].rgbButtons[1] = 0x80;
    g_XInputProduct[0] = g_XInputProduct[3];
    g_Connected[0] = g_Connected[3] = true;
    g_State[0].Gamepad.wButtons = XINPUT_GAMEPAD_B;
    g_State[3].Gamepad.wButtons = XINPUT_GAMEPAD_A;
    Open();
    const dmPlatform::Win32JoystickPacket* first = dmPlatform::GetWin32JoystickPacket(0);
    const dmPlatform::Win32JoystickPacket* second = dmPlatform::GetWin32JoystickPacket(1);
    ASSERT_TRUE(first && first->m_IsXInput && first->m_Buttons[1]);
    ASSERT_TRUE(second && second->m_IsXInput && second->m_Buttons[0]);

    g_Connected[3] = false;
    g_DirectDeviceCount = 2;
    g_ReverseDirectOrder = true;
    g_DirectRead = DIERR_INPUTLOST;
    g_FailCreateAttempt = g_CreateAttempts + 1;
    Rescan(100);
    ASSERT_EQ(1U, m_Events.m_Disconnected[1]);
    g_DirectRead = DI_OK;
    for (unsigned i = 1; i <= 100; ++i)
    {
        dmPlatform::Win32PollJoysticks(true, 100 + 3000 * i);
        ASSERT_TRUE(first->m_Buttons[1] && !first->m_Buttons[0] && !first->m_InputLost);
        ASSERT_FALSE(dmPlatform::GetWin32JoystickPacket(1));
    }

    g_Connected[3] = true;
    dmPlatform::Win32PollJoysticks(true, 303100);
    second = dmPlatform::GetWin32JoystickPacket(1);
    ASSERT_TRUE(second && second->m_IsXInput && second->m_Buttons[0] && !second->m_Buttons[1]);
    EXPECT_EQ(1U, m_Events.m_Connected[0]);
    EXPECT_EQ(0U, m_Events.m_Disconnected[0]);
    EXPECT_EQ(2U, m_Events.m_Connected[1]);
    EXPECT_EQ(0U, m_Events.m_Connected[2]);
    EXPECT_EQ(0U, g_DirectReads);
}

// An unsupported identity function must not delay two ready users, even with missing or reordered aliases.
TEST_F(Win32JoystickDiscovery, UnsupportedExtendedCapabilitiesPair)
{
    g_DirectDeviceCount = 2;
    g_DirectPaths[0] = L"HID#VID_045E&PID_028E&IG_00#A";
    g_DirectPaths[1] = L"HID#VID_045E&PID_028E&IG_00#B";
    g_DirectPaths[2] = L"HID#VID_045E&PID_028E&IG_00#C";
    g_XInputProduct[3] = 0;
    g_MissingIdentityResult = ERROR_NOT_SUPPORTED;
    Open();
    ASSERT_FALSE(dmPlatform::GetWin32JoystickPacket(0));

    g_Connected[0] = g_Connected[3] = true;
    g_State[0].Gamepad.wButtons = XINPUT_GAMEPAD_B;
    g_State[3].Gamepad.wButtons = XINPUT_GAMEPAD_A;
    dmPlatform::Win32PollJoysticks(true, 3100);
    ASSERT_EQ(1U, m_Events.m_Connected[1]);

    g_Connected[2] = true;
    g_State[2].Gamepad.wButtons = XINPUT_GAMEPAD_X;
    g_ReverseDirectOrder = true;
    const uint32_t counts[] = { 0, 1, 3 };
    for (uint32_t i = 0; i < DM_ARRAY_SIZE(counts); ++i)
    {
        g_DirectDeviceCount = counts[i];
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
    EXPECT_EQ(0U, g_DirectReads);
}

// Late IDs, a delayed first sample and a replacement must not move or release an unrelated held button.
TEST_F(Win32JoystickDiscovery, MixedControllersWithDelayedIdentity)
{
    g_DirectDeviceCount = 3;
    g_DirectLayout = MOCK_DIRECT_XBOX;
    g_DirectPaths[1] = L"\\\\?\\HID#VID_045E&PID_028E&IG_00#A";
    g_DirectPaths[2] = L"\\\\?\\HID#VID_045E&PID_02FD&IG_00#B";
    g_DirectProducts[2] = MAKELONG(0x045e, 0x02fd);
    g_Connected[0] = g_Connected[3] = true;
    g_XInputProduct[3] = 0;
    g_State[3].Gamepad.wButtons = XINPUT_GAMEPAD_B;
    g_State[0].Gamepad.wButtons = XINPUT_GAMEPAD_X;
    g_StateResult[0] = ERROR_DEVICE_NOT_CONNECTED;
    Open();
    ASSERT_EQ(1U, m_Events.m_Connected[1]);
    ASSERT_EQ(0U, m_Events.m_Connected[2]);

    g_ReverseDirectOrder = true;
    g_MissingIdentityResult = ERROR_NOT_READY;
    Rescan(100);
    g_MissingIdentityResult = ERROR_NOT_SUPPORTED;
    g_XInputProduct[0] = 0x02fd;
    g_XInputProduct[3] = 0x028e;
    g_StateResult[0] = ERROR_SUCCESS;
    dmPlatform::Win32PollJoysticks(true, 3100);
    const dmPlatform::Win32JoystickPacket* first = dmPlatform::GetWin32JoystickPacket(0);
    const dmPlatform::Win32JoystickPacket* direct = dmPlatform::GetWin32JoystickPacket(1);
    const dmPlatform::Win32JoystickPacket* second = dmPlatform::GetWin32JoystickPacket(2);
    ASSERT_TRUE(first && first->m_IsXInput && first->m_Buttons[1]);
    ASSERT_TRUE(direct && !direct->m_IsXInput && direct->m_Buttons[0]);
    ASSERT_TRUE(second && second->m_IsXInput && second->m_Buttons[2]);
    EXPECT_STREQ("030000005e040000fd02000000000000", second->m_Guid);
    EXPECT_EQ(1U, m_Events.m_Connected[0]);

    g_DirectEnumResult = DIERR_GENERIC;
    g_XInputProduct[3] = 0x1234;
    g_State[3].Gamepad.wButtons = XINPUT_GAMEPAD_Y;
    Rescan(3200);
    first = dmPlatform::GetWin32JoystickPacket(0);
    ASSERT_TRUE(first && first->m_Buttons[3] && !first->m_Buttons[1]);
    EXPECT_EQ(1U, m_Events.m_Disconnected[0]);
    EXPECT_EQ(2U, m_Events.m_Connected[0]);

    g_DirectEnumResult = DI_OK;
    g_Connected[0] = false;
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
    g_DirectDeviceCount = 0;
    for (DWORD i = 0; i < XUSER_MAX_COUNT; ++i)
    {
        g_Connected[i] = true;
        g_XInputProduct[i] = 0;
        g_State[i].Gamepad.wButtons = XINPUT_GAMEPAD_A << i;
        g_DirectPaths[i] = L"\\\\?\\HID#VID_045E&PID_028E&IG_00#pad";
    }

    Open();
    const uint32_t counts[] = { 1, 3, 0, 4, 2, 4 };
    for (unsigned i = 0; i < DM_ARRAY_SIZE(counts); ++i)
    {
        g_DirectDeviceCount = counts[i];
        g_ReverseDirectOrder = !g_ReverseDirectOrder;
        Rescan(100 + i);
        for (DWORD user = 0; user < XUSER_MAX_COUNT; ++user)
        {
            const dmPlatform::Win32JoystickPacket* packet = dmPlatform::GetWin32JoystickPacket(user);
            ASSERT_TRUE(packet && packet->m_IsXInput && packet->m_Buttons[user]);
            EXPECT_EQ(1U, m_Events.m_Connected[user]);
            EXPECT_EQ(0U, m_Events.m_Disconnected[user]);
        }

        EXPECT_EQ(0U, m_Events.m_Connected[XUSER_MAX_COUNT]);
        EXPECT_EQ(0U, g_DirectReads);
        EXPECT_EQ(g_CreateAttempts, g_DirectReleases);
    }

    // Remove users in reverse order without notifications while their aliases are still listed.
    DWORD now = 3105;
    for (DWORD remaining = XUSER_MAX_COUNT; remaining > 0; --remaining)
    {
        DWORD removed = remaining - 1;
        g_Connected[removed] = false;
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
    g_DirectDeviceCount = 0;
    g_Connected[3] = true;
    Open();
    g_DirectDeviceCount = 1;
    g_XInputHidPath = g_DirectPaths[0];
    g_FilterLookupFailed = true;
    Rescan(100);
    ASSERT_EQ(1U, g_DirectReleases);
    EXPECT_EQ(0U, m_Events.m_Connected[1]);

    g_FilterLookupFailed = false;
    dmPlatform::Win32PollJoysticks(true, 3100);
    EXPECT_EQ(2U, g_DirectReleases);
    Rescan(3200);
    EXPECT_EQ(3U, g_DirectReleases);
    EXPECT_EQ(0U, g_DirectReads);
    EXPECT_EQ(0U, m_Events.m_Connected[1]);
    EXPECT_EQ(0U, m_Events.m_Disconnected[0]);
}

// A real DirectInput controller must become usable after a failed lookup confirms no XInput filter.
TEST_F(Win32JoystickDiscovery, RetryDirectInputFilter)
{
    g_DirectDeviceCount = 0;
    Open();
    g_DirectDeviceCount = 1;
    g_FilterLookupFailed = true;
    Rescan(100);
    ASSERT_EQ(0U, m_Events.m_Connected[0]);
    g_FilterLookupFailed = false;
    dmPlatform::Win32PollJoysticks(true, 3100);
    const dmPlatform::Win32JoystickPacket* packet = dmPlatform::GetWin32JoystickPacket(0);
    ASSERT_TRUE(packet && !packet->m_IsXInput && packet->m_Buttons[0]);
    dmPlatform::Win32PollJoysticks(true, 6100);
    EXPECT_EQ(2U, g_CreateAttempts);
    EXPECT_EQ(1U, m_Events.m_Connected[0]);
}

// A permanently unreadable filter must not start an unbounded scan loop or publish an unverified pad.
TEST_F(Win32JoystickDiscovery, StopRetryOnPersistentFilterError)
{
    g_DirectDeviceCount = 0;
    Open();
    g_DirectDeviceCount = 1;
    g_FilterLookupFailed = true;
    Rescan(100);
    dmPlatform::Win32PollJoysticks(true, 3100);
    dmPlatform::Win32PollJoysticks(true, 6100);
    dmPlatform::Win32PollJoysticks(true, 9100);
    EXPECT_EQ(3U, g_CreateAttempts);
    EXPECT_EQ(3U, g_DirectReleases);
    EXPECT_EQ(0U, m_Events.m_Connected[0]);

    g_FilterLookupFailed = false;
    Rescan(9200);
    EXPECT_EQ(1U, m_Events.m_Connected[0]);
}

// A temporarily unavailable device path must be retried without publishing a duplicate in the meantime.
TEST_F(Win32JoystickDiscovery, RetryDirectInputPath)
{
    g_Connected[3] = true;
    g_DirectDeviceCount = 0;
    Open();
    g_DirectDeviceCount = 1;
    g_DirectPathResult = DIERR_NOTINITIALIZED;
    Rescan(100);
    EXPECT_EQ(1U, g_DirectReleases);
    EXPECT_EQ(0U, m_Events.m_Connected[1]);

    g_DirectPathResult = DI_OK;
    g_DirectPaths[0] = L"";
    dmPlatform::Win32PollJoysticks(true, 3100);
    EXPECT_EQ(2U, g_DirectReleases);
    EXPECT_EQ(0U, m_Events.m_Connected[1]);

    g_DirectPaths[0] = L"\\\\?\\HID#VID_045E&PID_028E&IG_00#pad";
    dmPlatform::Win32PollJoysticks(true, 6100);
    dmPlatform::Win32PollJoysticks(true, 9100);
    EXPECT_EQ(3U, g_CreateAttempts);
    EXPECT_EQ(3U, g_DirectReleases);
    EXPECT_EQ(0U, g_DirectReads);
    EXPECT_EQ(0U, m_Events.m_Connected[1]);
    EXPECT_EQ(0U, m_Events.m_Disconnected[0]);
}

// A failed path query can be followed by an empty list while a DirectInput pad is still starting.
TEST_F(Win32JoystickDiscovery, RetryAfterEmptyEnumeration)
{
    g_Connected[3] = true;
    g_State[3].Gamepad.wButtons = XINPUT_GAMEPAD_B;
    g_DirectDeviceCount = 0;
    Open();
    g_DirectDeviceCount = 1;
    g_DirectPathResult = DIERR_NOTINITIALIZED;
    Rescan(100);
    g_DirectDeviceCount = 0;
    dmPlatform::Win32PollJoysticks(true, 3100);
    EXPECT_EQ(0U, m_Events.m_Connected[1]);

    g_DirectDeviceCount = 1;
    g_DirectPathResult = DI_OK;
    dmPlatform::Win32PollJoysticks(true, 6100);
    const dmPlatform::Win32JoystickPacket* direct = dmPlatform::GetWin32JoystickPacket(1);
    ASSERT_TRUE(direct && !direct->m_IsXInput && direct->m_Buttons[0]);
    dmPlatform::Win32PollJoysticks(true, 9100);
    EXPECT_EQ(4U, g_DirectEnumerations);
    EXPECT_EQ(1U, m_Events.m_Connected[1]);
    EXPECT_EQ(1U, m_Events.m_Connected[0]);
    EXPECT_EQ(0U, m_Events.m_Disconnected[0]);
    const dmPlatform::Win32JoystickPacket* first = dmPlatform::GetWin32JoystickPacket(0);
    EXPECT_TRUE(first && first->m_IsXInput && first->m_Buttons[1]);
}

// A filtered XInput interface must not cancel the retry for a different pad missing from a partial list.
TEST_F(Win32JoystickDiscovery, RetryAfterAliasOnlyEnumeration)
{
    g_Connected[3] = true;
    g_DirectDeviceCount = 0;
    Open();
    g_DirectDeviceCount = 2;
    g_DirectLayout = MOCK_DIRECT_PS5;
    g_DirectProducts[0] = MAKELONG(0x045e, 0x028e);
    g_DirectPaths[0] = L"\\\\?\\HID#VID_045E&PID_028E&IG_00#xbox";
    g_DirectPaths[1] = L"\\\\?\\HID#VID_054C&PID_0CE6&MI_00#ps5";
    g_DirectStates[1].rgbButtons[0] = 0x80;
    // Enumerate the alias last so remembering only the last failure would end the retry too early.
    g_ReverseDirectOrder = true;
    g_DirectPathResult = DIERR_NOTINITIALIZED;
    Rescan(100);
    ASSERT_EQ(2U, g_DirectReleases);
    ASSERT_EQ(0U, m_Events.m_Connected[1]);

    g_DirectPathResult = DI_OK;
    g_DirectDeviceCount = 1;
    dmPlatform::Win32PollJoysticks(true, 3100);
    EXPECT_EQ(0U, m_Events.m_Connected[1]);

    g_DirectDeviceCount = 2;
    dmPlatform::Win32PollJoysticks(true, 6100);
    const dmPlatform::Win32JoystickPacket* direct = dmPlatform::GetWin32JoystickPacket(1);
    EXPECT_TRUE(direct && !direct->m_IsXInput && direct->m_Buttons[0]);
    EXPECT_STREQ("030000004c050000e60c000000000000", direct ? direct->m_Guid : 0);
    dmPlatform::Win32PollJoysticks(true, 9100);
    EXPECT_EQ(4U, g_DirectEnumerations);
    EXPECT_EQ(1U, m_Events.m_Connected[0]);
    EXPECT_EQ(0U, m_Events.m_Disconnected[0]);
    EXPECT_EQ(1U, m_Events.m_Connected[1]);
    EXPECT_EQ(0U, m_Events.m_Connected[2]);
}

// A second, smaller list of failures cannot turn the original two failures into a single resolved alias.
TEST_F(Win32JoystickDiscovery, RetryAfterRepeatedPartialFailure)
{
    g_Connected[3] = true;
    g_DirectDeviceCount = 0;
    Open();
    g_DirectDeviceCount = 2;
    g_DirectPaths[0] = L"\\\\?\\HID#VID_045E&PID_028E&IG_00#xbox";
    g_DirectPathResult = DIERR_NOTINITIALIZED;
    Rescan(100);
    g_DirectDeviceCount = 1;
    Rescan(200);

    g_DirectPathResult = DI_OK;
    dmPlatform::Win32PollJoysticks(true, 3100);
    EXPECT_EQ(0U, m_Events.m_Connected[1]);
    g_DirectDeviceCount = 2;
    dmPlatform::Win32PollJoysticks(true, 6100);
    const dmPlatform::Win32JoystickPacket* packet = dmPlatform::GetWin32JoystickPacket(1);
    ASSERT_TRUE(packet && !packet->m_IsXInput);
    EXPECT_EQ(1U, m_Events.m_Connected[1]);
    EXPECT_EQ(0U, m_Events.m_Disconnected[0]);
}

// Device notifications while a pad is starting must not use up or postpone either timed scan.
TEST_F(Win32JoystickDiscovery, RetryAfterDeviceChangeBurst)
{
    g_Connected[3] = true;
    g_DirectDeviceCount = 0;
    Open();
    g_DirectDeviceCount = 2;
    g_DirectPaths[0] = L"\\\\?\\HID#VID_045E&PID_028E&IG_00#xbox";
    g_DirectPathResult = DIERR_NOTINITIALIZED;
    Rescan(100);
    g_DirectDeviceCount = 1;
    g_DirectPathResult = DI_OK;
    Rescan(200);
    Rescan(300);
    ASSERT_EQ(0U, m_Events.m_Connected[1]);
    dmPlatform::Win32PollJoysticks(true, 3100);
    EXPECT_EQ(5U, g_DirectEnumerations);

    g_DirectDeviceCount = 2;
    dmPlatform::Win32PollJoysticks(true, 6100);
    EXPECT_EQ(1U, m_Events.m_Connected[1]);
    EXPECT_EQ(0U, m_Events.m_Disconnected[0]);
    dmPlatform::Win32PollJoysticks(true, 9100);
    EXPECT_EQ(6U, g_DirectEnumerations);
}

// When only one open failed, resolving a different instance of the same model cannot finish its retry.
TEST_F(Win32JoystickDiscovery, RetryMissingInstanceOfSameModel)
{
    g_Connected[3] = true;
    g_DirectDeviceCount = 0;
    Open();
    g_DirectDeviceCount = 2;
    g_DirectLayout = MOCK_DIRECT_XBOX;
    g_DirectPaths[0] = L"\\\\?\\HID#VID_045E&PID_028E&IG_00#xbox";
    g_FailCreateAttempt = 2;
    Rescan(100);
    EXPECT_EQ(0U, m_Events.m_Connected[1]);

    g_DirectDeviceCount = 1;
    dmPlatform::Win32PollJoysticks(true, 3100);
    EXPECT_EQ(0U, m_Events.m_Connected[1]);
    g_DirectDeviceCount = 2;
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
    g_DirectDeviceCount = 0;
    Open();
    g_DirectDeviceCount = 1;
    g_DirectPaths[0] = L"";
    Rescan(100);
    dmPlatform::Win32PollJoysticks(true, 3100);
    ASSERT_EQ(0U, m_Events.m_Connected[0]);

    g_ReverseDirectOrder = true;
    g_DirectDeviceCount = 2;
    g_DirectPaths[0] = L"HID#VID_054C&PID_0CE6#A";
    g_DirectPaths[1] = L"";
    Rescan(3500);
    ASSERT_EQ(1U, m_Events.m_Connected[0]);
    dmPlatform::Win32PollJoysticks(true, 6100);
    ASSERT_EQ(0U, m_Events.m_Connected[1]);

    g_DirectPaths[1] = L"HID#VID_054C&PID_0CE6#B";
    dmPlatform::Win32PollJoysticks(true, 9100);
    EXPECT_EQ(1U, m_Events.m_Connected[1]);
    EXPECT_EQ(1U, m_Events.m_Connected[0]);
    EXPECT_EQ(0U, m_Events.m_Disconnected[0]);
    const uint32_t scans = g_DirectEnumerations;
    dmPlatform::Win32PollJoysticks(true, 12100);
    EXPECT_EQ(scans, g_DirectEnumerations);
}

// A single failed CreateDevice for a new instance on the last timer tick must not be forgotten.
TEST_F(Win32JoystickDiscovery, NewOpenOnLastRetry)
{
    g_DirectDeviceCount = 0;
    Open();
    g_DirectDeviceCount = 1;
    g_FilterLookupFailed = true;
    Rescan(100);
    dmPlatform::Win32PollJoysticks(true, 3100);
    ASSERT_EQ(0U, m_Events.m_Connected[0]);

    g_FilterLookupFailed = false;
    g_DirectDeviceCount = 2;
    g_ReverseDirectOrder = true;
    g_FailCreateAttempt = g_CreateAttempts + 1;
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
    g_DirectDeviceCount = 0;
    Open();
    g_DirectDeviceCount = 1;
    g_DirectPathResult = DIERR_NOTINITIALIZED;
    Rescan(100);
    dmPlatform::Win32PollJoysticks(true, 3100);
    dmPlatform::Win32PollJoysticks(true, 6100);
    ASSERT_EQ(0U, m_Events.m_Connected[0]);
    g_DirectPathResult = DI_OK;
    dmPlatform::Win32PollJoysticks(true, 9100);
    EXPECT_EQ(1U, m_Events.m_Connected[0]);
    const uint32_t scans = g_DirectEnumerations;
    dmPlatform::Win32PollJoysticks(true, 12100);
    EXPECT_EQ(scans, g_DirectEnumerations);
}

// A failed open followed by a real unplug must not keep enumerating every three seconds.
TEST_F(Win32JoystickDiscovery, StopRetryWhenDeviceIsGone)
{
    g_DirectDeviceCount = 0;
    Open();
    g_DirectDeviceCount = 1;
    g_FailCreateAttempt = 1;
    Rescan(100);
    g_DirectDeviceCount = 0;
    Rescan(200);
    dmPlatform::Win32PollJoysticks(true, 3200);
    dmPlatform::Win32PollJoysticks(true, 6200);
    const uint32_t scans = g_DirectEnumerations;
    dmPlatform::Win32PollJoysticks(true, 9200);
    EXPECT_EQ(scans, g_DirectEnumerations);
    EXPECT_EQ(0U, m_Events.m_Connected[0]);
}

// A failed enumeration must retry without another device change, even on a system without XInput.
TEST_F(Win32JoystickDiscovery, RetryEnumerationWithoutXInputDriver)
{
    g_XInputAvailable = false;
    g_DirectDeviceCount = 0;
    Open();
    g_DirectDeviceCount = 1;
    g_DirectLayout = MOCK_DIRECT_XBOX;
    g_DirectPaths[0] = L"\\\\?\\HID#VID_045E&PID_028E&IG_00#pad";
    g_DirectEnumResult = DIERR_GENERIC;
    Rescan(100);
    EXPECT_EQ(0U, m_Events.m_Connected[0]);

    g_DirectEnumResult = DI_OK;
    dmPlatform::Win32PollJoysticks(true, 3100);
    const dmPlatform::Win32JoystickPacket* packet = dmPlatform::GetWin32JoystickPacket(0);
    ASSERT_TRUE(packet && !packet->m_IsXInput && packet->m_Buttons[0]);
    EXPECT_TRUE(packet->m_HasCombinedTriggerAxis);
    EXPECT_EQ(1U, m_Events.m_Connected[0]);
    dmPlatform::Win32PollJoysticks(true, 6100);
    dmPlatform::Win32PollJoysticks(true, 9100);
    EXPECT_EQ(4U, g_DirectEnumerations);
    EXPECT_EQ(1U, m_Events.m_Connected[0]);
}

// Opening the first controller after a failed enumeration must leave a retry for a slower second one.
TEST_F(Win32JoystickDiscovery, RetryAfterIncompleteEnumeration)
{
    g_DirectDeviceCount = 0;
    Open();
    g_DirectEnumResult = DIERR_GENERIC;
    Rescan(100);
    dmPlatform::Win32PollJoysticks(true, 3100);
    ASSERT_EQ(0U, m_Events.m_Connected[0]);

    g_DirectEnumResult = DI_OK;
    g_DirectDeviceCount = 1;
    dmPlatform::Win32PollJoysticks(true, 6100);
    ASSERT_EQ(1U, m_Events.m_Connected[0]);
    ASSERT_EQ(0U, m_Events.m_Connected[1]);

    g_DirectDeviceCount = 2;
    dmPlatform::Win32PollJoysticks(true, 9100);
    ASSERT_EQ(1U, m_Events.m_Connected[1]);
    dmPlatform::Win32PollJoysticks(true, 12100);
    EXPECT_EQ(1U, m_Events.m_Connected[0]);
    EXPECT_EQ(5U, g_DirectEnumerations);
}

// A second controller first seen on the last enumeration retry needs its own chance to resolve the HID filter.
TEST_F(Win32JoystickDiscovery, RetryFilterAfterPartialEnumeration)
{
    g_DirectDeviceCount = 0;
    Open();
    g_DirectEnumResult = DIERR_GENERIC;
    Rescan(100);
    g_DirectEnumResult = DI_OK;
    g_DirectDeviceCount = 1;
    dmPlatform::Win32PollJoysticks(true, 3100);
    ASSERT_EQ(1U, m_Events.m_Connected[0]);

    g_DirectDeviceCount = 2;
    g_FilterLookupFailed = true;
    dmPlatform::Win32PollJoysticks(true, 6100);
    ASSERT_EQ(0U, m_Events.m_Connected[1]);
    g_FilterLookupFailed = false;
    dmPlatform::Win32PollJoysticks(true, 9100);
    EXPECT_EQ(1U, m_Events.m_Connected[1]);
    EXPECT_EQ(1U, m_Events.m_Connected[0]);
    EXPECT_EQ(0U, m_Events.m_Disconnected[0]);
}

// Filtering a duplicate in the middle of the list must leave room for all fifteen DirectInput devices.
TEST_F(Win32JoystickDiscovery, FilterAtCapacity)
{
    g_DirectDeviceCount = 16;
    g_DirectPaths[7] = L"\\\\?\\HID#VID_045E&PID_028E&IG_00#pad";
    g_Connected[3] = true;
    Open();
    ASSERT_EQ(15U, g_DirectReads);
    EXPECT_EQ(1U, g_DirectReleases);
    g_ReverseDirectOrder = true;
    Rescan(100);
    for (unsigned i = 0; i < DM_ARRAY_SIZE(m_Events.m_Connected); ++i)
    {
        const dmPlatform::Win32JoystickPacket* packet = dmPlatform::GetWin32JoystickPacket(i);
        EXPECT_TRUE(packet && packet->m_IsXInput == (i == 0));
        EXPECT_EQ(1U, m_Events.m_Connected[i]);
        EXPECT_EQ(0U, m_Events.m_Disconnected[i]);
    }
}

// A late interface at capacity must not displace another player or reappear after its XInput user is gone.
TEST_F(Win32JoystickDiscovery, LateDirectInputInterfaceAtCapacity)
{
    g_DirectDeviceCount = 15;
    g_Connected[3] = true;
    g_State[3].Gamepad.wButtons = XINPUT_GAMEPAD_B;
    Open();
    ASSERT_EQ(1U, m_Events.m_Connected[15]);
    g_DirectDeviceCount = 16;
    g_DirectPaths[15] = L"\\\\?\\HID#VID_045E&PID_028E&IG_00#late";
    g_ReverseDirectOrder = true;
    Rescan(100);
    const dmPlatform::Win32JoystickPacket* first = dmPlatform::GetWin32JoystickPacket(0);
    ASSERT_TRUE(first && first->m_IsXInput && first->m_Buttons[1]);

    // The first attempt to inspect the interface fails just as the XInput slot becomes free.
    g_FailCreateAttempt = g_CreateAttempts + 1;
    g_Connected[3] = false;
    dmPlatform::Win32PollJoysticks(true, 3100);
    dmPlatform::Win32PollJoysticks(true, 6100);
    EXPECT_EQ(g_FailCreateAttempt + 1, g_CreateAttempts);
    EXPECT_EQ(1U, g_DirectReleases);
    EXPECT_EQ(1U, m_Events.m_Disconnected[0]);
    EXPECT_EQ(1U, m_Events.m_Connected[0]);
    EXPECT_FALSE(dmPlatform::GetWin32JoystickPacket(0));
    const dmPlatform::Win32JoystickPacket* second = dmPlatform::GetWin32JoystickPacket(1);
    EXPECT_TRUE(second && !second->m_IsXInput && second->m_Buttons[0]);
    EXPECT_EQ(0U, m_Events.m_Disconnected[1]);
}

// An overflow device must be discovered when polling frees a slot without a second device change.
TEST_F(Win32JoystickDiscovery, FreeSlotAfterPollingDisconnect)
{
    g_Connected[3] = true;
    g_DirectDeviceCount = 16;
    g_DirectStates[0].rgbButtons[0] = 0;
    g_DirectStates[15].rgbButtons[0] = 0x80;
    Open();
    ASSERT_EQ(15U, g_CreateAttempts);
    dmPlatform::Win32PollJoysticks(true, 100);
    dmPlatform::Win32PollJoysticks(true, 3100);
    EXPECT_EQ(1U, g_DirectEnumerations);

    g_Connected[3] = false;
    dmPlatform::Win32PollJoysticks(true, 6100);
    EXPECT_EQ(1U, m_Events.m_Disconnected[0]);
    EXPECT_EQ(2U, m_Events.m_Connected[0]);
    const dmPlatform::Win32JoystickPacket* packet = dmPlatform::GetWin32JoystickPacket(0);
    ASSERT_TRUE(packet && !packet->m_IsXInput && packet->m_Buttons[0]);
    dmPlatform::Win32PollJoysticks(true, 9100);
    EXPECT_EQ(2U, g_DirectEnumerations);
    EXPECT_EQ(16U, g_CreateAttempts);
    for (unsigned i = 1; i < DM_ARRAY_SIZE(m_Events.m_Connected); ++i)
    {
        EXPECT_EQ(1U, m_Events.m_Connected[i]);
        EXPECT_EQ(0U, m_Events.m_Disconnected[i]);
    }
}

// Device changes while all slots are occupied cannot exhaust the waiting controller's retry.
TEST_F(Win32JoystickDiscovery, RescanAtCapacity)
{
    g_Connected[3] = true;
    g_DirectDeviceCount = 16;
    g_DirectStates[15].rgbButtons[0] = 0x80;
    Open();
    Rescan(100);
    Rescan(3100);
    Rescan(6100);
    ASSERT_EQ(15U, g_CreateAttempts);

    g_Connected[3] = false;
    dmPlatform::Win32PollJoysticks(true, 9100);
    const dmPlatform::Win32JoystickPacket* packet = dmPlatform::GetWin32JoystickPacket(0);
    ASSERT_TRUE(packet && !packet->m_IsXInput && packet->m_Buttons[0]);
    EXPECT_EQ(2U, m_Events.m_Connected[0]);
    EXPECT_EQ(1U, m_Events.m_Disconnected[0]);
    EXPECT_EQ(16U, g_CreateAttempts);
}

// If a previous failure has disappeared for two timer ticks, its return gets a new retry.
TEST_F(Win32JoystickDiscovery, ReturningControllerDuringRetry)
{
    g_DirectDeviceCount = 0;
    Open();
    g_DirectDeviceCount = 2;
    g_DirectPaths[0] = L"HID#VID_045E&PID_028E&IG_00#pad";
    g_FilterLookupFailed = true;
    Rescan(100);
    g_DirectDeviceCount = 1;
    g_DirectPaths[0] = L"HID#VID_054C&PID_0CE6#A";
    Rescan(3100);
    dmPlatform::Win32PollJoysticks(true, 6100);
    ASSERT_EQ(0U, m_Events.m_Connected[0]);

    g_DirectDeviceCount = 2;
    g_DirectPaths[0] = L"HID#VID_045E&PID_028E&IG_00#pad";
    Rescan(6500);
    g_FilterLookupFailed = false;
    dmPlatform::Win32PollJoysticks(true, 9100);
    EXPECT_EQ(1U, m_Events.m_Connected[0]);
    EXPECT_EQ(0U, m_Events.m_Connected[1]);
}

// The same GUID can reappear with a starting filter on its last scheduled retry.
TEST_F(Win32JoystickDiscovery, ReconnectOnLastRetry)
{
    g_DirectDeviceCount = 0;
    Open();
    g_DirectDeviceCount = 1;
    g_FilterLookupFailed = true;
    Rescan(100);
    g_DirectDeviceCount = 0;
    Rescan(3100);
    g_DirectDeviceCount = 1;
    Rescan(6100);
    ASSERT_EQ(0U, m_Events.m_Connected[0]);

    g_FilterLookupFailed = false;
    dmPlatform::Win32PollJoysticks(true, 9100);
    EXPECT_EQ(1U, m_Events.m_Connected[0]);
    const uint32_t scans = g_DirectEnumerations;
    dmPlatform::Win32PollJoysticks(true, 12100);
    EXPECT_EQ(scans, g_DirectEnumerations);
}

// An arriving controller can fail to open before sixteen earlier retries have been cleared.
TEST_F(Win32JoystickDiscovery, NewInstanceDuringFullRetryList)
{
    g_DirectDeviceCount = 0;
    Open();
    g_DirectDeviceCount = 16;
    g_FilterLookupFailed = true;
    Rescan(100);
    Rescan(3100);
    ASSERT_EQ(0U, m_Events.m_Connected[0]);

    ++g_InstanceGeneration[0];
    g_FilterLookupFailed = false;
    g_FailCreateAttempt = g_CreateAttempts + 1;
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
    g_DirectDeviceCount = 0;
    Open();
    g_DirectDeviceCount = 1;
    g_FailCreateAttempt = 1;
    Rescan(200);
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
