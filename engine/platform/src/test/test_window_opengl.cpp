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
#include <dlib/thread.h>
#include "../window.hpp"

#if defined(_WIN32)
#include <Windows.h>
#else
#include <dlfcn.h>
#endif

struct ContextHandoff
{
    HWindow m_Window;
    void*   m_Acquired;
};

static void AcquireOnWorker(void* data)
{
    ContextHandoff* handoff = (ContextHandoff*)data;
    handoff->m_Acquired = dmPlatform::AcquireAuxContext(handoff->m_Window);
    if (handoff->m_Acquired)
    {
        dmPlatform::UnacquireAuxContext(handoff->m_Window, handoff->m_Acquired);
    }
}

#if defined(_WIN32) || defined(__MACH__)
// An extension must still be able to use its own context after the last Defold ES window closes.
TEST(WindowOpenGL, ExternalANGLEContextSurvivesClose)
{
    WindowCreateParams params;
    WindowCreateParamsInitialize(&params);
    params.m_GraphicsApi = WINDOW_GRAPHICS_API_OPENGLES;
    params.m_Hidden = true;
    HWindow window = WindowNew();
    if (WindowOpen(window, &params) != WINDOW_RESULT_OK)
    {
        WindowDelete(window);
        SKIP();
    }

#if defined(_WIN32)
    HMODULE library = LoadLibraryW(L"libEGL.dll");
#define TEST_EGL_SYMBOL(name) ::GetProcAddress(library, name)
#define TEST_EGL_CALL WINAPI
#else
    void* library = dlopen("libEGL.dylib", RTLD_LAZY | RTLD_LOCAL);
#define TEST_EGL_SYMBOL(name) dlsym(library, name)
#define TEST_EGL_CALL
#endif
    ASSERT_TRUE(library);
    void* (TEST_EGL_CALL*get_display)(void*) = (decltype(get_display))TEST_EGL_SYMBOL("eglGetDisplay");
    unsigned(TEST_EGL_CALL * initialize)(void*, int*, int*) = (decltype(initialize))TEST_EGL_SYMBOL("eglInitialize");
    unsigned(TEST_EGL_CALL * choose_config)(void*, const int*, void**, int, int*) = (decltype(choose_config))TEST_EGL_SYMBOL("eglChooseConfig");
    void* (TEST_EGL_CALL*create_context)(void*, void*, void*, const int*) = (decltype(create_context))TEST_EGL_SYMBOL("eglCreateContext");
    unsigned(TEST_EGL_CALL * destroy_context)(void*, void*) = (decltype(destroy_context))TEST_EGL_SYMBOL("eglDestroyContext");
    unsigned(TEST_EGL_CALL * terminate)(void*) = (decltype(terminate))TEST_EGL_SYMBOL("eglTerminate");
#undef TEST_EGL_SYMBOL
#undef TEST_EGL_CALL
    ASSERT_TRUE(get_display && initialize && choose_config && create_context && destroy_context && terminate);
    enum
    {
        EGL_NONE = 0x3038, EGL_RENDERABLE_TYPE = 0x3040, EGL_OPENGL_ES2_BIT = 4, EGL_CONTEXT_CLIENT_VERSION = 0x3098
    };
    void* display = get_display(0);
    ASSERT_TRUE(initialize(display, 0, 0));
    const int format[] = { EGL_RENDERABLE_TYPE, EGL_OPENGL_ES2_BIT, EGL_NONE };
    void* config = 0;
    int count = 0;
    ASSERT_TRUE(choose_config(display, format, &config, 1, &count));
    ASSERT_EQ(1, count);
    const int version[] = { EGL_CONTEXT_CLIENT_VERSION, 2, EGL_NONE };
    void* external = create_context(display, config, 0, version);
    ASSERT_TRUE(external);

    WindowClose(window);
    EXPECT_TRUE(destroy_context(display, external));
    EXPECT_TRUE(terminate(display));
    // The extension can also shut down the display between two Defold windows.
    EXPECT_EQ(WINDOW_RESULT_OK, WindowOpen(window, &params));
    WindowDelete(window);
#if defined(_WIN32)
    FreeLibrary(library);
#else
    dlclose(library);
#endif
}

#endif

static void CheckContextHandoff(HWindow first, HWindow second, WindowCreateParams params, WindowsGraphicsApi first_api, WindowsGraphicsApi second_api)
{
    params.m_GraphicsApi = first_api;
    ASSERT_EQ(WINDOW_RESULT_OK, dmPlatform::OpenWindow(first, params));
    void* first_aux = dmPlatform::AcquireAuxContext(first);
    ASSERT_TRUE(first_aux);
    params.m_GraphicsApi = second_api;
    ASSERT_EQ(WINDOW_RESULT_OK, dmPlatform::OpenWindow(second, params));

    ContextHandoff handoff = { first, 0 };
    dmThread::Join(dmThread::New(AcquireOnWorker, 0x80000, &handoff, "gl-handoff"));
    ASSERT_EQ(first_aux, handoff.m_Acquired);

    ASSERT_EQ(first_aux, dmPlatform::AcquireAuxContext(first));
    void* second_aux = dmPlatform::AcquireAuxContext(second);
    ASSERT_TRUE(second_aux);
    handoff.m_Acquired = 0;
    dmThread::Join(dmThread::New(AcquireOnWorker, 0x80000, &handoff, "gl-handoff"));
    EXPECT_EQ(first_aux, handoff.m_Acquired);
    dmPlatform::UnacquireAuxContext(second, second_aux);
}

// Switching graphics APIs on one thread must make its previous auxiliary context available to a worker.
TEST(WindowOpenGL, MixedContextHandoff)
{
    const WindowsGraphicsApi apis[] = { WINDOW_GRAPHICS_API_OPENGL, WINDOW_GRAPHICS_API_OPENGLES };
    WindowCreateParams params;
    WindowCreateParamsInitialize(&params);
    params.m_GraphicsApiVersionHint = 33;
    params.m_OpenGLUseCoreProfileHint = true;
    params.m_Hidden = true;
    HWindow first = dmPlatform::NewWindow();
    ASSERT_TRUE(first);
    for (unsigned i = 0; i < 2; ++i)
    {
        // ANGLE and shared contexts are optional. Check availability before exercising the mixed pair.
        params.m_GraphicsApi = apis[i];
        if (dmPlatform::OpenWindow(first, params) != WINDOW_RESULT_OK || !dmPlatform::GetWindowStateParam(first, WINDOW_STATE_AUX_CONTEXT))
        {
            dmPlatform::DeleteWindow(first);
            SKIP();
        }

        dmPlatform::CloseWindow(first);
    }

    HWindow second = dmPlatform::NewWindow();
    ASSERT_TRUE(second);
    for (unsigned i = 0; i < 2; ++i)
    {
        CheckContextHandoff(first, second, params, apis[i], apis[1 - i]);
        dmPlatform::CloseWindow(second);
        dmPlatform::CloseWindow(first);
    }

    dmPlatform::DeleteWindow(second);
    dmPlatform::DeleteWindow(first);
}
