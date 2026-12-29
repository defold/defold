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
#include "../../../platform/src/win32/platform_context.h"
#define JC_TEST_IMPLEMENTATION
#include <jc_test/jc_test.h>
#include <ddf/ddf.h>
#include <dlib/dstrings.h>
#include <dlib/testutil.h>
#include "../input.h"
#include "../input_private.h"
#include "win32_legacy_gamepads.h"

static const char TEST_GAMEPADS[] = "build/src/test/build/win32.gamepadsc";
static const char TEST_REMAPS[] = "build/src/test/build/win32_remaps.gamepadsc";

struct XInputButtonLayout
{
    WORD m_Product;
    bool m_SwapBackStart;
};

class Win32GamepadInput : public jc_test_base_class
{
    protected:
    HWindow           m_Window;
    dmHID::HContext   m_Hid;
    dmInput::HContext m_Context;
    dmInput::HBinding m_Binding;

    void SetUp() override
    {
        InitMockJoystickContext();
        g_Mock.m_DirectLayout = MOCK_DIRECT_XBOX;
        g_Mock.m_DirectButtonCount = 10;
        g_Mock.m_DirectStates[0] = DIJOYSTATE2();
        OpenInput(TEST_GAMEPADS);
    }

    void OpenInput(const dmInputDDF::GamepadMapsRuntime* maps)
    {
        m_Window = dmPlatform::NewWindow();
        WindowCreateParams params;
        WindowCreateParamsInitialize(&params);
        params.m_GraphicsApi = WINDOW_GRAPHICS_API_DIRECTX;
        params.m_Hidden = true;
        ASSERT_EQ(WINDOW_RESULT_OK, dmPlatform::OpenWindow(m_Window, params));

        dmHID::NewContextParams hid_params;
        m_Hid = dmHID::NewContext(hid_params);
        dmHID::SetWindow(m_Hid, m_Window);
        ASSERT_TRUE(dmHID::Init(m_Hid));

        dmInput::NewContextParams input_params = {};
        input_params.m_HidContext = m_Hid;
        input_params.m_GamepadDeadZone = 0.2f;
        m_Context = dmInput::NewContext(input_params);
        dmHID::SetGamepadConnectivityCallback(m_Hid, dmInput::GamepadConnectivityCallback, m_Context);
        m_Binding = dmInput::NewBinding(m_Context);

        dmInput::RegisterGamepads(m_Context, maps);
    }

    void OpenInput(const char* file)
    {
        dmInputDDF::GamepadMapsRuntime* maps = 0;
        LoadMappings(file, &maps);
        ASSERT_TRUE(maps);
        OpenInput(maps);
        dmDDF::FreeMessage(maps);
    }

    void LoadMappings(const char* file, dmInputDDF::GamepadMapsRuntime** maps)
    {
        char path[256];
        dmTestUtil::MakeHostPath(path, sizeof(path), file);
        ASSERT_EQ(dmDDF::RESULT_OK, dmDDF::LoadMessageFromFile(path, dmInputDDF::GamepadMapsRuntime::m_DDFDescriptor, (void**)maps));
    }

    void Bind(dmInputDDF::GamepadTrigger* triggers, uint32_t count)
    {
        dmInputDDF::InputBinding ddf = {};
        ddf.m_GamepadTrigger.m_Data = triggers;
        ddf.m_GamepadTrigger.m_Count = count;
        dmInput::SetBinding(m_Binding, &ddf);
    }

    void Update()
    {
        dmHID::Update(m_Hid);
        dmInput::UpdateBinding(m_Binding, 1.0f / 60.0f);
    }

    void PollDeviceChange()
    {
        SendMessageW(dmPlatform::GetWindowsHWND(m_Window), WM_DEVICECHANGE, 0, 0);
        dmHID::Update(m_Hid);
    }

    void DeviceChanged()
    {
        PollDeviceChange();
        dmInput::UpdateBinding(m_Binding, 1.0f / 60.0f);
    }

    void CheckSlotMapping(const dmInput::GamepadBinding* pad, WORD vendor, WORD product)
    {
        ASSERT_TRUE(pad && pad->m_Connected);
        ASSERT_EQ(0U, pad->m_Index);
        const uint32_t* index = m_Context->m_GamepadMaps.Get(pad->m_DeviceId);
        ASSERT_TRUE(index);
        const dmInput::GamepadConfig& config = m_Context->m_GamepadConfigs[*index];
        ASSERT_TRUE(config.m_RawMapping);
        ASSERT_EQ(vendor, config.m_Guid.m_Vendor);
        ASSERT_EQ(product, config.m_Guid.m_Product);
    }

    void PrepareDriverHandoff(unsigned slot);
    void CheckDriverHandoff(unsigned slot, unsigned user, bool user_first, bool device_change);
    void CheckXInputButtons(const XInputButtonLayout* layouts, uint32_t count);
    void CheckSparseGdcRecording(const char* name);
    void CheckDirectInputTriggers(bool has_stick, bool has_left);

    void BindXboxAxes()
    {
        dmInputDDF::GamepadTrigger triggers[] = {
            { dmInputDDF::GAMEPAD_LTRIGGER, "left" },
            { dmInputDDF::GAMEPAD_RTRIGGER, "right" },
            { dmInputDDF::GAMEPAD_RSTICK_RIGHT, "rx" },
            { dmInputDDF::GAMEPAD_RSTICK_DOWN, "ry" },
            { dmInputDDF::GAMEPAD_RAW, "raw" },
        };
        Bind(triggers, DM_ARRAY_SIZE(triggers));
    }

    void TearDown() override
    {
        dmInput::DeleteBinding(m_Binding);
        dmInput::DeleteContext(m_Context);
        dmHID::Final(m_Hid);
        dmHID::DeleteContext(m_Hid);
        dmPlatform::DeleteWindow(m_Window);
    }

    void CheckAxes(bool xinput, float left, float right, float rx, float ry)
    {
        Update();
        const dmPlatform::Win32JoystickPacket* packet = dmPlatform::GetWin32JoystickPacket(0);
        ASSERT_TRUE(packet && packet->m_IsXInput == xinput);
        EXPECT_EQ(xinput ? 6U : 5U, packet->m_AxisCount);
        ASSERT_STREQ("030000005e0400008e02000000000000", packet->m_Guid);
        dmInput::GamepadBinding* pad = m_Binding->m_GamepadBindings[0];
        EXPECT_EQ(left, dmInput::GetValue(pad, dmHashString64("left")));
        EXPECT_EQ(right, dmInput::GetValue(pad, dmHashString64("right")));
        EXPECT_EQ(rx, dmInput::GetValue(pad, dmHashString64("rx")));
        EXPECT_EQ(ry, dmInput::GetValue(pad, dmHashString64("ry")));
    }

};

class Win32GamepadHotplug : public Win32GamepadInput
{
    protected:
    void SetUp() override
    {
        InitMockJoystickContext();
        g_Mock.m_DirectDeviceCount = 0;
        OpenInput(TEST_GAMEPADS);
    }

    void PreparePairedHandoff(unsigned paired, WORD product, bool late_id)
    {
        g_Mock.m_DirectLayout = MOCK_DIRECT_XBOX;
        g_Mock.m_DirectButtonCount = 10;
        g_Mock.m_DirectDeviceCount = 1;
        g_Mock.m_DirectPaths[0] = L"HID#PAD&IG_00#A";
        g_Mock.m_DirectPaths[1] = L"HID#PAD#B";
        g_Mock.m_DirectProducts[0] = MAKELONG(0x045e, product);
        g_Mock.m_Connected[paired] = true;
        g_Mock.m_XInputProduct[paired] = late_id ? 0 : product;
        DeviceChanged();

        g_Mock.m_DirectDeviceCount = 2;
        PrepareDriverHandoff(1);
        // A delayed ID becomes readable on the same scan as the second pad's XInput user.
        g_Mock.m_XInputProduct[paired] = product;
    }

    void CheckXInputFallback(const char* name)
    {
        for (unsigned raw = 0; raw < 2; ++raw)
        {
            g_Mock.m_RawIdentityAvailableAt = raw;
            g_Mock.m_Connected[0] = true;
            g_Mock.m_State[0] = XINPUT_STATE();
            DeviceChanged();
            dmInput::GamepadBinding* pad = m_Binding->m_GamepadBindings[0];
            ASSERT_TRUE(pad && pad->m_Connected);
            ASSERT_NE(dmHashString64(name), pad->m_DeviceNameHash);
            EXPECT_EQ(0.0f, dmInput::GetValue(pad, dmHashString64("left")));
            EXPECT_EQ(0.0f, dmInput::GetValue(pad, dmHashString64("right")));
            EXPECT_EQ(0.0f, dmInput::GetValue(pad, dmHashString64("ry")));
            g_Mock.m_State[0].Gamepad.bLeftTrigger = 255;
            g_Mock.m_State[0].Gamepad.bRightTrigger = 255;
            Update();
            EXPECT_EQ(1.0f, dmInput::GetValue(pad, dmHashString64("left")));
            EXPECT_EQ(1.0f, dmInput::GetValue(pad, dmHashString64("right")));
            EXPECT_EQ(0.0f, dmInput::GetValue(pad, dmHashString64("ry")));
            g_Mock.m_State[0] = XINPUT_STATE();
            g_Mock.m_State[0].Gamepad.sThumbRX = 32767;
            Update();
            EXPECT_EQ(1.0f, dmInput::GetValue(pad, dmHashString64("rx")));
            EXPECT_EQ(0.0f, dmInput::GetValue(pad, dmHashString64("left")));
            g_Mock.m_Connected[0] = false;
            DeviceChanged();
        }
    }

};

void Win32GamepadInput::PrepareDriverHandoff(unsigned slot)
{
    dmInputDDF::GamepadTrigger triggers[] = {
        { dmInputDDF::GAMEPAD_RPAD_DOWN, "button" },
        { dmInputDDF::GAMEPAD_RSTICK_RIGHT, "stick" },
        { dmInputDDF::GAMEPAD_RTRIGGER, "trigger" },
        { dmInputDDF::GAMEPAD_LTRIGGER, "other" },
        { dmInputDDF::GAMEPAD_CONNECTED, "connect" },
        { dmInputDDF::GAMEPAD_DISCONNECTED, "disconnect" },
    };
    Bind(triggers, DM_ARRAY_SIZE(triggers));
    dmInput::SetRepeat(m_Context, 0.01f, 1.0f);
    g_Mock.m_DirectStates[slot].rgdwPOV[0] = 0xffffffff;
    DeviceChanged();
}

void Win32GamepadInput::CheckDriverHandoff(unsigned slot, unsigned user, bool user_first, bool device_change)
{
    g_Mock.m_XInputProduct[user] = HIWORD(MockDirectProductId());
    if (user_first)
    {
        g_Mock.m_Connected[user] = true;
        dmPlatform::g_Win32.m_Joysticks.m_LastScan = GetTickCount() - 3000;
        Update();
        EXPECT_FALSE(dmPlatform::GetWin32JoystickPacket(slot + 1));
    }

    const dmhash_t held[] = { dmHashString64("button"), dmHashString64("stick"), dmHashString64("trigger") };
    g_Mock.m_DirectStates[slot].rgbButtons[0] = 0x80;
    g_Mock.m_DirectStates[slot].lRx = 32767;
    g_Mock.m_DirectStates[slot].lZ = -32768;
    g_Mock.m_State[user].Gamepad.wButtons = XINPUT_GAMEPAD_A;
    for (unsigned frame = 0; frame < 4; ++frame)
    {
        if (frame == 1)
        {
            // The same pad gains independent triggers. Only the newly visible left trigger should press.
            g_Mock.m_XInputHidPath = g_Mock.m_DirectPaths[slot];
            g_Mock.m_Connected[user] = true;
            g_Mock.m_State[user].Gamepad.sThumbRX = 32767;
            g_Mock.m_State[user].Gamepad.bRightTrigger = 255;
            g_Mock.m_State[user].Gamepad.bLeftTrigger = 255;
            if (device_change)
            {
                SendMessageW(dmPlatform::GetWindowsHWND(m_Window), WM_DEVICECHANGE, 0, 0);
            }
            else
            {
                dmPlatform::g_Win32.m_Joysticks.m_LastScan = GetTickCount() - 3000;
            }
        }
        else if (frame == 2)
        {
            g_Mock.m_State[user] = XINPUT_STATE();
        }

        Update();
        const dmPlatform::Win32JoystickPacket* packet = dmPlatform::GetWin32JoystickPacket(slot);
        EXPECT_TRUE(packet && packet->m_IsXInput == (frame != 0));
        unsigned seen[DM_ARRAY_SIZE(held)] = {};
        unsigned other = 0;
        dmInput::ActionIterator it = dmInput::IterateActions(m_Context);
        while (dmInput::ActionIterateNext(&it))
        {
            const dmInput::InputAction* action = dmInput::GetInputAction(&it);
            EXPECT_EQ(slot, action->m_GamepadIndex);
            EXPECT_FALSE(action->m_GamepadConnected);
            EXPECT_FALSE(action->m_GamepadDisconnected);
            if (action->m_ActionId == dmHashString64("other"))
            {
                ++other;
                EXPECT_EQ(frame == 1, (bool)action->m_Pressed);
                EXPECT_EQ(frame == 2, (bool)action->m_Released);
            }

            for (unsigned i = 0; i < DM_ARRAY_SIZE(held); ++i)
            {
                if (action->m_ActionId == held[i])
                {
                    ++seen[i];
                    EXPECT_EQ(frame == 0, (bool)action->m_Pressed);
                    EXPECT_EQ(frame == 1, (bool)action->m_Repeated);
                    EXPECT_EQ(frame == 2, (bool)action->m_Released);
                    EXPECT_EQ(frame < 2 ? 1.0f : 0.0f, action->m_Value);
                }
            }
        }

        for (unsigned i = 0; i < DM_ARRAY_SIZE(held); ++i)
        {
            EXPECT_EQ(frame < 3 ? 1U : 0U, seen[i]);
        }

        EXPECT_EQ(frame == 1 || frame == 2 ? 1U : 0U, other);
    }
}

// Simultaneous filter and user discovery must preserve the held actions and their repeat timers.
TEST_F(Win32GamepadInput, BluetoothHandoff)
{
    PrepareDriverHandoff(0);
    CheckDriverHandoff(0, 3, false, false);
}

// A timer-only user can precede its filter. The intervening press must survive the driver switch.
TEST_F(Win32GamepadInput, BluetoothHandoffAfterUser)
{
    PrepareDriverHandoff(0);
    CheckDriverHandoff(0, 3, true, false);
}

// An already paired pad of the same model cannot turn the next pad's held button into two player presses.
TEST_F(Win32GamepadHotplug, BluetoothHandoffBesidePairedPlayer)
{
    for (unsigned timing = 0; timing < 4; ++timing)
    {
        if (timing)
        {
            TearDown();
            SetUp();
        }

        PreparePairedHandoff(0, 0x028e, false);
        const bool user_first = (timing & 1) != 0;
        const bool device_change = (timing & 2) != 0;
        CheckDriverHandoff(1, 3, user_first, device_change);
    }
}

// Resolving another player's hardware ID on a timer must not give one Bluetooth pad two player slots.
TEST_F(Win32GamepadHotplug, BluetoothUserBeforeFilterBesidePairedPlayer)
{
    unsigned cases = 0;
    for (unsigned paired = 0; paired < XUSER_MAX_COUNT; ++paired)
    {
        for (unsigned user = 0; user < XUSER_MAX_COUNT; ++user)
        {
            if (user == paired)
            {
                continue;
            }

            for (unsigned variant = 0; variant < 8; ++variant)
            {
                if (cases)
                {
                    TearDown();
                    SetUp();
                }

                const bool late_id = (variant & 1) != 0;
                const WORD product = (variant & 2) ? 0x02fd : 0x028e;
                const bool device_change = (variant & 4) != 0;
                PreparePairedHandoff(paired, product, late_id);
                CheckDriverHandoff(1, user, true, device_change);

                const dmPlatform::Win32JoystickPacket* first = dmPlatform::GetWin32JoystickPacket(0);
                EXPECT_TRUE(first && first->m_IsXInput && first->m_XInputHardwareId == g_Mock.m_DirectProducts[0]);
                EXPECT_FALSE(dmPlatform::GetWin32JoystickPacket(2));
                ++cases;
            }
        }
    }

    EXPECT_EQ(96U, cases);
}

// A replacement between polls must release the old button and disconnect before announcing the idle pad.
TEST_F(Win32GamepadHotplug, ReplaceXInputBetweenPolls)
{
    dmInputDDF::GamepadTrigger triggers[] = {
        { dmInputDDF::GAMEPAD_RPAD_DOWN, "button" },
        { dmInputDDF::GAMEPAD_DISCONNECTED, "disconnect" },
        { dmInputDDF::GAMEPAD_CONNECTED, "connect" },
    };
    Bind(triggers, DM_ARRAY_SIZE(triggers));
    g_Mock.m_XInputProduct[0] = 0x028e;
    g_Mock.m_State[0].Gamepad.wButtons = XINPUT_GAMEPAD_A;
    g_Mock.m_Connected[0] = true;
    DeviceChanged();
    ASSERT_TRUE(dmInput::Pressed(m_Binding->m_GamepadBindings[0], dmHashString64("button")));

    g_Mock.m_XInputProduct[0] = 0x02fd;
    g_Mock.m_State[0] = XINPUT_STATE();
    DeviceChanged();

    dmInput::ActionIterator it = dmInput::IterateActions(m_Context);
    ASSERT_TRUE(dmInput::ActionIterateNext(&it));
    const dmInput::InputAction* action = dmInput::GetInputAction(&it);
    EXPECT_EQ(0U, action->m_GamepadIndex);
    EXPECT_EQ(dmHashString64("button"), action->m_ActionId);
    EXPECT_TRUE(action->m_Released);
    EXPECT_EQ(0.0f, action->m_Value);

    ASSERT_TRUE(dmInput::ActionIterateNext(&it));
    action = dmInput::GetInputAction(&it);
    EXPECT_EQ(0U, action->m_GamepadIndex);
    EXPECT_EQ(dmHashString64("disconnect"), action->m_ActionId);
    EXPECT_TRUE(action->m_GamepadDisconnected);

    ASSERT_TRUE(dmInput::ActionIterateNext(&it));
    action = dmInput::GetInputAction(&it);
    EXPECT_EQ(0U, action->m_GamepadIndex);
    EXPECT_EQ(dmHashString64("connect"), action->m_ActionId);
    EXPECT_TRUE(action->m_GamepadConnected);
    EXPECT_EQ(0x02fd, action->m_GamepadGuid.m_Product);
    EXPECT_FALSE(dmInput::ActionIterateNext(&it));

    Update();
    it = dmInput::IterateActions(m_Context);
    EXPECT_FALSE(dmInput::ActionIterateNext(&it));
}

// A minimized game polls HID without updating bindings. Report only controllers the game saw.
TEST_F(Win32GamepadHotplug, ConnectAndRemoveBetweenUpdates)
{
    dmInputDDF::GamepadTrigger triggers[] = {
        { dmInputDDF::GAMEPAD_DISCONNECTED, "disconnect" },
        { dmInputDDF::GAMEPAD_CONNECTED, "connect" },
        { dmInputDDF::GAMEPAD_RPAD_DOWN, "button" },
    };
    Bind(triggers, DM_ARRAY_SIZE(triggers));
    for (unsigned replacement = 0; replacement < 2; ++replacement)
    {
        g_Mock.m_XInputProduct[0] = 0x028e;
        g_Mock.m_Connected[0] = true;
        g_Mock.m_State[0].Gamepad.wButtons = XINPUT_GAMEPAD_A;
        PollDeviceChange();
        ASSERT_TRUE(dmHID::IsGamepadConnected(dmHID::GetGamepad(m_Hid, 0)));

        g_Mock.m_Connected[0] = false;
        PollDeviceChange();
        ASSERT_FALSE(dmHID::IsGamepadConnected(dmHID::GetGamepad(m_Hid, 0)));
        if (replacement)
        {
            g_Mock.m_XInputProduct[0] = 0x02fd;
            g_Mock.m_State[0] = XINPUT_STATE();
            g_Mock.m_Connected[0] = true;
            PollDeviceChange();
        }

        Update();
        dmInput::ActionIterator it = dmInput::IterateActions(m_Context);
        if (replacement)
        {
            ASSERT_TRUE(dmInput::ActionIterateNext(&it));
            const dmInput::InputAction* action = dmInput::GetInputAction(&it);
            EXPECT_TRUE(action->m_GamepadConnected);
            EXPECT_EQ(0x02fd, action->m_GamepadGuid.m_Product);
        }

        EXPECT_FALSE(dmInput::ActionIterateNext(&it));
        Update();
        it = dmInput::IterateActions(m_Context);
        EXPECT_FALSE(dmInput::ActionIterateNext(&it));
    }
}

void Win32GamepadInput::CheckXInputButtons(const XInputButtonLayout* layouts, uint32_t count)
{
    dmInputDDF::GamepadTrigger triggers[] = {
        { dmInputDDF::GAMEPAD_BACK, "back" },
        { dmInputDDF::GAMEPAD_START, "start" },
        { dmInputDDF::GAMEPAD_LSTICK_CLICK, "leftstick" },
        { dmInputDDF::GAMEPAD_RSTICK_CLICK, "rightstick" },
        { dmInputDDF::GAMEPAD_LSHOULDER, "leftshoulder" },
        { dmInputDDF::GAMEPAD_RSHOULDER, "rightshoulder" },
        { dmInputDDF::GAMEPAD_RAW, "raw" },
    };
    const WORD buttons[] = { XINPUT_GAMEPAD_BACK, XINPUT_GAMEPAD_START, XINPUT_GAMEPAD_LEFT_THUMB,
                             XINPUT_GAMEPAD_RIGHT_THUMB, XINPUT_GAMEPAD_LEFT_SHOULDER, XINPUT_GAMEPAD_RIGHT_SHOULDER };
    Bind(triggers, DM_ARRAY_SIZE(triggers));
    g_Mock.m_Connected[0] = true;
    for (unsigned p = 0; p < count; ++p)
    {
        g_Mock.m_XInputProduct[0] = layouts[p].m_Product;
        g_Mock.m_State[0] = XINPUT_STATE();
        DeviceChanged();
        ASSERT_GT(m_Binding->m_GamepadBindings.Size(), 0U);
        dmInput::GamepadBinding* pad = m_Binding->m_GamepadBindings[0];
        CheckSlotMapping(pad, 0x045e, layouts[p].m_Product);
        dmHID::GamepadGuid identity = {};
        ASSERT_TRUE(dmHID::GetGamepadDeviceGuid(m_Hid, pad->m_Gamepad, &identity));
        EXPECT_EQ(g_Mock.m_RawIdentityAvailableAt ? 'r' : 0, identity.m_DriverSignature);
        for (unsigned i = 0; i < DM_ARRAY_SIZE(buttons); ++i)
        {
            g_Mock.m_State[0].Gamepad.wButtons = buttons[i];
            Update();
            const dmInput::Action* raw = pad->m_Actions.Get(dmHashString64("raw"));
            ASSERT_TRUE(raw && raw->m_HasGamepadPacket);
            EXPECT_EQ(1U << (4 + i), raw->m_GamepadPacket.m_Buttons[0]);
            const unsigned assigned = layouts[p].m_SwapBackStart && i < 2 ? 1 - i : i;
            dmInput::ActionIterator it = dmInput::IterateActions(m_Context);
            unsigned presses = 0;
            while (dmInput::ActionIterateNext(&it))
            {
                const dmInput::InputAction* action = dmInput::GetInputAction(&it);
                if (action->m_Pressed)
                {
                    EXPECT_EQ(dmHashString64(triggers[assigned].m_Action), action->m_ActionId);
                    ++presses;
                }
            }

            EXPECT_EQ(1U, presses);
            for (unsigned j = 0; j < DM_ARRAY_SIZE(buttons); ++j)
            {
                const dmhash_t action = dmHashString64(triggers[j].m_Action);
                EXPECT_EQ(assigned == j, dmInput::Pressed(pad, action));
                EXPECT_EQ(assigned == j ? 1.0f : 0.0f, dmInput::GetValue(pad, action));
            }
        }
    }
}

// Database, old gdc and custom gdc bindings must preserve raw indices and fire only the assigned action.
TEST_F(Win32GamepadHotplug, XInputDatabaseAndRecordedButtons)
{
    const XInputButtonLayout layouts[] = {
        { 0x028e, false }, { 0x02d1, false }, { 0x0b13, true },
        { 0x0291, false }, { 0x02ea, true }, { 0x02dd, true },
    };
    CheckXInputButtons(layouts, DM_ARRAY_SIZE(layouts));
}

// Raw Input can supply a name while reporting a connection. It must not move a held shoulder to another action.
TEST_F(Win32GamepadHotplug, DelayedRawInputIdentity)
{
    dmInputDDF::GamepadTrigger triggers[] = {
        { dmInputDDF::GAMEPAD_LSHOULDER, "shoulder" },
        { dmInputDDF::GAMEPAD_BACK, "back" },
        { dmInputDDF::GAMEPAD_LSTICK_CLICK, "stick" },
        { dmInputDDF::GAMEPAD_CONNECTED, "connect" },
        { dmInputDDF::GAMEPAD_RAW, "raw" },
    };
    Bind(triggers, DM_ARRAY_SIZE(triggers));
    for (unsigned available = 1; available <= 3; ++available)
    {
        g_Mock.m_RawIdentityQueries = 0;
        g_Mock.m_RawIdentityAvailableAt = available;
        g_Mock.m_XInputProduct[0] = 0x028e;
        g_Mock.m_State[0].Gamepad.wButtons = XINPUT_GAMEPAD_LEFT_SHOULDER;
        g_Mock.m_Connected[0] = true;
        DeviceChanged();
        dmInput::GamepadBinding* pad = m_Binding->m_GamepadBindings[0];
        ASSERT_TRUE(pad && pad->m_Connected);
        const uint32_t mapping = pad->m_DeviceId;
        const dmInput::Action* connection = pad->m_Actions.Get(dmHashString64("connect"));
        ASSERT_TRUE(connection && connection->m_GamepadConnected);
        // The Raw Input row swaps Back and the shoulder. It wins only if known when the binding is selected.
        const bool raw_binding = available == 1;
        const char* name = raw_binding ? "Raw Xbox Controller" : "Xbox 360 Controller";
        EXPECT_STREQ(name, connection->m_Text);
        EXPECT_EQ(dmHashString64(name), pad->m_DeviceNameHash);
        dmHID::GamepadGuid identity = {};
        ASSERT_TRUE(dmHID::GetGamepadDeviceGuid(m_Hid, pad->m_Gamepad, &identity));
        EXPECT_EQ('r', identity.m_DriverSignature);
        for (unsigned frame = 0; frame < 3; ++frame)
        {
            EXPECT_EQ(mapping, pad->m_DeviceId);
            EXPECT_EQ(raw_binding ? 0.0f : 1.0f, dmInput::GetValue(pad, dmHashString64("shoulder")));
            EXPECT_EQ(raw_binding ? 1.0f : 0.0f, dmInput::GetValue(pad, dmHashString64("back")));
            EXPECT_EQ(frame == 0, dmInput::Pressed(pad, dmHashString64(raw_binding ? "back" : "shoulder")));
            EXPECT_EQ(0.0f, dmInput::GetValue(pad, dmHashString64("stick")));
            const dmInput::Action* raw = pad->m_Actions.Get(dmHashString64("raw"));
            ASSERT_TRUE(raw && raw->m_HasGamepadPacket);
            EXPECT_EQ(1U << 8, raw->m_GamepadPacket.m_Buttons[0]);
            Update();
        }

        g_Mock.m_Connected[0] = false;
        DeviceChanged();
    }
}

// Raw Input can supply a name with no matching GUID. A project .gamepads entry must beat a generic database row.
TEST_F(Win32GamepadHotplug, NamedMappingBeforeHardwareFallback)
{
    dmInputDDF::GamepadTrigger triggers[] = {
        { dmInputDDF::GAMEPAD_LSHOULDER, "shoulder" },
        { dmInputDDF::GAMEPAD_BACK, "back" },
    };
    Bind(triggers, DM_ARRAY_SIZE(triggers));
    g_Mock.m_RawIdentityName = "Xbox 360 Controller";
    g_Mock.m_RawIdentityAvailableAt = 1;
    g_Mock.m_XInputProduct[0] = 0x0b13;
    g_Mock.m_State[0].Gamepad.wButtons = XINPUT_GAMEPAD_LEFT_SHOULDER;
    g_Mock.m_Connected[0] = true;
    DeviceChanged();
    dmInput::GamepadBinding* pad = m_Binding->m_GamepadBindings[0];
    EXPECT_EQ(dmHashString32(g_Mock.m_RawIdentityName), pad->m_DeviceId);
    EXPECT_EQ(1.0f, dmInput::GetValue(pad, dmHashString64("back")));
    EXPECT_EQ(0.0f, dmInput::GetValue(pad, dmHashString64("shoulder")));

    // A specific Raw Input row takes precedence over that same project name.
    g_Mock.m_XInputProduct[0] = 0x028e;
    DeviceChanged();
    EXPECT_EQ(dmHashString64("Raw Xbox Controller"), pad->m_DeviceNameHash);
}

