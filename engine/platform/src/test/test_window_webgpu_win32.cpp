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

#include <jc_test/jc_test.h>
#include "../platform_window_win32.h"

// Dawn needs a live HWND and its HINSTANCE to create a WebGPU surface without a WGL context.
TEST(Win32Desktop, WebGPUOpensWindow)
{
    HWindow window = dmPlatform::NewWindow();
    ASSERT_NE((HWindow)0, window);
    WindowCreateParams params;
    WindowCreateParamsInitialize(&params);
    params.m_GraphicsApi = WINDOW_GRAPHICS_API_WEBGPU;
    params.m_Hidden = true;
    ASSERT_EQ(WINDOW_RESULT_OK, dmPlatform::OpenWindow(window, params));

    HWND hwnd = dmPlatform::GetWindowsHWND(window);
    EXPECT_TRUE(IsWindow(hwnd));
    EXPECT_EQ(GetModuleHandleW(0), (HINSTANCE)GetWindowLongPtrW(hwnd, GWLP_HINSTANCE));
    EXPECT_EQ((HGLRC)0, dmPlatform::GetWindowsHGLRC(window));

    dmPlatform::CloseWindow(window);
    EXPECT_FALSE(IsWindow(hwnd));
    EXPECT_EQ((HWND)0, dmPlatform::GetWindowsHWND(window));
    dmPlatform::DeleteWindow(window);
}
