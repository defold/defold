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

// Creating a small app test for initializing an running a small graphics app

#include <stdint.h>
#include <stdio.h>
#include <string.h>
#define JC_TEST_IMPLEMENTATION
#include <jc_test/jc_test.h>

#include <dlib/log.h>
#include <dlib/time.h>

#include "window.hpp"

#if defined(DM_TEST_PLATFORM_VULKAN)
#if defined(_WIN32)
#include <stdlib.h>
#endif
#include <vulkan/vulkan.h>
#include "platform_window_vulkan.h"
#endif

// From engine_private.h
enum UpdateResult
{
    RESULT_OK       =  0,
    RESULT_REBOOT   =  1,
    RESULT_EXIT     = -1,
};

typedef void* (*EngineCreateFn)(int argc, char** argv);
typedef void (*EngineDestroyFn)(void* engine);
typedef UpdateResult (*EngineUpdateFn)(void* engine);
typedef void (*EngineGetResultFn)(void* engine, int* run_action, int* exit_code, int* argc, char*** argv);

struct RunLoopParams
{
    int     m_Argc;
    char**  m_Argv;

    void*   m_AppCtx;
    void    (*m_AppCreate)(void* ctx);
    void    (*m_AppDestroy)(void* ctx);

    EngineCreateFn      m_EngineCreate;
    EngineDestroyFn     m_EngineDestroy;
    EngineUpdateFn      m_EngineUpdate;
    EngineGetResultFn   m_EngineGetResult;
};

struct AppCtx
{
    int m_Created;
    int m_Destroyed;
};

struct EngineCtx
{
    HWindow              m_Window;
    int                  m_WasCreated;
    int                  m_WasRun;
    int                  m_WasDestroyed;
    int                  m_WasResultCalled;
    uint64_t             m_TimeStart;
} g_EngineCtx;

// From engine_loop.cpp

static int RunLoop(const RunLoopParams* params)
{
    if (params->m_AppCreate)
        params->m_AppCreate(params->m_AppCtx);

    int argc = params->m_Argc;
    char** argv = params->m_Argv;
    int exit_code = 0;
    void* engine = 0;
    UpdateResult result = RESULT_OK;
    while (RESULT_OK == result)
    {
        if (engine == 0)
        {
            engine = params->m_EngineCreate(argc, argv);
            if (!engine)
            {
                exit_code = 1;
                break;
            }
        }

        result = params->m_EngineUpdate(engine);

        if (RESULT_OK != result)
        {
            int run_action = 0;
            params->m_EngineGetResult(engine, &run_action, &exit_code, &argc, &argv);

            params->m_EngineDestroy(engine);
            engine = 0;

            if (RESULT_REBOOT == result)
            {
                // allows us to reboot
                result = RESULT_OK;
            }
        }
    }

    if (params->m_AppDestroy)
        params->m_AppDestroy(params->m_AppCtx);

    return exit_code;
}

static void AppCreate(void* _ctx)
{
    dmLog::LogParams params;
    dmLog::LogInitialize(&params);

    AppCtx* ctx = (AppCtx*)_ctx;
    ctx->m_Created++;
}

static void AppDestroy(void* _ctx)
{
    AppCtx* ctx = (AppCtx*)_ctx;
    ctx->m_Destroyed++;
}

static WindowsGraphicsApi GetPreferredGraphicsApi()
{
#if defined(_GAMING_XBOX)
    return WINDOW_GRAPHICS_API_DIRECTX;
#else
    return WINDOW_GRAPHICS_API_OPENGL;
#endif
}

static void* EngineCreate(int argc, char** argv)
{
    EngineCtx* engine = &g_EngineCtx;

    engine->m_WasCreated++;
    engine->m_TimeStart = dmTime::GetMonotonicTime();

    WindowCreateParams params;
    WindowCreateParamsInitialize(&params);
    params.m_Width                  = 512;
    params.m_Height                 = 512;
    params.m_GraphicsApi            = GetPreferredGraphicsApi();
    params.m_Title                  = "Test app";
    params.m_ContextAlphabits       = 8;

    engine->m_Window = dmPlatform::NewWindow();

    dmPlatform::OpenWindow(engine->m_Window, params);
    dmPlatform::ShowWindow(engine->m_Window);

    return &g_EngineCtx;
}

static void EngineDestroy(void* _engine)
{
    EngineCtx* engine = (EngineCtx*)_engine;
    engine->m_WasDestroyed++;
}

static UpdateResult EngineUpdate(void* _engine)
{
    EngineCtx* engine = (EngineCtx*)_engine;
    engine->m_WasRun++;

    dmPlatform::PollEvents(engine->m_Window);

    return RESULT_OK;
}

static void EngineGetResult(void* _engine, int* run_action, int* exit_code, int* argc, char*** argv)
{
    EngineCtx* ctx = (EngineCtx*)_engine;
    ctx->m_WasResultCalled++;
}