void Win32GamepadInput::CheckSparseGdcRecording(const char* name)
{
    dmInputDDF::GamepadTrigger triggers[] = {
        { dmInputDDF::GAMEPAD_BACK, "back" },
        { dmInputDDF::GAMEPAD_RSTICK_DOWN, "down" },
        { dmInputDDF::GAMEPAD_RTRIGGER, "rt" },
    };
    Bind(triggers, DM_ARRAY_SIZE(triggers));
    g_Mock.m_Connected[0] = true;
    DeviceChanged();
    ASSERT_GT(m_Binding->m_GamepadBindings.Size(), 0U);
    dmInput::GamepadBinding* pad = m_Binding->m_GamepadBindings[0];
    ASSERT_EQ(dmHashString64(name), pad->m_DeviceNameHash);

    XINPUT_GAMEPAD& state = g_Mock.m_State[0].Gamepad;
    state.wButtons = XINPUT_GAMEPAD_BACK;
    state.sThumbRX = 32767;
    Update();
    EXPECT_EQ(0.0f, dmInput::GetValue(pad, dmHashString64("back")));
    EXPECT_EQ(0.0f, dmInput::GetValue(pad, dmHashString64("down")));

    state = XINPUT_GAMEPAD();
    state.wButtons = XINPUT_GAMEPAD_LEFT_THUMB;
    state.sThumbRY = -32768;
    state.bRightTrigger = 128;
    Update();
    EXPECT_EQ(1.0f, dmInput::GetValue(pad, dmHashString64("back")));
    EXPECT_EQ(1.0f, dmInput::GetValue(pad, dmHashString64("down")));
    EXPECT_NEAR(128.0f / 255.0f, dmInput::GetValue(pad, dmHashString64("rt")), 0.00001f);

    state = XINPUT_GAMEPAD();
    Update();
    EXPECT_TRUE(dmInput::Released(pad, dmHashString64("back")));
    EXPECT_EQ(0.0f, dmInput::GetValue(pad, dmHashString64("down")));
    EXPECT_EQ(0.0f, dmInput::GetValue(pad, dmHashString64("rt")));
}

// Skipping right X and LT in an old GDC asset must preserve right Y and the remapped stick click.
TEST_F(Win32GamepadHotplug, PreviousBobSparseRawInputRecording)
{
    g_Mock.m_RawIdentityAvailableAt = 1;
    g_Mock.m_XInputProduct[0] = 0x02d1;
    CheckSparseGdcRecording("Sparse GDC");
}

// Bob used to emit the hardware row without packet metadata. Raw Input must still select usable controls.
TEST_F(Win32GamepadHotplug, PreviousBobXboxButtonsWithRawInput)
{
    dmInputDDF::GamepadTrigger triggers[] = {
        { dmInputDDF::GAMEPAD_LSHOULDER, "shoulder" },
        { dmInputDDF::GAMEPAD_LSTICK_CLICK, "stick" },
    };
    Bind(triggers, DM_ARRAY_SIZE(triggers));
    g_Mock.m_RawIdentityAvailableAt = 1;
    g_Mock.m_XInputProduct[0] = 0x0291;
    g_Mock.m_State[0].Gamepad.wButtons = XINPUT_GAMEPAD_LEFT_SHOULDER;
    g_Mock.m_Connected[0] = true;
    DeviceChanged();
    dmInput::GamepadBinding* pad = m_Binding->m_GamepadBindings[0];
    EXPECT_EQ(1.0f, dmInput::GetValue(pad, dmHashString64("shoulder")));
    EXPECT_EQ(0.0f, dmInput::GetValue(pad, dmHashString64("stick")));
}

struct Win32CustomMappings : public Win32GamepadInput
{
    protected:
    void SetUp() override
    {
        InitMockJoystickContext();
        g_Mock.m_DirectDeviceCount = 0;

        dmInputDDF::GamepadMapEntry entries[4] = {};
        entries[0].m_Input = dmInputDDF::GAMEPAD_BACK;
        entries[0].m_Type = dmInputDDF::GAMEPAD_TYPE_BUTTON;
        entries[0].m_Index = 6;
        entries[1].m_Input = dmInputDDF::GAMEPAD_LSHOULDER;
        entries[1].m_Type = dmInputDDF::GAMEPAD_TYPE_BUTTON;
        entries[1].m_Index = 4;
        entries[2].m_Input = dmInputDDF::GAMEPAD_START;
        entries[2].m_Type = dmInputDDF::GAMEPAD_TYPE_BUTTON;
        entries[2].m_Index = 4;
        entries[3].m_Input = dmInputDDF::GAMEPAD_BACK;
        entries[3].m_Type = dmInputDDF::GAMEPAD_TYPE_BUTTON;
        entries[3].m_Index = 5;
        dmInputDDF::GamepadMapRuntime drivers[2] = {};
        drivers[0].m_Device = "Generic Xbox";
        drivers[0].m_RawMapping = "78696E70757401000000000000000000,Generic Xbox,back:b6,leftshoulder:b4,platform:Windows,";
        drivers[0].m_Map.m_Data = entries;
        drivers[0].m_Map.m_Count = 2;
        drivers[1].m_Device = "Custom F310";
        drivers[1].m_RawMapping = "030000006d0400001dc2000000000000,Custom F310,a:b0,b:b1,back:b5,start:b4,leftstick:b6,rightstick:b7,leftshoulder:b8,rightshoulder:b9,leftx:a0,lefty:a1,rightx:a3,righty:a4,platform:Windows,";
        drivers[1].m_Map.m_Data = entries + 2;
        drivers[1].m_Map.m_Count = 2;
        dmInputDDF::GamepadMapsRuntime maps = {};
        maps.m_Mappings.m_Data = drivers;
        maps.m_Mappings.m_Count = DM_ARRAY_SIZE(drivers);
        OpenInput(&maps);
    }

};

// Numeric XInput aliases in previous Bob assets are case insensitive.
TEST_F(Win32CustomMappings, PreviousBobGenericXbox)
{
    dmInputDDF::GamepadTrigger triggers[] = {
        { dmInputDDF::GAMEPAD_LSHOULDER, "shoulder" },
        { dmInputDDF::GAMEPAD_BACK, "back" },
    };
    Bind(triggers, DM_ARRAY_SIZE(triggers));
    g_Mock.m_ExtendedAvailable = false;
    g_Mock.m_Connected[0] = true;
    g_Mock.m_State[0].Gamepad.wButtons = XINPUT_GAMEPAD_LEFT_SHOULDER;
    DeviceChanged();
    dmInput::GamepadBinding* pad = m_Binding->m_GamepadBindings[0];
    EXPECT_EQ(dmHashString64("Generic Xbox"), pad->m_DeviceNameHash);
    EXPECT_EQ(1.0f, dmInput::GetValue(pad, dmHashString64("shoulder")));
    EXPECT_EQ(0.0f, dmInput::GetValue(pad, dmHashString64("back")));
}

// An anonymous XInput user can select a narrower mapping. Release the old control once without a replug.
TEST_F(Win32CustomMappings, HandoffDropsBinding)
{
    dmInputDDF::GamepadTrigger triggers[] = {
        { dmInputDDF::GAMEPAD_START, "start" },
        { dmInputDDF::GAMEPAD_DISCONNECTED, "disconnect" },
        { dmInputDDF::GAMEPAD_CONNECTED, "connect" },
    };
    Bind(triggers, DM_ARRAY_SIZE(triggers));
    g_Mock.m_DirectDeviceCount = 1;
    g_Mock.m_DirectLayout = MOCK_DIRECT_XBOX;
    g_Mock.m_DirectProducts[0] = MAKELONG(0x046d, 0xc21d);
    g_Mock.m_DirectButtonCount = 10;
    g_Mock.m_DirectStates[0].rgbButtons[4] = 0x80;
    DeviceChanged();
    dmInput::GamepadBinding* pad = m_Binding->m_GamepadBindings[0];
    ASSERT_EQ(dmHashString64("Custom F310"), pad->m_DeviceNameHash);
    ASSERT_TRUE(dmInput::Pressed(pad, dmHashString64("start")));

    g_Mock.m_XInputHidPath = g_Mock.m_DirectPaths[0];
    g_Mock.m_Connected[0] = true;
    DeviceChanged();
    ASSERT_EQ(dmHashString64("Generic Xbox"), pad->m_DeviceNameHash);
    dmInput::ActionIterator it = dmInput::IterateActions(m_Context);
    ASSERT_TRUE(dmInput::ActionIterateNext(&it));
    const dmInput::InputAction* action = dmInput::GetInputAction(&it);
    EXPECT_EQ(dmHashString64("start"), action->m_ActionId);
    EXPECT_TRUE(action->m_Released);
    EXPECT_FALSE(dmInput::ActionIterateNext(&it));
    Update();
    it = dmInput::IterateActions(m_Context);
    EXPECT_FALSE(dmInput::ActionIterateNext(&it));
}

// A previous F310 recording can use the database axes and still have different button assignments.
TEST_F(Win32CustomMappings, CustomF310Buttons)
{
    dmInputDDF::GamepadTrigger triggers[] = {
        { dmInputDDF::GAMEPAD_BACK, "back" },
        { dmInputDDF::GAMEPAD_START, "start" },
    };
    Bind(triggers, DM_ARRAY_SIZE(triggers));
    g_Mock.m_XInputVendor = 0x046d;
    g_Mock.m_XInputProduct[0] = 0xc21d;
    g_Mock.m_Connected[0] = true;
    g_Mock.m_State[0].Gamepad.wButtons = XINPUT_GAMEPAD_BACK;
    DeviceChanged();
    dmInput::GamepadBinding* pad = m_Binding->m_GamepadBindings[0];
    EXPECT_EQ(dmHashString64("Custom F310"), pad->m_DeviceNameHash);
    EXPECT_EQ(1.0f, dmInput::GetValue(pad, dmHashString64("start")));
    EXPECT_EQ(0.0f, dmInput::GetValue(pad, dmHashString64("back")));
}

struct Win32Mapping : public Win32GamepadInput
{
    void SetUp() override
    {
        InitMockJoystickContext();
        g_Mock.m_DirectDeviceCount = 0;
    }

    void OpenTriggerMapping(bool has_left, bool recorded);
    void CheckDirectXboxButtons(uint32_t button_count);
    void OpenPreviousRecording();
    void LoadRecordings(bool previous, dmInputDDF::GamepadMapsRuntime** maps);
    void OpenRecordingRow(const char* name, bool previous);
    void OpenRecording(const char* name, WORD product);
    void CheckPartialRecordedAxes(WORD product);
    void CheckButtonSwap();
    void CheckRecordingHandoff();
    void CheckLegacyDirections(bool previous);
    void CheckUnlistedRecordings();
    void CheckPartialDirectInputRecording(WORD product, bool buttons);
    void CheckRecordedButtons(const char* name, WORD vendor, WORD product);
    void CheckDirectInputRecordedButtons();
    void CheckPhysicalAxes(WORD vendor, WORD product, bool split);
    void CheckSharedZDeadZone(WORD product, dmInputDDF::Gamepad direction);
    void CheckAlternateButtons(WORD product, unsigned left_shoulder);
    void CheckSparseF310Buttons(bool recorded, bool swapped);
    void CheckSparseButtonFallback(const char* name, WORD vendor, WORD product);
    void CheckSparseAxisFallback(bool recorded);

    void OpenMapping(dmInputDDF::GamepadMapRuntime& row, dmInputDDF::GamepadMapEntry* entries, uint32_t count)
    {
        row.m_Map.m_Data = entries;
        row.m_Map.m_Count = count;
        dmInputDDF::GamepadMapsRuntime maps = {};
        maps.m_Mappings.m_Data = &row;
        maps.m_Mappings.m_Count = 1;
        OpenInput(&maps);
    }

    void CheckMapping(const char* name, const char* mapping, bool swap)
    {
        dmInputDDF::GamepadMapsRuntime* maps = 0;
        LoadMappings(TEST_GAMEPADS, &maps);
        ASSERT_TRUE(maps);
        for (unsigned i = 0; i < maps->m_Mappings.m_Count; ++i)
        {
            dmInputDDF::GamepadMapRuntime& row = maps->m_Mappings[i];
            if (strcmp(row.m_Device, "Logitech F310") == 0 && mapping)
            {
                row.m_Device = name;
                row.m_RawMapping = mapping;
                row.m_Layout = dmInputDDF::GAMEPAD_LAYOUT_PHYSICAL;
                if (swap)
                {
                    for (unsigned j = 0; j < row.m_Map.m_Count; ++j)
                    {
                        dmInputDDF::GamepadMapEntry& entry = row.m_Map[j];
                        if (entry.m_Input == dmInputDDF::GAMEPAD_RPAD_DOWN || entry.m_Input == dmInputDDF::GAMEPAD_RPAD_RIGHT)
                        {
                            entry.m_Index = 1 - entry.m_Index;
                        }
                    }
                }
            }
        }

        OpenInput(maps);
        dmDDF::FreeMessage(maps);
        dmInputDDF::GamepadTrigger triggers[] = {
            { dmInputDDF::GAMEPAD_RPAD_DOWN, "a" },
            { dmInputDDF::GAMEPAD_RPAD_RIGHT, "b" },
            { dmInputDDF::GAMEPAD_LTRIGGER, "left" },
            { dmInputDDF::GAMEPAD_RSTICK_RIGHT, "rx" },
            { dmInputDDF::GAMEPAD_RSTICK_UP, "up" },
            { dmInputDDF::GAMEPAD_RSTICK_DOWN, "down" },
            { dmInputDDF::GAMEPAD_RAW, "raw" },
        };
        Bind(triggers, DM_ARRAY_SIZE(triggers));
        g_Mock.m_XInputVendor = 0x046d;
        g_Mock.m_XInputProduct[0] = 0xc21d;
        for (unsigned raw = 0; raw < 2; ++raw)
        {
            g_Mock.m_RawIdentityAvailableAt = raw;
            g_Mock.m_Connected[0] = true;
            g_Mock.m_State[0] = XINPUT_STATE();
            DeviceChanged();
            dmInput::GamepadBinding* pad = m_Binding->m_GamepadBindings[0];
            ASSERT_EQ(dmHashString64(name), pad->m_DeviceNameHash);
            EXPECT_EQ(0.0f, dmInput::GetValue(pad, dmHashString64("left")));
            EXPECT_EQ(0.0f, dmInput::GetValue(pad, dmHashString64("up")));
            EXPECT_EQ(0.0f, dmInput::GetValue(pad, dmHashString64("down")));

            g_Mock.m_State[0].Gamepad.wButtons = XINPUT_GAMEPAD_A;
            g_Mock.m_State[0].Gamepad.sThumbRX = 3000;
            g_Mock.m_State[0].Gamepad.bLeftTrigger = 255;
            Update();
            EXPECT_EQ(1.0f, dmInput::GetValue(pad, dmHashString64("left")));
            EXPECT_EQ(0.0f, dmInput::GetValue(pad, dmHashString64("down")));
            EXPECT_EQ(swap ? 0.0f : 1.0f, dmInput::GetValue(pad, dmHashString64("a")));
            EXPECT_EQ(swap ? 1.0f : 0.0f, dmInput::GetValue(pad, dmHashString64("b")));
            const dmInput::Action* sample = pad->m_Actions.Get(dmHashString64("raw"));
            ASSERT_TRUE(sample && sample->m_HasGamepadPacket);
            EXPECT_EQ(0.0f, dmInput::GetValue(pad, dmHashString64("rx")));
            EXPECT_EQ(3000.5f / 32767.5f, sample->m_GamepadPacket.m_Axis[2]);
            EXPECT_EQ(1.0f, sample->m_GamepadPacket.m_Axis[4]);
            EXPECT_EQ(1U, sample->m_GamepadPacket.m_Buttons[0]);

            g_Mock.m_State[0].Gamepad.bLeftTrigger = 0;
            g_Mock.m_State[0].Gamepad.wButtons = XINPUT_GAMEPAD_B;
            g_Mock.m_State[0].Gamepad.sThumbRX = 32767;
            Update();
            EXPECT_EQ(1.0f, dmInput::GetValue(pad, dmHashString64("rx")));
            EXPECT_EQ(0.0f, dmInput::GetValue(pad, dmHashString64("left")));
            EXPECT_EQ(swap ? 1.0f : 0.0f, dmInput::GetValue(pad, dmHashString64("a")));
            EXPECT_EQ(swap ? 0.0f : 1.0f, dmInput::GetValue(pad, dmHashString64("b")));
            g_Mock.m_Connected[0] = false;
            DeviceChanged();
        }
    }

};

struct Win32BuiltinGamepads : public Win32Mapping
{
    void SetUp() override
    {
        Win32Mapping::SetUp();
        OpenInput("build/src/test/build/default.gamepadsc");
    }

    void CheckPlayStationSwitch(MockDirectLayout layout, bool between_polls);

};

// Non-HID devices cannot become aliases. They must not collapse the two XInput triggers onto shared Z.
TEST_F(Win32Mapping, IndependentTriggersBesideLegacyDevices)
{
    g_Mock.m_DirectLayout = MOCK_DIRECT_XBOX;
    g_Mock.m_DirectDeviceCount = 3;
    g_Mock.m_DirectButtonCount = 10;
    g_Mock.m_DirectPaths[0] = L"HID#VID_045E&PID_028E&IG_00#A";
    for (unsigned i = 1; i < g_Mock.m_DirectDeviceCount; ++i)
    {
        g_Mock.m_DirectProducts[i] = MAKELONG(0x1234, 0x5691 + i);
        g_Mock.m_DirectDeviceTypes[i] = 0;
        g_Mock.m_PathResults[i] = DIERR_NOTINITIALIZED;
    }

    g_Mock.m_ExtendedAvailable = false;
    g_Mock.m_Connected[0] = true;
    g_Mock.m_DirectStates[0] = DIJOYSTATE2();
    OpenInput("build/src/test/build/default.gamepadsc");
    BindXboxAxes();
    Update();
    DeviceChanged();
    ASSERT_EQ(3U, m_Binding->m_GamepadBindings.Size());
    for (unsigned pressed = 0; pressed < 4; ++pressed)
    {
        const bool left = (pressed & 1) != 0;
        const bool right = (pressed & 2) != 0;
        g_Mock.m_State[0].Gamepad.bLeftTrigger = left ? 255 : 0;
        g_Mock.m_State[0].Gamepad.bRightTrigger = right ? 255 : 0;
        g_Mock.m_DirectStates[0].lZ = left == right ? 0 : (left ? 32767 : -32768);
        Update();
        dmInput::GamepadBinding* pad = m_Binding->m_GamepadBindings[0];
        EXPECT_EQ(left ? 1.0f : 0.0f, dmInput::GetValue(pad, dmHashString64("left")));
        EXPECT_EQ(right ? 1.0f : 0.0f, dmInput::GetValue(pad, dmHashString64("right")));
    }
}

// Shipped Xbox mappings must not rotate Back/Start, shoulders and stick clicks (#13278).
TEST_F(Win32BuiltinGamepads, XboxButtons)
{
    const XInputButtonLayout layouts[] = {
        { 0x0b13, false }, { 0x028e, false }, { 0x0202, false }, { 0x0287, false }, { 0x0289, false },
    };
    CheckXInputButtons(layouts, DM_ARRAY_SIZE(layouts));
}

// A Raw Input GUID must still select the shipped Xbox button mapping for the XInput packet (#13278).
TEST_F(Win32BuiltinGamepads, RawInputXboxButtons)
{
    g_Mock.m_RawIdentityAvailableAt = 1;
    const XInputButtonLayout layouts[] = { { 0x0b13, false }, { 0x028e, false } };
    CheckXInputButtons(layouts, DM_ARRAY_SIZE(layouts));
}

void Win32Mapping::CheckDirectXboxButtons(uint32_t button_count)
{
    dmInputDDF::GamepadTrigger triggers[] = {
        { dmInputDDF::GAMEPAD_LSHOULDER, "left" },
        { dmInputDDF::GAMEPAD_RSHOULDER, "right" },
        { dmInputDDF::GAMEPAD_BACK, "back" },
        { dmInputDDF::GAMEPAD_START, "start" },
        { dmInputDDF::GAMEPAD_LTRIGGER, "lt" },
        { dmInputDDF::GAMEPAD_RTRIGGER, "rt" },
        { dmInputDDF::GAMEPAD_RAW, "raw" },
    };
    Bind(triggers, DM_ARRAY_SIZE(triggers));
    g_Mock.m_DirectLayout = MOCK_DIRECT_XBOX;
    g_Mock.m_DirectButtonCount = button_count;
    DIJOYSTATE2& state = g_Mock.m_DirectStates[0];
    state = DIJOYSTATE2();
    state.rgdwPOV[0] = 0xffffffff;
    const WORD products[] = { 0x0202, 0x0287, 0x0289 };
    const wchar_t* paths[] = { L"HID#VID_045E&PID_0202#A", L"HID#VID_045E&PID_0287#A", L"HID#VID_045E&PID_0289#A" };
    for (unsigned p = 0; p < DM_ARRAY_SIZE(products); ++p)
    {
        g_Mock.m_DirectDeviceCount = 1;
        g_Mock.m_DirectProducts[0] = MAKELONG(0x045e, products[p]);
        g_Mock.m_DirectPaths[0] = paths[p];
        g_Mock.m_DirectRead = DIERR_INPUTLOST;
        g_Mock.m_DirectStatus = DI_OK;
        DeviceChanged();
        ASSERT_GT(m_Binding->m_GamepadBindings.Size(), 0U);
        dmInput::GamepadBinding* pad = m_Binding->m_GamepadBindings[0];
        CheckSlotMapping(pad, 0x045e, products[p]);
        const dmPlatform::Win32JoystickPacket* packet = dmPlatform::GetWin32JoystickPacket(0);
        ASSERT_TRUE(packet && !packet->m_IsXInput);

        ASSERT_TRUE(packet->m_InputLost);

        g_Mock.m_DirectRead = DI_OK;
        state.rgdwPOV[0] = 4500;
        Update();
        const dmInput::Action* hat = pad->m_Actions.Get(dmHashString64("raw"));
        ASSERT_TRUE(hat && hat->m_HasGamepadPacket);
        EXPECT_EQ(3U << button_count, hat->m_GamepadPacket.m_Buttons[0]);
        EXPECT_EQ(0.0f, dmInput::GetValue(pad, dmHashString64("left")));
        EXPECT_EQ(0.0f, dmInput::GetValue(pad, dmHashString64("right")));
        state.rgdwPOV[0] = 0xffffffff;

        const unsigned standard[] = { 4, 5, 6, 7 };
        const unsigned legacy[] = { products[p] == 0x0289 ? 10U : 5U, products[p] == 0x0289 ? 11U : 4U, 7, 6 };
        const unsigned* buttons = button_count == 10 ? standard : legacy;
        for (unsigned i = 0; i < DM_ARRAY_SIZE(standard); ++i)
        {
            state.rgbButtons[buttons[i]] = 0x80;
            Update();
            const dmInput::Action* raw = pad->m_Actions.Get(dmHashString64("raw"));
            ASSERT_TRUE(raw && raw->m_HasGamepadPacket);
            EXPECT_EQ(1U << buttons[i], raw->m_GamepadPacket.m_Buttons[0]);
            for (unsigned j = 0; j < DM_ARRAY_SIZE(standard); ++j)
            {
                EXPECT_EQ(i == j, dmInput::Pressed(pad, dmHashString64(triggers[j].m_Action)));
            }

            EXPECT_EQ(0.0f, dmInput::GetValue(pad, dmHashString64("lt")));
            EXPECT_EQ(0.0f, dmInput::GetValue(pad, dmHashString64("rt")));
            state.rgbButtons[buttons[i]] = 0;
        }

        // The combined Z axis remains independent of Back, including on 0287.
        state.lZ = 32767;
        Update();
        EXPECT_EQ(1.0f, dmInput::GetValue(pad, dmHashString64("lt")));
        EXPECT_EQ(0.0f, dmInput::GetValue(pad, dmHashString64("rt")));
        state.lZ = -32768;
        Update();
        EXPECT_EQ(0.0f, dmInput::GetValue(pad, dmHashString64("lt")));
        EXPECT_EQ(1.0f, dmInput::GetValue(pad, dmHashString64("rt")));
        state.lZ = 0;

        g_Mock.m_DirectRead = DIERR_INPUTLOST;
        g_Mock.m_DirectStatus = DI_NOTATTACHED;
        g_Mock.m_DirectDeviceCount = 0;
        DeviceChanged();
        ASSERT_FALSE(pad->m_Connected);
    }
}

// Every stock mapping must retain XInput eligibility after compilation, even when its SDL text is unavailable.
TEST_F(Win32BuiltinGamepads, CompiledPacketSelection)
{
    BindXboxAxes();
    g_Mock.m_Connected[0] = true;
    DeviceChanged();
    dmHID::HGamepad pad = dmHID::GetGamepad(m_Hid, 0);
    ASSERT_TRUE(dmHID::IsGamepadConnected(pad));
    unsigned checked = 0;
    for (unsigned i = 0; i < m_Context->m_GamepadConfigs.Size(); ++i)
    {
        const dmInput::GamepadConfig& config = m_Context->m_GamepadConfigs[i];
        if (!config.m_RawMapping)
        {
            continue;
        }

        const dmHID::GamepadMappingLayout layout = (dmHID::GamepadMappingLayout)config.m_Layout;
        ASSERT_NE(dmHID::GAMEPAD_LAYOUT_UNSPECIFIED, layout);
        ASSERT_NE(dmHID::GAMEPAD_LAYOUT_HID, layout);
        ASSERT_NE(dmHID::GAMEPAD_LAYOUT_PHYSICAL, layout);
        if (layout == dmHID::GAMEPAD_LAYOUT_XINPUT)
        {
            ASSERT_TRUE(config.m_HasDirectInputButtons);
        }

        // The previous compiler normalized the Xbox rows. For unconverted
        // controls the old physical reader remains a compatibility reference.
        const dmHID::GamepadMappingLayout previous = layout == dmHID::GAMEPAD_LAYOUT_XINPUT ? layout : dmHID::GAMEPAD_LAYOUT_PHYSICAL;
        for (unsigned fallback = 0; fallback < 2; ++fallback)
        {
            dmHID::GamepadMapping old = {};
            dmHID::GamepadMapping compiled = {};
            const bool accepted = dmHID::ResolveGamepadMapping(pad, config.m_Guid, previous, config.m_RawMapping, fallback != 0, &old);
            const bool resolved = dmHID::ResolveGamepadMapping(pad, config.m_Guid, layout, 0, fallback != 0, &compiled);
            if (accepted != resolved)
            {
                printf("XInput selection changed for %s (fallback %u)\n", config.m_RawMapping, fallback);
            }

            EXPECT_EQ(accepted, resolved);
            ++checked;
        }
    }

    ASSERT_GT(checked, 0U);
}

// DirectInput uses the original twelve-button layout even if the first poll loses input.
TEST_F(Win32BuiltinGamepads, DirectInputLegacyXboxButtons)
{
    CheckDirectXboxButtons(12);
}

// Older Bob assets provided the original SDL row alongside normalized indices without a layout tag.
TEST_F(Win32Mapping, PreviousBobDirectInputXboxButtons)
{
    dmInputDDF::GamepadMapsRuntime* maps = 0;
    LoadMappings("build/src/test/build/default.gamepadsc", &maps);
    ASSERT_TRUE(maps);
    for (unsigned i = 0; i < maps->m_Mappings.m_Count; ++i)
    {
        maps->m_Mappings[i].m_Layout = dmInputDDF::GAMEPAD_LAYOUT_UNSPECIFIED;
        maps->m_Mappings[i].m_DirectInputButtons.m_Count = 0;
    }

    OpenInput(maps);
    dmDDF::FreeMessage(maps);
    CheckDirectXboxButtons(12);
}

