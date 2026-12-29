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

#ifndef GDC_MAPPING_H
#define GDC_MAPPING_H

#include <stdio.h>
#include <hid/hid.h>
#include <input/input_ddf.h>

struct Trigger
{
    dmInputDDF::GamepadType m_Type;
    uint32_t                m_Index;
    bool                    m_Modifiers[dmInputDDF::MAX_GAMEPAD_MODIFIER_COUNT];
    uint32_t                m_HatMask;
    bool                    m_Skip;
};

struct Driver
{
    const char* m_Guid;
    const char* m_Device;
    const char* m_Platform;
    bool        m_XInput;
    float       m_DeadZone;
    Trigger     m_Triggers[dmInputDDF::MAX_GAMEPAD_COUNT];
};

enum CalibrationSample
{
    SAMPLE_READY,
    SAMPLE_LOST,
    SAMPLE_DISCONNECTED
};

void              InvalidateCalibration(dmHID::HGamepad gamepad, void* userdata);
CalibrationSample AcceptSample(bool connected, const dmHID::GamepadPacket& sample, dmHID::GamepadPacket* packet);
CalibrationSample ReadSample(dmHID::HContext context, dmHID::HGamepad& gamepad, dmHID::GamepadPacket* packet);
bool              FinishRecording(Driver* driver, bool xinput, const char* guid, const char* device);
bool              IsTriggerID(uint32_t trigger_id);
void              RecordAxis(Driver* driver, uint32_t trigger_id, uint32_t index, float rest, float delta);
void              DumpSDLEntry(FILE* out, const Driver* driver);

#endif
