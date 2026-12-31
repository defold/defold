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

#include <string.h>
#include <stdio.h>
#include <stdlib.h>

#include <dlib/hash.h>
#include <dlib/memprofile.h>
#include <dlib/log.h>
#include <dlib/math.h>
#include <dlib/profile.h>
#include <dlib/dstrings.h>
#include <dlib/static_assert.h>
#include <hid_gamepad_mapping.h>

#include "input.h"
#include "input_private.h"

namespace dmInput
{
    const uint32_t UNKNOWN_GAMEPAD_CONFIG_ID = dmHashString32("UNKNOWN_GAMEPAD_CONFIG_ID");
    static const uint32_t AUTOMATIC_GAMEPAD_CONFIG_ID = dmHashString32("AUTOMATIC_GAMEPAD_CONFIG_ID");
    static const uint16_t INVALID_INDEX = 0xFFFF;
    static const uint32_t GAMEPAD_GUID_SIZE = sizeof(dmHID::GamepadGuid);

    DM_STATIC_ASSERT(sizeof(dmHID::GamepadGuid) == 16, Invalid_Struct_Size);
    DM_STATIC_ASSERT(sizeof(Action) == 584, Invalid_Struct_Size); // Make sure we don't accidentally grow the struct

    dmHID::Key KEY_MAP[dmInputDDF::MAX_KEY_COUNT];
    dmHID::MouseButton MOUSE_BUTTON_MAP[dmInputDDF::MAX_KEY_COUNT];

    void InitKeyMap();
    void InitMouseButtonMap();
    bool g_Init = false;

    HContext NewContext(const NewContextParams& params)
    {
        DM_MEMORY_SCOPE("Input");
        if (!g_Init)
        {
            InitKeyMap();
            InitMouseButtonMap();
            g_Init = true;
        }
        Context* context = new Context();
        context->m_GamepadIndices.SetCapacity(16);
        context->m_UnmappedGamepads.SetCapacity(7, 16);
        context->m_HidContext = params.m_HidContext;
        context->m_RepeatDelay = params.m_RepeatDelay;
        context->m_RepeatInterval = params.m_RepeatInterval;
        context->m_PressedThreshold = 0.9f;
        context->m_GamepadDeadZone = params.m_GamepadDeadZone;
        context->m_LastWindowWidth = 0;
        context->m_LastWindowHeight = 0;
        return context;
    }

    void DeleteContext(HContext context)
    {
        if (!context)
        {
            return;
        }
        if (context->m_HidContext)
        {
            dmHID::SetGamepadConnectivityCallback(context->m_HidContext, 0, 0);
            dmHID::SetGamepadMappingChangedCallback(context->m_HidContext, 0, 0);
        }
        for (uint32_t i = 0; i < context->m_GamepadConfigs.Size(); ++i)
        {
            free(context->m_GamepadConfigs[i].m_RawMapping);
        }
        delete context;
    }

    static void MapGamePad(Binding* binding, uint32_t gamepad_index, bool connected);

    static void MapGamePadCbk(void* binding, const uint32_t* gamepad_index, bool* connected)
    {
        MapGamePad((Binding*)binding, *gamepad_index, *connected);
    }

    void Update(HContext context)
    {
        if (context->m_UnmappedGamepads.Size() && context->m_Binding)
        {
            context->m_UnmappedGamepads.Iterate<void>(MapGamePadCbk, context->m_Binding);
            context->m_UnmappedGamepads.Clear();
        }
    }

    void SetRepeat(HContext context, float delay, float interval)
    {
        context->m_RepeatDelay = delay;
        context->m_RepeatInterval = interval;
    }

    void SetWindowSize(HContext context, uint32_t width, uint32_t height)
    {
        if (width != 0 && height != 0)
        {
            context->m_LastWindowWidth = width;
            context->m_LastWindowHeight = height;
        }
    }

    HBinding NewBinding(HContext context)
    {
        Binding* binding = new Binding();
        binding->m_Context = context;
        binding->m_Actions.Clear();
        binding->m_GamepadBindings.SetCapacity(dmHID::MAX_GAMEPAD_COUNT);

        binding->m_TextBinding = 0;
        binding->m_AccelerationBinding = 0;
        binding->m_TouchDeviceBinding = 0;
        binding->m_MouseBinding = 0;
        binding->m_KeyboardBinding = 0;
        binding->m_DDFGamepadTriggersCount = 0;
        binding->m_DDFGamepadTriggersData = 0;
        binding->m_DDFGamepadTriggersCount = 0;

        context->m_Binding = binding;
        return binding;
    }

    static void ResetGamepadBindings(HBinding binding, GamepadBinding* gamepad_binding, uint32_t gamepad_index)
    {
        Action action;
        memset(&action, 0, sizeof(Action));
        action.m_IsGamepad = 1;
        action.m_Source = dmHID::INPUT_SOURCE_GAMEPAD;
        action.m_GamepadUnknown = gamepad_binding->m_DeviceId == UNKNOWN_GAMEPAD_CONFIG_ID;

        gamepad_binding->m_Index = gamepad_index;

        gamepad_binding->m_Triggers.SetCapacity(binding->m_DDFGamepadTriggersCount);
        gamepad_binding->m_Triggers.SetSize(0);
        gamepad_binding->m_Actions.Clear();
        gamepad_binding->m_Actions.SetCapacity(64, 256);

        action.m_GamepadIndex = gamepad_binding->m_Index;
        action.m_UserID       = 0;

        for (uint32_t i = 0; i < binding->m_DDFGamepadTriggersCount; ++i)
        {
            const dmInputDDF::GamepadTrigger& ddf_trigger = binding->m_DDFGamepadTriggersData[i];
            dmInput::GamepadTrigger trigger;
            trigger.m_ActionId = dmHashString64(ddf_trigger.m_Action);
            trigger.m_Input = ddf_trigger.m_Input;
            gamepad_binding->m_Triggers.Push(trigger);
            gamepad_binding->m_Actions.Put(trigger.m_ActionId, action);
        }
    }

    static uint32_t GamepadGuidHash32(const void* guid)
    {
        return dmHashBuffer32(guid, GAMEPAD_GUID_SIZE);
    }

    static int HexCharToInt(char c)
    {
        if (c >= '0' && c <= '9')
            return c - '0';
        if (c >= 'a' && c <= 'f')
            return c - 'a' + 10;
        if (c >= 'A' && c <= 'F')
            return c - 'A' + 10;
        return -1;
    }

    static bool ParseGamepadMappingGuid(const char* raw_mapping, dmHID::GamepadGuid* guid)
    {
        if (raw_mapping == 0 || strlen(raw_mapping) <= dmHID::MAX_GAMEPAD_GUID_LENGTH || raw_mapping[dmHID::MAX_GAMEPAD_GUID_LENGTH] != ',')
            return false;

        uint8_t guid_data[GAMEPAD_GUID_SIZE];
        for (uint32_t i = 0; i < GAMEPAD_GUID_SIZE; ++i)
        {
            const int hi = HexCharToInt(raw_mapping[i * 2 + 0]);
            const int lo = HexCharToInt(raw_mapping[i * 2 + 1]);
            if (hi < 0 || lo < 0)
                return false;
            guid_data[i] = (uint8_t) ((hi << 4) | lo);
        }

        memcpy(guid, guid_data, sizeof(*guid));
        return true;
    }

    static void ClearGamepadGuidCRC(dmHID::GamepadGuid* guid)
    {
        guid->m_CRC16 = 0;
    }

    static void ClearGamepadGuidVersion(dmHID::GamepadGuid* guid)
    {
        guid->m_Version = 0;
    }

    static bool GamepadGuidUsesVersion(const dmHID::GamepadGuid& guid)
    {
        // SDL uses driver signature 'm' for Apple GameController/MFi GUIDs.
        // Their version word is a generated profile signature, not a USB version.
        if (guid.m_DriverSignature == 'm')
            return false;

        return guid.m_Vendor != 0 && guid.m_Product != 0;
    }

    static GamepadConfig* GetGamepadConfigFromIndex(HContext context, uint32_t config_index)
    {
        assert(config_index < context->m_GamepadConfigs.Size());
        return &context->m_GamepadConfigs[config_index];
    }

    static GamepadConfig* GetGamepadConfigFromId(HBinding binding, const uint32_t config_id)
    {
        uint32_t* config_index = binding->m_Context->m_GamepadMaps.Get(config_id);
        if (config_index == 0x0)
        {
            return 0x0;
        }

        return GetGamepadConfigFromIndex(binding->m_Context, *config_index);
    }

    static GamepadConfig* GetGamepadConfigFromGuidMatch(HBinding binding, const dmHID::GamepadGuid& guid)
    {
        const uint32_t guid_id = GamepadGuidHash32(&guid);
        GamepadConfig* config = GetGamepadConfigFromId(binding, guid_id);
        if (config && config->m_Legacy == 0)
        {
            return config;
        }

        return 0x0;
    }

    static GamepadConfig* GetGamepadConfigFromGuid(HBinding binding, const dmHID::GamepadGuid& guid)
    {
        // Mirrors SDL_PrivateGetGamepadMappingForGUID in SDL src/joystick/SDL_gamepad.c:1405-1429:
        // exact match, then without CRC, then without version, then without both.
        GamepadConfig* config = GetGamepadConfigFromGuidMatch(binding, guid);
        if (config)
        {
            return config;
        }

        dmHID::GamepadGuid match_guid = guid;
        ClearGamepadGuidCRC(&match_guid);
        config = GetGamepadConfigFromGuidMatch(binding, match_guid);
        if (config)
        {
            return config;
        }

        if (GamepadGuidUsesVersion(guid))
        {
            match_guid = guid;
            ClearGamepadGuidVersion(&match_guid);
            config = GetGamepadConfigFromGuidMatch(binding, match_guid);
            if (config)
            {
                return config;
            }

            ClearGamepadGuidCRC(&match_guid);
            config = GetGamepadConfigFromGuidMatch(binding, match_guid);
            if (config)
            {
                return config;
            }
        }

        return 0x0;
    }

    static void ConfigureGamepadPacketLayout(HBinding binding, GamepadBinding* gamepad_binding, const GamepadConfig* config)
    {
        dmHID::HContext hid = binding->m_Context->m_HidContext;
        dmHID::HGamepad gamepad = gamepad_binding->m_Gamepad;
        const uint32_t support = dmHID::GetGamepadMappingSupport(hid, gamepad);
        const bool legacy = config->m_Legacy || (config->m_RawMapping && (support & dmHID::GAMEPAD_MAPPING_SUPPORT_PHYSICAL_DATABASE));
        dmHID::SetGamepadLayoutLegacy(gamepad, legacy);
        dmHID::SetGamepadMapping(hid, gamepad, config->m_RawMapping);
    }

    struct GamepadControlName
    {
        const char*         m_Name;
        dmInputDDF::Gamepad m_Input;
    };

    // Compatibility for assets compiled before Bob supplied the device's
    // alternate button order. Only those assets need the original SDL text.
    static void ReadLegacyPhysicalGamepadButtons(GamepadConfig& config)
    {
        static const GamepadControlName controls[] = {
            { "a", dmInputDDF::GAMEPAD_RPAD_DOWN }, { "b", dmInputDDF::GAMEPAD_RPAD_RIGHT },
            { "x", dmInputDDF::GAMEPAD_RPAD_LEFT }, { "y", dmInputDDF::GAMEPAD_RPAD_UP },
            { "back", dmInputDDF::GAMEPAD_BACK }, { "start", dmInputDDF::GAMEPAD_START },
            { "leftshoulder", dmInputDDF::GAMEPAD_LSHOULDER }, { "rightshoulder", dmInputDDF::GAMEPAD_RSHOULDER },
            { "leftstick", dmInputDDF::GAMEPAD_LSTICK_CLICK }, { "rightstick", dmInputDDF::GAMEPAD_RSTICK_CLICK },
            { "lefttrigger", dmInputDDF::GAMEPAD_LTRIGGER }, { "righttrigger", dmInputDDF::GAMEPAD_RTRIGGER },
            { "dpup", dmInputDDF::GAMEPAD_LPAD_UP }, { "dpdown", dmInputDDF::GAMEPAD_LPAD_DOWN },
            { "dpleft", dmInputDDF::GAMEPAD_LPAD_LEFT }, { "dpright", dmInputDDF::GAMEPAD_LPAD_RIGHT },
            { "-leftx", dmInputDDF::GAMEPAD_LSTICK_LEFT }, { "+leftx", dmInputDDF::GAMEPAD_LSTICK_RIGHT },
            { "-lefty", dmInputDDF::GAMEPAD_LSTICK_UP }, { "+lefty", dmInputDDF::GAMEPAD_LSTICK_DOWN },
            { "-rightx", dmInputDDF::GAMEPAD_RSTICK_LEFT }, { "+rightx", dmInputDDF::GAMEPAD_RSTICK_RIGHT },
            { "-righty", dmInputDDF::GAMEPAD_RSTICK_UP }, { "+righty", dmInputDDF::GAMEPAD_RSTICK_DOWN },
        };
        DM_STATIC_ASSERT(DM_ARRAY_SIZE(controls) == dmInputDDF::GAMEPAD_GUIDE, physical_gamepad_controls);

        const char* fields = strchr(config.m_RawMapping + dmHID::MAX_GAMEPAD_GUID_LENGTH + 1, ',');
        if (!fields)
        {
            return;
        }

        // Like the compiled map, use the last assigned source for each action.
        const char* bindings[dmInputDDF::MAX_GAMEPAD_COUNT] = {};
        dmArray<char> source;
        const uint32_t size = (uint32_t)strlen(fields);
        source.SetCapacity(size);
        source.SetSize(size);
        memcpy(source.Begin(), fields + 1, size);
        char* cursor = 0;
        for (char* name = dmStrTok(source.Begin(), ",", &cursor); name; name = dmStrTok(0, ",", &cursor))
        {
            char* value = dmHID::ParseGamepadMappingField(name);
            if (!value || !*value)
            {
                continue;
            }

            for (unsigned i = 0; i < DM_ARRAY_SIZE(controls); ++i)
            {
                if (dmStrCaseCmp(name, controls[i].m_Name) == 0)
                {
                    bindings[controls[i].m_Input] = value;
                    break;
                }
            }
        }

        // A legacy button number may describe an analog trigger. Restore
        // physical indices only for sources Bob compiled as buttons.
        for (unsigned i = 0; i < DM_ARRAY_SIZE(bindings); ++i)
        {
            GamepadInput& input = config.m_Inputs[i];
            const char* value = bindings[i];
            if (input.m_Type != dmInputDDF::GAMEPAD_TYPE_BUTTON || !value || *value != 'b')
            {
                continue;
            }

            char* end = 0;
            const unsigned long button = strtoul(value + 1, &end, 10);
            if (end == value + 1 || *end || button >= dmHID::MAX_GAMEPAD_BUTTON_COUNT)
            {
                continue;
            }

            input.m_PhysicalButton = (uint8_t)button;
            input.m_HasPhysicalButton = 1;
        }
    }