// The 0287 Back button must stay independent of RT mapped to X and Start mapped to a stick direction.
TEST_F(Win32Mapping, DirectInputEditedXboxButtons)
{
    dmInputDDF::GamepadModifier_t scale = {};
    scale.m_Mod = dmInputDDF::GAMEPAD_MODIFIER_SCALE;
    dmInputDDF::GamepadMapEntry entries[4] = {};
    entries[0].m_Input = dmInputDDF::GAMEPAD_BACK;
    entries[0].m_Type = dmInputDDF::GAMEPAD_TYPE_BUTTON;
    entries[0].m_Index = 6;
    entries[1].m_Input = dmInputDDF::GAMEPAD_RPAD_LEFT;
    entries[1].m_Type = dmInputDDF::GAMEPAD_TYPE_AXIS;
    entries[1].m_Index = 5;
    entries[1].m_Mod.m_Data = &scale;
    entries[1].m_Mod.m_Count = 1;
    entries[2].m_Input = dmInputDDF::GAMEPAD_LSTICK_RIGHT;
    entries[2].m_Type = dmInputDDF::GAMEPAD_TYPE_BUTTON;
    entries[2].m_Index = 7;
    entries[3].m_Input = dmInputDDF::GAMEPAD_RPAD_UP;
    entries[3].m_Type = dmInputDDF::GAMEPAD_TYPE_HAT;
    entries[3].m_HatMask = 1;
    dmInputDDF::GamepadMapRuntime row = {};
    row.m_Device = "Xbox Controller";
    row.m_Layout = dmInputDDF::GAMEPAD_LAYOUT_XINPUT;
    row.m_RawMapping = "030000005e0400008702000000000000,Xbox Controller,x:b7,back:b7,righttrigger:b2,+leftx:b6,start:+a0,y:b3,y:h0.1,dpup:b3,platform:Windows,";
    OpenMapping(row, entries, DM_ARRAY_SIZE(entries));
    dmInputDDF::GamepadTrigger triggers[] = {
        { dmInputDDF::GAMEPAD_BACK, "back" },
        { dmInputDDF::GAMEPAD_RPAD_LEFT, "x" },
        { dmInputDDF::GAMEPAD_LSTICK_RIGHT, "right" },
        { dmInputDDF::GAMEPAD_RPAD_UP, "y" },
    };
    Bind(triggers, DM_ARRAY_SIZE(triggers));
    g_Mock.m_DirectDeviceCount = 1;
    g_Mock.m_DirectLayout = MOCK_DIRECT_XBOX;
    g_Mock.m_DirectButtonCount = 12;
    g_Mock.m_DirectProducts[0] = MAKELONG(0x045e, 0x0287);
    g_Mock.m_DirectPaths[0] = L"HID#VID_045E&PID_0287#A";
    DIJOYSTATE2& state = g_Mock.m_DirectStates[0];
    state = DIJOYSTATE2();
    state.rgdwPOV[0] = 0xffffffff;
    state.rgbButtons[7] = 0x80;
    DeviceChanged();
    ASSERT_GT(m_Binding->m_GamepadBindings.Size(), 0U);
    dmInput::GamepadBinding* pad = m_Binding->m_GamepadBindings[0];
    EXPECT_EQ(1.0f, dmInput::GetValue(pad, dmHashString64("back")));
    EXPECT_EQ(0.0f, dmInput::GetValue(pad, dmHashString64("x")));
    EXPECT_EQ(0.0f, dmInput::GetValue(pad, dmHashString64("right")));
    state.rgbButtons[7] = 0;
    state.rgbButtons[6] = 0x80;
    Update();
    EXPECT_EQ(0.0f, dmInput::GetValue(pad, dmHashString64("back")));
    EXPECT_EQ(1.0f, dmInput::GetValue(pad, dmHashString64("right")));
    state.rgbButtons[6] = 0;
    state.lZ = -32768;
    Update();
    EXPECT_EQ(0.0f, dmInput::GetValue(pad, dmHashString64("back")));
    EXPECT_EQ(1.0f, dmInput::GetValue(pad, dmHashString64("x")));

    // The final Y binding replaces b3 with a hat.
    state.lZ = 0;
    state.rgbButtons[3] = 0x80;
    Update();
    EXPECT_EQ(0.0f, dmInput::GetValue(pad, dmHashString64("y")));
    state.rgbButtons[3] = 0;
    state.rgdwPOV[0] = 0;
    Update();
    EXPECT_EQ(1.0f, dmInput::GetValue(pad, dmHashString64("y")));
}

// These pads expose exactly the same X, Y, Z, Rx, Ry descriptor as an XUSB device.
// The mapping owns the stick pair. Its fifth axis must keep its own trigger range.
void Win32Mapping::CheckPhysicalAxes(WORD vendor, WORD product, bool split)
{
    OpenInput(TEST_REMAPS);
    BindXboxAxes();
    g_Mock.m_DirectLayout = MOCK_DIRECT_XBOX;
    g_Mock.m_DirectProducts[0] = MAKELONG(vendor, product);
    g_Mock.m_DirectDeviceCount = 1;
    DIJOYSTATE2& state = g_Mock.m_DirectStates[0];
    state = DIJOYSTATE2();
    state.lZ = state.lRx = 3000;
    state.lRy = split ? 4096 : -4096;
    DeviceChanged();
    ASSERT_GT(m_Binding->m_GamepadBindings.Size(), 0U);
    dmInput::GamepadBinding* pad = m_Binding->m_GamepadBindings[0];
    CheckSlotMapping(pad, vendor, product);
    const float expected = split ? 4096.5f / 32767.5f : 28672.0f / 65535.0f;
    const dmhash_t trigger = dmHashString64(split ? "right" : "left");
    EXPECT_EQ(0.0f, dmInput::GetValue(pad, dmHashString64("rx")));
    EXPECT_EQ(0.0f, dmInput::GetValue(pad, dmHashString64("ry")));
    EXPECT_NEAR(expected, dmInput::GetValue(pad, trigger), 0.00001f);
    const dmInput::Action* raw = pad->m_Actions.Get(dmHashString64("raw"));
    ASSERT_TRUE(raw && raw->m_HasGamepadPacket);
    EXPECT_EQ(3000.5f / 32767.5f, raw->m_GamepadPacket.m_Axis[2]);
    state.lRx = 32767;
    Update();
    EXPECT_NEAR(expected, dmInput::GetValue(pad, trigger), 0.00001f);
    EXPECT_EQ(1.0f, dmInput::GetValue(pad, dmHashString64(split ? "rx" : "ry")));
    if (split)
    {
        state.lRy = 0;
        Update();
        EXPECT_EQ(0.0f, dmInput::GetValue(pad, trigger));
        state.lRy = -1;
        Update();
        EXPECT_EQ(0.0f, dmInput::GetValue(pad, dmHashString64("left")));
    }
}

// Speedlink pairs Rx with Z. Ry carries two signed trigger halves.
TEST_F(Win32Mapping, DirectInputRyHalves)
{
    CheckPhysicalAxes(0x1a34, 0x0802, true);
}

// Swapping one Ry trigger with Down and skipping half of Z must keep the original pair of stick axes.
TEST_F(Win32Mapping, DirectInputRySwappedDirection)
{
    CheckPhysicalAxes(0x1234, 0x567e, true);
}

// The Cyborg pairs Z with Ry. Assigning half of Rx to Right must leave that trigger outside the stick dead zone.
TEST_F(Win32Mapping, DirectInputRxSwappedDirection)
{
    OpenInput(TEST_REMAPS);
    BindXboxAxes();
    g_Mock.m_DirectLayout = MOCK_DIRECT_XBOX;
    g_Mock.m_DirectProducts[0] = MAKELONG(0x06a3, 0xf622);
    g_Mock.m_DirectDeviceCount = 1;
    DIJOYSTATE2& state = g_Mock.m_DirectStates[0];
    state = DIJOYSTATE2();
    state.lZ = state.lRy = 3000;
    state.lRx = 4096;
    DeviceChanged();
    ASSERT_GT(m_Binding->m_GamepadBindings.Size(), 0U);
    dmInput::GamepadBinding* pad = m_Binding->m_GamepadBindings[0];
    CheckSlotMapping(pad, 0x06a3, 0xf622);
    const float travel = 4096.5f / 32767.5f;
    EXPECT_EQ(0.0f, dmInput::GetValue(pad, dmHashString64("left")));
    EXPECT_EQ(0.0f, dmInput::GetValue(pad, dmHashString64("ry")));
    EXPECT_EQ(travel, dmInput::GetValue(pad, dmHashString64("rx")));
    state.lRx = -4097;
    Update();
    EXPECT_EQ(travel, dmInput::GetValue(pad, dmHashString64("right")));
    EXPECT_EQ(0.0f, dmInput::GetValue(pad, dmHashString64("rx")));
    state.lZ = 32767;
    Update();
    EXPECT_EQ(1.0f, dmInput::GetValue(pad, dmHashString64("left")));
}

// A single unmarked a4 trigger must not be reconstructed from Z.
TEST_F(Win32Mapping, UnmarkedFifthAxis)
{
    CheckPhysicalAxes(0x1234, 0x5679, false);
}

// A DirectInput recording of the same axes must filter the same stick drift.
TEST_F(Win32Mapping, RecordedFifthAxis)
{
    CheckPhysicalAxes(0x1234, 0x567a, false);
}

// A discarded binding or a changed diagnostic string cannot veto the compiled packet.
TEST_F(Win32Mapping, CompiledMappingIgnoresText)
{
    dmInputDDF::GamepadMapsRuntime* maps = 0;
    LoadMappings(TEST_REMAPS, &maps);
    ASSERT_TRUE(maps);
    for (unsigned i = 0; i < maps->m_Mappings.m_Count; ++i)
    {
        dmInputDDF::GamepadMapRuntime& row = maps->m_Mappings[i];
        if (strcmp(row.m_Device, "Overridden") == 0)
        {
            row.m_RawMapping = "030000005e040000ff02000000000000,Overridden,a:b11,righty:a4,lefttrigger:-a2,platform:Windows,";
        }
    }

    OpenInput(maps);
    dmDDF::FreeMessage(maps);
    dmInputDDF::GamepadTrigger triggers[] = {
        { dmInputDDF::GAMEPAD_RPAD_DOWN, "a" },
        { dmInputDDF::GAMEPAD_RPAD_RIGHT, "b" },
        { dmInputDDF::GAMEPAD_LTRIGGER, "lt" },
    };
    Bind(triggers, DM_ARRAY_SIZE(triggers));
    g_Mock.m_XInputProduct[0] = 0x02ff;
    g_Mock.m_Connected[0] = true;
    g_Mock.m_State[0].Gamepad.wButtons = XINPUT_GAMEPAD_B;
    g_Mock.m_State[0].Gamepad.bLeftTrigger = 128;
    DeviceChanged();
    ASSERT_GT(m_Binding->m_GamepadBindings.Size(), 0U);
    dmInput::GamepadBinding* pad = m_Binding->m_GamepadBindings[0];
    CheckSlotMapping(pad, 0x045e, 0x02ff);
    EXPECT_EQ(1.0f, dmInput::GetValue(pad, dmHashString64("a")));
    EXPECT_EQ(0.0f, dmInput::GetValue(pad, dmHashString64("b")));
    EXPECT_NEAR(128.0f / 255.0f, dmInput::GetValue(pad, dmHashString64("lt")), 0.00001f);
}

// A pre-layout row can assign an available button even if the other half of a swap is unavailable.
TEST_F(Win32Mapping, LegacyGuideSwap)
{
    dmInputDDF::GamepadMapEntry entries[2] = {};
    entries[0].m_Input = dmInputDDF::GAMEPAD_GUIDE;
    entries[0].m_Type = dmInputDDF::GAMEPAD_TYPE_BUTTON;
    entries[0].m_Index = 3;
    entries[1].m_Input = dmInputDDF::GAMEPAD_RPAD_UP;
    entries[1].m_Type = dmInputDDF::GAMEPAD_TYPE_BUTTON;
    entries[1].m_Index = 10;
    dmInputDDF::GamepadMapRuntime row = {};
    row.m_Device = "Legacy Guide";
    row.m_RawMapping = "030000005e040000ff02000000000000,Legacy Guide,guide:b3,y:b10,lefttrigger:a2,righttrigger:a5,platform:Windows,";
    OpenMapping(row, entries, DM_ARRAY_SIZE(entries));
    dmInputDDF::GamepadTrigger triggers[] = {
        { dmInputDDF::GAMEPAD_GUIDE, "guide" },
        { dmInputDDF::GAMEPAD_RPAD_UP, "y" },
    };
    Bind(triggers, DM_ARRAY_SIZE(triggers));
    g_Mock.m_XInputProduct[0] = 0x02ff;
    g_Mock.m_Connected[0] = true;
    g_Mock.m_State[0].Gamepad.wButtons = XINPUT_GAMEPAD_Y | XINPUT_GAMEPAD_DPAD_UP;
    DeviceChanged();
    ASSERT_GT(m_Binding->m_GamepadBindings.Size(), 0U);
    dmInput::GamepadBinding* pad = m_Binding->m_GamepadBindings[0];
    CheckSlotMapping(pad, 0x045e, 0x02ff);
    EXPECT_EQ(1.0f, dmInput::GetValue(pad, dmHashString64("guide")));
    EXPECT_EQ(0.0f, dmInput::GetValue(pad, dmHashString64("y")));
}

// A POV direction appended at index 10 must not act as the missing Guide button on a recorded pad.
TEST_F(Win32Mapping, RecordedPovIsNotGuide)
{
    OpenInput(TEST_REMAPS);
    dmInputDDF::GamepadTrigger triggers[] = {
        { dmInputDDF::GAMEPAD_LPAD_UP, "up" },
        { dmInputDDF::GAMEPAD_GUIDE, "guide" },
        { dmInputDDF::GAMEPAD_RAW, "raw" },
    };
    Bind(triggers, DM_ARRAY_SIZE(triggers));
    g_Mock.m_DirectLayout = MOCK_DIRECT_XBOX;
    g_Mock.m_DirectProducts[0] = MAKELONG(0x045e, 0x0b13);
    g_Mock.m_DirectButtonCount = 10;
    g_Mock.m_DirectDeviceCount = 1;
    g_Mock.m_DirectStates[0] = DIJOYSTATE2();
    DeviceChanged();
    ASSERT_GT(m_Binding->m_GamepadBindings.Size(), 0U);
    dmInput::GamepadBinding* pad = m_Binding->m_GamepadBindings[0];
    CheckSlotMapping(pad, 0x045e, 0x0b13);
    EXPECT_EQ(1.0f, dmInput::GetValue(pad, dmHashString64("up")));
    EXPECT_EQ(0.0f, dmInput::GetValue(pad, dmHashString64("guide")));
    const dmInput::Action* raw = pad->m_Actions.Get(dmHashString64("raw"));
    ASSERT_TRUE(raw && raw->m_HasGamepadPacket);
    EXPECT_EQ(1U << 10, raw->m_GamepadPacket.m_Buttons[0]);
    EXPECT_EQ(1U, raw->m_GamepadPacket.m_Hat[0]);
}

// A pre-layout Bob asset already translated its two button aliases. Y must stay unbound.
TEST_F(Win32Mapping, LegacyNormalizedTriggerAliases)
{
    dmInputDDF::GamepadMapEntry entries[2] = {};
    dmInputDDF::GamepadModifier_t scale = {};
    scale.m_Mod = dmInputDDF::GAMEPAD_MODIFIER_SCALE;
    for (unsigned i = 0; i < DM_ARRAY_SIZE(entries); ++i)
    {
        entries[i].m_Input = i ? dmInputDDF::GAMEPAD_RTRIGGER : dmInputDDF::GAMEPAD_LTRIGGER;
        entries[i].m_Type = dmInputDDF::GAMEPAD_TYPE_AXIS;
        entries[i].m_Index = 4 + i;
        entries[i].m_Mod.m_Data = &scale;
        entries[i].m_Mod.m_Count = 1;
    }

    dmInputDDF::GamepadMapRuntime row = {};
    row.m_Device = "Legacy Sparse";
    row.m_RawMapping = "030000005e0400009102000000000000,Legacy Sparse,a:b0,b:b1,leftx:a0,lefty:a1,rightx:a3,righty:a4,lefttrigger:b10,righttrigger:b11,platform:Windows,";
    OpenMapping(row, entries, DM_ARRAY_SIZE(entries));
    dmInputDDF::GamepadTrigger triggers[] = {
        { dmInputDDF::GAMEPAD_RPAD_UP, "y" },
        { dmInputDDF::GAMEPAD_RTRIGGER, "rt" },
    };
    Bind(triggers, DM_ARRAY_SIZE(triggers));
    g_Mock.m_XInputProduct[0] = 0x0291;
    g_Mock.m_Connected[0] = true;
    g_Mock.m_State[0].Gamepad.wButtons = XINPUT_GAMEPAD_Y;
    g_Mock.m_State[0].Gamepad.bRightTrigger = 128;
    DeviceChanged();
    ASSERT_GT(m_Binding->m_GamepadBindings.Size(), 0U);
    dmInput::GamepadBinding* pad = m_Binding->m_GamepadBindings[0];
    CheckSlotMapping(pad, 0x045e, 0x0291);
    EXPECT_EQ(0.0f, dmInput::GetValue(pad, dmHashString64("y")));
    EXPECT_NEAR(128.0f / 255.0f, dmInput::GetValue(pad, dmHashString64("rt")), 0.00001f);
}

// A DirectInput recording uses the physical right stick and both halves of centered Z.
TEST_F(Win32Mapping, DirectInputRecording)
{
    OpenInput(TEST_REMAPS);
    BindXboxAxes();
    g_Mock.m_DirectDeviceCount = 1;
    g_Mock.m_DirectLayout = MOCK_DIRECT_XBOX;
    g_Mock.m_DirectProducts[0] = MAKELONG(0x045e, 0x0291);
    g_Mock.m_DirectPaths[0] = L"HID#VID_045E&PID_0291#A";
    DIJOYSTATE2& state = g_Mock.m_DirectStates[0];
    state = DIJOYSTATE2();
    state.rgdwPOV[0] = 0xffffffff;
    DeviceChanged();
    ASSERT_GT(m_Binding->m_GamepadBindings.Size(), 0U);
    dmInput::GamepadBinding* pad = m_Binding->m_GamepadBindings[0];
    CheckSlotMapping(pad, 0x045e, 0x0291);
    EXPECT_EQ(0.0f, dmInput::GetValue(pad, dmHashString64("left")));
    EXPECT_EQ(0.0f, dmInput::GetValue(pad, dmHashString64("right")));
    state.lZ = -32768;
    state.lRy = 32767;
    Update();
    EXPECT_EQ(0.0f, dmInput::GetValue(pad, dmHashString64("left")));
    EXPECT_EQ(1.0f, dmInput::GetValue(pad, dmHashString64("right")));
    EXPECT_EQ(1.0f, dmInput::GetValue(pad, dmHashString64("ry")));
}

// Both actions assigned to the negative half of Z must rest at zero and follow only RT.
TEST_F(Win32Mapping, SharedTriggerSource)
{
    OpenInput(TEST_REMAPS);
    BindXboxAxes();
    g_Mock.m_XInputProduct[0] = 0x028e;
    g_Mock.m_Connected[0] = true;
    DeviceChanged();
    dmInput::GamepadBinding* pad = m_Binding->m_GamepadBindings[0];
    CheckSlotMapping(pad, 0x045e, 0x028e);
    EXPECT_EQ(0.0f, dmInput::GetValue(pad, dmHashString64("left")));
    EXPECT_EQ(0.0f, dmInput::GetValue(pad, dmHashString64("right")));
    g_Mock.m_State[0].Gamepad.bLeftTrigger = 255;
    Update();
    EXPECT_EQ(0.0f, dmInput::GetValue(pad, dmHashString64("left")));
    EXPECT_EQ(0.0f, dmInput::GetValue(pad, dmHashString64("right")));
    g_Mock.m_State[0].Gamepad.bRightTrigger = 128;
    Update();
    EXPECT_NEAR(128.0f / 255.0f, dmInput::GetValue(pad, dmHashString64("left")), 0.00001f);
    EXPECT_NEAR(128.0f / 255.0f, dmInput::GetValue(pad, dmHashString64("right")), 0.00001f);
}

// Without a vendor/product ID the last 'r' in USB Adapter is part of the name. Buttons 10 and 11 are real.
TEST_F(Win32Mapping, DirectInputNameEndingInR)
{
    OpenInput(TEST_REMAPS);
    dmInputDDF::GamepadTrigger triggers[] = {
        { dmInputDDF::GAMEPAD_RPAD_DOWN, "a" },
        { dmInputDDF::GAMEPAD_RPAD_RIGHT, "b" },
    };
    Bind(triggers, DM_ARRAY_SIZE(triggers));
    g_Mock.m_DirectName = L"USB Adapter";
    g_Mock.m_DirectButtonCount = 12;
    g_Mock.m_DirectDeviceCount = 1;
    DIJOYSTATE2& state = g_Mock.m_DirectStates[0];
    state = DIJOYSTATE2();
    state.rgdwPOV[0] = 0xffffffff;
    DeviceChanged();
    ASSERT_GT(m_Binding->m_GamepadBindings.Size(), 0U);
    dmInput::GamepadBinding* pad = m_Binding->m_GamepadBindings[0];
    ASSERT_EQ(dmHashString64("Adapter override"), pad->m_DeviceNameHash);
    for (unsigned i = 0; i < DM_ARRAY_SIZE(triggers); ++i)
    {
        state.rgbButtons[10 + i] = 0x80;
        Update();
        EXPECT_EQ(i == 0 ? 1.0f : 0.0f, dmInput::GetValue(pad, dmHashString64("a")));
        EXPECT_EQ(i == 1 ? 1.0f : 0.0f, dmInput::GetValue(pad, dmHashString64("b")));
        state.rgbButtons[10 + i] = 0;
        Update();
        EXPECT_EQ(0.0f, dmInput::GetValue(pad, dmHashString64("a")));
        EXPECT_EQ(0.0f, dmInput::GetValue(pad, dmHashString64("b")));
    }
}

// Rebuilding a pre-marker GDC row must keep Back, Start, stick clicks and shoulders in Defold's HID order.
TEST_F(Win32Mapping, UnmarkedRawInputRecording)
{
    OpenInput(TEST_REMAPS);
    g_Mock.m_RawIdentityAvailableAt = 1;
    const XInputButtonLayout layouts[] = { { 0x02d1, false } };
    CheckXInputButtons(layouts, DM_ARRAY_SIZE(layouts));
    ASSERT_GT(m_Binding->m_GamepadBindings.Size(), 0U);
    EXPECT_EQ(dmHashString64("GDC Xbox"), m_Binding->m_GamepadBindings[0]->m_DeviceNameHash);
}

// SDL Raw Input uses XInput buttons and Defold's axis order. The specific row must win over the 02ea hardware fallback.
TEST_F(Win32Mapping, RawInputTriggerSwap)
{
    OpenInput(TEST_REMAPS);
    dmInputDDF::GamepadTrigger triggers[] = {
        { dmInputDDF::GAMEPAD_RPAD_UP, "y" },
        { dmInputDDF::GAMEPAD_RTRIGGER, "rt" },
        { dmInputDDF::GAMEPAD_LTRIGGER, "lt" },
        { dmInputDDF::GAMEPAD_BACK, "back" },
        { dmInputDDF::GAMEPAD_LSHOULDER, "lb" },
        { dmInputDDF::GAMEPAD_RSTICK_RIGHT, "rx" },
    };
    Bind(triggers, DM_ARRAY_SIZE(triggers));
    g_Mock.m_RawIdentityAvailableAt = 1;
    g_Mock.m_XInputProduct[0] = 0x02ea;
    g_Mock.m_Connected[0] = true;
    DeviceChanged();
    ASSERT_GT(m_Binding->m_GamepadBindings.Size(), 0U);
    dmInput::GamepadBinding* pad = m_Binding->m_GamepadBindings[0];
    ASSERT_EQ(dmHashString64("Xbox One S Controller"), pad->m_DeviceNameHash);
    EXPECT_EQ(0.0f, dmInput::GetValue(pad, dmHashString64("y")));

    XINPUT_GAMEPAD& state = g_Mock.m_State[0].Gamepad;
    state.wButtons = XINPUT_GAMEPAD_Y | XINPUT_GAMEPAD_BACK;
    state.sThumbRX = 32767;
    Update();
    EXPECT_EQ(1.0f, dmInput::GetValue(pad, dmHashString64("rt")));
    EXPECT_EQ(1.0f, dmInput::GetValue(pad, dmHashString64("back")));
    EXPECT_EQ(0.0f, dmInput::GetValue(pad, dmHashString64("lb")));
    EXPECT_EQ(1.0f, dmInput::GetValue(pad, dmHashString64("rx")));
    EXPECT_EQ(0.0f, dmInput::GetValue(pad, dmHashString64("lt")));

    state = XINPUT_GAMEPAD();
    state.bRightTrigger = 128;
    state.bLeftTrigger = 64;
    Update();
    EXPECT_NEAR(128.0f / 255.0f, dmInput::GetValue(pad, dmHashString64("y")), 0.00001f);
    EXPECT_NEAR(64.0f / 255.0f, dmInput::GetValue(pad, dmHashString64("lt")), 0.00001f);
    EXPECT_EQ(0.0f, dmInput::GetValue(pad, dmHashString64("rt")));
    EXPECT_EQ(0.0f, dmInput::GetValue(pad, dmHashString64("rx")));

    state = XINPUT_GAMEPAD();
    Update();
    EXPECT_EQ(0.0f, dmInput::GetValue(pad, dmHashString64("y")));
    EXPECT_EQ(0.0f, dmInput::GetValue(pad, dmHashString64("lt")));
}

// A recorded XInput packet keeps analog travel when the triggers drive stick up and Y.
TEST_F(Win32Mapping, RecordedXInputSources)
{
    OpenInput(TEST_REMAPS);
    dmInputDDF::GamepadTrigger triggers[] = {
        { dmInputDDF::GAMEPAD_LSTICK_UP, "up" },
        { dmInputDDF::GAMEPAD_RPAD_UP, "y" },
        { dmInputDDF::GAMEPAD_RPAD_RIGHT, "b" },
    };
    Bind(triggers, DM_ARRAY_SIZE(triggers));
    g_Mock.m_XInputProduct[0] = 0x02fd;
    g_Mock.m_Connected[0] = true;
    g_Mock.m_State[0].Gamepad.wButtons = XINPUT_GAMEPAD_A;
    g_Mock.m_State[0].Gamepad.bLeftTrigger = 128;
    g_Mock.m_State[0].Gamepad.bRightTrigger = 128;
    DeviceChanged();
    dmInput::GamepadBinding* pad = m_Binding->m_GamepadBindings[0];
    CheckSlotMapping(pad, 0x045e, 0x02fd);
    EXPECT_EQ(1.0f, dmInput::GetValue(pad, dmHashString64("b")));
    EXPECT_NEAR(128.0f / 255.0f, dmInput::GetValue(pad, dmHashString64("up")), 0.00001f);
    EXPECT_NEAR(128.0f / 255.0f, dmInput::GetValue(pad, dmHashString64("y")), 0.00001f);
}

// An F310 without trigger actions still uses SDL axes and the custom button assignments.
TEST_F(Win32Mapping, SparseSdlPacket)
{
    OpenInput(TEST_REMAPS);
    dmInputDDF::GamepadTrigger triggers[] = {
        { dmInputDDF::GAMEPAD_RPAD_RIGHT, "b" },
        { dmInputDDF::GAMEPAD_RSTICK_RIGHT, "right" },
    };
    Bind(triggers, DM_ARRAY_SIZE(triggers));
    g_Mock.m_XInputVendor = 0x046d;
    g_Mock.m_XInputProduct[0] = 0xc21d;
    g_Mock.m_Connected[0] = true;
    g_Mock.m_State[0].Gamepad.wButtons = XINPUT_GAMEPAD_A;
    g_Mock.m_State[0].Gamepad.sThumbRX = 32767;
    DeviceChanged();
    dmInput::GamepadBinding* pad = m_Binding->m_GamepadBindings[0];
    CheckSlotMapping(pad, 0x046d, 0xc21d);
    EXPECT_EQ(1.0f, dmInput::GetValue(pad, dmHashString64("b")));
    EXPECT_EQ(1.0f, dmInput::GetValue(pad, dmHashString64("right")));
}

void Win32Mapping::OpenPreviousRecording()
{
    dmInputDDF::GamepadMapsRuntime* maps = 0;
    LoadMappings(TEST_REMAPS, &maps);
    ASSERT_TRUE(maps);

    // Previous Bob emitted these recordings with the same indices and no layout tag.
    for (unsigned i = 0; i < maps->m_Mappings.m_Count; ++i)
    {
        maps->m_Mappings[i].m_Layout = dmInputDDF::GAMEPAD_LAYOUT_UNSPECIFIED;
        maps->m_Mappings[i].m_DirectInputButtons.m_Count = 0;
    }

    OpenInput(maps);
    dmDDF::FreeMessage(maps);
}

