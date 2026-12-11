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

#include "window_macos.h"
#import <QuartzCore/CAMetalLayer.h>
#define VK_USE_PLATFORM_METAL_EXT
#define VK_USE_PLATFORM_MACOS_MVK
#include <vulkan/vulkan.h>
#include "../platform_window_vulkan.h"
#include "../window_vulkan_private.h"

namespace dmPlatform
{
    static PFN_vkGetInstanceProcAddr g_VulkanLoader = vkGetInstanceProcAddr;

    void VulkanSetLoader(PFN_vkGetInstanceProcAddr get_instance_proc_addr)
    {
        g_VulkanLoader = get_instance_proc_addr ? get_instance_proc_addr : vkGetInstanceProcAddr;
    }

    const char** VulkanGetRequiredInstanceExtensions(uint32_t* count)
    {
        static const char* metal[] = { VK_KHR_SURFACE_EXTENSION_NAME, VK_EXT_METAL_SURFACE_EXTENSION_NAME };
        static const char* macos[] = { VK_KHR_SURFACE_EXTENSION_NAME, VK_MVK_MACOS_SURFACE_EXTENSION_NAME };
        *count = 0;
        dmArray<VkExtensionProperties> properties;
        if (!GetVulkanInstanceExtensions(g_VulkanLoader, properties) || !HasVulkanExtension(properties, metal[0]))
        {
            return 0;
        }

        if (HasVulkanExtension(properties, metal[1]))
        {
            *count = 2;
            return metal;
        }

        if (HasVulkanExtension(properties, macos[1]))
        {
            *count = 2;
            return macos;
        }

        return 0;
    }

    VkResult VulkanCreateWindowSurface(VkInstance instance, HWindow window, VkSurfaceKHR* surface)
    {
        VkResult result = CheckVulkanWindowSurface(instance, window && window->m_View ? &window->m_Params : 0, surface);
        if (result != VK_SUCCESS)
        {
            return result;
        }

        @autoreleasepool
        {
            PFN_vkCreateMetalSurfaceEXT create_metal = (PFN_vkCreateMetalSurfaceEXT)g_VulkanLoader(instance, "vkCreateMetalSurfaceEXT");
            NSView* view = window->m_View;
            CAMetalLayer* layer = [CAMetalLayer layer];
            layer.contentsScale = window->m_Scale;
            layer.drawableSize = window->m_DrawableSize;
            view.layer = layer;
            view.wantsLayer = YES;
            if (create_metal)
            {
                VkMetalSurfaceCreateInfoEXT info = {};
                info.sType = VK_STRUCTURE_TYPE_METAL_SURFACE_CREATE_INFO_EXT;
                info.pLayer = layer;
                return create_metal(instance, &info, 0, surface);
            }

            PFN_vkCreateMacOSSurfaceMVK create_macos = (PFN_vkCreateMacOSSurfaceMVK)g_VulkanLoader(instance, "vkCreateMacOSSurfaceMVK");
            if (!create_macos)
            {
                return VK_ERROR_EXTENSION_NOT_PRESENT;
            }

            VkMacOSSurfaceCreateInfoMVK info = {};
            info.sType = VK_STRUCTURE_TYPE_MACOS_SURFACE_CREATE_INFO_MVK;
            info.pView = view;
            return create_macos(instance, &info, 0, surface);
        }
    }

}
