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

#define JC_TEST_IMPLEMENTATION
#include <jc_test/jc_test.h>
#include <dmsdk/platform/window.h>

// A standalone platform client can open a Wayland window when Xlib is unavailable.
TEST(LinuxWindowClient, WaylandWithoutXlib)
{
    HWindow window = WindowNew();
    ASSERT_NE((HWindow)0, window);
    WindowCreateParams params;
    WindowCreateParamsInitialize(&params);
    params.m_GraphicsApi = WINDOW_GRAPHICS_API_VULKAN;
    params.m_Hidden = true;
    ASSERT_EQ(WINDOW_RESULT_OK, WindowOpen(window, &params));
    EXPECT_TRUE(WindowGetStateParam(window, WINDOW_STATE_OPENED));
    EXPECT_GT(WindowGetWidth(window), 0u);
    EXPECT_GT(WindowGetHeight(window), 0u);
    WindowClose(window);
    WindowDelete(window);
}

int main(int argc, char** argv)
{
    jc_test_init(&argc, argv);
    return jc_test_run_all();
}
