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

#include <dlib/math.h>
#include <dlib/array.h>
#include <dlib/log.h>
#include <dlib/time.h>

#include "graphics_vulkan_defines.h"
#include "graphics_vulkan_private.h"

namespace dmGraphics
{
    VkSurfaceFormatKHR SelectSwapChainSurfaceFormat(const dmArray<VkSurfaceFormatKHR>& formats, const VkSurfaceFormatKHR* current)
    {
        assert(formats.Size() > 0);
        const VkSurfaceFormatKHR& first = formats[0];
        if (first.format == VK_FORMAT_UNDEFINED)
        {
            // The surface accepts any format in this color space.
            VkSurfaceFormatKHR selected = { current ? current->format : VK_FORMAT_B8G8R8A8_UNORM, first.colorSpace };
            return selected;
        }

        if (current)
        {
            for (uint32_t i = 0; i < formats.Size(); ++i)
            {
                if (formats[i].format == current->format && formats[i].colorSpace == current->colorSpace)
                {
                    return *current;
                }
            }
        }

        for (uint32_t i = 0; i < formats.Size(); ++i)
        {
            const VkSurfaceFormatKHR& candidate = formats[i];
            if (candidate.colorSpace == VK_COLOR_SPACE_SRGB_NONLINEAR_KHR &&
                (candidate.format == VK_FORMAT_R8G8B8A8_UNORM || candidate.format == VK_FORMAT_B8G8R8A8_UNORM ||
                 candidate.format == VK_FORMAT_A8B8G8R8_UNORM_PACK32))
            {
                return candidate;
            }
        }

        return first;
    }

    static void DestroyVkSwapChain(const VkDevice vk_device, const VkSwapchainKHR vk_swap_chain, const dmArray<VkImageView>& vk_image_views)
    {
        if (vk_swap_chain != VK_NULL_HANDLE)
        {
            for (uint32_t i=0; i < vk_image_views.Size(); i++)
            {
                vkDestroyImageView(vk_device, vk_image_views[i], 0);
            }
            vkDestroySwapchainKHR(vk_device, vk_swap_chain, 0);
        }
    }

    SwapChain::SwapChain(const VkSurfaceKHR surface, VkSampleCountFlagBits vk_sample_flag,
        const SwapChainCapabilities& capabilities, const QueueFamily queueFamily, VulkanTexture* resolveTexture,
        PFN_vkWaitForPresentKHR wait_for_present)
        : m_ResolveTexture(resolveTexture)
        , m_Surface(surface)
        , m_QueueFamily(queueFamily)
        , m_SurfaceFormat(SelectSwapChainSurfaceFormat(capabilities.m_SurfaceFormats, 0))
        , m_SwapChain(VK_NULL_HANDLE)
        , m_SampleCountFlag(vk_sample_flag)
        , m_WaitForPresent(wait_for_present)
        , m_LastPresentId(0)
    {
    }

    void SwapChain::RetireLastPresent(VkDevice device)
    {
        if (m_WaitForPresent == 0 || m_SwapChain == VK_NULL_HANDLE || m_LastPresentId == 0)
        {
            return;
        }

        // A wait can no longer make progress after the native window is destroyed.
        // Consume this ID even on failure so the second teardown path never waits again.
        uint64_t id = m_LastPresentId;
        m_LastPresentId = 0;
        VkResult res = m_WaitForPresent(device, m_SwapChain, id, UINT64_MAX);
        if (res != VK_SUCCESS)
        {
            dmLogWarning("Failed to wait for the last swapchain present (%d).", res);
        }
    }

    VkResult SwapChain::Advance(VkDevice vk_device, VkSemaphore vk_image_available)
    {
        uint32_t image_ix;
        VkResult res = vkAcquireNextImageKHR(vk_device, m_SwapChain, UINT64_MAX,
            vk_image_available, VK_NULL_HANDLE, &image_ix);
        if (res == VK_SUCCESS || res == VK_SUBOPTIMAL_KHR)
        {
            m_ImageIndex = (uint8_t) image_ix;
        }
        return res;
    }

