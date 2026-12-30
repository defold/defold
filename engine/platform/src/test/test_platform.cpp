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

#include <stdint.h>
#define JC_TEST_IMPLEMENTATION
#include <jc_test/jc_test.h>

#include <dlib/array.h>
#include <dlib/log.h>
#include "../window.hpp"
#include "../platform_app.h"

#if defined(ANDROID)
#include "../platform_window_android.h"
#endif

#if defined(DM_PLATFORM_IOS)
#include "../platform_window_ios.h"
#endif

#define APP_TITLE "PlatformTest"
#define WIDTH 8u
#define HEIGHT 4u

TEST(dmPlatform, WindowCreateParamsInitialize)
{
    WindowCreateParams params;
    WindowCreateParamsInitialize(&params);
    ASSERT_TRUE(params.m_FocusOnShow);
}

// A short click must reach HID even when the button is already up. Held buttons release immediately (#14088).
TEST(dmPlatform, MouseClickBetweenUpdates)
{
    dmPlatform::WindowPressedInput input = {};
    dmPlatform::RecordMouseButton(input, 0, true);
    dmPlatform::RecordMouseButton(input, 0, true);
    dmPlatform::RecordMouseButton(input, 0, false);
    dmPlatform::RecordMouseButton(input, 0, false);
    dmPlatform::RecordMouseButton(input, 1, true);
    ASSERT_TRUE(dmPlatform::SampleMouseButton(input, 0, false, input.m_Buttons[0]));
    ASSERT_TRUE(dmPlatform::SampleMouseButton(input, 1, false, input.m_Buttons[1]));
    ASSERT_FALSE(dmPlatform::SampleMouseButton(input, 0, true, input.m_Buttons[0]));
    ASSERT_TRUE(dmPlatform::SampleMouseButton(input, 1, true, input.m_Buttons[1]));
    dmPlatform::RecordMouseButton(input, 1, false);
    ASSERT_FALSE(dmPlatform::SampleMouseButton(input, 1, true, input.m_Buttons[1]));
    ASSERT_FALSE(dmPlatform::SampleMouseButton(input, 0, false, input.m_Buttons[0]));
}

// A release followed by another press must interrupt a hold even if both arrive between updates (#5044).
TEST(dmPlatform, MouseRepressBetweenUpdates)
{
    dmPlatform::WindowPressedInput input = {};
    dmPlatform::RecordMouseButton(input, 0, true);
    ASSERT_TRUE(dmPlatform::SampleMouseButton(input, 0, false, input.m_Buttons[0]));
    dmPlatform::RecordMouseButton(input, 0, false);
    dmPlatform::RecordMouseButton(input, 0, true);
    ASSERT_FALSE(dmPlatform::SampleMouseButton(input, 0, true, input.m_Buttons[0]));
    ASSERT_TRUE(dmPlatform::SampleMouseButton(input, 0, false, input.m_Buttons[0]));
    dmPlatform::RecordMouseButton(input, 0, false);
    ASSERT_FALSE(dmPlatform::SampleMouseButton(input, 0, true, input.m_Buttons[0]));
}

// Multiple clicks before one update produce one press, then follow the actual button state.
TEST(dmPlatform, MouseClicksBetweenUpdatesCoalesce)
{
    for (int held = 0; held <= 1; ++held)
    {
        dmPlatform::WindowPressedInput input = {};
        dmPlatform::RecordMouseButton(input, 7, true);
        dmPlatform::RecordMouseButton(input, 7, false);
        dmPlatform::RecordMouseButton(input, 7, true);
        if (!held)
        {
            dmPlatform::RecordMouseButton(input, 7, false);
        }

        ASSERT_TRUE(dmPlatform::SampleMouseButton(input, 7, false, input.m_Buttons[7]));
        ASSERT_EQ(held != 0, dmPlatform::SampleMouseButton(input, 7, true, input.m_Buttons[7]));
        ASSERT_EQ(held != 0, dmPlatform::SampleMouseButton(input, 7, held, input.m_Buttons[7]));
    }
}

class dmPlatformTest : public jc_test_base_class
{
protected:
    struct ResizeData
    {
        uint32_t m_Width;
        uint32_t m_Height;
    };

    HWindow m_Window;
    ResizeData          m_ResizeData;

    static void OnWindowResize(void* user_data, uint32_t width, uint32_t height)
    {
        ResizeData* data = (ResizeData*)user_data;
        data->m_Width = width;
        data->m_Height = height;
    }

