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

#define JC_TEST_IMPLEMENTATION
#include <jc_test/jc_test.h>

#include "../hid_private.h"

#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include <dlib/dstrings.h>
#include <dlib/endian.h>

#include <platform/platform_window_constants.h>

#if defined(ANDROID) || defined(__ANDROID__) || defined(__EMSCRIPTEN__)
#include <native/native.h>
#endif

class HIDTest : public jc_test_base_class
{
protected:
    void SetUp() override
    {
        m_Context = dmHID::NewContext(dmHID::NewContextParams());
        dmHID::Init(m_Context);

        m_Keyboard = dmHID::GetKeyboard(m_Context, 0);
        m_Mouse = dmHID::GetMouse(m_Context, 0);
        m_TouchDevice = dmHID::GetTouchDevice(m_Context, 0);

        ASSERT_NE(dmHID::INVALID_KEYBOARD_HANDLE, m_Keyboard);
        ASSERT_NE(dmHID::INVALID_MOUSE_HANDLE, m_Mouse);
        ASSERT_NE(dmHID::INVALID_TOUCH_DEVICE_HANDLE, m_TouchDevice);

    }

    void TearDown() override
    {
        dmHID::Final(m_Context);
        dmHID::DeleteContext(m_Context);
    }

    HWindow m_Window;
    dmHID::HContext     m_Context;
    dmHID::HKeyboard    m_Keyboard;
    dmHID::HMouse       m_Mouse;
    dmHID::HTouchDevice m_TouchDevice;
};

TEST_F(HIDTest, Connectedness)
{
    dmHID::Update(m_Context);

    ASSERT_TRUE(dmHID::IsKeyboardConnected(m_Keyboard));
    ASSERT_TRUE(dmHID::IsMouseConnected(m_Mouse));
    dmHID::HGamepad gamepad = dmHID::GetGamepad(m_Context, 0);
    ASSERT_TRUE(dmHID::IsGamepadConnected(gamepad));
    ASSERT_TRUE(dmHID::IsTouchDeviceConnected(m_TouchDevice));
}

// A release on one keyboard must not release the same key on another keyboard.
TEST_F(HIDTest, VirtualKeyboards)
{
    dmHID::HKeyboard first = dmHID::NewVirtualKeyboard(m_Context, 0);
    dmHID::HKeyboard second = dmHID::NewVirtualKeyboard(m_Context, 0);
    ASSERT_TRUE(dmHID::IsKeyboardConnected(first));
    ASSERT_EQ(first, dmHID::GetVirtualKeyboard(m_Context, 0));
    ASSERT_EQ(second, dmHID::GetVirtualKeyboard(m_Context, 1));
    ASSERT_EQ(m_Keyboard, dmHID::GetKeyboard(m_Context, 0));
    ASSERT_EQ(dmHID::INVALID_KEYBOARD_HANDLE, dmHID::GetKeyboard(m_Context, dmHID::MAX_KEYBOARD_COUNT));

    dmHID::KeyboardPacket packet;
    dmHID::SetKey(first, dmHID::KEY_UP, true);
    ASSERT_TRUE(dmHID::GetKeyboardPacket(first, &packet));
    ASSERT_TRUE(dmHID::GetKey(&packet, dmHID::KEY_UP));
    ASSERT_TRUE(dmHID::GetKeyboardPacket(second, &packet));
    ASSERT_FALSE(dmHID::GetKey(&packet, dmHID::KEY_UP));

    dmHID::Update(m_Context);
    ASSERT_TRUE(dmHID::GetKeyboardPacket(m_Keyboard, &packet));
    ASSERT_FALSE(dmHID::GetKey(&packet, dmHID::KEY_UP));
    dmHID::SetKey(m_Keyboard, dmHID::KEY_UP, true);
    dmHID::SetKey(second, dmHID::KEY_UP, true);
    dmHID::SetKey(first, dmHID::KEY_UP, false);
    dmHID::Update(m_Context);
    ASSERT_TRUE(dmHID::GetKeyboardPacket(first, &packet));
    ASSERT_FALSE(dmHID::GetKey(&packet, dmHID::KEY_UP));
    ASSERT_TRUE(dmHID::GetKeyboardPacket(second, &packet));
    ASSERT_TRUE(dmHID::GetKey(&packet, dmHID::KEY_UP));
    ASSERT_TRUE(dmHID::GetKeyboardPacket(m_Keyboard, &packet));
    ASSERT_TRUE(dmHID::GetKey(&packet, dmHID::KEY_UP));
}

// A virtual click during a native drag must leave the other cursors and buttons alone.
TEST_F(HIDTest, VirtualMice)
{
    dmHID::Update(m_Context);
    dmHID::SetMousePosition(m_Mouse, 10, 20);
    dmHID::SetMouseButton(m_Mouse, dmHID::MOUSE_BUTTON_LEFT, true);
    dmHID::HMouse first = dmHID::NewVirtualMouse(m_Context, 0);
    dmHID::HMouse second = dmHID::NewVirtualMouse(m_Context, 0);
    ASSERT_TRUE(dmHID::IsMouseConnected(first));
    ASSERT_EQ(first, dmHID::GetVirtualMouse(m_Context, 0));
    ASSERT_EQ(second, dmHID::GetVirtualMouse(m_Context, 1));
    ASSERT_EQ(m_Mouse, dmHID::GetMouse(m_Context, 0));
    ASSERT_EQ(dmHID::INVALID_MOUSE_HANDLE, dmHID::GetMouse(m_Context, dmHID::MAX_MOUSE_COUNT));

    dmHID::MousePacket packet;
    dmHID::SetMousePosition(first, 100, 200);
    dmHID::SetMouseButton(first, dmHID::MOUSE_BUTTON_LEFT, true);
    dmHID::SetMouseWheel(first, -1);
    dmHID::Update(m_Context);
    ASSERT_TRUE(dmHID::GetMousePacket(first, &packet));
    ASSERT_TRUE(dmHID::GetMouseButton(&packet, dmHID::MOUSE_BUTTON_LEFT));
    dmHID::SetMouseButton(first, dmHID::MOUSE_BUTTON_LEFT, false);
    dmHID::SetMousePosition(m_Mouse, 11, 22);
    dmHID::Update(m_Context);

    ASSERT_TRUE(dmHID::GetMousePacket(first, &packet));
    ASSERT_FALSE(dmHID::GetMouseButton(&packet, dmHID::MOUSE_BUTTON_LEFT));
    ASSERT_EQ(100, packet.m_PositionX);
    ASSERT_EQ(200, packet.m_PositionY);
    ASSERT_EQ(-1, packet.m_Wheel);
    ASSERT_TRUE(dmHID::GetMousePacket(second, &packet));
    ASSERT_FALSE(dmHID::GetMouseButton(&packet, dmHID::MOUSE_BUTTON_LEFT));
    ASSERT_EQ(0, packet.m_PositionX);
    ASSERT_EQ(0, packet.m_PositionY);
    ASSERT_EQ(0, packet.m_Wheel);
    ASSERT_TRUE(dmHID::GetMousePacket(m_Mouse, &packet));
    ASSERT_TRUE(dmHID::GetMouseButton(&packet, dmHID::MOUSE_BUTTON_LEFT));
    ASSERT_EQ(11, packet.m_PositionX);
    ASSERT_EQ(22, packet.m_PositionY);
    ASSERT_EQ(0, packet.m_Wheel);
}

