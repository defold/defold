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

#include <assert.h>

#include <dlib/configfile.h>
#include <dlib/hash.h>
#include <dlib/hashtable.h>
#include <dlib/dstrings.h>
#include <dlib/testutil.h>
#include <dlib/static_assert.h>

#include <ddf/ddf.h>
#include <hid/hid_test.hpp>

#include "../input.h"
#include "../input_private.h"

#include <input/input_ddf.h>

#if !defined(DM_HAVE_KEYBOARD_SUPPORT)
    #define DM_HAVE_KEYBOARD_SUPPORT 1
#endif

class InputTest : public jc_test_base_class
{
protected:
    void CheckGamepadReplacement(const char* disconnect_action);

    void SetUp() override
    {
        m_HidContext = dmHID::NewContext(dmHID::NewContextParams());
        dmHID::Init(m_HidContext);
        dmInput::NewContextParams params;
        params.m_HidContext = m_HidContext;
        params.m_RepeatDelay = 0.5f;
        params.m_RepeatInterval = 0.2f;
        params.m_GamepadDeadZone = 0.2f;
        m_Context = dmInput::NewContext(params);
        dmInputDDF::GamepadMapsRuntime* gamepad_maps;

        char buffer[128];
        #define HOSTPATH(_PATH) dmTestUtil::MakeHostPath(buffer, sizeof(buffer), _PATH)

        #if defined(DM_USE_CMAKE)
            #define BUILD_DIR "build/src/test/build"
        #else
            #define BUILD_DIR "build/src/test"
        #endif

        dmDDF::Result result = dmDDF::LoadMessageFromFile(HOSTPATH(BUILD_DIR "/test.gamepadsc"), dmInputDDF::GamepadMapsRuntime::m_DDFDescriptor, (void**)&gamepad_maps);

        ASSERT_EQ(dmDDF::RESULT_OK, result);
        dmInput::RegisterGamepads(m_Context, gamepad_maps);
        dmDDF::FreeMessage(gamepad_maps);
        dmDDF::LoadMessageFromFile(HOSTPATH(BUILD_DIR "/test.input_bindingc"), dmInputDDF::InputBinding::m_DDFDescriptor, (void**)&m_TestDDF);
        dmDDF::LoadMessageFromFile(HOSTPATH(BUILD_DIR "/test2.input_bindingc"), dmInputDDF::InputBinding::m_DDFDescriptor, (void**)&m_Test2DDF);
        dmDDF::LoadMessageFromFile(HOSTPATH(BUILD_DIR "/combinations.input_bindingc"), dmInputDDF::InputBinding::m_DDFDescriptor, (void**)&m_ComboDDF);
        dmDDF::LoadMessageFromFile(HOSTPATH(BUILD_DIR "/test_text.input_bindingc"), dmInputDDF::InputBinding::m_DDFDescriptor, (void**)&m_TextDDF);
        m_DT = 1.0f / 60.0f;

        #undef HOSTPATH
    }

    void TearDown() override
    {
        dmDDF::FreeMessage(m_TestDDF);
        dmDDF::FreeMessage(m_Test2DDF);
        dmDDF::FreeMessage(m_ComboDDF);
        dmDDF::FreeMessage(m_TextDDF);
        dmInput::DeleteContext(m_Context);
        dmHID::Final(m_HidContext);
        dmHID::DeleteContext(m_HidContext);
    }

    dmHID::HContext m_HidContext;
    dmInput::HContext m_Context;
    dmInputDDF::InputBinding* m_TestDDF;
    dmInputDDF::InputBinding* m_Test2DDF;
    dmInputDDF::InputBinding* m_ComboDDF;
    dmInputDDF::InputBinding* m_TextDDF;
    float m_DT;
};

static uint32_t* GetGamepadConfigIndexForLookup(dmInput::HContext context, uint32_t lookup_id)
{
    return context->m_GamepadMaps.Get(lookup_id);
}

static dmInput::GamepadConfig* GetGamepadConfigForLookup(dmInput::HContext context, uint32_t lookup_id)
{
    uint32_t* config_index = GetGamepadConfigIndexForLookup(context, lookup_id);
    if (config_index == 0x0)
    {
        return 0x0;
    }

    return &context->m_GamepadConfigs[*config_index];
}

TEST(dmMemory, Malloc)
{
    void* memory = malloc(1024*1024);
    ASSERT_TRUE(memory != 0);
    free(memory);//
}


TEST_F(InputTest, CreateContext)
{
    dmInput::HBinding binding = dmInput::NewBinding(m_Context);
    dmInput::SetBinding(binding, m_TestDDF);
    ASSERT_NE(dmInput::INVALID_BINDING, binding);
    dmInput::DeleteBinding(binding);
}

// An older asset can contain both a whole-stick direction and a later full-range trigger override.
TEST_F(InputTest, GamepadDirectionOverride)
{
    dmInputDDF::GamepadModifier_t mods[3] = {};
    mods[0].m_Mod = dmInputDDF::GAMEPAD_MODIFIER_NEGATE;
    mods[1].m_Mod = dmInputDDF::GAMEPAD_MODIFIER_CLAMP;
    mods[2].m_Mod = dmInputDDF::GAMEPAD_MODIFIER_SCALE;
    dmInputDDF::GamepadMapEntry entries[2] = {};
    entries[0].m_Input = dmInputDDF::GAMEPAD_LSTICK_UP;
    entries[0].m_Type = dmInputDDF::GAMEPAD_TYPE_AXIS;
    entries[0].m_Index = 1;
    entries[0].m_Mod.m_Data = mods;
    entries[0].m_Mod.m_Count = 2;
    entries[1] = entries[0];
    entries[1].m_Index = 4;
    entries[1].m_Mod.m_Data = &mods[2];
    entries[1].m_Mod.m_Count = 1;
    dmInputDDF::GamepadMapRuntime row = {};
    row.m_Device = "Override";
    row.m_Map.m_Data = entries;
    row.m_Map.m_Count = DM_ARRAY_SIZE(entries);
    dmInputDDF::GamepadMapsRuntime maps = {};
    maps.m_Mappings.m_Data = &row;
    maps.m_Mappings.m_Count = 1;

    dmInput::NewContextParams params;
    params.m_HidContext = m_HidContext;
    dmInput::HContext context = dmInput::NewContext(params);
    dmInput::RegisterGamepads(context, &maps);
    dmInput::GamepadConfig* config = GetGamepadConfigForLookup(context, dmHashString32(row.m_Device));
    ASSERT_TRUE(config);
    const dmInput::GamepadInput& up = config->m_Inputs[dmInputDDF::GAMEPAD_LSTICK_UP];
    EXPECT_EQ(4U, up.m_Index);
    EXPECT_EQ(1U, up.m_Scale);
    EXPECT_EQ(0U, up.m_Negate);
    EXPECT_EQ(0U, up.m_Clamp);
    dmInput::DeleteContext(context);
}

TEST_F(InputTest, GuidGamepadMapsAreNotRegisteredAsLegacyNames)
{
    dmInput::NewContextParams params;
    params.m_HidContext = m_HidContext;
    params.m_RepeatDelay = 0.5f;
    params.m_RepeatInterval = 0.2f;
    params.m_GamepadDeadZone = 0.2f;
    dmInput::HContext context = dmInput::NewContext(params);

    dmInputDDF::GamepadMapsRuntime gamepad_maps;
    dmInputDDF::GamepadMapRuntime drivers[3];
    uint8_t guid_data[3][sizeof(dmHID::GamepadGuid)] = {};
    const uint8_t xbox_360_guid[sizeof(dmHID::GamepadGuid)] = {
        0x03, 0x00, 0x00, 0x00, 0x5e, 0x04, 0x00, 0x00,
        0x8e, 0x02, 0x00, 0x00, 0x14, 0x01, 0x00, 0x00
    };
    const char* raw_mappings[3] = {
        "01000000020000000300000000000000,First Controller,a:b0,platform:Mac OS X,",
        "02000000030000000400000000000000,Second Controller,a:b0,platform:Mac OS X,",
        "030000005e0400008e02000014010000,Xbox 360 Controller,a:b0,platform:Mac OS X,"
    };
    memset(&gamepad_maps, 0, sizeof(gamepad_maps));
    memset(drivers, 0, sizeof(drivers));

    gamepad_maps.m_Mappings.m_Data = drivers;
    gamepad_maps.m_Mappings.m_Count = 3;

    for (uint32_t i = 0; i < gamepad_maps.m_Mappings.m_Count; ++i)
    {
        drivers[i].m_Device = "duplicate_guid_device";
        if (i == 2)
        {
            memcpy(guid_data[i], xbox_360_guid, sizeof(xbox_360_guid));
        }
        else
        {
            guid_data[i][0] = (uint8_t)(i + 1);
            guid_data[i][4] = (uint8_t)(i + 2);
            guid_data[i][8] = (uint8_t)(i + 3);
        }
        drivers[i].m_RawMapping = raw_mappings[i];
    }

    dmInput::RegisterGamepads(context, &gamepad_maps);

    ASSERT_EQ(5U, context->m_GamepadConfigs.Size());
    ASSERT_EQ(6U, context->m_GamepadMaps.Size());
    dmInput::GamepadConfig* automatic_config = GetGamepadConfigForLookup(context, dmHashString32("AUTOMATIC_GAMEPAD_CONFIG_ID"));
    ASSERT_NE((void*)0x0, (void*)automatic_config);
    ASSERT_EQ(dmHID::GAMEPAD_MAPPED_AXIS_LEFT_X, automatic_config->m_Inputs[dmInputDDF::GAMEPAD_LSTICK_LEFT].m_Index);
    ASSERT_EQ(1U, automatic_config->m_Inputs[dmInputDDF::GAMEPAD_LSTICK_LEFT].m_Negate);
    ASSERT_EQ(dmHID::GAMEPAD_MAPPED_BUTTON_A, automatic_config->m_Inputs[dmInputDDF::GAMEPAD_RPAD_DOWN].m_Index);
    ASSERT_EQ(dmInputDDF::GAMEPAD_TYPE_HAT, automatic_config->m_Inputs[dmInputDDF::GAMEPAD_LPAD_UP].m_Type);
    ASSERT_EQ(1U, automatic_config->m_Inputs[dmInputDDF::GAMEPAD_LPAD_UP].m_HatMask);
    ASSERT_EQ((void*)0x0, (void*)context->m_GamepadMaps.Get(dmHashString32("duplicate_guid_device")));
    for (uint32_t i = 0; i < gamepad_maps.m_Mappings.m_Count; ++i)
    {
        const uint32_t guid_hash = dmHashBuffer32(guid_data[i], sizeof(guid_data[i]));
        dmInput::GamepadConfig* config = GetGamepadConfigForLookup(context, guid_hash);
        ASSERT_NE((void*)0x0, (void*)config);
        ASSERT_EQ(guid_hash, config->m_DeviceId);
        if (i == 2)
        {
            ASSERT_STREQ(raw_mappings[i], config->m_RawMapping);
            ASSERT_NE((void*)raw_mappings[i], (void*)config->m_RawMapping);
        }
    }

    dmInput::DeleteContext(context);
}

TEST_F(InputTest, GuidGamepadMapsRegisterSDLStyleFallbacks)
{
    dmInput::NewContextParams params;
    params.m_HidContext = m_HidContext;
    params.m_RepeatDelay = 0.5f;
    params.m_RepeatInterval = 0.2f;
    params.m_GamepadDeadZone = 0.2f;
    dmInput::HContext context = dmInput::NewContext(params);

    dmInputDDF::GamepadMapsRuntime gamepad_maps;
    dmInputDDF::GamepadMapRuntime drivers[2];
    uint8_t mapping_guid_data[2][sizeof(dmHID::GamepadGuid)] = {{
        0x03, 0x00, 0x00, 0x00, 0x5e, 0x04, 0x00, 0x00,
        0xfd, 0x02, 0x00, 0x00, 0x03, 0x09, 0x00, 0x00
    }, {
        0x05, 0x00, 0x00, 0x00, 0x5e, 0x04, 0x00, 0x00,
        0x13, 0x0b, 0x00, 0x00, 0x01, 0x05, 0x00, 0x00
    }};
    uint8_t runtime_guid_data[2][sizeof(dmHID::GamepadGuid)] = {{
        0x03, 0x00, 0x18, 0xdc, 0x5e, 0x04, 0x00, 0x00,
        0xfd, 0x02, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00
    }, {
        0x05, 0x00, 0x18, 0xdc, 0x5e, 0x04, 0x00, 0x00,
        0x13, 0x0b, 0x00, 0x00, 0xb8, 0x7a, 0x00, 0x00
    }};
    memset(&gamepad_maps, 0, sizeof(gamepad_maps));
    memset(drivers, 0, sizeof(drivers));

    drivers[0].m_Device = "Xbox One Controller";
    drivers[1].m_Device = "Xbox Series Controller";
    drivers[0].m_RawMapping = "030000005e040000fd02000003090000,Xbox One Controller,a:b0,platform:Mac OS X,";
    drivers[1].m_RawMapping = "050000005e040000130b000001050000,Xbox Series Controller,a:b0,platform:Mac OS X,";
    gamepad_maps.m_Mappings.m_Data = drivers;
    gamepad_maps.m_Mappings.m_Count = 2;

    dmInput::RegisterGamepads(context, &gamepad_maps);

    ASSERT_EQ(4U, context->m_GamepadConfigs.Size());
    ASSERT_EQ(6U, context->m_GamepadMaps.Size());

    for (uint32_t i = 0; i < 2; ++i)
    {
        const uint32_t mapping_guid_hash = dmHashBuffer32(mapping_guid_data[i], sizeof(mapping_guid_data[i]));
        uint32_t* mapping_config_index = GetGamepadConfigIndexForLookup(context, mapping_guid_hash);
        ASSERT_NE((void*)0x0, (void*)mapping_config_index);

        dmInput::GamepadConfig* config = GetGamepadConfigForLookup(context, mapping_guid_hash);
        ASSERT_NE((void*)0x0, (void*)config);

        dmHID::GamepadGuid runtime_guid = {};
        memcpy(&runtime_guid, runtime_guid_data[i], sizeof(runtime_guid));
        ASSERT_EQ((void*)0x0, (void*)context->m_GamepadMaps.Get(dmHashBuffer32(&runtime_guid, sizeof(runtime_guid))));

        runtime_guid.m_CRC16 = 0;
        runtime_guid.m_Version = 0;
        uint32_t* fallback_config_index = GetGamepadConfigIndexForLookup(context, dmHashBuffer32(&runtime_guid, sizeof(runtime_guid)));
        ASSERT_NE((void*)0x0, (void*)fallback_config_index);
        ASSERT_EQ(*mapping_config_index, *fallback_config_index);
    }

    dmInput::DeleteContext(context);
}

void TextInputCallback(dmhash_t action_id, dmInput::Action* action, void* user_data)
{
    dmHashTable64<dmInput::Action*>* actions = (dmHashTable64<dmInput::Action*>*)user_data;
    ASSERT_TRUE(action->m_HasText);
    actions->Put(action_id, action);
}

TEST_F(InputTest, Text) {
    dmInput::HBinding binding = dmInput::NewBinding(m_Context);
    dmInput::SetBinding(binding, m_TextDDF);

    char marked_text[] = "marked text";
    dmHID::SetMarkedText(m_HidContext, marked_text);
    dmHID::AddKeyboardChar(m_HidContext, 't');
    dmHID::AddKeyboardChar(m_HidContext, 'e');
    dmHID::AddKeyboardChar(m_HidContext, 's');
    dmHID::AddKeyboardChar(m_HidContext, 't');
    dmHID::AddKeyboardChar(m_HidContext, 0x0913); // Unicode point for: ओ (UTF8: e0 a4 93)
    dmHID::Update(m_HidContext);

    dmInput::UpdateBinding(binding, m_DT);

    dmHashTable64<dmInput::Action*> actions;
    actions.SetCapacity(32, 64);
    dmInput::ForEachActive(binding, TextInputCallback, (void*)&actions);

    dmInput::Action** text_action = actions.Get(dmHashString64("text"));
    ASSERT_EQ(7, (*text_action)->m_Count);
    ASSERT_EQ(dmHID::INPUT_SOURCE_TEXT, (*text_action)->m_Source);
    ASSERT_STREQ("testओ", (*text_action)->m_Text);

    dmInput::Action** marked_text_action = actions.Get(dmHashString64("marked_text"));
    ASSERT_EQ(11, (*marked_text_action)->m_Count);
    ASSERT_EQ(dmHID::INPUT_SOURCE_TEXT, (*marked_text_action)->m_Source);
    ASSERT_STREQ("marked text", (*marked_text_action)->m_Text);

    dmInput::DeleteBinding(binding);
}

#if defined(DM_HAVE_KEYBOARD_SUPPORT) && DM_HAVE_KEYBOARD_SUPPORT
TEST_F(InputTest, Keyboard)
{
    dmInput::HBinding binding = dmInput::NewBinding(m_Context);
    dmInput::SetBinding(binding, m_TestDDF);

    dmHID::HKeyboard keyboard = dmHID::GetKeyboard(m_HidContext, 0);

    dmHID::SetKey(keyboard, dmHID::KEY_0, true);

    dmHID::Update(m_HidContext);

    dmhash_t key_0_id = dmHashString64("KEY_0");

    float v = dmInput::GetValue(binding, key_0_id);
    ASSERT_EQ(0.0f, v);

    dmInput::UpdateBinding(binding, m_DT);

    v = dmInput::GetValue(binding, key_0_id);
    ASSERT_EQ(1.0f, v);
    ASSERT_TRUE(dmInput::Pressed(binding, key_0_id));
    ASSERT_FALSE(dmInput::Released(binding, key_0_id));

    dmHID::SetKey(keyboard, dmHID::KEY_0, false);

    dmHID::Update(m_HidContext);
    dmInput::UpdateBinding(binding, m_DT);

    ASSERT_FALSE(dmInput::Pressed(binding, key_0_id));
    ASSERT_TRUE(dmInput::Released(binding, key_0_id));

    dmHID::Update(m_HidContext);
    dmInput::UpdateBinding(binding, m_DT);

    ASSERT_FALSE(dmInput::Pressed(binding, key_0_id));
    ASSERT_FALSE(dmInput::Released(binding, key_0_id));

    dmInput::SetBinding(binding, m_Test2DDF);

    dmHID::SetKey(keyboard, dmHID::KEY_0, true);
    dmHID::Update(m_HidContext);

    dmInput::UpdateBinding(binding, m_DT);
    v = dmInput::GetValue(binding, key_0_id);
    ASSERT_EQ(0.0f, v);

    dmHID::SetKey(keyboard, dmHID::KEY_1, true);
    dmHID::Update(m_HidContext);

    dmInput::UpdateBinding(binding, m_DT);
    v = dmInput::GetValue(binding, key_0_id);
    ASSERT_EQ(1.0f, v);

    dmInput::DeleteBinding(binding);
}
#endif // DM_HAVE_KEYBOARD_SUPPORT

