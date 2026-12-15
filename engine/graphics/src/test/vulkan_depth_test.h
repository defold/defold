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

#ifndef DM_VULKAN_DEPTH_TEST_H
#define DM_VULKAN_DEPTH_TEST_H

#include "../vulkan/graphics_vulkan_private.h"

// Query the driver independently of render-target creation so an allocation failure still fails the test.
static bool SupportsSampledPackedDepthStencil(dmGraphics::HContext graphics_context, uint32_t size)
{
    const dmGraphics::VulkanContext* context = (dmGraphics::VulkanContext*) graphics_context;
    const VkFormat formats[] = { VK_FORMAT_D32_SFLOAT_S8_UINT, VK_FORMAT_D24_UNORM_S8_UINT, VK_FORMAT_D16_UNORM_S8_UINT };
    const VkImageTiling tilings[] = { VK_IMAGE_TILING_OPTIMAL, VK_IMAGE_TILING_LINEAR };
    const VkImageUsageFlags usage = VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
    PFN_vkGetPhysicalDeviceImageFormatProperties get_properties =
        (PFN_vkGetPhysicalDeviceImageFormatProperties) vkGetInstanceProcAddr(context->m_Instance, "vkGetPhysicalDeviceImageFormatProperties");
    for (uint32_t i = 0; i < DM_ARRAY_SIZE(formats); ++i)
    {
        for (uint32_t j = 0; j < DM_ARRAY_SIZE(tilings); ++j)
        {
            VkImageFormatProperties properties;
            if (get_properties(context->m_PhysicalDevice.m_Device, formats[i], VK_IMAGE_TYPE_2D, tilings[j], usage,
                               VK_IMAGE_CREATE_MUTABLE_FORMAT_BIT, &properties) == VK_SUCCESS &&
                (properties.sampleCounts & VK_SAMPLE_COUNT_1_BIT) && properties.maxExtent.width >= size && properties.maxExtent.height >= size)
            {
                return true;
            }
        }
    }

    return false;
}

#endif
