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

#if defined(_MSC_VER)
#include <dlib/safe_windows.h>
#endif

#include <stdio.h>
#include <string.h>
#include <signal.h>
#include <assert.h>
#include <stdlib.h>

#include <dlib/platform.h>

#include <graphics/graphics.h>
#include <platform/window.hpp>

#include <dlib/log.h>
#include <dlib/math.h>
#include <dlib/time.h>
#include <dlib/dstrings.h>
#include <ddf/ddf.h>

#include <hid/hid.h>
#include <hid_gamepad_mapping.h>
#include "mapping.h"

extern "C" void dmExportedSymbols();

static const float AXIS_DETECT_THRESHOLD = 0.25f;

enum State
{
    STATE_WAITING,
    STATE_READING
};

void GetDelta(dmHID::HGamepad gamepad, dmHID::GamepadPacket* zero_packet, dmHID::GamepadPacket* input_packet, bool prefer_axis, dmInputDDF::GamepadType* gamepad_type, uint32_t* index, float* value, float* delta);
void DumpDriver(FILE* out, Driver* driver);
void LogDriver(Driver* driver);

static WindowsGraphicsApi AdapterFamilyToWindowApi(dmGraphics::AdapterFamily family)
{
    switch (family)
    {
    case dmGraphics::ADAPTER_FAMILY_NULL:     return WINDOW_GRAPHICS_API_NULL;
    case dmGraphics::ADAPTER_FAMILY_OPENGL:   return WINDOW_GRAPHICS_API_OPENGL;
    case dmGraphics::ADAPTER_FAMILY_OPENGLES: return WINDOW_GRAPHICS_API_OPENGLES;
    case dmGraphics::ADAPTER_FAMILY_VULKAN:   return WINDOW_GRAPHICS_API_VULKAN;
    case dmGraphics::ADAPTER_FAMILY_VENDOR:   return WINDOW_GRAPHICS_API_VENDOR;
    case dmGraphics::ADAPTER_FAMILY_WEBGPU:   return WINDOW_GRAPHICS_API_WEBGPU;
    case dmGraphics::ADAPTER_FAMILY_DIRECTX:  return WINDOW_GRAPHICS_API_DIRECTX;
    default: break;
    }
    assert(0);
    return (WindowsGraphicsApi) -1;
}

bool IsIgnoredID(uint32_t trigger_id) {
    // Ignore connected/disconnected triggers.
    if (trigger_id == dmInputDDF::GAMEPAD_CONNECTED ||
        trigger_id == dmInputDDF::GAMEPAD_DISCONNECTED ||
        trigger_id == dmInputDDF::GAMEPAD_RAW)
    {
        return true;
    }

#if defined(_GAMING_XBOX)
    if (trigger_id == dmInputDDF::GAMEPAD_GUIDE ||
        trigger_id == dmInputDDF::GAMEPAD_RAW)
        return true;
#endif

    return false;
}

dmHID::HContext g_HidContext = 0;

static volatile bool g_SkipTrigger = false;

static void UpdateHID(HWindow window)
{
    dmHID::Update(g_HidContext);
    dmPlatform::PollEvents(window);
}

static void PrintGamepadPacketDebug(dmHID::HGamepad gamepad, dmHID::GamepadPacket* packet)
{
    printf("\tdebug packet:");

    printf(" axis");
    uint32_t axis_count = dmHID::GetGamepadAxisCount(gamepad);
    if (axis_count == 0)
    {
        printf("=<none>");
    }
    else
    {
        printf("=");
        for (uint32_t a = 0; a < axis_count; ++a)
        {
            printf("%s%.3f", a == 0 ? "" : ",", packet->m_Axis[a]);
        }
    }

    printf(" buttons");
    uint32_t button_count = dmHID::GetGamepadButtonCount(gamepad);
    if (button_count == 0)
    {
        printf("=<none>");
    }
    else
    {
        printf("=");
        for (uint32_t b = 0; b < button_count; ++b)
        {
            printf("%c", dmHID::GetGamepadButton(packet, b) ? '*' : '_');
        }
    }

    printf(" hats");
    uint32_t hat_count = dmHID::GetGamepadHatCount(gamepad);
    if (hat_count == 0)
    {
        printf("=<none>");
    }
    else
    {
        printf("=");
        for (uint32_t h = 0; h < hat_count; ++h)
        {
            printf("%s%d", h == 0 ? "" : ",", packet->m_Hat[h]);
        }
    }

    printf("\n");
    fflush(stdout);
}