    static bool ResolveGamepadConfig(dmHID::HGamepad gamepad, const GamepadConfig* config, bool fallback, dmHID::GamepadMapping* mapping)
    {
        if (!config || !dmHID::ResolveGamepadMapping(gamepad, config->m_Guid, (dmHID::GamepadMappingLayout)config->m_Layout,
                                                     config->m_RawMapping, fallback, mapping))
        {
            return false;
        }

        // Without a driver transform, the compiled layout describes the stick pairs.
        if (mapping->m_StickLayout == dmHID::GAMEPAD_STICKS_UNSPECIFIED)
        {
            if (config->m_Layout == dmInputDDF::GAMEPAD_LAYOUT_SDL || config->m_Layout == dmInputDDF::GAMEPAD_LAYOUT_SDL_HID)
            {
                mapping->m_StickLayout = dmHID::GAMEPAD_STICKS_SDL;
            }
            else if (config->m_Layout == dmInputDDF::GAMEPAD_LAYOUT_XINPUT || config->m_Layout == dmInputDDF::GAMEPAD_LAYOUT_XINPUT_HID ||
                     config->m_Layout == dmInputDDF::GAMEPAD_LAYOUT_XINPUT_HID_EXACT)
            {
                mapping->m_StickLayout = dmHID::GAMEPAD_STICKS_MAPPED;
            }
        }

        return true;
    }

    static void GetGamepadGuidString(HBinding binding, dmHID::HGamepad gamepad, char guid_string[dmHID::MAX_GAMEPAD_GUID_LENGTH + 1])
    {
        dmHID::GamepadGuid guid = {};
        if (dmHID::GetGamepadDeviceGuid(binding->m_Context->m_HidContext, gamepad, &guid))
        {
            dmHID::FormatGamepadGuid(&guid, guid_string);
        }
        else
        {
            dmStrlCpy(guid_string, "<none>", dmHID::MAX_GAMEPAD_GUID_LENGTH + 1);
        }
    }

    static void LogGamepadMapping(HBinding binding, uint32_t gamepad_index, dmHID::HGamepad gamepad, const GamepadConfig* config, const char* matched_legacy_name)
    {
        char device_name[dmHID::MAX_GAMEPAD_NAME_LENGTH];
        char device_guid_string[dmHID::MAX_GAMEPAD_GUID_LENGTH + 1];
        dmHID::GetGamepadDeviceName(binding->m_Context->m_HidContext, gamepad, device_name);
        GetGamepadGuidString(binding, gamepad, device_guid_string);

        const bool is_legacy = config->m_Legacy != 0;
        const char* mapping_name = config->m_DeviceName;
        if (mapping_name[0] == 0)
        {
            mapping_name = "<unnamed>";
        }

        if (config->m_DeviceId == AUTOMATIC_GAMEPAD_CONFIG_ID)
        {
            dmLogInfo("Gamepad %d '%s' guid=%s using automatic mapping.", gamepad_index, device_name, device_guid_string);
        }
        else if (config->m_DeviceId == UNKNOWN_GAMEPAD_CONFIG_ID)
        {
            dmLogInfo("Gamepad %d '%s' guid=%s using raw fallback (legacy=%s).", gamepad_index, device_name, device_guid_string, is_legacy ? "true" : "false");
        }
        else if (is_legacy)
        {
            if (matched_legacy_name && matched_legacy_name[0])
            {
                mapping_name = matched_legacy_name;
            }
            dmLogInfo("Gamepad %d '%s' guid=%s using legacy mapping '%s'.", gamepad_index, device_name, device_guid_string, mapping_name);
        }
        else
        {
            char mapping_guid_string[dmHID::MAX_GAMEPAD_GUID_LENGTH + 1];
            if (config->m_Legacy == 0)
            {
                dmHID::FormatGamepadGuid(&config->m_Guid, mapping_guid_string);
            }
            else
            {
                dmStrlCpy(mapping_guid_string, "<none>", dmHID::MAX_GAMEPAD_GUID_LENGTH + 1);
            }
            if (strcmp(device_guid_string, mapping_guid_string) == 0)
            {
                dmLogInfo("Gamepad %d '%s' guid=%s", gamepad_index, device_name, device_guid_string);
            }
            else
            {
                dmLogInfo("Gamepad %d '%s' guid=%s using GUID mapping '%s' (mapping_guid=%s).", gamepad_index, device_name, device_guid_string, mapping_name, mapping_guid_string);
            }
        }
    }

    static GamepadConfig* GetGamepadConfig(HBinding binding, dmHID::HGamepad gamepad, char device_name_out[dmHID::MAX_GAMEPAD_NAME_LENGTH],
                                           dmHID::GamepadMapping* mapping)
    {
        /*
         * NOTE: We used to log a warning here but the warning is removed for the following reasons:
         *  - The input-binding file covers several platforms and certain platforms
         *    doesn't have support for e.g. pads. But more importantly, sometimes you might have
         *    a device connected but sometimes not. It should be up to the user and we shouldn't
         *    spam out warnings in such cases. In other words. It's impossible to tell whether the
         *    warning is appropriate or not.
         *  - We should also have support dynamic pad-connections. Whether a pad is connected
         *    or not should be up to the game-ui.
         */
        dmHID::GamepadGuid guid = {};
        *mapping = dmHID::GamepadMapping();
        bool has_guid = dmHID::GetGamepadDeviceGuid(binding->m_Context->m_HidContext, gamepad, &guid);
        const uint32_t mapping_support = dmHID::GetGamepadMappingSupport(binding->m_Context->m_HidContext, gamepad);
        if (has_guid)
        {
            GamepadConfig* config = GetGamepadConfigFromGuid(binding, guid);
            if (ResolveGamepadConfig(gamepad, config, false, mapping))
            {
                if (mapping->m_UsePhysicalButtons && !config->m_HasDirectInputButtons &&
                    (config->m_Layout == dmInputDDF::GAMEPAD_LAYOUT_UNSPECIFIED || config->m_Layout == dmInputDDF::GAMEPAD_LAYOUT_XINPUT))
                {
                    ReadLegacyPhysicalGamepadButtons(*config);
                }

                dmStrlCpy(device_name_out, config->m_DeviceName, dmHID::MAX_GAMEPAD_NAME_LENGTH);
                return config;
            }
        }

        dmHID::SetGamepadLayoutLegacy(gamepad, true); // by setting legacy mode, we'll get a different device name

        char device_name[dmHID::MAX_GAMEPAD_NAME_LENGTH];
        dmHID::GetGamepadDeviceName(binding->m_Context->m_HidContext, gamepad, device_name);

        if (device_name[0] == 0)
            return 0x0;

        GamepadConfig* best_config = 0x0;
        uint32_t best_config_name_index = 0;

        uint32_t num_names = 0;
        const char* device_names[1];

        device_names[num_names++] = device_name;

        for (uint32_t i = 0; i < num_names; ++i)
        {
            GamepadConfig* config = GetGamepadConfigFromId(binding, dmHashString32(device_names[i]));
            if (!config)
                continue;

            best_config            = config;
            best_config_name_index = i;

            // if we have found a config with a valid gamepad id, we don't look further.
            if (best_config->m_DeviceId != UNKNOWN_GAMEPAD_CONFIG_ID)
            {
                break;
            }
        }

        if (best_config)
        {
            dmStrlCpy(device_name_out, device_names[best_config_name_index], dmHID::MAX_GAMEPAD_NAME_LENGTH);
            return best_config;
        }

        // A driver may offer a less specific identity after explicit GUID and name matches.
        dmHID::GamepadGuid fallback;
        if (has_guid && dmHID::GetGamepadFallbackGuid(gamepad, guid, &fallback))
        {
            GamepadConfig* config = GetGamepadConfigFromGuidMatch(binding, fallback);
            if (ResolveGamepadConfig(gamepad, config, true, mapping))
            {
                dmStrlCpy(device_name_out, config->m_DeviceName, dmHID::MAX_GAMEPAD_NAME_LENGTH);
                return config;
            }
        }

        if ((mapping_support & dmHID::GAMEPAD_MAPPING_SUPPORT_AUTOMATIC) != 0)
        {
            GamepadConfig* config = GetGamepadConfigFromId(binding, AUTOMATIC_GAMEPAD_CONFIG_ID);
            if (config)
            {
                mapping->m_StickLayout = dmHID::GAMEPAD_STICKS_MAPPED;
                dmHID::SetGamepadLayoutLegacy(gamepad, false);
                dmHID::GetGamepadDeviceName(binding->m_Context->m_HidContext, gamepad, device_name_out);
                return config;
            }
        }

        dmStrlCpy(device_name_out, device_name, dmHID::MAX_GAMEPAD_NAME_LENGTH);
        return GetGamepadConfigFromId(binding, UNKNOWN_GAMEPAD_CONFIG_ID);
    }

    static GamepadBinding* NewGamepadBinding(HBinding binding, uint32_t gamepad_index, bool connecting)
    {
        if (binding->m_Context->m_GamepadMaps.Size() == 0)
        {
            return 0x0;
        }

        dmHID::HGamepad gamepad = dmHID::GetGamepad(binding->m_Context->m_HidContext, gamepad_index);

        char device_name_out[dmHID::MAX_GAMEPAD_NAME_LENGTH] = {};
        dmHID::GamepadMapping mapping;
        GamepadConfig* selected_config = GetGamepadConfig(binding, gamepad, device_name_out, &mapping);
        if (selected_config)
        {
            GamepadBinding* gamepad_binding = new GamepadBinding();
            memset(gamepad_binding, 0, sizeof(*gamepad_binding));
            gamepad_binding->m_Gamepad = gamepad;
            gamepad_binding->m_Mapping = mapping;
            gamepad_binding->m_DeviceId = selected_config->m_DeviceId;
            gamepad_binding->m_MappingPrepared = connecting || dmHID::IsGamepadConnected(gamepad);

            ConfigureGamepadPacketLayout(binding, gamepad_binding, selected_config);

            if (selected_config->m_DeviceId == UNKNOWN_GAMEPAD_CONFIG_ID)
            {
                char device_name[dmHID::MAX_GAMEPAD_NAME_LENGTH];
                dmHID::GetGamepadDeviceName(binding->m_Context->m_HidContext, gamepad, device_name);
                dmLogWarning("No gamepad map found for gamepad %d (%s). The raw gamepad map will be used.", gamepad_index, device_name);
            }

            if (gamepad_binding->m_MappingPrepared)
            {
                gamepad_binding->m_DeviceNameHash = device_name_out[0] ? dmHashString64(device_name_out) : 0;
                LogGamepadMapping(binding, gamepad_index, gamepad, selected_config, device_name_out);
            }
            ResetGamepadBindings(binding, gamepad_binding, gamepad_index);
            return gamepad_binding;
        }
        else
        {
            char device_name[dmHID::MAX_GAMEPAD_NAME_LENGTH];
            dmHID::GetGamepadDeviceName(binding->m_Context->m_HidContext, gamepad, device_name);

            if (device_name[0])
            {
                dmLogWarning("No gamepad map found for gamepad %d (%s). Ignored.", gamepad_index, device_name);
            }
        }
        return 0x0;
    }

