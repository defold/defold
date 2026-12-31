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
#include <stdlib.h>
#include <string.h>
#include "../platform_window_win32.h"
#define VK_NO_PROTOTYPES
#define VK_USE_PLATFORM_WIN32_KHR
#include <vulkan/vulkan.h>
#include "../platform_window_vulkan.h"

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

static HWND g_SurfaceWindow;
static HINSTANCE g_SurfaceInstance;

static VkResult VKAPI_CALL RecordSurface(VkInstance, const VkWin32SurfaceCreateInfoKHR* info, const VkAllocationCallbacks*, VkSurfaceKHR* surface)
{
    g_SurfaceWindow = info->hwnd;
    g_SurfaceInstance = info->hinstance;
    *surface = (VkSurfaceKHR)1;
    return VK_SUCCESS;
}

static PFN_vkVoidFunction VKAPI_CALL SurfaceLoader(VkInstance, const char* name)
{
    return strcmp(name, "vkCreateWin32SurfaceKHR") == 0 ? (PFN_vkVoidFunction)RecordSurface : 0;
}

// Verify the exact HWND and module passed to Vulkan without depending on an installed GPU driver.
TEST(Win32Desktop, VulkanWindowSurface)
{
    VkSurfaceKHR surface = VK_NULL_HANDLE;
    EXPECT_EQ(VK_ERROR_INITIALIZATION_FAILED, dmPlatform::VulkanCreateWindowSurface(VK_NULL_HANDLE, 0, &surface));
    HWindow window = dmPlatform::NewWindow();
    WindowCreateParams params;
    WindowCreateParamsInitialize(&params);
    params.m_GraphicsApi = WINDOW_GRAPHICS_API_VULKAN;
    params.m_Hidden = true;
    ASSERT_EQ(WINDOW_RESULT_OK, dmPlatform::OpenWindow(window, params));
    dmPlatform::VulkanSetLoader(SurfaceLoader);
    VkResult result = dmPlatform::VulkanCreateWindowSurface((VkInstance)1, window, &surface);
    dmPlatform::VulkanSetLoader(0);
    EXPECT_EQ(VK_SUCCESS, result);
    EXPECT_TRUE(surface != VK_NULL_HANDLE);
    EXPECT_EQ(dmPlatform::GetWindowsHWND(window), g_SurfaceWindow);
    EXPECT_EQ(GetModuleHandleW(0), g_SurfaceInstance);
    dmPlatform::CloseWindow(window);
    EXPECT_EQ(VK_ERROR_INITIALIZATION_FAILED, dmPlatform::VulkanCreateWindowSurface((VkInstance)1, window, &surface));
    EXPECT_TRUE(surface == VK_NULL_HANDLE);
    dmPlatform::DeleteWindow(window);
}