static bool HasGamepadInputs(dmHID::HGamepad gamepad)
{
    return dmHID::GetGamepadAxisCount(gamepad) != 0 || dmHID::GetGamepadButtonCount(gamepad) != 0 || dmHID::GetGamepadHatCount(gamepad) != 0;
}

static bool IsXInput(dmHID::HGamepad gamepad)
{
    return strcmp(DM_PLATFORM, DM_PLATFORM_NAME_WINDOWS) == 0 &&
           (dmHID::GetGamepadMappingSupport(g_HidContext, gamepad) & dmHID::GAMEPAD_MAPPING_SUPPORT_AUTOMATIC) != 0;
}

static CalibrationSample ReadSample(HWindow window, dmHID::HGamepad& gamepad, dmHID::GamepadPacket* packet)
{
    UpdateHID(window);
    dmHID::GamepadPacket sample;
    if (!gamepad || !dmHID::GetGamepadPacket(gamepad, &sample))
    {
        return SAMPLE_DISCONNECTED;
    }

    return AcceptSample(dmHID::IsGamepadConnected(gamepad), sample, packet);
}

static bool WaitForGamepadReady(HWindow window, dmHID::HGamepad& gamepad, dmHID::GamepadPacket* packet, bool debug_input)
{
    const uint32_t wait_steps = 300;
    for (uint32_t step = 0; step < wait_steps; ++step)
    {
        CalibrationSample status = ReadSample(window, gamepad, packet);
        if (status == SAMPLE_DISCONNECTED)
        {
            gamepad = dmHID::INVALID_GAMEPAD_HANDLE;
            return false;
        }

        if (status == SAMPLE_LOST)
        {
            dmTime::Sleep(16667);
            continue;
        }

        if (HasGamepadInputs(gamepad))
        {
            if (debug_input)
            {
                PrintGamepadPacketDebug(gamepad, packet);
            }
            return true;
        }

        if (debug_input && (step == 0 || (step % 60) == 0))
        {
            PrintGamepadPacketDebug(gamepad, packet);
        }

        dmTime::Sleep(16667);
    }

    return false;
}

static void sig_handler(int _)
{
    (void)_;
    g_SkipTrigger = true;
}

static bool GamepadConnectivityCallback(uint32_t gamepad_index, bool connected, void* userdata)
{
    dmHID::HGamepad pad = dmHID::GetGamepad(g_HidContext, gamepad_index);

    if (connected)
    {
        // Reconnecting during calibration resets the slot to its legacy layout.
        dmHID::SetGamepadLayoutLegacy(pad, false);
        char device_name[dmHID::MAX_GAMEPAD_NAME_LENGTH];
        dmHID::GetGamepadDeviceName(g_HidContext, pad, device_name);

        dmHID::GamepadGuid guid;
        dmHID::GetGamepadDeviceGuid(g_HidContext, pad, &guid);
        char guid_string[dmHID::MAX_GAMEPAD_GUID_LENGTH+1];
        dmHID::FormatGamepadGuid(&guid, guid_string);

        dmLogInfo("Gamepad %u connected: '%s' - '%s'", gamepad_index, device_name, guid_string);
    }
    else
    {
        // A replacement may reconnect in the same slot during this update.
        InvalidateCalibration(pad, userdata);

        dmLogInfo("Gamepad %u disconnected.", gamepad_index);
    }

    return true;
}

