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

#include <type_traits>

// Metal.hpp is Taken from https://github.com/bkaradzic/metal-cpp/blob/metal-cpp_macOS15.2_iOS18.2/SingleHeader/Metal.hpp
#include <Metal.hpp>
#include <QuartzCore/QuartzCore.h>
#if defined(DM_PLATFORM_IOS)
    #import <UIKit/UIKit.h>
#else
    #import <Cocoa/Cocoa.h>
#endif

#include <dlib/math.h>
#include <dlib/memprofile.h>
#include <dlib/dstrings.h>
#include <dlib/profile.h>
#include <dlib/log.h>
#include <dlib/thread.h>
#include <dlib/time.h>

#include <platform/window.hpp>

#include "../graphics_private.h"
#include "../graphics_native.h"
#include "../graphics_adapter.h"
#include "../graphics_util.h"

#include "graphics_metal_private.h"

DM_PROPERTY_EXTERN(rmtp_DrawCalls);
DM_PROPERTY_EXTERN(rmtp_DispatchCalls);

namespace dmGraphics
{
    void DestroyProgram(Program* program);

    static GraphicsAdapterFunctionTable MetalRegisterFunctionTable();
    static bool                         MetalIsSupported();
    static HContext                     MetalGetContext();
    static bool                         MetalInitialize(MetalContext* context);
    static void                         MetalStopAsyncProcessing(MetalContext* context);
    static GraphicsAdapter g_Metal_adapter(ADAPTER_FAMILY_METAL);
    static MetalContext*   g_MetalContext = 0x0;

    DM_REGISTER_GRAPHICS_ADAPTER(GraphicsAdapterMetal, &g_Metal_adapter, MetalIsSupported, MetalRegisterFunctionTable, MetalGetContext, ADAPTER_FAMILY_PRIORITY_METAL);

    static MetalTexture* MetalNewTextureInternal(const TextureCreationParams& params);
    static void          MetalSetTextureInternal(MetalContext* context, MetalTexture* texture, const TextureParams& params);
    static void          MetalSetTextureParamsInternal(MetalContext* context, MetalTexture* texture, TextureFilter minfilter, TextureFilter magfilter, TextureWrap uwrap, TextureWrap vwrap, TextureWrap wwrap, float max_anisotropy);

    struct ClearParams
    {
        float    m_ClearColor[4];
        float    m_ClearDepth;
        uint32_t m_Padding[3]; // metal will pad this struct to 32 bytes
    };

    MetalContext::MetalContext(const ContextParams& params)
    {
        memset(this, 0, sizeof(*this));

        m_BaseContext.m_VerifyGraphicsCalls     = params.m_VerifyGraphicsCalls;
        m_BaseContext.m_PrintDeviceInfo         = params.m_PrintDeviceInfo;
        m_BaseContext.m_DefaultTextureMinFilter = params.m_DefaultTextureMinFilter;
        m_BaseContext.m_DefaultTextureMagFilter = params.m_DefaultTextureMagFilter;
        m_BaseContext.m_Width                   = params.m_Width;
        m_BaseContext.m_Height                  = params.m_Height;
        m_BaseContext.m_Window                  = params.m_Window;
        m_BaseContext.m_DisableDepthStencil     = params.m_DisableDepthStencil;
        m_SwapInterval                          = params.m_SwapInterval;
        m_JobContext                            = params.m_JobContext;
        m_ResourceRetirementQueue               = new ResourceRetirementQueue<MetalResourceToDestroy>();

        assert(dmPlatform::GetWindowStateParam(m_BaseContext.m_Window, WINDOW_STATE_OPENED));

        if (m_BaseContext.m_DefaultTextureMinFilter == TEXTURE_FILTER_DEFAULT)
            m_BaseContext.m_DefaultTextureMinFilter = TEXTURE_FILTER_LINEAR;
        if (m_BaseContext.m_DefaultTextureMagFilter == TEXTURE_FILTER_DEFAULT)
            m_BaseContext.m_DefaultTextureMagFilter = TEXTURE_FILTER_LINEAR;

        DM_STATIC_ASSERT(sizeof(m_BaseContext.m_TextureFormatSupport) * 8 >= TEXTURE_FORMAT_COUNT, Invalid_Struct_Size );
    }

    static void ResetRenderEncoderStateCache(MetalContext* context)
    {
        context->m_CurrentPipeline = 0;
        memset(context->m_CurrentVertexArgumentBuffer, 0, sizeof(context->m_CurrentVertexArgumentBuffer));
        memset(context->m_CurrentVertexArgumentBufferOffset, 0, sizeof(context->m_CurrentVertexArgumentBufferOffset));
        memset(context->m_CurrentFragmentArgumentBuffer, 0, sizeof(context->m_CurrentFragmentArgumentBuffer));
        memset(context->m_CurrentFragmentArgumentBufferOffset, 0, sizeof(context->m_CurrentFragmentArgumentBufferOffset));
        memset(context->m_CurrentVertexBufferBindings, 0, sizeof(context->m_CurrentVertexBufferBindings));
        memset(context->m_CurrentVertexBufferBindingOffsets, 0, sizeof(context->m_CurrentVertexBufferBindingOffsets));
        context->m_RenderUsedResourceCount = 0;
        memset(context->m_RenderUsedResources, 0, sizeof(context->m_RenderUsedResources));
        memset(context->m_RenderUsedResourceUsage, 0, sizeof(context->m_RenderUsedResourceUsage));
    }

    static void ResetComputeEncoderStateCache(MetalContext* context)
    {
        context->m_ComputeUsedResourceCount = 0;
        memset(context->m_ComputeUsedResources, 0, sizeof(context->m_ComputeUsedResources));
        memset(context->m_ComputeUsedResourceUsage, 0, sizeof(context->m_ComputeUsedResourceUsage));
    }

    static void UseResourceCached(MetalContext* context, MTL::RenderCommandEncoder* encoder, MTL::Resource* resource, MTL::ResourceUsage usage)
    {
        if (!resource)
        {
            return;
        }

        for (uint16_t i = 0; i < context->m_RenderUsedResourceCount; ++i)
        {
            if (context->m_RenderUsedResources[i] != resource)
            {
                continue;
            }

            const MTL::ResourceUsage current_usage = context->m_RenderUsedResourceUsage[i];
            if ((current_usage & usage) == usage)
            {
                return;
            }

            const MTL::ResourceUsage merged_usage = (MTL::ResourceUsage)(current_usage | usage);
            encoder->useResource(resource, merged_usage);
            context->m_RenderUsedResourceUsage[i] = merged_usage;
            return;
        }

        encoder->useResource(resource, usage);
        if (context->m_RenderUsedResourceCount < MAX_ENCODER_RESOURCE_CACHE)
        {
            const uint16_t index = context->m_RenderUsedResourceCount++;
            context->m_RenderUsedResources[index] = resource;
            context->m_RenderUsedResourceUsage[index] = usage;
        }
    }

    static void UseResourceCached(MetalContext* context, MTL::ComputeCommandEncoder* encoder, MTL::Resource* resource, MTL::ResourceUsage usage)
    {
        if (!resource)
        {
            return;
        }

        for (uint16_t i = 0; i < context->m_ComputeUsedResourceCount; ++i)
        {
            if (context->m_ComputeUsedResources[i] != resource)
            {
                continue;
            }

            const MTL::ResourceUsage current_usage = context->m_ComputeUsedResourceUsage[i];
            if ((current_usage & usage) == usage)
            {
                return;
            }

            const MTL::ResourceUsage merged_usage = (MTL::ResourceUsage)(current_usage | usage);
            encoder->useResource(resource, merged_usage);
            context->m_ComputeUsedResourceUsage[i] = merged_usage;
            return;
        }

        encoder->useResource(resource, usage);
        if (context->m_ComputeUsedResourceCount < MAX_ENCODER_RESOURCE_CACHE)
        {
            const uint16_t index = context->m_ComputeUsedResourceCount++;
            context->m_ComputeUsedResources[index] = resource;
            context->m_ComputeUsedResourceUsage[index] = usage;
        }
    }

    static inline MTL::LoadAction MetalLoadAction(AttachmentOp op)
    {
        switch (op)
        {
            case ATTACHMENT_OP_LOAD:      return MTL::LoadActionLoad;
            case ATTACHMENT_OP_CLEAR:     return MTL::LoadActionClear;
            case ATTACHMENT_OP_DONT_CARE: return MTL::LoadActionDontCare;
            default:                      return MTL::LoadActionLoad;
        }
    }

    static void ReleaseMetalPipeline(MetalPipeline* pipeline)
    {
        if (pipeline->m_RenderPipelineState)
        {
            pipeline->m_RenderPipelineState->release();
            pipeline->m_RenderPipelineState = 0;
        }
        if (pipeline->m_DepthStencilState)
        {
            pipeline->m_DepthStencilState->release();
            pipeline->m_DepthStencilState = 0;
        }
        if (pipeline->m_ComputePipelineState)
        {
            pipeline->m_ComputePipelineState->release();
            pipeline->m_ComputePipelineState = 0;
        }
    }

    // Count only owned storage. The drawable and the main target's aliases
    // are borrowed. A retired resource stays live until the frame releases it.
    static void TrackMetalAllocation(MetalContext* context, MTL::Resource* resource, MemoryType type)
    {
        MemoryTracker& memory = context->m_BaseContext.m_Memory;
        if (memory.m_Enabled && resource)
        {
            memory.Add(type, (int64_t) resource->allocatedSize());
        }
    }

    static void ReleaseMetalAllocation(MetalContext* context, MTL::Resource* resource, MemoryType type)
    {
        MemoryTracker& memory = context->m_BaseContext.m_Memory;
        if (memory.m_Enabled)
        {
            memory.Add(type, -(int64_t) resource->allocatedSize());
        }

        resource->release();
    }

    static void ReleaseMetalDeviceBuffer(MetalContext* context, MetalDeviceBuffer* device_buffer)
    {
        if (device_buffer->m_Buffer)
        {
            ReleaseMetalAllocation(context, device_buffer->m_Buffer, device_buffer->m_MemoryType);
            device_buffer->m_Buffer = 0;
        }
        device_buffer->m_Base.m_Size = 0;
        device_buffer->m_Destroyed = 0;
    }

    static void ReleaseMetalTexture(MetalContext* context, MetalTexture*& texture)
    {
        if (!texture)
        {
            return;
        }
        if (texture->m_Texture)
        {
            ReleaseMetalAllocation(context, texture->m_Texture, texture->m_MemoryType);
            texture->m_Texture = 0;
        }
        delete texture;
        texture = 0;
    }

    static HContext MetalNewContext(const ContextParams& params)
    {
        if (!g_MetalContext)
        {
            g_MetalContext = new MetalContext(params);
            g_MetalContext->m_BaseContext.m_Memory.Initialize();

            if (MetalInitialize(g_MetalContext))
            {
                return (HContext) g_MetalContext;
            }

            DeleteContext((HContext) g_MetalContext);
        }
        return 0x0;
    }

    static HContext MetalGetContext()
    {
        return (HContext) g_MetalContext;
    }

    static inline MetalFrameResource& GetCurrentFrameResource(MetalContext* context)
    {
        return context->m_FrameResources[context->m_CurrentFrameInFlight];
    }

    static bool MetalIsSupported()
    {
        return true;
    }

    template <typename T>
    static void DestroyResourceDeferred(MetalContext* context, T* resource)
    {
        if (resource == 0x0 || resource->m_Destroyed)
        {
            return;
        }

        MetalResourceToDestroy resource_to_destroy = {};
        resource_to_destroy.m_ResourceType = resource->GetType();

        switch(resource_to_destroy.m_ResourceType)
        {
            case RESOURCE_TYPE_DEVICE_BUFFER:
                {
                    resource_to_destroy.m_MemoryType = ((MetalDeviceBuffer*) resource)->m_MemoryType;
                    resource_to_destroy.m_DeviceBuffer = ((MetalDeviceBuffer*) resource)->m_Buffer;
                    if (resource_to_destroy.m_DeviceBuffer == 0x0)
                    {
                        return;
                    }
                } break;
            case RESOURCE_TYPE_TEXTURE:
                {
                    resource_to_destroy.m_MemoryType = ((MetalTexture*) resource)->m_MemoryType;
                    resource_to_destroy.m_Texture = ((MetalTexture*) resource)->m_Texture;
                    if (resource_to_destroy.m_Texture == 0x0)
                    {
                        return;
                    }
                } break;
            case RESOURCE_TYPE_PROGRAM:
            case RESOURCE_TYPE_RENDER_TARGET:
                break;
            default:
                assert(0);
                break;
        }

        // Updates can happen before BeginFrame waits for a free slot. Keep these
        // retirements separate from the snapshot being drained by its callback.
        context->m_ResourceRetirementQueue->Push(resource_to_destroy);
        resource->m_Destroyed = 1;
    }

    void MetalFlushResourcesToDestroy(MetalContext* context, MetalResourcesToDestroyList* resource_list)
    {
        // Synchronize the completion thread's snapshot access with TakePending().
        DM_MUTEX_SCOPED_LOCK(context->m_ResourceRetirementQueue->m_Mutex);
        if (resource_list->Size() > 0)
        {
            for (uint32_t i = 0; i < resource_list->Size(); ++i)
            {
                switch(resource_list->Begin()[i].m_ResourceType)
                {
                    case RESOURCE_TYPE_DEVICE_BUFFER:
                        ReleaseMetalAllocation(context, resource_list->Begin()[i].m_DeviceBuffer, resource_list->Begin()[i].m_MemoryType);
                        break;
                    case RESOURCE_TYPE_TEXTURE:
                        ReleaseMetalAllocation(context, resource_list->Begin()[i].m_Texture, resource_list->Begin()[i].m_MemoryType);
                        break;
                    case RESOURCE_TYPE_PROGRAM:
                    case RESOURCE_TYPE_RENDER_TARGET:
                        break;
                    default:
                        //assert(0);
                        break;
                }
            }

            resource_list->SetSize(0);
        }
    }

    static void MetalDeleteTextureInternal(MetalContext* context, MetalTexture* texture)
    {
        if (!texture)
        {
            return;
        }
        DestroyResourceDeferred(context, texture);
        delete texture;
    }

    static void MetalDeleteTextureAsync(MetalContext* context, HTexture texture)
    {
        DM_MUTEX_SCOPED_LOCK(context->m_BaseContext.m_AssetHandleContainerMutex);
        MetalDeleteTextureInternal(context, GetAssetFromContainer<MetalTexture>(context->m_BaseContext.m_AssetHandleContainer, texture));
        context->m_BaseContext.m_AssetHandleContainer.Release(texture);
    }

    static void MetalPostDeleteTextures(MetalContext* context, bool force_delete)
    {
        if (force_delete)
        {
            uint32_t size = context->m_SetTextureAsyncState.m_PostDeleteTextures.Size();
            for (uint32_t i = 0; i < size; ++i)
            {
                MetalDeleteTextureAsync(context, context->m_SetTextureAsyncState.m_PostDeleteTextures[i]);
            }
            context->m_SetTextureAsyncState.m_PostDeleteTextures.SetSize(0);
            return;
        }

        uint32_t i = 0;
        while (i < context->m_SetTextureAsyncState.m_PostDeleteTextures.Size())
        {
            HTexture texture = context->m_SetTextureAsyncState.m_PostDeleteTextures[i];
            if (!(dmGraphics::GetTextureStatusFlags((HContext) context, texture) & dmGraphics::TEXTURE_STATUS_DATA_PENDING))
            {
                MetalDeleteTextureAsync(context, texture);
                context->m_SetTextureAsyncState.m_PostDeleteTextures.EraseSwap(i);
            }
            else
            {
                ++i;
            }
        }
    }

    static void MetalStopAsyncProcessing(MetalContext* context)
    {
        if (!context->m_AsyncProcessingSupport)
        {
            dmAtomicStore32(&context->m_DeleteContextRequested, 1);
            return;
        }

        {
            // Serialize shutdown with MetalSetTextureAsync(). If an upload wins
            // this lock, it increments the pending count before shutdown can
            // observe it. If shutdown wins, no more uploads can be queued.
            DM_MUTEX_SCOPED_LOCK(context->m_BaseContext.m_AssetHandleContainerMutex);

            if (dmAtomicGet32(&context->m_DeleteContextRequested))
            {
                return;
            }

            dmAtomicStore32(&context->m_DeleteContextRequested, 1);
        }

        // Completion callbacks own entries in m_SetTextureAsyncState and still
        // reference this context. Drain them on the main thread before teardown.
        // Tracking accepted uploads instead of queue order also supports job
        // systems with zero or multiple workers.
        while (dmAtomicGet32(&context->m_PendingAsyncTextureJobs))
        {
            JobSystemUpdate(context->m_JobContext, 0);
            dmTime::Sleep(100);
        }
    }

    static void MetalDeleteContext(HContext _context)
    {
        assert(_context);
        if (g_MetalContext)
        {
            MetalContext* context = (MetalContext*) _context;
            MetalStopAsyncProcessing(context);

            // Completion callbacks release and clear their command buffers. Wait on
            // their final signal instead of reading those pointers concurrently.
            // An active, unsubmitted frame already owns one semaphore permit.
            for (uint32_t i = context->m_FrameBegun ? 1 : 0; i < context->m_NumFramesInFlight; ++i)
            {
                dispatch_semaphore_wait(context->m_FrameBoundarySemaphore, DISPATCH_TIME_FOREVER);
            }

            for (uint32_t i = 0; i < context->m_NumFramesInFlight; ++i)
            {
                MetalFrameResource& frame = context->m_FrameResources[i];

                MetalFlushResourcesToDestroy(context, frame.m_ResourcesToDestroy);
                ReleaseMetalDeviceBuffer(context, &frame.m_ConstantScratchBuffer.m_DeviceBuffer);
                for (uint32_t j = 0; j < frame.m_ArgumentBufferPool.m_ScratchBufferPool.Size(); ++j)
                {
                    ReleaseMetalDeviceBuffer(context, &frame.m_ArgumentBufferPool.m_ScratchBufferPool[j].m_DeviceBuffer);
                }

                if (frame.m_RenderCommandEncoder)
                {
                    frame.m_RenderCommandEncoder->release();
                    frame.m_RenderCommandEncoder = 0;
                }

                if (frame.m_CommandBuffer)
                {
                    frame.m_CommandBuffer->release();
                    frame.m_CommandBuffer = 0;
                }

                if (frame.m_Drawable)
                {
                    frame.m_Drawable->release();
                    frame.m_Drawable = 0;
                }

                if (frame.m_MSAAColorTexture)
                {
                    ReleaseMetalAllocation(context, frame.m_MSAAColorTexture, MEMORY_TYPE_RENDER_TARGET);
                }

                if (frame.m_MSAADepthTexture)
                {
                    ReleaseMetalAllocation(context, frame.m_MSAADepthTexture, MEMORY_TYPE_RENDER_TARGET);
                }

                delete frame.m_ResourcesToDestroy;
                frame.m_ResourcesToDestroy = 0;

                if (frame.m_AutoReleasePool)
                {
                    frame.m_AutoReleasePool->release();
                    frame.m_AutoReleasePool = 0;
                }
            }

            if (context->m_AsyncProcessingSupport)
            {
                MetalPostDeleteTextures(context, true);
                ResetSetTextureAsyncState(context->m_SetTextureAsyncState);
            }

            // Deletes after the last Flip (including asynchronous texture cleanup)
            // still need releasing even though no further frame will be submitted.
            MetalResourcesToDestroyList pending_resources;
            context->m_ResourceRetirementQueue->TakePending(pending_resources);
            MetalFlushResourcesToDestroy(context, &pending_resources);
            delete context->m_ResourceRetirementQueue;
            if (context->m_FrameBoundarySemaphore)
            {
                // Balance all acquired permits before disposing the semaphore.
                for (uint32_t i = 0; i < context->m_NumFramesInFlight; ++i)
                {
                    dispatch_semaphore_signal(context->m_FrameBoundarySemaphore);
                }
                dispatch_release(context->m_FrameBoundarySemaphore);
            }

            context->m_PipelineCache.Iterate(static_cast<void (*)(MetalContext*, const unsigned long long*, MetalPipeline*)>([](MetalContext*, const unsigned long long*, MetalPipeline* value) {
                ReleaseMetalPipeline(value);
            }), context);
            context->m_ClearData.m_PipelineCache.Iterate(static_cast<void (*)(MetalContext*, const unsigned long long*, MetalPipeline*)>([](MetalContext*, const unsigned long long*, MetalPipeline* value) {
                ReleaseMetalPipeline(value);
            }), context);
            for (uint32_t i = 0; i < context->m_ClearData.m_ClearShaderPermutations.Size(); ++i)
            {
                MetalClearData::ClearShader& shader = context->m_ClearData.m_ClearShaderPermutations[i];
                if (shader.m_VsFunction)
                {
                    shader.m_VsFunction->release();
                    shader.m_VsFunction = 0;
                }
                if (shader.m_FsFunction)
                {
                    shader.m_FsFunction->release();
                    shader.m_FsFunction = 0;
                }
            }

            ReleaseMetalTexture(context, context->m_DefaultTexture2D);
            ReleaseMetalTexture(context, context->m_DefaultTexture3D);
            ReleaseMetalTexture(context, context->m_DefaultTexture2DArray);
            ReleaseMetalTexture(context, context->m_DefaultTextureCubeMap);
            ReleaseMetalTexture(context, context->m_DefaultTexture2D32UI);
            ReleaseMetalTexture(context, context->m_DefaultStorageImage2D);

            for (uint32_t i = 0; i < context->m_TextureSamplers.Size(); ++i)
            {
                if (context->m_TextureSamplers[i].m_Sampler)
                {
                    context->m_TextureSamplers[i].m_Sampler->release();
                    context->m_TextureSamplers[i].m_Sampler = 0;
                }
            }

            if (context->m_MainDepthStencilTexture)
            {
                ReleaseMetalAllocation(context, context->m_MainDepthStencilTexture, MEMORY_TYPE_RENDER_TARGET);
                context->m_MainDepthStencilTexture = 0;
            }

            MetalRenderTarget* main_rt = GetAssetFromContainer<MetalRenderTarget>(context->m_BaseContext.m_AssetHandleContainer, context->m_MainRenderTarget);
            if (main_rt)
            {
                for (uint32_t i = 0; i < MAX_BUFFER_COLOR_ATTACHMENTS; ++i)
                {
                    if (main_rt->m_TextureColor[i])
                    {
                        MetalTexture* texture = GetAssetFromContainer<MetalTexture>(context->m_BaseContext.m_AssetHandleContainer, main_rt->m_TextureColor[i]);
                        delete texture;
                        context->m_BaseContext.m_AssetHandleContainer.Release(main_rt->m_TextureColor[i]);
                    }
                }
                if (main_rt->m_TextureDepthStencil)
                {
                    MetalTexture* texture = GetAssetFromContainer<MetalTexture>(context->m_BaseContext.m_AssetHandleContainer, main_rt->m_TextureDepthStencil);
                    delete texture;
                    context->m_BaseContext.m_AssetHandleContainer.Release(main_rt->m_TextureDepthStencil);
                }

                delete main_rt;
                context->m_BaseContext.m_AssetHandleContainer.Release(context->m_MainRenderTarget);
                context->m_MainRenderTarget = 0;
            }

            context->m_Device->release();
            context->m_CommandQueue->release();

            if (context->m_BaseContext.m_AssetHandleContainerMutex)
            {
                dmMutex::Delete(context->m_BaseContext.m_AssetHandleContainerMutex);
                context->m_BaseContext.m_AssetHandleContainerMutex = 0;
            }

            delete (MetalContext*) context;
            g_MetalContext = 0x0;
        }
    }

    static inline MTL::ResourceOptions GetResourceOptions(MTL::StorageMode storageMode)
    {
        switch (storageMode)
        {
            case MTL::StorageModePrivate:
                return MTL::ResourceStorageModePrivate | MTL::ResourceCPUCacheModeDefaultCache;
            case MTL::StorageModeManaged:
                return MTL::ResourceStorageModeManaged | MTL::ResourceCPUCacheModeDefaultCache;
            case MTL::StorageModeShared:
            default:
                return MTL::ResourceStorageModeShared | MTL::ResourceCPUCacheModeDefaultCache;
        }
    }

    static bool DeviceBufferUploadHelper(MetalContext* context, const void* data, uint32_t size, uint32_t offset, MetalDeviceBuffer* device_buffer)
    {
        if (size == 0)
        {
            return true;
        }

        if (device_buffer->m_Destroyed || device_buffer->m_Buffer == 0x0)
        {
            device_buffer->m_Buffer = context->m_Device->newBuffer(size, GetResourceOptions(device_buffer->m_StorageMode));
            if (!device_buffer->m_Buffer)
            {
                return false;
            }
            TrackMetalAllocation(context, device_buffer->m_Buffer, device_buffer->m_MemoryType);
            device_buffer->m_Base.m_Size = size;
            device_buffer->m_Destroyed = 0;
        }

        uint8_t* dst = reinterpret_cast<uint8_t*>(device_buffer->m_Buffer->contents()) + offset;
        if (data == 0)
        {
            memset(dst, 0, (size_t) size);
        }
        else
        {
            memcpy(dst, data, size);
        }

        return true;
    }

    void MetalConstantScratchBuffer::EnsureSize(const MetalContext* context, uint32_t size)
    {
        if (!CanAllocate(size))
        {
            const uint32_t current_size = m_DeviceBuffer.m_Base.m_Size;
            const uint32_t needed_size  = m_MappedDataCursor + size;
            const uint32_t new_size     = dmMath::Max(current_size ? current_size * 2 : needed_size, needed_size);
            DestroyResourceDeferred((MetalContext*) context, &m_DeviceBuffer);
            DeviceBufferUploadHelper((MetalContext*) context, 0, new_size, 0, &m_DeviceBuffer);
            Rewind();
        }
    }

    void MetalArgumentBufferPool::Initialize(const MetalContext* context, uint32_t size_per_buffer)
    {
        m_ScratchBufferIndex = 0;
        m_SizePerBuffer      = size_per_buffer;

        AddBuffer(context);
    }

    void MetalArgumentBufferPool::AddBuffer(const MetalContext* context)
    {
        MetalConstantScratchBuffer buffer = {};
        buffer.m_DeviceBuffer.m_StorageMode = MTL::StorageModeShared;
        buffer.m_DeviceBuffer.m_MemoryType = MEMORY_TYPE_UNIFORM_BUFFER;
        buffer.EnsureSize(context, m_SizePerBuffer);
        m_ScratchBufferPool.OffsetCapacity(1);
        m_ScratchBufferPool.Push(buffer);
    }

    MetalConstantScratchBuffer* MetalArgumentBufferPool::Allocate(const MetalContext* context, uint32_t size, uint32_t alignment)
    {
        MetalConstantScratchBuffer* current = Get();
        uint32_t                    padding = DM_ALIGN(current->m_MappedDataCursor, alignment) - current->m_MappedDataCursor;

        if (!current->CanAllocate(padding + size))
        {
            m_ScratchBufferIndex++;
            if (m_ScratchBufferIndex >= m_ScratchBufferPool.Size())
            {
                AddBuffer(context);
            }
            current = Get();
            current->EnsureSize(context, size);
            padding = 0;
        }

        current->Advance(padding);
        return current;
    }

    MetalArgumentBinding MetalArgumentBufferPool::Bind(const MetalContext* context, MTL::ArgumentEncoder* encoder)
    {
        // Argument buffers use the constant address space and must satisfy both alignment requirements.
        uint32_t alignment = dmMath::Max((uint32_t) encoder->alignment(), UNIFORM_BUFFER_ALIGNMENT);
        uint32_t encode_size_aligned = DM_ALIGN(encoder->encodedLength(), alignment);
        assert(encode_size_aligned > 0);

        MetalConstantScratchBuffer* current = Allocate(context, encode_size_aligned, alignment);

        MetalArgumentBinding arg_binding = {};
        arg_binding.m_Buffer = current->m_DeviceBuffer.m_Buffer;
        arg_binding.m_Offset = current->m_MappedDataCursor;

        encoder->setArgumentBuffer(current->m_DeviceBuffer.m_Buffer, current->m_MappedDataCursor);
        current->Advance(encode_size_aligned);

        return arg_binding;
    }

    static void SetupMainRenderTarget(MetalContext* context)
    {
        // Initialize the dummy rendertarget for the main framebuffer
        // The m_Framebuffer construct will be rotated sequentially
        // with the framebuffer objects created per swap chain.

        MetalRenderTarget* rt = GetAssetFromContainer<MetalRenderTarget>(context->m_BaseContext.m_AssetHandleContainer, context->m_MainRenderTarget);
        if (rt == 0x0)
        {
            rt                          = new MetalRenderTarget(DM_RENDERTARGET_BACKBUFFER_ID);
            context->m_MainRenderTarget = StoreAssetInContainer(context->m_BaseContext.m_AssetHandleContainer, rt, ASSET_TYPE_RENDER_TARGET);
            MetalTexture* color         = new MetalTexture();
            memset(color, 0, sizeof(MetalTexture));
            rt->m_TextureColor[0]       = StoreAssetInContainer(context->m_BaseContext.m_AssetHandleContainer, color, ASSET_TYPE_TEXTURE);
            if (!context->m_BaseContext.m_DisableDepthStencil)
            {
                MetalTexture* depth = new MetalTexture();
                memset(depth, 0, sizeof(MetalTexture));
                rt->m_TextureDepthStencil = StoreAssetInContainer(context->m_BaseContext.m_AssetHandleContainer, depth, ASSET_TYPE_TEXTURE);
            }
        }

        rt->m_Base.m_TextureColor[0]      = rt->m_TextureColor[0];
        rt->m_Base.m_TextureDepthStencil  = rt->m_TextureDepthStencil;
        rt->m_Base.m_ColorAttachmentCount = 1;
        rt->m_ColorFormat[0]              = MTL::PixelFormatBGRA8Unorm;
        rt->m_DepthStencilFormat          = context->m_BaseContext.m_DisableDepthStencil ? MTL::PixelFormatInvalid : MTL::PixelFormatDepth32Float_Stencil8;
        rt->m_ColorAttachmentCount        = 1;
        rt->m_ColorBufferLoadOps[0] = ATTACHMENT_OP_CLEAR;
        rt->m_ColorBufferStoreOps[0] = ATTACHMENT_OP_STORE;
        rt->m_ColorAttachmentClearValue[0][0] = 0.0f;
        rt->m_ColorAttachmentClearValue[0][1] = 0.0f;
        rt->m_ColorAttachmentClearValue[0][2] = 0.0f;
        rt->m_ColorAttachmentClearValue[0][3] = 1.0f;
        rt->m_DepthClearValue = 1.0f;
        rt->m_StencilClearValue = 0;
    }

    static void SetupSupportedTextureFormats(MetalContext* context)
    {
        // PVRTC is always supported on Apple GPUs
        SetContextTextureFormatSupported(&context->m_BaseContext, TEXTURE_FORMAT_RGB_PVRTC_2BPPV1);
        SetContextTextureFormatSupported(&context->m_BaseContext, TEXTURE_FORMAT_RGB_PVRTC_4BPPV1);
        SetContextTextureFormatSupported(&context->m_BaseContext, TEXTURE_FORMAT_RGBA_PVRTC_2BPPV1);
        SetContextTextureFormatSupported(&context->m_BaseContext, TEXTURE_FORMAT_RGBA_PVRTC_4BPPV1);

        // ETC2 support
        if (context->m_Device->supportsFamily(MTL::GPUFamilyApple3))  // A8+ class
        {
            SetContextTextureFormatSupported(&context->m_BaseContext, TEXTURE_FORMAT_RGB_ETC1);
            SetContextTextureFormatSupported(&context->m_BaseContext, TEXTURE_FORMAT_RGBA_ETC2);
        }

        // 2D ASTC is supported from Apple2, including the iOS simulator.
        if (context->m_Device->supportsFamily(MTL::GPUFamilyApple2))
        {
            context->m_ASTCSupport = 1;
            // This feature also gates 3D textures, which require Apple3.
            context->m_ASTCArrayTextureSupport = context->m_Device->supportsFamily(MTL::GPUFamilyApple3);
            SetContextASTCTextureFormatsSupported(&context->m_BaseContext);
        }

        // Common uncompressed formats
        TextureFormat base_formats[] = {
            TEXTURE_FORMAT_LUMINANCE,
            TEXTURE_FORMAT_LUMINANCE_ALPHA,
            TEXTURE_FORMAT_RGBA,
            TEXTURE_FORMAT_RGB16F,
            TEXTURE_FORMAT_RGB32F,
            TEXTURE_FORMAT_RGBA16F,
            TEXTURE_FORMAT_RGBA32F,
            TEXTURE_FORMAT_R16F,
            TEXTURE_FORMAT_R32F,
            TEXTURE_FORMAT_RG16F,
            TEXTURE_FORMAT_RG32F,
            TEXTURE_FORMAT_RGBA32UI,
            TEXTURE_FORMAT_BGRA8U,
            TEXTURE_FORMAT_R32UI,
        };

        for (uint32_t i = 0; i < DM_ARRAY_SIZE(base_formats); ++i)
        {
            SetContextTextureFormatSupported(&context->m_BaseContext, base_formats[i]);
        }

        // RGB isn't supported as a texture format, but we still need to supply it to the engine
        // Later in the vulkan pipeline when the texture is created, we will convert it internally to RGBA
        SetContextTextureFormatSupported(&context->m_BaseContext, TEXTURE_FORMAT_RGB);

        // Render-target creation scripts rely on these being available from the graphics namespace.
        SetContextTextureFormatSupported(&context->m_BaseContext, TEXTURE_FORMAT_DEPTH);
        SetContextTextureFormatSupported(&context->m_BaseContext, TEXTURE_FORMAT_STENCIL);

        // The packed 16-bit formats were added to macOS Metal in 11.0 and
        // have been available on iOS since 8.0.
#if defined(DM_PLATFORM_MACOS)
        if (@available(macOS 11.0, *))
#endif
        {
            SetContextTextureFormatSupported(&context->m_BaseContext, TEXTURE_FORMAT_RGB_16BPP);
            SetContextTextureFormatSupported(&context->m_BaseContext, TEXTURE_FORMAT_RGBA_16BPP);
        }

#if defined(DM_PLATFORM_MACOS)
        if (context->m_Device->supportsBCTextureCompression())
        {
            SetContextTextureFormatSupported(&context->m_BaseContext, TEXTURE_FORMAT_RGB_BC1);
            SetContextTextureFormatSupported(&context->m_BaseContext, TEXTURE_FORMAT_RGBA_BC3);
            SetContextTextureFormatSupported(&context->m_BaseContext, TEXTURE_FORMAT_R_BC4);
            SetContextTextureFormatSupported(&context->m_BaseContext, TEXTURE_FORMAT_RG_BC5);
            SetContextTextureFormatSupported(&context->m_BaseContext, TEXTURE_FORMAT_RGBA_BC7);
        }
#endif
    }

