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
#include "../win32/window_win32.h"
#include <GL/gl.h>

struct WorkerUpload
{
    HWindow   m_Window;
    GLuint    m_Texture;
    uintptr_t m_ProcBeforeAcquire;
    uintptr_t m_ProcWhileCurrent;
    uintptr_t m_ProcAfterRelease;
};

static DWORD WINAPI Upload(void* data)
{
    WorkerUpload* upload = (WorkerUpload*)data;
    upload->m_ProcBeforeAcquire = dmPlatform::GetProcAddress(upload->m_Window, "glGetString");
    void* context = dmPlatform::AcquireAuxContext(upload->m_Window);
    if (!context)
    {
        return 1;
    }

    upload->m_ProcWhileCurrent = dmPlatform::GetProcAddress(upload->m_Window, "glGetString");
    const GLubyte pixel[] = { 11, 147, 206, 255 };
    glGenTextures(1, &upload->m_Texture);
    glBindTexture(GL_TEXTURE_2D, upload->m_Texture);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, 1, 1, 0, GL_RGBA, GL_UNSIGNED_BYTE, pixel);
    glFinish();
    dmPlatform::UnacquireAuxContext(upload->m_Window, context);
    upload->m_ProcAfterRelease = dmPlatform::GetProcAddress(upload->m_Window, "glGetString");
    return wglGetCurrentContext() != 0;
}

// Only the 16-bit depth format supports multisampling on this driver.
static int PixelFormatAttribute(int index, int attribute)
{
    using namespace dmPlatform;
    const int values[][4] = {
        { WGL_DRAW_TO_WINDOW_ARB, TRUE, TRUE, TRUE }, { WGL_SUPPORT_OPENGL_ARB, TRUE, TRUE, TRUE }, { WGL_DOUBLE_BUFFER_ARB, TRUE, TRUE, TRUE },
        { WGL_PIXEL_TYPE_ARB, WGL_TYPE_RGBA_ARB, WGL_TYPE_RGBA_ARB, WGL_TYPE_RGBA_ARB }, { WGL_COLOR_BITS_ARB, 24, 24, 24 }, { WGL_ALPHA_BITS_ARB, 8, 8, 8 },
        { WGL_DEPTH_BITS_ARB, 24, 16, 0 }, { WGL_STENCIL_BITS_ARB, 8, 8, 0 }, { WGL_SAMPLE_BUFFERS_ARB, 0, 1, 0 }, { WGL_SAMPLES_ARB, 0, 4, 0 }
    };
    for (uint32_t i = 0; i < DM_ARRAY_SIZE(values); ++i)
    {
        if (values[i][0] == attribute)
        {
            return values[i][index];
        }
    }

    return -1;
}

static BOOL WINAPI ChooseFormats(HDC, const int* required, const FLOAT*, UINT capacity, int* formats, UINT* count)
{
    *count = 0;
    for (int index = 1; index <= 3 && *count < capacity; ++index)
    {
        const int* attribute = required;
        while (*attribute && PixelFormatAttribute(index, attribute[0]) >= attribute[1])
        {
            attribute += 2;
        }

        if (!*attribute)
        {
            formats[(*count)++] = index;
        }
    }

    return TRUE;
}

static BOOL WINAPI GetFormat(HDC, int index, int, UINT count, const int* attributes, int* values)
{
    for (UINT i = 0; i < count; ++i)
    {
        values[i] = PixelFormatAttribute(index, attributes[i]);
        if (values[i] < 0)
        {
            return FALSE;
        }
    }

    return TRUE;
}

// A 4x request can use a 16-bit depth buffer when the preferred 24-bit format is single-sampled.
TEST(Win32OpenGL, ReducedPrecisionMultisampling)
{
    dmPlatform::WglFunctions wgl = { ChooseFormats, GetFormat, 0 };
    WindowCreateParams params = {};
    params.m_Samples = 4;
    uint32_t samples = 0;
    EXPECT_EQ(2, dmPlatform::Win32ChoosePixelFormat(0, wgl, 3, params, &samples));
    EXPECT_EQ(4u, samples);
}

