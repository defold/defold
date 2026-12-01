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

#include <dlib/log.h>

#include "../vulkan/graphics_vulkan_defines.h"
#include "../vulkan/graphics_vulkan_private.h"

#include <platform/platform_window_vulkan.h>

#if ANDROID
    #include "android/graphics_vulkan_android.h"
#endif

namespace dmGraphics
{
#if !defined(DM_PLATFORM_MACOS) && !defined(DM_PLATFORM_LINUX)
    static const char*   g_extension_names[] = {
        VK_KHR_SURFACE_EXTENSION_NAME,
    #if defined(VK_USE_PLATFORM_WIN32_KHR)
        VK_KHR_WIN32_SURFACE_EXTENSION_NAME,
        VK_KHR_GET_PHYSICAL_DEVICE_PROPERTIES_2_EXTENSION_NAME,
    #elif defined(VK_USE_PLATFORM_ANDROID_KHR)
        VK_KHR_ANDROID_SURFACE_EXTENSION_NAME,
    #elif defined(VK_USE_PLATFORM_IOS_MVK)
        VK_MVK_IOS_SURFACE_EXTENSION_NAME,
    #endif
    };

#endif

    static const char* DM_VULKAN_LAYER_VALIDATION   = "VK_LAYER_KHRONOS_validation";
    static const char* g_validation_layers[1];
    static const char* g_validation_layer_ext[]     = { VK_EXT_DEBUG_UTILS_EXTENSION_NAME };

    extern VulkanContext* g_VulkanContext;

#if defined(DM_PLATFORM_LINUX)
    const char** GetExtensionNames(HWindow window, uint16_t* num_extensions)
    {
        dmPlatform::VulkanSetLoader(vkGetInstanceProcAddr);
        uint32_t count = 0;
        const char** extensions = dmPlatform::VulkanGetRequiredInstanceExtensions(window, &count);
        *num_extensions = count;
        return extensions;
    }

    const char** GetExtensionNames(uint16_t* num_extensions)
    {
        return GetExtensionNames(0, num_extensions);
    }

#else
    const char** GetExtensionNames(uint16_t* num_extensions)
    {
        uint32_t required_platform_extensions_count = 0;
        const char** required_platform_extensions   = dmPlatform::VulkanGetRequiredInstanceExtensions(&required_platform_extensions_count);

        if (required_platform_extensions_count > 0)
        {
            *num_extensions = required_platform_extensions_count;
            return required_platform_extensions;
        }

#if defined(DM_PLATFORM_MACOS)
        *num_extensions = 0;
        return 0;
#else
        *num_extensions = DM_ARRAY_SIZE(g_extension_names);
        return g_extension_names;
#endif
    }
#endif

    const char** GetValidationLayers(uint16_t* num_layers, bool use_validation)
    {
        uint16_t count = 0;
        if (use_validation)
        {
            g_validation_layers[count++] = DM_VULKAN_LAYER_VALIDATION;
        }
        *num_layers = count;
        return g_validation_layers;
    }

    const char** GetValidationLayersExt(uint16_t* num_layers)
    {
        *num_layers = sizeof(g_validation_layer_ext) / sizeof(g_validation_layer_ext[0]);
        return g_validation_layer_ext;
    }

    bool NativeInit(const ContextParams& params)
    {
#if defined(VK_NO_PROTOTYPES)
        if (!LoadVulkanLibrary())
        {
            dmLogError("Could not load Vulkan functions.");
            return false;
        }
#endif
        return true;
    }

    void NativeExit()
    {
    }

    void NativeBeginFrame(HContext _context)
    {
        VulkanContext* context = (VulkanContext*) _context;
#if ANDROID
        AndroidVulkanBeginFrame(context);
#endif
        uint32_t window_width = dmPlatform::GetWindowWidth(context->m_BaseContext.m_Window);
        uint32_t window_height = dmPlatform::GetWindowHeight(context->m_BaseContext.m_Window);

#if ANDROID
        if (AndroidVulkanHandleWindowSurfaceChange(context, window_width, window_height))
        {
            return;
        }
#endif

        if (window_width != context->m_WindowWidth || window_height != context->m_WindowHeight)
        {
            context->m_WindowWidth  = (uint32_t) window_width;
            context->m_WindowHeight = (uint32_t) window_height;

            SwapChainChanged(context, &context->m_WindowWidth, &context->m_WindowHeight, 0, 0);
#if ANDROID
            SyncAndroidVulkanWindowSize(context);
#endif
        }
    }

#if defined(DM_PLATFORM_WINDOWS)
    static void WaitForWin32PresentBeforeClose(void* user_data)
    {
        VulkanContext* context = (VulkanContext*)user_data;
        SwapChain* swap_chain = context->m_SwapChain;
        // A queued present ID may never complete once its HWND has been destroyed.
        swap_chain->WaitForLastPresent(context->m_LogicalDevice.m_Device);
        swap_chain->m_WaitForPresent = 0;
    }

#endif

