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

#ifndef DM_TEST_WINDOW_PLACEMENT_NATIVE_H
#define DM_TEST_WINDOW_PLACEMENT_NATIVE_H

#include "../window.hpp"

namespace dmWindowTest
{
    const char* Backend();
    WindowsGraphicsApi GraphicsApi();
    void               CheckNativeWindowId(HWindow window, dmPlatform::NativeWindowId identity);
    void               Position(HWindow window, int* x, int* y);
    void               ClientSize(HWindow window, int* width, int* height);
    void               DrawableSize(HWindow window, int* width, int* height);
#if defined(_WIN32) || defined(__MACH__)
    void        SendFocusEvent(HWindow window, bool focused);
#endif
#if defined(__MACH__)
    void        ExitFullscreenOnDisplay(HWindow window, int display);
#endif
    int         MonitorCount();
    void        WorkArea(int index, int* x, int* y, int* width, int* height);
}
#endif
