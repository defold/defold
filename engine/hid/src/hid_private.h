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

#ifndef HID_PRIVATE_H
#define HID_PRIVATE_H

#include "hid.h"
#include "hid_gamepad_mapping.h"

#include <dlib/array.h>
#include <dlib/hash.h>

namespace dmHID
{
    typedef uint8_t HGamepadDriver;

    struct VirtualKeyboard;
    struct VirtualMouse;
    struct VirtualGamepad;

    struct GamepadIdentity
    {
        uint16_t m_Vendor;
        uint16_t m_Product;
        uint8_t  m_HasDualshockTouchpad : 1;
        uint8_t  m_HasXboxPaddles       : 1;
        uint8_t  m_HasXboxShareButton   : 1;
        uint8_t  m_IsBackboneOne        : 1;
        uint8_t  m_IsSwitchJoyConPair   : 1;
        uint8_t                         : 3;
    };

    typedef bool (*ResolveGamepadMappingFn)(const GamepadGuid& guid, GamepadMappingLayout layout, const char* mapping, bool fallback, GamepadMapping* result);
    typedef bool (*GetGamepadFallbackGuidFn)(const GamepadGuid& guid, GamepadGuid* fallback);

    struct Gamepad
    {
        ResolveGamepadMappingFn  m_ResolveMapping;
        GetGamepadFallbackGuidFn m_GetFallbackGuid;
        GamepadPacket            m_Packet;
        HGamepadDriver           m_Driver;
        uint8_t                  m_AxisCount : 7;
        uint8_t                  m_LayoutLegacy : 1; // If true, use the legacy layout scheme
        uint8_t                  m_ButtonCount;
        uint8_t                  m_HatCount : 7;
        uint8_t                  m_Connected : 1;
    };

    struct Keyboard
    {
        KeyboardPacket  m_Packet;
        uint32_t        m_Index : 31;
        uint32_t        m_Connected : 1;
    };

    struct Mouse
    {
        MousePacket     m_Packet;
        uint32_t        m_Index : 31;
        uint32_t        m_Connected : 1;
    };

    struct TouchDevice
    {
        TouchDevicePacket   m_Packet;
        uint32_t            m_Index : 31;
        uint32_t            m_Connected : 1;
    };

    struct Context
    {
        ~Context();

        HWindow            m_Window;
        Gamepad            m_Gamepads[MAX_GAMEPAD_COUNT];
        Keyboard           m_Keyboards[MAX_KEYBOARD_COUNT];
        Mouse              m_Mice[MAX_MOUSE_COUNT];

        dmArray<VirtualKeyboard*> m_VirtualKeyboards;
        dmArray<VirtualMouse*>    m_VirtualMice;
        dmArray<VirtualGamepad*>  m_VirtualGamepads;
        uint32_t                  m_VirtualDeviceGeneration;

        TouchDevice        m_TouchDevices[MAX_TOUCH_DEVICE_COUNT];
        TextPacket         m_TextPacket;
        MarkedTextPacket   m_MarkedTextPacket;
        AccelerationPacket m_AccelerationPacket;

        FHIDGamepadFunc        m_GamepadConnectivityCallback;
        void*                  m_GamepadConnectivityUserdata;
        FGamepadMappingChanged m_GamepadMappingChanged;
        void*                  m_GamepadMappingUserdata;

        void*              m_NativeContext;
        void*              m_NativeContextUserData;
        dmhash_t           m_StateHash;

        uint32_t m_Finalizing : 1;
        uint32_t m_AccelerometerConnected : 1;
        uint32_t m_IgnoreMouse : 1;
        uint32_t m_IgnoreKeyboard : 1;
        uint32_t m_IgnoreGamepads : 1;
        uint32_t m_IgnoreTouchDevice : 1;
        uint32_t m_IgnoreAcceleration : 1;
        uint32_t m_FlipScrollDirection : 1;
        uint32_t : 24;
    };

    bool IsVirtualGamepad(HGamepad gamepad);
    const char* GetVirtualGamepadName(HGamepad gamepad, const char* fallback);

    // TODO: start using the dmUser namespace
    // TODO: How to represent user id from/to C/Lua
    //      I.e. convert from uint32_t to platform type

    bool GetPlatformGamepadUserId(HContext context, HGamepad gamepad, uint32_t* user_id);
    int  GetKeyValue(Key key);
    int  GetMouseButtonValue(MouseButton button);

    dmhash_t CalcStateHash(HContext context);

    // GUID
    bool ParseGamepadGuid(const char* guid_string, GamepadGuid* guid);
    GamepadGuid CreateGUID(uint16_t bus, uint16_t vendor, uint16_t product, uint16_t version, const char* vendor_name, const char* product_name, uint8_t driver_signature, uint8_t driver_data);
    const char* GetGamepadIdentityName(const GamepadIdentity& identity, const char* fallback_name);
    GamepadGuid CreateGUIDFromIdentity(uint16_t bus, const GamepadIdentity& identity, const char* fallback_name, const char** axis_keys, uint32_t axis_count, const char** button_keys, uint32_t button_count, uint16_t button_mask);
    void GetGamepadDeviceNameSDL(HContext context, HGamepad gamepad, char device_name[MAX_GAMEPAD_NAME_LENGTH]);
}

#endif