void MouseCallback(dmhash_t action_id, dmInput::Action* action, void* user_data)
{
    dmHashTable64<dmInput::Action*>* actions = (dmHashTable64<dmInput::Action*>*)user_data;
    actions->Put(action_id, action);
}

TEST_F(InputTest, Mouse)
{
    dmInput::HBinding binding = dmInput::NewBinding(m_Context);
    dmInput::SetBinding(binding, m_TestDDF);

    dmHID::HMouse mouse = dmHID::GetMouse(m_HidContext, 0);

    dmHID::SetMouseButton(mouse, dmHID::MOUSE_BUTTON_LEFT, true);

    dmHID::Update(m_HidContext);

    dmhash_t mouse_click_id = dmHashString64("MOUSE_CLICK");

    float v = dmInput::GetValue(binding, mouse_click_id);
    ASSERT_EQ(0.0f, v);

    dmInput::UpdateBinding(binding, m_DT);

    v = dmInput::GetValue(binding, mouse_click_id);
    ASSERT_EQ(1.0f, v);
    ASSERT_TRUE(dmInput::Pressed(binding, mouse_click_id));
    ASSERT_FALSE(dmInput::Released(binding, mouse_click_id));

    dmHID::SetMouseButton(mouse, dmHID::MOUSE_BUTTON_LEFT, false);

    dmHID::Update(m_HidContext);
    dmInput::UpdateBinding(binding, m_DT);

    ASSERT_FALSE(dmInput::Pressed(binding, mouse_click_id));
    ASSERT_TRUE(dmInput::Released(binding, mouse_click_id));

    dmHID::Update(m_HidContext);
    dmInput::UpdateBinding(binding, m_DT);

    ASSERT_FALSE(dmInput::Pressed(binding, mouse_click_id));
    ASSERT_FALSE(dmInput::Released(binding, mouse_click_id));

    // Action with mouse movement

    const dmInput::Action* click_action = dmInput::GetAction(binding, mouse_click_id);

    ASSERT_EQ(0, click_action->m_X);
    ASSERT_EQ(0, click_action->m_Y);
    ASSERT_EQ(0, click_action->m_DX);
    ASSERT_EQ(0, click_action->m_DY);
    ASSERT_TRUE(click_action->m_PositionSet);

    dmHID::SetMousePosition(mouse, 0, 1);
    dmHID::Update(m_HidContext);
    dmInput::UpdateBinding(binding, m_DT);

    ASSERT_EQ(0, click_action->m_X);
    ASSERT_EQ(1, click_action->m_Y);
    ASSERT_EQ(0, click_action->m_DX);
    ASSERT_EQ(1, click_action->m_DY);

    dmHID::SetMousePosition(mouse, 0, -1);
    dmHID::Update(m_HidContext);
    dmInput::UpdateBinding(binding, m_DT);

    ASSERT_EQ(0, click_action->m_X);
    ASSERT_EQ(-1, click_action->m_Y);
    ASSERT_EQ(0, click_action->m_DX);
    ASSERT_EQ(-2, click_action->m_DY);

    // Mouse movement

    dmHashTable64<dmInput::Action*> actions;
    actions.SetCapacity(32, 64);

    dmHID::SetMouseButton(mouse, dmHID::MOUSE_BUTTON_LEFT, false);
    dmHID::SetMousePosition(mouse, 0, 0);
    dmHID::Update(m_HidContext);
    dmInput::UpdateBinding(binding, m_DT);
    // make mouse movement come to a rest => no mouse movement
    dmInput::UpdateBinding(binding, m_DT);
    dmInput::ForEachActive(binding, MouseCallback, (void*)&actions);

    dmInput::Action** move_action = actions.Get(0);
    ASSERT_EQ((void*)0, (void*)move_action);

    dmHID::SetMousePosition(mouse, 1, 0);
    dmHID::Update(m_HidContext);
    dmInput::UpdateBinding(binding, m_DT);
    actions.Clear();
    dmInput::ForEachActive(binding, MouseCallback, (void*)&actions);

    move_action = actions.Get(0);
    ASSERT_NE((void*)0, (void*)move_action);

    ASSERT_EQ(1, (*move_action)->m_X);
    ASSERT_EQ(0, (*move_action)->m_Y);
    ASSERT_EQ(1, (*move_action)->m_DX);
    ASSERT_EQ(0, (*move_action)->m_DY);
    ASSERT_TRUE((*move_action)->m_PositionSet);

    dmHID::SetMousePosition(mouse, 0, 0);
    dmHID::Update(m_HidContext);
    dmInput::UpdateBinding(binding, m_DT);
    actions.Clear();
    dmInput::ForEachActive(binding, MouseCallback, (void*)&actions);
    move_action = actions.Get(0);

    ASSERT_EQ(0, (*move_action)->m_X);
    ASSERT_EQ(0, (*move_action)->m_Y);
    ASSERT_EQ(-1, (*move_action)->m_DX);
    ASSERT_EQ(0, (*move_action)->m_DY);

    dmHID::Update(m_HidContext);
    dmInput::UpdateBinding(binding, m_DT);
    actions.Clear();
    dmInput::ForEachActive(binding, MouseCallback, (void*)&actions);
    move_action = actions.Get(0);

    ASSERT_EQ((void*)0, (void*)move_action);

    dmInput::DeleteBinding(binding);
}

TEST_F(InputTest, MouseButtonAliases)
{
    /* Intent: verify input bindings preserve Defold mouse button aliases.
    ** Setup: bind semantic right/middle actions and numeric mouse button 2/3 actions.
    ** Expected: right activates both right and button 2 actions, while middle activates
    ** both middle and button 3 actions.
    */
    dmInput::HBinding binding = dmInput::NewBinding(m_Context);
    dmInput::SetBinding(binding, m_TestDDF);

    dmHID::HMouse mouse = dmHID::GetMouse(m_HidContext, 0);

    dmhash_t mouse_right_id = dmHashString64("MOUSE_RIGHT");
    dmhash_t mouse_middle_id = dmHashString64("MOUSE_MIDDLE");
    dmhash_t mouse_2_id = dmHashString64("MOUSE_2");
    dmhash_t mouse_3_id = dmHashString64("MOUSE_3");

    dmHID::SetMouseButton(mouse, dmHID::MOUSE_BUTTON_RIGHT, true);
    dmHID::Update(m_HidContext);
    dmInput::UpdateBinding(binding, m_DT);

    ASSERT_EQ(1.0f, dmInput::GetValue(binding, mouse_right_id));
    ASSERT_EQ(1.0f, dmInput::GetValue(binding, mouse_2_id));
    ASSERT_EQ(0.0f, dmInput::GetValue(binding, mouse_middle_id));
    ASSERT_EQ(0.0f, dmInput::GetValue(binding, mouse_3_id));

    dmHID::SetMouseButton(mouse, dmHID::MOUSE_BUTTON_RIGHT, false);
    dmHID::SetMouseButton(mouse, dmHID::MOUSE_BUTTON_MIDDLE, true);
    dmHID::Update(m_HidContext);
    dmInput::UpdateBinding(binding, m_DT);

    ASSERT_EQ(0.0f, dmInput::GetValue(binding, mouse_right_id));
    ASSERT_EQ(0.0f, dmInput::GetValue(binding, mouse_2_id));
    ASSERT_EQ(1.0f, dmInput::GetValue(binding, mouse_middle_id));
    ASSERT_EQ(1.0f, dmInput::GetValue(binding, mouse_3_id));

    dmHID::SetMouseButton(mouse, dmHID::MOUSE_BUTTON_MIDDLE, false);
    dmInput::DeleteBinding(binding);
}

TEST_F(InputTest, Gamepad)
{
    dmInput::HBinding binding = dmInput::NewBinding(m_Context);
    dmInput::SetBinding(binding, m_TestDDF);

    dmhash_t action_id = dmHashString64("GAMEPAD_LSTICK_UP");
    dmInputDDF::Gamepad input = dmInputDDF::GAMEPAD_LSTICK_UP;

    dmInput::GamepadConfig* map = GetGamepadConfigForLookup(m_Context, dmHashString32("null_device"));
    ASSERT_NE((void*)0x0, (void*)map);

    uint32_t index = map->m_Inputs[input].m_Index;

    dmHID::Update(m_HidContext);

    ASSERT_GT(dmHID::GetGamepadAxisCount(binding->m_GamepadBindings[0]->m_Gamepad), index);

    dmHID::Update(m_HidContext);
    dmInput::UpdateBinding(binding, m_DT);

    ASSERT_EQ(0.0f, dmInput::GetValue(binding->m_GamepadBindings[0], action_id));

    dmHID::SetGamepadAxis(binding->m_GamepadBindings[0]->m_Gamepad, index, 1.0f);

    dmHID::Update(m_HidContext);
    dmInput::UpdateBinding(binding, m_DT);

    ASSERT_EQ(1.0f, dmInput::GetValue(binding->m_GamepadBindings[0], action_id));
    ASSERT_TRUE(dmInput::Pressed(binding->m_GamepadBindings[0], action_id));
    ASSERT_FALSE(dmInput::Released(binding->m_GamepadBindings[0], action_id));

    dmHID::SetGamepadAxis(binding->m_GamepadBindings[0]->m_Gamepad, index, 0.0f);

    dmHID::Update(m_HidContext);
    dmInput::UpdateBinding(binding, m_DT);

    ASSERT_FALSE(dmInput::Pressed(binding->m_GamepadBindings[0], action_id));
    ASSERT_TRUE(dmInput::Released(binding->m_GamepadBindings[0], action_id));

    dmHID::Update(m_HidContext);
    dmInput::UpdateBinding(binding, m_DT);

    ASSERT_FALSE(dmInput::Pressed(binding->m_GamepadBindings[0], action_id));
    ASSERT_FALSE(dmInput::Released(binding->m_GamepadBindings[0], action_id));

    // Test modifiers

    dmhash_t up_id = dmHashString64("GAMEPAD_RSTICK_UP");
    dmhash_t down_id = dmHashString64("GAMEPAD_RSTICK_DOWN");

    dmHID::SetGamepadAxis(binding->m_GamepadBindings[0]->m_Gamepad, 2, 1.0f);

    dmHID::Update(m_HidContext);
    dmInput::UpdateBinding(binding, m_DT);

    ASSERT_EQ(0.0f, dmInput::GetValue(binding->m_GamepadBindings[0], up_id));
    ASSERT_EQ(1.0f, dmInput::GetValue(binding->m_GamepadBindings[0], down_id));

    dmHID::SetGamepadAxis(binding->m_GamepadBindings[0]->m_Gamepad, 2, -1.0f);

    dmHID::Update(m_HidContext);
    dmInput::UpdateBinding(binding, m_DT);

    ASSERT_EQ(1.0f, dmInput::GetValue(binding->m_GamepadBindings[0], up_id));
    ASSERT_EQ(0.0f, dmInput::GetValue(binding->m_GamepadBindings[0], down_id));

    dmInput::SetBinding(binding, m_Test2DDF);

    dmHID::SetGamepadAxis(binding->m_GamepadBindings[0]->m_Gamepad, index, 1.0f);
    dmHID::Update(m_HidContext);
    dmInput::UpdateBinding(binding, m_DT);

    ASSERT_EQ(0.0f, dmInput::GetValue(binding->m_GamepadBindings[0], action_id));

    input = dmInputDDF::GAMEPAD_LSTICK_DOWN;
    index = map->m_Inputs[input].m_Index;
    dmHID::SetGamepadAxis(binding->m_GamepadBindings[0]->m_Gamepad, index, -1.0f);
    dmHID::Update(m_HidContext);
    dmInput::UpdateBinding(binding, m_DT);

    ASSERT_EQ(1.0f, dmInput::GetValue(binding->m_GamepadBindings[0], action_id));

    dmInput::DeleteBinding(binding);
}

// Verifies the DualSense button indices produce independent mapped actions, including Square at button zero.
TEST_F(InputTest, MappedButtonsAreIndependent)
{
    dmInputDDF::GamepadTrigger triggers[] = {
        {dmInputDDF::GAMEPAD_RPAD_LEFT, "square"},
        {dmInputDDF::GAMEPAD_RPAD_RIGHT, "circle"},
        {dmInputDDF::GAMEPAD_RSHOULDER, "r1"},
        {dmInputDDF::GAMEPAD_RSTICK_CLICK, "r3"},
    };
    const uint32_t buttons[] = { 0, 17, 18, 6 };
    dmInput::GamepadConfig* config = GetGamepadConfigForLookup(m_Context, dmHashString32("null_device"));
    for (uint32_t i = 0; i < DM_ARRAY_SIZE(triggers); ++i)
    {
        dmInput::GamepadInput& input = config->m_Inputs[triggers[i].m_Input];
        memset(&input, 0, sizeof(input));
        input.m_Type = dmInputDDF::GAMEPAD_TYPE_BUTTON;
        input.m_Index = buttons[i];
    }
    dmInputDDF::InputBinding ddf = {};
    ddf.m_GamepadTrigger.m_Data = triggers;
    ddf.m_GamepadTrigger.m_Count = DM_ARRAY_SIZE(triggers);
    dmInput::HBinding binding = dmInput::NewBinding(m_Context);
    dmInput::SetBinding(binding, &ddf);
    dmInput::GamepadBinding* gamepad = binding->m_GamepadBindings[0];
    for (uint32_t i = 0; i < DM_ARRAY_SIZE(buttons); ++i)
    {
        dmHID::SetGamepadButton(gamepad->m_Gamepad, buttons[i], true);
        dmHID::Update(m_HidContext);
        dmInput::UpdateBinding(binding, m_DT);
        for (uint32_t j = 0; j < DM_ARRAY_SIZE(triggers); ++j)
            ASSERT_EQ(i == j ? 1.0f : 0.0f, dmInput::GetValue(gamepad, dmHashString64(triggers[j].m_Action)));
        dmHID::SetGamepadButton(gamepad->m_Gamepad, buttons[i], false);
        dmHID::Update(m_HidContext);
        dmInput::UpdateBinding(binding, m_DT);
        for (uint32_t j = 0; j < DM_ARRAY_SIZE(triggers); ++j)
            ASSERT_EQ(0.0f, dmInput::GetValue(gamepad, dmHashString64(triggers[j].m_Action)));
    }
    dmInput::DeleteBinding(binding);
}

TEST_F(InputTest, GamepadWithoutRegisteredMaps)
{
    dmInput::NewContextParams params;
    params.m_HidContext = m_HidContext;
    params.m_RepeatDelay = 0.5f;
    params.m_RepeatInterval = 0.2f;
    params.m_GamepadDeadZone = 0.2f;
    dmInput::HContext context = dmInput::NewContext(params);

    dmInput::HBinding binding = dmInput::NewBinding(context);
    dmInput::SetBinding(binding, m_TestDDF);

    ASSERT_EQ(0U, binding->m_GamepadBindings.Size());

    dmHID::Update(m_HidContext);
    dmInput::UpdateBinding(binding, m_DT);

    ASSERT_EQ(0U, binding->m_GamepadBindings.Size());

    dmInput::DeleteBinding(binding);
    dmInput::DeleteContext(context);
}

TEST_F(InputTest, GamepadConnectedContainsGamepadName)
{
    dmInput::HBinding binding = dmInput::NewBinding(m_Context);
    dmInput::SetBinding(binding, m_TestDDF);

    dmInput::GamepadConfig* map = GetGamepadConfigForLookup(m_Context, dmHashString32("null_device"));
    ASSERT_NE((void*)0x0, (void*)map);

    dmHID::SetGamepadConnectivity(m_HidContext, 0, true);
    dmHID::Update(m_HidContext);
    dmInput::UpdateBinding(binding, m_DT);

    dmhash_t action_id = dmHashString64("GAMEPAD_CONNECTED");
    ASSERT_TRUE(binding->m_GamepadBindings[0]->m_Actions.Get(action_id)->m_GamepadConnected);
    ASSERT_STREQ(binding->m_GamepadBindings[0]->m_Actions.Get(action_id)->m_Text, "null_device");

    dmInput::DeleteBinding(binding);
}

