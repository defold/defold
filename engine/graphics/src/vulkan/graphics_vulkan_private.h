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

#ifndef __GRAPHICS_DEVICE_VULKAN__
#define __GRAPHICS_DEVICE_VULKAN__

#include <stdint.h>
#include <dlib/hashtable.h>
#include <dlib/opaque_handle_container.h>

#include "../graphics_private.h"
#include "graphics_vulkan_defines.h"

#include <dmsdk/dlib/atomic.h>
#include <dmsdk/graphics/graphics_vulkan.h>

namespace dmGraphics
{
    struct ResourceToDestroy;

    typedef VkPipeline                 Pipeline;
    typedef dmHashTable64<Pipeline>    PipelineCache;
    typedef dmArray<ResourceToDestroy> ResourcesToDestroyList;

    const static uint8_t              DM_MAX_FRAMES_IN_FLIGHT                  = 3; // In flight frames - number of concurrent frames being processed
    const static uint8_t              MAX_FENCE_RESOURCES_TO_DESTROY_PER_ENTRY = 2; // Increase if necessary (or make fully dynamic)
    static const VkPipelineStageFlags STORAGE_BUFFER_GRAPHICS_STAGES           = VK_PIPELINE_STAGE_VERTEX_SHADER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
    const VkDeviceSize                MAX_DEVICE_BUFFER_SIZE                   = 0x7fffffff;
    const uint64_t                    TEXTURE_UPLOAD_IDLE_BUDGET               = 16 * 1024 * 1024;
    const uint64_t                    BUFFER_UPLOAD_IDLE_BUDGET                = 16 * 1024 * 1024;
    const uint64_t                    BUFFER_UPLOAD_FRAME_CACHE_LIMIT          = 64 * 1024 * 1024;
    const uint64_t                    PENDING_BUFFER_UPLOAD_BYTE_LIMIT         = 64 * 1024 * 1024;
    const uint32_t                    PENDING_BUFFER_UPLOAD_COPY_LIMIT         = 1024;

    enum VulkanResourceType
    {
        RESOURCE_TYPE_DEVICE_BUFFER  = 0,
        RESOURCE_TYPE_TEXTURE        = 1,
        RESOURCE_TYPE_PROGRAM        = 2,
        RESOURCE_TYPE_RENDER_TARGET  = 3,
        RESOURCE_TYPE_COMMAND_BUFFER = 4,
    };

    // Physical memory owned by buffers and upload blocks.
    // Ownership is managed by the caller; copying this struct does not allocate memory.
    struct DeviceBufferAllocation
    {
        DeviceBufferAllocation()
        : m_MappedDataPtr(0)
        , m_AllocationSize(0)
        , m_Capacity(0)
        , m_MemoryTypeIndex(0)
        , m_LastDrawSerial(0)
        {
            memset(&m_Handle, 0, sizeof(m_Handle));
        }

        struct VulkanHandle
        {
            VkBuffer       m_Buffer;
            VkDeviceMemory m_Memory;
            // Repeating frame slot (0, 1, 2), used to choose the deferred-deletion queue.
            uint8_t        m_LastUsedFrameSlot;
        };

        VulkanHandle         m_Handle;
        void*                m_MappedDataPtr;
        // Actual Vulkan allocation bytes, including driver padding, for memory budgets.
        VkDeviceSize         m_AllocationSize;
        // Usable buffer bytes, independent of the logical buffer's current data size.
        uint32_t             m_Capacity;
        // Actual selected memory type, including any properties beyond those requested.
        uint32_t             m_MemoryTypeIndex;
        // A mapped backing can be written again once the last draw has completed.
        uint64_t             m_LastDrawSerial;

        VkResult MapMemory(VkDevice vk_device, uint32_t offset = 0, uint32_t size = 0);
        void     UnmapMemory(VkDevice vk_device);
    };

    struct MappedBufferBackings
    {
        // DeviceBuffer holds the active allocation. Previous allocations stay mapped here for reuse.
        DeviceBufferAllocation m_CachedAllocations[DM_MAX_FRAMES_IN_FLIGHT];
        // When the cache is full and no allocation can be reused, the previous active allocation
        // replaces the entry at m_NextEviction % DM_MAX_FRAMES_IN_FLIGHT. Only evictions advance
        // the counter, so successive evictions rotate through the slots.
        uint32_t               m_NextEviction;
    };

    struct DeviceBuffer
    {
        explicit DeviceBuffer(VkBufferUsageFlags usage)
        : m_Base()
        , m_MappedBackings(0)
        , m_PendingFullUpload(0)
        , m_Usage(usage)
        , m_StorageAccess(0)
        , m_StorageStages(0)
        , m_StorageReadStages(0)
        , m_Destroyed(0)
        , m_HasPendingUpload(0)
        {
        }

        Buffer                 m_Base;
        DeviceBufferAllocation m_Allocation;
        MappedBufferBackings*  m_MappedBackings;
        // Mapped staging slice for the latest unsubmitted full write, if any.
        uint8_t*               m_PendingFullUpload;
        VkBufferUsageFlags     m_Usage;
        VkAccessFlags          m_StorageAccess;
        VkPipelineStageFlags   m_StorageStages;
        // Readers synchronized with the last write, grouped by pipeline stage.
        VkPipelineStageFlags   m_StorageReadStages;
        uint32_t               m_Destroyed : 1;
        uint32_t               m_HasPendingUpload : 1;

        const VulkanResourceType GetType();
    };

    struct VulkanUniformBuffer
    {
        VulkanUniformBuffer()
        : m_BaseUniformBuffer()
        , m_DeviceBuffer(VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT)
        {
        }

