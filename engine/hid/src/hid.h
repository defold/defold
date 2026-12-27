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

#ifndef DM_HID_H
#define DM_HID_H

// Winuser.h defines MAX_TOUCH_COUNT to 256, which clashes with dmHID::MAX_TOUCH_COUNT
// https://msdn.microsoft.com/en-us/library/windows/desktop/hh802879(v=vs.85).aspx
#if defined(_WIN32)
#undef MAX_TOUCH_COUNT
#endif

#include <stdint.h>

#include "dmsdk/hid/hid.h"
#include <dmsdk/platform/window.h>

namespace dmHID
{
    /// Constant that defines invalid context handles
    const HContext INVALID_CONTEXT = 0;
    const uint8_t MAX_GAMEPAD_NAME_COUNT  = 2;

    enum KeyboardType
    {
        KEYBOARD_TYPE_DEFAULT,
        KEYBOARD_TYPE_NUMBER_PAD,
        KEYBOARD_TYPE_EMAIL,
        KEYBOARD_TYPE_PASSWORD,
    };

    struct TextPacket
    {
        char     m_Text[MAX_CHAR_COUNT];
        uint32_t m_Size;
    };

    struct MarkedTextPacket
    {
        char     m_Text[MAX_CHAR_COUNT];
        uint32_t m_Size;
        uint32_t m_HasText : 1;
    };

    /**
     * Data for the current touch-state
     */
    struct TouchDevicePacket
    {
        Touch    m_Touches[MAX_TOUCH_COUNT];
        uint32_t m_TouchCount;
    };

    struct AccelerationPacket
    {
        float m_X, m_Y, m_Z;
    };

    typedef bool (* FHIDGamepadFunc)(uint32_t, bool, void*);

    /// parameters to be passed to NewContext
    struct NewContextParams
    {
        NewContextParams();

        /// if mouse input should be ignored
        uint32_t m_IgnoreMouse : 1;
        /// if keyboard input should be ignored
        uint32_t m_IgnoreKeyboard : 1;
        /// if gamepad input should be ignored
        uint32_t m_IgnoreGamepads : 1;
        /// if touch device input should be ignored
        uint32_t m_IgnoreTouchDevice : 1;
        /// if acceleration input should be ignored
        uint32_t m_IgnoreAcceleration : 1;
        /// if mouse wheel scroll direction should be flipped (see DEF-2450)
        uint32_t m_FlipScrollDirection : 1;
    };

    /**
     * Creates a new hid context.
     *
     * @params parameters to use for the new context
     * @return a new hid context, or INVALID_CONTEXT if it could not be created
     */
    HContext NewContext(const NewContextParams& params);

    /**
     * Deletes a hid context.
     *
     * @param context context to be deleted
     */
    void DeleteContext(HContext context);

    /**
     * Set user data that will be passed along to the gamepad connectivity callback.
     *
     * @name SetGamepadConnectivityCallback
     * @params context context for which the userdata should be set
     * @params callback [type: DMHIDGamepadFunc] userdata that will be passed to the callback
     * @params callback_ctx [type: void*] userdata that will be passed to the callback
     */
    void SetGamepadConnectivityCallback(HContext context, FHIDGamepadFunc callback, void* callback_ctx);

    /**
     * Set the window handle.
     *
     * @param context context for which the window handle should be set
     * @param window [type: HWindow] the window handle
     */
    void SetWindow(HContext context, HWindow window);

    /**
     * Initializes a hid context.
     *
     * @param context context to initialize
     * @return if the context was successfully initialized or not
     */
    bool Init(HContext context);

    /**
     * Finalizes a hid context.
     *
     * @param context context to finalize
     */
    void Final(HContext context);

    /**
     * Updates a hid context by polling input from the connected hid devices.
     *
     * @param context the context to poll from
     * @return true if it has any input events
     */
    bool Update(HContext context);

    /**
     * Tells the gamepad to use legacy (non SDL) button/axis layout
     *
     * @param gamepad gamepad handle
     * @param legacy true if the legacy layout is to be used (currently true by default)
     */
    void SetGamepadLayoutLegacy(HGamepad gamepad, bool legacy);

    /**
     * Stable SDL-style packet indices used by drivers that provide automatic
     * semantic gamepad mappings.
     */
    enum GamepadMappedAxis
    {
        GAMEPAD_MAPPED_AXIS_LEFT_X = 0,
        GAMEPAD_MAPPED_AXIS_LEFT_Y,
        GAMEPAD_MAPPED_AXIS_RIGHT_X,
        GAMEPAD_MAPPED_AXIS_RIGHT_Y,
        GAMEPAD_MAPPED_AXIS_LEFT_TRIGGER,
        GAMEPAD_MAPPED_AXIS_RIGHT_TRIGGER,
        GAMEPAD_MAPPED_AXIS_COUNT,
    };