    // Both reconnects and driver changes need the correct layout before HID decodes the first packet.
    static void PrepareGamepadMapping(HBinding binding, GamepadBinding* gamepad_binding)
    {
        char device_name_out[dmHID::MAX_GAMEPAD_NAME_LENGTH] = {};
        GamepadConfig* config = GetGamepadConfig(binding, gamepad_binding->m_Gamepad, device_name_out, &gamepad_binding->m_Mapping);
        gamepad_binding->m_DeviceNameHash = device_name_out[0] ? dmHashString64(device_name_out) : 0;
        if (config)
        {
            gamepad_binding->m_DeviceId = config->m_DeviceId;
            ConfigureGamepadPacketLayout(binding, gamepad_binding, config);
            gamepad_binding->m_MappingPrepared = true;
            gamepad_binding->m_NoMapWarning = 0;
            LogGamepadMapping(binding, gamepad_binding->m_Index, gamepad_binding->m_Gamepad, config, device_name_out);
        }
    }

    static void OnGamepadMappingChanged(dmHID::HGamepad gamepad, void* userdata)
    {
        HBinding binding = ((Context*)userdata)->m_Binding;
        if (!binding)
        {
            return;
        }

        for (uint32_t i = 0; i < binding->m_GamepadBindings.Size(); ++i)
        {
            GamepadBinding* pad = binding->m_GamepadBindings[i];
            if (pad->m_Gamepad == gamepad)
            {
                // Triggers and action history belong to the player, even if the driver changes.
                PrepareGamepadMapping(binding, pad);
                for (uint32_t j = 0; j < pad->m_Triggers.Size(); ++j)
                {
                    Action* action = pad->m_Actions.Get(pad->m_Triggers[j].m_ActionId);
                    action->m_GamepadUnknown = pad->m_DeviceId == UNKNOWN_GAMEPAD_CONFIG_ID;
                }

                return;
            }
        }
    }

    static void SetupGamepadBindings(HBinding binding)
    {
        Context* context = binding->m_Context;
        if (context->m_HidContext)
        {
            dmHID::SetGamepadMappingChangedCallback(context->m_HidContext, OnGamepadMappingChanged, context);
        }

        for (uint32_t i = 0; i < binding->m_GamepadBindings.Size(); ++i)
        {
            delete binding->m_GamepadBindings[i];
        }
        binding->m_GamepadBindings.SetSize(0);
        for (uint32_t gamepad_index = 0; gamepad_index < dmHID::MAX_GAMEPAD_COUNT; ++gamepad_index)
        {
            GamepadBinding* gamepad_binding = NewGamepadBinding(binding, gamepad_index, false);
            if (gamepad_binding)
            {
                binding->m_GamepadBindings.Push(gamepad_binding);
            }
        }
    }

    static dmInputDDF::GamepadTrigger* CopyGamepadTrigger(const dmInputDDF::GamepadTrigger* orig, uint32_t count)
    {
        dmInputDDF::GamepadTrigger* copy = new dmInputDDF::GamepadTrigger[count];

        for (uint32_t i = 0; i < count; ++i)
        {
            copy[i].m_Input = orig[i].m_Input;
            size_t str_len = strlen(orig[i].m_Action) + 1;
            copy[i].m_Action = new char[str_len];
            dmStrlCpy((char*)copy[i].m_Action, orig[i].m_Action, str_len);
            ((char*)copy[i].m_Action)[str_len-1] = '\0';
        }

        return copy;
    }

    static void DeleteGamepadTrigger(dmInputDDF::GamepadTrigger* triggers, uint32_t count)
    {
        for (uint32_t i = 0; i < count; ++i)
        {
            delete [] triggers[i].m_Action;
        }

        delete [] triggers;
    }

    void SetBinding(HBinding binding, dmInputDDF::InputBinding* ddf)
    {
        uint32_t total_actions = ddf->m_KeyTrigger.m_Count +
            ddf->m_MouseTrigger.m_Count +
            ddf->m_TouchTrigger.m_Count +
            ddf->m_TextTrigger.m_Count + 2;

        uint32_t current_capacity = binding->m_Actions.Capacity();
        if (total_actions > current_capacity) {
            binding->m_Actions.OffsetCapacity(total_actions - current_capacity);
        }
        binding->m_Actions.Clear();

        Action action;
        memset(&action, 0, sizeof(Action));
        // add null action for mouse movement
        binding->m_Actions.Put(0, action);
        if (ddf->m_KeyTrigger.m_Count > 0)
        {
            if (binding->m_KeyboardBinding == 0x0)
            {
                binding->m_KeyboardBinding = new KeyboardBinding();
                memset(binding->m_KeyboardBinding, 0, sizeof(*binding->m_KeyboardBinding));

                binding->m_KeyboardBinding->m_Keyboard = dmHID::GetKeyboard(binding->m_Context->m_HidContext, 0);
            }
            else
            {
                binding->m_KeyboardBinding->m_Triggers.SetSize(0);
            }
            binding->m_KeyboardBinding->m_Triggers.SetCapacity(ddf->m_KeyTrigger.m_Count);
            for (uint32_t i = 0; i < ddf->m_KeyTrigger.m_Count; ++i)
            {
                const dmInputDDF::KeyTrigger& ddf_trigger = ddf->m_KeyTrigger[i];
                dmInput::KeyTrigger trigger;
                trigger.m_ActionId = dmHashString64(ddf_trigger.m_Action);
                trigger.m_Input = ddf_trigger.m_Input;
                binding->m_KeyboardBinding->m_Triggers.Push(trigger);
                binding->m_Actions.Put(trigger.m_ActionId, action);
            }
        }
        else if (binding->m_KeyboardBinding != 0x0)
        {
            delete binding->m_KeyboardBinding;
            binding->m_KeyboardBinding = 0x0;
        }
        if (ddf->m_MouseTrigger.m_Count > 0)
        {
            if (binding->m_MouseBinding == 0x0)
            {
                binding->m_MouseBinding = new MouseBinding();
                memset(binding->m_MouseBinding, 0, sizeof(*binding->m_MouseBinding));

                binding->m_MouseBinding->m_Mouse = dmHID::GetMouse(binding->m_Context->m_HidContext, 0);
            }
            else
            {
                binding->m_MouseBinding->m_Triggers.SetSize(0);
            }
            binding->m_MouseBinding->m_Triggers.SetCapacity(ddf->m_MouseTrigger.m_Count);
            for (uint32_t i = 0; i < ddf->m_MouseTrigger.m_Count; ++i)
            {
                const dmInputDDF::MouseTrigger& ddf_trigger = ddf->m_MouseTrigger[i];
                dmInput::MouseTrigger trigger;
                trigger.m_ActionId = dmHashString64(ddf_trigger.m_Action);
                trigger.m_Input = ddf_trigger.m_Input;
                binding->m_MouseBinding->m_Triggers.Push(trigger);
                binding->m_Actions.Put(trigger.m_ActionId, action);
            }
            // Mouse move action
            binding->m_Actions.Put(0, action);
        }
        else if (binding->m_MouseBinding != 0x0)
        {
            delete binding->m_MouseBinding;
            binding->m_MouseBinding = 0x0;
        }

        if (binding->m_DDFGamepadTriggersData) {
            DeleteGamepadTrigger(binding->m_DDFGamepadTriggersData, binding->m_DDFGamepadTriggersCount);
        }

        binding->m_PendingGamepadActions.SetSize(0);
        binding->m_DDFGamepadTriggersData = NULL;
        binding->m_DDFGamepadTriggersCount = ddf->m_GamepadTrigger.m_Count;
        if (ddf->m_GamepadTrigger.m_Count > 0)
        {
            binding->m_DDFGamepadTriggersData = CopyGamepadTrigger(ddf->m_GamepadTrigger.m_Data, binding->m_DDFGamepadTriggersCount);
            SetupGamepadBindings(binding);
        }

        uint32_t touch_count = ddf->m_TouchTrigger.m_Count;
        if (touch_count > 0)
        {
            if (binding->m_TouchDeviceBinding == 0x0)
            {
                binding->m_TouchDeviceBinding = new TouchDeviceBinding();
                memset(binding->m_TouchDeviceBinding, 0, sizeof(*binding->m_TouchDeviceBinding));

                binding->m_TouchDeviceBinding->m_TouchDevice = dmHID::GetTouchDevice(binding->m_Context->m_HidContext, 0);
            }
            else
            {
                binding->m_TouchDeviceBinding->m_Triggers.SetSize(0);
            }
            binding->m_TouchDeviceBinding->m_Triggers.SetCapacity(touch_count);
            for (uint32_t i = 0; i < touch_count; ++i)
            {
                const dmInputDDF::TouchTrigger& ddf_trigger = ddf->m_TouchTrigger[i];
                dmInput::TouchTrigger trigger;
                trigger.m_ActionId = dmHashString64(ddf_trigger.m_Action);
                trigger.m_Input = ddf_trigger.m_Input;
                binding->m_TouchDeviceBinding->m_Triggers.Push(trigger);
                binding->m_Actions.Put(trigger.m_ActionId, action);
            }
            // Mouse move action
            binding->m_Actions.Put(0, action);
        }
        else if (binding->m_TouchDeviceBinding != 0x0)
        {
            delete binding->m_TouchDeviceBinding;
            binding->m_TouchDeviceBinding = 0x0;
        }

        uint32_t text_count = ddf->m_TextTrigger.m_Count;
        if (text_count > 0)
        {
            if (binding->m_TextBinding == 0x0)
            {
                binding->m_TextBinding = new TextBinding();
                memset(binding->m_TextBinding, 0, sizeof(*binding->m_TextBinding));
            }
            else
            {
                binding->m_TextBinding->m_Triggers.SetSize(0);
            }
            binding->m_TextBinding->m_Triggers.SetCapacity(text_count);
            for (uint32_t i = 0; i < text_count; ++i)
            {
                const dmInputDDF::TextTrigger& ddf_trigger = ddf->m_TextTrigger[i];
                dmInput::TextTrigger trigger;
                trigger.m_ActionId = dmHashString64(ddf_trigger.m_Action);
                trigger.m_Input = ddf_trigger.m_Input;
                binding->m_TextBinding->m_Triggers.Push(trigger);
                binding->m_Actions.Put(trigger.m_ActionId, action);
            }
            binding->m_Actions.Put(0, action);
        }
        else if (binding->m_TextBinding != 0x0)
        {
            delete binding->m_TextBinding;
            binding->m_TextBinding = 0x0;
        }

        if (binding->m_AccelerationBinding != 0x0)
        {
            binding->m_AccelerationBinding->m_Action.m_AccelerationSet = 0;
        }
    }

    void DeleteBinding(HBinding binding)
    {
        binding->m_Context->m_Binding = 0;

        if (binding->m_KeyboardBinding != 0x0)
            delete binding->m_KeyboardBinding;
        if (binding->m_MouseBinding != 0x0)
            delete binding->m_MouseBinding;
        for (uint32_t i = 0; i < binding->m_GamepadBindings.Size(); ++i)
        {
            delete binding->m_GamepadBindings[i];
        }
        if (binding->m_TouchDeviceBinding != 0x0)
            delete binding->m_TouchDeviceBinding;
        if (binding->m_AccelerationBinding != 0x0)
            delete binding->m_AccelerationBinding;
        if (binding->m_TextBinding != 0x0)
            delete binding->m_TextBinding;
        if (binding->m_DDFGamepadTriggersData != 0x0) {
            DeleteGamepadTrigger(binding->m_DDFGamepadTriggersData, binding->m_DDFGamepadTriggersCount);
        }
        delete binding;
    }

    static bool PutGamepadConfigLookup(HContext context, uint32_t lookup_id, uint32_t config_index)
    {
        if (context->m_GamepadMaps.Get(lookup_id) != 0x0)
        {
            return false;
        }

        context->m_GamepadMaps.Put(lookup_id, config_index);
        return true;
    }

    static void PutGamepadGuidFallback(HContext context, const dmHID::GamepadGuid& guid, uint32_t device_id, uint32_t config_index)
    {
        const uint32_t fallback_id = GamepadGuidHash32(&guid);
        if (fallback_id == device_id)
        {
            return;
        }

        PutGamepadConfigLookup(context, fallback_id, config_index);
    }

    static void RegisterGamepadGuidFallbacks(HContext context, const dmHID::GamepadGuid& guid, uint32_t device_id, uint32_t config_index)
    {
        dmHID::GamepadGuid fallback_guid = guid;
        ClearGamepadGuidCRC(&fallback_guid);
        PutGamepadGuidFallback(context, fallback_guid, device_id, config_index);

        if (GamepadGuidUsesVersion(guid))
        {
            fallback_guid = guid;
            ClearGamepadGuidVersion(&fallback_guid);
            PutGamepadGuidFallback(context, fallback_guid, device_id, config_index);

            ClearGamepadGuidCRC(&fallback_guid);
            PutGamepadGuidFallback(context, fallback_guid, device_id, config_index);
        }
    }