    VkResult SwapChain::Present(LogicalDevice* device, VkFence submit_fence)
    {
        uint32_t image_index = m_ImageIndex;
        SwapChainImageSync& sync = m_ImageSync[image_index];
        VkPresentInfoKHR info = {};
        info.sType = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR;
        info.waitSemaphoreCount = sync.m_RenderFinished ? 1 : 0;
        info.pWaitSemaphores = &sync.m_RenderFinished;
        info.swapchainCount = 1;
        info.pSwapchains = &m_SwapChain;
        info.pImageIndices = &image_index;

        VkSwapchainPresentFenceInfoEXT fence_info = {};
        VkPresentIdKHR id_info = {};
        uint64_t present_id = 0;
        if (!sync.m_RenderFinished)
        {
            // Legacy Wayland drivers cannot fence a present, and a hidden surface may never be displayed.
            // Finish rendering before handing the buffer to Wayland so WSI retains no engine semaphore.
            VkResult res = vkWaitForFences(device->m_Device, 1, &submit_fence, VK_TRUE, UINT64_MAX);
            if (res != VK_SUCCESS)
            {
                return res;
            }
        }
        else if (sync.m_PresentFence)
        {
            if (sync.m_PresentPending)
            {
                VkResult res = vkWaitForFences(device->m_Device, 1, &sync.m_PresentFence, VK_TRUE, UINT64_MAX);
                if (res != VK_SUCCESS)
                {
                    return res;
                }

                res = vkResetFences(device->m_Device, 1, &sync.m_PresentFence);
                if (res != VK_SUCCESS)
                {
                    return res;
                }
            }

            fence_info.sType = VK_STRUCTURE_TYPE_SWAPCHAIN_PRESENT_FENCE_INFO_EXT;
            fence_info.swapchainCount = 1;
            fence_info.pFences = &sync.m_PresentFence;
            info.pNext = &fence_info;
        }
        else if (m_WaitForPresent)
        {
            present_id = m_LastPresentId + 1;
            id_info.sType = VK_STRUCTURE_TYPE_PRESENT_ID_KHR;
            id_info.swapchainCount = 1;
            id_info.pPresentIds = &present_id;
            info.pNext = &id_info;
        }

        VkResult res = QueuePresent(device, &info);
        if (sync.m_PresentFence)
        {
            // WSI still enqueues the semaphore wait when the presentation engine rejects a surface.
            sync.m_PresentPending = res == VK_SUCCESS || res == VK_SUBOPTIMAL_KHR ||
                                    res == VK_ERROR_OUT_OF_DATE_KHR || res == VK_ERROR_SURFACE_LOST_KHR;
        }
        else if (present_id && (res == VK_SUCCESS || res == VK_SUBOPTIMAL_KHR))
        {
            m_LastPresentId = present_id;
        }

        return res;
    }

    static void DestroyPresentResources(VkDevice device, SwapChain* swap_chain, VkSwapchainKHR handle)
    {
        for (uint32_t i = 0; i < swap_chain->m_ImageSync.Size(); ++i)
        {
            const SwapChainImageSync& sync = swap_chain->m_ImageSync[i];
            if (sync.m_PresentPending)
            {
                VkResult res = vkWaitForFences(device, 1, &sync.m_PresentFence, VK_TRUE, UINT64_MAX);
                // A failed host wait leaves the presentation pending. Keep its handles alive until completion or device loss.
                while (res != VK_SUCCESS && res != VK_ERROR_DEVICE_LOST)
                {
                    dmTime::Sleep(1000);
                    res = vkGetFenceStatus(device, sync.m_PresentFence);
                }
            }

            vkDestroyFence(device, sync.m_PresentFence, 0);
            vkDestroySemaphore(device, sync.m_RenderFinished, 0);
        }

        swap_chain->m_ImageSync.SetSize(0);
        DestroyVkSwapChain(device, handle, swap_chain->m_ImageViews);
    }

