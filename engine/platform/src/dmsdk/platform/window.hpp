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

#ifndef DMSDK_PLATFORM_WINDOW_HPP
#define DMSDK_PLATFORM_WINDOW_HPP

#include <dmsdk/platform/window.h>

namespace dmPlatform
{
    using ::HWindow;
    using ::WindowCreateParams;
    using ::WindowCreateParamsInitialize;
    using ::WindowResult;
    using ::WindowState;
    using ::WindowsGraphicsApi;

    HWindow      NewWindow();
    // Release the handle and any native window it still owns.
    void         DeleteWindow(HWindow window);
    WindowResult OpenWindow(HWindow window, const WindowCreateParams& params);
    // Close the native window. The handle can be opened again.
    void         CloseWindow(HWindow window);
    void         ShowWindow(HWindow window);
    void         IconifyWindow(HWindow window);
    void         PollEvents(HWindow window);

    uint32_t     GetWindowWidth(HWindow window);
    uint32_t     GetWindowHeight(HWindow window);
    uint32_t     GetWindowStateParam(HWindow window, WindowState state);
    float        GetDisplayScaleFactor(HWindow window);
    // Logical density in dots per inch. Defaults to 96 when the backend cannot report one.
    float        GetDisplayDensity(HWindow window);
    void         SetWindowSize(HWindow window, uint32_t width, uint32_t height);
}

#endif // DMSDK_PLATFORM_WINDOW_HPP