    static void SetAutomaticGamepadAxis(GamepadConfig* config, dmInputDDF::Gamepad input, uint16_t index, bool negate, bool scale, bool clamp)
    {
        GamepadInput& gamepad_input = config->m_Inputs[input];
        gamepad_input.m_Index  = index;
        gamepad_input.m_Type   = dmInputDDF::GAMEPAD_TYPE_AXIS;
        gamepad_input.m_Negate = negate ? 1 : 0;
        gamepad_input.m_Scale  = scale ? 1 : 0;
        gamepad_input.m_Clamp  = clamp ? 1 : 0;
    }

    static void SetAutomaticGamepadButton(GamepadConfig* config, dmInputDDF::Gamepad input, uint16_t index)
    {
        GamepadInput& gamepad_input = config->m_Inputs[input];
        gamepad_input.m_Index = index;
        gamepad_input.m_Type  = dmInputDDF::GAMEPAD_TYPE_BUTTON;
    }

    static void SetAutomaticGamepadHat(GamepadConfig* config, dmInputDDF::Gamepad input, uint16_t mask)
    {
        GamepadInput& gamepad_input = config->m_Inputs[input];
        gamepad_input.m_Index   = 0;
        gamepad_input.m_Type    = dmInputDDF::GAMEPAD_TYPE_HAT;
        gamepad_input.m_HatMask = mask;
    }

    // Creates the engine mapping for a native driver's canonical SDL-style
    // packet. This is used when the driver provides semantic gamepad controls
    // but gamecontrollerdb.txt has no matching row for the device GUID.
    static GamepadConfig CreateAutomaticGamepadConfig(float dead_zone)
    {
        GamepadConfig config = {};
        config.m_DeadZone = dead_zone;
        config.m_DeviceId = AUTOMATIC_GAMEPAD_CONFIG_ID;
        dmStrlCpy(config.m_DeviceName, "<automatic>", sizeof(config.m_DeviceName));

        for (uint32_t i = 0; i < DM_ARRAY_SIZE(config.m_Inputs); ++i)
            config.m_Inputs[i].m_Index = INVALID_INDEX;

        SetAutomaticGamepadAxis(&config, dmInputDDF::GAMEPAD_LSTICK_LEFT,  dmHID::GAMEPAD_MAPPED_AXIS_LEFT_X, true,  false, true);
        SetAutomaticGamepadAxis(&config, dmInputDDF::GAMEPAD_LSTICK_RIGHT, dmHID::GAMEPAD_MAPPED_AXIS_LEFT_X, false, false, true);
        SetAutomaticGamepadAxis(&config, dmInputDDF::GAMEPAD_LSTICK_DOWN,  dmHID::GAMEPAD_MAPPED_AXIS_LEFT_Y, false, false, true);
        SetAutomaticGamepadAxis(&config, dmInputDDF::GAMEPAD_LSTICK_UP,    dmHID::GAMEPAD_MAPPED_AXIS_LEFT_Y, true,  false, true);
        SetAutomaticGamepadAxis(&config, dmInputDDF::GAMEPAD_RSTICK_LEFT,  dmHID::GAMEPAD_MAPPED_AXIS_RIGHT_X, true,  false, true);
        SetAutomaticGamepadAxis(&config, dmInputDDF::GAMEPAD_RSTICK_RIGHT, dmHID::GAMEPAD_MAPPED_AXIS_RIGHT_X, false, false, true);
        SetAutomaticGamepadAxis(&config, dmInputDDF::GAMEPAD_RSTICK_DOWN,  dmHID::GAMEPAD_MAPPED_AXIS_RIGHT_Y, false, false, true);
        SetAutomaticGamepadAxis(&config, dmInputDDF::GAMEPAD_RSTICK_UP,    dmHID::GAMEPAD_MAPPED_AXIS_RIGHT_Y, true,  false, true);
        SetAutomaticGamepadAxis(&config, dmInputDDF::GAMEPAD_LTRIGGER,     dmHID::GAMEPAD_MAPPED_AXIS_LEFT_TRIGGER,  false, true, false);
        SetAutomaticGamepadAxis(&config, dmInputDDF::GAMEPAD_RTRIGGER,     dmHID::GAMEPAD_MAPPED_AXIS_RIGHT_TRIGGER, false, true, false);

        SetAutomaticGamepadButton(&config, dmInputDDF::GAMEPAD_RPAD_DOWN,    dmHID::GAMEPAD_MAPPED_BUTTON_A);
        SetAutomaticGamepadButton(&config, dmInputDDF::GAMEPAD_RPAD_RIGHT,   dmHID::GAMEPAD_MAPPED_BUTTON_B);
        SetAutomaticGamepadButton(&config, dmInputDDF::GAMEPAD_RPAD_LEFT,    dmHID::GAMEPAD_MAPPED_BUTTON_X);
        SetAutomaticGamepadButton(&config, dmInputDDF::GAMEPAD_RPAD_UP,      dmHID::GAMEPAD_MAPPED_BUTTON_Y);
        SetAutomaticGamepadButton(&config, dmInputDDF::GAMEPAD_BACK,         dmHID::GAMEPAD_MAPPED_BUTTON_BACK);
        SetAutomaticGamepadButton(&config, dmInputDDF::GAMEPAD_START,        dmHID::GAMEPAD_MAPPED_BUTTON_START);
        SetAutomaticGamepadButton(&config, dmInputDDF::GAMEPAD_LSTICK_CLICK, dmHID::GAMEPAD_MAPPED_BUTTON_LEFT_THUMB);
        SetAutomaticGamepadButton(&config, dmInputDDF::GAMEPAD_RSTICK_CLICK, dmHID::GAMEPAD_MAPPED_BUTTON_RIGHT_THUMB);
        SetAutomaticGamepadButton(&config, dmInputDDF::GAMEPAD_LSHOULDER,    dmHID::GAMEPAD_MAPPED_BUTTON_LEFT_SHOULDER);
        SetAutomaticGamepadButton(&config, dmInputDDF::GAMEPAD_RSHOULDER,    dmHID::GAMEPAD_MAPPED_BUTTON_RIGHT_SHOULDER);
        SetAutomaticGamepadButton(&config, dmInputDDF::GAMEPAD_GUIDE,        dmHID::GAMEPAD_MAPPED_BUTTON_GUIDE);

        SetAutomaticGamepadHat(&config, dmInputDDF::GAMEPAD_LPAD_UP,    0x1);
        SetAutomaticGamepadHat(&config, dmInputDDF::GAMEPAD_LPAD_RIGHT, 0x2);
        SetAutomaticGamepadHat(&config, dmInputDDF::GAMEPAD_LPAD_DOWN,  0x4);
        SetAutomaticGamepadHat(&config, dmInputDDF::GAMEPAD_LPAD_LEFT,  0x8);
        return config;
    }

    void RegisterGamepads(HContext context, const dmInputDDF::GamepadMapsRuntime* ddf)
    {
        DM_MEMORY_SCOPE("Input/Gamepads");

        const uint32_t config_count = ddf->m_Mappings.m_Count + 2;
        if (config_count > context->m_GamepadConfigs.Capacity())
        {
            context->m_GamepadConfigs.SetCapacity(config_count);
        }

        const uint32_t lookup_count = config_count + ddf->m_Mappings.m_Count * 3;
        if (lookup_count > context->m_GamepadMaps.Capacity())
        {
            context->m_GamepadMaps.SetCapacity(lookup_count);
        }

        const uint32_t automatic_gamepad_config_index = context->m_GamepadConfigs.Size();
        context->m_GamepadConfigs.Push(CreateAutomaticGamepadConfig(context->m_GamepadDeadZone));
        context->m_GamepadMaps.Put(AUTOMATIC_GAMEPAD_CONFIG_ID, automatic_gamepad_config_index);

        // Add a gamepad config that will be used when an unidentified gamepad
        // is connected. This will allow developers to at least read raw button,
        // axis and hat data and do their own mappings.
        GamepadConfig unknownGamepadConfig = {};
        unknownGamepadConfig.m_DeadZone = 0.0f;
        unknownGamepadConfig.m_DeviceId = UNKNOWN_GAMEPAD_CONFIG_ID;
        dmStrlCpy(unknownGamepadConfig.m_DeviceName, "<unknown>", sizeof(unknownGamepadConfig.m_DeviceName));
        unknownGamepadConfig.m_Legacy = 1;
        memset(unknownGamepadConfig.m_Inputs, 0, sizeof(unknownGamepadConfig.m_Inputs));
        for (uint32_t j = 0; j < (sizeof(unknownGamepadConfig.m_Inputs) / sizeof(struct GamepadInput)); ++j)
        {
            unknownGamepadConfig.m_Inputs[j].m_Index = INVALID_INDEX;
        }
        const uint32_t unknown_gamepad_config_index = context->m_GamepadConfigs.Size();
        context->m_GamepadConfigs.Push(unknownGamepadConfig);
        context->m_GamepadMaps.Put(UNKNOWN_GAMEPAD_CONFIG_ID, unknown_gamepad_config_index);

        for (uint32_t i = 0; i < ddf->m_Mappings.m_Count; ++i)
        {
            const dmInputDDF::GamepadMapRuntime& gamepad_map = ddf->m_Mappings[i];
            GamepadConfig config = {};
            dmHID::GamepadGuid mapping_guid = {};
            const bool has_guid = ParseGamepadMappingGuid(gamepad_map.m_RawMapping, &mapping_guid);
            const bool use_runtime_dead_zone = has_guid && gamepad_map.m_DeadZone == 0.0f;
            config.m_DeadZone = use_runtime_dead_zone ? context->m_GamepadDeadZone : gamepad_map.m_DeadZone;
            dmStrlCpy(config.m_DeviceName, gamepad_map.m_Device, sizeof(config.m_DeviceName));
            memset(config.m_Inputs, 0, sizeof(config.m_Inputs));
            for (uint32_t j = 0; j < (sizeof(config.m_Inputs) / sizeof(struct GamepadInput)); ++j)
            {
                config.m_Inputs[j].m_Index = INVALID_INDEX;
            }

            for (uint32_t j = 0; j < gamepad_map.m_Map.m_Count; ++j)
            {
                const dmInputDDF::GamepadMapEntry& entry = gamepad_map.m_Map[j];
                GamepadInput& input = config.m_Inputs[entry.m_Input];
                // Older assets can override a whole-stick binding with one direction.
                // The new source replaces the previous modifiers as well as the index.
                input = GamepadInput();
                input.m_Index = (uint16_t)entry.m_Index;
                input.m_Type = entry.m_Type;
                if (entry.m_Type == dmInputDDF::GAMEPAD_TYPE_BUTTON && entry.m_Index < gamepad_map.m_DirectInputButtons.m_Count)
                {
                    const uint32_t button = gamepad_map.m_DirectInputButtons[entry.m_Index];
                    if (button < dmHID::MAX_GAMEPAD_BUTTON_COUNT)
                    {
                        input.m_PhysicalButton = (uint8_t)button;
                        input.m_HasPhysicalButton = 1;
                    }
                }
                if (entry.m_Type == dmInputDDF::GAMEPAD_TYPE_HAT)
                {
                    input.m_HatMask = entry.m_HatMask;
                }
                for (uint32_t k = 0; k < entry.m_Mod.m_Count; ++k)
                {
                    switch (entry.m_Mod[k].m_Mod)
                    {
                    case dmInputDDF::GAMEPAD_MODIFIER_CLAMP:
                        input.m_Clamp = 1;
                        break;
                    case dmInputDDF::GAMEPAD_MODIFIER_NEGATE:
                        input.m_Negate = 1;
                        break;
                    case dmInputDDF::GAMEPAD_MODIFIER_SCALE:
                        input.m_Scale = 1;
                        break;
                    default:
                        break;
                    }
                }
            }

            GamepadConfig gamepad_config = config;
            const uint32_t device_id = has_guid
                ? GamepadGuidHash32(&mapping_guid)
                : dmHashString32(gamepad_map.m_Device);
            gamepad_config.m_Legacy = has_guid ? 0 : 1;
            gamepad_config.m_DeviceId = device_id;

            if (has_guid)
            {
                gamepad_config.m_Guid = mapping_guid;
                gamepad_config.m_Layout = gamepad_map.m_Layout;
                gamepad_config.m_HasDirectInputButtons = gamepad_map.m_DirectInputButtons.m_Count != 0;
            }

            uint32_t* existing_config_index = context->m_GamepadMaps.Get(device_id);
            if (existing_config_index != 0x0 && GetGamepadConfigFromIndex(context, *existing_config_index)->m_DeviceId == device_id)
            {
                dmLogWarning("Gamepad map for device '%s' already registered.", gamepad_map.m_Device);
                continue;
            }

            if (has_guid && gamepad_map.m_RawMapping && gamepad_map.m_RawMapping[0] != 0)
                gamepad_config.m_RawMapping = strdup(gamepad_map.m_RawMapping);

            const uint32_t gamepad_config_index = context->m_GamepadConfigs.Size();
            context->m_GamepadConfigs.Push(gamepad_config);
            context->m_GamepadMaps.Put(device_id, gamepad_config_index);

            if (has_guid)
            {
                RegisterGamepadGuidFallbacks(context, gamepad_config.m_Guid, device_id, gamepad_config_index);
            }
        }
    }