    bool SwapChain::HasMultiSampling()
    {
        return m_SampleCountFlag > VK_SAMPLE_COUNT_1_BIT;
    }

    VkExtent2D GetSwapChainExtent(const VkSurfaceCapabilitiesKHR& capabilities, uint32_t width, uint32_t height)
    {
        if (!capabilities.maxImageExtent.width || !capabilities.maxImageExtent.height)
        {
            VkExtent2D extent = { 0, 0 };
            return extent;
        }

        if (capabilities.currentExtent.width != UINT32_MAX && capabilities.currentExtent.height != UINT32_MAX)
        {
            return capabilities.currentExtent;
        }

        VkExtent2D extent = {
            dmMath::Clamp(width, capabilities.minImageExtent.width, capabilities.maxImageExtent.width),
            dmMath::Clamp(height, capabilities.minImageExtent.height, capabilities.maxImageExtent.height)
        };
        return extent;
    }

    static uint32_t GetSwapChainImageCount(const VkSurfaceCapabilitiesKHR& capabilities)
    {
        // Request one spare image when possible. A maximum of zero means there is no upper limit.
        uint32_t count = capabilities.minImageCount + 1;
        return capabilities.maxImageCount ? dmMath::Min(count, capabilities.maxImageCount) : count;
    }

    static VkImageUsageFlags GetSwapChainImageUsage(const VkSurfaceCapabilitiesKHR& capabilities)
    {
        return VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT |
               (capabilities.supportedUsageFlags & VK_IMAGE_USAGE_TRANSFER_SRC_BIT);
    }

    static VkCompositeAlphaFlagBitsKHR GetSwapChainCompositeAlpha(const VkSurfaceCapabilitiesKHR& capabilities)
    {
        const VkCompositeAlphaFlagBitsKHR modes[] = {
            VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR,
            VK_COMPOSITE_ALPHA_PRE_MULTIPLIED_BIT_KHR,
            VK_COMPOSITE_ALPHA_POST_MULTIPLIED_BIT_KHR,
            VK_COMPOSITE_ALPHA_INHERIT_BIT_KHR,
        };
        for (uint32_t i = 0; i < DM_ARRAY_SIZE(modes); ++i)
        {
            if (capabilities.supportedCompositeAlpha & modes[i])
            {
                return modes[i];
            }
        }
        return VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
    }

    static VkSurfaceTransformFlagBitsKHR GetSwapChainPreTransform(const VkSurfaceCapabilitiesKHR& capabilities)
    {
#if defined(ANDROID)
        return VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR;
#else
        return (capabilities.supportedTransforms & VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR) ?
               VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR : capabilities.currentTransform;
#endif
    }

    bool SwapChainSurfaceSettingsMatch(const VkSurfaceCapabilitiesKHR& a, const VkSurfaceCapabilitiesKHR& b)
    {
        return GetSwapChainImageCount(a) == GetSwapChainImageCount(b) &&
               GetSwapChainImageUsage(a) == GetSwapChainImageUsage(b) &&
               GetSwapChainCompositeAlpha(a) == GetSwapChainCompositeAlpha(b) &&
               GetSwapChainPreTransform(a) == GetSwapChainPreTransform(b);
    }