// The final packet releases held controls once, even when a raw zero maps to a half-pressed trigger.
TEST_F(InputTest, GamepadDisconnectReleasesOnce)
{
    dmInputDDF::GamepadTrigger triggers[] = {
        { dmInputDDF::GAMEPAD_RPAD_DOWN, "button" },
        { dmInputDDF::GAMEPAD_LSTICK_UP, "axis" },
        { dmInputDDF::GAMEPAD_LTRIGGER, "idle" },
        { dmInputDDF::GAMEPAD_RTRIGGER, "held" },
        { dmInputDDF::GAMEPAD_DISCONNECTED, "disconnected" },
    };
    dmInput::GamepadConfig* map = GetGamepadConfigForLookup(m_Context, dmHashString32("null_device"));
    dmInput::GamepadInput& button = map->m_Inputs[dmInputDDF::GAMEPAD_RPAD_DOWN];
    button.m_Type = dmInputDDF::GAMEPAD_TYPE_BUTTON;
    button.m_Index = 0;
    dmInput::GamepadInput& idle = map->m_Inputs[dmInputDDF::GAMEPAD_LTRIGGER];
    idle.m_Type = dmInputDDF::GAMEPAD_TYPE_AXIS;
    idle.m_Index = 4;
    idle.m_Scale = 1;
    dmInput::GamepadInput& held = map->m_Inputs[dmInputDDF::GAMEPAD_RTRIGGER];
    held = idle;
    held.m_Index = 5;
    const uint32_t axis = map->m_Inputs[dmInputDDF::GAMEPAD_LSTICK_UP].m_Index;
    dmInputDDF::InputBinding ddf = {};
    ddf.m_GamepadTrigger.m_Data = triggers;
    ddf.m_GamepadTrigger.m_Count = DM_ARRAY_SIZE(triggers);
    dmInput::HBinding binding = dmInput::NewBinding(m_Context);
    dmInput::SetBinding(binding, &ddf);
    dmInput::GamepadBinding* gamepad = binding->m_GamepadBindings[0];
    dmHID::Update(m_HidContext);
    dmHID::SetGamepadButton(gamepad->m_Gamepad, button.m_Index, true);
    dmHID::SetGamepadAxis(gamepad->m_Gamepad, axis, 0.5f);
    dmHID::SetGamepadAxis(gamepad->m_Gamepad, idle.m_Index, -1.0f);
    dmHID::SetGamepadAxis(gamepad->m_Gamepad, held.m_Index, 1.0f);
    dmInput::UpdateBinding(binding, m_DT);
    ASSERT_TRUE(dmInput::Pressed(gamepad, dmHashString64("button")));
    ASSERT_EQ(0.5f, dmInput::GetValue(gamepad, dmHashString64("axis")));
    ASSERT_EQ(0.0f, dmInput::GetValue(gamepad, dmHashString64("idle")));
    ASSERT_TRUE(dmInput::Pressed(gamepad, dmHashString64("held")));

    dmHID::SetGamepadButton(gamepad->m_Gamepad, button.m_Index, false);
    dmHID::SetGamepadAxis(gamepad->m_Gamepad, axis, 0.0f);
    dmHID::SetGamepadAxis(gamepad->m_Gamepad, idle.m_Index, 0.0f);
    dmHID::SetGamepadAxis(gamepad->m_Gamepad, held.m_Index, 0.0f);
    dmHID::TestSetGamepadConnected(gamepad->m_Gamepad, false);
    dmHID::SetGamepadConnectivity(m_HidContext, 0, false);
    dmInput::UpdateBinding(binding, m_DT);
    EXPECT_TRUE(dmInput::Released(gamepad, dmHashString64("button")));
    EXPECT_EQ(0.0f, dmInput::GetValue(gamepad, dmHashString64("idle")));
    EXPECT_EQ(0.0f, dmInput::GetValue(gamepad, dmHashString64("held")));
    EXPECT_TRUE(dmInput::Released(gamepad, dmHashString64("held")));
    EXPECT_TRUE(gamepad->m_Actions.Get(dmHashString64("axis"))->m_Dirty);
    EXPECT_TRUE(gamepad->m_Actions.Get(dmHashString64("disconnected"))->m_GamepadDisconnected);

    dmInput::UpdateBinding(binding, m_DT);
    EXPECT_FALSE(dmInput::Released(gamepad, dmHashString64("button")));
    dmInput::ActionIterator iterator = dmInput::IterateActions(m_Context);
    EXPECT_FALSE(dmInput::ActionIterateNext(&iterator));
    dmInput::DeleteBinding(binding);
}

// A cleared DirectInput trigger must release once. The same raw zero is a half-press after reacquisition.
TEST_F(InputTest, GamepadLostTriggerSample)
{
    dmInputDDF::GamepadTrigger trigger = { dmInputDDF::GAMEPAD_LTRIGGER, "trigger" };
    dmInputDDF::InputBinding ddf = {};
    ddf.m_GamepadTrigger.m_Data = &trigger;
    ddf.m_GamepadTrigger.m_Count = 1;
    dmInput::GamepadConfig* map = GetGamepadConfigForLookup(m_Context, dmHashString32("null_device"));
    dmInput::GamepadInput& axis = map->m_Inputs[trigger.m_Input];
    axis.m_Type = dmInputDDF::GAMEPAD_TYPE_AXIS;
    axis.m_Index = 3;
    axis.m_Scale = 1;
    dmInput::HBinding binding = dmInput::NewBinding(m_Context);
    dmInput::SetBinding(binding, &ddf);
    dmInput::GamepadBinding* gamepad = binding->m_GamepadBindings[0];
    const dmhash_t id = dmHashString64("trigger");
    dmHID::Update(m_HidContext);
    dmHID::SetGamepadAxis(gamepad->m_Gamepad, axis.m_Index, 1.0f);
    dmInput::UpdateBinding(binding, m_DT);
    ASSERT_TRUE(dmInput::Pressed(gamepad, id));

    dmHID::SetGamepadAxis(gamepad->m_Gamepad, axis.m_Index, 0.0f);
    dmHID::TestSetGamepadInputLost(gamepad->m_Gamepad, true);
    dmInput::UpdateBinding(binding, m_DT);
    EXPECT_TRUE(dmInput::Released(gamepad, id));
    EXPECT_EQ(0.0f, dmInput::GetValue(gamepad, id));
    dmInput::UpdateBinding(binding, m_DT);
    dmInput::ActionIterator iterator = dmInput::IterateActions(m_Context);
    EXPECT_FALSE(dmInput::ActionIterateNext(&iterator));

    dmHID::TestSetGamepadInputLost(gamepad->m_Gamepad, false);
    dmInput::UpdateBinding(binding, m_DT);
    EXPECT_EQ(0.5f, dmInput::GetValue(gamepad, id));
    dmInput::DeleteBinding(binding);
}

// A second, idle button on the same action must not hide an analog reset when a sample is lost.
TEST_F(InputTest, GamepadMixedActionReset)
{
    dmInput::GamepadConfig* map = GetGamepadConfigForLookup(m_Context, dmHashString32("null_device"));
    dmInput::GamepadInput& axis = map->m_Inputs[dmInputDDF::GAMEPAD_LTRIGGER];
    axis.m_Type = dmInputDDF::GAMEPAD_TYPE_AXIS;
    axis.m_Index = 3;
    axis.m_Scale = 1;
    dmInput::GamepadInput& button = map->m_Inputs[dmInputDDF::GAMEPAD_RPAD_DOWN];
    button.m_Type = dmInputDDF::GAMEPAD_TYPE_BUTTON;
    button.m_Index = 0;
    for (unsigned order = 0; order < 2; ++order)
    {
        dmInputDDF::GamepadTrigger triggers[2] = {};
        triggers[order] = { dmInputDDF::GAMEPAD_LTRIGGER, "aim" };
        triggers[1 - order] = { dmInputDDF::GAMEPAD_RPAD_DOWN, "aim" };
        dmInputDDF::InputBinding ddf = {};
        ddf.m_GamepadTrigger.m_Data = triggers;
        ddf.m_GamepadTrigger.m_Count = DM_ARRAY_SIZE(triggers);
        dmInput::HBinding binding = dmInput::NewBinding(m_Context);
        dmInput::SetBinding(binding, &ddf);
        dmInput::GamepadBinding* gamepad = binding->m_GamepadBindings[0];
        const dmhash_t id = dmHashString64("aim");
        dmHID::Update(m_HidContext);
        dmHID::SetGamepadAxis(gamepad->m_Gamepad, axis.m_Index, 0.0f);
        dmInput::UpdateBinding(binding, m_DT);
        ASSERT_EQ(0.5f, dmInput::GetValue(gamepad, id));

        dmHID::TestSetGamepadInputLost(gamepad->m_Gamepad, true);
        dmInput::UpdateBinding(binding, m_DT);
        dmInput::ActionIterator iterator = dmInput::IterateActions(m_Context);
        uint32_t resets = 0;
        while (dmInput::ActionIterateNext(&iterator))
        {
            const dmInput::InputAction* action = dmInput::GetInputAction(&iterator);
            resets += action->m_ActionId == id && action->m_Value == 0.0f;
        }

        EXPECT_EQ(1U, resets);
        dmInput::UpdateBinding(binding, m_DT);
        iterator = dmInput::IterateActions(m_Context);
        EXPECT_FALSE(dmInput::ActionIterateNext(&iterator));
        dmHID::TestSetGamepadInputLost(gamepad->m_Gamepad, false);
        dmInput::DeleteBinding(binding);
    }
}

void InputTest::CheckGamepadReplacement(const char* disconnect_action)
{
    dmInputDDF::GamepadTrigger triggers[] = {
        { dmInputDDF::GAMEPAD_RPAD_DOWN, "button" },
        { dmInputDDF::GAMEPAD_LSTICK_UP, "axis" },
        { dmInputDDF::GAMEPAD_CONNECTED, "connected" },
        { dmInputDDF::GAMEPAD_DISCONNECTED, disconnect_action },
    };
    dmInput::GamepadConfig* map = GetGamepadConfigForLookup(m_Context, dmHashString32("null_device"));
    dmInput::GamepadInput& button = map->m_Inputs[dmInputDDF::GAMEPAD_RPAD_DOWN];
    button.m_Type = dmInputDDF::GAMEPAD_TYPE_BUTTON;
    button.m_Index = 0;
    const uint32_t axis = map->m_Inputs[dmInputDDF::GAMEPAD_LSTICK_UP].m_Index;
    dmInputDDF::InputBinding ddf = {};
    ddf.m_GamepadTrigger.m_Data = triggers;
    ddf.m_GamepadTrigger.m_Count = DM_ARRAY_SIZE(triggers);
    dmInput::HBinding binding = dmInput::NewBinding(m_Context);
    dmInput::SetBinding(binding, &ddf);
    dmInput::GamepadBinding* gamepad = binding->m_GamepadBindings[0];
    dmHID::Update(m_HidContext);
    dmHID::SetGamepadButton(gamepad->m_Gamepad, button.m_Index, true);
    dmHID::SetGamepadAxis(gamepad->m_Gamepad, axis, 0.5f);
    dmInput::UpdateBinding(binding, m_DT);
    ASSERT_TRUE(dmInput::Pressed(gamepad, dmHashString64("button")));
    gamepad->m_DeviceNameHash = dmHashString64("Old controller");

    // Native HID calls the binding callback before publishing each connection change.
    dmInput::GamepadConnectivityCallback(0, false, m_Context);
    dmHID::SetGamepadConnectivity(m_HidContext, 0, false);
    dmHID::TestSetGamepadConnected(gamepad->m_Gamepad, false);
    dmInput::GamepadConnectivityCallback(0, true, m_Context);
    dmHID::SetGamepadConnectivity(m_HidContext, 0, true);
    dmHID::TestSetGamepadConnected(gamepad->m_Gamepad, true);
    dmHID::SetGamepadAxis(gamepad->m_Gamepad, axis, 0.0f);
    // The replacement holds the same button. Both edges must reach the game.
    dmInput::UpdateBinding(binding, m_DT);
    dmInput::ActionIterator iterator = dmInput::IterateActions(m_Context);
    uint32_t released = 0, centered = 0, disconnected = 0, pressed = 0, connected = 0;
    while (dmInput::ActionIterateNext(&iterator))
    {
        const dmInput::InputAction* action = dmInput::GetInputAction(&iterator);
        if (action->m_GamepadNameHash == dmHashString64("Old controller"))
        {
            EXPECT_FALSE(connected || pressed);
            released += action->m_ActionId == dmHashString64("button") && action->m_Released;
            centered += action->m_ActionId == dmHashString64("axis") && action->m_Value == 0.0f;
            if (action->m_GamepadDisconnected)
            {
                EXPECT_EQ(1U, released);
                EXPECT_EQ(1U, centered);
                ++disconnected;
            }
        }
        else
        {
            EXPECT_EQ(1U, disconnected);
            EXPECT_EQ(dmHashString64("null_device"), action->m_GamepadNameHash);
            pressed += action->m_ActionId == dmHashString64("button") && action->m_Pressed;
            connected += action->m_GamepadConnected;
        }
    }

    EXPECT_EQ(1U, released);
    EXPECT_EQ(1U, centered);
    EXPECT_EQ(1U, disconnected);
    EXPECT_EQ(1U, pressed);
    EXPECT_EQ(1U, connected);

    dmHID::SetGamepadButton(gamepad->m_Gamepad, button.m_Index, false);
    dmInput::UpdateBinding(binding, m_DT);
    iterator = dmInput::IterateActions(m_Context);
    ASSERT_TRUE(dmInput::ActionIterateNext(&iterator));
    EXPECT_TRUE(dmInput::ActionIsReleased(&iterator));
    EXPECT_EQ(dmHashString64("null_device"), dmInput::ActionGetGamepadNameHash(&iterator));
    EXPECT_FALSE(dmInput::ActionIterateNext(&iterator));
    dmInput::DeleteBinding(binding);
}

// Replacing a controller between updates must deliver its releases and disconnect before the new pad's first sample.
TEST_F(InputTest, GamepadReplacementBetweenUpdates)
{
    CheckGamepadReplacement("disconnected");
}

// Changing the action's hash bucket must not move the disconnect ahead of either release.
TEST_F(InputTest, GamepadReplacementDisconnectOrder)
{
    CheckGamepadReplacement("disconnect");
}

// Reusing a slot must update the unknown flag on both connection and raw actions, even without a callback.
TEST_F(InputTest, GamepadUnknownFollowsMapping)
{
    dmInputDDF::GamepadTrigger triggers[] = {
        { dmInputDDF::GAMEPAD_CONNECTED, "connected" },
        { dmInputDDF::GAMEPAD_RAW, "raw" },
    };
    dmInputDDF::InputBinding ddf = {};
    ddf.m_GamepadTrigger.m_Data = triggers;
    ddf.m_GamepadTrigger.m_Count = DM_ARRAY_SIZE(triggers);
    dmInput::HBinding binding = dmInput::NewBinding(m_Context);
    dmInput::SetBinding(binding, &ddf);
    dmInput::GamepadBinding* gamepad = binding->m_GamepadBindings[0];
    dmHID::Update(m_HidContext);
    dmInput::UpdateBinding(binding, m_DT);

    // The null device has a fixed name. Remove its mapping to simulate an unknown replacement.
    const uint32_t device = dmHashString32("null_device");
    const uint32_t config = *GetGamepadConfigIndexForLookup(m_Context, device);
    m_Context->m_GamepadMaps.Erase(device);
    dmInput::GamepadConnectivityCallback(0, true, m_Context);
    dmHID::SetGamepadConnectivity(m_HidContext, 0, true);
    dmInput::UpdateBinding(binding, m_DT);
    EXPECT_TRUE(gamepad->m_Actions.Get(dmHashString64("connected"))->m_GamepadConnected);
    EXPECT_TRUE(gamepad->m_Actions.Get(dmHashString64("connected"))->m_GamepadUnknown);
    EXPECT_TRUE(gamepad->m_Actions.Get(dmHashString64("raw"))->m_HasGamepadPacket);
    EXPECT_TRUE(gamepad->m_Actions.Get(dmHashString64("raw"))->m_GamepadUnknown);

    // Let polling detect the mapped controller returning after a disconnected frame.
    dmHID::TestSetGamepadConnected(gamepad->m_Gamepad, false);
    dmHID::SetGamepadConnectivity(m_HidContext, 0, false);
    dmInput::UpdateBinding(binding, m_DT);
    m_Context->m_GamepadMaps.Put(device, config);
    dmHID::Update(m_HidContext);
    dmHID::SetGamepadConnectivity(m_HidContext, 0, true);
    dmInput::UpdateBinding(binding, m_DT);
    EXPECT_TRUE(gamepad->m_Actions.Get(dmHashString64("connected"))->m_GamepadConnected);
    EXPECT_FALSE(gamepad->m_Actions.Get(dmHashString64("connected"))->m_GamepadUnknown);
    EXPECT_TRUE(gamepad->m_Actions.Get(dmHashString64("raw"))->m_HasGamepadPacket);
    EXPECT_FALSE(gamepad->m_Actions.Get(dmHashString64("raw"))->m_GamepadUnknown);
    dmInput::DeleteBinding(binding);
}

// A cached name hash survives device removal and refreshes when the same slot reconnects.
TEST_F(InputTest, GamepadNameHashSurvivesDisconnect)
{
    dmInputDDF::GamepadTrigger triggers[] = {
        { dmInputDDF::GAMEPAD_CONNECTED, "connected" },
        { dmInputDDF::GAMEPAD_DISCONNECTED, "disconnected" },
    };
    dmInputDDF::InputBinding ddf = {};
    ddf.m_GamepadTrigger.m_Data = triggers;
    ddf.m_GamepadTrigger.m_Count = DM_ARRAY_SIZE(triggers);
    dmInput::HBinding binding = dmInput::NewBinding(m_Context);
    dmInput::SetBinding(binding, &ddf);
    ASSERT_EQ((dmhash_t)0, dmInput::GetGamepadNameHash(binding, 0));
    ASSERT_EQ((dmhash_t)0, dmInput::GetGamepadNameHash(binding, dmHID::MAX_GAMEPAD_COUNT));

    dmHID::SetGamepadConnectivity(m_HidContext, 0, true);
    dmHID::Update(m_HidContext);
    dmInput::UpdateBinding(binding, m_DT);
    ASSERT_EQ(dmHashString64("null_device"), dmInput::GetGamepadNameHash(binding, 0));

    dmInput::GamepadBinding* gamepad = binding->m_GamepadBindings[0];
    // The null backend's live name is fixed; model a different departed device's cached hash.
    gamepad->m_DeviceNameHash = dmHashString64("Departed controller");
    dmHID::TestSetGamepadConnected(gamepad->m_Gamepad, false);
    dmHID::SetGamepadConnectivity(m_HidContext, 0, false);
    dmInput::UpdateBinding(binding, m_DT);
    ASSERT_EQ(dmHashString64("Departed controller"), dmInput::GetGamepadNameHash(binding, 0));
    ASSERT_TRUE(gamepad->m_Actions.Get(dmHashString64("disconnected"))->m_GamepadDisconnected);
    dmInput::UpdateBinding(binding, m_DT);
    ASSERT_EQ(dmHashString64("Departed controller"), dmInput::GetGamepadNameHash(binding, 0));

    dmHID::Update(m_HidContext);
    dmInput::GamepadConnectivityCallback(0, true, m_Context);
    dmHID::SetGamepadConnectivity(m_HidContext, 0, true);
    dmInput::UpdateBinding(binding, m_DT);
    ASSERT_EQ(dmHashString64("null_device"), dmInput::GetGamepadNameHash(binding, 0));
    dmInput::DeleteBinding(binding);
}