        UniformBuffer m_BaseUniformBuffer;
        DeviceBuffer  m_DeviceBuffer;
    };

    struct BufferUploadBlock
    {
        DeviceBufferAllocation m_Allocation;
        uint32_t               m_Cursor;
    };

    struct BufferUploadPool
    {
        // Suballocated during a frame; cursors reset only after its fence completes.
        // Synchronous uploads use a separate pool and reset after waiting for their copy.
        dmArray<BufferUploadBlock> m_Blocks;
    };

    struct PendingBufferUpload
    {
        DeviceBuffer* m_Buffer;
        VkBuffer      m_Source;
        VkBufferCopy  m_Region;
    };

    struct TextureUploadBlock
    {
        DeviceBufferAllocation m_Allocation;
        uint64_t               m_LastReleased;
        // In-use blocks belong to a pending upload fence and cannot be reused or evicted.
        uint8_t                m_InUse : 1;
    };

    struct TextureUploadPool
    {
        dmArray<TextureUploadBlock*> m_Blocks;
        uint64_t                     m_IdleBytes;
        uint64_t                     m_ReleaseSerial;
    };

    struct VulkanTexture
    {
        VulkanTexture()
        : m_DeviceBuffer(0) // Holds image memory, so there are no VkBuffer usage flags.
        , m_AsyncUploadCount(0)
        , m_DeleteRequested(0)
        {
        }

        struct VulkanHandle
        {
            VkImage     m_Image;
            VkImageView m_ImageView;
            uint8_t     m_LastUsedFrameSlot; // Frame slot used for deferred destruction.
            uint8_t     m_MipMapCount; // Actual VkImage allocation, not the requested mip count.
        };

        Texture           m_Base;
        VulkanHandle      m_Handle;
        VkFormat          m_Format;
        VkImageLayout     m_ImageLayout[16];
        VkImageUsageFlags m_UsageFlags;
        DeviceBuffer      m_DeviceBuffer;
        HOpaqueHandle     m_PendingUpload;
        // Protected by the asset mutex. Multiple jobs can target the same mip.
        uint32_t          m_AsyncUploadCount;
        uint16_t          m_DeleteRequested : 1;
        uint16_t          m_TextureSamplerIndex : 10;
        uint16_t          m_Destroyed           : 1;
        // Set for stencil reads or when the sampled depth format and tiling lack linear filtering.
        // Later sampler changes must keep nearest filtering and disable anisotropy.
        uint16_t          m_ForceNearestFiltering : 1;
        uint8_t           m_LayerCount;

        const VulkanResourceType GetType();
    };

    struct TextureSampler
    {
        VkSampler     m_Sampler;
        TextureFilter m_MinFilter;
        TextureFilter m_MagFilter;
        TextureWrap   m_AddressModeU;
        TextureWrap   m_AddressModeV;
        TextureWrap   m_AddressModeW;
        float         m_MaxAnisotropy;
        uint8_t       m_MaxLod;
    };

    struct DescriptorPool
    {
        VkDescriptorPool m_DescriptorPool;
        uint32_t         m_DescriptorCount;
    };

    struct DescriptorAllocator
    {
        dmArray<DescriptorPool> m_DescriptorPools;
        VkDescriptorSet*        m_DescriptorSets;
        uint32_t                m_DescriptorSetIndex;
        uint32_t                m_DescriptorSetMax;
        uint32_t                m_DescriptorPoolIndex;
        uint32_t                m_DescriptorsPerPool;

        VkResult Allocate(VkDevice vk_device, VkDescriptorSetLayout* vk_descriptor_set_layout, uint8_t setCount, uint32_t descriptor_count, VkDescriptorSet** vk_descriptor_set_out);
        void     Reset(VkDevice vk_device);
    };

    struct ScratchBuffer
    {
        ScratchBuffer()
        : m_DeviceBuffer(VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT)
        , m_MappedDataCursor(0)
        {}

        DescriptorAllocator* m_DescriptorAllocator;
        DeviceBuffer         m_DeviceBuffer;
        uint32_t             m_MappedDataCursor;
    };

    struct SubPass
    {
        dmArray<uint8_t> m_ColorAttachments;
        dmArray<uint8_t> m_InputAttachments;
        bool             m_DepthStencilAttachment;
    };

    struct VulkanRenderTarget
    {
        VulkanRenderTarget(const uint32_t rtId);

        struct VulkanHandle
        {
            VkRenderPass  m_RenderPass;
            // Render-pass variant compatible with m_RenderPass but with LOAD_OP_CLEAR on all color
            // attachments. Used to fold a render.clear() call issued between SetRenderTarget and
            // the first Draw into the attachment load op, avoiding vkCmdClearAttachments in the
            // common post-process case.
            // For the main RT this aliases context->m_MainRenderPass.
            // For offscreen RTs this is a distinct, RT-owned render pass.
            VkRenderPass  m_RenderPassClear;
            // Clears depth/stencil and every color attachment present, including on depth-only targets.
            // For the main RT this aliases context->m_MainRenderPass.
            VkRenderPass  m_RenderPassClearColorDepth;
            VkRenderPass  m_RenderPassLoad;
            VkFramebuffer m_Framebuffer;
            VkFramebuffer m_CubeMapFramebuffers[CUBEMAP_FACE_COUNT - 1];
            VkImageView   m_CubeMapAttachmentViews[CUBEMAP_FACE_COUNT][MAX_BUFFER_COLOR_ATTACHMENTS + 1];
            uint8_t       m_LastUsedFrameSlot; // Frame slot used for deferred destruction.
        };