    enum GamepadMappedButton
    {
        GAMEPAD_MAPPED_BUTTON_A = 0,
        GAMEPAD_MAPPED_BUTTON_B,
        GAMEPAD_MAPPED_BUTTON_X,
        GAMEPAD_MAPPED_BUTTON_Y,
        GAMEPAD_MAPPED_BUTTON_BACK,
        GAMEPAD_MAPPED_BUTTON_START,
        GAMEPAD_MAPPED_BUTTON_LEFT_THUMB,
        GAMEPAD_MAPPED_BUTTON_RIGHT_THUMB,
        GAMEPAD_MAPPED_BUTTON_LEFT_SHOULDER,
        GAMEPAD_MAPPED_BUTTON_RIGHT_SHOULDER,
        GAMEPAD_MAPPED_BUTTON_GUIDE,
        GAMEPAD_MAPPED_BUTTON_CAPTURE,
        GAMEPAD_MAPPED_BUTTON_COUNT,
    };

    // Source layout recorded by the content compiler. Keep these values in sync with GamepadMapLayout.
    enum GamepadMappingLayout
    {
        GAMEPAD_LAYOUT_UNSPECIFIED          = 0,
        GAMEPAD_LAYOUT_XINPUT               = 1,
        GAMEPAD_LAYOUT_HID                  = 2,
        GAMEPAD_LAYOUT_PHYSICAL             = 3,
        GAMEPAD_LAYOUT_XINPUT_HID           = 4,
        GAMEPAD_LAYOUT_SDL                  = 5,
        GAMEPAD_LAYOUT_SDL_HID              = 6,
        GAMEPAD_LAYOUT_DIRECTINPUT          = 7,
        GAMEPAD_LAYOUT_SHARED_Z             = 8,
        GAMEPAD_LAYOUT_DEVICE               = 9,
        GAMEPAD_LAYOUT_DEVICE_FALLBACK      = 10,
        GAMEPAD_LAYOUT_XINPUT_HID_EXACT     = 11,
    };

    // Split an SDL mapping field in place and trim both the name and the source.
    char* ParseGamepadMappingField(char* field);

    // The mapping is shared across devices. A driver can translate a copy of the
    // packet for named controls without changing the raw sample or the mapping.
    typedef void (*GamepadPacketTransform)(GamepadPacket* packet);

    // Stick pairs in the packet after the optional transform.
    enum GamepadStickLayout
    {
        GAMEPAD_STICKS_UNSPECIFIED,
        GAMEPAD_STICKS_MAPPED, // 0/1 and 2/3
        GAMEPAD_STICKS_SDL,    // 0/1 and 3/4, also used by DirectInput with shared Z
    };

    struct GamepadMapping
    {
        GamepadPacketTransform m_Transform;
        uint32_t               m_HalfAxisMask;
        uint8_t                m_StickLayout : 2;
        uint8_t                m_UsePhysicalButtons : 1;
    };

    bool ResolveGamepadMapping(HGamepad gamepad, const GamepadGuid& guid, GamepadMappingLayout layout, const char* mapping, bool fallback, GamepadMapping* result);
    bool GetGamepadFallbackGuid(HGamepad gamepad, const GamepadGuid& guid, GamepadGuid* fallback);

    enum GamepadMappingSupport
    {
        GAMEPAD_MAPPING_SUPPORT_NONE              = 0,
        GAMEPAD_MAPPING_SUPPORT_AUTOMATIC         = 1 << 0,
        GAMEPAD_MAPPING_SUPPORT_PHYSICAL_DATABASE = 1 << 1,
    };

    /**
     * Returns the semantic mapping capabilities supplied by the owning native
     * driver for this gamepad.
     */
    uint32_t GetGamepadMappingSupport(HContext context, HGamepad gamepad);

    /**
     * Supplies the SDL database row selected by the input system at runtime.
     * Native drivers that expose semantic controls may use it to reproduce the
     * physical packet layout described by the mapping.
     */
    void SetGamepadMapping(HContext context, HGamepad gamepad, const char* mapping);

    /**
     * Retrieves the number of buttons on a given gamepad.
     *
     * @param gamepad gamepad handle
     * @return the number of buttons
     */
    uint32_t GetGamepadButtonCount(HGamepad gamepad);

    /**
     * Retrieves the number of axis on a given gamepad.
     *
     * @param gamepad gamepad handle
     * @return the number of axis
     */
    uint32_t GetGamepadAxisCount(HGamepad gamepad);

    uint32_t GetGamepadHatCount(HGamepad gamepad);

    /**
     * Check if a keyboard is connected.
     *
     * @name IsKeyboardConnected
     * @param context context in which to search
     * @return If a keyboard is connected or not
     */
    bool IsKeyboardConnected(HKeyboard keyboard);

    /**
     * Check if a mouse is connected.
     *
     * @name IsMouseConnected
     * @param context context in which to search
     * @return If a mouse is connected or not
     */
    bool IsMouseConnected(HMouse mouse);