TEST_F(InputTest, GamepadStickEventNotContainsGamepadName)
{
    dmInput::HBinding binding = dmInput::NewBinding(m_Context);
    dmInput::SetBinding(binding, m_TestDDF);

    dmInput::GamepadConfig* map = GetGamepadConfigForLookup(m_Context, dmHashString32("null_device"));
    ASSERT_NE((void*)0x0, (void*)map);

    dmHID::SetGamepadAxis(binding->m_GamepadBindings[0]->m_Gamepad, map->m_Inputs[dmInputDDF::GAMEPAD_LSTICK_UP].m_Index, 1.0f);
    dmHID::Update(m_HidContext);
    dmInput::UpdateBinding(binding, m_DT);

    dmhash_t action_id = dmHashString64("GAMEPAD_LSTICK_UP");
    ASSERT_EQ(1.0f, dmInput::GetValue(binding->m_GamepadBindings[0], action_id));
    ASSERT_TRUE(dmInput::Pressed(binding->m_GamepadBindings[0], action_id));
    ASSERT_FALSE(dmInput::Released(binding->m_GamepadBindings[0], action_id));
    ASSERT_FALSE(binding->m_GamepadBindings[0]->m_Actions.Get(action_id)->m_GamepadConnected);
    ASSERT_STREQ(binding->m_GamepadBindings[0]->m_Actions.Get(action_id)->m_Text, "");
    ASSERT_EQ(binding->m_GamepadBindings[0]->m_Actions.Get(action_id)->m_Count, 0);

    dmInput::DeleteBinding(binding);
}

TEST_F(InputTest, Touch)
{
    // Create new contexts to avoid mouse interference
    dmHID::NewContextParams hid_params;
    hid_params.m_IgnoreMouse = true;
    dmHID::HContext hid_context = dmHID::NewContext(hid_params);
    ASSERT_TRUE(dmHID::Init(hid_context));
    dmInput::NewContextParams input_params;
    input_params.m_HidContext = hid_context;
    input_params.m_RepeatDelay = 0.5f;
    input_params.m_RepeatInterval = 0.2f;
    input_params.m_GamepadDeadZone = 0.2f;
    dmInput::HContext context = dmInput::NewContext(input_params);

    dmHID::HTouchDevice device = dmHID::GetTouchDevice(hid_context, 0);

    dmInput::HBinding binding = dmInput::NewBinding(context);
    dmInput::SetBinding(binding, m_TestDDF);

    dmHID::Update(hid_context);
    dmInput::UpdateBinding(binding, m_DT);

    ASSERT_TRUE(dmHID::IsTouchDeviceConnected(device));

    dmhash_t touch_1_id = dmHashString64("TOUCH_1");
    dmhash_t touch_2_id = dmHashString64("TOUCH_2");

    const dmInput::Action* action = dmInput::GetAction(binding, touch_1_id);
    ASSERT_NE((void*)0, (void*)action);
    ASSERT_EQ(0.0f, action->m_Value);
    ASSERT_FALSE(action->m_PositionSet);
    action = dmInput::GetAction(binding, touch_2_id);
    ASSERT_NE((void*)0, (void*)action);
    ASSERT_EQ(0.0f, action->m_Value);
    ASSERT_FALSE(action->m_PositionSet);

    dmHID::AddTouch(device, 0, 1, 0, dmHID::PHASE_MOVED);
    dmHID::AddTouch(device, 2, 3, 1, dmHID::PHASE_MOVED);

    dmHID::Update(hid_context);
    dmInput::UpdateBinding(binding, m_DT);

    action = dmInput::GetAction(binding, touch_1_id);
    ASSERT_EQ(1.0f, action->m_Value);
    ASSERT_TRUE(action->m_Pressed);
    ASSERT_FALSE(action->m_Released);
    ASSERT_FALSE(action->m_Repeated);
    ASSERT_TRUE(action->m_PositionSet);
    ASSERT_EQ(0, action->m_X);
    ASSERT_EQ(1, action->m_Y);
    ASSERT_EQ(0, action->m_DX);
    ASSERT_EQ(0, action->m_DY);
    ASSERT_EQ(0, action->m_Touch[0].m_X);
    ASSERT_EQ(1, action->m_Touch[0].m_Y);

    action = dmInput::GetAction(binding, touch_2_id);
    ASSERT_EQ(1.0f, action->m_Value);
    ASSERT_TRUE(action->m_Pressed);
    ASSERT_FALSE(action->m_Released);
    ASSERT_FALSE(action->m_Repeated);
    ASSERT_TRUE(action->m_PositionSet);
    ASSERT_EQ(2, action->m_Touch[1].m_X);
    ASSERT_EQ(3, action->m_Touch[1].m_Y);

    dmHID::ClearTouches(device);
    dmHID::AddTouch(device, 4, 5, 0, dmHID::PHASE_MOVED);
    dmHID::AddTouch(device, 6, 7, 1, dmHID::PHASE_MOVED);

    dmHID::Update(hid_context);
    dmInput::UpdateBinding(binding, m_DT);

    action = dmInput::GetAction(binding, touch_1_id);
    ASSERT_EQ(1.0f, action->m_Value);
    ASSERT_FALSE(action->m_Pressed);
    ASSERT_FALSE(action->m_Released);
    ASSERT_TRUE(action->m_PositionSet);
    ASSERT_EQ(4, action->m_Touch[0].m_X);
    ASSERT_EQ(5, action->m_Touch[0].m_Y);

    action = dmInput::GetAction(binding, touch_2_id);
    ASSERT_EQ(1.0f, action->m_Value);
    ASSERT_FALSE(action->m_Pressed);
    ASSERT_FALSE(action->m_Released);
    ASSERT_TRUE(action->m_PositionSet);
    ASSERT_EQ(6, action->m_Touch[1].m_X);
    ASSERT_EQ(7, action->m_Touch[1].m_Y);

    dmHID::ClearTouches(device);

    dmHID::Update(hid_context);
    dmInput::UpdateBinding(binding, m_DT);

    action = dmInput::GetAction(binding, touch_1_id);
    ASSERT_EQ(0.0f, action->m_Value);
    ASSERT_FALSE(action->m_Pressed);
    ASSERT_TRUE(action->m_Released);
    ASSERT_FALSE(action->m_PositionSet);

    action = dmInput::GetAction(binding, touch_2_id);
    ASSERT_EQ(0.0f, action->m_Value);
    ASSERT_FALSE(action->m_Pressed);
    ASSERT_TRUE(action->m_Released);
    ASSERT_FALSE(action->m_PositionSet);

    dmInput::DeleteBinding(binding);

    // Destroy contexts
    dmInput::DeleteContext(context);
    dmHID::Final(hid_context);
    dmHID::DeleteContext(hid_context);
}

TEST_F(InputTest, TouchPhases)
{
    // Create new contexts to avoid mouse interference
    dmHID::NewContextParams hid_params;
    hid_params.m_IgnoreMouse = true;
    dmHID::HContext hid_context = dmHID::NewContext(hid_params);
    ASSERT_TRUE(dmHID::Init(hid_context));
    dmInput::NewContextParams input_params;
    input_params.m_HidContext = hid_context;
    input_params.m_RepeatDelay = 0.5f;
    input_params.m_RepeatInterval = 0.2f;
    input_params.m_GamepadDeadZone = 0.2f;
    dmInput::HContext context = dmInput::NewContext(input_params);

    dmHID::HTouchDevice device = dmHID::GetTouchDevice(hid_context, 0);

    dmInput::HBinding binding = dmInput::NewBinding(context);
    dmInput::SetBinding(binding, m_TestDDF);

    dmHID::Update(hid_context);
    dmInput::UpdateBinding(binding, m_DT);

    ASSERT_TRUE(dmHID::IsTouchDeviceConnected(device));

    dmhash_t touch_action_id = dmHashString64("TOUCH_1");

    const dmInput::Action* action = dmInput::GetAction(binding, touch_action_id);
    ASSERT_NE((void*)0, (void*)action);
    ASSERT_EQ(0.0f, action->m_Value);
    ASSERT_EQ(0, action->m_Count);
    ASSERT_FALSE(action->m_PositionSet);

    // Step 1: Both touches began
    dmHID::AddTouch(device, 0, 1, 0, dmHID::PHASE_BEGAN);
    dmHID::AddTouch(device, 2, 3, 1, dmHID::PHASE_BEGAN);

    dmHID::Update(hid_context);
    dmInput::UpdateBinding(binding, m_DT);

    action = dmInput::GetAction(binding, touch_action_id);
    ASSERT_EQ(1.0f, action->m_Value);
    ASSERT_EQ(2, action->m_Count);
    ASSERT_TRUE(action->m_Pressed);
    ASSERT_FALSE(action->m_Released);
    ASSERT_FALSE(action->m_Repeated);
    ASSERT_TRUE(action->m_PositionSet);
    ASSERT_EQ(0, action->m_X);
    ASSERT_EQ(1, action->m_Y);
    ASSERT_EQ(0, action->m_DX);
    ASSERT_EQ(0, action->m_DY);

    // Touch id: 0
    {
        ASSERT_EQ(0, action->m_Touch[0].m_X);
        ASSERT_EQ(1, action->m_Touch[0].m_Y);
        ASSERT_EQ(0, action->m_Touch[0].m_Id);
        ASSERT_EQ(dmHID::PHASE_BEGAN, action->m_Touch[0].m_Phase);
    }

    // Touch id: 1
    {
        ASSERT_EQ(2, action->m_Touch[1].m_X);
        ASSERT_EQ(3, action->m_Touch[1].m_Y);
        ASSERT_EQ(1, action->m_Touch[1].m_Id);
        ASSERT_EQ(dmHID::PHASE_BEGAN, action->m_Touch[1].m_Phase);
    }

    dmHID::ClearTouches(device);

    // Step 2: Touch 1 ended, while touch 0 moved
    dmHID::AddTouch(device, 4, 5, 1, dmHID::PHASE_ENDED);
    dmHID::AddTouch(device, 6, 7, 0, dmHID::PHASE_MOVED);

    dmHID::Update(hid_context);
    dmInput::UpdateBinding(binding, m_DT);

    action = dmInput::GetAction(binding, touch_action_id);
    ASSERT_EQ(1.0f, action->m_Value);
    ASSERT_EQ(2, action->m_Count);
    ASSERT_FALSE(action->m_Pressed);
    ASSERT_FALSE(action->m_Released);
    ASSERT_TRUE(action->m_PositionSet);

    // Touch id: 1
    {
        ASSERT_EQ(4, action->m_Touch[0].m_X);
        ASSERT_EQ(5, action->m_Touch[0].m_Y);
        ASSERT_EQ(1, action->m_Touch[0].m_Id);
        ASSERT_EQ(dmHID::PHASE_ENDED, action->m_Touch[0].m_Phase);
    }

    // Touch id: 0
    {
        ASSERT_EQ(6, action->m_Touch[1].m_X);
        ASSERT_EQ(7, action->m_Touch[1].m_Y);
        ASSERT_EQ(0, action->m_Touch[1].m_Id);
        ASSERT_EQ(dmHID::PHASE_MOVED, action->m_Touch[1].m_Phase);
    }

    dmHID::ClearTouches(device);

    // Step 3: Touch 0 ended
    dmHID::AddTouch(device, 6, 7, 0, dmHID::PHASE_ENDED);

    dmHID::Update(hid_context);
    dmInput::UpdateBinding(binding, m_DT);

    action = dmInput::GetAction(binding, touch_action_id);
    ASSERT_EQ(0.0f, action->m_Value);
    ASSERT_EQ(1, action->m_Count);
    ASSERT_FALSE(action->m_Pressed);
    ASSERT_TRUE(action->m_Released);
    ASSERT_TRUE(action->m_PositionSet);

    // Touch id: 0
    {
        ASSERT_EQ(6, action->m_Touch[0].m_X);
        ASSERT_EQ(7, action->m_Touch[0].m_Y);
        ASSERT_EQ(0, action->m_Touch[0].m_Id);
        ASSERT_EQ(dmHID::PHASE_ENDED, action->m_Touch[0].m_Phase);
    }

    dmHID::ClearTouches(device);

    dmHID::Update(hid_context);
    dmInput::UpdateBinding(binding, m_DT);

    action = dmInput::GetAction(binding, touch_action_id);
    ASSERT_EQ(0.0f, action->m_Value);
    ASSERT_EQ(0, action->m_Count);
    ASSERT_FALSE(action->m_Pressed);
    ASSERT_FALSE(action->m_Released);
    ASSERT_FALSE(action->m_PositionSet);

    dmInput::DeleteBinding(binding);

    // Destroy contexts
    dmInput::DeleteContext(context);
    dmHID::Final(hid_context);
    dmHID::DeleteContext(hid_context);
}

void ActionCallback(dmhash_t action_id, dmInput::Action* action, void* user_data)
{
    float* value = (float*)user_data;
    *value = action->m_Value;
}

#if DM_HAVE_KEYBOARD_SUPPORT
TEST_F(InputTest, ForEachActive)
{
    dmInput::HBinding binding = dmInput::NewBinding(m_Context);
    dmInput::SetBinding(binding, m_TestDDF);

    dmHID::HKeyboard keyboard = dmHID::GetKeyboard(m_HidContext, 0);

    dmHID::Update(m_HidContext);
    dmInput::UpdateBinding(binding, m_DT);

    float value = 0.0f;

    dmInput::ForEachActive(binding, ActionCallback, &value);

    ASSERT_EQ(0.0f, value);

    dmHID::SetKey(keyboard, dmHID::KEY_0, true);

    dmHID::Update(m_HidContext);
    dmInput::UpdateBinding(binding, m_DT);

    dmInput::ForEachActive(binding, ActionCallback, &value);
    ASSERT_EQ(1.0f, value);

    // Enumerating the same update again must leave its repeat event intact.
    const dmhash_t key = dmHashString64("KEY_0");
    dmInput::UpdateBinding(binding, 0.5f);
    ASSERT_TRUE(dmInput::Repeated(binding, key));
    dmInput::ForEachActive(binding, ActionCallback, &value);
    ASSERT_TRUE(dmInput::Repeated(binding, key));

    // The full 0.2 s interval must still elapse before the next repeat.
    dmInput::UpdateBinding(binding, 0.1f);
    ASSERT_FALSE(dmInput::Repeated(binding, key));
    dmInput::UpdateBinding(binding, 0.1f);
    ASSERT_TRUE(dmInput::Repeated(binding, key));

    dmInput::DeleteBinding(binding);
}

TEST_F(InputTest, Combinations)
{
    dmInput::HBinding binding = dmInput::NewBinding(m_Context);
    dmInput::SetBinding(binding, m_ComboDDF);

    dmHID::HKeyboard keyboard = dmHID::GetKeyboard(m_HidContext, 0);

    dmhash_t action0 = dmHashString64("Action0");
    dmhash_t action1 = dmHashString64("Action1");

    dmHID::SetKey(keyboard, dmHID::KEY_0, true);

    dmHID::Update(m_HidContext);
    dmInput::UpdateBinding(binding, m_DT);

    ASSERT_EQ(1.0f, dmInput::GetValue(binding, action0));
    ASSERT_EQ(1.0f, dmInput::GetValue(binding, action1));

    dmHID::SetKey(keyboard, dmHID::KEY_0, false);
    dmHID::SetKey(keyboard, dmHID::KEY_1, true);

    dmHID::Update(m_HidContext);
    dmInput::UpdateBinding(binding, m_DT);

    ASSERT_EQ(1.0f, dmInput::GetValue(binding, action0));
    ASSERT_EQ(1.0f, dmInput::GetValue(binding, action1));

    dmInput::DeleteBinding(binding);
}
#endif // DM_HAVE_KEYBOARD_SUPPORT

TEST_F(InputTest, DeadZone)
{
    dmInput::HBinding binding = dmInput::NewBinding(m_Context);
    dmInput::SetBinding(binding, m_TestDDF);

    dmhash_t action_id = dmHashString64("GAMEPAD_LSTICK_UP");
    dmInputDDF::Gamepad input = dmInputDDF::GAMEPAD_LSTICK_UP;

    dmInput::GamepadConfig* config = GetGamepadConfigForLookup(m_Context, dmHashString32("null_device"));
    ASSERT_NE((void*)0x0, (void*)config);

    uint32_t index = config->m_Inputs[input].m_Index;

    dmHID::SetGamepadAxis(binding->m_GamepadBindings[0]->m_Gamepad, index, 0.05f);

    dmHID::Update(m_HidContext);
    dmInput::UpdateBinding(binding, m_DT);

    ASSERT_EQ(0.0f, dmInput::GetValue(binding->m_GamepadBindings[0], action_id));

    dmHID::SetGamepadAxis(binding->m_GamepadBindings[0]->m_Gamepad, index, 0.1f);

    dmHID::Update(m_HidContext);
    dmInput::UpdateBinding(binding, m_DT);

    ASSERT_EQ(0.0f, dmInput::GetValue(binding->m_GamepadBindings[0], action_id));

    dmHID::SetGamepadAxis(binding->m_GamepadBindings[0]->m_Gamepad, index, 1.0f);

    dmHID::Update(m_HidContext);
    dmInput::UpdateBinding(binding, m_DT);

    ASSERT_EQ(1.0f, dmInput::GetValue(binding->m_GamepadBindings[0], action_id));

    dmInput::DeleteBinding(binding);
}