int main(int argc, char *argv[])
{
    dmExportedSymbols();

    int result = 0;
    dmHID::HGamepad gamepad = dmHID::INVALID_GAMEPAD_HANDLE;
    dmHID::HGamepad gamepads[dmHID::MAX_GAMEPAD_COUNT];

    float wait_delay = 1.0f;
    float read_delay = 0.5f;
    float timer = 0.0f;
    float dt = 0.016667f;
    bool settled = false;

    FILE* out = 0x0;

    const char* filename = "default.gamepads";
    if (argc > 1)
        filename = argv[1];

    const bool debug_input = getenv("GDC_DEBUG") != 0x0;

    dmGraphics::InstallAdapter(dmGraphics::ADAPTER_FAMILY_OPENGL);

    WindowCreateParams window_params;
    WindowCreateParamsInitialize(&window_params);
    window_params.m_Width = 32;
    window_params.m_Height = 32;
    window_params.m_Title = "gdc";
    window_params.m_PrintDeviceInfo = false;
    window_params.m_GraphicsApiVersionHint = 33;
    window_params.m_GraphicsApi = AdapterFamilyToWindowApi(dmGraphics::GetInstalledAdapterFamily());
    window_params.m_ContextAlphabits = 8;
    window_params.m_Hidden = 1;

    HWindow window = dmPlatform::NewWindow();
    WindowResult window_result = dmPlatform::OpenWindow(window, window_params);
    if (window_result != WINDOW_RESULT_OK)
    {
        dmLogFatal("Unable to open window: %d.", window_result);
        return 1;
    }

    dmGraphics::ContextParams graphics_context_params;
    graphics_context_params.m_DefaultTextureMinFilter = dmGraphics::TEXTURE_FILTER_LINEAR_MIPMAP_NEAREST;
    graphics_context_params.m_DefaultTextureMagFilter = dmGraphics::TEXTURE_FILTER_LINEAR_MIPMAP_NEAREST;
    graphics_context_params.m_Window                  = window;

    dmGraphics::HContext graphics_context = dmGraphics::NewContext(graphics_context_params);
    if (graphics_context == 0x0)
    {
        dmLogFatal("Unable to create the graphics context.");
        return 1;
    }

    dmHID::NewContextParams new_hid_params = dmHID::NewContextParams();
    new_hid_params.m_IgnoreAcceleration = 1;

    g_HidContext = dmHID::NewContext(new_hid_params);
    dmHID::SetWindow(g_HidContext, window);
    dmHID::SetGamepadConnectivityCallback(g_HidContext, GamepadConnectivityCallback, &gamepad);
    // A new driver can change trigger rest values without disconnecting the player.
    // Restart before comparing the first new packet with the old calibration.
    dmHID::SetGamepadMappingChangedCallback(g_HidContext, InvalidateCalibration, &gamepad);
    bool hid_result = dmHID::Init(g_HidContext);
    if (!hid_result)
    {
        dmLogFatal("Unable to initialize HID.");
        return 1;
    }

    const int settle_timeout_count = (int)(5.0f / dt) + 1;
    int wait_count = settle_timeout_count;

retry:
    g_SkipTrigger = false;

    dmLogInfo("Starting checking for gamepads.");

    uint32_t gamepad_count = 0;
    const uint32_t wait_steps = 180;
    for (uint32_t step = 0; step < wait_steps && gamepad_count == 0; ++step)
    {
        UpdateHID(window);

        gamepad_count = 0;
        for (uint32_t i = 0; i < dmHID::MAX_GAMEPAD_COUNT; ++i)
        {
            gamepad = dmHID::GetGamepad(g_HidContext, i);
            if (dmHID::IsGamepadConnected(gamepad))
            {
                gamepads[gamepad_count++] = gamepad;
            }
        }

        if (gamepad_count == 0)
        {
            dmTime::Sleep(16667);
        }
    }

    if (gamepad_count == 0)
    {
        printf("No connected gamepads, rechecking...\n");
        goto retry;
    }

    if (gamepad_count > 1)
    {
        for (uint32_t i = 0; i < gamepad_count; ++i)
        {
            char device_name[dmHID::MAX_GAMEPAD_NAME_LENGTH];
            dmHID::GetGamepadDeviceName(g_HidContext, gamepads[i], device_name);

            dmHID::GamepadGuid guid;
            dmHID::GetGamepadDeviceGuid(g_HidContext, gamepads[i], &guid);
            char guid_string[dmHID::MAX_GAMEPAD_GUID_LENGTH+1];
            dmHID::FormatGamepadGuid(&guid, guid_string);
            printf("%d: '%s' - '%s'\n", i+1, device_name, guid_string);
            fflush(stdout);
        }
        printf("\n* Which gamepad do you want to calibrate? [1-%d] ", gamepad_count);
        fflush(stdout);

        uint32_t index = 0;
        while (true)
        {
            scanf("%d", &index);
            if (index > 0 && index <= gamepad_count)
            {
                gamepad = gamepads[index-1];
                break;
            }

            printf("Invalid input!");
            fflush(stdout);
            goto bail;
        }
    }
    else
    {
        gamepad = gamepads[0];
    }

    char device_name[dmHID::MAX_GAMEPAD_NAME_LENGTH];
    dmHID::GetGamepadDeviceName(g_HidContext, gamepad, device_name);

    dmHID::GamepadGuid guid;
    memset(&guid, 0, sizeof(guid));
    dmHID::GetGamepadDeviceGuid(g_HidContext, gamepad, &guid);
    char guid_string[dmHID::MAX_GAMEPAD_GUID_LENGTH+1];
    dmHID::FormatGamepadGuid(&guid, guid_string);

    printf("\n'%s' - '%s' will be added to %s\n\n", device_name, guid_string, filename);

    Driver driver;
    memset(&driver, 0, sizeof(Driver));
    driver.m_Platform = DM_PLATFORM;
    driver.m_XInput = IsXInput(gamepad);
    driver.m_DeadZone = 0.2f;

    dmHID::GamepadPacket prev_packet;
    dmHID::GamepadPacket packet;
    if (debug_input)
    {
        printf("* GDC_DEBUG=1 HID input dump is enabled.\n");
    }
    printf("* Using SDL gamepad packet layout.\n");

    if (!WaitForGamepadReady(window, gamepad, &packet, debug_input))
    {
        if (!gamepad)
        {
            goto retry;
        }

        printf("* The selected gamepad is connected, but it reports no axes, buttons or hats.\n");
        goto bail;
    }

    prev_packet = packet;

    dmInputDDF::GamepadType gamepad_type;
    uint32_t index;
    float value;
    float delta;

    // Register signal handler so user can press Ctrl+C to skip a trigger.
    signal(SIGINT, sig_handler);

    printf("* Waiting for the gamepad values to settle. Don't press anything on the gamepad...\n");
    settled = false;
    wait_count = settle_timeout_count;
    timer = wait_delay;
    for (int w = wait_count; w > 0; --w, --wait_count)
    {
        CalibrationSample status = ReadSample(window, gamepad, &packet);
        if (status == SAMPLE_DISCONNECTED)
        {
            goto retry;
        }

        if (status == SAMPLE_LOST)
        {
            dmTime::Sleep((uint32_t)(dt * 1000000));
            continue;
        }

        GetDelta(gamepad, &prev_packet, &packet, false, &gamepad_type, &index, &value, &delta);
        if (debug_input && dmMath::Abs(delta) >= 0.01f)
        {
            printf("\tdebug settle: type=%d index=%u value=%.3f delta=%.3f\n", gamepad_type, index, value, delta);
            PrintGamepadPacketDebug(gamepad, &packet);
        }
        if (dmMath::Abs(delta) < 0.01f)
        {
            timer -= dt;
            if (timer <= 0.0f)
            {
                prev_packet = packet;
                settled = true;
                break;
            }
        }
        else
        {
            timer = wait_delay;
            prev_packet = packet;
        }
    }

    if (!settled)
    {
        printf("* The gamepad didn't settle\n");
        goto bail;
    }
    wait_count = 100;

    printf("* NOTE: If gamepad is missing a trigger, you can skip it with Ctrl+C.\n");
    for (uint8_t i = 0; i < dmInputDDF::MAX_GAMEPAD_COUNT; ++i)
    {
        // Ignore connected/disconnected triggers.
        if (IsIgnoredID(dmInputDDF_Gamepad_DESCRIPTOR.m_EnumValues[i].m_Value)) {
            continue;
        }

        State state = STATE_WAITING;
        timer = wait_delay;
        bool run = true;
        uint32_t debug_sample_count = 0;
        dmHID::GamepadPacket debug_prev_packet = prev_packet;
        while (run && wait_count>0)
        {
            if (g_SkipTrigger) {
                dmLogInfo("Skipping trigger.\n");
                driver.m_Triggers[i].m_Skip = true;
                g_SkipTrigger = false;
                break;
            }

            CalibrationSample status = ReadSample(window, gamepad, &packet);
            if (status == SAMPLE_DISCONNECTED)
            {
                goto retry;
            }

            if (status == SAMPLE_LOST)
            {
                dmTime::Sleep((uint32_t)(dt * 1000000));
                continue;
            }

            if (debug_input)
            {
                bool packet_changed = memcmp(&debug_prev_packet, &packet, sizeof(dmHID::GamepadPacket)) != 0;
                if (packet_changed || debug_sample_count == 0 || (debug_sample_count % 30) == 0)
                {
                    PrintGamepadPacketDebug(gamepad, &packet);
                    debug_prev_packet = packet;
                }
                ++debug_sample_count;
            }
            GetDelta(gamepad, &prev_packet, &packet, IsTriggerID(i), &gamepad_type, &index, &value, &delta);
            if (debug_input && gamepad_type == dmInputDDF::GAMEPAD_TYPE_AXIS && dmMath::Abs(delta) > 0.05f)
            {
                printf("\tdebug axis: index=%u value=%.3f delta=%.3f\n", index, value, delta);
            }

            switch (state)
            {
            case STATE_WAITING:
                if (dmMath::Abs(delta) < 0.2f)
                {
                    state = STATE_READING;
                    dmLogInfo("* Press %s...\n", dmInputDDF_Gamepad_DESCRIPTOR.m_EnumValues[i].m_Name);
                    timer = read_delay;
                    wait_count = 100;
                }
                else
                {
                    --wait_count;
                }
                break;
            case STATE_READING:
                if (gamepad_type == dmInputDDF::GAMEPAD_TYPE_BUTTON || gamepad_type == dmInputDDF::GAMEPAD_TYPE_HAT)
                {
                    driver.m_Triggers[i].m_Type = gamepad_type;
                    driver.m_Triggers[i].m_Index = index;

                    if (gamepad_type == dmInputDDF::GAMEPAD_TYPE_HAT)
                        driver.m_Triggers[i].m_HatMask = (uint32_t)value;

                    static const char* gamepad_types[] = {"axis", "button", "hat"};
                    printf("\ttype: %s, index: %d, value: %.2f\n", gamepad_types[gamepad_type], index, value);
                    run = false;
                }
                else if (dmMath::Abs(delta) > AXIS_DETECT_THRESHOLD)
                {
                    RecordAxis(&driver, i, index, prev_packet.m_Axis[index], delta);
                    static const char* gamepad_types[] = {"axis", "button", "hat"};
                    printf("\ttype: %s, index: %d, value: %.2f\n", gamepad_types[gamepad_type], index, value);
                    run = false;
                }
                break;
            }
            dmTime::Sleep((uint32_t)(dt * 1000000));
        }

        if (wait_count == 0)
        {
            printf("* The gamepad didn't settle\n");
            goto bail;
        }
    }

    UpdateHID(window);
    if (!gamepad || !dmHID::IsGamepadConnected(gamepad))
    {
        goto retry;
    }

    dmHID::GetGamepadDeviceName(g_HidContext, gamepad, device_name);
    dmHID::GetGamepadDeviceGuid(g_HidContext, gamepad, &guid);
    dmHID::FormatGamepadGuid(&guid, guid_string);
    if (!FinishRecording(&driver, IsXInput(gamepad), guid_string, device_name))
    {
        goto retry;
    }

    out = fopen(filename, "w");
    if (out != 0x0)
    {
        DumpSDLEntry(out, &driver);
        printf("Wrote entry to '%s'\n", filename);
    }
    else
    {
        dmLogInfo("Could not open %s to write to, dumping to stdout instead.\n\n", filename);
#if defined(DM_PLATFORM_VENDOR)
        LogDriver(&driver);
#else
        DumpDriver(stdout, &driver);
#endif
    }

    DumpSDLEntry(stdout, &driver);

    printf("Bye!\n");

bail:
    dmHID::Final(g_HidContext);
    dmHID::DeleteContext(g_HidContext);
    if (out != 0x0)
        fclose(out);

    return result;
}

