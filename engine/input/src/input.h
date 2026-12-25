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

#ifndef DM_INPUT_H
#define DM_INPUT_H

#include <ddf/ddf.h>
#include <dlib/hash.h>
#include <hid/hid.h>

#include <input/input_ddf.h>
#include <dmsdk/input/input.hpp>

namespace dmInput
{
    typedef ::dmInputContext Context;

    // Maps an input binding token (e.g. KEY_ENTER) to its platform HID key.
    bool FindKey(const char* name, dmHID::Key* key);

    // TODO: Make proper subtypes, to keep the combinations apart, and struct small
    struct Action
    {
        union {
            dmHID::Touch         m_Touch[dmHID::MAX_TOUCH_COUNT];
            char                 m_Text[dmHID::MAX_CHAR_COUNT];
        };
        dmHID::GamepadPacket m_GamepadPacket;
        dmHID::GamepadGuid   m_GamepadGuid; // Valid when m_GamepadConnected == 1
        float m_Value;
        float m_PrevValue;
        float m_RepeatTimer;
        float m_AccX;
        float m_AccY;
        float m_AccZ;
        int16_t m_X;
        int16_t m_Y;
        int16_t m_DX;
        int16_t m_DY;

        /// Text or touch count
        int16_t  m_Count;
        uint16_t m_GamepadIndex;
        uint16_t m_UserID;

        uint16_t m_IsGamepad : 1;
        uint16_t m_GamepadUnknown : 1;
        uint16_t m_GamepadDisconnected : 1;
        uint16_t m_GamepadConnected : 1;
        uint16_t m_HasGamepadPacket : 1;
        uint16_t m_Pressed : 1;
        uint16_t m_Released : 1;
        uint16_t m_Repeated : 1;
        uint16_t m_PositionSet : 1;
        uint16_t m_AccelerationSet : 1;
        uint16_t m_HasText : 1;
        uint16_t m_Dirty : 1; // it's dirty and should report its value
        uint16_t m_Source : 3; // dmHID::InputSource
        uint16_t : 1;
    };

    /**
     * Invalid context handle
     */
    const HContext INVALID_CONTEXT = 0;

    typedef struct Binding* HBinding;
    typedef struct GamepadBinding* HGamepadBinding;
    /**
     * Invalid binding handle
     */
    const HBinding INVALID_BINDING = 0;

    struct Position
    {
        float m_X;
        float m_Y;
        float m_DX;
        float m_DY;
        float m_ScreenX;
        float m_ScreenY;
        float m_ScreenDX;
        float m_ScreenDY;
    };

    // Input-owned delivery data, separate from the bindings' repeat/previous state.
    // This layout is internal; public clients use the opaque action iterator.
    struct InputAction
    {
        union
        {
            dmHID::Touch m_Touch[dmHID::MAX_TOUCH_COUNT];
            char         m_Text[dmHID::MAX_CHAR_COUNT];
            struct
            {
                dmHID::GamepadPacket m_GamepadPacket;
                char                 m_GamepadName[dmHID::MAX_GAMEPAD_NAME_LENGTH]; // When Connected and Raw share an action.
            };
        };
        dmHID::GamepadGuid m_GamepadGuid;
        dmhash_t           m_ActionId;
        dmhash_t           m_GamepadNameHash;
        float              m_Value;
        Position           m_Position;
        float              m_AccX;
        float              m_AccY;
        float              m_AccZ;
        int16_t            m_Count;
        uint16_t           m_GamepadIndex;
        uint16_t           m_UserID;
        uint16_t           m_IsGamepad : 1;
        uint16_t           m_GamepadUnknown : 1;
        uint16_t           m_GamepadDisconnected : 1;
        uint16_t           m_GamepadConnected : 1;
        uint16_t           m_HasGamepadPacket : 1;
        uint16_t           m_HasText : 1;
        uint16_t           m_Pressed : 1;
        uint16_t           m_Released : 1;
        uint16_t           m_Repeated : 1;
        uint16_t           m_PositionSet : 1;
        uint16_t           m_AccelerationSet : 1;
        uint16_t           m_Consumed : 1;
        uint16_t           m_Source : 3;
        uint16_t : 1;
    };