// Play the same recording on two retained DirectInput handles, then on the sole remaining XInput user.
void Win32Mapping::CheckRecordingHandoff()
{
    enum RightStick
    {
        X_ONLY,
        Y_ONLY,
        Y_WITH_HAT,
        BOTH_AXES,
    };
    struct Recording
    {
        WORD                m_Vendor;
        WORD                m_Product;
        RightStick          m_RightStick;
        dmInputDDF::Gamepad m_BackAction;
        dmInputDDF::Gamepad m_RightTriggerAction;
    };
    const Recording recordings[] = {
        { 0x045e, 0x02dd, Y_ONLY, dmInputDDF::GAMEPAD_BACK, dmInputDDF::GAMEPAD_RTRIGGER },
        { 0x045e, 0x0285, Y_ONLY, dmInputDDF::GAMEPAD_LSTICK_CLICK, dmInputDDF::GAMEPAD_RTRIGGER },
        { 0x045e, 0x02e3, X_ONLY, dmInputDDF::MAX_GAMEPAD_COUNT, dmInputDDF::GAMEPAD_RTRIGGER },
        { 0x045e, 0x0b0a, BOTH_AXES, dmInputDDF::MAX_GAMEPAD_COUNT, dmInputDDF::GAMEPAD_RTRIGGER },
        { 0x1234, 0x5680, BOTH_AXES, dmInputDDF::GAMEPAD_START, dmInputDDF::GAMEPAD_RTRIGGER },
        { 0x1234, 0x5681, BOTH_AXES, dmInputDDF::GAMEPAD_START, dmInputDDF::GAMEPAD_RTRIGGER },
        { 0x1234, 0x5682, BOTH_AXES, dmInputDDF::GAMEPAD_START, dmInputDDF::GAMEPAD_RTRIGGER },
        { 0x1234, 0x5683, BOTH_AXES, dmInputDDF::GAMEPAD_START, dmInputDDF::GAMEPAD_RTRIGGER },
        { 0x1234, 0x5684, BOTH_AXES, dmInputDDF::GAMEPAD_START, dmInputDDF::GAMEPAD_LTRIGGER },
        { 0x1234, 0x5685, BOTH_AXES, dmInputDDF::GAMEPAD_START, dmInputDDF::GAMEPAD_LTRIGGER },
        { 0x1234, 0x5686, X_ONLY, dmInputDDF::GAMEPAD_START, dmInputDDF::GAMEPAD_RTRIGGER },
        { 0x1234, 0x5687, Y_ONLY, dmInputDDF::GAMEPAD_START, dmInputDDF::GAMEPAD_RTRIGGER },
        { 0x1234, 0x5688, BOTH_AXES, dmInputDDF::GAMEPAD_START, dmInputDDF::GAMEPAD_RTRIGGER },
        { 0x1234, 0x5689, Y_ONLY, dmInputDDF::GAMEPAD_START, dmInputDDF::GAMEPAD_RTRIGGER },
        { 0x1234, 0x568a, Y_ONLY, dmInputDDF::GAMEPAD_START, dmInputDDF::GAMEPAD_LTRIGGER },
        { 0x1234, 0x568b, X_ONLY, dmInputDDF::GAMEPAD_START, dmInputDDF::GAMEPAD_RTRIGGER },
        { 0x1234, 0x568c, X_ONLY, dmInputDDF::GAMEPAD_START, dmInputDDF::GAMEPAD_RTRIGGER },
        { 0x0738, 0x4716, Y_ONLY, dmInputDDF::GAMEPAD_START, dmInputDDF::GAMEPAD_RTRIGGER },
        { 0x045e, 0x02d1, Y_WITH_HAT, dmInputDDF::GAMEPAD_START, dmInputDDF::GAMEPAD_RTRIGGER },
        { 0x1234, 0x568d, Y_WITH_HAT, dmInputDDF::GAMEPAD_START, dmInputDDF::GAMEPAD_RTRIGGER },
        { 0x1234, 0x568e, Y_WITH_HAT, dmInputDDF::GAMEPAD_START, dmInputDDF::GAMEPAD_RTRIGGER },
    };
    g_Mock.m_DirectLayout = MOCK_DIRECT_XBOX;
    g_Mock.m_DirectButtonCount = 10;
    for (unsigned i = 0; i < DM_ARRAY_SIZE(recordings); ++i)
    {
        const Recording& row = recordings[i];
        dmInputDDF::GamepadTrigger triggers[] = {
            { dmInputDDF::GAMEPAD_RSTICK_RIGHT, "right" },
            { dmInputDDF::GAMEPAD_RSTICK_DOWN, "down" },
            { row.m_RightTriggerAction, "trigger" },
            { dmInputDDF::GAMEPAD_LSTICK_UP, "up" },
            { dmInputDDF::GAMEPAD_RSTICK_UP, "stick_up" },
            { dmInputDDF::GAMEPAD_RSTICK_LEFT, "stick_left" },
            { dmInputDDF::GAMEPAD_LPAD_UP, "dpad_up" },
            { dmInputDDF::GAMEPAD_RAW, "raw" },
            { row.m_BackAction, "assigned" },
        };
        const bool has_back = row.m_BackAction != dmInputDDF::MAX_GAMEPAD_COUNT;
        Bind(triggers, has_back ? DM_ARRAY_SIZE(triggers) : DM_ARRAY_SIZE(triggers) - 1);
        g_Mock.m_DirectDeviceCount = 2;
        g_Mock.m_XInputVendor = row.m_Vendor;
        for (unsigned j = 0; j < 2; ++j)
        {
            g_Mock.m_DirectProducts[j] = MAKELONG(row.m_Vendor, row.m_Product);
            g_Mock.m_DirectPaths[j] = j ? L"HID#PAD#B" : L"HID#PAD#A";
            g_Mock.m_XInputProduct[j] = row.m_Product;
            g_Mock.m_DirectStates[j] = DIJOYSTATE2();
            g_Mock.m_DirectStates[j].rgdwPOV[0] = 0xffffffff;
        }

        DeviceChanged();
        g_Mock.m_DirectPaths[0] = L"HID#PAD&IG_00#A";
        g_Mock.m_DirectPaths[1] = L"HID#PAD&IG_00#B";
        g_Mock.m_Connected[0] = g_Mock.m_Connected[1] = true;
        DeviceChanged();
        for (unsigned count = 2; count; --count)
        {
            const bool xinput = count == 1;
            const dmPlatform::Win32JoystickPacket* packet = dmPlatform::GetWin32JoystickPacket(0);
            ASSERT_TRUE(packet && packet->m_IsXInput == xinput);
            dmInput::GamepadBinding* pad = m_Binding->m_GamepadBindings[0];
            CheckSlotMapping(pad, row.m_Vendor, row.m_Product);
            DIJOYSTATE2& direct = g_Mock.m_DirectStates[0];
            XINPUT_GAMEPAD& user = g_Mock.m_State[0].Gamepad;
            EXPECT_EQ(0.0f, dmInput::GetValue(pad, dmHashString64("trigger")));
            direct.lRx = 32767;
            user.sThumbRX = 32767;
            Update();
            EXPECT_EQ(0.0f, dmInput::GetValue(pad, dmHashString64("trigger")));
            EXPECT_EQ(0.0f, dmInput::GetValue(pad, dmHashString64("down")));
            EXPECT_EQ(row.m_RightStick == X_ONLY || row.m_RightStick == BOTH_AXES ? 1.0f : 0.0f, dmInput::GetValue(pad, dmHashString64("right")));

            direct.lRx = 0;
            direct.lZ = 32767;
            user.sThumbRX = 0;
            user.bLeftTrigger = 255;
            Update();
            EXPECT_EQ(0.0f, dmInput::GetValue(pad, dmHashString64("right")));
            EXPECT_EQ(0.0f, dmInput::GetValue(pad, dmHashString64("trigger")));
            // The "Trigger on Up" recording swaps LT with the negative half of left Y.
            EXPECT_EQ((row.m_Product == 0x0b0a || row.m_Product == 0x5688) ? 1.0f : 0.0f, dmInput::GetValue(pad, dmHashString64("up")));

            user.bLeftTrigger = 0;
            direct.lRy = 32767;
            direct.lZ = -32768;
            direct.rgbButtons[6] = 0x80;
            user.sThumbRY = -32768;
            user.bRightTrigger = 255;
            user.wButtons = XINPUT_GAMEPAD_BACK;
            Update();
            EXPECT_EQ(1.0f, dmInput::GetValue(pad, dmHashString64("trigger")));
            EXPECT_EQ(0.0f, dmInput::GetValue(pad, dmHashString64("up")));
            EXPECT_EQ(row.m_RightStick != X_ONLY ? 1.0f : 0.0f, dmInput::GetValue(pad, dmHashString64("down")));
            if (has_back)
            {
                EXPECT_EQ(1.0f, dmInput::GetValue(pad, dmHashString64("assigned")));
            }

            const dmInput::Action* raw = pad->m_Actions.Get(dmHashString64("raw"));
            ASSERT_TRUE(raw && raw->m_HasGamepadPacket);
            EXPECT_EQ(1U << (xinput ? 4 : 6), raw->m_GamepadPacket.m_Buttons[0]);

            if (row.m_RightStick == Y_WITH_HAT)
            {
                // Moving up and pressing the hat must drive the exchanged actions independently.
                direct.lRy = -32768;
                user.sThumbRY = 32767;
                Update();
                EXPECT_EQ(1.0f, dmInput::GetValue(pad, dmHashString64("dpad_up")));
                EXPECT_EQ(0.0f, dmInput::GetValue(pad, dmHashString64("stick_up")));
                direct.lRy = 0;
                user.sThumbRY = 0;
                direct.rgdwPOV[0] = 0;
                user.wButtons = XINPUT_GAMEPAD_DPAD_UP;
                Update();
                EXPECT_EQ(0.0f, dmInput::GetValue(pad, dmHashString64("dpad_up")));
                EXPECT_EQ(1.0f, dmInput::GetValue(pad, dmHashString64("stick_up")));

                direct.rgdwPOV[0] = 0xffffffff;
                direct.rgbButtons[2] = 0x80;
                user.wButtons = XINPUT_GAMEPAD_X;
                Update();
                EXPECT_EQ(row.m_Product == 0x568d ? 0.0f : 1.0f, dmInput::GetValue(pad, dmHashString64("stick_left")));
            }

            // Unplug the second controller to allow a unique handoff, then unplug the first.
            user = XINPUT_GAMEPAD();
            g_Mock.m_Connected[count - 1] = false;
            g_Mock.m_DirectDeviceCount = count - 1;
            g_Mock.m_DirectRead = DIERR_INPUTLOST;
            DeviceChanged();
            g_Mock.m_DirectRead = DI_OK;
            DeviceChanged();
        }
    }
}

// Rebuilding an unlisted recording must retain its HID controls on the five-axis driver.
TEST_F(Win32Mapping, RecordingHandoff)
{
    OpenInput(TEST_REMAPS);
    CheckRecordingHandoff();
}

// Layout tags were absent in previous Bob assets. Both drivers must still read the same actions.
TEST_F(Win32Mapping, PreviousBobRecordingHandoff)
{
    OpenPreviousRecording();
    CheckRecordingHandoff();
}

// Exercise the actual pre-marker asset and Bob's current output with the same samples.
void Win32Mapping::LoadRecordings(bool previous, dmInputDDF::GamepadMapsRuntime** maps)
{
    if (previous)
    {
        ASSERT_EQ(dmDDF::RESULT_OK, dmDDF::LoadMessage(WIN32_LEGACY_GAMEPADS, sizeof(WIN32_LEGACY_GAMEPADS) - 1,
                                                       dmInputDDF::GamepadMapsRuntime::m_DDFDescriptor, (void**)maps));
    }
    else
    {
        LoadMappings(TEST_REMAPS, maps);
    }
}

void Win32Mapping::CheckLegacyDirections(bool previous)
{
    enum RecordingKind
    {
        PHYSICAL_DIRECTION,
        TRIGGER_DIRECTION,
        RIGHT_TRIGGER_DIRECTION,
        DIGITAL_LEFT,
        DIGITAL_RIGHT,
        COMPACT_OVERRIDE,
        TRIGGER_ON_DOWN,
        TRIGGER_ON_UP,
        SKIPPED_TRIGGERS,
        SWAPPED_AXES,
    };
    struct Recording
    {
        WORD          m_Vendor;
        WORD          m_Product;
        RecordingKind m_Kind;
    };
    const Recording recordings[] = {
        { 0x1234, 0x5691, PHYSICAL_DIRECTION },
        { 0x1234, 0x5692, PHYSICAL_DIRECTION },
        { 0x1234, 0x5693, PHYSICAL_DIRECTION },
        { 0x1234, 0x5694, PHYSICAL_DIRECTION },
        { 0x1234, 0x5695, TRIGGER_DIRECTION },
        { 0x1234, 0x5696, TRIGGER_DIRECTION },
        { 0x045e, 0x0b13, DIGITAL_LEFT },
        { 0x045e, 0x02dd, DIGITAL_RIGHT },
        { 0x045e, 0x02d2, DIGITAL_LEFT },
        { 0x1234, 0x5697, COMPACT_OVERRIDE },
        { 0x1234, 0x5698, RIGHT_TRIGGER_DIRECTION },
        { 0x1234, 0x5699, TRIGGER_ON_DOWN },
        { 0x1234, 0x569a, TRIGGER_ON_UP },
        { 0x045e, 0x028e, SKIPPED_TRIGGERS },
        { 0x045e, 0x02fd, SWAPPED_AXES },
    };
    bool first = true;
    for (unsigned i = 0; i < DM_ARRAY_SIZE(recordings); ++i)
    {
        const Recording& row = recordings[i];
        const bool digital = row.m_Kind == DIGITAL_LEFT || row.m_Kind == DIGITAL_RIGHT;
        for (unsigned xinput = 0; xinput < 2; ++xinput)
        {
            if ((row.m_Kind == PHYSICAL_DIRECTION && xinput) || ((digital || row.m_Kind == SKIPPED_TRIGGERS) && !xinput))
            {
                continue;
            }

            if (!first)
            {
                TearDown();
                SetUp();
            }

            first = false;
            g_Mock.m_XInputAvailable = xinput != 0;
            g_Mock.m_DirectLayout = MOCK_DIRECT_XBOX;
            g_Mock.m_DirectButtonCount = 10;
            dmInputDDF::GamepadMapsRuntime* maps = 0;
            LoadRecordings(previous, &maps);
            ASSERT_TRUE(maps);
            char guid[dmHID::MAX_GAMEPAD_GUID_LENGTH + 1];
            dmSnPrintf(guid, sizeof(guid), "03000000%02x%02x0000%02x%02x000000000000",
                       row.m_Vendor & 0xff, row.m_Vendor >> 8, row.m_Product & 0xff, row.m_Product >> 8);
            dmInputDDF::GamepadMapsRuntime selected = {};
            for (unsigned j = 0; j < maps->m_Mappings.m_Count; ++j)
            {
                dmInputDDF::GamepadMapRuntime& entry = maps->m_Mappings[j];
                if (strncmp(entry.m_Device, "Legacy ", 7) == 0 &&
                    strncmp(entry.m_RawMapping, guid, dmHID::MAX_GAMEPAD_GUID_LENGTH) == 0)
                {
                    selected.m_Mappings.m_Data = &entry;
                    selected.m_Mappings.m_Count = 1;
                    break;
                }
            }

            ASSERT_EQ(1U, selected.m_Mappings.m_Count);
            OpenInput(&selected);
            dmDDF::FreeMessage(maps);
            dmInputDDF::GamepadTrigger triggers[] = {
                { dmInputDDF::GAMEPAD_LSTICK_UP, "up" },
                { dmInputDDF::GAMEPAD_RSTICK_LEFT, "left" },
                { dmInputDDF::GAMEPAD_RSTICK_RIGHT, "right" },
                { dmInputDDF::GAMEPAD_RTRIGGER, "rt" },
                { dmInputDDF::GAMEPAD_LTRIGGER, "lt" },
                { dmInputDDF::GAMEPAD_RSTICK_UP, "stick_up" },
                { dmInputDDF::GAMEPAD_START, "start" },
                { dmInputDDF::GAMEPAD_LSTICK_DOWN, "down" },
                { dmInputDDF::GAMEPAD_LSTICK_CLICK, "click" },
                { dmInputDDF::GAMEPAD_RSTICK_DOWN, "stick_down" },
            };
            Bind(triggers, DM_ARRAY_SIZE(triggers));
            g_Mock.m_XInputVendor = row.m_Vendor;
            g_Mock.m_XInputProduct[0] = row.m_Product;
            g_Mock.m_RawIdentityAvailableAt = digital ? 1 : 0;
            g_Mock.m_DirectDeviceCount = !xinput;
            g_Mock.m_DirectProducts[0] = MAKELONG(row.m_Vendor, row.m_Product);
            g_Mock.m_DirectPaths[0] = L"HID#PAD#A";
            DIJOYSTATE2& physical = g_Mock.m_DirectStates[0];
            physical = DIJOYSTATE2();
            physical.rgdwPOV[0] = 0xffffffff;
            XINPUT_GAMEPAD& user = g_Mock.m_State[0].Gamepad;
            g_Mock.m_Connected[0] = xinput != 0;
            DeviceChanged();
            dmInput::GamepadBinding* pad = m_Binding->m_GamepadBindings[0];
            printf("Legacy directions previous %u, %04x:%04x, XInput %u\n", previous, row.m_Vendor, row.m_Product, xinput);
            EXPECT_EQ(0.0f, dmInput::GetValue(pad, dmHashString64("up")));
            EXPECT_EQ(0.0f, dmInput::GetValue(pad, dmHashString64("left")));
            if (row.m_Kind == PHYSICAL_DIRECTION)
            {
                physical.lRy = -32768;
                Update();
                EXPECT_EQ(1.0f, dmInput::GetValue(pad, dmHashString64("up")));
                physical.lRy = 0;
                Update();
                EXPECT_EQ(0.0f, dmInput::GetValue(pad, dmHashString64("up")));
                continue;
            }

            EXPECT_EQ(0.0f, dmInput::GetValue(pad, dmHashString64("rt")));
            EXPECT_EQ(0.0f, dmInput::GetValue(pad, dmHashString64("lt")));
            if (row.m_Kind == TRIGGER_ON_DOWN || row.m_Kind == TRIGGER_ON_UP)
            {
                const bool down = row.m_Kind == TRIGGER_ON_DOWN;
                physical.lY = down ? -32768 : 32767;
                user.sThumbLY = down ? 32767 : -32768;
                Update();
                EXPECT_EQ(0.0f, dmInput::GetValue(pad, dmHashString64("lt")));
                physical.lY = down ? 32767 : -32768;
                user.sThumbLY = down ? -32768 : 32767;
                Update();
                EXPECT_EQ(1.0f, dmInput::GetValue(pad, dmHashString64("lt")));
                physical.lY = 0;
                user.sThumbLY = 0;
                physical.lZ = 32767;
                user.bLeftTrigger = 255;
                Update();
                EXPECT_EQ(0.0f, dmInput::GetValue(pad, dmHashString64("lt")));
                EXPECT_EQ(1.0f, dmInput::GetValue(pad, dmHashString64(down ? "down" : "up")));
                continue;
            }

            if (row.m_Kind == SKIPPED_TRIGGERS || row.m_Kind == SWAPPED_AXES)
            {
                const bool swapped = row.m_Kind == SWAPPED_AXES;
                EXPECT_EQ(0.0f, dmInput::GetValue(pad, dmHashString64("stick_up")));
                EXPECT_EQ(0.0f, dmInput::GetValue(pad, dmHashString64("stick_down")));
                physical.rgbButtons[6] = 0x80;
                user.wButtons = XINPUT_GAMEPAD_BACK;
                Update();
                EXPECT_EQ(1.0f, dmInput::GetValue(pad, dmHashString64(swapped ? "start" : "click")));
                physical.rgbButtons[6] = 0;
                user.wButtons = 0;
                physical.lRx = 32767;
                user.sThumbRX = 32767;
                Update();
                EXPECT_EQ(0.0f, dmInput::GetValue(pad, dmHashString64("click")));
                EXPECT_EQ(swapped ? 1.0f : 0.0f, dmInput::GetValue(pad, dmHashString64("stick_down")));
                EXPECT_EQ(swapped ? 0.0f : 1.0f, dmInput::GetValue(pad, dmHashString64("right")));
                physical.lRx = 0;
                user.sThumbRX = 0;
                physical.lRy = 32767;
                user.sThumbRY = -32768;
                Update();
                // With Y fully deflected, XInput's centered X is half a sample above zero.
                EXPECT_NEAR(swapped ? 1.0f : 0.0f, dmInput::GetValue(pad, dmHashString64("right")), 1.0f / 65535.0f);
                EXPECT_NEAR(0.0f, dmInput::GetValue(pad, dmHashString64("stick_down")), 1.0f / 65535.0f);
                physical.lRy = 0;
                user.sThumbRY = 0;
                physical.lZ = 32767;
                user.bLeftTrigger = 255;
                Update();
                EXPECT_EQ(0.0f, dmInput::GetValue(pad, dmHashString64("right")));
                EXPECT_EQ(0.0f, dmInput::GetValue(pad, dmHashString64("stick_down")));
                continue;
            }

            physical.rgbButtons[6] = 0x80;
            user.wButtons = XINPUT_GAMEPAD_BACK;
            Update();
            EXPECT_EQ(row.m_Kind == COMPACT_OVERRIDE ? 0.0f : 1.0f, dmInput::GetValue(pad, dmHashString64("start")));
            physical.rgbButtons[6] = 0;
            physical.rgbButtons[2] = 0x80;
            user.wButtons = XINPUT_GAMEPAD_X;
            Update();
            EXPECT_EQ(digital ? 1.0f : 0.0f, dmInput::GetValue(pad, dmHashString64(row.m_Kind == DIGITAL_RIGHT ? "right" : "left")));
            physical.rgbButtons[2] = 0;
            user.wButtons = 0;
            physical.lZ = 32767;
            user.bLeftTrigger = 255;
            Update();
            EXPECT_EQ(row.m_Kind == TRIGGER_DIRECTION ? 1.0f : 0.0f, dmInput::GetValue(pad, dmHashString64("left")));
            physical.lZ = -32768;
            user.bLeftTrigger = 0;
            user.bRightTrigger = 255;
            Update();
            EXPECT_EQ(!digital ? 1.0f : 0.0f, dmInput::GetValue(pad, dmHashString64("rt")));
            EXPECT_EQ(row.m_Kind == RIGHT_TRIGGER_DIRECTION ? 1.0f : 0.0f, dmInput::GetValue(pad, dmHashString64("left")));
            physical.lZ = 0;
            user.bRightTrigger = 0;
            physical.lRx = 32767;
            user.sThumbRX = 32767;
            Update();
            EXPECT_EQ(row.m_Kind == DIGITAL_RIGHT ? 0.0f : 1.0f, dmInput::GetValue(pad, dmHashString64("right")));
        }
    }
}

// Fixed pre-PR Bob bytes preserve both logical directions, source inversion and no-trigger hardware fallbacks.
TEST_F(Win32Mapping, LegacyDirectionalRecordings)
{
    CheckLegacyDirections(true);
}

// Rebuilding the same rows must preserve the actions verified in the pre-PR compatibility fixture.
TEST_F(Win32Mapping, RebuiltDirectionalRecordings)
{
    CheckLegacyDirections(false);
}

// Select by name because several test recordings share the same hardware GUID.
void Win32Mapping::OpenRecordingRow(const char* name, bool previous)
{
    dmInputDDF::GamepadMapsRuntime* maps = 0;
    LoadRecordings(previous, &maps);
    ASSERT_TRUE(maps);
    dmInputDDF::GamepadMapsRuntime selected = {};
    for (unsigned i = 0; i < maps->m_Mappings.m_Count; ++i)
    {
        if (strcmp(maps->m_Mappings[i].m_Device, name) == 0)
        {
            selected.m_Mappings.m_Data = &maps->m_Mappings[i];
            selected.m_Mappings.m_Count = 1;
            break;
        }
    }

    ASSERT_EQ(1U, selected.m_Mappings.m_Count);
    OpenInput(&selected);
    dmDDF::FreeMessage(maps);
}

void Win32Mapping::OpenRecording(const char* name, WORD product)
{
    OpenRecordingRow(name, false);
    dmInputDDF::GamepadTrigger triggers[] = {
        { dmInputDDF::GAMEPAD_LSTICK_LEFT, "left" },
        { dmInputDDF::GAMEPAD_LSTICK_RIGHT, "right" },
        { dmInputDDF::GAMEPAD_RSTICK_UP, "up" },
        { dmInputDDF::GAMEPAD_LTRIGGER, "lt" },
        { dmInputDDF::GAMEPAD_RTRIGGER, "rt" },
    };
    Bind(triggers, DM_ARRAY_SIZE(triggers));
    g_Mock.m_XInputProduct[0] = product;
    g_Mock.m_Connected[0] = g_Mock.m_XInputAvailable;
    DeviceChanged();
}

// A swapped stick must rest at zero and follow RX, even on a five-axis DirectInput packet.
TEST_F(Win32Mapping, RebuiltSwappedSticks)
{
    for (unsigned driver = 0; driver < 3; ++driver)
    {
        if (driver)
        {
            TearDown();
            SetUp();
        }

        g_Mock.m_XInputAvailable = driver != 2;
        g_Mock.m_RawIdentityAvailableAt = driver == 1;
        g_Mock.m_DirectLayout = MOCK_DIRECT_XBOX;
        g_Mock.m_DirectButtonCount = 10;
        g_Mock.m_DirectDeviceCount = driver == 2;
        g_Mock.m_DirectProducts[0] = MAKELONG(0x045e, 0x02dd);
        g_Mock.m_DirectPaths[0] = L"HID#PAD#A";
        DIJOYSTATE2& physical = g_Mock.m_DirectStates[0];
        physical = DIJOYSTATE2();
        physical.rgdwPOV[0] = 0xffffffff;
        OpenRecording("Swapped sticks", 0x02dd);
        dmInput::GamepadBinding* pad = m_Binding->m_GamepadBindings[0];
        ASSERT_EQ(dmHashString64("Swapped sticks"), pad->m_DeviceNameHash);
        EXPECT_EQ(0.0f, dmInput::GetValue(pad, dmHashString64("left")));
        g_Mock.m_State[0].Gamepad.bLeftTrigger = 255;
        physical.lZ = 32767;
        Update();
        EXPECT_EQ(0.0f, dmInput::GetValue(pad, dmHashString64("right")));
        EXPECT_EQ(0.0f, dmInput::GetValue(pad, dmHashString64("lt")));
        g_Mock.m_State[0].Gamepad.bLeftTrigger = 0;
        physical.lZ = 0;
        g_Mock.m_State[0].Gamepad.sThumbRX = 32767;
        physical.lRx = 32767;
        Update();
        EXPECT_EQ(1.0f, dmInput::GetValue(pad, dmHashString64("right")));
    }
}

// A digital RT recording must win over the automatic XInput mapping on the recorded device.
TEST_F(Win32Mapping, RebuiltDigitalTrigger)
{
    OpenRecording("Digital trigger", 0x02dd);
    dmInput::GamepadBinding* pad = m_Binding->m_GamepadBindings[0];
    EXPECT_EQ(dmHashString64("Digital trigger"), pad->m_DeviceNameHash);
    XINPUT_GAMEPAD& user = g_Mock.m_State[0].Gamepad;
    user.bLeftTrigger = user.bRightTrigger = 255;
    Update();
    EXPECT_EQ(0.0f, dmInput::GetValue(pad, dmHashString64("lt")));
    EXPECT_EQ(0.0f, dmInput::GetValue(pad, dmHashString64("rt")));
    user.bLeftTrigger = user.bRightTrigger = 0;
    user.wButtons = XINPUT_GAMEPAD_LEFT_THUMB;
    Update();
    EXPECT_TRUE(dmInput::Pressed(pad, dmHashString64("rt")));
}

// An old recording can assign LX-right to LT without recording RT. Rebuilding must keep the custom action.
TEST_F(Win32Mapping, RebuiltStickHalfWithSkippedTrigger)
{
    OpenRecording("Stick half trigger", 0x02dd);
    ASSERT_GT(m_Binding->m_GamepadBindings.Size(), 0U);
    dmInput::GamepadBinding* pad = m_Binding->m_GamepadBindings[0];
    EXPECT_EQ(dmHashString64("Stick half trigger"), pad->m_DeviceNameHash);
    XINPUT_GAMEPAD& user = g_Mock.m_State[0].Gamepad;
    user.sThumbLX = 32767;
    Update();
    EXPECT_EQ(1.0f, dmInput::GetValue(pad, dmHashString64("lt")));
    EXPECT_EQ(0.0f, dmInput::GetValue(pad, dmHashString64("right")));
    user.sThumbLX = -32768;
    user.bRightTrigger = 255;
    Update();
    EXPECT_EQ(1.0f, dmInput::GetValue(pad, dmHashString64("left")));
    EXPECT_EQ(0.0f, dmInput::GetValue(pad, dmHashString64("lt")));
    EXPECT_EQ(0.0f, dmInput::GetValue(pad, dmHashString64("rt")));
}