    void SetUp() override
    {
        m_Window = WindowNew();

        m_ResizeData.m_Width = 0;
        m_ResizeData.m_Height = 0;

        WindowCreateParams params;
        WindowCreateParamsInitialize(&params);
        params.m_ResizeCallback = OnWindowResize;
        params.m_ResizeCallbackUserData = &m_ResizeData;
        params.m_Title = APP_TITLE;
        params.m_Width = WIDTH;
        params.m_Height = HEIGHT;
        params.m_Fullscreen = false;
        params.m_PrintDeviceInfo = false;
        params.m_ContextAlphabits = 8;

        WindowOpen(m_Window, &params);
    }

    void TearDown() override
    {
        WindowDelete(m_Window);
    }
};

TEST_F(dmPlatformTest, DoubleOpenWindow)
{
    WindowCreateParams params;
    WindowCreateParamsInitialize(&params);
    params.m_Title = APP_TITLE;
    params.m_Width = WIDTH;
    params.m_Height = HEIGHT;
    params.m_Fullscreen = false;
    params.m_PrintDeviceInfo = false;
    params.m_ContextAlphabits = 8;

    ASSERT_EQ(WINDOW_RESULT_WINDOW_ALREADY_OPENED, WindowOpen(m_Window, &params));
}

TEST_F(dmPlatformTest, CloseWindow)
{
    WindowClose(m_Window);
    WindowClose(m_Window);
}

TEST_F(dmPlatformTest, CloseOpenWindow)
{
    WindowClose(m_Window);
    WindowCreateParams params;
    WindowCreateParamsInitialize(&params);
    params.m_Title = APP_TITLE;
    params.m_Width = WIDTH;
    params.m_Height = HEIGHT;
    params.m_Fullscreen = false;
    params.m_PrintDeviceInfo = true;
    params.m_ContextAlphabits = 8;
    dmLogSetLevel(LOG_SEVERITY_INFO);

    ASSERT_EQ(WINDOW_RESULT_OK, WindowOpen(m_Window, &params));
    dmLogSetLevel(LOG_SEVERITY_WARNING);
}

TEST_F(dmPlatformTest, TestWindowState)
{
    ASSERT_TRUE(WindowGetStateParam(m_Window, WINDOW_STATE_OPENED) ? true : false);
    WindowClose(m_Window);
    ASSERT_FALSE(WindowGetStateParam(m_Window, WINDOW_STATE_OPENED));
}

TEST_F(dmPlatformTest, TestWindowSize)
{
    uint32_t width = WIDTH * 2;
    uint32_t height = HEIGHT * 2;
    WindowSetSize(m_Window, width, height);
    ASSERT_EQ(width, WindowGetWidth(m_Window));
    ASSERT_EQ(height, WindowGetHeight(m_Window));
    ASSERT_EQ(width, m_ResizeData.m_Width);
    ASSERT_EQ(height, m_ResizeData.m_Height);
}

// Verifies both window APIs report the reference density when the backend has no density query.
TEST_F(dmPlatformTest, DisplayDensityFallback)
{
    ASSERT_EQ(96.0f, dmPlatform::GetDisplayDensity(m_Window));
    ASSERT_EQ(96.0f, WindowGetDisplayDensity(m_Window));
}

// Client metrics work through the platform API even when a backend relies on the width/height fallback.
TEST_F(dmPlatformTest, WindowClientMetrics)
{
    uint32_t width = 0;
    uint32_t height = 0;
    ASSERT_TRUE(dmPlatform::GetWindowClientSize(m_Window, &width, &height));
    ASSERT_EQ(WIDTH, width);
    ASSERT_EQ(HEIGHT, height);
    WindowSetSize(m_Window, WIDTH * 2, HEIGHT * 2);
    ASSERT_TRUE(dmPlatform::GetWindowClientSize(m_Window, &width, &height));
    ASSERT_EQ(WIDTH * 2, width);
    ASSERT_EQ(HEIGHT * 2, height);
    WindowClose(m_Window);
    ASSERT_FALSE(dmPlatform::GetWindowClientSize(m_Window, &width, &height));
}

// Backends without native windows return an empty identity through the same platform API.
TEST_F(dmPlatformTest, NativeWindowUnavailable)
{
    dmPlatform::NativeWindowId identity = dmPlatform::GetNativeWindowId(m_Window);
    ASSERT_EQ(dmPlatform::NATIVE_WINDOW_TYPE_NONE, identity.m_Type);
    ASSERT_EQ(0U, identity.m_Id);
    WindowClose(m_Window);
    identity = dmPlatform::GetNativeWindowId(m_Window);
    ASSERT_EQ(dmPlatform::NATIVE_WINDOW_TYPE_NONE, identity.m_Type);
    ASSERT_EQ(0U, identity.m_Id);
    identity = dmPlatform::GetNativeWindowId(0);
    ASSERT_EQ(dmPlatform::NATIVE_WINDOW_TYPE_NONE, identity.m_Type);
    ASSERT_EQ(0U, identity.m_Id);
}