static bool CountGamepadConnections(uint32_t index, bool connected, void* user_data)
{
    uint32_t* count = (uint32_t*)user_data;
    ++(*count);
    return true;
}

// Virtual gamepads have independent controls and never claim a native slot or notify its callback.
TEST_F(HIDTest, VirtualGamepads)
{
    dmHID::Update(m_Context);
    uint32_t callbacks = 0;
    dmHID::SetGamepadConnectivityCallback(m_Context, CountGamepadConnections, &callbacks);
    dmHID::HGamepad native_slots[dmHID::MAX_GAMEPAD_COUNT];
    bool connected[dmHID::MAX_GAMEPAD_COUNT];
    for (uint32_t i = 0; i < dmHID::MAX_GAMEPAD_COUNT; ++i)
    {
        native_slots[i] = dmHID::GetGamepad(m_Context, i);
        connected[i] = dmHID::IsGamepadConnected(native_slots[i]);
    }

    dmHID::HGamepad native = native_slots[0];
    dmHID::HGamepad first = dmHID::NewVirtualGamepad(m_Context, 0);
    dmHID::HGamepad second = dmHID::NewVirtualGamepad(m_Context, 0);
    ASSERT_TRUE(dmHID::IsGamepadConnected(first));
    ASSERT_EQ(first, dmHID::GetVirtualGamepad(m_Context, 0));
    ASSERT_EQ(second, dmHID::GetVirtualGamepad(m_Context, 1));
    ASSERT_EQ(dmHID::INVALID_GAMEPAD_HANDLE, dmHID::GetGamepad(m_Context, dmHID::MAX_GAMEPAD_COUNT));
    ASSERT_EQ(dmHID::MAX_GAMEPAD_BUTTON_COUNT, dmHID::GetGamepadButtonCount(first));
    ASSERT_EQ(dmHID::MAX_GAMEPAD_AXIS_COUNT, dmHID::GetGamepadAxisCount(first));
    ASSERT_EQ(dmHID::MAX_GAMEPAD_HAT_COUNT, dmHID::GetGamepadHatCount(first));

    const uint32_t button = dmHID::MAX_GAMEPAD_BUTTON_COUNT - 1;
    const uint32_t axis = dmHID::MAX_GAMEPAD_AXIS_COUNT - 1;
    const uint32_t hat = dmHID::MAX_GAMEPAD_HAT_COUNT - 1;
    dmHID::SetGamepadButton(native, button, true);
    dmHID::SetGamepadAxis(native, axis, 0.5f);
    dmHID::SetGamepadButton(first, button, true);
    dmHID::SetGamepadAxis(first, axis, -0.75f);
    dmHID::SetGamepadHat(first, hat, 3);
    dmHID::Update(m_Context);

    for (uint32_t i = 0; i < dmHID::MAX_GAMEPAD_COUNT; ++i)
    {
        dmHID::HGamepad slot = dmHID::GetGamepad(m_Context, i);
        ASSERT_EQ(native_slots[i], slot);
        ASSERT_NE(first, slot);
        ASSERT_NE(second, slot);
        ASSERT_EQ(connected[i], dmHID::IsGamepadConnected(slot));
    }

    dmHID::GamepadPacket packet;
    uint8_t value;
    ASSERT_TRUE(dmHID::GetGamepadPacket(first, &packet));
    ASSERT_TRUE(dmHID::GetGamepadButton(&packet, button));
    ASSERT_EQ(-0.75f, packet.m_Axis[axis]);
    ASSERT_TRUE(dmHID::GetGamepadHat(&packet, hat, &value));
    ASSERT_EQ(3, value);
    ASSERT_TRUE(dmHID::GetGamepadPacket(second, &packet));
    ASSERT_FALSE(dmHID::GetGamepadButton(&packet, button));
    ASSERT_EQ(0.0f, packet.m_Axis[axis]);
    ASSERT_TRUE(dmHID::GetGamepadHat(&packet, hat, &value));
    ASSERT_EQ(0, value);

    dmHID::SetGamepadButton(first, button, false);
    ASSERT_TRUE(dmHID::GetGamepadPacket(first, &packet));
    ASSERT_FALSE(dmHID::GetGamepadButton(&packet, button));
    ASSERT_TRUE(dmHID::DeleteVirtualGamepad(m_Context, first));
    ASSERT_EQ(second, dmHID::GetVirtualGamepad(m_Context, 0));
    ASSERT_TRUE(dmHID::DeleteVirtualGamepad(m_Context, second));
    dmHID::Update(m_Context);
    ASSERT_TRUE(dmHID::GetGamepadPacket(native, &packet));
    ASSERT_TRUE(dmHID::GetGamepadButton(&packet, button));
    ASSERT_EQ(0.5f, packet.m_Axis[axis]);
    ASSERT_FALSE(packet.m_GamepadConnected);
    ASSERT_FALSE(packet.m_GamepadDisconnected);
    ASSERT_EQ(0U, callbacks);
    dmHID::SetGamepadConnectivityCallback(m_Context, 0, 0);
}

// Metadata queries on a virtual handle must never reach a platform gamepad driver.
TEST_F(HIDTest, VirtualGamepadMetadata)
{
    dmHID::HGamepad gamepad = dmHID::NewVirtualGamepad(m_Context, 0);
    char name[dmHID::MAX_GAMEPAD_NAME_LENGTH];
    dmHID::GetGamepadDeviceName(m_Context, gamepad, name);
    ASSERT_STREQ("Virtual Gamepad", name);
    dmHID::GamepadGuid guid;
    uint32_t user_id;
    ASSERT_FALSE(dmHID::GetGamepadDeviceGuid(m_Context, gamepad, &guid));
    ASSERT_FALSE(dmHID::GetGamepadUserId(m_Context, gamepad, &user_id));
    ASSERT_EQ((uint32_t)dmHID::GAMEPAD_MAPPING_SUPPORT_NONE, dmHID::GetGamepadMappingSupport(m_Context, gamepad));
    dmHID::SetGamepadMapping(m_Context, gamepad, 0);
    dmHID::SetGamepadLayoutLegacy(gamepad, false);
    dmHID::GetGamepadDeviceNameSDL(m_Context, gamepad, name);
    ASSERT_STREQ("Virtual Gamepad", name);
}

