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

#include <dmsdk/hid/hid.h>

// Extensions must be able to read a virtual keyboard using only the public HID header.
bool TestReadVirtualKeyboard(dmHID::HContext context, dmHID::Key key)
{
    dmHID::HKeyboard keyboard = dmHID::GetVirtualKeyboard(context, 0);
    dmHID::KeyboardPacket packet;
    return dmHID::GetKeyboardPacket(keyboard, &packet) && dmHID::GetKey(&packet, key);
}