// A color-only request without MSAA still enumerates formats and selects the one with neither attachment.
TEST(Win32OpenGL, ColorOnlyFramebuffer)
{
    dmPlatform::WglFunctions wgl = { ChooseFormats, GetFormat, 0 };
    WindowCreateParams params = {};
    params.m_DisableDepthStencil = 1;
    uint32_t samples = 0;
    EXPECT_EQ(3, dmPlatform::Win32ChoosePixelFormat(0, wgl, 3, params, &samples));
    EXPECT_EQ(1u, samples);
}

// WGL reports the original FSAA request even when the driver selects a different framebuffer sample count.
TEST(Win32OpenGL, MinimumMultisampling)
{
    HWindow window = dmPlatform::NewWindow();
    WindowCreateParams params;
    WindowCreateParamsInitialize(&params);
    params.m_GraphicsApi = WINDOW_GRAPHICS_API_OPENGL;
    params.m_Hidden = true;
    params.m_Samples = 4;
    ASSERT_EQ(WINDOW_RESULT_OK, dmPlatform::OpenWindow(window, params));
    GLint supported = 0;
    glGetIntegerv(0x80A9, &supported); // GL_SAMPLES
    dmPlatform::CloseWindow(window);
    params.m_Samples = 1;
    ASSERT_EQ(WINDOW_RESULT_OK, dmPlatform::OpenWindow(window, params));
    EXPECT_EQ(1u, dmPlatform::GetWindowStateParam(window, WINDOW_STATE_FSAA_SAMPLES));
    GLint selected = 0;
    glGetIntegerv(0x80A9, &selected);
    if (supported > 1)
    {
        EXPECT_GT(selected, 0);
        EXPECT_LE(selected, supported);
        EXPECT_EQ((uint32_t)selected, dmPlatform::GetWindowStateParam(window, WINDOW_STATE_SAMPLE_COUNT));
    }

    dmPlatform::CloseWindow(window);
    params.m_Samples = 0;
    ASSERT_EQ(WINDOW_RESULT_OK, dmPlatform::OpenWindow(window, params));
    EXPECT_EQ(0u, dmPlatform::GetWindowStateParam(window, WINDOW_STATE_FSAA_SAMPLES));
    EXPECT_EQ(1u, dmPlatform::GetWindowStateParam(window, WINDOW_STATE_SAMPLE_COUNT));
    dmPlatform::DeleteWindow(window);
}

// A version-only request must select the same profile as asking the driver directly.
TEST(Win32OpenGL, DriverDefaultProfile)
{
    HWindow window = dmPlatform::NewWindow();
    WindowCreateParams params;
    WindowCreateParamsInitialize(&params);
    params.m_GraphicsApi = WINDOW_GRAPHICS_API_OPENGL;
    params.m_Hidden = true;
    ASSERT_EQ(WINDOW_RESULT_OK, dmPlatform::OpenWindow(window, params));
    typedef HGLRC (WINAPI* CreateContextFn)(HDC, HGLRC, const int*);
    CreateContextFn create = (CreateContextFn)dmPlatform::GetProcAddress(window, "wglCreateContextAttribsARB");
    HDC dc = wglGetCurrentDC();
    const int version[] = { 0x2091, 3, 0x2092, 3, 0 }; // WGL_CONTEXT_{MAJOR,MINOR}_VERSION_ARB
    HGLRC reference = create ? create(dc, 0, version) : 0;
    if (reference)
    {
        ASSERT_TRUE(wglMakeCurrent(dc, reference));
        GLint expected = 0;
        glGetIntegerv(0x9126, &expected); // GL_CONTEXT_PROFILE_MASK
        ASSERT_TRUE(wglMakeCurrent(dc, dmPlatform::GetWindowsHGLRC(window)));
        EXPECT_TRUE(wglDeleteContext(reference));
        dmPlatform::CloseWindow(window);
        params.m_GraphicsApiVersionHint = 33;
        params.m_OpenGLUseCoreProfileHint = false;
        ASSERT_EQ(WINDOW_RESULT_OK, dmPlatform::OpenWindow(window, params));
        GLint selected = 0;
        glGetIntegerv(0x9126, &selected);
        EXPECT_EQ(expected, selected);
    }

    dmPlatform::DeleteWindow(window);
}

