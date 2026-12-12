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

#ifndef DM_SCRIPT_RECORDER_EVENTS_H
#define DM_SCRIPT_RECORDER_EVENTS_H

namespace dmRecorder
{
    // Lua event values are shared by the independently linked recorder modules.
    enum RecordEvent
    {
        EVENT_STARTED          = 1,
        EVENT_STOPPED          = 2,
        EVENT_ERROR            = 3,
        EVENT_SCREENSHOT_READY = 4,
        EVENT_SCREENSHOT_SAVED = EVENT_SCREENSHOT_READY
    };
}

#endif
