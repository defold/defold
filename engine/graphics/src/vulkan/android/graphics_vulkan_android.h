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

#ifndef DM_GRAPHICS_VULKAN_ANDROID_H
#define DM_GRAPHICS_VULKAN_ANDROID_H

#include <stdint.h>

#include <platform/window.hpp>
#include "../graphics_vulkan_private.h"

namespace dmGraphics
{
    static inline void NativeSyncWindowSize(VulkanContext* context)
    {
        const uint32_t width = context->m_SwapChain->m_ImageExtent.width;
        const uint32_t height = context->m_SwapChain->m_ImageExtent.height;

        // Android can report a rotation several frames before Vulkan updates currentExtent.
        // Keep checking even if the native size stays unchanged and presentation succeeds.
        const VkExtent2D& window = context->m_LastCheckedWindowExtent;
        const VkExtent2D& surface = context->m_SwapChainCapabilities.m_SurfaceCapabilities.currentExtent;
        if (!context->m_FixedSwapChainExtent.width && surface.width != UINT32_MAX && surface.height != UINT32_MAX &&
            ((window.width < window.height && width > height) || (window.width > window.height && width < height)))
        {
            context->m_SwapChainNeedsRecheck = 1;
        }

        context->m_WindowWidth = width;
        context->m_WindowHeight = height;

        if (dmPlatform::GetWindowWidth(context->m_BaseContext.m_Window) != width ||
            dmPlatform::GetWindowHeight(context->m_BaseContext.m_Window) != height)
        {
            dmPlatform::SetWindowSize(context->m_BaseContext.m_Window, width, height);
        }
    }

    void     AndroidVulkanBeginFrame(VulkanContext* context);
    VkResult AndroidVulkanHandleWindowSurfaceChange(VulkanContext* context, VkExtent2D& window_extent);
    bool     AndroidVulkanIsRecommended(const VkPhysicalDeviceProperties* physical_device_properties);
    void     DestroyAndroidWindowSurface(VkInstance instance, VkSurfaceKHR surface);
}

#endif // DM_GRAPHICS_VULKAN_ANDROID_H