// Reporting dimensions does not imply resize support; closed windows never support resizing.
TEST_F(dmPlatformTest, WindowResizeSupport)
{
#if defined(DM_PLATFORM_VENDOR)
    const bool resize_supported = false;
#else
    const bool resize_supported = true;
#endif
    ASSERT_EQ(resize_supported, dmPlatform::IsWindowResizeSupported(m_Window));
    WindowClose(m_Window);
    ASSERT_FALSE(dmPlatform::IsWindowResizeSupported(m_Window));
}

// Verifies unsupported backends clear both cached and native areas rather than inferring safe-area strips.
TEST_F(dmPlatformTest, ReservedAreasUnsupported)
{
    WindowReservedArea sentinel = {};
    const WindowReservedArea* areas = &sentinel;
    ASSERT_EQ(0u, WindowGetReservedAreas(m_Window, &areas));
    ASSERT_EQ((const WindowReservedArea*)0, areas);

    dmArray<WindowReservedArea> native_areas;
    native_areas.SetCapacity(1);
    native_areas.Push(sentinel);
    dmPlatform::GetReservedAreas(m_Window, native_areas);
    ASSERT_TRUE(native_areas.Empty());
}

// Verifies native rectangles are clipped, rounded outward, and converted to bottom-left window pixels.
TEST(dmPlatform, ReservedAreaCoordinates)
{
    struct Case
    {
        double m_Left, m_Top, m_Right, m_Bottom;
        WindowReservedArea m_Expected;
    } cases[] = {
        {10, 20, 30, 40, {20, 180, 40, 60}},
        {10.25, 20.25, 30.25, 40.25, {20, 179, 41, 61}},
        {-10, -20, 30, 40, {0, 180, 60, 120}},
        {90, 80, 120, 120, {180, 0, 20, 60}},
        {-10, -20, 120, 120, {0, 0, 200, 300}},
    };
    for (uint32_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i)
    {
        WindowReservedArea area;
        ASSERT_TRUE(dmPlatform::ConvertReservedArea(cases[i].m_Left, cases[i].m_Top, cases[i].m_Right, cases[i].m_Bottom,
                                                    100, 100, 200, 300, &area));
        ASSERT_EQ(cases[i].m_Expected.m_X, area.m_X);
        ASSERT_EQ(cases[i].m_Expected.m_Y, area.m_Y);
        ASSERT_EQ(cases[i].m_Expected.m_Width, area.m_Width);
        ASSERT_EQ(cases[i].m_Expected.m_Height, area.m_Height);
    }
}

// Verifies floating-point roundoff cannot extend a clipped rectangle beyond the window.
TEST(dmPlatform, ReservedAreaRoundedWindowBounds)
{
    WindowReservedArea area;
    ASSERT_TRUE(dmPlatform::ConvertReservedArea(0, 0, 123.4, 123.4, 123.4, 123.4, 31, 31, &area));
    ASSERT_EQ(0, area.m_X);
    ASSERT_EQ(0, area.m_Y);
    ASSERT_EQ(31u, area.m_Width);
    ASSERT_EQ(31u, area.m_Height);
}

// Verifies empty, offscreen, and unavailable geometry cannot create edge occlusions or divide by zero.
TEST(dmPlatform, ReservedAreaEmptyBounds)
{
    WindowReservedArea area;
    ASSERT_FALSE(dmPlatform::ConvertReservedArea(-10, 0, 0, 10, 100, 100, 200, 300, &area));
    ASSERT_FALSE(dmPlatform::ConvertReservedArea(100, 0, 110, 10, 100, 100, 200, 300, &area));
    ASSERT_FALSE(dmPlatform::ConvertReservedArea(0, 100, 10, 110, 100, 100, 200, 300, &area));
    ASSERT_FALSE(dmPlatform::ConvertReservedArea(10, 20, 10, 30, 100, 100, 200, 300, &area));
    ASSERT_FALSE(dmPlatform::ConvertReservedArea(0, 0, 10, 10, 0, 100, 200, 300, &area));
    ASSERT_FALSE(dmPlatform::ConvertReservedArea(0, 0, 10, 10, 100, 0, 200, 300, &area));
    ASSERT_FALSE(dmPlatform::ConvertReservedArea(0, 0, 10, 10, 100, 100, 0, 300, &area));
    ASSERT_FALSE(dmPlatform::ConvertReservedArea(0, 0, 10, 10, 100, 100, 200, 0, &area));
}