// Update detects gamepad replacement even with identical controls, and ignores reads of the connection flag.
TEST_F(HIDTest, VirtualGamepadStateChanges)
{
    dmHID::Update(m_Context);
    dmHID::GamepadPacket packet;
    dmHID::HGamepad gamepad = dmHID::NewVirtualGamepad(m_Context, 0);
    ASSERT_TRUE(dmHID::Update(m_Context));
    ASSERT_TRUE(dmHID::GetGamepadPacket(gamepad, &packet));
    ASSERT_TRUE(packet.m_GamepadConnected);
    ASSERT_FALSE(packet.m_GamepadDisconnected);
    ASSERT_FALSE(dmHID::Update(m_Context));
    ASSERT_TRUE(dmHID::GetGamepadPacket(gamepad, &packet));
    ASSERT_FALSE(packet.m_GamepadConnected);
    ASSERT_TRUE(dmHID::IsGamepadConnected(gamepad));

    ASSERT_TRUE(dmHID::DeleteVirtualGamepad(m_Context, gamepad));
    gamepad = dmHID::NewVirtualGamepad(m_Context, 0);
    ASSERT_TRUE(dmHID::GetGamepadPacket(gamepad, &packet));
    ASSERT_TRUE(packet.m_GamepadConnected);
    ASSERT_TRUE(dmHID::Update(m_Context));
    ASSERT_FALSE(dmHID::Update(m_Context));

    dmHID::SetGamepadButton(gamepad, 0, true);
    ASSERT_TRUE(dmHID::Update(m_Context));
    dmHID::SetGamepadAxis(gamepad, 0, 1.0f);
    ASSERT_TRUE(dmHID::Update(m_Context));
    dmHID::SetGamepadHat(gamepad, 0, 8);
    ASSERT_TRUE(dmHID::Update(m_Context));
    ASSERT_FALSE(dmHID::Update(m_Context));
    ASSERT_TRUE(dmHID::DeleteVirtualGamepad(m_Context, gamepad));
    ASSERT_TRUE(dmHID::Update(m_Context));
    ASSERT_FALSE(dmHID::Update(m_Context));
}

// Each device must own its name even when callers reuse a buffer and devices change indices.
TEST_F(HIDTest, VirtualDeviceNames)
{
    char source[] = "Player 1";
    dmHID::HKeyboard first = dmHID::NewVirtualKeyboard(m_Context, source);
    dmHID::HKeyboard second = dmHID::NewVirtualKeyboard(m_Context, source);
    dmHID::HMouse mouse = dmHID::NewVirtualMouse(m_Context, source);
    dmHID::HGamepad gamepad = dmHID::NewVirtualGamepad(m_Context, source);
    source[0] = 0;
    ASSERT_NE(first, second);
    ASSERT_TRUE(dmHID::DeleteVirtualKeyboard(m_Context, first));
    ASSERT_EQ(second, dmHID::GetVirtualKeyboard(m_Context, 0));
    dmHID::NewVirtualKeyboard(m_Context, "Player 2");
    dmHID::NewVirtualMouse(m_Context, "Player 2");
    dmHID::NewVirtualGamepad(m_Context, "Player 2");
    ASSERT_TRUE(dmHID::Update(m_Context));

    char name[dmHID::MAX_DEVICE_NAME_LENGTH];
    dmHID::GetKeyboardDeviceName(m_Context, second, name);
    ASSERT_STREQ("Player 1", name);
    dmHID::GetMouseDeviceName(m_Context, mouse, name);
    ASSERT_STREQ("Player 1", name);
    dmHID::GetGamepadDeviceName(m_Context, gamepad, name);
    ASSERT_STREQ("Player 1", name);
    dmHID::GetGamepadDeviceNameSDL(m_Context, gamepad, name);
    ASSERT_STREQ("Player 1", name);
    dmHID::GetKeyboardDeviceName(m_Context, dmHID::GetVirtualKeyboard(m_Context, 1), name);
    ASSERT_STREQ("Player 2", name);
    dmHID::GetMouseDeviceName(m_Context, dmHID::GetVirtualMouse(m_Context, 1), name);
    ASSERT_STREQ("Player 2", name);
    dmHID::GetGamepadDeviceName(m_Context, dmHID::GetVirtualGamepad(m_Context, 1), name);
    ASSERT_STREQ("Player 2", name);
    ASSERT_FALSE(dmHID::Update(m_Context));
}

// Null and empty names select the default for each device type.
TEST_F(HIDTest, VirtualDeviceDefaultNames)
{
    const char* names[] = { 0, "" };
    for (uint32_t i = 0; i < 2; ++i)
    {
        dmHID::HKeyboard keyboard = dmHID::NewVirtualKeyboard(m_Context, names[i]);
        dmHID::HMouse mouse = dmHID::NewVirtualMouse(m_Context, names[i]);
        dmHID::HGamepad gamepad = dmHID::NewVirtualGamepad(m_Context, names[i]);
        char name[dmHID::MAX_DEVICE_NAME_LENGTH];
        dmHID::GetKeyboardDeviceName(m_Context, keyboard, name);
        ASSERT_STREQ("Virtual Keyboard", name);
        dmHID::GetMouseDeviceName(m_Context, mouse, name);
        ASSERT_STREQ("Virtual Mouse", name);
        dmHID::GetGamepadDeviceName(m_Context, gamepad, name);
        ASSERT_STREQ("Virtual Gamepad", name);
    }
}

// A name at the buffer limit must retain the final UTF-8 character only if it fits.
TEST_F(HIDTest, VirtualDeviceNameUtf8Boundary)
{
    const uint32_t capacity = dmHID::MAX_DEVICE_NAME_LENGTH - 1;
    for (uint32_t prefix = capacity - 2; prefix <= capacity - 1; ++prefix)
    {
        char source[dmHID::MAX_DEVICE_NAME_LENGTH + 1];
        memset(source, 'a', prefix);
        memcpy(source + prefix, "\xc3\xa9", 3);
        dmHID::HGamepad gamepad = dmHID::NewVirtualGamepad(m_Context, source);
        char name[dmHID::MAX_GAMEPAD_NAME_LENGTH];
        dmHID::GetGamepadDeviceName(m_Context, gamepad, name);
        const uint32_t expected_size = prefix + 2 <= capacity ? prefix + 2 : prefix;
        ASSERT_EQ(0, memcmp(source, name, expected_size));
        ASSERT_EQ('\0', name[expected_size]);
    }
}

