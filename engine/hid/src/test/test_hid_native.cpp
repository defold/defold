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

#include <dlib/dstrings.h>
#include <platform/window.hpp>

#include "../native/hid_native_private.h"

struct GamepadCalls
{
    uint32_t m_Connections;
    uint32_t m_Mappings;
    uint32_t m_Polls;
};

namespace dmHID
{
    // Install one controller in the first native slot and leave the other slots free.
    static bool Initialize(HContext context, GamepadDriver* driver)
    {
        return true;
    }

    static void DetectDevices(HContext context, GamepadDriver* driver)
    {
        HGamepad gamepad = CreateGamepad(context, driver);
        SetGamepadConnectionStatus(context, gamepad, true);
    }

    static void Destroy(HContext context, GamepadDriver* driver)
    {
        ReleaseGamepad(context, GetGamepad(context, 0));
        delete driver;
    }

    static void Poll(HContext context, GamepadDriver* driver, HGamepad gamepad)
    {
        EXPECT_EQ(GetGamepad(context, 0), gamepad);
        GamepadCalls* calls = (GamepadCalls*)context->m_GamepadConnectivityUserdata;
        ++calls->m_Polls;
        SetGamepadAxis(gamepad, 0, 0.25f);
    }

    static void GetDeviceName(HContext context, GamepadDriver* driver, HGamepad gamepad, char* name)
    {
        dmStrlCpy(name, "Test Controller", MAX_GAMEPAD_NAME_LENGTH);
    }

    static bool GetDeviceGuid(HContext context, GamepadDriver* driver, HGamepad gamepad, GamepadGuid* guid)
    {
        *guid = GamepadGuid();
        guid->m_Product = 42;
        return true;
    }

    static uint32_t GetMappingSupport(HContext context, GamepadDriver* driver, HGamepad gamepad)
    {
        return GAMEPAD_MAPPING_SUPPORT_PHYSICAL_DATABASE;
    }

    static void SetMapping(HContext context, GamepadDriver* driver, HGamepad gamepad, const char* mapping)
    {
        EXPECT_EQ(GetGamepad(context, 0), gamepad);
        GamepadCalls* calls = (GamepadCalls*)context->m_GamepadConnectivityUserdata;
        ++calls->m_Mappings;
    }

#if defined(__APPLE__)
    GamepadDriver* CreateGamepadDriverApple(HContext context)
#else
    GamepadDriver* CreateGamepadDriverPlatform(HContext context)
#endif
    {
        GamepadDriver* driver = new GamepadDriver();
        driver->m_Initialize               = Initialize;
        driver->m_DetectDevices            = DetectDevices;
        driver->m_Destroy                  = Destroy;
        driver->m_Update                   = Poll;
        driver->m_GetGamepadDeviceName     = GetDeviceName;
        driver->m_GetGamepadDeviceGuid     = GetDeviceGuid;
        driver->m_GetGamepadMappingSupport = GetMappingSupport;
        driver->m_SetGamepadMapping        = SetMapping;
        return driver;
    }

}

static bool OnGamepadConnection(uint32_t index, bool connected, void* user_data)
{
    GamepadCalls* calls = (GamepadCalls*)user_data;
    ++calls->m_Connections;
    return true;
}

struct HIDNative : jc_test_base_class
{
    void SetUp() override
    {
        m_Calls = GamepadCalls();
        m_Context = dmHID::NewContext(dmHID::NewContextParams());
        m_Window = dmPlatform::NewWindow();
        WindowCreateParams params;
        WindowCreateParamsInitialize(&params);
        ASSERT_EQ(WINDOW_RESULT_OK, dmPlatform::OpenWindow(m_Window, params));
        dmHID::SetWindow(m_Context, m_Window);
        dmHID::SetGamepadConnectivityCallback(m_Context, OnGamepadConnection, &m_Calls);
        ASSERT_TRUE(dmHID::Init(m_Context));
    }

    void TearDown() override
    {
        dmHID::Final(m_Context);
        dmHID::DeleteContext(m_Context);
        dmPlatform::CloseWindow(m_Window);
        dmPlatform::DeleteWindow(m_Window);
    }

    HWindow         m_Window;
    dmHID::HContext m_Context;
    GamepadCalls    m_Calls;
};