        RenderTarget   m_Base;
        VulkanHandle   m_Handle;
        HTexture       m_TextureDepthStencil; // Owned attachment. The base exposes the shader-readable aspect.
        AttachmentOp   m_ColorBufferLoadOps[MAX_BUFFER_COLOR_ATTACHMENTS];
        AttachmentOp   m_ColorBufferStoreOps[MAX_BUFFER_COLOR_ATTACHMENTS];
        float          m_ColorAttachmentClearValue[MAX_BUFFER_COLOR_ATTACHMENTS][4];
        float          m_DepthAttachmentClearValue;
        uint32_t       m_StencilAttachmentClearValue;
        BufferType     m_ColorAttachmentBufferTypes[MAX_BUFFER_COLOR_ATTACHMENTS];
        SubPass*       m_SubPasses;
        VkExtent2D     m_Extent;
        VkRect2D       m_Scissor;
        uint32_t       m_Destroyed            : 1;
        // Set by VulkanClear when the pass has not yet been begun and all color attachments
        // are being cleared. Consumed by the next BeginRenderPass which picks the CLEAR
        // variant render pass and uses m_ColorAttachmentClearValue as load-op clear colors.
        uint32_t       m_HasPendingClearColor : 1;
        // Set when all depth/stencil aspects and any color attachments are pending a clear.
        // BeginRenderPass picks m_RenderPassClearColorDepth and uses m_DepthAttachmentClearValue.
        uint32_t       m_HasPendingClearDepth : 1;
        uint32_t       m_ResumePass : 1;
        uint32_t       m_SubPassCount         : 8;
        uint32_t       m_SubPassIndex         : 8;

        const VulkanResourceType GetType();
    };

    struct StorageBufferBinding
    {
        HStorageBuffer m_Buffer;
        uint32_t       m_BufferOffset;
    };

    struct Viewport
    {
        uint16_t m_X;
        uint16_t m_Y;
        uint16_t m_W;
        uint16_t m_H;
    };

    struct FrameResource
    {
        VkSemaphore m_ImageAvailable;
        VkFence     m_SubmitFence;
    };

    struct RenderPassAttachment
    {
        VkFormat            m_Format;
        VkImageLayout       m_ImageLayout;
        VkImageLayout       m_ImageLayoutInitial;
        VkAttachmentLoadOp  m_LoadOp;
        VkAttachmentStoreOp m_StoreOp;
    };

    struct QueueFamily
    {
        QueueFamily()
        : m_GraphicsQueueIx(0xffff)
        , m_PresentQueueIx(0xffff)
        {}

        uint16_t m_GraphicsQueueIx;
        uint16_t m_PresentQueueIx;

        bool IsValid() { return m_GraphicsQueueIx != 0xffff && m_PresentQueueIx != 0xffff; }
    };

    struct PhysicalDevice
    {
        VkQueueFamilyProperties*         m_QueueFamilyProperties;
        VkExtensionProperties*           m_DeviceExtensions;
        VkPhysicalDevice                 m_Device;
        VkPhysicalDeviceProperties       m_Properties;
        VkPhysicalDeviceFeatures         m_Features;
        VkPhysicalDeviceFeatures2        m_Features2;
        VkPhysicalDeviceMemoryProperties m_MemoryProperties;
        uint16_t                         m_QueueFamilyCount;
        uint16_t                         m_DeviceExtensionCount;
    };

    struct LogicalDevice
    {
        VkDevice        m_Device;
        VkQueue         m_GraphicsQueue;
        VkQueueFlags    m_GraphicsQueueFlags;
        VkQueue         m_PresentQueue;
        VkCommandPool   m_CommandPool;
        VkCommandPool   m_CommandPoolWorker;
        dmMutex::HMutex m_QueueMutex; // Serializes host access to both queue handles (which may alias).
        PFN_vkCopyMemoryToImageEXT m_CopyMemoryToImage; // E.g. used on Apple, to upload PVRTC textures
        PFN_vkTransitionImageLayoutEXT m_TransitionImageLayout;
    };

    struct ShaderModule
    {
        uint64_t                        m_Hash;
        VkShaderModule                  m_Module;
        VkPipelineShaderStageCreateInfo m_PipelineStageInfo;
    };

    struct DescriptorSetCacheEntry
    {
        VkDescriptorSet m_DescriptorSets[MAX_SET_COUNT];
        uint32_t        m_DescriptorSetCount;
        uint64_t        m_BindingSignature;
        uint32_t        m_AllocatorGeneration;
        uint8_t         m_Valid;
    };

    // Ring buffer of descriptor set cache entries. Allows multiple distinct
    // binding combinations per program per frame to stay cached, which is
    // critical for 3D scenes where the same shader is used with many
    // different texture/UBO combinations.
    const static uint8_t DM_DESCRIPTOR_CACHE_SIZE = 8;

    struct DescriptorSetCache
    {
        DescriptorSetCacheEntry m_Entries[DM_DESCRIPTOR_CACHE_SIZE];
        uint8_t                 m_WriteIndex; // next slot to overwrite on miss

        // Returns the cached descriptor sets if binding_signature matches
        // an entry with the current allocator generation, or null on miss.
        VkDescriptorSet* Find(uint64_t binding_signature, uint32_t allocator_generation, uint32_t descriptor_set_count)
        {
            for (uint8_t i = 0; i < DM_DESCRIPTOR_CACHE_SIZE; ++i)
            {
                DescriptorSetCacheEntry& e = m_Entries[i];
                if (e.m_Valid &&
                    e.m_AllocatorGeneration == allocator_generation &&
                    e.m_BindingSignature == binding_signature &&
                    e.m_DescriptorSetCount == descriptor_set_count)
                {
                    return e.m_DescriptorSets;
                }
            }
            return 0x0;
        }

