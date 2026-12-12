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

#import <QuartzCore/QuartzCore.h>
#define VK_USE_PLATFORM_METAL_EXT
#include <vulkan/vulkan.h>
#include <jc_test/jc_test.h>
#include <string.h>
#include "../platform_window_vulkan.h"

static NSHashTable* g_SurfaceLayers;

static VKAPI_ATTR VkResult VKAPI_CALL CreateMetalSurface(VkInstance, const VkMetalSurfaceCreateInfoEXT* info,
                                                         const VkAllocationCallbacks*, VkSurfaceKHR* surface)
{
    [g_SurfaceLayers addObject:(CAMetalLayer*)info->pLayer];
    *surface = (VkSurfaceKHR)1;
    return VK_SUCCESS;
}

static VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL MetalSurfaceLoader(VkInstance, const char* name)
{
    return strcmp(name, "vkCreateMetalSurfaceEXT") == 0 ? (PFN_vkVoidFunction)CreateMetalSurface : 0;
}

// Closing a Vulkan window must release its Metal layer before the caller drains its autorelease pool.
TEST(App, VulkanWindowReleasesMetalLayer)
{
    @autoreleasepool
    {
        WindowCreateParams params;
        WindowCreateParamsInitialize(&params);
        params.m_GraphicsApi = WINDOW_GRAPHICS_API_VULKAN;
        params.m_Hidden = true;
        HWindow window = dmPlatform::NewWindow();
        ASSERT_EQ(WINDOW_RESULT_OK, dmPlatform::OpenWindow(window, params));

        g_SurfaceLayers = [NSHashTable weakObjectsHashTable];
        dmPlatform::VulkanSetLoader(MetalSurfaceLoader);
        VkSurfaceKHR surface = VK_NULL_HANDLE;
        VkResult result = dmPlatform::VulkanCreateWindowSurface((VkInstance)1, window, &surface);
        dmPlatform::VulkanSetLoader(0);
        EXPECT_EQ(VK_SUCCESS, result);
        EXPECT_EQ((NSUInteger)1, g_SurfaceLayers.count);

        dmPlatform::CloseWindow(window);
        [CATransaction flush];
        dmPlatform::PollEvents(window);
        EXPECT_EQ((NSUInteger)0, g_SurfaceLayers.allObjects.count);
        g_SurfaceLayers = nil;
        dmPlatform::DeleteWindow(window);
    }
}