    // Logical game dimensions and current physical window dimensions in pixels.
    // Zero physical dimensions retain the last complete size for position conversion,
    // or use the logical dimensions before the first positive size is available.
    struct WindowMetrics
    {
        uint32_t m_LogicalWidth;
        uint32_t m_LogicalHeight;
        uint32_t m_PhysicalWidth;
        uint32_t m_PhysicalHeight;
    };

    // A click supplies a position for just one button and the movement action.
    struct MouseClick
    {
        enum Phase
        {
            NONE,
            PRESS,
            RELEASE
        };

        Phase              m_Phase;
        dmHID::MouseButton m_Button;
        int32_t            m_X;
        int32_t            m_Y;
    };

    // Keyboard and text packets are binding-owned copies, null when unavailable.
    // The provider may supply one click without changing the physical mouse packet.
    struct BindingPackets
    {
        dmHID::KeyboardPacket* m_Keyboard;
        dmHID::TextPacket*     m_Text;
        MouseClick             m_Click;
    };

    // Apply may augment the packets before resolving actions. If it returns
    // true, OnApplied runs once after the actions have been collected.
    struct InputProvider
    {
        void* m_UserData;
        bool  (*m_Apply)(void* user_data, HBinding binding, BindingPackets& packets);
        void  (*m_OnApplied)(void* user_data, HBinding binding);
    };

    // The owner installs the provider while it has queued input and clears it
    // with null when the queue drains or the owner is destroyed.
    void SetPendingInput(HContext context, const InputProvider* provider);
    bool HasPendingInput(HContext context);

    // Borrowed until the next binding update or context destruction.
    const InputAction* GetInputAction(const ActionIterator* iterator);
    // Focused dispatch marks consumption without changing the observed input values.
    void ConsumeAction(const ActionIterator* iterator);

    struct NewContextParams
    {
        dmHID::HContext m_HidContext;
        float m_RepeatDelay;
        float m_RepeatInterval;
        float m_GamepadDeadZone;
    };

    HContext NewContext(const NewContextParams& params);
    void     DeleteContext(HContext context);
    void     Update(HContext context);
    void     SetRepeat(HContext context, float delay, float interval);
    // Remember complete physical dimensions for position conversion, including resizes
    // between binding updates. A zero dimension leaves the previous conversion size intact.
    void SetWindowSize(HContext context, uint32_t width, uint32_t height);

    HBinding NewBinding(HContext context);
    void SetBinding(HBinding binding, dmInputDDF::InputBinding* ddf);
    void DeleteBinding(HBinding binding);

    // Test the active binding for a literal or marked text trigger.
    bool HasTextTrigger(HBinding binding, dmInputDDF::Text input);

    void RegisterGamepads(HContext context, const dmInputDDF::GamepadMapsRuntime* ddf);

    void UpdateBinding(HBinding binding, float dt);
    // Resolve and store the delivery batch, converting positions using the borrowed
    // window metrics. Null preserves raw HID coordinates, as in the two-argument overload.
    void UpdateBinding(HBinding binding, float dt, const WindowMetrics* window_metrics);

    // Action id 0 refers to pointer movement. Accelerometer samples are delivered by ForEachActive.
    const Action* GetAction(HBinding binding, dmhash_t action_id);
    float GetValue(HBinding binding, dmhash_t action_id);
    bool Pressed(HBinding binding, dmhash_t action_id);
    bool Released(HBinding binding, dmhash_t action_id);
    bool Repeated(HBinding binding, dmhash_t action_id);
    float GetValue(HGamepadBinding binding, dmhash_t action_id);
    bool Pressed(HGamepadBinding binding, dmhash_t action_id);
    bool Released(HGamepadBinding binding, dmhash_t action_id);
    bool Repeated(HGamepadBinding binding, dmhash_t action_id);

    typedef void (*ActionCallback)(dmhash_t action_id, Action* action, void* user_data);

    // Text actions are delivered last. Pointer movement and accelerometer samples
    // are separate callbacks, both with action id 0.
    void ForEachActive(HBinding binding, ActionCallback callback, void* user_data);

    // Last known hash of the mapping-aware device name, or zero when unavailable.
    dmhash_t GetGamepadNameHash(HBinding binding, uint32_t gamepad_index);

    bool GamepadConnectivityCallback(uint32_t gamepad_index, bool connected, void* context);
}

#endif // DM_INPUT_H