        // Insert a new cache entry, overwriting the oldest slot.
        void Insert(uint64_t binding_signature, uint32_t allocator_generation, uint32_t descriptor_set_count, VkDescriptorSet* sets)
        {
            DescriptorSetCacheEntry& e = m_Entries[m_WriteIndex];
            e.m_BindingSignature    = binding_signature;
            e.m_AllocatorGeneration = allocator_generation;
            e.m_DescriptorSetCount  = descriptor_set_count;
            e.m_Valid               = 1;
            for (uint32_t i = 0; i < descriptor_set_count; ++i)
            {
                e.m_DescriptorSets[i] = sets[i];
            }
            m_WriteIndex = (m_WriteIndex + 1) % DM_DESCRIPTOR_CACHE_SIZE;
        }
    };

    struct VulkanProgram
    {
        VulkanProgram()
        {
            memset(this, 0, sizeof(*this));
        }

        struct VulkanHandle
        {
            VkDescriptorSetLayout m_DescriptorSetLayouts[MAX_SET_COUNT];
            VkPipelineLayout      m_PipelineLayout;
            uint8_t               m_DescriptorSetLayoutsCount;
            uint8_t               m_LastUsedFrameSlot; // Frame slot used for deferred destruction.
        };

        Program        m_BaseProgram;

        uint64_t       m_Hash;
        uint8_t*       m_UniformData;
        VulkanHandle   m_Handle;

        ShaderModule*  m_VertexModule;
        ShaderModule*  m_FragmentModule;
        ShaderModule*  m_ComputeModule;

        uint32_t       m_UniformDataSizeAligned;
        uint16_t       m_UniformBufferCount;
        uint16_t       m_StorageBufferCount;
        uint16_t       m_TextureSamplerCount;
        uint16_t       m_TotalResourcesCount;
        uint8_t        m_Destroyed : 1;

        DescriptorSetCache m_GraphicsDescriptorCache[DM_MAX_FRAMES_IN_FLIGHT];
        DescriptorSetCache m_ComputeDescriptorCache[DM_MAX_FRAMES_IN_FLIGHT];

        const VulkanResourceType GetType();
    };

    struct VulkanCommandBuffer
    {
        struct VulkanHandle
        {
            VkCommandBuffer m_CommandBuffer;
            VkCommandPool   m_CommandPool;
        };

        VulkanHandle m_Handle;
    };

    struct ResourceToDestroy
    {
        union
        {
            DeviceBufferAllocation::VulkanHandle m_DeviceBuffer;
            VulkanTexture::VulkanHandle          m_Texture;
            VulkanProgram::VulkanHandle          m_Program;
            VulkanRenderTarget::VulkanHandle     m_RenderTarget;
            VulkanCommandBuffer::VulkanHandle    m_CommandBuffer;
        };
        VulkanResourceType m_ResourceType;
        HOpaqueHandle      m_PendingUpload;
    };

    struct FenceResourcesToDestroy
    {
        VkFence           m_Fence;
        ResourceToDestroy m_Resources[MAX_FENCE_RESOURCES_TO_DESTROY_PER_ENTRY];
        uint8_t           m_ResourcesCount;
        TextureUploadBlock* m_TextureUploadBlock;
    };

    struct SwapChainCapabilities
    {
        dmArray<VkSurfaceFormatKHR> m_SurfaceFormats;
        dmArray<VkPresentModeKHR>   m_PresentModes;
        VkSurfaceCapabilitiesKHR    m_SurfaceCapabilities;

        void Swap(SwapChainCapabilities& rhs)
        {
            VkSurfaceCapabilitiesKHR tmp = rhs.m_SurfaceCapabilities;
            rhs.m_SurfaceCapabilities    = m_SurfaceCapabilities;
            m_SurfaceCapabilities        = tmp;

            m_PresentModes.Swap(rhs.m_PresentModes);
            m_SurfaceFormats.Swap(rhs.m_SurfaceFormats);
        }
    };

    enum SwapChainPresentSync
    {
        PRESENT_SYNC_SEMAPHORE,
        PRESENT_SYNC_FENCE,
        PRESENT_SYNC_HOST
    };

    struct SwapChainImageSync
    {
        VkSemaphore m_RenderFinished;
        VkFence     m_PresentFence;
        bool        m_PresentPending;
    };

    struct SwapChain
    {
        SwapChain(const VkSurfaceKHR     surface,
            VkSampleCountFlagBits        vk_sample_flag,
            const SwapChainCapabilities& capabilities,
            const QueueFamily            queueFamily,
            VulkanTexture*               resolveTexture,
            PFN_vkWaitForPresentKHR      wait_for_present);

        dmArray<VkImage>      m_Images;
        dmArray<VkImageView>  m_ImageViews;
        dmArray<SwapChainImageSync> m_ImageSync;
        VulkanTexture*        m_ResolveTexture;
        VkSurfaceKHR          m_Surface;
        const QueueFamily     m_QueueFamily;
        VkSurfaceFormatKHR    m_SurfaceFormat;
        VkSwapchainKHR        m_SwapChain;
        VkExtent2D            m_ImageExtent;
        VkSampleCountFlagBits m_SampleCountFlag;
        PFN_vkWaitForPresentKHR m_WaitForPresent;
        uint64_t              m_LastPresentId;
        uint8_t               m_ImageIndex;