// Creating and removing devices must preserve the handles and packets of surviving devices.
TEST_F(HIDTest, VirtualDeviceLifetime)
{
    const uint32_t count = 8;
    dmHID::HKeyboard keyboards[count];
    dmHID::HMouse mice[count];
    dmHID::HGamepad gamepads[count];
    for (uint32_t i = 0; i < count; ++i)
    {
        keyboards[i] = dmHID::NewVirtualKeyboard(m_Context, 0);
        mice[i] = dmHID::NewVirtualMouse(m_Context, 0);
        gamepads[i] = dmHID::NewVirtualGamepad(m_Context, 0);
        dmHID::SetKey(keyboards[i], dmHID::KEY_A, true);
        dmHID::SetMouseWheel(mice[i], i + 1);
        dmHID::SetGamepadButton(gamepads[i], i, true);
    }

    ASSERT_TRUE(dmHID::DeleteVirtualKeyboard(m_Context, keyboards[1]));
    ASSERT_TRUE(dmHID::DeleteVirtualMouse(m_Context, mice[1]));
    ASSERT_TRUE(dmHID::DeleteVirtualGamepad(m_Context, gamepads[1]));
    ASSERT_EQ(dmHID::INVALID_KEYBOARD_HANDLE, dmHID::GetVirtualKeyboard(m_Context, count - 1));
    ASSERT_EQ(dmHID::INVALID_MOUSE_HANDLE, dmHID::GetVirtualMouse(m_Context, count - 1));
    ASSERT_EQ(dmHID::INVALID_GAMEPAD_HANDLE, dmHID::GetVirtualGamepad(m_Context, count - 1));
    dmHID::KeyboardPacket keyboard_packet;
    dmHID::MousePacket mouse_packet;
    dmHID::GamepadPacket gamepad_packet;
    for (uint32_t i = 0; i < count; ++i)
    {
        if (i == 1)
        {
            continue;
        }

        ASSERT_TRUE(dmHID::GetKeyboardPacket(keyboards[i], &keyboard_packet));
        ASSERT_TRUE(dmHID::GetKey(&keyboard_packet, dmHID::KEY_A));
        ASSERT_TRUE(dmHID::GetMousePacket(mice[i], &mouse_packet));
        ASSERT_EQ((int32_t)i + 1, mouse_packet.m_Wheel);
        ASSERT_TRUE(dmHID::GetGamepadPacket(gamepads[i], &gamepad_packet));
        ASSERT_TRUE(dmHID::GetGamepadButton(&gamepad_packet, i));
    }

    // Removing the first device repeatedly must reach every remaining device.
    for (uint32_t i = count - 1; i > 0; --i)
    {
        ASSERT_NE(dmHID::INVALID_KEYBOARD_HANDLE, dmHID::GetVirtualKeyboard(m_Context, i - 1));
        ASSERT_NE(dmHID::INVALID_MOUSE_HANDLE, dmHID::GetVirtualMouse(m_Context, i - 1));
        ASSERT_NE(dmHID::INVALID_GAMEPAD_HANDLE, dmHID::GetVirtualGamepad(m_Context, i - 1));
        ASSERT_TRUE(dmHID::DeleteVirtualKeyboard(m_Context, dmHID::GetVirtualKeyboard(m_Context, 0)));
        ASSERT_TRUE(dmHID::DeleteVirtualMouse(m_Context, dmHID::GetVirtualMouse(m_Context, 0)));
        ASSERT_TRUE(dmHID::DeleteVirtualGamepad(m_Context, dmHID::GetVirtualGamepad(m_Context, 0)));
    }

    ASSERT_TRUE(dmHID::GetKeyboardPacket(dmHID::NewVirtualKeyboard(m_Context, 0), &keyboard_packet));
    ASSERT_FALSE(dmHID::GetKey(&keyboard_packet, dmHID::KEY_A));
    ASSERT_TRUE(dmHID::GetMousePacket(dmHID::NewVirtualMouse(m_Context, 0), &mouse_packet));
    ASSERT_EQ(0, mouse_packet.m_Wheel);
    ASSERT_TRUE(dmHID::GetGamepadPacket(dmHID::NewVirtualGamepad(m_Context, 0), &gamepad_packet));
    ASSERT_FALSE(dmHID::GetGamepadButton(&gamepad_packet, 0));
}

// Only the owning context can remove a virtual device, even when native polling is disabled.
TEST_F(HIDTest, VirtualDeviceOwnership)
{
    dmHID::NewContextParams params;
    params.m_IgnoreKeyboard = 1;
    params.m_IgnoreMouse = 1;
    params.m_IgnoreGamepads = 1;
    dmHID::HContext other = dmHID::NewContext(params);
    ASSERT_TRUE(dmHID::Init(other));
    dmHID::HKeyboard keyboard = dmHID::NewVirtualKeyboard(other, 0);
    dmHID::HMouse mouse = dmHID::NewVirtualMouse(other, 0);
    dmHID::HGamepad gamepad = dmHID::NewVirtualGamepad(other, 0);
    dmHID::HKeyboard local_keyboard = dmHID::NewVirtualKeyboard(m_Context, 0);
    dmHID::HMouse local_mouse = dmHID::NewVirtualMouse(m_Context, 0);
    dmHID::HGamepad local_gamepad = dmHID::NewVirtualGamepad(m_Context, 0);
    ASSERT_FALSE(dmHID::DeleteVirtualKeyboard(m_Context, m_Keyboard));
    ASSERT_FALSE(dmHID::DeleteVirtualMouse(m_Context, m_Mouse));
    ASSERT_FALSE(dmHID::DeleteVirtualGamepad(m_Context, dmHID::GetGamepad(m_Context, 0)));
    ASSERT_FALSE(dmHID::DeleteVirtualKeyboard(m_Context, keyboard));
    ASSERT_FALSE(dmHID::DeleteVirtualMouse(m_Context, mouse));
    ASSERT_FALSE(dmHID::DeleteVirtualGamepad(m_Context, gamepad));
    ASSERT_EQ(local_keyboard, dmHID::GetVirtualKeyboard(m_Context, 0));
    ASSERT_EQ(local_mouse, dmHID::GetVirtualMouse(m_Context, 0));
    ASSERT_EQ(local_gamepad, dmHID::GetVirtualGamepad(m_Context, 0));

    dmHID::Update(other);
    ASSERT_FALSE(dmHID::IsKeyboardConnected(dmHID::GetKeyboard(other, 0)));
    ASSERT_FALSE(dmHID::IsMouseConnected(dmHID::GetMouse(other, 0)));
    ASSERT_FALSE(dmHID::IsGamepadConnected(dmHID::GetGamepad(other, 0)));
    ASSERT_TRUE(dmHID::IsKeyboardConnected(keyboard));
    ASSERT_TRUE(dmHID::IsMouseConnected(mouse));
    ASSERT_TRUE(dmHID::IsGamepadConnected(gamepad));
    ASSERT_TRUE(dmHID::DeleteVirtualKeyboard(other, keyboard));
    ASSERT_TRUE(dmHID::DeleteVirtualMouse(other, mouse));
    ASSERT_TRUE(dmHID::DeleteVirtualGamepad(other, gamepad));
    dmHID::Final(other);
    dmHID::DeleteContext(other);
}

// Creating and deleting a mouse between polls must report one change even if no virtual device remains.
TEST_F(HIDTest, TransientVirtualMouse)
{
    for (int with_keyboard = 0; with_keyboard <= 1; ++with_keyboard)
    {
        if (with_keyboard)
        {
            dmHID::NewVirtualKeyboard(m_Context, 0);
        }

        dmHID::Update(m_Context);
        ASSERT_FALSE(dmHID::Update(m_Context));
        dmHID::HMouse mouse = dmHID::NewVirtualMouse(m_Context, 0);
        ASSERT_TRUE(dmHID::DeleteVirtualMouse(m_Context, mouse));
        EXPECT_TRUE(dmHID::Update(m_Context));
        EXPECT_FALSE(dmHID::Update(m_Context));
    }
}