// Moving Y outside the dead zone must leave both DirectInput X midpoints neutral on a split stick.
TEST_F(Win32Mapping, RebuiltStickHalfDirectInputMidpoints)
{
    g_Mock.m_XInputAvailable = false;
    g_Mock.m_DirectLayout = MOCK_DIRECT_XBOX;
    g_Mock.m_DirectButtonCount = 10;
    g_Mock.m_DirectDeviceCount = 1;
    g_Mock.m_DirectProducts[0] = MAKELONG(0x045e, 0x02dd);
    g_Mock.m_DirectPaths[0] = L"HID#PAD#A";
    DIJOYSTATE2& state = g_Mock.m_DirectStates[0];
    state = DIJOYSTATE2();
    state.rgdwPOV[0] = 0xffffffff;
    OpenRecording("Stick half trigger", 0x02dd);
    ASSERT_GT(m_Binding->m_GamepadBindings.Size(), 0U);
    dmInput::GamepadBinding* pad = m_Binding->m_GamepadBindings[0];
    ASSERT_EQ(dmHashString64("Stick half trigger"), pad->m_DeviceNameHash);

    state.lY = 32767;
    Update();
    EXPECT_EQ(0.0f, dmInput::GetValue(pad, dmHashString64("lt")));
    state.lX = -1;
    Update();
    EXPECT_EQ(0.0f, dmInput::GetValue(pad, dmHashString64("left")));
    state.lX = 1;
    Update();
    EXPECT_GT(dmInput::GetValue(pad, dmHashString64("lt")), 0.0f);
}

// Skipping right Y or assigning one direction to a button or hat must keep the shared trigger swap on both drivers.
TEST_F(Win32Mapping, RebuiltSharedTriggersWithPartialRightY)
{
    enum
    {
        SKIPPED, BUTTON, HAT
    };
    const char* recordings[] = { "Shared trigger swap", "Shared trigger button", "Shared trigger hat" };
    for (unsigned i = 0; i < DM_ARRAY_SIZE(recordings) * 3; ++i)
    {
        const unsigned driver = i % 3;
        const unsigned recording = i / 3;
        if (i)
        {
            TearDown();
            SetUp();
        }

        g_Mock.m_XInputAvailable = driver != 2;
        g_Mock.m_RawIdentityAvailableAt = driver == 1;
        g_Mock.m_DirectLayout = MOCK_DIRECT_XBOX;
        g_Mock.m_DirectButtonCount = 10;
        g_Mock.m_DirectDeviceCount = driver == 2;
        DIJOYSTATE2& physical = g_Mock.m_DirectStates[0];
        physical = DIJOYSTATE2();
        physical.rgdwPOV[0] = 0xffffffff;
        OpenRecording(recordings[recording], 0x028e);
        ASSERT_GT(m_Binding->m_GamepadBindings.Size(), 0U);
        dmInput::GamepadBinding* pad = m_Binding->m_GamepadBindings[0];
        EXPECT_EQ(dmHashString64(recordings[recording]), pad->m_DeviceNameHash);
        XINPUT_GAMEPAD& user = g_Mock.m_State[0].Gamepad;
        user.wButtons = XINPUT_GAMEPAD_X;
        physical.rgbButtons[2] = 0x80;
        Update();
        EXPECT_EQ(recording == BUTTON, dmInput::Pressed(pad, dmHashString64("up")));
        user.wButtons = XINPUT_GAMEPAD_DPAD_UP;
        physical.rgbButtons[2] = 0;
        physical.rgdwPOV[0] = 0;
        Update();
        EXPECT_EQ(recording == HAT, dmInput::Pressed(pad, dmHashString64("up")));

        user.wButtons = 0;
        physical.rgdwPOV[0] = 0xffffffff;
        user.bLeftTrigger = 255;
        physical.lZ = 32767;
        Update();
        EXPECT_EQ(1.0f, dmInput::GetValue(pad, dmHashString64("left")));
        EXPECT_EQ(0.0f, dmInput::GetValue(pad, dmHashString64("lt")));
        user.bLeftTrigger = 0;
        physical.lZ = 0;
        user.sThumbLX = 32767;
        physical.lX = 32767;
        Update();
        EXPECT_EQ(1.0f, dmInput::GetValue(pad, dmHashString64("rt")));
        EXPECT_EQ(0.0f, dmInput::GetValue(pad, dmHashString64("right")));
    }
}

// A wheel without hardware IDs has an XInput subtype GUID. Its GDC row must win over automatic mapping.
TEST_F(Win32Mapping, XInputWheelRecording)
{
    g_Mock.m_ExtendedAvailable = false;
    g_Mock.m_XInputSubType = XINPUT_DEVSUBTYPE_WHEEL;
    OpenInput(TEST_REMAPS);
    CheckSparseGdcRecording("GDC Wheel");
}

// The same wheel recording compiled before layout tags also addresses the original HID packet.
TEST_F(Win32Mapping, PreviousBobXInputWheelRecording)
{
    g_Mock.m_ExtendedAvailable = false;
    g_Mock.m_XInputSubType = XINPUT_DEVSUBTYPE_WHEEL;
    OpenPreviousRecording();
    CheckSparseGdcRecording("GDC Wheel");
}

void Win32Mapping::CheckPartialRecordedAxes(WORD product)
{
    BindXboxAxes();
    g_Mock.m_XInputProduct[0] = product;
    g_Mock.m_Connected[0] = true;
    DeviceChanged();
    dmInput::GamepadBinding* pad = m_Binding->m_GamepadBindings[0];
    CheckSlotMapping(pad, 0x045e, product);
    XINPUT_GAMEPAD& state = g_Mock.m_State[0].Gamepad;
    state.sThumbRX = 32767;
    Update();
    EXPECT_EQ(0.0f, dmInput::GetValue(pad, dmHashString64("ry")));
    state.sThumbRX = 0;
    state.sThumbRY = -32768;
    Update();
    EXPECT_EQ(1.0f, dmInput::GetValue(pad, dmHashString64("ry")));
    state.sThumbRY = 0;
    state.bRightTrigger = 255;
    Update();
    EXPECT_EQ(0.0f, dmInput::GetValue(pad, dmHashString64("ry")));
    EXPECT_EQ(1.0f, dmInput::GetValue(pad, dmHashString64("right")));
}

void Win32Mapping::CheckButtonSwap()
{
    dmInputDDF::GamepadTrigger triggers[] = {
        { dmInputDDF::GAMEPAD_START, "start" },
        { dmInputDDF::GAMEPAD_RSTICK_CLICK, "right" },
        { dmInputDDF::GAMEPAD_LSTICK_CLICK, "left" },
        { dmInputDDF::GAMEPAD_BACK, "back" },
    };
    Bind(triggers, DM_ARRAY_SIZE(triggers));
    dmInput::GamepadBinding* pad = m_Binding->m_GamepadBindings[0];
    XINPUT_GAMEPAD& state = g_Mock.m_State[0].Gamepad;
    state.bRightTrigger = 0;
    state.wButtons = XINPUT_GAMEPAD_START;
    Update();
    EXPECT_EQ(1.0f, dmInput::GetValue(pad, dmHashString64("start")));
    EXPECT_EQ(0.0f, dmInput::GetValue(pad, dmHashString64("right")));
    state.wButtons = XINPUT_GAMEPAD_BACK;
    Update();
    EXPECT_EQ(1.0f, dmInput::GetValue(pad, dmHashString64("left")));
    EXPECT_EQ(0.0f, dmInput::GetValue(pad, dmHashString64("back")));
    state.wButtons = XINPUT_GAMEPAD_LEFT_THUMB;
    Update();
    EXPECT_EQ(0.0f, dmInput::GetValue(pad, dmHashString64("left")));
    EXPECT_EQ(1.0f, dmInput::GetValue(pad, dmHashString64("back")));
}

// A Back/click swap must leave right Y and Start on their recorded inputs after a rebuild.
TEST_F(Win32Mapping, PartialRecordingWithSwappedButtons)
{
    OpenInput(TEST_REMAPS);
    CheckPartialRecordedAxes(0x0285);
    CheckButtonSwap();
}

// The same swap must preserve stick and button indices in assets compiled before layout tags.
TEST_F(Win32Mapping, PreviousBobPartialRecordingWithSwappedButtons)
{
    OpenPreviousRecording();
    CheckPartialRecordedAxes(0x0285);
    CheckButtonSwap();
}

// A single trigger is shared by both layouts. The remaining buttons must work before and after a rebuild.
TEST_F(Win32Mapping, ButtonSwapWithoutRightStick)
{
    for (unsigned previous = 0; previous < 2; ++previous)
    {
        if (previous)
        {
            TearDown();
            SetUp();
        }

        OpenRecordingRow("Skipped right stick", previous != 0);
        g_Mock.m_XInputProduct[0] = 0x028e;
        g_Mock.m_Connected[0] = true;
        DeviceChanged();
        CheckSlotMapping(m_Binding->m_GamepadBindings[0], 0x045e, 0x028e);
        CheckButtonSwap();
    }
}

// A full six-axis recording keeps its physical sources on XInput and five-axis DirectInput, even before a rebuild.
TEST_F(Win32Mapping, UnlistedSwappedSticks)
{
    const char* names[] = { "Unlisted swapped sticks", "Unlisted swapped sticks and triggers" };
    for (unsigned i = 0; i < 8; ++i)
    {
        if (i)
        {
            TearDown();
            SetUp();
        }

        bool direct = (i & 1) != 0;
        bool previous = (i & 2) != 0;
        bool swapped_triggers = (i & 4) != 0;
        const char* name = names[swapped_triggers];
        g_Mock.m_XInputAvailable = !direct;
        g_Mock.m_DirectLayout = MOCK_DIRECT_XBOX;
        g_Mock.m_DirectButtonCount = 10;
        OpenRecordingRow(name, previous);
        dmInputDDF::GamepadTrigger triggers[] = {
            { dmInputDDF::GAMEPAD_LSTICK_RIGHT, "lx" },
            { dmInputDDF::GAMEPAD_RSTICK_RIGHT, "rx" },
            { dmInputDDF::GAMEPAD_LTRIGGER, "lt" },
            { dmInputDDF::GAMEPAD_RTRIGGER, "rt" },
        };
        Bind(triggers, DM_ARRAY_SIZE(triggers));
        g_Mock.m_XInputVendor = 0x1234;
        g_Mock.m_XInputProduct[0] = 0x5678;
        g_Mock.m_Connected[0] = !direct;
        g_Mock.m_DirectDeviceCount = direct;
        g_Mock.m_DirectProducts[0] = MAKELONG(0x1234, 0x5678);
        g_Mock.m_DirectPaths[0] = L"HID#PAD#A";
        DIJOYSTATE2& physical = g_Mock.m_DirectStates[0];
        physical = DIJOYSTATE2();
        physical.rgdwPOV[0] = 0xffffffff;
        DeviceChanged();
        dmInput::GamepadBinding* pad = m_Binding->m_GamepadBindings[0];
        ASSERT_TRUE(pad && pad->m_Connected);
        EXPECT_EQ(dmHashString64(name), pad->m_DeviceNameHash);
        EXPECT_EQ(0.0f, dmInput::GetValue(pad, dmHashString64("lt")));
        EXPECT_EQ(0.0f, dmInput::GetValue(pad, dmHashString64("rt")));

        XINPUT_GAMEPAD& state = g_Mock.m_State[0].Gamepad;
        physical.lRx = 32767;
        state.sThumbRX = 32767;
        physical.lZ = 32767;
        state.bLeftTrigger = 255;
        Update();
        EXPECT_EQ(1.0f, dmInput::GetValue(pad, dmHashString64("lx")));
        EXPECT_EQ(0.0f, dmInput::GetValue(pad, dmHashString64("rx")));
        EXPECT_EQ(swapped_triggers ? 0.0f : 1.0f, dmInput::GetValue(pad, dmHashString64("lt")));
        EXPECT_EQ(swapped_triggers ? 1.0f : 0.0f, dmInput::GetValue(pad, dmHashString64("rt")));

        physical.lRx = 0;
        state.sThumbRX = 0;
        physical.lX = 32767;
        state.sThumbLX = 32767;
        physical.lZ = -32768;
        state.bLeftTrigger = 0;
        state.bRightTrigger = 255;
        Update();
        EXPECT_EQ(0.0f, dmInput::GetValue(pad, dmHashString64("lx")));
        EXPECT_EQ(1.0f, dmInput::GetValue(pad, dmHashString64("rx")));
        EXPECT_EQ(swapped_triggers ? 1.0f : 0.0f, dmInput::GetValue(pad, dmHashString64("lt")));
        EXPECT_EQ(swapped_triggers ? 0.0f : 1.0f, dmInput::GetValue(pad, dmHashString64("rt")));
    }
}

// GDC can skip RX and LT. RT on a5 does not identify which right stick axis is on a3.
TEST_F(Win32Mapping, PartialRecordedAxes)
{
    OpenInput(TEST_REMAPS);
    CheckPartialRecordedAxes(0x02dd);
}

// An untagged recording must still use the compiled Y index when loaded without a rebuild.
TEST_F(Win32Mapping, PreviousBobPartialRecordedAxes)
{
    OpenPreviousRecording();
    CheckPartialRecordedAxes(0x02dd);
}

void Win32Mapping::CheckPartialDirectInputRecording(WORD product, bool buttons)
{
    OpenInput(TEST_REMAPS);
    dmInputDDF::GamepadTrigger triggers[] = {
        { dmInputDDF::GAMEPAD_RTRIGGER, "rt" },
        { dmInputDDF::GAMEPAD_RSTICK_DOWN, "ry" },
        { dmInputDDF::GAMEPAD_BACK, "back" },
        { dmInputDDF::GAMEPAD_LSTICK_CLICK, "click" },
        { dmInputDDF::GAMEPAD_LSHOULDER, "lb" },
        { dmInputDDF::GAMEPAD_RAW, "raw" },
    };
    Bind(triggers, DM_ARRAY_SIZE(triggers));
    g_Mock.m_DirectLayout = MOCK_DIRECT_XBOX;
    g_Mock.m_DirectProducts[0] = MAKELONG(0x045e, product);
    g_Mock.m_DirectDeviceCount = 1;
    g_Mock.m_DirectButtonCount = 10;
    DIJOYSTATE2& state = g_Mock.m_DirectStates[0];
    state = DIJOYSTATE2();
    state.rgdwPOV[0] = 0xffffffff;
    DeviceChanged();
    ASSERT_GT(m_Binding->m_GamepadBindings.Size(), 0U);
    dmInput::GamepadBinding* pad = m_Binding->m_GamepadBindings[0];
    CheckSlotMapping(pad, 0x045e, product);
    const dmhash_t rt = dmHashString64("rt");
    EXPECT_EQ(0.0f, dmInput::GetValue(pad, rt));

    state.lZ = -16384;
    state.lRx = 32767;
    state.rgbButtons[6] = 0x80;
    Update();
    EXPECT_NEAR(0.5f, dmInput::GetValue(pad, rt), 0.0001f);
    EXPECT_EQ(0.0f, dmInput::GetValue(pad, dmHashString64("ry")));
    EXPECT_EQ(buttons ? 1.0f : 0.0f, dmInput::GetValue(pad, dmHashString64("back")));
    EXPECT_EQ(0.0f, dmInput::GetValue(pad, dmHashString64("click")));

    state.lZ = -32768;
    state.lRx = 0;
    state.lRy = 32767;
    state.rgbButtons[6] = 0;
    state.rgbButtons[4] = 0x80;
    Update();
    EXPECT_EQ(1.0f, dmInput::GetValue(pad, rt));
    EXPECT_EQ(1.0f, dmInput::GetValue(pad, dmHashString64("ry")));
    EXPECT_EQ(0.0f, dmInput::GetValue(pad, dmHashString64("back")));
    EXPECT_EQ(buttons ? 1.0f : 0.0f, dmInput::GetValue(pad, dmHashString64("lb")));
    const dmInput::Action* raw = pad->m_Actions.Get(dmHashString64("raw"));
    ASSERT_TRUE(raw && raw->m_HasGamepadPacket);
    EXPECT_EQ(-1.0f, raw->m_GamepadPacket.m_Axis[2]);
    EXPECT_EQ(0.0f, raw->m_GamepadPacket.m_Axis[5]);
    EXPECT_EQ(1U << 4, raw->m_GamepadPacket.m_Buttons[0]);

    state.lZ = 0;
    Update();
    EXPECT_EQ(0.0f, dmInput::GetValue(pad, rt));
    EXPECT_TRUE(dmInput::Released(pad, rt));
}

// A recording without RX and LT still needs HID button order and split triggers on five-axis DirectInput.
TEST_F(Win32Mapping, DirectInputPartialRecordedAxes)
{
    CheckPartialDirectInputRecording(0x02dd, true);
}

// A single Y direction and RT must also work when GDC skipped every button.
TEST_F(Win32Mapping, DirectInputRecordedAxesWithoutButtons)
{
    CheckPartialDirectInputRecording(0x02e0, false);
}

// A complete pre-layout Xbox recording is compatible with a Raw Input identity.
// The partial recording rules must not discard the recorded Back/Start swap.
TEST_F(Win32Mapping, PreviousBobFullRecordingFallback)
{
    dmInputDDF::GamepadMapEntry entries[2] = {};
    entries[0].m_Input = dmInputDDF::GAMEPAD_BACK;
    entries[0].m_Type = dmInputDDF::GAMEPAD_TYPE_BUTTON;
    entries[0].m_Index = 5;
    entries[1].m_Input = dmInputDDF::GAMEPAD_START;
    entries[1].m_Type = dmInputDDF::GAMEPAD_TYPE_BUTTON;
    entries[1].m_Index = 4;
    dmInputDDF::GamepadMapRuntime row = {};
    row.m_Device = "Full Xbox recording";
    row.m_RawMapping = "030000005e040000dd02000000000000,Full Xbox recording,back:b5,start:b4,"
                       "leftx:a0,lefty:a1,rightx:a2,righty:a3,lefttrigger:a4,righttrigger:a5,platform:Windows,";
    OpenMapping(row, entries, DM_ARRAY_SIZE(entries));
    dmInputDDF::GamepadTrigger triggers[] = {
        { dmInputDDF::GAMEPAD_BACK, "back" },
        { dmInputDDF::GAMEPAD_START, "start" },
    };
    Bind(triggers, DM_ARRAY_SIZE(triggers));
    g_Mock.m_XInputProduct[0] = 0x02dd;
    g_Mock.m_RawIdentityAvailableAt = 1;
    g_Mock.m_Connected[0] = true;
    g_Mock.m_State[0].Gamepad.wButtons = XINPUT_GAMEPAD_BACK;
    DeviceChanged();
    dmInput::GamepadBinding* pad = m_Binding->m_GamepadBindings[0];
    EXPECT_EQ(dmHashString64(row.m_Device), pad->m_DeviceNameHash);
    EXPECT_EQ(1.0f, dmInput::GetValue(pad, dmHashString64("start")));
    EXPECT_EQ(0.0f, dmInput::GetValue(pad, dmHashString64("back")));
}

// Skipping the right stick must not make the hardware row a fallback for a more specific identity.
TEST_F(Win32Mapping, SkippedStickRequiresExactGuid)
{
    OpenRecordingRow("Skipped right stick", false);
    CheckSparseButtonFallback("Skipped right stick", 0x045e, 0x028e);
}

// An asset without a layout tag must respect the same device boundary.
TEST_F(Win32Mapping, PreviousBobSkippedStickRequiresExactGuid)
{
    OpenRecordingRow("Skipped right stick", true);
    CheckSparseButtonFallback("Skipped right stick", 0x045e, 0x028e);
}

// A button swap does not qualify a partial recording as a fallback for a Raw Input identity.
TEST_F(Win32Mapping, SwappedRecordingRequiresExactGuid)
{
    OpenInput(TEST_REMAPS);
    CheckSparseButtonFallback("Swapped Xbox buttons", 0x045e, 0x0285);
}

// Old assets must also limit the remap to the original hardware GUID.
TEST_F(Win32Mapping, PreviousBobSwappedRecordingRequiresExactGuid)
{
    OpenPreviousRecording();
    CheckSparseButtonFallback("Swapped Xbox buttons", 0x045e, 0x0285);
}

// Recognizing the recorded axes of an unlisted controller must not enable a hardware fallback.
TEST_F(Win32Mapping, UnlistedPartialRecordingRequiresExactGuid)
{
    OpenInput(TEST_REMAPS);
    CheckSparseButtonFallback("Unlisted without LX", 0x1234, 0x5680);
}

// Adapting a partial recording to DirectInput must not make it a fallback for a Raw Input identity.
TEST_F(Win32Mapping, PartialRecordingRequiresExactGuid)
{
    OpenInput(TEST_REMAPS);
    CheckSparseButtonFallback("Partial Xbox axes", 0x045e, 0x02dd);
}

// Skipping the other stick directions must not make LT drive the remaining right X action.
TEST_F(Win32Mapping, RecordedRightXWithoutY)
{
    OpenInput(TEST_REMAPS);
    BindXboxAxes();
    g_Mock.m_XInputProduct[0] = 0x02e3;
    g_Mock.m_Connected[0] = true;
    DeviceChanged();
    dmInput::GamepadBinding* pad = m_Binding->m_GamepadBindings[0];
    CheckSlotMapping(pad, 0x045e, 0x02e3);
    XINPUT_GAMEPAD& state = g_Mock.m_State[0].Gamepad;
    state.sThumbRX = 32767;
    Update();
    EXPECT_EQ(1.0f, dmInput::GetValue(pad, dmHashString64("rx")));
    state.sThumbRX = 0;
    state.bLeftTrigger = 255;
    Update();
    EXPECT_EQ(0.0f, dmInput::GetValue(pad, dmHashString64("rx")));
}

// GDC can put the negative half of the right stick on A and keep the positive half on right X.
TEST_F(Win32Mapping, RecordedStickHalfAsButton)
{
    OpenInput(TEST_REMAPS);
    dmInputDDF::GamepadTrigger triggers[] = {
        { dmInputDDF::GAMEPAD_RPAD_DOWN, "a" },
        { dmInputDDF::GAMEPAD_RSTICK_RIGHT, "rx" },
        { dmInputDDF::GAMEPAD_RSTICK_DOWN, "down" },
    };
    Bind(triggers, DM_ARRAY_SIZE(triggers));
    g_Mock.m_XInputProduct[0] = 0x0b0c;
    g_Mock.m_Connected[0] = true;
    DeviceChanged();
    dmInput::GamepadBinding* pad = m_Binding->m_GamepadBindings[0];
    CheckSlotMapping(pad, 0x045e, 0x0b0c);
    EXPECT_EQ(0.0f, dmInput::GetValue(pad, dmHashString64("a")));
    XINPUT_GAMEPAD& state = g_Mock.m_State[0].Gamepad;
    state.sThumbRX = -32768;
    Update();
    EXPECT_EQ(1.0f, dmInput::GetValue(pad, dmHashString64("a")));
    EXPECT_EQ(0.0f, dmInput::GetValue(pad, dmHashString64("rx")));
    state.sThumbRX = 32767;
    Update();
    EXPECT_EQ(0.0f, dmInput::GetValue(pad, dmHashString64("a")));
    EXPECT_EQ(1.0f, dmInput::GetValue(pad, dmHashString64("rx")));
    EXPECT_EQ(0.0f, dmInput::GetValue(pad, dmHashString64("down")));
    state.sThumbRX = 0;
    state.bLeftTrigger = 255;
    Update();
    EXPECT_EQ(0.0f, dmInput::GetValue(pad, dmHashString64("rx")));
}

// A signed LT on Up in a six-axis GDC recording must not send XInput to the automatic mapping.
TEST_F(Win32Mapping, RecordedSignedTriggerOnStick)
{
    OpenInput(TEST_REMAPS);
    dmInputDDF::GamepadTrigger triggers[] = {
        { dmInputDDF::GAMEPAD_RPAD_DOWN, "a" },
        { dmInputDDF::GAMEPAD_LSTICK_UP, "up" },
        { dmInputDDF::GAMEPAD_LTRIGGER, "lt" },
        { dmInputDDF::GAMEPAD_RTRIGGER, "rt" },
    };
    Bind(triggers, DM_ARRAY_SIZE(triggers));
    g_Mock.m_XInputProduct[0] = 0x0b0a;
    g_Mock.m_Connected[0] = true;
    XINPUT_GAMEPAD& state = g_Mock.m_State[0].Gamepad;
    state.wButtons = XINPUT_GAMEPAD_B;
    state.bLeftTrigger = 255;
    DeviceChanged();
    ASSERT_GT(m_Binding->m_GamepadBindings.Size(), 0U);
    dmInput::GamepadBinding* pad = m_Binding->m_GamepadBindings[0];
    EXPECT_EQ(dmHashString64("Trigger on Up"), pad->m_DeviceNameHash);
    EXPECT_EQ(1.0f, dmInput::GetValue(pad, dmHashString64("a")));
    EXPECT_EQ(1.0f, dmInput::GetValue(pad, dmHashString64("up")));
    EXPECT_EQ(0.0f, dmInput::GetValue(pad, dmHashString64("lt")));
    state.bLeftTrigger = 0;
    state.sThumbLY = 32767;
    state.bRightTrigger = 255;
    Update();
    EXPECT_EQ(0.0f, dmInput::GetValue(pad, dmHashString64("up")));
    EXPECT_EQ(1.0f, dmInput::GetValue(pad, dmHashString64("lt")));
    EXPECT_EQ(1.0f, dmInput::GetValue(pad, dmHashString64("rt")));
}

// A shared Z half moved to right X must keep the explicit XInput mapping and its face button swap.
TEST_F(Win32Mapping, SharedTriggerOnStickDirection)
{
    OpenInput(TEST_REMAPS);
    dmInputDDF::GamepadTrigger triggers[] = {
        { dmInputDDF::GAMEPAD_RPAD_DOWN, "a" },
        { dmInputDDF::GAMEPAD_RPAD_RIGHT, "b" },
        { dmInputDDF::GAMEPAD_RSTICK_RIGHT, "rx" },
        { dmInputDDF::GAMEPAD_RTRIGGER, "rt" },
    };
    Bind(triggers, DM_ARRAY_SIZE(triggers));
    g_Mock.m_XInputProduct[0] = 0x02a1;
    g_Mock.m_Connected[0] = true;
    XINPUT_GAMEPAD& state = g_Mock.m_State[0].Gamepad;
    state.wButtons = XINPUT_GAMEPAD_B;
    DeviceChanged();
    dmInput::GamepadBinding* pad = m_Binding->m_GamepadBindings[0];
    EXPECT_EQ(dmHashString64("Split Xbox stick"), pad->m_DeviceNameHash);
    EXPECT_EQ(1.0f, dmInput::GetValue(pad, dmHashString64("a")));
    EXPECT_EQ(0.0f, dmInput::GetValue(pad, dmHashString64("b")));
    EXPECT_EQ(0.0f, dmInput::GetValue(pad, dmHashString64("rt")));
    state.bLeftTrigger = 255;
    Update();
    EXPECT_EQ(1.0f, dmInput::GetValue(pad, dmHashString64("rx")));
    EXPECT_EQ(0.0f, dmInput::GetValue(pad, dmHashString64("rt")));
    state.bLeftTrigger = 0;
    state.bRightTrigger = 255;
    Update();
    EXPECT_EQ(0.0f, dmInput::GetValue(pad, dmHashString64("rx")));
    EXPECT_EQ(1.0f, dmInput::GetValue(pad, dmHashString64("rt")));
}

// A retained negative half of physical Ry must not read the released XInput LT as a held Up action.
TEST_F(Win32Mapping, PhysicalStickDirectionOverride)
{
    OpenInput(TEST_REMAPS);
    dmInputDDF::GamepadTrigger triggers[] = {
        { dmInputDDF::GAMEPAD_RSTICK_UP, "up" },
        { dmInputDDF::GAMEPAD_LTRIGGER, "lt" },
    };
    Bind(triggers, DM_ARRAY_SIZE(triggers));
    g_Mock.m_XInputVendor = 0x1234;
    g_Mock.m_XInputProduct[0] = 0x567f;
    g_Mock.m_Connected[0] = true;
    DeviceChanged();
    ASSERT_GT(m_Binding->m_GamepadBindings.Size(), 0U);
    dmInput::GamepadBinding* pad = m_Binding->m_GamepadBindings[0];
    EXPECT_NE(dmHashString64("Overridden Y"), pad->m_DeviceNameHash);
    EXPECT_EQ(0.0f, dmInput::GetValue(pad, dmHashString64("up")));
    g_Mock.m_State[0].Gamepad.bLeftTrigger = 255;
    Update();
    EXPECT_EQ(1.0f, dmInput::GetValue(pad, dmHashString64("lt")));
}