        VkResult Advance(VkDevice vk_device, VkSemaphore);
        VkResult Present(LogicalDevice* device, VkFence submit_fence);
        void     RetireLastPresent(VkDevice device);
        bool     HasMultiSampling();

        VkImage     Image()     { return m_Images[m_ImageIndex]; }
        VkImageView ImageView() { return m_ImageViews[m_ImageIndex]; }
    };

    struct VulkanContext
    {
        VulkanContext(const ContextParams& params, const VkInstance vk_instance);

        GraphicsContext                    m_BaseContext;
        FWindowResizeCallback              m_WindowResizeCallback;
        HTexture                           m_TextureUnits[DM_MAX_TEXTURE_UNITS];
        PipelineCache                      m_PipelineCache;
        VkPipelineCache                    m_VkPipelineCache;
        PipelineState                      m_PipelineState;
        SwapChain*                         m_SwapChain;
        SwapChainCapabilities              m_SwapChainCapabilities;
        PhysicalDevice                     m_PhysicalDevice;
        LogicalDevice                      m_LogicalDevice;
        FrameResource                      m_FrameResources[DM_MAX_FRAMES_IN_FLIGHT];
        uint64_t                           m_FrameSerial;
        uint64_t                           m_CompletedFrameSerial;
        uint64_t                           m_SubmittedFrameSerial[DM_MAX_FRAMES_IN_FLIGHT];
        VkInstance                         m_Instance;
        VkSurfaceKHR                       m_WindowSurface;
        dmArray<TextureSampler>            m_TextureSamplers;
        uint32_t*                          m_DynamicOffsetBuffer;
        uint16_t                           m_DynamicOffsetBufferSize;

        VkPhysicalDeviceFragmentShaderInterlockFeaturesEXT m_FragmentShaderInterlockFeatures;

        // Async process resources
        HJobContext                        m_JobContext;
        SetTextureAsyncState               m_SetTextureAsyncState;

        // Per-fence resources
        dmOpaqueHandleContainer<FenceResourcesToDestroy> m_FenceResourcesToDestroy;

        // Main device rendering constructs
        dmArray<VkFramebuffer>          m_MainFrameBuffers; // One per swap chain image
        VkCommandBuffer                 m_MainCommandBuffers[DM_MAX_FRAMES_IN_FLIGHT];
        ResourcesToDestroyList*         m_MainResourcesToDestroy[DM_MAX_FRAMES_IN_FLIGHT];
        ScratchBuffer                   m_MainScratchBuffers[DM_MAX_FRAMES_IN_FLIGHT];
        BufferUploadPool                m_BufferUploadPools[DM_MAX_FRAMES_IN_FLIGHT];
        BufferUploadPool                m_SynchronousBufferUploadPool;
        // Pre-frame writes use retired staging storage without waiting for the next frame.
        // A full batch can use the next frame slot's fence without acquiring an image.
        BufferUploadPool                m_PendingBufferUploadPool;
        dmArray<PendingBufferUpload>    m_PendingBufferUploads;
        uint64_t                        m_PendingBufferUploadBytes; // Includes slices canceled since the last pool reset.
        TextureUploadPool               m_TextureUploadPool;
        DescriptorAllocator             m_MainDescriptorAllocators[DM_MAX_FRAMES_IN_FLIGHT];
        uint32_t                        m_DescriptorAllocatorGeneration[DM_MAX_FRAMES_IN_FLIGHT];
        VkFormat                        m_MainRenderPassFormat;
        VkRenderPass                    m_MainRenderPass;
        VkRenderPass                    m_MainRenderPassLoad; // Compatible with m_MainRenderPass, but uses LOAD_OP_LOAD to preserve contents when the main RT is rebound mid-frame.
        VulkanTexture                   m_MainTextureDepthStencil;
        HRenderTarget                   m_MainRenderTarget;
        Viewport                        m_MainViewport;
        VertexDeclaration               m_MainVertexDeclaration[MAX_VERTEX_BUFFERS];
        dmArray<VertexDeclaration::Stream> m_MainVertexDeclarationStreams[MAX_VERTEX_BUFFERS];

        // Rendering state
        HRenderTarget                   m_CurrentRenderTarget;
        DeviceBuffer*                   m_CurrentVertexBuffer[MAX_VERTEX_BUFFERS];
        // Original handles identify bindings; current declarations are shader-filtered copies.
        HVertexDeclaration              m_EnabledVertexDeclarations[MAX_VERTEX_BUFFERS];
        VertexDeclaration*              m_CurrentVertexDeclaration[MAX_VERTEX_BUFFERS];
        uint32_t                        m_CurrentVertexBufferOffset[MAX_VERTEX_BUFFERS];
        StorageBufferBinding            m_CurrentStorageBuffers[MAX_SET_COUNT][MAX_BINDINGS_PER_SET_COUNT];
        VulkanUniformBuffer*            m_CurrentUniformBuffers[MAX_SET_COUNT][MAX_BINDINGS_PER_SET_COUNT];
        VulkanProgram*                  m_CurrentProgram;
        Pipeline*                       m_CurrentPipeline;
        HTexture                        m_CurrentSwapchainTexture;

        // Misc state
        VulkanTexture*                  m_DefaultTexture2D;
        VulkanTexture*                  m_DefaultTexture2DArray;
        VulkanTexture*                  m_DefaultTextureCubeMap;
        VulkanTexture*                  m_DefaultTexture2D32UI;
        VulkanTexture*                  m_DefaultStorageImage2D;
        VulkanTexture                   m_ResolveTexture;
        int32_atomic_t                  m_DeleteContextRequested;
        SwapChainPresentSync            m_PresentSync;