// Update must detect virtual packet changes and device replacement, but stay idle for held inputs.
TEST_F(HIDTest, VirtualDeviceStateChanges)
{
    dmHID::Update(m_Context);
    ASSERT_FALSE(dmHID::Update(m_Context));
    dmHID::HKeyboard keyboard = dmHID::NewVirtualKeyboard(m_Context, 0);
    ASSERT_TRUE(dmHID::Update(m_Context));
    dmHID::SetKey(keyboard, dmHID::KEY_UP, true);
    ASSERT_TRUE(dmHID::Update(m_Context));
    ASSERT_FALSE(dmHID::Update(m_Context));
    dmHID::HMouse mouse = dmHID::NewVirtualMouse(m_Context, 0);
    ASSERT_TRUE(dmHID::Update(m_Context));
    dmHID::SetMousePosition(mouse, 1, 2);
    ASSERT_TRUE(dmHID::Update(m_Context));
    dmHID::SetMouseButton(mouse, dmHID::MOUSE_BUTTON_LEFT, true);
    ASSERT_TRUE(dmHID::Update(m_Context));
    dmHID::SetMouseWheel(mouse, 1);
    ASSERT_TRUE(dmHID::Update(m_Context));
    ASSERT_FALSE(dmHID::Update(m_Context));

    ASSERT_TRUE(dmHID::DeleteVirtualKeyboard(m_Context, keyboard));
    keyboard = dmHID::NewVirtualKeyboard(m_Context, 0);
    dmHID::SetKey(keyboard, dmHID::KEY_UP, true);
    ASSERT_TRUE(dmHID::Update(m_Context));
    ASSERT_TRUE(dmHID::DeleteVirtualKeyboard(m_Context, keyboard));
    ASSERT_TRUE(dmHID::Update(m_Context));
    ASSERT_TRUE(dmHID::DeleteVirtualMouse(m_Context, mouse));
    ASSERT_TRUE(dmHID::Update(m_Context));
    ASSERT_FALSE(dmHID::Update(m_Context));
}

TEST_F(HIDTest, Keyboard)
{
    dmHID::Update(m_Context);
    dmHID::KeyboardPacket packet;

    ASSERT_TRUE(dmHID::GetKeyboardPacket(m_Keyboard, &packet));

    // Assert init values
    for (uint32_t i = 0; i < dmHID::MAX_KEY_COUNT; ++i)
        ASSERT_FALSE(dmHID::GetKey(&packet, (dmHID::Key)i));

    // Press keys
    for (uint32_t i = 0; i < dmHID::MAX_KEY_COUNT; ++i)
        dmHID::SetKey(m_Keyboard, (dmHID::Key)i, true);

    ASSERT_TRUE(dmHID::GetKeyboardPacket(m_Keyboard, &packet));

    // Assert pressed
    for (uint32_t i = 0; i < dmHID::MAX_KEY_COUNT; ++i)
        ASSERT_TRUE(dmHID::GetKey(&packet, (dmHID::Key)i));

    // Release keys
    for (uint32_t i = 0; i < dmHID::MAX_KEY_COUNT; ++i)
        dmHID::SetKey(m_Keyboard, (dmHID::Key)i, false);

    ASSERT_TRUE(dmHID::GetKeyboardPacket(m_Keyboard, &packet));

    // Assert released
    for (uint32_t i = 0; i < dmHID::MAX_KEY_COUNT; ++i)
        ASSERT_FALSE(dmHID::GetKey(&packet, (dmHID::Key)i));
}

// Verifies a full keyboard text packet excludes the terminator from its size.
TEST_F(HIDTest, FullTextPacket)
{
    dmHID::Update(m_Context);
    for (uint32_t i = 0; i < dmHID::MAX_CHAR_COUNT; ++i)
    {
        dmHID::AddKeyboardChar(m_Context, 'a');
    }

    dmHID::TextPacket packet;
    ASSERT_TRUE(dmHID::GetTextPacket(m_Context, &packet));
    ASSERT_EQ(dmHID::MAX_CHAR_COUNT - 1, packet.m_Size);
    ASSERT_EQ('\0', packet.m_Text[dmHID::MAX_CHAR_COUNT - 1]);
}

// Verifies truncated marked text reports the bytes stored before the terminator.
TEST_F(HIDTest, FullMarkedTextPacket)
{
    dmHID::Update(m_Context);
    char text[dmHID::MAX_CHAR_COUNT + 1];
    memset(text, 'a', sizeof(text) - 1);
    text[sizeof(text) - 1] = '\0';
    dmHID::SetMarkedText(m_Context, text);

    dmHID::MarkedTextPacket packet;
    ASSERT_TRUE(dmHID::GetMarkedTextPacket(m_Context, &packet));
    ASSERT_TRUE(packet.m_HasText);
    ASSERT_EQ(dmHID::MAX_CHAR_COUNT - 1, packet.m_Size);
    ASSERT_EQ('\0', packet.m_Text[dmHID::MAX_CHAR_COUNT - 1]);
}

// The window callback delivers Unicode scalars, including values that do not fit in 16 bits.
TEST_F(HIDTest, SupplementaryKeyboardText)
{
    dmHID::Update(m_Context);
    dmHID::AddKeyboardChar(m_Context, 0x10000);
    dmHID::AddKeyboardChar(m_Context, 0x1f603);
    dmHID::AddKeyboardChar(m_Context, 0x10ffff);
    dmHID::AddKeyboardChar(m_Context, 0xd800);
    dmHID::AddKeyboardChar(m_Context, 0xdfff);
    dmHID::AddKeyboardChar(m_Context, 0x110001);
    dmHID::AddKeyboardChar(m_Context, -1);
    dmHID::AddKeyboardChar(m_Context, 'a');

    dmHID::TextPacket packet;
    ASSERT_TRUE(dmHID::GetTextPacket(m_Context, &packet));
    EXPECT_EQ(13U, packet.m_Size);
    EXPECT_STREQ("\xf0\x90\x80\x80\xf0\x9f\x98\x83\xf4\x8f\xbf\xbf\x61", packet.m_Text);

    for (uint32_t i = 0; i < dmHID::MAX_CHAR_COUNT - 4; ++i)
    {
        dmHID::AddKeyboardChar(m_Context, 'b');
    }

    dmHID::AddKeyboardChar(m_Context, 0x1f603);
    ASSERT_TRUE(dmHID::GetTextPacket(m_Context, &packet));
    EXPECT_EQ(dmHID::MAX_CHAR_COUNT - 4, packet.m_Size);
    EXPECT_EQ('\0', packet.m_Text[dmHID::MAX_CHAR_COUNT - 4]);
}

