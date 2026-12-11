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

#include "hid.h"

#include <assert.h>
#include <string.h>

#include <dlib/log.h>
#include <dlib/dstrings.h>
#include <dlib/math.h>
#include <dlib/static_assert.h>

#include <platform/window.hpp>
#include <platform/platform_window_constants.h>

#include "hid_private.h"

#include "hid_native_private.h"

#if defined(_WIN32)
#include <platform/platform_window_win32.h>
#endif

namespace dmHID
{
    static int PLATFORM_JOYSTICKS[MAX_GAMEPAD_COUNT] =
    {
        dmPlatform::PLATFORM_JOYSTICK_1,
        dmPlatform::PLATFORM_JOYSTICK_2,
        dmPlatform::PLATFORM_JOYSTICK_3,
        dmPlatform::PLATFORM_JOYSTICK_4,
        dmPlatform::PLATFORM_JOYSTICK_5,
        dmPlatform::PLATFORM_JOYSTICK_6,
        dmPlatform::PLATFORM_JOYSTICK_7,
        dmPlatform::PLATFORM_JOYSTICK_8,
        dmPlatform::PLATFORM_JOYSTICK_9,
        dmPlatform::PLATFORM_JOYSTICK_10,
        dmPlatform::PLATFORM_JOYSTICK_11,
        dmPlatform::PLATFORM_JOYSTICK_12,
        dmPlatform::PLATFORM_JOYSTICK_13,
        dmPlatform::PLATFORM_JOYSTICK_14,
        dmPlatform::PLATFORM_JOYSTICK_15,
        dmPlatform::PLATFORM_JOYSTICK_16
    };

    enum GamepadRemapStrategy
    {
        GAMEPAD_REMAP_STRATEGY_NONE          = 0,
        GAMEPAD_REMAP_STRATEGY_LEGACY_XINPUT = 1,
        GAMEPAD_REMAP_STRATEGY_LEGACY_DINPUT = 2,
        GAMEPAD_REMAP_STRATEGY_LEGACY_LINUX  = 3,
    };

    struct PlatformGamepadDevice
    {
        int                  m_Id;
        Gamepad*             m_Gamepad;
        GamepadRemapStrategy m_RemapStrategy;
#if defined(ANDROID)
        AndroidGamepadMapping m_AndroidMapping;
#endif
#if defined(_WIN32)
        GamepadGuid          m_AutomaticGuid;
        char                 m_AutomaticName[MAX_GAMEPAD_NAME_LENGTH];
        bool                 m_HasAutomaticIdentity;
#endif
    };


    // The platform driver stores an indirect table to map a platform index to our internal representation,
    // this is needed because multiple gamepad drivers can exist at the same time.
    struct PlatformGamepadDriver : GamepadDriver
    {
        HContext                       m_HidContext = 0;
        dmArray<PlatformGamepadDevice> m_Devices;
    };

    static void GetGamepadDeviceNameInternal(HContext context, int platform_id, char name[MAX_GAMEPAD_NAME_LENGTH]);
    static bool GetGamepadDeviceGuidInternal(HContext context, int platform_id, GamepadGuid* guid);

#if defined(_WIN32)
    typedef BOOLEAN (WINAPI *HidDGetStringFn)(HANDLE device, PVOID buffer, ULONG buffer_length);

    static HidDGetStringFn g_HidDGetManufacturerString = 0;
    static HidDGetStringFn g_HidDGetProductString = 0;
    static bool g_HidFunctionsResolved = false;

    static uint16_t CRC16ForByte(uint8_t value)
    {
        uint16_t crc = value;
        for (uint32_t i = 0; i < 8; ++i)
            crc = (uint16_t) ((crc & 1) ? (crc >> 1) ^ 0xa001 : crc >> 1);
        return crc;
    }

    static uint16_t UpdateCRC16(uint16_t crc, const char* string)
    {
        while (string && *string)
            crc = (uint16_t) (CRC16ForByte((uint8_t) crc ^ (uint8_t) *string++) ^ (crc >> 8));
        return crc;
    }