    // Only centered axes belong in the radial dead zone. A scaled trigger
    // can drive one direction while the other still identifies the stick.
    static uint16_t GetStickAxis(const GamepadInput& negative, const GamepadInput& positive)
    {
        if (negative.m_Type == dmInputDDF::GAMEPAD_TYPE_AXIS && !negative.m_Scale && negative.m_Index != INVALID_INDEX)
        {
            return negative.m_Index;
        }

        return positive.m_Type == dmInputDDF::GAMEPAD_TYPE_AXIS && !positive.m_Scale ? positive.m_Index : INVALID_INDEX;
    }

    static void ApplyStickDeadZone(dmHID::GamepadPacket* packet, float deadzone_sq, uint16_t horizontal, uint16_t vertical)
    {
        if (horizontal >= dmHID::MAX_GAMEPAD_AXIS_COUNT || vertical >= dmHID::MAX_GAMEPAD_AXIS_COUNT)
        {
            return;
        }

        float& x = packet->m_Axis[horizontal];
        float& y = packet->m_Axis[vertical];
        if (x * x + y * y <= deadzone_sq)
        {
            x = 0.0f;
            y = 0.0f;
        }
    }

    static void ApplyGamepadDeadZones(dmHID::GamepadPacket* packet, const GamepadConfig* config, const dmHID::GamepadMapping& mapping)
    {
        const float deadzone_sq = config->m_DeadZone * config->m_DeadZone;
        if (mapping.m_StickLayout == dmHID::GAMEPAD_STICKS_SDL)
        {
            // Axis 2 is LT or shared Z, even when a stick direction is assigned to it.
            ApplyStickDeadZone(packet, deadzone_sq, 0, 1);
            ApplyStickDeadZone(packet, deadzone_sq, 3, 4);
            return;
        }

        if (mapping.m_StickLayout == dmHID::GAMEPAD_STICKS_MAPPED)
        {
            // Normalized packets have fixed stick axes even when an action uses a trigger or button.
            ApplyStickDeadZone(packet, deadzone_sq, dmHID::GAMEPAD_MAPPED_AXIS_LEFT_X, dmHID::GAMEPAD_MAPPED_AXIS_LEFT_Y);
            ApplyStickDeadZone(packet, deadzone_sq, dmHID::GAMEPAD_MAPPED_AXIS_RIGHT_X, dmHID::GAMEPAD_MAPPED_AXIS_RIGHT_Y);
            return;
        }

        const GamepadInput* inputs = config->m_Inputs;
        ApplyStickDeadZone(packet, deadzone_sq,
                           GetStickAxis(inputs[dmInputDDF::GAMEPAD_LSTICK_LEFT], inputs[dmInputDDF::GAMEPAD_LSTICK_RIGHT]),
                           GetStickAxis(inputs[dmInputDDF::GAMEPAD_LSTICK_UP], inputs[dmInputDDF::GAMEPAD_LSTICK_DOWN]));
        ApplyStickDeadZone(packet, deadzone_sq,
                           GetStickAxis(inputs[dmInputDDF::GAMEPAD_RSTICK_LEFT], inputs[dmInputDDF::GAMEPAD_RSTICK_RIGHT]),
                           GetStickAxis(inputs[dmInputDDF::GAMEPAD_RSTICK_UP], inputs[dmInputDDF::GAMEPAD_RSTICK_DOWN]));
    }

    static float ApplyGamepadModifiers(dmHID::GamepadPacket* packet, const GamepadInput& input, GamepadBinding* binding)
    {
        const dmHID::GamepadMapping& mapping = binding->m_Mapping;
        if (mapping.m_UsePhysicalButtons && input.m_HasPhysicalButton)
        {
            // The named packet may already be in HID order. The alternate
            // index always addresses the unmodified DirectInput sample.
            return dmHID::GetGamepadButton(&binding->m_Packet, input.m_PhysicalButton) ? 1.0f : 0.0f;
        }

        float v = 0.0f;
        switch (input.m_Type)
        {
            case dmInputDDF::GAMEPAD_TYPE_AXIS:
            {
                v = packet->m_Axis[input.m_Index];
                if (input.m_Negate)
                {
                    v = -v;
                }

                if (input.m_Scale && (mapping.m_HalfAxisMask & (1U << input.m_Index)))
                {
                    return dmMath::Clamp(v, 0.0f, 1.0f);
                }

                if (input.m_Scale)
                {
                    v = (v + 1.0f) * 0.5f;
                }

                if (input.m_Clamp)
                {
                    v = dmMath::Clamp(v, 0.0f, 1.0f);
                }

                break;
            }
            case dmInputDDF::GAMEPAD_TYPE_BUTTON:
            {
                v = dmHID::GetGamepadButton(packet, input.m_Index) ? 1.0f : 0.0f;
                break;
            }
            case dmInputDDF::GAMEPAD_TYPE_HAT:
            {
                uint8_t t = 0;
                bool s = dmHID::GetGamepadHat(packet, input.m_Index, &t);
                if (s && (t & input.m_HatMask))
                {
                    v = 1.0f;
                }

                break;
            }
        }

        return v;
    }

    void ClearAction(void*, const dmhash_t* id, Action* action)
    {
        // Active inputs replace the source; the final release keeps the previous source.
        action->m_PrevValue = action->m_Value;
        action->m_Value = 0.0f;
        // Disconnected gamepads skip the trigger update that normally replaces these flags.
        action->m_Pressed = 0;
        action->m_Released = 0;
        action->m_Repeated = 0;
        action->m_Dirty = 0;
        action->m_PositionSet = 0;
        action->m_AccelerationSet = 0;
        action->m_Count = 0;
        action->m_HasText = 0;
        action->m_GamepadDisconnected = 0;
        action->m_GamepadConnected = 0;
        action->m_HasGamepadPacket = 0;
    }

    static void UpdateActionPressedReleased(Action* action, const Context* context)
    {
        float pressed_threshold = context->m_PressedThreshold;
        action->m_Pressed = (action->m_PrevValue < pressed_threshold && action->m_Value >= pressed_threshold) ? 1 : 0;
        action->m_Released = (action->m_PrevValue >= pressed_threshold && action->m_Value < pressed_threshold) ? 1 : 0;
    }

    // A control omitted by the new mapping has no trigger update to release it.
    // Controls still mapped will replace this initial zero with the current sample.
    static void ClearRemappedGamepadAction(Context* context, const dmhash_t* id, Action* action)
    {
        ClearAction(0, id, action);
        if (action->m_PrevValue != 0.0f)
        {
            action->m_Dirty = 1;
            UpdateActionPressedReleased(action, context);
        }
    }

    static void UpdateActionRepeat(Action* action, const Context* context, float dt)
    {
        if (action->m_Value >= context->m_PressedThreshold)
        {
            if (action->m_Pressed)
            {
                action->m_RepeatTimer = context->m_RepeatDelay;
            }
            else
            {
                action->m_RepeatTimer -= dt;
                if (action->m_RepeatTimer <= 0.0f)
                {
                    action->m_Repeated = true;
                    action->m_RepeatTimer += context->m_RepeatInterval;
                }
            }
        }
    }

    static void CollectInputActions(HBinding binding, float dt, const WindowMetrics* window_metrics);

    void UpdateBinding(HBinding binding, float dt)
    {
        UpdateBinding(binding, dt, 0);
    }