// Native polling must refresh physical devices without clearing held virtual input or moving its cursor.
TEST_F(HIDNative, VirtualKeyboardAndMouse)
{
    dmHID::HKeyboard native_keyboard = dmHID::GetKeyboard(m_Context, 0);
    dmHID::HMouse native_mouse = dmHID::GetMouse(m_Context, 0);
    dmHID::HKeyboard keyboard = dmHID::NewVirtualKeyboard(m_Context, "Automation");
    dmHID::HMouse mouse = dmHID::NewVirtualMouse(m_Context, "Remote Player");
    dmHID::SetKey(keyboard, dmHID::KEY_A, true);
    dmHID::SetMouseButton(mouse, dmHID::MOUSE_BUTTON_LEFT, true);
    dmHID::SetMousePosition(mouse, 100, 200);

    for (uint32_t i = 0; i < 2; ++i)
    {
        // The null window should clear this native input on every poll.
        dmHID::SetKey(native_keyboard, dmHID::KEY_A, true);
        dmHID::SetMouseButton(native_mouse, dmHID::MOUSE_BUTTON_LEFT, true);
        dmHID::SetMousePosition(native_mouse, 10, 20);
        ASSERT_EQ(i == 0, dmHID::Update(m_Context));

        char name[dmHID::MAX_DEVICE_NAME_LENGTH];
        dmHID::GetKeyboardDeviceName(m_Context, keyboard, name);
        ASSERT_STREQ("Automation", name);
        dmHID::GetKeyboardDeviceName(m_Context, native_keyboard, name);
        ASSERT_STREQ("", name);
        dmHID::GetMouseDeviceName(m_Context, mouse, name);
        ASSERT_STREQ("Remote Player", name);
        dmHID::GetMouseDeviceName(m_Context, native_mouse, name);
        ASSERT_STREQ("", name);

        dmHID::KeyboardPacket keys;
        dmHID::MousePacket cursor;
        ASSERT_TRUE(dmHID::GetKeyboardPacket(native_keyboard, &keys));
        ASSERT_FALSE(dmHID::GetKey(&keys, dmHID::KEY_A));
        ASSERT_TRUE(dmHID::GetMousePacket(native_mouse, &cursor));
        ASSERT_FALSE(dmHID::GetMouseButton(&cursor, dmHID::MOUSE_BUTTON_LEFT));
        ASSERT_EQ(0, cursor.m_PositionX);
        ASSERT_EQ(0, cursor.m_PositionY);

        ASSERT_TRUE(dmHID::GetKeyboardPacket(keyboard, &keys));
        ASSERT_TRUE(dmHID::GetKey(&keys, dmHID::KEY_A));
        ASSERT_TRUE(dmHID::GetMousePacket(mouse, &cursor));
        ASSERT_TRUE(dmHID::GetMouseButton(&cursor, dmHID::MOUSE_BUTTON_LEFT));
        ASSERT_EQ(100, cursor.m_PositionX);
        ASSERT_EQ(200, cursor.m_PositionY);
    }
}

// Driver lookup must skip virtual gamepads and unused slots while polling the connected controller.
TEST_F(HIDNative, VirtualGamepadDriverLookup)
{
    dmHID::HGamepad native = dmHID::GetGamepad(m_Context, 0);
    dmHID::HGamepad unused = dmHID::GetGamepad(m_Context, 1);
    dmHID::HGamepad pad = dmHID::NewVirtualGamepad(m_Context, "Steam Input");
    dmHID::SetGamepadAxis(pad, 0, -0.5f);
    ASSERT_TRUE(dmHID::Update(m_Context));
    ASSERT_EQ(1U, m_Calls.m_Polls);
    ASSERT_TRUE(dmHID::IsGamepadConnected(native));
    ASSERT_FALSE(dmHID::IsGamepadConnected(unused));
    ASSERT_TRUE(dmHID::IsGamepadConnected(pad));

    char name[dmHID::MAX_GAMEPAD_NAME_LENGTH];
    dmHID::GamepadGuid guid;
    dmHID::GetGamepadDeviceName(m_Context, native, name);
    ASSERT_STREQ("Test Controller", name);
    ASSERT_TRUE(dmHID::GetGamepadDeviceGuid(m_Context, native, &guid));
    ASSERT_EQ(42, guid.m_Product);
    ASSERT_EQ((uint32_t)dmHID::GAMEPAD_MAPPING_SUPPORT_PHYSICAL_DATABASE, dmHID::GetGamepadMappingSupport(m_Context, native));
    ASSERT_EQ(0U, m_Calls.m_Mappings);
    dmHID::SetGamepadMapping(m_Context, native, 0);
    ASSERT_EQ(1U, m_Calls.m_Mappings);

    dmHID::GetGamepadDeviceName(m_Context, unused, name);
    ASSERT_STREQ("", name);
    ASSERT_FALSE(dmHID::GetGamepadDeviceGuid(m_Context, unused, &guid));
    ASSERT_EQ((uint32_t)dmHID::GAMEPAD_MAPPING_SUPPORT_NONE, dmHID::GetGamepadMappingSupport(m_Context, unused));
    dmHID::SetGamepadMapping(m_Context, unused, 0);
    ASSERT_EQ(1U, m_Calls.m_Mappings);

    dmHID::GetGamepadDeviceName(m_Context, pad, name);
    ASSERT_STREQ("Steam Input", name);
    ASSERT_FALSE(dmHID::GetGamepadDeviceGuid(m_Context, pad, &guid));
    ASSERT_EQ((uint32_t)dmHID::GAMEPAD_MAPPING_SUPPORT_NONE, dmHID::GetGamepadMappingSupport(m_Context, pad));
    dmHID::SetGamepadMapping(m_Context, pad, 0);
    ASSERT_EQ(1U, m_Calls.m_Mappings);

    dmHID::GamepadPacket packet;
    ASSERT_TRUE(dmHID::GetGamepadPacket(pad, &packet));
    ASSERT_EQ(-0.5f, packet.m_Axis[0]);
    ASSERT_TRUE(packet.m_GamepadConnected);
    ASSERT_FALSE(dmHID::Update(m_Context));
    ASSERT_EQ(2U, m_Calls.m_Polls);
    ASSERT_TRUE(dmHID::DeleteVirtualGamepad(m_Context, pad));
    ASSERT_TRUE(dmHID::Update(m_Context));
    ASSERT_EQ(3U, m_Calls.m_Polls);
    ASSERT_TRUE(dmHID::GetGamepadPacket(native, &packet));
    ASSERT_EQ(0.25f, packet.m_Axis[0]);
    ASSERT_EQ(1U, m_Calls.m_Connections);
}

int main(int argc, char** argv)
{
    jc_test_init(&argc, argv);
    return jc_test_run_all();
}