    static void CopyAutomaticGamepadName(const char* product_name, char name[MAX_GAMEPAD_NAME_LENGTH])
    {
        static const char* prefix = "Controller (";
        const size_t prefix_length = strlen(prefix);
        const size_t product_length = strlen(product_name);
        if (product_length > prefix_length &&
            strncmp(product_name, prefix, prefix_length) == 0 &&
            product_name[product_length - 1] == ')')
        {
            dmSnPrintf(name, MAX_GAMEPAD_NAME_LENGTH, "%.*s",
                       (int) (product_length - prefix_length - 1), product_name + prefix_length);
            return;
        }
        dmStrlCpy(name, product_name, MAX_GAMEPAD_NAME_LENGTH);
    }

    static bool ConvertWideStringToUTF8(const wchar_t* source, char* destination, uint32_t destination_size)
    {
        if (!source || !source[0] || destination_size == 0)
            return false;
        return WideCharToMultiByte(CP_UTF8, 0, source, -1, destination, destination_size, 0, 0) > 0;
    }

    static void ResolveHidFunctions()
    {
        if (g_HidFunctionsResolved)
            return;

        g_HidFunctionsResolved = true;
        HMODULE hid_module = LoadLibraryW(L"hid.dll");
        if (!hid_module)
            return;

        g_HidDGetManufacturerString = (HidDGetStringFn) GetProcAddress(hid_module, "HidD_GetManufacturerString");
        g_HidDGetProductString = (HidDGetStringFn) GetProcAddress(hid_module, "HidD_GetProductString");
    }

    static bool GetRawInputDeviceIdentity(uint16_t vendor, uint16_t product, uint16_t* version,
                                          char manufacturer[128], char product_name[MAX_GAMEPAD_NAME_LENGTH])
    {
        ResolveHidFunctions();
        if (!g_HidDGetManufacturerString || !g_HidDGetProductString)
            return false;

        UINT device_count = 0;
        if (GetRawInputDeviceList(0, &device_count, sizeof(RAWINPUTDEVICELIST)) == (UINT) -1 || device_count == 0)
            return false;

        RAWINPUTDEVICELIST* devices = new RAWINPUTDEVICELIST[device_count];
        if (GetRawInputDeviceList(devices, &device_count, sizeof(RAWINPUTDEVICELIST)) == (UINT) -1)
        {
            delete[] devices;
            return false;
        }

        bool found = false;
        for (UINT i = 0; i < device_count && !found; ++i)
        {
            if (devices[i].dwType != RIM_TYPEHID)
                continue;

            RID_DEVICE_INFO device_info = {};
            device_info.cbSize = sizeof(device_info);
            UINT info_size = sizeof(device_info);
            if (GetRawInputDeviceInfoW(devices[i].hDevice, RIDI_DEVICEINFO, &device_info, &info_size) == (UINT) -1 ||
                device_info.hid.dwVendorId != vendor || device_info.hid.dwProductId != product ||
                device_info.hid.usUsagePage != 0x01 || device_info.hid.usUsage != 0x05)
            {
                continue;
            }

            wchar_t device_path[1024];
            UINT path_size = sizeof(device_path) / sizeof(device_path[0]);
            if (GetRawInputDeviceInfoW(devices[i].hDevice, RIDI_DEVICENAME, device_path, &path_size) == (UINT) -1 ||
                wcsstr(device_path, L"IG_") == 0)
            {
                continue;
            }

            HANDLE device = CreateFileW(device_path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
                                        0, OPEN_EXISTING, 0, 0);
            if (device == INVALID_HANDLE_VALUE)
                continue;

            wchar_t wide_string[128] = {};
            if (g_HidDGetManufacturerString(device, wide_string, sizeof(wide_string)))
                ConvertWideStringToUTF8(wide_string, manufacturer, 128);

            wide_string[0] = 0;
            if (g_HidDGetProductString(device, wide_string, sizeof(wide_string)))
                ConvertWideStringToUTF8(wide_string, product_name, MAX_GAMEPAD_NAME_LENGTH);

            CloseHandle(device);
            *version = (uint16_t) device_info.hid.dwVersionNumber;
            found = product_name[0] != 0;
        }

        delete[] devices;
        return found;
    }