    void UpdateBinding(HBinding binding, float dt, const WindowMetrics* window_metrics)
    {
        DM_PROFILE(__FUNCTION__);
        binding->m_Actions.Iterate<void>(ClearAction, 0x0);

        dmHID::HContext hid_context = binding->m_Context->m_HidContext;
        if (binding->m_KeyboardBinding != 0x0)
        {
            KeyboardBinding* keyboard_binding = binding->m_KeyboardBinding;
            dmHID::KeyboardPacket* packet = &keyboard_binding->m_Packet;
            if (dmHID::GetKeyboardPacket(keyboard_binding->m_Keyboard, packet))
            {
                const dmArray<KeyTrigger>& triggers = keyboard_binding->m_Triggers;
                for (uint32_t i = 0; i < triggers.Size(); ++i)
                {
                    const KeyTrigger& trigger = triggers[i];
                    float v = dmHID::GetKey(packet, KEY_MAP[trigger.m_Input]) ? 1.0f : 0.0f;
                    Action* action = binding->m_Actions.Get(trigger.m_ActionId);
                    if (action != 0x0)
                    {
                        if (v != 0.0f)
                        {
                            action->m_Source = dmHID::INPUT_SOURCE_KEYBOARD;
                        }
                        if (dmMath::Abs(action->m_Value) < v)
                        {
                            action->m_Value = v;
                        }

                        UpdateActionPressedReleased(action, binding->m_Context);
                    }
                }
            }
        }
        if (binding->m_TextBinding != 0x0)
        {
            TextBinding* text_binding = binding->m_TextBinding;

            dmHID::TextPacket* text_packet = &text_binding->m_TextPacket;
            if (dmHID::GetTextPacket(hid_context, text_packet))
            {
                const dmArray<TextTrigger>& triggers = text_binding->m_Triggers;
                for (uint32_t i = 0; i < triggers.Size(); ++i)
                {
                    const TextTrigger& trigger = triggers[i];
                    if (trigger.m_Input == dmInputDDF::TEXT)
                    {
                        Action* action = binding->m_Actions.Get(trigger.m_ActionId);
                        if (action != 0x0)
                        {
                            action->m_Count = dmMath::Min(text_packet->m_Size, dmHID::MAX_CHAR_COUNT - 1);
                            memcpy(action->m_Text, text_packet->m_Text, action->m_Count);
                            action->m_HasText = action->m_Count > 0;
                            if (action->m_HasText)
                            {
                                action->m_Source = dmHID::INPUT_SOURCE_TEXT;
                            }
                        }
                    }
                }
            }

            dmHID::MarkedTextPacket* marked_packet = &text_binding->m_MarkedTextPacket;
            if (dmHID::GetMarkedTextPacket(hid_context, marked_packet))
            {
                const dmArray<TextTrigger>& triggers = text_binding->m_Triggers;
                for (uint32_t i = 0; i < triggers.Size(); ++i)
                {
                    const TextTrigger& trigger = triggers[i];
                    if (trigger.m_Input == dmInputDDF::MARKED_TEXT)
                    {
                        Action* action = binding->m_Actions.Get(trigger.m_ActionId);
                        if (action != 0x0)
                        {
                            action->m_Count = dmMath::Min(marked_packet->m_Size, dmHID::MAX_CHAR_COUNT - 1);
                            memcpy(action->m_Text, marked_packet->m_Text, action->m_Count);
                            action->m_HasText = marked_packet->m_HasText || action->m_Count > 0;
                            if (action->m_HasText)
                            {
                                action->m_Source = dmHID::INPUT_SOURCE_TEXT;
                            }
                        }
                    }
                }
            }
        }
        if (binding->m_MouseBinding != 0x0)
        {
            MouseBinding* mouse_binding = binding->m_MouseBinding;
            dmHID::MousePacket* packet = &mouse_binding->m_Packet;
            dmHID::MousePacket* prev_packet = &mouse_binding->m_PreviousPacket;
            if (dmHID::GetMousePacket(mouse_binding->m_Mouse, packet))
            {
                const dmArray<MouseTrigger>& triggers = mouse_binding->m_Triggers;
                for (uint32_t i = 0; i < triggers.Size(); ++i)
                {
                    const MouseTrigger& trigger = triggers[i];
                    float v = 0.0f;
                    dmHID::InputSource source = dmHID::INPUT_SOURCE_MOUSE;
                    switch (trigger.m_Input)
                    {
                    case dmInputDDF::MOUSE_WHEEL_UP:
                        v = (float) (packet->m_Wheel - prev_packet->m_Wheel);
                        break;
                    case dmInputDDF::MOUSE_WHEEL_DOWN:
                        v = (float) -(packet->m_Wheel - prev_packet->m_Wheel);
                        break;
                    default:
                    {
                        dmHID::MouseButton button = MOUSE_BUTTON_MAP[trigger.m_Input];
                        v = dmHID::GetMouseButton(packet, button) ? 1.0f : 0.0f;
                        if (button == dmHID::MOUSE_BUTTON_LEFT && packet->m_LeftButtonFromTouch)
                        {
                            source = dmHID::INPUT_SOURCE_TOUCH;
                        }
                        break;
                    }
                    }

                    v = dmMath::Clamp(v, 0.0f, 1.0f);
                    Action* action = binding->m_Actions.Get(trigger.m_ActionId);

                    if (action != 0x0)
                    {
                        if (v != 0.0f)
                        {
                            action->m_Source = source;
                        }
                        if (dmMath::Abs(action->m_Value) < v)
                        {
                            action->m_Value = v;
                        }
                        action->m_X = packet->m_PositionX;
                        action->m_Y = packet->m_PositionY;
                        action->m_DX = packet->m_PositionX - prev_packet->m_PositionX;
                        action->m_DY = packet->m_PositionY - prev_packet->m_PositionY;
                        action->m_PositionSet = 1;
                        UpdateActionPressedReleased(action, binding->m_Context);
                    }

                }
                // mouse movement action
                Action* action = binding->m_Actions.Get(0);
                if (action != 0x0)
                {
                    action->m_X = packet->m_PositionX;
                    action->m_Y = packet->m_PositionY;
                    action->m_DX = packet->m_PositionX - prev_packet->m_PositionX;
                    action->m_DY = packet->m_PositionY - prev_packet->m_PositionY;
                    action->m_PositionSet = 1;
                    if (action->m_DX != 0 || action->m_DY != 0)
                    {
                        action->m_Source = packet->m_PositionFromTouch ? dmHID::INPUT_SOURCE_TOUCH : dmHID::INPUT_SOURCE_MOUSE;
                    }
                }

                *prev_packet = *packet;
            }
        }

        if (binding->m_GamepadBindings.Size() > 0)
        {
            for (uint32_t i = 0; i < binding->m_GamepadBindings.Size(); ++i)
            {
                GamepadBinding* gamepad_binding = binding->m_GamepadBindings[i];
                if (gamepad_binding == 0x0) {
                    continue;
                }

                if (gamepad_binding->m_MappingPrepared && gamepad_binding->m_Connected)
                {
                    gamepad_binding->m_Actions.Iterate<Context>(ClearRemappedGamepadAction, binding->m_Context);
                }
                else
                {
                    gamepad_binding->m_Actions.Iterate<void>(ClearAction, 0x0);
                }

                dmHID::Gamepad* gamepad = gamepad_binding->m_Gamepad;
                const bool connected = dmHID::IsGamepadConnected(gamepad);
                const bool prev_connected = gamepad_binding->m_Connected;
                if (connected && !prev_connected && !gamepad_binding->m_MappingPrepared)
                {
                    // Polling can discover a new mapping without a connection callback.
                    char device_name_out[dmHID::MAX_GAMEPAD_NAME_LENGTH] = {};
                    GamepadConfig* selected_config = GetGamepadConfig(binding, gamepad, device_name_out, &gamepad_binding->m_Mapping);
                    gamepad_binding->m_DeviceNameHash = device_name_out[0] ? dmHashString64(device_name_out) : 0;
                    if (selected_config)
                    {
                        if (gamepad_binding->m_DeviceId != selected_config->m_DeviceId)
                        {
                            gamepad_binding->m_DeviceId = selected_config->m_DeviceId;
                            ResetGamepadBindings(binding, gamepad_binding, gamepad_binding->m_Index);
                        }

                        ConfigureGamepadPacketLayout(binding, gamepad_binding, selected_config);
                        LogGamepadMapping(binding, gamepad_binding->m_Index, gamepad, selected_config, device_name_out);
                    }

                    gamepad_binding->m_NoMapWarning = 0;
                }

                // HID can connect and disconnect while minimized, before the game observes either event.
                gamepad_binding->m_MappingPrepared = false;
                gamepad_binding->m_Connected = connected;

                // Need to check if it was previously connected to be able
                // to pass along a disconnect trigger.
                if (connected || prev_connected)
                {
                    GamepadConfig* config = GetGamepadConfigFromId(binding, gamepad_binding->m_DeviceId);
                    if (config != 0x0)
                    {
                        // Named controls may be translated and dead-zoned. GAMEPAD_RAW always sees the original sample.
                        dmHID::GetGamepadPacket(gamepad, &gamepad_binding->m_Packet);
                        dmHID::GamepadPacket packet = gamepad_binding->m_Packet;
                        if (gamepad_binding->m_Mapping.m_Transform)
                        {
                            gamepad_binding->m_Mapping.m_Transform(&packet);
                        }

                        ApplyGamepadDeadZones(&packet, config, gamepad_binding->m_Mapping);

                        // Scaling a cleared axis would turn it into a half-pressed trigger.
                        const bool controls_available = connected && !packet.m_InputLost;
                        const dmArray<GamepadTrigger>& triggers = gamepad_binding->m_Triggers;
                        for (uint32_t i = 0; i < triggers.Size(); ++i)
                        {
                            const GamepadTrigger& trigger = triggers[i];
                            const GamepadInput& input = config->m_Inputs[trigger.m_Input];

                            if ((trigger.m_Input == dmInputDDF::GAMEPAD_CONNECTED && packet.m_GamepadConnected) ||
                                (trigger.m_Input == dmInputDDF::GAMEPAD_DISCONNECTED && packet.m_GamepadDisconnected))
                            {
                                Action* action = gamepad_binding->m_Actions.Get(trigger.m_ActionId);
                                if (action != 0x0)
                                {
                                    action->m_GamepadDisconnected = packet.m_GamepadDisconnected;
                                    action->m_GamepadConnected = packet.m_GamepadConnected;

                                    if (action->m_GamepadConnected)
                                    {
                                        // Reporting the connection must not reconfigure a packet that HID already sampled.
                                        char device_name[dmHID::MAX_GAMEPAD_NAME_LENGTH];
                                        const char* name = config->m_DeviceName;
                                        if (config->m_DeviceId == AUTOMATIC_GAMEPAD_CONFIG_ID || config->m_DeviceId == UNKNOWN_GAMEPAD_CONFIG_ID)
                                        {
                                            dmHID::GetGamepadDeviceName(binding->m_Context->m_HidContext, gamepad, device_name);
                                            name = device_name;
                                        }

                                        gamepad_binding->m_DeviceNameHash = name[0] ? dmHashString64(name) : 0;
                                        dmHID::GamepadGuid gamepad_guid = {};
                                        dmHID::GetGamepadDeviceGuid(binding->m_Context->m_HidContext, gamepad, &gamepad_guid);
                                        action->m_GamepadGuid = gamepad_guid;

                                        action->m_Count = (int16_t) dmStrlCpy(action->m_Text, name, sizeof(action->m_Text));
                                        action->m_HasText = action->m_Count > 0;
                                        uint32_t user_id32 = 0;
                                        dmHID::GetGamepadUserId(binding->m_Context->m_HidContext, gamepad_binding->m_Gamepad, &user_id32);
                                        action->m_UserID = (uint16_t)user_id32;
                                    }
                                }
                            }
                            else if (trigger.m_Input == dmInputDDF::GAMEPAD_RAW)
                            {
                                Action* action = gamepad_binding->m_Actions.Get(trigger.m_ActionId);
                                if (action != 0x0)
                                {
                                    action->m_GamepadPacket = gamepad_binding->m_Packet;
                                    action->m_HasGamepadPacket = 1;
                                    UpdateActionPressedReleased(action, binding->m_Context);
                                }
                            }
                            else
                            {
                                if (input.m_Index != INVALID_INDEX)
                                {
                                    float v = controls_available ? ApplyGamepadModifiers(&packet, input, gamepad_binding) : 0.0f;
                                    Action* action = gamepad_binding->m_Actions.Get(trigger.m_ActionId);
                                    if (action != 0x0)
                                    {
                                        if (dmMath::Abs(action->m_Value) < dmMath::Abs(v))
                                        {
                                            action->m_Value = v;
                                        }

                                        // ClearAction resets this once per frame. A later button
                                        // sharing the action must preserve an axis return to zero.
                                        if (input.m_Type == dmInputDDF::GAMEPAD_TYPE_AXIS && action->m_PrevValue != action->m_Value)
                                        {
                                            action->m_Dirty = 1;
                                        }

                                        UpdateActionPressedReleased(action, binding->m_Context);
                                    }
                                }
                            }
                        }
                    }
                    else
                    {
                        if (!gamepad_binding->m_NoMapWarning)
                        {
                            dmLogWarning("No gamepad map registered for gamepad %d, not used.", gamepad_binding->m_Index);
                            gamepad_binding->m_NoMapWarning = 1;
                        }
                    }
                }
            }
        }
        if (binding->m_TouchDeviceBinding != 0x0)
        {
            TouchDeviceBinding* touch_device_binding = binding->m_TouchDeviceBinding;
            dmHID::TouchDevicePacket* packet = &touch_device_binding->m_Packet;
            dmHID::TouchDevicePacket* prev_packet = &touch_device_binding->m_PreviousPacket;
            if (dmHID::GetTouchDevicePacket(touch_device_binding->m_TouchDevice, packet))
            {
                const dmArray<TouchTrigger>& triggers = touch_device_binding->m_Triggers;
                for (uint32_t i = 0; i < triggers.Size(); ++i)
                {
                    const TouchTrigger& trigger = triggers[i];
                    Action* action = binding->m_Actions.Get(trigger.m_ActionId);
                    if (action != 0x0)
                    {
                        // TODO: Given the packet and prev_packet we could re-map the trigger inputs such that the summed deltas
                        // was minimized, giving continuous strokes of input

                        int32_t tn = packet->m_TouchCount;
                        if (tn > 0)
                        {
                            action->m_Source = dmHID::INPUT_SOURCE_TOUCH;
                        }
                        // NOTE: We assume dmHID::MAX_TOUCH_COUNT for both source and destination here
                        assert(tn <= (int32_t) (sizeof(action->m_Touch) / sizeof(action->m_Touch[0])));
                        action->m_Value = 0;
                        for (int j = 0; j < tn; ++j) {
                            action->m_Touch[j] = packet->m_Touches[j];
                            dmHID::Phase p = packet->m_Touches[j].m_Phase;
                            if (j == 0)
                            {
                                action->m_X = action->m_Touch[j].m_X;
                                action->m_Y = action->m_Touch[j].m_Y;
                                action->m_DX = action->m_Touch[j].m_DX;
                                action->m_DY = action->m_Touch[j].m_DY;
                                action->m_PositionSet = 1;
                            }
                            if (p == dmHID::PHASE_BEGAN || p == dmHID::PHASE_MOVED || p == dmHID::PHASE_STATIONARY)
                            {
                                action->m_Value = 1.0;
                            }
                        }

                        UpdateActionPressedReleased(action, binding->m_Context);
                        action->m_Count = packet->m_TouchCount;
                    }
                }
                *prev_packet = *packet;
            }
        }
        if (dmHID::IsAccelerometerConnected(hid_context))
        {
            if (binding->m_AccelerationBinding == 0x0)
            {
                binding->m_AccelerationBinding = new AccelerationBinding();
                binding->m_AccelerationBinding->m_Action.m_Source = dmHID::INPUT_SOURCE_ACCELEROMETER;
            }
            dmHID::AccelerationPacket packet;
            dmHID::GetAccelerationPacket(hid_context, &packet);
            Action* action = &binding->m_AccelerationBinding->m_Action;
            action->m_AccX = packet.m_X;
            action->m_AccY = packet.m_Y;
            action->m_AccZ = packet.m_Z;
            action->m_AccelerationSet = 1;
        }
        else if (binding->m_AccelerationBinding != 0x0 && binding->m_AccelerationBinding->m_Action.m_AccelerationSet)
        {
            binding->m_AccelerationBinding->m_Action.m_AccelerationSet = 0;
        }

        CollectInputActions(binding, dt, window_metrics);
    }

    const Action* GetAction(HBinding binding, dmhash_t action_id)
    {
        return binding->m_Actions.Get(action_id);
    }

    float GetValue(HGamepadBinding binding, dmhash_t action_id)
    {
        Action* action = binding->m_Actions.Get(action_id);
        if (action != 0x0)
            return action->m_Value;
        else
            return 0.0f;
    }

    bool Pressed(HGamepadBinding binding, dmhash_t action_id)
    {
        Action* action = binding->m_Actions.Get(action_id);
        if (action != 0x0)
            return action->m_Pressed;
        else
            return false;
    }

    bool Released(HGamepadBinding binding, dmhash_t action_id)
    {
        Action* action = binding->m_Actions.Get(action_id);
        if (action != 0x0)
            return action->m_Released;
        else
            return false;
    }

    bool Repeated(HGamepadBinding binding, dmhash_t action_id)
    {
        Action* action = binding->m_Actions.Get(action_id);
        if (action != 0x0)
            return action->m_Repeated;
        else
            return false;
    }

    float GetValue(HBinding binding, dmhash_t action_id)
    {
        Action* action = binding->m_Actions.Get(action_id);
        if (action != 0x0)
            return action->m_Value;
        else
            return 0.0f;
    }

    bool Pressed(HBinding binding, dmhash_t action_id)
    {
        Action* action = binding->m_Actions.Get(action_id);
        if (action != 0x0)
            return action->m_Pressed;
        else
            return false;
    }

    bool Released(HBinding binding, dmhash_t action_id)
    {
        Action* action = binding->m_Actions.Get(action_id);
        if (action != 0x0)
            return action->m_Released;
        else
            return false;
    }

    bool Repeated(HBinding binding, dmhash_t action_id)
    {
        Action* action = binding->m_Actions.Get(action_id);
        if (action != 0x0)
            return action->m_Repeated;
        else
            return false;
    }

    struct CallbackData
    {
        ActionCallback m_Callback;
        void* m_UserData;
        bool           m_HasText;
    };