// The upload worker can resolve GL functions only while its shared texture context is current.
TEST(Win32OpenGL, SharedWorkerUpload)
{
    HWindow window = dmPlatform::NewWindow();
    ASSERT_NE((HWindow)0, window);
    WindowCreateParams params;
    WindowCreateParamsInitialize(&params);
    params.m_GraphicsApi = WINDOW_GRAPHICS_API_OPENGL;
    params.m_Hidden = true;
    params.m_Samples = 4;
    ASSERT_EQ(WINDOW_RESULT_OK, dmPlatform::OpenWindow(window, params));
    ASSERT_EQ(dmPlatform::GetWindowsHGLRC(window), wglGetCurrentContext());
    ASSERT_TRUE(dmPlatform::GetWindowStateParam(window, WINDOW_STATE_AUX_CONTEXT));
    ASSERT_TRUE(dmPlatform::GetProcAddress(window, "glTexImage2D") != 0);
    ASSERT_TRUE(dmPlatform::GetProcAddress(window, "glNonexistentDefoldProc") == 0);
    ASSERT_GE(dmPlatform::GetWindowStateParam(window, WINDOW_STATE_SAMPLE_COUNT), 1U);
    WorkerUpload upload = { window };
    HANDLE worker = CreateThread(0, 0, Upload, &upload, 0, 0);
    ASSERT_NE((HANDLE)0, worker);
    ASSERT_EQ((DWORD)WAIT_OBJECT_0, WaitForSingleObject(worker, INFINITE));
    DWORD result;
    ASSERT_TRUE(GetExitCodeThread(worker, &result));
    CloseHandle(worker);
    ASSERT_EQ(0UL, result);
    EXPECT_EQ((uintptr_t)0, upload.m_ProcBeforeAcquire);
    EXPECT_NE((uintptr_t)0, upload.m_ProcWhileCurrent);
    EXPECT_EQ((uintptr_t)0, upload.m_ProcAfterRelease);
    ASSERT_TRUE(glIsTexture(upload.m_Texture));
    GLubyte pixel[4] = {};
    glBindTexture(GL_TEXTURE_2D, upload.m_Texture);
    glGetTexImage(GL_TEXTURE_2D, 0, GL_RGBA, GL_UNSIGNED_BYTE, pixel);
    ASSERT_EQ(147U, pixel[1]);
    glDeleteTextures(1, &upload.m_Texture);

    bool supports_profiles = dmPlatform::GetProcAddress(window, "wglCreateContextAttribsARB") != 0;
    dmPlatform::CloseWindow(window);
    ASSERT_EQ((HGLRC)0, wglGetCurrentContext());
    if (supports_profiles)
    {
        params.m_GraphicsApiVersionHint = 33;
        params.m_OpenGLUseCoreProfileHint = true;
        ASSERT_EQ(WINDOW_RESULT_OK, dmPlatform::OpenWindow(window, params));
        GLint profile = 0;
        glGetIntegerv(0x9126, &profile); // GL_CONTEXT_PROFILE_MASK
        ASSERT_TRUE(profile & 1);        // GL_CONTEXT_CORE_PROFILE_BIT
    }

    dmPlatform::DeleteWindow(window);
}

static bool HasANGLE()
{
    HMODULE egl = LoadLibraryW(L"libEGL.dll");
    HMODULE gles = LoadLibraryW(L"libGLESv2.dll");
    if (egl)
    {
        FreeLibrary(egl);
    }

    if (gles)
    {
        FreeLibrary(gles);
    }

    return egl && gles;
}