        // A native backend can request a fixed backing size and manage the visible window size independently.
        // A zero extent follows the window size.
        VkExtent2D                      m_FixedSwapChainExtent;
        VkExtent2D                      m_LastCheckedWindowExtent; // Native size before surface clamping.
        uint32_t                        m_WindowWidth;
        uint32_t                        m_WindowHeight;
        float                           m_PolygonOffsetFactor;
        float                           m_PolygonOffsetUnits;
#if ANDROID
        void*                           m_AndroidVulkanWindow;
#endif
        uint32_t                        m_SwapInterval;
        uint32_t                        m_SwapIntervalChanged  : 1;
        uint32_t                        m_SwapChainNeedsRecheck : 1;
        uint32_t                        m_SwapChainNeedsRebuild : 1;
        uint32_t                        m_WindowSurfaceNeedsReplacement : 1;
        uint32_t                        m_SwapChainUnmapped    : 1;
        uint32_t                        m_WindowCloseCallbackInstalled : 1;
        uint32_t                        m_FrameBegun           : 1;
        uint32_t                        m_ImageAvailableConsumed : 1;
        uint32_t                        m_CurrentFrameInFlight : 2;
        uint32_t                        m_NumFramesInFlight    : 2;
        uint32_t                        m_MainRTBegunThisFrame : 1;
        uint32_t                        m_RenderTargetBound    : 1;
        uint32_t                        m_ComputeWritesPending : 1;
        uint32_t                        m_ViewportChanged      : 1;
        uint32_t                        m_CullFaceChanged      : 1;
        uint32_t                        m_PolygonOffsetChanged : 1;
        uint32_t                        m_UseValidationLayers  : 1;
        uint32_t                        m_ASTCSupport          : 1;
        // See OpenGL backend: separate flag for ASTC array textures
        uint32_t                        m_ASTCArrayTextureSupport : 1;
        uint32_t                        m_AsyncProcessingSupport : 1;
    };

    // Implemented in graphics_vulkan_context.cpp
    VkResult CreateInstance(VkInstance* vkInstanceOut,
        uint32_t api_version,
        // Extension names, e.g. "VK_KHR_SURFACE_EXTENSION_NAME"
        const char** extensionNames, uint16_t extensionNameCount,
        // Validation Layer Names, i.e "VK_LAYER_LUNARG_standard_validation"
        const char** validationLayers, uint16_t validationLayerCount,
        // Req. Validation Layer Extensions, i.e "VK_EXT_DEBUG_UTILS_EXTENSION_NAME"
        const char** validationLayerExtensions, uint16_t validationLayerExtensionCount, SwapChainPresentSync* present_sync = 0);
    void     DestroyInstance(VkInstance* vkInstance);

    // Implemented in graphics_vulkan.cpp
    const char* VkResultToStr(VkResult res);
    VkResult CreateMainFrameBuffers(VulkanContext* context);
    VkResult DestroyMainFrameBuffers(VulkanContext* context);
    // VK_SUCCESS means ready, VK_NOT_READY means deferred; other results report a failure.
    VkResult EnsureSwapChainReady(VulkanContext* context);
    VkResult RecreateSwapChainResources(VulkanContext* context, uint32_t* width, uint32_t* height, VkResult (*cb)(void* ctx), void* cb_ctx, const VkSurfaceCapabilitiesKHR* surface_capabilities = 0);

    // Implemented in graphics_vulkan_device.cpp
    // Create functions
    VkResult CreateFramebuffer(VkDevice vk_device, VkRenderPass vk_render_pass, uint32_t width, uint32_t height, VkImageView* vk_attachments, uint8_t attachmentCount, VkFramebuffer* vk_framebuffer_out);
    VkResult CreateCommandBuffers(VkDevice vk_device, VkCommandPool vk_command_pool, uint32_t numBuffersToCreate, VkCommandBuffer* vk_command_buffers_out);
    VkResult CreateDescriptorPool(VkDevice vk_device, uint16_t maxDescriptors, VkDescriptorPool* vk_descriptor_pool_out);
    VkResult CreateLogicalDevice(PhysicalDevice* device, const VkSurfaceKHR surface, const QueueFamily queueFamily, const char** deviceExtensions, const uint8_t deviceExtensionCount, const char** validationLayers, const uint8_t validationLayerCount, void* pNext, LogicalDevice* logicalDeviceOut);
    VkResult CreateDescriptorAllocator(VkDevice vk_device, uint32_t descriptor_count, DescriptorAllocator* descriptorAllocator);
    VkResult CreateScratchBuffer(VkPhysicalDevice vk_physical_device, VkDevice vk_device, uint32_t bufferSize, bool clearData, DescriptorAllocator* descriptorAllocator, ScratchBuffer* scratchBufferOut);
    VkResult CreateTexture(VkPhysicalDevice vk_physical_device, VkDevice vk_device, uint32_t imageWidth, uint32_t imageHeight, uint32_t imageDepth, uint32_t imageLayers, uint16_t imageMips, VkSampleCountFlagBits vk_sample_count, VkFormat vk_format, VkImageTiling vk_tiling, VkImageUsageFlags vk_usage, VkMemoryPropertyFlags vk_memory_flags, VkImageAspectFlags vk_aspect, VulkanTexture* textureOut);
    VkResult CreateTextureSampler(VkDevice vk_device, VkFilter vk_min_filter, VkFilter vk_mag_filter, VkSamplerMipmapMode vk_mipmap_mode, VkSamplerAddressMode vk_wrap_u, VkSamplerAddressMode vk_wrap_v, VkSamplerAddressMode vk_wrap_w, float minLod, float maxLod, float max_anisotropy, VkSampler* vk_sampler_out);
    VkResult CreateRenderPass(const LogicalDevice* device, VkSampleCountFlagBits vk_sample_flags, RenderPassAttachment* colorAttachments, uint8_t numColorAttachments, RenderPassAttachment* depthStencilAttachment, RenderPassAttachment* resolveAttachments, VkRenderPass* renderPassOut);
    VkResult CreateDeviceBuffer(VkPhysicalDevice vk_physical_device, VkDevice vk_device, VkDeviceSize vk_size, VkMemoryPropertyFlags vk_memory_flags, DeviceBuffer* bufferOut);
    VkResult CreateDeviceBufferAllocation(VkPhysicalDevice vk_physical_device, VkDevice vk_device, VkDeviceSize size, VkMemoryPropertyFlags memory_flags, VkBufferUsageFlags usage, DeviceBufferAllocation* allocation, VkMemoryPropertyFlags avoided_flags);
    VkResult CreateShaderModule(VkDevice vk_device, const void* source, uint32_t sourceSize, VkShaderStageFlagBits stage_flag, ShaderModule* shaderModuleOut);
    VkResult CreateGraphicsPipeline(VkDevice vk_device, VkPipelineCache vk_pipeline_cache, VkRect2D vk_scissor, VkSampleCountFlagBits vk_sample_count, const PipelineState pipelineState, VulkanProgram* program, VertexDeclaration** vertexDeclarations, uint32_t vertexDeclarationCount, VulkanRenderTarget* render_target, Pipeline* pipelineOut);
    VkResult CreateComputePipeline(VkDevice vk_device, VkPipelineCache vk_pipeline_cache, VulkanProgram* program, Pipeline* pipelineOut);

