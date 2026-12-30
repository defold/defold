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

#ifndef DM_PLATFORM_WINDOW_ANDROID_H
#define DM_PLATFORM_WINDOW_ANDROID_H

#include "window.hpp"

#include <EGL/egl.h>
#include <GLES/gl.h>
#include <android/native_window.h>
#include <android_native_app_glue.h>

namespace dmPlatform
{
    int32_t        AndroidVerifySurface(HWindow window);
    void           AndroidBeginFrame(HWindow window);
    void           AndroidEndFrame(HWindow window);
    EGLContext     GetAndroidEGLContext();
    EGLSurface     GetAndroidEGLSurface();
    JavaVM*        GetAndroidJavaVM();
    jobject        GetAndroidActivity();
    android_app*   GetAndroidApp();
    ANativeWindow* AcquireAndroidWindow();
    ANativeWindow* WaitForAndroidWindow();
    bool           IsAndroidWindowCurrent(ANativeWindow* window);
    void           ReleaseAndroidWindow(ANativeWindow* window);
    bool           GetSafeAreaAndroid(HWindow window, WindowSafeArea* out);
    void           SetAndroidInputMethod(bool use_hidden_inputfield);
    void           SetAndroidFullscreenParameters(bool immersive_mode, bool display_cutout);

    struct AndroidJoystickInput
    {
        float*   m_Axes;
        uint8_t* m_Buttons;
        // Buffer capacities on entry, number of values written on success.
        uint32_t m_AxisCount;
        uint32_t m_ButtonCount;
        uint8_t  m_Hat;
    };

    enum AndroidJoystickResult
    {
        ANDROID_JOYSTICK_INPUT,
        ANDROID_JOYSTICK_DISCONNECTED,
        ANDROID_JOYSTICK_DISCONNECT_PENDING,
    };

    AndroidJoystickResult ReadAndroidJoystick(uint32_t joystick_index, bool legacy, AndroidJoystickInput* input);
    // Returns true if a replacement connected and its first sample can be read.
    bool HandleAndroidJoystickDisconnect(uint32_t joystick_index, bool connected, bool connect_pending);
    // Select the legacy Defold input layout or the SDL Android database layout for a connected joystick.
    void           SetAndroidJoystickLayoutLegacy(uint32_t joystick_index, bool legacy);
    // Set initial axes from normalized mapping values, unless a motion event has already supplied them.
    void           InitializeAndroidJoystickAxes(uint32_t joystick_index, const float* axes, uint32_t num_axes);
}

#endif // DM_PLATFORM_WINDOW_ANDROID_H
