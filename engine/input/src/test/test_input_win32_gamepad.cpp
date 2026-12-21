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
#include <ddf/ddf.h>
#include <dlib/testutil.h>
#include "../input.h"
#include "../input_private.h"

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
        OpenInput(0);
    }

    void OpenInput(const dmInputDDF::GamepadMapsRuntime* custom)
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

        if (custom)
        {
            dmInput::RegisterGamepads(m_Context, custom);
            return;
        }

        char path[256];
        dmTestUtil::MakeHostPath(path, sizeof(path), "build/src/test/build/win32.gamepadsc");
        dmInputDDF::GamepadMapsRuntime* maps = 0;
        ASSERT_EQ(dmDDF::RESULT_OK, dmDDF::LoadMessageFromFile(path, dmInputDDF::GamepadMapsRuntime::m_DDFDescriptor, (void**)&maps));
        dmInput::RegisterGamepads(m_Context, maps);
        dmDDF::FreeMessage(maps);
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
        OpenInput(0);
    }

};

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

// Database, old gdc and custom gdc bindings must preserve raw indices and fire only the assigned action.
TEST_F(Win32GamepadHotplug, XInputDatabaseAndRecordedButtons)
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
    const WORD products[] = { 0x028e, 0x02d1, 0x0b13, 0x0291, 0x02ea, 0x02dd };
    g_Mock.m_Connected[0] = true;
    for (unsigned p = 0; p < DM_ARRAY_SIZE(products); ++p)
    {
        g_Mock.m_XInputProduct[0] = products[p];
        g_Mock.m_State[0] = XINPUT_STATE();
        DeviceChanged();
        dmInput::GamepadBinding* pad = m_Binding->m_GamepadBindings[0];
        ASSERT_TRUE(pad && pad->m_Connected);
        const uint32_t* index = m_Context->m_GamepadMaps.Get(pad->m_DeviceId);
        ASSERT_TRUE(index);
        const dmInput::GamepadConfig& config = m_Context->m_GamepadConfigs[*index];
        ASSERT_TRUE(config.m_RawMapping);
        ASSERT_EQ(products[p], config.m_Guid.m_Product);
        for (unsigned i = 0; i < DM_ARRAY_SIZE(buttons); ++i)
        {
            g_Mock.m_State[0].Gamepad.wButtons = buttons[i];
            Update();
            const dmInput::Action* raw = pad->m_Actions.Get(dmHashString64("raw"));
            ASSERT_TRUE(raw && raw->m_HasGamepadPacket);
            EXPECT_EQ(1U << (4 + i), raw->m_GamepadPacket.m_Buttons[0]);
            const unsigned assigned = (products[p] == 0x0b13 || products[p] == 0x02ea || products[p] == 0x02dd) && i < 2 ? 1 - i : i;
            for (unsigned j = 0; j < DM_ARRAY_SIZE(buttons); ++j)
            {
                EXPECT_EQ(assigned == j ? 1.0f : 0.0f, dmInput::GetValue(pad, dmHashString64(triggers[j].m_Action)));
            }
        }
    }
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

// A five-axis DirectInput fallback must split Z even for a database with LT before RX and RY.
TEST_F(Win32GamepadHotplug, DirectInputF310Triggers)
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
        EXPECT_EQ(i == 2 ? 1.0f : 0.0f, dmInput::GetValue(pad, dmHashString64("left")));
        EXPECT_EQ(i == 3 ? 1.0f : 0.0f, dmInput::GetValue(pad, dmHashString64("right")));
        EXPECT_EQ(i == 2 ? 1.0f : 0.0f, dmInput::GetValue(pad, dmHashString64("rx")));
        EXPECT_EQ(i == 2 ? 1.0f : 0.0f, dmInput::GetValue(pad, dmHashString64("ry")));
    }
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
TEST_F(Win32GamepadInput, PhysicalDirectInputAxes)
{
    BindXboxAxes();
    dmInput::GamepadBinding* pad = m_Binding->m_GamepadBindings[0];
    dmInput::GamepadConfig& config = m_Context->m_GamepadConfigs[*m_Context->m_GamepadMaps.Get(pad->m_DeviceId)];
    config.m_Inputs[dmInputDDF::GAMEPAD_RSTICK_LEFT].m_Index = 3;
    config.m_Inputs[dmInputDDF::GAMEPAD_RSTICK_RIGHT].m_Index = 3;
    config.m_Inputs[dmInputDDF::GAMEPAD_RSTICK_UP].m_Index = 4;
    config.m_Inputs[dmInputDDF::GAMEPAD_RSTICK_DOWN].m_Index = 4;
    dmInput::GamepadInput& left = config.m_Inputs[dmInputDDF::GAMEPAD_LTRIGGER];
    left.m_Index = 2;
    left.m_Scale = 0;
    left.m_Clamp = 1;
    dmInput::GamepadInput& right = config.m_Inputs[dmInputDDF::GAMEPAD_RTRIGGER];
    right = left;
    right.m_Negate = 1;
    g_Mock.m_DirectStates[0].lZ = 32767;
    CheckAxes(false, 1, 0, 0, 0);
    g_Mock.m_DirectStates[0].lZ = -32768;
    g_Mock.m_DirectStates[0].lRx = 32767;
    g_Mock.m_DirectStates[0].lRy = 32767;
    CheckAxes(false, 0, 1, 1, 1);
}

int main(int argc, char** argv)
{
    jc_test_init(&argc, argv);
    return jc_test_run_all();
}