    // Destroy functions
    // Deferred deletion records retain only the Vulkan handles after unmapping.
    void DestroyDeviceBufferHandles(VkDevice vk_device, DeviceBufferAllocation::VulkanHandle* handle);
    // Unmap and release an owned allocation after its GPU work has completed.
    void DestroyDeviceBufferAllocation(VkDevice vk_device, DeviceBufferAllocation* allocation);
    void DestroyDescriptorAllocator(VkDevice vk_device, DescriptorAllocator* allocator);
    void DestroyFrameBuffer(VkDevice vk_device, VkFramebuffer vk_framebuffer);
    void DestroyLogicalDevice(LogicalDevice* device);
    void DestroyPhysicalDevice(PhysicalDevice* device);
    void DestroyPipeline(VkDevice vk_device, Pipeline* pipeline);
    void DestroyProgram(VkDevice vk_device, VulkanProgram::VulkanHandle* handle);
    void DestroyRenderPass(VkDevice vk_device, VkRenderPass render_pass);
    void DestroyScratchBuffer(VkDevice vk_device, ScratchBuffer* scratchBuffer);
    void DestroyShaderModule(VkDevice vk_device, ShaderModule* shaderModule);
    void DestroyTextureSampler(VkDevice vk_device, TextureSampler* sampler);
    void DestroyTexture(VkDevice vk_device, VulkanTexture::VulkanHandle* handle);
    void DestroyRenderTarget(VkDevice vk_device, VulkanRenderTarget::VulkanHandle* handle);

    // Get functions
    uint32_t              GetPhysicalDeviceCount(VkInstance vkInstance);
    void                  GetPhysicalDevices(VkInstance vkInstance, PhysicalDevice** deviceListOut, uint32_t deviceListSize, void* pNextFeature);
    // Use the first compatible type without avoided properties. On unified memory devices
    // all compatible types may share those properties, so keep the first one as a fallback.
    bool                  GetMemoryTypeIndex(const VkPhysicalDeviceMemoryProperties& properties, uint32_t type_filter, VkMemoryPropertyFlags required_flags, uint32_t* memory_index_out, VkMemoryPropertyFlags avoided_flags = 0);
    bool                  GetMemoryTypeIndex(VkPhysicalDevice vk_physical_device, uint32_t type_filter, VkMemoryPropertyFlags required_flags, uint32_t* memory_index_out, VkMemoryPropertyFlags avoided_flags = 0);
    QueueFamily           GetGraphicsQueueFamily(PhysicalDevice* device);
    QueueFamily           GetQueueFamily(PhysicalDevice* device, const VkSurfaceKHR surface);
    const VkFormat        GetSupportedTilingFormat(VkPhysicalDevice vk_physical_device, const VkFormat* vk_format_candidates, uint32_t vk_num_format_candidates, VkImageTiling vk_tiling_type, VkFormatFeatureFlags vk_format_flags);
    void                  GetFormatProperties(VkPhysicalDevice vk_physical_device, VkFormat vk_format, VkFormatProperties* properties);
    VkSampleCountFlags GetSupportedSampleCountFlags(PhysicalDevice* physicalDevice, uint32_t bufferFlagBits);
    VkSampleCountFlagBits GetClosestSampleCountFlag(PhysicalDevice* physicalDevice, uint32_t bufferFlagBits, uint8_t sampleCount);