void GetDelta(dmHID::HGamepad gamepad, dmHID::GamepadPacket* prev_packet, dmHID::GamepadPacket* packet, bool prefer_axis, dmInputDDF::GamepadType* gamepad_type, uint32_t* index, float* value, float* delta)
{
    if (gamepad_type != 0x0)
        *gamepad_type = dmInputDDF::GAMEPAD_TYPE_AXIS;
    if (index != 0x0)
        *index = 0;
    if (value != 0x0)
        *value = packet->m_Axis[0];
    if (delta != 0x0)
        *delta = 0.0f;

    float max_delta = 0.0f;
    uint32_t axis_count = dmHID::GetGamepadAxisCount(gamepad);
    for (uint32_t i = 0; i < axis_count; ++i)
    {
        float axis_delta = packet->m_Axis[i] - prev_packet->m_Axis[i];
        float abs_axis_delta = dmMath::Abs(axis_delta);
        if (abs_axis_delta > max_delta)
        {
            max_delta = abs_axis_delta;
            if (gamepad_type != 0x0)
                *gamepad_type = dmInputDDF::GAMEPAD_TYPE_AXIS;
            if (index != 0x0)
                *index = i;
            if (value != 0x0)
                *value = packet->m_Axis[i];
            if (delta != 0x0)
            {
                *delta = axis_delta;
            }
        }
    }
    uint32_t hat_count = dmHID::GetGamepadHatCount(gamepad);
    for (uint32_t i = 0; i < hat_count; ++i)
    {
        if ((!prefer_axis || max_delta < AXIS_DETECT_THRESHOLD) && prev_packet->m_Hat[i] != packet->m_Hat[i]) {
            if (gamepad_type != 0x0)
                *gamepad_type = dmInputDDF::GAMEPAD_TYPE_HAT;
            if (index != 0x0)
                *index = i;
            if (value != 0x0)
                *value = packet->m_Hat[i];
            if (delta != 0x0)
            {
                *delta = 1.0f;
            }
        }
    }
    uint32_t button_count = dmHID::GetGamepadButtonCount(gamepad);
    for (uint32_t i = 0; i < button_count; ++i)
    {
        bool was_down = dmHID::GetGamepadButton(prev_packet, i);
        bool is_down = dmHID::GetGamepadButton(packet, i);
        if ((!prefer_axis || max_delta < AXIS_DETECT_THRESHOLD) && !was_down && is_down)
        {
            if (gamepad_type != 0x0)
                *gamepad_type = dmInputDDF::GAMEPAD_TYPE_BUTTON;
            if (index != 0x0)
                *index = i;
            if (value != 0x0)
                *value = 1.0f;
            if (delta != 0x0)
            {
                *delta = 1.0f;
            }
        }
    }
}