// Both HID text producers must keep the entire final UTF-8 character or leave it out.
TEST_F(HIDTest, Utf8TextPacketBoundary)
{
    dmHID::Update(m_Context);
    const uint32_t capacity = dmHID::MAX_CHAR_COUNT - 1;
    for (uint32_t prefix = capacity - 2; prefix <= capacity - 1; ++prefix)
    {
        char text[dmHID::MAX_CHAR_COUNT + 1];
        memset(text, 'a', prefix);
        memcpy(text + prefix, "\xc3\xa9", 3);
        const uint32_t expected_size = prefix + 2 <= capacity ? prefix + 2 : prefix;

        for (uint32_t i = 0; i < prefix; ++i)
        {
            dmHID::AddKeyboardChar(m_Context, 'a');
        }

        dmHID::AddKeyboardChar(m_Context, 0x00e9);
        dmHID::TextPacket keyboard;
        ASSERT_TRUE(dmHID::GetTextPacket(m_Context, &keyboard));
        EXPECT_EQ(expected_size, keyboard.m_Size);
        EXPECT_EQ(0, memcmp(text, keyboard.m_Text, expected_size));
        EXPECT_EQ('\0', keyboard.m_Text[expected_size]);

        dmHID::SetMarkedText(m_Context, text);
        dmHID::MarkedTextPacket marked;
        ASSERT_TRUE(dmHID::GetMarkedTextPacket(m_Context, &marked));
        EXPECT_TRUE(marked.m_HasText);
        EXPECT_EQ(expected_size, marked.m_Size);
        EXPECT_EQ(0, memcmp(text, marked.m_Text, expected_size));
        EXPECT_EQ('\0', marked.m_Text[expected_size]);
    }
}

TEST_F(HIDTest, Mouse)
{
    dmHID::Update(m_Context);
    dmHID::MousePacket packet;

    /* Intent: verify Defold mouse button aliases map to platform button slots.
    ** Setup: compare HID mouse aliases and platform translation without device input.
    ** Expected: numeric button 2 maps to right, numeric button 3 maps to middle,
    ** and extended numeric buttons continue from platform button 4.
    */
    ASSERT_EQ(dmHID::MOUSE_BUTTON_LEFT, dmHID::MOUSE_BUTTON_1);
    ASSERT_EQ(dmHID::MOUSE_BUTTON_RIGHT, dmHID::MOUSE_BUTTON_2);
    ASSERT_EQ(dmHID::MOUSE_BUTTON_MIDDLE, dmHID::MOUSE_BUTTON_3);
    ASSERT_EQ(dmPlatform::PLATFORM_MOUSE_BUTTON_LEFT, dmHID::GetMouseButtonValue(dmHID::MOUSE_BUTTON_1));
    ASSERT_EQ(dmPlatform::PLATFORM_MOUSE_BUTTON_RIGHT, dmHID::GetMouseButtonValue(dmHID::MOUSE_BUTTON_2));
    ASSERT_EQ(dmPlatform::PLATFORM_MOUSE_BUTTON_MIDDLE, dmHID::GetMouseButtonValue(dmHID::MOUSE_BUTTON_3));
    ASSERT_EQ(dmPlatform::PLATFORM_MOUSE_BUTTON_4, dmHID::GetMouseButtonValue(dmHID::MOUSE_BUTTON_4));

    ASSERT_TRUE(dmHID::GetMousePacket(m_Mouse, &packet));

    // Assert init state
    for (uint32_t i = 0; i < dmHID::MAX_MOUSE_BUTTON_COUNT; ++i)
        ASSERT_FALSE(dmHID::GetMouseButton(&packet, (dmHID::MouseButton)i));
    ASSERT_EQ(0, packet.m_PositionX);
    ASSERT_EQ(0, packet.m_PositionY);
    ASSERT_EQ(0, packet.m_Wheel);

    // Touch all inputs
    for (uint32_t i = 0; i < dmHID::MAX_MOUSE_BUTTON_COUNT; ++i)
        dmHID::SetMouseButton(m_Mouse, (dmHID::MouseButton)i, true);
    dmHID::SetMousePosition(m_Mouse, 1, 2);
    dmHID::SetMouseWheel(m_Mouse, 3);

    ASSERT_TRUE(dmHID::GetMousePacket(m_Mouse, &packet));

    // Assert inputs
    for (uint32_t i = 0; i < dmHID::MAX_MOUSE_BUTTON_COUNT; ++i)
        ASSERT_TRUE(dmHID::GetMouseButton(&packet, (dmHID::MouseButton)i));
    ASSERT_EQ(1, packet.m_PositionX);
    ASSERT_EQ(2, packet.m_PositionY);
    ASSERT_EQ(3, packet.m_Wheel);

    // Release buttons
    for (uint32_t i = 0; i < dmHID::MAX_MOUSE_BUTTON_COUNT; ++i)
        dmHID::SetMouseButton(m_Mouse, (dmHID::MouseButton)i, false);

    ASSERT_TRUE(dmHID::GetMousePacket(m_Mouse, &packet));

    // Assert released
    for (uint32_t i = 0; i < dmHID::MAX_MOUSE_BUTTON_COUNT; ++i)
        ASSERT_FALSE(dmHID::GetMouseButton(&packet, (dmHID::MouseButton)i));
}

TEST_F(HIDTest, Gamepad)
{
    dmHID::Update(m_Context);
    dmHID::GamepadPacket packet;
    dmHID::HGamepad gamepad = dmHID::GetGamepad(m_Context, 0);
    ASSERT_NE(dmHID::INVALID_GAMEPAD_HANDLE, gamepad);

    uint32_t button_count = dmHID::GetGamepadButtonCount(gamepad);
    ASSERT_LT(0U, button_count);
    uint32_t axis_count = dmHID::GetGamepadAxisCount(gamepad);
    ASSERT_LT(0U, axis_count);

    ASSERT_TRUE(dmHID::GetGamepadPacket(gamepad, &packet));

    // Assert init state
    for (uint32_t i = 0; i < button_count; ++i)
        ASSERT_FALSE(dmHID::GetGamepadButton(&packet, i));
    for (uint32_t i = 0; i < axis_count; ++i)
        ASSERT_FALSE(dmHID::GetGamepadButton(&packet, i));

    // Touch all inputs
    for (uint32_t i = 0; i < button_count; ++i)
        dmHID::SetGamepadButton(gamepad, i, true);
    for (uint32_t i = 0; i < axis_count; ++i)
        dmHID::SetGamepadAxis(gamepad, i, 1.0f);

    ASSERT_TRUE(dmHID::GetGamepadPacket(gamepad, &packet));

    // Assert inputs
    for (uint32_t i = 0; i < button_count; ++i)
        ASSERT_TRUE(dmHID::GetGamepadButton(&packet, i));
    for (uint32_t i = 0; i < axis_count; ++i)
        ASSERT_EQ(1.0f, packet.m_Axis[i]);

    // Release buttons
    for (uint32_t i = 0; i < button_count; ++i)
        dmHID::SetGamepadButton(gamepad, i, false);

    ASSERT_TRUE(dmHID::GetGamepadPacket(gamepad, &packet));

    // Assert released
    for (uint32_t i = 0; i < button_count; ++i)
        ASSERT_FALSE(dmHID::GetGamepadButton(&packet, i));
}