    // Misc functions
    void            TransitionImageLayoutWithCmdBuffer(const LogicalDevice* device, VkCommandBuffer vk_command_buffer, VulkanTexture* texture, VkImageAspectFlags vk_image_aspect, VkImageLayout vk_to_layout, uint32_t base_mip_level, uint32_t layer_count);
    VkResult        TransitionImageLayout(LogicalDevice* logical_device, VulkanTexture* texture, VkImageAspectFlags vk_image_aspect, VkImageLayout vk_to_layout, uint32_t baseMipLevel = 0, uint32_t layer_count = 1, VkCommandPool command_pool = VK_NULL_HANDLE);
    VkResult        WriteToDeviceBuffer(VkDevice vk_device, VkDeviceSize size, VkDeviceSize offset, const void* data, DeviceBufferAllocation* allocation);
    void            DestroyPipelineCacheCb(VulkanContext* context, const uint64_t* key, Pipeline* value);
    void            FlushFenceResourcesToDestroy(VulkanContext* context);
    void            FlushResourcesToDestroy(VulkanContext* context, ResourcesToDestroyList* resource_list);
    void            ResetScratchBuffer(VkDevice vk_device, ScratchBuffer* scratchBuffer);
    VkCommandBuffer BeginSingleTimeCommands(VkDevice device, VkCommandPool cmd_pool);
    VkResult        QueueSubmit(LogicalDevice* logical_device, uint32_t submit_count, const VkSubmitInfo* submit_info, VkFence fence);
    VkResult        QueuePresent(LogicalDevice* logical_device, const VkPresentInfoKHR* present_info);
    VkResult        SubmitCommandBuffer(LogicalDevice* logical_device, VkCommandBuffer cmd, VkFence* fence_out);
    VkResult        WaitForSubmittedCommands(LogicalDevice* logical_device, VkFence fence);
    VkResult        EndSingleTimeCommands(LogicalDevice* logical_device, VkCommandPool pool, VkCommandBuffer cmd);

    // Implemented in graphics_vulkan_swap_chain.cpp
    //   wantedWidth and wantedHeight might be written to, we might not get the
    //   dimensions we wanted from Vulkan.
    VkResult UpdateSwapChain(PhysicalDevice* physicalDevice, LogicalDevice* logicalDevice, uint32_t* wantedWidth, uint32_t* wantedHeight, bool wantVSync, SwapChainCapabilities& capabilities, SwapChain* swapChain, SwapChainPresentSync present_sync = PRESENT_SYNC_SEMAPHORE);
    void     DestroySwapChain(VkDevice vk_device, SwapChain* swapChain);
    VkExtent2D GetSwapChainExtent(const VkSurfaceCapabilitiesKHR& capabilities, uint32_t width, uint32_t height);
    bool       SwapChainSurfaceSettingsMatch(const VkSurfaceCapabilitiesKHR& a, const VkSurfaceCapabilitiesKHR& b);
    VkResult   GetSwapChainSurfaceFormats(VkPhysicalDevice device, VkSurfaceKHR surface, dmArray<VkSurfaceFormatKHR>& formats);
    VkSurfaceFormatKHR SelectSwapChainSurfaceFormat(const dmArray<VkSurfaceFormatKHR>& formats, const VkSurfaceFormatKHR* current);
    VkResult   GetSwapChainCapabilities(VkPhysicalDevice vk_device, const VkSurfaceKHR surface, SwapChainCapabilities& capabilities, const VkSurfaceCapabilitiesKHR* surface_capabilities = 0);

    void DestroyWindowSurface(VulkanContext* context);
    bool InitializeVulkan(HContext context);
    void InitializeVulkanTexture(VulkanTexture* t);
    void VulkanStopAsyncProcessing(VulkanContext* context);

    void OnWindowResize(int width, int height);
    int  OnWindowClose();
    void OnWindowFocus(int focus);

    static inline VkResult SynchronizeDevice(LogicalDevice* logical_device)
    {
        DM_MUTEX_SCOPED_LOCK(logical_device->m_QueueMutex);
        return vkDeviceWaitIdle(logical_device->m_Device);
    }

    // Implemented per supported platform
    const char** GetExtensionNames(uint16_t* num_extensions);
#if defined(DM_PLATFORM_LINUX)
    const char** GetExtensionNames(HWindow window, uint16_t* num_extensions);
#else
    inline const char** GetExtensionNames(HWindow, uint16_t* num_extensions)
    {
        return GetExtensionNames(num_extensions);
    }

#endif
    const char** GetValidationLayers(uint16_t* num_layers, bool use_validation);
    const char** GetValidationLayersExt(uint16_t* num_layers);

    VkResult     CreateWindowSurface(HWindow window, VkInstance vkInstance, VkSurfaceKHR* vkSurfaceOut, const bool enableHighDPI, void** nativeWindowOut);

    bool         NativeInit(const struct ContextParams& params);
    void         NativeExit();
    void         NativeBeginFrame(HContext context);
#if defined(ANDROID)
    void         NativeCancelFrame(VulkanContext* context);
#else
    static inline void NativeSyncWindowSize(VulkanContext*)
    {
    }

    static inline void NativeCancelFrame(VulkanContext*)
    {
    }

#endif
    bool         NativeInitializeContext(HContext context);

    void         VulkanCloseWindow(HContext context);
    void         VulkanDestroyResources(HContext context);
    float        VulkanGetDisplayScaleFactor(HContext context);
    void         VulkanSetWindowSize(HContext context, uint32_t width, uint32_t height);
    void         VulkanResizeWindow(HContext context, uint32_t width, uint32_t height);
    void         VulkanSetWindowSize(HContext context, uint32_t width, uint32_t height);
    void         VulkanGetNativeWindowSize(HContext context, uint32_t* width, uint32_t* height);
}
#endif // __GRAPHICS_DEVICE_VULKAN__