void DumpDriver(FILE* out, Driver* driver)
{
    fprintf(out, "driver\n{\n");
    fprintf(out, "    device: \"%s\"\n", driver->m_Device);
    fprintf(out, "    platform: \"%s\"\n", driver->m_Platform);
    fprintf(out, "    dead_zone: %.3f\n", driver->m_DeadZone);
    for (uint32_t i = 0; i < dmInputDDF::MAX_GAMEPAD_COUNT; ++i)
    {
        // Ignore connected/disconnected triggers.
        if (IsIgnoredID(dmInputDDF_Gamepad_DESCRIPTOR.m_EnumValues[i].m_Value) || driver->m_Triggers[i].m_Skip) {
            continue;
        }

        fprintf(out, "    map { input: %s type: %s index: %d ",
                dmInputDDF_Gamepad_DESCRIPTOR.m_EnumValues[i].m_Name,
                dmInputDDF_GamepadType_DESCRIPTOR.m_EnumValues[driver->m_Triggers[i].m_Type].m_Name,
                driver->m_Triggers[i].m_Index);
        if (driver->m_Triggers[i].m_Type == dmInputDDF::GAMEPAD_TYPE_HAT) {
            fprintf(out, "hat_mask: %d ", driver->m_Triggers[i].m_HatMask);
        }
        for (uint32_t j = 0; j < dmInputDDF::MAX_GAMEPAD_MODIFIER_COUNT; ++j)
        {
            if (driver->m_Triggers[i].m_Modifiers[j])
                fprintf(out, "mod { mod: %s } ", dmInputDDF_GamepadModifier_DESCRIPTOR.m_EnumValues[j].m_Name);
        }

        fprintf(out, "}\n");
    }
    fprintf(out, "}\n");
}