TEST_F(HIDTest, GamepadMetadata)
{
    dmHID::Update(m_Context);

    dmHID::HGamepad gamepad = dmHID::GetGamepad(m_Context, 0);
    ASSERT_NE(dmHID::INVALID_GAMEPAD_HANDLE, gamepad);
    ASSERT_TRUE(dmHID::IsGamepadConnected(gamepad));

    char device_name[dmHID::MAX_GAMEPAD_NAME_LENGTH];
    dmHID::GetGamepadDeviceName(m_Context, gamepad, device_name);
    ASSERT_STREQ("null_device", device_name);

    dmHID::GamepadGuid device_guid;
    ASSERT_TRUE(dmHID::GetGamepadDeviceGuid(m_Context, gamepad, &device_guid));
    char device_guid_string[dmHID::MAX_GAMEPAD_GUID_LENGTH + 1];
    dmHID::FormatGamepadGuid(&device_guid, device_guid_string);
    ASSERT_STREQ("00000000000000000000000000000000", device_guid_string);
}

TEST_F(HIDTest, TouchDevice)
{
    dmHID::Update(m_Context);
    dmHID::TouchDevicePacket packet;

    ASSERT_TRUE(dmHID::GetTouchDevicePacket(m_TouchDevice, &packet));

    // Assert init state
    ASSERT_EQ(0u, packet.m_TouchCount);

    // Touch all inputs
    for (uint32_t i = 0; i < dmHID::MAX_TOUCH_COUNT; ++i)
    {
        dmHID::AddTouch(m_TouchDevice, i*2, i*2+1, 0, dmHID::PHASE_BEGAN);
    }

    ASSERT_TRUE(dmHID::GetTouchDevicePacket(m_TouchDevice, &packet));

    // Assert inputs
    int32_t x, y;
    uint32_t id;
    bool pressed;
    bool released;
    for (uint32_t i = 0; i < dmHID::MAX_TOUCH_COUNT; ++i)
    {
        ASSERT_TRUE(dmHID::GetTouch(&packet, i, &x, &y, &id, &pressed, &released));
        ASSERT_EQ((int32_t)i*2, x);
        ASSERT_EQ((int32_t)i*2+1, y);
        ASSERT_EQ(0, id);
        ASSERT_EQ(true, pressed);
        ASSERT_EQ(false, released);
    }

    // Clear touches
    dmHID::ClearTouches(m_TouchDevice);

    ASSERT_TRUE(dmHID::GetTouchDevicePacket(m_TouchDevice, &packet));

    ASSERT_EQ(0u, packet.m_TouchCount);
}

TEST_F(HIDTest, OnlyPrimaryTouchDeviceConnected)
{
    dmHID::Update(m_Context);

    ASSERT_TRUE(dmHID::IsTouchDeviceConnected(dmHID::GetTouchDevice(m_Context, 0)));

    for (uint32_t i = 1; i < dmHID::MAX_TOUCH_DEVICE_COUNT; ++i)
    {
        dmHID::HTouchDevice device = dmHID::GetTouchDevice(m_Context, i);
        ASSERT_NE(dmHID::INVALID_TOUCH_DEVICE_HANDLE, device);
        ASSERT_FALSE(dmHID::IsTouchDeviceConnected(device));

        dmHID::TouchDevicePacket packet;
        ASSERT_FALSE(dmHID::GetTouchDevicePacket(device, &packet));
    }
}

TEST_F(HIDTest, IgnoredDevices)
{
    dmHID::NewContextParams params;

    m_Keyboard = dmHID::GetKeyboard(m_Context, 0);

    m_TouchDevice = dmHID::GetTouchDevice(m_Context, 0);


    params.m_IgnoreMouse = 1;
    dmHID::HContext context = dmHID::NewContext(params);
    ASSERT_TRUE(dmHID::Init(context));
    dmHID::Update(context);
    ASSERT_FALSE(dmHID::IsMouseConnected(dmHID::GetMouse(m_Context, 0)));
    dmHID::Final(context);
    dmHID::DeleteContext(context);

    params.m_IgnoreMouse = 0;
    params.m_IgnoreKeyboard = 1;
    context = dmHID::NewContext(params);
    ASSERT_TRUE(dmHID::Init(context));
    dmHID::Update(context);
    ASSERT_FALSE(dmHID::IsKeyboardConnected(dmHID::GetKeyboard(m_Context, 0)));
    dmHID::Final(context);
    dmHID::DeleteContext(context);

    params.m_IgnoreKeyboard = 0;
    params.m_IgnoreGamepads = 1;
    context = dmHID::NewContext(params);
    ASSERT_TRUE(dmHID::Init(context));
    dmHID::Update(context);
    ASSERT_FALSE(dmHID::IsGamepadConnected(dmHID::GetGamepad(context, 0)));
    dmHID::Final(context);
    dmHID::DeleteContext(context);

    params.m_IgnoreGamepads = 0;
    params.m_IgnoreTouchDevice = 1;
    context = dmHID::NewContext(params);
    ASSERT_TRUE(dmHID::Init(context));
    dmHID::Update(context);
    ASSERT_FALSE(dmHID::IsTouchDeviceConnected(dmHID::GetTouchDevice(m_Context, 0)));
    dmHID::Final(context);
    dmHID::DeleteContext(context);
}

static uint16_t ByteSwapLE16(uint16_t value)
{
#if DM_ENDIAN == DM_ENDIAN_BIG
    return EndianSwap16(value);
#else
    return value;
#endif
}

static uint16_t CRC16ForByte(uint8_t value)
{
    uint16_t crc = 0;
    for (uint32_t i = 0; i < 8; ++i)
    {
        crc = (uint16_t) ((((crc ^ value) & 1) ? 0xA001 : 0) ^ (crc >> 1));
        value >>= 1;
    }
    return crc;
}

static uint16_t UpdateCRC16(uint16_t crc, const char* string)
{
    while (*string)
    {
        crc = (uint16_t) (CRC16ForByte((uint8_t) crc ^ (uint8_t) *string++) ^ (crc >> 8));
    }
    return crc;
}

// Reference implementation from SDL_joystick.c, using Defold types and helpers.
static dmHID::GamepadGuid SDLCreateJoystickGUIDReference(uint16_t bus, uint16_t vendor, uint16_t product, uint16_t version, const char* vendor_name, const char* product_name, uint8_t driver_signature, uint8_t driver_data)
{
    dmHID::GamepadGuid guid = {};
    uint16_t crc = 0;

    if (vendor_name && *vendor_name && product_name && *product_name)
    {
        crc = UpdateCRC16(crc, vendor_name);
        crc = UpdateCRC16(crc, " ");
        crc = UpdateCRC16(crc, product_name);
    }
    else if (product_name)
    {
        crc = UpdateCRC16(crc, product_name);
    }

    // SDL GUID words are stored little-endian, unlike Defold's network-order helpers.
    guid.m_Bus = ByteSwapLE16(bus);
    guid.m_CRC16 = ByteSwapLE16(crc);

    if (vendor)
    {
        guid.m_Vendor = ByteSwapLE16(vendor);
        guid.m_Product = ByteSwapLE16(product);
        guid.m_Version = ByteSwapLE16(version);
        guid.m_DriverSignature = driver_signature;
        guid.m_DriverData = driver_data;
    }
    else
    {
        size_t available_space = sizeof(guid) - offsetof(dmHID::GamepadGuid, m_Vendor);

        if (driver_signature)
        {
            available_space -= 2;
            guid.m_DriverSignature = driver_signature;
            guid.m_DriverData = driver_data;
        }
        if (product_name)
        {
            dmStrlCpy((char*) &guid.m_Vendor, product_name, available_space);
        }
    }
    return guid;
}