    static MTL::Texture* CreateMSAATexture(MetalContext* ctx, uint32_t width, uint32_t height, MTL::PixelFormat fmt, uint32_t sampleCount)
    {
        assert(sampleCount > 1);
        MTL::TextureDescriptor* desc = MTL::TextureDescriptor::alloc()->init();
        desc->setTextureType(MTL::TextureType2DMultisample);
        desc->setPixelFormat(fmt);
        desc->setWidth(width);
        desc->setHeight(height);
        desc->setSampleCount(sampleCount);
        desc->setStorageMode(MTL::StorageModePrivate);
        desc->setUsage(MTL::TextureUsageRenderTarget);

        MTL::Texture* t = ctx->m_Device->newTexture(desc);
        TrackMetalAllocation(ctx, t, MEMORY_TYPE_RENDER_TARGET);
        desc->release();
        return t;
    }

    static MTL::Texture* CreateMainDepthStencilTexture(MetalContext* context, uint32_t width, uint32_t height)
    {
        MTL::TextureDescriptor* desc = MTL::TextureDescriptor::texture2DDescriptor(
            MTL::PixelFormatDepth32Float_Stencil8,
            width,
            height,
            false
        );

        desc->setStorageMode(MTL::StorageModePrivate);
        desc->setUsage(MTL::TextureUsageRenderTarget);
        MTL::Texture* texture = context->m_Device->newTexture(desc);
        TrackMetalAllocation(context, texture, MEMORY_TYPE_RENDER_TARGET);
        return texture;
    }

    static void SetMainRenderTargetSize(MetalContext* context, uint32_t width, uint32_t height)
    {
        MetalRenderTarget* main_rt = GetAssetFromContainer<MetalRenderTarget>(context->m_BaseContext.m_AssetHandleContainer, context->m_MainRenderTarget);
        main_rt->m_Width = width;
        main_rt->m_Height = height;
        main_rt->m_Scissor = {0, 0, width, height};
        main_rt->m_Base.m_ColorTextureParams[0].m_Width = width;
        main_rt->m_Base.m_ColorTextureParams[0].m_Height = height;
        main_rt->m_DepthStencilTextureParams.m_Width = width;
        main_rt->m_DepthStencilTextureParams.m_Height = height;
        main_rt->m_Base.m_DepthStencilTextureParams.m_Width = width;
        main_rt->m_Base.m_DepthStencilTextureParams.m_Height = height;
        context->m_ScissorChanged = true;
    }

#if defined(DM_PLATFORM_IOS)
    static UIView* ResolveNativeView(MetalContext* context)
    {
        UIView* native_view = (UIView*) dmGraphics::GetNativeiOSUIView();
        if (!native_view)
        {
            UIWindow* native_window = (UIWindow*) dmGraphics::GetNativeiOSUIWindow();
            native_view = native_window.rootViewController.view;
        }
        if (native_view && context)
        {
            context->m_View = native_view;
        }
        return native_view;
    }

    static bool GetDrawableSizeFromView(UIView* view, uint32_t* width, uint32_t* height)
    {
        if (!view)
        {
            return false;
        }

        CGSize view_size = view.bounds.size;
        CGFloat scale = view.contentScaleFactor;
        if (view_size.width <= 0.0f || view_size.height <= 0.0f)
        {
            view_size = [UIScreen mainScreen].bounds.size;
            scale = [UIScreen mainScreen].scale;
        }

        const uint32_t view_width = (uint32_t)(view_size.width * scale + 0.5f);
        const uint32_t view_height = (uint32_t)(view_size.height * scale + 0.5f);
        if (view_width == 0 || view_height == 0)
        {
            return false;
        }

        *width = view_width;
        *height = view_height;
        return true;
    }
#endif

    static void GetDrawableSize(MetalContext* context, uint32_t* width, uint32_t* height)
    {
        *width = dmPlatform::GetWindowWidth(context->m_BaseContext.m_Window);
        *height = dmPlatform::GetWindowHeight(context->m_BaseContext.m_Window);

#if defined(DM_PLATFORM_IOS)
        if (*width == 0 || *height == 0)
        {
            UIView* native_view = ResolveNativeView(context);
            GetDrawableSizeFromView(native_view, width, height);
        }
#endif

        if (*width == 0)
        {
            *width = context->m_BaseContext.m_Width;
        }
        if (*height == 0)
        {
            *height = context->m_BaseContext.m_Height;
        }
        if (*width == 0)
        {
            *width = 1;
        }
        if (*height == 0)
        {
            *height = 1;
        }
    }

    static void ResizeMainFramebufferResources(MetalContext* context, uint32_t width, uint32_t height)
    {
        MetalRenderTarget* main_rt = GetAssetFromContainer<MetalRenderTarget>(context->m_BaseContext.m_AssetHandleContainer, context->m_MainRenderTarget);
        if (main_rt->m_Width == width && main_rt->m_Height == height &&
            (context->m_BaseContext.m_DisableDepthStencil || context->m_MainDepthStencilTexture))
        {
            SetMainRenderTargetSize(context, width, height);
            return;
        }

        if (!context->m_BaseContext.m_DisableDepthStencil)
        {
            if (context->m_MainDepthStencilTexture)
            {
                ReleaseMetalAllocation(context, context->m_MainDepthStencilTexture, MEMORY_TYPE_RENDER_TARGET);
            }

            context->m_MainDepthStencilTexture = CreateMainDepthStencilTexture(context, width, height);
        }

        if (context->m_MSAASampleCount > 1)
        {
            for (uint32_t i = 0; i < context->m_NumFramesInFlight; ++i)
            {
                MetalFrameResource& frame = context->m_FrameResources[i];
                if (frame.m_MSAAColorTexture)
                {
                    ReleaseMetalAllocation(context, frame.m_MSAAColorTexture, MEMORY_TYPE_RENDER_TARGET);
                }
                if (frame.m_MSAADepthTexture)
                {
                    ReleaseMetalAllocation(context, frame.m_MSAADepthTexture, MEMORY_TYPE_RENDER_TARGET);
                }
                frame.m_MSAAColorTexture = CreateMSAATexture(context, width, height, MTL::PixelFormatBGRA8Unorm, context->m_MSAASampleCount);
                if (!context->m_BaseContext.m_DisableDepthStencil)
                {
                    frame.m_MSAADepthTexture = CreateMSAATexture(context, width, height, MTL::PixelFormatDepth32Float_Stencil8, context->m_MSAASampleCount);
                }
            }
        }

        SetMainRenderTargetSize(context, width, height);
    }

    static inline bool MetalFormatHasDepth(MTL::PixelFormat fmt)
    {
        switch (fmt)
        {
            case MTL::PixelFormatDepth16Unorm:
            case MTL::PixelFormatDepth32Float:
            case MTL::PixelFormatDepth24Unorm_Stencil8:
            case MTL::PixelFormatDepth32Float_Stencil8:
                return true;
            default:
                return false;
        }
    }

    static inline bool MetalFormatHasStencil(MTL::PixelFormat fmt)
    {
        switch (fmt)
        {
            case MTL::PixelFormatStencil8:
            case MTL::PixelFormatDepth24Unorm_Stencil8:
            case MTL::PixelFormatDepth32Float_Stencil8:
                return true;
            default:
                return false;
        }
    }

    static uint32_t MetalGetClosestSampleCount(MTL::Device* device, uint32_t requested)
    {
        const uint32_t sample_counts[] = { 64, 32, 16, 8, 4, 2 };
        for (uint32_t i = 0; i < DM_ARRAY_SIZE(sample_counts); ++i)
        {
            if (requested >= sample_counts[i] && device->supportsTextureSampleCount(sample_counts[i]))
            {
                return sample_counts[i];
            }
        }
        return 1;
    }

    static uint32_t MetalGetSupportedSampleCounts(MTL::Device* device)
    {
        const uint32_t sample_counts[] = { 1, 2, 4, 8, 16, 32, 64 };
        uint32_t supported_sample_counts = 1;
        for (uint32_t i = 1; i < DM_ARRAY_SIZE(sample_counts); ++i)
        {
            if (device->supportsTextureSampleCount(sample_counts[i]))
            {
                supported_sample_counts |= sample_counts[i];
            }
        }
        return supported_sample_counts;
    }

    // Clears requested after a render pass has started cannot use Metal load actions, so we
    // draw a fullscreen triangle that writes the requested clear values. The fragment output
    // interface is part of the Metal shader at compile time: depth/color outputs must
    // only exist for the clear operation that needs them. We therefore compile and cache the
    // small set of output permutations here, while GetOrCreateClearPipeline handles the larger
    // set of render-target-dependent pipeline variants such as formats, sample count and masks.
    static const MetalClearData::ClearShader* GetOrCreateClearShader(MetalContext* context, bool clear_color, bool clear_depth)
    {
        for (int i = 0; i < context->m_ClearData.m_ClearShaderPermutations.Size(); ++i)
        {
            MetalClearData::ClearShader* shader = &context->m_ClearData.m_ClearShaderPermutations[i];

            if (shader->m_ClearColor == clear_color &&
                shader->m_ClearDepth == clear_depth)
            {
                return shader;
            }
        }

        char header[512] = {};
        uint32_t header_offset = 0;

        if (clear_color)
        {
            header_offset += dmStrlCat(header, "#define CLEAR_COLOR\n", sizeof(header) - header_offset);
        }
        if (clear_depth)
        {
            header_offset += dmStrlCat(header, "#define CLEAR_DEPTH\n", sizeof(header) - header_offset);
        }

        static const char* body = R"(
            #include <metal_stdlib>
            using namespace metal;

            struct VSOut {
                float4 position [[position]];
            };

            // Fullscreen triangle
            vertex VSOut ClearVS(uint vid [[vertex_id]])
            {
                float2 positions[3] = {
                    float2(-1.0, -1.0),
                    float2(-1.0,  3.0),
                    float2( 3.0, -1.0)
                };

                VSOut out;
                out.position = float4(positions[vid], 0.0, 1.0);
                return out;
            }

            struct ClearParams
            {
                float4 clearColor;
                float  clearDepth;
            };

            #if defined(CLEAR_COLOR) || defined(CLEAR_DEPTH)
            struct ClearFSOutput
            {
            #ifdef CLEAR_COLOR
                float4 color [[color(0)]];
            #endif

            #ifdef CLEAR_DEPTH
                float depth [[depth(any)]];
            #endif
            };

            fragment ClearFSOutput ClearFS(constant ClearParams& params [[buffer(0)]])
            {
                ClearFSOutput out;
            #ifdef CLEAR_COLOR
                out.color = params.clearColor;
            #endif

            #ifdef CLEAR_DEPTH
                out.depth = params.clearDepth;
            #endif

                return out;
            }
            #else
            // Stencil uses fixed-function replacement, which also works before Apple5.
            fragment void ClearFS() {}
            #endif
            )";

        uint32_t header_size = strlen(header);
        uint32_t full_size = header_size + strlen(body) + 1;
        char* full_src = (char*)malloc(full_size);
        full_src[full_size - 1] = 0;
        memcpy(full_src, header, header_size);
        memcpy(full_src + header_size, body, strlen(body));

        NS::Error* error  = 0;
        MTL::Library* library = context->m_Device->newLibrary(NS::String::string(full_src, NS::StringEncoding::UTF8StringEncoding), 0, &error);
        free(full_src);

        if (error)
        {
            dmLogError("Failed to create Metal clear pipeline: %s", error ? error->localizedDescription()->utf8String() : "Unknown error");
            return 0;
        }
        MetalClearData::ClearShader shader = {};
        shader.m_ClearColor   = clear_color;
        shader.m_ClearDepth   = clear_depth;
        shader.m_VsFunction   = library->newFunction(NS::String::string("ClearVS", NS::StringEncoding::UTF8StringEncoding));
        shader.m_FsFunction   = library->newFunction(NS::String::string("ClearFS", NS::StringEncoding::UTF8StringEncoding));
        library->release();

        context->m_ClearData.m_ClearShaderPermutations.OffsetCapacity(1);
        context->m_ClearData.m_ClearShaderPermutations.Push(shader);