    void ForEachActiveCallback(CallbackData* data, const dmhash_t* key, Action* action)
    {
        if ((action->m_HasText != 0) != data->m_HasText)
        {
            return;
        }
        bool active = action->m_Value != 0.0f || action->m_Pressed || action->m_Released || action->m_Count > 0;
        active = active || action->m_GamepadConnected || action->m_GamepadDisconnected;
        active = active || action->m_Dirty; // e.g. for analog stick action being released
        active = active || action->m_HasGamepadPacket; // Raw gamepad data
        active = active || action->m_HasText; // Text input
        active = active || (*key == 0 && action->m_PositionSet && (action->m_DX != 0 || action->m_DY != 0)); // Mouse move action
        if (active)
        {
            data->m_Callback(*key, action, data->m_UserData);
        }
    }

    void ForEachActive(HBinding binding, ActionCallback callback, void* user_data)
    {
        CallbackData data;
        data.m_Callback = callback;
        data.m_UserData = user_data;
        // Deliver key events before text that may replace existing characters.
        for (uint32_t text = 0; text < 2; ++text)
        {
            data.m_HasText = text != 0;
            binding->m_Actions.Iterate<CallbackData>(ForEachActiveCallback, &data);
            for (uint32_t i = 0; i < binding->m_GamepadBindings.Size(); ++i)
            {
                GamepadBinding* gamepad_binding = binding->m_GamepadBindings[i];
                if (gamepad_binding == 0x0)
                {
                    continue;
                }
                gamepad_binding->m_Actions.Iterate<CallbackData>(ForEachActiveCallback, &data);
            }
            if (!text && binding->m_AccelerationBinding != 0x0 && binding->m_AccelerationBinding->m_Action.m_AccelerationSet)
            {
                // Both devices use an unnamed action, but deliver separate payloads.
                callback(0, &binding->m_AccelerationBinding->m_Action, user_data);
            }
        }
    }

    dmhash_t GetGamepadNameHash(HBinding binding, uint32_t gamepad_index)
    {
        for (uint32_t i = 0; i < binding->m_GamepadBindings.Size(); ++i)
        {
            GamepadBinding* gamepad_binding = binding->m_GamepadBindings[i];
            if (gamepad_binding->m_Index == gamepad_index)
            {
                return gamepad_binding->m_DeviceNameHash;
            }
        }
        return 0;
    }

    struct CollectInputContext
    {
        HBinding              m_Binding;
        dmArray<InputAction>* m_Actions;
        float                 m_DT;
        float                 m_WidthRatio;
        float                 m_HeightRatio;
        float                 m_Height;
        float                 m_ScreenHeight;
        bool                  m_ConvertPosition;
    };

    static Position TransformPosition(float x, float y, float dx, float dy, const CollectInputContext* data)
    {
        Position position = { x, y, dx, dy, x, y, dx, dy };
        if (data->m_ConvertPosition)
        {
            position.m_X = (x + 0.5f) * data->m_WidthRatio;
            position.m_Y = data->m_Height - (y + 0.5f) * data->m_HeightRatio;
            position.m_DX *= data->m_WidthRatio;
            position.m_DY *= -data->m_HeightRatio;
            position.m_ScreenY = data->m_ScreenHeight - y;
            position.m_ScreenDY = -dy;
        }
        return position;
    }

    static void CollectInputAction(dmhash_t id, Action* source, void* user_data)
    {
        CollectInputContext* data = (CollectInputContext*)user_data;
        Context* context = data->m_Binding->m_Context;
        // Advance the timer once per active action, after all its triggers have contributed.
        UpdateActionRepeat(source, context, data->m_DT);

        dmArray<InputAction>& actions = *data->m_Actions;
        if (actions.Full())
        {
            DM_MEMORY_SCOPE("Input/Actions");
            actions.OffsetCapacity(64);
        }
        actions.SetSize(actions.Size() + 1);
        InputAction& action = actions[actions.Size() - 1];
        action.m_ActionId = id;
        action.m_Value = source->m_Value;
        action.m_Position = TransformPosition(source->m_X, source->m_Y, source->m_DX, source->m_DY, data);
        action.m_AccX = source->m_AccX;
        action.m_AccY = source->m_AccY;
        action.m_AccZ = source->m_AccZ;
        action.m_Count = 0;
        action.m_GamepadIndex = source->m_GamepadIndex;
        action.m_UserID = source->m_UserID;
        action.m_IsGamepad = source->m_IsGamepad;
        action.m_GamepadUnknown = source->m_GamepadUnknown;
        action.m_GamepadDisconnected = source->m_GamepadDisconnected;
        action.m_GamepadConnected = source->m_GamepadConnected;
        action.m_HasGamepadPacket = source->m_HasGamepadPacket;
        action.m_HasText = source->m_HasText;
        action.m_Pressed = source->m_Pressed;
        action.m_Released = source->m_Released;
        action.m_Repeated = source->m_Repeated;
        action.m_PositionSet = source->m_PositionSet;
        action.m_AccelerationSet = source->m_AccelerationSet;
        action.m_Consumed = 0;
        action.m_Source = source->m_Source;
        action.m_GamepadNameHash = source->m_IsGamepad ? GetGamepadNameHash(data->m_Binding, source->m_GamepadIndex) : 0;
        if (source->m_HasGamepadPacket)
        {
            action.m_GamepadPacket = source->m_GamepadPacket;
            if (source->m_GamepadConnected)
            {
                action.m_Count = source->m_Count;
                memcpy(action.m_GamepadName, source->m_Text, action.m_Count + 1);
            }
        }
        else if (source->m_HasText && source->m_Count > 0)
        {
            action.m_Count = dmMath::Min((uint32_t)source->m_Count, (uint32_t)dmHID::MAX_CHAR_COUNT);
            memcpy(action.m_Text, source->m_Text, action.m_Count);
        }
        else if (source->m_Count > 0)
        {
            action.m_Count = dmMath::Min((uint32_t)source->m_Count, (uint32_t)dmHID::MAX_TOUCH_COUNT);
            for (uint32_t i = 0; i < (uint32_t)action.m_Count; ++i)
            {
                dmHID::Touch& touch = action.m_Touch[i];
                touch = source->m_Touch[i];
                Position position = TransformPosition(touch.m_X, touch.m_Y, touch.m_DX, touch.m_DY, data);
                touch.m_X = position.m_X;
                touch.m_Y = position.m_Y;
                touch.m_DX = position.m_DX;
                touch.m_DY = position.m_DY;
                touch.m_ScreenX = position.m_ScreenX;
                touch.m_ScreenY = position.m_ScreenY;
                touch.m_ScreenDX = position.m_ScreenDX;
                touch.m_ScreenDY = position.m_ScreenDY;
            }
        }

        if (source->m_GamepadConnected)
        {
            action.m_GamepadGuid = source->m_GamepadGuid;
        }
    }

    static void CollectInputActions(HBinding binding, float dt, const WindowMetrics* window_metrics)
    {
        dmArray<InputAction>& actions = binding->m_Context->m_InputActions;
        actions.SetSize(0);
        if (!binding->m_PendingGamepadActions.Empty())
        {
            actions.Swap(binding->m_PendingGamepadActions);
        }

        CollectInputContext data;
        data.m_Binding = binding;
        data.m_Actions = &actions;
        data.m_DT = dt;
        data.m_ConvertPosition = window_metrics != 0;
        if (window_metrics)
        {
            SetWindowSize(binding->m_Context, window_metrics->m_PhysicalWidth, window_metrics->m_PhysicalHeight);
            uint32_t physical_width = binding->m_Context->m_LastWindowWidth;
            uint32_t physical_height = binding->m_Context->m_LastWindowHeight;
            if (physical_width == 0)
            {
                physical_width = dmMath::Max(1u, window_metrics->m_LogicalWidth);
                physical_height = dmMath::Max(1u, window_metrics->m_LogicalHeight);
            }

            data.m_WidthRatio = (1.0f / physical_width) * window_metrics->m_LogicalWidth;
            data.m_HeightRatio = (1.0f / physical_height) * window_metrics->m_LogicalHeight;
            data.m_Height = window_metrics->m_LogicalHeight;
            data.m_ScreenHeight = (float)physical_height - 1.0f; // mouse position uses [0; size - 1] instead of [1, size]
        }
        ForEachActive(binding, CollectInputAction, &data);
    }