static void AssertGamepadGuidEqual(const dmHID::GamepadGuid& expected, const dmHID::GamepadGuid& actual)
{
    ASSERT_EQ(expected.m_Bus,             actual.m_Bus);
    ASSERT_EQ(expected.m_CRC16,           actual.m_CRC16);
    ASSERT_EQ(expected.m_Vendor,          actual.m_Vendor);
    ASSERT_EQ(expected.m_Product,         actual.m_Product);
    ASSERT_EQ(expected.m_Version,         actual.m_Version);
    ASSERT_EQ(expected.m_DriverSignature, actual.m_DriverSignature);
    ASSERT_EQ(expected.m_DriverData,      actual.m_DriverData);
}

// Verifies SDL-compatible GUIDs and keeps the native platform and HID encodings consistent.
TEST(HIDGuidTest, CreateGUID)
{
    struct GuidTestCase
    {
        const char*    m_Name;
        uint16_t       m_Bus;
        uint16_t       m_Vendor;
        uint16_t       m_Product;
        uint16_t       m_Version;
        const char*    m_VendorName;
        const char*    m_ProductName;
        uint8_t        m_DriverSignature;
        uint8_t        m_DriverData;
        const char*    m_Expected;
    };

    const GuidTestCase cases[] = {
        { "standard",         0x0003, 0x045e, 0x028e, 0x0114, 0,           "Xbox 360 Controller",           0,   0, "030003f05e0400008e02000014010000" },
        { "vendor_name",      0x0003, 0x045e, 0x028e, 0x0114, "Microsoft", "Xbox 360 Controller",           'h', 1, "0300c6a95e0400008e02000014016801" },
        { "name_only",        0x0000, 0x0000, 0x0000, 0x0000, 0,           "Nintendo 3DS",                  0,   0, "000010324e696e74656e646f20334400" },
        { "name_only_driver", 0x0000, 0x0000, 0x0000, 0x0000, 0,           "PSP builtin joypad",            'v', 2, "000086bb505350206275696c74007602" },
        { "android",          0x0005, 0x045e, 0x02fd, 0x0000, 0,           "Xbox Wireless Controller",      0,   0, "050018dc5e040000fd02000000000000" },
        { "apple",            0x0005, 0x054c, 0x0ce6, 0x1234, 0,           "DualSense Wireless Controller", 'm', 3, "050057564c050000e60c000034126d03" },
        { "8bitdo_2c",        0x0003, 0x2dc8, 0x301b, 0x0001, 0,           "8BitDo Ultimate 2C Wireless",   0,   0, "0300a769c82d00001b30000001000000" },
    };

    for (uint32_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i)
    {
        char guid_string[dmHID::MAX_GAMEPAD_GUID_LENGTH + 1];
        char reference_guid[dmHID::MAX_GAMEPAD_GUID_LENGTH + 1];
        dmHID::GamepadGuid reference = SDLCreateJoystickGUIDReference(cases[i].m_Bus, cases[i].m_Vendor, cases[i].m_Product, cases[i].m_Version,
            cases[i].m_VendorName, cases[i].m_ProductName, cases[i].m_DriverSignature, cases[i].m_DriverData);
        dmHID::FormatGamepadGuid(&reference, reference_guid);

        dmHID::GamepadGuid guid = dmHID::CreateGUID(cases[i].m_Bus,
                                                    cases[i].m_Vendor,
                                                    cases[i].m_Product,
                                                    cases[i].m_Version,
                                                    cases[i].m_VendorName,
                                                    cases[i].m_ProductName,
                                                    cases[i].m_DriverSignature,
                                                    cases[i].m_DriverData);
        dmHID::FormatGamepadGuid(&guid, guid_string);

        AssertGamepadGuidEqual(reference, guid);
        ASSERT_STREQ(reference_guid, guid_string);
        ASSERT_STREQ(cases[i].m_Expected, guid_string);

#if defined(ANDROID) || defined(__ANDROID__) || defined(__EMSCRIPTEN__)
        char native_guid[dmHID::MAX_GAMEPAD_GUID_LENGTH + 1];
        dmNativeCreateJoystickDeviceGuid(cases[i].m_Bus,
                                         cases[i].m_Vendor,
                                         cases[i].m_Product,
                                         cases[i].m_Version,
                                         cases[i].m_VendorName,
                                         cases[i].m_ProductName,
                                         cases[i].m_DriverSignature,
                                         cases[i].m_DriverData,
                                         native_guid);

        dmHID::GamepadGuid parsed_native_guid;
        ASSERT_TRUE(dmHID::ParseGamepadGuid(native_guid, &parsed_native_guid));
        AssertGamepadGuidEqual(reference, parsed_native_guid);
        ASSERT_STREQ(reference_guid, native_guid);
#endif
    }

    dmHID::GamepadIdentity identity = {};
    identity.m_Vendor  = 0x045e;
    identity.m_Product = 0x02fd;

    dmHID::GamepadGuid usb_guid = dmHID::CreateGUIDFromIdentity(0x0003, identity, "Xbox Wireless Controller", 0, 0, 0, 0, 0);
    dmHID::GamepadGuid bluetooth_guid = dmHID::CreateGUIDFromIdentity(0x0005, identity, "Xbox Wireless Controller", 0, 0, 0, 0, 0);
    ASSERT_EQ(ByteSwapLE16(0x0003), usb_guid.m_Bus);
    ASSERT_EQ(ByteSwapLE16(0x0005), bluetooth_guid.m_Bus);

    char usb_guid_string[dmHID::MAX_GAMEPAD_GUID_LENGTH + 1];
    char bluetooth_guid_string[dmHID::MAX_GAMEPAD_GUID_LENGTH + 1];
    dmHID::FormatGamepadGuid(&usb_guid, usb_guid_string);
    dmHID::FormatGamepadGuid(&bluetooth_guid, bluetooth_guid_string);
    ASSERT_STREQ("030018dc5e040000fd02000000000000", usb_guid_string);
    ASSERT_STREQ("050018dc5e040000fd02000000000000", bluetooth_guid_string);
}

TEST(HIDGuidTest, GetGamepadIdentityNameFallback)
{
    dmHID::GamepadIdentity identity = {};
    identity.m_Vendor  = 0x0e6f;
    identity.m_Product = 0x0113;
    ASSERT_STREQ("Afterglow Gamepad for Xbox 360", dmHID::GetGamepadIdentityName(identity, "Afterglow Gamepad for Xbox 360"));
    ASSERT_STREQ("Game Controller", dmHID::GetGamepadIdentityName(identity, 0));
}

int main(int argc, char **argv)
{
    jc_test_init(&argc, argv);

    int ret = jc_test_run_all();
    return ret;
}
