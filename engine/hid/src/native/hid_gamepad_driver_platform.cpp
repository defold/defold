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

#include "hid_gamepad_driver_platform.h"
#include "hid_native_private.h"

#include <assert.h>
#include <string.h>
#include <dlib/dstrings.h>
#include <platform/window.hpp>

namespace dmHID
{
    // Multiple drivers can coexist, so platform indices and HID slots can differ.
    struct PlatformGamepadDriver : GamepadDriver
    {
        HContext                       m_HidContext;
        dmArray<PlatformGamepadDevice> m_Devices;
    };

    static PlatformGamepadDevice* PlatformGetGamepadDevice(PlatformGamepadDriver* driver, int gamepad_id)
    {
        for (int i = 0; i < driver->m_Devices.Size(); ++i)
        {
            if (driver->m_Devices[i].m_Id == gamepad_id)
            {
                return &driver->m_Devices[i];
            }
        }

        return 0;
    }

    static PlatformGamepadDevice* FindDevice(GamepadDriver* driver, Gamepad* gamepad)
    {
        PlatformGamepadDriver* platform_driver = (PlatformGamepadDriver*)driver;
        for (uint32_t i = 0; i < platform_driver->m_Devices.Size(); ++i)
        {
            if (platform_driver->m_Devices[i].m_Gamepad == gamepad)
            {
                return &platform_driver->m_Devices[i];
            }
        }

        return 0;
    }

    static void PlatformConnectGamepad(PlatformGamepadDriver* driver, int gamepad_id)
    {
        PlatformGamepadDevice* device = PlatformGetGamepadDevice(driver, gamepad_id);
        if (device)
        {
            if (!device->m_Gamepad->m_Connected)
            {
                ConfigurePlatformGamepad(device);
                SetGamepadConnectionStatus(driver->m_HidContext, device->m_Gamepad, true);
            }

            return;
        }

        Gamepad* gp = CreateGamepad(driver->m_HidContext, driver);
        if (!gp)
        {
            return;
        }

        PlatformGamepadDevice new_device = {};
        new_device.m_Id = gamepad_id;
        new_device.m_Gamepad = gp;
        ConfigurePlatformGamepad(&new_device);

        if (driver->m_Devices.Full())
        {
            driver->m_Devices.OffsetCapacity(1);
        }

        driver->m_Devices.Push(new_device);

        SetGamepadConnectionStatus(driver->m_HidContext, gp, true);
    }

    static void PlatformRemoveGamepad(PlatformGamepadDriver* driver, int gamepad_id)
    {
        for (int i = 0; i < driver->m_Devices.Size(); ++i)
        {
            if (driver->m_Devices[i].m_Id == gamepad_id)
            {
                SetGamepadConnectionStatus(driver->m_HidContext, driver->m_Devices[i].m_Gamepad, false);
                ReleaseGamepad(driver->m_HidContext, driver->m_Devices[i].m_Gamepad);
                driver->m_Devices.EraseSwap(i);
                return;
            }
        }
    }

    // Device discovery can deliver connection callbacks during enumeration.
    static void PlatformGamepadCallback(void* user_data, int gamepad_id, WindowGamepadEvent event)
    {
        PlatformGamepadDriver* driver = (PlatformGamepadDriver*)user_data;
        if (event == WINDOW_GAMEPAD_EVENT_CONNECTED)
        {
            PlatformConnectGamepad(driver, gamepad_id);
        }
        else if (event == WINDOW_GAMEPAD_EVENT_DISCONNECTED)
        {
            PlatformGamepadDevice* device = PlatformGetGamepadDevice(driver, gamepad_id);
            if (device)
            {
                SetGamepadConnectionStatus(driver->m_HidContext, device->m_Gamepad, false);
            }
        }
    }

    static void PlatformGamepadDriverUpdate(HContext context, GamepadDriver* driver, Gamepad* gamepad)
    {
        PlatformGamepadDevice* device = FindDevice(driver, gamepad);
        assert(device);
        uint8_t buttons[MAX_GAMEPAD_BUTTON_COUNT] = {};
        UpdatePlatformGamepad(context, device, buttons);

        GamepadPacket& packet = gamepad->m_Packet;
        // A shorter layout must release buttons beyond the new count in the raw packet.
        memset(packet.m_Buttons, 0, sizeof(packet.m_Buttons));
        for (uint32_t j = 0; j < gamepad->m_ButtonCount; ++j)
        {
            if (buttons[j])
            {
                packet.m_Buttons[j / 32] |= 1U << (j % 32);
            }
        }
    }