    void InitKeyMap()
    {
        KEY_MAP[dmInputDDF::KEY_SPACE] = dmHID::KEY_SPACE;
        KEY_MAP[dmInputDDF::KEY_EXCLAIM] = dmHID::KEY_EXCLAIM;
        KEY_MAP[dmInputDDF::KEY_QUOTEDBL] = dmHID::KEY_QUOTEDBL;
        KEY_MAP[dmInputDDF::KEY_HASH] = dmHID::KEY_HASH;
        KEY_MAP[dmInputDDF::KEY_DOLLAR] = dmHID::KEY_DOLLAR;
        KEY_MAP[dmInputDDF::KEY_AMPERSAND] = dmHID::KEY_AMPERSAND;
        KEY_MAP[dmInputDDF::KEY_QUOTE] = dmHID::KEY_QUOTE;
        KEY_MAP[dmInputDDF::KEY_LPAREN] = dmHID::KEY_LPAREN;
        KEY_MAP[dmInputDDF::KEY_RPAREN] = dmHID::KEY_RPAREN;
        KEY_MAP[dmInputDDF::KEY_ASTERISK] = dmHID::KEY_ASTERISK;
        KEY_MAP[dmInputDDF::KEY_PLUS] = dmHID::KEY_PLUS;
        KEY_MAP[dmInputDDF::KEY_COMMA] = dmHID::KEY_COMMA;
        KEY_MAP[dmInputDDF::KEY_MINUS] = dmHID::KEY_MINUS;
        KEY_MAP[dmInputDDF::KEY_PERIOD] = dmHID::KEY_PERIOD;
        KEY_MAP[dmInputDDF::KEY_SLASH] = dmHID::KEY_SLASH;
        KEY_MAP[dmInputDDF::KEY_0] = dmHID::KEY_0;
        KEY_MAP[dmInputDDF::KEY_1] = dmHID::KEY_1;
        KEY_MAP[dmInputDDF::KEY_2] = dmHID::KEY_2;
        KEY_MAP[dmInputDDF::KEY_3] = dmHID::KEY_3;
        KEY_MAP[dmInputDDF::KEY_4] = dmHID::KEY_4;
        KEY_MAP[dmInputDDF::KEY_5] = dmHID::KEY_5;
        KEY_MAP[dmInputDDF::KEY_6] = dmHID::KEY_6;
        KEY_MAP[dmInputDDF::KEY_7] = dmHID::KEY_7;
        KEY_MAP[dmInputDDF::KEY_8] = dmHID::KEY_8;
        KEY_MAP[dmInputDDF::KEY_9] = dmHID::KEY_9;
        KEY_MAP[dmInputDDF::KEY_COLON] = dmHID::KEY_COLON;
        KEY_MAP[dmInputDDF::KEY_SEMICOLON] = dmHID::KEY_SEMICOLON;
        KEY_MAP[dmInputDDF::KEY_LESS] = dmHID::KEY_LESS;
        KEY_MAP[dmInputDDF::KEY_EQUALS] = dmHID::KEY_EQUALS;
        KEY_MAP[dmInputDDF::KEY_GREATER] = dmHID::KEY_GREATER;
        KEY_MAP[dmInputDDF::KEY_QUESTION] = dmHID::KEY_QUESTION;
        KEY_MAP[dmInputDDF::KEY_AT] = dmHID::KEY_AT;
        KEY_MAP[dmInputDDF::KEY_A] = dmHID::KEY_A;
        KEY_MAP[dmInputDDF::KEY_B] = dmHID::KEY_B;
        KEY_MAP[dmInputDDF::KEY_C] = dmHID::KEY_C;
        KEY_MAP[dmInputDDF::KEY_D] = dmHID::KEY_D;
        KEY_MAP[dmInputDDF::KEY_E] = dmHID::KEY_E;
        KEY_MAP[dmInputDDF::KEY_F] = dmHID::KEY_F;
        KEY_MAP[dmInputDDF::KEY_G] = dmHID::KEY_G;
        KEY_MAP[dmInputDDF::KEY_H] = dmHID::KEY_H;
        KEY_MAP[dmInputDDF::KEY_I] = dmHID::KEY_I;
        KEY_MAP[dmInputDDF::KEY_J] = dmHID::KEY_J;
        KEY_MAP[dmInputDDF::KEY_K] = dmHID::KEY_K;
        KEY_MAP[dmInputDDF::KEY_L] = dmHID::KEY_L;
        KEY_MAP[dmInputDDF::KEY_M] = dmHID::KEY_M;
        KEY_MAP[dmInputDDF::KEY_N] = dmHID::KEY_N;
        KEY_MAP[dmInputDDF::KEY_O] = dmHID::KEY_O;
        KEY_MAP[dmInputDDF::KEY_P] = dmHID::KEY_P;
        KEY_MAP[dmInputDDF::KEY_Q] = dmHID::KEY_Q;
        KEY_MAP[dmInputDDF::KEY_R] = dmHID::KEY_R;
        KEY_MAP[dmInputDDF::KEY_S] = dmHID::KEY_S;
        KEY_MAP[dmInputDDF::KEY_T] = dmHID::KEY_T;
        KEY_MAP[dmInputDDF::KEY_U] = dmHID::KEY_U;
        KEY_MAP[dmInputDDF::KEY_V] = dmHID::KEY_V;
        KEY_MAP[dmInputDDF::KEY_W] = dmHID::KEY_W;
        KEY_MAP[dmInputDDF::KEY_X] = dmHID::KEY_X;
        KEY_MAP[dmInputDDF::KEY_Y] = dmHID::KEY_Y;
        KEY_MAP[dmInputDDF::KEY_Z] = dmHID::KEY_Z;
        KEY_MAP[dmInputDDF::KEY_LBRACKET] = dmHID::KEY_LBRACKET;
        KEY_MAP[dmInputDDF::KEY_BACKSLASH] = dmHID::KEY_BACKSLASH;
        KEY_MAP[dmInputDDF::KEY_RBRACKET] = dmHID::KEY_RBRACKET;
        KEY_MAP[dmInputDDF::KEY_CARET] = dmHID::KEY_CARET;
        KEY_MAP[dmInputDDF::KEY_UNDERSCORE] = dmHID::KEY_UNDERSCORE;
        KEY_MAP[dmInputDDF::KEY_BACKQUOTE] = dmHID::KEY_BACKQUOTE;
        KEY_MAP[dmInputDDF::KEY_LBRACE] = dmHID::KEY_LBRACE;
        KEY_MAP[dmInputDDF::KEY_PIPE] = dmHID::KEY_PIPE;
        KEY_MAP[dmInputDDF::KEY_RBRACE] = dmHID::KEY_RBRACE;
        KEY_MAP[dmInputDDF::KEY_TILDE] = dmHID::KEY_TILDE;
        KEY_MAP[dmInputDDF::KEY_ESC] = dmHID::KEY_ESC;
        KEY_MAP[dmInputDDF::KEY_F1] = dmHID::KEY_F1;
        KEY_MAP[dmInputDDF::KEY_F2] = dmHID::KEY_F2;
        KEY_MAP[dmInputDDF::KEY_F3] = dmHID::KEY_F3;
        KEY_MAP[dmInputDDF::KEY_F4] = dmHID::KEY_F4;
        KEY_MAP[dmInputDDF::KEY_F5] = dmHID::KEY_F5;
        KEY_MAP[dmInputDDF::KEY_F6] = dmHID::KEY_F6;
        KEY_MAP[dmInputDDF::KEY_F7] = dmHID::KEY_F7;
        KEY_MAP[dmInputDDF::KEY_F8] = dmHID::KEY_F8;
        KEY_MAP[dmInputDDF::KEY_F9] = dmHID::KEY_F9;
        KEY_MAP[dmInputDDF::KEY_F10] = dmHID::KEY_F10;
        KEY_MAP[dmInputDDF::KEY_F11] = dmHID::KEY_F11;
        KEY_MAP[dmInputDDF::KEY_F12] = dmHID::KEY_F12;
        KEY_MAP[dmInputDDF::KEY_UP] = dmHID::KEY_UP;
        KEY_MAP[dmInputDDF::KEY_DOWN] = dmHID::KEY_DOWN;
        KEY_MAP[dmInputDDF::KEY_LEFT] = dmHID::KEY_LEFT;
        KEY_MAP[dmInputDDF::KEY_RIGHT] = dmHID::KEY_RIGHT;
        KEY_MAP[dmInputDDF::KEY_LSHIFT] = dmHID::KEY_LSHIFT;
        KEY_MAP[dmInputDDF::KEY_RSHIFT] = dmHID::KEY_RSHIFT;
        KEY_MAP[dmInputDDF::KEY_LCTRL] = dmHID::KEY_LCTRL;
        KEY_MAP[dmInputDDF::KEY_RCTRL] = dmHID::KEY_RCTRL;
        KEY_MAP[dmInputDDF::KEY_LALT] = dmHID::KEY_LALT;
        KEY_MAP[dmInputDDF::KEY_RALT] = dmHID::KEY_RALT;
        KEY_MAP[dmInputDDF::KEY_TAB] = dmHID::KEY_TAB;
        KEY_MAP[dmInputDDF::KEY_ENTER] = dmHID::KEY_ENTER;
        KEY_MAP[dmInputDDF::KEY_BACKSPACE] = dmHID::KEY_BACKSPACE;
        KEY_MAP[dmInputDDF::KEY_INSERT] = dmHID::KEY_INSERT;
        KEY_MAP[dmInputDDF::KEY_DEL] = dmHID::KEY_DEL;
        KEY_MAP[dmInputDDF::KEY_PAGEUP] = dmHID::KEY_PAGEUP;
        KEY_MAP[dmInputDDF::KEY_PAGEDOWN] = dmHID::KEY_PAGEDOWN;
        KEY_MAP[dmInputDDF::KEY_HOME] = dmHID::KEY_HOME;
        KEY_MAP[dmInputDDF::KEY_END] = dmHID::KEY_END;
        KEY_MAP[dmInputDDF::KEY_KP_0] = dmHID::KEY_KP_0;
        KEY_MAP[dmInputDDF::KEY_KP_1] = dmHID::KEY_KP_1;
        KEY_MAP[dmInputDDF::KEY_KP_2] = dmHID::KEY_KP_2;
        KEY_MAP[dmInputDDF::KEY_KP_3] = dmHID::KEY_KP_3;
        KEY_MAP[dmInputDDF::KEY_KP_4] = dmHID::KEY_KP_4;
        KEY_MAP[dmInputDDF::KEY_KP_5] = dmHID::KEY_KP_5;
        KEY_MAP[dmInputDDF::KEY_KP_6] = dmHID::KEY_KP_6;
        KEY_MAP[dmInputDDF::KEY_KP_7] = dmHID::KEY_KP_7;
        KEY_MAP[dmInputDDF::KEY_KP_8] = dmHID::KEY_KP_8;
        KEY_MAP[dmInputDDF::KEY_KP_9] = dmHID::KEY_KP_9;
        KEY_MAP[dmInputDDF::KEY_KP_DIVIDE] = dmHID::KEY_KP_DIVIDE;
        KEY_MAP[dmInputDDF::KEY_KP_MULTIPLY] = dmHID::KEY_KP_MULTIPLY;
        KEY_MAP[dmInputDDF::KEY_KP_SUBTRACT] = dmHID::KEY_KP_SUBTRACT;
        KEY_MAP[dmInputDDF::KEY_KP_ADD] = dmHID::KEY_KP_ADD;
        KEY_MAP[dmInputDDF::KEY_KP_DECIMAL] = dmHID::KEY_KP_DECIMAL;
        KEY_MAP[dmInputDDF::KEY_KP_EQUAL] = dmHID::KEY_KP_EQUAL;
        KEY_MAP[dmInputDDF::KEY_KP_ENTER] = dmHID::KEY_KP_ENTER;
        KEY_MAP[dmInputDDF::KEY_KP_NUM_LOCK] = dmHID::KEY_KP_NUM_LOCK;
        KEY_MAP[dmInputDDF::KEY_CAPS_LOCK] = dmHID::KEY_CAPS_LOCK;
        KEY_MAP[dmInputDDF::KEY_SCROLL_LOCK] = dmHID::KEY_SCROLL_LOCK;
        KEY_MAP[dmInputDDF::KEY_PAUSE] = dmHID::KEY_PAUSE;
        KEY_MAP[dmInputDDF::KEY_LSUPER] = dmHID::KEY_LSUPER;
        KEY_MAP[dmInputDDF::KEY_RSUPER] = dmHID::KEY_RSUPER;
        KEY_MAP[dmInputDDF::KEY_MENU] = dmHID::KEY_MENU;
        KEY_MAP[dmInputDDF::KEY_BACK] = dmHID::KEY_BACK;
    }

    void InitMouseButtonMap()
    {
        MOUSE_BUTTON_MAP[dmInputDDF::MOUSE_BUTTON_LEFT] = dmHID::MOUSE_BUTTON_LEFT;
        MOUSE_BUTTON_MAP[dmInputDDF::MOUSE_BUTTON_MIDDLE] = dmHID::MOUSE_BUTTON_MIDDLE;
        MOUSE_BUTTON_MAP[dmInputDDF::MOUSE_BUTTON_RIGHT] = dmHID::MOUSE_BUTTON_RIGHT;
        MOUSE_BUTTON_MAP[dmInputDDF::MOUSE_BUTTON_1] = dmHID::MOUSE_BUTTON_1;
        MOUSE_BUTTON_MAP[dmInputDDF::MOUSE_BUTTON_2] = dmHID::MOUSE_BUTTON_2;
        MOUSE_BUTTON_MAP[dmInputDDF::MOUSE_BUTTON_3] = dmHID::MOUSE_BUTTON_3;
        MOUSE_BUTTON_MAP[dmInputDDF::MOUSE_BUTTON_4] = dmHID::MOUSE_BUTTON_4;
        MOUSE_BUTTON_MAP[dmInputDDF::MOUSE_BUTTON_5] = dmHID::MOUSE_BUTTON_5;
        MOUSE_BUTTON_MAP[dmInputDDF::MOUSE_BUTTON_6] = dmHID::MOUSE_BUTTON_6;
        MOUSE_BUTTON_MAP[dmInputDDF::MOUSE_BUTTON_7] = dmHID::MOUSE_BUTTON_7;
        MOUSE_BUTTON_MAP[dmInputDDF::MOUSE_BUTTON_8] = dmHID::MOUSE_BUTTON_8;
    }

    static void CollectGamepadReleases(CollectInputContext* data, const dmhash_t* id, Action* action)
    {
        if (action->m_Dirty && !action->m_GamepadDisconnected)
        {
            CollectInputAction(*id, action, data);
        }
    }

    static void CollectGamepadDisconnects(CollectInputContext* data, const dmhash_t* id, Action* action)
    {
        if (action->m_GamepadDisconnected)
        {
            CollectInputAction(*id, action, data);
        }
    }

    static void QueueGamepadDisconnect(Binding* binding, GamepadBinding* gamepad)
    {
        // The replacement can hold the same button. Save the old releases and name before resetting the binding.
        gamepad->m_Actions.Iterate<void>(ClearAction, 0);
        for (uint32_t i = 0; i < gamepad->m_Triggers.Size(); ++i)
        {
            const GamepadTrigger& trigger = gamepad->m_Triggers[i];
            Action* action = gamepad->m_Actions.Get(trigger.m_ActionId);
            if (trigger.m_Input == dmInputDDF::GAMEPAD_DISCONNECTED)
            {
                action->m_GamepadDisconnected = 1;
            }

            if (action->m_PrevValue != 0.0f)
            {
                action->m_Dirty = 1;
                UpdateActionPressedReleased(action, binding->m_Context);
            }
        }

        CollectInputContext data = {};
        data.m_Binding = binding;
        data.m_Actions = &binding->m_PendingGamepadActions;
        // A game may drop its player on disconnect. Deliver all control resets first.
        gamepad->m_Actions.Iterate<CollectInputContext>(CollectGamepadReleases, &data);
        gamepad->m_Actions.Iterate<CollectInputContext>(CollectGamepadDisconnects, &data);
        gamepad->m_Connected = 0;
    }

    static void MapGamePad(Binding* binding, uint32_t gamepad_index, bool connected)
    {
        if (connected)
        {
            GamepadBinding* gamepad_binding = 0x0;

            // Try to find if this gamepad index was connected before.
            for (uint32_t i = 0; i < binding->m_GamepadBindings.Size(); ++i)
            {
                GamepadBinding* t = binding->m_GamepadBindings[i];
                if (t->m_Index == gamepad_index) {
                    gamepad_binding = t;
                    break;
                }
            }

            // If this is an old binding, reset it, otherwise create a new one.
            if (gamepad_binding)
            {
                // HID still reports the disconnect during the reconnect callback. The binding last saw the old pad.
                if (gamepad_binding->m_Connected && !dmHID::IsGamepadConnected(gamepad_binding->m_Gamepad))
                {
                    QueueGamepadDisconnect(binding, gamepad_binding);
                }

                PrepareGamepadMapping(binding, gamepad_binding);
                ResetGamepadBindings(binding, gamepad_binding, gamepad_index);
            } else {
                gamepad_binding = NewGamepadBinding(binding, gamepad_index, true);
                if (gamepad_binding)
                {
                    binding->m_GamepadBindings.Push(gamepad_binding);
                }
            }
        }
    }

    bool GamepadConnectivityCallback(uint32_t gamepad_index, bool connected, void* userdata)
    {
        Context* context = (Context*)userdata;
        Binding* binding = (Binding*)context->m_Binding;
        if (!binding)
        {
            context->m_UnmappedGamepads.Put(gamepad_index, connected);
            return true; // Only return false if you wish to override the controller connection status!
        }

        MapGamePad(binding, gamepad_index, connected);
        return true;
    }
}