// A simulated 12-button DirectInput packet must keep button 11 when a stick direction is skipped.
TEST_F(Win32Mapping, RecordedStickWithExtraButton)
{
    OpenInput(TEST_REMAPS);
    dmInputDDF::GamepadTrigger trigger = { dmInputDDF::GAMEPAD_RPAD_DOWN, "a" };
    Bind(&trigger, 1);
    g_Mock.m_DirectDeviceCount = 1;
    g_Mock.m_DirectLayout = MOCK_DIRECT_PS4;
    g_Mock.m_DirectButtonCount = 12;
    g_Mock.m_DirectProducts[0] = MAKELONG(0x0e6f, 0x0113);
    g_Mock.m_DirectPaths[0] = L"HID#VID_0E6F&PID_0113#A";
    DIJOYSTATE2& state = g_Mock.m_DirectStates[0];
    state = DIJOYSTATE2();
    state.rgdwPOV[0] = 0xffffffff;
    DeviceChanged();
    dmInput::GamepadBinding* pad = m_Binding->m_GamepadBindings[0];
    CheckSlotMapping(pad, 0x0e6f, 0x0113);
    state.rgbButtons[11] = 0x80;
    Update();
    EXPECT_EQ(1.0f, dmInput::GetValue(pad, dmHashString64("a")));
    state.rgbButtons[11] = 0;
    Update();
    EXPECT_EQ(0.0f, dmInput::GetValue(pad, dmHashString64("a")));
}

// An exact six-axis recording can swap Back with a stick click without losing its hardware match.
TEST_F(Win32Mapping, UnlistedRecordingWithSwappedClick)
{
    OpenInput(TEST_REMAPS);
    dmInputDDF::GamepadTrigger triggers[] = {
        { dmInputDDF::GAMEPAD_BACK, "back" },
        { dmInputDDF::GAMEPAD_LSTICK_CLICK, "click" },
    };
    Bind(triggers, DM_ARRAY_SIZE(triggers));
    g_Mock.m_XInputVendor = 0x1234;
    g_Mock.m_XInputProduct[0] = 0x567d;
    g_Mock.m_Connected[0] = true;
    g_Mock.m_State[0].Gamepad.wButtons = XINPUT_GAMEPAD_BACK;
    DeviceChanged();
    dmInput::GamepadBinding* pad = m_Binding->m_GamepadBindings[0];
    EXPECT_EQ(dmHashString64("Swapped click"), pad->m_DeviceNameHash);
    EXPECT_EQ(0.0f, dmInput::GetValue(pad, dmHashString64("back")));
    EXPECT_EQ(1.0f, dmInput::GetValue(pad, dmHashString64("click")));
    g_Mock.m_State[0].Gamepad.wButtons = XINPUT_GAMEPAD_LEFT_THUMB;
    Update();
    EXPECT_EQ(1.0f, dmInput::GetValue(pad, dmHashString64("back")));
    EXPECT_EQ(0.0f, dmInput::GetValue(pad, dmHashString64("click")));
}

// A GDC recording can omit every button that distinguishes the packet layouts.
TEST_F(Win32Mapping, RecordedAxesWithoutButtons)
{
    OpenInput(TEST_REMAPS);
    CheckPartialRecordedAxes(0x02e0);
}

// Older assets must also work without any button or layout information.
TEST_F(Win32Mapping, PreviousBobAxesWithoutButtons)
{
    OpenPreviousRecording();
    CheckPartialRecordedAxes(0x02e0);
}

void Win32Mapping::CheckRecordedButtons(const char* name, WORD vendor, WORD product)
{
    dmInputDDF::GamepadTrigger triggers[] = {
        { dmInputDDF::GAMEPAD_BACK, "back" },
        { dmInputDDF::GAMEPAD_START, "start" },
        { dmInputDDF::GAMEPAD_LSTICK_CLICK, "click" },
        { dmInputDDF::GAMEPAD_LSHOULDER, "lb" },
    };
    Bind(triggers, DM_ARRAY_SIZE(triggers));
    g_Mock.m_XInputVendor = vendor;
    g_Mock.m_XInputProduct[0] = product;
    g_Mock.m_Connected[0] = true;
    g_Mock.m_State[0].Gamepad.wButtons = XINPUT_GAMEPAD_BACK;
    DeviceChanged();
    dmInput::GamepadBinding* pad = m_Binding->m_GamepadBindings[0];
    EXPECT_EQ(dmHashString64(name), pad->m_DeviceNameHash);
    EXPECT_EQ(0.0f, dmInput::GetValue(pad, dmHashString64("back")));
    EXPECT_EQ(1.0f, dmInput::GetValue(pad, dmHashString64("start")));
    EXPECT_EQ(0.0f, dmInput::GetValue(pad, dmHashString64("click")));
    g_Mock.m_State[0].Gamepad.wButtons = XINPUT_GAMEPAD_START;
    Update();
    EXPECT_EQ(1.0f, dmInput::GetValue(pad, dmHashString64("back")));
    EXPECT_EQ(0.0f, dmInput::GetValue(pad, dmHashString64("start")));
    g_Mock.m_State[0].Gamepad.wButtons = XINPUT_GAMEPAD_LEFT_SHOULDER;
    Update();
    EXPECT_EQ(0.0f, dmInput::GetValue(pad, dmHashString64("start")));
    EXPECT_EQ(1.0f, dmInput::GetValue(pad, dmHashString64("lb")));
}

// Omitting the right click and shoulder in an old recording must not permute the other buttons.
TEST_F(Win32Mapping, PartialRecordedButtons)
{
    OpenInput(TEST_REMAPS);
    CheckRecordedButtons("Old Xbox recording", 0x045e, 0x02ea);
}

// Before Bob stored layout tags, a partial recording could route Back to a stick click.
TEST_F(Win32Mapping, PreviousBobPartialRecordedButtons)
{
    OpenPreviousRecording();
    CheckRecordedButtons("Old Xbox recording", 0x045e, 0x02ea);
}

void Win32Mapping::CheckUnlistedRecordings()
{
    struct Recording
    {
        WORD        m_Product;
        const char* m_Name;
    };
    const Recording recordings[] = {
        { 0x567b, "Unlisted recording" },
        { 0x5680, "Unlisted without LX" },
        { 0x5681, "Unlisted without LY" },
        { 0x5682, "Unlisted without left stick" },
    };
    for (unsigned i = 0; i < DM_ARRAY_SIZE(recordings); ++i)
    {
        CheckRecordedButtons(recordings[i].m_Name, 0x1234, recordings[i].m_Product);
        g_Mock.m_Connected[0] = false;
        DeviceChanged();
    }
}

// Rebuilding an unlisted recording must keep its Back/Start swap with either or both left axes skipped.
TEST_F(Win32Mapping, UnlistedRecordedButtons)
{
    OpenInput(TEST_REMAPS);
    CheckUnlistedRecordings();
}

// The same hardware mappings already worked when compiled without a layout tag.
TEST_F(Win32Mapping, PreviousBobUnlistedRecordedButtons)
{
    OpenPreviousRecording();
    CheckUnlistedRecordings();
}

void Win32Mapping::CheckDirectInputRecordedButtons()
{
    dmInputDDF::GamepadTrigger triggers[] = {
        { dmInputDDF::GAMEPAD_START, "start" },
        { dmInputDDF::GAMEPAD_BACK, "back" },
        { dmInputDDF::GAMEPAD_LSTICK_CLICK, "click" },
        { dmInputDDF::GAMEPAD_LSHOULDER, "lb" },
        { dmInputDDF::GAMEPAD_LTRIGGER, "lt" },
        { dmInputDDF::GAMEPAD_RTRIGGER, "rt" },
        { dmInputDDF::GAMEPAD_RAW, "raw" },
    };
    Bind(triggers, DM_ARRAY_SIZE(triggers));
    g_Mock.m_DirectLayout = MOCK_DIRECT_XBOX;
    g_Mock.m_DirectProducts[0] = MAKELONG(0x045e, 0x02ea);
    g_Mock.m_DirectDeviceCount = 1;
    g_Mock.m_DirectButtonCount = 10;
    DIJOYSTATE2& state = g_Mock.m_DirectStates[0];
    state = DIJOYSTATE2();
    state.rgdwPOV[0] = 0xffffffff;
    DeviceChanged();
    ASSERT_GT(m_Binding->m_GamepadBindings.Size(), 0U);
    dmInput::GamepadBinding* pad = m_Binding->m_GamepadBindings[0];
    CheckSlotMapping(pad, 0x045e, 0x02ea);

    // The recording swaps Back and Start. The raw sample keeps the original button and Z.
    const unsigned buttons[] = { 6, 7, 8, 4 };
    for (unsigned i = 0; i < DM_ARRAY_SIZE(buttons); ++i)
    {
        state.rgbButtons[buttons[i]] = 0x80;
        state.lZ = i == 0 ? 32767 : -32768;
        Update();
        for (unsigned j = 0; j < DM_ARRAY_SIZE(buttons); ++j)
        {
            EXPECT_EQ(i == j ? 1.0f : 0.0f, dmInput::GetValue(pad, dmHashString64(triggers[j].m_Action)));
        }

        EXPECT_EQ(i == 0 ? 1.0f : 0.0f, dmInput::GetValue(pad, dmHashString64("lt")));
        EXPECT_EQ(i == 0 ? 0.0f : 1.0f, dmInput::GetValue(pad, dmHashString64("rt")));
        const dmInput::Action* raw = pad->m_Actions.Get(dmHashString64("raw"));
        ASSERT_TRUE(raw && raw->m_HasGamepadPacket);
        EXPECT_EQ(1U << buttons[i], raw->m_GamepadPacket.m_Buttons[0]);
        EXPECT_EQ(i == 0 ? 1.0f : -1.0f, raw->m_GamepadPacket.m_Axis[2]);
        state.rgbButtons[buttons[i]] = 0;
    }
}

// A five-axis DirectInput packet can require both independent SDL triggers and recorded HID button order.
TEST_F(Win32Mapping, DirectInputRecordedButtons)
{
    OpenInput(TEST_REMAPS);
    CheckDirectInputRecordedButtons();
}

// DirectInput must reproduce the same recorded button order when the layout tag is absent.
TEST_F(Win32Mapping, PreviousBobDirectInputRecordedButtons)
{
    OpenPreviousRecording();
    CheckDirectInputRecordedButtons();
}

void Win32Mapping::CheckSharedZDeadZone(WORD product, dmInputDDF::Gamepad direction)
{
    OpenInput(TEST_REMAPS);
    dmInputDDF::GamepadTrigger triggers[] = {
        { direction, "moved" },
        { dmInputDDF::GAMEPAD_LSTICK_RIGHT, "x" },
        { dmInputDDF::GAMEPAD_RSTICK_RIGHT, "rx" },
        { dmInputDDF::GAMEPAD_LTRIGGER, "lt" },
        { dmInputDDF::GAMEPAD_RTRIGGER, "rt" },
    };
    Bind(triggers, DM_ARRAY_SIZE(triggers));
    g_Mock.m_DirectLayout = MOCK_DIRECT_XBOX;
    g_Mock.m_DirectProducts[0] = MAKELONG(0x045e, product);
    g_Mock.m_DirectDeviceCount = 1;
    DIJOYSTATE2& state = g_Mock.m_DirectStates[0];
    state = DIJOYSTATE2();
    state.lX = state.lRx = 3000;
    state.lY = direction == dmInputDDF::GAMEPAD_LSTICK_DOWN ? 3000 : -3001;
    state.lZ = 4096;
    DeviceChanged();
    ASSERT_GT(m_Binding->m_GamepadBindings.Size(), 0U);
    dmInput::GamepadBinding* pad = m_Binding->m_GamepadBindings[0];
    CheckSlotMapping(pad, 0x045e, product);

    // Both sticks drift inside the dead zone. Neither half of Z belongs to a stick.
    const float travel = 4096.5f / 32767.5f;
    EXPECT_EQ(travel, dmInput::GetValue(pad, dmHashString64("moved")));
    EXPECT_EQ(0.0f, dmInput::GetValue(pad, dmHashString64("lt")));
    EXPECT_EQ(0.0f, dmInput::GetValue(pad, dmHashString64("rt")));
    EXPECT_EQ(0.0f, dmInput::GetValue(pad, dmHashString64("x")));
    EXPECT_EQ(0.0f, dmInput::GetValue(pad, dmHashString64("rx")));
    state.lZ = -4097;
    Update();
    EXPECT_EQ(0.0f, dmInput::GetValue(pad, dmHashString64("moved")));
    EXPECT_EQ(travel, dmInput::GetValue(pad, dmHashString64("rt")));

    // Moving either physical stick outside its radius must leave RT unchanged.
    state.lX = state.lRy = 32767;
    Update();
    EXPECT_EQ(3000.5f / 32767.5f, dmInput::GetValue(pad, dmHashString64("lt")));
    EXPECT_EQ(3000.5f / 32767.5f, dmInput::GetValue(pad, dmHashString64("rx")));
    EXPECT_EQ(travel, dmInput::GetValue(pad, dmHashString64("rt")));
}

// Skipping Up and moving the positive half of Z to Down must preserve the untouched right trigger.
TEST_F(Win32Mapping, DirectInputSharedZSkippedDirection)
{
    CheckSharedZDeadZone(0x0719, dmInputDDF::GAMEPAD_LSTICK_DOWN);
}

// Swapping Up and LT must keep the physical left stick together for drift filtering.
TEST_F(Win32Mapping, DirectInputSharedZSwappedDirection)
{
    CheckSharedZDeadZone(0x071a, dmInputDDF::GAMEPAD_LSTICK_UP);
}

// Binding both RX directions separately must preserve the same stick pairs and trigger travel.
TEST_F(Win32Mapping, DirectInputSharedZSplitStick)
{
    CheckSharedZDeadZone(0x071b, dmInputDDF::GAMEPAD_LSTICK_UP);
}

// Skipping the left half of RX must leave the right half paired with RY for drift filtering.
TEST_F(Win32Mapping, DirectInputSharedZPartialStick)
{
    CheckSharedZDeadZone(0x071c, dmInputDDF::GAMEPAD_LSTICK_UP);
}

void Win32Mapping::CheckAlternateButtons(WORD product, unsigned left_shoulder)
{
    OpenInput(TEST_REMAPS);
    dmInputDDF::GamepadTrigger triggers[] = {
        { dmInputDDF::GAMEPAD_RPAD_UP, "y" },
        { dmInputDDF::GAMEPAD_BACK, "back" },
        { dmInputDDF::GAMEPAD_START, "start" },
        { dmInputDDF::GAMEPAD_RAW, "raw" },
    };
    Bind(triggers, DM_ARRAY_SIZE(triggers));
    g_Mock.m_DirectLayout = MOCK_DIRECT_XBOX;
    g_Mock.m_DirectDeviceCount = 1;
    g_Mock.m_DirectButtonCount = 12;
    g_Mock.m_DirectProducts[0] = MAKELONG(0x045e, product);
    DIJOYSTATE2& state = g_Mock.m_DirectStates[0];
    state = DIJOYSTATE2();
    state.rgdwPOV[0] = 0xffffffff;
    DeviceChanged();
    ASSERT_GT(m_Binding->m_GamepadBindings.Size(), 0U);
    dmInput::GamepadBinding* pad = m_Binding->m_GamepadBindings[0];
    CheckSlotMapping(pad, 0x045e, product);

    // LB drives Y, Back and Start trade places, and button 4 is unrelated.
    const unsigned buttons[] = { left_shoulder, 6, 7, 4 };
    for (unsigned i = 0; i < DM_ARRAY_SIZE(buttons); ++i)
    {
        state.rgbButtons[buttons[i]] = 0x80;
        Update();
        for (unsigned j = 0; j < DM_ARRAY_SIZE(triggers) - 1; ++j)
        {
            EXPECT_EQ(i == j ? 1.0f : 0.0f, dmInput::GetValue(pad, dmHashString64(triggers[j].m_Action)));
        }

        const dmInput::Action* raw = pad->m_Actions.Get(dmHashString64("raw"));
        ASSERT_TRUE(raw && raw->m_HasGamepadPacket);
        EXPECT_EQ(1U << buttons[i], raw->m_GamepadPacket.m_Buttons[0]);
        state.rgbButtons[buttons[i]] = 0;
    }
}

// Explicit SDL indices must address the same controls on a twelve-button DirectInput device.
TEST_F(Win32Mapping, DirectInputAlternateSdlButtons)
{
    CheckAlternateButtons(0x0289, 10);
}

// HID order uses a different LB index but must preserve the same remap and the raw packet.
TEST_F(Win32Mapping, DirectInputAlternateHidButtons)
{
    CheckAlternateButtons(0x0287, 5);
}

// A five-axis joystick can use all of Z for one trigger, including the negative half of its travel.
TEST_F(Win32Mapping, DirectInputFullRangeZ)
{
    OpenInput(TEST_REMAPS);
    dmInputDDF::GamepadTrigger triggers[] = {
        { dmInputDDF::GAMEPAD_LTRIGGER, "lt" },
    };
    Bind(triggers, DM_ARRAY_SIZE(triggers));
    g_Mock.m_DirectLayout = MOCK_DIRECT_XBOX;
    g_Mock.m_DirectProducts[0] = MAKELONG(0x1234, 0x5678);
    g_Mock.m_DirectDeviceCount = 1;
    DeviceChanged();
    ASSERT_GT(m_Binding->m_GamepadBindings.Size(), 0U);
    dmInput::GamepadBinding* pad = m_Binding->m_GamepadBindings[0];
    CheckSlotMapping(pad, 0x1234, 0x5678);
    const LONG samples[] = { -32768, -16384, 0, 16384, 32767 };
    for (unsigned i = 0; i < DM_ARRAY_SIZE(samples); ++i)
    {
        g_Mock.m_DirectStates[0].lZ = samples[i];
        Update();
        EXPECT_NEAR(i * 0.25f, dmInput::GetValue(pad, dmHashString64("lt")), 1.0f / 65535.0f);
    }
}

// Full-range triggers assigned to either stick direction must keep their travel without disabling stick drift filtering.
TEST_F(Win32Mapping, DirectInputStickTriggerDeadZone)
{
    OpenInput(TEST_REMAPS);
    dmInputDDF::GamepadTrigger triggers[] = {
        { dmInputDDF::GAMEPAD_LSTICK_RIGHT, "right" },
        { dmInputDDF::GAMEPAD_LSTICK_UP, "up" },
        { dmInputDDF::GAMEPAD_RSTICK_DOWN, "down" },
        { dmInputDDF::GAMEPAD_LTRIGGER, "lt" },
    };
    Bind(triggers, DM_ARRAY_SIZE(triggers));
    g_Mock.m_DirectLayout = MOCK_DIRECT_PS5;
    g_Mock.m_DirectDeviceCount = 1;
    DIJOYSTATE2& state = g_Mock.m_DirectStates[0];
    state = DIJOYSTATE2();
    state.lX = 3000;
    state.lRx = state.lRy = -32768;
    DeviceChanged();
    ASSERT_GT(m_Binding->m_GamepadBindings.Size(), 0U);
    dmInput::GamepadBinding* pad = m_Binding->m_GamepadBindings[0];
    CheckSlotMapping(pad, 0x054c, 0x0ce6);
    EXPECT_EQ(0.0f, dmInput::GetValue(pad, dmHashString64("right")));
    EXPECT_EQ(0.0f, dmInput::GetValue(pad, dmHashString64("up")));
    EXPECT_EQ(0.0f, dmInput::GetValue(pad, dmHashString64("down")));

    state.lRx = -4096;
    state.lRy = 4096;
    Update();
    EXPECT_NEAR(0.4375f, dmInput::GetValue(pad, dmHashString64("up")), 1.0f / 65535.0f);
    EXPECT_NEAR(0.5625f, dmInput::GetValue(pad, dmHashString64("down")), 1.0f / 65535.0f);
    EXPECT_EQ(0.0f, dmInput::GetValue(pad, dmHashString64("right")));

    // The remaining down binding identifies the physical Y axis for the radial dead zone.
    state.lY = -32768;
    Update();
    EXPECT_EQ(3000.5f / 32767.5f, dmInput::GetValue(pad, dmHashString64("right")));
    EXPECT_EQ(1.0f, dmInput::GetValue(pad, dmHashString64("lt")));
}

// A twelve-button Xbox pad must retain analog Z travel after swapping Y and LT in a normalized row.
TEST_F(Win32Mapping, DirectInputRemappedTrigger)
{
    OpenInput(TEST_REMAPS);
    dmInputDDF::GamepadTrigger triggers[] = {
        { dmInputDDF::GAMEPAD_RPAD_UP, "y" },
        { dmInputDDF::GAMEPAD_LTRIGGER, "lt" },
    };
    Bind(triggers, DM_ARRAY_SIZE(triggers));
    g_Mock.m_DirectDeviceCount = 1;
    g_Mock.m_DirectLayout = MOCK_DIRECT_XBOX;
    g_Mock.m_DirectButtonCount = 12;
    g_Mock.m_DirectProducts[0] = MAKELONG(0x045e, 0x0202);
    g_Mock.m_DirectPaths[0] = L"HID#VID_045E&PID_0202#A";
    DIJOYSTATE2& state = g_Mock.m_DirectStates[0];
    state = DIJOYSTATE2();
    state.rgdwPOV[0] = 0xffffffff;
    DeviceChanged();
    ASSERT_GT(m_Binding->m_GamepadBindings.Size(), 0U);
    dmInput::GamepadBinding* pad = m_Binding->m_GamepadBindings[0];
    CheckSlotMapping(pad, 0x045e, 0x0202);
    EXPECT_EQ(0.0f, dmInput::GetValue(pad, dmHashString64("y")));
    state.lZ = 16384;
    Update();
    EXPECT_NEAR(0.5f, dmInput::GetValue(pad, dmHashString64("y")), 2.0f / 65535.0f);
    state.lZ = 32767;
    Update();
    EXPECT_EQ(1.0f, dmInput::GetValue(pad, dmHashString64("y")));
    EXPECT_EQ(0.0f, dmInput::GetValue(pad, dmHashString64("lt")));
    state.lZ = 0;
    state.rgbButtons[10] = 0x80;
    Update();
    EXPECT_EQ(0.0f, dmInput::GetValue(pad, dmHashString64("y")));
    state.rgbButtons[10] = 0;
    state.rgbButtons[3] = 0x80;
    Update();
    EXPECT_EQ(1.0f, dmInput::GetValue(pad, dmHashString64("lt")));
}

// An XUSB device has ten buttons. Its appended POV directions must never become shoulders.
TEST_F(Win32BuiltinGamepads, DirectInputXboxButtonsWithHat)
{
    CheckDirectXboxButtons(10);
}

// Legacy Xbox rows use button indices for the triggers. Both analog axes must work independently of Start and the shoulders.
TEST_F(Win32BuiltinGamepads, XboxTriggers)
{
    BindXboxAxes();
    const WORD products[] = { 0x0202, 0x0287, 0x0289 };
    const dmhash_t left = dmHashString64("left");
    const dmhash_t right = dmHashString64("right");
    for (unsigned i = 0; i < DM_ARRAY_SIZE(products); ++i)
    {
        g_Mock.m_XInputProduct[0] = products[i];
        g_Mock.m_Connected[0] = true;
        g_Mock.m_State[0] = XINPUT_STATE();
        DeviceChanged();
        ASSERT_GT(m_Binding->m_GamepadBindings.Size(), 0U);
        dmInput::GamepadBinding* pad = m_Binding->m_GamepadBindings[0];
        CheckSlotMapping(pad, 0x045e, products[i]);

        XINPUT_GAMEPAD& state = g_Mock.m_State[0].Gamepad;
        state.bLeftTrigger = 255;
        Update();
        EXPECT_EQ(1.0f, dmInput::GetValue(pad, left));
        EXPECT_EQ(0.0f, dmInput::GetValue(pad, right));
        state.bRightTrigger = 255;
        Update();
        EXPECT_EQ(1.0f, dmInput::GetValue(pad, left));
        EXPECT_EQ(1.0f, dmInput::GetValue(pad, right));

        state.bLeftTrigger = 0;
        Update();
        EXPECT_EQ(0.0f, dmInput::GetValue(pad, left));
        EXPECT_EQ(1.0f, dmInput::GetValue(pad, right));

        state.bRightTrigger = 0;
        state.wButtons = XINPUT_GAMEPAD_START | XINPUT_GAMEPAD_BACK | XINPUT_GAMEPAD_LEFT_SHOULDER | XINPUT_GAMEPAD_RIGHT_SHOULDER;
        Update();
        EXPECT_EQ(0.0f, dmInput::GetValue(pad, left));
        EXPECT_EQ(0.0f, dmInput::GetValue(pad, right));
    }
}

void Win32BuiltinGamepads::CheckPlayStationSwitch(MockDirectLayout layout, bool between_polls)
{
    dmInputDDF::GamepadTrigger triggers[] = {
        { dmInputDDF::GAMEPAD_RPAD_DOWN, "down" },
        { dmInputDDF::GAMEPAD_BACK, "back" },
    };
    Bind(triggers, DM_ARRAY_SIZE(triggers));
    const dmhash_t down = dmHashString64("down");
    const dmhash_t back = dmHashString64("back");
    g_Mock.m_XInputProduct[0] = 0x0b13;
    g_Mock.m_Connected[0] = true;
    g_Mock.m_State[0].Gamepad.wButtons = XINPUT_GAMEPAD_A;
    DeviceChanged();
    ASSERT_GT(m_Binding->m_GamepadBindings.Size(), 0U);
    dmInput::GamepadBinding* pad = m_Binding->m_GamepadBindings[0];
    CheckSlotMapping(pad, 0x045e, 0x0b13);
    ASSERT_TRUE(dmInput::Pressed(pad, down));
    EXPECT_EQ(0.0f, dmInput::GetValue(pad, back));

    g_Mock.m_Connected[0] = false;
    if (!between_polls)
    {
        DeviceChanged();
        ASSERT_FALSE(pad->m_Connected);
    }

    g_Mock.m_DirectDeviceCount = 1;
    g_Mock.m_DirectLayout = layout;
    const bool ps4 = layout == MOCK_DIRECT_PS4;
    g_Mock.m_DirectPaths[0] = ps4 ? L"HID#VID_054C&PID_05C4#A" : L"HID#VID_054C&PID_0CE6#A";
    g_Mock.m_DirectButtonCount = ps4 ? 14 : 15;
    DIJOYSTATE2& state = g_Mock.m_DirectStates[0];
    state = DIJOYSTATE2();
    state.rgdwPOV[0] = 0xffffffff;
    state.lRx = state.lRy = -32768;
    state.rgbButtons[1] = 0x80; // Cross
    DeviceChanged();
    CheckSlotMapping(pad, 0x054c, ps4 ? 0x05c4 : 0x0ce6);
    ASSERT_TRUE(dmInput::Pressed(pad, down));
    EXPECT_EQ(0.0f, dmInput::GetValue(pad, back));

    state.rgbButtons[1] = 0;
    state.rgbButtons[8] = 0x80; // Share / Create
    Update();
    EXPECT_TRUE(dmInput::Released(pad, down));
    EXPECT_TRUE(dmInput::Pressed(pad, back));

    g_Mock.m_DirectRead = DIERR_INPUTLOST;
    g_Mock.m_DirectStatus = DI_NOTATTACHED;
    g_Mock.m_DirectDeviceCount = 0;
    if (!between_polls)
    {
        DeviceChanged();
        ASSERT_FALSE(pad->m_Connected);
    }

    g_Mock.m_Connected[0] = true; // Xbox A is still held.
    DeviceChanged();
    CheckSlotMapping(pad, 0x045e, 0x0b13);
    EXPECT_TRUE(dmInput::Pressed(pad, down));
    EXPECT_EQ(0.0f, dmInput::GetValue(pad, back));
    g_Mock.m_State[0].Gamepad.wButtons = XINPUT_GAMEPAD_BACK;
    Update();
    EXPECT_TRUE(dmInput::Released(pad, down));
    EXPECT_TRUE(dmInput::Pressed(pad, back));
}

// Reusing slot 0 must switch between Xbox A/Back and PS5 Cross/Create without keeping the old layout (#12131).
TEST_F(Win32BuiltinGamepads, XboxToPlayStationAndBack)
{
    CheckPlayStationSwitch(MOCK_DIRECT_PS5, false);
}

// Replace the Xbox with a PS4 between polls. Cross must still trigger RPAD_DOWN and Share must trigger Back (#12131).
TEST_F(Win32BuiltinGamepads, XboxToPS4BetweenPolls)
{
    CheckPlayStationSwitch(MOCK_DIRECT_PS4, true);
}