// A stick direction assigned to button 4 must not apply the stick dead zone to trigger axis 4.
TEST_F(InputTest, StickButtonDoesNotFilterTrigger)
{
    dmInput::GamepadConfig* map = GetGamepadConfigForLookup(m_Context, dmHashString32("null_device"));
    ASSERT_TRUE(map);
    dmInput::GamepadInput& left = map->m_Inputs[dmInputDDF::GAMEPAD_LSTICK_LEFT];
    left.m_Type = dmInputDDF::GAMEPAD_TYPE_BUTTON;
    left.m_Index = 4;
    const dmInput::GamepadInput& right = map->m_Inputs[dmInputDDF::GAMEPAD_LSTICK_RIGHT];
    dmInput::GamepadInput& trigger = map->m_Inputs[dmInputDDF::GAMEPAD_LTRIGGER];
    trigger.m_Type = dmInputDDF::GAMEPAD_TYPE_AXIS;
    trigger.m_Index = 4;
    trigger.m_Scale = 1;

    dmInputDDF::GamepadTrigger triggers[] = {
        { dmInputDDF::GAMEPAD_LSTICK_RIGHT, "right" },
        { dmInputDDF::GAMEPAD_LTRIGGER, "trigger" },
    };
    dmInputDDF::InputBinding ddf = {};
    ddf.m_GamepadTrigger.m_Data = triggers;
    ddf.m_GamepadTrigger.m_Count = DM_ARRAY_SIZE(triggers);
    dmInput::HBinding binding = dmInput::NewBinding(m_Context);
    dmInput::SetBinding(binding, &ddf);
    dmInput::GamepadBinding* gamepad = binding->m_GamepadBindings[0];
    dmHID::Update(m_HidContext);
    // The test pad uses negative X for right. Both samples are inside its 0.1 dead zone.
    dmHID::SetGamepadAxis(gamepad->m_Gamepad, right.m_Index, -0.0625f);
    dmHID::SetGamepadAxis(gamepad->m_Gamepad, trigger.m_Index, 0.0625f);
    dmInput::UpdateBinding(binding, m_DT);
    EXPECT_EQ(0.0f, dmInput::GetValue(gamepad, dmHashString64("right")));
    EXPECT_EQ(0.53125f, dmInput::GetValue(gamepad, dmHashString64("trigger")));
    dmInput::DeleteBinding(binding);
}

#if DM_HAVE_KEYBOARD_SUPPORT
// Holding either key from #10693 must repeat at the same rate as a single binding, even with extra mouse triggers.
TEST_F(InputTest, TestRepeat)
{
    dmInputDDF::KeyTrigger keys[] = {
        { dmInputDDF::KEY_LEFT, "debug" },
        { dmInputDDF::KEY_SPACE, "debug" },
        { dmInputDDF::KEY_LEFT, "left" },
        { dmInputDDF::KEY_SPACE, "space" },
        { dmInputDDF::KEY_LEFT, "mixed" },
        { dmInputDDF::KEY_SPACE, "mixed" },
    };
    dmInputDDF::MouseTrigger buttons[] = {
        { dmInputDDF::MOUSE_BUTTON_LEFT, "mixed" },
        { dmInputDDF::MOUSE_BUTTON_RIGHT, "mixed" },
    };
    dmInputDDF::InputBinding ddf = {};
    ddf.m_KeyTrigger.m_Data = keys;
    ddf.m_KeyTrigger.m_Count = DM_ARRAY_SIZE(keys);
    ddf.m_MouseTrigger.m_Data = buttons;
    ddf.m_MouseTrigger.m_Count = DM_ARRAY_SIZE(buttons);
    dmInput::HBinding binding = dmInput::NewBinding(m_Context);
    dmInput::SetBinding(binding, &ddf);
    dmHID::HKeyboard keyboard = dmHID::GetKeyboard(m_HidContext, 0);
    const dmhash_t debug = dmHashString64("debug");
    const dmHID::Key held_keys[] = { dmHID::KEY_LEFT, dmHID::KEY_SPACE };
    for (uint32_t i = 0; i < DM_ARRAY_SIZE(held_keys); ++i)
    {
        dmHID::SetKey(keyboard, held_keys[i], true);
        dmHID::Update(m_HidContext);
        ASSERT_EQ(0.0f, dmInput::GetValue(binding, debug));
        ASSERT_FALSE(dmInput::Repeated(binding, debug));

        // At 60 Hz the 0.5 s delay and 0.2 s interval give repeats 30 and 42 updates after the press.
        for (uint32_t frame = 0; frame < 44; ++frame)
        {
            dmInput::UpdateBinding(binding, m_DT);
            const bool repeated = frame == 30 || frame == 42;
            EXPECT_EQ(repeated, dmInput::Repeated(binding, debug));

            dmInput::ActionIterator iterator = dmInput::IterateActions(m_Context);
            uint32_t count = 0;
            while (dmInput::ActionIterateNext(&iterator))
            {
                ASSERT_EQ(frame == 0, dmInput::ActionIsPressed(&iterator));
                EXPECT_EQ(repeated, dmInput::ActionIsRepeated(&iterator));
                ++count;
            }

            ASSERT_EQ(3u, count); // The single key, debug and mixed actions.
        }

        dmHID::SetKey(keyboard, held_keys[i], false);
        dmHID::Update(m_HidContext);
        dmInput::UpdateBinding(binding, m_DT);
        ASSERT_TRUE(dmInput::Released(binding, debug));
        ASSERT_FALSE(dmInput::Repeated(binding, debug));
    }

    dmInput::DeleteBinding(binding);
}
#endif // DM_HAVE_KEYBOARD_SUPPORT

static dmInput::HBinding NewGamepadRepeatBinding(dmInput::HContext context)
{
    dmInputDDF::GamepadTrigger triggers[] = {
        { dmInputDDF::GAMEPAD_LSTICK_UP, "up" },
        { dmInputDDF::GAMEPAD_RSTICK_UP, "up" },
    };
    dmInputDDF::InputBinding ddf = {};
    ddf.m_GamepadTrigger.m_Data = triggers;
    ddf.m_GamepadTrigger.m_Count = DM_ARRAY_SIZE(triggers);
    dmInput::HBinding binding = dmInput::NewBinding(context);
    dmInput::SetBinding(binding, &ddf);
    return binding;
}

static void SetLeftStickUp(dmInput::HBinding binding, float value)
{
    dmInput::GamepadConfig* map = GetGamepadConfigForLookup(binding->m_Context, dmHashString32("null_device"));
    const uint32_t axis = map->m_Inputs[dmInputDDF::GAMEPAD_LSTICK_UP].m_Index;
    dmHID::SetGamepadAxis(binding->m_GamepadBindings[0]->m_Gamepad, axis, value);
    dmHID::Update(binding->m_Context->m_HidContext);
}

// Two stick directions bound to the same action must advance the gamepad's repeat timer only once per update.
TEST_F(InputTest, GamepadRepeat)
{
    dmInput::HBinding binding = NewGamepadRepeatBinding(m_Context);
    dmInput::HGamepadBinding gamepad = binding->m_GamepadBindings[0];
    dmInput::SetRepeat(m_Context, 0.05f, 0.1f);
    SetLeftStickUp(binding, 1.0f);
    const dmhash_t up = dmHashString64("up");
    for (uint32_t frame = 0; frame < 11; ++frame)
    {
        dmInput::UpdateBinding(binding, m_DT);
        ASSERT_EQ(frame == 3 || frame == 9, dmInput::Repeated(gamepad, up));
    }

    dmInput::DeleteBinding(binding);
}

// A partial tilt must not trigger a repeat before the first press.
TEST_F(InputTest, GamepadRepeatBeforePress)
{
    dmInput::HBinding binding = NewGamepadRepeatBinding(m_Context);
    dmInput::HGamepadBinding gamepad = binding->m_GamepadBindings[0];
    const dmhash_t up = dmHashString64("up");

    SetLeftStickUp(binding, 0.5f);
    dmInput::UpdateBinding(binding, m_DT);
    ASSERT_EQ(0.5f, dmInput::GetValue(gamepad, up));
    ASSERT_FALSE(dmInput::Pressed(gamepad, up));
    ASSERT_FALSE(dmInput::Repeated(gamepad, up));

    dmInput::DeleteBinding(binding);
}

// Dropping below the press threshold when the first repeat is due must only release the action.
TEST_F(InputTest, GamepadRepeatOnRelease)
{
    dmInput::HBinding binding = NewGamepadRepeatBinding(m_Context);
    dmInput::HGamepadBinding gamepad = binding->m_GamepadBindings[0];
    const dmhash_t up = dmHashString64("up");

    SetLeftStickUp(binding, 1.0f);
    for (uint32_t frame = 0; frame < 30; ++frame)
    {
        dmInput::UpdateBinding(binding, m_DT);
        ASSERT_EQ(frame == 0, dmInput::Pressed(gamepad, up));
        ASSERT_FALSE(dmInput::Repeated(gamepad, up));
    }

    SetLeftStickUp(binding, 0.5f);
    dmInput::UpdateBinding(binding, m_DT);
    ASSERT_EQ(0.5f, dmInput::GetValue(gamepad, up));
    ASSERT_TRUE(dmInput::Released(gamepad, up));
    ASSERT_FALSE(dmInput::Repeated(gamepad, up));

    dmInput::DeleteBinding(binding);
}

#if DM_HAVE_KEYBOARD_SUPPORT
// Verifies keyboard and mouse sources survive press, hold, repeat, and release.
TEST_F(InputTest, ButtonSourceLifetime)
{
    dmInput::HBinding binding = dmInput::NewBinding(m_Context);
    dmInput::SetBinding(binding, m_TestDDF);
    dmHID::HKeyboard keyboard = dmHID::GetKeyboard(m_HidContext, 0);
    dmHID::HMouse mouse = dmHID::GetMouse(m_HidContext, 0);
    const char* names[] = {"KEY_0", "MOUSE_CLICK"};
    const dmHID::InputSource sources[] = {dmHID::INPUT_SOURCE_KEYBOARD, dmHID::INPUT_SOURCE_MOUSE};

    for (uint32_t i = 0; i < 2; ++i)
    {
        dmHID::SetKey(keyboard, dmHID::KEY_0, i == 0);
        dmHID::SetMouseButton(mouse, dmHID::MOUSE_BUTTON_LEFT, i == 1);
        dmHID::Update(m_HidContext);
        dmInput::UpdateBinding(binding, m_DT);
        const dmInput::Action* action = dmInput::GetAction(binding, dmHashString64(names[i]));
        ASSERT_EQ(sources[i], action->m_Source);
        ASSERT_TRUE(action->m_Pressed);

        dmInput::UpdateBinding(binding, 1.0f);
        ASSERT_EQ(sources[i], action->m_Source);
        ASSERT_FALSE(action->m_Pressed);
        ASSERT_TRUE(action->m_Repeated);

        dmHID::SetKey(keyboard, dmHID::KEY_0, false);
        dmHID::SetMouseButton(mouse, dmHID::MOUSE_BUTTON_LEFT, false);
        dmHID::Update(m_HidContext);
        dmInput::UpdateBinding(binding, m_DT);
        ASSERT_EQ(sources[i], action->m_Source);
        ASSERT_TRUE(action->m_Released);
        ASSERT_FALSE(action->m_Repeated);
    }
    dmInput::DeleteBinding(binding);
}

// Verifies merged sources follow active contributors, excluding releases, idle polls, and incidental coordinates.
TEST_F(InputTest, SharedBindingSources)
{
    dmInputDDF::KeyTrigger key_trigger = {dmInputDDF::KEY_0, "shared"};
    dmInputDDF::TextTrigger text_trigger = {dmInputDDF::TEXT, "shared"};
    dmInputDDF::MouseTrigger mouse_trigger = {dmInputDDF::MOUSE_BUTTON_LEFT, "shared"};
    dmInputDDF::InputBinding ddf = {};
    ddf.m_KeyTrigger.m_Data = &key_trigger;
    ddf.m_KeyTrigger.m_Count = 1;
    ddf.m_TextTrigger.m_Data = &text_trigger;
    ddf.m_TextTrigger.m_Count = 1;
    ddf.m_MouseTrigger.m_Data = &mouse_trigger;
    ddf.m_MouseTrigger.m_Count = 1;
    dmInput::HBinding binding = dmInput::NewBinding(m_Context);
    dmInput::SetBinding(binding, &ddf);
    dmHID::HKeyboard keyboard = dmHID::GetKeyboard(m_HidContext, 0);
    dmHID::HMouse mouse = dmHID::GetMouse(m_HidContext, 0);
    const dmInput::Action* action = dmInput::GetAction(binding, dmHashString64("shared"));

    dmHID::SetKey(keyboard, dmHID::KEY_0, true);
    dmHID::Update(m_HidContext);
    dmInput::UpdateBinding(binding, m_DT);
    ASSERT_EQ(dmHID::INPUT_SOURCE_KEYBOARD, action->m_Source);
    ASSERT_TRUE(action->m_Pressed);

    dmHID::AddKeyboardChar(m_HidContext, 'a');
    dmInput::UpdateBinding(binding, m_DT);
    ASSERT_EQ(dmHID::INPUT_SOURCE_TEXT, action->m_Source);
    ASSERT_TRUE(action->m_HasText);

    dmHID::AddKeyboardChar(m_HidContext, 'a');
    dmHID::SetMouseButton(mouse, dmHID::MOUSE_BUTTON_LEFT, true);
    dmHID::Update(m_HidContext);
    dmInput::UpdateBinding(binding, m_DT);
    ASSERT_EQ(dmHID::INPUT_SOURCE_MOUSE, action->m_Source);
    ASSERT_EQ(1.0f, action->m_Value);
    ASSERT_FALSE(action->m_Pressed);

    dmHID::SetMouseButton(mouse, dmHID::MOUSE_BUTTON_LEFT, false);
    dmHID::Update(m_HidContext);
    dmInput::UpdateBinding(binding, m_DT);
    ASSERT_EQ(dmHID::INPUT_SOURCE_KEYBOARD, action->m_Source);
    ASSERT_EQ(1.0f, action->m_Value);
    ASSERT_FALSE(action->m_Released);

    dmHID::SetMousePosition(mouse, 10, 20);
    dmInput::UpdateBinding(binding, m_DT);
    ASSERT_EQ(dmHID::INPUT_SOURCE_KEYBOARD, action->m_Source);
    ASSERT_TRUE(action->m_PositionSet);
    ASSERT_EQ(dmHID::INPUT_SOURCE_MOUSE, dmInput::GetAction(binding, 0)->m_Source);

    dmHID::SetKey(keyboard, dmHID::KEY_0, false);
    dmInput::UpdateBinding(binding, m_DT);
    ASSERT_EQ(dmHID::INPUT_SOURCE_KEYBOARD, action->m_Source);
    ASSERT_TRUE(action->m_Released);

    dmHID::SetMouseButton(mouse, dmHID::MOUSE_BUTTON_LEFT, true);
    dmInput::UpdateBinding(binding, m_DT);
    ASSERT_EQ(dmHID::INPUT_SOURCE_MOUSE, action->m_Source);
    dmHID::SetMouseButton(mouse, dmHID::MOUSE_BUTTON_LEFT, false);
    dmInput::UpdateBinding(binding, m_DT);
    ASSERT_EQ(dmHID::INPUT_SOURCE_MOUSE, action->m_Source);
    ASSERT_TRUE(action->m_Released);

    dmInput::UpdateBinding(binding, m_DT);
    dmHashTable64<dmInput::Action*> actions;
    actions.SetCapacity(8, 16);
    dmInput::ForEachActive(binding, MouseCallback, &actions);
    ASSERT_EQ(0U, actions.Size());

    dmInput::SetBinding(binding, &ddf);
    ASSERT_EQ(dmHID::INPUT_SOURCE_KEYBOARD, dmInput::GetAction(binding, dmHashString64("shared"))->m_Source);
    dmInput::DeleteBinding(binding);
}

