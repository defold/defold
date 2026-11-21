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

#include <assert.h>
#include <dmsdk/dlib/atomic.h>
#include <dmsdk/dlib/jobsystem.h>
#include <dmsdk/dlib/thread.h>
#include <dlib/log.h>
#include <platform/window.hpp>
#if defined(__MACH__)
#include <pthread.h>
#endif

#include "iblc_private.h"

namespace dmIblc
{
    static int32_atomic_t g_ContextInUse = 0;
    static bool g_AdaptersRegistered = false;

    struct Context
    {
        HWindow              m_Window;
        HJobContext          m_Jobs;
        dmGraphics::HContext m_Graphics;
        dmThread::TlsKey     m_OwnerKey;
        Backend              m_Backend;
        bool                 m_WindowClosed;
        bool                 m_WindowOpened;
        bool                 m_AdapterInstalled;

        Context()
        : m_Window(0), m_Jobs(0), m_Graphics(0), m_Backend(BACKEND_AUTO)
        , m_WindowClosed(false), m_WindowOpened(false), m_AdapterInstalled(false)
        {
            m_OwnerKey = dmThread::AllocTls();
            dmThread::SetTlsValue(m_OwnerKey, this);
        }

    };

    ContextParams::ContextParams()
    : m_Backend(BACKEND_AUTO), m_WindowWidth(64), m_WindowHeight(64), m_VerifyGraphicsCalls(true), m_UseValidationLayers(false)
    {
    }

    static dmGraphics::AdapterFamily GetAdapterFamily(Backend backend)
    {
        switch (backend)
        {
            case BACKEND_OPENGL:
            {
                return dmGraphics::ADAPTER_FAMILY_OPENGL;
            }
            case BACKEND_OPENGLES:
            {
                return dmGraphics::ADAPTER_FAMILY_OPENGLES;
            }
            case BACKEND_VULKAN:
            {
                return dmGraphics::ADAPTER_FAMILY_VULKAN;
            }
            case BACKEND_METAL:
            {
                return dmGraphics::ADAPTER_FAMILY_METAL;
            }
            case BACKEND_DIRECTX:
            {
                return dmGraphics::ADAPTER_FAMILY_DIRECTX;
            }
            case BACKEND_WEBGPU:
            {
                return dmGraphics::ADAPTER_FAMILY_WEBGPU;
            }
            default:
            {
                return dmGraphics::ADAPTER_FAMILY_NONE;
            }
        }
    }

    static Backend GetBackend(dmGraphics::AdapterFamily family)
    {
        for (int i = BACKEND_OPENGL; i <= BACKEND_WEBGPU; ++i)
        {
            if (GetAdapterFamily((Backend)i) == family)
            {
                return (Backend)i;
            }
        }

        return BACKEND_AUTO;
    }

    static WindowsGraphicsApi GetWindowApi(Backend backend)
    {
        switch (backend)
        {
            case BACKEND_OPENGL:
            {
                return WINDOW_GRAPHICS_API_OPENGL;
            }
            case BACKEND_OPENGLES:
            {
                return WINDOW_GRAPHICS_API_OPENGLES;
            }
            case BACKEND_VULKAN:
            {
                return WINDOW_GRAPHICS_API_VULKAN;
            }
            case BACKEND_METAL:
            {
                return WINDOW_GRAPHICS_API_METAL;
            }
            case BACKEND_DIRECTX:
            {
                return WINDOW_GRAPHICS_API_DIRECTX;
            }
            case BACKEND_WEBGPU:
            {
                return WINDOW_GRAPHICS_API_WEBGPU;
            }
            default:
            {
                assert(false);
                return WINDOW_GRAPHICS_API_OPENGL;
            }
        }
    }

    Result ValidateContext(HContext context)
    {
        if (!context)
        {
            return RESULT_INVALID_ARGUMENT;
        }

        if (dmThread::GetTlsValue(context->m_OwnerKey) != context)
        {
            return RESULT_WRONG_THREAD;
        }

        return RESULT_OK;
    }