// The original F310 row must work with both the hardware and Raw Input identities.
TEST_F(Win32Mapping, OriginalRow)
{
    CheckMapping("Logitech F310", 0, false);
}

void Win32Mapping::CheckSparseF310Buttons(bool recorded, bool swapped)
{
    const dmInputDDF::Gamepad controls[] = {
        dmInputDDF::GAMEPAD_LSHOULDER, dmInputDDF::GAMEPAD_RSHOULDER, dmInputDDF::GAMEPAD_BACK,
        dmInputDDF::GAMEPAD_START, dmInputDDF::GAMEPAD_LSTICK_CLICK, dmInputDDF::GAMEPAD_RSTICK_CLICK,
    };
    dmInputDDF::GamepadMapEntry entries[DM_ARRAY_SIZE(controls)] = {};
    for (unsigned i = 0; i < DM_ARRAY_SIZE(controls); ++i)
    {
        entries[i].m_Input = controls[i];
        entries[i].m_Type = dmInputDDF::GAMEPAD_TYPE_BUTTON;
        entries[i].m_Index = 4 + i;
    }

    dmInputDDF::GamepadMapRuntime row = {};
    row.m_Device = "Partial F310";
    row.m_RawMapping = "030000006d0400001dc2000000000000,Partial F310,back:b6,start:b7,leftshoulder:b4,rightshoulder:b5,leftstick:b8,rightstick:b9,platform:Windows,";

    if (recorded)
    {
        row.m_Layout = dmInputDDF::GAMEPAD_LAYOUT_HID;
        row.m_RawMapping = "030000006d0400001dc2000000000000,Partial F310,back:b6,start:b7,leftshoulder:b4,rightshoulder:b5,leftstick:b8,rightstick:b9,defold:hid,platform:Windows,";
    }

    if (swapped)
    {
        row.m_RawMapping = "030000006d0400001dc2000000000000,Partial F310,back:b4,start:b5,leftshoulder:b6,rightshoulder:b7,leftstick:b8,rightstick:b9,platform:Windows,";
        entries[0].m_Index = 6;
        entries[1].m_Index = 7;
        entries[2].m_Index = 4;
        entries[3].m_Index = 5;
    }

    OpenMapping(row, entries, DM_ARRAY_SIZE(entries));
    CheckSparseButtonFallback(row.m_Device, 0x046d, 0xc21d);
}

void Win32Mapping::CheckSparseButtonFallback(const char* name, WORD vendor, WORD product)
{
    dmInputDDF::GamepadTrigger triggers[] = {
        { dmInputDDF::GAMEPAD_BACK, "back" },
        { dmInputDDF::GAMEPAD_LSHOULDER, "shoulder" },
        { dmInputDDF::GAMEPAD_LSTICK_CLICK, "stick" },
        { dmInputDDF::GAMEPAD_RSHOULDER, "rb" },
        { dmInputDDF::GAMEPAD_RSTICK_CLICK, "rs" },
    };
    Bind(triggers, DM_ARRAY_SIZE(triggers));
    g_Mock.m_XInputVendor = vendor;
    g_Mock.m_XInputProduct[0] = product;

    // An exact hardware GUID still selects the same row.
    g_Mock.m_Connected[0] = true;
    g_Mock.m_State[0].Gamepad.wButtons = XINPUT_GAMEPAD_BACK;
    DeviceChanged();
    EXPECT_EQ(dmHashString64(name), m_Binding->m_GamepadBindings[0]->m_DeviceNameHash);
    g_Mock.m_Connected[0] = false;
    DeviceChanged();

    g_Mock.m_RawIdentityAvailableAt = 1;
    g_Mock.m_Connected[0] = true;
    DeviceChanged();
    dmInput::GamepadBinding* pad = m_Binding->m_GamepadBindings[0];
    EXPECT_NE(dmHashString64(name), pad->m_DeviceNameHash);
    EXPECT_EQ(1.0f, dmInput::GetValue(pad, dmHashString64("back")));
    EXPECT_EQ(0.0f, dmInput::GetValue(pad, dmHashString64("shoulder")));
    g_Mock.m_State[0].Gamepad.wButtons = XINPUT_GAMEPAD_LEFT_SHOULDER;
    Update();
    EXPECT_EQ(1.0f, dmInput::GetValue(pad, dmHashString64("shoulder")));
    EXPECT_EQ(0.0f, dmInput::GetValue(pad, dmHashString64("stick")));
    g_Mock.m_State[0].Gamepad.wButtons = XINPUT_GAMEPAD_LEFT_THUMB;
    Update();
    EXPECT_EQ(1.0f, dmInput::GetValue(pad, dmHashString64("stick")));
    EXPECT_EQ(0.0f, dmInput::GetValue(pad, dmHashString64("shoulder")));
    g_Mock.m_State[0].Gamepad.wButtons = XINPUT_GAMEPAD_RIGHT_THUMB;
    Update();
    EXPECT_EQ(1.0f, dmInput::GetValue(pad, dmHashString64("rs")));
    EXPECT_EQ(0.0f, dmInput::GetValue(pad, dmHashString64("rb")));
}

// A button-only SDL row does not establish a packet layout for a less specific hardware GUID.
TEST_F(Win32Mapping, SparseButtonFallback)
{
    CheckSparseF310Buttons(false, false);
}

// gdc also records DirectInput devices. The marker alone does not establish XInput button order.
TEST_F(Win32Mapping, SparseRecordedButtonFallback)
{
    CheckSparseF310Buttons(true, false);
}

// Swapping menu and shoulder controls leaves one HID-looking pair in a previous Bob asset.
TEST_F(Win32Mapping, ConflictingButtonFallback)
{
    CheckSparseF310Buttons(false, true);
}

// Bob must also reject the contradictory fallback when the GUID has no reference profile.
TEST_F(Win32Mapping, UnlistedConflictingButtonFallback)
{
    OpenInput(TEST_REMAPS);
    CheckSparseButtonFallback("Unlisted buttons", 0x1234, 0x567c);
}

void Win32Mapping::CheckSparseAxisFallback(bool recorded)
{
    dmInputDDF::GamepadMapEntry entry = {};
    entry.m_Input = dmInputDDF::GAMEPAD_RSTICK_RIGHT;
    entry.m_Type = dmInputDDF::GAMEPAD_TYPE_AXIS;
    entry.m_Index = 3;
    dmInputDDF::GamepadMapRuntime row = {};
    row.m_Device = "Partial Xbox";
    row.m_RawMapping = "030000005e0400008e02000000000000,Partial Xbox,rightx:a3,platform:Windows,";
    if (recorded)
    {
        row.m_Layout = dmInputDDF::GAMEPAD_LAYOUT_HID;
        row.m_RawMapping = "030000005e0400008e02000000000000,Partial Xbox,rightx:a3,defold:hid,platform:Windows,";
    }

    OpenMapping(row, &entry, 1);
    BindXboxAxes();
    g_Mock.m_XInputProduct[0] = 0x028e;
    g_Mock.m_RawIdentityAvailableAt = 1;
    g_Mock.m_Connected[0] = true;
    g_Mock.m_State[0].Gamepad.sThumbRY = -32768;
    DeviceChanged();
    dmInput::GamepadBinding* pad = m_Binding->m_GamepadBindings[0];
    EXPECT_NE(dmHashString64(row.m_Device), pad->m_DeviceNameHash);
    EXPECT_FALSE(dmInput::Pressed(pad, dmHashString64("rx")));
    EXPECT_EQ(1.0f, dmInput::GetValue(pad, dmHashString64("ry")));
}

// Axis 3 alone can mean DirectInput RX or XInput RY. A hardware fallback must keep vertical motion vertical.
TEST_F(Win32Mapping, SparseAxisFallback)
{
    CheckSparseAxisFallback(false);
}

// A gdc marker identifies a physical recording, but cannot distinguish the two drivers' axis 3.
TEST_F(Win32Mapping, SparseRecordedAxisFallback)
{
    CheckSparseAxisFallback(true);
}

// Both drivers put the left stick on axes 0 and 1. Recording it must not discard a custom button swap.
TEST_F(Win32Mapping, RecordedLeftStickFallback)
{
    dmInputDDF::GamepadMapEntry entries[4] = {};
    entries[0].m_Input = dmInputDDF::GAMEPAD_START;
    entries[0].m_Type = dmInputDDF::GAMEPAD_TYPE_BUTTON;
    entries[0].m_Index = 4;
    entries[1].m_Input = dmInputDDF::GAMEPAD_BACK;
    entries[1].m_Type = dmInputDDF::GAMEPAD_TYPE_BUTTON;
    entries[1].m_Index = 5;
    entries[2].m_Input = dmInputDDF::GAMEPAD_LSTICK_RIGHT;
    entries[2].m_Type = dmInputDDF::GAMEPAD_TYPE_AXIS;
    entries[3].m_Input = dmInputDDF::GAMEPAD_LSTICK_DOWN;
    entries[3].m_Type = dmInputDDF::GAMEPAD_TYPE_AXIS;
    entries[3].m_Index = 1;

    dmInputDDF::GamepadMapRuntime row = {};
    row.m_Device = "Recorded Xbox";
    row.m_Layout = dmInputDDF::GAMEPAD_LAYOUT_HID;
    row.m_RawMapping = "030000005e040000130b000000000000,Recorded Xbox,back:b5,start:b4,leftx:a0,lefty:a1,defold:hid,platform:Windows,";
    OpenMapping(row, entries, DM_ARRAY_SIZE(entries));
    dmInputDDF::GamepadTrigger triggers[] = {
        { dmInputDDF::GAMEPAD_BACK, "back" },
        { dmInputDDF::GAMEPAD_START, "start" },
        { dmInputDDF::GAMEPAD_LSTICK_RIGHT, "right" },
    };
    Bind(triggers, DM_ARRAY_SIZE(triggers));
    g_Mock.m_XInputProduct[0] = 0x0b13;
    g_Mock.m_RawIdentityAvailableAt = 1;
    g_Mock.m_Connected[0] = true;
    g_Mock.m_State[0].Gamepad.wButtons = XINPUT_GAMEPAD_BACK;
    g_Mock.m_State[0].Gamepad.sThumbLX = 32767;
    DeviceChanged();
    dmInput::GamepadBinding* pad = m_Binding->m_GamepadBindings[0];
    EXPECT_EQ(dmHashString64(row.m_Device), pad->m_DeviceNameHash);
    EXPECT_EQ(1.0f, dmInput::GetValue(pad, dmHashString64("start")));
    EXPECT_EQ(0.0f, dmInput::GetValue(pad, dmHashString64("back")));
    EXPECT_EQ(1.0f, dmInput::GetValue(pad, dmHashString64("right")));
}

// Swapping just the two stick clicks establishes HID button order in both old and tagged recordings.
TEST_F(Win32Mapping, RecordedStickClickFallback)
{
    dmInputDDF::GamepadMapEntry entries[2] = {};
    entries[0].m_Input = dmInputDDF::GAMEPAD_LSTICK_CLICK;
    entries[0].m_Type = dmInputDDF::GAMEPAD_TYPE_BUTTON;
    entries[0].m_Index = 7;
    entries[1].m_Input = dmInputDDF::GAMEPAD_RSTICK_CLICK;
    entries[1].m_Type = dmInputDDF::GAMEPAD_TYPE_BUTTON;
    entries[1].m_Index = 6;
    dmInputDDF::GamepadMapRuntime rows[2] = {};
    rows[0].m_Device = "Old Xbox";
    rows[0].m_RawMapping = "030000005e0400008e02000000000000,Old Xbox,leftstick:b7,rightstick:b6,platform:Windows,";
    rows[0].m_Map.m_Data = entries;
    rows[0].m_Map.m_Count = DM_ARRAY_SIZE(entries);
    rows[1] = rows[0];
    rows[1].m_Device = "Recorded Xbox";
    rows[1].m_RawMapping = "030000005e040000130b000000000000,Recorded Xbox,leftstick:b7,rightstick:b6,defold:hid,platform:Windows,";
    rows[1].m_Layout = dmInputDDF::GAMEPAD_LAYOUT_HID;
    dmInputDDF::GamepadMapsRuntime maps = {};
    maps.m_Mappings.m_Data = rows;
    maps.m_Mappings.m_Count = DM_ARRAY_SIZE(rows);
    OpenInput(&maps);
    dmInputDDF::GamepadTrigger triggers[] = {
        { dmInputDDF::GAMEPAD_LSTICK_CLICK, "left" },
        { dmInputDDF::GAMEPAD_RSTICK_CLICK, "right" },
    };
    Bind(triggers, DM_ARRAY_SIZE(triggers));
    g_Mock.m_RawIdentityAvailableAt = 1;
    g_Mock.m_State[0].Gamepad.wButtons = XINPUT_GAMEPAD_LEFT_THUMB;
    const WORD products[] = { 0x028e, 0x0b13 };
    for (unsigned i = 0; i < DM_ARRAY_SIZE(products); ++i)
    {
        g_Mock.m_XInputProduct[0] = products[i];
        g_Mock.m_Connected[0] = true;
        DeviceChanged();
        dmInput::GamepadBinding* pad = m_Binding->m_GamepadBindings[0];
        EXPECT_EQ(dmHashString64(rows[i].m_Device), pad->m_DeviceNameHash);
        EXPECT_EQ(0.0f, dmInput::GetValue(pad, dmHashString64("left")));
        EXPECT_EQ(1.0f, dmInput::GetValue(pad, dmHashString64("right")));
        g_Mock.m_Connected[0] = false;
        DeviceChanged();
    }
}

// An old recording with both right-stick axes can establish the packet order and deliberately swap X and Y.
TEST_F(Win32Mapping, RecordedRightStickFallback)
{
    dmInputDDF::GamepadMapEntry entries[2] = {};
    entries[0].m_Input = dmInputDDF::GAMEPAD_RSTICK_RIGHT;
    entries[0].m_Type = dmInputDDF::GAMEPAD_TYPE_AXIS;
    entries[0].m_Index = 3;
    entries[1].m_Input = dmInputDDF::GAMEPAD_RSTICK_DOWN;
    entries[1].m_Type = dmInputDDF::GAMEPAD_TYPE_AXIS;
    entries[1].m_Index = 2;
    dmInputDDF::GamepadMapRuntime row = {};
    row.m_Device = "Old Xbox";
    row.m_RawMapping = "030000005e040000130b000000000000,Old Xbox,rightx:a3,righty:a2,platform:Windows,";
    OpenMapping(row, entries, DM_ARRAY_SIZE(entries));
    BindXboxAxes();
    g_Mock.m_XInputProduct[0] = 0x0b13;
    g_Mock.m_RawIdentityAvailableAt = 1;
    g_Mock.m_Connected[0] = true;
    g_Mock.m_State[0].Gamepad.sThumbRY = -32768;
    DeviceChanged();
    dmInput::GamepadBinding* pad = m_Binding->m_GamepadBindings[0];
    EXPECT_EQ(dmHashString64(row.m_Device), pad->m_DeviceNameHash);
    EXPECT_EQ(1.0f, dmInput::GetValue(pad, dmHashString64("rx")));
    // The signed 16-bit range has two center samples.
    EXPECT_NEAR(0.0f, dmInput::GetValue(pad, dmHashString64("ry")), 1.0f / 65535.0f);
    g_Mock.m_State[0].Gamepad.sThumbRY = 0;
    g_Mock.m_State[0].Gamepad.sThumbRX = 32767;
    Update();
    EXPECT_NEAR(0.0f, dmInput::GetValue(pad, dmHashString64("rx")), 1.0f / 65535.0f);
    EXPECT_EQ(1.0f, dmInput::GetValue(pad, dmHashString64("ry")));
}

// Editing the name must not make SDL axis indices address a different XInput control.
TEST_F(Win32Mapping, RenamedRow)
{
    CheckMapping("Renamed", "030000006d0400001dc2000000000000,Renamed,a:b0,b:b1,back:b6,dpdown:h0.4,dpleft:h0.8,dpright:h0.2,dpup:h0.1,"
                 "leftshoulder:b4,leftstick:b8,lefttrigger:a2,leftx:a0,lefty:a1,rightshoulder:b5,rightstick:b9,righttrigger:a5,"
                 "rightx:a3,righty:a4,start:b7,x:b2,y:b3,platform:Windows,", false);
}

// Custom face buttons must survive the hardware fallback without changing the SDL axis layout.
TEST_F(Win32Mapping, SwappedButtons)
{
    CheckMapping("Swapped", "030000006d0400001dc2000000000000,Swapped,a:b1,b:b0,back:b6,dpdown:h0.4,dpleft:h0.8,dpright:h0.2,dpup:h0.1,"
                 "leftshoulder:b4,leftstick:b8,lefttrigger:a2,leftx:a0,lefty:a1,rightshoulder:b5,rightstick:b9,righttrigger:a5,"
                 "rightx:a3,righty:a4,start:b7,x:b2,y:b3,platform:Windows,", true);
}

// Bob compiles a:h0.1,dpup:b0 as independent sources. Press each physical control on its own.
TEST_F(Win32Mapping, XInputDpadSwap)
{
    dmInputDDF::GamepadMapEntry entries[2] = {};
    entries[0].m_Input = dmInputDDF::GAMEPAD_RPAD_DOWN;
    entries[0].m_Type = dmInputDDF::GAMEPAD_TYPE_HAT;
    entries[0].m_HatMask = 1;
    entries[1].m_Input = dmInputDDF::GAMEPAD_LPAD_UP;
    entries[1].m_Type = dmInputDDF::GAMEPAD_TYPE_BUTTON;
    dmInputDDF::GamepadMapRuntime row = {};
    row.m_Device = "XInput Controller";
    row.m_Layout = dmInputDDF::GAMEPAD_LAYOUT_XINPUT;
    row.m_RawMapping = "78696e70757401000000000000000000,XInput Controller,a:h0.1,dpup:b0,platform:Windows,";
    row.m_Map.m_Data = entries;
    row.m_Map.m_Count = DM_ARRAY_SIZE(entries);
    dmInputDDF::GamepadMapsRuntime maps = {};
    maps.m_Mappings.m_Data = &row;
    maps.m_Mappings.m_Count = 1;
    OpenInput(&maps);
    dmInputDDF::GamepadTrigger triggers[] = {
        { dmInputDDF::GAMEPAD_RPAD_DOWN, "a" },
        { dmInputDDF::GAMEPAD_LPAD_UP, "up" },
    };
    Bind(triggers, DM_ARRAY_SIZE(triggers));
    g_Mock.m_Connected[0] = true;
    g_Mock.m_State[0].Gamepad.wButtons = XINPUT_GAMEPAD_A;
    DeviceChanged();
    dmInput::GamepadBinding* pad = m_Binding->m_GamepadBindings[0];
    EXPECT_EQ(0.0f, dmInput::GetValue(pad, dmHashString64("a")));
    EXPECT_EQ(1.0f, dmInput::GetValue(pad, dmHashString64("up")));
    g_Mock.m_State[0].Gamepad.wButtons = XINPUT_GAMEPAD_DPAD_UP;
    Update();
    EXPECT_EQ(1.0f, dmInput::GetValue(pad, dmHashString64("a")));
    EXPECT_EQ(0.0f, dmInput::GetValue(pad, dmHashString64("up")));
}

// Swapping LT with stick up must preserve full trigger travel and filter drift on the physical stick.
TEST_F(Win32Mapping, XInputStickTriggerDeadZone)
{
    dmInputDDF::GamepadModifier_t mods[3] = {};
    mods[0].m_Mod = dmInputDDF::GAMEPAD_MODIFIER_NEGATE;
    mods[1].m_Mod = dmInputDDF::GAMEPAD_MODIFIER_CLAMP;
    mods[2].m_Mod = dmInputDDF::GAMEPAD_MODIFIER_SCALE;
    dmInputDDF::GamepadMapEntry entries[4] = {};
    entries[0].m_Input = dmInputDDF::GAMEPAD_LSTICK_RIGHT;
    entries[0].m_Type = dmInputDDF::GAMEPAD_TYPE_AXIS;
    entries[0].m_Index = dmHID::GAMEPAD_MAPPED_AXIS_LEFT_X;
    entries[0].m_Mod.m_Data = &mods[1];
    entries[0].m_Mod.m_Count = 1;
    entries[1] = entries[0];
    entries[1].m_Input = dmInputDDF::GAMEPAD_LSTICK_DOWN;
    entries[1].m_Index = dmHID::GAMEPAD_MAPPED_AXIS_LEFT_Y;
    entries[2] = entries[1];
    entries[2].m_Input = dmInputDDF::GAMEPAD_LTRIGGER;
    entries[2].m_Mod.m_Data = &mods[0];
    entries[2].m_Mod.m_Count = 2;
    entries[3] = entries[0];
    entries[3].m_Input = dmInputDDF::GAMEPAD_LSTICK_UP;
    entries[3].m_Index = dmHID::GAMEPAD_MAPPED_AXIS_LEFT_TRIGGER;
    entries[3].m_Mod.m_Data = &mods[2];
    dmInputDDF::GamepadMapRuntime row = {};
    row.m_Device = "Xbox One Controller";
    row.m_Layout = dmInputDDF::GAMEPAD_LAYOUT_XINPUT;
    row.m_RawMapping = "030000005e040000fd02000000000000,Xbox One Controller,+leftx:+a0,-lefty:a2,+lefty:+a1,lefttrigger:-a1,platform:Windows,";
    OpenMapping(row, entries, DM_ARRAY_SIZE(entries));
    dmInputDDF::GamepadTrigger triggers[] = {
        { dmInputDDF::GAMEPAD_LSTICK_RIGHT, "right" },
        { dmInputDDF::GAMEPAD_LSTICK_UP, "up" },
        { dmInputDDF::GAMEPAD_LTRIGGER, "lt" },
        { dmInputDDF::GAMEPAD_RAW, "raw" },
    };
    Bind(triggers, DM_ARRAY_SIZE(triggers));
    g_Mock.m_XInputProduct[0] = 0x02fd;
    g_Mock.m_Connected[0] = true;
    g_Mock.m_State[0].Gamepad.sThumbLX = 3000;
    DeviceChanged();

    dmInput::GamepadBinding* pad = m_Binding->m_GamepadBindings[0];
    CheckSlotMapping(pad, 0x045e, 0x02fd);
    EXPECT_EQ(0.0f, dmInput::GetValue(pad, dmHashString64("right")));
    EXPECT_EQ(0.0f, dmInput::GetValue(pad, dmHashString64("lt")));
    const dmInput::Action* raw = pad->m_Actions.Get(dmHashString64("raw"));
    ASSERT_TRUE(raw && raw->m_HasGamepadPacket);
    EXPECT_EQ(3000.5f / 32767.5f, raw->m_GamepadPacket.m_Axis[0]);

    g_Mock.m_State[0].Gamepad.bLeftTrigger = 128;
    Update();
    EXPECT_NEAR(128.0f / 255.0f, dmInput::GetValue(pad, dmHashString64("up")), 0.00001f);
    EXPECT_EQ(0.0f, dmInput::GetValue(pad, dmHashString64("right")));

    g_Mock.m_State[0].Gamepad.bLeftTrigger = 0;
    g_Mock.m_State[0].Gamepad.sThumbLY = 32767;
    Update();
    // The full Y deflection takes both stick axes outside the radial dead zone.
    EXPECT_EQ(3000.5f / 32767.5f, dmInput::GetValue(pad, dmHashString64("right")));
    EXPECT_EQ(1.0f, dmInput::GetValue(pad, dmHashString64("lt")));
    EXPECT_EQ(0.0f, dmInput::GetValue(pad, dmHashString64("up")));
}

// A Back/shoulder swap must not change the order of every other button.
TEST_F(Win32GamepadHotplug, SdlShoulderSwap)
{
    dmInputDDF::GamepadTrigger triggers[] = {
        { dmInputDDF::GAMEPAD_BACK, "back" },
        { dmInputDDF::GAMEPAD_LSHOULDER, "shoulder" },
    };
    Bind(triggers, DM_ARRAY_SIZE(triggers));
    g_Mock.m_XInputVendor = 0x046d;
    g_Mock.m_XInputProduct[0] = 0xc21a;
    g_Mock.m_Connected[0] = true;
    g_Mock.m_State[0].Gamepad.wButtons = XINPUT_GAMEPAD_BACK;
    DeviceChanged();
    dmInput::GamepadBinding* pad = m_Binding->m_GamepadBindings[0];
    EXPECT_EQ(1.0f, dmInput::GetValue(pad, dmHashString64("shoulder")));
    EXPECT_EQ(0.0f, dmInput::GetValue(pad, dmHashString64("back")));
    g_Mock.m_State[0].Gamepad.wButtons = XINPUT_GAMEPAD_LEFT_SHOULDER;
    Update();
    EXPECT_EQ(0.0f, dmInput::GetValue(pad, dmHashString64("shoulder")));
    EXPECT_EQ(1.0f, dmInput::GetValue(pad, dmHashString64("back")));
}

// An incompatible physical row must fall back to independent triggers and keep sub-dead-zone raw motion.
TEST_F(Win32GamepadHotplug, ConflictingPhysicalTriggers)
{
    BindXboxAxes();
    g_Mock.m_XInputVendor = 0x12ab;
    g_Mock.m_XInputProduct[0] = 0x0301;
    g_Mock.m_Connected[0] = true;
    g_Mock.m_State[0].Gamepad.sThumbRX = 3000;
    g_Mock.m_State[0].Gamepad.bRightTrigger = 255;
    DeviceChanged();
    dmInput::GamepadBinding* pad = m_Binding->m_GamepadBindings[0];
    const dmInput::Action* raw = pad->m_Actions.Get(dmHashString64("raw"));
    ASSERT_TRUE(raw && raw->m_HasGamepadPacket);
    EXPECT_EQ(3000.5f / 32767.5f, raw->m_GamepadPacket.m_Axis[2]);
    EXPECT_EQ(0.0f, dmInput::GetValue(pad, dmHashString64("rx")));
    EXPECT_EQ(0.0f, dmInput::GetValue(pad, dmHashString64("left")));
    EXPECT_EQ(1.0f, dmInput::GetValue(pad, dmHashString64("right")));
}

// The F310 database row uses SDL physical axes. XInput supplies separate triggers after both sticks.
TEST_F(Win32GamepadHotplug, ThirdPartyXInputLayout)
{
    dmInputDDF::GamepadTrigger triggers[] = {
        { dmInputDDF::GAMEPAD_LSHOULDER, "shoulder" },
        { dmInputDDF::GAMEPAD_LSTICK_CLICK, "stick" },
        { dmInputDDF::GAMEPAD_LTRIGGER, "left" },
        { dmInputDDF::GAMEPAD_RSTICK_RIGHT, "rx" },
        { dmInputDDF::GAMEPAD_RSTICK_DOWN, "ry" },
    };
    Bind(triggers, DM_ARRAY_SIZE(triggers));
    g_Mock.m_XInputVendor = 0x046d;
    const WORD products[] = { 0xc21d, 0xc21d, 0xc21e, 0xc21f };
    for (unsigned i = 0; i < DM_ARRAY_SIZE(products); ++i)
    {
        g_Mock.m_XInputProduct[0] = products[i];
        g_Mock.m_RawIdentityAvailableAt = i == 1 ? 1 : 0;
        g_Mock.m_Connected[0] = true;
        g_Mock.m_State[0] = XINPUT_STATE();
        DeviceChanged();
        dmInput::GamepadBinding* pad = m_Binding->m_GamepadBindings[0];
        ASSERT_TRUE(pad && pad->m_Connected);
        EXPECT_EQ(0.0f, dmInput::GetValue(pad, dmHashString64("left")));
        EXPECT_EQ(0.0f, dmInput::GetValue(pad, dmHashString64("ry")));

        g_Mock.m_State[0].Gamepad.wButtons = XINPUT_GAMEPAD_LEFT_SHOULDER;
        g_Mock.m_State[0].Gamepad.sThumbRX = 32767;
        Update();
        EXPECT_EQ(1.0f, dmInput::GetValue(pad, dmHashString64("shoulder")));
        EXPECT_EQ(0.0f, dmInput::GetValue(pad, dmHashString64("stick")));
        EXPECT_EQ(1.0f, dmInput::GetValue(pad, dmHashString64("rx")));
        EXPECT_EQ(0.0f, dmInput::GetValue(pad, dmHashString64("left")));

        g_Mock.m_State[0].Gamepad.sThumbRX = 0;
        g_Mock.m_State[0].Gamepad.bLeftTrigger = 255;
        Update();
        EXPECT_EQ(1.0f, dmInput::GetValue(pad, dmHashString64("left")));
        EXPECT_EQ(0.0f, dmInput::GetValue(pad, dmHashString64("ry")));
        g_Mock.m_Connected[0] = false;
        DeviceChanged();
    }
}