#if defined(ANDROID)

namespace
{
    template <typename T>
    static void ReferenceAndroidSymbol(T symbol)
    {
        volatile T referenced_symbol = symbol;
        (void) referenced_symbol;
    }
}

// Verifies the null backend provides the Android interface without linking the real window backend.
TEST(AndroidPlatform, LinkPlatformWindowAndroidSymbols)
{
    ReferenceAndroidSymbol(&dmPlatform::AndroidVerifySurface);
    ReferenceAndroidSymbol(&dmPlatform::AndroidBeginFrame);
    ReferenceAndroidSymbol(&dmPlatform::AndroidEndFrame);
    ReferenceAndroidSymbol(&dmPlatform::GetAndroidEGLContext);
    ReferenceAndroidSymbol(&dmPlatform::GetAndroidEGLSurface);
    ReferenceAndroidSymbol(&dmPlatform::GetAndroidJavaVM);
    ReferenceAndroidSymbol(&dmPlatform::GetAndroidActivity);
    ReferenceAndroidSymbol(&dmPlatform::GetAndroidApp);
    ReferenceAndroidSymbol(&dmPlatform::AcquireAndroidWindow);
    ReferenceAndroidSymbol(&dmPlatform::WaitForAndroidWindow);
    ReferenceAndroidSymbol(&dmPlatform::IsAndroidWindowCurrent);
    ReferenceAndroidSymbol(&dmPlatform::ReleaseAndroidWindow);
    ReferenceAndroidSymbol(&dmPlatform::GetSafeAreaAndroid);
    ReferenceAndroidSymbol(&dmPlatform::SetAndroidInputMethod);
    ReferenceAndroidSymbol(&dmPlatform::SetAndroidFullscreenParameters);
    ReferenceAndroidSymbol(&dmPlatform::SetAndroidJoystickLayoutLegacy);
    ReferenceAndroidSymbol(&dmPlatform::InitializeAndroidJoystickAxes);
    SKIP();
}
#endif

// Verifies the density arithmetic the backends share, including a display whose framebuffer is
// larger than its screen coordinates. Guards against a backend computing the density from screen
// coordinates, which reports half the density on a 2x display and halves the scale derived from it.
TEST(dmPlatform, CalculateDisplayDensity)
{
    // A 1920 pixel wide framebuffer on a 344 mm wide panel is about 142 dpi.
    ASSERT_NEAR(141.8f, dmPlatform::CalculateDisplayDensity(344, 1920.0f), 0.1f);

    // The same panel driven by a 2x framebuffer is twice as dense, which is the Retina case.
    ASSERT_NEAR(283.6f, dmPlatform::CalculateDisplayDensity(344, 1920.0f * 2.0f), 0.1f);

    // A driver that reports no physical size, or no pixels, falls back to the CSS reference density.
    ASSERT_NEAR(96.0f, dmPlatform::CalculateDisplayDensity(0, 1920.0f), 0.01f);
    ASSERT_NEAR(96.0f, dmPlatform::CalculateDisplayDensity(344, 0.0f), 0.01f);
}

#if defined(DM_PLATFORM_IOS)
// Verifies home indicator configuration links and runs with platform_null, guarding against headless iOS link failures.
TEST(iOSPlatform, NullPlatformHomeIndicatorMode)
{
    dmPlatform::SetiOSHomeIndicatorMode("deferred");
    dmPlatform::SetiOSHomeIndicatorMode("system");
    dmPlatform::SetiOSHomeIndicatorMode("auto_hide");
}

// Verifies frame rate configuration links and runs with platform_null, guarding against headless iOS link failures.
TEST(iOSPlatform, NullPlatformFrameRate)
{
    dmPlatform::SetiOSFrameRate(false, 0);
    dmPlatform::SetiOSFrameRate(true, 0);
    dmPlatform::SetiOSFrameRate(true, 90);
}

// Verifies platform_null provides the iOS delegate registration functions used by
// dmExtension::RegisteriOSUI*Delegate, guarding against headless iOS link failures.
TEST(iOSPlatform, NullPlatformDelegateRegistration)
{
    dmPlatform::RegisteriOSApplicationDelegate(0);
    dmPlatform::UnregisteriOSApplicationDelegate(0);
    dmPlatform::RegisteriOSSceneDelegate(0);
    dmPlatform::UnregisteriOSSceneDelegate(0);
}
#endif

int main(int argc, char **argv)
{
    jc_test_init(&argc, argv);
    return jc_test_run_all();
}