// Verifies either release order and simultaneous releases preserve the active or final source, including touch-emulated clicks.
TEST_F(InputTest, SharedButtonSourcesFollowActiveInputs)
{
    dmInputDDF::KeyTrigger key_trigger = {dmInputDDF::KEY_0, "shared"};
    dmInputDDF::MouseTrigger mouse_trigger = {dmInputDDF::MOUSE_BUTTON_LEFT, "shared"};
    dmInputDDF::InputBinding ddf = {};
    ddf.m_KeyTrigger.m_Data = &key_trigger;
    ddf.m_KeyTrigger.m_Count = 1;
    ddf.m_MouseTrigger.m_Data = &mouse_trigger;
    ddf.m_MouseTrigger.m_Count = 1;
    dmInput::HBinding binding = dmInput::NewBinding(m_Context);
    dmInput::SetBinding(binding, &ddf);
    dmHID::HKeyboard keyboard = dmHID::GetKeyboard(m_HidContext, 0);
    dmHID::HMouse mouse = dmHID::GetMouse(m_HidContext, 0);
    const dmInput::Action* action = dmInput::GetAction(binding, dmHashString64("shared"));
    const dmHID::InputSource pointer_sources[] = {dmHID::INPUT_SOURCE_MOUSE, dmHID::INPUT_SOURCE_TOUCH};

    for (uint32_t i = 0; i < sizeof(pointer_sources) / sizeof(pointer_sources[0]); ++i)
    {
        struct Step
        {
            bool m_KeyDown;
            bool m_MouseDown;
            dmHID::InputSource m_Source;
            bool m_Pressed;
            bool m_Released;
        };
        const Step steps[] = {
            {true,  false, dmHID::INPUT_SOURCE_KEYBOARD, true,  false},
            {true,  true,  pointer_sources[i],           false, false},
            {true,  false, dmHID::INPUT_SOURCE_KEYBOARD, false, false},
            {true,  true,  pointer_sources[i],           false, false},
            {false, true,  pointer_sources[i],           false, false},
            {false, false, pointer_sources[i],           false, true},
            {true,  true,  pointer_sources[i],           true,  false},
            {false, false, pointer_sources[i],           false, true},
            {false, false, pointer_sources[i],           false, false},
        };
        for (uint32_t j = 0; j < sizeof(steps) / sizeof(steps[0]); ++j)
        {
            const Step& step = steps[j];
            dmHID::SetKey(keyboard, dmHID::KEY_0, step.m_KeyDown);
            dmHID::SetMouseButton(mouse, dmHID::MOUSE_BUTTON_LEFT, step.m_MouseDown);
            if (step.m_MouseDown && pointer_sources[i] == dmHID::INPUT_SOURCE_TOUCH)
            {
                dmHID::TestSetMouseLeftButtonFromTouch(mouse, true);
            }
            dmHID::Update(m_HidContext);
            dmInput::UpdateBinding(binding, m_DT);
            ASSERT_EQ(step.m_Source, action->m_Source);
            ASSERT_EQ(step.m_KeyDown || step.m_MouseDown ? 1.0f : 0.0f, action->m_Value);
            ASSERT_EQ(step.m_Pressed, action->m_Pressed);
            ASSERT_EQ(step.m_Released, action->m_Released);
        }
    }
    dmInput::DeleteBinding(binding);
}
#endif

// Verifies wheel releases retain mouse source even without a new wheel delta.
TEST_F(InputTest, WheelSourceRelease)
{
    dmInputDDF::MouseTrigger triggers[] = {
        {dmInputDDF::MOUSE_WHEEL_UP, "up"},
        {dmInputDDF::MOUSE_WHEEL_DOWN, "down"},
    };
    dmInputDDF::InputBinding ddf = {};
    ddf.m_MouseTrigger.m_Data = triggers;
    ddf.m_MouseTrigger.m_Count = 2;
    dmInput::HBinding binding = dmInput::NewBinding(m_Context);
    dmInput::SetBinding(binding, &ddf);
    dmHID::HMouse mouse = dmHID::GetMouse(m_HidContext, 0);
    const char* names[] = {"up", "down"};

    for (uint32_t i = 0; i < 2; ++i)
    {
        dmHID::SetMouseWheel(mouse, i == 0 ? 1 : 0);
        dmHID::Update(m_HidContext);
        dmInput::UpdateBinding(binding, m_DT);
        const dmInput::Action* action = dmInput::GetAction(binding, dmHashString64(names[i]));
        ASSERT_EQ(dmHID::INPUT_SOURCE_MOUSE, action->m_Source);
        ASSERT_TRUE(action->m_Pressed);
        dmInput::UpdateBinding(binding, m_DT);
        ASSERT_EQ(dmHID::INPUT_SOURCE_MOUSE, action->m_Source);
        ASSERT_TRUE(action->m_Released);
        dmInput::UpdateBinding(binding, m_DT);
        dmHashTable64<dmInput::Action*> actions;
        actions.SetCapacity(8, 16);
        dmInput::ForEachActive(binding, MouseCallback, &actions);
        ASSERT_EQ(0U, actions.Size());
    }
    dmInput::DeleteBinding(binding);
}

// Verifies an empty marked-text update is classified as text on its first frame.
TEST_F(InputTest, EmptyMarkedTextSource)
{
    dmInput::HBinding binding = dmInput::NewBinding(m_Context);
    dmInput::SetBinding(binding, m_TextDDF);
    char text[] = "";
    dmHID::SetMarkedText(m_HidContext, text);
    dmHID::Update(m_HidContext);
    dmInput::UpdateBinding(binding, m_DT);

    dmHashTable64<dmInput::Action*> actions;
    actions.SetCapacity(8, 16);
    dmInput::ForEachActive(binding, TextInputCallback, &actions);
    ASSERT_EQ(1U, actions.Size());
    dmInput::Action** action = actions.Get(dmHashString64("marked_text"));
    ASSERT_NE((void*)0, action);
    ASSERT_EQ(dmHID::INPUT_SOURCE_TEXT, (*action)->m_Source);
    ASSERT_TRUE((*action)->m_HasText);
    ASSERT_EQ(0, (*action)->m_Count);
    dmInput::DeleteBinding(binding);
}

// Verifies touch-emulated clicks and movement retain the touch source through end and cancellation.
TEST_F(InputTest, TouchAndSimulatedMouseSources)
{
    dmInput::HBinding binding = dmInput::NewBinding(m_Context);
    dmInput::SetBinding(binding, m_TestDDF);
    dmHID::HTouchDevice touch = dmHID::GetTouchDevice(m_HidContext, 0);
    dmHID::HMouse mouse = dmHID::GetMouse(m_HidContext, 0);
    dmHID::Update(m_HidContext);
    const dmHID::Phase phases[] = {dmHID::PHASE_BEGAN, dmHID::PHASE_STATIONARY, dmHID::PHASE_MOVED,
                                 dmHID::PHASE_ENDED, dmHID::PHASE_BEGAN, dmHID::PHASE_CANCELLED};
    for (uint32_t i = 0; i < sizeof(phases) / sizeof(phases[0]); ++i)
    {
        bool released = phases[i] == dmHID::PHASE_ENDED || phases[i] == dmHID::PHASE_CANCELLED;
        dmHID::ClearTouches(touch);
        dmHID::AddTouch(touch, 10 + i, 20 + i, 1, phases[i]);
        dmHID::SetMouseButton(mouse, dmHID::MOUSE_BUTTON_LEFT, !released);
        if (!released)
        {
            dmHID::TestSetMouseLeftButtonFromTouch(mouse, true);
        }
        dmHID::SetMousePosition(mouse, 10 + i, 20 + i);
        dmHID::TestSetMousePositionFromTouch(mouse, true);
        dmHID::Update(m_HidContext);
        dmInput::UpdateBinding(binding, m_DT);
        const dmInput::Action* touch_action = dmInput::GetAction(binding, dmHashString64("TOUCH_1"));
        const dmInput::Action* mouse_action = dmInput::GetAction(binding, dmHashString64("MOUSE_CLICK"));
        ASSERT_EQ(dmHID::INPUT_SOURCE_TOUCH, touch_action->m_Source);
        ASSERT_EQ(dmHID::INPUT_SOURCE_TOUCH, mouse_action->m_Source);
        ASSERT_EQ(dmHID::INPUT_SOURCE_TOUCH, dmInput::GetAction(binding, 0)->m_Source);
        ASSERT_EQ(phases[i], touch_action->m_Touch[0].m_Phase);
        ASSERT_EQ(released, touch_action->m_Released);
        ASSERT_EQ(released, mouse_action->m_Released);
    }
    dmInput::DeleteBinding(binding);
}

// Verifies emulated clicks need no touch binding and retain their source on repeat and release alongside real mouse input.
TEST_F(InputTest, SimulatedMouseSourceWithoutTouchBinding)
{
    dmInputDDF::MouseTrigger triggers[] = {
        {dmInputDDF::MOUSE_BUTTON_LEFT, "click"},
        {dmInputDDF::MOUSE_BUTTON_RIGHT, "right"},
        {dmInputDDF::MOUSE_BUTTON_MIDDLE, "middle"},
        {dmInputDDF::MOUSE_WHEEL_UP, "wheel"},
    };
    dmInputDDF::InputBinding ddf = {};
    ddf.m_MouseTrigger.m_Data = triggers;
    ddf.m_MouseTrigger.m_Count = 4;
    dmInput::HBinding binding = dmInput::NewBinding(m_Context);
    dmInput::SetBinding(binding, &ddf);
    dmHID::TestSetDeviceIgnored(m_HidContext, dmHID::INPUT_SOURCE_TOUCH, true);
    dmHID::HMouse mouse = dmHID::GetMouse(m_HidContext, 0);
    const dmInput::Action* click = dmInput::GetAction(binding, dmHashString64("click"));
    const dmInput::Action* right = dmInput::GetAction(binding, dmHashString64("right"));
    const dmInput::Action* middle = dmInput::GetAction(binding, dmHashString64("middle"));
    const dmInput::Action* wheel = dmInput::GetAction(binding, dmHashString64("wheel"));

    dmHID::SetMouseButton(mouse, dmHID::MOUSE_BUTTON_LEFT, true);
    dmHID::TestSetMouseLeftButtonFromTouch(mouse, true);
    dmHID::SetMousePosition(mouse, 10, 20);
    dmHID::TestSetMousePositionFromTouch(mouse, true);
    dmHID::SetMouseButton(mouse, dmHID::MOUSE_BUTTON_RIGHT, true);
    dmHID::SetMouseButton(mouse, dmHID::MOUSE_BUTTON_MIDDLE, true);
    dmHID::SetMouseWheel(mouse, 1);
    dmHID::Update(m_HidContext);
    dmInput::UpdateBinding(binding, m_DT);
    ASSERT_EQ(dmHID::INPUT_SOURCE_TOUCH, click->m_Source);
    ASSERT_TRUE(click->m_Pressed);
    ASSERT_EQ(dmHID::INPUT_SOURCE_MOUSE, right->m_Source);
    ASSERT_TRUE(right->m_Pressed);
    ASSERT_EQ(dmHID::INPUT_SOURCE_MOUSE, middle->m_Source);
    ASSERT_TRUE(middle->m_Pressed);
    ASSERT_EQ(dmHID::INPUT_SOURCE_MOUSE, wheel->m_Source);
    ASSERT_TRUE(wheel->m_Pressed);
    ASSERT_EQ(dmHID::INPUT_SOURCE_TOUCH, dmInput::GetAction(binding, 0)->m_Source);

    // Real mouse movement must not change the source of the held emulated click.
    dmHID::SetMousePosition(mouse, 30, 40);
    dmInput::UpdateBinding(binding, 1.0f);
    ASSERT_EQ(dmHID::INPUT_SOURCE_TOUCH, click->m_Source);
    ASSERT_TRUE(click->m_Repeated);
    ASSERT_EQ(dmHID::INPUT_SOURCE_MOUSE, wheel->m_Source);
    ASSERT_TRUE(wheel->m_Released);
    ASSERT_EQ(dmHID::INPUT_SOURCE_MOUSE, dmInput::GetAction(binding, 0)->m_Source);

    // Releasing other buttons must preserve the origin of the held emulated click.
    dmHID::SetMouseButton(mouse, dmHID::MOUSE_BUTTON_RIGHT, false);
    dmHID::SetMouseButton(mouse, dmHID::MOUSE_BUTTON_MIDDLE, false);
    dmInput::UpdateBinding(binding, m_DT);
    ASSERT_EQ(dmHID::INPUT_SOURCE_TOUCH, click->m_Source);
    ASSERT_EQ(1.0f, click->m_Value);
    ASSERT_FALSE(click->m_Released);
    ASSERT_EQ(dmHID::INPUT_SOURCE_MOUSE, right->m_Source);
    ASSERT_TRUE(right->m_Released);
    ASSERT_EQ(dmHID::INPUT_SOURCE_MOUSE, middle->m_Source);
    ASSERT_TRUE(middle->m_Released);

    // The backend has cleared the touch marker by the time the release is polled.
    dmHID::SetMouseButton(mouse, dmHID::MOUSE_BUTTON_LEFT, false);
    dmInput::UpdateBinding(binding, m_DT);
    ASSERT_EQ(dmHID::INPUT_SOURCE_TOUCH, click->m_Source);
    ASSERT_TRUE(click->m_Released);

    dmHID::SetMouseButton(mouse, dmHID::MOUSE_BUTTON_LEFT, true);
    dmInput::UpdateBinding(binding, m_DT);
    ASSERT_EQ(dmHID::INPUT_SOURCE_MOUSE, click->m_Source);
    ASSERT_TRUE(click->m_Pressed);
    dmHID::SetMouseButton(mouse, dmHID::MOUSE_BUTTON_LEFT, false);
    dmInput::UpdateBinding(binding, m_DT);
    ASSERT_EQ(dmHID::INPUT_SOURCE_MOUSE, click->m_Source);
    ASSERT_TRUE(click->m_Released);
    dmInput::DeleteBinding(binding);
}

// Verifies an independent mouse click is not mistaken for an emulated click when a touch is active.
TEST_F(InputTest, RealMouseSourceWithActiveTouch)
{
    dmInput::HBinding binding = dmInput::NewBinding(m_Context);
    dmInput::SetBinding(binding, m_TestDDF);
    dmHID::Update(m_HidContext);
    dmHID::AddTouch(dmHID::GetTouchDevice(m_HidContext, 0), 10, 20, 1, dmHID::PHASE_BEGAN);
    dmHID::HMouse mouse = dmHID::GetMouse(m_HidContext, 0);
    dmHID::SetMouseButton(mouse, dmHID::MOUSE_BUTTON_LEFT, true);
    dmHID::SetMousePosition(mouse, 30, 40);
    dmHID::Update(m_HidContext);
    dmInput::UpdateBinding(binding, m_DT);
    ASSERT_EQ(dmHID::INPUT_SOURCE_TOUCH, dmInput::GetAction(binding, dmHashString64("TOUCH_1"))->m_Source);
    ASSERT_EQ(dmHID::INPUT_SOURCE_MOUSE, dmInput::GetAction(binding, dmHashString64("MOUSE_CLICK"))->m_Source);
    ASSERT_EQ(dmHID::INPUT_SOURCE_MOUSE, dmInput::GetAction(binding, 0)->m_Source);

    dmHID::SetMouseButton(mouse, dmHID::MOUSE_BUTTON_LEFT, false);
    dmInput::UpdateBinding(binding, m_DT);
    const dmInput::Action* click = dmInput::GetAction(binding, dmHashString64("MOUSE_CLICK"));
    ASSERT_EQ(dmHID::INPUT_SOURCE_MOUSE, click->m_Source);
    ASSERT_TRUE(click->m_Released);
    dmInput::DeleteBinding(binding);
}

static void UnnamedActionCallback(dmhash_t action_id, dmInput::Action* action, void* user_data)
{
    ASSERT_EQ(0ULL, action_id);
    dmArray<dmInput::Action>* actions = (dmArray<dmInput::Action>*)user_data;
    actions->Push(*action);
}

// Verifies disabled accelerometer input allocates no sensor action during setup, updates, or reloads, while pointer input still works.
TEST_F(InputTest, DisabledAccelerometerDoesNotAllocate)
{
    dmHID::TestSetDeviceIgnored(m_HidContext, dmHID::INPUT_SOURCE_ACCELEROMETER, true);
    dmInput::HBinding binding = dmInput::NewBinding(m_Context);
    dmInput::SetBinding(binding, m_TestDDF);
    ASSERT_EQ((dmInput::AccelerationBinding*)0, binding->m_AccelerationBinding);

    dmHID::HMouse mouse = dmHID::GetMouse(m_HidContext, 0);
    dmArray<dmInput::Action> actions;
    actions.SetCapacity(4);
    for (int i = 1; i <= 3; ++i)
    {
        dmHID::Update(m_HidContext);
        dmHID::SetMousePosition(mouse, i * 10, i * 20);
        dmInput::UpdateBinding(binding, m_DT);
        ASSERT_EQ((dmInput::AccelerationBinding*)0, binding->m_AccelerationBinding);
        actions.SetSize(0);
        dmInput::ForEachActive(binding, UnnamedActionCallback, &actions);
        ASSERT_EQ(1U, actions.Size());
        ASSERT_EQ(dmHID::INPUT_SOURCE_MOUSE, actions[0].m_Source);
        ASSERT_TRUE(actions[0].m_PositionSet);
        ASSERT_FALSE(actions[0].m_AccelerationSet);
    }

    dmInput::SetBinding(binding, m_TestDDF);
    ASSERT_EQ((dmInput::AccelerationBinding*)0, binding->m_AccelerationBinding);
    dmInput::UpdateBinding(binding, m_DT);
    ASSERT_EQ((dmInput::AccelerationBinding*)0, binding->m_AccelerationBinding);
    dmInput::DeleteBinding(binding);
}