// A readable Bluetooth Raw Input device must still match a custom hardware GUID row when no specific row exists.
TEST_F(Win32GamepadHotplug, RawInputFallbackToHardwareGuid)
{
    dmInputDDF::GamepadTrigger triggers[] = {
        { dmInputDDF::GAMEPAD_BACK, "back" },
        { dmInputDDF::GAMEPAD_START, "start" },
    };
    Bind(triggers, DM_ARRAY_SIZE(triggers));
    g_Mock.m_RawIdentityAvailableAt = 1;
    g_Mock.m_XInputProduct[0] = 0x0b13;
    g_Mock.m_State[0].Gamepad.wButtons = XINPUT_GAMEPAD_BACK;
    g_Mock.m_Connected[0] = true;
    DeviceChanged();
    dmInput::GamepadBinding* pad = m_Binding->m_GamepadBindings[0];
    EXPECT_EQ(1U, g_Mock.m_RawIdentityQueries);
    EXPECT_EQ(1.0f, dmInput::GetValue(pad, dmHashString64("start")));
    EXPECT_EQ(0.0f, dmInput::GetValue(pad, dmHashString64("back")));
}

// The same hardware GUID in DirectInput mode must continue using the database's native shoulder index.
TEST_F(Win32GamepadInput, DirectInputDatabaseButtons)
{
    dmInputDDF::GamepadTrigger triggers[] = {
        { dmInputDDF::GAMEPAD_LSHOULDER, "shoulder" },
        { dmInputDDF::GAMEPAD_BACK, "back" },
    };
    Bind(triggers, DM_ARRAY_SIZE(triggers));
    g_Mock.m_DirectStates[0].rgbButtons[4] = 0x80;
    Update();
    dmInput::GamepadBinding* pad = m_Binding->m_GamepadBindings[0];
    EXPECT_EQ(1.0f, dmInput::GetValue(pad, dmHashString64("shoulder")));
    EXPECT_EQ(0.0f, dmInput::GetValue(pad, dmHashString64("back")));
}

// A late hardware ID must be visible to HID while the active mapping and held action stay unchanged.
TEST_F(Win32GamepadHotplug, LateXInputHardwareId)
{
    dmInputDDF::GamepadTrigger triggers[] = {
        { dmInputDDF::GAMEPAD_RPAD_DOWN, "button" },
        { dmInputDDF::GAMEPAD_DISCONNECTED, "disconnect" },
        { dmInputDDF::GAMEPAD_CONNECTED, "connect" },
    };
    Bind(triggers, DM_ARRAY_SIZE(triggers));
    g_Mock.m_Connected[0] = true;
    g_Mock.m_XInputProduct[0] = 0;
    g_Mock.m_State[0].Gamepad.wButtons = XINPUT_GAMEPAD_A;
    DeviceChanged();
    const dmhash_t button = dmHashString64("button");
    dmInput::GamepadBinding* pad = m_Binding->m_GamepadBindings[0];
    ASSERT_TRUE(pad && dmInput::Pressed(pad, button));
    const uint32_t mapping = pad->m_DeviceId;

    g_Mock.m_XInputProduct[0] = 0x028e;
    DeviceChanged();
    dmHID::GamepadGuid guid;
    ASSERT_TRUE(dmHID::GetGamepadDeviceGuid(m_Hid, pad->m_Gamepad, &guid));
    EXPECT_EQ(0x045eU, guid.m_Vendor);
    EXPECT_EQ(0x028eU, guid.m_Product);
    EXPECT_EQ(mapping, pad->m_DeviceId);
    EXPECT_EQ(1.0f, dmInput::GetValue(pad, button));
    dmInput::ActionIterator it = dmInput::IterateActions(m_Context);
    while (dmInput::ActionIterateNext(&it))
    {
        const dmInput::InputAction* action = dmInput::GetInputAction(&it);
        EXPECT_FALSE(action->m_GamepadConnected);
        EXPECT_FALSE(action->m_GamepadDisconnected);
        EXPECT_FALSE(action->m_Pressed);
        EXPECT_FALSE(action->m_Released);
    }
}

// A late interface and a second identical controller must leave the first player's held button alone.
TEST_F(Win32GamepadHotplug, IdenticalControllersKeepPlayerActions)
{
    dmInputDDF::GamepadTrigger triggers[] = {
        { dmInputDDF::GAMEPAD_RPAD_DOWN, "button" },
        { dmInputDDF::GAMEPAD_DISCONNECTED, "disconnect" },
        { dmInputDDF::GAMEPAD_CONNECTED, "connect" },
    };
    Bind(triggers, DM_ARRAY_SIZE(triggers));
    g_Mock.m_XInputProduct[0] = g_Mock.m_XInputProduct[3];
    g_Mock.m_State[0].Gamepad.wButtons = XINPUT_GAMEPAD_A;
    g_Mock.m_Connected[0] = true;
    DeviceChanged();
    const dmhash_t button = dmHashString64("button");
    ASSERT_TRUE(dmInput::Pressed(m_Binding->m_GamepadBindings[0], button));

    g_Mock.m_DirectDeviceCount = 2;
    g_Mock.m_DirectLayout = MOCK_DIRECT_XBOX;
    g_Mock.m_DirectPaths[0] = L"\\\\?\\HID#VID_045E&PID_028E&IG_00#A";
    g_Mock.m_DirectPaths[1] = L"\\\\?\\HID#VID_045E&PID_028E&IG_00#B";
    g_Mock.m_ReverseDirectOrder = true;
    for (unsigned i = 0; i < 2; ++i)
    {
        g_Mock.m_Connected[3] = i == 1;
        DeviceChanged();
        uint32_t connections = 0;
        dmInput::ActionIterator it = dmInput::IterateActions(m_Context);
        while (dmInput::ActionIterateNext(&it))
        {
            const dmInput::InputAction* action = dmInput::GetInputAction(&it);
            EXPECT_FALSE(action->m_GamepadDisconnected);
            EXPECT_FALSE(action->m_Pressed);
            EXPECT_FALSE(action->m_Released);
            if (action->m_GamepadConnected)
            {
                EXPECT_EQ(1U, action->m_GamepadIndex);
                ++connections;
            }
        }

        EXPECT_EQ(i, connections);
        EXPECT_EQ(1.0f, dmInput::GetValue(m_Binding->m_GamepadBindings[0], button));
    }

    ASSERT_TRUE(dmHID::IsGamepadConnected(dmHID::GetGamepad(m_Hid, 1)));
    EXPECT_EQ(0.0f, dmInput::GetValue(m_Binding->m_GamepadBindings[1], button));
}

// A failed DirectInput read or unplug must not turn idle PS5 triggers into half presses.
TEST_F(Win32GamepadHotplug, IdlePS5TriggersOnLossAndDisconnect)
{
    dmInputDDF::GamepadTrigger triggers[] = {
        { dmInputDDF::GAMEPAD_LTRIGGER, "left" },
        { dmInputDDF::GAMEPAD_RTRIGGER, "right" },
        { dmInputDDF::GAMEPAD_DISCONNECTED, "disconnect" },
    };
    Bind(triggers, DM_ARRAY_SIZE(triggers));
    g_Mock.m_DirectLayout = MOCK_DIRECT_PS5;
    g_Mock.m_DirectDeviceCount = 1;
    g_Mock.m_DirectStates[0].lRx = 32767;
    g_Mock.m_DirectStates[0].lRy = 32767;
    DeviceChanged();

    // Exercise both scaled axes before checking zero, so an unmapped controller cannot pass.
    dmInput::GamepadBinding* pad = m_Binding->m_GamepadBindings[0];
    const dmhash_t left = dmHashString64("left");
    const dmhash_t right = dmHashString64("right");
    ASSERT_EQ(1.0f, dmInput::GetValue(pad, left));
    ASSERT_EQ(1.0f, dmInput::GetValue(pad, right));
    g_Mock.m_DirectStates[0].lRx = -32768;
    g_Mock.m_DirectStates[0].lRy = -32768;
    Update();
    EXPECT_EQ(0.0f, dmInput::GetValue(pad, left));
    EXPECT_EQ(0.0f, dmInput::GetValue(pad, right));

    g_Mock.m_DirectRead = DIERR_INPUTLOST;
    Update();
    EXPECT_TRUE(pad->m_Connected);
    EXPECT_TRUE(pad->m_Packet.m_InputLost);
    EXPECT_EQ(0.0f, dmInput::GetValue(pad, left));
    EXPECT_EQ(0.0f, dmInput::GetValue(pad, right));
    dmInput::ActionIterator it = dmInput::IterateActions(m_Context);
    EXPECT_FALSE(dmInput::ActionIterateNext(&it));

    g_Mock.m_DirectRead = DI_OK;
    Update();
    EXPECT_TRUE(pad->m_Connected);
    EXPECT_FALSE(pad->m_Packet.m_InputLost);
    EXPECT_EQ(0.0f, dmInput::GetValue(pad, left));
    EXPECT_EQ(0.0f, dmInput::GetValue(pad, right));
    it = dmInput::IterateActions(m_Context);
    EXPECT_FALSE(dmInput::ActionIterateNext(&it));

    g_Mock.m_DirectRead = DIERR_INPUTLOST;
    g_Mock.m_DirectStatus = DI_NOTATTACHED;
    Update();
    EXPECT_FALSE(pad->m_Connected);
    EXPECT_EQ(0.0f, dmInput::GetValue(pad, left));
    EXPECT_EQ(0.0f, dmInput::GetValue(pad, right));
    it = dmInput::IterateActions(m_Context);
    ASSERT_TRUE(dmInput::ActionIterateNext(&it));
    EXPECT_TRUE(dmInput::GetInputAction(&it)->m_GamepadDisconnected);
    EXPECT_FALSE(dmInput::ActionIterateNext(&it));
    Update();
    it = dmInput::IterateActions(m_Context);
    EXPECT_FALSE(dmInput::ActionIterateNext(&it));
}

// The same Xbox 360 database row must work on five combined axes and six independent axes.
TEST_F(Win32GamepadInput, XboxAxesAcrossDrivers)
{
    BindXboxAxes();
    CheckAxes(false, 0, 0, 0, 0);
    g_Mock.m_DirectStates[0].lZ = 32767;
    CheckAxes(false, 1, 0, 0, 0);
    // Mapped actions use independent triggers. Raw input must still report the physical Z axis.
    const dmInput::Action* raw = m_Binding->m_GamepadBindings[0]->m_Actions.Get(dmHashString64("raw"));
    ASSERT_TRUE(raw && raw->m_HasGamepadPacket);
    EXPECT_EQ(1.0f, raw->m_GamepadPacket.m_Axis[2]);
    EXPECT_EQ(0.0f, raw->m_GamepadPacket.m_Axis[5]);
    g_Mock.m_DirectStates[0].lZ = -32768;
    CheckAxes(false, 0, 1, 0, 0);
    g_Mock.m_DirectStates[0].lZ = 0;
    g_Mock.m_DirectStates[0].lRx = 32767;
    g_Mock.m_DirectStates[0].lRy = 32767;
    CheckAxes(false, 0, 0, 1, 1);

    // Switch the controller from DirectInput to XInput mode between polls.
    g_Mock.m_DirectRead = DIERR_INPUTLOST;
    g_Mock.m_DirectStatus = DI_NOTATTACHED;
    g_Mock.m_XInputProduct[0] = HIWORD(MockDirectProductId());
    g_Mock.m_Connected[0] = true;
    SendMessageW(dmPlatform::GetWindowsHWND(m_Window), WM_DEVICECHANGE, 0, 0);
    CheckAxes(true, 0, 0, 0, 0);
    g_Mock.m_State[0].Gamepad.bLeftTrigger = 255;
    CheckAxes(true, 1, 0, 0, 0);
    g_Mock.m_State[0].Gamepad.bRightTrigger = 255;
    CheckAxes(true, 1, 1, 0, 0);
    g_Mock.m_State[0] = XINPUT_STATE();
    g_Mock.m_State[0].Gamepad.sThumbRX = 32767;
    g_Mock.m_State[0].Gamepad.sThumbRY = -32768;
    CheckAxes(true, 0, 0, 1, 1);
}

void Win32Mapping::OpenTriggerMapping(bool has_left, bool recorded)
{
    dmInputDDF::GamepadModifier_t scale = {};
    scale.m_Mod = dmInputDDF::GAMEPAD_MODIFIER_SCALE;
    dmInputDDF::GamepadMapEntry entries[2] = {};
    entries[0].m_Input = dmInputDDF::GAMEPAD_LTRIGGER;
    entries[0].m_Type = dmInputDDF::GAMEPAD_TYPE_AXIS;
    entries[0].m_Index = 2;
    entries[0].m_Mod.m_Data = &scale;
    entries[0].m_Mod.m_Count = 1;
    entries[1] = entries[0];
    entries[1].m_Input = dmInputDDF::GAMEPAD_RTRIGGER;
    entries[1].m_Index = 5;
    dmInputDDF::GamepadMapRuntime row = {};
    row.m_Device = "Logitech F310";
    row.m_Layout = dmInputDDF::GAMEPAD_LAYOUT_PHYSICAL;
    row.m_RawMapping = has_left ? "030000006d0400001dc2000000000000,Logitech F310,lefttrigger:a2,righttrigger:a5,platform:Windows,"
                                : "030000006d0400001dc2000000000000,Logitech F310,righttrigger:a5,platform:Windows,";
    if (recorded)
    {
        row.m_Layout = dmInputDDF::GAMEPAD_LAYOUT_HID;
        row.m_RawMapping = "030000006d0400001dc2000000000000,Logitech F310,righttrigger:a5,defold:hid,platform:Windows,";
    }

    row.m_Map.m_Data = has_left ? entries : entries + 1;
    row.m_Map.m_Count = has_left ? 2 : 1;
    dmInputDDF::GamepadMapsRuntime maps = {};
    maps.m_Mappings.m_Data = &row;
    maps.m_Mappings.m_Count = 1;
    OpenInput(&maps);
}

// Even a trigger-only SDL row must split both halves of Z and leave GAMEPAD_RAW unchanged.
TEST_F(Win32Mapping, DirectInputF310TriggersOnly)
{
    OpenTriggerMapping(true, false);
    CheckDirectInputTriggers(false, true);
}

// A lone right trigger still needs the negative half of the combined axis.
TEST_F(Win32Mapping, DirectInputRightTriggerOnly)
{
    OpenTriggerMapping(false, false);
    CheckDirectInputTriggers(false, false);
}

// A recording that skipped LT still needs RT on the negative half of the five-axis driver's Z.
TEST_F(Win32Mapping, RecordedRightTriggerOnly)
{
    OpenTriggerMapping(false, true);
    CheckDirectInputTriggers(false, false);
}

// A five-axis DirectInput fallback must split Z even for a database with LT before RX and RY.
TEST_F(Win32GamepadHotplug, DirectInputF310Triggers)
{
    CheckDirectInputTriggers(true, true);
}

void Win32GamepadInput::CheckDirectInputTriggers(bool has_stick, bool has_left)
{
    BindXboxAxes();
    g_Mock.m_DirectLayout = MOCK_DIRECT_XBOX;
    g_Mock.m_DirectProducts[0] = MAKELONG(0x046d, 0xc21d);
    g_Mock.m_DirectDeviceCount = 1;
    DeviceChanged();
    dmInput::GamepadBinding* pad = m_Binding->m_GamepadBindings[0];
    ASSERT_EQ(dmHashString64("Logitech F310"), pad->m_DeviceNameHash);
    const int z[] = { -1, 0, 32767, -32768 };
    for (unsigned i = 0; i < DM_ARRAY_SIZE(z); ++i)
    {
        g_Mock.m_DirectStates[0].lZ = z[i];
        g_Mock.m_DirectStates[0].lRx = i == 2 ? 32767 : 0;
        g_Mock.m_DirectStates[0].lRy = i == 2 ? 32767 : 0;
        Update();
        const dmInput::Action* raw = pad->m_Actions.Get(dmHashString64("raw"));
        ASSERT_TRUE(raw && raw->m_HasGamepadPacket);
        EXPECT_EQ((z[i] + 0.5f) / 32767.5f, raw->m_GamepadPacket.m_Axis[2]);
        EXPECT_EQ(0.0f, raw->m_GamepadPacket.m_Axis[5]);
        EXPECT_EQ(has_left && i == 2 ? 1.0f : 0.0f, dmInput::GetValue(pad, dmHashString64("left")));
        EXPECT_EQ(i == 3 ? 1.0f : 0.0f, dmInput::GetValue(pad, dmHashString64("right")));
        EXPECT_EQ(has_stick && i == 2 ? 1.0f : 0.0f, dmInput::GetValue(pad, dmHashString64("rx")));
        EXPECT_EQ(has_stick && i == 2 ? 1.0f : 0.0f, dmInput::GetValue(pad, dmHashString64("ry")));
    }
}

// Unmarked recordings also use axes 4 and 5 when the user skipped all other controls.
TEST_F(Win32GamepadHotplug, PreviousBobTriggersOnly)
{
    BindXboxAxes();
    g_Mock.m_DirectLayout = MOCK_DIRECT_XBOX;
    g_Mock.m_DirectProducts[0] = MAKELONG(0x046d, 0xc21b);
    g_Mock.m_DirectDeviceCount = 1;
    DeviceChanged();
    dmInput::GamepadBinding* pad = m_Binding->m_GamepadBindings[0];
    ASSERT_EQ(dmHashString64("Recorded triggers"), pad->m_DeviceNameHash);
    EXPECT_EQ(0.0f, dmInput::GetValue(pad, dmHashString64("left")));
    EXPECT_EQ(0.0f, dmInput::GetValue(pad, dmHashString64("right")));
    g_Mock.m_DirectStates[0].lZ = 32767;
    Update();
    EXPECT_EQ(1.0f, dmInput::GetValue(pad, dmHashString64("left")));
    EXPECT_EQ(0.0f, dmInput::GetValue(pad, dmHashString64("right")));
    g_Mock.m_DirectStates[0].lZ = -32768;
    Update();
    EXPECT_EQ(0.0f, dmInput::GetValue(pad, dmHashString64("left")));
    EXPECT_EQ(1.0f, dmInput::GetValue(pad, dmHashString64("right")));
}

// An inverted left stick kept the previous Bob output in SDL order, even for an Xbox controller.
TEST_F(Win32GamepadHotplug, PreviousBobInvertedStick)
{
    BindXboxAxes();
    g_Mock.m_DirectLayout = MOCK_DIRECT_XBOX;
    g_Mock.m_DirectProducts[0] = MAKELONG(0x045e, 0x0292);
    g_Mock.m_DirectDeviceCount = 1;
    DeviceChanged();
    dmInput::GamepadBinding* pad = m_Binding->m_GamepadBindings[0];
    ASSERT_EQ(dmHashString64("Inverted stick"), pad->m_DeviceNameHash);
    EXPECT_EQ(0.0f, dmInput::GetValue(pad, dmHashString64("left")));
    g_Mock.m_DirectStates[0].lZ = 32767;
    Update();
    EXPECT_EQ(1.0f, dmInput::GetValue(pad, dmHashString64("left")));
    EXPECT_EQ(0.0f, dmInput::GetValue(pad, dmHashString64("ry")));
}

// A six-axis XInput recording must keep its triggers, right stick and buttons on the five-axis driver.
TEST_F(Win32GamepadHotplug, RecordedIndependentTriggers)
{
    dmInputDDF::GamepadTrigger triggers[] = {
        { dmInputDDF::GAMEPAD_LTRIGGER, "left" },
        { dmInputDDF::GAMEPAD_RTRIGGER, "right" },
        { dmInputDDF::GAMEPAD_RSTICK_RIGHT, "rx" },
        { dmInputDDF::GAMEPAD_BACK, "back" },
        { dmInputDDF::GAMEPAD_LSHOULDER, "shoulder" },
    };
    Bind(triggers, DM_ARRAY_SIZE(triggers));
    g_Mock.m_DirectLayout = MOCK_DIRECT_XBOX;
    g_Mock.m_DirectButtonCount = 10;
    g_Mock.m_DirectProducts[0] = MAKELONG(0x045e, 0x02ff);
    g_Mock.m_DirectDeviceCount = 1;
    DeviceChanged();
    dmInput::GamepadBinding* pad = m_Binding->m_GamepadBindings[0];
    ASSERT_EQ(dmHashString64("Six axes"), pad->m_DeviceNameHash);
    EXPECT_EQ(0.0f, dmInput::GetValue(pad, dmHashString64("left")));
    EXPECT_EQ(0.0f, dmInput::GetValue(pad, dmHashString64("right")));
    g_Mock.m_DirectStates[0].lZ = 32767;
    g_Mock.m_DirectStates[0].rgbButtons[4] = 0x80;
    Update();
    EXPECT_EQ(1.0f, dmInput::GetValue(pad, dmHashString64("left")));
    EXPECT_EQ(0.0f, dmInput::GetValue(pad, dmHashString64("rx")));
    EXPECT_EQ(0.0f, dmInput::GetValue(pad, dmHashString64("back")));
    EXPECT_EQ(1.0f, dmInput::GetValue(pad, dmHashString64("shoulder")));
    g_Mock.m_DirectStates[0].lZ = -32768;
    g_Mock.m_DirectStates[0].lRx = 32767;
    Update();
    EXPECT_EQ(0.0f, dmInput::GetValue(pad, dmHashString64("left")));
    EXPECT_EQ(1.0f, dmInput::GetValue(pad, dmHashString64("right")));
    EXPECT_EQ(1.0f, dmInput::GetValue(pad, dmHashString64("rx")));
}

// gdc records a combined DirectInput trigger as two signed bindings. Neither midpoint should fire a trigger.
TEST_F(Win32GamepadHotplug, RecordedCombinedTrigger)
{
    BindXboxAxes();
    g_Mock.m_DirectLayout = MOCK_DIRECT_XBOX;
    g_Mock.m_DirectProducts[0] = MAKELONG(0x045e, 0x0719);
    g_Mock.m_DirectDeviceCount = 1;
    DeviceChanged();
    dmInput::GamepadBinding* pad = m_Binding->m_GamepadBindings[0];
    ASSERT_EQ(dmHashString64("Combined Z"), pad->m_DeviceNameHash);
    const int z[] = { -1, 0, 16384, -16385 };
    for (unsigned i = 0; i < DM_ARRAY_SIZE(z); ++i)
    {
        g_Mock.m_DirectStates[0].lZ = z[i];
        Update();
        const dmInput::Action* raw = pad->m_Actions.Get(dmHashString64("raw"));
        ASSERT_TRUE(raw && raw->m_HasGamepadPacket);
        float value = (z[i] + 0.5f) / 32767.5f;
        EXPECT_EQ(value, raw->m_GamepadPacket.m_Axis[2]);
        EXPECT_EQ(i == 2 ? value : 0.0f, dmInput::GetValue(pad, dmHashString64("left")));
        EXPECT_EQ(i == 3 ? -value : 0.0f, dmInput::GetValue(pad, dmHashString64("right")));
        EXPECT_EQ(0.0f, dmInput::GetValue(pad, dmHashString64("rx")));
        EXPECT_EQ(0.0f, dmInput::GetValue(pad, dmHashString64("ry")));
    }

    g_Mock.m_DirectRead = DIERR_INPUTLOST;
    g_Mock.m_DirectStatus = DI_NOTATTACHED;
    g_Mock.m_XInputProduct[0] = 0x0719;
    CheckXInputFallback("Combined Z");
}

// Skipping the right trigger in gdc does not make the remaining half of Z an XInput stick.
TEST_F(Win32GamepadHotplug, RecordedSingleHalf)
{
    BindXboxAxes();
    g_Mock.m_XInputProduct[0] = 0x071a;
    CheckXInputFallback("Single half");
}

// Both database rows assign stick directions to XInput trigger axes, even when only one trigger is bound.
TEST_F(Win32GamepadHotplug, ConflictingStickAxes)
{
    BindXboxAxes();
    g_Mock.m_XInputVendor = 0x0e6f;
    g_Mock.m_XInputProduct[0] = 0x0164;
    CheckXInputFallback("BF One");
    g_Mock.m_XInputVendor = 0x0f30;
    g_Mock.m_XInputProduct[0] = 0x0202;
    CheckXInputFallback("Bigben");
}

// Even without a trigger binding, a five-axis recording can put a stick on XInput's LT.
TEST_F(Win32GamepadHotplug, RecordedPartialStick)
{
    BindXboxAxes();
    g_Mock.m_XInputProduct[0] = 0x071b;
    CheckXInputFallback("Partial stick");
}

// The Horipad database row reserves an extra button before the stick clicks. XInput has only ten.
TEST_F(Win32GamepadHotplug, StickClicksAfterGuide)
{
    dmInputDDF::GamepadTrigger triggers[] = {
        { dmInputDDF::GAMEPAD_LSTICK_CLICK, "left" },
        { dmInputDDF::GAMEPAD_RSTICK_CLICK, "right" },
    };
    Bind(triggers, DM_ARRAY_SIZE(triggers));
    g_Mock.m_XInputVendor = 0x0f0d;
    g_Mock.m_XInputProduct[0] = 0x0067;
    for (unsigned raw = 0; raw < 2; ++raw)
    {
        g_Mock.m_RawIdentityAvailableAt = raw;
        g_Mock.m_Connected[0] = true;
        g_Mock.m_State[0].Gamepad.wButtons = XINPUT_GAMEPAD_LEFT_THUMB;
        DeviceChanged();
        dmInput::GamepadBinding* pad = m_Binding->m_GamepadBindings[0];
        EXPECT_EQ(1.0f, dmInput::GetValue(pad, dmHashString64("left")));
        EXPECT_EQ(0.0f, dmInput::GetValue(pad, dmHashString64("right")));
        g_Mock.m_State[0].Gamepad.wButtons = XINPUT_GAMEPAD_RIGHT_THUMB;
        Update();
        EXPECT_EQ(0.0f, dmInput::GetValue(pad, dmHashString64("left")));
        EXPECT_EQ(1.0f, dmInput::GetValue(pad, dmHashString64("right")));
        g_Mock.m_Connected[0] = false;
        DeviceChanged();
    }
}

// Signed trigger halves in a previous Bob asset must use the same zero midpoint as a fresh build.
TEST_F(Win32GamepadHotplug, PreviousBobCombinedTrigger)
{
    BindXboxAxes();
    g_Mock.m_DirectLayout = MOCK_DIRECT_XBOX;
    g_Mock.m_DirectProducts[0] = MAKELONG(0x28de, 0x11ff);
    g_Mock.m_DirectDeviceCount = 1;
    DeviceChanged();
    dmInput::GamepadBinding* pad = m_Binding->m_GamepadBindings[0];
    ASSERT_EQ(dmHashString64("Steam Virtual Gamepad"), pad->m_DeviceNameHash);
    EXPECT_EQ(0.0f, dmInput::GetValue(pad, dmHashString64("left")));
    EXPECT_EQ(0.0f, dmInput::GetValue(pad, dmHashString64("right")));

    g_Mock.m_DirectStates[0].lZ = -16385;
    Update();
    EXPECT_EQ(0.0f, dmInput::GetValue(pad, dmHashString64("left")));
    EXPECT_EQ(16384.5f / 32767.5f, dmInput::GetValue(pad, dmHashString64("right")));
}

// Physical DirectInput bindings must keep the original Z, Rx and Ry indices.
TEST_F(Win32GamepadHotplug, PhysicalDirectInputAxes)
{
    BindXboxAxes();
    g_Mock.m_DirectLayout = MOCK_DIRECT_XBOX;
    g_Mock.m_DirectProducts[0] = MAKELONG(0x045e, 0x0719);
    g_Mock.m_DirectDeviceCount = 1;
    g_Mock.m_DirectStates[0].lZ = 32767;
    DeviceChanged();
    dmInput::GamepadBinding* pad = m_Binding->m_GamepadBindings[0];
    EXPECT_EQ(1.0f, dmInput::GetValue(pad, dmHashString64("left")));
    EXPECT_EQ(0.0f, dmInput::GetValue(pad, dmHashString64("rx")));
    g_Mock.m_DirectStates[0].lZ = -32768;
    g_Mock.m_DirectStates[0].lRx = 32767;
    g_Mock.m_DirectStates[0].lRy = 32767;
    Update();
    EXPECT_EQ(0.0f, dmInput::GetValue(pad, dmHashString64("left")));
    EXPECT_EQ(1.0f, dmInput::GetValue(pad, dmHashString64("right")));
    EXPECT_EQ(1.0f, dmInput::GetValue(pad, dmHashString64("rx")));
    EXPECT_EQ(1.0f, dmInput::GetValue(pad, dmHashString64("ry")));
}

int main(int argc, char** argv)
{
    jc_test_init(&argc, argv);
    return jc_test_run_all();
}
