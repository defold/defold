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

#ifndef DM_PLATFORM_WINDOW_VULKAN_H
#define DM_PLATFORM_WINDOW_VULKAN_H

#include "window.hpp"

namespace dmPlatform
{
    VkResult     VulkanCreateWindowSurface(VkInstance instance, HWindow window, VkSurfaceKHR* surface_out);
    // Returns a borrowed list, or null with count zero when the backend cannot present a Vulkan surface.
    const char** VulkanGetRequiredInstanceExtensions(uint32_t* count);
    void         VulkanSetLoader(PFN_vkGetInstanceProcAddr get_instance_proc_addr);
#if defined(DM_PLATFORM_LINUX)
    // Wayland's surface and the X11 display connection must outlive the swapchain.
    const bool VULKAN_RELEASE_SWAP_CHAIN_ON_WINDOW_CLOSE = true;

    // Use the display connection that will create this window's surface.
    const char** VulkanGetRequiredInstanceExtensions(HWindow window, uint32_t* count);
    bool         VulkanIsSurfaceUnmapped(HWindow window);
#else
    const bool VULKAN_RELEASE_SWAP_CHAIN_ON_WINDOW_CLOSE = false;

    inline bool VulkanIsSurfaceUnmapped(HWindow)
    {
        return false;
    }

#endif
}

#endif // DM_PLATFORM_WINDOW_VULKAN_H