TEST(App, Run)
{
    AppCtx ctx;
    memset(&ctx, 0, sizeof(ctx));
    memset(&g_EngineCtx, 0, sizeof(g_EngineCtx));

    RunLoopParams params = {};
    params.m_AppCtx = &ctx;
    params.m_AppCreate = AppCreate;
    params.m_AppDestroy = AppDestroy;
    params.m_EngineCreate = EngineCreate;
    params.m_EngineDestroy = EngineDestroy;
    params.m_EngineUpdate = EngineUpdate;
    params.m_EngineGetResult = EngineGetResult;

    int ret = RunLoop(&params);
    ASSERT_EQ(0, ret);


    uint64_t t = dmTime::GetMonotonicTime();
    float elapsed = (t - g_EngineCtx.m_TimeStart) / 1000000.0f;
    (void)elapsed;

    ASSERT_EQ(1, ctx.m_Created);
    ASSERT_EQ(1, ctx.m_Destroyed);
    ASSERT_EQ(1, g_EngineCtx.m_WasCreated);
    ASSERT_EQ(1, g_EngineCtx.m_WasDestroyed);
    ASSERT_EQ(1, g_EngineCtx.m_WasResultCalled);
}


#if defined(DM_TEST_PLATFORM_VULKAN)
static const char* g_RequestedVulkanProc;

static VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL EmptyVulkanLoader(VkInstance, const char* name)
{
    g_RequestedVulkanProc = name;
    return 0;
}

// A platform-only desktop client must be able to supply its own Vulkan implementation.
TEST(App, VulkanCustomLoader)
{
    g_RequestedVulkanProc = "";
    dmPlatform::VulkanSetLoader(EmptyVulkanLoader);
    uint32_t count = 99;
    const char** extensions = dmPlatform::VulkanGetRequiredInstanceExtensions(&count);
    dmPlatform::VulkanSetLoader(0);
    EXPECT_STREQ("vkEnumerateInstanceExtensionProperties", g_RequestedVulkanProc);
    EXPECT_FALSE(extensions);
    EXPECT_EQ(0u, count);
}

// A live OpenGL drawable must be rejected before its Vulkan surface entry point is used.
TEST(App, VulkanRejectsOpenGL)
{
    HWindow window = dmPlatform::NewWindow();
    WindowCreateParams params;
    WindowCreateParamsInitialize(&params);
    params.m_GraphicsApi = WINDOW_GRAPHICS_API_OPENGL;
    params.m_Hidden = true;
    ASSERT_EQ(WINDOW_RESULT_OK, dmPlatform::OpenWindow(window, params));
    g_RequestedVulkanProc = 0;
    dmPlatform::VulkanSetLoader(EmptyVulkanLoader);
    VkSurfaceKHR surface = (VkSurfaceKHR)1;
    VkResult result = dmPlatform::VulkanCreateWindowSurface((VkInstance)1, window, &surface);
    dmPlatform::VulkanSetLoader(0);
    dmPlatform::DeleteWindow(window);
    EXPECT_EQ(VK_ERROR_NATIVE_WINDOW_IN_USE_KHR, result);
    EXPECT_FALSE(surface);
    EXPECT_FALSE(g_RequestedVulkanProc);
}

#if defined(_WIN32)
// A loader with no usable driver must not advertise Win32 presentation to standalone clients.
TEST(App, VulkanWindowsDriverUnavailable)
{
    const char* variables[] = { "VK_DRIVER_FILES", "VK_ICD_FILENAMES" };
    char* previous[2] = {};
    for (unsigned i = 0; i < 2; ++i)
    {
        size_t size;
        _dupenv_s(&previous[i], &size, variables[i]);
        _putenv_s(variables[i], "NUL");
    }

    uint32_t count = 99;
    const char** extensions = dmPlatform::VulkanGetRequiredInstanceExtensions(&count);
    for (unsigned i = 0; i < 2; ++i)
    {
        _putenv_s(variables[i], previous[i] ? previous[i] : "");
        free(previous[i]);
    }

    EXPECT_FALSE(extensions);
    EXPECT_EQ(0u, count);
}
#endif

// A platform-only client can use the Vulkan window API without linking the graphics adapter.
TEST(App, VulkanWindowLink)
{
#if defined(_WIN32)
    VkSurfaceKHR surface = VK_NULL_HANDLE;
    EXPECT_EQ(VK_ERROR_INITIALIZATION_FAILED, dmPlatform::VulkanCreateWindowSurface(VK_NULL_HANDLE, 0, &surface));
#endif
    uint32_t count = 0;
    const char** extensions = dmPlatform::VulkanGetRequiredInstanceExtensions(&count);
    if (!extensions)
    {
        ASSERT_EQ(0u, count);
        SKIP();
    }

    bool has_surface = false;
    for (uint32_t i = 0; i < count; ++i)
    {
        has_surface |= strcmp(extensions[i], VK_KHR_SURFACE_EXTENSION_NAME) == 0;
    }

    ASSERT_TRUE(has_surface);
}
#endif

int main(int argc, char **argv)
{
    jc_test_init(&argc, argv);
    return jc_test_run_all();
}