        return &context->m_ClearData.m_ClearShaderPermutations[context->m_ClearData.m_ClearShaderPermutations.Size() - 1];
    }

    static MetalPipeline* GetOrCreateClearPipeline(MetalContext* context, const MetalClearData::CacheKey& key)
    {
        HashState64 pipeline_hash_state;
        dmHashInit64(&pipeline_hash_state, false);
        dmHashUpdateBuffer64(&pipeline_hash_state, &key, sizeof(key));
        uint64_t hash = dmHashFinal64(&pipeline_hash_state);

        MetalPipeline* cached_pipeline = context->m_ClearData.m_PipelineCache.Get(hash);
        if (cached_pipeline)
        {
            return cached_pipeline;
        }

        const MetalClearData::ClearShader* clear_shader = GetOrCreateClearShader(context, key.m_ClearColor, key.m_ClearDepth);
        if (!clear_shader)
        {
            return 0;
        }

        // create descriptor
        MTL::RenderPipelineDescriptor* desc = MTL::RenderPipelineDescriptor::alloc()->init();

        // vertex + fragment
        desc->setVertexFunction(clear_shader->m_VsFunction);
        desc->setFragmentFunction(clear_shader->m_FsFunction);
        desc->setSampleCount(key.m_SampleCount);

        // color attachments
        for (size_t i = 0; i < key.m_ColorAttachmentCount; ++i)
        {
            MTL::RenderPipelineColorAttachmentDescriptor* ca = desc->colorAttachments()->object((uint32_t)i);
            ca->setPixelFormat(key.m_ColorFormats[i]);

            // apply write mask from key
            if (key.m_ColorWriteMaskBits & (1u << (uint32_t)i))
            {
                ca->setWriteMask(MTL::ColorWriteMaskAll);
            }
            else
            {
                ca->setWriteMask(MTL::ColorWriteMaskNone);
            }
        }

        // depth/stencil format (if RT has one)
        desc->setDepthAttachmentPixelFormat(MetalFormatHasDepth(key.m_DepthStencilFormat) ? key.m_DepthStencilFormat : MTL::PixelFormatInvalid);
        desc->setStencilAttachmentPixelFormat(MetalFormatHasStencil(key.m_DepthStencilFormat) ? key.m_DepthStencilFormat : MTL::PixelFormatInvalid);

        NS::Error* error = NULL;
        MetalPipeline pipeline = {};

        pipeline.m_RenderPipelineState = context->m_Device->newRenderPipelineState(desc, &error);
        desc->release();

        if (!pipeline.m_RenderPipelineState)
        {
            dmLogError("Failed to create Metal pipeline: %s", error ? error->localizedDescription()->utf8String() : "Unknown error");
            return 0;
        }

        MTL::DepthStencilDescriptor* desc_ds = MTL::DepthStencilDescriptor::alloc()->init();
        desc_ds->setDepthWriteEnabled(key.m_ClearDepth);
        desc_ds->setDepthCompareFunction(MTL::CompareFunctionAlways);

        if (key.m_ClearStencil)
        {
            MTL::StencilDescriptor* sd = MTL::StencilDescriptor::alloc()->init();
            sd->setStencilCompareFunction(MTL::CompareFunctionAlways);
            // Replace on pass so the reference value is written
            sd->setDepthFailureOperation(MTL::StencilOperationReplace);
            sd->setStencilFailureOperation(MTL::StencilOperationReplace);
            sd->setDepthStencilPassOperation(MTL::StencilOperationReplace);
            sd->setWriteMask(0xFF);
            desc_ds->setFrontFaceStencil(sd);
            desc_ds->setBackFaceStencil(sd);
            sd->release();
        }

        pipeline.m_DepthStencilState = context->m_Device->newDepthStencilState(desc_ds);
        desc_ds->release();

        if (!pipeline.m_DepthStencilState)
        {
            dmLogError("Failed to create Metal depth stencil state");
            pipeline.m_RenderPipelineState->release();
            return 0;
        }

        if (context->m_ClearData.m_PipelineCache.Full())
        {
            context->m_ClearData.m_PipelineCache.SetCapacity(16, context->m_ClearData.m_PipelineCache.Capacity() + 4);
        }

        context->m_ClearData.m_PipelineCache.Put(hash, pipeline);
        return context->m_ClearData.m_PipelineCache.Get(hash);
    }

    static inline MTL::SamplerAddressMode GetMetalSamplerAddressMode(TextureWrap wrap)
    {
        switch (wrap)
        {
            case TEXTURE_WRAP_CLAMP_TO_BORDER:
#if defined(DM_PLATFORM_IOS)
                // Clamp-to-border was added in iOS 14. Clamp-to-zero has the
                // same transparent-black behavior on older Metal targets.
                if (@available(iOS 14.0, *))
                {
                    return MTL::SamplerAddressModeClampToBorderColor;
                }
                return MTL::SamplerAddressModeClampToZero;
#else
                return MTL::SamplerAddressModeClampToBorderColor;
#endif
            case TEXTURE_WRAP_REPEAT:          return MTL::SamplerAddressModeRepeat;
            case TEXTURE_WRAP_MIRRORED_REPEAT: return MTL::SamplerAddressModeMirrorRepeat;
            case TEXTURE_WRAP_CLAMP_TO_EDGE:   return MTL::SamplerAddressModeClampToEdge;
            default:                           return MTL::SamplerAddressModeClampToEdge;
        }
    }

    static inline void GetMetalFilters(TextureFilter filter, MTL::SamplerMinMagFilter& outMin, MTL::SamplerMipFilter& outMip)
    {
        switch (filter)
        {
            case TEXTURE_FILTER_NEAREST:
                outMin = MTL::SamplerMinMagFilterNearest;
                outMip = MTL::SamplerMipFilterNotMipmapped;
                break;

            case TEXTURE_FILTER_LINEAR:
                outMin = MTL::SamplerMinMagFilterLinear;
                outMip = MTL::SamplerMipFilterNotMipmapped;
                break;

            case TEXTURE_FILTER_NEAREST_MIPMAP_NEAREST:
                outMin = MTL::SamplerMinMagFilterNearest;
                outMip = MTL::SamplerMipFilterNearest;
                break;

            case TEXTURE_FILTER_NEAREST_MIPMAP_LINEAR:
                outMin = MTL::SamplerMinMagFilterNearest;
                outMip = MTL::SamplerMipFilterLinear;
                break;

            case TEXTURE_FILTER_LINEAR_MIPMAP_NEAREST:
                outMin = MTL::SamplerMinMagFilterLinear;
                outMip = MTL::SamplerMipFilterNearest;
                break;

            case TEXTURE_FILTER_LINEAR_MIPMAP_LINEAR:
                outMin = MTL::SamplerMinMagFilterLinear;
                outMip = MTL::SamplerMipFilterLinear;
                break;

            default:
                outMin = MTL::SamplerMinMagFilterNearest;
                outMip = MTL::SamplerMipFilterNotMipmapped;
                break;
        }
    }

    static MTL::SamplerState* CreateMetalTextureSampler(
        MTL::Device* device,
        MTL::SamplerMinMagFilter minFilter,
        MTL::SamplerMinMagFilter magFilter,
        MTL::SamplerMipFilter mipFilter,
        MTL::SamplerAddressMode wrapU,
        MTL::SamplerAddressMode wrapV,
        MTL::SamplerAddressMode wrapW,
        float minLod,
        float maxLod,
        float maxAnisotropy)
    {
        using namespace MTL;

        SamplerDescriptor* desc = SamplerDescriptor::alloc()->init();
        desc->setMinFilter(minFilter);
        desc->setMagFilter(magFilter);
        desc->setMipFilter(mipFilter);
        desc->setSAddressMode(wrapU);
        desc->setTAddressMode(wrapV);
        desc->setRAddressMode(wrapW);
        if (wrapU == SamplerAddressModeClampToBorderColor ||
            wrapV == SamplerAddressModeClampToBorderColor ||
            wrapW == SamplerAddressModeClampToBorderColor)
        {
            // Vulkan and DX12 also default this API mode to transparent black.
            desc->setBorderColor(SamplerBorderColorTransparentBlack);
        }
        desc->setLodMinClamp(minLod);
        desc->setLodMaxClamp(maxLod);
        desc->setSupportArgumentBuffers(true);

        if (maxAnisotropy > 1.0f)
            desc->setMaxAnisotropy(maxAnisotropy);

        SamplerState* sampler = device->newSamplerState(desc);
        desc->release();

        return sampler;
    }

    static int16_t CreateTextureSampler(
        MetalContext* context,
        TextureFilter minFilter,
        TextureFilter magFilter,
        TextureWrap uWrap,
        TextureWrap vWrap,
        TextureWrap wWrap,
        uint8_t maxLod,
        float maxAnisotropy)
    {
        if (magFilter == TEXTURE_FILTER_DEFAULT)
            magFilter = context->m_BaseContext.m_DefaultTextureMagFilter;

        if (minFilter == TEXTURE_FILTER_DEFAULT)
            minFilter = context->m_BaseContext.m_DefaultTextureMinFilter;

        MTL::SamplerMinMagFilter metalMinFilter;
        MTL::SamplerMipFilter metalMipFilter;
        GetMetalFilters(minFilter, metalMinFilter, metalMipFilter);

        MTL::SamplerMinMagFilter metalMagFilter =
            (magFilter == TEXTURE_FILTER_LINEAR)
                ? MTL::SamplerMinMagFilterLinear
                : MTL::SamplerMinMagFilterNearest;

        MTL::SamplerAddressMode wrapU = GetMetalSamplerAddressMode(uWrap);
        MTL::SamplerAddressMode wrapV = GetMetalSamplerAddressMode(vWrap);
        MTL::SamplerAddressMode wrapW = GetMetalSamplerAddressMode(wWrap);

        MetalTextureSampler newSampler = {};
        newSampler.m_MinFilter = minFilter;
        newSampler.m_MagFilter = magFilter;
        newSampler.m_AddressModeU = uWrap;
        newSampler.m_AddressModeV = vWrap;
        newSampler.m_AddressModeW = wWrap;
        newSampler.m_MaxLod = maxLod;
        newSampler.m_MaxAnisotropy = maxAnisotropy;

        DM_MEMORY_SCOPE("Samplers");
        uint32_t samplerIndex = context->m_TextureSamplers.Size();
        if (context->m_TextureSamplers.Full())
            context->m_TextureSamplers.OffsetCapacity(1);

        newSampler.m_Sampler = CreateMetalTextureSampler(
            context->m_Device,
            metalMinFilter,
            metalMagFilter,
            metalMipFilter,
            wrapU,
            wrapV,
            wrapW,
            0.0f,
            static_cast<float>(maxLod),
            maxAnisotropy
        );

        context->m_TextureSamplers.Push(newSampler);
        return (int16_t) samplerIndex;
    }

    static bool MetalInitialize(MetalContext* context)
    {
        context->m_Device            = MTL::CreateSystemDefaultDevice();
        context->m_CommandQueue      = context->m_Device->newCommandQueue();
        context->m_NumFramesInFlight = MAX_FRAMES_IN_FLIGHT;
        context->m_FrameBoundarySemaphore = dispatch_semaphore_create(context->m_NumFramesInFlight);
        context->m_PipelineState     = GetDefaultPipelineState();
        context->m_RenderTargetBound = 0;
        context->m_MainRTBegunThisFrame = 0;
        context->m_MainMSAAColorNeedsResolve = 0;
        context->m_CombinedMSAAStoreAndResolveSupport =
            context->m_Device->supportsFamily(MTL::GPUFamilyApple3) ||
            context->m_Device->supportsFamily(MTL::GPUFamilyMac2);
        ResetRenderEncoderStateCache(context);
        context->m_ViewportChanged   = true;
        context->m_CullFaceChanged   = true;
        context->m_MSAASampleCount   = MetalGetClosestSampleCount(context->m_Device, dmPlatform::GetWindowStateParam(context->m_BaseContext.m_Window, WINDOW_STATE_SAMPLE_COUNT));

        SetupMainRenderTarget(context);
        context->m_CurrentRenderTarget = context->m_MainRenderTarget;
        context->m_PipelineCache.SetCapacity(32,64);
        context->m_ClearData.m_PipelineCache.SetCapacity(16,32);

        SetupSupportedTextureFormats(context);

        uint32_t window_width = 0;
        uint32_t window_height = 0;
#if defined(DM_PLATFORM_IOS)
        UIView* native_view = ResolveNativeView(context);
        context->m_View = native_view;
#endif
        GetDrawableSize(context, &window_width, &window_height);

        context->m_PolygonOffsetFactor = 0.0f;
        context->m_PolygonOffsetUnits  = 0.0f;
        context->m_PolygonOffsetChanged = true;

        SetContextFeatureSupported(&context->m_BaseContext, CONTEXT_FEATURE_BACKBUFFER_READBACK);
        SetContextFeatureSupported(&context->m_BaseContext, CONTEXT_FEATURE_MULTI_TARGET_RENDERING);
        SetContextFeatureSupported(&context->m_BaseContext, CONTEXT_FEATURE_TEXTURE_ARRAY);
        SetContextFeatureSupported(&context->m_BaseContext, CONTEXT_FEATURE_COMPUTE_SHADER);
        SetContextFeatureSupported(&context->m_BaseContext, CONTEXT_FEATURE_STORAGE_BUFFER);
        SetContextFeatureSupported(&context->m_BaseContext, CONTEXT_FEATURE_UNIFORM_BUFFER);
        SetContextFeatureSupported(&context->m_BaseContext, CONTEXT_FEATURE_INDIRECT_DRAW);
        SetContextFeatureSupported(&context->m_BaseContext, CONTEXT_FEATURE_INSTANCING);
        SetContextFeatureSupported(&context->m_BaseContext, CONTEXT_FEATURE_3D_TEXTURES);
        SetContextFeatureSupported(&context->m_BaseContext, CONTEXT_FEATURE_BLEND_EQUATION_MIN_MAX);
        if (context->m_ASTCArrayTextureSupport)
        {
            SetContextFeatureSupported(&context->m_BaseContext, CONTEXT_FEATURE_ASTC_ARRAY_TEXTURES);
        }
        // BC (S3TC/RGTC/BPTC) array/3D uploads work on Metal where BC is supported at all (macOS);
        // gated further by IsTextureFormatSupported, so this is a no-op on iOS where BC is absent.
        SetContextFeatureSupported(&context->m_BaseContext, CONTEXT_FEATURE_BC_ARRAY_TEXTURES);

        // TODO: Make the requested Metal adapter version configurable from game.project.
        context->m_BaseContext.m_AdapterVersionMajor = 2;
        context->m_BaseContext.m_AdapterVersionMinor = 2;

        GraphicsContextLimits& limits = context->m_BaseContext.m_Limits;
        const uint32_t max_texture_size = (context->m_Device->supportsFamily(MTL::GPUFamilyApple5) ||
            context->m_Device->supportsFamily(MTL::GPUFamilyMac1)) ? 16384 : 8192;
        const MTL::Size max_threads_per_threadgroup = context->m_Device->maxThreadsPerThreadgroup();
        limits.m_MaxTextureSize2D               = max_texture_size;
        limits.m_MaxTextureSize3D               = 2048;
        limits.m_MaxTextureSizeCube             = max_texture_size;
        limits.m_MaxTextureArrayLayers          = 2048;
        limits.m_MaxFramebufferWidth            = max_texture_size;
        limits.m_MaxFramebufferHeight           = max_texture_size;
        limits.m_MaxColorAttachments            = MAX_BUFFER_COLOR_ATTACHMENTS;
        limits.m_MaxSamplersPerStage            = DM_MAX_TEXTURE_UNITS;
        limits.m_MaxTexturesPerStage            = DM_MAX_TEXTURE_UNITS;
        limits.m_MaxStorageBuffersPerStage      = 31;
        limits.m_MaxVertexAttributes            = 31;
        limits.m_MaxVertexBuffers               = MAX_VERTEX_BUFFERS;
        limits.m_MaxComputeWorkgroupSizeX       = (uint32_t) max_threads_per_threadgroup.width;
        limits.m_MaxComputeWorkgroupSizeY       = (uint32_t) max_threads_per_threadgroup.height;
        limits.m_MaxComputeWorkgroupSizeZ       = (uint32_t) max_threads_per_threadgroup.depth;
        limits.m_MaxComputeWorkgroupInvocations = (uint32_t) max_threads_per_threadgroup.width;
        limits.m_MaxComputeSharedMemorySize     = (uint32_t) context->m_Device->maxThreadgroupMemoryLength();
        limits.m_MaxUniformBufferRange          = 64 * 1024;
        limits.m_MaxStorageBufferRange          = context->m_Device->maxBufferLength();

        // Create main resources-to-destroy lists, one for each command buffer
        for (uint32_t i = 0; i < context->m_NumFramesInFlight; ++i)
        {
            context->m_FrameResources[i].m_ResourcesToDestroy = new MetalResourcesToDestroyList;
            context->m_FrameResources[i].m_ResourcesToDestroy->SetCapacity(8);
            context->m_FrameResources[i].m_CommandBuffer = 0;
            context->m_FrameResources[i].m_Drawable = 0;
            context->m_FrameResources[i].m_AutoReleasePool = 0;
            context->m_FrameResources[i].m_RenderCommandEncoder = 0;
            context->m_FrameResources[i].m_InFlight = 0;

            // This is just the starting point size for the constant scratch buffer;
            // the buffer can grow as needed.
            const uint32_t constant_buffer_size = 1024 * 8;
            context->m_FrameResources[i].m_ConstantScratchBuffer.m_DeviceBuffer.m_StorageMode = MTL::StorageModeShared;
            context->m_FrameResources[i].m_ConstantScratchBuffer.m_DeviceBuffer.m_MemoryType = MEMORY_TYPE_UNIFORM_BUFFER;
            DeviceBufferUploadHelper(context, 0, constant_buffer_size, 0, &context->m_FrameResources[i].m_ConstantScratchBuffer.m_DeviceBuffer);

            // This is a fixed size per buffer in the pool
            const uint32_t argument_buffer_size = 1024 * 4;
            context->m_FrameResources[i].m_ArgumentBufferPool.Initialize(context, argument_buffer_size);
        }

        context->m_AsyncProcessingSupport = context->m_JobContext != 0x0 && dmThread::PlatformHasThreadSupport();
        if (context->m_AsyncProcessingSupport)
        {
            InitializeSetTextureAsyncState(context->m_SetTextureAsyncState);
            context->m_BaseContext.m_AssetHandleContainerMutex = dmMutex::New();
        }

        // Create default texture sampler
        CreateTextureSampler(context, TEXTURE_FILTER_LINEAR, TEXTURE_FILTER_LINEAR, TEXTURE_WRAP_REPEAT, TEXTURE_WRAP_REPEAT, TEXTURE_WRAP_REPEAT, 1, 1.0f);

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

        context->m_DefaultTexture2D = MetalNewTextureInternal(default_texture_creation_params);
        MetalSetTextureInternal(context, context->m_DefaultTexture2D, default_texture_params);

        default_texture_creation_params.m_Type  = TEXTURE_TYPE_3D;
        default_texture_creation_params.m_Depth = 1;
        context->m_DefaultTexture3D = MetalNewTextureInternal(default_texture_creation_params);
        MetalSetTextureInternal(context, context->m_DefaultTexture3D, default_texture_params);

        default_texture_creation_params.m_Type  = TEXTURE_TYPE_2D;
        default_texture_creation_params.m_Depth = 1;
        default_texture_params.m_Format = TEXTURE_FORMAT_RGBA32UI;
        context->m_DefaultTexture2D32UI = MetalNewTextureInternal(default_texture_creation_params);
        MetalSetTextureInternal(context, context->m_DefaultTexture2D32UI, default_texture_params);

        default_texture_params.m_Format                 = TEXTURE_FORMAT_RGBA;
        default_texture_creation_params.m_LayerCount    = 1;
        default_texture_creation_params.m_Type          = TEXTURE_TYPE_IMAGE_2D;
        default_texture_creation_params.m_UsageHintBits = TEXTURE_USAGE_FLAG_STORAGE | TEXTURE_USAGE_FLAG_SAMPLE;
        context->m_DefaultStorageImage2D                = MetalNewTextureInternal(default_texture_creation_params);
        MetalSetTextureInternal(context, context->m_DefaultStorageImage2D, default_texture_params);

        default_texture_creation_params.m_UsageHintBits = TEXTURE_USAGE_FLAG_SAMPLE;
        default_texture_creation_params.m_Type          = TEXTURE_TYPE_2D_ARRAY;
        default_texture_creation_params.m_LayerCount    = 1;
        context->m_DefaultTexture2DArray                = MetalNewTextureInternal(default_texture_creation_params);
        MetalSetTextureInternal(context, context->m_DefaultTexture2DArray, default_texture_params);

        default_texture_creation_params.m_Type          = TEXTURE_TYPE_CUBE_MAP;
        default_texture_creation_params.m_Depth         = 1;
        default_texture_creation_params.m_LayerCount    = 6;
        default_texture_params.m_LayerCount             = 6;
        context->m_DefaultTextureCubeMap = MetalNewTextureInternal(default_texture_creation_params);
        MetalSetTextureInternal(context, context->m_DefaultTextureCubeMap, default_texture_params);

        context->m_Layer               = [CAMetalLayer layer];
        context->m_Layer.device        = (__bridge id<MTLDevice>) context->m_Device;
        context->m_Layer.pixelFormat   = MTLPixelFormatBGRA8Unorm;
        // ReadPixels copies drawable contents with a blit encoder.
        context->m_Layer.framebufferOnly = NO;
        context->m_Layer.drawableSize  = CGSizeMake(window_width, window_height);
#if !defined(DM_PLATFORM_IOS)
        context->m_Layer.displaySyncEnabled = context->m_SwapInterval != 0;
#endif

#if defined(DM_PLATFORM_IOS)
        if (!native_view)
        {
            dmLogError("Unable to initialize Metal graphics adapter: missing native iOS view.");
            return false;
        }
        context->m_Layer.frame = native_view.bounds;
        [native_view.layer addSublayer:context->m_Layer];
#else
        NSWindow* native_window = (NSWindow*) dmGraphics::GetNativeOSXNSWindow();
        NSView* native_view     = [native_window contentView];
        context->m_View         = native_view;
        [native_view setLayer:context->m_Layer];
        [native_view setWantsLayer:YES];
#endif

        ResizeMainFramebufferResources(context, window_width, window_height);

        return true;
    }

    static void MetalCloseWindow(HContext _context)
    {
        assert(_context);
        MetalContext* context = (MetalContext*) _context;
        MetalStopAsyncProcessing(context);

        if (dmPlatform::GetWindowStateParam(context->m_BaseContext.m_Window, WINDOW_STATE_OPENED))
        {
            MetalPostDeleteTextures(context, true);
            context->m_BaseContext.m_Width  = 0;
            context->m_BaseContext.m_Height = 0;
        }
    }

    static void MetalFinalize()
    {

    }

    static HWindow MetalGetWindow(HContext _context)
    {
        MetalContext* context = (MetalContext*) _context;
        return context->m_BaseContext.m_Window;
    }

    static uint32_t MetalGetDisplayDpi(HContext _context)
    {
        return 0;
    }

    static void MetalSetWindowSize(HContext _context, uint32_t width, uint32_t height)
    {
        assert(_context);
        MetalContext* context = (MetalContext*) _context;
        if (dmPlatform::GetWindowStateParam(context->m_BaseContext.m_Window, WINDOW_STATE_OPENED))
        {
            dmPlatform::SetWindowSize(context->m_BaseContext.m_Window, width, height);
        }
    }

    static void MetalResizeWindow(HContext _context, uint32_t width, uint32_t height)
    {
        assert(_context);
        MetalContext* context = (MetalContext*) _context;
        if (dmPlatform::GetWindowStateParam(context->m_BaseContext.m_Window, WINDOW_STATE_OPENED))
        {
            dmPlatform::SetWindowSize(context->m_BaseContext.m_Window, width, height);
        }
    }

    static void EndRenderPass(MetalContext* context, bool suspend = false)
    {
        MetalFrameResource& frame = GetCurrentFrameResource(context);

        if (!frame.m_RenderCommandEncoder)
        {
            return;
        }

        // A discard hint applies at the logical pass boundary. Internal splits must preserve the attachment.
        for (uint32_t i = 0; i < MAX_BUFFER_COLOR_ATTACHMENTS; ++i)
        {
            if (frame.m_DeferredColorStoreMask & (1u << i))
            {
                frame.m_RenderCommandEncoder->setColorStoreAction(suspend ? MTL::StoreActionStore : MTL::StoreActionDontCare, i);
            }
        }

        frame.m_RenderCommandEncoder->endEncoding();
        frame.m_RenderCommandEncoder->release();
        frame.m_RenderCommandEncoder = 0;

        MetalRenderTarget* rt = GetAssetFromContainer<MetalRenderTarget>(context->m_BaseContext.m_AssetHandleContainer, context->m_CurrentRenderTarget);

        if (rt)
        {
            rt->m_IsBound = 0;
            rt->m_ResumePass = suspend;
        }

        context->m_RenderTargetBound = 0;
        ResetRenderEncoderStateCache(context);
    }

    static void SuspendRenderPass(MetalContext* context)
    {
        EndRenderPass(context, true);
    }

    static bool ResolveMainMSAAColor(MetalContext* context, bool preserve_samples)
    {
        if (!context->m_MainMSAAColorNeedsResolve)
        {
            return true;
        }

        MetalFrameResource& frame = GetCurrentFrameResource(context);
        assert(!frame.m_RenderCommandEncoder);
        if (!frame.m_CommandBuffer || !frame.m_MSAAColorTexture || !frame.m_Drawable)
        {
            return false;
        }

        // A resolve-only store may discard its input. Resolve a copy for readback
        // so later window passes can still load the original samples.
        MTL::Texture* samples = frame.m_MSAAColorTexture;
        MTL::Texture* copy = 0;
        if (preserve_samples)
        {
            copy = CreateMSAATexture(context, samples->width(), samples->height(), samples->pixelFormat(), samples->sampleCount());
            if (!copy)
            {
                return false;
            }

            MTL::BlitCommandEncoder* blit = frame.m_CommandBuffer->blitCommandEncoder();
            if (!blit)
            {
                copy->release();
                return false;
            }

            blit->copyFromTexture(samples, copy);
            blit->endEncoding();
        }

        MTL::RenderPassDescriptor* rp_desc = MTL::RenderPassDescriptor::alloc()->init();
        MTL::RenderPassColorAttachmentDescriptor* color_attachment = rp_desc->colorAttachments()->object(0);
        color_attachment->setTexture(copy ? copy : samples);
        color_attachment->setResolveTexture(frame.m_Drawable->texture());
        color_attachment->setLoadAction(MTL::LoadActionLoad);
        color_attachment->setStoreAction(MTL::StoreActionMultisampleResolve);

        NS::AutoreleasePool* pool = NS::AutoreleasePool::alloc()->init();
        MTL::RenderCommandEncoder* encoder = frame.m_CommandBuffer->renderCommandEncoder(rp_desc);
        if (encoder)
        {
            encoder->retain();
        }
        pool->release();
        rp_desc->release();
        if (copy)
        {
            copy->release();
        }

        if (!encoder)
        {
            return false;
        }

        encoder->endEncoding();
        encoder->release();
        context->m_MainMSAAColorNeedsResolve = 0;
        return true;
    }

    static void BeginRenderPass(MetalContext* context, HRenderTarget render_target)
    {
        if (context->m_CurrentRenderTarget == render_target && context->m_RenderTargetBound)
        {
            return;
        }

        DM_MUTEX_SCOPED_LOCK(context->m_BaseContext.m_AssetHandleContainerMutex);

        MetalRenderTarget* current_rt = GetAssetFromContainer<MetalRenderTarget>(context->m_BaseContext.m_AssetHandleContainer, context->m_CurrentRenderTarget);
        MetalRenderTarget* rt         = GetAssetFromContainer<MetalRenderTarget>(context->m_BaseContext.m_AssetHandleContainer, render_target);

        if (!rt)
        {
            return;
        }

        if (current_rt && current_rt->m_Id == rt->m_Id && current_rt->m_IsBound)
            return;

        if (current_rt && current_rt->m_IsBound)
            EndRenderPass(context);

        // Use the frame’s command buffer
        MetalFrameResource& frame = GetCurrentFrameResource(context);
        MTL::CommandBuffer* commandBuffer = frame.m_CommandBuffer;
        assert(commandBuffer);

        // Build a render pass descriptor
        MTL::RenderPassDescriptor* rpDesc = MTL::RenderPassDescriptor::alloc()->init();
        const bool is_main_rt = render_target == context->m_MainRenderTarget;
        const bool has_pending_color_clear = rt->m_HasPendingClearColor;
        const bool has_pending_depth_clear = rt->m_HasPendingClearDepth;
        const bool has_pending_stencil_clear = rt->m_HasPendingClearStencil;

        // --- Configure color attachments ---
        frame.m_DeferredColorStoreMask = 0;
        for (uint32_t i = 0; i < rt->m_ColorAttachmentCount; ++i)
        {
            if (!rt->m_TextureColor[i])
                continue;

            MetalTexture* tex = GetAssetFromContainer<MetalTexture>(context->m_BaseContext.m_AssetHandleContainer, rt->m_TextureColor[i]);
            if (!tex || !tex->m_Texture)
                continue;

            MTL::RenderPassColorAttachmentDescriptor* colorAttachment = rpDesc->colorAttachments()->object(i);
            MTL::LoadAction load_action = MetalLoadAction(rt->m_ColorBufferLoadOps[i]);
            const bool is_memoryless = tex->m_Texture->storageMode() == MTL::StorageModeMemoryless;
            if (has_pending_color_clear)
            {
                load_action = MTL::LoadActionClear;
            }
            else if (is_memoryless)
            {
                load_action = MTL::LoadActionDontCare;
            }
            else if (rt->m_ResumePass || (is_main_rt && context->m_MainRTBegunThisFrame))
            {
                load_action = MTL::LoadActionLoad;
            }
            colorAttachment->setLoadAction(load_action);
            colorAttachment->setClearColor(MTL::ClearColor(
                rt->m_ColorAttachmentClearValue[i][0],
                rt->m_ColorAttachmentClearValue[i][1],
                rt->m_ColorAttachmentClearValue[i][2],
                rt->m_ColorAttachmentClearValue[i][3]));

            if (rt->m_Id == DM_RENDERTARGET_BACKBUFFER_ID && context->m_MSAASampleCount > 1)
            {
                colorAttachment->setTexture(frame.m_MSAAColorTexture);
                if (context->m_CombinedMSAAStoreAndResolveSupport)
                {
                    colorAttachment->setResolveTexture(tex->m_Texture);
                    // The main render target can be resumed after rendering to an
                    // offscreen target. Preserve its multisample attachment so the
                    // resumed pass can load the pixels written by the previous pass.
                    colorAttachment->setStoreAction(MTL::StoreActionStoreAndMultisampleResolve);
                }
                else
                {
                    // Resolve in a separate pass once rendering to the main target
                    // is finished.
                    colorAttachment->setStoreAction(MTL::StoreActionStore);
                }
            }
            else if (rt->m_Base.m_SampleCount > 1)
            {
                const uint32_t slot = rt->m_ColorAttachmentSlots[i];
                MetalTexture* resolve_tex = GetAssetFromContainer<MetalTexture>(context->m_BaseContext.m_AssetHandleContainer, rt->m_Base.m_TextureColorResolve[slot]);
                assert(resolve_tex && resolve_tex->m_Texture);
                colorAttachment->setTexture(tex->m_Texture);
                colorAttachment->setResolveTexture(resolve_tex->m_Texture);
                colorAttachment->setStoreAction(is_memoryless ? MTL::StoreActionMultisampleResolve : MTL::StoreActionStoreAndMultisampleResolve);
            }
            else
            {
                colorAttachment->setTexture(tex->m_Texture);
                if (rt->m_Base.m_TextureType == TEXTURE_TYPE_CUBE_MAP)
                {
                    colorAttachment->setSlice(rt->m_Base.m_CubeMapFace);
                }

                if (!is_memoryless && rt->m_ColorBufferStoreOps[i] == ATTACHMENT_OP_DONT_CARE)
                {
                    // Metal only allows changing a store action that started as unknown.
                    colorAttachment->setStoreAction(MTL::StoreActionUnknown);
                    frame.m_DeferredColorStoreMask |= 1u << i;
                }
                else
                {
                    colorAttachment->setStoreAction(is_memoryless ? MTL::StoreActionDontCare : MTL::StoreActionStore);
                }
            }
        }

        // --- Configure depth/stencil attachment ---
        if (rt->m_TextureDepthStencil)
        {
            MetalTexture* tex = GetAssetFromContainer<MetalTexture>(context->m_BaseContext.m_AssetHandleContainer, rt->m_TextureDepthStencil);
            if (tex && tex->m_Texture)
            {
                const bool has_depth = MetalFormatHasDepth(rt->m_DepthStencilFormat);
                const bool has_stencil = MetalFormatHasStencil(rt->m_DepthStencilFormat);
                const bool is_memoryless = tex->m_Texture->storageMode() == MTL::StorageModeMemoryless;

                MTL::RenderPassDepthAttachmentDescriptor* depthAttachment = has_depth ? rpDesc->depthAttachment() : 0;
                if (depthAttachment)
                {
                    MTL::LoadAction depth_load_action = has_pending_depth_clear ? MTL::LoadActionClear : (is_memoryless ? MTL::LoadActionDontCare : MTL::LoadActionLoad);
                    depthAttachment->setLoadAction(depth_load_action);
                    depthAttachment->setClearDepth(rt->m_DepthClearValue);
                }

                MTL::RenderPassStencilAttachmentDescriptor* stencilAttachment = has_stencil ? rpDesc->stencilAttachment() : 0;
                if (stencilAttachment)
                {
                    MTL::LoadAction stencil_load_action = has_pending_stencil_clear ? MTL::LoadActionClear : (is_memoryless ? MTL::LoadActionDontCare : MTL::LoadActionLoad);
                    stencilAttachment->setLoadAction(stencil_load_action);
                    stencilAttachment->setClearStencil(rt->m_StencilClearValue);
                }

                if (rt->m_Id == DM_RENDERTARGET_BACKBUFFER_ID && context->m_MSAASampleCount > 1)
                {
                    if (depthAttachment)
                    {
                        depthAttachment->setTexture(frame.m_MSAADepthTexture);
                        depthAttachment->setStoreAction(MTL::StoreActionStore);
                    }
                    if (stencilAttachment)
                    {
                        stencilAttachment->setTexture(frame.m_MSAADepthTexture);
                        stencilAttachment->setStoreAction(MTL::StoreActionStore);
                    }
                }
                else
                {
                    if (depthAttachment)
                    {
                        depthAttachment->setTexture(tex->m_Texture);
                        if (rt->m_Base.m_TextureType == TEXTURE_TYPE_CUBE_MAP)
                            depthAttachment->setSlice(rt->m_Base.m_CubeMapFace);
                        depthAttachment->setStoreAction(is_memoryless ? MTL::StoreActionDontCare : MTL::StoreActionStore);
                    }
                    if (stencilAttachment)
                    {
                        stencilAttachment->setTexture(tex->m_Texture);
                        if (rt->m_Base.m_TextureType == TEXTURE_TYPE_CUBE_MAP)
                            stencilAttachment->setSlice(rt->m_Base.m_CubeMapFace);
                        stencilAttachment->setStoreAction(is_memoryless ? MTL::StoreActionDontCare : MTL::StoreActionStore);
                    }
                }
            }
        }

        // Create a render encoder for this render target. renderCommandEncoder() returns
        // an autoreleased object, so retain it before draining the local pool.
        DM_MEMORY_SCOPE("Frame");
        NS::AutoreleasePool* pool = NS::AutoreleasePool::alloc()->init();
        MTL::RenderCommandEncoder* encoder = commandBuffer->renderCommandEncoder(rpDesc);
        if (encoder)
        {
            encoder->retain();
        }
        pool->release();

        // A clear can draw before DrawSetup runs again. Resume with the last
        // encoded viewport and clipped scissor, including a disabled scissor.
        if (!rt->m_ResumePass)
        {
            rt->m_Scissor = { 0, 0, rt->m_Width, rt->m_Height };
            context->m_EncoderScissor = rt->m_Scissor;
            context->m_EncoderViewport = { 0.0, 0.0, (double)rt->m_Width, (double)rt->m_Height, 0.0, 1.0 };
        }

        encoder->setViewport(context->m_EncoderViewport);
        encoder->setScissorRect(context->m_EncoderScissor);

        // Track the active encoder
        frame.m_RenderCommandEncoder = encoder;
        context->m_CurrentRenderTarget = render_target;
        context->m_BaseContext.m_BoundRenderTarget = render_target == context->m_MainRenderTarget ? DM_RENDER_TARGET_BACKBUFFER : render_target;
        context->m_RenderTargetBound = 1;
        ++context->m_RenderPassSerial;
        ResetRenderEncoderStateCache(context);
        context->m_ViewportChanged = 1;
        context->m_ScissorChanged = 1;
        context->m_CullFaceChanged = 1;
        context->m_PolygonOffsetChanged = 1;
        if (is_main_rt)
        {
            context->m_MainRTBegunThisFrame = 1;
            if (context->m_MSAASampleCount > 1 && !context->m_CombinedMSAAStoreAndResolveSupport)
            {
                context->m_MainMSAAColorNeedsResolve = 1;
            }
        }
        rt->m_HasPendingClearColor = 0;
        rt->m_HasPendingClearDepth = 0;
        rt->m_HasPendingClearStencil = 0;
        rt->m_IsBound = 1;
        rt->m_ResumePass = 0;

        rpDesc->release();
    }

    static void BeginPendingRenderTargetClear(MetalContext* context)
    {
        const HRenderTarget render_target = context->m_CurrentRenderTarget;
        if (!render_target || context->m_RenderTargetBound)
        {
            return;
        }

        bool has_pending_clear = false;
        {
            DM_MUTEX_SCOPED_LOCK(context->m_BaseContext.m_AssetHandleContainerMutex);
            MetalRenderTarget* rt = GetAssetFromContainer<MetalRenderTarget>(context->m_BaseContext.m_AssetHandleContainer, render_target);
            has_pending_clear = rt && (rt->m_HasPendingClearColor || rt->m_HasPendingClearDepth || rt->m_HasPendingClearStencil);
        }

        if (has_pending_clear)
        {
            BeginRenderPass(context, render_target);
        }
    }

    static void MetalBeginFrame(HContext _context)
    {
        MetalContext* context = (MetalContext*) _context;
        DM_MEMORY_SCOPE("Frame");
        dispatch_semaphore_wait(context->m_FrameBoundarySemaphore, DISPATCH_TIME_FOREVER);

        MetalFrameResource& frame = GetCurrentFrameResource(context);
        assert(!frame.m_InFlight);

#if defined(DM_PLATFORM_IOS)
        UIView* native_view = ResolveNativeView(context);
        if (native_view)
        {
            uint32_t drawable_width = 0;
            uint32_t drawable_height = 0;
            GetDrawableSize(context, &drawable_width, &drawable_height);
            context->m_Layer.frame = native_view.bounds;
            context->m_Layer.drawableSize = CGSizeMake(drawable_width, drawable_height);
            if (context->m_Layer.superlayer != native_view.layer)
            {
                [context->m_Layer removeFromSuperlayer];
                [native_view.layer addSublayer:context->m_Layer];
            }
        }
#else
        uint32_t requested_drawable_width = 0;
        uint32_t requested_drawable_height = 0;
        GetDrawableSize(context, &requested_drawable_width, &requested_drawable_height);
        context->m_Layer.drawableSize = CGSizeMake(requested_drawable_width, requested_drawable_height);
#endif

        NS::AutoreleasePool* pool = NS::AutoreleasePool::alloc()->init();
        frame.m_Drawable = (__bridge CA::MetalDrawable*)[context->m_Layer nextDrawable];
        if (frame.m_Drawable)
        {
            frame.m_Drawable->retain();
        }
        frame.m_InFlight = 1;
        context->m_FrameBegun = 1;

        frame.m_CommandBuffer = context->m_CommandQueue->commandBuffer();
        if (frame.m_CommandBuffer)
        {
            frame.m_CommandBuffer->retain();
        }
        pool->release();
        frame.m_ConstantScratchBuffer.Rewind();
        frame.m_ArgumentBufferPool.Rewind();
        context->m_RenderTargetBound = 0;
        context->m_MainRTBegunThisFrame = 0;
        context->m_MainMSAAColorNeedsResolve = 0;
        ResetRenderEncoderStateCache(context);

        // Setup the initial render pass state
        frame.m_RenderCommandEncoder = 0;

        MetalRenderTarget* rt   = GetAssetFromContainer<MetalRenderTarget>(context->m_BaseContext.m_AssetHandleContainer, context->m_MainRenderTarget);
        rt->m_ResumePass = 0; // Do not resume the previous drawable's pass.
        MetalTexture* color_tex = GetAssetFromContainer<MetalTexture>(context->m_BaseContext.m_AssetHandleContainer, rt->m_TextureColor[0]);

        const uint32_t drawable_width = frame.m_Drawable->texture()->width();
        const uint32_t drawable_height = frame.m_Drawable->texture()->height();
        _context->m_AcquiredBackbufferWidth = drawable_width;
        _context->m_AcquiredBackbufferHeight = drawable_height;
        ResizeMainFramebufferResources(context, drawable_width, drawable_height);

        color_tex->m_Texture    = frame.m_Drawable->texture();
        if (rt->m_TextureDepthStencil)
        {
            MetalTexture* ds_tex = GetAssetFromContainer<MetalTexture>(context->m_BaseContext.m_AssetHandleContainer, rt->m_TextureDepthStencil);
            ds_tex->m_Texture = context->m_MainDepthStencilTexture;
        }
    }

    static void MetalCommandBufferCompleted(MetalContext* context, uint32_t frame_index)
    {
        MetalFrameResource& frame = context->m_FrameResources[frame_index];

        MetalFlushResourcesToDestroy(context, frame.m_ResourcesToDestroy);

        if (frame.m_CommandBuffer)
        {
            frame.m_CommandBuffer->release();
        }

        if (frame.m_Drawable)
        {
            frame.m_Drawable->release();
        }

        frame.m_CommandBuffer = 0;
        frame.m_Drawable = 0;
        frame.m_RenderCommandEncoder = 0;
        frame.m_InFlight = 0;

        dispatch_semaphore_signal(context->m_FrameBoundarySemaphore);
    }

    static void MetalFlip(HContext _context)
    {
        MetalContext* context = (MetalContext*) _context;
        assert(context->m_FrameBegun);

        BeginPendingRenderTargetClear(context);

        // End the current render pass
        EndRenderPass(context);
        ResolveMainMSAAColor(context, false);

        const uint32_t frame_index = context->m_CurrentFrameInFlight;
        MetalFrameResource& frame = context->m_FrameResources[frame_index];

        frame.m_CommandBuffer->presentDrawable(frame.m_Drawable);

        // BeginFrame acquired this slot. Hand the callback a fixed snapshot before
        // commit; subsequent updates belong to the next submission.
        context->m_ResourceRetirementQueue->TakePending(*frame.m_ResourcesToDestroy);

        // Register completion callback
        frame.m_CommandBuffer->addCompletedHandler(^void(MTL::CommandBuffer* cb) {
            MetalCommandBufferCompleted(context, frame_index);
        });

        frame.m_CommandBuffer->commit();

        if (context->m_AsyncProcessingSupport)
        {
            MetalPostDeleteTextures(context, false);
        }

        context->m_CurrentFrameInFlight = (context->m_CurrentFrameInFlight + 1) % context->m_NumFramesInFlight;
        context->m_FrameBegun = 0;
    }

    static const BufferType* MetalColorBufferBits()
    {
        static const BufferType color_buffers[] = {
            BUFFER_TYPE_COLOR0_BIT,
            BUFFER_TYPE_COLOR1_BIT,
            BUFFER_TYPE_COLOR2_BIT,
            BUFFER_TYPE_COLOR3_BIT,
        };
        return color_buffers;
    }

    static bool MetalClearRequestsAllColorAttachments(const MetalRenderTarget* rt, uint32_t flags)
    {
        const BufferType* color_buffers = MetalColorBufferBits();
        for (uint32_t i = 0; i < rt->m_ColorAttachmentCount; ++i)
        {
            if (!(flags & color_buffers[i]))
            {
                return false;
            }
        }
        return rt->m_ColorAttachmentCount > 0;
    }

    static inline void MetalClearColorToFloat(uint8_t red, uint8_t green, uint8_t blue, uint8_t alpha, float out_color[4])
    {
        out_color[0] = (float) red   / 255.0f;
        out_color[1] = (float) green / 255.0f;
        out_color[2] = (float) blue  / 255.0f;
        out_color[3] = (float) alpha / 255.0f;
    }

    static bool MetalQueueRenderPassClear(MetalRenderTarget* rt, bool clear_color, bool clear_depth, bool clear_stencil, const float color[4], float depth, uint32_t stencil)
    {
        if (clear_color)
        {
            for (uint32_t i = 0; i < rt->m_ColorAttachmentCount; ++i)
            {
                memcpy(rt->m_ColorAttachmentClearValue[i], color, sizeof(rt->m_ColorAttachmentClearValue[i]));
            }
            rt->m_HasPendingClearColor = 1;
        }

        if (clear_depth)
        {
            rt->m_DepthClearValue = depth;
            rt->m_HasPendingClearDepth = 1;
        }

        if (clear_stencil)
        {
            rt->m_StencilClearValue = stencil;
            rt->m_HasPendingClearStencil = 1;
        }

        return clear_color || clear_depth || clear_stencil;
    }

    static void MetalClear(HContext _context, uint32_t flags, uint8_t red, uint8_t green, uint8_t blue, uint8_t alpha, float depth, uint32_t stencil)
    {
        DM_PROFILE(__FUNCTION__);

        MetalContext* context = (MetalContext*) _context;
        MetalRenderTarget* current_rt = GetAssetFromContainer<MetalRenderTarget>(context->m_BaseContext.m_AssetHandleContainer, context->m_CurrentRenderTarget);
        assert(current_rt);

        const uint32_t any_color_clear_mask = BUFFER_TYPE_COLOR0_BIT | BUFFER_TYPE_COLOR1_BIT | BUFFER_TYPE_COLOR2_BIT | BUFFER_TYPE_COLOR3_BIT;
        const bool want_color               = (flags & any_color_clear_mask) != 0;
        const bool want_depth               = (flags & BUFFER_TYPE_DEPTH_BIT) != 0;
        const bool want_stencil             = (flags & BUFFER_TYPE_STENCIL_BIT) != 0;
        const bool rt_has_depth             = MetalFormatHasDepth(current_rt->m_DepthStencilFormat);
        const bool rt_has_stencil           = MetalFormatHasStencil(current_rt->m_DepthStencilFormat);
        const bool clear_depth              = rt_has_depth && want_depth;
        const bool clear_stencil            = rt_has_stencil && want_stencil;
        const bool all_colors_in_flags      = MetalClearRequestsAllColorAttachments(current_rt, flags);

        float clear_color[4];
        MetalClearColorToFloat(red, green, blue, alpha, clear_color);

        if (!context->m_RenderTargetBound && (!want_color || all_colors_in_flags))
        {
            if (MetalQueueRenderPassClear(current_rt, want_color, clear_depth, clear_stencil, clear_color, depth, stencil))
            {
                return;
            }
        }

        BeginRenderPass(context, context->m_CurrentRenderTarget);

        // BeginRenderPass must have already bound the RT and created a MTLRenderCommandEncoder
        MetalFrameResource& frame = GetCurrentFrameResource(context);
        MTL::RenderCommandEncoder* enc = frame.m_RenderCommandEncoder;
        assert(enc);

        // Build cache key
        MetalClearData::CacheKey key = {};
        key.m_ClearColor             = want_color;
        key.m_DepthStencilFormat     = current_rt->m_DepthStencilFormat;
        key.m_ColorAttachmentCount   = current_rt->m_ColorAttachmentCount;
        key.m_ClearDepth             = clear_depth;
        key.m_ClearStencil           = clear_stencil;
        key.m_ColorWriteMaskBits     = 0;
        key.m_SampleCount            = current_rt->m_Id == DM_RENDERTARGET_BACKBUFFER_ID ? context->m_MSAASampleCount : current_rt->m_Base.m_SampleCount;

        const BufferType* color_buffers = MetalColorBufferBits();
        for (uint32_t i = 0; i < key.m_ColorAttachmentCount; ++i)
        {
            key.m_ColorFormats[i] = current_rt->m_ColorFormat[i];

            if (flags & color_buffers[i])
            {
                key.m_ColorWriteMaskBits |= (1 << i);
            }
        }

        // Acquire pipeline
        MetalPipeline* pipeline = GetOrCreateClearPipeline(context, key);
        assert(pipeline);

        enc->setRenderPipelineState(pipeline->m_RenderPipelineState);
        enc->setDepthStencilState(pipeline->m_DepthStencilState);

        ClearParams clear_params = {};
        memcpy(clear_params.m_ClearColor, clear_color, sizeof(clear_params.m_ClearColor));
        clear_params.m_ClearDepth    = depth;

        enc->setFragmentBytes(&clear_params, sizeof(clear_params), 0);
        enc->setStencilReferenceValue(key.m_ClearStencil ? (uint32_t) stencil : 0);

        // Draw fullscreen triangle
        enc->setCullMode(MTL::CullModeNone);
        enc->drawPrimitives(MTL::PrimitiveTypeTriangle, (uint32_t) 0, (uint32_t) 3);

        // Clear binds its own pipeline outside DrawSetup's cache. The next
        // draw must restore its render and depth/stencil pipeline state.
        context->m_CurrentPipeline = 0;
        context->m_CullFaceChanged = true;
    }

    static HVertexBuffer MetalNewVertexBuffer(HContext _context, uint32_t size, const void* data, BufferUsage buffer_usage)
    {
        MetalContext* context = (MetalContext*) _context;
        MetalDeviceBuffer* buffer = new MetalDeviceBuffer();
        memset(buffer, 0, sizeof(MetalDeviceBuffer));
        buffer->m_MemoryType = MEMORY_TYPE_VERTEX_BUFFER;

        /*
        switch (buffer_usage)
        {
            case BUFFER_USAGE_STATIC_DRAW:
                buffer->m_StorageMode = MTL::StorageModePrivate;
                break;
            case BUFFER_USAGE_DYNAMIC_DRAW:
                buffer->m_StorageMode = MTL::StorageModeShared;
                break;
            default:
                buffer->m_StorageMode = MTL::StorageModeShared;
                break;
        }
        */
        buffer->m_StorageMode = MTL::StorageModeShared;

        if (size > 0)
        {
            DeviceBufferUploadHelper(context, data, size, 0, buffer);
        }

        return (HVertexBuffer) buffer;
    }

    static void MetalDeleteVertexBuffer(HVertexBuffer _buffer)
    {
        MetalDeviceBuffer* buffer = (MetalDeviceBuffer*) _buffer;

        if (!buffer->m_Destroyed)
        {
            DestroyResourceDeferred(g_MetalContext, buffer);
        }
        delete buffer;
    }

    static void SetDeviceBuffer(MetalContext* context, MetalDeviceBuffer* buffer, uint32_t size, const void* data)
    {
        if (size == 0)
        {
            return;
        }
        // Full replacements must preserve storage referenced by recorded or
        // in-flight draws, including when the new data has the same size.
        DestroyResourceDeferred(context, buffer);
        DeviceBufferUploadHelper(context, data, size, 0, buffer);
    }

    static HUniformBuffer MetalNewUniformBuffer(HContext _context, UniformBufferLayout layout, uint32_t size)
    {
        MetalContext* context      = (MetalContext*) _context;
        MetalUniformBuffer* ubo    = new MetalUniformBuffer();
        memset(ubo, 0, sizeof(MetalUniformBuffer));
        ubo->m_BaseUniformBuffer.m_Layout       = layout;
        ubo->m_BaseUniformBuffer.m_Size         = size;
        ubo->m_BaseUniformBuffer.m_BoundSet     = UNUSED_BINDING_OR_SET;
        ubo->m_BaseUniformBuffer.m_BoundBinding = UNUSED_BINDING_OR_SET;
        ubo->m_DeviceBuffer.m_StorageMode       = MTL::StorageModeShared;
        ubo->m_DeviceBuffer.m_MemoryType = MEMORY_TYPE_UNIFORM_BUFFER;

        if (size > 0)
        {
            DeviceBufferUploadHelper(context, 0, size, 0, &ubo->m_DeviceBuffer);
        }

        return (HUniformBuffer) ubo;
    }

    static void MetalSetUniformBuffer(HContext _context, HUniformBuffer uniform_buffer, uint32_t offset, uint32_t size, const void* data)
    {
        MetalContext* context       = (MetalContext*) _context;
        MetalUniformBuffer* ubo     = (MetalUniformBuffer*) uniform_buffer;
        assert(offset + size <= ubo->m_BaseUniformBuffer.m_Size);

        if (ubo->m_DeviceBuffer.m_Buffer == 0x0)
        {
            ubo->m_DeviceBuffer.m_StorageMode = MTL::StorageModeShared;
            DeviceBufferUploadHelper(context, 0, ubo->m_BaseUniformBuffer.m_Size, 0, &ubo->m_DeviceBuffer);
        }

        memcpy(reinterpret_cast<uint8_t*>(ubo->m_DeviceBuffer.m_Buffer->contents()) + offset, data, size);
    }

    static void MetalDisableUniformBuffer(HContext _context, HUniformBuffer uniform_buffer)
    {
        MetalContext* context       = (MetalContext*) _context;
        MetalUniformBuffer* ubo     = (MetalUniformBuffer*) uniform_buffer;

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

    static void MetalEnableUniformBuffer(HContext _context, HUniformBuffer uniform_buffer, uint32_t binding, uint32_t set)
    {
        MetalContext* context       = (MetalContext*) _context;
        MetalUniformBuffer* ubo     = (MetalUniformBuffer*) uniform_buffer;

        if (ubo)
        {
            ubo->m_BaseUniformBuffer.m_BoundBinding = binding;
            ubo->m_BaseUniformBuffer.m_BoundSet     = set;
        }

        context->m_CurrentUniformBuffers[set][binding] = ubo;
    }

    static HUniformBuffer MetalGetBoundUniformBuffer(HContext _context, uint32_t set, uint32_t binding)
    {
        MetalContext* context = (MetalContext*) _context;
        return (HUniformBuffer) context->m_CurrentUniformBuffers[set][binding];
    }

    static void MetalDeleteUniformBuffer(HContext _context, HUniformBuffer uniform_buffer)
    {
        MetalContext* context       = (MetalContext*) _context;
        MetalUniformBuffer* ubo     = (MetalUniformBuffer*) uniform_buffer;

        MetalDisableUniformBuffer(_context, uniform_buffer);

        if (!ubo->m_DeviceBuffer.m_Destroyed)
        {
            DestroyResourceDeferred(context, &ubo->m_DeviceBuffer);
        }

        delete ubo;
    }

    static HStorageBuffer MetalNewStorageBuffer(HContext _context, uint32_t size, const void* data, BufferUsage buffer_usage)
    {
        MetalContext* context = (MetalContext*) _context;
        MetalStorageBuffer* buffer = new MetalStorageBuffer();
        memset(buffer, 0, sizeof(MetalStorageBuffer));

        buffer->m_Base.m_Size = size;
        buffer->m_Base.m_Usage = buffer_usage;
        buffer->m_DeviceBuffer.m_StorageMode = MTL::StorageModeShared;
        buffer->m_DeviceBuffer.m_MemoryType = MEMORY_TYPE_STORAGE_BUFFER;
        if (!DeviceBufferUploadHelper(context, data, size, 0, &buffer->m_DeviceBuffer))
        {
            delete buffer;
            return 0;
        }

        return (HStorageBuffer) buffer;
    }

    static void MetalDisableStorageBuffer(HContext _context, HStorageBuffer storage_buffer)
    {
        MetalContext* context = (MetalContext*) _context;
        for (uint32_t set = 0; set < MAX_SET_COUNT; ++set)
        {
            for (uint32_t binding = 0; binding < MAX_BINDINGS_PER_SET_COUNT; ++binding)
            {
                if (context->m_CurrentStorageBuffers[set][binding].m_Buffer == storage_buffer)
                {
                    context->m_CurrentStorageBuffers[set][binding] = MetalStorageBufferBinding();
                }
            }
        }
    }

    static void MetalDeleteStorageBuffer(HContext _context, HStorageBuffer storage_buffer)
    {
        MetalContext* context = (MetalContext*) _context;
        MetalStorageBuffer* buffer = (MetalStorageBuffer*) storage_buffer;
        MetalDisableStorageBuffer(_context, storage_buffer);

        if (!buffer->m_DeviceBuffer.m_Destroyed)
        {
            DestroyResourceDeferred(context, &buffer->m_DeviceBuffer);
        }
        delete buffer;
    }

    static void MetalSetStorageBufferData(HContext _context, HStorageBuffer storage_buffer, uint32_t size, const void* data, BufferUsage buffer_usage)
    {
        MetalContext* context = (MetalContext*) _context;
        MetalStorageBuffer* buffer = (MetalStorageBuffer*) storage_buffer;
        MetalDeviceBuffer   replacement = {};
        replacement.m_StorageMode = buffer->m_DeviceBuffer.m_StorageMode;
        replacement.m_MemoryType = buffer->m_DeviceBuffer.m_MemoryType;
        if (!DeviceBufferUploadHelper(context, data, size, 0, &replacement))
        {
            return;
        }
        // Even a same-size replacement must leave recorded/in-flight reads of
        // the old allocation intact. Retire it with the frame's GPU resources.
        DestroyResourceDeferred(context, &buffer->m_DeviceBuffer);
        buffer->m_DeviceBuffer = replacement;
        buffer->m_Base.m_Size = size;
        buffer->m_Base.m_Usage = buffer_usage;
    }

    static void MetalSetStorageBufferSubData(HContext _context, HStorageBuffer storage_buffer, uint32_t offset, uint32_t size, const void* data)
    {
        MetalContext* context = (MetalContext*) _context;
        MetalStorageBuffer* buffer = (MetalStorageBuffer*) storage_buffer;
        assert(offset + size <= buffer->m_Base.m_Size);
        // Keep the copy in GPU command order; a CPU memcpy races older reads
        // and cannot preserve untouched bytes written by a pending dispatch.
        SuspendRenderPass(context);
        NS::AutoreleasePool* pool = NS::AutoreleasePool::alloc()->init();
        MTL::Buffer* staging = context->m_Device->newBuffer(data, size, MTL::ResourceStorageModeShared);
        MTL::CommandBuffer* command_buffer = context->m_FrameBegun
            ? GetCurrentFrameResource(context).m_CommandBuffer : context->m_CommandQueue->commandBuffer();
        MTL::BlitCommandEncoder* encoder = command_buffer->blitCommandEncoder();
        encoder->copyFromBuffer(staging, 0, buffer->m_DeviceBuffer.m_Buffer, offset, size);
        encoder->endEncoding();
        if (!context->m_FrameBegun)
        {
            command_buffer->commit();
            command_buffer->waitUntilCompleted();
        }
        // Command buffers retain directly referenced blit resources.
        staging->release();
        pool->release();
    }

    static uint32_t MetalGetStorageBufferSize(HContext _context, HStorageBuffer storage_buffer)
    {
        return ((MetalStorageBuffer*) storage_buffer)->m_Base.m_Size;
    }

    static HStorageBuffer MetalGetBoundStorageBuffer(HContext _context, uint32_t set, uint32_t binding)
    {
        MetalContext* context = (MetalContext*)_context;
        return context->m_CurrentStorageBuffers[set][binding].m_Buffer;
    }

    static void MetalEnableStorageBuffer(HContext _context, HStorageBuffer storage_buffer, uint32_t binding, uint32_t set)
    {
        assert(set < MAX_SET_COUNT && binding < MAX_BINDINGS_PER_SET_COUNT);
        MetalContext* context = (MetalContext*) _context;
        context->m_CurrentStorageBuffers[set][binding].m_Buffer = storage_buffer;
        context->m_CurrentStorageBuffers[set][binding].m_BufferOffset = 0;
    }

    static void MetalSetVertexBufferData(HVertexBuffer buffer, uint32_t size, const void* data, BufferUsage buffer_usage)
    {
        DM_PROFILE(__FUNCTION__);
        SetDeviceBuffer(g_MetalContext, (MetalDeviceBuffer*) buffer, size, data);
    }

    static void MetalSetVertexBufferSubData(HVertexBuffer _buffer, uint32_t offset, uint32_t size, const void* data)
    {
        DM_PROFILE(__FUNCTION__);
        assert(size > 0);
        MetalDeviceBuffer* buffer = (MetalDeviceBuffer*) _buffer;
        assert(offset + size <= buffer->m_Base.m_Size);
        DeviceBufferUploadHelper(g_MetalContext, data, size, offset, buffer);
    }

    static uint32_t MetalGetMaxElementsVertices(HContext _context)
    {
        return 65536;
    }

    static HIndexBuffer MetalNewIndexBuffer(HContext _context, uint32_t size, const void* data, BufferUsage buffer_usage)
    {
        MetalContext* context = (MetalContext*) _context;
        MetalDeviceBuffer* buffer = new MetalDeviceBuffer();
        memset(buffer, 0, sizeof(MetalDeviceBuffer));
        buffer->m_MemoryType = MEMORY_TYPE_INDEX_BUFFER;

        /*
        switch (buffer_usage)
        {
            case BUFFER_USAGE_STATIC_DRAW:
                buffer->m_StorageMode = MTL::StorageModePrivate;
                break;
            case BUFFER_USAGE_DYNAMIC_DRAW:
                buffer->m_StorageMode = MTL::StorageModeShared;
                break;
            default:
                buffer->m_StorageMode = MTL::StorageModeShared;
                break;
        }
        */

        buffer->m_StorageMode = MTL::StorageModeShared;

        if (size > 0)
        {
            DeviceBufferUploadHelper(context, data, size, 0, buffer);
        }

        return (HIndexBuffer) buffer;
    }

    static void MetalDeleteIndexBuffer(HIndexBuffer _buffer)
    {
        MetalDeviceBuffer* buffer = (MetalDeviceBuffer*) _buffer;

        if (!buffer->m_Destroyed)
        {
            DestroyResourceDeferred(g_MetalContext, buffer);
        }
        delete buffer;
    }

    static void MetalSetIndexBufferData(HIndexBuffer buffer, uint32_t size, const void* data, BufferUsage buffer_usage)
    {
        DM_PROFILE(__FUNCTION__);
        SetDeviceBuffer(g_MetalContext, (MetalDeviceBuffer*) buffer, size, data);
    }

    static void MetalSetIndexBufferSubData(HIndexBuffer _buffer, uint32_t offset, uint32_t size, const void* data)
    {
        DM_PROFILE(__FUNCTION__);
        assert(size > 0);
        MetalDeviceBuffer* buffer = (MetalDeviceBuffer*) _buffer;
        assert(offset + size <= buffer->m_Base.m_Size);
        DeviceBufferUploadHelper(g_MetalContext, data, size, offset, buffer);
    }

    static bool MetalIsIndexBufferFormatSupported(HContext _context, IndexBufferFormat format)
    {
        return true;
    }

    static uint32_t MetalGetMaxElementsIndices(HContext _context)
    {
        return -1;
    }

    static HVertexDeclaration MetalNewVertexDeclaration(HContext _context, HVertexStreamDeclaration stream_declaration)
    {
        DM_PROFILE(__FUNCTION__);
        VertexDeclaration* vd = new VertexDeclaration();
        memset(vd, 0, sizeof(VertexDeclaration));

        uint32_t stream_count = stream_declaration->m_Streams.Size();
        vd->m_StreamCount = stream_count;
        vd->m_Streams     = new VertexDeclaration::Stream[stream_count];

        for (uint32_t i = 0; i < stream_count; ++i)
        {
            VertexStream& stream = stream_declaration->m_Streams[i];

            // Keep this aligned with the Vulkan macOS path. Both APIs can
            // represent these formats natively, but enabling them should be a
            // coordinated cross-backend behavior change.
            // TODO: Support non-normalized unsigned byte/short vertex
            // attributes consistently in Metal and Vulkan.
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

    static HVertexDeclaration MetalNewVertexDeclarationStride(HContext _context, HVertexStreamDeclaration stream_declaration, uint32_t stride)
    {
        HVertexDeclaration vd = MetalNewVertexDeclaration(_context, stream_declaration);
        vd->m_Stride = stride;
        return vd;
    }

    static void MetalEnableVertexDeclaration(HContext _context, HVertexDeclaration vertex_declaration, uint32_t binding_index, uint32_t base_offset, HProgram program)
    {
        MetalContext* context     = (MetalContext*) _context;
        MetalProgram* program_ptr = (MetalProgram*) program;

        VertexDeclaration* resolved = &context->m_MainVertexDeclaration[binding_index];
        ResolveVertexDeclaration(vertex_declaration, program_ptr->m_BaseProgram.m_ShaderMeta.m_Inputs,
                                 context->m_MainVertexDeclarationStreams[binding_index], resolved);
        context->m_EnabledVertexDeclarations[binding_index] = vertex_declaration;
        context->m_CurrentVertexDeclaration[binding_index]  = resolved;
        context->m_CurrentVertexBufferOffset[binding_index]  = base_offset;
    }

    static void MetalDisableVertexDeclaration(HContext _context, HVertexDeclaration vertex_declaration)
    {
        MetalContext* context = (MetalContext*) _context;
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

    static void MetalEnableVertexBuffer(HContext _context, HVertexBuffer vertex_buffer, uint32_t binding_index)
    {
        MetalContext* context = (MetalContext*) _context;
        context->m_CurrentVertexBuffer[binding_index] = (MetalDeviceBuffer*) vertex_buffer;
    }

    static void MetalDisableVertexBuffer(HContext _context, HVertexBuffer vertex_buffer)
    {
        MetalContext* context = (MetalContext*) _context;
        for (int i = 0; i < MAX_VERTEX_BUFFERS; ++i)
        {
            if (context->m_CurrentVertexBuffer[i] == (MetalDeviceBuffer*) vertex_buffer)
            {
                context->m_CurrentVertexBuffer[i] = 0;
            }
        }
    }

    static inline MTL::VertexStepFunction ConvertStepFunction(VertexStepFunction step)
    {
        switch (step)
        {
            case VERTEX_STEP_FUNCTION_VERTEX:   return MTL::VertexStepFunctionPerVertex;
            case VERTEX_STEP_FUNCTION_INSTANCE: return MTL::VertexStepFunctionPerInstance;
            default:                            return MTL::VertexStepFunctionPerVertex;
        }
    }

    static inline MTL::VertexFormat ConvertVertexFormat(Type type, uint16_t size, bool normalized)
    {
        if (type == TYPE_FLOAT)
        {
            switch (size)
            {
                case 1:  return MTL::VertexFormatFloat;
                case 2:  return MTL::VertexFormatFloat2;
                case 3:  return MTL::VertexFormatFloat3;
                case 4:  return MTL::VertexFormatFloat4;
                case 9:  return MTL::VertexFormatFloat3;  // Mat3 fallback
                case 16: return MTL::VertexFormatFloat4;  // Mat4 fallback
                default: break;
            }
        }
        else if (type == TYPE_INT)
        {
            switch (size)
            {
                case 1:  return MTL::VertexFormatInt;
                case 2:  return MTL::VertexFormatInt2;
                case 3:  return MTL::VertexFormatInt3;
                case 4:  return MTL::VertexFormatInt4;
                case 9:  return MTL::VertexFormatInt3;
                case 16: return MTL::VertexFormatInt4;
                default: break;
            }
        }
        else if (type == TYPE_UNSIGNED_INT)
        {
            switch (size)
            {
                case 1:  return MTL::VertexFormatUInt;
                case 2:  return MTL::VertexFormatUInt2;
                case 3:  return MTL::VertexFormatUInt3;
                case 4:  return MTL::VertexFormatUInt4;
                case 9:  return MTL::VertexFormatUInt3;
                case 16: return MTL::VertexFormatUInt4;
                default: break;
            }
        }
        else if (type == TYPE_BYTE)
        {
            switch (size)
            {
                case 1:  return normalized ? MTL::VertexFormatCharNormalized   : MTL::VertexFormatChar;
                case 2:  return normalized ? MTL::VertexFormatChar2Normalized  : MTL::VertexFormatChar2;
                case 3:  return normalized ? MTL::VertexFormatChar3Normalized  : MTL::VertexFormatChar3;
                case 4:  return normalized ? MTL::VertexFormatChar4Normalized  : MTL::VertexFormatChar4;
                case 9:  return normalized ? MTL::VertexFormatChar3Normalized  : MTL::VertexFormatChar3;
                case 16: return normalized ? MTL::VertexFormatChar4Normalized  : MTL::VertexFormatChar4;
                default: break;
            }
        }
        else if (type == TYPE_UNSIGNED_BYTE)
        {
            switch (size)
            {
                case 1:  return normalized ? MTL::VertexFormatUCharNormalized   : MTL::VertexFormatUChar;
                case 2:  return normalized ? MTL::VertexFormatUChar2Normalized  : MTL::VertexFormatUChar2;
                case 3:  return normalized ? MTL::VertexFormatUChar3Normalized  : MTL::VertexFormatUChar3;
                case 4:  return normalized ? MTL::VertexFormatUChar4Normalized  : MTL::VertexFormatUChar4;
                case 9:  return normalized ? MTL::VertexFormatUChar3Normalized  : MTL::VertexFormatUChar3;
                case 16: return normalized ? MTL::VertexFormatUChar4Normalized  : MTL::VertexFormatUChar4;
                default: break;
            }
        }
        else if (type == TYPE_SHORT)
        {
            switch (size)
            {
                case 1:  return normalized ? MTL::VertexFormatShortNormalized   : MTL::VertexFormatShort;
                case 2:  return normalized ? MTL::VertexFormatShort2Normalized  : MTL::VertexFormatShort2;
                case 3:  return normalized ? MTL::VertexFormatShort3Normalized  : MTL::VertexFormatShort3;
                case 4:  return normalized ? MTL::VertexFormatShort4Normalized  : MTL::VertexFormatShort4;
                case 9:  return normalized ? MTL::VertexFormatShort3Normalized  : MTL::VertexFormatShort3;
                case 16: return normalized ? MTL::VertexFormatShort4Normalized  : MTL::VertexFormatShort4;
                default: break;
            }
        }
        else if (type == TYPE_UNSIGNED_SHORT)
        {
            switch (size)
            {
                case 1:  return normalized ? MTL::VertexFormatUShortNormalized   : MTL::VertexFormatUShort;
                case 2:  return normalized ? MTL::VertexFormatUShort2Normalized  : MTL::VertexFormatUShort2;
                case 3:  return normalized ? MTL::VertexFormatUShort3Normalized  : MTL::VertexFormatUShort3;
                case 4:  return normalized ? MTL::VertexFormatUShort4Normalized  : MTL::VertexFormatUShort4;
                case 9:  return normalized ? MTL::VertexFormatUShort3Normalized  : MTL::VertexFormatUShort3;
                case 16: return normalized ? MTL::VertexFormatUShort4Normalized  : MTL::VertexFormatUShort4;
                default: break;
            }
        }
        else if (type == TYPE_FLOAT_MAT4 || type == TYPE_FLOAT_MAT3 || type == TYPE_FLOAT_MAT2)
        {
            // Metal doesn't have matrix vertex formats.
            // Typically you expand these into multiple attributes.
            return MTL::VertexFormatFloat4;
        }
        else if (type == TYPE_FLOAT_VEC4)
        {
            return MTL::VertexFormatFloat4;
        }

        assert(0 && "Unable to deduce Metal vertex format from dmGraphics::Type");
        return MTL::VertexFormatInvalid;
    }

    static inline MTL::BlendFactor GetMetalBlendFactor(BlendFactor factor)
    {
        const MTL::BlendFactor blend_factors[] = {
            MTL::BlendFactorZero,
            MTL::BlendFactorOne,
            MTL::BlendFactorSourceColor,
            MTL::BlendFactorOneMinusSourceColor,
            MTL::BlendFactorDestinationColor,
            MTL::BlendFactorOneMinusDestinationColor,
            MTL::BlendFactorSourceAlpha,
            MTL::BlendFactorOneMinusSourceAlpha,
            MTL::BlendFactorDestinationAlpha,
            MTL::BlendFactorOneMinusDestinationAlpha,
            MTL::BlendFactorSourceAlphaSaturated,
            MTL::BlendFactorBlendColor,
            MTL::BlendFactorOneMinusBlendColor,
            MTL::BlendFactorBlendAlpha,
            MTL::BlendFactorOneMinusBlendAlpha,
        };
        DM_STATIC_ASSERT(DM_ARRAY_SIZE(blend_factors) == BLEND_FACTOR_ONE_MINUS_CONSTANT_ALPHA + 1, Invalid_Metal_Blend_Factor_Count);
        assert(factor <= BLEND_FACTOR_ONE_MINUS_CONSTANT_ALPHA);
        return blend_factors[(int)factor];
    }

    static inline MTL::BlendOperation GetMetalBlendOperation(BlendEquation equation)
    {
        switch (equation)
        {
            case BLEND_EQUATION_ADD:              return MTL::BlendOperationAdd;
            case BLEND_EQUATION_SUBTRACT:         return MTL::BlendOperationSubtract;
            case BLEND_EQUATION_REVERSE_SUBTRACT: return MTL::BlendOperationReverseSubtract;
            case BLEND_EQUATION_MIN:              return MTL::BlendOperationMin;
            case BLEND_EQUATION_MAX:              return MTL::BlendOperationMax;
            default: break;
        }

        return MTL::BlendOperationAdd;
    }

    static inline bool MetalFormatSupportsBlending(MTL::PixelFormat format)
    {
        switch (format)
        {
            case MTL::PixelFormatR32Float:
            case MTL::PixelFormatRG32Float:
            case MTL::PixelFormatRGBA32Float:
            case MTL::PixelFormatR32Uint:
            case MTL::PixelFormatRGBA32Uint:
                return false;
            default:
                break;
        }

        return true;
    }

    static inline MTL::ColorWriteMask GetMetalColorWriteMask(uint8_t write_mask)
    {
        MTL::ColorWriteMask metal_write_mask = MTL::ColorWriteMaskNone;
        metal_write_mask |= (write_mask & DM_GRAPHICS_STATE_WRITE_R) ? MTL::ColorWriteMaskRed   : MTL::ColorWriteMaskNone;
        metal_write_mask |= (write_mask & DM_GRAPHICS_STATE_WRITE_G) ? MTL::ColorWriteMaskGreen : MTL::ColorWriteMaskNone;
        metal_write_mask |= (write_mask & DM_GRAPHICS_STATE_WRITE_B) ? MTL::ColorWriteMaskBlue  : MTL::ColorWriteMaskNone;
        metal_write_mask |= (write_mask & DM_GRAPHICS_STATE_WRITE_A) ? MTL::ColorWriteMaskAlpha : MTL::ColorWriteMaskNone;
        return metal_write_mask;
    }

    static inline MTL::CompareFunction GetMetalDepthTestFunc(CompareFunc func)
    {
        const MTL::CompareFunction compare_funcs[] = {
            MTL::CompareFunctionNever,
            MTL::CompareFunctionLess,
            MTL::CompareFunctionLessEqual,
            MTL::CompareFunctionGreater,
            MTL::CompareFunctionGreaterEqual,
            MTL::CompareFunctionEqual,
            MTL::CompareFunctionNotEqual,
            MTL::CompareFunctionAlways
        };
        return compare_funcs[(int)func];
    }

    static inline MTL::StencilOperation GetMetalStencilOperation(StencilOp op)
    {
        const MTL::StencilOperation stencil_ops[] = {
            MTL::StencilOperationKeep,
            MTL::StencilOperationZero,
            MTL::StencilOperationReplace,
            MTL::StencilOperationIncrementClamp,
            MTL::StencilOperationIncrementWrap,
            MTL::StencilOperationDecrementClamp,
            MTL::StencilOperationDecrementWrap,
            MTL::StencilOperationInvert,
        };
        DM_STATIC_ASSERT(DM_ARRAY_SIZE(stencil_ops) == STENCIL_OP_INVERT + 1, Invalid_Metal_Stencil_Operation_Count);
        assert(op <= STENCIL_OP_INVERT);
        return stencil_ops[(uint32_t) op];
    }

    static inline uint32_t GetVertexBufferStartIndex(const MetalProgram* program)
    {
        return dmMath::Max((uint32_t) program->m_BaseProgram.m_MaxBinding, (uint32_t) program->m_BaseProgram.m_MaxSet);
    }

    static const ShaderResourceBinding* GetVertexShaderInputForStream(const MetalProgram* program, const VertexDeclaration::Stream& stream)
    {
        const dmArray<ShaderResourceBinding>& inputs = program->m_BaseProgram.m_ShaderMeta.m_Inputs;

        for (uint32_t i = 0; i < inputs.Size(); ++i)
        {
            const ShaderResourceBinding& input = inputs[i];
            if ((input.m_StageFlags & SHADER_STAGE_FLAG_VERTEX) != 0 && input.m_NameHash == stream.m_NameHash)
            {
                return &input;
            }
        }

        return 0;
    }

    static uint32_t GetMatrixVertexInputColumnCount(const ShaderResourceBinding* input)
    {
        if (!input || input->m_Type.m_UseTypeIndex)
        {
            return 0;
        }

        switch (input->m_Type.m_ShaderType)
        {
            case ShaderDesc::SHADER_TYPE_MAT2: return 2;
            case ShaderDesc::SHADER_TYPE_MAT3: return 3;
            case ShaderDesc::SHADER_TYPE_MAT4: return 4;
            default:                           return 0;
        }
    }

    static bool CreatePipeline(MetalContext* context, MetalRenderTarget* rt, const PipelineState pipeline_state,  MetalProgram* program, VertexDeclaration** vertexDeclaration, uint32_t vertexDeclarationCount, MetalPipeline* pipeline)
    {
        NS::AutoreleasePool* pool = NS::AutoreleasePool::alloc()->init();
        MTL::VertexDescriptor* vertex_desc = MTL::VertexDescriptor::alloc()->init();
        uint32_t vx_buffer_start_ix = GetVertexBufferStartIndex(program);

        uint32_t sample_count = rt->m_Id == DM_RENDERTARGET_BACKBUFFER_ID ? context->m_MSAASampleCount : rt->m_Base.m_SampleCount;

        for (uint32_t buffer_index = 0; buffer_index < vertexDeclarationCount; ++buffer_index)
        {
            VertexDeclaration* vd = vertexDeclaration[buffer_index];

            for (uint32_t s = 0; s < vd->m_StreamCount; ++s)
            {
                const VertexDeclaration::Stream& stream = vd->m_Streams[s];
                const ShaderResourceBinding* vertex_input = GetVertexShaderInputForStream(program, stream);
                const uint32_t matrix_column_count = GetMatrixVertexInputColumnCount(vertex_input);
                const uint32_t column_count = matrix_column_count > 0 ? matrix_column_count : 1;
                const uint32_t column_size = matrix_column_count > 0 ? matrix_column_count : stream.m_Size;

                if (matrix_column_count > 0 && stream.m_Size != matrix_column_count * matrix_column_count)
                {
                    dmLogError("Invalid vertex stream size %u for matrix attribute '%s'", stream.m_Size, dmHashReverseSafe64(stream.m_NameHash));
                    continue;
                }

                // Metal represents a matrix stage input as one vector attribute per
                // column at consecutive locations. The vertex data is column-major,
                // so advance by one column for both the location and byte offset.
                for (uint32_t column = 0; column < column_count; ++column)
                {
                    uint32_t attr_index = stream.m_Location + column;
                    MTL::VertexAttributeDescriptor* attr = vertex_desc->attributes()->object(attr_index);

                    attr->setFormat(ConvertVertexFormat(stream.m_Type, column_size, stream.m_Normalize));
                    attr->setOffset(stream.m_Offset + column * column_size * GetTypeSize(stream.m_Type));
                    attr->setBufferIndex(buffer_index + vx_buffer_start_ix);
                }
            }

            // One layout per vertex buffer
            MTL::VertexBufferLayoutDescriptor* layout = vertex_desc->layouts()->object(buffer_index + vx_buffer_start_ix);

            layout->setStride(vd->m_Stride);
            layout->setStepFunction(ConvertStepFunction(vd->m_StepFunction));
            layout->setStepRate(1);
        }

        MTL::RenderPipelineDescriptor* pipeline_desc = MTL::RenderPipelineDescriptor::alloc()->init();
        pipeline_desc->setVertexFunction(program->m_VertexModule->m_Function);
        pipeline_desc->setFragmentFunction(program->m_FragmentModule->m_Function);
        pipeline_desc->setVertexDescriptor(vertex_desc);
        pipeline_desc->setSampleCount(sample_count);

        for (uint32_t i = 0; i < rt->m_ColorAttachmentCount; ++i)
        {
            MTL::RenderPipelineColorAttachmentDescriptor* colorAttachment = pipeline_desc->colorAttachments()->object(i);
            colorAttachment->setPixelFormat(rt->m_ColorFormat[i]);
            colorAttachment->setWriteMask(GetMetalColorWriteMask(pipeline_state.m_WriteColorMask));
            const bool blend_enabled = pipeline_state.m_BlendEnabled && MetalFormatSupportsBlending(rt->m_ColorFormat[i]);
            colorAttachment->setBlendingEnabled(blend_enabled);

            if (blend_enabled)
            {
                colorAttachment->setSourceRGBBlendFactor(GetMetalBlendFactor((BlendFactor) pipeline_state.m_BlendSrcFactor));
                colorAttachment->setDestinationRGBBlendFactor(GetMetalBlendFactor((BlendFactor) pipeline_state.m_BlendDstFactor));
                colorAttachment->setRgbBlendOperation(GetMetalBlendOperation((BlendEquation) pipeline_state.m_BlendEquationColor));
                colorAttachment->setSourceAlphaBlendFactor(GetMetalBlendFactor((BlendFactor) pipeline_state.m_BlendSrcFactorAlpha));
                colorAttachment->setDestinationAlphaBlendFactor(GetMetalBlendFactor((BlendFactor) pipeline_state.m_BlendDstFactorAlpha));
                colorAttachment->setAlphaBlendOperation(GetMetalBlendOperation((BlendEquation) pipeline_state.m_BlendEquationAlpha));
            }
        }
        pipeline_desc->setDepthAttachmentPixelFormat(MetalFormatHasDepth(rt->m_DepthStencilFormat) ? rt->m_DepthStencilFormat : MTL::PixelFormatInvalid);
        pipeline_desc->setStencilAttachmentPixelFormat(MetalFormatHasStencil(rt->m_DepthStencilFormat) ? rt->m_DepthStencilFormat : MTL::PixelFormatInvalid);

        NS::Error* error = nullptr;
        pipeline->m_RenderPipelineState = context->m_Device->newRenderPipelineState(pipeline_desc, &error);

        if (!pipeline->m_RenderPipelineState)
        {
            dmLogError("Failed to create Metal pipeline: %s", error ? error->localizedDescription()->utf8String() : "Unknown error");
            pipeline_desc->release();
            vertex_desc->release();
            pool->release();
            return false;
        }

        if (rt->m_DepthStencilFormat != MTL::PixelFormatInvalid)
        {
            MTL::DepthStencilDescriptor* ds = MTL::DepthStencilDescriptor::alloc()->init();

            if (pipeline_state.m_DepthTestEnabled)
            {
                ds->setDepthCompareFunction(GetMetalDepthTestFunc((CompareFunc) pipeline_state.m_DepthTestFunc));
                ds->setDepthWriteEnabled(pipeline_state.m_WriteDepth);   
            }
            else
            {
                ds->setDepthCompareFunction(MTL::CompareFunctionAlways);
                ds->setDepthWriteEnabled(false);
            }

            if (pipeline_state.m_StencilEnabled && MetalFormatHasStencil(rt->m_DepthStencilFormat))
            {
                MTL::StencilDescriptor* front = MTL::StencilDescriptor::alloc()->init();
                front->setStencilCompareFunction(GetMetalDepthTestFunc((CompareFunc) pipeline_state.m_StencilFrontTestFunc));
                front->setStencilFailureOperation(GetMetalStencilOperation((StencilOp) pipeline_state.m_StencilFrontOpFail));
                front->setDepthFailureOperation(GetMetalStencilOperation((StencilOp) pipeline_state.m_StencilFrontOpDepthFail));
                front->setDepthStencilPassOperation(GetMetalStencilOperation((StencilOp) pipeline_state.m_StencilFrontOpPass));
                front->setReadMask(pipeline_state.m_StencilCompareMask);
                front->setWriteMask(pipeline_state.m_StencilWriteMask);

                MTL::StencilDescriptor* back = MTL::StencilDescriptor::alloc()->init();
                back->setStencilCompareFunction(GetMetalDepthTestFunc((CompareFunc) pipeline_state.m_StencilBackTestFunc));
                back->setStencilFailureOperation(GetMetalStencilOperation((StencilOp) pipeline_state.m_StencilBackOpFail));
                back->setDepthFailureOperation(GetMetalStencilOperation((StencilOp) pipeline_state.m_StencilBackOpDepthFail));
                back->setDepthStencilPassOperation(GetMetalStencilOperation((StencilOp) pipeline_state.m_StencilBackOpPass));
                back->setReadMask(pipeline_state.m_StencilCompareMask);
                back->setWriteMask(pipeline_state.m_StencilWriteMask);

                if (rt->m_Id == DM_RENDERTARGET_BACKBUFFER_ID)
                {
                    ds->setFrontFaceStencil(front);
                    ds->setBackFaceStencil(back);
                }
                else
                {
                    // Offscreen rendering has the opposite effective winding,
                    // matching the cull-face adjustment in DrawSetup().
                    ds->setFrontFaceStencil(back);
                    ds->setBackFaceStencil(front);
                }
                front->release();
                back->release();
            }

            pipeline->m_DepthStencilState = context->m_Device->newDepthStencilState(ds);
            ds->release();
        }

        pipeline_desc->release();
        vertex_desc->release();
        pool->release();

        return true;
    }

    static bool CreateComputePipeline(MetalContext* context, MetalProgram* program, MetalPipeline* pipeline)
    {
        NS::Error* error = NULL;
        NS::AutoreleasePool* pool = NS::AutoreleasePool::alloc()->init();
        bool result = true;
        pipeline->m_ComputePipelineState = context->m_Device->newComputePipelineState(program->m_ComputeModule->m_Function, &error);
        if (!pipeline->m_ComputePipelineState)
        {
            dmLogError("Failed to create Metal compute pipeline: %s", error ? error->localizedDescription()->utf8String() : "Unknown error");
            result = false;
        }
        pool->release();
        return result;
    }

    static MetalPipeline* GetOrCreateComputePipeline(MetalContext* context, MetalProgram* program)
    {
        HashState64 pipeline_hash_state;
        dmHashInit64(&pipeline_hash_state, false);
        dmHashUpdateBuffer64(&pipeline_hash_state, &program->m_Hash, sizeof(program->m_Hash));
        uint64_t pipeline_hash = dmHashFinal64(&pipeline_hash_state);

        MetalPipeline* cached_pipeline = context->m_PipelineCache.Get(pipeline_hash);

        if (!cached_pipeline)
        {
            DM_MEMORY_SCOPE("Pipelines");
            MetalPipeline new_pipeline = {};

            if (!CreateComputePipeline(context, program, &new_pipeline))
            {
                return 0;
            }

            if (context->m_PipelineCache.Full())
            {
                context->m_PipelineCache.SetCapacity(32, context->m_PipelineCache.Capacity() + 4);
            }

            context->m_PipelineCache.Put(pipeline_hash, new_pipeline);
            cached_pipeline = context->m_PipelineCache.Get(pipeline_hash);
        }

        return cached_pipeline;
    }

    static bool MetalPrepareComputePipeline(HContext context, HProgram program)
    {
        return GetOrCreateComputePipeline((MetalContext*) context, (MetalProgram*) program) != 0;
    }

    static MetalPipeline* GetOrCreatePipeline(MetalContext* context, const PipelineState pipeline_state, MetalProgram* program, MetalRenderTarget* rt, VertexDeclaration** vertexDeclaration, uint32_t vertexDeclarationCount)
    {
        HashState64 pipeline_hash_state;
        dmHashInit64(&pipeline_hash_state, false);
        dmHashUpdateBuffer64(&pipeline_hash_state, &program->m_Hash, sizeof(program->m_Hash));
        dmHashUpdateBuffer64(&pipeline_hash_state, &pipeline_state, sizeof(pipeline_state));
        dmHashUpdateBuffer64(&pipeline_hash_state, &rt->m_Id, sizeof(rt->m_Id));

        for (int i = 0; i < vertexDeclarationCount; ++i)
        {
            HashVertexDeclarationWithStride(&pipeline_hash_state, vertexDeclaration[i]);
        }

        uint64_t pipeline_hash = dmHashFinal64(&pipeline_hash_state);

        MetalPipeline* cached_pipeline = context->m_PipelineCache.Get(pipeline_hash);

        if (!cached_pipeline)
        {
            DM_MEMORY_SCOPE("Pipelines");
            MetalPipeline new_pipeline = {};

            if (!CreatePipeline(context, rt, pipeline_state, program, vertexDeclaration, vertexDeclarationCount, &new_pipeline))
            {
                return 0;
            }

            if (context->m_PipelineCache.Full())
            {
                context->m_PipelineCache.SetCapacity(32, context->m_PipelineCache.Capacity() + 4);
            }

            context->m_PipelineCache.Put(pipeline_hash, new_pipeline);
            cached_pipeline = context->m_PipelineCache.Get(pipeline_hash);
        }

        return cached_pipeline;
    }

    static inline MTL::PixelFormat GetMetalPixelFormat(TextureFormat format)
    {
        switch (format)
        {
            case TEXTURE_FORMAT_LUMINANCE:         return MTL::PixelFormatR8Unorm;
            case TEXTURE_FORMAT_LUMINANCE_ALPHA:   return MTL::PixelFormatRG8Unorm;
            case TEXTURE_FORMAT_RGB:               return MTL::PixelFormatRGBA8Unorm; // expand RGB to RGBA
            case TEXTURE_FORMAT_RGBA:              return MTL::PixelFormatRGBA8Unorm;
            case TEXTURE_FORMAT_RGB_16BPP:         return MTL::PixelFormatB5G6R5Unorm; // closest 16-bit
            case TEXTURE_FORMAT_RGBA_16BPP:        return MTL::PixelFormatABGR4Unorm;
            case TEXTURE_FORMAT_DEPTH:             return MTL::PixelFormatInvalid;
            case TEXTURE_FORMAT_STENCIL:           return MTL::PixelFormatInvalid;

            // PVRTC
            case TEXTURE_FORMAT_RGB_PVRTC_2BPPV1:  return MTL::PixelFormatPVRTC_RGB_2BPP;
            case TEXTURE_FORMAT_RGB_PVRTC_4BPPV1:  return MTL::PixelFormatPVRTC_RGB_4BPP;
            case TEXTURE_FORMAT_RGBA_PVRTC_2BPPV1: return MTL::PixelFormatPVRTC_RGBA_2BPP;
            case TEXTURE_FORMAT_RGBA_PVRTC_4BPPV1: return MTL::PixelFormatPVRTC_RGBA_4BPP;

            // ETC2
            case TEXTURE_FORMAT_RGB_ETC1:          return MTL::PixelFormatETC2_RGB8;
            case TEXTURE_FORMAT_RGBA_ETC2:         return MTL::PixelFormatEAC_RGBA8;

            // BC / DXT (macOS only)
            case TEXTURE_FORMAT_RGB_BC1:           return MTL::PixelFormatBC1_RGBA;
            case TEXTURE_FORMAT_RGBA_BC3:          return MTL::PixelFormatBC3_RGBA;
            case TEXTURE_FORMAT_RGBA_BC7:          return MTL::PixelFormatBC7_RGBAUnorm;
            case TEXTURE_FORMAT_R_BC4:             return MTL::PixelFormatBC4_RUnorm;
            case TEXTURE_FORMAT_RG_BC5:            return MTL::PixelFormatBC5_RGUnorm;

            // Floating point
            case TEXTURE_FORMAT_RGB16F:            return MTL::PixelFormatRGBA16Float; // expand RGB -> RGBA
            case TEXTURE_FORMAT_RGB32F:            return MTL::PixelFormatRGBA32Float; // expand RGB -> RGBA
            case TEXTURE_FORMAT_RGBA16F:           return MTL::PixelFormatRGBA16Float;
            case TEXTURE_FORMAT_RGBA32F:           return MTL::PixelFormatRGBA32Float;
            case TEXTURE_FORMAT_R16F:              return MTL::PixelFormatR16Float;
            case TEXTURE_FORMAT_RG16F:             return MTL::PixelFormatRG16Float;
            case TEXTURE_FORMAT_R32F:              return MTL::PixelFormatR32Float;
            case TEXTURE_FORMAT_RG32F:             return MTL::PixelFormatRG32Float;

            // Unsigned integer
            case TEXTURE_FORMAT_RGBA32UI:          return MTL::PixelFormatRGBA32Uint;
            case TEXTURE_FORMAT_R32UI:             return MTL::PixelFormatR32Uint;
            case TEXTURE_FORMAT_BGRA8U:            return MTL::PixelFormatBGRA8Unorm;

            // ASTC
            case TEXTURE_FORMAT_RGBA_ASTC_4X4:    return MTL::PixelFormatASTC_4x4_LDR;
            case TEXTURE_FORMAT_RGBA_ASTC_5X4:    return MTL::PixelFormatASTC_5x4_LDR;
            case TEXTURE_FORMAT_RGBA_ASTC_5X5:    return MTL::PixelFormatASTC_5x5_LDR;
            case TEXTURE_FORMAT_RGBA_ASTC_6X5:    return MTL::PixelFormatASTC_6x5_LDR;
            case TEXTURE_FORMAT_RGBA_ASTC_6X6:    return MTL::PixelFormatASTC_6x6_LDR;
            case TEXTURE_FORMAT_RGBA_ASTC_8X5:    return MTL::PixelFormatASTC_8x5_LDR;
            case TEXTURE_FORMAT_RGBA_ASTC_8X6:    return MTL::PixelFormatASTC_8x6_LDR;
            case TEXTURE_FORMAT_RGBA_ASTC_8X8:    return MTL::PixelFormatASTC_8x8_LDR;
            case TEXTURE_FORMAT_RGBA_ASTC_10X5:   return MTL::PixelFormatASTC_10x5_LDR;
            case TEXTURE_FORMAT_RGBA_ASTC_10X6:   return MTL::PixelFormatASTC_10x6_LDR;
            case TEXTURE_FORMAT_RGBA_ASTC_10X8:   return MTL::PixelFormatASTC_10x8_LDR;
            case TEXTURE_FORMAT_RGBA_ASTC_10X10:  return MTL::PixelFormatASTC_10x10_LDR;
            case TEXTURE_FORMAT_RGBA_ASTC_12X10:  return MTL::PixelFormatASTC_12x10_LDR;
            case TEXTURE_FORMAT_RGBA_ASTC_12X12:  return MTL::PixelFormatASTC_12x12_LDR;

            default: return MTL::PixelFormatInvalid;
        }
    }

    static inline MetalTexture* GetDefaultTexture(MetalContext* context, ShaderDesc::ShaderDataType type)
    {
        switch(type)
        {
            case ShaderDesc::SHADER_TYPE_RENDER_PASS_INPUT:
            case ShaderDesc::SHADER_TYPE_TEXTURE2D:
            case ShaderDesc::SHADER_TYPE_SAMPLER:
            case ShaderDesc::SHADER_TYPE_SAMPLER2D:       return context->m_DefaultTexture2D;
            case ShaderDesc::SHADER_TYPE_SAMPLER3D:       return context->m_DefaultTexture3D;
            case ShaderDesc::SHADER_TYPE_SAMPLER2D_ARRAY: return context->m_DefaultTexture2DArray;
            case ShaderDesc::SHADER_TYPE_SAMPLER_CUBE:    return context->m_DefaultTextureCubeMap;
            case ShaderDesc::SHADER_TYPE_UTEXTURE2D:      return context->m_DefaultTexture2D32UI;
            case ShaderDesc::SHADER_TYPE_IMAGE2D:
            case ShaderDesc::SHADER_TYPE_UIMAGE2D:        return context->m_DefaultStorageImage2D;
            default:break;
        }
        return 0x0;
    }

    static inline bool RequiresSampler(ShaderDesc::ShaderDataType type)
    {
        return type == ShaderDesc::SHADER_TYPE_SAMPLER2D ||
               type == ShaderDesc::SHADER_TYPE_SAMPLER3D ||
               type == ShaderDesc::SHADER_TYPE_SAMPLER_CUBE ||
               type == ShaderDesc::SHADER_TYPE_SAMPLER2D_ARRAY ||
               type == ShaderDesc::SHADER_TYPE_SAMPLER ||
               type == ShaderDesc::SHADER_TYPE_SAMPLER3D_ARRAY;
    }

    static void CommitUniforms(MetalContext* context,
        void* encoder_raw,
        MetalConstantScratchBuffer* scratch_buffer,
        MetalArgumentBufferPool* argument_buffer_pool,
        MetalProgram* program,
        uint32_t alignment,
        bool is_compute)
    {
        MTL::RenderCommandEncoder* renc = NULL;
        MTL::ComputeCommandEncoder* cenc = NULL;

        if (is_compute)
            cenc = (MTL::ComputeCommandEncoder*) encoder_raw;
        else
            renc = (MTL::RenderCommandEncoder*) encoder_raw;

        const uint32_t first_stage = is_compute ? ShaderDesc::SHADER_TYPE_COMPUTE : ShaderDesc::SHADER_TYPE_VERTEX;
        const uint32_t last_stage = is_compute ? ShaderDesc::SHADER_TYPE_COMPUTE : ShaderDesc::SHADER_TYPE_FRAGMENT;
        for (uint32_t stage = first_stage; stage <= last_stage; ++stage)
        {
            for (int i = 0; i < program->m_BaseProgram.m_MaxSet; ++i)
            {
                if (program->m_ArgumentEncoders[stage][i])
                {
                    program->m_ArgumentBufferBindings[stage][i] = argument_buffer_pool->Bind(context, program->m_ArgumentEncoders[stage][i]);
                }
            }

            ProgramResourceBindingIterator it(&program->m_BaseProgram);
            const ProgramResourceBinding* next;
            while ((next = it.Next()))
            {
                ShaderResourceBinding* res        = next->m_Res;
                MTL::ArgumentEncoder* arg_encoder = program->m_ArgumentEncoders[stage][res->m_Set];

                uint32_t msl_index = program->m_ResourceToMslIndex[stage][res->m_Set][res->m_Binding];

                if (!arg_encoder || msl_index == UINT32_MAX)
                    continue;

                switch (res->m_BindingFamily)
                {
                    case BINDING_FAMILY_UNIFORM_BUFFER:
                    {
                        MetalUniformBuffer* bound_ubo = context->m_CurrentUniformBuffers[res->m_Set][res->m_Binding];

                        if (bound_ubo)
                        {
                            UniformBufferLayout* pgm_layout = (UniformBufferLayout*) next->m_BindingUserData;
                            if (!IsUniformBufferLayoutCompatible(bound_ubo->m_BaseUniformBuffer.m_Layout,
                                                                 bound_ubo->m_BaseUniformBuffer.m_Size,
                                                                 *pgm_layout,
                                                                 res->m_BindingInfo.m_BlockSize))
                            {
                                dmLogWarning("Uniform buffer with hash %u has an incompatible layout with the currently bound program at the shader binding '%s' (hash=%u)",
                                    bound_ubo->m_BaseUniformBuffer.m_Layout,
                                    res->m_Name,
                                    *pgm_layout);
                                MetalDisableUniformBuffer((HContext) context, (HUniformBuffer) bound_ubo);
                                bound_ubo = 0;
                            }
                        }

                        if (bound_ubo)
                        {
                            arg_encoder->setBuffer(bound_ubo->m_DeviceBuffer.m_Buffer, 0, (NSUInteger) msl_index);

                            if (is_compute)
                                UseResourceCached(context, cenc, bound_ubo->m_DeviceBuffer.m_Buffer, MTL::ResourceUsageRead);
                            else
                                UseResourceCached(context, renc, bound_ubo->m_DeviceBuffer.m_Buffer, MTL::ResourceUsageRead);
                        }
                        else
                        {
                            const uint32_t uniform_size = DM_ALIGN(res->m_BindingInfo.m_BlockSize, alignment);
                            uint32_t offset = DM_ALIGN(scratch_buffer->m_MappedDataCursor, alignment);

                            memcpy(reinterpret_cast<uint8_t*>(scratch_buffer->m_DeviceBuffer.m_Buffer->contents()) + offset,
                                   &program->m_UniformData[next->m_UniformBufferOffset],
                                   res->m_BindingInfo.m_BlockSize);

                            arg_encoder->setBuffer(scratch_buffer->m_DeviceBuffer.m_Buffer, (NSUInteger) offset, (NSUInteger) msl_index);
                            scratch_buffer->m_MappedDataCursor = offset + uniform_size;
                        }
                    } break;

                    case BINDING_FAMILY_TEXTURE:
                    {
                        MetalTexture* texture = GetAssetFromContainer<MetalTexture>(context->m_BaseContext.m_AssetHandleContainer, context->m_TextureUnits[next->m_TextureUnit]);

                        if (texture == 0x0)
                        {
                            texture = GetDefaultTexture(context, res->m_Type.m_ShaderType);
                        }

                        if (res->m_Type.m_ShaderType == ShaderDesc::SHADER_TYPE_SAMPLER)
                        {
                            MetalTextureSampler* sampler = &context->m_TextureSamplers[texture->m_TextureSamplerIndex];
                            arg_encoder->setSamplerState(sampler->m_Sampler, msl_index);
                        }
                        else
                        {
                            arg_encoder->setTexture(texture->m_Texture, msl_index);

                            // Handle combined sampler types
                            if (RequiresSampler(res->m_Type.m_ShaderType))
                            {
                                MetalTextureSampler* sampler = &context->m_TextureSamplers[texture->m_TextureSamplerIndex];
                                arg_encoder->setSamplerState(sampler->m_Sampler, msl_index + 1);
                            }
                        }

                        if (is_compute)
                            UseResourceCached(context, cenc, texture->m_Texture, texture->m_Usage);
                        else
                            UseResourceCached(context, renc, texture->m_Texture, texture->m_Usage);
                    } break;

                    case BINDING_FAMILY_STORAGE_BUFFER:
                    {
                        MetalStorageBufferBinding binding = context->m_CurrentStorageBuffers[res->m_Set][res->m_Binding];
                        MetalStorageBuffer* buffer = (MetalStorageBuffer*) binding.m_Buffer;
                        assert(buffer);
                        arg_encoder->setBuffer(buffer->m_DeviceBuffer.m_Buffer, binding.m_BufferOffset, (NSUInteger) msl_index);
                        uint8_t access_flags = res->m_AccessFlags;

                        if (access_flags == SHADER_RESOURCE_ACCESS_NONE)
                        {
                            access_flags = SHADER_RESOURCE_ACCESS_READ | SHADER_RESOURCE_ACCESS_WRITE;
                        }

                        MTL::ResourceUsage usage = (MTL::ResourceUsage) 0;
                        if (access_flags & SHADER_RESOURCE_ACCESS_READ)
                        {
                            usage = (MTL::ResourceUsage)(usage | MTL::ResourceUsageRead);
                        }
                        if (access_flags & SHADER_RESOURCE_ACCESS_WRITE)
                        {
                            usage = (MTL::ResourceUsage)(usage | MTL::ResourceUsageWrite);
                        }

                        if (is_compute)
                            UseResourceCached(context, cenc, buffer->m_DeviceBuffer.m_Buffer, usage);
                        else
                        {
                            MTL::RenderStages stages = 0;
                            if (res->m_StageFlags & SHADER_STAGE_FLAG_VERTEX) stages |= MTL::RenderStageVertex;
                            if (res->m_StageFlags & SHADER_STAGE_FLAG_FRAGMENT) stages |= MTL::RenderStageFragment;
                            if (!stages) stages = MTL::RenderStageVertex | MTL::RenderStageFragment;
                            // Declare each draw's actual access and stages; the
                            // residency-only overload/cache cannot protect hazards.
                            renc->useResource(buffer->m_DeviceBuffer.m_Buffer, usage, stages);
                        }
                    } break;
                    case BINDING_FAMILY_GENERIC:
                        break;

                    default:
                        break;
                }
            }

        }

        // Uniform data placed in the scratch buffer is referenced indirectly through
        // the argument buffer, so tell Metal the encoder will read from it.
        if (is_compute)
            UseResourceCached(context, cenc, scratch_buffer->m_DeviceBuffer.m_Buffer, MTL::ResourceUsageRead);
        else
            UseResourceCached(context, renc, scratch_buffer->m_DeviceBuffer.m_Buffer, MTL::ResourceUsageRead);

        for (uint32_t stage = first_stage; stage <= last_stage; ++stage)
        {
            for (uint32_t set = 0; set < program->m_BaseProgram.m_MaxSet; ++set)
            {
                if (!program->m_ArgumentEncoders[stage][set])
                    continue;
                MetalArgumentBinding& arg_binding = program->m_ArgumentBufferBindings[stage][set];
                if (is_compute)
                {
                    UseResourceCached(context, cenc, arg_binding.m_Buffer, MTL::ResourceUsageRead);
                    cenc->setBuffer(arg_binding.m_Buffer, arg_binding.m_Offset, set);
                }
                else if (stage == ShaderDesc::SHADER_TYPE_VERTEX)
                {
                    UseResourceCached(context, renc, arg_binding.m_Buffer, MTL::ResourceUsageRead);
                    if (context->m_CurrentVertexArgumentBuffer[set] != arg_binding.m_Buffer)
                    {
                        renc->setVertexBuffer(arg_binding.m_Buffer, arg_binding.m_Offset, set);
                        context->m_CurrentVertexArgumentBuffer[set] = arg_binding.m_Buffer;
                    }
                    else if (context->m_CurrentVertexArgumentBufferOffset[set] != arg_binding.m_Offset)
                        renc->setVertexBufferOffset(arg_binding.m_Offset, set);
                    context->m_CurrentVertexArgumentBufferOffset[set] = arg_binding.m_Offset;
                }
                else
                {
                    UseResourceCached(context, renc, arg_binding.m_Buffer, MTL::ResourceUsageRead);
                    if (context->m_CurrentFragmentArgumentBuffer[set] != arg_binding.m_Buffer)
                    {
                        renc->setFragmentBuffer(arg_binding.m_Buffer, arg_binding.m_Offset, set);
                        context->m_CurrentFragmentArgumentBuffer[set] = arg_binding.m_Buffer;
                    }
                    else if (context->m_CurrentFragmentArgumentBufferOffset[set] != arg_binding.m_Offset)
                        renc->setFragmentBufferOffset(arg_binding.m_Offset, set);
                    context->m_CurrentFragmentArgumentBufferOffset[set] = arg_binding.m_Offset;
                }
            }
        }
    }

    static void DrawSetupCompute(MetalContext* context, MTL::ComputeCommandEncoder* encoder)
    {
        MetalFrameResource& frame = GetCurrentFrameResource(context);

        frame.m_ConstantScratchBuffer.EnsureSize(context, context->m_CurrentProgram->m_UniformDataSizeAligned);
        ResetComputeEncoderStateCache(context);

        MetalPipeline* pipeline = GetOrCreateComputePipeline(context, context->m_CurrentProgram);
        assert(pipeline);

        CommitUniforms(context, encoder, &frame.m_ConstantScratchBuffer, &frame.m_ArgumentBufferPool, context->m_CurrentProgram, UNIFORM_BUFFER_ALIGNMENT, true);

        encoder->setComputePipelineState(pipeline->m_ComputePipelineState);
    }

    static void DrawSetup(MetalContext* context)
    {
        const dmArray<ShaderResourceBinding>& resources = context->m_CurrentProgram->m_BaseProgram.m_ShaderMeta.m_StorageBuffers;
        for (uint32_t i = 0; i < resources.Size(); ++i)
        {
            const ShaderResourceBinding& resource = resources[i];
            MetalStorageBuffer* buffer = (MetalStorageBuffer*) context->m_CurrentStorageBuffers[resource.m_Set][resource.m_Binding].m_Buffer;
            const uint8_t access = resource.m_AccessFlags ? resource.m_AccessFlags : SHADER_RESOURCE_ACCESS_READ | SHADER_RESOURCE_ACCESS_WRITE;
            if (buffer && context->m_RenderTargetBound && buffer->m_LastRenderPass == context->m_RenderPassSerial &&
                ((access | buffer->m_RenderPassAccess) & SHADER_RESOURCE_ACCESS_WRITE))
            {
                // Apple GPUs cannot use render memory barriers with fragment
                // stages in the source. A new encoder handles all stage pairs.
                SuspendRenderPass(context);
                break;
            }
        }
        MetalRenderTarget* current_rt = GetAssetFromContainer<MetalRenderTarget>(context->m_BaseContext.m_AssetHandleContainer, context->m_CurrentRenderTarget);
        BeginRenderPass(context, context->m_CurrentRenderTarget);
        for (uint32_t i = 0; i < resources.Size(); ++i)
        {
            const ShaderResourceBinding& resource = resources[i];
            MetalStorageBuffer* buffer = (MetalStorageBuffer*) context->m_CurrentStorageBuffers[resource.m_Set][resource.m_Binding].m_Buffer;
            if (!buffer) continue;
            if (buffer->m_LastRenderPass != context->m_RenderPassSerial) buffer->m_RenderPassAccess = 0;
            buffer->m_LastRenderPass = context->m_RenderPassSerial;
            buffer->m_RenderPassAccess |= resource.m_AccessFlags ? resource.m_AccessFlags : SHADER_RESOURCE_ACCESS_READ | SHADER_RESOURCE_ACCESS_WRITE;
        }

        MetalFrameResource& frame = GetCurrentFrameResource(context);
        MTL::RenderCommandEncoder* encoder = frame.m_RenderCommandEncoder;

        VertexDeclaration* vx_declarations[MAX_VERTEX_BUFFERS] = {};
        uint32_t num_vx_buffers = 0;
        uint32_t vx_buffer_start_ix = GetVertexBufferStartIndex(context->m_CurrentProgram);

        for (int i = 0; i < MAX_VERTEX_BUFFERS; ++i)
        {
            if (context->m_CurrentVertexBuffer[i] && context->m_CurrentVertexDeclaration[i])
            {
                vx_declarations[num_vx_buffers] = context->m_CurrentVertexDeclaration[i];
                const uint32_t slot = num_vx_buffers + vx_buffer_start_ix;
                const uint32_t buffer_offset = context->m_CurrentVertexBufferOffset[i];
                MTL::Buffer* vertex_buffer = context->m_CurrentVertexBuffer[i]->m_Buffer;

                assert(slot < MAX_VERTEX_BUFFER_SLOTS);

                if (context->m_CurrentVertexBufferBindings[slot] != vertex_buffer)
                {
                    encoder->setVertexBuffer(vertex_buffer, buffer_offset, slot);
                    context->m_CurrentVertexBufferBindings[slot] = vertex_buffer;
                }
                else if (context->m_CurrentVertexBufferBindingOffsets[slot] != buffer_offset)
                {
                    encoder->setVertexBufferOffset(buffer_offset, slot);
                }
                context->m_CurrentVertexBufferBindingOffsets[slot] = buffer_offset;

                num_vx_buffers++;
            }
        }

        // Shared uniform blocks are encoded independently for both render stages.
        frame.m_ConstantScratchBuffer.EnsureSize(context, 2 * context->m_CurrentProgram->m_UniformDataSizeAligned);

        PipelineState pipeline_state_draw = context->m_PipelineState;

        MetalPipeline* pipeline = GetOrCreatePipeline(context, pipeline_state_draw,
            context->m_CurrentProgram, current_rt, vx_declarations, num_vx_buffers);
        assert(pipeline);

        if (pipeline != context->m_CurrentPipeline)
        {
            encoder->setRenderPipelineState(pipeline->m_RenderPipelineState);
            if (pipeline->m_DepthStencilState)
            {
                encoder->setDepthStencilState(pipeline->m_DepthStencilState);
            }
            context->m_CurrentPipeline = pipeline;
        }

        if (context->m_ViewportChanged)
        {
            MTL::Viewport& viewport = context->m_EncoderViewport;
            viewport.originX = context->m_MainViewport.m_X;
            viewport.width = context->m_MainViewport.m_W;
            if (current_rt->m_Id == DM_RENDERTARGET_BACKBUFFER_ID)
            {
                viewport.originY = current_rt->m_Height - context->m_MainViewport.m_Y;
                viewport.height = -(double) context->m_MainViewport.m_H;
            }
            else
            {
                viewport.originY = context->m_MainViewport.m_Y;
                viewport.height = context->m_MainViewport.m_H;
            }

            encoder->setViewport(viewport);
            context->m_ViewportChanged = 0;
        }

        if (context->m_ScissorChanged)
        {
            const uint32_t rt_width = current_rt->m_Width;
            const uint32_t rt_height = current_rt->m_Height;
            MTL::ScissorRect scissor = {0, 0, rt_width, rt_height};
            if (pipeline_state_draw.m_ScissorTestEnabled)
            {
                scissor = current_rt->m_Scissor;
                if (current_rt->m_Id == DM_RENDERTARGET_BACKBUFFER_ID)
                {
                    scissor.y = rt_height > scissor.y + scissor.height ? rt_height - scissor.y - scissor.height : 0;
                }
                scissor.width = scissor.x < rt_width ? dmMath::Min((uint32_t)scissor.width, rt_width - (uint32_t)scissor.x) : 0;
                scissor.height = scissor.y < rt_height ? dmMath::Min((uint32_t)scissor.height, rt_height - (uint32_t)scissor.y) : 0;
            }

            context->m_EncoderScissor = scissor;
            context->m_ScissorChanged = 0;
            encoder->setScissorRect(scissor);
        }

        MTL::CullMode cull_mode = MTL::CullModeNone;
        if (pipeline_state_draw.m_CullFaceEnabled)
        {
            if (pipeline_state_draw.m_CullFaceType == FACE_TYPE_BACK)
            {
                cull_mode = MTL::CullModeBack;
            }
            else if (pipeline_state_draw.m_CullFaceType == FACE_TYPE_FRONT)
            {
                cull_mode = MTL::CullModeFront;
            }
        }

        if (context->m_CullFaceChanged)
        {
            // Match the offscreen viewport's winding for culling, two-sided
            // stencil and the fragment shader's front_facing input.
            if (current_rt->m_Id != DM_RENDERTARGET_BACKBUFFER_ID)
            {
                pipeline_state_draw.m_FaceWinding = pipeline_state_draw.m_FaceWinding == FACE_WINDING_CCW ? FACE_WINDING_CW : FACE_WINDING_CCW;
            }
            const MTL::Winding winding = pipeline_state_draw.m_FaceWinding == FACE_WINDING_CW ?
                MTL::WindingClockwise : MTL::WindingCounterClockwise;
            encoder->setCullMode(cull_mode);
            encoder->setFrontFacingWinding(winding);
            context->m_CullFaceChanged = 0;
        }

        if (context->m_PolygonOffsetChanged)
        {
            if (pipeline_state_draw.m_PolygonOffsetFillEnabled)
            {
                encoder->setDepthBias(context->m_PolygonOffsetUnits, context->m_PolygonOffsetFactor, 0.0f);
            }
            else
            {
                encoder->setDepthBias(0.0f, 0.0f, 0.0f);
            }
            context->m_PolygonOffsetChanged = 0;
        }

        if (pipeline_state_draw.m_StencilEnabled && MetalFormatHasStencil(current_rt->m_DepthStencilFormat))
        {
            encoder->setStencilReferenceValue(pipeline_state_draw.m_StencilReference);
        }

        CommitUniforms(context, encoder, &frame.m_ConstantScratchBuffer, &frame.m_ArgumentBufferPool, context->m_CurrentProgram, UNIFORM_BUFFER_ALIGNMENT, false);
    }

    static MTL::PrimitiveType ConvertPrimitiveType(PrimitiveType prim_type)
    {
        switch (prim_type)
        {
            case PRIMITIVE_TRIANGLES:      return MTL::PrimitiveTypeTriangle;
            case PRIMITIVE_TRIANGLE_STRIP: return MTL::PrimitiveTypeTriangleStrip;
            case PRIMITIVE_LINES:          return MTL::PrimitiveTypeLine;
            //case PRIMITIVE_LINE_STRIP:     return MTL::PrimitiveTypeLineStrip;
            //case PRIMITIVE_POINTS:         return MTL::PrimitiveTypePoint;
            default: break;
        }
        return MTL::PrimitiveTypeTriangle;
    }

    static void MetalDrawElements(HContext _context, PrimitiveType prim_type, uint32_t first, uint32_t count, Type type, HIndexBuffer index_buffer, uint32_t instance_count)
    {
        DM_PROFILE(__FUNCTION__);
        DM_PROPERTY_ADD_U32(rmtp_DrawCalls, 1);

        MetalContext* context = (MetalContext*)_context;
        assert(context->m_FrameBegun);

        DrawSetup(context);

        // Index buffer setup
        MetalDeviceBuffer* ib = (MetalDeviceBuffer*) index_buffer;
        assert(ib);
        assert(ib->m_Buffer);

        MTL::IndexType metal_index_type = (type == TYPE_UNSIGNED_INT)
            ? MTL::IndexTypeUInt32
            : MTL::IndexTypeUInt16;

        // The `first` value is a byte offset, similar to Vulkan’s.
        NSUInteger index_offset = first;

        MTL::PrimitiveType metal_prim_type = ConvertPrimitiveType(prim_type);
        MetalFrameResource& frame = GetCurrentFrameResource(context);

        // Perform the draw
        if (instance_count > 1)
        {
            frame.m_RenderCommandEncoder->drawIndexedPrimitives(metal_prim_type, count, metal_index_type, ib->m_Buffer, index_offset, instance_count);
        }
        else
        {
            frame.m_RenderCommandEncoder->drawIndexedPrimitives(metal_prim_type, count, metal_index_type, ib->m_Buffer, index_offset);
        }
    }

    static void MetalDrawElementsIndirect(HContext _context, PrimitiveType primitive, Type index_type, HIndexBuffer indices, HStorageBuffer arguments, uint32_t offset)
    {
        DM_PROFILE(__FUNCTION__);
        DM_PROPERTY_ADD_U32(rmtp_DrawCalls, 1);
        MetalContext* context = (MetalContext*)_context;
        DrawSetup(context);
        MetalDeviceBuffer*  index_buffer = (MetalDeviceBuffer*)indices;
        MetalStorageBuffer* argument_buffer = (MetalStorageBuffer*)arguments;
        MTL::IndexType      type = index_type == TYPE_UNSIGNED_INT ? MTL::IndexTypeUInt32 : MTL::IndexTypeUInt16;
        GetCurrentFrameResource(context).m_RenderCommandEncoder->drawIndexedPrimitives(
            ConvertPrimitiveType(primitive), type, index_buffer->m_Buffer, 0, argument_buffer->m_DeviceBuffer.m_Buffer, offset);
    }

    static void MetalDraw(HContext _context, PrimitiveType prim_type, uint32_t first, uint32_t count, uint32_t instance_count)
    {
        DM_PROFILE(__FUNCTION__);
        DM_PROPERTY_ADD_U32(rmtp_DrawCalls, 1);

        MetalContext* context = (MetalContext*)_context;
        assert(context->m_FrameBegun);

        DrawSetup(context);

        MTL::PrimitiveType metal_prim_type = ConvertPrimitiveType(prim_type);
        MetalFrameResource& frame = GetCurrentFrameResource(context);

        if (instance_count > 1)
        {
            frame.m_RenderCommandEncoder->drawPrimitives(metal_prim_type, first, count, instance_count);
        }
        else
        {
            frame.m_RenderCommandEncoder->drawPrimitives(metal_prim_type, first, count);
        }
    }

    static void MetalDispatchCompute(HContext _context, uint32_t group_count_x, uint32_t group_count_y, uint32_t group_count_z)
    {
        DM_PROFILE(__FUNCTION__);
        DM_PROPERTY_ADD_U32(rmtp_DispatchCalls, 1);
        MetalContext* context = (MetalContext*) _context;
        MetalProgram* program = context->m_CurrentProgram;
        assert(program);

        // A dispatch can sample the current target before the next draw or target switch.
        BeginPendingRenderTargetClear(context);
        SuspendRenderPass(context);

        MetalFrameResource& frame = GetCurrentFrameResource(context);

        NS::AutoreleasePool* pool = NS::AutoreleasePool::alloc()->init();
        MTL::ComputeCommandEncoder* encoder = frame.m_CommandBuffer->computeCommandEncoder();
        if (encoder)
        {
            encoder->retain();
        }
        pool->release();

        DrawSetupCompute(context, encoder);

        encoder->dispatchThreadgroups(
            MTL::Size{ group_count_x, group_count_y, group_count_z },
            MTL::Size{ program->m_WorkGroupSize[0], program->m_WorkGroupSize[1], program->m_WorkGroupSize[2] }
        );

        encoder->endEncoding();
        encoder->release();
    }

    static MetalShaderModule* CreateShaderModule(MTL::Device* device, const char* src, uint32_t src_size, char* error_buffer, uint32_t error_buffer_size)
    {
        char* null_terminated_buffer = new char[src_size + 1];
        memcpy(null_terminated_buffer, src, src_size);
        null_terminated_buffer[src_size] = 0;

        NS::Error* error  = 0;
        MTL::Library* library = device->newLibrary(NS::String::string(null_terminated_buffer, NS::StringEncoding::UTF8StringEncoding), 0, &error);

        delete[] null_terminated_buffer;

        if (error)
        {
            if (error_buffer && error_buffer_size)
            {
                dmSnPrintf(error_buffer, error_buffer_size, "%s", error->localizedDescription()->utf8String());
            }
            return 0;
        }

        MetalShaderModule* module = new MetalShaderModule;
        module->m_Library = library;
        module->m_Function = library->newFunction(NS::String::string("main0", NS::StringEncoding::UTF8StringEncoding));

        HashState64 shader_hash_state;
        dmHashInit64(&shader_hash_state, false);
        dmHashUpdateBuffer64(&shader_hash_state, src, (uint32_t) src_size);
        module->m_Hash = dmHashFinal64(&shader_hash_state);

        return module;
    }

    static void DeleteShaderModule(MetalShaderModule* module)
    {
        if (!module)
        {
            return;
        }
        if (module->m_Function)
        {
            module->m_Function->release();
        }
        if (module->m_Library)
        {
            module->m_Library->release();
        }
        delete module;
    }

    static void ReleaseMetalProgramNativeResources(MetalProgram* program)
    {
        DeleteShaderModule(program->m_VertexModule);
        DeleteShaderModule(program->m_FragmentModule);
        DeleteShaderModule(program->m_ComputeModule);
        program->m_VertexModule = 0;
        program->m_FragmentModule = 0;
        program->m_ComputeModule = 0;

        for (uint32_t stage = 0; stage < 3; ++stage)
        {
            for (uint32_t i = 0; i < MAX_SET_COUNT; ++i)
            {
                if (program->m_ArgumentEncoders[stage][i])
                {
                    program->m_ArgumentEncoders[stage][i]->release();
                    program->m_ArgumentEncoders[stage][i] = 0;
                }
                program->m_ArgumentBufferBindings[stage][i] = {};
            }
        }

        delete[] program->m_UniformData;
        program->m_UniformData = 0;
        program->m_Hash = 0;
        program->m_UniformDataSizeAligned = 0;
        program->m_UniformBufferCount = 0;
        program->m_StorageBufferCount = 0;
        program->m_TextureSamplerCount = 0;
        memset(program->m_ResourceToMslIndex, 0xff, sizeof(program->m_ResourceToMslIndex));
        memset(program->m_WorkGroupSize, 0, sizeof(program->m_WorkGroupSize));
    }

    static void CreateProgramResourceBindings(MetalProgram* program, ResourceBindingDesc bindings[MAX_SET_COUNT][MAX_BINDINGS_PER_SET_COUNT], MetalShaderModule** shaders, ShaderDesc::Shader** ddf_shaders, uint32_t num_shaders)
    {
        ProgramResourceBindingsInfo binding_info = {};
        FillProgramResourceBindings(&program->m_BaseProgram, bindings, UNIFORM_BUFFER_ALIGNMENT, STORAGE_BUFFER_ALIGNMENT, binding_info);

        memset(program->m_ResourceToMslIndex, 0xff, sizeof(program->m_ResourceToMslIndex));
        for (int i = 0; i < num_shaders; ++i)
        {
            ShaderDesc::Shader* ddf = ddf_shaders[i];

            for (int j = 0; j < ddf->m_MslResourceMapping.m_Count; ++j)
            {
                ShaderDesc::MSLResourceMapping* entry = &ddf->m_MslResourceMapping[j];
                program->m_ResourceToMslIndex[ddf->m_ShaderType][entry->m_Set][entry->m_Binding] = entry->m_MslIndex;
            }
        }

        program->m_UniformData = new uint8_t[binding_info.m_UniformDataSize];
        memset(program->m_UniformData, 0, binding_info.m_UniformDataSize);

        uint32_t texture_count = 0;

        for (int i = 0; i < program->m_BaseProgram.m_ShaderMeta.m_Textures.Size(); ++i)
        {
            const ShaderResourceBinding& shader_res = program->m_BaseProgram.m_ShaderMeta.m_Textures[i];
            ProgramResourceBinding& shader_pgm_res = program->m_BaseProgram.m_ResourceBindings[shader_res.m_Set][shader_res.m_Binding];

            if (shader_res.m_Type.m_ShaderType != ShaderDesc::SHADER_TYPE_SAMPLER)
            {
                shader_pgm_res.m_TextureUnit = texture_count++;
            }
        }

        for (int i = 0; i < program->m_BaseProgram.m_ShaderMeta.m_Textures.Size(); ++i)
        {
            const ShaderResourceBinding& shader_res = program->m_BaseProgram.m_ShaderMeta.m_Textures[i];
            ProgramResourceBinding& shader_pgm_res = program->m_BaseProgram.m_ResourceBindings[shader_res.m_Set][shader_res.m_Binding];

            if (shader_res.m_Type.m_ShaderType == ShaderDesc::SHADER_TYPE_SAMPLER)
            {
                const ShaderResourceBinding& texture_shader_res = program->m_BaseProgram.m_ShaderMeta.m_Textures[shader_res.m_BindingInfo.m_SamplerTextureIndex];
                const ProgramResourceBinding& texture_pgm_res   = program->m_BaseProgram.m_ResourceBindings[texture_shader_res.m_Set][texture_shader_res.m_Binding];
                shader_pgm_res.m_TextureUnit                    = texture_pgm_res.m_TextureUnit;
            }
        }

        program->m_UniformDataSizeAligned   = binding_info.m_UniformDataSizeAligned;
        program->m_UniformBufferCount       = binding_info.m_UniformBufferCount;
        program->m_StorageBufferCount       = binding_info.m_StorageBufferCount;
        program->m_TextureSamplerCount      = texture_count;
        program->m_BaseProgram.m_MaxSet     = binding_info.m_MaxSet;
        program->m_BaseProgram.m_MaxBinding = binding_info.m_MaxBinding;

        BuildUniforms(&program->m_BaseProgram, true, false);
    }

    static void CreateArgumentBuffers(MetalContext* context, MetalProgram* program)
    {
        MetalShaderModule* modules[] = {program->m_VertexModule, program->m_FragmentModule, program->m_ComputeModule};
        for (uint32_t stage = 0; stage < 3; ++stage)
        {
            if (!modules[stage])
                continue;
            for (uint32_t set = 0; set < program->m_BaseProgram.m_MaxSet; ++set)
            {
                for (uint32_t binding = 0; binding < program->m_BaseProgram.m_MaxBinding; ++binding)
                {
                    if (program->m_ResourceToMslIndex[stage][set][binding] != UINT32_MAX)
                    {
                        program->m_ArgumentEncoders[stage][set] = modules[stage]->m_Function->newArgumentEncoder(set);
                        break;
                    }
                }
            }
        }
    }

    static bool CreateMetalProgram(MetalContext* context, MetalProgram* program, ShaderDesc* ddf, char* error_buffer, uint32_t error_buffer_size)
    {
        ShaderDesc::Shader* ddf_vp = 0x0;
        ShaderDesc::Shader* ddf_fp = 0x0;
        ShaderDesc::Shader* ddf_cp = 0x0;

        if (!GetShaderProgram((HContext) context, ddf, &ddf_vp, &ddf_fp, &ddf_cp))
        {
            return false;
        }

        NS::AutoreleasePool* pool = NS::AutoreleasePool::alloc()->init();

        CreateShaderMeta(&ddf->m_Reflection, &program->m_BaseProgram);

        MetalShaderModule* shaders[] = { 0x0, 0x0 };
        ShaderDesc::Shader* ddf_shaders[] = { 0x0, 0x0 };
        uint32_t num_shaders = 0;

        if (ddf_cp)
        {
            program->m_ComputeModule = CreateShaderModule(context->m_Device, (const char*) ddf_cp->m_Source.m_Data, ddf_cp->m_Source.m_Count, error_buffer, error_buffer_size);

            if (!program->m_ComputeModule)
            {
                DestroyProgram(&program->m_BaseProgram);
                ReleaseMetalProgramNativeResources(program);
                pool->release();
                return false;
            }

            program->m_WorkGroupSize[0] = ddf_cp->m_WorkGroupSize.m_X;
            program->m_WorkGroupSize[1] = ddf_cp->m_WorkGroupSize.m_Y;
            program->m_WorkGroupSize[2] = ddf_cp->m_WorkGroupSize.m_Z;

            program->m_Hash = program->m_ComputeModule->m_Hash;

            shaders[0]     = program->m_ComputeModule;
            ddf_shaders[0] = ddf_cp;
            num_shaders    = 1;
        }
        else
        {
            program->m_VertexModule = CreateShaderModule(context->m_Device, (const char*) ddf_vp->m_Source.m_Data, ddf_vp->m_Source.m_Count, error_buffer, error_buffer_size);
            if (!program->m_VertexModule)
            {
                DestroyProgram(&program->m_BaseProgram);
                ReleaseMetalProgramNativeResources(program);
                pool->release();
                return false;
            }

            program->m_FragmentModule = CreateShaderModule(context->m_Device, (const char*) ddf_fp->m_Source.m_Data, ddf_fp->m_Source.m_Count, error_buffer, error_buffer_size);
            if (!program->m_FragmentModule)
            {
                DestroyProgram(&program->m_BaseProgram);
                ReleaseMetalProgramNativeResources(program);
                pool->release();
                return false;
            }

            HashState64 program_hash;
            dmHashInit64(&program_hash, false);

            for (uint32_t i=0; i < program->m_BaseProgram.m_ShaderMeta.m_Inputs.Size(); i++)
            {
                if (program->m_BaseProgram.m_ShaderMeta.m_Inputs[i].m_StageFlags & SHADER_STAGE_FLAG_VERTEX)
                {
                    dmHashUpdateBuffer64(&program_hash, &program->m_BaseProgram.m_ShaderMeta.m_Inputs[i].m_Binding, sizeof(program->m_BaseProgram.m_ShaderMeta.m_Inputs[i].m_Binding));
                }
            }

            dmHashUpdateBuffer64(&program_hash, &program->m_VertexModule->m_Hash, sizeof(program->m_VertexModule->m_Hash));
            dmHashUpdateBuffer64(&program_hash, &program->m_FragmentModule->m_Hash, sizeof(program->m_FragmentModule->m_Hash));
            program->m_Hash = dmHashFinal64(&program_hash);

            shaders[0]     = program->m_VertexModule;
            shaders[1]     = program->m_FragmentModule;
            ddf_shaders[0] = ddf_vp;
            ddf_shaders[1] = ddf_fp;
            num_shaders    = 2;
        }

        ResourceBindingDesc bindings[MAX_SET_COUNT][MAX_BINDINGS_PER_SET_COUNT] = {};
        CreateProgramResourceBindings(program, bindings, shaders, ddf_shaders, num_shaders);

        CreateArgumentBuffers(context, program);
        pool->release();

        return true;
    }

    static HProgram MetalNewProgram(HContext _context, ShaderDesc* ddf, char* error_buffer, uint32_t error_buffer_size)
    {
        MetalContext* context = (MetalContext*) _context;
        MetalProgram* program = new MetalProgram;
        memset(program, 0, sizeof(MetalProgram));

        if (!CreateMetalProgram(context, program, ddf, error_buffer, error_buffer_size))
        {
            delete program;
            return 0;
        }

        return (HProgram) program;
    }

    static void MetalDeleteProgram(HContext _context, HProgram _program)
    {
        MetalProgram* program = (MetalProgram*) _program;
        ReleaseMetalProgramNativeResources(program);
        delete program;
    }

    static ShaderDesc::Language MetalGetProgramLanguage(HProgram _program)
    {
        return ShaderDesc::LANGUAGE_MSL_22;
    }

    static bool MetalIsShaderLanguageSupported(HContext _context, ShaderDesc::Language language, ShaderDesc::ShaderType shader_type)
    {
        return language == ShaderDesc::LANGUAGE_MSL_22;
    }

    static void MetalEnableProgram(HContext _context, HProgram program)
    {
        MetalContext* context = (MetalContext*)_context;
        context->m_CurrentProgram = (MetalProgram*) program;
    }

    static void MetalDisableProgram(HContext _context)
    {
        MetalContext* context = (MetalContext*)_context;
        context->m_CurrentProgram = 0;
    }

    static bool MetalReloadProgram(HContext _context, HProgram program, ShaderDesc* ddf, char* error_buffer, uint32_t error_buffer_size)
    {
        MetalContext* context = (MetalContext*) _context;
        MetalProgram* metal_program = (MetalProgram*) program;

        ReleaseMetalProgramNativeResources(metal_program);
        memset(&metal_program->m_BaseProgram, 0, sizeof(metal_program->m_BaseProgram));

        bool ok = CreateMetalProgram(context, metal_program, ddf, 0, 0);
        if (ok)
        {
            context->m_CurrentPipeline = 0;
        }
        return ok;
    }

    static uint32_t MetalGetAttributeCount(HProgram prog)
    {
        MetalProgram* program_ptr = (MetalProgram*) prog;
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

    static void MetalGetAttribute(HProgram prog, uint32_t index, dmhash_t* name_hash, Type* type, uint32_t* element_count, uint32_t* num_values, int32_t* location)
    {
        MetalProgram* program = (MetalProgram*) prog;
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

    static void MetalSetConstantV4(HContext _context, const dmVMath::Vector4* data, int count, HUniformLocation base_location)
    {
        MetalContext* context = (MetalContext*) _context;
        assert(context->m_CurrentProgram);
        assert(base_location != INVALID_UNIFORM_LOCATION);

        MetalProgram* program_ptr = (MetalProgram*) context->m_CurrentProgram;
        uint32_t set               = UNIFORM_LOCATION_GET_OP0(base_location);
        uint32_t binding           = UNIFORM_LOCATION_GET_OP1(base_location);
        uint32_t buffer_offset     = UNIFORM_LOCATION_GET_OP2(base_location);
        assert(!(set == UNIFORM_LOCATION_MAX && binding == UNIFORM_LOCATION_MAX));

        ProgramResourceBinding& pgm_res = program_ptr->m_BaseProgram.m_ResourceBindings[set][binding];

        uint32_t offset = pgm_res.m_UniformBufferOffset + buffer_offset;
        WriteConstantData(offset, program_ptr->m_UniformData, (uint8_t*) data, sizeof(dmVMath::Vector4) * count);
    }

    static void MetalSetConstantM4(HContext _context, const dmVMath::Vector4* data, int count, HUniformLocation base_location)
    {
        MetalContext* context = (MetalContext*) _context;
        assert(context->m_CurrentProgram);
        assert(base_location != INVALID_UNIFORM_LOCATION);

        MetalProgram* program_ptr    = (MetalProgram*) context->m_CurrentProgram;
        uint32_t set            = UNIFORM_LOCATION_GET_OP0(base_location);
        uint32_t binding        = UNIFORM_LOCATION_GET_OP1(base_location);
        uint32_t buffer_offset  = UNIFORM_LOCATION_GET_OP2(base_location);
        assert(!(set == UNIFORM_LOCATION_MAX && binding == UNIFORM_LOCATION_MAX));

        ProgramResourceBinding& pgm_res = program_ptr->m_BaseProgram.m_ResourceBindings[set][binding];

        uint32_t offset = pgm_res.m_UniformBufferOffset + buffer_offset;
        WriteConstantData(offset, program_ptr->m_UniformData, (uint8_t*) data, sizeof(dmVMath::Vector4) * 4 * count);
    }

    static void MetalSetSampler(HContext _context, HUniformLocation location, int32_t unit)
    {
        MetalContext* context = (MetalContext*) _context;
        assert(context->m_CurrentProgram);
        assert(location != INVALID_UNIFORM_LOCATION);

        MetalProgram* program_ptr = (MetalProgram*) context->m_CurrentProgram;
        uint32_t set         = UNIFORM_LOCATION_GET_OP0(location);
        uint32_t binding     = UNIFORM_LOCATION_GET_OP1(location);
        assert(!(set == UNIFORM_LOCATION_MAX && binding == UNIFORM_LOCATION_MAX));

        assert(program_ptr->m_BaseProgram.m_ResourceBindings[set][binding].m_Res);
        program_ptr->m_BaseProgram.m_ResourceBindings[set][binding].m_TextureUnit = unit;
    }

    static void MetalSetViewport(HContext _context, int32_t x, int32_t y, int32_t width, int32_t height)
    {
        MetalContext* context = (MetalContext*)_context;
        // Defer the update to when we actually draw, since we *might* need to invert the viewport
        // depending on wether or not we have set a different rendertarget from when
        // this call was made.
        MetalViewport& viewport = context->m_MainViewport;
        viewport.m_X            = (uint16_t) x;
        viewport.m_Y            = (uint16_t) y;
        viewport.m_W            = (uint16_t) width;
        viewport.m_H            = (uint16_t) height;

        context->m_ViewportChanged = 1;
    }

    static void MetalEnableState(HContext _context, State state)
    {
        MetalContext* context = (MetalContext*) _context;
        assert(context);
        SetPipelineStateValue(context->m_PipelineState, state, 1);
        if (state == STATE_SCISSOR_TEST)
        {
            context->m_ScissorChanged = true;
        }
        else if (state == STATE_CULL_FACE)
        {
            context->m_CullFaceChanged = true;
        }
        else if (state == STATE_POLYGON_OFFSET_FILL)
        {
            context->m_PolygonOffsetChanged = true;
        }
    }

    static void MetalDisableState(HContext _context, State state)
    {
        MetalContext* context = (MetalContext*) _context;
        assert(context);
        SetPipelineStateValue(context->m_PipelineState, state, 0);
        if (state == STATE_SCISSOR_TEST)
        {
            context->m_ScissorChanged = true;
        }
        else if (state == STATE_CULL_FACE)
        {
            context->m_CullFaceChanged = true;
        }
        else if (state == STATE_POLYGON_OFFSET_FILL)
        {
            context->m_PolygonOffsetChanged = true;
        }
    }

    static void MetalSetBlendFunc(HContext _context, BlendFactor source_factor, BlendFactor destinaton_factor)
    {
        MetalContext* context = (MetalContext*) _context;
        assert(context);
        context->m_PipelineState.m_BlendSrcFactor      = source_factor;
        context->m_PipelineState.m_BlendDstFactor      = destinaton_factor;
        context->m_PipelineState.m_BlendSrcFactorAlpha = source_factor;
        context->m_PipelineState.m_BlendDstFactorAlpha = destinaton_factor;
        context->m_PipelineState.m_BlendEquationColor  = BLEND_EQUATION_ADD;
        context->m_PipelineState.m_BlendEquationAlpha  = BLEND_EQUATION_ADD;
    }

    static void MetalSetBlendFuncSeparate(HContext _context, BlendFactor src_factor_color, BlendFactor dst_factor_color, BlendFactor src_factor_alpha, BlendFactor dst_factor_alpha)
    {
        MetalContext* context = (MetalContext*) _context;
        assert(context);
        context->m_PipelineState.m_BlendSrcFactor      = src_factor_color;
        context->m_PipelineState.m_BlendDstFactor      = dst_factor_color;
        context->m_PipelineState.m_BlendSrcFactorAlpha = src_factor_alpha;
        context->m_PipelineState.m_BlendDstFactorAlpha = dst_factor_alpha;
    }

    static void MetalSetBlendEquationSeparate(HContext _context, BlendEquation equation_color, BlendEquation equation_alpha)
    {
        MetalContext* context = (MetalContext*) _context;
        assert(context);
        context->m_PipelineState.m_BlendEquationColor  = equation_color;
        context->m_PipelineState.m_BlendEquationAlpha  = equation_alpha;
    }

    static void MetalSetColorMask(HContext _context, bool red, bool green, bool blue, bool alpha)
    {
        MetalContext* context = (MetalContext*)_context;
        assert(context);
        uint8_t write_mask = red   ? DM_GRAPHICS_STATE_WRITE_R : 0;
        write_mask        |= green ? DM_GRAPHICS_STATE_WRITE_G : 0;
        write_mask        |= blue  ? DM_GRAPHICS_STATE_WRITE_B : 0;
        write_mask        |= alpha ? DM_GRAPHICS_STATE_WRITE_A : 0;

        context->m_PipelineState.m_WriteColorMask = write_mask;
    }

    static void MetalSetDepthMask(HContext _context, bool enable_mask)
    {
        MetalContext* context = (MetalContext*)_context;
        context->m_PipelineState.m_WriteDepth = enable_mask;
    }

    static void MetalSetDepthFunc(HContext _context, CompareFunc func)
    {
        MetalContext* context = (MetalContext*)_context;
        context->m_PipelineState.m_DepthTestFunc = func;
    }

    static void MetalSetScissor(HContext _context, int32_t x, int32_t y, int32_t width, int32_t height)
    {
        MetalContext* context = (MetalContext*)_context;
        assert(context);
        MetalRenderTarget* current_rt = GetAssetFromContainer<MetalRenderTarget>(context->m_BaseContext.m_AssetHandleContainer, context->m_CurrentRenderTarget);
        assert(current_rt);
        current_rt->m_Scissor.x      = (NS::UInteger) dmMath::Max(0, x);
        current_rt->m_Scissor.y      = (NS::UInteger) dmMath::Max(0, y);
        current_rt->m_Scissor.width  = (NS::UInteger) dmMath::Max(0, width);
        current_rt->m_Scissor.height = (NS::UInteger) dmMath::Max(0, height);
        context->m_ScissorChanged    = true;
    }

    static void MetalSetStencilMask(HContext _context, uint32_t mask)
    {
        MetalContext* context = (MetalContext*)_context;
        context->m_PipelineState.m_StencilWriteMask = mask;
    }

    static void MetalSetStencilFunc(HContext _context, CompareFunc func, uint32_t ref, uint32_t mask)
    {
        MetalContext* context = (MetalContext*)_context;
        assert(context);
        context->m_PipelineState.m_StencilFrontTestFunc = (uint8_t) func;
        context->m_PipelineState.m_StencilBackTestFunc  = (uint8_t) func;
        context->m_PipelineState.m_StencilReference     = (uint8_t) ref;
        context->m_PipelineState.m_StencilCompareMask   = (uint8_t) mask;
    }

    static void MetalSetStencilFuncSeparate(HContext _context, FaceType face_type, CompareFunc func, uint32_t ref, uint32_t mask)
    {
        MetalContext* context = (MetalContext*)_context;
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

    static void MetalSetStencilOp(HContext _context, StencilOp sfail, StencilOp dpfail, StencilOp dppass)
    {
        MetalContext* context = (MetalContext*)_context;
        assert(context);
        context->m_PipelineState.m_StencilFrontOpFail      = sfail;
        context->m_PipelineState.m_StencilFrontOpDepthFail = dpfail;
        context->m_PipelineState.m_StencilFrontOpPass      = dppass;
        context->m_PipelineState.m_StencilBackOpFail       = sfail;
        context->m_PipelineState.m_StencilBackOpDepthFail  = dpfail;
        context->m_PipelineState.m_StencilBackOpPass       = dppass;
    }

    static void MetalSetStencilOpSeparate(HContext _context, FaceType face_type, StencilOp sfail, StencilOp dpfail, StencilOp dppass)
    {
        MetalContext* context = (MetalContext*)_context;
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

    static void MetalSetCullFace(HContext _context, FaceType face_type)
    {
        MetalContext* context = (MetalContext*)_context;
        assert(context);
        context->m_PipelineState.m_CullFaceType = face_type;
        context->m_CullFaceChanged              = true;
    }

    static void MetalSetFaceWinding(HContext _context, FaceWinding face_winding)
    {
        MetalContext* context = (MetalContext*)_context;
        assert(context);
        context->m_PipelineState.m_FaceWinding = face_winding;
        context->m_CullFaceChanged = true;
    }

    static void MetalSetPolygonOffset(HContext _context, float factor, float units)
    {
        MetalContext* context = (MetalContext*)_context;
        assert(context);
        context->m_PolygonOffsetFactor = factor;
        context->m_PolygonOffsetUnits  = units;
        context->m_PolygonOffsetChanged = true;
    }

    static inline MTL::TextureUsage GetMetalRenderTargetTextureUsage(uint8_t hints)
    {
        MTL::TextureUsage usage = MTL::TextureUsageRenderTarget;
        // Metal has no texture-usage bit corresponding to a Vulkan input
        // attachment. Treat input usage as shader-readable access; shaders can
        // then use the attachment through the regular texture binding path.
        if (hints & (TEXTURE_USAGE_FLAG_SAMPLE | TEXTURE_USAGE_FLAG_INPUT))
        {
            usage |= MTL::TextureUsageShaderRead;
        }
        if (hints & TEXTURE_USAGE_FLAG_STORAGE)
        {
            usage |= MTL::TextureUsageShaderRead | MTL::TextureUsageShaderWrite;
        }
        return usage;
    }

    static inline bool MetalSupportsMemorylessRenderTargets(MetalContext* context)
    {
        // The graphics API has no explicit pass lifetime. SSBO dependencies and
        // uploads can split a logical render-target activation at any draw, and
        // memoryless attachments cannot survive that split. Use backed storage
        // until pass lifetimes can be declared before allocating attachments.
        return false;
    }

    static inline MTL::StorageMode GetMetalRenderTargetStorageMode(MetalContext* context, uint8_t hints)
    {
        const uint8_t incompatible_hints = TEXTURE_USAGE_FLAG_SAMPLE | TEXTURE_USAGE_FLAG_INPUT | TEXTURE_USAGE_FLAG_STORAGE;
        if ((hints & TEXTURE_USAGE_FLAG_MEMORYLESS) &&
            !(hints & incompatible_hints) &&
            MetalSupportsMemorylessRenderTargets(context))
        {
            return MTL::StorageModeMemoryless;
        }
        return MTL::StorageModePrivate;
    }

    static MTL::Texture* NewMetalRenderTargetTexture(MetalContext* context, const TextureParams& params, MTL::PixelFormat format, uint8_t usage_hints, uint32_t sample_count, TextureType texture_type)
    {
        MTL::TextureDescriptor* desc = MTL::TextureDescriptor::alloc()->init();
        desc->setTextureType(sample_count > 1 ? MTL::TextureType2DMultisample : (texture_type == TEXTURE_TYPE_CUBE_MAP ? MTL::TextureTypeCube : MTL::TextureType2D));
        desc->setPixelFormat(format);
        desc->setWidth(params.m_Width);
        desc->setHeight(params.m_Height);
        desc->setDepth(1);
        desc->setArrayLength(1);
        desc->setMipmapLevelCount(1);
        desc->setSampleCount(sample_count);
        desc->setStorageMode(GetMetalRenderTargetStorageMode(context, usage_hints));
        desc->setUsage(GetMetalRenderTargetTextureUsage(usage_hints));

        MTL::Texture* native_texture = context->m_Device->newTexture(desc);
        desc->release();
        return native_texture;
    }

    static void ReplaceMetalRenderTargetTexture(MetalContext* context, MetalTexture* texture, MTL::Texture* native_texture, const TextureParams& params)
    {
        assert(native_texture);
        if (texture->m_Texture && !texture->m_Destroyed)
        {
            DestroyResourceDeferred(context, texture);
        }

        texture->m_Texture = native_texture;
        texture->m_MemoryType = MEMORY_TYPE_RENDER_TARGET;
        TrackMetalAllocation(context, native_texture, texture->m_MemoryType);
        texture->m_Destroyed = 0;
        if (native_texture->storageMode() != MTL::StorageModeMemoryless)
        {
            texture->m_Base.m_UsageHintFlags &= ~TEXTURE_USAGE_FLAG_MEMORYLESS;
        }

        texture->m_Base.m_Width       = params.m_Width;
        texture->m_Base.m_Height      = params.m_Height;
        texture->m_Base.m_Format      = params.m_Format;
        texture->m_Base.m_Depth       = 1;
        texture->m_Base.m_MipMapCount = 1;
        texture->m_Base.m_PageCount   = texture->m_Base.m_Type == TEXTURE_TYPE_CUBE_MAP ? CUBEMAP_FACE_COUNT : 1;
        texture->m_LayerCount         = texture->m_Base.m_PageCount;
        SetTextureResourceSize(&texture->m_Base, sizeof(MetalTexture));
    }

    static void CreateMetalTexture(MetalContext* context, MetalTexture* texture, const TextureParams& params, MTL::TextureUsage usage, uint32_t sample_count = 1)
    {
        uint8_t tex_layer_count  = dmMath::Max(texture->m_LayerCount, params.m_LayerCount);
        uint8_t tex_array_length = tex_layer_count;
        uint16_t tex_depth       = dmMath::Max(texture->m_Base.m_Depth, params.m_Depth);
        uint8_t tex_mip_count    = 1;

        // Note:
        // If the texture has requested mipmaps and we need to recreate the texture, make sure to allocate enough mipmaps.
        // For vulkan this means that we can't cap a texture to a specific mipmap count since the engine expects
        // that setting texture data works like the OpenGL backend where we set the mipmap count to zero and then
        // update the mipmap count based on the params. If we recreate the texture when that is detected (i.e we have too few mipmaps in the texture)
        // we will lose all the data that was previously uploaded. We could copy that data, but for now this is the easiest way of dealing with this..

        if (texture->m_Base.m_MipMapCount > 1)
        {
            tex_mip_count = (uint16_t) GetMipmapCount(dmMath::Max(texture->m_Base.m_Width, texture->m_Base.m_Height));
        }

        MTL::TextureDescriptor* desc = MTL::TextureDescriptor::alloc()->init();

        switch(texture->m_Base.m_Type)
        {
            case TEXTURE_TYPE_2D:
            case TEXTURE_TYPE_IMAGE_2D:
            case TEXTURE_TYPE_TEXTURE_2D:
                desc->setTextureType(MTL::TextureType2D);
                tex_depth = 1;
                break;
            case TEXTURE_TYPE_2D_ARRAY:
            case TEXTURE_TYPE_TEXTURE_2D_ARRAY:
                desc->setTextureType(MTL::TextureType2DArray);
                tex_depth = 1;
                break;
            case TEXTURE_TYPE_3D:
            case TEXTURE_TYPE_IMAGE_3D:
            case TEXTURE_TYPE_TEXTURE_3D:
                desc->setTextureType(MTL::TextureType3D);
                break;
            case TEXTURE_TYPE_CUBE_MAP:
            case TEXTURE_TYPE_TEXTURE_CUBE:
                desc->setTextureType(MTL::TextureTypeCube);
                tex_depth = 1;
                tex_layer_count = dmMath::Max((uint8_t) GetLayerCount(TEXTURE_TYPE_CUBE_MAP), tex_layer_count);
                tex_array_length = 1;
                break;
            default:
                assert(0);
        }

        if (sample_count > 1)
        {
            assert(texture->m_Base.m_Type == TEXTURE_TYPE_2D || texture->m_Base.m_Type == TEXTURE_TYPE_IMAGE_2D || texture->m_Base.m_Type == TEXTURE_TYPE_TEXTURE_2D);
            desc->setTextureType(MTL::TextureType2DMultisample);
            tex_depth = 1;
            tex_array_length = 1;
            tex_mip_count = 1;
        }

        desc->setPixelFormat(GetMetalPixelFormat(params.m_Format));
        desc->setWidth(params.m_Width);
        desc->setHeight(params.m_Height);
        desc->setDepth(tex_depth);
        desc->setArrayLength(tex_array_length);
        desc->setMipmapLevelCount(tex_mip_count);
        desc->setSampleCount(sample_count);
        desc->setStorageMode(MTL::StorageModePrivate);
        desc->setUsage(usage);

        if (texture->m_Texture && !texture->m_Destroyed)
        {
            DestroyResourceDeferred(context, texture);
        }
        texture->m_Texture = context->m_Device->newTexture(desc);
        texture->m_MemoryType = MEMORY_TYPE_TEXTURE;
        TrackMetalAllocation(context, texture->m_Texture, texture->m_MemoryType);
        desc->release();
        texture->m_Destroyed = 0;

        texture->m_Base.m_Width       = params.m_Width;
        texture->m_Base.m_Height      = params.m_Height;
        texture->m_Base.m_Depth       = tex_depth;
        texture->m_Base.m_Format      = params.m_Format;
        texture->m_Base.m_MipMapCount = tex_mip_count;
        texture->m_Base.m_PageCount   = tex_layer_count;
        texture->m_LayerCount         = tex_layer_count;
        SetTextureResourceSize(&texture->m_Base, sizeof(MetalTexture));
    }

    static void DeleteMetalRenderTargetTextures(HContext context, MetalRenderTarget* rt)
    {
        for (uint32_t i = 0; i < MAX_BUFFER_COLOR_ATTACHMENTS; ++i)
        {
            if (rt->m_TextureColor[i])
            {
                DeleteTexture(context, rt->m_TextureColor[i]);
            }
            if (rt->m_Base.m_TextureColorResolve[i])
            {
                DeleteTexture(context, rt->m_Base.m_TextureColorResolve[i]);
            }
        }

        if (rt->m_TextureDepthStencil)
        {
            DeleteTexture(context, rt->m_TextureDepthStencil);
        }
    }

    static HRenderTarget FailMetalRenderTargetCreation(HContext context, MetalRenderTarget* rt, uint32_t width, uint32_t height)
    {
        dmLogError("Unable to allocate Metal render target textures (%ux%u, sample count %u).", width, height, rt->m_Base.m_SampleCount);
        DeleteMetalRenderTargetTextures(context, rt);
        delete rt;
        return 0;
    }

    static HRenderTarget MetalNewRenderTarget(HContext _context, uint32_t buffer_type_flags, const RenderTargetCreationParams params)
    {
        MetalContext* context = (MetalContext*)_context;
        MetalRenderTarget* rt = new MetalRenderTarget(GetNextRenderTargetId());

        memcpy(rt->m_Base.m_ColorTextureParams, params.m_ColorBufferParams, sizeof(TextureParams) * MAX_BUFFER_COLOR_ATTACHMENTS);
        rt->m_Base.m_DepthBufferParams   = params.m_DepthBufferParams;
        rt->m_Base.m_StencilBufferParams = params.m_StencilBufferParams;
        rt->m_DepthStencilTextureParams = (buffer_type_flags & BUFFER_TYPE_DEPTH_BIT) ?
            params.m_DepthBufferParams :
            params.m_StencilBufferParams;
        rt->m_Base.m_DepthStencilTextureParams = rt->m_DepthStencilTextureParams;
        uint32_t supported_sample_counts = params.m_TextureType == TEXTURE_TYPE_CUBE_MAP ? 1 : MetalGetSupportedSampleCounts(context->m_Device);
        rt->m_Base.m_SampleCount = ConformRenderTargetSampleCount(params.m_SampleCount, supported_sample_counts, "Metal");
        rt->m_Base.m_TextureType = params.m_TextureType;
        for (uint32_t i = 0; i < MAX_BUFFER_COLOR_ATTACHMENTS && rt->m_Width == 0 && rt->m_Height == 0; ++i)
        {
            if (buffer_type_flags & GetBufferTypeFromIndex(i))
            {
                rt->m_Width  = rt->m_Base.m_ColorTextureParams[i].m_Width;
                rt->m_Height = rt->m_Base.m_ColorTextureParams[i].m_Height;
            }
        }
        if (rt->m_Width == 0 && rt->m_Height == 0)
        {
            rt->m_Width  = rt->m_DepthStencilTextureParams.m_Width;
            rt->m_Height = rt->m_DepthStencilTextureParams.m_Height;
        }
        rt->m_Scissor = {0, 0, rt->m_Width, rt->m_Height};

        // Don't retain pointers to raw texture data in the render target.
        for (uint32_t i = 0; i < MAX_BUFFER_COLOR_ATTACHMENTS; ++i)
        {
            ClearTextureParamsData(rt->m_Base.m_ColorTextureParams[i]);
        }
        ClearTextureParamsData(rt->m_DepthStencilTextureParams);
        ClearTextureParamsData(rt->m_Base.m_DepthBufferParams);
        ClearTextureParamsData(rt->m_Base.m_StencilBufferParams);
        ClearTextureParamsData(rt->m_Base.m_DepthStencilTextureParams);

        const bool has_depth   = (buffer_type_flags & BUFFER_TYPE_DEPTH_BIT) != 0;
        const bool has_stencil = (buffer_type_flags & BUFFER_TYPE_STENCIL_BIT) != 0;
        uint8_t color_index = 0;

        BufferType color_buffer_flags[] = {
            BUFFER_TYPE_COLOR0_BIT,
            BUFFER_TYPE_COLOR1_BIT,
            BUFFER_TYPE_COLOR2_BIT,
            BUFFER_TYPE_COLOR3_BIT,
        };

        for (int i = 0; i < MAX_BUFFER_COLOR_ATTACHMENTS; ++i)
        {
            BufferType buffer_type = color_buffer_flags[i];
            if ((buffer_type_flags & buffer_type) == 0)
                continue;

            TextureParams& color_buffer_params = rt->m_Base.m_ColorTextureParams[i];

            // Metal doesn't reliably support three-channel render targets.
            if (color_buffer_params.m_Format == TEXTURE_FORMAT_RGB)
            {
                color_buffer_params.m_Format = TEXTURE_FORMAT_RGBA;
            }

            TextureCreationParams color_creation_params = params.m_ColorBufferCreationParams[i];
            // Color render targets have historically always been sampleable on
            // Metal. Preserve that behavior unless memoryless storage was
            // explicitly requested.
            if (!(color_creation_params.m_UsageHintBits & TEXTURE_USAGE_FLAG_MEMORYLESS))
            {
                color_creation_params.m_UsageHintBits |= TEXTURE_USAGE_FLAG_SAMPLE;
            }

            const bool has_msaa = rt->m_Base.m_SampleCount > 1;
            if ((color_creation_params.m_UsageHintBits & TEXTURE_USAGE_FLAG_MEMORYLESS) &&
                !has_msaa &&
                (color_creation_params.m_UsageHintBits & (TEXTURE_USAGE_FLAG_SAMPLE | TEXTURE_USAGE_FLAG_INPUT | TEXTURE_USAGE_FLAG_STORAGE)))
            {
                dmLogWarning("Metal memoryless color attachments cannot also be shader-readable or writable; using private storage instead.");
            }
            else if ((color_creation_params.m_UsageHintBits & TEXTURE_USAGE_FLAG_MEMORYLESS) && !MetalSupportsMemorylessRenderTargets(context))
            {
                dmLogWarning("Metal memoryless render targets cannot survive internal pass splits; using private storage instead.");
            }

            HTexture new_texture_color_handle = NewTexture(_context, color_creation_params);
            MetalTexture* new_texture_color = GetAssetFromContainer<MetalTexture>(context->m_BaseContext.m_AssetHandleContainer, new_texture_color_handle);
            assert(new_texture_color);

            rt->m_Base.m_TextureColor[i]            = new_texture_color_handle;
            rt->m_TextureColor[color_index]         = new_texture_color_handle;
            rt->m_ColorAttachmentSlots[color_index] = (uint8_t)i;

            // Render-pass metadata uses the same packed indices as the textures.
            rt->m_ColorBufferLoadOps[color_index]  = params.m_ColorBufferLoadOps[i];
            rt->m_ColorBufferStoreOps[color_index] = params.m_ColorBufferStoreOps[i];
            memcpy(rt->m_ColorAttachmentClearValue[color_index], params.m_ColorBufferClearValue[i], sizeof(params.m_ColorBufferClearValue[i]));

            uint8_t color_usage_hints = color_creation_params.m_UsageHintBits;
            if (has_msaa)
            {
                // Shader access targets the resolve texture, so the multisample
                // attachment itself can remain transient/memoryless.
                color_usage_hints &= ~(TEXTURE_USAGE_FLAG_SAMPLE | TEXTURE_USAGE_FLAG_INPUT | TEXTURE_USAGE_FLAG_STORAGE);
            }
            MTL::Texture* native_color_texture = NewMetalRenderTargetTexture(context, color_buffer_params, GetMetalPixelFormat(color_buffer_params.m_Format), color_usage_hints, rt->m_Base.m_SampleCount, rt->m_Base.m_TextureType);
            if (!native_color_texture)
            {
                return FailMetalRenderTargetCreation(_context, rt, color_buffer_params.m_Width, color_buffer_params.m_Height);
            }
            ReplaceMetalRenderTargetTexture(context, new_texture_color, native_color_texture, color_buffer_params);

            if (has_msaa)
            {
                TextureCreationParams resolve_creation_params = GetResolveTextureCreationParams(color_creation_params);
                HTexture resolve_handle = NewTexture(_context, resolve_creation_params);
                MetalTexture* resolve_texture = GetAssetFromContainer<MetalTexture>(context->m_BaseContext.m_AssetHandleContainer, resolve_handle);
                assert(resolve_texture);
                rt->m_Base.m_TextureColorResolve[i] = resolve_handle;

                MTL::Texture* native_resolve_texture = NewMetalRenderTargetTexture(context, color_buffer_params, GetMetalPixelFormat(color_buffer_params.m_Format), resolve_creation_params.m_UsageHintBits, 1, rt->m_Base.m_TextureType);
                if (!native_resolve_texture)
                {
                    return FailMetalRenderTargetCreation(_context, rt, color_buffer_params.m_Width, color_buffer_params.m_Height);
                }
                ReplaceMetalRenderTargetTexture(context, resolve_texture, native_resolve_texture, color_buffer_params);
            }
            rt->m_ColorFormat[color_index] = GetMetalPixelFormat(color_buffer_params.m_Format);
            color_index++;
        }

        if (has_depth || has_stencil)
        {
            TextureCreationParams ds_create_params = has_depth ? params.m_DepthBufferCreationParams : params.m_StencilBufferCreationParams;
            const TextureParams& ds_params = has_depth ? params.m_DepthBufferParams : params.m_StencilBufferParams;

            // TextureCreationParams defaults to SAMPLE for ordinary textures,
            // while render targets use these dedicated flags to decide whether
            // depth/stencil must be shader-readable.
            if ((has_depth && params.m_DepthTexture) || (has_stencil && params.m_StencilTexture))
            {
                ds_create_params.m_UsageHintBits |= TEXTURE_USAGE_FLAG_SAMPLE;
            }
            else
            {
                ds_create_params.m_UsageHintBits &= ~TEXTURE_USAGE_FLAG_SAMPLE;
            }
            if (ds_create_params.m_UsageHintBits & TEXTURE_USAGE_FLAG_STORAGE)
            {
                dmLogError("Metal does not support storage usage for depth/stencil render-target attachments.");
                return FailMetalRenderTargetCreation(_context, rt, ds_params.m_Width, ds_params.m_Height);
            }
            // TODO: For sampled MSAA depth, attach a single-sample resolve texture and select
            // a supported depthResolveFilter on the render pass depth attachment.
            if (rt->m_Base.m_SampleCount > 1 && (ds_create_params.m_UsageHintBits & (TEXTURE_USAGE_FLAG_SAMPLE | TEXTURE_USAGE_FLAG_INPUT)))
            {
                dmLogError("Metal does not support shader-readable multisampled depth/stencil render-target attachments because the backend has no depth resolve path.");
                return FailMetalRenderTargetCreation(_context, rt, ds_params.m_Width, ds_params.m_Height);
            }
            if ((ds_create_params.m_UsageHintBits & TEXTURE_USAGE_FLAG_MEMORYLESS) &&
                (ds_create_params.m_UsageHintBits & (TEXTURE_USAGE_FLAG_SAMPLE | TEXTURE_USAGE_FLAG_INPUT)))
            {
                dmLogWarning("Metal memoryless depth/stencil attachments cannot be shader-readable; using private storage instead.");
            }
            else if ((ds_create_params.m_UsageHintBits & TEXTURE_USAGE_FLAG_MEMORYLESS) && !MetalSupportsMemorylessRenderTargets(context))
            {
                dmLogWarning("Metal memoryless render targets cannot survive internal pass splits; using private storage instead.");
            }

            rt->m_TextureDepthStencil        = NewTexture(_context, ds_create_params);
            rt->m_Base.m_TextureDepthStencil = rt->m_TextureDepthStencil;
            MetalTexture* depth_texture_ptr  = GetAssetFromContainer<MetalTexture>(context->m_BaseContext.m_AssetHandleContainer, rt->m_TextureDepthStencil);
            assert(depth_texture_ptr);

            rt->m_DepthStencilFormat = (has_depth && !has_stencil) ? MTL::PixelFormatDepth32Float : MTL::PixelFormatDepth32Float_Stencil8;
            MTL::Texture* native_depth_stencil_texture = NewMetalRenderTargetTexture(context, ds_params, rt->m_DepthStencilFormat, ds_create_params.m_UsageHintBits, rt->m_Base.m_SampleCount, rt->m_Base.m_TextureType);
            if (!native_depth_stencil_texture)
            {
                return FailMetalRenderTargetCreation(_context, rt, ds_params.m_Width, ds_params.m_Height);
            }
            ReplaceMetalRenderTargetTexture(context, depth_texture_ptr, native_depth_stencil_texture, ds_params);
        }

        rt->m_ColorAttachmentCount = color_index;
        rt->m_Base.m_ColorAttachmentCount = color_index;

        // Serialize slot reuse and container growth with the texture worker.
        DM_MUTEX_OPTIONAL_SCOPED_LOCK(context->m_BaseContext.m_AssetHandleContainerMutex);
        return StoreAssetInContainer(context->m_BaseContext.m_AssetHandleContainer, rt, ASSET_TYPE_RENDER_TARGET);
    }

    static void SwitchRenderTarget(MetalContext* context, HRenderTarget render_target, MetalRenderTarget* target, CubeMapFace face)
    {
        if (context->m_RenderTargetBound)
        {
            EndRenderPass(context);
        }

        if (target)
        {
            target->m_Base.m_CubeMapFace = face;
            target->m_ResumePass = 0;
        }

        context->m_CurrentRenderTarget = render_target;
        context->m_BaseContext.m_BoundRenderTarget = render_target == context->m_MainRenderTarget ? DM_RENDER_TARGET_BACKBUFFER : render_target;
        context->m_ViewportChanged = 1;
        context->m_ScissorChanged = 1;
    }

    static void MetalSetRenderTarget(HContext _context, HRenderTarget render_target, const RenderTargetBindingParams& params)
    {
        MetalContext* context = (MetalContext*) _context;
        HRenderTarget new_rt = render_target != 0x0 ? render_target : context->m_MainRenderTarget;
        MetalRenderTarget* target = GetAssetFromContainer<MetalRenderTarget>(context->m_BaseContext.m_AssetHandleContainer, new_rt);
        if (!target)
        {
            new_rt = context->m_MainRenderTarget;
            target = GetAssetFromContainer<MetalRenderTarget>(context->m_BaseContext.m_AssetHandleContainer, new_rt);
        }

        if (context->m_CurrentRenderTarget == new_rt && target->m_Base.m_CubeMapFace == params.m_CubeMapFace)
        {
            return;
        }

        BeginPendingRenderTargetClear(context);
        SwitchRenderTarget(context, new_rt, target, params.m_CubeMapFace);
    }

    static void MetalDeleteRenderTarget(HContext _context, HRenderTarget render_target)
    {
        MetalContext* context = (MetalContext*) _context;
        if (context->m_CurrentRenderTarget == render_target)
        {
            // Finish any active pass while its store actions are still available.
            // A queued clear has no consumer and may predate the first command buffer.
            HRenderTarget main_rt = context->m_MainRenderTarget;
            MetalRenderTarget* target = main_rt ? GetAssetFromContainer<MetalRenderTarget>(context->m_BaseContext.m_AssetHandleContainer, main_rt) : 0;
            SwitchRenderTarget(context, main_rt, target, CUBEMAP_FACE_POSITIVE_X);
        }

        MetalRenderTarget* rt = GetAssetFromContainer<MetalRenderTarget>(context->m_BaseContext.m_AssetHandleContainer, render_target);
        {
            DM_MUTEX_OPTIONAL_SCOPED_LOCK(context->m_BaseContext.m_AssetHandleContainerMutex);
            context->m_BaseContext.m_AssetHandleContainer.Release(render_target);
        }

        DeleteMetalRenderTargetTextures(_context, rt);
        delete rt;
    }

    static void MetalSetRenderTargetSize(HContext _context, HRenderTarget render_target, uint32_t width, uint32_t height)
    {
        MetalContext* context = (MetalContext*)_context;
        MetalRenderTarget* rt = GetAssetFromContainer<MetalRenderTarget>(context->m_BaseContext.m_AssetHandleContainer, render_target);
        if (!rt)
        {
            return;
        }

        // The backbuffer size is owned by the drawable/layer.
        if (rt->m_Id == DM_RENDERTARGET_BACKBUFFER_ID)
        {
            return;
        }

        if (rt->m_IsBound)
        {
            EndRenderPass(context);
        }

        MTL::Texture* color_textures[MAX_BUFFER_COLOR_ATTACHMENTS] = {};
        MTL::Texture* color_resolve_textures[MAX_BUFFER_COLOR_ATTACHMENTS] = {};
        MTL::Texture* depth_stencil_texture = 0;
        bool allocation_failed = false;

        for (uint32_t i = 0; i < MAX_BUFFER_COLOR_ATTACHMENTS && !allocation_failed; ++i)
        {
            TextureParams resized_params = rt->m_Base.m_ColorTextureParams[i];
            resized_params.m_Width  = width;
            resized_params.m_Height = height;

            if (rt->m_Base.m_TextureColor[i])
            {
                MetalTexture* texture = GetAssetFromContainer<MetalTexture>(context->m_BaseContext.m_AssetHandleContainer, rt->m_Base.m_TextureColor[i]);
                assert(texture);
                uint8_t usage_hints = texture->m_Base.m_UsageHintFlags;
                if (rt->m_Base.m_SampleCount > 1)
                {
                    usage_hints &= ~(TEXTURE_USAGE_FLAG_SAMPLE | TEXTURE_USAGE_FLAG_INPUT | TEXTURE_USAGE_FLAG_STORAGE);
                }
                color_textures[i] = NewMetalRenderTargetTexture(context, resized_params, GetMetalPixelFormat(resized_params.m_Format), usage_hints, rt->m_Base.m_SampleCount, rt->m_Base.m_TextureType);
                allocation_failed = color_textures[i] == 0;
            }
            if (!allocation_failed && rt->m_Base.m_TextureColorResolve[i])
            {
                MetalTexture* texture = GetAssetFromContainer<MetalTexture>(context->m_BaseContext.m_AssetHandleContainer, rt->m_Base.m_TextureColorResolve[i]);
                assert(texture);
                color_resolve_textures[i] = NewMetalRenderTargetTexture(context, resized_params, GetMetalPixelFormat(resized_params.m_Format), texture->m_Base.m_UsageHintFlags, 1, rt->m_Base.m_TextureType);
                allocation_failed = color_resolve_textures[i] == 0;
            }
        }

        TextureParams resized_depth_stencil_params = rt->m_DepthStencilTextureParams;
        resized_depth_stencil_params.m_Width  = width;
        resized_depth_stencil_params.m_Height = height;
        if (!allocation_failed && rt->m_TextureDepthStencil)
        {
            MetalTexture* texture = GetAssetFromContainer<MetalTexture>(context->m_BaseContext.m_AssetHandleContainer, rt->m_TextureDepthStencil);
            assert(texture);
            depth_stencil_texture = NewMetalRenderTargetTexture(context, resized_depth_stencil_params, rt->m_DepthStencilFormat, texture->m_Base.m_UsageHintFlags, rt->m_Base.m_SampleCount, rt->m_Base.m_TextureType);
            allocation_failed = depth_stencil_texture == 0;
        }

        if (allocation_failed)
        {
            for (uint32_t i = 0; i < MAX_BUFFER_COLOR_ATTACHMENTS; ++i)
            {
                if (color_textures[i])
                {
                    color_textures[i]->release();
                }
                if (color_resolve_textures[i])
                {
                    color_resolve_textures[i]->release();
                }
            }
            if (depth_stencil_texture)
            {
                depth_stencil_texture->release();
            }
            dmLogError("Unable to resize Metal render target textures to %ux%u (sample count %u).", width, height, rt->m_Base.m_SampleCount);
            return;
        }

        for (uint32_t i = 0; i < MAX_BUFFER_COLOR_ATTACHMENTS; ++i)
        {
            rt->m_Base.m_ColorTextureParams[i].m_Width  = width;
            rt->m_Base.m_ColorTextureParams[i].m_Height = height;

            if (color_textures[i])
            {
                MetalTexture* texture = GetAssetFromContainer<MetalTexture>(context->m_BaseContext.m_AssetHandleContainer, rt->m_Base.m_TextureColor[i]);
                assert(texture);
                ReplaceMetalRenderTargetTexture(context, texture, color_textures[i], rt->m_Base.m_ColorTextureParams[i]);
            }
            if (color_resolve_textures[i])
            {
                MetalTexture* texture = GetAssetFromContainer<MetalTexture>(context->m_BaseContext.m_AssetHandleContainer, rt->m_Base.m_TextureColorResolve[i]);
                assert(texture);
                ReplaceMetalRenderTargetTexture(context, texture, color_resolve_textures[i], rt->m_Base.m_ColorTextureParams[i]);
            }
        }

        rt->m_DepthStencilTextureParams = resized_depth_stencil_params;
        rt->m_Base.m_DepthStencilTextureParams.m_Width = width;
        rt->m_Base.m_DepthStencilTextureParams.m_Height = height;
        rt->m_Base.m_DepthBufferParams.m_Width = width;
        rt->m_Base.m_DepthBufferParams.m_Height = height;
        rt->m_Base.m_StencilBufferParams.m_Width = width;
        rt->m_Base.m_StencilBufferParams.m_Height = height;

        if (depth_stencil_texture)
        {
            MetalTexture* texture = GetAssetFromContainer<MetalTexture>(context->m_BaseContext.m_AssetHandleContainer, rt->m_TextureDepthStencil);
            assert(texture);
            ReplaceMetalRenderTargetTexture(context, texture, depth_stencil_texture, rt->m_DepthStencilTextureParams);
        }

        context->m_ViewportChanged = 1;
        rt->m_Width = width;
        rt->m_Height = height;
        rt->m_ResumePass = 0;
        rt->m_Scissor = {0, 0, width, height};
        context->m_ScissorChanged = 1;
    }

    static inline MTL::ResourceUsage GetMetalUsageFromHints(uint8_t hints)
    {
        MTL::ResourceUsage usage = MTL::ResourceUsageRead;
        if ((hints & (TEXTURE_USAGE_FLAG_SAMPLE | TEXTURE_USAGE_FLAG_INPUT)) != 0)
        {
            usage |= MTL::ResourceUsageSample;
        }
        if ((hints & TEXTURE_USAGE_FLAG_STORAGE) != 0)
        {
            usage |= MTL::ResourceUsageWrite;
        }

        return usage;
    }

    static MetalTexture* MetalNewTextureInternal(const TextureCreationParams& params)
    {
        MetalTexture* tex = new MetalTexture;
        memset(tex, 0, sizeof(MetalTexture));
        uint8_t layer_count = params.m_LayerCount;
        if (params.m_Type == TEXTURE_TYPE_CUBE_MAP || params.m_Type == TEXTURE_TYPE_TEXTURE_CUBE)
        {
            layer_count = (uint8_t) GetLayerCount(TEXTURE_TYPE_CUBE_MAP);
        }

        tex->m_Base.m_Type           = params.m_Type;
        tex->m_Base.m_Format         = TEXTURE_FORMAT_RGBA;
        tex->m_Base.m_Width          = params.m_Width;
        tex->m_Base.m_Height         = params.m_Height;
        tex->m_Base.m_Depth          = dmMath::Max((uint16_t)1, params.m_Depth);
        tex->m_Base.m_MipMapCount    = params.m_MipMapCount;
        tex->m_Base.m_UsageHintFlags = params.m_UsageHintBits;
        tex->m_Base.m_PageCount      = layer_count;
        tex->m_Base.m_ResourceSize   = 0;
        tex->m_Base.m_Mip0ResourceSize = 0;
        tex->m_Base.m_DataState      = 0;
        tex->m_Base.m_NumTextureIds  = 1;
        tex->m_LayerCount            = dmMath::Max((uint8_t)1, layer_count);

        tex->m_Usage = GetMetalUsageFromHints(params.m_UsageHintBits);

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

    static HTexture MetalNewTexture(HContext _context, const TextureCreationParams& params)
    {
        MetalContext* context = (MetalContext*) _context;
        MetalTexture* texture = MetalNewTextureInternal(params);
        DM_MUTEX_SCOPED_LOCK(context->m_BaseContext.m_AssetHandleContainerMutex);
        return StoreAssetInContainer(context->m_BaseContext.m_AssetHandleContainer, texture, ASSET_TYPE_TEXTURE);
    }

    static void MetalDeleteTexture(HContext _context, HTexture texture)
    {
        MetalContext* context = (MetalContext*)_context;
        assert(texture);

        if (!IsAssetHandleValid(_context, texture))
        {
            return;
        }

        if (context->m_AsyncProcessingSupport &&
            (dmGraphics::GetTextureStatusFlags(_context, texture) & dmGraphics::TEXTURE_STATUS_DATA_PENDING))
        {
            PushSetTextureAsyncDeleteTexture(context->m_SetTextureAsyncState, texture);
        }
        else
        {
            MetalDeleteTextureAsync(context, texture);
        }
    }

    // Helper to compute aligned pitch
    static inline uint32_t AlignTo(uint32_t value, uint32_t align) {
        return (value + align - 1) & ~(align - 1);
    }

    static inline uint32_t DivCeil(uint32_t value, uint32_t divisor)
    {
        return (value + divisor - 1) / divisor;
    }

    static bool MetalIsBlockCompressed(TextureFormat format)
    {
        return IsTextureFormatCompressed(format) || IsTextureFormatASTC(format);
    }

    static uint32_t MetalCompressedBlockWidth(TextureFormat format)
    {
        switch (format)
        {
            case TEXTURE_FORMAT_RGB_PVRTC_2BPPV1:
            case TEXTURE_FORMAT_RGBA_PVRTC_2BPPV1: return 8;
            case TEXTURE_FORMAT_RGB_ETC1:
            case TEXTURE_FORMAT_RGBA_ETC2:
            case TEXTURE_FORMAT_RGB_BC1:
            case TEXTURE_FORMAT_RGBA_BC3:
            case TEXTURE_FORMAT_R_BC4:
            case TEXTURE_FORMAT_RG_BC5:
            case TEXTURE_FORMAT_RGBA_BC7:
            case TEXTURE_FORMAT_RGB_PVRTC_4BPPV1:
            case TEXTURE_FORMAT_RGBA_PVRTC_4BPPV1:
            case TEXTURE_FORMAT_RGBA_ASTC_4X4:     return 4;
            case TEXTURE_FORMAT_RGBA_ASTC_5X4:
            case TEXTURE_FORMAT_RGBA_ASTC_5X5:     return 5;
            case TEXTURE_FORMAT_RGBA_ASTC_6X5:
            case TEXTURE_FORMAT_RGBA_ASTC_6X6:     return 6;
            case TEXTURE_FORMAT_RGBA_ASTC_8X5:
            case TEXTURE_FORMAT_RGBA_ASTC_8X6:
            case TEXTURE_FORMAT_RGBA_ASTC_8X8:     return 8;
            case TEXTURE_FORMAT_RGBA_ASTC_10X5:
            case TEXTURE_FORMAT_RGBA_ASTC_10X6:
            case TEXTURE_FORMAT_RGBA_ASTC_10X8:
            case TEXTURE_FORMAT_RGBA_ASTC_10X10:   return 10;
            case TEXTURE_FORMAT_RGBA_ASTC_12X10:
            case TEXTURE_FORMAT_RGBA_ASTC_12X12:   return 12;
            default:                               return 1;
        }
    }

    static uint32_t MetalCompressedBlockHeight(TextureFormat format)
    {
        switch (format)
        {
            case TEXTURE_FORMAT_RGB_PVRTC_2BPPV1:
            case TEXTURE_FORMAT_RGBA_PVRTC_2BPPV1:
            case TEXTURE_FORMAT_RGB_PVRTC_4BPPV1:
            case TEXTURE_FORMAT_RGBA_PVRTC_4BPPV1:
            case TEXTURE_FORMAT_RGB_ETC1:
            case TEXTURE_FORMAT_RGBA_ETC2:
            case TEXTURE_FORMAT_RGB_BC1:
            case TEXTURE_FORMAT_RGBA_BC3:
            case TEXTURE_FORMAT_R_BC4:
            case TEXTURE_FORMAT_RG_BC5:
            case TEXTURE_FORMAT_RGBA_BC7:
            case TEXTURE_FORMAT_RGBA_ASTC_4X4:
            case TEXTURE_FORMAT_RGBA_ASTC_5X4:     return 4;
            case TEXTURE_FORMAT_RGBA_ASTC_5X5:
            case TEXTURE_FORMAT_RGBA_ASTC_6X5:
            case TEXTURE_FORMAT_RGBA_ASTC_8X5:
            case TEXTURE_FORMAT_RGBA_ASTC_10X5:    return 5;
            case TEXTURE_FORMAT_RGBA_ASTC_6X6:
            case TEXTURE_FORMAT_RGBA_ASTC_8X6:
            case TEXTURE_FORMAT_RGBA_ASTC_10X6:    return 6;
            case TEXTURE_FORMAT_RGBA_ASTC_8X8:
            case TEXTURE_FORMAT_RGBA_ASTC_10X8:    return 8;
            case TEXTURE_FORMAT_RGBA_ASTC_10X10:
            case TEXTURE_FORMAT_RGBA_ASTC_12X10:   return 10;
            case TEXTURE_FORMAT_RGBA_ASTC_12X12:   return 12;
            default:                               return 1;
        }
    }

    static uint32_t MetalCompressedBlockByteSize(TextureFormat format)
    {
        switch (format)
        {
            case TEXTURE_FORMAT_RGB_PVRTC_2BPPV1:
            case TEXTURE_FORMAT_RGBA_PVRTC_2BPPV1:
            case TEXTURE_FORMAT_RGB_PVRTC_4BPPV1:
            case TEXTURE_FORMAT_RGBA_PVRTC_4BPPV1:
            case TEXTURE_FORMAT_RGB_ETC1:
            case TEXTURE_FORMAT_RGB_BC1:
            case TEXTURE_FORMAT_R_BC4:             return 8;
            case TEXTURE_FORMAT_RGBA_ETC2:
            case TEXTURE_FORMAT_RGBA_BC3:
            case TEXTURE_FORMAT_RG_BC5:
            case TEXTURE_FORMAT_RGBA_BC7:
            case TEXTURE_FORMAT_RGBA_ASTC_4X4:
            case TEXTURE_FORMAT_RGBA_ASTC_5X4:
            case TEXTURE_FORMAT_RGBA_ASTC_5X5:
            case TEXTURE_FORMAT_RGBA_ASTC_6X5:
            case TEXTURE_FORMAT_RGBA_ASTC_6X6:
            case TEXTURE_FORMAT_RGBA_ASTC_8X5:
            case TEXTURE_FORMAT_RGBA_ASTC_8X6:
            case TEXTURE_FORMAT_RGBA_ASTC_8X8:
            case TEXTURE_FORMAT_RGBA_ASTC_10X5:
            case TEXTURE_FORMAT_RGBA_ASTC_10X6:
            case TEXTURE_FORMAT_RGBA_ASTC_10X8:
            case TEXTURE_FORMAT_RGBA_ASTC_10X10:
            case TEXTURE_FORMAT_RGBA_ASTC_12X10:
            case TEXTURE_FORMAT_RGBA_ASTC_12X12:   return 16;
            default:                               return 0;
        }
    }

    // Metal version of "GetCopyableFootprints" behavior for one mip level.
    // It computes rows, rowSize (unpacked), paddedRowPitch and sliceSize for each slice.
    struct MetalPlacedSubresource
    {
        uint32_t rows;
        uint32_t depth;
        uint64_t rowSize;         // unpadded bytes per row
        uint64_t paddedRowPitch;  // bytesPerRow used for copyFromBuffer (aligned to 256)
        uint64_t sliceSize;       // bytes per image (paddedRowPitch * rows)
        uint64_t offset;          // offset inside contiguous upload buffer (computed later)
    };

    static uint32_t GetMetalTextureUploadLayerCount(const MetalTexture* texture, const TextureParams& params)
    {
        if (IsTextureType3D(texture->m_Base.m_Type))
        {
            return 1;
        }
        if (texture->m_Base.m_Type == TEXTURE_TYPE_CUBE_MAP || texture->m_Base.m_Type == TEXTURE_TYPE_TEXTURE_CUBE)
        {
            return dmMath::Max((uint32_t) GetLayerCount(TEXTURE_TYPE_CUBE_MAP), (uint32_t) texture->m_LayerCount);
        }
        if (params.m_LayerCount != 0)
        {
            return params.m_LayerCount;
        }
        return dmMath::Max(1U, (uint32_t) texture->m_LayerCount);
    }

    static void MetalCopyToTexture(MetalContext* context,
                                   MetalTexture* texture,
                                   TextureFormat format_src,
                                   const TextureParams& params,
                                   const uint8_t* pixels)
    {
        if (!texture || !texture->m_Texture || !pixels) return;

        MTL::Device* device = context->m_Device;

        const uint32_t target_mip = params.m_MipMap;
        const bool is_3d_texture = IsTextureType3D(texture->m_Base.m_Type);
        const bool is_cube_texture = texture->m_Base.m_Type == TEXTURE_TYPE_CUBE_MAP || texture->m_Base.m_Type == TEXTURE_TYPE_TEXTURE_CUBE;
        const uint32_t layerCount = GetMetalTextureUploadLayerCount(texture, params);
        const uint32_t baseSlice = is_cube_texture ? 0 : params.m_Slice;

        if (!is_3d_texture && baseSlice + layerCount > texture->m_LayerCount)
        {
            dmLogError("MetalCopyToTexture: upload range [%u, %u) exceeds texture layer count %u",
                baseSlice, baseSlice + layerCount, texture->m_LayerCount);
            return;
        }

        // Base dims (full-size level 0)
        const uint32_t baseWidth  = texture->m_Base.m_Width;
        const uint32_t baseHeight = texture->m_Base.m_Height;
        const uint32_t baseDepth  = dmMath::Max(1U, (uint32_t)texture->m_Base.m_Depth);

        // Compute mip dims for the target mip
        auto MipDim = [] (uint32_t base, uint32_t mip) -> uint32_t {
            uint32_t v = base >> mip;
            return v ? v : 1u;
        };
        const uint32_t mipWidth  = MipDim(baseWidth, target_mip);
        const uint32_t mipHeight = MipDim(baseHeight, target_mip);
        const uint32_t mipDepth  = MipDim(baseDepth, target_mip);

        // Copy rectangle size — use params.m_Width/Height if set (subupdate), otherwise full mip size
        const uint32_t copyWidth  = params.m_Width ? params.m_Width : mipWidth;
        const uint32_t copyHeight = params.m_Height ? params.m_Height : mipHeight;
        const uint32_t copyDepth  = is_3d_texture ? (params.m_Depth ? params.m_Depth : mipDepth) : 1;

        if (format_src == TEXTURE_FORMAT_RGB_PVRTC_2BPPV1 || format_src == TEXTURE_FORMAT_RGBA_PVRTC_2BPPV1 ||
            format_src == TEXTURE_FORMAT_RGB_PVRTC_4BPPV1 || format_src == TEXTURE_FORMAT_RGBA_PVRTC_4BPPV1)
        {
            // replaceRegion accepts native swizzled PVRTC with zero pitches. Upload to a
            // shared texture, then copy to the private destination without reordering blocks.
            MTL::TextureDescriptor* desc = MTL::TextureDescriptor::alloc()->init();
            desc->setTextureType(layerCount > 1 ? MTL::TextureType2DArray : MTL::TextureType2D);
            desc->setPixelFormat(texture->m_Texture->pixelFormat());
            desc->setWidth(copyWidth);
            desc->setHeight(copyHeight);
            desc->setArrayLength(layerCount);
            desc->setStorageMode(MTL::StorageModeShared);
            desc->setUsage(MTL::TextureUsageShaderRead);
            MTL::Texture* upload_texture = device->newTexture(desc);
            desc->release();
            if (!upload_texture)
            {
                dmLogError("MetalCopyToTexture: failed to create PVRTC upload texture");
                return;
            }

            const uint32_t slice_size = GetTextureFormatDataSize(format_src, copyWidth, copyHeight);
            const MTL::Origin source_origin = {0, 0, 0};
            const MTL::Origin destination_origin = {params.m_X, params.m_Y, params.m_Z};
            const MTL::Size size = {copyWidth, copyHeight, 1};
            const MTL::Region region = MTL::Region::Make2D(0, 0, copyWidth, copyHeight);
            for (uint32_t slice = 0; slice < layerCount; ++slice)
            {
                upload_texture->replaceRegion(region, 0, slice, pixels + (uint64_t)slice * slice_size, 0, 0);
            }

            NS::AutoreleasePool* pool = NS::AutoreleasePool::alloc()->init();
            MTL::CommandBuffer* command = context->m_CommandQueue->commandBuffer();
            MTL::BlitCommandEncoder* blit = command->blitCommandEncoder();
            for (uint32_t slice = 0; slice < layerCount; ++slice)
            {
                blit->copyFromTexture(upload_texture, slice, 0, source_origin, size,
                    texture->m_Texture, baseSlice + slice, target_mip, destination_origin);
            }
            blit->endEncoding();
            command->commit();
            command->waitUntilCompleted();
            upload_texture->release();
            pool->release();
            return;
        }

        const bool is_block_compressed = MetalIsBlockCompressed(format_src);
        uint64_t unpaddedRowSize = 0;
        uint32_t rows = copyHeight;

        if (is_block_compressed)
        {
            const uint32_t block_width = MetalCompressedBlockWidth(format_src);
            const uint32_t block_height = MetalCompressedBlockHeight(format_src);
            const uint32_t block_byte_size = MetalCompressedBlockByteSize(format_src);
            if (!block_byte_size)
            {
                dmLogError("MetalCopyToTexture: unsupported compressed texture format %s", GetTextureFormatLiteral(format_src));
                return;
            }
            unpaddedRowSize = (uint64_t)DivCeil(copyWidth, block_width) * block_byte_size;
            rows = DivCeil(copyHeight, block_height);
        }
        else
        {
            const uint32_t bpp_src_bits = GetTextureFormatBitsPerPixel(format_src);
            const uint32_t bytesPerTexel = dmMath::Max(1U, DivCeil(bpp_src_bits, 8));
            unpaddedRowSize = (uint64_t)copyWidth * bytesPerTexel;
        }

        const uint64_t unpaddedSliceSize = unpaddedRowSize * (uint64_t)rows;

        // Align row pitch to 256 bytes for Metal copyFromBuffer() — required on many GPUs
        const uint32_t rowAlignment = 256u;
        const uint64_t paddedRowPitch = (uint64_t)AlignTo((uint32_t)unpaddedRowSize, rowAlignment);
        const uint64_t paddedSliceSize = paddedRowPitch * (uint64_t)rows;

        // Build per-slice placed footprints (for this helper we use same footprint for each slice)
        dmArray<MetalPlacedSubresource> placed;
        placed.SetCapacity(layerCount);
        placed.SetSize(layerCount);

        uint64_t accumOffset = 0;
        for (uint32_t i = 0; i < layerCount; ++i)
        {
            MetalPlacedSubresource& p = placed[i];
            p.rows = rows;
            p.depth = copyDepth;
            p.rowSize = unpaddedRowSize;
            p.paddedRowPitch = paddedRowPitch;
            p.sliceSize = paddedSliceSize;
            p.offset = accumOffset;
            accumOffset += p.sliceSize * p.depth;
        }

        // Create one contiguous upload buffer (like DX12 upload heap)
        const uint64_t totalUploadSize = accumOffset;
        MTL::Buffer* uploadBuffer = device->newBuffer((NSUInteger)totalUploadSize, MTL::ResourceStorageModeShared);
        if (!uploadBuffer)
        {
            dmLogError("MetalTextureUploadWithFootprints: failed to create upload buffer size %llu", totalUploadSize);
            return;
        }

        // Map buffer and copy each slice into its place with row-pitch padding
        uint8_t* dstBase = reinterpret_cast<uint8_t*>(uploadBuffer->contents());
        const uint8_t* srcBase = pixels;

        // Source layout assumption: pixels holds `layerCount` slices contiguous for this mip.
        // Most resource paths supply m_DataSize as the stride for one slice/cube face, while
        // resource.create_texture_async() supplies the whole Lua buffer size.
        uint64_t srcSliceStride = params.m_DataSize ? params.m_DataSize : unpaddedSliceSize * copyDepth;
        if (is_cube_texture && params.m_DataSize == unpaddedSliceSize * copyDepth * layerCount)
        {
            srcSliceStride = unpaddedSliceSize * copyDepth;
        }

        for (uint32_t slice = 0; slice < layerCount; ++slice)
        {
            uint8_t* dstSlice = dstBase + placed[slice].offset;
            const uint8_t* srcSlice = srcBase + (uint64_t)slice * srcSliceStride;

            // copy row by row into padded rows
            for (uint32_t z = 0; z < placed[slice].depth; ++z)
            {
                uint8_t* dstImage = dstSlice + (uint64_t)z * placed[slice].sliceSize;
                const uint8_t* srcImage = srcSlice + (uint64_t)z * unpaddedSliceSize;
                for (uint32_t y = 0; y < placed[slice].rows; ++y)
                {
                    const uint8_t* srcRow = srcImage + (uint64_t)y * unpaddedRowSize;
                    uint8_t* dstRow = dstImage + (uint64_t)y * placed[slice].paddedRowPitch;
                    memcpy(dstRow, srcRow, (size_t)unpaddedRowSize);

                    if (placed[slice].paddedRowPitch > placed[slice].rowSize)
                    {
                        memset(dstRow + placed[slice].rowSize, 255, (size_t)(placed[slice].paddedRowPitch - placed[slice].rowSize));
                    }
                }
            }
        }

        // Create command buffer. commandBuffer() returns an autoreleased object, so keep an
        // owned reference while this helper blocks on completion.
        NS::AutoreleasePool* pool = NS::AutoreleasePool::alloc()->init();
        MTL::CommandBuffer* cmdBuf = context->m_CommandQueue->commandBuffer();
        if (cmdBuf)
        {
            cmdBuf->retain();
        }
        pool->release();

        // For each slice, issue copyFromBuffer with the placed footprint
        for (uint32_t slice = 0; slice < layerCount; ++slice)
        {
            const MetalPlacedSubresource& p = placed[slice];

            // destination slice (array index or cube face index)
            NSUInteger destSlice = is_3d_texture ? 0 : (NSUInteger)(baseSlice + slice);

            // destination origin (subupdate offsets)
            MTL::Origin destOrigin = { (NSUInteger)params.m_X, (NSUInteger)params.m_Y, (NSUInteger)params.m_Z };

            // destination size
            MTL::Size copySize = { (NSUInteger)copyWidth, (NSUInteger)copyHeight, (NSUInteger)copyDepth };

            NS::AutoreleasePool* blit_pool = NS::AutoreleasePool::alloc()->init();
            MTL::BlitCommandEncoder* blit = cmdBuf->blitCommandEncoder();
            if (blit)
            {
                blit->retain();
            }
            blit_pool->release();

            blit->copyFromBuffer(
                uploadBuffer,
                (NSUInteger)p.offset,
                (NSUInteger)p.paddedRowPitch,
                (NSUInteger)p.sliceSize,
                copySize,
                texture->m_Texture,
                destSlice,
                (NSUInteger)target_mip,
                destOrigin
            );

            blit->endEncoding();
            blit->release();
        }

        cmdBuf->commit();
        cmdBuf->waitUntilCompleted();
        cmdBuf->release();

        // cleanup
        uploadBuffer->release();
    }

    static bool CanUploadTexture(const MetalTexture* texture, const TextureParams& params)
    {
        const MTL::PixelFormat format = GetMetalPixelFormat(params.m_Format);
        return format != MTL::PixelFormatInvalid &&
               ((!params.m_SubUpdate && params.m_MipMap == 0) ||
                (!texture->m_Destroyed && texture->m_Texture && params.m_MipMap < texture->m_Texture->mipmapLevelCount() &&
                 texture->m_Texture->pixelFormat() == format));
    }

    static bool MetalPrepareTextureForUploading(MetalContext* context, MetalTexture* texture, const TextureParams& params)
    {
        if (!texture)
        {
            return false;
        }

        if (!CanUploadTexture(texture, params))
        {
            dmLogError("Cannot upload %s to Metal texture mip %u.", GetTextureFormatLiteral(params.m_Format), params.m_MipMap);
            return false;
        }

        // Clamp size to Metal limits
        uint32_t maxSize = GetMaxTextureSize((HContext) context);
        assert(params.m_Width  <= maxSize);
        assert(params.m_Height <= maxSize);

        texture->m_Base.m_MipMapCount = dmMath::Max(texture->m_Base.m_MipMapCount, (uint8_t)(params.m_MipMap+1));

        if (!params.m_SubUpdate && params.m_MipMap == 0)
        {
            // RGB uploads expand to RGBA. Reuse compatible storage only if it can hold all layers.
            const bool is_array = texture->m_Base.m_Type == TEXTURE_TYPE_2D_ARRAY || texture->m_Base.m_Type == TEXTURE_TYPE_TEXTURE_2D_ARRAY;
            if ((texture->m_Texture && texture->m_Texture->pixelFormat() != GetMetalPixelFormat(params.m_Format)) ||
                texture->m_Base.m_Width != params.m_Width ||
                texture->m_Base.m_Height != params.m_Height ||
                (is_array && params.m_LayerCount > texture->m_LayerCount) ||
                (IsTextureType3D(texture->m_Base.m_Type) && (texture->m_Base.m_Depth != params.m_Depth)))
            {
                DestroyResourceDeferred(context, texture);
            }
            texture->m_Base.m_Format = params.m_Format;
        }

        if (texture->m_Destroyed || texture->m_Texture == 0x0)
        {
            CreateMetalTexture(context, texture, params, texture->m_Usage);
        }

        return true;
    }

    static void MetalUploadTextureData(MetalContext* context, MetalTexture* texture, const TextureParams& params)
    {
        if (!texture || !params.m_Data)
        {
            return;
        }

        DM_MEMORY_SCOPE("Texture");
        const TextureFormat format_orig = params.m_Format;
        TextureFormat format_upload = format_orig;
        TextureParams upload_params = params;
        const uint8_t* tex_data_ptr = (const uint8_t*) params.m_Data;
        uint8_t* data_new = 0;

        if (format_orig == TEXTURE_FORMAT_RGB)
        {
            uint32_t upload_layer_count = GetMetalTextureUploadLayerCount(texture, params);
            uint32_t tex_depth = IsTextureType3D(texture->m_Base.m_Type) ? dmMath::Max(1U, (uint32_t)params.m_Depth) : 1;
            uint32_t pixel_count = params.m_Width * params.m_Height * tex_depth * upload_layer_count;
            data_new = new uint8_t[pixel_count * 4];
            RepackRGBToRGBA(pixel_count, (uint8_t*) tex_data_ptr, data_new);
            tex_data_ptr = data_new;
            format_upload = TEXTURE_FORMAT_RGBA;
            upload_params.m_DataSize = params.m_Width * params.m_Height * tex_depth * 4;
        }
        else if (format_orig == TEXTURE_FORMAT_RGB16F || format_orig == TEXTURE_FORMAT_RGB32F)
        {
            const TextureFormat rgba_format = format_orig == TEXTURE_FORMAT_RGB16F ? TEXTURE_FORMAT_RGBA16F : TEXTURE_FORMAT_RGBA32F;
            const uint32_t upload_layer_count = GetMetalTextureUploadLayerCount(texture, params);
            const uint32_t tex_depth = IsTextureType3D(texture->m_Base.m_Type) ? dmMath::Max(1U, (uint32_t)params.m_Depth) : 1;
            const uint32_t pixel_count = params.m_Width * params.m_Height * tex_depth * upload_layer_count;
            const uint32_t component_size = format_orig == TEXTURE_FORMAT_RGB16F ? sizeof(uint16_t) : sizeof(float);

            data_new = new uint8_t[(uint64_t)pixel_count * 4 * component_size];
            if (format_orig == TEXTURE_FORMAT_RGB16F)
            {
                RepackRGB16FToRGBA16F(pixel_count, (const uint16_t*)tex_data_ptr, (uint16_t*)data_new);
            }
            else
            {
                RepackRGB32FToRGBA32F(pixel_count, (const float*)tex_data_ptr, (float*)data_new);
            }
            tex_data_ptr = data_new;
            format_upload = rgba_format;
            upload_params.m_DataSize = params.m_Width * params.m_Height * tex_depth * 4 * component_size;
        }

        // Font glyph subupdates omit m_DataSize; MetalCopyToTexture infers row
        // sizes from the update dimensions when the size is not provided.
        MetalCopyToTexture(context, texture, format_upload, upload_params, tex_data_ptr);

        delete[] data_new;
    }

    static void MetalSetTextureInternal(MetalContext* context, MetalTexture* texture, const TextureParams& params)
    {
        if (!MetalPrepareTextureForUploading(context, texture, params))
        {
            return;
        }

        MetalSetTextureParamsInternal(context, texture, params.m_MinFilter, params.m_MagFilter,
            params.m_UWrap, params.m_VWrap, params.m_WWrap, 1.0f);
        MetalUploadTextureData(context, texture, params);
        SetTextureResourceSize(&texture->m_Base, sizeof(MetalTexture), params.m_MipMap == 0 ? params.m_DataSize : 0, true);
    }

    static bool MetalIsTextureUploadValid(HContext _context, HTexture texture, const TextureParams& params)
    {
        MetalContext* context = (MetalContext*)_context;
        DM_MUTEX_SCOPED_LOCK(context->m_BaseContext.m_AssetHandleContainerMutex);
        const MetalTexture* tex = GetAssetFromContainer<MetalTexture>(context->m_BaseContext.m_AssetHandleContainer, texture);
        return CanUploadTexture(tex, params);
    }

    static void MetalSetTexture(HContext _context, HTexture texture, const TextureParams& params)
    {
        DM_PROFILE(__FUNCTION__);
        MetalContext* context = (MetalContext*)_context;
        DM_MUTEX_SCOPED_LOCK(context->m_BaseContext.m_AssetHandleContainerMutex);
        MetalTexture* tex = GetAssetFromContainer<MetalTexture>(context->m_BaseContext.m_AssetHandleContainer, texture);
        MetalSetTextureInternal(context, tex, params);
    }

    static int16_t GetTextureSamplerIndex(MetalContext* context, TextureFilter minfilter, TextureFilter magfilter, TextureWrap uwrap, TextureWrap vwrap, TextureWrap wwrap, uint8_t maxLod, float max_anisotropy)
    {
        if (minfilter == TEXTURE_FILTER_DEFAULT)
        {
            minfilter = context->m_BaseContext.m_DefaultTextureMinFilter;
        }
        if (magfilter == TEXTURE_FILTER_DEFAULT)
        {
            magfilter = context->m_BaseContext.m_DefaultTextureMagFilter;
        }

        for (uint32_t i=0; i < context->m_TextureSamplers.Size(); i++)
        {
            const MetalTextureSampler& sampler = context->m_TextureSamplers[i];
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

    static inline float GetMaxAnisotrophyClamped(float requested)
    {
        // Metal does not expose a device query for this, but all Apple GPUs
        // and modern discrete GPUs support at least 16x anisotropy.
        const float MAX_SUPPORTED_ANISOTROPY = 16.0f;
        return (requested < MAX_SUPPORTED_ANISOTROPY) ? requested : MAX_SUPPORTED_ANISOTROPY;
    }

    static void MetalSetTextureParamsInternal(MetalContext* context, MetalTexture* texture, TextureFilter minfilter, TextureFilter magfilter, TextureWrap uwrap, TextureWrap vwrap, TextureWrap wwrap, float max_anisotropy)
    {
        const MetalTextureSampler& sampler = context->m_TextureSamplers[texture->m_TextureSamplerIndex];
        float anisotropy_clamped = GetMaxAnisotrophyClamped(max_anisotropy);

        if (sampler.m_MinFilter     != minfilter                     ||
            sampler.m_MagFilter     != magfilter                     ||
            sampler.m_AddressModeU  != uwrap                         ||
            sampler.m_AddressModeV  != vwrap                         ||
            sampler.m_AddressModeW  != wwrap                         ||
            sampler.m_MaxLod        != texture->m_Base.m_MipMapCount ||
            sampler.m_MaxAnisotropy != anisotropy_clamped)
        {
            int16_t sampler_index = GetTextureSamplerIndex(context, minfilter, magfilter, uwrap, vwrap, wwrap, texture->m_Base.m_MipMapCount, anisotropy_clamped);
            if (sampler_index < 0)
            {
                sampler_index = CreateTextureSampler(context, minfilter, magfilter, uwrap, vwrap, wwrap, texture->m_Base.m_MipMapCount, anisotropy_clamped);
            }
            texture->m_TextureSamplerIndex = sampler_index;
        }
    }

    static int AsyncProcessTextureCallback(HJobContext, HJob, void* _context, void* data)
    {
        MetalContext* context     = (MetalContext*) _context;
        uint16_t param_array_index = (uint16_t) (size_t) data;
        SetTextureAsyncParams ap   = GetSetTextureAsyncParams(context->m_SetTextureAsyncState, param_array_index);

        if (dmAtomicGet32(&context->m_DeleteContextRequested))
        {
            return 0;
        }

        MetalTexture* tex;
        {
            DM_MUTEX_SCOPED_LOCK(context->m_BaseContext.m_AssetHandleContainerMutex);
            tex = GetAssetFromContainer<MetalTexture>(context->m_BaseContext.m_AssetHandleContainer, ap.m_Texture);
        }

        if (!tex)
        {
            return 0;
        }

        // The job runs outside the scope that submitted the upload.
        DM_MEMORY_SCOPE("Graphics");
        MetalUploadTextureData(context, tex, ap.m_Params);

        {
            DM_MUTEX_SCOPED_LOCK(context->m_BaseContext.m_AssetHandleContainerMutex);
            tex = GetAssetFromContainer<MetalTexture>(context->m_BaseContext.m_AssetHandleContainer, ap.m_Texture);
            if (tex)
            {
                int32_t data_state = dmAtomicGet32(&tex->m_Base.m_DataState);
                data_state &= ~(1 << ap.m_Params.m_MipMap);
                dmAtomicStore32(&tex->m_Base.m_DataState, data_state);
                SetTextureResourceSize(&tex->m_Base, sizeof(MetalTexture), ap.m_Params.m_MipMap == 0 ? ap.m_Params.m_DataSize : 0, true);
            }
        }

        return 0;
    }

    static void AsyncCompleteTextureCallback(HJobContext, HJob, JobSystemStatus, void* _context, void* data, int)
    {
        MetalContext* context     = (MetalContext*) _context;
        uint16_t param_array_index = (uint16_t) (size_t) data;
        SetTextureAsyncParams ap   = GetSetTextureAsyncParams(context->m_SetTextureAsyncState, param_array_index);

        ReturnSetTextureAsyncIndex(context->m_SetTextureAsyncState, param_array_index);
        dmAtomicDecrement32(&context->m_PendingAsyncTextureJobs);

        if (ap.m_Callback)
        {
            ap.m_Callback(ap.m_Texture, ap.m_UserData);
        }
    }

    static void MetalSetTextureAsync(HContext _context, HTexture texture, const TextureParams& params, SetTextureAsyncCallback callback, void* user_data)
    {
        MetalContext* context = (MetalContext*) _context;
        if (context->m_AsyncProcessingSupport)
        {
            {
                bool queued = false;
                {
                    DM_MUTEX_SCOPED_LOCK(context->m_BaseContext.m_AssetHandleContainerMutex);
                    if (dmAtomicGet32(&context->m_DeleteContextRequested))
                    {
                        return;
                    }
                    MetalTexture* tex = GetAssetFromContainer<MetalTexture>(context->m_BaseContext.m_AssetHandleContainer, texture);
                    if (MetalPrepareTextureForUploading(context, tex, params))
                    {
                        int32_t data_state = dmAtomicGet32(&tex->m_Base.m_DataState);
                        dmAtomicStore32(&tex->m_Base.m_DataState, data_state | (1 << params.m_MipMap));

                        uint16_t param_array_index = PushSetTextureAsyncState(context->m_SetTextureAsyncState, texture, params, callback, user_data);
                        dmAtomicIncrement32(&context->m_PendingAsyncTextureJobs);

                        Job job = {0};
                        job.m_Process = AsyncProcessTextureCallback;
                        job.m_Callback = AsyncCompleteTextureCallback;
                        job.m_Context = (void*) context;
                        job.m_Data = (void*) (uintptr_t) param_array_index;

                        HJob hjob = JobSystemCreateJob(context->m_JobContext, &job);
                        queued = JobSystemPushJob(context->m_JobContext, hjob) == JOBSYSTEM_RESULT_OK;
                        if (!queued)
                        {
                            ReturnSetTextureAsyncIndex(context->m_SetTextureAsyncState, param_array_index);
                            dmAtomicDecrement32(&context->m_PendingAsyncTextureJobs);
                            dmAtomicStore32(&tex->m_Base.m_DataState, data_state);
                        }
                    }
                }

                if (!queued)
                {
                    if (callback)
                    {
                        callback(texture, user_data);
                    }
                    return;
                }
            }
        }
        else
        {
            MetalSetTexture(_context, texture, params);
            if (callback)
            {
                callback(texture, user_data);
            }
        }
    }

    static void MetalSetTextureParams(HContext _context, HTexture texture, TextureFilter minfilter, TextureFilter magfilter, TextureWrap uwrap, TextureWrap vwrap, TextureWrap wwrap, float max_anisotropy)
    {
        MetalContext* context = (MetalContext*)_context;
        DM_MUTEX_SCOPED_LOCK(context->m_BaseContext.m_AssetHandleContainerMutex);
        MetalTexture* tex = GetAssetFromContainer<MetalTexture>(context->m_BaseContext.m_AssetHandleContainer, texture);
        MetalSetTextureParamsInternal(context, tex, minfilter, magfilter, uwrap, vwrap, wwrap, max_anisotropy);
    }

    static void MetalEnableTexture(HContext _context, uint32_t unit, uint8_t id_index, HTexture texture)
    {
        assert(unit < DM_MAX_TEXTURE_UNITS);
        ((MetalContext*)_context)->m_TextureUnits[unit] = texture;
    }

    static void MetalDisableTexture(HContext _context, uint32_t unit, HTexture texture)
    {
        assert(unit < DM_MAX_TEXTURE_UNITS);
        ((MetalContext*)_context)->m_TextureUnits[unit] = 0;
    }

    static uint32_t MetalGetMaxTextureSize(HContext _context)
    {
        MetalContext* context = (MetalContext*)_context;
        return context->m_BaseContext.m_Limits.m_MaxTextureSize2D;
    }

    static Result MetalReadbackPixels(HContext _context, const PixelReadback& read, void* buffer)
    {
        MetalContext* context = (MetalContext*) _context;
        assert(context);

        const ReadbackParams& params = read.m_Params;
        const HRenderTarget current = context->m_CurrentRenderTarget;
        MTL::Texture* source_texture = 0;
        {
            DM_MUTEX_SCOPED_LOCK(context->m_BaseContext.m_AssetHandleContainerMutex);
            HTexture handle = read.m_Texture;
            if (!handle)
            {
                MetalRenderTarget* rt = GetAssetFromContainer<MetalRenderTarget>(context->m_BaseContext.m_AssetHandleContainer, context->m_MainRenderTarget);
                if (!rt || !rt->m_TextureColor[0])
                {
                    return RESULT_ERROR;
                }
                handle = rt->m_TextureColor[0];
            }
            MetalTexture* color = GetAssetFromContainer<MetalTexture>(context->m_BaseContext.m_AssetHandleContainer, handle);
            if (!color || !color->m_Texture)
            {
                return RESULT_ERROR;
            }
            source_texture = color->m_Texture;
            if (source_texture->sampleCount() != 1 || source_texture->storageMode() == MTL::StorageModeMemoryless || source_texture->framebufferOnly())
            {
                return RESULT_NOT_SUPPORTED;
            }
            if (params.m_MipMap >= source_texture->mipmapLevelCount() ||
                (uint32_t)params.m_X + params.m_Width > dmMath::Max(1u, (uint32_t)source_texture->width() >> params.m_MipMap) ||
                (uint32_t)params.m_Y + params.m_Height > dmMath::Max(1u, (uint32_t)source_texture->height() >> params.m_MipMap))
            {
                return RESULT_INVALID_ARGUMENT;
            }
            source_texture->retain();
        }

        TextureFormat storage_format = read.m_Format;
        switch (source_texture->pixelFormat())
        {
            case MTL::PixelFormatRGBA8Unorm:
            case MTL::PixelFormatRGBA8Unorm_sRGB:
            {
                storage_format = TEXTURE_FORMAT_RGBA;
                break;
            }
            case MTL::PixelFormatRGBA16Float:
            {
                storage_format = TEXTURE_FORMAT_RGBA16F;
                break;
            }
            case MTL::PixelFormatRGBA32Float:
            {
                storage_format = TEXTURE_FORMAT_RGBA32F;
                break;
            }
            default:
            {
                break;
            }
        }

        const PixelReadbackLayout layout = GetReadbackLayout(read, storage_format, 256, 1);
        MTL::Buffer* readback_buffer = context->m_Device->newBuffer(layout.m_BufferSize, MTL::ResourceStorageModeShared);
        if (!readback_buffer)
        {
            source_texture->release();
            return RESULT_ERROR;
        }

        // A queued clear is part of the current pass. Suspend it so the next draw loads its pixels.
        BeginPendingRenderTargetClear(context);
        const bool was_rendering = context->m_RenderTargetBound != 0;
        if (was_rendering)
        {
            SuspendRenderPass(context);
        }
        MetalFrameResource& frame = GetCurrentFrameResource(context);
        MTL::CommandBuffer* command_buffer = frame.m_CommandBuffer;
        const bool used_frame_command_buffer = command_buffer != 0;

        if (!command_buffer)
        {
            NS::AutoreleasePool* pool = NS::AutoreleasePool::alloc()->init();
            command_buffer = context->m_CommandQueue->commandBuffer();
            if (command_buffer)
            {
                command_buffer->retain();
            }
            pool->release();
        }

        bool copied = false;
        if (command_buffer)
        {
            const bool resolved = read.m_Texture || ResolveMainMSAAColor(context, true);
            MTL::BlitCommandEncoder* blit = resolved ? command_buffer->blitCommandEncoder() : 0;
            if (!blit)
            {
                if (!used_frame_command_buffer)
                {
                    command_buffer->release();
                }

                if (was_rendering && frame.m_CommandBuffer)
                {
                    BeginRenderPass(context, current);
                }
                readback_buffer->release();
                source_texture->release();
                return RESULT_ERROR;
            }
            for (uint32_t layer = 0; layer < params.m_LayerCount; ++layer)
            {
                blit->copyFromTexture(source_texture, params.m_Slice + layer, params.m_MipMap,
                                      MTL::Origin::Make(params.m_X, params.m_Y, params.m_Z),
                                      MTL::Size::Make(params.m_Width, params.m_Height, params.m_Depth),
                                      readback_buffer, layer * layout.m_SlicePitch, layout.m_RowPitch, layout.m_SlicePitch);
            }
            blit->endEncoding();

            command_buffer->commit();
            command_buffer->waitUntilCompleted();

            copied = command_buffer->status() == MTL::CommandBufferStatusCompleted;
            if (copied)
            {
                CopyReadback(read, layout, readback_buffer->contents(), buffer);
            }

            if (used_frame_command_buffer)
            {
                command_buffer->release();
                NS::AutoreleasePool* pool = NS::AutoreleasePool::alloc()->init();
                frame.m_CommandBuffer = context->m_CommandQueue->commandBuffer();
                if (frame.m_CommandBuffer)
                {
                    frame.m_CommandBuffer->retain();
                }
                pool->release();
                ResetRenderEncoderStateCache(context);
            }
            else
            {
                command_buffer->release();
            }
        }

        readback_buffer->release();
        source_texture->release();

        if (was_rendering && frame.m_CommandBuffer)
        {
            BeginRenderPass(context, current);
        }

        return copied ? RESULT_OK : RESULT_ERROR;
    }

    static HVertexBuffer MetalGetStorageBufferVertexView(HContext context, HStorageBuffer buffer)
    {
        return (HVertexBuffer) & ((MetalStorageBuffer*)buffer)->m_DeviceBuffer;
    }

    struct MetalAsyncBufferReadback
    {
        MTL::CommandBuffer* m_CommandBuffer;
        MTL::Buffer*        m_Buffer;
        uint32_t            m_Size;
    };

    static HAsyncBufferReadback MetalRequestStorageBufferReadback(HContext _context, HStorageBuffer storage_buffer, uint32_t offset, uint32_t size)
    {
        MetalContext* context = (MetalContext*)_context;
        assert(context->m_FrameBegun);
        NS::AutoreleasePool*      pool = NS::AutoreleasePool::alloc()->init();
        MetalAsyncBufferReadback* request = new MetalAsyncBufferReadback;
        request->m_Size = size;
        request->m_Buffer = context->m_Device->newBuffer(size, MTL::ResourceStorageModeShared);
        if (!request->m_Buffer)
        {
            delete request;
            pool->release();
            return 0;
        }

        SuspendRenderPass(context);
        request->m_CommandBuffer = GetCurrentFrameResource(context).m_CommandBuffer;
        request->m_CommandBuffer->retain();
        MTL::BlitCommandEncoder* encoder = request->m_CommandBuffer->blitCommandEncoder();
        MetalStorageBuffer*      buffer = (MetalStorageBuffer*)storage_buffer;
        encoder->copyFromBuffer(buffer->m_DeviceBuffer.m_Buffer, offset, request->m_Buffer, 0, size);
        encoder->endEncoding();
        pool->release();
        return (HAsyncBufferReadback)request;
    }

    static BufferReadbackStatus MetalPollStorageBufferReadback(HAsyncBufferReadback handle, void* data)
    {
        MetalAsyncBufferReadback* request = (MetalAsyncBufferReadback*)handle;
        MTL::CommandBufferStatus status = request->m_CommandBuffer->status();
        if (status != MTL::CommandBufferStatusCompleted)
        {
            return status == MTL::CommandBufferStatusError ? BUFFER_READBACK_FAILED : BUFFER_READBACK_PENDING;
        }

        memcpy(data, request->m_Buffer->contents(), request->m_Size);
        return BUFFER_READBACK_READY;
    }

    static void MetalDeleteStorageBufferReadback(HAsyncBufferReadback handle)
    {
        MetalAsyncBufferReadback* request = (MetalAsyncBufferReadback*)handle;
        request->m_CommandBuffer->release();
        request->m_Buffer->release();
        delete request;
    }

    static void MetalRunApplicationLoop(void* user_data, WindowStepMethod step_method, WindowIsRunning is_running)
    {
        while (is_running(user_data))
        {
            step_method(user_data);
        }
    }

    static HandleResult MetalGetTextureHandle(HTexture texture, void** out_handle)
    {
        if (!out_handle || !texture || !g_MetalContext)
        {
            return HANDLE_RESULT_ERROR;
        }

        *out_handle = 0x0;
        DM_MUTEX_OPTIONAL_SCOPED_LOCK(g_MetalContext->m_BaseContext.m_AssetHandleContainerMutex);
        MetalTexture* tex = GetAssetFromContainer<MetalTexture>(g_MetalContext->m_BaseContext.m_AssetHandleContainer, texture);
        if (!tex || !tex->m_Texture)
        {
            return HANDLE_RESULT_ERROR;
        }

        *out_handle = tex->m_Texture;
        return HANDLE_RESULT_OK;
    }

    static bool MetalIsExtensionSupported(HContext _context, const char* extension)
    {
        return 0;
    }

    static uint32_t MetalGetNumSupportedExtensions(HContext _context)
    {
        return 0;
    }

    static const char* MetalGetSupportedExtension(HContext _context, uint32_t index)
    {
        return 0;
    }

    static PipelineState MetalGetPipelineState(HContext _context)
    {
        MetalContext* context = (MetalContext*)_context;
        return context->m_PipelineState;
    }

    static void MetalInvalidateGraphicsHandles(HContext _context)
    {
        // NOP
    }

    static void MetalRecreateGraphicsHandles(HContext _context)
    {
        // NOP
    }

    static ContextEvent MetalPollContextEvent(HContext _context)
    {
        return CONTEXT_EVENT_NONE;
    }

    static void MetalSetSwapInterval(HContext _context, uint32_t swap_interval)
    {
        MetalContext* context = (MetalContext*)_context;
        context->m_SwapInterval = swap_interval;
#if !defined(DM_PLATFORM_IOS)
        context->m_Layer.displaySyncEnabled = swap_interval != 0;
#endif
    }

    static void MetalGetViewport(HContext _context, int32_t* x, int32_t* y, uint32_t* width, uint32_t* height)
    {
        MetalContext* context = (MetalContext*)_context;
        const MetalViewport& viewport = context->m_MainViewport;
        *x = viewport.m_X, *y = viewport.m_Y, *width = viewport.m_W, *height = viewport.m_H;
    }

    static GraphicsAdapterFunctionTable MetalRegisterFunctionTable()
    {
        GraphicsAdapterFunctionTable fn_table = {};
        DM_REGISTER_GRAPHICS_FUNCTION_TABLE(fn_table, Metal);
        DM_REGISTER_GRAPHICS_FUNCTION(fn_table, Metal, SetSwapInterval);
        DM_REGISTER_INDIRECT_DRAW_FUNCTIONS(fn_table, Metal);
        return fn_table;
    }
}