    /**
     * Check if the supplied gamepad is connected or not.
     *
     * @name IsGamepadConnected
     * @param gamepad Handle to gamepad
     * @return If the gamepad is connected or not
     */
    bool IsGamepadConnected(HGamepad gamepad);

    /**
     * Check if a touch device is connected.
     *
     * @name IsTouchDeviceConnected
     * @param context context in which to search
     * @return If a touch device is connected or not
     */
    bool IsTouchDeviceConnected(HTouchDevice device);

    /**
     * Check if an accelerometer is connected.
     *
     * @name IsAccelerometerConnected
     * @param context context in which to search
     * @return If an accelerometer is connected or not
     */
    bool IsAccelerometerConnected(HContext context);

    /**
     * Obtain a keyboard packet reflecting the current input state of a HID context.
     * @note If no keyboard is connected, the internal buffers will not be changed, out_packet will not be updated,
     * and the function returns false.
     *
     * @param context context from which to retrieve the packet
     * @param out_packet Keyboard packet out argument
     * @return If the packet was successfully updated or not.
     */
    bool GetKeyboardPacket(HKeyboard keyboard, KeyboardPacket* out_packet);

    /**
     * Get text-input package
     * @note The function clears the internal buffer and subsequent calls will return an empty package (size 0)
     * If no keyboard is connected, the internal buffers will not be changed, out_packet will not be updated,
     * and the function returns false.
     * @param context context
     * @param out_packet package
     * @return If the packet was successfully updated or not.
     */
    bool GetTextPacket(HContext context, TextPacket* out_packet);

    /**
     * Get marked text-input package
     * @note The function clears the internal buffer and subsequent calls will return an empty package (size 0)
     * If no keyboard is connected, the internal buffers will not be changed, out_packet will not be updated,
     * and the function returns false.
     * @param context context
     * @param out_packet package
     * @return If the packet was successfully updated or not.
     */
    bool GetMarkedTextPacket(HContext context, MarkedTextPacket* out_packet);

    /**
     * Obtain a touch device packet reflecting the current input state of a HID context.
     *
     * @param context context from which to retrieve the packet
     * @param out_packet Touch device packet out argument
     * @return If the packet was successfully updated or not.
     */
    bool GetTouchDevicePacket(HTouchDevice device, TouchDevicePacket* out_packet);

    bool GetAccelerationPacket(HContext context, AccelerationPacket* out_packet);

    /**
     * Convenience function to retrieve the state of a key from a keyboard packet.
     *
     * @param packet Keyboard packet
     * @param key The requested key
     * @return If the key was pressed or not
     */
    bool GetKey(KeyboardPacket* packet, Key key);

    /**
     * Set current marked text
     *
     * @param context context handle
     * @param text The marked text string
     */
    void SetMarkedText(HContext context, char* text);

    /**
     * Set the connectivity status (usually only when changed) for a gamepad index.
     *
     * @param context context handle
     * @param gamepad index of gamepad
     * @param connected connectivity status, true for connected, false for disconnected
     */
    void SetGamepadConnectivity(HContext context, int gamepad, bool connected);

    /**
     * Show keyboard if applicable
     * @param context context
     * @param type keyboard type
     * @param autoclose close keyboard automatically when outside
     */
    void ShowKeyboard(HContext context, KeyboardType type, bool autoclose);

    /**
     * Hide keyboard
     * @param context context
     */
    void HideKeyboard(HContext context);

    /**
     * Reset keyboard
     * @param context context
     */
    void ResetKeyboard(HContext context);

    /**
     * Show mouse cursor if applicable, e.g PC platform
     */
    void ShowMouseCursor(HContext context);

    /**
     * Hide mouse cursor if applicable, e.g PC platform.
     * This effectively locks the mouse position to the center of the current window.
     */
    void HideMouseCursor(HContext context);

    /**
     * Gets the lock state of the current mouse if applicable, e.g PC platform
     */
    bool GetCursorVisible(HContext context);

    /**
     * Convenience function to retrieve the position of a specific touch.
     * Used in unit tests (test_input.cpp)
     *
     * @param touch_index which touch to get the position from
     * @param x x-coordinate as out-parameter
     * @param y y-coordinate as out-parameter
     * @param id identifier of touch as out-parameter
     * @param pressed boolean indicating if touch is pressed as out-parameter
     * @param released boolean indicating if touch is released as out-parameter
     * @return if the position could be retrieved
     */
    bool GetTouch(TouchDevicePacket* packet, uint32_t touch_index, int32_t* x, int32_t* y, uint32_t* id, bool* pressed = 0x0, bool* released = 0x0);

    /**
     * Clears all touches.
     * Used in unit tests (test_input.cpp)
     *
     * @param context context handle
     */
    void ClearTouches(HTouchDevice device);

    /**
     * Enables the accelerometer (if available)
     */
    void EnableAccelerometer(HContext context);
}

#endif // DM_HID_H