#if defined(DM_PLATFORM_VENDOR)
void LogDriver(Driver* driver)
{
    char result[8*1024];
    char line[1024];
    result[0] = '\0';

    dmStrlCat(result, "driver\n{\n", sizeof(result));
    dmSnPrintf(line, sizeof(line), "    device: \"%s\"\n", driver->m_Device);
    dmStrlCat(result, line, sizeof(result));
    dmSnPrintf(line, sizeof(line), "    platform: \"%s\"\n", driver->m_Platform);
    dmStrlCat(result, line, sizeof(result));
    dmSnPrintf(line, sizeof(line), "    dead_zone: %.3f\n", driver->m_DeadZone);
    dmStrlCat(result, line, sizeof(result));
    for (uint32_t i = 0; i < dmInputDDF::MAX_GAMEPAD_COUNT; ++i)
    {
        // Ignore connected/disconnected triggers.

        uint32_t trigger_id = dmInputDDF_Gamepad_DESCRIPTOR.m_EnumValues[i].m_Value;
        if (trigger_id == dmInputDDF::GAMEPAD_CONNECTED ||
            trigger_id == dmInputDDF::GAMEPAD_DISCONNECTED ||
            driver->m_Triggers[i].m_Skip) {
            continue;
        }

        dmSnPrintf(line, sizeof(line), "    map { input: %s type: %s index: %d ",
                dmInputDDF_Gamepad_DESCRIPTOR.m_EnumValues[i].m_Name,
                dmInputDDF_GamepadType_DESCRIPTOR.m_EnumValues[driver->m_Triggers[i].m_Type].m_Name,
                driver->m_Triggers[i].m_Index);
        dmStrlCat(result, line, sizeof(result));
        if (driver->m_Triggers[i].m_Type == dmInputDDF::GAMEPAD_TYPE_HAT) {
            dmSnPrintf(line, sizeof(line), "hat_mask: %d ", driver->m_Triggers[i].m_HatMask);
            dmStrlCat(result, line, sizeof(result));
        }
        for (uint32_t j = 0; j < dmInputDDF::MAX_GAMEPAD_MODIFIER_COUNT; ++j)
        {
            if (driver->m_Triggers[i].m_Modifiers[j])
            {
                dmSnPrintf(line, sizeof(line), "mod { mod: %s } ", dmInputDDF_GamepadModifier_DESCRIPTOR.m_EnumValues[j].m_Name);
                dmStrlCat(result, line, sizeof(result));
            }
        }

        dmStrlCat(result, "}\n", sizeof(result));
    }
    dmStrlCat(result, "}\n", sizeof(result));

    dmLogInfo("DRIVER:\n%s", result);
}
#endif