    Result DeleteContext(HContext context)
    {
        Result result = ValidateContext(context);
        if (result != RESULT_OK)
        {
            return result;
        }

        if (context->m_Graphics)
        {
            dmGraphics::CloseWindow(context->m_Graphics);
            dmGraphics::DeleteContext(context->m_Graphics);
        }

        JobSystemDestroy(context->m_Jobs);
        if (context->m_WindowOpened)
        {
            dmPlatform::CloseWindow(context->m_Window);
        }

        if (context->m_Window)
        {
            dmPlatform::DeleteWindow(context->m_Window);
        }

        if (context->m_AdapterInstalled)
        {
            dmGraphics::Finalize();
        }

        dmThread::FreeTls(context->m_OwnerKey);
        delete context;
        dmAtomicStore32(&g_ContextInUse, 0);
        return RESULT_OK;
    }

    static Result FailContext(HContext context, Result result)
    {
        DeleteContext(context);
        return result;
    }

    static int WindowClosed(void* user_data)
    {
        ((HContext)user_data)->m_WindowClosed = true;
        return 0; // Release GPU resources before closing the platform window.
    }

    HWindow GetPlatformWindow(HContext context)
    {
        assert(ValidateContext(context) == RESULT_OK);
        return context->m_Window;
    }

    bool UpdateContext(HContext context)
    {
        assert(ValidateContext(context) == RESULT_OK);
        dmPlatform::PollEvents(context->m_Window);
        JobSystemUpdate(context->m_Jobs, 0);
        return !context->m_WindowClosed;
    }

    Result NewContext(const ContextParams& params, HContext* out_context)
    {
        if (!out_context)
        {
            return RESULT_INVALID_ARGUMENT;
        }

        *out_context = 0;
        if (params.m_Backend < BACKEND_AUTO || params.m_Backend > BACKEND_WEBGPU ||
            !params.m_WindowWidth || !params.m_WindowHeight || params.m_WindowWidth > 16384 || params.m_WindowHeight > 16384)
        {
            return RESULT_INVALID_ARGUMENT;
        }

#if defined(__MACH__)
        if (!pthread_main_np())
        {
            return RESULT_WRONG_THREAD;
        }

#endif
        if (dmAtomicCompareStore32(&g_ContextInUse, 1, 0) != 0)
        {
            return RESULT_CONTEXT_IN_USE;
        }

        // Installing a new adapter while another host owns graphics would replace
        // the global function table and invalidate that host's context.
        if (dmGraphics::GetInstalledAdapterFamily() != dmGraphics::ADAPTER_FAMILY_NONE)
        {
            dmAtomicStore32(&g_ContextInUse, 0);
            return RESULT_CONTEXT_IN_USE;
        }

        if (!g_AdaptersRegistered)
        {
            RegisterGraphicsAdapters();
            g_AdaptersRegistered = true;
        }

        HContext context = new Context;
        // Probe before initializing the platform: Vulkan supplies its static
        // loader to GLFW here, and GLFW must receive it before initialization.
        dmGraphics::Result adapter_result = params.m_Backend == BACKEND_AUTO
            ? dmGraphics::InstallAdapter() : dmGraphics::InstallAdapter(GetAdapterFamily(params.m_Backend));
        if (adapter_result != dmGraphics::RESULT_OK)
        {
            Result result = adapter_result == dmGraphics::RESULT_ADAPTER_UNSUPPORTED
                ? RESULT_ADAPTER_UNSUPPORTED : RESULT_ADAPTER_UNAVAILABLE;
            dmLogError("Failed to install IBL graphics backend '%s': %s", GetBackendLiteral(params.m_Backend), GetResultLiteral(result));
            return FailContext(context, result);
        }

        context->m_AdapterInstalled = true;
        context->m_Backend = GetBackend(dmGraphics::GetInstalledAdapterFamily());
        if (context->m_Backend == BACKEND_AUTO)
        {
            return FailContext(context, RESULT_ADAPTER_UNAVAILABLE);
        }

        context->m_Window = dmPlatform::NewWindow();
        if (!context->m_Window)
        {
            return FailContext(context, RESULT_WINDOW_ERROR);
        }

        WindowCreateParams window_params;
        WindowCreateParamsInitialize(&window_params);
        window_params.m_Title = "Defold IBL compiler";
        window_params.m_Width = params.m_WindowWidth;
        window_params.m_Height = params.m_WindowHeight;
        window_params.m_CloseCallback = WindowClosed;
        window_params.m_CloseCallbackUserData = context;
        window_params.m_Hidden = 1;
        window_params.m_FocusOnShow = 0;
        window_params.m_Samples = 1;
        window_params.m_GraphicsApi = GetWindowApi(context->m_Backend);
        if (dmPlatform::OpenWindow(context->m_Window, window_params) != WINDOW_RESULT_OK)
        {
            return FailContext(context, RESULT_WINDOW_ERROR);
        }

        context->m_WindowOpened = true;

        JobSystemCreateParams job_params = {};
        job_params.m_ThreadCount = 1;
        job_params.m_ThreadNamePrefix = "iblc";
        context->m_Jobs = JobSystemCreate(&job_params);
        if (!context->m_Jobs)
        {
            return FailContext(context, RESULT_JOB_SYSTEM_ERROR);
        }

        dmGraphics::ContextParams graphics_params;
        graphics_params.m_Window = context->m_Window;
        graphics_params.m_Width = window_params.m_Width;
        graphics_params.m_Height = window_params.m_Height;
        graphics_params.m_JobContext = context->m_Jobs;
        graphics_params.m_SwapInterval = 0;
        graphics_params.m_VerifyGraphicsCalls = params.m_VerifyGraphicsCalls;
        graphics_params.m_UseValidationLayers = params.m_UseValidationLayers;
        context->m_Graphics = dmGraphics::NewContext(graphics_params);
        if (!context->m_Graphics)
        {
            return FailContext(context, RESULT_GRAPHICS_ERROR);
        }

        *out_context = context;
        return RESULT_OK;
    }