    bool NativeInitializeContext(HContext _context)
    {
        VulkanContext* context = (VulkanContext*) _context;
        assert(context->m_WindowSurface == VK_NULL_HANDLE);

        if (!InitializeVulkan(_context))
        {
            return false;
        }

        context->m_WindowWidth         = context->m_SwapChain->m_ImageExtent.width;
        context->m_WindowHeight        = context->m_SwapChain->m_ImageExtent.height;
        context->m_CurrentRenderTarget = context->m_MainRenderTarget;

#if defined(DM_PLATFORM_WINDOWS)
        if (context->m_SwapChain->m_WaitForPresent)
        {
            dmPlatform::SetWindowGraphicsCloseCallback(context->m_BaseContext.m_Window, { WaitForWin32PresentBeforeClose, context });
        }

#endif
#if ANDROID
        AndroidVulkanInitializeContext(context);
#endif

        return true;
    }

    void VulkanCloseWindow(HContext _context)
    {
        VulkanContext* context = (VulkanContext*) _context;
        VulkanStopAsyncProcessing(context);

        // The native window can close before the graphics context releases its Vulkan resources.
        if (context->m_Instance != VK_NULL_HANDLE)
        {
#if defined(DM_PLATFORM_WINDOWS)
            if (context->m_SwapChain && context->m_SwapChain->m_WaitForPresent)
            {
                dmPlatform::SetWindowGraphicsCloseCallback(context->m_BaseContext.m_Window, {});
            }

#endif
            if (context->m_LogicalDevice.m_Device != VK_NULL_HANDLE)
            {
                SynchronizeDevice(&context->m_LogicalDevice);
            }

            VulkanDestroyResources(_context);

            if (context->m_WindowSurface != VK_NULL_HANDLE)
            {
#if ANDROID
                DestroyAndroidWindowSurface(context->m_Instance, context->m_WindowSurface);
#else
                vkDestroySurfaceKHR(context->m_Instance, context->m_WindowSurface, 0);
#endif
                context->m_WindowSurface = VK_NULL_HANDLE;
            }

            DestroyInstance(&context->m_Instance);

            free(context->m_DynamicOffsetBuffer);
            context->m_DynamicOffsetBuffer = 0;

            delete context->m_SwapChain;
            context->m_SwapChain = 0;
        }
    }

    void VulkanResizeWindow(HContext _context, uint32_t width, uint32_t height)
    {
        VulkanContext* context = (VulkanContext*) _context;

        if (dmPlatform::GetWindowStateParam(context->m_BaseContext.m_Window, WINDOW_STATE_OPENED))
        {
            dmPlatform::SetWindowSize(context->m_BaseContext.m_Window, width, height);

            context->m_WindowWidth  = dmPlatform::GetWindowWidth(context->m_BaseContext.m_Window);
            context->m_WindowHeight = dmPlatform::GetWindowHeight(context->m_BaseContext.m_Window);

            SwapChainChanged(context, &context->m_WindowWidth, &context->m_WindowHeight, 0, 0);
#if ANDROID
            SyncAndroidVulkanWindowSize(context);
#endif
        }
    }

    void VulkanSetWindowSize(HContext _context, uint32_t width, uint32_t height)
    {
        VulkanContext* context = (VulkanContext*) _context;
        if (dmPlatform::GetWindowStateParam(context->m_BaseContext.m_Window, WINDOW_STATE_OPENED))
        {
            context->m_BaseContext.m_Width  = width;
            context->m_BaseContext.m_Height = height;
            VulkanResizeWindow(_context, width, height);
        }
    }
}