    static void PlatformGamepadDriverDetectDevices(HContext context, GamepadDriver* driver)
    {
        PlatformGamepadDriver* platform_driver = (PlatformGamepadDriver*) driver;

        for (int i = 0; i < MAX_GAMEPAD_COUNT; ++i)
        {
            if (dmPlatform::GetDeviceState(context->m_Window, WINDOW_DEVICE_STATE_JOYSTICK_PRESENT, i))
            {
                // The presence query may already have delivered this connection, including a veto.
                if (!PlatformGetGamepadDevice(platform_driver, i))
                {
                    PlatformConnectGamepad(platform_driver, i);
                }
            }
            else
            {
                PlatformRemoveGamepad(platform_driver, i);
            }
        }
    }

    static void PlatformGamepadDriverGetGamepadDeviceName(HContext context, GamepadDriver* driver, HGamepad gamepad, char name[MAX_GAMEPAD_NAME_LENGTH])
    {
        PlatformGamepadDevice* device = FindDevice(driver, gamepad);
        const char* value = device ? GetPlatformGamepadName(context, device) : 0;
        // A binding needs a non-empty name even for an unidentified device.
        dmStrlCpy(name, value ? value : "_", MAX_GAMEPAD_NAME_LENGTH);
    }

    static bool PlatformGamepadDriverGetGamepadDeviceGuid(HContext context, GamepadDriver* driver, HGamepad gamepad, GamepadGuid* guid)
    {
        PlatformGamepadDevice* device = FindDevice(driver, gamepad);
        return device && GetPlatformGamepadGuid(context, device, guid);
    }

    static uint32_t PlatformGamepadDriverGetGamepadMappingSupport(HContext context, GamepadDriver* driver, HGamepad gamepad)
    {
        PlatformGamepadDevice* device = FindDevice(driver, gamepad);
        return device ? GetPlatformGamepadMappingSupport(context, device) : (uint32_t)GAMEPAD_MAPPING_SUPPORT_NONE;
    }

    static void PlatformGamepadDriverSetGamepadMapping(HContext context, GamepadDriver* driver, HGamepad gamepad, const char* mapping)
    {
        PlatformGamepadDevice* device = FindDevice(driver, gamepad);
        if (device)
        {
            SetPlatformGamepadMapping(context, device, mapping);
        }
    }

    static void PlatformDeviceChangedCallback(void* user_data, int)
    {
        PlatformGamepadDriver* driver = (PlatformGamepadDriver*)user_data;
        PlatformGamepadDriverDetectDevices(driver->m_HidContext, driver);
    }

    static bool PlatformGamepadDriverInitialize(HContext context, GamepadDriver* driver)
    {
        if (!dmPlatform::GetWindowStateParam(context->m_Window, WINDOW_STATE_OPENED))
        {
            return false;
        }

        PlatformGamepadDriver* platform_driver = (PlatformGamepadDriver*)driver;
        platform_driver->m_HidContext = context;
        dmPlatform::SetKeyboardDeviceChangedCallback(context->m_Window, PlatformDeviceChangedCallback, platform_driver);
        dmPlatform::SetGamepadEventCallback(context->m_Window, PlatformGamepadCallback, platform_driver);
        return true;
    }

    static void PlatformGamepadDriverDestroy(HContext context, GamepadDriver* driver)
    {
        PlatformGamepadDriver* platform_driver = (PlatformGamepadDriver*)driver;
        if (platform_driver->m_HidContext)
        {
            dmPlatform::SetKeyboardDeviceChangedCallback(context->m_Window, 0, 0);
            dmPlatform::SetGamepadEventCallback(context->m_Window, 0, 0);
        }

        delete platform_driver;
    }

    GamepadDriver* CreateGamepadDriverPlatform(HContext)
    {
        PlatformGamepadDriver* driver = new PlatformGamepadDriver();

        driver->m_HidContext                   = 0;
        driver->m_Initialize                   = PlatformGamepadDriverInitialize;
        driver->m_Destroy                      = PlatformGamepadDriverDestroy;
        driver->m_Update                       = PlatformGamepadDriverUpdate;
        driver->m_DetectDevices                = PlatformGamepadDriverDetectDevices;
        driver->m_GetGamepadDeviceName         = PlatformGamepadDriverGetGamepadDeviceName;
        driver->m_GetGamepadDeviceGuid         = PlatformGamepadDriverGetGamepadDeviceGuid;
        driver->m_GetGamepadMappingSupport     = PlatformGamepadDriverGetGamepadMappingSupport;
        driver->m_SetGamepadMapping            = PlatformGamepadDriverSetGamepadMapping;

        return driver;
    }
}