    Backend GetBackend(HContext context)
    {
        return context->m_Backend;
    }

    dmGraphics::HContext GetGraphicsContext(HContext context)
    {
        assert(dmThread::GetTlsValue(context->m_OwnerKey) == context);
        return context->m_Graphics;
    }

    const char* GetBackendLiteral(Backend backend)
    {
        switch (backend)
        {
            case BACKEND_AUTO:
            {
                return "auto";
            }
            case BACKEND_OPENGL:
            {
                return "opengl";
            }
            case BACKEND_OPENGLES:
            {
                return "opengles";
            }
            case BACKEND_VULKAN:
            {
                return "vulkan";
            }
            case BACKEND_METAL:
            {
                return "metal";
            }
            case BACKEND_DIRECTX:
            {
                return "directx";
            }
            case BACKEND_WEBGPU:
            {
                return "webgpu";
            }
            default:
            {
                return "unknown";
            }
        }
    }

    const char* GetResultLiteral(Result result)
    {
        switch (result)
        {
            case RESULT_OK:
            {
                return "RESULT_OK";
            }
            case RESULT_INVALID_ARGUMENT:
            {
                return "RESULT_INVALID_ARGUMENT";
            }
            case RESULT_CONTEXT_IN_USE:
            {
                return "RESULT_CONTEXT_IN_USE";
            }
            case RESULT_WRONG_THREAD:
            {
                return "RESULT_WRONG_THREAD";
            }
            case RESULT_ADAPTER_UNAVAILABLE:
            {
                return "RESULT_ADAPTER_UNAVAILABLE";
            }
            case RESULT_ADAPTER_UNSUPPORTED:
            {
                return "RESULT_ADAPTER_UNSUPPORTED";
            }
            case RESULT_WINDOW_ERROR:
            {
                return "RESULT_WINDOW_ERROR";
            }
            case RESULT_GRAPHICS_ERROR:
            {
                return "RESULT_GRAPHICS_ERROR";
            }
            case RESULT_JOB_SYSTEM_ERROR:
            {
                return "RESULT_JOB_SYSTEM_ERROR";
            }
            case RESULT_IMAGE_ERROR:
            {
                return "RESULT_IMAGE_ERROR";
            }
            case RESULT_OUT_OF_MEMORY:
            {
                return "RESULT_OUT_OF_MEMORY";
            }
            case RESULT_IO_ERROR:
            {
                return "RESULT_IO_ERROR";
            }
            default:
            {
                return "RESULT_UNKNOWN";
            }
        }
    }

}