// Verifies mouse and touch movement stay separate from acceleration, without stale events from idle or disconnected devices.
TEST_F(InputTest, UnnamedActionSources)
{
    dmInput::HBinding binding = dmInput::NewBinding(m_Context);
    dmInput::SetBinding(binding, m_TestDDF);
    dmHID::HMouse mouse = dmHID::GetMouse(m_HidContext, 0);
    dmArray<dmInput::Action> actions;
    actions.SetCapacity(4);
    dmInput::ForEachActive(binding, UnnamedActionCallback, &actions);
    ASSERT_EQ(0U, actions.Size());

    dmHID::TestSetAccelerometerConnected(m_HidContext, true);
    dmHID::TestSetAcceleration(m_HidContext, 0.25f, -0.5f, 1.0f);
    dmHID::Update(m_HidContext);
    dmInput::UpdateBinding(binding, m_DT);
    dmInput::ForEachActive(binding, UnnamedActionCallback, &actions);
    ASSERT_EQ(1U, actions.Size());
    dmInput::AccelerationBinding* acceleration_binding = binding->m_AccelerationBinding;
    ASSERT_NE((dmInput::AccelerationBinding*)0, acceleration_binding);
    ASSERT_EQ(dmHID::INPUT_SOURCE_ACCELEROMETER, actions[0].m_Source);
    ASSERT_TRUE(actions[0].m_AccelerationSet);
    ASSERT_FALSE(actions[0].m_PositionSet);
    ASSERT_EQ(0.25f, actions[0].m_AccX);
    ASSERT_EQ(-0.5f, actions[0].m_AccY);
    ASSERT_EQ(1.0f, actions[0].m_AccZ);

    dmHID::SetMousePosition(mouse, 10, 20);
    dmInput::UpdateBinding(binding, m_DT);
    actions.SetSize(0);
    dmInput::ForEachActive(binding, UnnamedActionCallback, &actions);
    ASSERT_EQ(2U, actions.Size());
    ASSERT_EQ(dmHID::INPUT_SOURCE_MOUSE, actions[0].m_Source);
    ASSERT_TRUE(actions[0].m_PositionSet);
    ASSERT_FALSE(actions[0].m_AccelerationSet);
    ASSERT_EQ(10, actions[0].m_X);
    ASSERT_EQ(20, actions[0].m_Y);
    ASSERT_EQ(10, actions[0].m_DX);
    ASSERT_EQ(20, actions[0].m_DY);
    ASSERT_EQ(dmHID::INPUT_SOURCE_ACCELEROMETER, actions[1].m_Source);
    ASSERT_TRUE(actions[1].m_AccelerationSet);
    ASSERT_FALSE(actions[1].m_PositionSet);
    ASSERT_EQ(0, actions[1].m_DX);
    ASSERT_EQ(0, actions[1].m_DY);
    ASSERT_EQ(0.25f, actions[1].m_AccX);
    ASSERT_EQ(-0.5f, actions[1].m_AccY);
    ASSERT_EQ(1.0f, actions[1].m_AccZ);
    ASSERT_FALSE(dmInput::GetAction(binding, 0)->m_AccelerationSet);

    // Touch-emulated pointer movement must retain its source alongside acceleration.
    dmHID::SetMousePosition(mouse, 15, 25);
    dmHID::TestSetMousePositionFromTouch(mouse, true);
    dmInput::UpdateBinding(binding, m_DT);
    actions.SetSize(0);
    dmInput::ForEachActive(binding, UnnamedActionCallback, &actions);
    ASSERT_EQ(2U, actions.Size());
    ASSERT_EQ(dmHID::INPUT_SOURCE_TOUCH, actions[0].m_Source);
    ASSERT_TRUE(actions[0].m_PositionSet);
    ASSERT_FALSE(actions[0].m_AccelerationSet);
    ASSERT_EQ(15, actions[0].m_X);
    ASSERT_EQ(25, actions[0].m_Y);
    ASSERT_EQ(5, actions[0].m_DX);
    ASSERT_EQ(5, actions[0].m_DY);
    ASSERT_EQ(dmHID::INPUT_SOURCE_ACCELEROMETER, actions[1].m_Source);
    ASSERT_TRUE(actions[1].m_AccelerationSet);
    ASSERT_FALSE(actions[1].m_PositionSet);

    // A missing mouse packet must not replay the previous movement.
    dmHID::TestSetDeviceIgnored(m_HidContext, dmHID::INPUT_SOURCE_MOUSE, true);
    dmHID::Update(m_HidContext);
    dmInput::UpdateBinding(binding, m_DT);
    actions.SetSize(0);
    dmInput::ForEachActive(binding, UnnamedActionCallback, &actions);
    ASSERT_EQ(1U, actions.Size());
    ASSERT_EQ(dmHID::INPUT_SOURCE_ACCELEROMETER, actions[0].m_Source);

    // Stationary mouse polling still permits an unchanged accelerometer sample.
    dmHID::TestSetDeviceIgnored(m_HidContext, dmHID::INPUT_SOURCE_MOUSE, false);
    dmHID::Update(m_HidContext);
    dmInput::UpdateBinding(binding, m_DT);
    actions.SetSize(0);
    dmInput::ForEachActive(binding, UnnamedActionCallback, &actions);
    ASSERT_EQ(1U, actions.Size());
    ASSERT_EQ(dmHID::INPUT_SOURCE_ACCELEROMETER, actions[0].m_Source);
    ASSERT_FALSE(actions[0].m_PositionSet);

    dmHID::TestSetAccelerometerConnected(m_HidContext, false);
    dmHID::SetMousePosition(mouse, 20, 20);
    dmInput::UpdateBinding(binding, m_DT);
    actions.SetSize(0);
    dmInput::ForEachActive(binding, UnnamedActionCallback, &actions);
    ASSERT_EQ(1U, actions.Size());
    ASSERT_EQ(dmHID::INPUT_SOURCE_MOUSE, actions[0].m_Source);
    ASSERT_FALSE(actions[0].m_AccelerationSet);

    dmInput::UpdateBinding(binding, m_DT);
    actions.SetSize(0);
    dmInput::ForEachActive(binding, UnnamedActionCallback, &actions);
    ASSERT_EQ(0U, actions.Size());

    // Reconnecting reuses the sensor action and reports the new sample without stale pointer data.
    dmHID::TestSetAccelerometerConnected(m_HidContext, true);
    dmHID::TestSetAcceleration(m_HidContext, 0.75f, -0.5f, 1.0f);
    dmInput::UpdateBinding(binding, m_DT);
    dmInput::ForEachActive(binding, UnnamedActionCallback, &actions);
    ASSERT_EQ(acceleration_binding, binding->m_AccelerationBinding);
    ASSERT_EQ(1U, actions.Size());
    ASSERT_EQ(dmHID::INPUT_SOURCE_ACCELEROMETER, actions[0].m_Source);
    ASSERT_TRUE(actions[0].m_AccelerationSet);
    ASSERT_FALSE(actions[0].m_PositionSet);
    ASSERT_EQ(0.75f, actions[0].m_AccX);
    dmInput::DeleteBinding(binding);
}

// Verifies binding reloads discard pending acceleration and support sampling without any mouse bindings.
TEST_F(InputTest, UnnamedActionSourcesAfterRebind)
{
    dmInput::HBinding binding = dmInput::NewBinding(m_Context);
    dmInput::SetBinding(binding, m_TestDDF);
    dmHID::TestSetAccelerometerConnected(m_HidContext, true);
    dmHID::TestSetAcceleration(m_HidContext, 0.25f, 0.0f, 0.0f);
    dmHID::Update(m_HidContext);
    dmHID::SetMousePosition(dmHID::GetMouse(m_HidContext, 0), 10, 20);
    dmInput::UpdateBinding(binding, m_DT);

    dmInputDDF::InputBinding ddf = {};
    dmInput::SetBinding(binding, &ddf);
    dmArray<dmInput::Action> actions;
    actions.SetCapacity(4);
    dmInput::ForEachActive(binding, UnnamedActionCallback, &actions);
    ASSERT_EQ(0U, actions.Size());

    dmInput::UpdateBinding(binding, m_DT);
    dmInput::ForEachActive(binding, UnnamedActionCallback, &actions);
    ASSERT_EQ(1U, actions.Size());
    ASSERT_EQ(dmHID::INPUT_SOURCE_ACCELEROMETER, actions[0].m_Source);
    ASSERT_TRUE(actions[0].m_AccelerationSet);
    ASSERT_FALSE(actions[0].m_PositionSet);
    ASSERT_EQ(0.25f, actions[0].m_AccX);
    dmInput::DeleteBinding(binding);
}

// Verifies raw, connection, and zero-axis gamepad events always retain the gamepad source.
TEST_F(InputTest, GamepadSources)
{
    dmInputDDF::GamepadTrigger triggers[] = {
        {dmInputDDF::GAMEPAD_CONNECTED, "connected"},
        {dmInputDDF::GAMEPAD_DISCONNECTED, "disconnected"},
        {dmInputDDF::GAMEPAD_RAW, "raw"},
        {dmInputDDF::GAMEPAD_LSTICK_UP, "axis"},
    };
    dmInputDDF::InputBinding ddf = {};
    ddf.m_GamepadTrigger.m_Data = triggers;
    ddf.m_GamepadTrigger.m_Count = 4;
    dmInput::HBinding binding = dmInput::NewBinding(m_Context);
    dmInput::SetBinding(binding, &ddf);
    dmInput::GamepadBinding* gamepad_binding = binding->m_GamepadBindings[0];
    dmInput::GamepadConfig* map = GetGamepadConfigForLookup(m_Context, dmHashString32("null_device"));
    uint32_t axis_index = map->m_Inputs[dmInputDDF::GAMEPAD_LSTICK_UP].m_Index;

    dmHID::SetGamepadConnectivity(m_HidContext, 0, true);
    dmHID::Update(m_HidContext);
    dmInput::UpdateBinding(binding, m_DT);
    const dmInput::Action* connected = gamepad_binding->m_Actions.Get(dmHashString64("connected"));
    ASSERT_TRUE(connected->m_GamepadConnected);
    ASSERT_TRUE(connected->m_HasText);
    ASSERT_EQ(dmHID::INPUT_SOURCE_GAMEPAD, connected->m_Source);
    const dmInput::Action* raw = gamepad_binding->m_Actions.Get(dmHashString64("raw"));
    ASSERT_TRUE(raw->m_HasGamepadPacket);
    ASSERT_EQ(dmHID::INPUT_SOURCE_GAMEPAD, raw->m_Source);

    dmHID::SetGamepadAxis(gamepad_binding->m_Gamepad, axis_index, 1.0f);
    dmInput::UpdateBinding(binding, m_DT);
    const dmInput::Action* axis = gamepad_binding->m_Actions.Get(dmHashString64("axis"));
    ASSERT_EQ(1.0f, axis->m_Value);
    ASSERT_EQ(dmHID::INPUT_SOURCE_GAMEPAD, axis->m_Source);
    dmHID::SetGamepadAxis(gamepad_binding->m_Gamepad, axis_index, 0.0f);
    dmInput::UpdateBinding(binding, m_DT);
    ASSERT_TRUE(axis->m_Released);
    ASSERT_TRUE(axis->m_Dirty);
    ASSERT_EQ(dmHID::INPUT_SOURCE_GAMEPAD, axis->m_Source);

    dmHID::SetGamepadConnectivity(m_HidContext, 0, false);
    dmInput::UpdateBinding(binding, m_DT);
    const dmInput::Action* disconnected = gamepad_binding->m_Actions.Get(dmHashString64("disconnected"));
    ASSERT_TRUE(disconnected->m_GamepadDisconnected);
    ASSERT_EQ(dmHID::INPUT_SOURCE_GAMEPAD, disconnected->m_Source);
    dmInput::DeleteBinding(binding);
}

// Window metrics convert pointer coordinates while binding state remains raw across updates and resizes.
TEST_F(InputTest, InputPositionTransform)
{
    dmInputDDF::MouseTrigger mouse = { dmInputDDF::MOUSE_BUTTON_LEFT, "click" };
    dmInputDDF::InputBinding ddf = {};
    ddf.m_MouseTrigger.m_Data = &mouse;
    ddf.m_MouseTrigger.m_Count = 1;
    dmInput::HBinding binding = dmInput::NewBinding(m_Context);
    dmInput::SetBinding(binding, &ddf);
    dmHID::SetMousePosition(dmHID::GetMouse(m_HidContext, 0), 20, 30);
    dmHID::Update(m_HidContext);
    dmInput::WindowMetrics metrics = { 200, 400, 100, 100 };
    dmInput::UpdateBinding(binding, m_DT, &metrics);
    dmInput::ActionIterator iterator = dmInput::IterateActions(m_Context);
    ASSERT_TRUE(dmInput::ActionIterateNext(&iterator));
    ASSERT_EQ((dmhash_t)0, dmInput::ActionGetId(&iterator));
    const dmInput::InputAction* action = dmInput::GetInputAction(&iterator);
    ASSERT_TRUE(action->m_PositionSet);
    ASSERT_EQ(41.0f, action->m_Position.m_X);
    ASSERT_EQ(278.0f, action->m_Position.m_Y);
    ASSERT_EQ(40.0f, action->m_Position.m_DX);
    ASSERT_EQ(-120.0f, action->m_Position.m_DY);
    ASSERT_EQ(20.0f, action->m_Position.m_ScreenX);
    ASSERT_EQ(69.0f, action->m_Position.m_ScreenY);
    ASSERT_EQ(20.0f, action->m_Position.m_ScreenDX);
    ASSERT_EQ(-30.0f, action->m_Position.m_ScreenDY);
    ASSERT_FALSE(dmInput::ActionIterateNext(&iterator));
    ASSERT_EQ(20, dmInput::GetAction(binding, 0)->m_X);
    ASSERT_EQ(30, dmInput::GetAction(binding, 0)->m_Y);

    metrics.m_PhysicalWidth = 200;
    metrics.m_PhysicalHeight = 200;
    dmHID::SetMousePosition(dmHID::GetMouse(m_HidContext, 0), 22, 32);
    dmHID::Update(m_HidContext);
    dmInput::UpdateBinding(binding, m_DT, &metrics);
    iterator = dmInput::IterateActions(m_Context);
    ASSERT_TRUE(dmInput::ActionIterateNext(&iterator));
    action = dmInput::GetInputAction(&iterator);
    ASSERT_EQ(22.5f, action->m_Position.m_X);
    ASSERT_EQ(335.0f, action->m_Position.m_Y);
    ASSERT_EQ(2.0f, action->m_Position.m_DX);
    ASSERT_EQ(-4.0f, action->m_Position.m_DY);
    ASSERT_EQ(167.0f, action->m_Position.m_ScreenY);
    ASSERT_EQ(-2.0f, action->m_Position.m_ScreenDY);

    dmInput::SetBinding(binding, &ddf);
    dmHID::SetMousePosition(dmHID::GetMouse(m_HidContext, 0), 24, 34);
    dmHID::Update(m_HidContext);
    dmInput::UpdateBinding(binding, m_DT);
    iterator = dmInput::IterateActions(m_Context);
    ASSERT_TRUE(dmInput::ActionIterateNext(&iterator));
    action = dmInput::GetInputAction(&iterator);
    ASSERT_EQ(24.0f, action->m_Position.m_X);
    ASSERT_EQ(34.0f, action->m_Position.m_Y);
    ASSERT_EQ(34.0f, action->m_Position.m_ScreenY);
    dmInput::DeleteBinding(binding);
}

// Window metrics convert every touch while preserving IDs, phases and legacy integer coordinates.
TEST_F(InputTest, TouchPositionTransform)
{
    dmInputDDF::TouchTrigger touch = { dmInputDDF::TOUCH_MULTI, "touch" };
    dmInputDDF::InputBinding ddf = {};
    ddf.m_TouchTrigger.m_Data = &touch;
    ddf.m_TouchTrigger.m_Count = 1;
    dmInput::HBinding binding = dmInput::NewBinding(m_Context);
    dmInput::SetBinding(binding, &ddf);
    dmHID::HTouchDevice device = dmHID::GetTouchDevice(m_HidContext, 0);
    dmHID::Update(m_HidContext);
    dmHID::AddTouch(device, 4, 6, 0, dmHID::PHASE_MOVED);
    dmHID::AddTouch(device, 8, 10, 1, dmHID::PHASE_MOVED);
    dmHID::Update(m_HidContext);
    dmInput::WindowMetrics metrics = { 200, 400, 100, 100 };
    dmInput::UpdateBinding(binding, m_DT, &metrics);
    dmInput::ActionIterator iterator = dmInput::IterateActions(m_Context);
    ASSERT_TRUE(dmInput::ActionIterateNext(&iterator));
    const dmInput::InputAction* action = dmInput::GetInputAction(&iterator);
    ASSERT_EQ(dmHashString64("touch"), action->m_ActionId);
    ASSERT_EQ(2, action->m_Count);
    ASSERT_EQ(0, action->m_Touch[0].m_Id);
    ASSERT_EQ(1, action->m_Touch[1].m_Id);
    ASSERT_EQ(dmHID::PHASE_MOVED, action->m_Touch[0].m_Phase);
    ASSERT_EQ(9, action->m_Touch[0].m_X);
    ASSERT_EQ(374, action->m_Touch[0].m_Y);
    ASSERT_EQ(4, action->m_Touch[0].m_ScreenX);
    ASSERT_EQ(93, action->m_Touch[0].m_ScreenY);
    ASSERT_EQ(17, action->m_Touch[1].m_X);
    ASSERT_EQ(358, action->m_Touch[1].m_Y);
    ASSERT_EQ(8, action->m_Touch[1].m_ScreenX);
    ASSERT_EQ(89, action->m_Touch[1].m_ScreenY);
    ASSERT_FALSE(dmInput::ActionIterateNext(&iterator));
    ASSERT_EQ(4, dmInput::GetAction(binding, dmHashString64("touch"))->m_Touch[0].m_X);
    dmInput::DeleteBinding(binding);
}