    // Keep the SDL RawInput GUID for diagnostics when XInput supplies the live packet.
    static bool EnsureAutomaticXInputIdentity(HContext context, PlatformGamepadDevice* device)
    {
        if (device->m_HasAutomaticIdentity)
            return true;
        if (device->m_RemapStrategy != GAMEPAD_REMAP_STRATEGY_LEGACY_XINPUT)
            return false;

        GamepadGuid guid = {};
        if (!GetGamepadDeviceGuidInternal(context, device->m_Id, &guid) || guid.m_Vendor == 0 || guid.m_Product == 0)
            return false;

        char manufacturer[128] = {};
        char product_name[MAX_GAMEPAD_NAME_LENGTH] = {};
        uint16_t version = guid.m_Version;
        if (!GetRawInputDeviceIdentity(guid.m_Vendor, guid.m_Product, &version, manufacturer, product_name))
            return false;

        uint16_t crc = 0;
        if (manufacturer[0])
        {
            crc = UpdateCRC16(crc, manufacturer);
            crc = UpdateCRC16(crc, " ");
        }
        crc = UpdateCRC16(crc, product_name);

        device->m_AutomaticGuid = guid;
        device->m_AutomaticGuid.m_CRC16 = crc;
        device->m_AutomaticGuid.m_Version = version;
        device->m_AutomaticGuid.m_DriverSignature = 'r';
        device->m_AutomaticGuid.m_DriverData = 0;
        CopyAutomaticGamepadName(product_name, device->m_AutomaticName);
        device->m_HasAutomaticIdentity = true;
        return true;
    }
#endif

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

    // Returns the platform gamepad ID
    static int PlatformUnpackGamepad(PlatformGamepadDriver* driver, Gamepad* gamepad, PlatformGamepadDevice** platform_gamepad_device_out)
    {
        for (int i = 0; i < driver->m_Devices.Size(); ++i)
        {
            if (driver->m_Devices[i].m_Gamepad == gamepad)
            {
                if (platform_gamepad_device_out)
                    *platform_gamepad_device_out = &driver->m_Devices[i];
                return driver->m_Devices[i].m_Id;
            }
        }

        return -1;
    }

#if defined(DM_PLATFORM_WINDOWS)
    static void ClearWin32GamepadControls(PlatformGamepadDevice* device)
    {
        Gamepad* gamepad = device->m_Gamepad;
        gamepad->m_AxisCount = 0;
        gamepad->m_HatCount = 0;
        gamepad->m_ButtonCount = 0;
        GamepadPacket& packet = gamepad->m_Packet;
        packet.m_InputLost = false;
        memset(packet.m_Axis, 0, sizeof(packet.m_Axis));
        if (device->m_RemapStrategy == GAMEPAD_REMAP_STRATEGY_LEGACY_XINPUT)
        {
            // Both XInput layouts map a released trigger from -1 to zero.
            packet.m_Axis[GAMEPAD_MAPPED_AXIS_LEFT_TRIGGER] = -1.0f;
            packet.m_Axis[GAMEPAD_MAPPED_AXIS_RIGHT_TRIGGER] = -1.0f;
        }

        memset(packet.m_Hat, 0, sizeof(packet.m_Hat));
        memset(packet.m_Buttons, 0, sizeof(packet.m_Buttons));
    }

