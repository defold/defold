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

#ifndef DM_WINDOW_VULKAN_PRIVATE_H
#define DM_WINDOW_VULKAN_PRIVATE_H

#include <vulkan/vulkan.h>
#include <dlib/array.h>
#include <string.h>
#include "window.h"

namespace dmPlatform
{
    static inline VkResult CheckVulkanWindowSurface(VkInstance instance, const WindowCreateParams* params, VkSurfaceKHR* surface)
    {
        if (!surface)
        {
            return VK_ERROR_INITIALIZATION_FAILED;
        }

        *surface = VK_NULL_HANDLE;
        if (!instance || !params)
        {
            return VK_ERROR_INITIALIZATION_FAILED;
        }

        if (params->m_GraphicsApi == WINDOW_GRAPHICS_API_OPENGL || params->m_GraphicsApi == WINDOW_GRAPHICS_API_OPENGLES)
        {
            return VK_ERROR_NATIVE_WINDOW_IN_USE_KHR;
        }

        return VK_SUCCESS;
    }

    static inline bool HasVulkanExtension(const dmArray<VkExtensionProperties>& props, const char* name)
    {
        for (uint32_t i = 0; i < props.Size(); ++i)
        {
            if (!strcmp(props[i].extensionName, name))
            {
                return true;
            }
        }

        return false;
    }

    static inline bool GetVulkanInstanceExtensions(PFN_vkGetInstanceProcAddr loader, dmArray<VkExtensionProperties>& props)
    {
        PFN_vkEnumerateInstanceExtensionProperties enumerate = (PFN_vkEnumerateInstanceExtensionProperties)(loader ? loader(VK_NULL_HANDLE, "vkEnumerateInstanceExtensionProperties") : 0);
        if (!enumerate)
        {
            return false;
        }

        uint32_t count = 0;
        VkResult result;
        do
        {
            if (enumerate(0, &count, 0) != VK_SUCCESS || !count)
            {
                return false;
            }

            props.EnsureSize(count);
            result = enumerate(0, &count, props.Begin());
        } while (result == VK_INCOMPLETE);

        if (result != VK_SUCCESS)
        {
            return false;
        }

        props.SetSize(count);
        return true;
    }

}

#endif