    VkResult UpdateSwapChain(PhysicalDevice* physicalDevice, LogicalDevice* logicalDevice,
        uint32_t* wantedWidth, uint32_t* wantedHeight,
        bool wantVSync, SwapChainCapabilities& capabilities, SwapChain* swapChain, SwapChainPresentSync present_sync)
    {
        VkSwapchainKHR vk_old_swap_chain    = swapChain->m_SwapChain;
        VkDevice vk_device                  = logicalDevice->m_Device;
        VkPhysicalDevice vk_physical_device = physicalDevice->m_Device;
        VkPresentModeKHR vk_present_mode    = VK_PRESENT_MODE_FIFO_KHR;

        if (!wantVSync)
        {
            for (uint32_t i=0; i < capabilities.m_PresentModes.Size(); i++)
            {
                VkPresentModeKHR vk_present_mode_candidate = capabilities.m_PresentModes[i];

                if (vk_present_mode_candidate == VK_PRESENT_MODE_MAILBOX_KHR)
                {
                    vk_present_mode = vk_present_mode_candidate;
                    break;
                }
                else if (vk_present_mode_candidate == VK_PRESENT_MODE_IMMEDIATE_KHR)
                {
                    vk_present_mode = vk_present_mode_candidate;
                }
            }
        }

        VkExtent2D vk_extent = GetSwapChainExtent(capabilities.m_SurfaceCapabilities, *wantedWidth, *wantedHeight);
        if (!vk_extent.width || !vk_extent.height)
        {
            return VK_NOT_READY;
        }

        *wantedWidth  = vk_extent.width;
        *wantedHeight = vk_extent.height;

        VkSwapchainCreateInfoKHR vk_swap_chain_create_info;
        memset((void*)&vk_swap_chain_create_info, 0, sizeof(vk_swap_chain_create_info));

        vk_swap_chain_create_info.sType   = VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR;
        vk_swap_chain_create_info.surface = swapChain->m_Surface;

        vk_swap_chain_create_info.minImageCount    = GetSwapChainImageCount(capabilities.m_SurfaceCapabilities);
        vk_swap_chain_create_info.imageFormat      = swapChain->m_SurfaceFormat.format;
        vk_swap_chain_create_info.imageColorSpace  = swapChain->m_SurfaceFormat.colorSpace;
        vk_swap_chain_create_info.imageExtent      = vk_extent;

        // imageArrayLayers: the number of views in a multiview/stereo surface.
        // For non-stereoscopic-3D applications, this value is 1
        vk_swap_chain_create_info.imageArrayLayers = 1;
        vk_swap_chain_create_info.imageUsage       = GetSwapChainImageUsage(capabilities.m_SurfaceCapabilities);

         // Move queue indices over to uint32_t array
        uint32_t queue_family_indices[2] = {(uint32_t) swapChain->m_QueueFamily.m_GraphicsQueueIx, (uint32_t) swapChain->m_QueueFamily.m_PresentQueueIx};

        // If we have different queues for the different types, we just stick with
        // concurrent mode. An option here would be to do ownership transfers:
        // https://www.khronos.org/registry/vulkan/specs/1.1-extensions/html/vkspec.html#synchronization-queue-transfers
        if (swapChain->m_QueueFamily.m_GraphicsQueueIx != swapChain->m_QueueFamily.m_PresentQueueIx)
        {
            vk_swap_chain_create_info.imageSharingMode      = VK_SHARING_MODE_CONCURRENT;
            vk_swap_chain_create_info.queueFamilyIndexCount = 2;
            vk_swap_chain_create_info.pQueueFamilyIndices   = queue_family_indices;
        }
        else
        {
            // This mode is best for performance and can be used with no penality
            // if we are using the same queue for everything.
            vk_swap_chain_create_info.imageSharingMode = VK_SHARING_MODE_EXCLUSIVE;
        }

        vk_swap_chain_create_info.preTransform   = GetSwapChainPreTransform(capabilities.m_SurfaceCapabilities);
        vk_swap_chain_create_info.compositeAlpha = GetSwapChainCompositeAlpha(capabilities.m_SurfaceCapabilities);
        vk_swap_chain_create_info.presentMode    = vk_present_mode;
        vk_swap_chain_create_info.clipped        = VK_TRUE;
        vk_swap_chain_create_info.oldSwapchain   = vk_old_swap_chain;

        VkSwapchainKHR new_swap_chain = VK_NULL_HANDLE;
        VkResult res = vkCreateSwapchainKHR(vk_device, &vk_swap_chain_create_info, 0, &new_swap_chain);
        if (res != VK_SUCCESS)
        {
            return res;
        }

        if (vk_old_swap_chain != VK_NULL_HANDLE)
        {
            DestroySwapChain(vk_device, swapChain);
        }

        swapChain->m_SwapChain = new_swap_chain;
        swapChain->m_ImageViews.SetSize(0);
        swapChain->m_ImageSync.SetSize(0);
        swapChain->m_Images.SetSize(0);
        uint32_t swap_chain_image_count = 0;
        res = vkGetSwapchainImagesKHR(vk_device, swapChain->m_SwapChain, &swap_chain_image_count, 0);
        if (res != VK_SUCCESS)
        {
            return res;
        }

        swapChain->m_Images.SetCapacity(swap_chain_image_count);
        swapChain->m_Images.SetSize(swap_chain_image_count);

        res = vkGetSwapchainImagesKHR(vk_device, swapChain->m_SwapChain, &swap_chain_image_count, swapChain->m_Images.Begin());
        if (res != VK_SUCCESS)
        {
            return res;
        }

        swapChain->m_Images.SetSize(swap_chain_image_count);

        swapChain->m_ImageExtent = vk_extent;
        swapChain->m_ImageIndex  = 0;
        swapChain->m_LastPresentId = 0;

        swapChain->m_ImageViews.SetCapacity(swap_chain_image_count);
        swapChain->m_ImageSync.SetCapacity(swap_chain_image_count);

        if (swapChain->HasMultiSampling())
        {
            VkResult res = CreateTexture(vk_physical_device, vk_device,
                vk_extent.width, vk_extent.height, 1, 1, 1,
                swapChain->m_SampleCountFlag,
                swapChain->m_SurfaceFormat.format,
                VK_IMAGE_TILING_OPTIMAL,
                VK_IMAGE_USAGE_TRANSIENT_ATTACHMENT_BIT | VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT,
                VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT,
                VK_IMAGE_ASPECT_COLOR_BIT,
                swapChain->m_ResolveTexture);
            if (res != VK_SUCCESS)
            {
                return res;
            }

            res = TransitionImageLayout(logicalDevice, swapChain->m_ResolveTexture,
                VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
            if (res != VK_SUCCESS)
            {
                return res;
            }
        }

        for (uint32_t i=0; i < swap_chain_image_count; i++)
        {
            VkImageViewCreateInfo vk_create_info_image_view;
            memset((void*)&vk_create_info_image_view, 0, sizeof(vk_create_info_image_view));

            vk_create_info_image_view.sType        = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
            vk_create_info_image_view.viewType     = VK_IMAGE_VIEW_TYPE_2D;
            vk_create_info_image_view.image        = swapChain->m_Images[i];
            vk_create_info_image_view.format       = swapChain->m_SurfaceFormat.format;
            vk_create_info_image_view.components.r = VK_COMPONENT_SWIZZLE_IDENTITY;
            vk_create_info_image_view.components.g = VK_COMPONENT_SWIZZLE_IDENTITY;
            vk_create_info_image_view.components.b = VK_COMPONENT_SWIZZLE_IDENTITY;
            vk_create_info_image_view.components.a = VK_COMPONENT_SWIZZLE_IDENTITY;

            vk_create_info_image_view.subresourceRange.aspectMask     = VK_IMAGE_ASPECT_COLOR_BIT;
            vk_create_info_image_view.subresourceRange.baseMipLevel   = 0;
            vk_create_info_image_view.subresourceRange.levelCount     = 1;
            vk_create_info_image_view.subresourceRange.baseArrayLayer = 0;
            vk_create_info_image_view.subresourceRange.layerCount     = 1;

            VkImageView image_view;
            res = vkCreateImageView(vk_device, &vk_create_info_image_view, 0, &image_view);
            if (res != VK_SUCCESS)
            {
                return res;
            }

            swapChain->m_ImageViews.Push(image_view);
            SwapChainImageSync sync = {};
            swapChain->m_ImageSync.Push(sync);
            if (present_sync != PRESENT_SYNC_HOST)
            {
                VkSemaphoreCreateInfo semaphore_create_info = {};
                semaphore_create_info.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO;
                VkSemaphore semaphore;
                res = vkCreateSemaphore(vk_device, &semaphore_create_info, 0, &semaphore);
                if (res != VK_SUCCESS)
                {
                    return res;
                }
                swapChain->m_ImageSync[i].m_RenderFinished = semaphore;
            }

            if (present_sync == PRESENT_SYNC_FENCE)
            {
                VkFenceCreateInfo fence_info = {};
                fence_info.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
                VkFence fence;
                res = vkCreateFence(vk_device, &fence_info, 0, &fence);
                if (res != VK_SUCCESS)
                {
                    return res;
                }
                swapChain->m_ImageSync[i].m_PresentFence = fence;
            }
        }

        return VK_SUCCESS;
    }

    void DestroySwapChain(VkDevice vk_device, SwapChain* swapChain)
    {
        assert(swapChain);
        swapChain->RetireLastPresent(vk_device);
        DestroyPresentResources(vk_device, swapChain, swapChain->m_SwapChain);
        swapChain->m_ImageViews.SetSize(0);
        swapChain->m_Images.SetSize(0);
        DestroyTexture(vk_device, &swapChain->m_ResolveTexture->m_Handle);
        DestroyDeviceBufferAllocation(vk_device, &swapChain->m_ResolveTexture->m_DeviceBuffer.m_Allocation);
        swapChain->m_ResolveTexture->m_ImageLayout[0] = VK_IMAGE_LAYOUT_UNDEFINED;

        swapChain->m_SwapChain = VK_NULL_HANDLE;
        swapChain->m_LastPresentId = 0;
    }

    VkResult GetSwapChainSurfaceFormats(VkPhysicalDevice device, VkSurfaceKHR surface, dmArray<VkSurfaceFormatKHR>& formats)
    {
        uint32_t count = 0;
        VkResult res = vkGetPhysicalDeviceSurfaceFormatsKHR(device, surface, &count, 0);
        if (res != VK_SUCCESS || count == 0)
        {
            return res == VK_SUCCESS ? VK_NOT_READY : res;
        }

        if (formats.Capacity() < count)
        {
            formats.SetCapacity(count);
        }
        formats.SetSize(count);
        res = vkGetPhysicalDeviceSurfaceFormatsKHR(device, surface, &count, formats.Begin());
        if (res == VK_SUCCESS)
        {
            formats.SetSize(count);
            if (count == 0)
            {
                return VK_NOT_READY;
            }
        }
        return res;
    }

    VkResult GetSwapChainCapabilities(VkPhysicalDevice vk_device, const VkSurfaceKHR surface, SwapChainCapabilities& capabilities,
                                      const VkSurfaceCapabilitiesKHR* surface_capabilities)
    {
        uint32_t present_modes_count = 0;
        VkResult result;

        if (surface_capabilities)
        {
            capabilities.m_SurfaceCapabilities = *surface_capabilities;
        }
        else
        {
            result = vkGetPhysicalDeviceSurfaceCapabilitiesKHR(vk_device, surface, &capabilities.m_SurfaceCapabilities);
            if (result != VK_SUCCESS)
            {
                return result;
            }
        }

        result = GetSwapChainSurfaceFormats(vk_device, surface, capabilities.m_SurfaceFormats);
        if (result != VK_SUCCESS)
        {
            return result;
        }

        result = vkGetPhysicalDeviceSurfacePresentModesKHR(vk_device, surface, &present_modes_count, 0);
        if (result != VK_SUCCESS)
        {
            return result;
        }

        if (present_modes_count > 0)
        {
            capabilities.m_PresentModes.SetCapacity(present_modes_count);
            capabilities.m_PresentModes.SetSize(present_modes_count);
            result = vkGetPhysicalDeviceSurfacePresentModesKHR(vk_device, surface, &present_modes_count, capabilities.m_PresentModes.Begin());
            if (result != VK_SUCCESS)
            {
                return result;
            }

            capabilities.m_PresentModes.SetSize(present_modes_count);
        }

        return VK_SUCCESS;
    }
}