// OpenGL ES must create a current ANGLE context that can resolve GL calls and draw.
TEST(Win32Desktop, OpenGLESContextRenders)
{
    if (!HasANGLE())
    {
        SKIP();
    }

    HWindow window = dmPlatform::NewWindow();
    ASSERT_NE((HWindow)0, window);
    WindowCreateParams params;
    WindowCreateParamsInitialize(&params);
    params.m_GraphicsApi = WINDOW_GRAPHICS_API_OPENGLES;
    params.m_Hidden = true;
    ASSERT_EQ(WINDOW_RESULT_OK, dmPlatform::OpenWindow(window, params));
    EXPECT_NE((HWND)0, dmPlatform::GetWindowsHWND(window));
    EXPECT_EQ((HGLRC)0, window->m_Context);
    typedef void (APIENTRY* ClearColorFn)(GLfloat, GLfloat, GLfloat, GLfloat);
    typedef void (APIENTRY* ClearFn)(GLbitfield);
    typedef void (APIENTRY* ReadPixelsFn)(GLint, GLint, GLsizei, GLsizei, GLenum, GLenum, void*);
    ClearColorFn clear_color = (ClearColorFn)dmPlatform::GetProcAddress(window, "glClearColor");
    ClearFn clear = (ClearFn)dmPlatform::GetProcAddress(window, "glClear");
    ReadPixelsFn read_pixels = (ReadPixelsFn)dmPlatform::GetProcAddress(window, "glReadPixels");
    ASSERT_NE((ClearColorFn)0, clear_color);
    ASSERT_NE((ClearFn)0, clear);
    ASSERT_NE((ReadPixelsFn)0, read_pixels);
    clear_color(1, 0, 0, 1);
    clear(GL_COLOR_BUFFER_BIT);
    GLubyte pixel[4] = {};
    read_pixels(0, 0, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, pixel);
    EXPECT_EQ(255u, pixel[0]);
    EXPECT_EQ(0u, pixel[1]);
    EXPECT_EQ(0u, pixel[2]);
    EXPECT_EQ(255u, pixel[3]);
    dmPlatform::SwapBuffers(window);
    dmPlatform::DeleteWindow(window);
}

// An oversized MSAA request must keep a supported sample count and report the actual EGL framebuffer.
TEST(Win32Desktop, OpenGLESMultisampleFallback)
{
    if (!HasANGLE())
    {
        SKIP();
    }

    HWindow window = dmPlatform::NewWindow();
    ASSERT_NE((HWindow)0, window);
    WindowCreateParams params;
    WindowCreateParamsInitialize(&params);
    params.m_GraphicsApi = WINDOW_GRAPHICS_API_OPENGLES;
    params.m_Hidden = true;
    const uint32_t requests[] = { 1, 4, 1024, 0 };
    GLint samples[DM_ARRAY_SIZE(requests)] = {};
    for (unsigned i = 0; i < DM_ARRAY_SIZE(requests); ++i)
    {
        params.m_Samples = requests[i];
        ASSERT_EQ(WINDOW_RESULT_OK, dmPlatform::OpenWindow(window, params));
        typedef void (APIENTRY* GetIntegerFn)(GLenum, GLint*);
        GetIntegerFn get_integer = (GetIntegerFn)dmPlatform::GetProcAddress(window, "glGetIntegerv");
        ASSERT_NE((GetIntegerFn)0, get_integer);
        get_integer(0x80A9, &samples[i]); // GL_SAMPLES
        EXPECT_EQ(requests[i], dmPlatform::GetWindowStateParam(window, WINDOW_STATE_FSAA_SAMPLES));
        EXPECT_EQ((uint32_t)(samples[i] > 1 ? samples[i] : 1), dmPlatform::GetWindowStateParam(window, WINDOW_STATE_SAMPLE_COUNT));
        dmPlatform::CloseWindow(window);
    }

    EXPECT_GE(samples[1], samples[0]);
    EXPECT_GE(samples[2], samples[1]);
    EXPECT_LE(samples[3], samples[0]);
    dmPlatform::DeleteWindow(window);
}
