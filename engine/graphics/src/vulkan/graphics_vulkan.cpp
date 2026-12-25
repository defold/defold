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

#include <string.h>

#include <dlib/math.h>
#include <dlib/array.h>
#include <dlib/atomic.h>
#include <dlib/profile.h>
#include <dlib/dstrings.h>
#include <dlib/log.h>
#include <dlib/jobsystem.h>
#include <dlib/thread.h>
#include <dlib/time.h>

#include <dmsdk/vectormath/cpp/vectormath_aos.h>

#include "../graphics_private.h"
#include "../graphics_native.h"
#include "../graphics_adapter.h"
#include "graphics_vulkan_defines.h"
#include "graphics_vulkan_private.h"

#if ANDROID
#include "android/graphics_vulkan_android.h"
#endif

#include <platform/platform_window_vulkan.h>

#ifdef __MACH__
#include <vulkan/vulkan_metal.h>
#endif

DM_PROPERTY_EXTERN(rmtp_DrawCalls);
DM_PROPERTY_EXTERN(rmtp_DispatchCalls);

namespace dmGraphics
{
    static GraphicsAdapterFunctionTable VulkanRegisterFunctionTable();
    static bool                         VulkanIsSupported();
    static HContext                     VulkanGetContext();
    static GraphicsAdapter g_vulkan_adapter(ADAPTER_FAMILY_VULKAN);

    DM_REGISTER_GRAPHICS_ADAPTER(GraphicsAdapterVulkan, &g_vulkan_adapter, VulkanIsSupported, VulkanRegisterFunctionTable, VulkanGetContext, ADAPTER_FAMILY_PRIORITY_VULKAN);

    #define CHECK_VK_ERROR(result) \
    { \
        if(g_VulkanContext->m_BaseContext.m_VerifyGraphicsCalls && result != VK_SUCCESS) { \
            dmLogError("Vulkan Error (%s:%d) %s", __FILE__, __LINE__, VkResultToStr(result)); \
            assert(0); \
        } \
    }

    VulkanContext* g_VulkanContext = 0;

    struct VulkanAsyncBufferReadback
    {
        VulkanAsyncBufferReadback()
        : m_Buffer(VK_BUFFER_USAGE_TRANSFER_DST_BIT)
        {
        }

        VulkanContext* m_Context;
        DeviceBuffer   m_Buffer;
        uint64_t       m_FrameSerial;
        uint32_t       m_Size;
    };

    static VulkanTexture* VulkanNewTextureInternal(const TextureCreationParams& params);
    static void           VulkanSetTextureInternal(VulkanContext* context, VulkanTexture* texture, const TextureParams& params);
    static void           VulkanSetTextureParamsInternal(VulkanContext* context, VulkanTexture* texture, TextureFilter minfilter, TextureFilter magfilter, TextureWrap uwrap, TextureWrap vwrap, TextureWrap wwrap, float max_anisotropy);
    static void           CopyToTexture(VulkanContext* context, const TextureParams& params, bool useStageBuffer, uint32_t texDataSize, void* texDataPtr, VulkanTexture* textureOut);
    static VkFormat       GetVulkanFormatFromTextureFormat(TextureFormat format);
    static bool           EndRenderPass(VulkanContext* context);
    static void           BeginRenderPass(VulkanContext* context, HRenderTarget render_target);
    static void           VulkanSetRenderTarget(HContext context, HRenderTarget render_target, const RenderTargetBindingParams& params);

    #define DM_VK_RESULT_TO_STR_CASE(x) case x: return #x
    const char* VkResultToStr(VkResult res)
    {
        switch(res)
        {
            DM_VK_RESULT_TO_STR_CASE(VK_SUCCESS);
            DM_VK_RESULT_TO_STR_CASE(VK_NOT_READY);
            DM_VK_RESULT_TO_STR_CASE(VK_TIMEOUT);
            DM_VK_RESULT_TO_STR_CASE(VK_EVENT_SET);
            DM_VK_RESULT_TO_STR_CASE(VK_EVENT_RESET);
            DM_VK_RESULT_TO_STR_CASE(VK_INCOMPLETE);
            DM_VK_RESULT_TO_STR_CASE(VK_ERROR_OUT_OF_HOST_MEMORY);
            DM_VK_RESULT_TO_STR_CASE(VK_ERROR_OUT_OF_DEVICE_MEMORY);
            DM_VK_RESULT_TO_STR_CASE(VK_ERROR_INITIALIZATION_FAILED);
            DM_VK_RESULT_TO_STR_CASE(VK_ERROR_DEVICE_LOST);
            DM_VK_RESULT_TO_STR_CASE(VK_ERROR_MEMORY_MAP_FAILED);
            DM_VK_RESULT_TO_STR_CASE(VK_ERROR_LAYER_NOT_PRESENT);
            DM_VK_RESULT_TO_STR_CASE(VK_ERROR_EXTENSION_NOT_PRESENT);
            DM_VK_RESULT_TO_STR_CASE(VK_ERROR_FEATURE_NOT_PRESENT);
            DM_VK_RESULT_TO_STR_CASE(VK_ERROR_INCOMPATIBLE_DRIVER);
            DM_VK_RESULT_TO_STR_CASE(VK_ERROR_TOO_MANY_OBJECTS);
            DM_VK_RESULT_TO_STR_CASE(VK_ERROR_FORMAT_NOT_SUPPORTED);
            DM_VK_RESULT_TO_STR_CASE(VK_ERROR_FRAGMENTED_POOL);
            DM_VK_RESULT_TO_STR_CASE(VK_ERROR_OUT_OF_POOL_MEMORY);
            DM_VK_RESULT_TO_STR_CASE(VK_ERROR_INVALID_EXTERNAL_HANDLE);
            DM_VK_RESULT_TO_STR_CASE(VK_ERROR_SURFACE_LOST_KHR);
            DM_VK_RESULT_TO_STR_CASE(VK_ERROR_NATIVE_WINDOW_IN_USE_KHR);
            DM_VK_RESULT_TO_STR_CASE(VK_SUBOPTIMAL_KHR);
            DM_VK_RESULT_TO_STR_CASE(VK_ERROR_OUT_OF_DATE_KHR);
            DM_VK_RESULT_TO_STR_CASE(VK_ERROR_INCOMPATIBLE_DISPLAY_KHR);
            DM_VK_RESULT_TO_STR_CASE(VK_ERROR_VALIDATION_FAILED_EXT);
            DM_VK_RESULT_TO_STR_CASE(VK_ERROR_INVALID_SHADER_NV);
            DM_VK_RESULT_TO_STR_CASE(VK_ERROR_INVALID_DRM_FORMAT_MODIFIER_PLANE_LAYOUT_EXT);
            DM_VK_RESULT_TO_STR_CASE(VK_ERROR_FRAGMENTATION_EXT);
            DM_VK_RESULT_TO_STR_CASE(VK_ERROR_NOT_PERMITTED_EXT);
            DM_VK_RESULT_TO_STR_CASE(VK_ERROR_INVALID_DEVICE_ADDRESS_EXT);
            DM_VK_RESULT_TO_STR_CASE(VK_ERROR_FULL_SCREEN_EXCLUSIVE_MODE_LOST_EXT);
            DM_VK_RESULT_TO_STR_CASE(VK_RESULT_MAX_ENUM);
            default: break;
        }

        return "UNKNOWN_ERROR";
    }
    #undef DM_VK_RESULT_TO_STR_CASE

    static const char* VkPhysicalDeviceTypeToStr(VkPhysicalDeviceType device_type)
    {
        switch (device_type)
        {
            case VK_PHYSICAL_DEVICE_TYPE_OTHER:          return "other";
            case VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU: return "integrated_gpu";
            case VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU:   return "discrete_gpu";
            case VK_PHYSICAL_DEVICE_TYPE_VIRTUAL_GPU:    return "virtual_gpu";
            case VK_PHYSICAL_DEVICE_TYPE_CPU:            return "cpu";
            default:                                     return "unknown";
        }
    }

    static const char* VkVendorIdToStr(uint32_t vendor_id)
    {
        switch (vendor_id)
        {
            case 0x1002: return "AMD";
            case 0x1010: return "Imagination Technologies";
            case 0x10DE: return "NVIDIA";
            case 0x13B5: return "ARM";
            case 0x5143: return "Qualcomm";
            case 0x8086: return "Intel";
            default:     return "Unknown";
        }
    }

    static void VulkanPrintDeviceInfo(HContext _context)
    {
        VulkanContext* context = (VulkanContext*) _context;
        const VkPhysicalDeviceProperties& properties = context->m_PhysicalDevice.m_Properties;

        dmLogInfo("Device: Vulkan %u.%u.%u  %s",
            VK_VERSION_MAJOR(properties.apiVersion),
            VK_VERSION_MINOR(properties.apiVersion),
            VK_VERSION_PATCH(properties.apiVersion),
            properties.deviceName);
        dmLogInfo("Device ID: 0x%04x  Type: %s", properties.deviceID, VkPhysicalDeviceTypeToStr(properties.deviceType));
        dmLogInfo("Vendor: %s (0x%04x) driver version: 0x%08x", VkVendorIdToStr(properties.vendorID), properties.vendorID, properties.driverVersion);
        dmLogInfo("Device extensions (%u):", context->m_PhysicalDevice.m_DeviceExtensionCount);
        for (uint32_t i = 0; i < context->m_PhysicalDevice.m_DeviceExtensionCount; ++i)
        {
            const VkExtensionProperties& extension = context->m_PhysicalDevice.m_DeviceExtensions[i];
            dmLogInfo("  %s (spec version %u)", extension.extensionName, extension.specVersion);
        }
    }

    VulkanContext::VulkanContext(const ContextParams& params, const VkInstance vk_instance)
    {
        memset(this, 0, sizeof(*this));
        m_Instance                = vk_instance;
        m_NumFramesInFlight       = DM_MAX_FRAMES_IN_FLIGHT;
        m_TextureUploadPool.m_IdleBytes     = 0;
        m_TextureUploadPool.m_ReleaseSerial = 0;
        m_BaseContext.m_DefaultTextureMinFilter = params.m_DefaultTextureMinFilter;
        m_BaseContext.m_DefaultTextureMagFilter = params.m_DefaultTextureMagFilter;
        m_BaseContext.m_VerifyGraphicsCalls     = params.m_VerifyGraphicsCalls;
        m_BaseContext.m_PrintDeviceInfo         = params.m_PrintDeviceInfo;
        m_UseValidationLayers     = params.m_UseValidationLayers;
        m_BaseContext.m_Window                  = params.m_Window;
        m_BaseContext.m_DisableDepthStencil     = params.m_DisableDepthStencil;
        m_BaseContext.m_Width                   = params.m_Width;
        m_BaseContext.m_Height                  = params.m_Height;
        m_SwapInterval            = params.m_SwapInterval;
        m_JobContext              = params.m_JobContext;
        SetAllContextFeaturesSupported(&m_BaseContext);

        // We need to have some sort of valid default filtering
        if (m_BaseContext.m_DefaultTextureMinFilter == TEXTURE_FILTER_DEFAULT)
            m_BaseContext.m_DefaultTextureMinFilter = TEXTURE_FILTER_LINEAR;
        if (m_BaseContext.m_DefaultTextureMagFilter == TEXTURE_FILTER_DEFAULT)
            m_BaseContext.m_DefaultTextureMagFilter = TEXTURE_FILTER_LINEAR;

        assert(dmPlatform::GetWindowStateParam(m_BaseContext.m_Window, WINDOW_STATE_OPENED));

        DM_STATIC_ASSERT(sizeof(m_BaseContext.m_TextureFormatSupport) * 8 >= TEXTURE_FORMAT_COUNT, Invalid_Struct_Size );
    }

    HContext VulkanGetContext()
    {
        return (HContext) g_VulkanContext;
    }

    static inline void TouchResource(VulkanContext* context, DeviceBuffer* buffer)
    {
        buffer->m_Allocation.m_Handle.m_LastUsedFrameSlot = context->m_CurrentFrameInFlight;
    }

    static inline void TouchDrawBuffer(VulkanContext* context, DeviceBuffer* buffer)
    {
        TouchResource(context, buffer);
        // CPU writes go directly into mapped backings. Track the last draw so a backing
        // can be reused once its frame fence signals.
        if (buffer->m_MappedBackings)
        {
            buffer->m_Allocation.m_LastDrawSerial = context->m_FrameSerial;
        }
    }

    template <typename T>
    static inline void TouchResource(VulkanContext* context, T* resource)
    {
        resource->m_Handle.m_LastUsedFrameSlot = context->m_CurrentFrameInFlight;
        if (resource->GetType() == RESOURCE_TYPE_TEXTURE)
        {
            VulkanTexture* texture = (VulkanTexture*) resource;
            TouchResource(context, &texture->m_DeviceBuffer);
        }
    }

    static const uint32_t BUFFER_UPLOAD_MIN_BLOCK_SIZE = 256 * 1024;

    static uint64_t GetBufferUploadCacheBudget(uint64_t used, uint64_t cache_limit)
    {
        // Allow room for geometric growth while streaming. Quiet slots shrink to the idle budget.
        return dmMath::Clamp(2 * used, BUFFER_UPLOAD_IDLE_BUDGET, cache_limit);
    }

    static void ResetBufferUploadPool(VkDevice device, BufferUploadPool* pool, uint64_t cache_limit)
    {
        uint64_t used = 0;
        uint64_t active_capacity = 0;
        uint64_t required_capacity = 0;
        for (uint32_t i = 0; i < pool->m_Blocks.Size(); ++i)
        {
            const BufferUploadBlock& block = pool->m_Blocks[i];
            if (block.m_Cursor)
            {
                used += block.m_Cursor;
                active_capacity += block.m_Allocation.m_Capacity;
                required_capacity += dmMath::Max(block.m_Cursor, BUFFER_UPLOAD_MIN_BLOCK_SIZE);
            }
        }

        const uint64_t budget = GetBufferUploadCacheBudget(used, cache_limit);
        // If the uploads fit but their blocks do not, rebuild from the next requests.
        // Keeping an oversized first block can force the same later allocation every frame.
        const bool rebuild = required_capacity <= budget && active_capacity > budget;
        uint64_t retained = 0;
        uint32_t count = 0;
        for (uint32_t i = 0; i < pool->m_Blocks.Size(); ++i)
        {
            BufferUploadBlock& block = pool->m_Blocks[i];
            if (rebuild || retained + block.m_Allocation.m_AllocationSize > budget)
            {
                DestroyDeviceBufferAllocation(device, &block.m_Allocation);
            }
            else
            {
                retained += block.m_Allocation.m_AllocationSize;
                block.m_Cursor = 0;
                pool->m_Blocks[count++] = block;
            }
        }

        pool->m_Blocks.SetSize(count);
    }

    static void ResetPendingBufferUploadPool(VulkanContext* context)
    {
        assert(context->m_PendingBufferUploads.Empty());
        ResetBufferUploadPool(context->m_LogicalDevice.m_Device, &context->m_PendingBufferUploadPool, BUFFER_UPLOAD_IDLE_BUDGET);
        context->m_PendingBufferUploadBytes = 0;
    }

    static void QueueResourceForDestruction(VulkanContext* context, uint8_t frame_slot, const ResourceToDestroy& resource)
    {
        ResourcesToDestroyList* resources = context->m_MainResourcesToDestroy[frame_slot];
        if (resources->Full())
        {
            resources->OffsetCapacity(8);
        }
        resources->Push(resource);
    }

    static void DestroyDeviceBufferAllocationDeferred(VulkanContext* context, DeviceBufferAllocation* allocation, HOpaqueHandle pending_upload = INVALID_OPAQUE_HANDLE)
    {
        ResourceToDestroy resource;
        resource.m_PendingUpload = pending_upload;
        resource.m_ResourceType = RESOURCE_TYPE_DEVICE_BUFFER;
        resource.m_DeviceBuffer = allocation->m_Handle;
        allocation->UnmapMemory(context->m_LogicalDevice.m_Device);
        QueueResourceForDestruction(context, allocation->m_Handle.m_LastUsedFrameSlot, resource);
        // The deletion queue now owns the handles; the allocation is no longer reusable.
        *allocation = DeviceBufferAllocation();
    }

    static void DestroyDeviceBufferDeferred(VulkanContext* context, DeviceBuffer* buffer, HOpaqueHandle pending_upload = INVALID_OPAQUE_HANDLE, bool pending_slice_reserved = false)
    {
        assert(buffer && !buffer->m_Destroyed);
        if (buffer == 0 || buffer->m_Destroyed)
        {
            return;
        }

        // A queued pre-frame copy looks up its destination VkBuffer through the DeviceBuffer
        // when the batch is recorded. Drop this buffer's copies before deletion or replacement
        // so a later flush cannot follow a dangling pointer or write old data into the new
        // allocation. Keep the remaining copies in order because their writes can overlap.
        if (buffer->m_HasPendingUpload)
        {
            uint32_t count = 0;
            for (uint32_t i = 0; i < context->m_PendingBufferUploads.Size(); ++i)
            {
                const PendingBufferUpload& upload = context->m_PendingBufferUploads[i];
                if (upload.m_Buffer != buffer)
                {
                    context->m_PendingBufferUploads[count++] = upload;
                }
            }
            context->m_PendingBufferUploads.SetSize(count);
            buffer->m_HasPendingUpload = 0;
            buffer->m_PendingFullUpload = 0;
            if (count == 0 && !pending_slice_reserved)
            {
                ResetPendingBufferUploadPool(context);
            }
        }

        if (buffer->m_MappedBackings)
        {
            for (uint32_t i = 0; i < DM_MAX_FRAMES_IN_FLIGHT; ++i)
            {
                DeviceBufferAllocation* cached = &buffer->m_MappedBackings->m_CachedAllocations[i];
                if (cached->m_Handle.m_Buffer != VK_NULL_HANDLE)
                {
                    DestroyDeviceBufferAllocationDeferred(context, cached);
                }
            }

            delete buffer->m_MappedBackings;
            buffer->m_MappedBackings = 0;
        }
        DestroyDeviceBufferAllocationDeferred(context, &buffer->m_Allocation, pending_upload);
        buffer->m_Destroyed = 1;
    }

    template <typename T>
    static void DestroyResourceDeferred(VulkanContext* context, T* resource)
    {
        if (resource == 0x0 || resource->m_Destroyed)
        {
            return;
        }

        ResourceToDestroy resource_to_destroy;
        resource_to_destroy.m_ResourceType = resource->GetType();
        resource_to_destroy.m_PendingUpload = INVALID_OPAQUE_HANDLE;

        switch(resource_to_destroy.m_ResourceType)
        {
            case RESOURCE_TYPE_TEXTURE:
            {
                VulkanTexture* tex = (VulkanTexture*) resource;
                resource_to_destroy.m_Texture = tex->m_Handle;
                resource_to_destroy.m_PendingUpload = tex->m_PendingUpload;
                DestroyDeviceBufferDeferred(context, &tex->m_DeviceBuffer, tex->m_PendingUpload);
                memset(tex->m_ImageLayout, 0, sizeof(tex->m_ImageLayout));
            }
            break;
            case RESOURCE_TYPE_PROGRAM:
                resource_to_destroy.m_Program = ((VulkanProgram*) resource)->m_Handle;
                break;
            case RESOURCE_TYPE_RENDER_TARGET:
                resource_to_destroy.m_RenderTarget = ((VulkanRenderTarget*) resource)->m_Handle;
                break;
            default:
                assert(0);
                break;
        }

        QueueResourceForDestruction(context, resource->m_Handle.m_LastUsedFrameSlot, resource_to_destroy);
        resource->m_Destroyed = 1;
    }

    static inline bool IsTextureMemoryless(VulkanTexture* texture)
    {
        return texture->m_UsageFlags & VK_IMAGE_USAGE_TRANSIENT_ATTACHMENT_BIT;
    }

    static void BeginPendingRenderTargetClear(VulkanContext* context)
    {
        HRenderTarget render_target = context->m_CurrentRenderTarget;
        if (!render_target || context->m_RenderTargetBound)
        {
            return;
        }

        bool has_pending_clear = false;
        {
            DM_MUTEX_SCOPED_LOCK(context->m_BaseContext.m_AssetHandleContainerMutex);
            VulkanRenderTarget* rt = GetAssetFromContainer<VulkanRenderTarget>(context->m_BaseContext.m_AssetHandleContainer, render_target);
            has_pending_clear = rt && (rt->m_HasPendingClearColor || rt->m_HasPendingClearDepth);
        }

        if (has_pending_clear)
        {
            BeginRenderPass(context, render_target);
        }
    }

    static VkResult CreateMainFrameSyncObjects(VkDevice vk_device, uint8_t frame_resource_count, FrameResource* frame_resources_out)
    {
        VkSemaphoreCreateInfo vk_create_semaphore_info;
        memset(&vk_create_semaphore_info, 0, sizeof(vk_create_semaphore_info));
        vk_create_semaphore_info.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO;

        VkFenceCreateInfo vk_create_fence_info;
        memset(&vk_create_fence_info, 0, sizeof(vk_create_fence_info));
        vk_create_fence_info.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
        vk_create_fence_info.flags = VK_FENCE_CREATE_SIGNALED_BIT;

        for(uint8_t i=0; i < frame_resource_count; i++)
        {
            if (vkCreateSemaphore(vk_device, &vk_create_semaphore_info, 0, &frame_resources_out[i].m_ImageAvailable) != VK_SUCCESS ||
                vkCreateFence(vk_device, &vk_create_fence_info, 0, &frame_resources_out[i].m_SubmitFence) != VK_SUCCESS)
            {
                return VK_ERROR_INITIALIZATION_FAILED;
            }
        }

        return VK_SUCCESS;
    }

    static VkResult CreateMainScratchBuffers(VkPhysicalDevice vk_physical_device, VkDevice vk_device,
        uint8_t swap_chain_image_count, uint32_t scratch_buffer_size, uint16_t descriptor_count,
        DescriptorAllocator* descriptor_allocators_out, ScratchBuffer* scratch_buffers_out)
    {
        memset(scratch_buffers_out, 0, sizeof(ScratchBuffer) * swap_chain_image_count);
        memset(descriptor_allocators_out, 0, sizeof(DescriptorAllocator) * swap_chain_image_count);
        for(uint8_t i=0; i < swap_chain_image_count; i++)
        {
            VkResult res = CreateDescriptorAllocator(vk_device, descriptor_count, &descriptor_allocators_out[i]);
            if (res != VK_SUCCESS)
            {
                return res;
            }

            res = CreateScratchBuffer(vk_physical_device, vk_device, scratch_buffer_size, true, &descriptor_allocators_out[i], &scratch_buffers_out[i]);
            if (res != VK_SUCCESS)
            {
                return res;
            }
        }

        return VK_SUCCESS;
    }

    static VkSamplerAddressMode GetVulkanSamplerAddressMode(TextureWrap wrap)
    {
        const VkSamplerAddressMode address_mode_lut[] = {
            VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER,
            VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
            VK_SAMPLER_ADDRESS_MODE_MIRRORED_REPEAT,
            VK_SAMPLER_ADDRESS_MODE_REPEAT,
        };
        return address_mode_lut[wrap];
    }

    static int16_t CreateVulkanTextureSampler(VulkanContext* context, VkDevice vk_device, dmArray<TextureSampler>& texture_samplers,
        TextureFilter minfilter, TextureFilter magfilter, TextureWrap uwrap, TextureWrap vwrap, TextureWrap wwrap, uint8_t maxLod, float max_anisotropy)
    {
        VkFilter             vk_mag_filter;
        VkFilter             vk_min_filter;
        VkSamplerMipmapMode  vk_mipmap_mode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
        // No conversions needed for wrap modes
        float max_lod                  = (float) maxLod;
        VkSamplerAddressMode vk_wrap_u = GetVulkanSamplerAddressMode(uwrap);
        VkSamplerAddressMode vk_wrap_v = GetVulkanSamplerAddressMode(vwrap);
        VkSamplerAddressMode vk_wrap_w = GetVulkanSamplerAddressMode(wwrap);

        if (magfilter == TEXTURE_FILTER_DEFAULT)
            magfilter = context->m_BaseContext.m_DefaultTextureMagFilter;
        if (minfilter == TEXTURE_FILTER_DEFAULT)
            minfilter = context->m_BaseContext.m_DefaultTextureMinFilter;

        // Convert mag filter to Vulkan type
        if (magfilter == TEXTURE_FILTER_NEAREST)
        {
            vk_mag_filter = VK_FILTER_NEAREST;
        }
        else if (magfilter == TEXTURE_FILTER_LINEAR)
        {
            vk_mag_filter = VK_FILTER_LINEAR;
        }
        else
        {
            assert(0 && "Unsupported type for mag filter");
        }

        // Convert minfilter to Vulkan type, the conversions are
        // taken from https://www.khronos.org/registry/vulkan/specs/1.1-extensions/man/html/VkSamplerCreateInfo.html
        // and should match the OpenGL functionality.
        if (minfilter == TEXTURE_FILTER_NEAREST)
        {
            vk_min_filter = VK_FILTER_NEAREST;
            max_lod       = 0.25f;
        }
        else if (minfilter == TEXTURE_FILTER_LINEAR)
        {
            vk_min_filter = VK_FILTER_LINEAR;
            max_lod       = 0.25f;
        }
        else if (minfilter == TEXTURE_FILTER_NEAREST_MIPMAP_NEAREST)
        {
            vk_min_filter  = VK_FILTER_NEAREST;
        }
        else if (minfilter == TEXTURE_FILTER_LINEAR_MIPMAP_NEAREST)
        {
            vk_min_filter  = VK_FILTER_LINEAR;
        }
        else if (minfilter == TEXTURE_FILTER_NEAREST_MIPMAP_LINEAR)
        {
            vk_min_filter  = VK_FILTER_NEAREST;
            vk_mipmap_mode = VK_SAMPLER_MIPMAP_MODE_LINEAR;
        }
        else if (minfilter == TEXTURE_FILTER_LINEAR_MIPMAP_LINEAR)
        {
            vk_min_filter  = VK_FILTER_LINEAR;
            vk_mipmap_mode = VK_SAMPLER_MIPMAP_MODE_LINEAR;
        }
        else
        {
            assert(0 && "Unsupported type for min filter");
        }

        TextureSampler new_sampler  = {};
        new_sampler.m_MinFilter     = minfilter;
        new_sampler.m_MagFilter     = magfilter;
        new_sampler.m_AddressModeU  = uwrap;
        new_sampler.m_AddressModeV  = vwrap;
        new_sampler.m_AddressModeW  = wwrap;
        new_sampler.m_MaxLod        = maxLod;
        new_sampler.m_MaxAnisotropy = max_anisotropy;

        uint32_t sampler_index = texture_samplers.Size();

        if (texture_samplers.Full())
        {
            texture_samplers.OffsetCapacity(1);
        }

        VkResult res = CreateTextureSampler(vk_device,
            vk_min_filter, vk_mag_filter, vk_mipmap_mode, vk_wrap_u, vk_wrap_v, vk_wrap_w,
            0.0, max_lod, max_anisotropy, &new_sampler.m_Sampler);
        CHECK_VK_ERROR(res);

        texture_samplers.Push(new_sampler);
        return (int16_t) sampler_index;
    }

    static int16_t GetTextureSamplerIndex(VulkanContext* context, dmArray<TextureSampler>& texture_samplers, TextureFilter minfilter, TextureFilter magfilter,
        TextureWrap uwrap, TextureWrap vwrap, TextureWrap wwrap, uint8_t maxLod, float max_anisotropy)
    {
        if (minfilter == TEXTURE_FILTER_DEFAULT)
            minfilter = context->m_BaseContext.m_DefaultTextureMinFilter;
        if (magfilter == TEXTURE_FILTER_DEFAULT)
            magfilter = context->m_BaseContext.m_DefaultTextureMagFilter;

        for (uint32_t i=0; i < texture_samplers.Size(); i++)
        {
            TextureSampler& sampler = texture_samplers[i];
            if (sampler.m_MagFilter     == magfilter &&
                sampler.m_MinFilter     == minfilter &&
                sampler.m_AddressModeU  == uwrap     &&
                sampler.m_AddressModeV  == vwrap     &&
                sampler.m_AddressModeW  == wwrap     &&
                sampler.m_MaxLod        == maxLod    &&
                sampler.m_MaxAnisotropy == max_anisotropy)
            {
                return (uint8_t) i;
            }
        }

        return -1;
    }

    static bool EndRenderPass(VulkanContext* context)
    {
        DM_MUTEX_SCOPED_LOCK(context->m_BaseContext.m_AssetHandleContainerMutex);
        RenderTarget* current_rt = GetAssetFromContainer<RenderTarget>(context->m_BaseContext.m_AssetHandleContainer, context->m_CurrentRenderTarget);

        if (!current_rt->m_IsBound)
        {
            return false;
        }

        VkCommandBuffer command_buffer = context->m_MainCommandBuffers[context->m_CurrentFrameInFlight];
        vkCmdEndRenderPass(command_buffer);
        // The render pass transitions these images implicitly. Keep the same layout
        // state that explicit storage and transfer operations use.
        if (context->m_CurrentRenderTarget == context->m_MainRenderTarget)
        {
            VulkanTexture* swapchain = GetAssetFromContainer<VulkanTexture>(context->m_BaseContext.m_AssetHandleContainer, context->m_CurrentSwapchainTexture);
            swapchain->m_ImageLayout[0] = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
        }
        else
        {
            for (uint32_t i = 0; i < MAX_BUFFER_COLOR_ATTACHMENTS; ++i)
            {
                if (!current_rt->m_TextureColor[i])
                {
                    continue;
                }
                VulkanTexture* color = GetAssetFromContainer<VulkanTexture>(context->m_BaseContext.m_AssetHandleContainer, current_rt->m_TextureColor[i]);
                HTexture resolve = current_rt->m_TextureColorResolve[i];
                color->m_ImageLayout[0] = resolve ? VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL : VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
                if (resolve)
                {
                    VulkanTexture* resolved = GetAssetFromContainer<VulkanTexture>(context->m_BaseContext.m_AssetHandleContainer, resolve);
                    resolved->m_ImageLayout[0] = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
                }
            }
        }

        current_rt->m_IsBound = 0;
        context->m_RenderTargetBound = 0;
        return true;
    }

    static void SuspendRenderPass(VulkanContext* context)
    {
        if (EndRenderPass(context))
        {
            VulkanRenderTarget* rt = GetAssetFromContainer<VulkanRenderTarget>(context->m_BaseContext.m_AssetHandleContainer, context->m_CurrentRenderTarget);
            rt->m_ResumePass = 1;
        }
    }

    static const VkPipelineStageFlags INDIRECT_READ_STAGES = VK_PIPELINE_STAGE_DRAW_INDIRECT_BIT |
                                                             VK_PIPELINE_STAGE_VERTEX_INPUT_BIT |
                                                             STORAGE_BUFFER_GRAPHICS_STAGES;

    // All batches have been compacted by the time the first indirect draw
    // reads its arguments. Make their counts, vertex streams and visible IDs
    // available together so each subsequent draw can stay in the same pass.
    static void PrepareIndirectDraws(VulkanContext* context, VkCommandBuffer command_buffer)
    {
        if (!context->m_ComputeWritesPending)
        {
            return;
        }

        SuspendRenderPass(context);
        VkMemoryBarrier barrier = {};
        barrier.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER;
        barrier.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
        barrier.dstAccessMask = VK_ACCESS_INDIRECT_COMMAND_READ_BIT | VK_ACCESS_VERTEX_ATTRIBUTE_READ_BIT | VK_ACCESS_SHADER_READ_BIT;
        vkCmdPipelineBarrier(command_buffer, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, INDIRECT_READ_STAGES, 0, 1, &barrier, 0, 0, 0, 0);
        context->m_ComputeWritesPending = 0;
    }

    static void PrepareStorageBufferAccess(VulkanContext* context, VkCommandBuffer command_buffer,
        DeviceBuffer* buffer, VkAccessFlags access, VkPipelineStageFlags stages)
    {
        const VkAccessFlags writes = VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_TRANSFER_WRITE_BIT;
        // Each read stage here has one access type (shader, vertex input, transfer
        // or indirect). A barrier to one reader does not cover the others.
        const bool writing = (access & writes) != 0;
        VkPipelineStageFlags sources = buffer->m_StorageStages;
        if (writing)
        {
            sources |= buffer->m_StorageReadStages;
        }
        else if (sources == VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT && !context->m_ComputeWritesPending &&
                 (stages & ~INDIRECT_READ_STAGES) == 0)
        {
            // PrepareIndirectDraws covered this read. Still track the reader
            // below so later writes wait for it, including across frames.
            sources = 0;
        }

        if (sources && (writing || (stages & ~buffer->m_StorageReadStages)))
        {
            SuspendRenderPass(context);
            VkBufferMemoryBarrier barrier = {};
            barrier.sType = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER;
            barrier.srcAccessMask = buffer->m_StorageAccess;
            barrier.dstAccessMask = access;
            barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            barrier.buffer = buffer->m_Allocation.m_Handle.m_Buffer;
            barrier.size = VK_WHOLE_SIZE;
            // The execution dependency also orders earlier reads before a write.
            vkCmdPipelineBarrier(command_buffer, sources, stages, 0, 0, 0, 1, &barrier, 0, 0);
        }

        if (writing)
        {
            if (stages == VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT)
            {
                context->m_ComputeWritesPending = 1;
            }

            buffer->m_StorageAccess = access & writes;
            buffer->m_StorageStages = stages;
            buffer->m_StorageReadStages = 0;
        }
        else
        {
            buffer->m_StorageReadStages |= stages;
        }
    }

    static void PrepareProgramStorageBuffers(VulkanContext* context, VkCommandBuffer command_buffer, VkPipelineStageFlags stages)
    {
        const dmArray<ShaderResourceBinding>& resources = context->m_CurrentProgram->m_BaseProgram.m_ShaderMeta.m_StorageBuffers;
        for (uint32_t i = 0; i < resources.Size(); ++i)
        {
            const ShaderResourceBinding& resource = resources[i];
            DeviceBuffer* buffer = (DeviceBuffer*) context->m_CurrentStorageBuffers[resource.m_Set][resource.m_Binding].m_Buffer;
            if (!buffer) continue;
            bool seen = false;
            uint8_t access = 0;
            // Merge aliases before tracking this command, so a read binding
            // cannot hide a simultaneous write through another binding.
            for (uint32_t j = 0; j < resources.Size(); ++j)
            {
                const ShaderResourceBinding& alias = resources[j];
                if (context->m_CurrentStorageBuffers[alias.m_Set][alias.m_Binding].m_Buffer == (HStorageBuffer) buffer)
                {
                    seen |= j < i;
                    access |= alias.m_AccessFlags ? alias.m_AccessFlags : SHADER_RESOURCE_ACCESS_READ | SHADER_RESOURCE_ACCESS_WRITE;
                }
            }
            if (!seen)
                PrepareStorageBufferAccess(context, command_buffer, buffer,
                    ((access & SHADER_RESOURCE_ACCESS_READ) ? VK_ACCESS_SHADER_READ_BIT : 0) |
                    ((access & SHADER_RESOURCE_ACCESS_WRITE) ? VK_ACCESS_SHADER_WRITE_BIT : 0), stages);
        }
    }

    static void BeginRenderPass(VulkanContext* context, HRenderTarget render_target)
    {
        // Lock-free fast path: avoid mutex when already bound to the same render target (common in heavy draw-call scenes)
        if (context->m_CurrentRenderTarget == render_target && context->m_RenderTargetBound)
        {
            return;
        }

        DM_MUTEX_SCOPED_LOCK(context->m_BaseContext.m_AssetHandleContainerMutex);
        RenderTarget* current_rt       = GetAssetFromContainer<RenderTarget>(context->m_BaseContext.m_AssetHandleContainer, context->m_CurrentRenderTarget);
        VulkanRenderTarget* rt         = GetAssetFromContainer<VulkanRenderTarget>(context->m_BaseContext.m_AssetHandleContainer, render_target);
        RenderTarget* brt              = &rt->m_Base;

        if (current_rt->m_Id == brt->m_Id &&
            current_rt->m_IsBound)
        {
            return;
        }

        // If we bind a render pass without explicitly unbinding
        // the current render pass, we must first unbind it.
        if (current_rt->m_IsBound)
        {
            EndRenderPass(context);
        }

        VkClearValue vk_clear_values[MAX_BUFFER_COLOR_ATTACHMENTS + 1];
        memset(vk_clear_values, 0, sizeof(vk_clear_values));

        // Clear color
        for (int i = 0; i < brt->m_ColorAttachmentCount; ++i)
        {
            vk_clear_values[i].color.float32[3] = 1.0f;
            vk_clear_values[i].color.float32[0] = rt->m_ColorAttachmentClearValue[i][0];
            vk_clear_values[i].color.float32[1] = rt->m_ColorAttachmentClearValue[i][1];
            vk_clear_values[i].color.float32[2] = rt->m_ColorAttachmentClearValue[i][2];
            vk_clear_values[i].color.float32[3] = rt->m_ColorAttachmentClearValue[i][3];
        }

        // Depth clear value: placed at attachment index m_ColorAttachmentCount (depth always
        // follows the color attachments in the render pass). Defaults to 1.0/0; overridden below
        // when a pending depth clear was recorded by VulkanClear.
        const uint32_t depth_clear_index = brt->m_ColorAttachmentCount;
        vk_clear_values[depth_clear_index].depthStencil.depth   = 1.0f;
        vk_clear_values[depth_clear_index].depthStencil.stencil = 0;
        if (rt->m_HasPendingClearDepth)
        {
            vk_clear_values[depth_clear_index].depthStencil.depth   = rt->m_DepthAttachmentClearValue;
            vk_clear_values[depth_clear_index].depthStencil.stencil = rt->m_StencilAttachmentClearValue;
        }

        // Render pass selection:
        // 1. A pending depth/stencil clear covers every attachment, including any colors.
        // 2. Color-only pending clear: use the color CLEAR variant, which loads offscreen depth/stencil.
        // 3. For the main render target, subsequent rebinds within a frame must preserve the
        //    previously rendered contents, so we fall back to m_MainRenderPassLoad.
        // 4. Otherwise use the RT's default render pass (honoring user-configured load ops).
        VkRenderPass vk_render_pass = rt->m_Handle.m_RenderPass;
        const bool is_main_rt = (render_target == context->m_MainRenderTarget);
        if (rt->m_HasPendingClearDepth)
        {
            vk_render_pass = rt->m_Handle.m_RenderPassClearColorDepth;
        }
        else if (rt->m_HasPendingClearColor && rt->m_Handle.m_RenderPassClear != VK_NULL_HANDLE)
        {
            vk_render_pass = rt->m_Handle.m_RenderPassClear;
        }
        else if (rt->m_ResumePass || (is_main_rt && context->m_MainRTBegunThisFrame))
        {
            vk_render_pass = is_main_rt ? context->m_MainRenderPassLoad : rt->m_Handle.m_RenderPassLoad;
        }
        const bool resumed = rt->m_ResumePass;
        rt->m_ResumePass = 0;
        rt->m_HasPendingClearColor = 0;
        rt->m_HasPendingClearDepth = 0;

        VkRenderPassBeginInfo vk_render_pass_begin_info;
        vk_render_pass_begin_info.sType               = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO;
        vk_render_pass_begin_info.renderPass          = vk_render_pass;
        vk_render_pass_begin_info.framebuffer         = brt->m_TextureType == TEXTURE_TYPE_CUBE_MAP && brt->m_CubeMapFace != CUBEMAP_FACE_POSITIVE_X
            ? rt->m_Handle.m_CubeMapFramebuffers[brt->m_CubeMapFace - 1]
            : rt->m_Handle.m_Framebuffer;
        vk_render_pass_begin_info.pNext               = 0;
        vk_render_pass_begin_info.renderArea.offset.x = 0;
        vk_render_pass_begin_info.renderArea.offset.y = 0;
        vk_render_pass_begin_info.renderArea.extent   = rt->m_Extent;
        vk_render_pass_begin_info.clearValueCount     = brt->m_ColorAttachmentCount + (is_main_rt && context->m_BaseContext.m_DisableDepthStencil ? 0 : 1);
        vk_render_pass_begin_info.pClearValues        = vk_clear_values;

        vkCmdBeginRenderPass(context->m_MainCommandBuffers[context->m_CurrentFrameInFlight], &vk_render_pass_begin_info, VK_SUBPASS_CONTENTS_INLINE);

        brt->m_IsBound         = 1;
        rt->m_SubPassIndex     = 0;
        if (!resumed)
        {
            rt->m_Scissor.extent   = rt->m_Extent;
            rt->m_Scissor.offset.x = 0;
            rt->m_Scissor.offset.y = 0;
        }

        if (is_main_rt)
        {
            context->m_MainRTBegunThisFrame = 1;
        }

        context->m_CurrentRenderTarget = render_target;
        context->m_BaseContext.m_BoundRenderTarget = render_target == context->m_MainRenderTarget ? DM_RENDER_TARGET_BACKBUFFER : render_target;
        context->m_RenderTargetBound = 1;

        // We need to update the current frame stamp for all attachments and framebuffer, since they are part of the render pass
        TouchResource(context, rt);

        for (uint32_t i = 0; i < MAX_BUFFER_COLOR_ATTACHMENTS; ++i)
        {
            if (brt->m_TextureColor[i])
            {
                VulkanTexture* texture_color = GetAssetFromContainer<VulkanTexture>(context->m_BaseContext.m_AssetHandleContainer, brt->m_TextureColor[i]);
                TouchResource(context, texture_color);
            }
            if (brt->m_TextureColorResolve[i])
            {
                VulkanTexture* texture_color_resolve = GetAssetFromContainer<VulkanTexture>(context->m_BaseContext.m_AssetHandleContainer, brt->m_TextureColorResolve[i]);
                TouchResource(context, texture_color_resolve);
            }
        }

        if (rt->m_TextureDepthStencil)
        {
            VulkanTexture* depth_stencil_texture = GetAssetFromContainer<VulkanTexture>(context->m_BaseContext.m_AssetHandleContainer, rt->m_TextureDepthStencil);
            TouchResource(context, depth_stencil_texture);
        }
    }

    static VkImageAspectFlags GetDefaultDepthAndStencilAspectFlags(VkFormat vk_format)
    {
        switch (vk_format)
        {
            // Depth-only formats
            case VK_FORMAT_D32_SFLOAT:
            case VK_FORMAT_D16_UNORM:
                return VK_IMAGE_ASPECT_DEPTH_BIT;

            // Stencil-only
            case VK_FORMAT_S8_UINT:
                return VK_IMAGE_ASPECT_STENCIL_BIT;

            // Depth+stencil formats
            case VK_FORMAT_D32_SFLOAT_S8_UINT:
            case VK_FORMAT_D24_UNORM_S8_UINT:
            case VK_FORMAT_D16_UNORM_S8_UINT:
                return VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT;

            default:
                // Fallback: assume depth only (safe but may be incomplete)
                return VK_IMAGE_ASPECT_DEPTH_BIT;
        }
    }

    static VkImageLayout GetDepthStencilFinalLayout(const VulkanTexture* texture)
    {
        return (texture->m_UsageFlags & (VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_INPUT_ATTACHMENT_BIT))
            ? VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL : VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
    }

    static void GetDepthFormatAndTiling(VkPhysicalDevice vk_physical_device, const VkFormat* vk_format_list, uint8_t vk_format_list_size,
                                        VkFormat* vk_format_out, VkImageTiling* vk_tiling_out, bool sampled)
    {
        const VkFormatFeatureFlags features = VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT | (sampled ? VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT : 0);

        // Check if we can use optimal tiling for this format, otherwise
        // we try to find the best format that supports linear
        VkImageTiling vk_image_tiling = VK_IMAGE_TILING_OPTIMAL;
        VkFormat vk_depth_format      = GetSupportedTilingFormat(vk_physical_device, vk_format_list,
                                                                 vk_format_list_size, vk_image_tiling, features);

        if (vk_depth_format == VK_FORMAT_UNDEFINED)
        {
            vk_image_tiling = VK_IMAGE_TILING_LINEAR;
            vk_depth_format = GetSupportedTilingFormat(vk_physical_device, vk_format_list,
                                                       vk_format_list_size, vk_image_tiling, features);
        }

        *vk_format_out = vk_depth_format;
        *vk_tiling_out = vk_image_tiling;
    }

    static void GetDepthStencilAttachmentFormat(VkPhysicalDevice device, uint32_t buffer_flags, bool sampled, VkFormat* format, VkImageTiling* tiling)
    {
        *format = VK_FORMAT_UNDEFINED;
        const uint32_t aspects = buffer_flags & (BUFFER_TYPE_DEPTH_BIT | BUFFER_TYPE_STENCIL_BIT);
        if (aspects == BUFFER_TYPE_DEPTH_BIT)
        {
            const VkFormat depth_formats[] = { VK_FORMAT_D32_SFLOAT, VK_FORMAT_D16_UNORM };
            GetDepthFormatAndTiling(device, depth_formats, DM_ARRAY_SIZE(depth_formats), format, tiling, sampled);
        }
        else if (aspects == BUFFER_TYPE_STENCIL_BIT)
        {
            const VkFormat stencil_format = VK_FORMAT_S8_UINT;
            GetDepthFormatAndTiling(device, &stencil_format, 1, format, tiling, sampled);
        }

        if (*format == VK_FORMAT_UNDEFINED)
        {
            const VkFormat packed_formats[] = { VK_FORMAT_D32_SFLOAT_S8_UINT, VK_FORMAT_D24_UNORM_S8_UINT, VK_FORMAT_D16_UNORM_S8_UINT };
            GetDepthFormatAndTiling(device, packed_formats, DM_ARRAY_SIZE(packed_formats), format, tiling, sampled);
        }
    }

    static VkResult CreateDepthStencilTexture(VulkanContext* context, VkFormat vk_depth_format, VkImageTiling vk_depth_tiling,
        uint32_t width, uint32_t height, VkSampleCountFlagBits vk_sample_count, VulkanTexture* depth_stencil_texture_out)
    {
        if (vk_depth_format == VK_FORMAT_UNDEFINED)
        {
            return VK_ERROR_FORMAT_NOT_SUPPORTED;
        }

        const VkPhysicalDevice vk_physical_device = context->m_PhysicalDevice.m_Device;
        const VkDevice vk_device                  = context->m_LogicalDevice.m_Device;
        VkImageUsageFlags vk_usage_flags          = VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | depth_stencil_texture_out->m_UsageFlags;
        VkMemoryPropertyFlags vk_memory_type      = VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT;

        if (IsTextureMemoryless(depth_stencil_texture_out))
        {
            vk_memory_type |= VK_MEMORY_PROPERTY_LAZILY_ALLOCATED_BIT;
        }

        // A framebuffer uses both packed aspects even when its descriptor view selects just one.
        const VkImageAspectFlags view_aspect = depth_stencil_texture_out->m_Base.m_Format == TEXTURE_FORMAT_STENCIL
            ? VK_IMAGE_ASPECT_STENCIL_BIT : VK_IMAGE_ASPECT_DEPTH_BIT;

        VkResult res = CreateTexture(
            vk_physical_device, vk_device,
            width, height, 1, depth_stencil_texture_out->m_Base.m_Type == TEXTURE_TYPE_CUBE_MAP ? CUBEMAP_FACE_COUNT : 1, 1,
            vk_sample_count, vk_depth_format, vk_depth_tiling,
            vk_usage_flags,
            vk_memory_type,
            view_aspect,
            depth_stencil_texture_out);

        if (res == VK_SUCCESS)
        {
            // Initialize every layer to the same layout the render passes leave it in.
            // Sampling after a pass then requires no separate command-buffer submission.
            res = TransitionImageLayout(&context->m_LogicalDevice,
                                        depth_stencil_texture_out,
                                        GetDefaultDepthAndStencilAspectFlags(vk_depth_format),
                                        GetDepthStencilFinalLayout(depth_stencil_texture_out),
                                        0,
                                        GetLayerCount(depth_stencil_texture_out->m_Base.m_Type));
        }

        if (res == VK_SUCCESS && (vk_usage_flags & VK_IMAGE_USAGE_SAMPLED_BIT) &&
            (view_aspect == VK_IMAGE_ASPECT_STENCIL_BIT ||
             GetSupportedTilingFormat(vk_physical_device, &vk_depth_format, 1, vk_depth_tiling, VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT) == VK_FORMAT_UNDEFINED))
        {
            depth_stencil_texture_out->m_ForceNearestFiltering = 1;
            const TextureSampler sampler = context->m_TextureSamplers[depth_stencil_texture_out->m_TextureSamplerIndex];
            VulkanSetTextureParamsInternal(context, depth_stencil_texture_out, sampler.m_MinFilter, sampler.m_MagFilter,
                                           sampler.m_AddressModeU, sampler.m_AddressModeV, sampler.m_AddressModeW, sampler.m_MaxAnisotropy);
        }

        return res;
    }

    static VkResult CreateMainDepthStencilTexture(VulkanContext* context)
    {
        if (context->m_BaseContext.m_DisableDepthStencil)
        {
            return VK_SUCCESS;
        }

        VkFormat format;
        VkImageTiling tiling;
        GetDepthStencilAttachmentFormat(context->m_PhysicalDevice.m_Device, BUFFER_TYPE_DEPTH_BIT | BUFFER_TYPE_STENCIL_BIT, false, &format, &tiling);
        return CreateDepthStencilTexture(context, format, tiling,
                                         context->m_SwapChain->m_ImageExtent.width, context->m_SwapChain->m_ImageExtent.height,
                                         context->m_SwapChain->m_SampleCountFlag, &context->m_MainTextureDepthStencil);
    }

    VkResult CreateMainFrameBuffers(VulkanContext* context)
    {
        assert(context->m_SwapChain);

        // We need to create a framebuffer per swap chain image
        // so that they can be used in different states in the rendering pipeline
        context->m_MainFrameBuffers.SetCapacity(context->m_SwapChain->m_Images.Size());
        context->m_MainFrameBuffers.SetSize(0);

        SwapChain* swapChain = context->m_SwapChain;

        VulkanTexture* depth_stencil_texture = &context->m_MainTextureDepthStencil;

        for (uint32_t i = 0; i < swapChain->m_Images.Size(); ++i)
        {
            // All swap chain images can share the same depth buffer,
            // that's why we create a single depth buffer at the start and reuse it.
            // Same thing goes for the resolve buffer if we are rendering with
            // multisampling enabled.
            VkImageView swap_view = swapChain->m_ImageViews[i];
            VkImageView vk_image_attachments[3];
            uint8_t num_attachments = 0;
            vk_image_attachments[num_attachments++] = swapChain->HasMultiSampling() ? swapChain->m_ResolveTexture->m_Handle.m_ImageView : swap_view;
            if (depth_stencil_texture->m_Handle.m_ImageView)
            {
                vk_image_attachments[num_attachments++] = depth_stencil_texture->m_Handle.m_ImageView;
            }

            if (swapChain->HasMultiSampling())
            {
                vk_image_attachments[num_attachments++] = swap_view;
            }

            VkFramebuffer framebuffer;
            VkResult res = CreateFramebuffer(context->m_LogicalDevice.m_Device, context->m_MainRenderPass,
                                             swapChain->m_ImageExtent.width, swapChain->m_ImageExtent.height,
                                             vk_image_attachments, num_attachments, &framebuffer);
            if (res != VK_SUCCESS)
            {
                return res;
            }

            context->m_MainFrameBuffers.Push(framebuffer);
        }

        return VK_SUCCESS;
    }

    VkResult DestroyMainFrameBuffers(VulkanContext* context)
    {
        for (uint32_t i = 0; i < context->m_MainFrameBuffers.Size(); ++i)
        {
            DestroyFrameBuffer(context->m_LogicalDevice.m_Device, context->m_MainFrameBuffers[i]);
        }
        context->m_MainFrameBuffers.SetCapacity(0);
        context->m_MainFrameBuffers.SetSize(0);
        return VK_SUCCESS;
    }

    static VkFormat GetReadPixelsFormat(VkFormat format)
    {
        if (format == VK_FORMAT_R8G8B8A8_UNORM || format == VK_FORMAT_R8G8B8A8_SRGB)
        {
            return VK_FORMAT_R8G8B8A8_UNORM;
        }

        if (format == VK_FORMAT_B8G8R8A8_UNORM || format == VK_FORMAT_B8G8R8A8_SRGB)
        {
            return VK_FORMAT_B8G8R8A8_UNORM;
        }

        return VK_FORMAT_UNDEFINED;
    }

    static void SetBackbufferReadbackSupport(GraphicsContext* context, VkImageUsageFlags usage, VkFormat format)
    {
        context->m_ContextFeatureSupport &= ~(1u << CONTEXT_FEATURE_BACKBUFFER_READBACK);
        if ((usage & VK_IMAGE_USAGE_TRANSFER_SRC_BIT) && GetReadPixelsFormat(format) != VK_FORMAT_UNDEFINED)
        {
            SetContextFeatureSupported(context, CONTEXT_FEATURE_BACKBUFFER_READBACK);
        }
    }

    static VkResult SetupMainRenderTarget(VulkanContext* context)
    {
        // Initialize the dummy rendertarget for the main framebuffer
        // The m_Framebuffer construct will be rotated sequentially
        // with the framebuffer objects created per swap chain.

        VulkanRenderTarget* rt = GetAssetFromContainer<VulkanRenderTarget>(context->m_BaseContext.m_AssetHandleContainer, context->m_MainRenderTarget);
        if (rt == 0x0)
        {
            rt                          = new VulkanRenderTarget(DM_RENDERTARGET_BACKBUFFER_ID);
            context->m_MainRenderTarget = StoreAssetInContainer(context->m_BaseContext.m_AssetHandleContainer, rt, ASSET_TYPE_RENDER_TARGET);
        }

        rt->m_Handle.m_RenderPass      = context->m_MainRenderPass;
        // Main RT's render pass already uses LOAD_OP_CLEAR on both color and depth, so all three
        // variants alias to the same object. DestroyRenderTarget recognises the aliasing and
        // avoids a double-destroy.
        rt->m_Handle.m_RenderPassClear           = context->m_MainRenderPass;
        rt->m_Handle.m_RenderPassClearColorDepth = context->m_MainRenderPass;
        rt->m_Handle.m_Framebuffer     = context->m_MainFrameBuffers[0];
        rt->m_Extent                   = context->m_SwapChain->m_ImageExtent;
        RenderTarget* brt              = &rt->m_Base;
        brt->m_ColorAttachmentCount    = 1;

        SetBackbufferReadbackSupport(&context->m_BaseContext, context->m_SwapChainCapabilities.m_SurfaceCapabilities.supportedUsageFlags,
                                     context->m_SwapChain->m_SurfaceFormat.format);
        return VK_SUCCESS;
    }

    static VkResult UpdateMainRenderPasses(VulkanContext* context)
    {
        VkDevice vk_device = context->m_LogicalDevice.m_Device;
        const VkFormat format = context->m_SwapChain->m_SurfaceFormat.format;
        if (context->m_MainRenderPassFormat == format)
        {
            return VK_SUCCESS;
        }

        // Create the main render pass
        RenderPassAttachment  attachments[3];
        RenderPassAttachment* attachment_resolve = 0;

        // Main color attachment
        attachments[0].m_Format             = format;
        attachments[0].m_ImageLayoutInitial = VK_IMAGE_LAYOUT_UNDEFINED;
        attachments[0].m_ImageLayout        = context->m_SwapChain->HasMultiSampling() ?
                                              VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL :
                                              VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
        attachments[0].m_LoadOp             = VK_ATTACHMENT_LOAD_OP_CLEAR;
        attachments[0].m_StoreOp            = VK_ATTACHMENT_STORE_OP_STORE;

        // Depth/stencil attachment
        RenderPassAttachment* attachment_depth = 0;
        if (!context->m_BaseContext.m_DisableDepthStencil)
        {
            attachment_depth = &attachments[1];
            attachment_depth->m_Format             = context->m_MainTextureDepthStencil.m_Format;
            attachment_depth->m_ImageLayoutInitial = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
            attachment_depth->m_ImageLayout        = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
            attachment_depth->m_LoadOp             = VK_ATTACHMENT_LOAD_OP_CLEAR;
            attachment_depth->m_StoreOp            = VK_ATTACHMENT_STORE_OP_STORE;
        }

        // Optional resolve attachment (for MSAA)
        if (context->m_SwapChain->HasMultiSampling())
        {
            attachments[2].m_Format             = format;
            attachments[2].m_ImageLayoutInitial = VK_IMAGE_LAYOUT_UNDEFINED;
            attachments[2].m_ImageLayout        = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
            attachments[2].m_LoadOp             = VK_ATTACHMENT_LOAD_OP_CLEAR;
            attachments[2].m_StoreOp            = VK_ATTACHMENT_STORE_OP_STORE;

            attachment_resolve = &attachments[2];
        }

        VkRenderPass clear_pass = VK_NULL_HANDLE;
        VkResult res = CreateRenderPass(&context->m_LogicalDevice, context->m_SwapChain->m_SampleCountFlag, attachments, 1, attachment_depth, attachment_resolve, &clear_pass);
        if (res != VK_SUCCESS)
        {
            return res;
        }

        // Second render pass, compatible with m_MainRenderPass but with LOAD_OP_LOAD on the color
        // attachment so that rebinding the main render target mid-frame preserves the previously
        // rendered contents. The initial layout must match the layout the image is actually in at
        // that point, which is the finalLayout of the first main render pass begin for this frame.
        attachments[0].m_ImageLayoutInitial = attachments[0].m_ImageLayout;
        attachments[0].m_LoadOp             = VK_ATTACHMENT_LOAD_OP_LOAD;

        if (attachment_depth)
        {
            attachment_depth->m_LoadOp             = VK_ATTACHMENT_LOAD_OP_LOAD;
            attachment_depth->m_ImageLayoutInitial = attachment_depth->m_ImageLayout;
        }

        if (context->m_SwapChain->HasMultiSampling())
        {
            // The resolve attachment is only ever written (via the subpass resolve), so we don't
            // need to preserve its contents.
            attachments[2].m_LoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
        }

        VkRenderPass load_pass = VK_NULL_HANDLE;
        res = CreateRenderPass(&context->m_LogicalDevice, context->m_SwapChain->m_SampleCountFlag, attachments, 1, attachment_depth, attachment_resolve, &load_pass);
        if (res != VK_SUCCESS)
        {
            DestroyRenderPass(vk_device, clear_pass);
            return res;
        }

        DestroyRenderPass(vk_device, context->m_MainRenderPass);
        DestroyRenderPass(vk_device, context->m_MainRenderPassLoad);
        context->m_MainRenderPass = clear_pass;
        context->m_MainRenderPassLoad = load_pass;
        context->m_MainRenderPassFormat = format;
        return VK_SUCCESS;
    }

    static VkResult CreateMainRenderingResources(VulkanContext* context)
    {
        VkDevice vk_device = context->m_LogicalDevice.m_Device;

        VkResult res = CreateMainDepthStencilTexture(context);
        if (res != VK_SUCCESS)
        {
            return res;
        }

        res = UpdateMainRenderPasses(context);
        if (res != VK_SUCCESS)
        {
            return res;
        }

        res = CreateMainFrameBuffers(context);
        if (res != VK_SUCCESS)
        {
            return res;
        }

        res = SetupMainRenderTarget(context);
        if (res != VK_SUCCESS)
        {
            return res;
        }

        context->m_CurrentRenderTarget = context->m_MainRenderTarget;

        res = CreateCommandBuffers(vk_device, context->m_LogicalDevice.m_CommandPool, DM_ARRAY_SIZE(context->m_MainCommandBuffers), context->m_MainCommandBuffers);
        if (res != VK_SUCCESS)
        {
            return res;
        }

        // Create main resources-to-destroy lists, one for each command buffer
        for (uint32_t i = 0; i < DM_MAX_FRAMES_IN_FLIGHT; ++i)
        {
            context->m_MainResourcesToDestroy[i] = new ResourcesToDestroyList;
            context->m_MainResourcesToDestroy[i]->SetCapacity(8);
        }

        // Create main sync objects
        res = CreateMainFrameSyncObjects(vk_device, DM_MAX_FRAMES_IN_FLIGHT, context->m_FrameResources);
        if (res != VK_SUCCESS)
        {
            return res;
        }


        // Create scratch buffer and descriptor allocators, one for each swap chain image.
        // The scratch buffer can dynamically grow, but resizing mid-frame is expensive
        // (triggers vkAllocateMemory + deferred destroy), so we start large enough to
        // cover most 3D scenes without a resize on the first frame.
        const uint16_t descriptor_count_per_pool = 512;
        const uint32_t buffer_size               = 512 * 1024; // 512KB

        res = CreateMainScratchBuffers(context->m_PhysicalDevice.m_Device, vk_device, DM_MAX_FRAMES_IN_FLIGHT, buffer_size, descriptor_count_per_pool, context->m_MainDescriptorAllocators, context->m_MainScratchBuffers);
        if (res != VK_SUCCESS)
        {
            return res;
        }

        context->m_PipelineState = GetDefaultPipelineState();

        // Create default texture sampler
        CreateVulkanTextureSampler(context, vk_device, context->m_TextureSamplers, TEXTURE_FILTER_LINEAR, TEXTURE_FILTER_LINEAR, TEXTURE_WRAP_REPEAT, TEXTURE_WRAP_REPEAT, TEXTURE_WRAP_REPEAT, 1, 1.0f);

        // Create default dummy texture
        TextureCreationParams default_texture_creation_params;
        default_texture_creation_params.m_Width          = 1;
        default_texture_creation_params.m_Height         = 1;
        default_texture_creation_params.m_LayerCount     = 1;
        default_texture_creation_params.m_OriginalWidth  = default_texture_creation_params.m_Width;
        default_texture_creation_params.m_OriginalHeight = default_texture_creation_params.m_Height;

        const uint8_t default_texture_data[4 * 6] = {}; // RGBA * 6 (for cubemap)

        TextureParams default_texture_params;
        default_texture_params.m_Width      = 1;
        default_texture_params.m_Height     = 1;
        default_texture_params.m_LayerCount = 1;
        default_texture_params.m_Data       = default_texture_data;
        default_texture_params.m_Format     = TEXTURE_FORMAT_RGBA;

        context->m_DefaultTexture2D = VulkanNewTextureInternal(default_texture_creation_params);
        VulkanSetTextureInternal(context, context->m_DefaultTexture2D, default_texture_params);

        default_texture_params.m_Format = TEXTURE_FORMAT_RGBA32UI;
        context->m_DefaultTexture2D32UI = VulkanNewTextureInternal(default_texture_creation_params);
        VulkanSetTextureInternal(context, context->m_DefaultTexture2D32UI, default_texture_params);

        default_texture_params.m_Format                 = TEXTURE_FORMAT_RGBA;
        default_texture_creation_params.m_LayerCount    = 1;
        default_texture_creation_params.m_Type          = TEXTURE_TYPE_IMAGE_2D;
        default_texture_creation_params.m_UsageHintBits = TEXTURE_USAGE_FLAG_STORAGE | TEXTURE_USAGE_FLAG_SAMPLE;
        context->m_DefaultStorageImage2D                = VulkanNewTextureInternal(default_texture_creation_params);
        VulkanSetTextureInternal(context, context->m_DefaultStorageImage2D, default_texture_params);

        default_texture_creation_params.m_UsageHintBits = TEXTURE_USAGE_FLAG_SAMPLE;
        default_texture_creation_params.m_Type          = TEXTURE_TYPE_2D_ARRAY;
        default_texture_creation_params.m_LayerCount    = 1;
        context->m_DefaultTexture2DArray                = VulkanNewTextureInternal(default_texture_creation_params);
        VulkanSetTextureInternal(context, context->m_DefaultTexture2DArray, default_texture_params);

        default_texture_creation_params.m_Type          = TEXTURE_TYPE_CUBE_MAP;
        default_texture_creation_params.m_Depth         = 1;
        default_texture_creation_params.m_LayerCount    = 6;
        context->m_DefaultTextureCubeMap = VulkanNewTextureInternal(default_texture_creation_params);
        VulkanSetTextureInternal(context, context->m_DefaultTextureCubeMap, default_texture_params);

        memset(context->m_TextureUnits, 0x0, sizeof(context->m_TextureUnits));
        context->m_CurrentSwapchainTexture  = StoreAssetInContainer(context->m_BaseContext.m_AssetHandleContainer, VulkanNewTextureInternal({}), ASSET_TYPE_TEXTURE);

        return res;
    }

    static void ClearCurrentSwapchainImage(VulkanContext* context)
    {
        DM_MUTEX_OPTIONAL_SCOPED_LOCK(context->m_BaseContext.m_AssetHandleContainerMutex);
        VulkanTexture* texture = GetAssetFromContainer<VulkanTexture>(context->m_BaseContext.m_AssetHandleContainer, context->m_CurrentSwapchainTexture);
        texture->m_Handle.m_Image = VK_NULL_HANDLE;
        texture->m_Handle.m_ImageView = VK_NULL_HANDLE;
    }

    static VkResult CreateContextWindowSurface(VulkanContext* context)
    {
        VkSurfaceKHR surface;
        void** native_window_out = 0;
#if ANDROID
        native_window_out = &context->m_AndroidVulkanWindow;
#endif
        bool high_dpi = dmPlatform::GetWindowStateParam(context->m_BaseContext.m_Window, WINDOW_STATE_HIGH_DPI);
        VkResult result = CreateWindowSurface(context->m_BaseContext.m_Window, context->m_Instance, &surface, high_dpi, native_window_out);
        if (result == VK_SUCCESS)
        {
            context->m_WindowSurface = surface;
        }

        return result;
    }

    void DestroyWindowSurface(VulkanContext* context)
    {
        if (context->m_WindowSurface != VK_NULL_HANDLE)
        {
#if ANDROID
            DestroyAndroidWindowSurface(context->m_Instance, context->m_WindowSurface);
#else
            vkDestroySurfaceKHR(context->m_Instance, context->m_WindowSurface, 0);
#endif
            context->m_WindowSurface = VK_NULL_HANDLE;
        }
    }

    static VkResult ReplaceWindowSurface(void* ctx)
    {
        VulkanContext* context = (VulkanContext*) ctx;
        DestroyWindowSurface(context);
        context->m_SwapChain->m_Surface = VK_NULL_HANDLE;

        VkResult result = CreateContextWindowSurface(context);
        if (result != VK_SUCCESS)
        {
            return result;
        }

        VkBool32 supported;
        result = vkGetPhysicalDeviceSurfaceSupportKHR(context->m_PhysicalDevice.m_Device, context->m_SwapChain->m_QueueFamily.m_PresentQueueIx,
                                                      context->m_WindowSurface, &supported);
        if (result != VK_SUCCESS || !supported)
        {
            return result != VK_SUCCESS ? result : VK_ERROR_INITIALIZATION_FAILED;
        }

        context->m_SwapChain->m_Surface = context->m_WindowSurface;
        context->m_WindowSurfaceNeedsReplacement = 0;
        return VK_SUCCESS;
    }

    static void DestroySwapChainResources(VulkanContext* context)
    {
        VkDevice vk_device = context->m_LogicalDevice.m_Device;
        DestroyMainFrameBuffers(context);
        VulkanTexture* depth_stencil_texture = &context->m_MainTextureDepthStencil;
        DestroyTexture(vk_device, &depth_stencil_texture->m_Handle);
        DestroyDeviceBufferAllocation(vk_device, &depth_stencil_texture->m_DeviceBuffer.m_Allocation);
        DestroySwapChain(vk_device, context->m_SwapChain);
        memset(depth_stencil_texture->m_ImageLayout, 0, sizeof(depth_stencil_texture->m_ImageLayout));

        VulkanRenderTarget* rt = GetAssetFromContainer<VulkanRenderTarget>(context->m_BaseContext.m_AssetHandleContainer, context->m_MainRenderTarget);
        rt->m_Handle.m_Framebuffer = VK_NULL_HANDLE;
        ClearCurrentSwapchainImage(context);
    }

    VkResult RecreateSwapChainResources(VulkanContext* context, uint32_t* width, uint32_t* height, VkResult (*cb)(void* ctx), void* cb_ctx,
                                        const VkSurfaceCapabilitiesKHR* surface_capabilities)
    {
        context->m_SwapChainNeedsRebuild = 1;
        if (context->m_FrameBegun || !*width || !*height)
        {
            return VK_NOT_READY;
        }

        SwapChainCapabilities swap_chain_capabilities;
        VkResult res;
        VkExtent2D extent;

        // Check the surface before destroying a usable swapchain. A native surface
        // replacement must instead query capabilities after its callback succeeds.
        if (!cb)
        {
            res = GetSwapChainCapabilities(context->m_PhysicalDevice.m_Device, context->m_WindowSurface, swap_chain_capabilities, surface_capabilities);
            if (res != VK_SUCCESS)
            {
                return res;
            }

            extent = GetSwapChainExtent(swap_chain_capabilities.m_SurfaceCapabilities, *width, *height);
            if (!extent.width || !extent.height)
            {
                return VK_NOT_READY;
            }
        }

        res = SynchronizeDevice(&context->m_LogicalDevice);
        if (res != VK_SUCCESS)
        {
            return res;
        }

        DestroySwapChainResources(context);
        if (cb)
        {
            res = cb(cb_ctx);
            if (res != VK_SUCCESS)
            {
                goto bail;
            }

            res = GetSwapChainCapabilities(context->m_PhysicalDevice.m_Device, context->m_WindowSurface, swap_chain_capabilities);
            if (res != VK_SUCCESS)
            {
                goto bail;
            }

            extent = GetSwapChainExtent(swap_chain_capabilities.m_SurfaceCapabilities, *width, *height);
            if (!extent.width || !extent.height)
            {
                res = VK_NOT_READY;
                goto bail;
            }
        }

        context->m_SwapChainCapabilities.Swap(swap_chain_capabilities);
        context->m_SwapChain->m_SurfaceFormat = SelectSwapChainSurfaceFormat(context->m_SwapChainCapabilities.m_SurfaceFormats,
                                                                             &context->m_SwapChain->m_SurfaceFormat);

        context->m_SwapChainUnmapped = dmPlatform::VulkanIsSurfaceUnmapped(context->m_BaseContext.m_Window);
        res = UpdateSwapChain(&context->m_PhysicalDevice, &context->m_LogicalDevice, width, height, context->m_SwapInterval != 0 && !context->m_SwapChainUnmapped,
                              context->m_SwapChainCapabilities, context->m_SwapChain, context->m_PresentSync);
        if (res != VK_SUCCESS)
        {
            goto bail;
        }

        res = CreateMainDepthStencilTexture(context);
        if (res != VK_SUCCESS)
        {
            goto bail;
        }

        res = UpdateMainRenderPasses(context);
        if (res != VK_SUCCESS)
        {
            goto bail;
        }

        res = CreateMainFrameBuffers(context);
        if (res != VK_SUCCESS)
        {
            goto bail;
        }

        res = SetupMainRenderTarget(context);
        if (res != VK_SUCCESS)
        {
            goto bail;
        }

        res = SynchronizeDevice(&context->m_LogicalDevice);
        if (res != VK_SUCCESS)
        {
            goto bail;
        }

        if (!context->m_FixedSwapChainExtent.width)
        {
            context->m_WindowWidth  = context->m_SwapChain->m_ImageExtent.width;
            context->m_WindowHeight = context->m_SwapChain->m_ImageExtent.height;
        }

        context->m_SwapIntervalChanged = 0;
        context->m_SwapChainNeedsRecheck = 0;
        context->m_SwapChainNeedsRebuild = 0;
        return VK_SUCCESS;

    bail:
        // Leave no partially created resources for a later retry or context teardown.
        DestroySwapChainResources(context);
        return res;
    }

    static VkResult UpdateWindowSwapChain(VulkanContext* context)
    {
        if (context->m_FrameBegun)
        {
            return VK_NOT_READY;
        }

        VkExtent2D window_extent = { dmPlatform::GetWindowWidth(context->m_BaseContext.m_Window), dmPlatform::GetWindowHeight(context->m_BaseContext.m_Window) };
#if ANDROID
        VkResult native_result = AndroidVulkanHandleWindowSurfaceChange(context, window_extent);
        if (native_result != VK_SUCCESS)
        {
            if (native_result != VK_NOT_READY)
            {
                dmLogOnceError("Failed to update the Vulkan window surface: %s", VkResultToStr(native_result));
            }

            return native_result;
        }

#endif
        bool force_rebuild = context->m_SwapChainNeedsRebuild || context->m_SwapIntervalChanged ||
                             context->m_SwapChainUnmapped != dmPlatform::VulkanIsSurfaceUnmapped(context->m_BaseContext.m_Window);
        VkExtent2D requested = context->m_FixedSwapChainExtent;
        bool needs_recheck = force_rebuild || context->m_SwapChainNeedsRecheck || context->m_WindowSurfaceNeedsReplacement;
        if (!requested.width)
        {
            requested = window_extent;
            needs_recheck |= requested.width != context->m_LastCheckedWindowExtent.width || requested.height != context->m_LastCheckedWindowExtent.height;
        }

        if (!requested.width || !requested.height)
        {
            context->m_SwapChainNeedsRecheck = 1;
            return VK_NOT_READY;
        }

        if (!needs_recheck)
        {
            return VK_SUCCESS;
        }

        // Retain the request through a zero extent or a failed query/rebuild.
        context->m_SwapChainNeedsRecheck = 1;
        VkResult result;
        if (context->m_WindowSurfaceNeedsReplacement)
        {
            result = RecreateSwapChainResources(context, &requested.width, &requested.height, ReplaceWindowSurface, context);
        }
        else
        {
            VkSurfaceCapabilitiesKHR capabilities;
            result = vkGetPhysicalDeviceSurfaceCapabilitiesKHR(context->m_PhysicalDevice.m_Device, context->m_WindowSurface, &capabilities);
            if (result != VK_SUCCESS)
            {
                dmLogOnceError("Failed to query Vulkan surface capabilities: %s", VkResultToStr(result));
                return result;
            }

            VkExtent2D extent = GetSwapChainExtent(capabilities, requested.width, requested.height);
            if (extent.width == 0 || extent.height == 0)
            {
                return VK_NOT_READY;
            }

            const VkExtent2D current = context->m_SwapChain->m_ImageExtent;
            if (!force_rebuild && extent.width == current.width && extent.height == current.height &&
                SwapChainSurfaceSettingsMatch(capabilities, context->m_SwapChainCapabilities.m_SurfaceCapabilities))
            {
                dmArray<VkSurfaceFormatKHR>& formats = context->m_SwapChainCapabilities.m_SurfaceFormats;
                result = GetSwapChainSurfaceFormats(context->m_PhysicalDevice.m_Device, context->m_WindowSurface, formats);
                if (result != VK_SUCCESS)
                {
                    return result;
                }

                const VkSurfaceFormatKHR& active = context->m_SwapChain->m_SurfaceFormat;
                const VkSurfaceFormatKHR selected = SelectSwapChainSurfaceFormat(formats, &active);
                if (selected.format == active.format && selected.colorSpace == active.colorSpace)
                {
                    context->m_LastCheckedWindowExtent = window_extent;
                    context->m_SwapChainNeedsRecheck = 0;
                    return VK_SUCCESS;
                }
            }

            result = RecreateSwapChainResources(context, &requested.width, &requested.height, 0, 0, &capabilities);
        }

        if (result == VK_SUCCESS)
        {
            context->m_LastCheckedWindowExtent = window_extent;
        }
        else if (result != VK_NOT_READY)
        {
            dmLogOnceError("Failed to recreate Vulkan swapchain resources: %s", VkResultToStr(result));
        }
        return result;
    }

    VkResult EnsureSwapChainReady(VulkanContext* context)
    {
        VkResult result = UpdateWindowSwapChain(context);
        if (result == VK_SUCCESS)
        {
            // Android resize events can overwrite the reported size even when the swapchain still matches.
            NativeSyncWindowSize(context);
        }
        else if (result == VK_ERROR_SURFACE_LOST_KHR)
        {
            context->m_WindowSurfaceNeedsReplacement = 1;
        }

        return result;
    }

    static void DestroyResourceImmediately(VulkanContext* context, ResourceToDestroy* resource)
    {
        switch(resource->m_ResourceType)
        {
            case RESOURCE_TYPE_DEVICE_BUFFER:
                DestroyDeviceBufferHandles(context->m_LogicalDevice.m_Device, &resource->m_DeviceBuffer);
                break;
            case RESOURCE_TYPE_TEXTURE:
                DestroyTexture(context->m_LogicalDevice.m_Device, &resource->m_Texture);
                break;
            case RESOURCE_TYPE_PROGRAM:
                DestroyProgram(context->m_LogicalDevice.m_Device, &resource->m_Program);
                break;
            case RESOURCE_TYPE_RENDER_TARGET:
                DestroyRenderTarget(context->m_LogicalDevice.m_Device, &resource->m_RenderTarget);
                break;
            case RESOURCE_TYPE_COMMAND_BUFFER:
                vkFreeCommandBuffers(
                    context->m_LogicalDevice.m_Device,
                    resource->m_CommandBuffer.m_CommandPool,
                    1, &resource->m_CommandBuffer.m_CommandBuffer);
                break;
            default:
                assert(0);
                break;
        }
    }

    void FlushResourcesToDestroy(VulkanContext* context, ResourcesToDestroyList* resource_list)
    {
        uint32_t pending = 0;
        for (uint32_t i = 0; i < resource_list->Size(); ++i)
        {
            ResourceToDestroy& resource = (*resource_list)[i];
            // An upload submitted outside a frame can outlive the slot's submit fence.
            if (resource.m_PendingUpload != INVALID_OPAQUE_HANDLE && context->m_FenceResourcesToDestroy.Get(resource.m_PendingUpload))
            {
                (*resource_list)[pending++] = resource;
            }
            else
            {
                DestroyResourceImmediately(context, &resource);
            }
        }
        resource_list->SetSize(pending);
    }

    static void DeleteTextureUploadBlock(VulkanContext* context, TextureUploadBlock* block)
    {
        TextureUploadPool* pool = &context->m_TextureUploadPool;
        assert(!block->m_InUse);
        for (uint32_t i = 0; i < pool->m_Blocks.Size(); ++i)
        {
            if (pool->m_Blocks[i] == block)
            {
                pool->m_Blocks.EraseSwap(i);
                break;
            }
        }
        DestroyDeviceBufferAllocation(context->m_LogicalDevice.m_Device, &block->m_Allocation);
        delete block;
    }

    // Evict only retired uploads. Reserve room before allocating on a miss as well
    // as on release, so growth does not unnecessarily retain obsolete small blocks.
    static void ReserveTextureUploadIdleSpace(VulkanContext* context, uint64_t size, TextureUploadBlock* releasing)
    {
        TextureUploadPool* pool = &context->m_TextureUploadPool;
        while (pool->m_IdleBytes + size > TEXTURE_UPLOAD_IDLE_BUDGET)
        {
            TextureUploadBlock* oldest = 0;
            for (uint32_t i = 0; i < pool->m_Blocks.Size(); ++i)
            {
                TextureUploadBlock* candidate = pool->m_Blocks[i];
                if (candidate != releasing && !candidate->m_InUse &&
                    (!oldest || candidate->m_LastReleased < oldest->m_LastReleased))
                {
                    oldest = candidate;
                }
            }
            assert(oldest);
            pool->m_IdleBytes -= oldest->m_Allocation.m_AllocationSize;
            DeleteTextureUploadBlock(context, oldest);
        }
    }

    static void ReleaseTextureUpload(VulkanContext* context, TextureUploadBlock* block)
    {
        TextureUploadPool* pool = &context->m_TextureUploadPool;
        if (!block)
        {
            return;
        }
        assert(block->m_InUse);
        block->m_InUse = false;
        // This bounds retained idle memory, not the memory required by in-flight uploads.
        if (block->m_Allocation.m_AllocationSize > TEXTURE_UPLOAD_IDLE_BUDGET)
        {
            // A driver's memory requirements can exceed the requested buffer size.
            DeleteTextureUploadBlock(context, block);
            return;
        }
        ReserveTextureUploadIdleSpace(context, block->m_Allocation.m_AllocationSize, block);
        block->m_LastReleased = ++pool->m_ReleaseSerial;
        pool->m_IdleBytes += block->m_Allocation.m_AllocationSize;
    }

    // Note: fence_resources ptr is no longer valid after this call!
    static void DestroyFenceResourcesImmediately(VulkanContext* context, HOpaqueHandle fence_resource_handle, FenceResourcesToDestroy* fence_resources)
    {
        ReleaseTextureUpload(context, fence_resources->m_TextureUploadBlock);
        vkDestroyFence(context->m_LogicalDevice.m_Device, fence_resources->m_Fence, NULL);

        for (int j = 0; j < fence_resources->m_ResourcesCount; ++j)
        {
            DestroyResourceImmediately(context, &fence_resources->m_Resources[j]);
        }

        context->m_FenceResourcesToDestroy.Release(fence_resource_handle);

        delete fence_resources;
    }

    void FlushFenceResourcesToDestroy(VulkanContext* context)
    {
        uint32_t num_fence_resources = context->m_FenceResourcesToDestroy.Capacity();

        for (int i = 0; i < num_fence_resources; ++i)
        {
            FenceResourcesToDestroy* fence_resources = context->m_FenceResourcesToDestroy.GetByIndex(i);
            if (fence_resources && vkGetFenceStatus(context->m_LogicalDevice.m_Device, fence_resources->m_Fence) == VK_SUCCESS)
            {
                DestroyFenceResourcesImmediately(context, context->m_FenceResourcesToDestroy.IndexToHandle(i), fence_resources);
            }
        }
    }

    static inline void SetViewportHelper(VkCommandBuffer vk_command_buffer, int32_t x, int32_t y, int32_t width, int32_t height)
    {
        VkViewport vk_viewport;
        vk_viewport.x        = (float) x;
        vk_viewport.y        = (float) y;
        vk_viewport.width    = (float) width;
        vk_viewport.height   = (float) height;
        vk_viewport.minDepth = 0.0f;
        vk_viewport.maxDepth = 1.0f;
        vkCmdSetViewport(vk_command_buffer, 0, 1, &vk_viewport);
    }

    static bool IsDeviceExtensionSupported(PhysicalDevice* device, const char* ext_name)
    {
        for (uint32_t j=0; j < device->m_DeviceExtensionCount; ++j)
        {
            if (dmStrCaseCmp(device->m_DeviceExtensions[j].extensionName, ext_name) == 0)
            {
                return true;
            }
        }

        return false;
    }

    static bool VulkanIsExtensionSupported(HContext _context, const char* ext_name)
    {
        VulkanContext* context = (VulkanContext*)_context;
        return IsDeviceExtensionSupported(&context->m_PhysicalDevice, ext_name);
    }

    static uint32_t VulkanGetNumSupportedExtensions(HContext _context)
    {
        VulkanContext* context = (VulkanContext*)_context;
        return context->m_PhysicalDevice.m_DeviceExtensionCount;
    }

    static const char* VulkanGetSupportedExtension(HContext _context, uint32_t index)
    {
        VulkanContext* context = (VulkanContext*)_context;
        return context->m_PhysicalDevice.m_DeviceExtensions[index].extensionName;
    }

    static PipelineState VulkanGetPipelineState(HContext _context)
    {
        VulkanContext* context = (VulkanContext*)_context;
        return context->m_PipelineState;
    }

    static void SetupSupportedTextureFormats(VulkanContext* context)
    {
    #if defined(__MACH__)
        // Check for optional extensions so that we can enable them if they exist
        if (context->m_LogicalDevice.m_CopyMemoryToImage && VulkanIsExtensionSupported((HContext) context, VK_IMG_FORMAT_PVRTC_EXTENSION_NAME))
        {
            const TextureFormat formats[] = { TEXTURE_FORMAT_RGB_PVRTC_2BPPV1, TEXTURE_FORMAT_RGB_PVRTC_4BPPV1,
                                              TEXTURE_FORMAT_RGBA_PVRTC_2BPPV1, TEXTURE_FORMAT_RGBA_PVRTC_4BPPV1 };
            for (uint32_t i = 0; i < DM_ARRAY_SIZE(formats); ++i)
            {
                VkFormatProperties3KHR properties3 = {};
                properties3.sType = VK_STRUCTURE_TYPE_FORMAT_PROPERTIES_3_KHR;
                VkFormatProperties2 properties = {};
                properties.sType = VK_STRUCTURE_TYPE_FORMAT_PROPERTIES_2;
                properties.pNext = &properties3;
                vkGetPhysicalDeviceFormatProperties2(context->m_PhysicalDevice.m_Device, GetVulkanFormatFromTextureFormat(formats[i]), &properties);
                VkFormatFeatureFlags2KHR required = VK_FORMAT_FEATURE_2_SAMPLED_IMAGE_BIT_KHR | VK_FORMAT_FEATURE_2_HOST_IMAGE_TRANSFER_BIT_EXT;
                if ((properties3.optimalTilingFeatures & required) == required)
                    context->m_BaseContext.m_TextureFormatSupport |= 1ULL << formats[i];
            }
        }
    #endif

        if (context->m_PhysicalDevice.m_Features.textureCompressionETC2)
        {
            context->m_BaseContext.m_TextureFormatSupport |= 1ULL << TEXTURE_FORMAT_RGB_ETC1;
            context->m_BaseContext.m_TextureFormatSupport |= 1ULL << TEXTURE_FORMAT_RGBA_ETC2;
        }

        if (context->m_PhysicalDevice.m_Features.textureCompressionBC)
        {
            context->m_BaseContext.m_TextureFormatSupport |= 1ULL << TEXTURE_FORMAT_RGB_BC1;
            context->m_BaseContext.m_TextureFormatSupport |= 1ULL << TEXTURE_FORMAT_RGBA_BC3;
            context->m_BaseContext.m_TextureFormatSupport |= 1ULL << TEXTURE_FORMAT_RGBA_BC7;
            context->m_BaseContext.m_TextureFormatSupport |= 1ULL << TEXTURE_FORMAT_R_BC4;
            context->m_BaseContext.m_TextureFormatSupport |= 1ULL << TEXTURE_FORMAT_RG_BC5;
        }

        if (context->m_PhysicalDevice.m_Features.textureCompressionASTC_LDR)
        {
            context->m_ASTCSupport = 1;
            context->m_ASTCArrayTextureSupport = 1;
            SetContextASTCTextureFormatsSupported(&context->m_BaseContext);
        }

        TextureFormat texture_formats[] = { TEXTURE_FORMAT_LUMINANCE,
                                            TEXTURE_FORMAT_LUMINANCE_ALPHA,
                                            TEXTURE_FORMAT_RGBA,

                                            // Float formats
                                            TEXTURE_FORMAT_RGB16F,
                                            TEXTURE_FORMAT_RGB32F,
                                            TEXTURE_FORMAT_RGBA16F,
                                            TEXTURE_FORMAT_RGBA32F,
                                            TEXTURE_FORMAT_R16F,
                                            TEXTURE_FORMAT_RG16F,
                                            TEXTURE_FORMAT_R32F,
                                            TEXTURE_FORMAT_RG32F,

                                            // Misc formats
                                            TEXTURE_FORMAT_RGBA32UI,
                                            TEXTURE_FORMAT_R32UI,

                                            // Apparently these aren't supported on macOS/Metal
                                            TEXTURE_FORMAT_RGB_16BPP,
                                            TEXTURE_FORMAT_RGBA_16BPP,
                                        };

        // RGB isn't supported in Vulkan as a texture format, but we still need to supply it to the engine
        // Later in the vulkan pipeline when the texture is created, we will convert it internally to RGBA
        context->m_BaseContext.m_TextureFormatSupport |= 1ULL << TEXTURE_FORMAT_RGB;
        context->m_BaseContext.m_TextureFormatSupport |= 1ULL << TEXTURE_FORMAT_DEPTH;
        context->m_BaseContext.m_TextureFormatSupport |= 1ULL << TEXTURE_FORMAT_STENCIL;

        // https://www.khronos.org/registry/vulkan/specs/1.3-extensions/man/html/VkImageCreateInfo.html
        for (uint32_t i = 0; i < DM_ARRAY_SIZE(texture_formats); ++i)
        {
            TextureFormat texture_format = texture_formats[i];
            VkFormatProperties vk_format_properties;
            VkFormat vk_format = GetVulkanFormatFromTextureFormat(texture_format);
            GetFormatProperties(context->m_PhysicalDevice.m_Device, vk_format, &vk_format_properties);
            if (vk_format_properties.linearTilingFeatures & VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT ||
                vk_format_properties.optimalTilingFeatures & VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT)
            {
                context->m_BaseContext.m_TextureFormatSupport |= 1ULL << texture_format;
            }
        }
    }

    static void AddRequiredDeviceExtensions(dmArray<const char*>& device_extensions)
    {
        device_extensions.SetCapacity(2);
        device_extensions.Push(VK_KHR_SWAPCHAIN_EXTENSION_NAME);
        // From spec:
        // "Allow negative height to be specified in the VkViewport::height field to
        // perform y-inversion of the clip-space to framebuffer-space transform.
        // This allows apps to avoid having to use gl_Position.y = -gl_Position.y
        // in shaders also targeting other APIs."
        device_extensions.Push(VK_KHR_MAINTENANCE1_EXTENSION_NAME);
    }

    static bool HasRequiredDeviceExtensions(PhysicalDevice* device, const dmArray<const char*>& device_extensions, uint32_t device_index, uint32_t device_count)
    {
        for (uint32_t ext_i = 0; ext_i < device_extensions.Size(); ++ext_i)
        {
            if (!IsDeviceExtensionSupported(device, device_extensions[ext_i]))
            {
                dmLogError("Required device extension '%s' is missing for device %s (%d/%d).", device_extensions[ext_i], device->m_Properties.deviceName, device_index, device_count);
                return false;
            }
        }

        return true;
    }

    static VkResult CreateVulkanLogicalDevice(VkInstance instance, VkSurfaceKHR surface, bool require_surface, bool enable_runtime_optional_extensions,
        bool use_validation_layers, PhysicalDevice* physical_device_out, LogicalDevice* logical_device_out, QueueFamily* queue_family_out,
        SwapChainCapabilities* swap_chain_capabilities_out, VkPhysicalDeviceFragmentShaderInterlockFeaturesEXT* fragment_shader_interlock_features_out,
        SwapChainPresentSync* present_sync)
    {
        uint32_t device_count = GetPhysicalDeviceCount(instance);

        if (device_count == 0)
        {
            dmLogError("Could not get any Vulkan devices.");
            return VK_ERROR_INITIALIZATION_FAILED;
        }

        PhysicalDevice* device_list = new PhysicalDevice[device_count];
        memset(device_list, 0, sizeof(PhysicalDevice) * device_count);
        GetPhysicalDevices(instance, &device_list, device_count, NULL);

        dmArray<const char*> required_device_extensions;
        AddRequiredDeviceExtensions(required_device_extensions);

        PhysicalDevice* selected_device = 0x0;
        QueueFamily selected_queue_family;
        SwapChainCapabilities selected_swap_chain_capabilities;

        for (uint32_t i = 0; i < device_count; ++i)
        {
            PhysicalDevice* device = &device_list[i];

            QueueFamily queue_family = require_surface ? GetQueueFamily(device, surface) : GetGraphicsQueueFamily(device);
            if (!queue_family.IsValid())
            {
                dmLogError("Device selection failed for device %s (%d/%d): Could not get a valid queue family.", device->m_Properties.deviceName, i, device_count);
                continue;
            }

            if (!HasRequiredDeviceExtensions(device, required_device_extensions, i, device_count))
            {
                dmLogError("Device selection failed for device %s: Could not find all required device extensions.", device->m_Properties.deviceName);
                continue;
            }

            if (require_surface)
            {
                SwapChainCapabilities swap_chain_capabilities;
                VkResult result = GetSwapChainCapabilities(device->m_Device, surface, swap_chain_capabilities);

                if (result != VK_SUCCESS || swap_chain_capabilities.m_SurfaceFormats.Size() == 0 ||
                    swap_chain_capabilities.m_PresentModes.Size() == 0)
                {
                    dmLogError("Device selection failed for device %s: Could not find a valid swap chain.", device->m_Properties.deviceName);
                    swap_chain_capabilities.m_SurfaceFormats.SetCapacity(0);
                    swap_chain_capabilities.m_PresentModes.SetCapacity(0);
                    continue;
                }

                selected_swap_chain_capabilities.Swap(swap_chain_capabilities);
            }

            selected_device       = device;
            selected_queue_family = queue_family;
            break;
        }

        if (selected_device == 0x0)
        {
            dmLogError("Could not select a suitable Vulkan device.");
            for (uint32_t i = 0; i < device_count; ++i)
            {
                DestroyPhysicalDevice(&device_list[i]);
            }
            delete[] device_list;
            return VK_ERROR_INITIALIZATION_FAILED;
        }

        dmArray<const char*> device_extensions;
        AddRequiredDeviceExtensions(device_extensions);

        void* device_pNext_chain = 0;
        VkPhysicalDevicePresentIdFeaturesKHR present_id_feature_support = {};
        VkPhysicalDevicePresentWaitFeaturesKHR present_wait_feature_support = {};
        VkPhysicalDevicePresentIdFeaturesKHR device_present_id_features = {};
        VkPhysicalDevicePresentWaitFeaturesKHR device_present_wait_features = {};
        VkPhysicalDeviceFeatures2 present_features = {};
        VkPhysicalDeviceSwapchainMaintenance1FeaturesEXT maintenance = {};
        VkPhysicalDeviceHostImageCopyFeaturesEXT host_image_copy_features = {};

        if (enable_runtime_optional_extensions)
        {
            if (present_sync && *present_sync == PRESENT_SYNC_FENCE)
            {
                if (IsDeviceExtensionSupported(selected_device, VK_EXT_SWAPCHAIN_MAINTENANCE_1_EXTENSION_NAME))
                {
                    maintenance.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SWAPCHAIN_MAINTENANCE_1_FEATURES_EXT;
                    VkPhysicalDeviceFeatures2 features = {};
                    features.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2;
                    features.pNext = &maintenance;
                    vkGetPhysicalDeviceFeatures2(selected_device->m_Device, &features);
                }

                if (maintenance.swapchainMaintenance1)
                {
                    device_extensions.OffsetCapacity(1);
                    device_extensions.Push(VK_EXT_SWAPCHAIN_MAINTENANCE_1_EXTENSION_NAME);
                    device_pNext_chain = &maintenance;
                }
                else
                {
                    *present_sync = PRESENT_SYNC_HOST;
                }
            }

            present_id_feature_support.sType   = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PRESENT_ID_FEATURES_KHR;
            present_wait_feature_support.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PRESENT_WAIT_FEATURES_KHR;
            present_id_feature_support.pNext   = &present_wait_feature_support;

            const bool supports_present_wait_extensions =
                (!present_sync || *present_sync == PRESENT_SYNC_SEMAPHORE) &&
                IsDeviceExtensionSupported(selected_device, VK_KHR_PRESENT_ID_EXTENSION_NAME) &&
                IsDeviceExtensionSupported(selected_device, VK_KHR_PRESENT_WAIT_EXTENSION_NAME);

        #if ANDROID
            if (supports_present_wait_extensions && vkGetPhysicalDeviceFeatures2 != 0x0)
        #else
            if (supports_present_wait_extensions)
        #endif
            {
                present_features.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2;
                present_features.pNext = &present_id_feature_support;
                vkGetPhysicalDeviceFeatures2(selected_device->m_Device, &present_features);
            }

            if (supports_present_wait_extensions &&
                present_id_feature_support.presentId &&
                present_wait_feature_support.presentWait)
            {
                device_extensions.OffsetCapacity(2);
                device_extensions.Push(VK_KHR_PRESENT_ID_EXTENSION_NAME);
                device_extensions.Push(VK_KHR_PRESENT_WAIT_EXTENSION_NAME);

                device_present_wait_features.sType       = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PRESENT_WAIT_FEATURES_KHR;
                device_present_wait_features.pNext       = device_pNext_chain;
                device_present_wait_features.presentWait = VK_TRUE;

                device_present_id_features.sType     = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PRESENT_ID_FEATURES_KHR;
                device_present_id_features.pNext     = &device_present_wait_features;
                device_present_id_features.presentId = VK_TRUE;

                device_pNext_chain = &device_present_id_features;
            }

    #if defined(__MACH__)
            // Host image copies preserve the native swizzled PVRTC payload on MoltenVK.
            if (IsDeviceExtensionSupported(selected_device, VK_IMG_FORMAT_PVRTC_EXTENSION_NAME) &&
                IsDeviceExtensionSupported(selected_device, VK_EXT_HOST_IMAGE_COPY_EXTENSION_NAME) &&
                IsDeviceExtensionSupported(selected_device, VK_KHR_COPY_COMMANDS_2_EXTENSION_NAME) &&
                IsDeviceExtensionSupported(selected_device, VK_KHR_FORMAT_FEATURE_FLAGS_2_EXTENSION_NAME))
            {
                host_image_copy_features.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_HOST_IMAGE_COPY_FEATURES_EXT;
                VkPhysicalDeviceFeatures2 features = {};
                features.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2;
                features.pNext = &host_image_copy_features;
                vkGetPhysicalDeviceFeatures2(selected_device->m_Device, &features);
                if (host_image_copy_features.hostImageCopy)
                {
                    device_extensions.OffsetCapacity(3);
                    device_extensions.Push(VK_EXT_HOST_IMAGE_COPY_EXTENSION_NAME);
                    device_extensions.Push(VK_KHR_COPY_COMMANDS_2_EXTENSION_NAME);
                    device_extensions.Push(VK_KHR_FORMAT_FEATURE_FLAGS_2_EXTENSION_NAME);
                    host_image_copy_features.pNext = device_pNext_chain;
                    device_pNext_chain = &host_image_copy_features;
                }
            }

            // Check for optional extensions so that we can enable them if they exist
            if (IsDeviceExtensionSupported(selected_device, VK_IMG_FORMAT_PVRTC_EXTENSION_NAME))
            {
                device_extensions.OffsetCapacity(1);
                device_extensions.Push(VK_IMG_FORMAT_PVRTC_EXTENSION_NAME);
            }

            if (IsDeviceExtensionSupported(selected_device, VK_EXT_METAL_OBJECTS_EXTENSION_NAME))
            {
                device_extensions.OffsetCapacity(1);
                device_extensions.Push(VK_EXT_METAL_OBJECTS_EXTENSION_NAME);
            }
    #endif

    #if defined(__MACH__) && defined(DM_VULKAN_VALIDATION)
            if (use_validation_layers)
            {
                device_extensions.OffsetCapacity(1);
                device_extensions.Push("VK_KHR_portability_subset");
            }
    #endif

            if (fragment_shader_interlock_features_out && IsDeviceExtensionSupported(selected_device, VK_EXT_FRAGMENT_SHADER_INTERLOCK_EXTENSION_NAME))
            {
                memset(fragment_shader_interlock_features_out, 0, sizeof(*fragment_shader_interlock_features_out));
                fragment_shader_interlock_features_out->sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FRAGMENT_SHADER_INTERLOCK_FEATURES_EXT;
                fragment_shader_interlock_features_out->pNext = device_pNext_chain;

                device_extensions.OffsetCapacity(1);
                device_extensions.Push(VK_EXT_FRAGMENT_SHADER_INTERLOCK_EXTENSION_NAME);
                device_pNext_chain = fragment_shader_interlock_features_out;
            }
        }

        uint16_t validation_layers_count;
        const char** validation_layers = GetValidationLayers(&validation_layers_count, use_validation_layers);

        LogicalDevice logical_device;
        memset(&logical_device, 0, sizeof(logical_device));

        VkResult res = CreateLogicalDevice(selected_device, surface, selected_queue_family,
            device_extensions.Begin(), (uint8_t)device_extensions.Size(),
            validation_layers, (uint8_t)validation_layers_count, device_pNext_chain, &logical_device);
        if (res != VK_SUCCESS)
        {
            dmLogError("Could not create a logical Vulkan device, reason: %s", VkResultToStr(res));
            if (logical_device.m_Device != VK_NULL_HANDLE)
            {
                DestroyLogicalDevice(&logical_device);
            }
        }
        else
        {
    #if defined(__MACH__)
            if (host_image_copy_features.hostImageCopy)
            {
                logical_device.m_CopyMemoryToImage = (PFN_vkCopyMemoryToImageEXT) vkGetDeviceProcAddr(logical_device.m_Device, "vkCopyMemoryToImageEXT");

                VkPhysicalDeviceHostImageCopyPropertiesEXT host_copy_properties = {};
                host_copy_properties.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_HOST_IMAGE_COPY_PROPERTIES_EXT;
                VkPhysicalDeviceProperties2 properties = {};
                properties.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2;
                properties.pNext = &host_copy_properties;
                vkGetPhysicalDeviceProperties2(selected_device->m_Device, &properties);

                dmArray<VkImageLayout> copy_layouts;
                copy_layouts.SetCapacity(host_copy_properties.copyDstLayoutCount);
                copy_layouts.SetSize(host_copy_properties.copyDstLayoutCount);
                host_copy_properties.pCopyDstLayouts = copy_layouts.Begin();
                vkGetPhysicalDeviceProperties2(selected_device->m_Device, &properties);
                // Initial uploads can avoid GPU transitions if host copies support the final layout.
                for (uint32_t i = 0; i < host_copy_properties.copyDstLayoutCount; ++i)
                {
                    if (copy_layouts[i] == VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL)
                    {
                        logical_device.m_TransitionImageLayout = (PFN_vkTransitionImageLayoutEXT) vkGetDeviceProcAddr(logical_device.m_Device, "vkTransitionImageLayoutEXT");
                        break;
                    }
                }
            }
    #endif
            if (require_surface)
            {
                dmLogInfo("Vulkan device selected: %s", selected_device->m_Properties.deviceName);
            }

            *physical_device_out = *selected_device;
            memset(selected_device, 0, sizeof(*selected_device));
            *logical_device_out = logical_device;
            *queue_family_out   = selected_queue_family;

            if (swap_chain_capabilities_out)
            {
                swap_chain_capabilities_out->Swap(selected_swap_chain_capabilities);
            }
        }

        if (res != VK_SUCCESS)
        {
            selected_swap_chain_capabilities.m_SurfaceFormats.SetCapacity(0);
            selected_swap_chain_capabilities.m_PresentModes.SetCapacity(0);
        }

        for (uint32_t i = 0; i < device_count; ++i)
        {
            DestroyPhysicalDevice(&device_list[i]);
        }
        delete[] device_list;

        return res;
    }

    static void SetupVulkanAdapterInfo(VulkanContext* context)
    {
        const VkPhysicalDeviceLimits& vk_limits = context->m_PhysicalDevice.m_Properties.limits;
        GraphicsContextLimits& limits = context->m_BaseContext.m_Limits;

        limits.m_MaxTextureSize2D               = vk_limits.maxImageDimension2D;
        limits.m_MaxTextureSize3D               = vk_limits.maxImageDimension3D;
        limits.m_MaxTextureSizeCube             = vk_limits.maxImageDimensionCube;
        limits.m_MaxTextureArrayLayers          = vk_limits.maxImageArrayLayers;

        limits.m_MaxFramebufferWidth            = vk_limits.maxFramebufferWidth;
        limits.m_MaxFramebufferHeight           = vk_limits.maxFramebufferHeight;
        limits.m_MaxColorAttachments            = vk_limits.maxColorAttachments;

        limits.m_MaxSamplersPerStage            = vk_limits.maxPerStageDescriptorSamplers;
        limits.m_MaxTexturesPerStage            = vk_limits.maxPerStageDescriptorSampledImages;
        limits.m_MaxStorageBuffersPerStage      = vk_limits.maxPerStageDescriptorStorageBuffers;
        limits.m_MaxVertexAttributes            = vk_limits.maxVertexInputAttributes;
        limits.m_MaxVertexBuffers               = vk_limits.maxVertexInputBindings;

        limits.m_MaxComputeWorkgroupSizeX       = vk_limits.maxComputeWorkGroupSize[0];
        limits.m_MaxComputeWorkgroupSizeY       = vk_limits.maxComputeWorkGroupSize[1];
        limits.m_MaxComputeWorkgroupSizeZ       = vk_limits.maxComputeWorkGroupSize[2];
        limits.m_MaxComputeWorkgroupInvocations = vk_limits.maxComputeWorkGroupInvocations;
        limits.m_MaxComputeSharedMemorySize     = vk_limits.maxComputeSharedMemorySize;

        limits.m_MaxUniformBufferRange          = vk_limits.maxUniformBufferRange;
        limits.m_MaxStorageBufferRange          = vk_limits.maxStorageBufferRange;

        uint32_t api = context->m_PhysicalDevice.m_Properties.apiVersion;
        context->m_BaseContext.m_AdapterVersionMajor = (uint16_t) VK_VERSION_MAJOR(api);
        context->m_BaseContext.m_AdapterVersionMinor = (uint16_t) VK_VERSION_MINOR(api);

        if (context->m_BaseContext.m_PrintDeviceInfo)
        {
            VulkanPrintDeviceInfo((HContext) context);
        }

        SetupSupportedTextureFormats(context);
    }

    bool InitializeVulkan(HContext _context)
    {
        VulkanContext* context = (VulkanContext*) _context;
        VkResult res = CreateContextWindowSurface(context);
        if (res != VK_SUCCESS)
        {
            dmLogError("Could not create window surface for Vulkan, reason: %s.", VkResultToStr(res));
            return false;
        }

        QueueFamily selected_queue_family;
        LogicalDevice logical_device;
        VkExtent2D requested = context->m_FixedSwapChainExtent;
        if (!requested.width)
        {
        #if defined(DM_PLATFORM_LINUX)
            // Placement and Wayland scaling can change the drawable before the first frame.
            requested.width  = dmPlatform::GetWindowWidth(context->m_BaseContext.m_Window);
            requested.height = dmPlatform::GetWindowHeight(context->m_BaseContext.m_Window);
        #else
            requested.width  = context->m_BaseContext.m_Width;
            requested.height = context->m_BaseContext.m_Height;
        #endif
        }
        context->m_LastCheckedWindowExtent = requested;

        // Unmapped Wayland surfaces never receive frame callbacks. Mailbox lets
        // offscreen captures continue rendering until the game is shown.
        context->m_SwapChainUnmapped = dmPlatform::VulkanIsSurfaceUnmapped(context->m_BaseContext.m_Window);
        const bool want_vsync = context->m_SwapInterval != 0 && !context->m_SwapChainUnmapped;
        const uint32_t buffer_flags = context->m_BaseContext.m_DisableDepthStencil ? BUFFER_TYPE_COLOR0_BIT : (BUFFER_TYPE_COLOR0_BIT | BUFFER_TYPE_DEPTH_BIT);
        VkSampleCountFlagBits vk_closest_multisample_flag;
        PFN_vkWaitForPresentKHR wait_for_present = 0;

        res = CreateVulkanLogicalDevice(context->m_Instance, context->m_WindowSurface, true, true, context->m_UseValidationLayers,
                                        &context->m_PhysicalDevice, &logical_device, &selected_queue_family, &context->m_SwapChainCapabilities, &context->m_FragmentShaderInterlockFeatures,
                                        &context->m_PresentSync);
        if (res != VK_SUCCESS)
        {
            goto bail;
        }

        context->m_LogicalDevice    = logical_device;
        if (context->m_PresentSync == PRESENT_SYNC_SEMAPHORE)
        {
            wait_for_present = (PFN_vkWaitForPresentKHR)vkGetDeviceProcAddr(logical_device.m_Device, "vkWaitForPresentKHR");
        }

        SetupVulkanAdapterInfo(context);
        vk_closest_multisample_flag = GetClosestSampleCountFlag(&context->m_PhysicalDevice, buffer_flags, dmPlatform::GetWindowStateParam(context->m_BaseContext.m_Window, WINDOW_STATE_SAMPLE_COUNT));

        // Create swap chain
        InitializeVulkanTexture(&context->m_ResolveTexture);
        context->m_SwapChain = new SwapChain(context->m_WindowSurface, vk_closest_multisample_flag, context->m_SwapChainCapabilities, selected_queue_family, &context->m_ResolveTexture, wait_for_present);

        res = UpdateSwapChain(&context->m_PhysicalDevice, &context->m_LogicalDevice, &requested.width, &requested.height, want_vsync, context->m_SwapChainCapabilities, context->m_SwapChain, context->m_PresentSync);
        if (res != VK_SUCCESS)
        {
            dmLogError("Could not create a swap chain for Vulkan, reason: %s", VkResultToStr(res));
            goto bail;
        }

        // Desktop windows already report drawable pixels. Writing them back can trigger a resize during initialization.
    #if !defined(__MACH__) && !defined(_WIN32) && !defined(DM_PLATFORM_LINUX)
        if (!context->m_FixedSwapChainExtent.width && (requested.width != context->m_BaseContext.m_Width || requested.height != context->m_BaseContext.m_Height))
        {
            dmPlatform::SetWindowSize(context->m_BaseContext.m_Window, requested.width, requested.height);
        }
    #endif

        context->m_PipelineCache.SetCapacity(32,64);

        // Create a Vulkan pipeline cache so the driver can reuse compiled
        // shader/pipeline state across pipeline creation calls within
        // the same session. Passing an empty initialData for now.
        // Disk serialization can be added later for cross-session warm starts.
        {
            VkPipelineCacheCreateInfo vk_pipeline_cache_info;
            memset(&vk_pipeline_cache_info, 0, sizeof(vk_pipeline_cache_info));
            vk_pipeline_cache_info.sType = VK_STRUCTURE_TYPE_PIPELINE_CACHE_CREATE_INFO;

            res = vkCreatePipelineCache(context->m_LogicalDevice.m_Device, &vk_pipeline_cache_info, 0, &context->m_VkPipelineCache);
            if (res != VK_SUCCESS)
            {
                dmLogError("Failed to create the Vulkan pipeline cache: %s", VkResultToStr(res));
                goto bail;
            }
        }

        context->m_TextureSamplers.SetCapacity(4);
        context->m_FenceResourcesToDestroy.Allocate(8);
        context->m_PolygonOffsetFactor  = 0.0f;
        context->m_PolygonOffsetUnits   = 0.0f;
        context->m_PolygonOffsetChanged = 1;

        // Pre-allocate the dynamic offset buffer to the maximum possible size.
        // This avoids malloc/realloc in the per-draw PrepareScratchBuffer path.
        context->m_DynamicOffsetBufferSize = MAX_SET_COUNT * MAX_BINDINGS_PER_SET_COUNT;
        context->m_DynamicOffsetBuffer     = (uint32_t*) malloc(sizeof(uint32_t) * context->m_DynamicOffsetBufferSize);
        memset(context->m_DynamicOffsetBuffer, 0, sizeof(uint32_t) * context->m_DynamicOffsetBufferSize);

        context->m_AsyncProcessingSupport = context->m_JobContext != 0x0 && dmThread::PlatformHasThreadSupport();
        if (context->m_AsyncProcessingSupport)
        {
            InitializeSetTextureAsyncState(context->m_SetTextureAsyncState);
            context->m_BaseContext.m_AssetHandleContainerMutex = dmMutex::New();
        }

        // Create framebuffers, default renderpass etc.
        res = CreateMainRenderingResources(context);
        if (res != VK_SUCCESS)
        {
            dmLogError("Could not create main rendering resources for Vulkan, reason: %s", VkResultToStr(res));
            goto bail;
        }

        return true;
    bail:
        // The caller owns the partially initialized context and releases it.
        return false;
    }

    static bool VulkanIsSupported()
    {
#if defined(DM_PLATFORM_VENDOR)
        // If we are on a private platform, and this driver is registered, then it's already supported.
        // We do this skip to avoid calling NativeInit(), or creating an extra api to support creating a vendor specific device twice with
        // memory etc.
        // It might make more sense if this function was queried with some actual parameters, but as it is now
        // it is merely a question of "is Vulkan supported at all on this platform" /MAWE
        return true;
#else

    #if ANDROID
        bool use_vkquality = false;
        for (uint32_t i = 0; i < GetRegisteredAdaptersCount(); ++i)
        {
            if (GetAdapterFamily(GetRegisteredAdapter(i)) == ADAPTER_FAMILY_OPENGLES)
            {
                use_vkquality = true;
                break;
            }
        }
    #endif

    #if defined(VK_NO_PROTOTYPES)
        if (!LoadVulkanLibrary())
        {
            dmLogError("Could not load Vulkan functions.");
            return 0x0;
        }
    #endif

        uint16_t extensionNameCount = 0;
        const char** extensionNames = GetExtensionNames(&extensionNameCount);
        if (!extensionNameCount)
        {
            return false;
        }

    #ifdef DM_VULKAN_VALIDATION
        dmArray<const char*> support_probe_extension_names;
        support_probe_extension_names.SetCapacity(extensionNameCount + 1);
        for (uint16_t i = 0; i < extensionNameCount; ++i)
        {
            support_probe_extension_names.Push(extensionNames[i]);
        }

        const char* portabilityExt = VK_KHR_PORTABILITY_ENUMERATION_EXTENSION_NAME;
        support_probe_extension_names.Push(portabilityExt);

        extensionNames     = support_probe_extension_names.Begin();
        extensionNameCount = (uint16_t) support_probe_extension_names.Size();
    #endif

        uint32_t vk_api_version = VK_MAKE_API_VERSION(0, 1, 0, 0);

        VkInstance inst;
        VkResult res = CreateInstance(&inst, vk_api_version, extensionNames, extensionNameCount, 0, 0, 0, 0, 0);
        bool is_supported = res == VK_SUCCESS;

        if (res == VK_SUCCESS)
        {
        #if defined(VK_NO_PROTOTYPES)
            LoadVulkanFunctions(inst);
        #endif
            PhysicalDevice physical_device;
            LogicalDevice logical_device;
            QueueFamily queue_family;
            memset(&physical_device, 0, sizeof(physical_device));
            memset(&logical_device, 0, sizeof(logical_device));

            res = CreateVulkanLogicalDevice(inst, VK_NULL_HANDLE, false, false, false,
                &physical_device, &logical_device, &queue_family, 0x0, 0x0, 0x0);

            if (res == VK_SUCCESS)
            {
            #if ANDROID
                if (use_vkquality && !AndroidVulkanIsRecommended(&physical_device.m_Properties))
                {
                    is_supported = false;
                }
            #endif
                DestroyLogicalDevice(&logical_device);
                DestroyPhysicalDevice(&physical_device);
            }

            DestroyInstance(&inst);
        }

        return res == VK_SUCCESS && is_supported;
#endif
    }

    static void VulkanDeleteContext(HContext context);

    static void OnNativeWindowClose(void* user_data)
    {
        VulkanContext* context = (VulkanContext*)user_data;
        // The hook is consumed. The handle can be deleted or reopened before graphics teardown.
        context->m_WindowCloseCallbackInstalled = 0;
        if (!dmPlatform::VULKAN_RELEASE_SWAP_CHAIN_ON_WINDOW_CLOSE)
        {
            context->m_SwapChain->RetireLastPresent(context->m_LogicalDevice.m_Device);
            return;
        }

        // Keep the device alive for the owner's remaining resource cleanup.
        context->m_BaseContext.m_Window = 0;
        context->m_FrameBegun = 0;
        SynchronizeDevice(&context->m_LogicalDevice);
        DestroySwapChainResources(context);
        context->m_SwapChain->m_Surface = VK_NULL_HANDLE;
        DestroyWindowSurface(context);
    }

    static HContext VulkanNewContext(const ContextParams& params)
    {
        if (g_VulkanContext == 0x0)
        {
            if (!NativeInit(params))
            {
                return 0x0;
            }

            uint16_t extension_names_count;
            const char** extension_names = GetExtensionNames(params.m_Window, &extension_names_count);
            if (!extension_names_count)
            {
                return 0;
            }

            uint16_t validation_layers_count;
            const char** validation_layers = GetValidationLayers(&validation_layers_count, params.m_UseValidationLayers);
            uint16_t validation_layers_ext_count;
            const char** validation_layers_ext = GetValidationLayersExt(&validation_layers_ext_count);

            uint32_t vk_api_version = VK_MAKE_API_VERSION(0, params.m_GraphicsApiVersionMajorHint, params.m_GraphicsApiVersionMinorHint, 0);

            VkInstance vk_instance;
            SwapChainPresentSync present_sync = PRESENT_SYNC_SEMAPHORE;
            if (CreateInstance(&vk_instance,
                                vk_api_version,
                                extension_names, extension_names_count,
                                validation_layers, validation_layers_count,
                                validation_layers_ext, validation_layers_ext_count, &present_sync) != VK_SUCCESS)
            {
                dmLogError("Could not create Vulkan instance");
                return 0x0;
            }

        #if defined(VK_NO_PROTOTYPES)
            LoadVulkanFunctions(vk_instance);
        #endif

            g_VulkanContext = new VulkanContext(params, vk_instance);
            g_VulkanContext->m_PresentSync = present_sync;

            if (NativeInitializeContext((HContext) g_VulkanContext))
            {
                if (dmPlatform::VULKAN_RELEASE_SWAP_CHAIN_ON_WINDOW_CLOSE || g_VulkanContext->m_SwapChain->m_WaitForPresent)
                {
                    dmPlatform::WindowWillCloseCallback callback;
                    callback.m_Callback = OnNativeWindowClose;
                    callback.m_UserData = g_VulkanContext;
                    dmPlatform::SetWindowWillCloseCallback(params.m_Window, callback);
                    g_VulkanContext->m_WindowCloseCallbackInstalled = 1;
                }

                return (HContext) g_VulkanContext;
            }

            VulkanDeleteContext((HContext) g_VulkanContext);
        }

        return 0x0;
    }

    static void VulkanDeleteContext(HContext _context)
    {
        VulkanContext* context = (VulkanContext*) _context;
        if (context != 0x0)
        {
            VulkanCloseWindow(_context);

            for (uint32_t i = 0; i < DM_MAX_FRAMES_IN_FLIGHT; ++i)
            {
                delete context->m_MainResourcesToDestroy[i];
            }

            ResetSetTextureAsyncState(context->m_SetTextureAsyncState);

            if (context->m_BaseContext.m_AssetHandleContainerMutex)
            {
                dmMutex::Delete(context->m_BaseContext.m_AssetHandleContainerMutex);
            }

            delete context;
            g_VulkanContext = 0x0;
        }
    }

    static void VulkanFinalize()
    {
        NativeExit();
    }

    static void RecordVertexIndexUpload(VkCommandBuffer command_buffer, const PendingBufferUpload& upload)
    {
        DeviceBuffer* buffer = upload.m_Buffer;
        VkAccessFlags reads = buffer->m_Usage & VK_BUFFER_USAGE_VERTEX_BUFFER_BIT
            ? VK_ACCESS_VERTEX_ATTRIBUTE_READ_BIT : VK_ACCESS_INDEX_READ_BIT;
        VkBufferMemoryBarrier barrier = {};
        barrier.sType = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER;
        barrier.srcAccessMask = reads | VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_TRANSFER_WRITE_BIT;
        barrier.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        barrier.buffer = buffer->m_Allocation.m_Handle.m_Buffer;
        barrier.offset = upload.m_Region.dstOffset;
        barrier.size = upload.m_Region.size;
        // Order the copy after earlier draws and updates, including previous frames.
        // GPU-ordered writes preserve old draws without replacing or reading back storage.
        vkCmdPipelineBarrier(command_buffer, VK_PIPELINE_STAGE_VERTEX_INPUT_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT,
                             VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, 0, 1, &barrier, 0, 0);
        vkCmdCopyBuffer(command_buffer, upload.m_Source, barrier.buffer, 1, &upload.m_Region);
        barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        barrier.dstAccessMask = reads;
        vkCmdPipelineBarrier(command_buffer, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_VERTEX_INPUT_BIT,
                             0, 0, 0, 1, &barrier, 0, 0);
    }

    static VkResult RecordBufferUploadBatch(VulkanContext* context, const PendingBufferUpload* uploads, uint32_t count)
    {
        VkDevice device = context->m_LogicalDevice.m_Device;
        const uint32_t slot = context->m_CurrentFrameInFlight;
        VkCommandBuffer cmd = context->m_MainCommandBuffers[slot];
        FrameResource& frame = context->m_FrameResources[slot];
        BufferUploadPool& frame_pool = context->m_BufferUploadPools[slot];
        if (!context->m_FrameBegun)
        {
            // A full pre-frame batch only needs the graphics queue. The slot's last
            // submission must retire before we can use its command buffer again.
            VkResult result = vkWaitForFences(device, 1, &frame.m_SubmitFence, VK_TRUE, UINT64_MAX);
            if (result != VK_SUCCESS)
            {
                return result;
            }

            VkCommandBufferBeginInfo begin = {};
            begin.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
            begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
            result = vkBeginCommandBuffer(cmd, &begin);
            if (result != VK_SUCCESS)
            {
                return result;
            }
        }

        // TODO: Benchmark grouping pre-frame copies to distinct buffers on a discrete GPU.
        // Each group could share one barrier call before the copies and one after.
        // Keep a transfer barrier between copies that write overlapping destination ranges.
        for (uint32_t i = 0; i < count; ++i)
        {
            RecordVertexIndexUpload(cmd, uploads[i]);
        }

        if (!context->m_FrameBegun)
        {
            VkFence fence;
            VkResult result = SubmitCommandBuffer(&context->m_LogicalDevice, cmd, &fence);
            if (result != VK_SUCCESS)
            {
                return result;
            }

            // Publish the new fence only after submission succeeds. On failure the
            // old fence stays signaled and all pending source slices can be retried.
            vkDestroyFence(device, frame.m_SubmitFence, 0);
            frame.m_SubmitFence = fence;
            ResetBufferUploadPool(device, &frame_pool, BUFFER_UPLOAD_FRAME_CACHE_LIMIT);
        }

        for (uint32_t i = 0; i < count; ++i)
        {
            DeviceBuffer* buffer = uploads[i].m_Buffer;
            TouchResource(context, buffer);
            buffer->m_HasPendingUpload = 0;
            buffer->m_PendingFullUpload = 0;
        }

        frame_pool.m_Blocks.Swap(context->m_PendingBufferUploadPool.m_Blocks);
        return VK_SUCCESS;
    }

    static VkResult FlushPendingBufferUploads(VulkanContext* context)
    {
        dmArray<PendingBufferUpload>& uploads = context->m_PendingBufferUploads;
        if (uploads.Empty())
        {
            ResetPendingBufferUploadPool(context);
            return VK_SUCCESS;
        }

        VkResult result = RecordBufferUploadBatch(context, uploads.Begin(), uploads.Size());
        if (result == VK_SUCCESS)
        {
            uploads.SetSize(0);
            context->m_PendingBufferUploadBytes = 0;
        }

        return result;
    }

    static void MarkSwapChainSuboptimal(VulkanContext* context)
    {
        context->m_SwapChainNeedsRecheck = 1;
        dmLogOnceDebug("Vulkan swapchain is suboptimal. Rechecking surface capabilities before the next frame.");
    }

    static bool AcquireFrameImage(VulkanContext* context)
    {
        if (EnsureSwapChainReady(context) != VK_SUCCESS)
        {
            return false;
        }

        VkDevice vk_device = context->m_LogicalDevice.m_Device;
        uint32_t frameInFlight = context->m_CurrentFrameInFlight;
        FrameResource& currentFrame = context->m_FrameResources[frameInFlight];

        // Wait for GPU to finish work for this frame-in-flight
        VkResult fence_result = vkWaitForFences(vk_device, 1, &currentFrame.m_SubmitFence, VK_TRUE, UINT64_MAX);
        CHECK_VK_ERROR(fence_result);
        if (fence_result != VK_SUCCESS)
        {
            return false;
        }

        // On the graphics queue this fence also retires draws from earlier submissions.
        context->m_CompletedFrameSerial = dmMath::Max(context->m_CompletedFrameSerial, context->m_SubmittedFrameSerial[frameInFlight]);

        // Every copy referencing this frame slot's staging storage has completed.
        ResetBufferUploadPool(vk_device, &context->m_BufferUploadPools[frameInFlight], BUFFER_UPLOAD_FRAME_CACHE_LIMIT);
        // Acquire next swap chain image
        VkResult res = context->m_SwapChain->Advance(vk_device, currentFrame.m_ImageAvailable);
        if (res == VK_ERROR_OUT_OF_DATE_KHR)
        {
            context->m_SwapChainNeedsRebuild = 1;
            if (EnsureSwapChainReady(context) != VK_SUCCESS)
            {
                return false;
            }

            res = context->m_SwapChain->Advance(vk_device, currentFrame.m_ImageAvailable);
        }

        if (res == VK_SUBOPTIMAL_KHR)
        {
            MarkSwapChainSuboptimal(context);
        }
        else if (res == VK_ERROR_OUT_OF_DATE_KHR)
        {
            // The replacement can also become out of date. Keep the fence signaled
            // and retry recreation before acquiring on a later frame.
            context->m_SwapChainNeedsRebuild = 1;
            return false;
        }
        else if (res != VK_SUCCESS)
        {
            if (res == VK_ERROR_SURFACE_LOST_KHR)
            {
                context->m_WindowSurfaceNeedsReplacement = 1;
            }
            dmLogOnceError("Failed to acquire a Vulkan swapchain image: %s", VkResultToStr(res));
            return false;
        }

        return true;
    }

    static void VulkanBeginFrame(HContext _context)
    {
        VulkanContext* context = (VulkanContext*) _context;
        if (context->m_FrameBegun || !context->m_BaseContext.m_Window)
        {
            return;
        }

        NativeBeginFrame(_context);
        VkDevice vk_device = context->m_LogicalDevice.m_Device;
        bool acquired = AcquireFrameImage(context);
        FlushFenceResourcesToDestroy(context);
        if (!acquired)
        {
            // The frame slot will not advance while the surface is unavailable.
            // Poll all slots so completed submissions can release their resources.
            for (uint32_t i = 0; i < context->m_NumFramesInFlight; ++i)
            {
                ResourcesToDestroyList* resources = context->m_MainResourcesToDestroy[i];
                BufferUploadPool* pool = &context->m_BufferUploadPools[i];
                if ((!resources->Empty() || !pool->m_Blocks.Empty()) &&
                    vkGetFenceStatus(vk_device, context->m_FrameResources[i].m_SubmitFence) == VK_SUCCESS)
                {
                    FlushResourcesToDestroy(context, resources);
                    ResetBufferUploadPool(vk_device, pool, BUFFER_UPLOAD_IDLE_BUDGET);
                }
            }

            NativeCancelFrame(context);
            return;
        }

        uint32_t frameInFlight = context->m_CurrentFrameInFlight;
        FrameResource& currentFrame = context->m_FrameResources[frameInFlight];
        // Only reset after a successful acquire. If we bail before submitting, the fence must stay signaled.
        vkResetFences(vk_device, 1, &currentFrame.m_SubmitFence);

        FlushResourcesToDestroy(context, context->m_MainResourcesToDestroy[frameInFlight]);

        // Reset per-frame scratch buffer and descriptor pools
        ScratchBuffer* scratch = &context->m_MainScratchBuffers[frameInFlight];
        context->m_DescriptorAllocatorGeneration[frameInFlight]++;
        ResetScratchBuffer(vk_device, scratch);

        VkResult res = scratch->m_DeviceBuffer.m_Allocation.MapMemory(vk_device);
        CHECK_VK_ERROR(res);

        // Begin command buffer for this frame-in-flight
        VkCommandBufferBeginInfo beginInfo = {};
        beginInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
        beginInfo.flags = VK_COMMAND_BUFFER_USAGE_SIMULTANEOUS_USE_BIT;

        VkCommandBuffer cmd = context->m_MainCommandBuffers[frameInFlight];
        vkBeginCommandBuffer(cmd, &beginInfo);

        // Set framebuffer for the acquired swap chain image
        VulkanRenderTarget* rt = GetAssetFromContainer<VulkanRenderTarget>(context->m_BaseContext.m_AssetHandleContainer, context->m_MainRenderTarget);
        rt->m_Handle.m_Framebuffer = context->m_MainFrameBuffers[context->m_SwapChain->m_ImageIndex];
        rt->m_ResumePass = 0; // A newly acquired image is a new activation.

        context->m_FrameBegun             = 1;
        context->m_ImageAvailableConsumed = 0;
        context->m_MainRTBegunThisFrame   = 0;
        context->m_CurrentPipeline        = 0;
        context->m_PolygonOffsetChanged   = 1;
        context->m_FrameSerial++;

        // Update current swapchain texture for rendering
        _context->m_AcquiredBackbufferWidth = context->m_SwapChain->m_ImageExtent.width;
        _context->m_AcquiredBackbufferHeight = context->m_SwapChain->m_ImageExtent.height;
        VulkanTexture* tex_sc = GetAssetFromContainer<VulkanTexture>(context->m_BaseContext.m_AssetHandleContainer, context->m_CurrentSwapchainTexture);
        assert(tex_sc);
        memset(tex_sc, 0, sizeof(VulkanTexture));

        tex_sc->m_Handle.m_Image        = context->m_SwapChain->Image();
        tex_sc->m_Handle.m_ImageView    = context->m_SwapChain->ImageView();
        tex_sc->m_Base.m_Width          = context->m_SwapChain->m_ImageExtent.width;
        tex_sc->m_Base.m_Height         = context->m_SwapChain->m_ImageExtent.height;
        tex_sc->m_Format                = context->m_SwapChain->m_SurfaceFormat.format;
        tex_sc->m_Base.m_OriginalWidth  = tex_sc->m_Base.m_Width;
        tex_sc->m_Base.m_OriginalHeight = tex_sc->m_Base.m_Height;
        tex_sc->m_Base.m_Type           = TEXTURE_TYPE_2D;
        tex_sc->m_Base.m_Format         = TEXTURE_FORMAT_BGRA8U;
        tex_sc->m_Base.m_NumTextureIds  = 1;
        tex_sc->m_Base.m_Depth          = 1;
        tex_sc->m_Base.m_OriginalDepth  = 1;
        tex_sc->m_Base.m_MipMapCount    = 1;
        tex_sc->m_Base.m_PageCount      = 1;
        tex_sc->m_Base.m_UsageHintFlags = TEXTURE_USAGE_FLAG_SAMPLE;
        tex_sc->m_LayerCount            = 1;
        tex_sc->m_UsageFlags            = VK_IMAGE_USAGE_SAMPLED_BIT; // same as GetVulkanUsageFromHints(TEXTURE_USAGE_FLAG_SAMPLE)
        dmAtomicStore32(&tex_sc->m_Base.m_DataState, 0);
        FlushPendingBufferUploads(context);
    }


    static void VulkanFlip(HContext _context)
    {
        DM_PROFILE(__FUNCTION__);
        VulkanContext* context = (VulkanContext*) _context;

        if (!context->m_FrameBegun)
        {
            return;
        }

        uint32_t frameInFlight = context->m_CurrentFrameInFlight;
        FrameResource& currentFrame = context->m_FrameResources[frameInFlight];

        // Determine the swapchain image we rendered to
        uint32_t swapchainImageIndex = context->m_SwapChain->m_ImageIndex;
        VkSemaphore renderFinishedSemaphore = context->m_SwapChain->m_ImageSync[swapchainImageIndex].m_RenderFinished;

        BeginPendingRenderTargetClear(context);

        // End the current render pass
        EndRenderPass(context);

        // Present still requires a valid swapchain image layout even on frames that never
        // materialized the main render pass.
        if (!context->m_MainRTBegunThisFrame)
        {
            DM_MUTEX_SCOPED_LOCK(context->m_BaseContext.m_AssetHandleContainerMutex);
            VulkanTexture* tex_sc = GetAssetFromContainer<VulkanTexture>(context->m_BaseContext.m_AssetHandleContainer, context->m_CurrentSwapchainTexture);
            TransitionImageLayoutWithCmdBuffer(
                &context->m_LogicalDevice,
                context->m_MainCommandBuffers[frameInFlight],
                tex_sc,
                VK_IMAGE_ASPECT_COLOR_BIT,
                VK_IMAGE_LAYOUT_PRESENT_SRC_KHR,
                0,
                1);
        }

        // Finish recording the command buffer for this frame-in-flight
        VkCommandBuffer cmd = context->m_MainCommandBuffers[frameInFlight];
        VkResult res = vkEndCommandBuffer(cmd);
        CHECK_VK_ERROR(res);

        // Submit the command buffer
        VkPipelineStageFlags waitStages = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
        VkSubmitInfo submitInfo = {};
        submitInfo.sType                = VK_STRUCTURE_TYPE_SUBMIT_INFO;
        submitInfo.waitSemaphoreCount   = context->m_ImageAvailableConsumed ? 0 : 1;
        submitInfo.pWaitSemaphores      = &currentFrame.m_ImageAvailable;
        submitInfo.pWaitDstStageMask    = &waitStages;
        submitInfo.commandBufferCount   = 1;
        submitInfo.pCommandBuffers      = &cmd;
        submitInfo.signalSemaphoreCount = renderFinishedSemaphore ? 1 : 0;
        submitInfo.pSignalSemaphores    = &renderFinishedSemaphore;

        res = QueueSubmit(&context->m_LogicalDevice, 1, &submitInfo, currentFrame.m_SubmitFence);
        if (res == VK_SUCCESS)
        {
            context->m_SubmittedFrameSerial[frameInFlight] = context->m_FrameSerial;
            res = context->m_SwapChain->Present(&context->m_LogicalDevice, currentFrame.m_SubmitFence);
        }

        if (res == VK_ERROR_SURFACE_LOST_KHR)
        {
            context->m_WindowSurfaceNeedsReplacement = 1;
        }
        else if (res == VK_ERROR_OUT_OF_DATE_KHR)
        {
            context->m_SwapChainNeedsRebuild = 1;
        }
        else if (res == VK_SUBOPTIMAL_KHR)
        {
            MarkSwapChainSuboptimal(context);
        }
        else if (res != VK_SUCCESS)
        {
            CHECK_VK_ERROR(res);
        }

        // Advance frame-in-flight index
        context->m_CurrentFrameInFlight = (context->m_CurrentFrameInFlight + 1) % context->m_NumFramesInFlight;
        context->m_FrameBegun = 0;
        ClearCurrentSwapchainImage(context);

    #if defined(ANDROID) || defined(DM_PLATFORM_IOS) || defined(DM_PLATFORM_VENDOR)
        dmPlatform::SwapBuffers(context->m_BaseContext.m_Window);
    #endif
    }

    static void VulkanClear(HContext _context, uint32_t flags, uint8_t red, uint8_t green, uint8_t blue, uint8_t alpha, float depth, uint32_t stencil)
    {
        DM_PROFILE(__FUNCTION__);

        VulkanContext* context = (VulkanContext*) _context;
        if (!context->m_FrameBegun)
        {
            return;
        }

        assert(context->m_CurrentRenderTarget);

        VulkanRenderTarget* current_rt = GetAssetFromContainer<VulkanRenderTarget>(context->m_BaseContext.m_AssetHandleContainer, context->m_CurrentRenderTarget);

        const BufferType color_buffers[] = {
            BUFFER_TYPE_COLOR0_BIT,
            BUFFER_TYPE_COLOR1_BIT,
            BUFFER_TYPE_COLOR2_BIT,
            BUFFER_TYPE_COLOR3_BIT,
        };

        float r = ((float)red)/255.0f;
        float g = ((float)green)/255.0f;
        float b = ((float)blue)/255.0f;
        float a = ((float)alpha)/255.0f;

        const bool is_main_rt = current_rt->m_Base.m_Id == DM_RENDERTARGET_BACKBUFFER_ID;
        const bool has_depth_stencil = is_main_rt ? !context->m_BaseContext.m_DisableDepthStencil : current_rt->m_TextureDepthStencil != 0;
        VkImageAspectFlags clear_aspects = 0;
        bool clear_all_depth_stencil = false;
        if ((flags & (BUFFER_TYPE_DEPTH_BIT | BUFFER_TYPE_STENCIL_BIT)) && has_depth_stencil)
        {
            const VkFormat format = is_main_rt ? context->m_MainTextureDepthStencil.m_Format :
                                    GetAssetFromContainer<VulkanTexture>(context->m_BaseContext.m_AssetHandleContainer, current_rt->m_TextureDepthStencil)->m_Format;
            const VkImageAspectFlags aspects = GetDefaultDepthAndStencilAspectFlags(format);
            const VkImageAspectFlags requested_aspects = ((flags & BUFFER_TYPE_DEPTH_BIT) ? VK_IMAGE_ASPECT_DEPTH_BIT : 0) |
                                                         ((flags & BUFFER_TYPE_STENCIL_BIT) ? VK_IMAGE_ASPECT_STENCIL_BIT : 0);
            clear_aspects = aspects & requested_aspects;
            clear_all_depth_stencil = clear_aspects == aspects;
        }

        // COLOR0_BIT signals that all color attachments should be cleared to the same value.
        const bool clear_all_colors = (flags & BUFFER_TYPE_COLOR0_BIT) != 0;
        // The combined pass clears every depth/stencil aspect. The main target's
        // clear variants alias each other, so a mid-frame color-only clear must use LOAD.
        const bool can_fold_combined_clear = clear_all_depth_stencil && current_rt->m_Handle.m_RenderPassClearColorDepth != VK_NULL_HANDLE;
        const bool can_fold_color_clear = !clear_aspects && current_rt->m_Handle.m_RenderPassClear != VK_NULL_HANDLE && (!is_main_rt || !context->m_MainRTBegunThisFrame);

        if (!context->m_RenderTargetBound && (clear_all_colors || current_rt->m_Base.m_ColorAttachmentCount == 0) &&
            (can_fold_combined_clear || can_fold_color_clear))
        {
            // Record clear colors on the RT; BeginRenderPass reads these into pClearValues.
            for (int i = 0; i < current_rt->m_Base.m_ColorAttachmentCount; ++i)
            {
                current_rt->m_ColorAttachmentClearValue[i][0] = r;
                current_rt->m_ColorAttachmentClearValue[i][1] = g;
                current_rt->m_ColorAttachmentClearValue[i][2] = b;
                current_rt->m_ColorAttachmentClearValue[i][3] = a;
            }
            current_rt->m_HasPendingClearColor = current_rt->m_Base.m_ColorAttachmentCount > 0;
            if (can_fold_combined_clear)
            {
                current_rt->m_DepthAttachmentClearValue   = depth;
                current_rt->m_StencilAttachmentClearValue = stencil;
                current_rt->m_HasPendingClearDepth        = 1;
            }
            if (!current_rt->m_HasPendingClearColor)
            {
                // A compute dispatch can sample the cleared depth image without a target switch.
                BeginRenderPass(context, context->m_CurrentRenderTarget);
            }
            return;
        }

        uint32_t attachment_count = 0;
        VkClearAttachment vk_clear_attachments[MAX_BUFFER_COLOR_ATTACHMENTS + 1];
        memset(vk_clear_attachments, 0, sizeof(vk_clear_attachments));

        VkClearRect vk_clear_rect;
        vk_clear_rect.rect.offset.x      = 0;
        vk_clear_rect.rect.offset.y      = 0;
        vk_clear_rect.rect.extent.width  = current_rt->m_Extent.width;
        vk_clear_rect.rect.extent.height = current_rt->m_Extent.height;
        vk_clear_rect.baseArrayLayer     = 0;
        vk_clear_rect.layerCount         = 1;

        for (int i = 0; i < current_rt->m_Base.m_ColorAttachmentCount; ++i)
        {
            if (clear_all_colors || (flags & color_buffers[i]))
            {
                VkClearAttachment& vk_color_attachment          = vk_clear_attachments[attachment_count++];
                vk_color_attachment.aspectMask                  = VK_IMAGE_ASPECT_COLOR_BIT;
                vk_color_attachment.colorAttachment             = i;
                vk_color_attachment.clearValue.color.float32[0] = r;
                vk_color_attachment.clearValue.color.float32[1] = g;
                vk_color_attachment.clearValue.color.float32[2] = b;
                vk_color_attachment.clearValue.color.float32[3] = a;
            }
        }

        if (clear_aspects)
        {
            VkClearAttachment& vk_depth_attachment = vk_clear_attachments[attachment_count++];
            vk_depth_attachment.aspectMask = clear_aspects;
            vk_depth_attachment.clearValue.depthStencil.stencil = stencil;
            vk_depth_attachment.clearValue.depthStencil.depth   = depth;
        }

        if (attachment_count)
        {
            BeginRenderPass(context, context->m_CurrentRenderTarget);
            vkCmdClearAttachments(context->m_MainCommandBuffers[context->m_CurrentFrameInFlight],
                                  attachment_count, vk_clear_attachments, 1, &vk_clear_rect);
        }
    }

    static void DeviceBufferUploadHelper(VulkanContext* context, const void* data, uint32_t size, uint32_t offset, DeviceBuffer* bufferOut)
    {
        VkResult res;

        if (bufferOut->m_Allocation.m_Handle.m_Buffer == VK_NULL_HANDLE)
        {
            res = CreateDeviceBuffer(context->m_PhysicalDevice.m_Device, context->m_LogicalDevice.m_Device,
                size, VK_MEMORY_PROPERTY_HOST_COHERENT_BIT | VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT, bufferOut);
            CHECK_VK_ERROR(res);
        }

        res = WriteToDeviceBuffer(context->m_LogicalDevice.m_Device, size, offset, data, &bufferOut->m_Allocation);
        CHECK_VK_ERROR(res);
        if (context->m_FrameBegun)
        {
            TouchResource(context, bufferOut);
        }
    }

    static Pipeline* GetOrCreateComputePipeline(VkDevice vk_device, VkPipelineCache vk_pipeline_cache, PipelineCache& pipelineCache, VulkanProgram* program)
    {
        HashState64 pipeline_hash_state;
        dmHashInit64(&pipeline_hash_state, false);
        dmHashUpdateBuffer64(&pipeline_hash_state, &program->m_Hash, sizeof(program->m_Hash));

        uint64_t pipeline_hash = dmHashFinal64(&pipeline_hash_state);
        Pipeline* cached_pipeline = pipelineCache.Get(pipeline_hash);

        if (!cached_pipeline)
        {
            Pipeline new_pipeline = {};

            VkResult res = CreateComputePipeline(vk_device, vk_pipeline_cache, program, &new_pipeline);
            if (res != VK_SUCCESS || new_pipeline == VK_NULL_HANDLE)
            {
                dmLogWarning("Failed to create Vulkan compute pipeline (%s, pipeline hash: %llu, program hash: %llu)",
                             VkResultToStr(res), (unsigned long long) pipeline_hash, (unsigned long long) program->m_Hash);
                if (new_pipeline != VK_NULL_HANDLE)
                {
                    vkDestroyPipeline(vk_device, new_pipeline, 0);
                }
                return 0;
            }

            if (pipelineCache.Full())
            {
                pipelineCache.SetCapacity(32, pipelineCache.Capacity() + 4);
            }

            pipelineCache.Put(pipeline_hash, new_pipeline);
            cached_pipeline = pipelineCache.Get(pipeline_hash);

            dmLogDebug("Created new VK Compute Pipeline with hash %llu", (unsigned long long) pipeline_hash);
        }

        return cached_pipeline;
    }

    static bool VulkanPrepareComputePipeline(HContext _context, HProgram program)
    {
        VulkanContext* context = (VulkanContext*) _context;
        return GetOrCreateComputePipeline(context->m_LogicalDevice.m_Device, context->m_VkPipelineCache, context->m_PipelineCache, (VulkanProgram*) program) != 0;
    }

    static Pipeline* GetOrCreatePipeline(VkDevice vk_device, VkPipelineCache vk_pipeline_cache, VkSampleCountFlagBits vk_sample_count,
        VkFormat backbuffer_format, const PipelineState pipelineState, PipelineCache& pipelineCache,
        VulkanProgram* program, VulkanRenderTarget* rt, VertexDeclaration** vertexDeclaration, uint32_t vertexDeclarationCount)
    {
        HashState64 pipeline_hash_state;
        dmHashInit64(&pipeline_hash_state, false);
        dmHashUpdateBuffer64(&pipeline_hash_state, &program->m_Hash, sizeof(program->m_Hash));
        dmHashUpdateBuffer64(&pipeline_hash_state, &pipelineState, sizeof(pipelineState));
        dmHashUpdateBuffer64(&pipeline_hash_state, &rt->m_Base.m_Id, sizeof(rt->m_Base.m_Id));
        dmHashUpdateBuffer64(&pipeline_hash_state, &vk_sample_count, sizeof(vk_sample_count));

        if (rt->m_Base.m_Id == DM_RENDERTARGET_BACKBUFFER_ID)
        {
            dmHashUpdateBuffer64(&pipeline_hash_state, &backbuffer_format, sizeof(backbuffer_format));
        }

        for (int i = 0; i < vertexDeclarationCount; ++i)
        {
            HashVertexDeclarationWithStride(&pipeline_hash_state, vertexDeclaration[i]);
        }

        uint64_t pipeline_hash = dmHashFinal64(&pipeline_hash_state);

        Pipeline* cached_pipeline = pipelineCache.Get(pipeline_hash);

        if (!cached_pipeline)
        {
            Pipeline new_pipeline;
            memset(&new_pipeline, 0, sizeof(new_pipeline));

            VkRect2D vk_scissor;
            vk_scissor.extent   = rt->m_Extent;
            vk_scissor.offset.x = 0;
            vk_scissor.offset.y = 0;

            VkResult res = CreateGraphicsPipeline(vk_device, vk_pipeline_cache, vk_scissor, vk_sample_count, pipelineState, program, vertexDeclaration, vertexDeclarationCount, rt, &new_pipeline);
            if (res != VK_SUCCESS || new_pipeline == VK_NULL_HANDLE)
            {
                dmLogError("Failed to create Vulkan graphics pipeline (result: %d, pipeline hash: %llu, program hash: %llu)",
                    (int) res, (unsigned long long) pipeline_hash, (unsigned long long) program->m_Hash);
                if (new_pipeline != VK_NULL_HANDLE)
                {
                    vkDestroyPipeline(vk_device, new_pipeline, 0);
                }
                return 0;
            }

            if (pipelineCache.Full())
            {
                pipelineCache.SetCapacity(32, pipelineCache.Capacity() + 4);
            }

            pipelineCache.Put(pipeline_hash, new_pipeline);
            cached_pipeline = pipelineCache.Get(pipeline_hash);

            dmLogDebug("Created new VK Pipeline with hash %llu", (unsigned long long) pipeline_hash);
        }

        return cached_pipeline;
    }

    static HUniformBuffer VulkanNewUniformBuffer(HContext _context, UniformBufferLayout layout, uint32_t size)
    {
        VulkanContext* context      = (VulkanContext*) _context;
        VulkanUniformBuffer* ubo    = new VulkanUniformBuffer();
        ubo->m_BaseUniformBuffer.m_Layout       = layout;
        ubo->m_BaseUniformBuffer.m_Size         = size;
        ubo->m_BaseUniformBuffer.m_BoundSet     = UNUSED_BINDING_OR_SET;
        ubo->m_BaseUniformBuffer.m_BoundBinding = UNUSED_BINDING_OR_SET;

        VkResult res = CreateDeviceBuffer(context->m_PhysicalDevice.m_Device, context->m_LogicalDevice.m_Device,
            size, VK_MEMORY_PROPERTY_HOST_COHERENT_BIT | VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT, &ubo->m_DeviceBuffer);
        CHECK_VK_ERROR(res);

        return (HUniformBuffer) ubo;
    }

    static void VulkanSetUniformBuffer(HContext _context, HUniformBuffer uniform_buffer, uint32_t offset, uint32_t size, const void* data)
    {
        VulkanContext* context   = (VulkanContext*)_context;
        VulkanUniformBuffer* ubo = (VulkanUniformBuffer*) uniform_buffer;
        assert(offset + size <= ubo->m_BaseUniformBuffer.m_Size);
        DeviceBufferUploadHelper(context, data, size, offset, &ubo->m_DeviceBuffer);
    }

    static void VulkanDisableUniformBuffer(HContext _context, HUniformBuffer uniform_buffer)
    {
        VulkanContext* context = (VulkanContext*)_context;
        VulkanUniformBuffer* ubo = (VulkanUniformBuffer*) uniform_buffer;

        for (uint32_t set = 0; set < MAX_SET_COUNT; ++set)
        {
            for (uint32_t binding = 0; binding < MAX_BINDINGS_PER_SET_COUNT; ++binding)
            {
                if (context->m_CurrentUniformBuffers[set][binding] == ubo)
                {
                    context->m_CurrentUniformBuffers[set][binding] = 0;
                }
            }
        }

        ubo->m_BaseUniformBuffer.m_BoundSet     = UNUSED_BINDING_OR_SET;
        ubo->m_BaseUniformBuffer.m_BoundBinding = UNUSED_BINDING_OR_SET;
    }

    static void VulkanEnableUniformBuffer(HContext _context, HUniformBuffer uniform_buffer, uint32_t binding, uint32_t set)
    {
        VulkanContext* context = (VulkanContext*)_context;
        VulkanUniformBuffer* ubo = (VulkanUniformBuffer*) uniform_buffer;

        if (ubo)
        {
            ubo->m_BaseUniformBuffer.m_BoundBinding = binding;
            ubo->m_BaseUniformBuffer.m_BoundSet     = set;
        }

        context->m_CurrentUniformBuffers[set][binding] = ubo;
    }

    static HUniformBuffer VulkanGetBoundUniformBuffer(HContext _context, uint32_t set, uint32_t binding)
    {
        VulkanContext* context = (VulkanContext*) _context;
        return (HUniformBuffer) context->m_CurrentUniformBuffers[set][binding];
    }

    static void VulkanDeleteUniformBuffer(HContext _context, HUniformBuffer uniform_buffer)
    {
        VulkanContext* context = (VulkanContext*)_context;
        VulkanUniformBuffer* ubo = (VulkanUniformBuffer*) uniform_buffer;

        VulkanDisableUniformBuffer(_context, uniform_buffer);

        if (!ubo->m_DeviceBuffer.m_Destroyed)
        {
            DestroyDeviceBufferDeferred(context, &ubo->m_DeviceBuffer);
        }

        delete ubo;
    }

    static bool UploadStorageBuffer(VulkanContext* context, DeviceBuffer* buffer, uint32_t offset, uint32_t size, const void* data);

    static HStorageBuffer VulkanNewStorageBuffer(HContext _context, uint32_t size, const void* data, BufferUsage buffer_usage)
    {
        VulkanContext* context = (VulkanContext*) _context;
        DeviceBuffer* buffer = new DeviceBuffer(VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT |
                                                VK_BUFFER_USAGE_TRANSFER_DST_BIT | VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT);
        // Storage buffers can be written and repeatedly read by shaders without CPU
        // involvement. Keep them in device-local memory, regardless of CPU usage hints.
        VkResult result = CreateDeviceBuffer(context->m_PhysicalDevice.m_Device, context->m_LogicalDevice.m_Device,
                                             size, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, buffer);
        if (result != VK_SUCCESS)
        {
            dmLogOnceError("Failed to allocate a %u-byte Vulkan storage buffer: %s", size, VkResultToStr(result));
            delete buffer;
            return 0;
        }

        if (data && !UploadStorageBuffer(context, buffer, 0, size, data))
        {
            DestroyDeviceBufferAllocation(context->m_LogicalDevice.m_Device, &buffer->m_Allocation);
            delete buffer;
            return 0;
        }

        return (HStorageBuffer) buffer;
    }

    static void VulkanDisableStorageBuffer(HContext _context, HStorageBuffer storage_buffer)
    {
        VulkanContext* context = (VulkanContext*) _context;
        for (uint32_t set = 0; set < MAX_SET_COUNT; ++set)
            for (uint32_t binding = 0; binding < MAX_BINDINGS_PER_SET_COUNT; ++binding)
                if (context->m_CurrentStorageBuffers[set][binding].m_Buffer == storage_buffer)
                    context->m_CurrentStorageBuffers[set][binding] = StorageBufferBinding();
    }

    static void VulkanDeleteStorageBuffer(HContext _context, HStorageBuffer storage_buffer)
    {
        VulkanContext* context = (VulkanContext*) _context;
        DeviceBuffer* buffer = (DeviceBuffer*) storage_buffer;
        VulkanDisableStorageBuffer(_context, storage_buffer);
        if (!buffer->m_Destroyed)
            DestroyDeviceBufferDeferred(context, buffer);
        delete buffer;
    }

    static void VulkanSetStorageBufferData(HContext _context, HStorageBuffer storage_buffer, uint32_t size, const void* data, BufferUsage buffer_usage)
    {
        VulkanContext* context = (VulkanContext*) _context;
        DeviceBuffer* buffer = (DeviceBuffer*) storage_buffer;
        // Recorded commands retain the previous allocation. Allocate its replacement
        // before retiring it so allocation failure leaves the existing buffer intact.
        DeviceBuffer replacement(buffer->m_Usage);
        VkResult result = CreateDeviceBuffer(context->m_PhysicalDevice.m_Device, context->m_LogicalDevice.m_Device,
                                             size, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, &replacement);
        if (result != VK_SUCCESS)
        {
            dmLogOnceError("Failed to resize a %u-byte Vulkan storage buffer: %s", size, VkResultToStr(result));
            return;
        }

        if (!UploadStorageBuffer(context, &replacement, 0, size, data))
        {
            DestroyDeviceBufferAllocation(context->m_LogicalDevice.m_Device, &replacement.m_Allocation);
            return;
        }
        DestroyDeviceBufferDeferred(context, buffer);
        *buffer = replacement;
    }

    static VkResult CreateUploadStagingBuffer(VulkanContext* context, uint32_t size, DeviceBufferAllocation* allocation)
    {
        return CreateDeviceBufferAllocation(context->m_PhysicalDevice.m_Device, context->m_LogicalDevice.m_Device, size,
                                            VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
                                            VK_BUFFER_USAGE_TRANSFER_SRC_BIT, allocation, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    }

    // Reserve a range in a mapped staging buffer. The caller writes at the returned offset,
    // then copies that range into the destination buffer. Each upload advances
    // the cursor so earlier copies keep their source bytes until the pool can be reused.
    static DeviceBufferAllocation* AllocateBufferUpload(VulkanContext* context, BufferUploadPool* pool, uint32_t size, uint32_t* offset)
    {
        BufferUploadBlock* block = 0;
        BufferUploadBlock* unused = 0;
        uint64_t used = size;
        uint64_t active_bytes = 0;
        for (uint32_t i = 0; i < pool->m_Blocks.Size(); ++i)
        {
            BufferUploadBlock* candidate = &pool->m_Blocks[i];
            if (size <= candidate->m_Allocation.m_Capacity - candidate->m_Cursor)
            {
                block = candidate;
                break;
            }
            if (candidate->m_Cursor == 0)
            {
                unused = candidate;
            }
            else
            {
                used += candidate->m_Cursor;
                active_bytes += candidate->m_Allocation.m_AllocationSize;
            }
        }
        if (!block)
        {
            // Grow only unused storage: previous slices may already be referenced by
            // recorded copies. Excess blocks can be released when the pool retires.
            uint32_t capacity = dmMath::Max(size, BUFFER_UPLOAD_MIN_BLOCK_SIZE);
            VkDevice device = context->m_LogicalDevice.m_Device;
            if (unused)
            {
                // Doubling past the retention budget forces a rebuild when this slot retires,
                // even if the requested bytes fit. Grow just enough in that case.
                const uint64_t cache_limit = pool == &context->m_SynchronousBufferUploadPool
                    ? BUFFER_UPLOAD_IDLE_BUDGET : BUFFER_UPLOAD_FRAME_CACHE_LIMIT;
                const uint64_t doubled = (uint64_t) unused->m_Allocation.m_Capacity * 2;
                if (active_bytes + doubled <= GetBufferUploadCacheBudget(used, cache_limit))
                {
                    capacity = dmMath::Max(capacity, (uint32_t) doubled);
                }
                DestroyDeviceBufferAllocation(device, &unused->m_Allocation);
                block = unused;
            }
            else
            {
                if (pool->m_Blocks.Full())
                {
                    pool->m_Blocks.OffsetCapacity(4);
                }

                BufferUploadBlock new_block = {};
                pool->m_Blocks.Push(new_block);
                block = &pool->m_Blocks.Back();
            }

            VkResult result = CreateUploadStagingBuffer(context, capacity, &block->m_Allocation);
            if (result != VK_SUCCESS)
            {
                dmLogError("Failed to allocate Vulkan buffer upload storage: %s", VkResultToStr(result));
                return 0;
            }

            result = block->m_Allocation.MapMemory(device);
            if (result != VK_SUCCESS)
            {
                dmLogError("Failed to map Vulkan buffer upload storage: %s", VkResultToStr(result));
                DestroyDeviceBufferAllocation(device, &block->m_Allocation);
                return 0;
            }
        }

        // vkCmdCopyBuffer also supports byte-sized vertex/index patches, unlike vkCmdUpdateBuffer.
        *offset = block->m_Cursor;
        block->m_Cursor += size;
        return &block->m_Allocation;
    }

    static void WriteBufferUpload(void* destination, const void* data, uint32_t size)
    {
        if (data)
        {
            memcpy(destination, data, size);
        }
        else
        {
            memset(destination, 0, size);
        }
    }

    static bool UploadStorageBuffer(VulkanContext* context, DeviceBuffer* buffer, uint32_t offset, uint32_t size, const void* data)
    {
        assert(offset + size <= buffer->m_Base.m_Size);

        // vkCmdUpdateBuffer snapshots uploads up to Vulkan's 64 KiB limit into the command
        // buffer, avoiding a staging allocation per call. The common API enforces alignment.
        // Keep larger, null-data and out-of-frame uploads on the staging path below.
        const uint32_t inline_upload_limit = 64 * 1024;
        if (context->m_FrameBegun && data && size <= inline_upload_limit)
        {
            SuspendRenderPass(context);
            VkCommandBuffer command_buffer = context->m_MainCommandBuffers[context->m_CurrentFrameInFlight];
            PrepareStorageBufferAccess(context, command_buffer, buffer, VK_ACCESS_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT);
            vkCmdUpdateBuffer(command_buffer, buffer->m_Allocation.m_Handle.m_Buffer, offset, size, data);
            TouchResource(context, buffer);
            return true;
        }

        BufferUploadPool* pool = context->m_FrameBegun
            ? &context->m_BufferUploadPools[context->m_CurrentFrameInFlight]
            : &context->m_SynchronousBufferUploadPool;
        // Frame fences or the synchronous submission below protect each staging slice.
        uint32_t staging_offset;
        DeviceBufferAllocation* staging = AllocateBufferUpload(context, pool, size, &staging_offset);
        if (!staging)
        {
            return false;
        }

        WriteBufferUpload((uint8_t*) staging->m_MappedDataPtr + staging_offset, data, size);

        SuspendRenderPass(context);
        VkCommandBuffer command_buffer = context->m_FrameBegun
            ? context->m_MainCommandBuffers[context->m_CurrentFrameInFlight]
            : BeginSingleTimeCommands(context->m_LogicalDevice.m_Device, context->m_LogicalDevice.m_CommandPool);
        const VkAccessFlags previous_access = buffer->m_StorageAccess;
        const VkPipelineStageFlags previous_stages = buffer->m_StorageStages;
        const VkPipelineStageFlags previous_read_stages = buffer->m_StorageReadStages;
        PrepareStorageBufferAccess(context, command_buffer, buffer, VK_ACCESS_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT);
        VkBufferCopy copy = { staging_offset, offset, size };
        vkCmdCopyBuffer(command_buffer, staging->m_Handle.m_Buffer, buffer->m_Allocation.m_Handle.m_Buffer, 1, &copy);

        if (!context->m_FrameBegun)
        {
            VkResult result = EndSingleTimeCommands(&context->m_LogicalDevice, context->m_LogicalDevice.m_CommandPool, command_buffer);
            ResetBufferUploadPool(context->m_LogicalDevice.m_Device, pool, BUFFER_UPLOAD_IDLE_BUDGET);
            if (result != VK_SUCCESS)
            {
                buffer->m_StorageAccess = previous_access;
                buffer->m_StorageStages = previous_stages;
                buffer->m_StorageReadStages = previous_read_stages;
                dmLogError("Failed to upload Vulkan storage buffer: %s", VkResultToStr(result));
                return false;
            }
        }

        TouchResource(context, buffer);
        return true;
    }

    static bool VulkanTrySetStorageBufferSubData(HContext _context, HStorageBuffer storage_buffer, uint32_t offset, uint32_t size, const void* data)
    {
        return UploadStorageBuffer((VulkanContext*) _context, (DeviceBuffer*) storage_buffer, offset, size, data);
    }

    static void VulkanSetStorageBufferSubData(HContext _context, HStorageBuffer storage_buffer, uint32_t offset, uint32_t size, const void* data)
    {
        if (!VulkanTrySetStorageBufferSubData(_context, storage_buffer, offset, size, data))
        {
            dmLogWarning("Failed to upload Vulkan storage buffer range.");
        }
    }

    static uint32_t VulkanGetStorageBufferSize(HContext _context, HStorageBuffer storage_buffer)
    {
        return ((DeviceBuffer*) storage_buffer)->m_Base.m_Size;
    }

    static HStorageBuffer VulkanGetBoundStorageBuffer(HContext _context, uint32_t set, uint32_t binding)
    {
        VulkanContext* context = (VulkanContext*)_context;
        return context->m_CurrentStorageBuffers[set][binding].m_Buffer;
    }

    static void VulkanEnableStorageBuffer(HContext _context, HStorageBuffer storage_buffer, uint32_t binding, uint32_t set)
    {
        assert(set < MAX_SET_COUNT && binding < MAX_BINDINGS_PER_SET_COUNT);
        VulkanContext* context = (VulkanContext*) _context;
        context->m_CurrentStorageBuffers[set][binding].m_Buffer = storage_buffer;
        context->m_CurrentStorageBuffers[set][binding].m_BufferOffset = 0;
    }

    static bool SetStagedVertexIndexBuffer(VulkanContext* context, DeviceBuffer* buffer, uint32_t size,
                                           const void* data, uint32_t offset = 0, bool partial = false)
    {
        if (size == 0)
        {
            return true;
        }

        const uint32_t required_size = partial ? buffer->m_Base.m_Size : size;
        if (buffer->m_PendingFullUpload && required_size <= buffer->m_Base.m_Size)
        {
            // No draw can observe intermediate values before the copy is recorded.
            WriteBufferUpload(buffer->m_PendingFullUpload + offset, data, size);
            buffer->m_Base.m_Size = required_size;
            return true;
        }

        if (!context->m_FrameBegun && context->m_PendingBufferUploadBytes &&
            (context->m_PendingBufferUploadBytes + size > PENDING_BUFFER_UPLOAD_BYTE_LIMIT ||
             context->m_PendingBufferUploads.Size() >= PENDING_BUFFER_UPLOAD_COPY_LIMIT))
        {
            VkResult result = FlushPendingBufferUploads(context);
            CHECK_VK_ERROR(result);
            if (result != VK_SUCCESS)
            {
                return false;
            }
        }

        DeviceBuffer replacement(buffer->m_Usage);
        if (buffer->m_MappedBackings || buffer->m_Allocation.m_Capacity < required_size)
        {
            VkResult result = CreateDeviceBufferAllocation(context->m_PhysicalDevice.m_Device, context->m_LogicalDevice.m_Device,
                                                           required_size, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT,
                                                           buffer->m_Usage | VK_BUFFER_USAGE_TRANSFER_DST_BIT, &replacement.m_Allocation,
                                                           VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT);
            CHECK_VK_ERROR(result);
            if (result != VK_SUCCESS)
            {
                return false;
            }
        }

        BufferUploadPool* pool = context->m_FrameBegun
            ? &context->m_BufferUploadPools[context->m_CurrentFrameInFlight]
            : &context->m_PendingBufferUploadPool;
        uint32_t staging_offset;
        DeviceBufferAllocation* staging = AllocateBufferUpload(context, pool, size, &staging_offset);
        if (!staging)
        {
            DestroyDeviceBufferAllocation(context->m_LogicalDevice.m_Device, &replacement.m_Allocation);
            return false;
        }

        uint8_t* destination = (uint8_t*) staging->m_MappedDataPtr + staging_offset;
        WriteBufferUpload(destination, data, size);

        PendingBufferUpload upload;
        const bool replacing = replacement.m_Allocation.m_Handle.m_Buffer != VK_NULL_HANDLE;
        upload.m_Buffer = replacing ? &replacement : buffer;
        upload.m_Source = staging->m_Handle.m_Buffer;
        upload.m_Region.srcOffset = staging_offset;
        upload.m_Region.dstOffset = offset;
        upload.m_Region.size = size;
        const bool oversized = !context->m_FrameBegun && size > PENDING_BUFFER_UPLOAD_BYTE_LIMIT;
        if (oversized)
        {
            // Earlier copies were flushed above. Submit this slice before publishing
            // its destination so a failed submission leaves the previous buffer usable.
            assert(context->m_PendingBufferUploads.Empty());
            VkResult result = RecordBufferUploadBatch(context, &upload, 1);
            CHECK_VK_ERROR(result);
            if (result != VK_SUCCESS)
            {
                ResetPendingBufferUploadPool(context);
                DestroyDeviceBufferAllocation(context->m_LogicalDevice.m_Device, &replacement.m_Allocation);
                return false;
            }
        }

        if (replacing)
        {
            if (buffer->m_Allocation.m_Handle.m_Buffer != VK_NULL_HANDLE)
            {
                // A queued replacement already owns a slice in the pending pool.
                DestroyDeviceBufferDeferred(context, buffer, INVALID_OPAQUE_HANDLE, !context->m_FrameBegun && !oversized);
            }

            buffer->m_Allocation = replacement.m_Allocation;
            buffer->m_Destroyed = 0;
            upload.m_Buffer = buffer;
        }

        buffer->m_Base.m_Size = required_size;

        if (context->m_FrameBegun)
        {
            SuspendRenderPass(context);
            RecordVertexIndexUpload(context->m_MainCommandBuffers[context->m_CurrentFrameInFlight], upload);
            TouchResource(context, buffer);
        }
        else if (!oversized)
        {
            if (context->m_PendingBufferUploads.Full())
            {
                context->m_PendingBufferUploads.OffsetCapacity(16);
            }

            context->m_PendingBufferUploads.Push(upload);
            context->m_PendingBufferUploadBytes += size;
            buffer->m_HasPendingUpload = 1;
            if (!partial)
            {
                buffer->m_PendingFullUpload = destination;
            }
        }

        return true;
    }

    static VkResult PrepareMappedVertexIndexBuffer(VulkanContext* context, DeviceBuffer* buffer, uint32_t size)
    {
        const DeviceBufferAllocation& active = buffer->m_Allocation;
        if (active.m_MappedDataPtr && active.m_Capacity >= size && active.m_LastDrawSerial <= context->m_CompletedFrameSerial)
        {
            return VK_SUCCESS;
        }

        MappedBufferBackings* backings = buffer->m_MappedBackings;
        DeviceBufferAllocation* reusable = 0;
        DeviceBufferAllocation* empty = 0;
        if (backings)
        {
            for (uint32_t i = 0; i < DM_MAX_FRAMES_IN_FLIGHT; ++i)
            {
                DeviceBufferAllocation* cached = &backings->m_CachedAllocations[i];
                if (cached->m_Handle.m_Buffer == VK_NULL_HANDLE)
                {
                    empty = cached;
                }
                else if (cached->m_Capacity >= size && cached->m_LastDrawSerial <= context->m_CompletedFrameSerial &&
                         (!reusable || cached->m_Capacity < reusable->m_Capacity))
                {
                    reusable = cached;
                }
            }
        }

        DeviceBufferAllocation replacement;
        if (reusable)
        {
            replacement = *reusable;
        }
        else
        {
            const VkDevice device = context->m_LogicalDevice.m_Device;
            const VkMemoryPropertyFlags coherent_host = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
            VkResult result = CreateDeviceBufferAllocation(context->m_PhysicalDevice.m_Device, device, size,
                                                           coherent_host, buffer->m_Usage, &replacement, 0);
            if (result != VK_SUCCESS)
            {
                return result;
            }

            result = replacement.MapMemory(device);
            if (result != VK_SUCCESS)
            {
                DestroyDeviceBufferAllocation(device, &replacement);
                return result;
            }
        }

        if (backings)
        {
            DeviceBufferAllocation* slot = reusable ? reusable : empty;
            if (!slot)
            {
                slot = &backings->m_CachedAllocations[backings->m_NextEviction++ % DM_MAX_FRAMES_IN_FLIGHT];
                DestroyDeviceBufferAllocationDeferred(context, slot);
            }

            *slot = active;
        }
        else
        {
            // A full update can change policy. Retire a staged destination only after
            // the new backing has been allocated and mapped successfully.
            if (active.m_Handle.m_Buffer != VK_NULL_HANDLE)
            {
                DestroyDeviceBufferDeferred(context, buffer);
            }
            buffer->m_MappedBackings = new MappedBufferBackings();
        }

        buffer->m_Allocation = replacement;
        buffer->m_Destroyed = 0;
        return VK_SUCCESS;
    }

    static VkResult SetMappedVertexIndexBuffer(VulkanContext* context, DeviceBuffer* buffer, uint32_t size,
                                               const void* data, uint32_t offset, bool partial)
    {
        const uint32_t required_size = partial ? buffer->m_Base.m_Size : size;
        const void* previous = buffer->m_Allocation.m_MappedDataPtr;
        VkResult result = PrepareMappedVertexIndexBuffer(context, buffer, required_size);
        if (result != VK_SUCCESS)
        {
            return result;
        }

        uint8_t* mapped = (uint8_t*) buffer->m_Allocation.m_MappedDataPtr;
        if (partial && mapped != previous)
        {
            // The previous backing stays mapped in the cache. Preserve the bytes
            // outside the patch while recorded draws continue using that backing.
            memcpy(mapped, previous, required_size);
        }

        WriteBufferUpload(mapped + offset, data, size);
        buffer->m_Base.m_Size = required_size;
        return VK_SUCCESS;
    }

    static bool SetVertexIndexBufferData(VulkanContext* context, DeviceBuffer* buffer, uint32_t size,
                                         const void* data, BufferUsage usage)
    {
        if (size == 0)
        {
            return true;
        }

        // Unified-memory GPUs can draw from coherent memory without another copy.
        // Discrete GPUs may expose host-visible VRAM through a limited BAR heap.
        if (context->m_PhysicalDevice.m_Properties.deviceType == VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU &&
            (usage == BUFFER_USAGE_STREAM_DRAW || usage == BUFFER_USAGE_DYNAMIC_DRAW) &&
            !(buffer->m_Usage & (VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT)) &&
            SetMappedVertexIndexBuffer(context, buffer, size, data, 0, false) == VK_SUCCESS)
        {
            return true;
        }

        return SetStagedVertexIndexBuffer(context, buffer, size, data);
    }

    static void SetVertexIndexBufferSubData(VulkanContext* context, DeviceBuffer* buffer, uint32_t offset, uint32_t size, const void* data)
    {
        // A failed full update leaves the previous size in effect, even if the caller assumes growth succeeded.
        const uint32_t buffer_size = buffer->m_Base.m_Size;
        if (size == 0 || offset > buffer_size || size > buffer_size - offset)
        {
            return;
        }

        if (buffer->m_MappedBackings)
        {
            VkResult result = SetMappedVertexIndexBuffer(context, buffer, size, data, offset, true);
            CHECK_VK_ERROR(result);
        }
        else
        {
            SetStagedVertexIndexBuffer(context, buffer, size, data, offset, true);
        }
    }

    static DeviceBuffer* NewVertexIndexBuffer(VulkanContext* context, uint32_t size, const void* data,
                                              BufferUsage buffer_usage, VkBufferUsageFlags usage_flags)
    {
        if (buffer_usage & BUFFER_USAGE_TRANSFER)
        {
            usage_flags |= VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT;
        }

        DeviceBuffer* buffer = new DeviceBuffer(usage_flags);
        if (!SetVertexIndexBufferData(context, buffer, size, data, buffer_usage))
        {
            delete buffer;
            return 0;
        }

        return buffer;
    }

    static HVertexBuffer VulkanNewVertexBuffer(HContext _context, uint32_t size, const void* data, BufferUsage buffer_usage)
    {
        return (HVertexBuffer) NewVertexIndexBuffer((VulkanContext*) _context, size, data, buffer_usage, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT);
    }

    static void VulkanDeleteVertexBuffer(HVertexBuffer buffer)
    {
        if (!buffer)
            return;
        DeviceBuffer* buffer_ptr = (DeviceBuffer*) buffer;

        if (!buffer_ptr->m_Destroyed)
        {
            DestroyDeviceBufferDeferred(g_VulkanContext, buffer_ptr);
        }
        delete buffer_ptr;
    }

    static void VulkanSetVertexBufferData(HVertexBuffer buffer, uint32_t size, const void* data, BufferUsage buffer_usage)
    {
        DM_PROFILE(__FUNCTION__);
        SetVertexIndexBufferData(g_VulkanContext, (DeviceBuffer*) buffer, size, data, buffer_usage);
    }

    static void VulkanSetVertexBufferSubData(HVertexBuffer buffer, uint32_t offset, uint32_t size, const void* data)
    {
        DM_PROFILE(__FUNCTION__);
        assert(size > 0);
        SetVertexIndexBufferSubData(g_VulkanContext, (DeviceBuffer*) buffer, offset, size, data);
    }

    static uint32_t VulkanGetMaxElementsVertices(HContext context)
    {
        return ((VulkanContext*) context)->m_PhysicalDevice.m_Properties.limits.maxDrawIndexedIndexValue;
    }

    // NOTE: This function doesn't seem to be used anywhere?
    static uint32_t VulkanGetMaxElementsIndices(HContext context)
    {
        return -1;
    }

    static HIndexBuffer VulkanNewIndexBuffer(HContext _context, uint32_t size, const void* data, BufferUsage buffer_usage)
    {
        return (HIndexBuffer) NewVertexIndexBuffer((VulkanContext*) _context, size, data, buffer_usage, VK_BUFFER_USAGE_INDEX_BUFFER_BIT);
    }

    static void VulkanDeleteIndexBuffer(HIndexBuffer buffer)
    {
        if (!buffer)
            return;
        DeviceBuffer* buffer_ptr = (DeviceBuffer*) buffer;
        if (!buffer_ptr->m_Destroyed)
        {
            DestroyDeviceBufferDeferred(g_VulkanContext, buffer_ptr);
        }
        delete buffer_ptr;
    }

    static void VulkanSetIndexBufferData(HIndexBuffer buffer, uint32_t size, const void* data, BufferUsage buffer_usage)
    {
        DM_PROFILE(__FUNCTION__);
        SetVertexIndexBufferData(g_VulkanContext, (DeviceBuffer*) buffer, size, data, buffer_usage);
    }

    static void VulkanSetIndexBufferSubData(HIndexBuffer buffer, uint32_t offset, uint32_t size, const void* data)
    {
        DM_PROFILE(__FUNCTION__);
        assert(buffer);
        SetVertexIndexBufferSubData(g_VulkanContext, (DeviceBuffer*) buffer, offset, size, data);
    }

    static bool VulkanIsIndexBufferFormatSupported(HContext _context, IndexBufferFormat format)
    {
        // From VkPhysicalDeviceFeatures spec:
        //   "fullDrawIndexUint32 - If this feature is supported, maxDrawIndexedIndexValue must be 2^32-1;
        //   otherwise it must be no smaller than 2^24-1."
        return true;
    }

    static HVertexDeclaration VulkanNewVertexDeclaration(HContext _context, HVertexStreamDeclaration stream_declaration)
    {
        VertexDeclaration* vd = new VertexDeclaration();
        memset(vd, 0, sizeof(VertexDeclaration));

        uint32_t stream_count = stream_declaration->m_Streams.Size();
        vd->m_StreamCount = stream_count;
        vd->m_Streams = new VertexDeclaration::Stream[stream_count];

        for (uint32_t i = 0; i < stream_count; ++i)
        {
            VertexStream& stream = stream_declaration->m_Streams[i];

        #if __MACH__
            if (stream.m_Type == TYPE_UNSIGNED_BYTE && !stream.m_Normalize)
            {
                dmLogWarning("Using the type '%s' for stream '%s' with normalize: false is not supported for vertex declarations. Defaulting to TYPE_BYTE.", GetGraphicsTypeLiteral(stream.m_Type), dmHashReverseSafe64(stream.m_NameHash));
                stream.m_Type = TYPE_BYTE;
            }
            else if (stream.m_Type == TYPE_UNSIGNED_SHORT && !stream.m_Normalize)
            {
                dmLogWarning("Using the type '%s' for stream '%s' with normalize: false is not supported for vertex declarations. Defaulting to TYPE_SHORT.", GetGraphicsTypeLiteral(stream.m_Type), dmHashReverseSafe64(stream.m_NameHash));
                stream.m_Type = TYPE_SHORT;
            }
        #else

            // JG: Not sure this is what we want to do, OpenGL performs automatic conversion to float regardless of type, but Vulkan doesn't seem to do that
            //     unless we use the normalized format variants of these types.. which in turn means that we will have different looks between the adapters if we use the narrower formats
            //     Alternatively, we could force OpenGL to behave like vulkan?
            if ((stream.m_Type == TYPE_BYTE           ||
                 stream.m_Type == TYPE_UNSIGNED_BYTE  ||
                 stream.m_Type == TYPE_SHORT          ||
                 stream.m_Type == TYPE_UNSIGNED_SHORT) && !stream.m_Normalize)
            {
                dmLogWarning("Using the type '%s' for stream '%s' with normalize: false is not supported for vertex declarations. Defaulting to normalize:true.", GetGraphicsTypeLiteral(stream.m_Type), dmHashReverseSafe64(stream.m_NameHash));
                stream.m_Normalize = 1;
            }
        #endif

            vd->m_Streams[i].m_NameHash  = stream.m_NameHash;
            vd->m_Streams[i].m_Type      = stream.m_Type;
            vd->m_Streams[i].m_Size      = stream.m_Size;
            vd->m_Streams[i].m_Normalize = stream.m_Normalize;
            vd->m_Streams[i].m_Offset    = vd->m_Stride;
            vd->m_Streams[i].m_Location  = -1;
            vd->m_Streams[i].m_Reserved0 = 0;
            memset(vd->m_Streams[i].m_Reserved1, 0, sizeof(vd->m_Streams[i].m_Reserved1));
            vd->m_Stride                += stream.m_Size * GetTypeSize(stream.m_Type);
        }

        vd->m_Stride       = DM_ALIGN(vd->m_Stride, 4);
        vd->m_StepFunction = stream_declaration->m_StepFunction;
        return vd;
    }

    static HVertexDeclaration VulkanNewVertexDeclarationStride(HContext _context, HVertexStreamDeclaration stream_declaration, uint32_t stride)
    {
        HVertexDeclaration vd = VulkanNewVertexDeclaration(_context, stream_declaration);
        vd->m_Stride = stride;
        return vd;
    }

    static void VulkanEnableVertexBuffer(HContext _context, HVertexBuffer vertex_buffer, uint32_t binding_index)
    {
        VulkanContext* context                        = (VulkanContext*) _context;
        context->m_CurrentVertexBuffer[binding_index] = (DeviceBuffer*) vertex_buffer;
    }

    static void VulkanDisableVertexBuffer(HContext _context, HVertexBuffer vertex_buffer)
    {
        VulkanContext* context = (VulkanContext*) _context;
        for (int i = 0; i < MAX_VERTEX_BUFFERS; ++i)
        {
            if (context->m_CurrentVertexBuffer[i] == (DeviceBuffer*) vertex_buffer)
                context->m_CurrentVertexBuffer[i] = 0;
        }
    }

    static void VulkanEnableVertexDeclaration(HContext _context, HVertexDeclaration vertex_declaration, uint32_t binding_index, uint32_t base_offset, HProgram program)
    {
        VulkanContext* context     = (VulkanContext*) _context;
        VulkanProgram* program_ptr = (VulkanProgram*) program;

        VertexDeclaration* resolved = &context->m_MainVertexDeclaration[binding_index];
        ResolveVertexDeclaration(vertex_declaration, program_ptr->m_BaseProgram.m_ShaderMeta.m_Inputs,
                                 context->m_MainVertexDeclarationStreams[binding_index], resolved);
        context->m_EnabledVertexDeclarations[binding_index] = vertex_declaration;
        context->m_CurrentVertexDeclaration[binding_index]  = resolved;
        context->m_CurrentVertexBufferOffset[binding_index]  = base_offset;
    }

    static void VulkanDisableVertexDeclaration(HContext _context, HVertexDeclaration vertex_declaration)
    {
        VulkanContext* context = (VulkanContext*) _context;
        for (int i = 0; i < MAX_VERTEX_BUFFERS; ++i)
        {
            if (context->m_EnabledVertexDeclarations[i] == vertex_declaration)
            {
                context->m_EnabledVertexDeclarations[i] = 0;
                context->m_CurrentVertexDeclaration[i]  = 0;
                context->m_CurrentVertexBufferOffset[i] = 0;
            }
        }
    }

    static inline VulkanTexture* GetDefaultTexture(VulkanContext* context, ShaderDesc::ShaderDataType type)
    {
        switch(type)
        {
            case ShaderDesc::SHADER_TYPE_RENDER_PASS_INPUT:
            case ShaderDesc::SHADER_TYPE_TEXTURE2D:
            case ShaderDesc::SHADER_TYPE_SAMPLER:
            case ShaderDesc::SHADER_TYPE_SAMPLER2D:       return context->m_DefaultTexture2D;
            case ShaderDesc::SHADER_TYPE_SAMPLER2D_ARRAY: return context->m_DefaultTexture2DArray;
            case ShaderDesc::SHADER_TYPE_SAMPLER_CUBE:    return context->m_DefaultTextureCubeMap;
            case ShaderDesc::SHADER_TYPE_UTEXTURE2D:      return context->m_DefaultTexture2D32UI;
            case ShaderDesc::SHADER_TYPE_IMAGE2D:
            case ShaderDesc::SHADER_TYPE_UIMAGE2D:        return context->m_DefaultStorageImage2D;
            default:break;
        }
        return 0x0;
    }

    static inline VulkanTexture* ResolveTextureDescriptorTexture(VulkanContext* context, HTexture texture_handle, ShaderResourceBinding* binding)
    {
        VulkanTexture* texture = GetAssetFromContainer<VulkanTexture>(context->m_BaseContext.m_AssetHandleContainer, texture_handle);
        if (texture == 0x0)
        {
            texture = GetDefaultTexture(context, binding->m_Type.m_ShaderType);
        }
        return texture;
    }

    static inline VkDescriptorType TextureTypeToDescriptorType(ShaderDesc::ShaderDataType type)
    {
        switch(type)
        {
            // Sampler objects
            case ShaderDesc::SHADER_TYPE_SAMPLER:
                return VK_DESCRIPTOR_TYPE_SAMPLER;

            // Combined samplers
            case ShaderDesc::SHADER_TYPE_SAMPLER2D:
            case ShaderDesc::SHADER_TYPE_SAMPLER3D:
            case ShaderDesc::SHADER_TYPE_SAMPLER_CUBE:
            case ShaderDesc::SHADER_TYPE_SAMPLER2D_ARRAY:
            case ShaderDesc::SHADER_TYPE_SAMPLER3D_ARRAY:
                return VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;

            case ShaderDesc::SHADER_TYPE_IMAGE2D:
            case ShaderDesc::SHADER_TYPE_UIMAGE2D:
            case ShaderDesc::SHADER_TYPE_IMAGE3D:
            case ShaderDesc::SHADER_TYPE_UIMAGE3D:
                return VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;

            // Render pass inputs
            case ShaderDesc::SHADER_TYPE_RENDER_PASS_INPUT:
                return VK_DESCRIPTOR_TYPE_INPUT_ATTACHMENT;

            // Texture objects
            case ShaderDesc::SHADER_TYPE_TEXTURE_CUBE:
            case ShaderDesc::SHADER_TYPE_TEXTURE2D:
            case ShaderDesc::SHADER_TYPE_TEXTURE2D_ARRAY:
            case ShaderDesc::SHADER_TYPE_UTEXTURE2D:
            case ShaderDesc::SHADER_TYPE_TEXTURE3D:
            case ShaderDesc::SHADER_TYPE_TEXTURE3D_ARRAY:
            case ShaderDesc::SHADER_TYPE_UTEXTURE3D:
                return VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;

            // Storage buffers
            case ShaderDesc::SHADER_TYPE_STORAGE_BUFFER:
                return VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
            default:break;
        }

        assert(0 && "Unsupported shader type");
        return (VkDescriptorType) -1;
    }

    static void UpdateImageDescriptor(VulkanContext* context, HTexture texture_handle, ShaderResourceBinding* binding, VkDescriptorImageInfo& vk_image_info, VkWriteDescriptorSet& vk_write_desc_info)
    {
        VulkanTexture* texture = ResolveTextureDescriptorTexture(context, texture_handle, binding);

        if (texture->m_PendingUpload != INVALID_OPAQUE_HANDLE)
        {
            FenceResourcesToDestroy* pending_upload = context->m_FenceResourcesToDestroy.Get(texture->m_PendingUpload);

            // We need this resource now, so we have to wait for the fence to trigger.
            // If pending_upload is NULL, the request has already been satisfied so we don't have to do anything.
            if (pending_upload)
            {
                vkWaitForFences(context->m_LogicalDevice.m_Device, 1, &pending_upload->m_Fence, VK_TRUE, UINT64_MAX);

                // It's now safe to release the resources held by the fence
                DestroyFenceResourcesImmediately(context, texture->m_PendingUpload, pending_upload);
            }

            texture->m_PendingUpload = INVALID_OPAQUE_HANDLE;
        }

        TouchResource(context, texture);

        VkImageLayout image_layout       = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        VkSampler image_sampler          = context->m_TextureSamplers[texture->m_TextureSamplerIndex].m_Sampler;
        VkImageView image_view           = texture->m_Handle.m_ImageView;
        VkDescriptorType descriptor_type = TextureTypeToDescriptorType(binding->m_Type.m_ShaderType);

        if (binding->m_Type.m_ShaderType == ShaderDesc::SHADER_TYPE_RENDER_PASS_INPUT)
        {
            image_sampler = 0;
        }
        else if (binding->m_Type.m_ShaderType == ShaderDesc::SHADER_TYPE_IMAGE2D || binding->m_Type.m_ShaderType == ShaderDesc::SHADER_TYPE_UIMAGE2D)
        {
            image_layout  = VK_IMAGE_LAYOUT_GENERAL;
            image_sampler = 0;
        }
        else if (binding->m_Type.m_ShaderType == ShaderDesc::SHADER_TYPE_SAMPLER)
        {
            image_layout = VK_IMAGE_LAYOUT_UNDEFINED;
            image_view   = VK_NULL_HANDLE;
        }

        // If the image layout is in the wrong state, we need to transition it to the new layout,
        // otherwise its memory might be getting wrriten to while we are reading from it.
        //
        // TODO: We cannot use the in-frame command buffer here since it's illegal to use barriers while inside a render pass
        //       So instead we have to use a temporary command buffer that only does the transition.
        //       It would be better if we could decouple this somehow. Perhaps we can solve it by buffering all render events (with a render graph?)
        if (texture->m_ImageLayout[0] != image_layout && image_layout != VK_IMAGE_LAYOUT_UNDEFINED)
        {
            VkResult res = TransitionImageLayout(&context->m_LogicalDevice,
                texture,
                VK_IMAGE_ASPECT_COLOR_BIT,
                image_layout);
            CHECK_VK_ERROR(res);
        }

        vk_image_info.sampler     = image_sampler;
        vk_image_info.imageView   = image_view;
        vk_image_info.imageLayout = texture->m_ImageLayout[0];

        vk_write_desc_info.descriptorType = descriptor_type;
        vk_write_desc_info.pImageInfo     = &vk_image_info;
    }

    static void UpdateUniformBufferDescriptor(VulkanContext* context, VkBuffer vk_buffer, VkDescriptorType descriptor_type, VkDescriptorBufferInfo& vk_buffer_info, VkWriteDescriptorSet& vk_write_desc_info, size_t offset, size_t buffer_size)
    {
        // Note in the spec about the offset being zero:
        //   "For VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC and VK_DESCRIPTOR_TYPE_STORAGE_BUFFER_DYNAMIC descriptor types,
        //    offset is the base offset from which the dynamic offset is applied and range is the static size
        //    used for all dynamic offsets."
        vk_buffer_info.buffer = vk_buffer;
        vk_buffer_info.offset = offset;
        vk_buffer_info.range  = buffer_size;

        vk_write_desc_info.descriptorType = descriptor_type;
        vk_write_desc_info.pBufferInfo    = &vk_buffer_info;
    }

    static void UpdateDescriptorSets(VulkanContext* context, VkDevice vk_device, VkDescriptorSet* vk_descriptor_sets, VulkanProgram* program, ScratchBuffer* scratch_buffer, uint32_t* dynamic_offsets, uint32_t dynamic_alignment, bool perform_vk_update)
    {
        const uint32_t max_write_descriptors = MAX_SET_COUNT * MAX_BINDINGS_PER_SET_COUNT;
        VkWriteDescriptorSet vk_write_descriptors[max_write_descriptors];
        VkDescriptorImageInfo vk_write_image_descriptors[max_write_descriptors];
        VkDescriptorBufferInfo vk_write_buffer_descriptors[max_write_descriptors];

        uint16_t uniform_to_write_index = 0;
        uint16_t image_to_write_index   = 0;
        uint16_t buffer_to_write_index  = 0;

        uint32_t dynamic_offset_index = 0;

        ProgramResourceBindingIterator it(&program->m_BaseProgram);
        const ProgramResourceBinding* next;
        while((next = it.Next()))
        {
            ShaderResourceBinding* res = next->m_Res;

            VkWriteDescriptorSet& vk_write_desc_info = vk_write_descriptors[uniform_to_write_index];
            vk_write_desc_info.sType                 = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
            vk_write_desc_info.pNext                 = 0;
            vk_write_desc_info.dstSet                = vk_descriptor_sets[res->m_Set];
            vk_write_desc_info.dstBinding            = res->m_Binding;
            vk_write_desc_info.dstArrayElement       = 0;
            vk_write_desc_info.descriptorCount       = 1;
            vk_write_desc_info.pImageInfo            = 0;
            vk_write_desc_info.pBufferInfo           = 0;
            vk_write_desc_info.pTexelBufferView      = 0;

            switch(res->m_BindingFamily)
            {
                case BINDING_FAMILY_TEXTURE:
                    UpdateImageDescriptor(context,
                        context->m_TextureUnits[next->m_TextureUnit],
                        res,
                        vk_write_image_descriptors[image_to_write_index++],
                        vk_write_desc_info);
                    break;
                case BINDING_FAMILY_STORAGE_BUFFER:
                {
                    const StorageBufferBinding binding = context->m_CurrentStorageBuffers[res->m_Set][res->m_Binding];

                    DeviceBuffer* ssbo_buffer = (DeviceBuffer*) binding.m_Buffer;
                    assert(ssbo_buffer && "A reflected storage buffer must be bound before drawing or dispatching");
                    TouchResource(context, ssbo_buffer);
                    UpdateUniformBufferDescriptor(context,
                                                  ssbo_buffer->m_Allocation.m_Handle.m_Buffer,
                                                  VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
                                                  vk_write_buffer_descriptors[buffer_to_write_index++],
                                                  vk_write_desc_info,
                                                  binding.m_BufferOffset,
                                                  VK_WHOLE_SIZE);
                }
                break;
                case BINDING_FAMILY_UNIFORM_BUFFER:
                {
                    VulkanUniformBuffer* bound_ubo = context->m_CurrentUniformBuffers[res->m_Set][res->m_Binding];

                    if (bound_ubo)
                    {
                        UniformBufferLayout* pgm_layout = (UniformBufferLayout*) next->m_BindingUserData;
                        if (!IsUniformBufferLayoutCompatible(bound_ubo->m_BaseUniformBuffer.m_Layout, bound_ubo->m_BaseUniformBuffer.m_Size, *pgm_layout, res->m_BindingInfo.m_BlockSize))
                        {
                            dmLogWarning("Uniform buffer with hash %d has an incompatible layout with the currently bound program at the shader binding '%s' (hash=%d)",
                                bound_ubo->m_BaseUniformBuffer.m_Layout,
                                res->m_Name,
                                *pgm_layout);

                            // Fallback to the scratch buffer uniform setup
                            VulkanDisableUniformBuffer((HContext) context, (HUniformBuffer) bound_ubo);
                            bound_ubo = 0;
                        }
                    }

                    if (bound_ubo)
                    {
                        // TODO: We shouldn't have to rebind this UBO every time it has to be used,
                        //       but in order for us to do that we need persistent descriptor sets.
                        //       To solve that, we should cache bindings. For now we simply update
                        //       the descriptor every frame, like animals..
                        UpdateUniformBufferDescriptor(context,
                                                      bound_ubo->m_DeviceBuffer.m_Allocation.m_Handle.m_Buffer,
                                                      VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC,
                                                      vk_write_buffer_descriptors[buffer_to_write_index++],
                                                      vk_write_desc_info,
                                                      0,
                                                      bound_ubo->m_BaseUniformBuffer.m_Size);
                        TouchResource(context, &bound_ubo->m_DeviceBuffer);

                        dynamic_offsets[dynamic_offset_index] = 0;
                        dynamic_offset_index++;
                    }
                    else
                    {
                        dynamic_offsets[dynamic_offset_index] = (uint32_t) scratch_buffer->m_MappedDataCursor;
                        const uint32_t uniform_size_nonalign  = res->m_BindingInfo.m_BlockSize;
                        const uint32_t uniform_size_align     = DM_ALIGN(uniform_size_nonalign, dynamic_alignment);

                        assert(uniform_size_nonalign > 0);

                        // Copy client data to aligned host memory
                        // The data_offset here is the offset into the programs uniform data,
                        // i.e the source buffer.
                        memcpy(&((uint8_t*)scratch_buffer->m_DeviceBuffer.m_Allocation.m_MappedDataPtr)[scratch_buffer->m_MappedDataCursor],
                               &program->m_UniformData[next->m_UniformBufferOffset], uniform_size_nonalign);

                        UpdateUniformBufferDescriptor(context,
                                                      scratch_buffer->m_DeviceBuffer.m_Allocation.m_Handle.m_Buffer,
                                                      VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC,
                                                      vk_write_buffer_descriptors[buffer_to_write_index++],
                                                      vk_write_desc_info,
                                                      0,
                                                      uniform_size_align);

                        scratch_buffer->m_MappedDataCursor += uniform_size_align;
                        TouchResource(context, &scratch_buffer->m_DeviceBuffer);

                        dynamic_offset_index++;
                    }
                } break;
                case BINDING_FAMILY_GENERIC:
                default: continue;
            }

            uniform_to_write_index++;
        }

        if (perform_vk_update)
        {
            vkUpdateDescriptorSets(vk_device, uniform_to_write_index, vk_write_descriptors, 0, 0);
        }
    }

    static uint64_t GetDescriptorBindingSignature(VulkanContext* context, VulkanProgram* program, ScratchBuffer* scratch_buffer)
    {
        HashState64 hash_state;
        dmHashInit64(&hash_state, false);

        ProgramResourceBindingIterator it(&program->m_BaseProgram);
        const ProgramResourceBinding* next;
        while ((next = it.Next()))
        {
            ShaderResourceBinding* res = next->m_Res;

            dmHashUpdateBuffer64(&hash_state, &res->m_Set, sizeof(res->m_Set));
            dmHashUpdateBuffer64(&hash_state, &res->m_Binding, sizeof(res->m_Binding));
            dmHashUpdateBuffer64(&hash_state, &res->m_BindingFamily, sizeof(res->m_BindingFamily));

            switch (res->m_BindingFamily)
            {
                case BINDING_FAMILY_TEXTURE:
                {
                    VulkanTexture* texture = ResolveTextureDescriptorTexture(context, context->m_TextureUnits[next->m_TextureUnit], res);
                    VkImageView image_view = texture ? texture->m_Handle.m_ImageView : VK_NULL_HANDLE;
                    VkSampler image_sampler = texture ? context->m_TextureSamplers[texture->m_TextureSamplerIndex].m_Sampler : VK_NULL_HANDLE;

                    if (res->m_Type.m_ShaderType == ShaderDesc::SHADER_TYPE_RENDER_PASS_INPUT)
                    {
                        image_sampler = VK_NULL_HANDLE;
                    }
                    else if (res->m_Type.m_ShaderType == ShaderDesc::SHADER_TYPE_IMAGE2D || res->m_Type.m_ShaderType == ShaderDesc::SHADER_TYPE_UIMAGE2D)
                    {
                        image_sampler = VK_NULL_HANDLE;
                    }
                    else if (res->m_Type.m_ShaderType == ShaderDesc::SHADER_TYPE_SAMPLER)
                    {
                        image_view = VK_NULL_HANDLE;
                    }

                    dmHashUpdateBuffer64(&hash_state, &image_view, sizeof(image_view));
                    dmHashUpdateBuffer64(&hash_state, &image_sampler, sizeof(image_sampler));
                } break;

                case BINDING_FAMILY_STORAGE_BUFFER:
                {
                    const StorageBufferBinding binding = context->m_CurrentStorageBuffers[res->m_Set][res->m_Binding];
                    DeviceBuffer* ssbo_buffer = (DeviceBuffer*) binding.m_Buffer;
                    VkBuffer vk_buffer = ssbo_buffer ? ssbo_buffer->m_Allocation.m_Handle.m_Buffer : VK_NULL_HANDLE;
                    dmHashUpdateBuffer64(&hash_state, &vk_buffer, sizeof(vk_buffer));
                    dmHashUpdateBuffer64(&hash_state, &binding.m_BufferOffset, sizeof(binding.m_BufferOffset));
                } break;

                case BINDING_FAMILY_UNIFORM_BUFFER:
                {
                    VulkanUniformBuffer* bound_ubo = context->m_CurrentUniformBuffers[res->m_Set][res->m_Binding];
                    VkBuffer vk_buffer = VK_NULL_HANDLE;
                    uint32_t block_size = res->m_BindingInfo.m_BlockSize;

                    if (bound_ubo)
                    {
                        UniformBufferLayout* pgm_layout = (UniformBufferLayout*) next->m_BindingUserData;
                        if (IsUniformBufferLayoutCompatible(bound_ubo->m_BaseUniformBuffer.m_Layout, bound_ubo->m_BaseUniformBuffer.m_Size, *pgm_layout, block_size))
                        {
                            vk_buffer = bound_ubo->m_DeviceBuffer.m_Allocation.m_Handle.m_Buffer;
                        }
                        else
                        {
                            // Fallback to scratch buffer representation
                            VulkanDisableUniformBuffer((HContext) context, (HUniformBuffer) bound_ubo);
                            bound_ubo = 0;
                        }
                    }

                    if (!bound_ubo)
                    {
                        vk_buffer = scratch_buffer->m_DeviceBuffer.m_Allocation.m_Handle.m_Buffer;
                    }

                    dmHashUpdateBuffer64(&hash_state, &vk_buffer, sizeof(vk_buffer));
                    dmHashUpdateBuffer64(&hash_state, &block_size, sizeof(block_size));
                } break;

                default:
                    break;
            }
        }

        return dmHashFinal64(&hash_state);
    }

    static VkResult CommitUniforms(VulkanContext* context, VkCommandBuffer vk_command_buffer, VkDevice vk_device,
        VulkanProgram* program_ptr, VkPipelineBindPoint bind_point,
        ScratchBuffer* scratch_buffer, uint32_t* dynamic_offsets, const uint32_t alignment)
    {
        const uint32_t num_descriptors     = program_ptr->m_TotalResourcesCount;
        const uint32_t num_dynamic_offsets = program_ptr->m_UniformBufferCount;

        if (num_descriptors == 0)
        {
            return VK_SUCCESS;
        }

        const uint8_t frame_index = (uint8_t) context->m_CurrentFrameInFlight;

        DescriptorSetCache* cache = 0x0;
        if (bind_point == VK_PIPELINE_BIND_POINT_GRAPHICS)
        {
            cache = &program_ptr->m_GraphicsDescriptorCache[frame_index];
        }
        else if (bind_point == VK_PIPELINE_BIND_POINT_COMPUTE)
        {
            cache = &program_ptr->m_ComputeDescriptorCache[frame_index];
        }

        const uint32_t allocator_generation  = context->m_DescriptorAllocatorGeneration[frame_index];
        const uint32_t descriptor_set_count  = program_ptr->m_Handle.m_DescriptorSetLayoutsCount;
        uint64_t binding_signature = 0;

        VkDescriptorSet* vk_descriptor_set_list = 0x0;
        VkResult res = VK_SUCCESS;

        if (cache)
        {
            binding_signature = GetDescriptorBindingSignature(context, program_ptr, scratch_buffer);
            vk_descriptor_set_list = cache->Find(binding_signature, allocator_generation, descriptor_set_count);
        }

        const bool cache_hit = vk_descriptor_set_list != 0;

        if (!cache_hit)
        {
            res = scratch_buffer->m_DescriptorAllocator->Allocate(
                vk_device,
                program_ptr->m_Handle.m_DescriptorSetLayouts,
                descriptor_set_count,
                num_descriptors,
                &vk_descriptor_set_list);
            if (res != VK_SUCCESS)
            {
                return res;
            }

            UpdateDescriptorSets(context, vk_device, vk_descriptor_set_list, program_ptr, scratch_buffer, dynamic_offsets, alignment, true);

            if (cache)
            {
                cache->Insert(binding_signature, allocator_generation, descriptor_set_count, vk_descriptor_set_list);
            }
        }
        else
        {
            // Recompute dynamic offsets and scratch uniform data without touching descriptor bindings
            UpdateDescriptorSets(context, vk_device, vk_descriptor_set_list, program_ptr, scratch_buffer, dynamic_offsets, alignment, false);
        }

        vkCmdBindDescriptorSets(vk_command_buffer,
            bind_point,
            program_ptr->m_Handle.m_PipelineLayout,
            0,
            program_ptr->m_Handle.m_DescriptorSetLayoutsCount,
            vk_descriptor_set_list,
            num_dynamic_offsets,
            dynamic_offsets);

        return VK_SUCCESS;
    }

    static VkResult ResizeScratchBuffer(VulkanContext* context, uint32_t newDataSize, ScratchBuffer* scratchBuffer)
    {
        // Put old buffer on the delete queue so we don't mess the descriptors already in-use
        DestroyDeviceBufferDeferred(context, &scratchBuffer->m_DeviceBuffer);

        VkResult res = CreateScratchBuffer(context->m_PhysicalDevice.m_Device, context->m_LogicalDevice.m_Device,
                                           newDataSize, false, scratchBuffer->m_DescriptorAllocator, scratchBuffer);
        scratchBuffer->m_DeviceBuffer.m_Allocation.MapMemory(context->m_LogicalDevice.m_Device);

        return res;
    }

    static void PrepareScatchBuffer(VulkanContext* context, ScratchBuffer* scratchBuffer, VulkanProgram* program_ptr)
    {
        const uint32_t num_uniform_buffers = program_ptr->m_UniformBufferCount;
        const bool resize_scratch_buffer   = program_ptr->m_UniformDataSizeAligned > (scratchBuffer->m_DeviceBuffer.m_Base.m_Size - scratchBuffer->m_MappedDataCursor);

        if (resize_scratch_buffer)
        {
            // Double the buffer size, or grow to fit the current program's needs,
            // whichever is larger. This avoids repeated small resizes when many
            // materials with large uniform blocks are drawn in the same frame.
            const uint32_t current_size = scratchBuffer->m_DeviceBuffer.m_Base.m_Size;
            const uint32_t needed_size  = scratchBuffer->m_MappedDataCursor + program_ptr->m_UniformDataSizeAligned;
            const uint32_t new_size     = dmMath::Max(current_size * 2, needed_size);
            VkResult res = ResizeScratchBuffer(context, new_size, scratchBuffer);
            CHECK_VK_ERROR(res);
        }

        // The dynamic offset buffer is pre-allocated at context init to
        // MAX_SET_COUNT * MAX_BINDINGS_PER_SET_COUNT, which is the upper bound
        // for any program. Assert rather than silently reallocating.
        assert(context->m_DynamicOffsetBuffer != 0x0);
        assert(context->m_DynamicOffsetBufferSize >= num_uniform_buffers);
    }

    static bool DrawSetupCompute(VulkanContext* context, VkCommandBuffer vk_command_buffer, ScratchBuffer* scratchBuffer)
    {
        PrepareProgramStorageBuffers(context, vk_command_buffer, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT);
        VkDevice vk_device   = context->m_LogicalDevice.m_Device;
        VulkanProgram* program_ptr = context->m_CurrentProgram;
        assert(program_ptr->m_ComputeModule);

        PrepareScatchBuffer(context, scratchBuffer, program_ptr);

        // Write the uniform data to the descriptors
        uint32_t dynamic_alignment = (uint32_t) context->m_PhysicalDevice.m_Properties.limits.minUniformBufferOffsetAlignment;
        VkResult res               = CommitUniforms(context, vk_command_buffer, vk_device, program_ptr, VK_PIPELINE_BIND_POINT_COMPUTE, scratchBuffer, context->m_DynamicOffsetBuffer, dynamic_alignment);
        CHECK_VK_ERROR(res);

        Pipeline* pipeline = GetOrCreateComputePipeline(vk_device, context->m_VkPipelineCache, context->m_PipelineCache, program_ptr);
        if (!pipeline || *pipeline == VK_NULL_HANDLE)
        {
            return false;
        }
        vkCmdBindPipeline(vk_command_buffer, VK_PIPELINE_BIND_POINT_COMPUTE, *pipeline);
        return true;
    }

    static bool DrawSetup(VulkanContext* context, VkCommandBuffer vk_command_buffer, ScratchBuffer* scratchBuffer, DeviceBuffer* indexBuffer, Type indexBufferType)
    {
        // A buffer created empty can still lack a native allocation after a failed first upload.
        // Check all participating buffers before recording commands or tracking draw usage.
        if (indexBuffer && indexBuffer->m_Allocation.m_Handle.m_Buffer == VK_NULL_HANDLE)
        {
            return false;
        }

        DeviceBuffer* vertex_buffers[MAX_VERTEX_BUFFERS]       = {};
        VkDeviceSize vk_buffer_offsets[MAX_VERTEX_BUFFERS]     = {};
        VertexDeclaration* vx_declarations[MAX_VERTEX_BUFFERS] = {};
        uint32_t num_vx_buffers                                = 0;

        for (int i = 0; i < MAX_VERTEX_BUFFERS; ++i)
        {
            DeviceBuffer* buffer = context->m_CurrentVertexBuffer[i];
            if (buffer && context->m_CurrentVertexDeclaration[i])
            {
                if (buffer->m_Allocation.m_Handle.m_Buffer == VK_NULL_HANDLE)
                {
                    return false;
                }

                vx_declarations[num_vx_buffers]   = context->m_CurrentVertexDeclaration[i];
                vertex_buffers[num_vx_buffers]    = buffer;
                vk_buffer_offsets[num_vx_buffers] = context->m_CurrentVertexBufferOffset[i];
                num_vx_buffers++;
            }
        }

        PrepareProgramStorageBuffers(context, vk_command_buffer, STORAGE_BUFFER_GRAPHICS_STAGES);
        for (uint32_t i = 0; i < num_vx_buffers; ++i)
        {
            DeviceBuffer* buffer = vertex_buffers[i];
            if (buffer->m_Usage & VK_BUFFER_USAGE_STORAGE_BUFFER_BIT)
            {
                PrepareStorageBufferAccess(context, vk_command_buffer, buffer, VK_ACCESS_VERTEX_ATTRIBUTE_READ_BIT, VK_PIPELINE_STAGE_VERTEX_INPUT_BIT);
            }
        }

        VulkanRenderTarget* current_rt = GetAssetFromContainer<VulkanRenderTarget>(context->m_BaseContext.m_AssetHandleContainer, context->m_CurrentRenderTarget);
        BeginRenderPass(context, context->m_CurrentRenderTarget);

        VulkanProgram* program_ptr = context->m_CurrentProgram;
        VkDevice vk_device   = context->m_LogicalDevice.m_Device;
        PrepareScatchBuffer(context, scratchBuffer, program_ptr);

        // Write the uniform data to the descriptors
        uint32_t dynamic_alignment = (uint32_t) context->m_PhysicalDevice.m_Properties.limits.minUniformBufferOffsetAlignment;
        VkResult res = CommitUniforms(context, vk_command_buffer, vk_device, program_ptr, VK_PIPELINE_BIND_POINT_GRAPHICS, scratchBuffer, context->m_DynamicOffsetBuffer, dynamic_alignment);
        CHECK_VK_ERROR(res);

        PipelineState pipeline_state_draw = context->m_PipelineState;

        // The offscreen viewport reverses winding. Flip the front-face definition
        // so culling, two-sided stencil and gl_FrontFacing all agree.
        if (current_rt->m_Base.m_Id != DM_RENDERTARGET_BACKBUFFER_ID)
        {
            pipeline_state_draw.m_FaceWinding = pipeline_state_draw.m_FaceWinding == FACE_WINDING_CCW ? FACE_WINDING_CW : FACE_WINDING_CCW;
        }

        // Update the viewport
        if (context->m_ViewportChanged)
        {
            Viewport& vp = context->m_MainViewport;

            // If we are rendering to the backbuffer, we must invert the viewport on
            // the y axis. Otherwise we just use the values as-is.
            // If we don't, all FBO rendering will be upside down.
            if (current_rt->m_Base.m_Id == DM_RENDERTARGET_BACKBUFFER_ID)
            {
                SetViewportHelper(context->m_MainCommandBuffers[context->m_CurrentFrameInFlight],
                    vp.m_X, (context->m_WindowHeight - vp.m_Y), vp.m_W, -vp.m_H);
            }
            else
            {
                SetViewportHelper(context->m_MainCommandBuffers[context->m_CurrentFrameInFlight],
                    vp.m_X, vp.m_Y, vp.m_W, vp.m_H);
            }

            VkRect2D scissor = current_rt->m_Scissor;
            if (!pipeline_state_draw.m_ScissorTestEnabled)
            {
                scissor.offset.x      = 0;
                scissor.offset.y      = 0;
                scissor.extent.width  = current_rt->m_Extent.width;
                scissor.extent.height = current_rt->m_Extent.height;
            }
            vkCmdSetScissor(context->m_MainCommandBuffers[context->m_CurrentFrameInFlight], 0, 1, &scissor);

            context->m_ViewportChanged = 0;
        }

        // Get the pipeline for the active draw state
        VkSampleCountFlagBits vk_sample_count = VK_SAMPLE_COUNT_1_BIT;
        if (current_rt->m_Base.m_Id == DM_RENDERTARGET_BACKBUFFER_ID)
        {
            vk_sample_count = context->m_SwapChain->m_SampleCountFlag;
        }
        else
        {
            vk_sample_count = (VkSampleCountFlagBits) current_rt->m_Base.m_SampleCount;
        }

        Pipeline* pipeline = GetOrCreatePipeline(vk_device, context->m_VkPipelineCache, vk_sample_count,
            context->m_MainRenderPassFormat, pipeline_state_draw, context->m_PipelineCache,
            program_ptr, current_rt, vx_declarations, num_vx_buffers);

        if (!pipeline || *pipeline == VK_NULL_HANDLE)
        {
            return false;
        }

        if (pipeline != context->m_CurrentPipeline)
        {
            vkCmdBindPipeline(vk_command_buffer, VK_PIPELINE_BIND_POINT_GRAPHICS, *pipeline);
            context->m_CurrentPipeline = pipeline;
        }

        if (context->m_PolygonOffsetChanged)
        {
            if (pipeline_state_draw.m_PolygonOffsetFillEnabled)
            {
                vkCmdSetDepthBias(vk_command_buffer, context->m_PolygonOffsetUnits, 0.0f, context->m_PolygonOffsetFactor);
            }
            else
            {
                vkCmdSetDepthBias(vk_command_buffer, 0.0f, 0.0f, 0.0f);
            }
            context->m_PolygonOffsetChanged = 0;
        }

        // Bind the indexbuffer
        if (indexBuffer)
        {
            assert(indexBufferType == TYPE_UNSIGNED_SHORT || indexBufferType == TYPE_UNSIGNED_INT);
            VkIndexType vk_index_type = VK_INDEX_TYPE_UINT16;

            if (indexBufferType == TYPE_UNSIGNED_INT)
            {
                vk_index_type = VK_INDEX_TYPE_UINT32;
            }

            TouchDrawBuffer(context, indexBuffer);

            vkCmdBindIndexBuffer(vk_command_buffer, indexBuffer->m_Allocation.m_Handle.m_Buffer, 0, vk_index_type);
        }

        VkBuffer vk_buffers[MAX_VERTEX_BUFFERS];
        for (uint32_t i = 0; i < num_vx_buffers; ++i)
        {
            TouchDrawBuffer(context, vertex_buffers[i]);
            vk_buffers[i] = vertex_buffers[i]->m_Allocation.m_Handle.m_Buffer;
        }
        vkCmdBindVertexBuffers(vk_command_buffer, 0, num_vx_buffers, vk_buffers, vk_buffer_offsets);
        return true;
    }

    static void VulkanDrawElements(HContext _context, PrimitiveType prim_type, uint32_t first, uint32_t count, Type type, HIndexBuffer index_buffer, uint32_t instance_count)
    {
        DM_PROFILE(__FUNCTION__);
        DM_PROPERTY_ADD_U32(rmtp_DrawCalls, 1);

        VulkanContext* context = (VulkanContext*) _context;
        DeviceBuffer* buffer = (DeviceBuffer*) index_buffer;

        if (!context->m_FrameBegun || !buffer)
        {
            return;
        }

        // A failed resize keeps the old buffer, but the caller may draw using the new range.
        // 'first' is a byte offset and 'count' is a number of indices.
        const uint32_t index_stride = type == TYPE_UNSIGNED_SHORT ? 2 : 4;
        const uint32_t size = buffer->m_Base.m_Size;
        if (first > size || count > (size - first) / index_stride)
        {
            return;
        }

        const uint8_t ix = context->m_CurrentFrameInFlight;

        VkCommandBuffer vk_command_buffer = context->m_MainCommandBuffers[ix];
        context->m_PipelineState.m_PrimtiveType = prim_type;
        if (!DrawSetup(context, vk_command_buffer, &context->m_MainScratchBuffers[ix], buffer, type))
        {
            dmLogError("Failed to set up draw state.");
            return;
        }

        const uint32_t index_offset = first / index_stride;
        vkCmdDrawIndexed(vk_command_buffer, count, dmMath::Max((uint32_t) 1, instance_count), index_offset, 0, 0);
    }

    static HAsyncBufferReadback VulkanRequestStorageBufferReadback(HContext _context, HStorageBuffer storage_buffer, uint32_t offset, uint32_t size)
    {
        VulkanContext* context = (VulkanContext*)_context;
        if (!context->m_FrameBegun)
        {
            return 0;
        }

        VulkanAsyncBufferReadback* request = new VulkanAsyncBufferReadback;
        request->m_Context = context;
        request->m_Size = size;
        VkDevice device = context->m_LogicalDevice.m_Device;
        VkResult result = CreateDeviceBuffer(context->m_PhysicalDevice.m_Device, device, size, VK_MEMORY_PROPERTY_HOST_COHERENT_BIT | VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT, &request->m_Buffer);
        if (result == VK_SUCCESS)
        {
            result = request->m_Buffer.m_Allocation.MapMemory(device);
        }

        if (result != VK_SUCCESS)
        {
            DestroyDeviceBufferAllocation(device, &request->m_Buffer.m_Allocation);
            delete request;
            return 0;
        }

        SuspendRenderPass(context);
        request->m_FrameSerial = context->m_FrameSerial;
        TouchResource(context, &request->m_Buffer);
        DeviceBuffer* source = (DeviceBuffer*)storage_buffer;
        TouchResource(context, source);
        VkCommandBuffer commands = context->m_MainCommandBuffers[context->m_CurrentFrameInFlight];
        PrepareStorageBufferAccess(context, commands, source, VK_ACCESS_TRANSFER_READ_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT);
        VkBufferCopy copy = { offset, 0, size };
        vkCmdCopyBuffer(commands, source->m_Allocation.m_Handle.m_Buffer, request->m_Buffer.m_Allocation.m_Handle.m_Buffer, 1, &copy);
        VkBufferMemoryBarrier barrier = {};
        barrier.sType = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER;
        barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        barrier.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
        barrier.srcQueueFamilyIndex = barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        barrier.buffer = request->m_Buffer.m_Allocation.m_Handle.m_Buffer;
        barrier.size = VK_WHOLE_SIZE;
        vkCmdPipelineBarrier(commands, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 0, 0, 1, &barrier, 0, 0);
        return (HAsyncBufferReadback)request;
    }

    static BufferReadbackStatus VulkanPollStorageBufferReadback(HAsyncBufferReadback handle, void* data)
    {
        VulkanAsyncBufferReadback* request = (VulkanAsyncBufferReadback*)handle;
        VulkanContext* context = request->m_Context;
        const DeviceBufferAllocation::VulkanHandle& allocation = request->m_Buffer.m_Allocation.m_Handle;
        // A reused slot has a new fence cycle. The completed serial still covers
        // the earlier copy, so only query the fence for an outstanding frame.
        if (request->m_FrameSerial > context->m_CompletedFrameSerial)
        {
            uint8_t slot = allocation.m_LastUsedFrameSlot;
            if (context->m_SubmittedFrameSerial[slot] != request->m_FrameSerial)
            {
                return BUFFER_READBACK_PENDING;
            }

            VkResult result = vkGetFenceStatus(context->m_LogicalDevice.m_Device, context->m_FrameResources[slot].m_SubmitFence);
            if (result != VK_SUCCESS)
            {
                return result == VK_NOT_READY ? BUFFER_READBACK_PENDING : BUFFER_READBACK_FAILED;
            }
        }

        memcpy(data, request->m_Buffer.m_Allocation.m_MappedDataPtr, request->m_Size);
        return BUFFER_READBACK_READY;
    }

    static void VulkanDeleteStorageBufferReadback(HAsyncBufferReadback handle)
    {
        VulkanAsyncBufferReadback* request = (VulkanAsyncBufferReadback*)handle;
        DestroyDeviceBufferDeferred(request->m_Context, &request->m_Buffer);
        delete request;
    }

    static HVertexBuffer VulkanGetStorageBufferVertexView(HContext context, HStorageBuffer buffer)
    {
        return (HVertexBuffer)buffer;
    }

    static void VulkanDrawElementsIndirect(HContext _context, PrimitiveType primitive, Type index_type, HIndexBuffer indices, HStorageBuffer arguments, uint32_t offset)
    {
        DM_PROFILE(__FUNCTION__);
        DM_PROPERTY_ADD_U32(rmtp_DrawCalls, 1);
        VulkanContext* context = (VulkanContext*)_context;
        if (!context->m_FrameBegun || !indices)
        {
            return;
        }

        uint8_t         frame = context->m_CurrentFrameInFlight;
        VkCommandBuffer commands = context->m_MainCommandBuffers[frame];
        DeviceBuffer*   buffer = (DeviceBuffer*)arguments;
        PrepareIndirectDraws(context, commands);
        PrepareStorageBufferAccess(context, commands, buffer, VK_ACCESS_INDIRECT_COMMAND_READ_BIT, VK_PIPELINE_STAGE_DRAW_INDIRECT_BIT);
        context->m_PipelineState.m_PrimtiveType = primitive;
        if (!DrawSetup(context, commands, &context->m_MainScratchBuffers[frame], (DeviceBuffer*)indices, index_type))
        {
            return;
        }

        TouchResource(context, buffer);
        vkCmdDrawIndexedIndirect(commands, buffer->m_Allocation.m_Handle.m_Buffer, offset, 1, sizeof(VkDrawIndexedIndirectCommand));
    }

    static void VulkanDraw(HContext _context, PrimitiveType prim_type, uint32_t first, uint32_t count, uint32_t instance_count)
    {
        DM_PROFILE(__FUNCTION__);
        DM_PROPERTY_ADD_U32(rmtp_DrawCalls, 1);
        VulkanContext* context = (VulkanContext*) _context;
        if (!context->m_FrameBegun)
        {
            return;
        }

        const uint8_t ix = context->m_CurrentFrameInFlight;
        VkCommandBuffer vk_command_buffer = context->m_MainCommandBuffers[ix];
        context->m_PipelineState.m_PrimtiveType = prim_type;
        if (!DrawSetup(context, vk_command_buffer, &context->m_MainScratchBuffers[ix], 0, TYPE_BYTE))
        {
            dmLogError("Failed to set up draw state.");
            return;
        }
        vkCmdDraw(vk_command_buffer, count, dmMath::Max((uint32_t) 1, instance_count), first, 0);
    }

    static void VulkanDispatchCompute(HContext _context, uint32_t group_count_x, uint32_t group_count_y, uint32_t group_count_z)
    {
        DM_PROFILE(__FUNCTION__);
        DM_PROPERTY_ADD_U32(rmtp_DispatchCalls, 1);
        VulkanContext* context = (VulkanContext*) _context;
        if (!context->m_FrameBegun)
        {
            return;
        }

        // A dispatch can sample the current target before the next draw or target switch.
        BeginPendingRenderTargetClear(context);
        SuspendRenderPass(context);

        const uint8_t ix = context->m_CurrentFrameInFlight;
        VkCommandBuffer vk_command_buffer = context->m_MainCommandBuffers[ix];
        if (!DrawSetupCompute(context, vk_command_buffer, &context->m_MainScratchBuffers[ix]))
        {
            dmLogError("Failed to set up compute dispatch state.");
            return;
        }
        vkCmdDispatch(vk_command_buffer, group_count_x, group_count_y, group_count_z);
    }

    static bool ValidateShaderModule(VulkanContext* context, ShaderMeta* meta, ShaderModule* shader, ShaderStageFlag stage_flags, char* error_buffer, uint32_t error_buffer_size)
    {
        uint32_t stage_uniform_buffers = 0;
        uint32_t stage_storage_buffers = 0;
        uint32_t stage_textures        = 0;

        for (int i = 0; i < meta->m_UniformBuffers.Size(); ++i)
        {
            if (meta->m_UniformBuffers[i].m_StageFlags & stage_flags)
                stage_uniform_buffers++;
        }

        for (int i = 0; i < meta->m_StorageBuffers.Size(); ++i)
        {
            if (meta->m_StorageBuffers[i].m_StageFlags & stage_flags)
                stage_storage_buffers++;
        }

        for (int i = 0; i < meta->m_Textures.Size(); ++i)
        {
            if (meta->m_Textures[i].m_StageFlags & stage_flags)
                stage_textures++;
        }

        if (stage_uniform_buffers > context->m_PhysicalDevice.m_Properties.limits.maxPerStageDescriptorUniformBuffers)
        {
            dmSnPrintf(error_buffer, error_buffer_size, "Maximum number of uniform buffers exceeded: shader has %d buffers, but maximum is %d.",
                stage_uniform_buffers, context->m_PhysicalDevice.m_Properties.limits.maxPerStageDescriptorUniformBuffers);
            return false;
        }
        else if (stage_storage_buffers > context->m_PhysicalDevice.m_Properties.limits.maxPerStageDescriptorStorageBuffers)
        {
            dmSnPrintf(error_buffer, error_buffer_size, "Maximum number of storage exceeded: shader has %d buffer, but maximum is %d.",
                stage_storage_buffers, context->m_PhysicalDevice.m_Properties.limits.maxPerStageDescriptorStorageBuffers);
            return false;
        }
        else if (stage_textures > context->m_PhysicalDevice.m_Properties.limits.maxPerStageDescriptorSamplers)
        {
            dmSnPrintf(error_buffer, error_buffer_size, "Maximum number of texture samplers exceeded: shader has %d samplers, but maximum is %d.",
                stage_textures, context->m_PhysicalDevice.m_Properties.limits.maxPerStageDescriptorSamplers);
            return false;
        }
        return true;
    }

    static void CreatePipelineLayout(VulkanContext* context, VulkanProgram* program, VkDescriptorSetLayoutBinding bindings[MAX_SET_COUNT][MAX_BINDINGS_PER_SET_COUNT], uint32_t max_sets)
    {
        program->m_Handle.m_DescriptorSetLayoutsCount = max_sets;

        for (int i = 0; i < max_sets; ++i)
        {
            VkDescriptorSetLayoutBinding set_bindings[MAX_BINDINGS_PER_SET_COUNT] = {};
            uint32_t bindings_count = 0;

            for (int j = 0; j < MAX_BINDINGS_PER_SET_COUNT; ++j)
            {
                if (bindings[i][j].stageFlags != 0)
                {
                    set_bindings[bindings_count++] = bindings[i][j];
                }
            }

            VkDescriptorSetLayoutCreateInfo set_create_info = {};
            set_create_info.sType                           = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
            set_create_info.pBindings                       = set_bindings;
            set_create_info.bindingCount                    = bindings_count;

            vkCreateDescriptorSetLayout(context->m_LogicalDevice.m_Device, &set_create_info, 0, &program->m_Handle.m_DescriptorSetLayouts[i]);
        }

        VkPipelineLayoutCreateInfo vk_layout_create_info;
        memset(&vk_layout_create_info, 0, sizeof(vk_layout_create_info));
        vk_layout_create_info.sType          = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
        vk_layout_create_info.setLayoutCount = program->m_Handle.m_DescriptorSetLayoutsCount;
        vk_layout_create_info.pSetLayouts    = program->m_Handle.m_DescriptorSetLayouts;

        vkCreatePipelineLayout(context->m_LogicalDevice.m_Device, &vk_layout_create_info, 0, &program->m_Handle.m_PipelineLayout);
    }

    static void ResolveSamplerTextureUnits(VulkanProgram* program, const dmArray<ShaderResourceBinding>&  texture_resources)
    {
        for (int i = 0; i < texture_resources.Size(); ++i)
        {
            const ShaderResourceBinding& shader_res = texture_resources[i];
            assert(shader_res.m_BindingFamily == BINDING_FAMILY_TEXTURE);

            ProgramResourceBinding& shader_pgm_res = program->m_BaseProgram.m_ResourceBindings[shader_res.m_Set][shader_res.m_Binding];

            if (shader_res.m_Type.m_ShaderType == ShaderDesc::SHADER_TYPE_SAMPLER)
            {
                const ShaderResourceBinding& texture_shader_res = texture_resources[shader_pgm_res.m_Res->m_BindingInfo.m_SamplerTextureIndex];
                const ProgramResourceBinding& texture_pgm_res   = program->m_BaseProgram.m_ResourceBindings[texture_shader_res.m_Set][texture_shader_res.m_Binding];
                shader_pgm_res.m_TextureUnit                    = texture_pgm_res.m_TextureUnit;
            #if 0 // Debug
                dmLogInfo("Resolving sampler at %d, %d to texture unit %d", shader_res.m_Set, shader_res.m_Binding, shader_pgm_res.m_TextureUnit);
            #endif
            }
        }
    }

    static inline VkFlags GetShaderStageFlags(uint8_t flag_bits)
    {
        VkFlags bits = 0;
        if (flag_bits & SHADER_STAGE_FLAG_VERTEX)
        {
            bits |= VK_SHADER_STAGE_VERTEX_BIT;
        }
        if (flag_bits & SHADER_STAGE_FLAG_FRAGMENT)
        {
            bits |= VK_SHADER_STAGE_FRAGMENT_BIT;
        }
        if (flag_bits & SHADER_STAGE_FLAG_COMPUTE)
        {
            bits |= VK_SHADER_STAGE_COMPUTE_BIT;
        }
        return bits;
    }

    static void VulkanFillProgramResourceBindings(
        VulkanProgram*                   program,
        dmArray<ShaderResourceBinding>&  resources,
        dmArray<ShaderResourceTypeInfo>& stage_type_infos,
        VkDescriptorSetLayoutBinding     bindings[MAX_SET_COUNT][MAX_BINDINGS_PER_SET_COUNT],
        uint32_t                         ubo_alignment,
        uint32_t                         ssbo_alignment,
        ProgramResourceBindingsInfo&     info)
    {
        for (int i = 0; i < resources.Size(); ++i)
        {
            ShaderResourceBinding& res            = resources[i];
            VkDescriptorSetLayoutBinding& binding = bindings[res.m_Set][res.m_Binding];
            ProgramResourceBinding& program_resource_binding = program->m_BaseProgram.m_ResourceBindings[res.m_Set][res.m_Binding];

        #if 0
            dmLogInfo("    name=%s, set=%d, binding=%d", res.m_Name, res.m_Set, res.m_Binding);
        #endif

            if (binding.descriptorCount == 0)
            {
                binding.binding            = res.m_Binding;
                binding.descriptorCount    = 1;
                binding.pImmutableSamplers = 0;

                program_resource_binding.m_Res       = &res;
                program_resource_binding.m_TypeInfos = &stage_type_infos;

                switch(res.m_BindingFamily)
                {
                    case BINDING_FAMILY_TEXTURE:
                        binding.descriptorType = TextureTypeToDescriptorType(res.m_Type.m_ShaderType);

                        if (res.m_Type.m_ShaderType == ShaderDesc::SHADER_TYPE_SAMPLER)
                        {
                            // Texture unit will be resolved in a second pass after.
                            // The sampler has indices to which texture it belongs to,
                            // but we cannot guarantee that texture units has been assigned to a texture
                            // until after this pass is done.
                            info.m_SamplerCount++;
                        }
                        else
                        {
                            program_resource_binding.m_TextureUnit = info.m_TextureCount;
                            info.m_TextureCount++;
                        }
                    #if 0
                        dmLogInfo("Texture: name=%s, set=%d, binding=%d, sampler-index=%d", res.m_Name, res.m_Set, res.m_Binding, res.m_BindingInfo.m_SamplerTextureIndex);
                    #endif
                        break;
                    case BINDING_FAMILY_STORAGE_BUFFER:
                        binding.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
                        program_resource_binding.m_StorageBufferUnit = info.m_StorageBufferCount;
                        info.m_StorageBufferCount++;
                    #if 0
                        dmLogInfo("SSBO: name=%s, set=%d, binding=%d, ssbo-unit=%d", res.m_Name, res.m_Set, res.m_Binding, program_resource_binding.m_StorageBufferUnit);
                    #endif
                        break;
                    case BINDING_FAMILY_UNIFORM_BUFFER:
                    {
                        assert(res.m_Type.m_UseTypeIndex);
                        binding.descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC;
                        program_resource_binding.m_UniformBufferOffset = info.m_UniformDataSize;
                        program_resource_binding.m_BindingUserData     = AddUniformBufferLayout(&program->m_BaseProgram, &res, stage_type_infos.Begin(), stage_type_infos.Size());

                        info.m_UniformBufferCount++;
                        info.m_UniformDataSize        += res.m_BindingInfo.m_BlockSize;
                        info.m_UniformDataSizeAligned += DM_ALIGN(res.m_BindingInfo.m_BlockSize, ubo_alignment);
                    }
                    break;
                    case BINDING_FAMILY_GENERIC:
                    default:break;
                }

                info.m_MaxSet     = dmMath::Max(info.m_MaxSet, (uint32_t) (res.m_Set + 1));
                info.m_MaxBinding = dmMath::Max(info.m_MaxBinding, (uint32_t) (res.m_Binding + 1));
            #if 0
                dmLogInfo("    name=%s, set=%d, binding=%d, data_offset=%d", res.m_Name, res.m_Set, res.m_Binding, program_resource_binding.m_UniformBufferOffset);
            #endif
            }

            assert(res.m_StageFlags != 0);
            binding.stageFlags |= GetShaderStageFlags(res.m_StageFlags);
        }
    }

    static void VulkanFillProgramResourceBindings(
        VulkanProgram*               program,
        VkDescriptorSetLayoutBinding bindings[MAX_SET_COUNT][MAX_BINDINGS_PER_SET_COUNT],
        uint32_t                     ubo_alignment,
        uint32_t                     ssbo_alignment,
        ProgramResourceBindingsInfo& info)
    {
        // TODO: We should do this as a two-pass function, one that does the "base" program setup,
        //       and then one pass that does all the vulkan specific setup. So we can keep the two code paths aligned.
        program->m_BaseProgram.m_UniformBufferLayouts.SetCapacity(program->m_BaseProgram.m_ShaderMeta.m_UniformBuffers.Capacity());

        VulkanFillProgramResourceBindings(program, program->m_BaseProgram.m_ShaderMeta.m_UniformBuffers, program->m_BaseProgram.m_ShaderMeta.m_TypeInfos, bindings, ubo_alignment, ssbo_alignment, info);
        VulkanFillProgramResourceBindings(program, program->m_BaseProgram.m_ShaderMeta.m_StorageBuffers, program->m_BaseProgram.m_ShaderMeta.m_TypeInfos, bindings, ubo_alignment, ssbo_alignment, info);
        VulkanFillProgramResourceBindings(program, program->m_BaseProgram.m_ShaderMeta.m_Textures, program->m_BaseProgram.m_ShaderMeta.m_TypeInfos, bindings, ubo_alignment, ssbo_alignment, info);

        // Each module must resolve samplers individually since there is no contextual information across modules (currently)
        ResolveSamplerTextureUnits(program, program->m_BaseProgram.m_ShaderMeta.m_Textures);
    }

    static void CreateProgramResourceBindings(VulkanContext* context, VulkanProgram* program)
    {
        VkDescriptorSetLayoutBinding bindings[MAX_SET_COUNT][MAX_BINDINGS_PER_SET_COUNT] = {};

        uint32_t ubo_alignment  = (uint32_t) context->m_PhysicalDevice.m_Properties.limits.minUniformBufferOffsetAlignment;
        uint32_t ssbo_alignment = (uint32_t) context->m_PhysicalDevice.m_Properties.limits.minStorageBufferOffsetAlignment;

        ProgramResourceBindingsInfo binding_info = {};
        VulkanFillProgramResourceBindings(program, bindings, ubo_alignment, ssbo_alignment, binding_info);

        program->m_UniformData = new uint8_t[binding_info.m_UniformDataSize];
        memset(program->m_UniformData, 0, binding_info.m_UniformDataSize);

        program->m_UniformDataSizeAligned = binding_info.m_UniformDataSizeAligned;
        program->m_UniformBufferCount     = binding_info.m_UniformBufferCount;
        program->m_StorageBufferCount     = binding_info.m_StorageBufferCount;
        program->m_TextureSamplerCount    = binding_info.m_TextureCount;
        program->m_TotalResourcesCount    = binding_info.m_UniformBufferCount + binding_info.m_TextureCount + binding_info.m_SamplerCount + binding_info.m_StorageBufferCount; // num actual descriptors
        program->m_BaseProgram.m_MaxSet     = binding_info.m_MaxSet;
        program->m_BaseProgram.m_MaxBinding = binding_info.m_MaxBinding;

        CreatePipelineLayout(context, program, bindings, binding_info.m_MaxSet);

        BuildUniforms(&program->m_BaseProgram);
    }

    static void CreateComputeProgram(VulkanContext* context, VulkanProgram* program, ShaderModule* compute_module)
    {
        program->m_ComputeModule  = compute_module;
        program->m_Hash           = compute_module->m_Hash;
        CreateProgramResourceBindings(context, program);
    }

    static void CreateGraphicsProgram(VulkanContext* context, VulkanProgram* program, ShaderModule* vertex_module, ShaderModule* fragment_module)
    {
        program->m_Hash           = 0;
        program->m_UniformData    = 0;
        program->m_VertexModule   = vertex_module;
        program->m_FragmentModule = fragment_module;

        HashState64 program_hash;
        dmHashInit64(&program_hash, false);

        for (uint32_t i=0; i < program->m_BaseProgram.m_ShaderMeta.m_Inputs.Size(); i++)
        {
            if (program->m_BaseProgram.m_ShaderMeta.m_Inputs[i].m_StageFlags & SHADER_STAGE_FLAG_VERTEX)
            {
                dmHashUpdateBuffer64(&program_hash, &program->m_BaseProgram.m_ShaderMeta.m_Inputs[i].m_Binding, sizeof(program->m_BaseProgram.m_ShaderMeta.m_Inputs[i].m_Binding));
            }
        }

        dmHashUpdateBuffer64(&program_hash, &vertex_module->m_Hash, sizeof(vertex_module->m_Hash));
        dmHashUpdateBuffer64(&program_hash, &fragment_module->m_Hash, sizeof(fragment_module->m_Hash));
        program->m_Hash = dmHashFinal64(&program_hash);

        CreateProgramResourceBindings(context, program);
    }

    static void DestroyProgram(HContext _context, VulkanProgram* program)
    {
        VulkanContext* context = (VulkanContext*) _context;
        if (program->m_UniformData)
        {
            delete[] program->m_UniformData;
        }

        DestroyResourceDeferred(context, program);
    }

    static void DestroyShader(VulkanContext* context, ShaderModule* shader)
    {
        if (!shader)
        {
            return;
        }

        DestroyShaderModule(context->m_LogicalDevice.m_Device, shader);
    }

    static void VulkanDeleteProgram(HContext _context, HProgram program)
    {
        assert(program);
        VulkanProgram* program_ptr = (VulkanProgram*) program;
        VulkanContext* context = (VulkanContext*) _context;

        DestroyProgram(_context, program_ptr);

        DestroyShader(context, program_ptr->m_VertexModule);
        DestroyShader(context, program_ptr->m_FragmentModule);
        DestroyShader(context, program_ptr->m_ComputeModule);
        delete program_ptr->m_VertexModule;
        delete program_ptr->m_FragmentModule;
        delete program_ptr->m_ComputeModule;

        delete program_ptr;
    }

    static bool ReloadShader(VulkanContext* context, ShaderModule* shader, ShaderDesc::Shader* ddf, VkShaderStageFlagBits stage_flag)
    {
        ShaderModule tmp_shader;
        VkResult res = CreateShaderModule(context->m_LogicalDevice.m_Device, ddf->m_Source.m_Data, ddf->m_Source.m_Count, stage_flag, &tmp_shader);
        if (res == VK_SUCCESS)
        {
            DestroyShader(context, shader);
            memset(shader, 0, sizeof(*shader));

            // Transfer created module to old pointer and recreate resource bindings
            shader->m_Hash    = tmp_shader.m_Hash;
            shader->m_Module  = tmp_shader.m_Module;
            return true;
        }

        return false;
    }

    static inline ShaderModule* NewShaderModule(VulkanContext* context, ShaderMeta* meta, ShaderDesc::Shader* ddf, VkShaderStageFlagBits stage, char* error_buffer, uint32_t error_buffer_size)
    {
        ShaderModule* module = new ShaderModule;
        memset(module, 0, sizeof(*module));

        VkResult res = CreateShaderModule(context->m_LogicalDevice.m_Device, ddf->m_Source.m_Data, ddf->m_Source.m_Count, stage, module);
        CHECK_VK_ERROR(res);

        ShaderStageFlag stage_flag = (ShaderStageFlag) -1;
        if (stage == VK_SHADER_STAGE_VERTEX_BIT)
        {
            stage_flag = SHADER_STAGE_FLAG_VERTEX;
        }
        else if (stage == VK_SHADER_STAGE_FRAGMENT_BIT)
        {
            stage_flag = SHADER_STAGE_FLAG_FRAGMENT;
        }
        else if (stage == VK_SHADER_STAGE_COMPUTE_BIT)
        {
            stage_flag = SHADER_STAGE_FLAG_COMPUTE;
        }
        if (!ValidateShaderModule(context, meta, module, stage_flag, error_buffer, error_buffer_size))
        {
            DestroyShader(context, module);
            delete module;
            return 0;
        }
        return module;
    }

    static HProgram VulkanNewProgram(HContext _context, ShaderDesc* ddf, char* error_buffer, uint32_t error_buffer_size)
    {
        ShaderDesc::Shader* ddf_vp = 0x0;
        ShaderDesc::Shader* ddf_fp = 0x0;
        ShaderDesc::Shader* ddf_cp = 0x0;

        if (!GetShaderProgram(_context, ddf, &ddf_vp, &ddf_fp, &ddf_cp))
        {
            return 0;
        }

        VulkanContext* context = (VulkanContext*) _context;
        VulkanProgram* program = new VulkanProgram;

        CreateShaderMeta(&ddf->m_Reflection, &program->m_BaseProgram);

        if (ddf_cp)
        {
            ShaderModule* module_cp = NewShaderModule(context, &program->m_BaseProgram.m_ShaderMeta, ddf_cp, VK_SHADER_STAGE_COMPUTE_BIT, error_buffer, error_buffer_size);
            CreateComputeProgram(context, program, module_cp);
        }
        else
        {
            ShaderModule* vertex_module = NewShaderModule(context, &program->m_BaseProgram.m_ShaderMeta, ddf_vp, VK_SHADER_STAGE_VERTEX_BIT, error_buffer, error_buffer_size);
            ShaderModule* fragment_module = NewShaderModule(context, &program->m_BaseProgram.m_ShaderMeta, ddf_fp, VK_SHADER_STAGE_FRAGMENT_BIT, error_buffer, error_buffer_size);
            CreateGraphicsProgram((VulkanContext*) context, program, vertex_module, fragment_module);
        }

        return (HProgram) program;
    }

    static bool VulkanReloadProgram(HContext _context, HProgram _program, ShaderDesc* ddf, char* error_buffer, uint32_t error_buffer_size)
    {
        ShaderDesc::Shader* ddf_vp = 0x0;
        ShaderDesc::Shader* ddf_fp = 0x0;
        ShaderDesc::Shader* ddf_cp = 0x0;

        if (!GetShaderProgram(_context, ddf, &ddf_vp, &ddf_fp, &ddf_cp))
        {
            return 0;
        }

        VulkanContext* context = (VulkanContext*) _context;
        VulkanProgram* program = (VulkanProgram*) _program;

        if (ddf_cp)
        {
            if (!ReloadShader(context, program->m_ComputeModule, ddf_cp, VK_SHADER_STAGE_COMPUTE_BIT))
                return false;

            DestroyProgram(_context, program);
            CreateShaderMeta(&ddf->m_Reflection, &program->m_BaseProgram);
            CreateComputeProgram(context, program, program->m_ComputeModule);
        }
        else
        {
            if (!ReloadShader(context, program->m_VertexModule, ddf_vp, VK_SHADER_STAGE_VERTEX_BIT))
                return false;
            if (!ReloadShader(context, program->m_FragmentModule, ddf_fp, VK_SHADER_STAGE_FRAGMENT_BIT))
                return false;

            DestroyProgram(_context, program);
            CreateShaderMeta(&ddf->m_Reflection, &program->m_BaseProgram);
            CreateGraphicsProgram(context, program, program->m_VertexModule, program->m_FragmentModule);
        }

        // The reused program now owns a new layout after its old one was queued for deletion.
        program->m_Destroyed = 0;
        return true;
    }

    static bool VulkanIsShaderLanguageSupported(HContext _context, ShaderDesc::Language language, ShaderDesc::ShaderType shader_type)
    {
        return language == ShaderDesc::LANGUAGE_SPIRV;
    }

    static ShaderDesc::Language VulkanGetProgramLanguage(HProgram program)
    {
        return ShaderDesc::LANGUAGE_SPIRV;
    }

    static void VulkanEnableProgram(HContext _context, HProgram program)
    {
        VulkanContext* context = (VulkanContext*)_context;
        context->m_CurrentProgram = (VulkanProgram*) program;
    }

    static void VulkanDisableProgram(HContext _context)
    {
        VulkanContext* context = (VulkanContext*)_context;
        context->m_CurrentProgram = 0;
    }

    static uint32_t VulkanGetAttributeCount(HProgram prog)
    {
        VulkanProgram* program_ptr = (VulkanProgram*) prog;
        uint32_t num_vx_inputs = 0;
        for (int i = 0; i < program_ptr->m_BaseProgram.m_ShaderMeta.m_Inputs.Size(); ++i)
        {
            if (program_ptr->m_BaseProgram.m_ShaderMeta.m_Inputs[i].m_StageFlags & SHADER_STAGE_FLAG_VERTEX)
            {
                num_vx_inputs++;
            }
        }
        return num_vx_inputs;
    }

    static void VulkanGetAttribute(HProgram prog, uint32_t index, dmhash_t* name_hash, Type* type, uint32_t* element_count, uint32_t* num_values, int32_t* location)
    {
        VulkanProgram* program = (VulkanProgram*) prog;
        uint32_t input_ix = 0;
        for (int i = 0; i < program->m_BaseProgram.m_ShaderMeta.m_Inputs.Size(); ++i)
        {
            if (program->m_BaseProgram.m_ShaderMeta.m_Inputs[i].m_StageFlags & SHADER_STAGE_FLAG_VERTEX)
            {
                if (input_ix == index)
                {
                    ShaderResourceBinding& attr = program->m_BaseProgram.m_ShaderMeta.m_Inputs[i];
                    *name_hash                  = attr.m_NameHash;
                    *type                       = ShaderDataTypeToGraphicsType(attr.m_Type.m_ShaderType);
                    *num_values                 = 1;
                    *location                   = attr.m_Binding;
                    *element_count              = GetShaderTypeSize(attr.m_Type.m_ShaderType) / sizeof(float);
                }
                input_ix++;
            }
        }
    }

    static inline void WriteConstantData(uint32_t offset, uint8_t* uniform_data_ptr, uint8_t* data_ptr, uint32_t data_size)
    {
        memcpy(&uniform_data_ptr[offset], data_ptr, data_size);
    }

    static void VulkanSetConstantV4(HContext _context, const dmVMath::Vector4* data, int count, HUniformLocation base_location)
    {
        VulkanContext* context = (VulkanContext*) _context;
        assert(context->m_CurrentProgram);
        assert(base_location != INVALID_UNIFORM_LOCATION);

        VulkanProgram* program_ptr = (VulkanProgram*) context->m_CurrentProgram;
        uint32_t set               = UNIFORM_LOCATION_GET_OP0(base_location);
        uint32_t binding           = UNIFORM_LOCATION_GET_OP1(base_location);
        uint32_t buffer_offset     = UNIFORM_LOCATION_GET_OP2(base_location);
        assert(!(set == UNIFORM_LOCATION_MAX && binding == UNIFORM_LOCATION_MAX));

        ProgramResourceBinding& pgm_res = program_ptr->m_BaseProgram.m_ResourceBindings[set][binding];

        uint32_t offset = pgm_res.m_UniformBufferOffset + buffer_offset;
        WriteConstantData(offset, program_ptr->m_UniformData, (uint8_t*) data, sizeof(dmVMath::Vector4) * count);
    }

    static void VulkanSetConstantM4(HContext _context, const dmVMath::Vector4* data, int count, HUniformLocation base_location)
    {
        VulkanContext* context = (VulkanContext*) _context;
        assert(context->m_CurrentProgram);
        assert(base_location != INVALID_UNIFORM_LOCATION);

        VulkanProgram* program_ptr    = (VulkanProgram*) context->m_CurrentProgram;
        uint32_t set            = UNIFORM_LOCATION_GET_OP0(base_location);
        uint32_t binding        = UNIFORM_LOCATION_GET_OP1(base_location);
        uint32_t buffer_offset  = UNIFORM_LOCATION_GET_OP2(base_location);
        assert(!(set == UNIFORM_LOCATION_MAX && binding == UNIFORM_LOCATION_MAX));

        ProgramResourceBinding& pgm_res = program_ptr->m_BaseProgram.m_ResourceBindings[set][binding];

        uint32_t offset = pgm_res.m_UniformBufferOffset + buffer_offset;
        WriteConstantData(offset, program_ptr->m_UniformData, (uint8_t*) data, sizeof(dmVMath::Vector4) * 4 * count);
    }

    static void VulkanSetSampler(HContext _context, HUniformLocation location, int32_t unit)
    {
        VulkanContext* context = (VulkanContext*) _context;
        assert(context->m_CurrentProgram);
        assert(location != INVALID_UNIFORM_LOCATION);

        VulkanProgram* program_ptr = (VulkanProgram*) context->m_CurrentProgram;
        uint32_t set         = UNIFORM_LOCATION_GET_OP0(location);
        uint32_t binding     = UNIFORM_LOCATION_GET_OP1(location);
        assert(!(set == UNIFORM_LOCATION_MAX && binding == UNIFORM_LOCATION_MAX));

        assert(program_ptr->m_BaseProgram.m_ResourceBindings[set][binding].m_Res);
        program_ptr->m_BaseProgram.m_ResourceBindings[set][binding].m_TextureUnit = unit;
    }

    static void VulkanSetViewport(HContext _context, int32_t x, int32_t y, int32_t width, int32_t height)
    {
        VulkanContext* context = (VulkanContext*)_context;
        // Defer the update to when we actually draw, since we *might* need to invert the viewport
        // depending on whether or not we have set a different rendertarget from when
        // this call was made.
        Viewport& viewport = context->m_MainViewport;
        viewport.m_X       = (uint16_t) x;
        viewport.m_Y       = (uint16_t) y;
        viewport.m_W       = (uint16_t) width;
        viewport.m_H       = (uint16_t) height;

        context->m_ViewportChanged = 1;
    }

    static void VulkanGetViewport(HContext _context, int32_t* x, int32_t* y, uint32_t* width, uint32_t* height)
    {
        VulkanContext* context = (VulkanContext*)_context;
        const Viewport& viewport = context->m_MainViewport;
        *x = viewport.m_X, *y = viewport.m_Y, *width = viewport.m_W, *height = viewport.m_H;
    }

    static void VulkanEnableState(HContext _context, State state)
    {
        VulkanContext* context = (VulkanContext*)_context;
        assert(context);
        SetPipelineStateValue(context->m_PipelineState, state, 1);
        if (state == STATE_SCISSOR_TEST)
        {
            context->m_ViewportChanged = 1;
        }
        else if (state == STATE_POLYGON_OFFSET_FILL)
        {
            context->m_PolygonOffsetChanged = 1;
        }
    }

    static void VulkanDisableState(HContext _context, State state)
    {
        VulkanContext* context = (VulkanContext*)_context;
        assert(context);
        SetPipelineStateValue(context->m_PipelineState, state, 0);
        if (state == STATE_SCISSOR_TEST)
        {
            context->m_ViewportChanged = 1;
        }
        else if (state == STATE_POLYGON_OFFSET_FILL)
        {
            context->m_PolygonOffsetChanged = 1;
        }
    }

    static void VulkanSetBlendFunc(HContext _context, BlendFactor source_factor, BlendFactor destinaton_factor)
    {
        VulkanContext* context = (VulkanContext*)_context;
        assert(context);
        context->m_PipelineState.m_BlendSrcFactor      = source_factor;
        context->m_PipelineState.m_BlendDstFactor      = destinaton_factor;
        context->m_PipelineState.m_BlendSrcFactorAlpha = source_factor;
        context->m_PipelineState.m_BlendDstFactorAlpha = destinaton_factor;
        context->m_PipelineState.m_BlendEquationColor  = BLEND_EQUATION_ADD;
        context->m_PipelineState.m_BlendEquationAlpha  = BLEND_EQUATION_ADD;
    }

    static void VulkanSetBlendFuncSeparate(HContext _context, BlendFactor src_factor_color, BlendFactor dst_factor_color, BlendFactor src_factor_alpha, BlendFactor dst_factor_alpha)
    {
        VulkanContext* context = (VulkanContext*)_context;
        assert(context);
        context->m_PipelineState.m_BlendSrcFactor      = src_factor_color;
        context->m_PipelineState.m_BlendDstFactor      = dst_factor_color;
        context->m_PipelineState.m_BlendSrcFactorAlpha = src_factor_alpha;
        context->m_PipelineState.m_BlendDstFactorAlpha = dst_factor_alpha;
    }

    static void VulkanSetBlendEquationSeparate(HContext _context, BlendEquation equation_color, BlendEquation equation_alpha)
    {
        VulkanContext* context = (VulkanContext*)_context;
        assert(context);
        context->m_PipelineState.m_BlendEquationColor  = equation_color;
        context->m_PipelineState.m_BlendEquationAlpha  = equation_alpha;
    }

    static void VulkanSetColorMask(HContext _context, bool red, bool green, bool blue, bool alpha)
    {
        VulkanContext* context = (VulkanContext*)_context;
        assert(context);
        uint8_t write_mask = red   ? DM_GRAPHICS_STATE_WRITE_R : 0;
        write_mask        |= green ? DM_GRAPHICS_STATE_WRITE_G : 0;
        write_mask        |= blue  ? DM_GRAPHICS_STATE_WRITE_B : 0;
        write_mask        |= alpha ? DM_GRAPHICS_STATE_WRITE_A : 0;

        context->m_PipelineState.m_WriteColorMask = write_mask;
    }

    static void VulkanSetDepthMask(HContext _context, bool enable_mask)
    {
        VulkanContext* context = (VulkanContext*)_context;
        context->m_PipelineState.m_WriteDepth = enable_mask;
    }

    static void VulkanSetDepthFunc(HContext _context, CompareFunc func)
    {
        VulkanContext* context = (VulkanContext*)_context;
        context->m_PipelineState.m_DepthTestFunc = func;
    }

    static void VulkanSetScissor(HContext _context, int32_t x, int32_t y, int32_t width, int32_t height)
    {
        VulkanContext* context              = (VulkanContext*) _context;
        context->m_ViewportChanged          = 1;
        VulkanRenderTarget* current_rt            = GetAssetFromContainer<VulkanRenderTarget>(context->m_BaseContext.m_AssetHandleContainer, context->m_CurrentRenderTarget);
        current_rt->m_Scissor.extent.width  = width;
        current_rt->m_Scissor.extent.height = height;
        current_rt->m_Scissor.offset.x      = x;
        current_rt->m_Scissor.offset.y      = y;
    }

    static void VulkanSetStencilMask(HContext _context, uint32_t mask)
    {
        VulkanContext* context = (VulkanContext*)_context;
        context->m_PipelineState.m_StencilWriteMask = mask;
    }

    static void VulkanSetStencilFunc(HContext _context, CompareFunc func, uint32_t ref, uint32_t mask)
    {
        VulkanContext* context = (VulkanContext*)_context;
        assert(context);
        context->m_PipelineState.m_StencilFrontTestFunc = (uint8_t) func;
        context->m_PipelineState.m_StencilBackTestFunc  = (uint8_t) func;
        context->m_PipelineState.m_StencilReference     = (uint8_t) ref;
        context->m_PipelineState.m_StencilCompareMask   = (uint8_t) mask;
    }

    static void VulkanSetStencilFuncSeparate(HContext _context, FaceType face_type, CompareFunc func, uint32_t ref, uint32_t mask)
    {
        VulkanContext* context = (VulkanContext*)_context;
        assert(context);
        if (face_type == FACE_TYPE_BACK)
        {
            context->m_PipelineState.m_StencilBackTestFunc  = (uint8_t) func;
        }
        else
        {
            context->m_PipelineState.m_StencilFrontTestFunc = (uint8_t) func;
        }
        context->m_PipelineState.m_StencilReference     = (uint8_t) ref;
        context->m_PipelineState.m_StencilCompareMask   = (uint8_t) mask;
    }

    static void VulkanSetStencilOp(HContext _context, StencilOp sfail, StencilOp dpfail, StencilOp dppass)
    {
        VulkanContext* context = (VulkanContext*)_context;
        assert(context);
        context->m_PipelineState.m_StencilFrontOpFail      = sfail;
        context->m_PipelineState.m_StencilFrontOpDepthFail = dpfail;
        context->m_PipelineState.m_StencilFrontOpPass      = dppass;
        context->m_PipelineState.m_StencilBackOpFail       = sfail;
        context->m_PipelineState.m_StencilBackOpDepthFail  = dpfail;
        context->m_PipelineState.m_StencilBackOpPass       = dppass;
    }

    static void VulkanSetStencilOpSeparate(HContext _context, FaceType face_type, StencilOp sfail, StencilOp dpfail, StencilOp dppass)
    {
        VulkanContext* context = (VulkanContext*)_context;
        if (face_type == FACE_TYPE_BACK)
        {
            context->m_PipelineState.m_StencilBackOpFail       = sfail;
            context->m_PipelineState.m_StencilBackOpDepthFail  = dpfail;
            context->m_PipelineState.m_StencilBackOpPass       = dppass;
        }
        else
        {
            context->m_PipelineState.m_StencilFrontOpFail      = sfail;
            context->m_PipelineState.m_StencilFrontOpDepthFail = dpfail;
            context->m_PipelineState.m_StencilFrontOpPass      = dppass;
        }
    }

    static void VulkanSetCullFace(HContext _context, FaceType face_type)
    {
        VulkanContext* context = (VulkanContext*)_context;
        assert(context);
        context->m_PipelineState.m_CullFaceType = face_type;
        context->m_CullFaceChanged              = true;
    }

    static void VulkanSetFaceWinding(HContext _context, FaceWinding face_winding)
    {
        VulkanContext* context = (VulkanContext*)_context;
        assert(context);
        context->m_PipelineState.m_FaceWinding = face_winding;
        context->m_CullFaceChanged             = true;
    }

    static void VulkanSetPolygonOffset(HContext _context, float factor, float units)
    {
        VulkanContext* context = (VulkanContext*)_context;
        assert(context);
        context->m_PolygonOffsetFactor  = factor;
        context->m_PolygonOffsetUnits   = units;
        context->m_PolygonOffsetChanged = 1;
    }

    static VkFormat GetVulkanFormatFromTextureFormat(TextureFormat format)
    {
        // Reference: https://github.com/KhronosGroup/Vulkan-Samples-Deprecated/blob/master/external/include/vulkan/vk_format.h
        assert(format <= TEXTURE_FORMAT_COUNT);
        switch (format)
        {
            case TEXTURE_FORMAT_LUMINANCE:          return VK_FORMAT_R8_UNORM;
            case TEXTURE_FORMAT_LUMINANCE_ALPHA:    return VK_FORMAT_R8G8_UNORM;
            case TEXTURE_FORMAT_RGB:                return VK_FORMAT_R8G8B8_UNORM;
            case TEXTURE_FORMAT_RGBA:               return VK_FORMAT_R8G8B8A8_UNORM;
            case TEXTURE_FORMAT_RGB_16BPP:          return VK_FORMAT_R5G6B5_UNORM_PACK16;
            case TEXTURE_FORMAT_RGBA_16BPP:         return VK_FORMAT_R4G4B4A4_UNORM_PACK16;
            case TEXTURE_FORMAT_DEPTH:              return VK_FORMAT_UNDEFINED;
            case TEXTURE_FORMAT_STENCIL:            return VK_FORMAT_UNDEFINED;
            case TEXTURE_FORMAT_RGB_PVRTC_2BPPV1:   return VK_FORMAT_PVRTC1_2BPP_UNORM_BLOCK_IMG;
            case TEXTURE_FORMAT_RGB_PVRTC_4BPPV1:   return VK_FORMAT_PVRTC1_4BPP_UNORM_BLOCK_IMG;
            case TEXTURE_FORMAT_RGBA_PVRTC_2BPPV1:  return VK_FORMAT_PVRTC1_2BPP_UNORM_BLOCK_IMG;
            case TEXTURE_FORMAT_RGBA_PVRTC_4BPPV1:  return VK_FORMAT_PVRTC1_4BPP_UNORM_BLOCK_IMG;
            case TEXTURE_FORMAT_RGB_ETC1:           return VK_FORMAT_ETC2_R8G8B8_UNORM_BLOCK;
            case TEXTURE_FORMAT_RGBA_ETC2:          return VK_FORMAT_ETC2_R8G8B8A8_UNORM_BLOCK;
            case TEXTURE_FORMAT_RGB_BC1:            return VK_FORMAT_BC1_RGB_UNORM_BLOCK;
            case TEXTURE_FORMAT_RGBA_BC3:           return VK_FORMAT_BC3_UNORM_BLOCK;
            case TEXTURE_FORMAT_RGBA_BC7:           return VK_FORMAT_BC7_UNORM_BLOCK;
            case TEXTURE_FORMAT_R_BC4:              return VK_FORMAT_BC4_UNORM_BLOCK;
            case TEXTURE_FORMAT_RG_BC5:             return VK_FORMAT_BC5_UNORM_BLOCK;
            case TEXTURE_FORMAT_RGB16F:             return VK_FORMAT_R16G16B16_SFLOAT;
            case TEXTURE_FORMAT_RGB32F:             return VK_FORMAT_R32G32B32_SFLOAT;
            case TEXTURE_FORMAT_RGBA16F:            return VK_FORMAT_R16G16B16A16_SFLOAT;
            case TEXTURE_FORMAT_RGBA32F:            return VK_FORMAT_R32G32B32A32_SFLOAT;
            case TEXTURE_FORMAT_R16F:               return VK_FORMAT_R16_SFLOAT;
            case TEXTURE_FORMAT_RG16F:              return VK_FORMAT_R16G16_SFLOAT;
            case TEXTURE_FORMAT_R32F:               return VK_FORMAT_R32_SFLOAT;
            case TEXTURE_FORMAT_RG32F:              return VK_FORMAT_R32G32_SFLOAT;
            case TEXTURE_FORMAT_RGBA32UI:           return VK_FORMAT_R32G32B32A32_UINT;
            case TEXTURE_FORMAT_BGRA8U:             return VK_FORMAT_B8G8R8A8_UNORM;
            case TEXTURE_FORMAT_R32UI:              return VK_FORMAT_R32_UINT;
            // ASTC
            case TEXTURE_FORMAT_RGBA_ASTC_4X4:      return VK_FORMAT_ASTC_4x4_UNORM_BLOCK;
            case TEXTURE_FORMAT_RGBA_ASTC_5X4:      return VK_FORMAT_ASTC_5x4_UNORM_BLOCK;
            case TEXTURE_FORMAT_RGBA_ASTC_5X5:      return VK_FORMAT_ASTC_5x5_UNORM_BLOCK;
            case TEXTURE_FORMAT_RGBA_ASTC_6X5:      return VK_FORMAT_ASTC_6x5_UNORM_BLOCK;
            case TEXTURE_FORMAT_RGBA_ASTC_6X6:      return VK_FORMAT_ASTC_6x6_UNORM_BLOCK;
            case TEXTURE_FORMAT_RGBA_ASTC_8X5:      return VK_FORMAT_ASTC_8x5_UNORM_BLOCK;
            case TEXTURE_FORMAT_RGBA_ASTC_8X6:      return VK_FORMAT_ASTC_8x6_UNORM_BLOCK;
            case TEXTURE_FORMAT_RGBA_ASTC_8X8:      return VK_FORMAT_ASTC_8x8_UNORM_BLOCK;
            case TEXTURE_FORMAT_RGBA_ASTC_10X5:     return VK_FORMAT_ASTC_10x5_UNORM_BLOCK;
            case TEXTURE_FORMAT_RGBA_ASTC_10X6:     return VK_FORMAT_ASTC_10x6_UNORM_BLOCK;
            case TEXTURE_FORMAT_RGBA_ASTC_10X8:     return VK_FORMAT_ASTC_10x8_UNORM_BLOCK;
            case TEXTURE_FORMAT_RGBA_ASTC_10X10:    return VK_FORMAT_ASTC_10x10_UNORM_BLOCK;
            case TEXTURE_FORMAT_RGBA_ASTC_12X10:    return VK_FORMAT_ASTC_12x10_UNORM_BLOCK;
            case TEXTURE_FORMAT_RGBA_ASTC_12X12:    return VK_FORMAT_ASTC_12x12_UNORM_BLOCK;

            default:                                return VK_FORMAT_UNDEFINED;
        };
    }

    static inline VkAttachmentLoadOp VulkanLoadOp(AttachmentOp op)
    {
        switch(op)
        {
            case ATTACHMENT_OP_LOAD:      return VK_ATTACHMENT_LOAD_OP_LOAD;
            case ATTACHMENT_OP_CLEAR:     return VK_ATTACHMENT_LOAD_OP_CLEAR;
            case ATTACHMENT_OP_DONT_CARE: return VK_ATTACHMENT_LOAD_OP_DONT_CARE;
            default:break;
        }
        assert(0);
        return (VkAttachmentLoadOp) -1;
    }

    static VkResult CreateCubeMapAttachmentView(VkDevice device, VulkanTexture* texture, uint32_t face, VkImageAspectFlags aspect_flags, VkImageView* view_out)
    {
        VkImageViewCreateInfo view_create_info = {};
        view_create_info.sType                           = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
        view_create_info.image                           = texture->m_Handle.m_Image;
        view_create_info.viewType                        = VK_IMAGE_VIEW_TYPE_2D;
        view_create_info.format                          = texture->m_Format;
        view_create_info.subresourceRange.aspectMask     = aspect_flags;
        view_create_info.subresourceRange.baseMipLevel   = 0;
        view_create_info.subresourceRange.levelCount     = 1;
        view_create_info.subresourceRange.baseArrayLayer = face;
        view_create_info.subresourceRange.layerCount     = 1;
        return vkCreateImageView(device, &view_create_info, 0, view_out);
    }

    static VkResult CreateRenderTarget(VulkanContext* context, HTexture* color_textures, HTexture* color_resolve_textures, BufferType* buffer_types, uint8_t num_color_textures,  HTexture depth_stencil_texture, VkSampleCountFlagBits vk_sample_count, uint32_t width, uint32_t height, VulkanRenderTarget* rtOut)
    {
        assert(rtOut->m_Handle.m_Framebuffer == VK_NULL_HANDLE && rtOut->m_Handle.m_RenderPass == VK_NULL_HANDLE && rtOut->m_Handle.m_RenderPassClear == VK_NULL_HANDLE);
        const bool has_msaa = vk_sample_count > VK_SAMPLE_COUNT_1_BIT;
        const uint8_t num_attachments = MAX_BUFFER_COLOR_ATTACHMENTS * 2 + 1;

        RenderPassAttachment  rp_attachments[num_attachments];
        RenderPassAttachment  rp_resolve_attachments[MAX_BUFFER_COLOR_ATTACHMENTS];
        RenderPassAttachment* rp_attachment_depth_stencil = 0;

        VkImageView fb_attachments[num_attachments];
        uint16_t    fb_attachment_count = 0;
        uint16_t    fb_width            = width;
        uint16_t    fb_height           = height;

        for (int i = 0; i < num_color_textures; ++i)
        {
            const uint32_t color_buffer_index = GetBufferTypeIndex(buffer_types[i]);
            VulkanTexture* color_texture_ptr = GetAssetFromContainer<VulkanTexture>(context->m_BaseContext.m_AssetHandleContainer, color_textures[color_buffer_index]);

            assert(!color_texture_ptr->m_Destroyed && color_texture_ptr->m_Handle.m_ImageView != VK_NULL_HANDLE && color_texture_ptr->m_Handle.m_Image != VK_NULL_HANDLE);
            fb_width                   = rtOut->m_Base.m_ColorTextureParams[color_buffer_index].m_Width;
            fb_height                  = rtOut->m_Base.m_ColorTextureParams[color_buffer_index].m_Height;

            RenderPassAttachment* rp_attachment_color = &rp_attachments[i];
            rp_attachment_color->m_ImageLayout        = has_msaa ? VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL : VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
            rp_attachment_color->m_ImageLayoutInitial = VK_IMAGE_LAYOUT_UNDEFINED;
            rp_attachment_color->m_Format             = color_texture_ptr->m_Format;
            rp_attachment_color->m_LoadOp             = VulkanLoadOp(rtOut->m_ColorBufferLoadOps[color_buffer_index]);
            // A logical activation may be split by SSBO dependencies/uploads.
            // Keep its contents until the next explicit activation's load op.
            rp_attachment_color->m_StoreOp            = VK_ATTACHMENT_STORE_OP_STORE;

            if (rp_attachment_color->m_LoadOp == VK_ATTACHMENT_LOAD_OP_LOAD)
            {
                rp_attachment_color->m_ImageLayoutInitial = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
            }

            fb_attachments[fb_attachment_count++] = color_texture_ptr->m_Handle.m_ImageView;
        }

        if (depth_stencil_texture)
        {
            VulkanTexture* depth_stencil_texture_ptr = GetAssetFromContainer<VulkanTexture>(context->m_BaseContext.m_AssetHandleContainer, depth_stencil_texture);
            if (num_color_textures == 0)
            {
                fb_width  = rtOut->m_Base.m_DepthStencilTextureParams.m_Width;
                fb_height = rtOut->m_Base.m_DepthStencilTextureParams.m_Height;
            }

            rp_attachment_depth_stencil                       = &rp_attachments[fb_attachment_count];
            rp_attachment_depth_stencil->m_ImageLayout        = GetDepthStencilFinalLayout(depth_stencil_texture_ptr);
            rp_attachment_depth_stencil->m_ImageLayoutInitial = rp_attachment_depth_stencil->m_ImageLayout;
            rp_attachment_depth_stencil->m_Format             = depth_stencil_texture_ptr->m_Format;
            rp_attachment_depth_stencil->m_LoadOp             = VK_ATTACHMENT_LOAD_OP_LOAD;
            rp_attachment_depth_stencil->m_StoreOp            = VK_ATTACHMENT_STORE_OP_STORE;

            fb_attachments[fb_attachment_count++] = depth_stencil_texture_ptr->m_Handle.m_ImageView;
        }

        if (has_msaa)
        {
            for (int i = 0; i < num_color_textures; ++i)
            {
                VulkanTexture* color_resolve_texture_ptr = GetAssetFromContainer<VulkanTexture>(context->m_BaseContext.m_AssetHandleContainer, color_resolve_textures[GetBufferTypeIndex(buffer_types[i])]);

                RenderPassAttachment* rp_attachment_resolve = &rp_resolve_attachments[i];
                rp_attachment_resolve->m_ImageLayout        = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
                rp_attachment_resolve->m_ImageLayoutInitial = VK_IMAGE_LAYOUT_UNDEFINED;
                rp_attachment_resolve->m_Format             = color_resolve_texture_ptr->m_Format;
                rp_attachment_resolve->m_LoadOp             = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
                rp_attachment_resolve->m_StoreOp            = VK_ATTACHMENT_STORE_OP_STORE;

                fb_attachments[fb_attachment_count++] = color_resolve_texture_ptr->m_Handle.m_ImageView;
            }
        }

        VkResult res = CreateRenderPass(&context->m_LogicalDevice, vk_sample_count, rp_attachments, num_color_textures, rp_attachment_depth_stencil, has_msaa ? rp_resolve_attachments : 0, &rtOut->m_Handle.m_RenderPass);
        if (res != VK_SUCCESS)
        {
            return res;
        }

        // Create additional render-pass variants with LOAD_OP_CLEAR to avoid vkCmdClearAttachments
        // when VulkanClear is called before any work on this RT. Only the load op differs from
        // m_RenderPass, so pipelines compiled against m_RenderPass remain compatible.
        //
        // Two variants are created:
        //   m_RenderPassClear          - CLEAR on all colors, LOAD on depth/stencil
        //   m_RenderPassClearColorDepth - CLEAR on all colors AND depth/stencil (when DS present)
        if (num_color_textures > 0)
        {
            bool needs_clear_variant = false;
            for (int i = 0; i < num_color_textures; ++i)
            {
                if (rp_attachments[i].m_LoadOp != VK_ATTACHMENT_LOAD_OP_CLEAR)
                {
                    needs_clear_variant = true;
                }
                rp_attachments[i].m_LoadOp             = VK_ATTACHMENT_LOAD_OP_CLEAR;
                rp_attachments[i].m_ImageLayoutInitial = VK_IMAGE_LAYOUT_UNDEFINED;
            }
            if (needs_clear_variant)
            {
                res = CreateRenderPass(&context->m_LogicalDevice, vk_sample_count, rp_attachments, num_color_textures, rp_attachment_depth_stencil, has_msaa ? rp_resolve_attachments : 0, &rtOut->m_Handle.m_RenderPassClear);
                if (res != VK_SUCCESS)
                {
                    return res;
                }
            }
            else
            {
                // All color attachments already clear by default; the CLEAR variant is identical
                // to the normal one, so alias it to avoid creating a duplicate render pass.
                rtOut->m_Handle.m_RenderPassClear = rtOut->m_Handle.m_RenderPass;
            }
        }

        // Clearing every attachment also applies to targets with only depth/stencil.
        if (rp_attachment_depth_stencil)
        {
            RenderPassAttachment depth_stencil_clear = *rp_attachment_depth_stencil;
            depth_stencil_clear.m_LoadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
            res = CreateRenderPass(&context->m_LogicalDevice, vk_sample_count, rp_attachments, num_color_textures, &depth_stencil_clear, has_msaa ? rp_resolve_attachments : 0, &rtOut->m_Handle.m_RenderPassClearColorDepth);
            if (res != VK_SUCCESS)
            {
                return res;
            }
        }

        for (uint32_t i = 0; i < num_color_textures; ++i)
        {
            rp_attachments[i].m_LoadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
            rp_attachments[i].m_ImageLayoutInitial = rp_attachments[i].m_ImageLayout;
        }
        res = CreateRenderPass(&context->m_LogicalDevice, vk_sample_count, rp_attachments, num_color_textures,
            rp_attachment_depth_stencil, has_msaa ? rp_resolve_attachments : 0, &rtOut->m_Handle.m_RenderPassLoad);
        if (res != VK_SUCCESS) return res;

        const bool is_cube_map = rtOut->m_Base.m_TextureType == TEXTURE_TYPE_CUBE_MAP;
        if (is_cube_map)
        {
            assert(!has_msaa);
            for (uint32_t face = 0; face < CUBEMAP_FACE_COUNT; ++face)
            {
                uint32_t attachment_index = 0;
                for (uint32_t color = 0; color < num_color_textures; ++color, ++attachment_index)
                {
                    VulkanTexture* texture = GetAssetFromContainer<VulkanTexture>(context->m_BaseContext.m_AssetHandleContainer, color_textures[GetBufferTypeIndex(buffer_types[color])]);
                    res = CreateCubeMapAttachmentView(context->m_LogicalDevice.m_Device, texture, face, VK_IMAGE_ASPECT_COLOR_BIT,
                        &rtOut->m_Handle.m_CubeMapAttachmentViews[face][attachment_index]);
                    if (res != VK_SUCCESS)
                        return res;
                    fb_attachments[attachment_index] = rtOut->m_Handle.m_CubeMapAttachmentViews[face][attachment_index];
                }
                if (depth_stencil_texture)
                {
                    VulkanTexture* texture = GetAssetFromContainer<VulkanTexture>(context->m_BaseContext.m_AssetHandleContainer, depth_stencil_texture);
                    res = CreateCubeMapAttachmentView(context->m_LogicalDevice.m_Device, texture, face,
                        GetDefaultDepthAndStencilAspectFlags(texture->m_Format),
                        &rtOut->m_Handle.m_CubeMapAttachmentViews[face][attachment_index]);
                    if (res != VK_SUCCESS)
                        return res;
                    fb_attachments[attachment_index] = rtOut->m_Handle.m_CubeMapAttachmentViews[face][attachment_index];
                    ++attachment_index;
                }

                VkFramebuffer* framebuffer = face == CUBEMAP_FACE_POSITIVE_X
                    ? &rtOut->m_Handle.m_Framebuffer
                    : &rtOut->m_Handle.m_CubeMapFramebuffers[face - 1];
                res = CreateFramebuffer(context->m_LogicalDevice.m_Device, rtOut->m_Handle.m_RenderPass,
                    fb_width, fb_height, fb_attachments, (uint8_t)fb_attachment_count, framebuffer);
                if (res != VK_SUCCESS)
                    return res;
            }
        }
        else
        {
            res = CreateFramebuffer(context->m_LogicalDevice.m_Device, rtOut->m_Handle.m_RenderPass,
                fb_width, fb_height, fb_attachments, (uint8_t)fb_attachment_count, &rtOut->m_Handle.m_Framebuffer);
            if (res != VK_SUCCESS)
                return res;
        }

        for (int i = 0; i < num_color_textures; ++i)
        {
            const uint32_t slot = GetBufferTypeIndex(buffer_types[i]);
            rtOut->m_Base.m_TextureColor[slot] = color_textures[slot];
            rtOut->m_Base.m_TextureColorResolve[slot] = has_msaa ? color_resolve_textures[slot] : 0;
            rtOut->m_ColorAttachmentBufferTypes[i] = buffer_types[i];
        }

        rtOut->m_Base.m_ColorAttachmentCount = num_color_textures;
        rtOut->m_TextureDepthStencil         = depth_stencil_texture;
        rtOut->m_Extent.width         = fb_width;
        rtOut->m_Extent.height        = fb_height;
        rtOut->m_Destroyed            = 0;

        return VK_SUCCESS;
    }

    static void DestroyRenderTarget(VulkanContext* context, VulkanRenderTarget* renderTarget)
    {
        DestroyResourceDeferred(context, renderTarget);
        renderTarget->m_Handle.m_Framebuffer               = VK_NULL_HANDLE;
        renderTarget->m_Handle.m_RenderPass                = VK_NULL_HANDLE;
        renderTarget->m_Handle.m_RenderPassClear           = VK_NULL_HANDLE;
        renderTarget->m_Handle.m_RenderPassClearColorDepth = VK_NULL_HANDLE;
        renderTarget->m_Handle.m_RenderPassLoad            = VK_NULL_HANDLE;
        renderTarget->m_ResumePass                        = 0;
        memset(renderTarget->m_Handle.m_CubeMapFramebuffers, 0, sizeof(renderTarget->m_Handle.m_CubeMapFramebuffers));
        memset(renderTarget->m_Handle.m_CubeMapAttachmentViews, 0, sizeof(renderTarget->m_Handle.m_CubeMapAttachmentViews));
        renderTarget->m_HasPendingClearColor               = 0;
        renderTarget->m_HasPendingClearDepth               = 0;
    }

    static inline VkImageUsageFlags GetVulkanUsageFromHints(uint8_t hint_bits)
    {
        VkImageUsageFlags vk_flags = 0;

    #define APPEND_IF_SET(usage_hint, vk_enum) \
        if (hint_bits & usage_hint) vk_flags |= vk_enum;

        APPEND_IF_SET(TEXTURE_USAGE_FLAG_SAMPLE,     VK_IMAGE_USAGE_SAMPLED_BIT);
        // SSBO synchronization can split any logical target activation. Back
        // attachments with persistent memory so their STORE/LOAD operations also
        // work on tile GPUs where transient images use memoryless storage.
        APPEND_IF_SET(TEXTURE_USAGE_FLAG_INPUT,      VK_IMAGE_USAGE_INPUT_ATTACHMENT_BIT);
        APPEND_IF_SET(TEXTURE_USAGE_FLAG_COLOR,      VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT);
        APPEND_IF_SET(TEXTURE_USAGE_FLAG_STORAGE,    VK_IMAGE_USAGE_STORAGE_BIT);
    #undef APPEND_IF_SET

        return vk_flags;
    }

    static HRenderTarget VulkanNewRenderTarget(HContext _context, uint32_t buffer_type_flags, const RenderTargetCreationParams params)
    {
        VulkanContext* context = (VulkanContext*)_context;
        VkSampleCountFlags vk_supported_sample_counts = GetSupportedSampleCountFlags(&context->m_PhysicalDevice, buffer_type_flags);
        VulkanRenderTarget* rt = new VulkanRenderTarget(GetNextRenderTargetId());

        memcpy(rt->m_Base.m_ColorTextureParams, params.m_ColorBufferParams, sizeof(TextureParams) * MAX_BUFFER_COLOR_ATTACHMENTS);
        memcpy(rt->m_ColorBufferLoadOps, params.m_ColorBufferLoadOps, sizeof(AttachmentOp) * MAX_BUFFER_COLOR_ATTACHMENTS);
        memcpy(rt->m_ColorBufferStoreOps, params.m_ColorBufferStoreOps, sizeof(AttachmentOp) * MAX_BUFFER_COLOR_ATTACHMENTS);

        rt->m_Base.m_DepthStencilTextureParams = (buffer_type_flags & BUFFER_TYPE_DEPTH_BIT) ?
            params.m_DepthBufferParams :
            params.m_StencilBufferParams;
        rt->m_Base.m_SampleCount = ConformRenderTargetSampleCount(params.m_SampleCount, (uint32_t) vk_supported_sample_counts, "Vulkan");
        rt->m_Base.m_TextureType = params.m_TextureType;
        if (rt->m_Base.m_TextureType == TEXTURE_TYPE_CUBE_MAP)
        {
            rt->m_Base.m_SampleCount = ConformRenderTargetSampleCount(rt->m_Base.m_SampleCount, 1, "Vulkan cubemap");
        }

        const bool has_depth = (buffer_type_flags & BUFFER_TYPE_DEPTH_BIT) != 0;
        const bool has_stencil = (buffer_type_flags & BUFFER_TYPE_STENCIL_BIT) != 0;
        const bool sample_attachment = (has_depth && params.m_DepthTexture) || (has_stencil && params.m_StencilTexture);
        const bool depth_input = has_depth && (params.m_DepthBufferCreationParams.m_UsageHintBits & TEXTURE_USAGE_FLAG_INPUT);
        const bool stencil_input = has_stencil && (params.m_StencilBufferCreationParams.m_UsageHintBits & TEXTURE_USAGE_FLAG_INPUT);
        const bool input_attachment = depth_input || stencil_input;
        const bool read_depth = (has_depth && params.m_DepthTexture) || depth_input;
        const bool read_stencil = (has_stencil && params.m_StencilTexture) || stencil_input;
        if (read_depth && read_stencil)
        {
            dmLogError("Cannot expose both depth and stencil to shaders because Vulkan render targets use one descriptor image view.");
            delete rt;
            return 0;
        }

        // TODO: For sampled MSAA depth, use VkSubpassDescriptionDepthStencilResolve on devices
        // with a supported depth resolve mode and expose the single-sample image to shaders.
        if (rt->m_Base.m_SampleCount > 1 && (sample_attachment || input_attachment))
        {
            dmLogError("Cannot create a shader-readable multisampled Vulkan depth/stencil attachment. Use a render target sample count of 1 to read depth in a shader.");
            delete rt;
            return 0;
        }

        // don't save the data
        for (uint32_t i = 0; i < MAX_BUFFER_COLOR_ATTACHMENTS; ++i)
        {
            ClearTextureParamsData(rt->m_Base.m_ColorTextureParams[i]);
        }
        ClearTextureParamsData(rt->m_Base.m_DepthStencilTextureParams);

        BufferType buffer_types[MAX_BUFFER_COLOR_ATTACHMENTS];
        HTexture texture_color[MAX_BUFFER_COLOR_ATTACHMENTS] = {};
        HTexture texture_color_resolve[MAX_BUFFER_COLOR_ATTACHMENTS] = {};
        HTexture texture_depth_stencil = 0;

        uint8_t color_index = 0;

        uint16_t fb_width  = 0;
        uint16_t fb_height = 0;

        BufferType color_buffer_flags[] = {
            BUFFER_TYPE_COLOR0_BIT,
            BUFFER_TYPE_COLOR1_BIT,
            BUFFER_TYPE_COLOR2_BIT,
            BUFFER_TYPE_COLOR3_BIT,
        };

        for (int i = 0; i < MAX_BUFFER_COLOR_ATTACHMENTS; ++i)
        {
            BufferType buffer_type = color_buffer_flags[i];

            if (buffer_type_flags & buffer_type)
            {
                TextureParams& color_buffer_params = rt->m_Base.m_ColorTextureParams[i];
                fb_width                           = color_buffer_params.m_Width;
                fb_height                          = color_buffer_params.m_Height;
                VkSampleCountFlagBits vk_sample_count = (VkSampleCountFlagBits) rt->m_Base.m_SampleCount;
                const bool has_msaa = vk_sample_count > VK_SAMPLE_COUNT_1_BIT;

                VkFormat vk_color_format;

                // Promote format to RGBA if RGB, since it's not supported
                if (color_buffer_params.m_Format == TEXTURE_FORMAT_RGB)
                {
                    vk_color_format              = VK_FORMAT_R8G8B8A8_UNORM;
                    color_buffer_params.m_Format = TEXTURE_FORMAT_RGBA;
                }
                else
                {
                    vk_color_format = GetVulkanFormatFromTextureFormat(color_buffer_params.m_Format);
                }

                const TextureCreationParams& creation = params.m_ColorBufferCreationParams[i];
                HTexture new_texture_color_handle = NewTexture(_context, creation);
                VulkanTexture* new_texture_color = GetAssetFromContainer<VulkanTexture>(context->m_BaseContext.m_AssetHandleContainer, new_texture_color_handle);

                new_texture_color->m_Base.m_Format = color_buffer_params.m_Format;
                VkImageUsageFlags vk_usage_flags     = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | new_texture_color->m_UsageFlags;
                VkMemoryPropertyFlags vk_memory_type = VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT;

                if (!has_msaa && !IsTextureMemoryless(new_texture_color))
                {
                    new_texture_color->m_Base.m_UsageHintFlags &= ~TEXTURE_USAGE_FLAG_MEMORYLESS;
                    vk_usage_flags |= VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
                }
                if (IsTextureMemoryless(new_texture_color))
                {
                    vk_memory_type |= VK_MEMORY_PROPERTY_LAZILY_ALLOCATED_BIT;
                }

                VkResult res = CreateTexture(
                    context->m_PhysicalDevice.m_Device,
                    context->m_LogicalDevice.m_Device,
                    new_texture_color->m_Base.m_Width, new_texture_color->m_Base.m_Height, 1,
                    rt->m_Base.m_TextureType == TEXTURE_TYPE_CUBE_MAP ? CUBEMAP_FACE_COUNT : 1,
                    new_texture_color->m_Base.m_MipMapCount,
                    vk_sample_count,
                    vk_color_format,
                    VK_IMAGE_TILING_OPTIMAL,
                    vk_usage_flags,
                    vk_memory_type,
                    VK_IMAGE_ASPECT_COLOR_BIT,
                    new_texture_color);
                CHECK_VK_ERROR(res);

                if (!has_msaa)
                {
                    res = TransitionImageLayout(&context->m_LogicalDevice,
                        new_texture_color,
                        VK_IMAGE_ASPECT_COLOR_BIT,
                        VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                        0,
                        GetLayerCount(rt->m_Base.m_TextureType));
                    CHECK_VK_ERROR(res);
                }

                VulkanSetTextureParamsInternal(context, new_texture_color, color_buffer_params.m_MinFilter, color_buffer_params.m_MagFilter, color_buffer_params.m_UWrap, color_buffer_params.m_VWrap, color_buffer_params.m_WWrap, 1.0f);

                texture_color[i] = new_texture_color_handle;
                if (has_msaa)
                {
                    HTexture new_texture_color_resolve_handle = NewTexture(_context, GetResolveTextureCreationParams(creation));
                    VulkanTexture* new_texture_color_resolve = GetAssetFromContainer<VulkanTexture>(context->m_BaseContext.m_AssetHandleContainer, new_texture_color_resolve_handle);

                    new_texture_color_resolve->m_Base.m_Format = color_buffer_params.m_Format;
                    VkImageUsageFlags vk_resolve_usage_flags = new_texture_color_resolve->m_UsageFlags;
                    vk_resolve_usage_flags |= VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
                    vk_resolve_usage_flags &= ~VK_IMAGE_USAGE_TRANSIENT_ATTACHMENT_BIT;

                    VkResult resolve_res = CreateTexture(
                        context->m_PhysicalDevice.m_Device,
                        context->m_LogicalDevice.m_Device,
                        new_texture_color_resolve->m_Base.m_Width, new_texture_color_resolve->m_Base.m_Height, 1, 1, new_texture_color_resolve->m_Base.m_MipMapCount,
                        VK_SAMPLE_COUNT_1_BIT,
                        vk_color_format,
                        VK_IMAGE_TILING_OPTIMAL,
                        vk_resolve_usage_flags,
                        VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT,
                        VK_IMAGE_ASPECT_COLOR_BIT,
                        new_texture_color_resolve);
                    CHECK_VK_ERROR(resolve_res);

                    resolve_res = TransitionImageLayout(&context->m_LogicalDevice,
                        new_texture_color_resolve,
                        VK_IMAGE_ASPECT_COLOR_BIT,
                        VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
                    CHECK_VK_ERROR(resolve_res);

                    VulkanSetTextureParamsInternal(context, new_texture_color_resolve, color_buffer_params.m_MinFilter, color_buffer_params.m_MagFilter, color_buffer_params.m_UWrap, color_buffer_params.m_VWrap, color_buffer_params.m_WWrap, 1.0f);
                    texture_color_resolve[i] = new_texture_color_resolve_handle;
                }
                buffer_types[color_index] = buffer_type;
                color_index++;
            }
        }

        if (has_depth || has_stencil)
        {
            TextureCreationParams depth_stencil_params = has_depth ? params.m_DepthBufferCreationParams : params.m_StencilBufferCreationParams;
            if (sample_attachment)
            {
                depth_stencil_params.m_UsageHintBits |= TEXTURE_USAGE_FLAG_SAMPLE;
            }
            else
            {
                // Ordinary textures default to SAMPLE. Render targets opt in per attachment.
                depth_stencil_params.m_UsageHintBits &= ~TEXTURE_USAGE_FLAG_SAMPLE;
            }
            if (input_attachment)
            {
                depth_stencil_params.m_UsageHintBits |= TEXTURE_USAGE_FLAG_INPUT;
            }

            VkFormat vk_depth_stencil_format = VK_FORMAT_UNDEFINED;
            VkImageTiling vk_depth_tiling    = VK_IMAGE_TILING_OPTIMAL;

            if (color_index == 0)
            {
                fb_width  = depth_stencil_params.m_Width;
                fb_height = depth_stencil_params.m_Height;
            }

            const bool sampled = (depth_stencil_params.m_UsageHintBits & TEXTURE_USAGE_FLAG_SAMPLE) != 0;
            GetDepthStencilAttachmentFormat(context->m_PhysicalDevice.m_Device, buffer_type_flags, sampled, &vk_depth_stencil_format, &vk_depth_tiling);

            texture_depth_stencil                    = NewTexture((HContext) context, depth_stencil_params);
            VulkanTexture* texture_depth_stencil_ptr = GetAssetFromContainer<VulkanTexture>(context->m_BaseContext.m_AssetHandleContainer, texture_depth_stencil);

            texture_depth_stencil_ptr->m_Base.m_Format = (read_stencil || !has_depth) ? TEXTURE_FORMAT_STENCIL : TEXTURE_FORMAT_DEPTH;
            VkResult res = CreateDepthStencilTexture(context,
                vk_depth_stencil_format, vk_depth_tiling,
                fb_width, fb_height, (VkSampleCountFlagBits) rt->m_Base.m_SampleCount,
                texture_depth_stencil_ptr);
            if (res != VK_SUCCESS)
            {
                dmLogError("Failed to create Vulkan render target depth/stencil attachment: %s", VkResultToStr(res));
                DeleteTexture(_context, texture_depth_stencil);
                for (uint32_t i = 0; i < MAX_BUFFER_COLOR_ATTACHMENTS; ++i)
                {
                    if (texture_color[i])
                    {
                        DeleteTexture(_context, texture_color[i]);
                    }
                    if (texture_color_resolve[i])
                    {
                        DeleteTexture(_context, texture_color_resolve[i]);
                    }
                }

                delete rt;
                return 0;
            }

            rt->m_Base.m_TextureDepth = read_depth ? texture_depth_stencil : 0;
            rt->m_Base.m_TextureStencil = read_stencil ? texture_depth_stencil : 0;
        }

        if (color_index > 0 || has_depth || has_stencil)
        {
            VkResult res = CreateRenderTarget(context, texture_color, texture_color_resolve, buffer_types, color_index, texture_depth_stencil, (VkSampleCountFlagBits) rt->m_Base.m_SampleCount, fb_width, fb_height, rt);
            CHECK_VK_ERROR(res);
        }

        // Serialize slot reuse and container growth with the texture worker.
        DM_MUTEX_OPTIONAL_SCOPED_LOCK(context->m_BaseContext.m_AssetHandleContainerMutex);
        return StoreAssetInContainer(context->m_BaseContext.m_AssetHandleContainer, rt, ASSET_TYPE_RENDER_TARGET);
    }

    static void VulkanDeleteRenderTarget(HContext _context, HRenderTarget render_target)
    {
        VulkanContext* context = (VulkanContext*)_context;
        if (context->m_CurrentRenderTarget == render_target)
        {
            // Flush queued clears and finish the pass while its attachments are still available.
            VulkanSetRenderTarget(_context, 0, RenderTargetBindingParams());
        }

        VulkanRenderTarget* rt = GetAssetFromContainer<VulkanRenderTarget>(context->m_BaseContext.m_AssetHandleContainer, render_target);
        RenderTarget* brt      = &rt->m_Base;
        {
            DM_MUTEX_OPTIONAL_SCOPED_LOCK(context->m_BaseContext.m_AssetHandleContainerMutex);
            context->m_BaseContext.m_AssetHandleContainer.Release(render_target);
        }

        // Framebuffers and their face views must be retired before the images they reference.
        DestroyRenderTarget(context, rt);

        for (int i = 0; i < MAX_BUFFER_COLOR_ATTACHMENTS; ++i)
        {
            if (brt->m_TextureColor[i])
            {
                DeleteTexture(_context, brt->m_TextureColor[i]);
            }
            if (brt->m_TextureColorResolve[i])
            {
                DeleteTexture(_context, brt->m_TextureColorResolve[i]);
            }
        }

        if (rt->m_TextureDepthStencil)
        {
            DeleteTexture(_context, rt->m_TextureDepthStencil);
        }

        delete rt;
    }

    static void VulkanSetRenderTarget(HContext _context, HRenderTarget render_target, const RenderTargetBindingParams& params)
    {
        VulkanContext* context = (VulkanContext*) _context;
        HRenderTarget new_rt = render_target != 0x0 ? render_target : context->m_MainRenderTarget;
        VulkanRenderTarget* rt = GetAssetFromContainer<VulkanRenderTarget>(context->m_BaseContext.m_AssetHandleContainer, new_rt);
        if (!rt)
        {
            new_rt = context->m_MainRenderTarget;
            rt = GetAssetFromContainer<VulkanRenderTarget>(context->m_BaseContext.m_AssetHandleContainer, new_rt);
        }

        if (context->m_CurrentRenderTarget == new_rt && rt->m_Base.m_CubeMapFace == params.m_CubeMapFace)
        {
            // Same target: nothing to do. If a pass is already open on it we keep it open;
            // if not, the next Clear/DrawSetup will open it lazily.
            return;
        }

        BeginPendingRenderTargetClear(context);

        // End the currently open render pass (if any) without eagerly beginning the new one.
        // The new pass is opened on demand by VulkanClear / DrawSetup, which both call
        // BeginRenderPass as their first step. Deferring the begin avoids emitting empty
        // begin/end render-pass pairs when scripts rebind targets without issuing any work
        // on every intermediate target (very common in post-process chains).
        if (context->m_RenderTargetBound)
        {
            EndRenderPass(context);
        }

        context->m_CurrentRenderTarget = new_rt;
        context->m_BaseContext.m_BoundRenderTarget = new_rt == context->m_MainRenderTarget ? DM_RENDER_TARGET_BACKBUFFER : new_rt;
        rt->m_ResumePass              = 0;
        rt->m_Base.m_CubeMapFace       = params.m_CubeMapFace;
        context->m_ViewportChanged     = 1;
    }

    static void VulkanSetRenderTargetSize(HContext _context, HRenderTarget render_target, uint32_t width, uint32_t height)
    {
        VulkanContext* context = (VulkanContext*)_context;
        VulkanRenderTarget* rt = GetAssetFromContainer<VulkanRenderTarget>(context->m_BaseContext.m_AssetHandleContainer, render_target);
        RenderTarget* brt      = &rt->m_Base;

        // A draw after resize must start a pass on the replacement framebuffer.
        if (brt->m_IsBound)
        {
            EndRenderPass(context);
            context->m_ViewportChanged = 1;
        }

        // Queue the old framebuffers/views before replacing their attachment images.
        DestroyRenderTarget(context, rt);

        for (uint32_t i = 0; i < MAX_BUFFER_COLOR_ATTACHMENTS; ++i)
        {
            brt->m_ColorTextureParams[i].m_Width = width;
            brt->m_ColorTextureParams[i].m_Height = height;

            if (brt->m_TextureColor[i])
            {
                VulkanTexture* texture_color         = GetAssetFromContainer<VulkanTexture>(context->m_BaseContext.m_AssetHandleContainer, brt->m_TextureColor[i]);
                VkSampleCountFlagBits vk_sample_count = (VkSampleCountFlagBits) brt->m_SampleCount;
                const bool has_msaa = vk_sample_count > VK_SAMPLE_COUNT_1_BIT;
                VkImageUsageFlags vk_usage_flags     = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | texture_color->m_UsageFlags;
                VkMemoryPropertyFlags vk_memory_type = VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT;

                if (rt->m_Base.m_SampleCount == 1 && !IsTextureMemoryless(texture_color))
                {
                    vk_usage_flags |= VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
                }
                if (IsTextureMemoryless(texture_color))
                {
                    vk_memory_type |= VK_MEMORY_PROPERTY_LAZILY_ALLOCATED_BIT;
                }

                texture_color->m_ImageLayout[0] = VK_IMAGE_LAYOUT_PREINITIALIZED;

                DestroyResourceDeferred(context, texture_color);
                VkResult res = CreateTexture(
                    context->m_PhysicalDevice.m_Device,
                    context->m_LogicalDevice.m_Device,
                    width, height, 1,
                    brt->m_TextureType == TEXTURE_TYPE_CUBE_MAP ? CUBEMAP_FACE_COUNT : 1,
                    texture_color->m_Base.m_MipMapCount, vk_sample_count,
                    texture_color->m_Format,
                    VK_IMAGE_TILING_OPTIMAL,
                    vk_usage_flags,
                    vk_memory_type,
                    VK_IMAGE_ASPECT_COLOR_BIT,
                    texture_color);
                CHECK_VK_ERROR(res);

                texture_color->m_Base.m_Width  = width;
                texture_color->m_Base.m_Height = height;

                if (!has_msaa)
                {
                    res = TransitionImageLayout(&context->m_LogicalDevice,
                        texture_color,
                        VK_IMAGE_ASPECT_COLOR_BIT,
                        VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                        0,
                        GetLayerCount(brt->m_TextureType));
                    CHECK_VK_ERROR(res);
                }
            }

            if (brt->m_TextureColorResolve[i])
            {
                VulkanTexture* texture_color_resolve = GetAssetFromContainer<VulkanTexture>(context->m_BaseContext.m_AssetHandleContainer, brt->m_TextureColorResolve[i]);
                VkImageUsageFlags vk_resolve_usage_flags = texture_color_resolve->m_UsageFlags;
                vk_resolve_usage_flags |= VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
                vk_resolve_usage_flags &= ~VK_IMAGE_USAGE_TRANSIENT_ATTACHMENT_BIT;

                texture_color_resolve->m_ImageLayout[0] = VK_IMAGE_LAYOUT_PREINITIALIZED;

                DestroyResourceDeferred(context, texture_color_resolve);
                VkResult res = CreateTexture(
                    context->m_PhysicalDevice.m_Device,
                    context->m_LogicalDevice.m_Device,
                    width, height, 1,
                    1, texture_color_resolve->m_Base.m_MipMapCount, VK_SAMPLE_COUNT_1_BIT,
                    texture_color_resolve->m_Format,
                    VK_IMAGE_TILING_OPTIMAL,
                    vk_resolve_usage_flags,
                    VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT,
                    VK_IMAGE_ASPECT_COLOR_BIT,
                    texture_color_resolve);
                CHECK_VK_ERROR(res);

                res = TransitionImageLayout(&context->m_LogicalDevice,
                    texture_color_resolve,
                    VK_IMAGE_ASPECT_COLOR_BIT,
                    VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
                CHECK_VK_ERROR(res);

                texture_color_resolve->m_Base.m_Width  = width;
                texture_color_resolve->m_Base.m_Height = height;
            }
        }

        if (rt->m_TextureDepthStencil)
        {
            brt->m_DepthStencilTextureParams.m_Width = width;
            brt->m_DepthStencilTextureParams.m_Height = height;

            VulkanTexture* depth_stencil_texture = GetAssetFromContainer<VulkanTexture>(context->m_BaseContext.m_AssetHandleContainer, rt->m_TextureDepthStencil);
            DestroyResourceDeferred(context, depth_stencil_texture);

            // Check tiling support for this format
            VkImageTiling vk_image_tiling;
            VkFormat vk_depth_stencil_format;
            const bool sampled = (depth_stencil_texture->m_UsageFlags & VK_IMAGE_USAGE_SAMPLED_BIT) != 0;
            GetDepthFormatAndTiling(context->m_PhysicalDevice.m_Device, &depth_stencil_texture->m_Format, 1,
                                    &vk_depth_stencil_format, &vk_image_tiling, sampled);

            VkResult res = CreateDepthStencilTexture(context,
                vk_depth_stencil_format, vk_image_tiling,
                width, height, (VkSampleCountFlagBits) brt->m_SampleCount,
                depth_stencil_texture);
            CHECK_VK_ERROR(res);

            depth_stencil_texture->m_Base.m_Width  = width;
            depth_stencil_texture->m_Base.m_Height = height;
        }

        VkResult res = CreateRenderTarget(context,
            brt->m_TextureColor,
            brt->m_TextureColorResolve,
            rt->m_ColorAttachmentBufferTypes,
            brt->m_ColorAttachmentCount,
            rt->m_TextureDepthStencil,
            (VkSampleCountFlagBits) brt->m_SampleCount,
            width, height,
            rt);
        CHECK_VK_ERROR(res);
    }

    static VulkanTexture* VulkanNewTextureInternal(const TextureCreationParams& params)
    {
        VulkanTexture* tex = new VulkanTexture;
        InitializeVulkanTexture(tex);

    #ifdef __MACH__
        if (params.m_UsageHintBits & dmGraphics::TEXTURE_USAGE_FLAG_INPUT &&
            params.m_UsageHintBits & dmGraphics::TEXTURE_USAGE_FLAG_MEMORYLESS)
        {
            dmLogWarning("Using both usage hints 'TEXTURE_USAGE_FLAG_INPUT' and 'TEXTURE_USAGE_FLAG_MEMORYLESS' when creating a texture on MoltenVK is not supported. The texture will not be created as memoryless.");
        }
    #endif

        tex->m_Base.m_Type           = params.m_Type;
        tex->m_Base.m_Width          = params.m_Width;
        tex->m_Base.m_Height         = params.m_Height;
        tex->m_Base.m_Depth          = dmMath::Max(1u, (uint32_t)params.m_Depth);
        tex->m_LayerCount            = dmMath::Max((uint8_t)1, params.m_LayerCount);
        tex->m_Base.m_MipMapCount    = params.m_MipMapCount;
        tex->m_UsageFlags            = GetVulkanUsageFromHints(params.m_UsageHintBits);
        tex->m_Base.m_UsageHintFlags = params.m_UsageHintBits;
        tex->m_Base.m_PageCount      = params.m_LayerCount;
        tex->m_Base.m_NumTextureIds  = 1;
        dmAtomicStore32(&tex->m_Base.m_DataState, 0);
        tex->m_PendingUpload  = INVALID_OPAQUE_HANDLE;
        tex->m_Base.m_ResourceSize = 0;

        for (int i = 0; i < DM_ARRAY_SIZE(tex->m_ImageLayout); ++i)
        {
            tex->m_ImageLayout[i] = VK_IMAGE_LAYOUT_UNDEFINED;
        }

        if (params.m_OriginalWidth == 0)
        {
            tex->m_Base.m_OriginalWidth  = params.m_Width;
            tex->m_Base.m_OriginalHeight = params.m_Height;
            tex->m_Base.m_OriginalDepth  = params.m_Depth;
        }
        else
        {
            tex->m_Base.m_OriginalWidth  = params.m_OriginalWidth;
            tex->m_Base.m_OriginalHeight = params.m_OriginalHeight;
            tex->m_Base.m_OriginalDepth  = params.m_OriginalDepth;
        }
        return tex;
    }

    static HTexture VulkanNewTexture(HContext _context, const TextureCreationParams& params)
    {
        VulkanContext* context = (VulkanContext*) _context;
        VulkanTexture* texture = VulkanNewTextureInternal(params);
        DM_MUTEX_SCOPED_LOCK(context->m_BaseContext.m_AssetHandleContainerMutex);
        return StoreAssetInContainer(context->m_BaseContext.m_AssetHandleContainer, texture, ASSET_TYPE_TEXTURE);
    }

    // Called with the asset mutex held. Keep both the handle and the CPU object
    // valid until the last worker and its completion callback have finished.
    static void VulkanDeleteTextureInternal(VulkanContext* context, HTexture handle, VulkanTexture* texture)
    {
        if (texture && texture->m_AsyncUploadCount)
        {
            texture->m_DeleteRequested = 1;
            return;
        }

        DestroyResourceDeferred(context, texture);
        context->m_BaseContext.m_AssetHandleContainer.Release(handle);
        delete texture;
    }

    static void VulkanDeleteTexture(HContext _context, HTexture texture)
    {
        VulkanContext* context = (VulkanContext*)_context;
        DM_MUTEX_SCOPED_LOCK(context->m_BaseContext.m_AssetHandleContainerMutex);
        VulkanDeleteTextureInternal(context, texture, GetAssetFromContainer<VulkanTexture>(context->m_BaseContext.m_AssetHandleContainer, texture));
    }

    static bool UseTextureStagingBuffer(VkFormat format)
    {
#if defined(__MACH__)
        // MoltenVK's host-image upload accepts native swizzled PVRTC data.
        return format != VK_FORMAT_PVRTC1_2BPP_UNORM_BLOCK_IMG && format != VK_FORMAT_PVRTC1_4BPP_UNORM_BLOCK_IMG;
#else
        return true;
#endif
    }

    // A full array upload defines the storage. A sub-update uses the same
    // count for its source data but never changes the allocated layer count.
    static uint8_t GetTextureUploadLayerCount(const VulkanTexture* texture, const TextureParams& params)
    {
        if (texture->m_Base.m_Type == TEXTURE_TYPE_2D_ARRAY && params.m_LayerCount)
        {
            return params.m_LayerCount;
        }

        return dmMath::Max(texture->m_LayerCount, params.m_LayerCount);
    }

    static void CopyToTextureFromHost(VulkanContext* context, VkCommandPool command_pool, VulkanTexture* texture,
        const TextureParams& params, uint32_t size, const void* data)
    {
        LogicalDevice* device = &context->m_LogicalDevice;
        // Async callers must keep the texture out of rendering until upload completion.
        VkImageLayout copy_layout = VK_IMAGE_LAYOUT_GENERAL;
        VkResult res;
        if (device->m_TransitionImageLayout && texture->m_ImageLayout[params.m_MipMap] == VK_IMAGE_LAYOUT_UNDEFINED)
        {
            // This mip has not been used by the GPU. A host transition and copy are
            // made visible to rendering by the subsequent queue submission.
            VkHostImageLayoutTransitionInfoEXT transition = {};
            transition.sType = VK_STRUCTURE_TYPE_HOST_IMAGE_LAYOUT_TRANSITION_INFO_EXT;
            transition.image = texture->m_Handle.m_Image;
            transition.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
            transition.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
            transition.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
            transition.subresourceRange.baseMipLevel = params.m_MipMap;
            transition.subresourceRange.levelCount = 1;
            transition.subresourceRange.layerCount = texture->m_LayerCount;
            res = device->m_TransitionImageLayout(device->m_Device, 1, &transition);
            CHECK_VK_ERROR(res);
            if (res != VK_SUCCESS)
            {
                return;
            }
            copy_layout = transition.newLayout;
            texture->m_ImageLayout[params.m_MipMap] = copy_layout;
        }
        else
        {
            // Complete previous GPU reads before the synchronous host copy.
            res = TransitionImageLayout(device, texture, VK_IMAGE_ASPECT_COLOR_BIT, copy_layout,
                params.m_MipMap, texture->m_LayerCount, command_pool);
            CHECK_VK_ERROR(res);
            if (res != VK_SUCCESS)
            {
                return;
            }
        }

        uint32_t layer_count = GetTextureUploadLayerCount(texture, params);
        uint32_t slice_size = size / layer_count;
        uint8_t* zero_data = data ? 0 : new uint8_t[slice_size * layer_count]();
        VkMemoryToImageCopyEXT* regions = new VkMemoryToImageCopyEXT[layer_count];
        for (uint32_t layer = 0; layer < layer_count; ++layer)
        {
            VkMemoryToImageCopyEXT& region = regions[layer];
            memset(&region, 0, sizeof(region));
            region.sType = VK_STRUCTURE_TYPE_MEMORY_TO_IMAGE_COPY_EXT;
            // Small PVRTC mips retain a minimum payload size per layer. Separate
            // regions preserve that stride instead of Vulkan's tightly packed one.
            region.pHostPointer = (const uint8_t*) (data ? data : zero_data) + layer * slice_size;
            region.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
            region.imageSubresource.mipLevel = params.m_MipMap;
            region.imageSubresource.baseArrayLayer = params.m_Slice + layer;
            region.imageSubresource.layerCount = 1;
            region.imageOffset.x = params.m_X;
            region.imageOffset.y = params.m_Y;
            region.imageOffset.z = params.m_Z;
            region.imageExtent.width = params.m_Width;
            region.imageExtent.height = params.m_Height;
            region.imageExtent.depth = dmMath::Max(1U, (uint32_t)params.m_Depth);
        }
        VkCopyMemoryToImageInfoEXT copy = {};
        copy.sType = VK_STRUCTURE_TYPE_COPY_MEMORY_TO_IMAGE_INFO_EXT;
        copy.dstImage = texture->m_Handle.m_Image;
        copy.dstImageLayout = copy_layout;
        copy.regionCount = layer_count;
        copy.pRegions = regions;
        res = device->m_CopyMemoryToImage(device->m_Device, &copy);
        CHECK_VK_ERROR(res);
        delete[] regions;
        delete[] zero_data;

        if (copy_layout != VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL)
        {
            res = TransitionImageLayout(device, texture, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                params.m_MipMap, texture->m_LayerCount, command_pool);
            CHECK_VK_ERROR(res);
        }
    }

    static void CopyToTextureLayersWithStagingBuffer(VkCommandBuffer cmd_buffer, VkBufferImageCopy* copy_regions, DeviceBufferAllocation* stage_buffer, VulkanTexture* texture, const TextureParams& params, uint32_t layer_count, uint32_t slice_size)
    {
        for (int i = 0; i < layer_count; ++i)
        {
            VkBufferImageCopy& vk_copy_region = copy_regions[i];
            vk_copy_region.bufferOffset                    = i * slice_size;
            vk_copy_region.bufferRowLength                 = 0;
            vk_copy_region.bufferImageHeight               = 0;
            vk_copy_region.imageOffset.x                   = params.m_X;
            vk_copy_region.imageOffset.y                   = params.m_Y;
            vk_copy_region.imageOffset.z                   = params.m_Z;
            vk_copy_region.imageExtent.width               = params.m_Width;
            vk_copy_region.imageExtent.height              = params.m_Height;
            vk_copy_region.imageExtent.depth               = dmMath::Max((uint32_t) 1, (uint32_t) params.m_Depth);
            vk_copy_region.imageSubresource.aspectMask     = VK_IMAGE_ASPECT_COLOR_BIT;
            vk_copy_region.imageSubresource.mipLevel       = params.m_MipMap;
            vk_copy_region.imageSubresource.baseArrayLayer = params.m_Slice + i;
            vk_copy_region.imageSubresource.layerCount     = 1;
        }

        vkCmdCopyBufferToImage(cmd_buffer, stage_buffer->m_Handle.m_Buffer,
            texture->m_Handle.m_Image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
            layer_count, copy_regions);
    }

    static void CopyToTextureWithStagingBuffer(VulkanContext* context, VkCommandBuffer cmd_buffer, DeviceBufferAllocation* stage_buffer, VulkanTexture* texture, const TextureParams& params, uint32_t tex_data_size, const void* tex_data_ptr)
    {
        VkResult res = WriteToDeviceBuffer(context->m_LogicalDevice.m_Device, tex_data_size, 0, tex_data_ptr, stage_buffer);
        CHECK_VK_ERROR(res);

        uint32_t layer_count = GetTextureUploadLayerCount(texture, params);
        uint32_t slice_size = tex_data_size / layer_count;

        // NOTE: We should check max layer count in the device properties!
        VkBufferImageCopy* vk_copy_regions = new VkBufferImageCopy[layer_count];

        // The worker waits on its upload fence before releasing the staging allocation.
        CopyToTextureLayersWithStagingBuffer(cmd_buffer, vk_copy_regions, stage_buffer, texture, params, layer_count, slice_size);

        delete[] vk_copy_regions;
    }

    static inline HOpaqueHandle DestroyFenceResourcesDeferred(VulkanContext* context, FenceResourcesToDestroy* fence_resources)
    {
        if (context->m_FenceResourcesToDestroy.Full())
        {
            context->m_FenceResourcesToDestroy.Allocate(8);
        }
        return context->m_FenceResourcesToDestroy.Put(fence_resources);
    }

    static TextureUploadBlock* AcquireTextureUpload(VulkanContext* context, uint32_t size)
    {
        const uint32_t minimum_block_size = 4 * 1024;
        TextureUploadPool* pool = &context->m_TextureUploadPool;
        TextureUploadBlock* block = 0;

        // A block belongs to one upload until its fence retires. Among idle blocks,
        // prefer the smallest fit so larger cached blocks remain available for bursts.
        for (uint32_t i = 0; i < pool->m_Blocks.Size(); ++i)
        {
            TextureUploadBlock* candidate = pool->m_Blocks[i];
            if (!candidate->m_InUse && candidate->m_Allocation.m_Capacity >= size &&
                (!block || candidate->m_Allocation.m_Capacity < block->m_Allocation.m_Capacity))
            {
                block = candidate;
            }
        }
        if (block)
        {
            pool->m_IdleBytes -= block->m_Allocation.m_AllocationSize;
        }
        else
        {
            uint32_t capacity = dmMath::Max(size, minimum_block_size);
            ReserveTextureUploadIdleSpace(context, capacity, 0);
            block = new TextureUploadBlock();
            VkResult result = CreateUploadStagingBuffer(context, capacity, &block->m_Allocation);
            CHECK_VK_ERROR(result);
            result = block->m_Allocation.MapMemory(context->m_LogicalDevice.m_Device);
            CHECK_VK_ERROR(result);
            if (pool->m_Blocks.Full())
            {
                pool->m_Blocks.OffsetCapacity(4);
            }
            pool->m_Blocks.Push(block);
        }
        block->m_InUse = true;
        return block;
    }

    static void CopyToTexture(VulkanContext* context, const TextureParams& params,
        bool use_stage_buffer, uint32_t tex_data_size, void* tex_data_ptr, VulkanTexture* texture_out)
    {
        DM_PROFILE(__FUNCTION__);

        if (!use_stage_buffer)
        {
            CopyToTextureFromHost(context, context->m_LogicalDevice.m_CommandPool, texture_out, params, tex_data_size, tex_data_ptr);
            return;
        }

        VkDevice vk_device = context->m_LogicalDevice.m_Device;
        uint32_t layer_count = GetTextureUploadLayerCount(texture_out, params);
        assert(layer_count > 0);

        uint32_t slice_size = tex_data_size / layer_count;

    #ifdef __MACH__
        // macOS quirk: stage buffer offsets for layered compressed data must be 8-byte aligned.
        // For small compressed mips (< 8 bytes per slice), skip upload to avoid validation errors.
        if (slice_size < 8 && layer_count > 1 && IsTextureFormatCompressed(params.m_Format))
        {
            return;
        }
    #endif

        // Always allocate a temporary command buffer for the copy, even during a frame
        VkCommandBuffer vk_command_buffer = BeginSingleTimeCommands(
            context->m_LogicalDevice.m_Device,
            context->m_LogicalDevice.m_CommandPool);

        // Only retain uploads that fit the idle budget. Larger uploads keep their
        // existing transient allocation and retire with the submission fence.
        DeviceBufferAllocation stage_buffer;
        TextureUploadBlock* upload_block = 0;
        DeviceBufferAllocation* upload_buffer = &stage_buffer;
        VkResult res;
        if (tex_data_size <= TEXTURE_UPLOAD_IDLE_BUDGET)
        {
            upload_block = AcquireTextureUpload(context, tex_data_size);
            upload_buffer = &upload_block->m_Allocation;
            if (tex_data_ptr)
            {
                memcpy(upload_buffer->m_MappedDataPtr, tex_data_ptr, tex_data_size);
            }
            else
            {
                memset(upload_buffer->m_MappedDataPtr, 0, tex_data_size);
            }
        }
        else
        {
            res = CreateUploadStagingBuffer(context, tex_data_size, &stage_buffer);
            CHECK_VK_ERROR(res);
            res = WriteToDeviceBuffer(vk_device, tex_data_size, 0, tex_data_ptr, &stage_buffer);
            CHECK_VK_ERROR(res);
        }

        const VkImageLayout previous_layout = texture_out->m_ImageLayout[params.m_MipMap];
        TransitionImageLayoutWithCmdBuffer(
            &context->m_LogicalDevice,
            vk_command_buffer,
            texture_out,
            VK_IMAGE_ASPECT_COLOR_BIT,
            VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
            params.m_MipMap,
            texture_out->m_LayerCount);

        // One copy region per image layer.
        dmArray<VkBufferImageCopy> copy_regions;
        copy_regions.SetCapacity(layer_count);
        copy_regions.SetSize(layer_count);

        CopyToTextureLayersWithStagingBuffer(
            vk_command_buffer,
            copy_regions.Begin(),
            upload_buffer,
            texture_out,
            params,
            layer_count,
            slice_size);

        TransitionImageLayoutWithCmdBuffer(
            &context->m_LogicalDevice,
            vk_command_buffer,
            texture_out,
            VK_IMAGE_ASPECT_COLOR_BIT,
            VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
            params.m_MipMap,
            texture_out->m_LayerCount);

        VkFence submit_fence;
        res = SubmitCommandBuffer(
            &context->m_LogicalDevice,
            vk_command_buffer,
            &submit_fence);
        if (res != VK_SUCCESS)
        {
            texture_out->m_ImageLayout[params.m_MipMap] = previous_layout;
            vkFreeCommandBuffers(vk_device, context->m_LogicalDevice.m_CommandPool, 1, &vk_command_buffer);
            ReleaseTextureUpload(context, upload_block);
            DestroyDeviceBufferAllocation(vk_device, &stage_buffer);
            dmLogError("Failed to submit Vulkan texture upload: %s", VkResultToStr(res));
            return;
        }

        TouchResource(context, texture_out);

        FenceResourcesToDestroy* pending_upload = new FenceResourcesToDestroy();
        pending_upload->m_Fence = submit_fence;
        pending_upload->m_ResourcesCount = 0;
        // Pooled buffers return to the pool when the fence completes; only transient
        // buffers need a deletion entry. The command buffer is always deleted.
        pending_upload->m_TextureUploadBlock = upload_block;
        if (!upload_block)
        {
            ResourceToDestroy& buffer_resource = pending_upload->m_Resources[pending_upload->m_ResourcesCount++];
            buffer_resource.m_ResourceType = RESOURCE_TYPE_DEVICE_BUFFER;
            buffer_resource.m_DeviceBuffer = stage_buffer.m_Handle;
        }
        ResourceToDestroy& command_resource = pending_upload->m_Resources[pending_upload->m_ResourcesCount++];
        command_resource.m_ResourceType = RESOURCE_TYPE_COMMAND_BUFFER;
        command_resource.m_CommandBuffer.m_CommandBuffer = vk_command_buffer;
        command_resource.m_CommandBuffer.m_CommandPool = context->m_LogicalDevice.m_CommandPool;

        texture_out->m_PendingUpload = DestroyFenceResourcesDeferred(context, pending_upload);
    }

    // RGB uploads are repacked before the copy. Compare the format of the resulting image.
    static VkFormat GetTextureUploadFormat(TextureFormat format)
    {
        return format == TEXTURE_FORMAT_RGB ? VK_FORMAT_R8G8B8A8_UNORM : GetVulkanFormatFromTextureFormat(format);
    }

    static bool CanUploadTexture(const VulkanTexture* texture, const TextureParams& params)
    {
        const VkFormat format = GetTextureUploadFormat(params.m_Format);
        if (format == VK_FORMAT_UNDEFINED)
        {
            return false;
        }
        if (!params.m_SubUpdate && params.m_MipMap == 0)
        {
            return true;
        }
        if (texture->m_Destroyed || texture->m_Handle.m_Image == VK_NULL_HANDLE)
        {
            // A full mip may be the first upload to a texture created with a mip chain.
            return !params.m_SubUpdate && params.m_MipMap < texture->m_Base.m_MipMapCount;
        }
        return texture->m_Format == format && params.m_MipMap < texture->m_Handle.m_MipMapCount;
    }

    static bool VulkanIsTextureUploadValid(HContext _context, HTexture texture, const TextureParams& params)
    {
        VulkanContext* context = (VulkanContext*)_context;
        DM_MUTEX_OPTIONAL_SCOPED_LOCK(context->m_BaseContext.m_AssetHandleContainerMutex);
        const VulkanTexture* tex = GetAssetFromContainer<VulkanTexture>(context->m_BaseContext.m_AssetHandleContainer, texture);
        return CanUploadTexture(tex, params);
    }

    static void UpdateTextureUploadFormat(VulkanTexture* texture, const TextureParams& params)
    {
        // The first upload establishes the logical format. Only a full base
        // upload can change it, even when RGB and RGBA reuse the same image.
        if (!params.m_SubUpdate && (params.m_MipMap == 0 || texture->m_Destroyed || texture->m_Handle.m_Image == VK_NULL_HANDLE))
        {
            texture->m_Base.m_Format = params.m_Format;
        }
    }

    static void VulkanSetTextureInternal(VulkanContext* context, VulkanTexture* texture, const TextureParams& params)
    {
        assert(params.m_Width  <= context->m_PhysicalDevice.m_Properties.limits.maxImageDimension2D);
        assert(params.m_Height <= context->m_PhysicalDevice.m_Properties.limits.maxImageDimension2D);

        if (!CanUploadTexture(texture, params))
        {
            dmLogError("Cannot upload %s to Vulkan texture mip %u.", GetTextureFormatLiteral(params.m_Format), params.m_MipMap);
            return;
        }

        TextureFormat format_orig       = params.m_Format;
        uint16_t params_depth           = dmMath::Max((uint16_t) 1, params.m_Depth);
        uint8_t tex_layer_count         = GetTextureUploadLayerCount(texture, params);
        uint16_t tex_depth              = dmMath::Max(texture->m_Base.m_Depth, params_depth);
        void*  tex_data_ptr             = (void*)params.m_Data;
        VkFormat vk_format              = GetTextureUploadFormat(params.m_Format);

        // For future reference, we could validate ASTC buffer sizes by using these calculations:
        // https://registry.khronos.org/webgl/extensions/WEBGL_compressed_texture_astc/

        LogicalDevice& logical_device       = context->m_LogicalDevice;
        VkPhysicalDevice vk_physical_device = context->m_PhysicalDevice.m_Device;

        // Note: There's no RGB support in Vulkan. We have to expand this to four channels
        // TODO: Can we use R11G11B10 somehow?
        uint8_t* temp_data = 0;
        if (format_orig == TEXTURE_FORMAT_RGB)
        {
            uint32_t data_pixel_count = params.m_Width * params.m_Height * tex_layer_count;
            temp_data                 = new uint8_t[data_pixel_count * 4]; // RGBA => 4 bytes per pixel

            RepackRGBToRGBA(data_pixel_count, (uint8_t*) tex_data_ptr, temp_data);
            tex_data_ptr = temp_data;
        }

        UpdateTextureUploadFormat(texture, params);
        texture->m_Base.m_MipMapCount = dmMath::Max(texture->m_Base.m_MipMapCount, (uint8_t)(params.m_MipMap + 1));

        VulkanSetTextureParamsInternal(context, texture, params.m_MinFilter, params.m_MagFilter, params.m_UWrap, params.m_VWrap, params.m_WWrap, 1.0f);

        if (!params.m_SubUpdate && params.m_MipMap == 0)
        {
            if (texture->m_Format != vk_format ||
                texture->m_LayerCount != tex_layer_count ||
                texture->m_Base.m_Width != params.m_Width ||
                texture->m_Base.m_Height != params.m_Height ||
                (IsTextureType3D(texture->m_Base.m_Type) && (texture->m_Base.m_Depth != params_depth)))
            {
                DestroyResourceDeferred(context, texture);
                texture->m_Format = vk_format;
                texture->m_Base.m_Width  = params.m_Width;
                texture->m_Base.m_Height = params.m_Height;
                texture->m_Base.m_Depth  = params_depth;

                // Note:
                // If the texture has requested mipmaps and we need to recreate the texture, make sure to allocate enough mipmaps.
                // For vulkan this means that we can't cap a texture to a specific mipmap count since the engine expects
                // that setting texture data works like the OpenGL backend where we set the mipmap count to zero and then
                // update the mipmap count based on the params. If we recreate the texture when that is detected (i.e we have too few mipmaps in the texture)
                // we will lose all the data that was previously uploaded. We could copy that data, but for now this is the easiest way of dealing with this..

                if (texture->m_Base.m_MipMapCount > 1)
                {
                    texture->m_Base.m_MipMapCount = (uint8_t) GetMipmapCount(dmMath::Max(texture->m_Base.m_Width, texture->m_Base.m_Height));
                }
            }
        }

        bool use_stage_buffer = UseTextureStagingBuffer(vk_format);
        bool memoryless = IsTextureMemoryless(texture);

        // If texture hasn't been used yet or if it has been changed
        if (texture->m_Destroyed || texture->m_Handle.m_Image == VK_NULL_HANDLE)
        {
            assert(!params.m_SubUpdate);
            VkImageTiling vk_image_tiling           = VK_IMAGE_TILING_OPTIMAL;
            VkImageUsageFlags vk_usage_flags        = VK_IMAGE_USAGE_TRANSFER_DST_BIT;
            VkFormatFeatureFlags vk_format_features = VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT;
            VkMemoryPropertyFlags vk_memory_type    = VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT;

            if (!use_stage_buffer)
            {
                vk_usage_flags = VK_IMAGE_USAGE_HOST_TRANSFER_BIT_EXT;
                vk_memory_type = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
            }

            vk_usage_flags |= texture->m_UsageFlags;
            if (!IsTextureFormatCompressed(params.m_Format) && !IsTextureMemoryless(texture))
            {
                vk_usage_flags |= VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
            }

            if (memoryless)
            {
                vk_memory_type |= VK_MEMORY_PROPERTY_LAZILY_ALLOCATED_BIT;
            }

            // Check this format for optimal layout support
            if (GetSupportedTilingFormat(vk_physical_device, &vk_format, 1, vk_image_tiling, vk_format_features) == VK_FORMAT_UNDEFINED)
            {
                // Linear doesn't support mipmapping (for MoltenVK only?)
                vk_image_tiling        = VK_IMAGE_TILING_LINEAR;
                texture->m_Base.m_MipMapCount = 1;
            }

            VkResult res = CreateTexture(
                vk_physical_device,
                logical_device.m_Device,
                texture->m_Base.m_Width,
                texture->m_Base.m_Height,
                tex_depth,
                tex_layer_count,
                texture->m_Base.m_MipMapCount,
                VK_SAMPLE_COUNT_1_BIT,
                vk_format,
                vk_image_tiling,
                vk_usage_flags,
                vk_memory_type,
                VK_IMAGE_ASPECT_COLOR_BIT,
                texture);
            CHECK_VK_ERROR(res);
        }

        if (!memoryless)
        {
            // RGB is expanded to RGBA above, so size against RGBA. A sub-update's source only holds
            // the requested extent, so it must be sized against the update depth, not the texture's.
            TextureFormat tex_format = (format_orig == TEXTURE_FORMAT_RGB) ? TEXTURE_FORMAT_RGBA : params.m_Format;
            uint16_t upload_depth    = params.m_SubUpdate ? params_depth : tex_depth;
            uint32_t tex_data_size   = GetTextureFormatDataSize(tex_format, params.m_Width, params.m_Height) * upload_depth * tex_layer_count;

            CopyToTexture(context, params, use_stage_buffer, tex_data_size, tex_data_ptr, texture);
        }

        delete[] temp_data;
    }

    static void DestroyBufferUploadPool(VkDevice device, BufferUploadPool* pool)
    {
        for (uint32_t i = 0; i < pool->m_Blocks.Size(); ++i)
        {
            DeviceBufferAllocation* allocation = &pool->m_Blocks[i].m_Allocation;
            DestroyDeviceBufferAllocation(device, allocation);
        }
        pool->m_Blocks.SetSize(0);
    }

    void VulkanDestroyResources(HContext _context)
    {
        VulkanContext* context = (VulkanContext*)_context;
        VkDevice vk_device = context->m_LogicalDevice.m_Device;

        if (vk_device == VK_NULL_HANDLE)
        {
            DestroyPhysicalDevice(&context->m_PhysicalDevice);
            return;
        }

        context->m_PipelineCache.Iterate(DestroyPipelineCacheCb, context);
        if (context->m_VkPipelineCache != VK_NULL_HANDLE)
        {
            vkDestroyPipelineCache(vk_device, context->m_VkPipelineCache, 0);
            context->m_VkPipelineCache = VK_NULL_HANDLE;
        }

        // Framebuffers must be released before their attachment image views.
        DestroyMainFrameBuffers(context);
        vkDestroyRenderPass(vk_device, context->m_MainRenderPass, 0);
        vkDestroyRenderPass(vk_device, context->m_MainRenderPassLoad, 0);

        DestroyTexture(vk_device, &context->m_MainTextureDepthStencil.m_Handle);
        DestroyDeviceBufferAllocation(vk_device, &context->m_MainTextureDepthStencil.m_DeviceBuffer.m_Allocation);
        VulkanTexture* default_textures[] = {
            context->m_DefaultTexture2D,
            context->m_DefaultTexture2DArray,
            context->m_DefaultTextureCubeMap,
            context->m_DefaultTexture2D32UI,
            context->m_DefaultStorageImage2D,
        };
        for (uint32_t i = 0; i < DM_ARRAY_SIZE(default_textures); ++i)
        {
            VulkanTexture* texture = default_textures[i];
            if (texture)
            {
                DestroyTexture(vk_device, &texture->m_Handle);
                DestroyDeviceBufferAllocation(vk_device, &texture->m_DeviceBuffer.m_Allocation);
                delete texture;
            }
        }

        if (context->m_MainCommandBuffers[0] != VK_NULL_HANDLE)
        {
            vkFreeCommandBuffers(vk_device, context->m_LogicalDevice.m_CommandPool, DM_ARRAY_SIZE(context->m_MainCommandBuffers), context->m_MainCommandBuffers);
        }

        for (uint8_t i=0; i < context->m_TextureSamplers.Size(); i++)
        {
            DestroyTextureSampler(vk_device, &context->m_TextureSamplers[i]);
        }

        for (uint8_t i = 0; i < DM_ARRAY_SIZE(context->m_MainScratchBuffers); i++)
        {
            DestroyDeviceBufferAllocation(vk_device, &context->m_MainScratchBuffers[i].m_DeviceBuffer.m_Allocation);
            DestroyBufferUploadPool(vk_device, &context->m_BufferUploadPools[i]);
        }

        DestroyBufferUploadPool(vk_device, &context->m_SynchronousBufferUploadPool);
        for (uint32_t i = 0; i < context->m_PendingBufferUploads.Size(); ++i)
        {
            DeviceBuffer* buffer = context->m_PendingBufferUploads[i].m_Buffer;
            buffer->m_HasPendingUpload = 0;
            buffer->m_PendingFullUpload = 0;
        }
        context->m_PendingBufferUploads.SetSize(0);
        context->m_PendingBufferUploadBytes = 0;
        DestroyBufferUploadPool(vk_device, &context->m_PendingBufferUploadPool);

        for (uint8_t i = 0; i < DM_ARRAY_SIZE(context->m_MainDescriptorAllocators); i++)
        {
            DestroyDescriptorAllocator(vk_device, &context->m_MainDescriptorAllocators[i]);
        }

        FlushFenceResourcesToDestroy(context);
        for (uint8_t i = 0; i < DM_ARRAY_SIZE(context->m_MainCommandBuffers); i++)
        {
            if (context->m_MainResourcesToDestroy[i])
            {
                FlushResourcesToDestroy(context, context->m_MainResourcesToDestroy[i]);
            }
        }

        {
            TextureUploadPool* pool = &context->m_TextureUploadPool;
            for (uint32_t i = 0; i < pool->m_Blocks.Size(); ++i)
            {
                TextureUploadBlock* block = pool->m_Blocks[i];
                assert(!block->m_InUse);
                DestroyDeviceBufferAllocation(vk_device, &block->m_Allocation);
                delete block;
            }
            pool->m_Blocks.SetSize(0);
            pool->m_IdleBytes = 0;
        }

        {
            DM_MUTEX_OPTIONAL_SCOPED_LOCK(context->m_BaseContext.m_AssetHandleContainerMutex);
            VulkanRenderTarget* main_render_target = GetAssetFromContainer<VulkanRenderTarget>(context->m_BaseContext.m_AssetHandleContainer, context->m_MainRenderTarget);
            if (main_render_target)
            {
                context->m_BaseContext.m_AssetHandleContainer.Release(context->m_MainRenderTarget);
                delete main_render_target;
                context->m_MainRenderTarget    = 0x0;
                context->m_CurrentRenderTarget = 0x0;
            }
        }

        for (size_t i = 0; i < DM_MAX_FRAMES_IN_FLIGHT; i++) {
            FrameResource& frame_resource = context->m_FrameResources[i];
            vkDestroySemaphore(vk_device, frame_resource.m_ImageAvailable, 0);
            vkDestroyFence(vk_device, frame_resource.m_SubmitFence, 0);
        }

        if (context->m_SwapChain)
        {
            DestroySwapChain(vk_device, context->m_SwapChain);
        }

        {
            DM_MUTEX_OPTIONAL_SCOPED_LOCK(context->m_BaseContext.m_AssetHandleContainerMutex);
            VulkanTexture* current_swapchain_texture = GetAssetFromContainer<VulkanTexture>(context->m_BaseContext.m_AssetHandleContainer, context->m_CurrentSwapchainTexture);
            if (current_swapchain_texture)
            {
                context->m_BaseContext.m_AssetHandleContainer.Release(context->m_CurrentSwapchainTexture);
                delete current_swapchain_texture;
                context->m_CurrentSwapchainTexture = 0x0;
            }
        }

        DestroyLogicalDevice(&context->m_LogicalDevice);
        DestroyPhysicalDevice(&context->m_PhysicalDevice);
    }

    static void VulkanSetTexture(HContext _context, HTexture texture, const TextureParams& params)
    {
        DM_PROFILE(__FUNCTION__);
        VulkanContext* context = (VulkanContext*)_context;
        DM_MUTEX_SCOPED_LOCK(context->m_BaseContext.m_AssetHandleContainerMutex);
        VulkanTexture* tex = GetAssetFromContainer<VulkanTexture>(context->m_BaseContext.m_AssetHandleContainer, texture);
        VulkanSetTextureInternal(context, tex, params);
    }

    // Serialized with submission so clearing one mip preserves any newly queued mips.
    static void ClearPendingMip(VulkanTexture* texture, uint32_t mip)
    {
        int32_t state = dmAtomicGet32(&texture->m_Base.m_DataState);
        dmAtomicStore32(&texture->m_Base.m_DataState, state & ~(1u << mip));
    }

    static int AsyncProcessCallback(HJobContext, HJob job, void* _context, void* data)
    {
        VulkanContext* context     = (VulkanContext*) _context;
        uint16_t param_array_index = (uint16_t) (size_t) data;
        SetTextureAsyncParams ap   = GetSetTextureAsyncParams(context->m_SetTextureAsyncState, param_array_index);

        VulkanTexture* tex;
        {
            DM_MUTEX_SCOPED_LOCK(context->m_BaseContext.m_AssetHandleContainerMutex);
            tex = GetAssetFromContainer<VulkanTexture>(context->m_BaseContext.m_AssetHandleContainer, ap.m_Texture);
            if (dmAtomicGet32(&context->m_DeleteContextRequested) || tex->m_DeleteRequested)
            {
                ClearPendingMip(tex, ap.m_Params.m_MipMap);
                return 0;
            }
        }

        // Async texture uploading
        if (!UseTextureStagingBuffer(tex->m_Format) && !IsTextureMemoryless(tex))
        {
            uint32_t size = GetTextureFormatDataSize(ap.m_Params.m_Format, ap.m_Params.m_Width, ap.m_Params.m_Height) * GetTextureUploadLayerCount(tex, ap.m_Params);
            CopyToTextureFromHost(context, context->m_LogicalDevice.m_CommandPoolWorker, tex, ap.m_Params, size, ap.m_Params.m_Data);
        }
        else
        {
            VkCommandBuffer cmd_buffer = BeginSingleTimeCommands(context->m_LogicalDevice.m_Device, context->m_LogicalDevice.m_CommandPoolWorker);

            uint8_t tex_layer_count   = GetTextureUploadLayerCount(tex, ap.m_Params);
            uint16_t params_depth     = dmMath::Max((uint16_t) 1, ap.m_Params.m_Depth);
            uint16_t tex_depth        = dmMath::Max(tex->m_Base.m_Depth, params_depth);
            TextureFormat format_orig = ap.m_Params.m_Format;
            void*  tex_data_ptr       = (void*) ap.m_Params.m_Data;
            uint8_t* temp_data        = 0;
            bool is_memoryless        = IsTextureMemoryless(tex);

            // Sized like the synchronous path above
            TextureFormat eff_format = (format_orig == TEXTURE_FORMAT_RGB) ? TEXTURE_FORMAT_RGBA : ap.m_Params.m_Format;
            uint16_t upload_depth    = ap.m_Params.m_SubUpdate ? params_depth : tex_depth;
            uint32_t tex_data_size   = GetTextureFormatDataSize(eff_format, ap.m_Params.m_Width, ap.m_Params.m_Height) * upload_depth * tex_layer_count;

            DeviceBufferAllocation stage_buffer;
            const VkImageLayout previous_layout = tex->m_ImageLayout[ap.m_Params.m_MipMap];

            if (!is_memoryless)
            {
                // Note: There's no RGB support in Vulkan. We have to expand this to four channels
                // TODO: Can we use R11G11B10 somehow?
                if (format_orig == TEXTURE_FORMAT_RGB)
                {
                    uint32_t data_pixel_count = ap.m_Params.m_Width * ap.m_Params.m_Height * tex_layer_count;
                    temp_data                 = new uint8_t[data_pixel_count * 4]; // RGBA => 4 bytes per pixel

                    RepackRGBToRGBA(data_pixel_count, (uint8_t*) tex_data_ptr, temp_data);
                    tex_data_ptr  = temp_data;
                }

                TransitionImageLayoutWithCmdBuffer(&context->m_LogicalDevice, cmd_buffer, tex, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, ap.m_Params.m_MipMap, tex->m_LayerCount);

                // TODO: Benchmark reusing a mapped staging buffer owned by the async worker.
                // The worker can reuse it once the upload fence below signals. Cap the memory kept between jobs.
                VkResult res = CreateUploadStagingBuffer(context, tex_data_size, &stage_buffer);
                CHECK_VK_ERROR(res);

                CopyToTextureWithStagingBuffer(context, cmd_buffer, &stage_buffer, tex, ap.m_Params, tex_data_size, tex_data_ptr);
            }

            TransitionImageLayoutWithCmdBuffer(&context->m_LogicalDevice, cmd_buffer, tex, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, ap.m_Params.m_MipMap, tex->m_LayerCount);

            VkResult res = EndSingleTimeCommands(&context->m_LogicalDevice, context->m_LogicalDevice.m_CommandPoolWorker, cmd_buffer);
            if (res != VK_SUCCESS)
            {
                tex->m_ImageLayout[ap.m_Params.m_MipMap] = previous_layout;
                dmLogError("Failed to submit asynchronous Vulkan texture upload: %s", VkResultToStr(res));
            }

            DestroyDeviceBufferAllocation(context->m_LogicalDevice.m_Device, &stage_buffer);
            delete[] temp_data;
        }

        DM_MUTEX_SCOPED_LOCK(context->m_BaseContext.m_AssetHandleContainerMutex);
        ClearPendingMip(tex, ap.m_Params.m_MipMap);

        return 0;
    }

    static int AsyncStopBarrierCallback(HJobContext, HJob, void*, void* data)
    {
        int32_atomic_t* barrier_pending = (int32_atomic_t*) data;
        // The caller may return and release this stack flag after publication.
        dmAtomicStoreRelease32(barrier_pending, 0);
        return 0;
    }

    // Called on thread where we update (which should be the main thread)
    static void AsyncCompleteCallback(HJobContext, HJob job, JobSystemStatus status, void* _context, void* data, int result)
    {
        VulkanContext* context     = (VulkanContext*) _context;
        uint16_t param_array_index = (uint16_t) (size_t) data;
        SetTextureAsyncParams ap   = GetSetTextureAsyncParams(context->m_SetTextureAsyncState, param_array_index);

        if (ap.m_Callback)
        {
            ap.m_Callback(ap.m_Texture, ap.m_UserData);
        }

        ReturnSetTextureAsyncIndex(context->m_SetTextureAsyncState, param_array_index);
        DM_MUTEX_SCOPED_LOCK(context->m_BaseContext.m_AssetHandleContainerMutex);
        VulkanTexture* tex = GetAssetFromContainer<VulkanTexture>(context->m_BaseContext.m_AssetHandleContainer, ap.m_Texture);
        assert(tex->m_AsyncUploadCount);
        if (--tex->m_AsyncUploadCount == 0 && tex->m_DeleteRequested)
        {
            VulkanDeleteTextureInternal(context, ap.m_Texture, tex);
        }
    }

    static bool IsTextureUpload(const Job* job, void* context)
    {
        return job->m_Callback == AsyncCompleteCallback && job->m_Context == context;
    }

    void VulkanStopAsyncProcessing(VulkanContext* context)
    {
        if (!context->m_AsyncProcessingSupport)
        {
            dmAtomicStore32(&context->m_DeleteContextRequested, 1);
            return;
        }

        int32_atomic_t barrier_pending;
        {
            // Serialize shutdown with VulkanSetTextureAsync(). If an upload
            // wins this lock, its job is queued before the barrier; if shutdown
            // wins, the delete flag prevents jobs from being queued after it.
            DM_MUTEX_SCOPED_LOCK(context->m_BaseContext.m_AssetHandleContainerMutex);

            if (dmAtomicGet32(&context->m_DeleteContextRequested))
            {
                return;
            }

            dmAtomicStore32(&context->m_DeleteContextRequested, 1);

            // The graphics context currently uses a single worker. A barrier
            // job therefore runs only after all previously queued async
            // texture jobs have returned.
            assert(JobSystemGetWorkerCount(context->m_JobContext) == 1);
            dmAtomicStore32(&barrier_pending, 1);

            Job job = {0};
            job.m_Process = AsyncStopBarrierCallback;
            job.m_Data = (void*) &barrier_pending;

            HJob hjob = JobSystemCreateJob(context->m_JobContext, &job);
            JobSystemPushJob(context->m_JobContext, hjob);
        }

        while (dmAtomicLoadAcquire32(&barrier_pending))
        {
            dmTime::Sleep(100);
        }

        // The worker has queued every upload completion. Finish their callbacks
        // while the context is live, leaving unrelated engine jobs for their owner.
        JobSystemDispatchCompleted(context->m_JobContext, IsTextureUpload, context);
    }

    static void PrepareTextureForUploading(VulkanContext* context, VulkanTexture* texture, const TextureParams& params)
    {
        UpdateTextureUploadFormat(texture, params);
        VkFormat vk_format = GetTextureUploadFormat(params.m_Format);
        uint16_t params_depth      = dmMath::Max((uint16_t) 1, params.m_Depth);
        uint8_t tex_layer_count    = GetTextureUploadLayerCount(texture, params);
        if (!params.m_SubUpdate && params.m_MipMap == 0)
        {
            if (texture->m_Format != vk_format ||
                texture->m_LayerCount != tex_layer_count ||
                texture->m_Base.m_Width != params.m_Width ||
                texture->m_Base.m_Height != params.m_Height ||
                (IsTextureType3D(texture->m_Base.m_Type) && (texture->m_Base.m_Depth != params_depth)))
            {
                DestroyResourceDeferred(context, texture);
                texture->m_Format = vk_format;
                texture->m_Base.m_Width  = params.m_Width;
                texture->m_Base.m_Height = params.m_Height;
                texture->m_Base.m_Depth  = params_depth;

                // Note:
                // If the texture has requested mipmaps and we need to recreate the texture, make sure to allocate enough mipmaps.
                // For vulkan this means that we can't cap a texture to a specific mipmap count since the engine expects
                // that setting texture data works like the OpenGL backend where we set the mipmap count to zero and then
                // update the mipmap count based on the params. If we recreate the texture when that is detected (i.e we have too few mipmaps in the texture)
                // we will lose all the data that was previously uploaded. We could copy that data, but for now this is the easiest way of dealing with this..

                if (texture->m_Base.m_MipMapCount > 1)
                {
                    texture->m_Base.m_MipMapCount = (uint8_t) GetMipmapCount(dmMath::Max(texture->m_Base.m_Width, texture->m_Base.m_Height));
                }
            }
        }
        // If texture hasn't been used yet or if it has been changed
        if (texture->m_Destroyed || texture->m_Handle.m_Image == VK_NULL_HANDLE)
        {
            VkImageTiling vk_image_tiling           = VK_IMAGE_TILING_OPTIMAL;
            VkImageUsageFlags vk_usage_flags        = VK_IMAGE_USAGE_TRANSFER_DST_BIT;
            VkFormatFeatureFlags vk_format_features = VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT;
            VkMemoryPropertyFlags vk_memory_type    = VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT;
            uint16_t tex_depth                      = dmMath::Max(texture->m_Base.m_Depth, params_depth);

            if (!UseTextureStagingBuffer(vk_format))
            {
                vk_usage_flags = VK_IMAGE_USAGE_HOST_TRANSFER_BIT_EXT;
                vk_memory_type = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
            }

            vk_usage_flags |= texture->m_UsageFlags;
            if (!IsTextureFormatCompressed(params.m_Format) && !IsTextureMemoryless(texture))
            {
                vk_usage_flags |= VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
            }

            if (IsTextureMemoryless(texture))
            {
                vk_memory_type |= VK_MEMORY_PROPERTY_LAZILY_ALLOCATED_BIT;
            }

            // Check this format for optimal layout support
            if (GetSupportedTilingFormat(context->m_PhysicalDevice.m_Device, &vk_format, 1, vk_image_tiling, vk_format_features) == VK_FORMAT_UNDEFINED)
            {
                // Linear doesn't support mipmapping (for MoltenVK only?)
                vk_image_tiling        = VK_IMAGE_TILING_LINEAR;
                texture->m_Base.m_MipMapCount = 1;
            }

            VkResult res = CreateTexture(
                context->m_PhysicalDevice.m_Device,
                context->m_LogicalDevice.m_Device,
                texture->m_Base.m_Width,
                texture->m_Base.m_Height,
                tex_depth,
                tex_layer_count,
                texture->m_Base.m_MipMapCount,
                VK_SAMPLE_COUNT_1_BIT,
                vk_format,
                vk_image_tiling,
                vk_usage_flags,
                vk_memory_type,
                VK_IMAGE_ASPECT_COLOR_BIT,
                texture);
            CHECK_VK_ERROR(res);

            texture->m_Base.m_MipMapCount    = dmMath::Max(texture->m_Base.m_MipMapCount, (uint8_t)(params.m_MipMap+1));

            // Not thread safe, but no-one should be touching the texture right now anyway
            VulkanSetTextureParamsInternal(context, texture, params.m_MinFilter, params.m_MagFilter, params.m_UWrap, params.m_VWrap, params.m_WWrap, 1.0f);
        }
    }

    static void VulkanSetTextureAsync(HContext _context, HTexture texture, const TextureParams& params, SetTextureAsyncCallback callback, void* user_data)
    {
        VulkanContext* context = (VulkanContext*)_context;
        if (context->m_AsyncProcessingSupport)
        {
            DM_MUTEX_SCOPED_LOCK(context->m_BaseContext.m_AssetHandleContainerMutex);

            VulkanTexture* tex = dmAtomicGet32(&context->m_DeleteContextRequested) ? 0 :
                GetAssetFromContainer<VulkanTexture>(context->m_BaseContext.m_AssetHandleContainer, texture);
            if (tex && !CanUploadTexture(tex, params))
            {
                dmLogError("Cannot upload %s to Vulkan texture mip %u.", GetTextureFormatLiteral(params.m_Format), params.m_MipMap);
            }
            else if (tex)
            {
                PrepareTextureForUploading(context, tex, params);

                int32_t data_state = dmAtomicGet32(&tex->m_Base.m_DataState);
                dmAtomicStore32(&tex->m_Base.m_DataState, data_state | (1u << params.m_MipMap));
                ++tex->m_AsyncUploadCount;
                uint16_t param_array_index = PushSetTextureAsyncState(context->m_SetTextureAsyncState, texture, params, callback, user_data);

                Job job = {};
                job.m_Process = AsyncProcessCallback;
                job.m_Callback = AsyncCompleteCallback;
                job.m_Context = context;
                job.m_Data = (void*)(uintptr_t)param_array_index;
                HJob hjob = JobSystemCreateJob(context->m_JobContext, &job);
                if (JobSystemPushJob(context->m_JobContext, hjob) == JOBSYSTEM_RESULT_OK)
                {
                    return;
                }

                ReturnSetTextureAsyncIndex(context->m_SetTextureAsyncState, param_array_index);
                --tex->m_AsyncUploadCount;
                dmAtomicStore32(&tex->m_Base.m_DataState, data_state);
            }
        }
        else if (!dmAtomicGet32(&context->m_DeleteContextRequested))
        {
            VulkanTexture* tex = GetAssetFromContainer<VulkanTexture>(context->m_BaseContext.m_AssetHandleContainer, texture);
            VulkanSetTextureInternal(context, tex, params);
        }

        if (callback)
        {
            callback(texture, user_data);
        }
    }

    static float GetMaxAnisotrophyClamped(VulkanContext* context, float max_anisotropy_requested)
    {
        return dmMath::Min(max_anisotropy_requested, context->m_PhysicalDevice.m_Properties.limits.maxSamplerAnisotropy);
    }

    static void VulkanSetTextureParamsInternal(VulkanContext* context, VulkanTexture* texture, TextureFilter minfilter, TextureFilter magfilter, TextureWrap uwrap, TextureWrap vwrap, TextureWrap wwrap, float max_anisotropy)
    {
        if (texture->m_ForceNearestFiltering)
        {
            minfilter = TEXTURE_FILTER_NEAREST;
            magfilter = TEXTURE_FILTER_NEAREST;
            max_anisotropy = 1.0f;
        }

        TextureSampler sampler   = context->m_TextureSamplers[texture->m_TextureSamplerIndex];
        float anisotropy_clamped = GetMaxAnisotrophyClamped(context, max_anisotropy);

        if (sampler.m_MinFilter     != minfilter              ||
            sampler.m_MagFilter     != magfilter              ||
            sampler.m_AddressModeU  != uwrap                  ||
            sampler.m_AddressModeV  != vwrap                  ||
            sampler.m_AddressModeW  != wwrap                  ||
            sampler.m_MaxLod        != texture->m_Base.m_MipMapCount ||
            sampler.m_MaxAnisotropy != anisotropy_clamped)
        {
            int16_t sampler_index = GetTextureSamplerIndex(context, context->m_TextureSamplers, minfilter, magfilter, uwrap, vwrap, wwrap, texture->m_Base.m_MipMapCount, anisotropy_clamped);
            if (sampler_index < 0)
            {
                sampler_index = CreateVulkanTextureSampler(context, context->m_LogicalDevice.m_Device, context->m_TextureSamplers, minfilter, magfilter, uwrap, vwrap, wwrap, texture->m_Base.m_MipMapCount, anisotropy_clamped);
            }

            texture->m_TextureSamplerIndex = sampler_index;
        }
    }

    static void VulkanSetTextureParams(HContext _context, HTexture texture, TextureFilter minfilter, TextureFilter magfilter, TextureWrap uwrap, TextureWrap vwrap, TextureWrap wwrap, float max_anisotropy)
    {
        VulkanContext* context = (VulkanContext*)_context;
        DM_MUTEX_SCOPED_LOCK(context->m_BaseContext.m_AssetHandleContainerMutex);
        VulkanTexture* tex = GetAssetFromContainer<VulkanTexture>(context->m_BaseContext.m_AssetHandleContainer, texture);
        VulkanSetTextureParamsInternal(context, tex, minfilter, magfilter, uwrap, vwrap, wwrap, max_anisotropy);
    }

    static HandleResult VulkanGetTextureHandle(HTexture texture, void** out_handle)
    {
        assert(0 && "GetTextureHandle is not implemented on Vulkan.");
        return HANDLE_RESULT_NOT_AVAILABLE;
    }

    static void VulkanEnableTexture(HContext _context, uint32_t unit, uint8_t value_index, HTexture texture)
    {
        VulkanContext* context = (VulkanContext*)_context;
        assert(unit < DM_MAX_TEXTURE_UNITS);
        context->m_TextureUnits[unit] = texture;
    }

    static void VulkanDisableTexture(HContext _context, uint32_t unit, HTexture texture)
    {
        VulkanContext* context = (VulkanContext*)_context;
        assert(unit < DM_MAX_TEXTURE_UNITS);
        context->m_TextureUnits[unit] = 0x0;
    }

    static uint32_t VulkanGetMaxTextureSize(HContext _context)
    {
        VulkanContext* context = (VulkanContext*)_context;
        return context->m_PhysicalDevice.m_Properties.limits.maxImageDimension2D;
    }

    static Result VulkanReadbackPixels(HContext _context, const PixelReadback& read, void* buffer)
    {
        VulkanContext* context = (VulkanContext*) _context;

        // The swapchain image belongs to the application only between acquire
        // and present. Readback must include the draws recorded in this frame.
        if (!context->m_FrameBegun)
        {
            dmLogError("VulkanReadbackPixels requires an active frame before Flip.");
            return RESULT_ERROR;
        }

        DM_MUTEX_SCOPED_LOCK(context->m_BaseContext.m_AssetHandleContainerMutex);

        const ReadbackParams& params = read.m_Params;
        const bool backbuffer = !read.m_Texture;
        if (backbuffer && !IsContextFeatureSupported(_context, CONTEXT_FEATURE_BACKBUFFER_READBACK))
        {
            return RESULT_NOT_SUPPORTED;
        }
        const HTexture color_handle = backbuffer ? context->m_CurrentSwapchainTexture : read.m_Texture;
        VulkanTexture* texture = GetAssetFromContainer<VulkanTexture>(context->m_BaseContext.m_AssetHandleContainer, color_handle);
        if (!texture)
        {
            dmLogError("VulkanReadbackPixels: no color attachment to read");
            return RESULT_NOT_SUPPORTED;
        }

        const VkFormat format = GetReadPixelsFormat(texture->m_Format);
        if (!texture->m_Handle.m_Image || (backbuffer && format == VK_FORMAT_UNDEFINED) ||
            (!backbuffer && params.m_MipMap >= texture->m_Handle.m_MipMapCount) ||
            (format == VK_FORMAT_UNDEFINED && texture->m_Format != GetVulkanFormatFromTextureFormat(read.m_Format)))
        {
            return RESULT_NOT_SUPPORTED;
        }

        if (backbuffer && ((uint32_t)params.m_X + params.m_Width > context->m_SwapChain->m_ImageExtent.width ||
                           (uint32_t)params.m_Y + params.m_Height > context->m_SwapChain->m_ImageExtent.height))
        {
            return RESULT_INVALID_ARGUMENT;
        }

        const TextureFormat storage_format = format == VK_FORMAT_R8G8B8A8_UNORM ? TEXTURE_FORMAT_RGBA :
                                             format == VK_FORMAT_B8G8R8A8_UNORM ? TEXTURE_FORMAT_BGRA8U : read.m_Format;
        const PixelReadbackLayout layout = GetReadbackLayout(read, storage_format, 1, 1);
        const VkDeviceSize readback_size = layout.m_BufferSize;
        if (readback_size > MAX_DEVICE_BUFFER_SIZE)
        {
            dmLogError("VulkanReadbackPixels: readback region exceeds the device buffer size limit");
            return RESULT_NOT_SUPPORTED;
        }

        VkDevice vk_device = context->m_LogicalDevice.m_Device;
        DeviceBuffer stage_buffer(VK_BUFFER_USAGE_TRANSFER_DST_BIT);
        VkResult res = CreateDeviceBuffer(context->m_PhysicalDevice.m_Device, vk_device, readback_size,
                                          VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT, &stage_buffer);
        if (res != VK_SUCCESS)
        {
            dmLogError("VulkanReadbackPixels: failed to allocate staging buffer (%s)", VkResultToStr(res));
            return RESULT_ERROR;
        }

        VkFenceCreateInfo fence_info = {};
        fence_info.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
        VkFence fence = VK_NULL_HANDLE;
        res = vkCreateFence(vk_device, &fence_info, 0, &fence);
        if (res != VK_SUCCESS)
        {
            DestroyDeviceBufferAllocation(vk_device, &stage_buffer.m_Allocation);
            dmLogError("VulkanReadbackPixels: failed to create fence (%s)", VkResultToStr(res));
            return RESULT_ERROR;
        }

        BeginPendingRenderTargetClear(context);

        HRenderTarget current_target = context->m_CurrentRenderTarget;
        bool in_render_pass = context->m_RenderTargetBound;

        // We can't copy an image if we are inside a render pass.
        // This is considered an expensive operation, but unless we have user facing functionality to begin/end render passes,
        // this is as good as it gets currently.
        if (in_render_pass)
        {
            SuspendRenderPass(context);
        }

        // Record the copy after pending draws, then submit and wait before
        // mapping. A separate copy submission would execute before those draws.
        FrameResource& frame = context->m_FrameResources[context->m_CurrentFrameInFlight];
        VkCommandBuffer vk_command_buffer = context->m_MainCommandBuffers[context->m_CurrentFrameInFlight];

        const VkImageLayout source_layout = texture->m_ImageLayout[params.m_MipMap];

        VkImageMemoryBarrier image_barrier = {};
        image_barrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
        image_barrier.srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT | VK_ACCESS_MEMORY_READ_BIT;
        image_barrier.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
        image_barrier.oldLayout = source_layout;
        image_barrier.newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
        image_barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        image_barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        image_barrier.image = texture->m_Handle.m_Image;
        image_barrier.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        image_barrier.subresourceRange.levelCount = 1;
        image_barrier.subresourceRange.baseMipLevel = params.m_MipMap;
        image_barrier.subresourceRange.baseArrayLayer = params.m_Slice;
        image_barrier.subresourceRange.layerCount = params.m_LayerCount;
        vkCmdPipelineBarrier(vk_command_buffer,
            VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
            0, 0, 0, 0, 0, 1, &image_barrier);

        VkBufferImageCopy vk_copy_region = {};
        vk_copy_region.imageOffset.x               = params.m_X;
        vk_copy_region.imageOffset.y               = params.m_Y;
        vk_copy_region.imageOffset.z               = params.m_Z;
        vk_copy_region.imageExtent.width           = params.m_Width;
        vk_copy_region.imageExtent.height          = params.m_Height;
        vk_copy_region.imageExtent.depth           = params.m_Depth;
        vk_copy_region.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        vk_copy_region.imageSubresource.mipLevel = params.m_MipMap;
        vk_copy_region.imageSubresource.baseArrayLayer = params.m_Slice;
        vk_copy_region.imageSubresource.layerCount = params.m_LayerCount;

        TouchResource(context, texture);
        TouchResource(context, &stage_buffer);

        vkCmdCopyImageToBuffer(
            vk_command_buffer,
            texture->m_Handle.m_Image,
            VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
            stage_buffer.m_Allocation.m_Handle.m_Buffer,
            1, &vk_copy_region);

        VkMemoryBarrier host_barrier = {};
        host_barrier.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER;
        host_barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        host_barrier.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
        vkCmdPipelineBarrier(vk_command_buffer, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT,
            0, 1, &host_barrier, 0, 0, 0, 0);

        // Restore only the copied face. The generic helper tracks layouts per
        // mip and would transition layer zero instead of the selected cube face.
        image_barrier.srcAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
        image_barrier.dstAccessMask = backbuffer ? 0 : VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
        image_barrier.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
        image_barrier.newLayout = backbuffer ? VK_IMAGE_LAYOUT_PRESENT_SRC_KHR : source_layout;
        // An uninitialized image has no contents to preserve and cannot transition back
        // to an initial layout. Use a valid layout for subsequent accesses.
        if (image_barrier.newLayout == VK_IMAGE_LAYOUT_UNDEFINED || image_barrier.newLayout == VK_IMAGE_LAYOUT_PREINITIALIZED)
        {
            image_barrier.newLayout = VK_IMAGE_LAYOUT_GENERAL;
        }
        vkCmdPipelineBarrier(vk_command_buffer, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
                             0, 0, 0, 0, 0, 1, &image_barrier);
        texture->m_ImageLayout[params.m_MipMap] = image_barrier.newLayout;

        VkPipelineStageFlags wait_stage = VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;
        VkSubmitInfo submit_info = {};
        submit_info.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
        submit_info.waitSemaphoreCount = context->m_ImageAvailableConsumed ? 0 : 1;
        submit_info.pWaitSemaphores = &frame.m_ImageAvailable;
        submit_info.pWaitDstStageMask = &wait_stage;
        submit_info.commandBufferCount = 1;
        submit_info.pCommandBuffers = &vk_command_buffer;
        res = vkEndCommandBuffer(vk_command_buffer);
        if (res == VK_SUCCESS)
        {
            res = QueueSubmit(&context->m_LogicalDevice, 1, &submit_info, fence);
        }

        if (res == VK_SUCCESS)
        {
            context->m_ImageAvailableConsumed = 1;
            // A wait error alone does not make the fence or frame commands safe to reuse.
            res = WaitForSubmittedCommands(&context->m_LogicalDevice, fence);
        }
        vkDestroyFence(vk_device, fence, NULL);
        if (res == VK_SUCCESS)
        {
            res = stage_buffer.m_Allocation.MapMemory(vk_device);
        }

        const bool copied = res == VK_SUCCESS;
        if (copied)
        {
            CopyReadback(read, layout, stage_buffer.m_Allocation.m_MappedDataPtr, buffer);
        }
        else
        {
            dmLogError("VulkanReadbackPixels: failed to read staging buffer (%s)", VkResultToStr(res));
        }
        DestroyDeviceBufferDeferred(context, &stage_buffer);

        // Continue the frame with a fresh command buffer. Flip must not wait on
        // the acquire semaphore again, and dynamic state needs to be rebound.
        res = vkResetCommandBuffer(vk_command_buffer, 0);
        VkCommandBufferBeginInfo begin_info = {};
        begin_info.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
        begin_info.flags = VK_COMMAND_BUFFER_USAGE_SIMULTANEOUS_USE_BIT;
        if (res == VK_SUCCESS)
        {
            res = vkBeginCommandBuffer(vk_command_buffer, &begin_info);
        }

        if (res != VK_SUCCESS)
        {
            dmLogError("VulkanReadbackPixels: failed to resume frame (%s)", VkResultToStr(res));
            return RESULT_ERROR;
        }
        context->m_CurrentPipeline = 0;
        context->m_ViewportChanged = 1;
        context->m_PolygonOffsetChanged = 1;

        if (in_render_pass)
        {
            BeginRenderPass(context, current_target);
        }

        return copied ? RESULT_OK : RESULT_ERROR;
    }

    static HWindow VulkanGetWindow(HContext context)
    {
        return ((VulkanContext*) context)->m_BaseContext.m_Window;
    }

    static uint32_t VulkanGetDisplayDpi(HContext context)
    {
        return 0;
    }

    static void VulkanRunApplicationLoop(void* user_data, WindowStepMethod step_method, WindowIsRunning is_running)
    {
        while (0 != is_running(user_data))
        {
            step_method(user_data);
        }
    }

    void DestroyPipelineCacheCb(VulkanContext* context, const uint64_t* key, Pipeline* value)
    {
        DestroyPipeline(context->m_LogicalDevice.m_Device, value);
    }

    static void VulkanInvalidateGraphicsHandles(HContext context)
    {
        // NOP
    }

    ///////////////////////////////////
    // dmsdk / graphics_vulkan.h impls:
    ///////////////////////////////////

    HTexture VulkanGetActiveSwapChainTexture(HContext _context)
    {
        VulkanContext* context = (VulkanContext*) _context;
        return context->m_FrameBegun ? context->m_CurrentSwapchainTexture : 0;
    }

    VkDevice VulkanGetDevice(HContext _context)
    {
        VulkanContext* context = (VulkanContext*) _context;
        return context->m_LogicalDevice.m_Device;
    }

    VkPhysicalDevice VulkanGetPhysicalDevice(HContext _context)
    {
        VulkanContext* context = (VulkanContext*) _context;
        return context->m_PhysicalDevice.m_Device;
    }

    VkInstance VulkanGetInstance(HContext _context)
    {
        VulkanContext* context = (VulkanContext*) _context;
        return context->m_Instance;
    }

    uint16_t VulkanGetGraphicsQueueFamily(HContext _context)
    {
        VulkanContext* context = (VulkanContext*) _context;
        return context->m_SwapChain->m_QueueFamily.m_GraphicsQueueIx;
    }

    VkQueue VulkanGetGraphicsQueue(HContext _context)
    {
        VulkanContext* context = (VulkanContext*) _context;
        return context->m_LogicalDevice.m_GraphicsQueue;

    }

    VkRenderPass VulkanGetRenderPass(HContext _context)
    {
        VulkanContext* context = (VulkanContext*) _context;
        return context->m_MainRenderPass;
    }

    VkCommandBuffer VulkanGetCurrentFrameCommandBuffer(HContext _context)
    {
        VulkanContext* context = (VulkanContext*) _context;
        return context->m_FrameBegun ? context->m_MainCommandBuffers[context->m_CurrentFrameInFlight] : VK_NULL_HANDLE;
    }

    VkImage VulkanGetImage(HContext _context, HTexture texture)
    {
        VulkanContext* context = (VulkanContext*) _context;
        DM_MUTEX_OPTIONAL_SCOPED_LOCK(context->m_BaseContext.m_AssetHandleContainerMutex);
        VulkanTexture* tex = GetAssetFromContainer<VulkanTexture>(context->m_BaseContext.m_AssetHandleContainer, texture);
        return tex ? tex->m_Handle.m_Image : 0;
    }

    VkImageView VulkanGetImageView(HContext _context, HTexture texture)
    {
        VulkanContext* context = (VulkanContext*) _context;
        DM_MUTEX_OPTIONAL_SCOPED_LOCK(context->m_BaseContext.m_AssetHandleContainerMutex);
        VulkanTexture* tex = GetAssetFromContainer<VulkanTexture>(context->m_BaseContext.m_AssetHandleContainer, texture);
        return tex ? tex->m_Handle.m_ImageView : 0;
    }

    bool VulkanCreateDescriptorPool(VkDevice vk_device, uint16_t max_descriptors, VkDescriptorPool* vk_descriptor_pool_out)
    {
        VkResult res = CreateDescriptorPool(vk_device, max_descriptors, vk_descriptor_pool_out);
        return res == VK_SUCCESS;
    }

    static void VulkanSetSwapInterval(HContext _context, uint32_t swap_interval)
    {
        VulkanContext* context = (VulkanContext*)_context;
        if (context->m_SwapInterval != swap_interval)
        {
            context->m_SwapInterval = swap_interval;
            context->m_SwapIntervalChanged = 1;
        }
    }

    static GraphicsAdapterFunctionTable VulkanRegisterFunctionTable()
    {
        GraphicsAdapterFunctionTable fn_table = {};
        DM_REGISTER_GRAPHICS_FUNCTION_TABLE(fn_table, Vulkan);
        DM_REGISTER_GRAPHICS_FUNCTION(fn_table, Vulkan, SetSwapInterval);
        DM_REGISTER_INDIRECT_DRAW_FUNCTIONS(fn_table, Vulkan);
        DM_REGISTER_GRAPHICS_FUNCTION(fn_table, Vulkan, TrySetStorageBufferSubData);
        return fn_table;
    }
}