// Input owns the project-size fallback when the first window metrics contain a zero dimension.
TEST_F(InputTest, ZeroSizeInitialWindowMetrics)
{
    dmInputDDF::MouseTrigger mouse = { dmInputDDF::MOUSE_BUTTON_LEFT, "click" };
    dmInputDDF::TouchTrigger touch = { dmInputDDF::TOUCH_MULTI, "touch" };
    dmInputDDF::InputBinding ddf = {};
    ddf.m_MouseTrigger.m_Data = &mouse;
    ddf.m_MouseTrigger.m_Count = 1;
    ddf.m_TouchTrigger.m_Data = &touch;
    ddf.m_TouchTrigger.m_Count = 1;
    dmInput::HBinding binding = dmInput::NewBinding(m_Context);
    dmInput::SetBinding(binding, &ddf);
    dmHID::HMouse mouse_device = dmHID::GetMouse(m_HidContext, 0);
    dmHID::HTouchDevice touch_device = dmHID::GetTouchDevice(m_HidContext, 0);
    dmHID::SetMousePosition(mouse_device, 20, 30);
    dmHID::SetMouseButton(mouse_device, dmHID::MOUSE_BUTTON_LEFT, true);
    dmHID::Update(m_HidContext);
    const uint32_t sizes[][2] = { { 0, 0 }, { 800, 0 }, { 0, 600 } };
    for (uint32_t i = 0; i < DM_ARRAY_SIZE(sizes); ++i)
    {
        dmHID::ClearTouches(touch_device);
        dmHID::AddTouch(touch_device, 4, 6, 1, dmHID::PHASE_MOVED);
        dmHID::Update(m_HidContext);
        dmInput::WindowMetrics metrics = { 200, 400, sizes[i][0], sizes[i][1] };
        dmInput::UpdateBinding(binding, m_DT, &metrics);
        bool found_mouse = false;
        bool found_touch = false;
        dmInput::ActionIterator iterator = dmInput::IterateActions(m_Context);
        while (dmInput::ActionIterateNext(&iterator))
        {
            const dmInput::InputAction* action = dmInput::GetInputAction(&iterator);
            if (action->m_ActionId == dmHashString64("click"))
            {
                found_mouse = true;
                ASSERT_EQ(20.5f, action->m_Position.m_X);
                ASSERT_EQ(369.5f, action->m_Position.m_Y);
                ASSERT_EQ(369.0f, action->m_Position.m_ScreenY);
            }
            else if (action->m_ActionId == dmHashString64("touch"))
            {
                found_touch = true;
                ASSERT_EQ(1, action->m_Count);
                ASSERT_EQ(4, action->m_Touch[0].m_X);
                ASSERT_EQ(393, action->m_Touch[0].m_Y);
                ASSERT_EQ(393, action->m_Touch[0].m_ScreenY);
            }
        }

        ASSERT_TRUE(found_mouse);
        ASSERT_TRUE(found_touch);
    }

    dmInput::DeleteBinding(binding);
}

// Input retains complete geometry across zero-size notifications and binding reloads, then accepts restored dimensions.
TEST_F(InputTest, ZeroSizeWindowMetrics)
{
    dmInputDDF::MouseTrigger mouse = { dmInputDDF::MOUSE_BUTTON_LEFT, "click" };
    dmInputDDF::TouchTrigger touch = { dmInputDDF::TOUCH_MULTI, "touch" };
    dmInputDDF::InputBinding ddf = {};
    ddf.m_MouseTrigger.m_Data = &mouse;
    ddf.m_MouseTrigger.m_Count = 1;
    ddf.m_TouchTrigger.m_Data = &touch;
    ddf.m_TouchTrigger.m_Count = 1;
    dmInput::HBinding binding = dmInput::NewBinding(m_Context);
    dmInput::SetBinding(binding, &ddf);
    dmHID::HMouse mouse_device = dmHID::GetMouse(m_HidContext, 0);
    dmHID::HTouchDevice touch_device = dmHID::GetTouchDevice(m_HidContext, 0);
    dmHID::Update(m_HidContext);
    dmInput::WindowMetrics metrics = { 200, 400, 100, 50 };
    dmInput::UpdateBinding(binding, m_DT, &metrics);
    const uint32_t sizes[][2] = { { 0, 0 }, { 800, 0 }, { 0, 600 }, { 80, 160 } };
    for (uint32_t i = 0; i < DM_ARRAY_SIZE(sizes); ++i)
    {
        if (i == 1)
        {
            // A valid resize followed by zero can occur without an intervening input update.
            dmInput::SetWindowSize(m_Context, 120, 60);
            dmInput::SetWindowSize(m_Context, 0, 0);
            dmInput::DeleteBinding(binding);
            binding = dmInput::NewBinding(m_Context);
            dmInput::SetBinding(binding, &ddf);
        }

        bool released = i == 2;
        int32_t mouse_x = 20 + i;
        int32_t mouse_y = 70 + i;
        int32_t touch_x = 4 + i;
        int32_t touch_y = 80 + 3 * i;
        dmHID::SetMousePosition(mouse_device, mouse_x, mouse_y);
        dmHID::SetMouseButton(mouse_device, dmHID::MOUSE_BUTTON_LEFT, !released);
        dmHID::ClearTouches(touch_device);
        dmHID::AddTouch(touch_device, touch_x, touch_y, 1, released ? dmHID::PHASE_ENDED : dmHID::PHASE_MOVED);
        dmHID::Update(m_HidContext);
        metrics.m_PhysicalWidth = sizes[i][0];
        metrics.m_PhysicalHeight = sizes[i][1];
        dmInput::UpdateBinding(binding, m_DT, &metrics);
        uint32_t width = i == 0 ? 100 : i == 3 ? 80 : 120;
        uint32_t height = i == 0 ? 50 : i == 3 ? 160 : 60;
        float width_ratio = 200.0f / width;
        float height_ratio = 400.0f / height;
        bool found_mouse = false;
        bool found_touch = false;
        dmInput::ActionIterator iterator = dmInput::IterateActions(m_Context);
        while (dmInput::ActionIterateNext(&iterator))
        {
            const dmInput::InputAction* action = dmInput::GetInputAction(&iterator);
            if (action->m_ActionId == dmHashString64("click"))
            {
                found_mouse = true;
                ASSERT_NEAR((mouse_x + 0.5f) * width_ratio, action->m_Position.m_X, 0.0001f);
                ASSERT_NEAR(400.0f - (mouse_y + 0.5f) * height_ratio, action->m_Position.m_Y, 0.0001f);
                ASSERT_EQ((float)height - 1.0f - mouse_y, action->m_Position.m_ScreenY);
                ASSERT_EQ(released, action->m_Released);
            }
            else if (action->m_ActionId == dmHashString64("touch"))
            {
                found_touch = true;
                ASSERT_EQ(1, action->m_Count);
                ASSERT_EQ((int32_t)((touch_x + 0.5f) * width_ratio), action->m_Touch[0].m_X);
                ASSERT_EQ((int32_t)(400.0f - (touch_y + 0.5f) * height_ratio), action->m_Touch[0].m_Y);
                ASSERT_EQ((int32_t)height - 1 - touch_y, action->m_Touch[0].m_ScreenY);
                ASSERT_EQ(released, action->m_Released);
            }
        }

        ASSERT_TRUE(found_mouse);
        ASSERT_TRUE(found_touch);
    }

    dmInput::DeleteBinding(binding);
}

// Real binding updates expose gamepad transitions and stable name hashes across binding reloads.
TEST_F(InputTest, GamepadMetadataAccessors)
{
    dmInputDDF::GamepadTrigger triggers[] = {
        { dmInputDDF::GAMEPAD_CONNECTED, "connected" },
        { dmInputDDF::GAMEPAD_DISCONNECTED, "disconnected" },
        { dmInputDDF::GAMEPAD_LSTICK_UP, "axis" },
    };
    dmInputDDF::InputBinding ddf = {};
    ddf.m_GamepadTrigger.m_Data = triggers;
    ddf.m_GamepadTrigger.m_Count = DM_ARRAY_SIZE(triggers);
    dmInput::HBinding binding = dmInput::NewBinding(m_Context);
    dmInput::SetBinding(binding, &ddf);
    dmInput::GamepadBinding* gamepad = binding->m_GamepadBindings[0];
    dmInput::GamepadConfig* map = GetGamepadConfigForLookup(m_Context, dmHashString32("null_device"));
    uint32_t axis_index = map->m_Inputs[dmInputDDF::GAMEPAD_LSTICK_UP].m_Index;

    dmHID::SetGamepadConnectivity(m_HidContext, 0, true);
    dmHID::Update(m_HidContext);
    dmInput::UpdateBinding(binding, m_DT);
    dmInput::ActionIterator iterator = dmInput::IterateActions(m_Context);
    ASSERT_TRUE(dmInput::ActionIterateNext(&iterator));
    ASSERT_TRUE(dmInput::ActionIsGamepadConnected(&iterator));
    ASSERT_FALSE(dmInput::ActionIsGamepadDisconnected(&iterator));
    ASSERT_EQ(dmHashString64("null_device"), dmInput::ActionGetGamepadNameHash(&iterator));

    gamepad->m_DeviceNameHash = dmHashString64("Controller A");
    dmHID::SetGamepadAxis(gamepad->m_Gamepad, axis_index, 1.0f);
    dmInput::UpdateBinding(binding, m_DT);
    iterator = dmInput::IterateActions(m_Context);
    ASSERT_TRUE(dmInput::ActionIterateNext(&iterator));
    ASSERT_EQ(1.0f, dmInput::ActionGetValue(&iterator));
    uint32_t index = 77;
    ASSERT_TRUE(dmInput::ActionGetGamepadIndex(&iterator, &index));
    ASSERT_EQ(0u, index);

    // Model an unavailable device name without changing the active action.
    gamepad->m_DeviceNameHash = 0;
    dmInput::UpdateBinding(binding, m_DT);
    gamepad->m_DeviceNameHash = dmHashString64("Controller A");
    dmHID::SetGamepadAxis(gamepad->m_Gamepad, axis_index, 0.0f);
    dmInput::UpdateBinding(binding, m_DT);
    iterator = dmInput::IterateActions(m_Context);
    ASSERT_TRUE(dmInput::ActionIterateNext(&iterator));
    ASSERT_TRUE(dmInput::ActionIsReleased(&iterator));
    ASSERT_EQ(0.0f, dmInput::ActionGetValue(&iterator));

    dmHID::SetGamepadConnectivity(m_HidContext, 0, false);
    dmInput::UpdateBinding(binding, m_DT);
    iterator = dmInput::IterateActions(m_Context);
    ASSERT_TRUE(dmInput::ActionIterateNext(&iterator));
    dmhash_t name_hash = dmInput::ActionGetGamepadNameHash(&iterator);
    dmInputDDF::InputBinding empty = {};
    dmInput::SetBinding(binding, &empty);
    ASSERT_EQ(dmHashString64("Controller A"), name_hash);
    ASSERT_TRUE(dmInput::ActionIsGamepadDisconnected(&iterator));
    dmInput::UpdateBinding(binding, m_DT);
    iterator = dmInput::IterateActions(m_Context);
    ASSERT_FALSE(dmInput::ActionIterateNext(&iterator));
    ASSERT_EQ(dmHashString64("Controller A"), name_hash);
    dmInput::DeleteBinding(binding);
}

#if DM_HAVE_KEYBOARD_SUPPORT
// Binding updates own the delivery batch; consumption preserves the observed values.
TEST_F(InputTest, OpaqueActionIterator)
{
    DM_STATIC_ASSERT(sizeof(dmInput::ActionIterator) == 2 * sizeof(uintptr_t), Invalid_Input_Iterator_Size);
    dmInputDDF::KeyTrigger trigger = { dmInputDDF::KEY_UP, "up" };
    dmInputDDF::InputBinding ddf = {};
    ddf.m_KeyTrigger.m_Data = &trigger;
    ddf.m_KeyTrigger.m_Count = 1;
    dmInput::HBinding binding = dmInput::NewBinding(m_Context);
    dmInput::SetBinding(binding, &ddf);
    dmHID::HKeyboard keyboard = dmHID::GetKeyboard(m_HidContext, 0);

    for (uint32_t frame = 0; frame < 3; ++frame)
    {
        dmHID::SetKey(keyboard, dmHID::KEY_UP, frame != 2);
        dmHID::Update(m_HidContext);
        dmInput::UpdateBinding(binding, 1.0f);
        dmInput::ActionIterator iterator = dmInput::IterateActions(m_Context);
        ASSERT_TRUE(dmInput::ActionIterateNext(&iterator));
        const dmInput::InputAction* action = dmInput::GetInputAction(&iterator);
        ASSERT_EQ(&m_Context->m_InputActions[0], action);
        ASSERT_FALSE(action->m_Consumed);
        dmInput::ConsumeAction(&iterator);
        ASSERT_TRUE(action->m_Consumed);
        ASSERT_EQ(dmHashString64("up"), dmInput::ActionGetId(&iterator));
        ASSERT_EQ(dmInput::ACTION_SOURCE_KEYBOARD, dmInput::ActionGetSource(&iterator));
        ASSERT_EQ(frame != 2 ? 1.0f : 0.0f, dmInput::ActionGetValue(&iterator));
        ASSERT_EQ(frame == 0, dmInput::ActionIsPressed(&iterator));
        ASSERT_EQ(frame == 2, dmInput::ActionIsReleased(&iterator));
        ASSERT_EQ(frame == 1, dmInput::ActionIsRepeated(&iterator));
        ASSERT_EQ((dmhash_t)0, dmInput::ActionGetGamepadNameHash(&iterator));
        ASSERT_FALSE(dmInput::ActionIterateNext(&iterator));
        ASSERT_FALSE(dmInput::ActionIterateNext(&iterator));
    }
    dmInput::DeleteBinding(binding);
}

// Independent cursors survive binding reload/deletion; the next update replaces the owned batch.
TEST_F(InputTest, IndependentActionIterators)
{
    dmInputDDF::KeyTrigger triggers[] = {
        { dmInputDDF::KEY_UP, "up" },
        { dmInputDDF::KEY_DOWN, "down" },
    };
    dmInputDDF::InputBinding ddf = {};
    ddf.m_KeyTrigger.m_Data = triggers;
    ddf.m_KeyTrigger.m_Count = DM_ARRAY_SIZE(triggers);
    dmInput::HBinding binding = dmInput::NewBinding(m_Context);
    dmInput::SetBinding(binding, &ddf);
    dmHID::HKeyboard keyboard = dmHID::GetKeyboard(m_HidContext, 0);
    dmHID::SetKey(keyboard, dmHID::KEY_UP, true);
    dmHID::SetKey(keyboard, dmHID::KEY_DOWN, true);
    dmHID::Update(m_HidContext);
    dmInput::UpdateBinding(binding, m_DT);

    dmInput::ActionIterator first = dmInput::IterateActions(m_Context);
    dmInput::ActionIterator second = dmInput::IterateActions(m_Context);
    ASSERT_TRUE(dmInput::ActionIterateNext(&first));
    ASSERT_TRUE(dmInput::ActionIterateNext(&second));
    dmhash_t first_id = dmInput::ActionGetId(&first);
    ASSERT_EQ(first_id, dmInput::ActionGetId(&second));
    ASSERT_TRUE(dmInput::ActionIterateNext(&first));
    dmhash_t second_id = dmInput::ActionGetId(&first);
    ASSERT_NE(first_id, second_id);
    ASSERT_TRUE(first_id == dmHashString64("up") || first_id == dmHashString64("down"));
    ASSERT_TRUE(second_id == dmHashString64("up") || second_id == dmHashString64("down"));
    ASSERT_EQ(first_id, dmInput::ActionGetId(&second));

    dmInputDDF::InputBinding empty = {};
    dmInput::SetBinding(binding, &empty);
    dmInput::DeleteBinding(binding);
    ASSERT_EQ(second_id, dmInput::ActionGetId(&first));
    ASSERT_TRUE(dmInput::ActionIterateNext(&second));
    ASSERT_EQ(second_id, dmInput::ActionGetId(&second));
    ASSERT_FALSE(dmInput::ActionIterateNext(&first));
    dmInput::ActionIterator latest = dmInput::IterateActions(m_Context);
    ASSERT_TRUE(dmInput::ActionIterateNext(&latest));
    ASSERT_EQ(first_id, dmInput::ActionGetId(&latest));

    binding = dmInput::NewBinding(m_Context);
    dmInput::SetBinding(binding, &empty);
    dmInput::UpdateBinding(binding, m_DT);
    latest = dmInput::IterateActions(m_Context);
    ASSERT_FALSE(dmInput::ActionIterateNext(&latest));
    dmInput::DeleteBinding(binding);
}

static void CaptureActionId(dmhash_t id, dmInput::Action*, void* user_data)
{
    dmArray<dmhash_t>* ids = (dmArray<dmhash_t>*)user_data;
    ids->Push(id);
}

// Native enumeration and public iteration share text-last ordering without engine-side sorting.
TEST_F(InputTest, ActionEnumerationTextLast)
{
    dmInputDDF::KeyTrigger key = { dmInputDDF::KEY_UP, "up" };
    dmInputDDF::TextTrigger text = { dmInputDDF::TEXT, "text" };
    dmInputDDF::InputBinding ddf = {};
    ddf.m_KeyTrigger.m_Data = &key;
    ddf.m_KeyTrigger.m_Count = 1;
    ddf.m_TextTrigger.m_Data = &text;
    ddf.m_TextTrigger.m_Count = 1;
    dmInput::HBinding binding = dmInput::NewBinding(m_Context);
    dmInput::SetBinding(binding, &ddf);
    dmHID::SetKey(dmHID::GetKeyboard(m_HidContext, 0), dmHID::KEY_UP, true);
    dmHID::AddKeyboardChar(m_HidContext, 'A');
    dmHID::Update(m_HidContext);
    dmInput::UpdateBinding(binding, m_DT);

    dmArray<dmhash_t> ids;
    ids.SetCapacity(2);
    dmInput::ForEachActive(binding, CaptureActionId, &ids);
    ASSERT_EQ(2u, ids.Size());
    ASSERT_EQ(dmHashString64("up"), ids[0]);
    ASSERT_EQ(dmHashString64("text"), ids[1]);
    dmInput::ActionIterator iterator = dmInput::IterateActions(m_Context);
    for (uint32_t i = 0; i < ids.Size(); ++i)
    {
        ASSERT_TRUE(dmInput::ActionIterateNext(&iterator));
        ASSERT_EQ(ids[i], dmInput::ActionGetId(&iterator));
    }
    ASSERT_FALSE(dmInput::ActionIterateNext(&iterator));
    dmInput::DeleteBinding(binding);
}
#endif

// New contexts and exhausted cursors have no actions without a completed binding update.
TEST(InputAPI, EmptyActionIterator)
{
    dmInput::NewContextParams params = {};
    dmInput::HContext context = dmInput::NewContext(params);
    dmInput::ActionIterator iterator = dmInput::IterateActions(context);
    ASSERT_FALSE(dmInput::ActionIterateNext(&iterator));
    ASSERT_FALSE(dmInput::ActionIterateNext(&iterator));
    dmInput::DeleteContext(context);
}

int main(int argc, char **argv)
{
    jc_test_init(&argc, argv);
    int ret = jc_test_run_all();
    return ret;
}
