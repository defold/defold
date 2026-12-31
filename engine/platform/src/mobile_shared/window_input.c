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

#include "window_mobile_private.h"

NativeInput dmNativeInput;

void dmNativeClearInput(void)
{
    memset(&dmNativeInput, 0, sizeof(dmNativeInput));
    dmNativeResetTouches(dmNativeInput.Touch);
}

void dmNativeInputKey(int key, int action)
{
    if ((unsigned)key < sizeof(dmNativeInput.keys) && (action == NATIVE_PRESS || action == NATIVE_RELEASE))
    {
        dmNativeInput.keys[key] = (uint8_t)action;
    }
}

int dmNativeGetKey(int key)
{
    return dmNativeWin.opened && (unsigned)key < sizeof(dmNativeInput.keys) && dmNativeInput.keys[key];
}

void dmNativeInputMouseClick(int button, int action)
{
    if ((unsigned)button > NATIVE_MOUSE_BUTTON_LAST)
    {
        return;
    }

    unsigned mask = 1u << button;
    if (action == NATIVE_PRESS && !(dmNativeInput.heldButtons & mask))
    {
        // Keep a press visible until polled, even if the tap ends in this frame.
        dmNativeInput.pendingPresses |= mask;
        dmNativeInput.heldButtons |= mask;
        if (button == NATIVE_MOUSE_BUTTON_LEFT)
        {
            dmNativeInput.MouseLeftButtonFromTouch = dmNativeInput.MousePositionFromTouch;
        }
    }
    else if (action == NATIVE_RELEASE)
    {
        dmNativeInput.heldButtons &= ~mask;
    }
}

void dmNativeCancelMouseTouch(void)
{
    // Mobile cancellation ends the entire gesture, even when a different finger was cancelled.
    if (dmNativeInput.MouseEmulationTouch)
    {
        dmNativeInput.MouseEmulationTouch = 0;
        dmNativeInput.pendingPresses &= ~(1u << NATIVE_MOUSE_BUTTON_LEFT);
        dmNativeInputMouseClick(NATIVE_MOUSE_BUTTON_LEFT, NATIVE_RELEASE);
    }
}

int dmNativeGetMouseButton(int button)
{
    if (!dmNativeWin.opened || (unsigned)button > NATIVE_MOUSE_BUTTON_LAST)
    {
        return 0;
    }

    unsigned mask = 1u << button;
    unsigned pressed = dmNativeInput.heldButtons | dmNativeInput.pendingPresses;
    dmNativeInput.pendingPresses &= ~mask;
    return (pressed & mask) != 0;
}

void dmNativeInputChar(int character, int action)
{
    // Text callbacks receive Unicode scalars, excluding C0, DEL and C1 controls.
    if (character < 0x20 || (character >= 0x7f && character < 0xa0) ||
        (character >= 0xd800 && character <= 0xdfff) || character > 0x10ffff)
    {
        return;
    }

    MobileInputCallbacks* callbacks = dmNativeWin.inputCallbacks;
    if (action == NATIVE_PRESS && callbacks && callbacks->m_CharCallback)
    {
        callbacks->m_CharCallback(callbacks->m_CharUserData, character);
    }
}

void dmNativeSetMarkedText(char* text)
{
    MobileInputCallbacks* callbacks = dmNativeWin.inputCallbacks;
    if (callbacks && callbacks->m_MarkedCallback)
    {
        callbacks->m_MarkedCallback(callbacks->m_MarkedUserData, text);
    }
}