    static void ConfigureWin32Gamepad(PlatformGamepadDevice* device)
    {
        // A reused slot may switch drivers. Reset it before the connection callback selects a mapping.
        const dmPlatform::Win32JoystickPacket* sample = dmPlatform::GetWin32JoystickPacket(PLATFORM_JOYSTICKS[device->m_Id]);
        device->m_RemapStrategy = sample && sample->m_IsXInput ? GAMEPAD_REMAP_STRATEGY_LEGACY_XINPUT : GAMEPAD_REMAP_STRATEGY_LEGACY_DINPUT;
        device->m_HasAutomaticIdentity = false;
        device->m_Gamepad->m_LayoutLegacy = true;
        ClearWin32GamepadControls(device);
    }

#endif

    static void PlatformConnectGamepad(PlatformGamepadDriver* driver, int gamepad_id)
    {
        PlatformGamepadDevice* device = PlatformGetGamepadDevice(driver, gamepad_id);
        if (device)
        {
            if (!device->m_Gamepad->m_Connected)
            {
#if defined(DM_PLATFORM_WINDOWS)
                ConfigureWin32Gamepad(device);
#endif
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
        new_device.m_Id              = gamepad_id;
        new_device.m_Gamepad         = gp;
        new_device.m_RemapStrategy   = GAMEPAD_REMAP_STRATEGY_NONE;

#if defined(DM_PLATFORM_WINDOWS)
        ConfigureWin32Gamepad(&new_device);
#elif defined(DM_PLATFORM_LINUX)
        // Legacy Linux mappings use the original button and hat layout.
        new_device.m_RemapStrategy = GAMEPAD_REMAP_STRATEGY_LEGACY_LINUX;
#endif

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

    static void RemapGamepadAxis(PlatformGamepadDevice* platform_gamepad, float* axis, uint8_t* buttons)
    {
        if (!platform_gamepad->m_Gamepad->m_LayoutLegacy)
        {
            return;
        }

        if (platform_gamepad->m_RemapStrategy != GAMEPAD_REMAP_STRATEGY_LEGACY_XINPUT &&
            platform_gamepad->m_RemapStrategy != GAMEPAD_REMAP_STRATEGY_LEGACY_LINUX)
        {
            return;
        }

        // The new XInput mapping has positive Y axis downwards and negative upwards, so we need to reverse those.
        // XInput devices will always have 6 axis values (left X, left Y, right X, right Y, left Trigger, right Trigger),
        // so it's safe to not bounds check here:
        axis[1] *= -1.0f;
        axis[3] *= -1.0f;

        if (platform_gamepad->m_RemapStrategy == GAMEPAD_REMAP_STRATEGY_LEGACY_LINUX)
        {
            // Legacy Linux mappings read two axes per hat from the appended directional buttons.

            Gamepad* gamepad          = platform_gamepad->m_Gamepad;
            uint8_t axis_count        = gamepad->m_HatCount * 2;
            uint8_t axis_start        = 6;
            int32_t hats_button_count = gamepad->m_HatCount * 4;
            int32_t hats_start        = gamepad->m_ButtonCount - hats_button_count;
            gamepad->m_AxisCount      = dmMath::Max(gamepad->m_AxisCount, (uint8_t) (axis_start + axis_count));

            for (int i = 0; i < gamepad->m_HatCount; ++i)
            {
                uint32_t hats_offset = i * 4 + hats_start;
                uint32_t axis_offset = i * 2 + axis_start;

                uint8_t hat_up    = buttons[hats_offset];
                uint8_t hat_right = buttons[hats_offset+1];
                uint8_t hat_down  = buttons[hats_offset+2];
                uint8_t hat_left  = buttons[hats_offset+3];

                if (hat_right)
                {
                    axis[axis_offset] = 1.0;
                }
                else if (hat_left)
                {
                    axis[axis_offset] = -1.0;
                }
                else
                {
                    axis[axis_offset] = 0.0;
                }

                axis_offset++;

                if (hat_up)
                {
                    axis[axis_offset] = 1.0;
                }
                else if (hat_down)
                {
                    axis[axis_offset] = -1.0;
                }
                else
                {
                    axis[axis_offset] = 0.0;
                }
            }
        }
    }

    static uint8_t* RemapGamepadButtons(PlatformGamepadDevice* platform_gamepad, uint8_t* buttons, uint8_t* buttons_remapped)
    {
        if (!platform_gamepad->m_Gamepad->m_LayoutLegacy)
        {
#if defined(_WIN32)
            if (platform_gamepad->m_RemapStrategy == GAMEPAD_REMAP_STRATEGY_LEGACY_XINPUT)
            {
                // The Windows backend reports face buttons, shoulders, back, start, then stick clicks.
                // Automatic mappings use the SDL order declared by GamepadMappedButton.
                buttons_remapped[GAMEPAD_MAPPED_BUTTON_A]              = buttons[0];
                buttons_remapped[GAMEPAD_MAPPED_BUTTON_B]              = buttons[1];
                buttons_remapped[GAMEPAD_MAPPED_BUTTON_X]              = buttons[2];
                buttons_remapped[GAMEPAD_MAPPED_BUTTON_Y]              = buttons[3];
                buttons_remapped[GAMEPAD_MAPPED_BUTTON_BACK]           = buttons[6];
                buttons_remapped[GAMEPAD_MAPPED_BUTTON_START]          = buttons[7];
                buttons_remapped[GAMEPAD_MAPPED_BUTTON_LEFT_THUMB]     = buttons[8];
                buttons_remapped[GAMEPAD_MAPPED_BUTTON_RIGHT_THUMB]    = buttons[9];
                buttons_remapped[GAMEPAD_MAPPED_BUTTON_LEFT_SHOULDER]  = buttons[4];
                buttons_remapped[GAMEPAD_MAPPED_BUTTON_RIGHT_SHOULDER] = buttons[5];

                // The ten XInput buttons are followed by hat directions. Leave Guide and Capture clear.
                platform_gamepad->m_Gamepad->m_ButtonCount = GAMEPAD_MAPPED_BUTTON_COUNT;
                return buttons_remapped;
            }
#endif
            return buttons;
        }

        if (platform_gamepad->m_RemapStrategy != GAMEPAD_REMAP_STRATEGY_LEGACY_DINPUT &&
            platform_gamepad->m_RemapStrategy != GAMEPAD_REMAP_STRATEGY_LEGACY_XINPUT)
        {
            return buttons;
        }

        // Legacy Windows bindings reserve four buttons per hat before the physical buttons.
        DM_STATIC_ASSERT(MAX_GAMEPAD_HAT_COUNT * 4 <= MAX_GAMEPAD_BUTTON_COUNT, legacy_hat_buttons_must_fit);
        Gamepad* gamepad = platform_gamepad->m_Gamepad;
        uint32_t hats_button_count = gamepad->m_HatCount * 4;
        uint8_t* buttons_remapped_start = buttons_remapped + hats_button_count;

        if (platform_gamepad->m_RemapStrategy == GAMEPAD_REMAP_STRATEGY_LEGACY_XINPUT)
        {
            // Legacy bindings read button i from bit i of XINPUT_GAMEPAD::wButtons.
            gamepad->m_ButtonCount = 16;

            // DecodeWin32XInput packs ten buttons first, then appends the four D-pad directions.
            //
            // wButtons flag                 Mask     Packet index   Legacy index
            // XINPUT_GAMEPAD_DPAD_UP        0x0001       10              0
            // XINPUT_GAMEPAD_DPAD_DOWN      0x0002       12              1
            // XINPUT_GAMEPAD_DPAD_LEFT      0x0004       13              2
            // XINPUT_GAMEPAD_DPAD_RIGHT     0x0008       11              3
            // XINPUT_GAMEPAD_START          0x0010        7              4
            // XINPUT_GAMEPAD_BACK           0x0020        6              5
            // XINPUT_GAMEPAD_LEFT_THUMB     0x0040        8              6
            // XINPUT_GAMEPAD_RIGHT_THUMB    0x0080        9              7
            // XINPUT_GAMEPAD_LEFT_SHOULDER  0x0100        4              8
            // XINPUT_GAMEPAD_RIGHT_SHOULDER 0x0200        5              9
            // Reserved                      0x0400        -             10
            // Reserved                      0x0800        -             11
            // XINPUT_GAMEPAD_A              0x1000        0             12
            // XINPUT_GAMEPAD_B              0x2000        1             13
            // XINPUT_GAMEPAD_X              0x4000        2             14
            // XINPUT_GAMEPAD_Y              0x8000        3             15
            //
            // The hat loop below fills legacy indices 0 through 3. buttons_remapped_start
            // points at legacy index 4, so Start (packet index 7) goes at offset 0.

            buttons_remapped_start[0]  = buttons[7];
            buttons_remapped_start[1]  = buttons[6];
            buttons_remapped_start[2]  = buttons[8];
            buttons_remapped_start[3]  = buttons[9];
            buttons_remapped_start[4]  = buttons[4];
            buttons_remapped_start[5]  = buttons[5];
            // Offsets 6 and 7 correspond to the two reserved bits.
            buttons_remapped_start[8]  = buttons[0];
            buttons_remapped_start[9]  = buttons[1];
            buttons_remapped_start[10] = buttons[2];
            buttons_remapped_start[11] = buttons[3];
        }
        else if (platform_gamepad->m_RemapStrategy == GAMEPAD_REMAP_STRATEGY_LEGACY_DINPUT)
        {
            // The count includes the hat buttons and is already limited to the HID packet capacity.
            uint32_t physical_count = gamepad->m_ButtonCount - hats_button_count;
            memcpy(buttons_remapped_start, buttons, physical_count);
        }

        // Appended directions may have been truncated. Read the original mask in legacy order.
        for (uint32_t i = 0; i < gamepad->m_HatCount; ++i)
        {
            uint8_t hat = gamepad->m_Packet.m_Hat[i];
            uint32_t hat_base = i * 4;
            buttons_remapped[hat_base + 0] = (hat & 1) != 0; // Up
            buttons_remapped[hat_base + 1] = (hat & 4) != 0; // Down
            buttons_remapped[hat_base + 2] = (hat & 8) != 0; // Left
            buttons_remapped[hat_base + 3] = (hat & 2) != 0; // Right
        }

        return buttons_remapped;
    }

    static void PlatformGamepadDriverUpdate(HContext context, GamepadDriver* driver, Gamepad* gamepad)
    {
        PlatformGamepadDevice* platform_device;
        int id = PlatformUnpackGamepad((PlatformGamepadDriver*) driver, gamepad, &platform_device);
        assert(id != -1);

        int platform_joystick     = PLATFORM_JOYSTICKS[id];
        GamepadPacket& packet = gamepad->m_Packet;

        uint8_t buttons[MAX_GAMEPAD_BUTTON_COUNT] = {};
        uint8_t buttons_remapped[MAX_GAMEPAD_BUTTON_COUNT] = {};

#if defined(ANDROID)
        UpdateAndroidGamepad(context->m_Window, platform_joystick, gamepad, &platform_device->m_AndroidMapping, buttons);
#elif defined(DM_PLATFORM_WINDOWS)
        // PollEvents sampled each device. A second read could disconnect it between the hat and button queries.
        const dmPlatform::Win32JoystickPacket* sample = dmPlatform::GetWin32JoystickPacket(platform_joystick);
        if (!sample || sample->m_ButtonCount < sample->m_HatCount * 4)
        {
            // Preserve the connection events until the application consumes the packet.
            ClearWin32GamepadControls(platform_device);
            return;
        }

        DM_STATIC_ASSERT(sizeof(packet.m_Axis) >= sizeof(sample->m_Axes), win32_axes_must_fit);
        DM_STATIC_ASSERT(sizeof(packet.m_Hat) >= sizeof(sample->m_Hats), win32_hats_must_fit);
        packet.m_InputLost = sample->m_InputLost;
        gamepad->m_AxisCount = sample->m_AxisCount;
        gamepad->m_HatCount = sample->m_HatCount;
        gamepad->m_ButtonCount = dmMath::Min((uint32_t)sample->m_ButtonCount, MAX_GAMEPAD_BUTTON_COUNT);
        memcpy(packet.m_Axis, sample->m_Axes, sizeof(sample->m_Axes));
        memcpy(packet.m_Hat, sample->m_Hats, sizeof(sample->m_Hats));
        memcpy(buttons, sample->m_Buttons, gamepad->m_ButtonCount);
#else
        gamepad->m_AxisCount   = dmPlatform::GetJoystickAxes(context->m_Window, platform_joystick, packet.m_Axis, MAX_GAMEPAD_AXIS_COUNT);
        gamepad->m_HatCount    = dmPlatform::GetJoystickHats(context->m_Window, platform_joystick, packet.m_Hat, MAX_GAMEPAD_HAT_COUNT);
        gamepad->m_ButtonCount = dmPlatform::GetJoystickButtons(context->m_Window, platform_joystick, buttons, MAX_GAMEPAD_BUTTON_COUNT);
#endif

        uint8_t* buttons_ptr = RemapGamepadButtons(platform_device, buttons, buttons_remapped);
        RemapGamepadAxis(platform_device, packet.m_Axis, buttons);

        // A shorter layout must release buttons beyond the new count in the raw packet.
        memset(packet.m_Buttons, 0, sizeof(packet.m_Buttons));
        for (uint32_t j = 0; j < gamepad->m_ButtonCount; ++j)
        {
            if (buttons_ptr[j])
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

    static void GetGamepadDeviceNameInternal(HContext context, int platform_id, char name[MAX_GAMEPAD_NAME_LENGTH])
    {
        const char* device_name = dmPlatform::GetJoystickDeviceName(context->m_Window, platform_id);
        if (device_name != 0x0)
        {
            dmStrlCpy(name, device_name, MAX_GAMEPAD_NAME_LENGTH);
        }
        else
        {
            // the gamepad must have a non-empty string name
            // in order to use it (even as the a gamepad binding)
            dmStrlCpy(name, "_", MAX_GAMEPAD_NAME_LENGTH);
        }
    }

    static void PlatformGamepadDriverGetGamepadDeviceName(HContext context, GamepadDriver* driver, HGamepad gamepad, char name[MAX_GAMEPAD_NAME_LENGTH])
    {
        PlatformGamepadDevice* platform_device = 0;
        uint32_t gamepad_index = PlatformUnpackGamepad((PlatformGamepadDriver*) driver, gamepad, &platform_device);
#if defined(_WIN32)
        if (platform_device && EnsureAutomaticXInputIdentity(context, platform_device))
        {
            dmStrlCpy(name, platform_device->m_AutomaticName, MAX_GAMEPAD_NAME_LENGTH);
            return;
        }
#endif
        GetGamepadDeviceNameInternal(context, gamepad_index, name);
    }

    static bool GetGamepadDeviceGuidInternal(HContext context, int platform_id, GamepadGuid* guid)
    {
        const char* device_guid = dmPlatform::GetJoystickDeviceGuid(context->m_Window, platform_id);
        if (device_guid != 0x0)
        {
            return ParseGamepadGuid(device_guid, guid);
        }
        return false;
    }

    static bool PlatformGamepadDriverGetGamepadDeviceGuid(HContext context, GamepadDriver* driver, HGamepad gamepad, GamepadGuid* guid)
    {
        PlatformGamepadDevice* platform_device = 0;
        uint32_t gamepad_index = PlatformUnpackGamepad((PlatformGamepadDriver*) driver, gamepad, &platform_device);
#if defined(_WIN32)
        if (platform_device && EnsureAutomaticXInputIdentity(context, platform_device))
        {
            *guid = platform_device->m_AutomaticGuid;
            return true;
        }
#endif
        return GetGamepadDeviceGuidInternal(context, gamepad_index, guid);
    }

    static uint32_t PlatformGamepadDriverGetGamepadMappingSupport(HContext context, GamepadDriver* driver, HGamepad gamepad)
    {
        PlatformGamepadDevice* platform_device = 0;
        if (PlatformUnpackGamepad((PlatformGamepadDriver*) driver, gamepad, &platform_device) == -1)
            return GAMEPAD_MAPPING_SUPPORT_NONE;

#if defined(_WIN32)
        // The Windows XInput backend exposes a stable semantic packet layout,
        // so it can use the automatic mapping when no database row exists.
        // DirectInput devices expose their physical layout and still require a
        // database mapping (or the raw fallback).
        if (platform_device->m_RemapStrategy == GAMEPAD_REMAP_STRATEGY_LEGACY_XINPUT)
        {
            EnsureAutomaticXInputIdentity(context, platform_device);
            return GAMEPAD_MAPPING_SUPPORT_AUTOMATIC;
        }
#endif

#if defined(ANDROID)
        return GetAndroidGamepadMappingSupport(context->m_Window, PLATFORM_JOYSTICKS[platform_device->m_Id]);
#endif

        return GAMEPAD_MAPPING_SUPPORT_NONE;
    }

#if defined(ANDROID)
    static void PlatformGamepadDriverSetGamepadMapping(HContext context, GamepadDriver* driver, HGamepad gamepad, const char* mapping)
    {
        PlatformGamepadDevice* platform_device = 0;
        int id = PlatformUnpackGamepad((PlatformGamepadDriver*)driver, gamepad, &platform_device);
        if (id == -1)
            return;

        SetAndroidGamepadMapping(context->m_Window, PLATFORM_JOYSTICKS[id], gamepad, &platform_device->m_AndroidMapping, mapping);
    }
#endif

    static bool PlatformGamepadDriverInitialize(HContext context, GamepadDriver* driver)
    {
        if (!dmPlatform::GetWindowStateParam(context->m_Window, WINDOW_STATE_OPENED))
        {
            return false;
        }

        PlatformGamepadDriver* platform_driver = (PlatformGamepadDriver*)driver;
        platform_driver->m_HidContext = context;
        dmPlatform::SetGamepadEventCallback(context->m_Window, PlatformGamepadCallback, platform_driver);
        return true;
    }

    static void PlatformGamepadDriverDestroy(HContext context, GamepadDriver* driver)
    {
        PlatformGamepadDriver* platform_driver = (PlatformGamepadDriver*)driver;
        if (platform_driver->m_HidContext)
        {
            dmPlatform::SetGamepadEventCallback(context->m_Window, 0, 0);
        }

        delete platform_driver;
    }

    GamepadDriver* CreateGamepadDriverPlatform(HContext)
    {
        PlatformGamepadDriver* driver = new PlatformGamepadDriver();

        driver->m_Initialize                   = PlatformGamepadDriverInitialize;
        driver->m_Destroy                      = PlatformGamepadDriverDestroy;
        driver->m_Update                       = PlatformGamepadDriverUpdate;
        driver->m_DetectDevices                = PlatformGamepadDriverDetectDevices;
        driver->m_GetGamepadDeviceName         = PlatformGamepadDriverGetGamepadDeviceName;
        driver->m_GetGamepadDeviceGuid         = PlatformGamepadDriverGetGamepadDeviceGuid;
        driver->m_GetGamepadMappingSupport     = PlatformGamepadDriverGetGamepadMappingSupport;
#if defined(ANDROID)
        driver->m_SetGamepadMapping            = PlatformGamepadDriverSetGamepadMapping;
#else
        driver->m_SetGamepadMapping            = 0;
#endif

        return driver;
    }
}
